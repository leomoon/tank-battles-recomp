"""Link the diagnostic adapter from relocated packaged resources and synthetic input."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import package_resources

ROOT=Path(__file__).resolve().parents[1]
BUNDLE=os.environ.get('TB_TEST_RUNTIME_BUNDLE')

@unittest.skipUnless(BUNDLE, 'set TB_TEST_RUNTIME_BUNDLE to a diagnostic runtime bundle')
class FlamethrowerConsumerTests(unittest.TestCase):
    def test_diagnostic_player_links_packaged_adapter(self):
        bundle=Path(BUNDLE).resolve()
        metadata=json.loads((bundle/'manifest.json').read_text())
        self.assertEqual(metadata['build']['developer_diagnostics'],1)
        cmake=os.environ.get('TB_TEST_CMAKE') or shutil.which('cmake')
        self.assertTrue(cmake,'A native CMake is required')
        with tempfile.TemporaryDirectory(prefix='tb flame consumer ü ') as tmp:
            root=Path(tmp);resources=root/'resources';fixture=root/'fixture';build=root/'build'
            package_resources.assemble(resources,bundle,None,metadata['source_commit'])
            subprocess.run([sys.executable,str(resources/'scripts/prepare_runtime_fixture.py'),
                            '--sdk',str(resources/'external/ps3recomp'),'--output',str(fixture)],check=True,capture_output=True)
            # Actual references from the synthetic entry make omission of the
            # adapter fail the link, even though the fixture has no title hooks.
            (fixture/'flame_probe.cpp').write_text('''#include "flamethrower_diagnostic.h"
extern "C" void tb_flame_link_probe(void* context) {
 tb_flamethrower_diagnostic(context);
 tb_flamethrower_diagnostic_fire(context);
 tb_flamethrower_diagnostic_reset(0);
}
''')
            p=fixture/'smoke_recomp.c';source=p.read_text()
            signature='void func_00010000(ppu_context* ctx)\n{'
            self.assertEqual(source.count(signature),1)
            declaration='''#ifdef __cplusplus
extern "C" void tb_flame_link_probe(void*);
#else
extern void tb_flame_link_probe(void*);
#endif
'''
            p.write_text(declaration+source.replace(signature,signature+'\n    tb_flame_link_probe(ctx);',1))
            commands=[
                [cmake,'-S',str(resources/'cmake/player-consumer'),'-B',str(build),'-G','Ninja',
                 '-DCMAKE_BUILD_TYPE=Release','-DTB_PORT_ROOT='+str(resources),
                 '-DTB_RUNTIME_ROOT='+str(resources/'runtime'),'-DTB_RUNTIME_EXPECTED_SOURCE='+metadata['source_commit'],
                 '-DPS3RECOMP_DIR='+str(resources/'external/ps3recomp'),'-DRECOMP_DIR='+str(fixture),
                 '-DPORT_SPU_INPUTS='+str(fixture/'synthetic-spu.elf')],
                [cmake,'--build',str(build),'--target','TankBattlesRecomp','--parallel','4'],
            ]
            for command in commands:
                result=subprocess.run(command,capture_output=True,text=True,timeout=600)
                self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            exe=build/('TankBattlesRecomp.exe' if os.name=='nt' else 'TankBattlesRecomp')
            self.assertTrue(exe.is_file())
            self.assertIn('flamethrower_diagnostic.cpp.o',(build/'build.ninja').read_text())
            nm=shutil.which('nm')
            if nm and sys.platform.startswith('linux'):
                symbols=subprocess.check_output([nm,str(exe)],text=True)
                for symbol in ('tb_flamethrower_diagnostic','tb_flamethrower_diagnostic_fire','tb_flamethrower_diagnostic_reset'):
                    self.assertIn(' T '+symbol+'\n',symbols)

if __name__=='__main__':unittest.main()
