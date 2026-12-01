"""Portable macOS app/data pairs, tested without Apple's signing tools."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import player_folder

ROOT=Path(__file__).resolve().parents[1]

class PortableMacPlayer(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='portable mac ü ')
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.app=self.root/'Tank Battles Recomp.app'
        self.source=self.root/'input'
        self.source.write_text('original content')
        self.sources={'Contents/MacOS/Play Tank Battles':self.source}
        self.content={'game/dev_hdd0/game/NPUB30154/USRDIR/EBOOT.elf':self.source}
        for mocked in (patch.object(player_folder,'MACOS',True),
                       patch('app_icon.write_icns'),
                       patch('player_folder.subprocess.run',return_value=SimpleNamespace(returncode=0))):
            mocked.start();self.addCleanup(mocked.stop)

    def assemble(self, app=None):
        player_folder.assemble_app(app or self.app,self.sources,self.content,{'source_commit':'fixture'},'14.0',log=lambda *_:None)

    def test_content_and_mutable_directories_are_beside_app(self):
        self.assemble()
        data=player_folder.data_root(self.app)
        self.assertEqual(data,self.root/'Tank Battles Recomp.data')
        for name in ('game','logs','online',player_folder.DATA_MANIFEST):
            self.assertTrue((data/name).exists())
        for name in self.content:
            self.assertTrue((data/name).is_file())
            self.assertFalse((self.app/name).exists())
        self.assertTrue((self.app/'Contents/Info.plist').is_file())
        self.assertEqual(player_folder.launcher_path(self.app),self.app/player_folder.APP_LAUNCHER)

    def test_rebuild_keeps_settings_accounts_and_saves(self):
        self.assemble()
        data=player_folder.data_root(self.app)
        for name in ('game/settings.ini','game/dev_hdd0/home/00000001/savedata/save','online/account','logs/session.log'):
            path=data/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_text('keep me')
        self.source.write_text('updated content')
        self.assemble()
        self.assertEqual((data/next(iter(self.content))).read_text(),'updated content')
        for name in ('game/settings.ini','game/dev_hdd0/home/00000001/savedata/save','online/account','logs/session.log'):
            self.assertEqual((data/name).read_text(),'keep me')

    def test_pairs_move_together_and_separate_copies_do_not_share_data(self):
        self.assemble()
        second=self.root/'Other.app';self.assemble(second)
        self.assertNotEqual(player_folder.data_root(self.app),player_folder.data_root(second))
        moved=self.root/'moved folder ü';moved.mkdir()
        shutil.move(str(self.app),moved/self.app.name)
        shutil.move(str(player_folder.data_root(self.app)),moved/'Tank Battles Recomp.data')
        data=player_folder.data_root(moved/self.app.name)
        self.assertTrue((data/next(iter(self.content))).is_file())

    def test_foreign_data_directory_is_rejected_before_app_changes(self):
        data=player_folder.data_root(self.app);data.mkdir();(data/'unrelated').write_text('keep')
        with self.assertRaises(ValueError):self.assemble()
        self.assertFalse(self.app.exists())
        self.assertEqual((data/'unrelated').read_text(),'keep')

class PortableBrowse(unittest.TestCase):
    def test_open_folder_shows_app_and_data_container(self):
        import builder_session
        with tempfile.TemporaryDirectory() as temp, patch('builder_session.sys.platform','darwin'), patch('builder_session.open_path') as opened:
            app=Path(temp)/'Tank Battles.app';app.mkdir()
            builder_session.browse_output({'output':str(app)})
            opened.assert_called_once_with(Path(temp))

class NativePortablePath(unittest.TestCase):
    def test_native_paths_match_packager(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);source=root/'paths.cpp';exe=root/'paths'
            source.write_text('#include "portable_player_paths.h"\n#include <iostream>\nint main(int argc,char** argv){std::cout << tb::portable::data_directory(argv[1]).string();}\n')
            subprocess.run([os.environ.get('CXX','c++'),'-std=c++20','-I',str(ROOT),str(source),'-o',str(exe)],check=True)
            cases={'/Games/Tank Battles ü.app/Contents/MacOS':'/Games/Tank Battles ü.data',
                   '/Games/Tank Battles ü.app/Contents/MacOS/player':'/Games/Tank Battles ü.data',
                   '/Games/ordinary folder':'/Games/ordinary folder',
                   '/Games/not.app.data/player':'/Games/not.app.data/player'}
            for directory,expected in cases.items():
                result=subprocess.check_output([str(exe),directory],text=True)
                self.assertEqual(result,expected)
                if '.app/' in directory:
                    app=Path(directory.split('.app/')[0]+'.app')
                    self.assertEqual(result,str(player_folder.data_root(app)))

if __name__=='__main__':unittest.main()
