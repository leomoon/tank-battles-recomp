"""Release driver selection, required Linux backends and relocatable staging."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import Mock

from build_runtime_deps import Builder
from toolchain import load_manifest, source_targets


class NativeControllerBuilds(unittest.TestCase):
    def test_dependency_flags_retain_zig_build_date_allowance(self):
        for target in ("linux", "windows", "macos"):
            with self.subTest(target=target):
                builder = Builder.__new__(Builder)
                builder.target = target
                builder.headers = None
                self.assertEqual("-Wno-error=date-time" in builder.cflags(), target != "macos")

    def test_every_release_target_receives_the_native_driver_sources(self):
        manifest = load_manifest()
        for target in ("linux", "windows", "macos"):
            for name in ("sdl3", "sdl2_compat"):
                self.assertIn(target, source_targets(manifest["sources"][name]))
        self.assertGreaterEqual(tuple(map(int, manifest["sources"]["sdl3"]["version"].split("."))), (3, 4, 10))

    def test_driver_builds_keep_platform_specific_requirements(self):
        for target in ("linux", "macos", "windows"):
            with self.subTest(target=target), tempfile.TemporaryDirectory() as directory:
                builder = Builder.__new__(Builder)
                builder.target = target
                builder.prefix = Path(directory)
                builder.cmake_project = Mock()
                builder.require_sdl_backends = Mock()
                builder.build_sdl()
                calls = builder.cmake_project.call_args_list
                self.assertEqual([call.args[0] for call in calls], ["sdl3", "sdl2_compat"])
                for call in calls:
                    self.assertEqual(call.kwargs["system_libraries"], target == "linux")
                driver, adapter = calls[0].args[1], calls[1].args[1]
                if target == "linux":
                    self.assertIn("-DSDL_HIDAPI=ON", driver)
                    self.assertIn("-DSDL_WAYLAND=ON", driver)
                    self.assertIn("-DCMAKE_INSTALL_RPATH=$ORIGIN", adapter)
                    builder.require_sdl_backends.assert_called_once()
                elif target == "macos":
                    self.assertIn("-DCMAKE_INSTALL_NAME_DIR=@rpath", driver)
                    self.assertIn("-DCMAKE_INSTALL_NAME_DIR=@rpath", adapter)
                self.assertEqual("-DSDL2COMPAT_LIBC=ON" in adapter, target == "windows")

    def test_linux_rejects_a_build_without_native_hid_access(self):
        with tempfile.TemporaryDirectory() as directory:
            builder = Builder.__new__(Builder)
            builder.work = Path(directory)
            config = builder.work / "build/sdl3/include-config-release/build_config/SDL_build_config.h"
            config.parent.mkdir(parents=True)
            config.write_text("#define SDL_HIDAPI_DISABLED 1\n")
            with self.assertRaisesRegex(ValueError, "SDL_JOYSTICK_HIDAPI"):
                builder.require_sdl_backends()

    def test_cmake_stages_the_exact_linux_sonames(self):
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("CMake not installed")
        module = Path(__file__).resolve().parents[1] / "cmake/LinuxSDL.cmake"
        with tempfile.TemporaryDirectory(prefix="SDL relocation ü ") as directory:
            root = Path(directory)
            source = root / "prefix/lib"
            source.mkdir(parents=True)
            names = ("libSDL2-2.0.so.0", "libSDL3.so.0")
            for name in names:
                (source / name).write_bytes(name.encode())
            script = root / "stage.cmake"
            script.write_text(f'include("{module.as_posix()}")\ntb_copy_linux_sdl("{source.parent.as_posix()}" "{(root / "relocated").as_posix()}")\n', encoding="utf-8")
            result = subprocess.run([cmake, "-P", str(script)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            for name in names:
                self.assertEqual((root / "relocated/lib" / name).read_bytes(), name.encode())
            (source / names[0]).unlink()
            self.assertNotEqual(subprocess.run([cmake, "-P", str(script)], capture_output=True).returncode, 0)


if __name__ == "__main__":
    unittest.main()
