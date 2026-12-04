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
