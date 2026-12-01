"""Test the install UI actions and compatibility gating without Apple tools."""
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import macos_setup
import toolchain

class AppleSetup(unittest.TestCase):
    @patch('macos_setup.sys.platform', 'darwin')
    @patch('macos_setup.subprocess.run')
    def test_install_uses_apple_installer(self, run):
        run.return_value = SimpleNamespace(returncode=0)
        self.assertIn('Finish', macos_setup.install_apple_tools())
        self.assertEqual(run.call_args.args[0], ['/usr/bin/xcode-select', '--install'])

    @patch('macos_setup.sys.platform', 'darwin')
    @patch('macos_setup.subprocess.run')
    def test_existing_install_opens_software_update(self, run):
        run.side_effect = [SimpleNamespace(returncode=1, stderr='tools are already installed', stdout=''), SimpleNamespace(returncode=0)]
        self.assertIn('Software Update', macos_setup.install_apple_tools())
        self.assertEqual(run.call_args.args[0][0], '/usr/bin/open')

    @patch('macos_setup.sys.platform', 'darwin')
    @patch('macos_setup.subprocess.run')
    def test_installer_failure_is_visible(self, run):
        run.return_value = SimpleNamespace(returncode=1, stderr='unavailable', stdout='')
        with self.assertRaisesRegex(ValueError, 'unavailable'):
            macos_setup.install_apple_tools()

    def test_compatibility_is_cached_and_rechecked_after_sdk_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root/'manifest.json').write_text('{}')
            (root/'toolchain.json').write_text('{}')
            (root/'toolchain.cmake').write_text('local compiler')
            tc=SimpleNamespace(root=root, toolchain_file=root/'toolchain.cmake')
            with patch('macos_setup.subprocess.run', return_value=SimpleNamespace(returncode=0)) as run:
                for sdk in ['15.0', '15.0', '16.0']:
                    macos_setup.verify_compatibility(root, tc, root/'workspace', 'source', {'sdk':sdk})
                self.assertEqual(run.call_count, 2)

    def test_failed_compatibility_does_not_cache_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            for name in ('manifest.json','toolchain.json','toolchain.cmake'):
                (root/name).write_text('{}')
            tc=SimpleNamespace(root=root, toolchain_file=root/'toolchain.cmake')
            with patch('macos_setup.subprocess.run', return_value=SimpleNamespace(returncode=1)):
                with self.assertRaisesRegex(ValueError, 'Log:'):
                    macos_setup.verify_compatibility(root,tc,root/'workspace','source',{})
            self.assertFalse(list((root/'workspace/compatibility').glob('*.ok')))

    def test_cancellation_propagates_without_caching_success(self):
        from setup_engine import Cancelled
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            for name in ('manifest.json','toolchain.json','toolchain.cmake'):
                (root/name).write_text('{}')
            tc=SimpleNamespace(root=root,toolchain_file=root/'toolchain.cmake')
            def cancel(command):
                self.assertEqual(Path(command[1]).name,'macos_setup.py')
                raise Cancelled()
            with self.assertRaises(Cancelled):
                macos_setup.verify_compatibility(root,tc,root/'workspace','source',{},execute=cancel)
            self.assertFalse(list((root/'workspace/compatibility').glob('*.ok')))

    def test_logged_command_retains_output_and_failure_status(self):
        import sys
        with tempfile.TemporaryDirectory() as tmp:
            log=Path(tmp)/'compatibility.log'
            status=macos_setup.run_logged(log,[sys.executable,'-c',"print('probe failure');raise SystemExit(7)"])
            self.assertEqual(status,7)
            self.assertIn('probe failure',log.read_text())

    def test_dynamic_toolchain_has_no_ci_paths(self):
        text=toolchain.MACOS_TOOLCHAIN_FILE.format(deployment='14.0')
        self.assertIn('/usr/bin/xcrun --find clang++', text)
        self.assertIn('--show-sdk-path', text)
        self.assertNotIn('/Users/runner', text)
        self.assertNotIn('{sdk}',text)

class ApplePrerequisites(unittest.TestCase):
    def check(self, clang, sdk):
        outputs = {('xcode-select','-p'): '/Applications/Xcode.app/Contents/Developer',
                   ('xcrun','--find','clang'): '/local/clang',
                   ('xcrun','--sdk','macosx','--show-sdk-path'): '/local/sdk',
                   ('/local/clang','--version'): f'Apple clang version {clang}.0',
                   ('xcrun','--sdk','macosx','--show-sdk-version'): sdk,
                   ('xcrun','--find','ar'): '/local/ar',
                   ('xcrun','--find','ranlib'): '/local/ranlib'}
        with patch('toolchain.sys.platform','darwin'), patch('toolchain.platform.machine',return_value='arm64'), \
                patch('toolchain._tool_output',side_effect=lambda *args: outputs[args]):
            return toolchain.macos_prerequisites()

    def test_local_supported_versions_and_xcode_work(self):
        for clang,sdk in [('15','14.0'),('16','15.5'),('18','26.0')]:
            self.assertEqual(self.check(clang,sdk)['sdk_version'],sdk)

    def test_old_tools_are_rejected_with_update_guidance(self):
        with self.assertRaisesRegex(ValueError,'update'):
            self.check('14','14.0')
        with self.assertRaisesRegex(ValueError,'update'):
            self.check('15','13.0')

    def test_packaged_compatibility_inputs_are_included(self):
        from package_resources import resource_files
        names=set(resource_files())
        for name in ('scripts/macos_setup.py','scripts/verify_runtime_consumer.py',
                     'scripts/prepare_runtime_fixture.py','scripts/verify_runtime_smoke.py',
                     'external/ps3recomp/runtime/ppu/tests/smoke/smoke_recomp.c'):
            self.assertIn(name,names)

if __name__ == '__main__': unittest.main()
