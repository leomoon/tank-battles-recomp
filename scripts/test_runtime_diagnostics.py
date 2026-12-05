"""Exercise the consumer's real CMake policy validation, including cache changes."""
from pathlib import Path
import json
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
class RuntimeDiagnosticsTests(unittest.TestCase):
    def test_policy_matrix(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'check.cmake'
            for bundle in (0,1):
                for requested in (None,0,1):
                    script='cmake_minimum_required(VERSION 3.20)\n'
                    script+='set(tb_manifest [==['+json.dumps({'build':{'developer_diagnostics':bundle}})+']==])\n'
                    if requested is not None:script+=f'set(TB_DEVELOPER_DIAGNOSTICS {requested})\n'
                    script+=f'include("{ROOT}/cmake/RuntimeDiagnostics.cmake")\n'
                    script+=f'if(NOT TB_DEVELOPER_DIAGNOSTICS STREQUAL "{bundle}")\nmessage(FATAL_ERROR "policy lost")\nendif()\n'
                    p.write_text(script)
                    r=subprocess.run(['cmake','-P',str(p)],capture_output=True,text=True)
                    self.assertEqual(r.returncode==0,requested is None or requested==bundle,r.stderr)
                    if r.returncode:self.assertIn('conflicts',r.stderr)
    def test_runtime_manifest_changes_invalidate_packaged_identity(self):
        from types import SimpleNamespace
        from setup_pipeline import packaged_inputs
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'manifest.json';args=SimpleNamespace(selected_runtime_bundle=tmp)
            p.write_text('{"build":{"developer_diagnostics":1}}')
            first=packaged_inputs(args)
            p.write_text('{"build":{"developer_diagnostics":0}}')
            self.assertNotEqual(first,packaged_inputs(args))

    def test_packaged_reconfigure_clears_inherited_cache_before_explicit_options(self):
        from types import SimpleNamespace
        from unittest.mock import patch
        import port
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);bundle=root/'runtime';bundle.mkdir()
            (bundle/'manifest.json').write_text(json.dumps({'source_commit':'fixture','abi_sha256':'abi'}))
            build=root/'build';(build/'runtime-abi-check').mkdir(parents=True)
            (build/'runtime-abi-check/abi.json').write_text('{"header_sha256":"abi"}')
            args=SimpleNamespace(build_dir=str(build),recomp_dir=str(root/'recompiled'),
                runtime_source='fixture',cmake='cmake',ninja='ninja',build_type='Release',
                cmake_args=['-DTB_DEVELOPER_DIAGNOSTICS=ON'])
            config={'paths':{'build':str(build),'recompiled':str(root/'recompiled')}}
            with patch.object(port,'sdk_path',return_value=ROOT/'external/ps3recomp'), patch.object(port,'elf_path',return_value=root/'game.elf'), patch.object(port,'selected_runtime',return_value=(bundle,None)), patch.object(port,'forget_moved_configuration'), patch.object(port,'tool',side_effect=lambda x:x), patch.object(port,'run') as run:
                port.configure(args,config)
            command=run.call_args.args[0]
            self.assertLess(command.index('-UTB_DEVELOPER_DIAGNOSTICS'), command.index('-DTB_DEVELOPER_DIAGNOSTICS=ON'))

    def test_cached_consumer_adopts_new_bundle_without_manual_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);src=root/'src';src.mkdir();build=root/'build'
            manifest=src/'manifest.json'
            module=(ROOT/'cmake/RuntimeDiagnostics.cmake').as_posix()
            (src/'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.20)\nproject(PolicyCache LANGUAGES NONE)\nfile(READ "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" tb_manifest)\ninclude("'+module+'")\n')
            manifest.write_text('{"build":{"developer_diagnostics":1}}')
            command=['cmake','-S',str(src),'-B',str(build)]
            subprocess.run(command,capture_output=True,check=True,text=True)
            manifest.write_text('{"build":{"developer_diagnostics":0}}')
            subprocess.run([*command,'-UTB_DEVELOPER_DIAGNOSTICS'],capture_output=True,check=True,text=True)
            self.assertIn('TB_DEVELOPER_DIAGNOSTICS:BOOL=0',(build/'CMakeCache.txt').read_text())
            result=subprocess.run([*command,'-DTB_DEVELOPER_DIAGNOSTICS=ON'],capture_output=True,text=True)
            self.assertNotEqual(result.returncode,0)
            self.assertIn('conflicts with the bundled runtime',result.stderr)
