"""Mach-O bundle checks for the macOS runtime: wrong architecture, escaped
dependencies, too-new libraries, altered files and ABI mismatches are rejected."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import macos_bundle
import runtime_bundle

DARWIN = sys.platform == "darwin"


def compile_dylib(directory: Path, name: str, *flags: str, install_name: str | None = None) -> Path:
    source = directory / (name + ".c")
    source.write_text("int " + name.replace("-", "_") + "(void){return 1;}\n")
    output = directory / ("lib" + name + ".dylib")
    subprocess.run(["clang", "-dynamiclib", "-o", str(output), str(source), "-install_name", install_name or "@rpath/" + output.name, *flags],
                   check=True, capture_output=True)
    return output


@unittest.skipUnless(DARWIN, "Mach-O tools are macOS only")
class MachOChecks(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def test_arm64_system_only_library_passes(self):
        compile_dylib(self.root, "good", "-arch", "arm64", "-mmacosx-version-min=14.0")
        report = macos_bundle.verify(self.root, "14.0")
        self.assertEqual(report["files"], 1)

    def test_wrong_architecture_is_rejected(self):
        compile_dylib(self.root, "intel", "-arch", "x86_64")
        with self.assertRaisesRegex(ValueError, "need arm64 only"):
            macos_bundle.verify(self.root)

    def test_universal_binary_is_rejected(self):
        compile_dylib(self.root, "fat", "-arch", "arm64", "-arch", "x86_64")
        with self.assertRaisesRegex(ValueError, "need arm64 only"):
            macos_bundle.verify(self.root)

    def test_dependency_outside_the_bundle_is_rejected(self):
        elsewhere = Path(tempfile.mkdtemp())
        try:
            # A library whose install name is an absolute path on the build machine.
            dep = compile_dylib(elsewhere, "outside", "-arch", "arm64", install_name=str(elsewhere / "liboutside.dylib"))
            compile_dylib(self.root, "user", "-arch", "arm64", str(dep))
            with self.assertRaisesRegex(ValueError, "neither bundled nor a system library"):
                macos_bundle.verify(self.root)
        finally:
            shutil.rmtree(elsewhere)

    def test_library_newer_than_the_declared_minimum_is_rejected(self):
        compile_dylib(self.root, "new", "-arch", "arm64", "-mmacosx-version-min=15.0")
        with self.assertRaisesRegex(ValueError, "above deployment target"):
            macos_bundle.verify(self.root, "14.0")

    def test_absolute_runpath_is_rejected(self):
        compile_dylib(self.root, "rp", "-arch", "arm64", "-Wl,-rpath,/opt/homebrew/lib")
        with self.assertRaisesRegex(ValueError, "absolute runpath"):
            macos_bundle.verify(self.root)


class ManifestChecks(unittest.TestCase):
    """Bundle-level rejection on a tiny hand-made manifest."""

    def make_bundle(self, build):
        build=dict(build, developer_diagnostics=1)
        temp = tempfile.TemporaryDirectory()
        root = Path(temp.name)
        (root / "include").mkdir()
        (root / "include/ppu_recomp.h").write_text("abi")
        files = {"include/ppu_recomp.h": runtime_bundle.sha(root / "include/ppu_recomp.h")}
        manifest = dict(schema=1, kind="game-free-runtime", source_commit="x", abi_sha256=files["include/ppu_recomp.h"],
                        build=build, files=files)
        (root / "manifest.json").write_text(json.dumps(manifest))
        self.addCleanup(temp.cleanup)
        return root

    def test_intel_bundle_is_rejected(self):
        root = self.make_bundle(dict(system="Darwin", architecture="x86_64", osx_architectures="x86_64", minimum_macos="14.0"))
        with self.assertRaisesRegex(ValueError, "native arm64"):
            runtime_bundle.verify(root)

    def test_missing_minimum_version_is_rejected(self):
        root = self.make_bundle(dict(system="Darwin", architecture="arm64", osx_architectures="arm64"))
        with self.assertRaisesRegex(ValueError, "minimum macOS"):
            runtime_bundle.verify(root)

    def test_newer_macos_requirement_is_rejected_on_an_older_host(self):
        root = self.make_bundle(dict(system="Darwin", architecture="arm64", osx_architectures="arm64", minimum_macos="99.0"))
        if DARWIN:
            with self.assertRaisesRegex(ValueError, "needs macOS 99.0"):
                runtime_bundle.verify(root)

    def test_altered_file_and_abi_mismatch_are_rejected(self):
        root = self.make_bundle(dict(system="Linux"))
        with self.assertRaisesRegex(ValueError, "ABI mismatch"):
            runtime_bundle.verify(root, abi="0" * 64)
        (root / "include/ppu_recomp.h").write_text("changed")
        with self.assertRaisesRegex(ValueError, "hash mismatch"):
            runtime_bundle.verify(root)


if __name__ == "__main__":
    unittest.main()
