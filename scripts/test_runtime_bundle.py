"""Negative controls for artifact allowlists, ABI and content integrity."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from runtime_bundle import verify, archive_members

class RuntimeBundle(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);(self.root/'include').mkdir()
        (self.root/'include/ppu_recomp.h').write_text('original ABI fixture')
        digest=hashlib.sha256((self.root/'include/ppu_recomp.h').read_bytes()).hexdigest()
        self.manifest=dict(schema=1,kind='game-free-runtime',build={'developer_diagnostics':1},source_commit='original-source',abi_sha256=digest,files={'include/ppu_recomp.h':digest})
        self.write()
    def write(self):
        (self.root/'manifest.json').write_text(json.dumps(self.manifest))
    def test_valid(self):
        verify(self.root,'original-source',self.manifest['abi_sha256'])
    def test_missing_or_invalid_diagnostics_policy(self):
        for value in (None, 'OFF', True, 2):
            self.manifest['build']['developer_diagnostics']=value
            self.write()
            with self.assertRaisesRegex(ValueError,'diagnostics policy'):
                verify(self.root)
    def test_production_policy_is_valid(self):
        self.manifest['build']['developer_diagnostics']=0
        self.write()
        self.assertEqual(verify(self.root)['build']['developer_diagnostics'],0)
    def test_wrong_identity(self):
        for kwargs in ({'source':'different-source'},{'abi':'different-abi'}):
            with self.assertRaises(ValueError):verify(self.root,**kwargs)
    def test_changed_payload(self):
        (self.root/'include/ppu_recomp.h').write_text('changed')
        with self.assertRaises(ValueError):verify(self.root)
    def test_missing_payload(self):
        (self.root/'include/ppu_recomp.h').unlink()
        with self.assertRaises(ValueError):verify(self.root)
    def test_added_payload(self):
        (self.root/'forbidden.bin').write_bytes(b'fixture')
        with self.assertRaises(ValueError):verify(self.root)
    def test_archive_rejects_non_archive(self):
        path=self.root/'invalid.lib';path.write_bytes(b'not an archive')
        with self.assertRaises(ValueError):archive_members(path)
    def test_coff_archive_long_names(self):
        def member(name,payload):
            header=f'{name:<16}{0:<12}{0:<6}{0:<6}{0:<8}{len(payload):<10}`\n'.encode()
            return header+payload+(b'\n' if len(payload)%2 else b'')
        blob=b'!<arch>\n'+member('//',b'production_callback.cpp.obj\x00')+member('/0',b'original object fixture')
        path=self.root/'coff.lib';path.write_bytes(blob)
        self.assertEqual(archive_members(path),['production_callback.cpp.obj'])
    def test_path_traversal(self):
        self.manifest['files']['../outside']='hash';self.write()
        with self.assertRaises(ValueError):verify(self.root)


class RuntimeArchitecture(unittest.TestCase):
    """Execute the shipped CMake checks for all platforms on any CI host."""
    def check_architecture(self, system, bundle, consumer, *, bits=8,
                           slices="arm64", deployment="14.0", expected=True):
        import shutil
        import subprocess
        cmake = shutil.which('cmake')
        if not cmake:
            self.fail('CMake is required for runtime consumer architecture checks')
        module = Path(__file__).resolve().parents[1] / 'cmake/RuntimeArchitecture.cmake'
        manifest = json.dumps({'build': {'architecture': bundle,
                                        'deployment_target': '14.0', 'minimum_macos': '14.0'}})
        with tempfile.TemporaryDirectory() as temp:
            script = Path(temp) / 'check.cmake'
            script.write_text(f'''cmake_minimum_required(VERSION 3.20)
set(APPLE {'TRUE' if system == 'Darwin' else 'FALSE'})
set(CMAKE_SIZEOF_VOID_P {bits})
set(CMAKE_SYSTEM_PROCESSOR "{consumer}")
set(CMAKE_OSX_ARCHITECTURES "{slices}")
set(CMAKE_OSX_DEPLOYMENT_TARGET "{deployment}")
set(tb_manifest [==[{manifest}]==])
include("{module.as_posix()}")
''')
            result = subprocess.run([cmake, '-P', str(script)], capture_output=True, text=True)
        if expected:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('mismatch', result.stderr)

    def test_linux_windows_x64_aliases(self):
        for system in ('Linux', 'Windows'):
            for bundle in ('x86_64', 'AMD64', 'amd64'):
                for consumer in ('x86_64', 'AMD64', 'amd64'):
                    with self.subTest(system=system, bundle=bundle, consumer=consumer):
                        self.check_architecture(system, bundle, consumer)

    def test_linux_windows_reject_incompatible_architecture(self):
        for system in ('Linux', 'Windows'):
            for bundle, consumer, bits in [('arm64', 'x86_64', 8), ('x86_64', 'arm64', 8),
                                           ('arm64', 'arm64', 8), ('x86_64', 'x86_64', 4)]:
                with self.subTest(system=system, bundle=bundle, consumer=consumer, bits=bits):
                    self.check_architecture(system, bundle, consumer, bits=bits, expected=False)

    def test_macos_native_arm64(self):
        for bundle in ('arm64', 'aarch64'):
            self.check_architecture('Darwin', bundle, 'arm64')

    def test_macos_reject_intel_universal_and_old_deployment(self):
        self.check_architecture('Darwin', 'x86_64', 'arm64', expected=False)
        self.check_architecture('Darwin', 'arm64', 'arm64', slices='arm64;x86_64', expected=False)
        self.check_architecture('Darwin', 'arm64', 'arm64', deployment='13.0', expected=False)

class RuntimeCompiler(unittest.TestCase):
    def check_compiler(self, apple, compiler, version, expected):
        import shutil, subprocess
        cmake = shutil.which('cmake')
        self.assertIsNotNone(cmake, 'CMake is required')
        module = Path(__file__).resolve().parents[1] / 'cmake/RuntimeCompiler.cmake'
        manifest = json.dumps({'build': {'compiler_id': 'AppleClang' if apple else 'Clang',
            'compiler_version': '17.0', 'toolchain': 'ci-toolchain', 'target': 'ci-target'}})
        with tempfile.TemporaryDirectory() as temp:
            script = Path(temp) / 'compiler.cmake'
            script.write_text(f'''cmake_minimum_required(VERSION 3.20)
set(APPLE {'TRUE' if apple else 'FALSE'})
set(CMAKE_CXX_COMPILER_ID "{compiler}")
set(CMAKE_CXX_COMPILER_VERSION "{version}")
set(TB_TOOLCHAIN "{'local-apple-clang' if apple else 'ci-toolchain'}")
set(TB_ZIG_TARGET "{'local-target' if apple else 'ci-target'}")
set(tb_manifest [==[{manifest}]==])
include("{module.as_posix()}")
''')
            result = subprocess.run([cmake, '-P', str(script)], capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, expected, result.stdout + result.stderr)

    def test_compatible_apple_tools_do_not_need_ci_revision(self):
        for version in ('15.0', '16.0.1', '17.0', '18.1'):
            self.check_compiler(True, 'AppleClang', version, True)

    def test_incompatible_apple_compilers_are_rejected(self):
        self.check_compiler(True, 'AppleClang', '14.0', False)
        self.check_compiler(True, 'Clang', '17.0', False)

    def test_other_platform_compiler_identity_stays_exact(self):
        self.check_compiler(False, 'Clang', '17.0', True)
        self.check_compiler(False, 'Clang', '18.0', False)
        self.check_compiler(False, 'GNU', '17.0', False)


if __name__=='__main__':unittest.main()
