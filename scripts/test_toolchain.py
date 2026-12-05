"""Game-free checks for the standalone-builder toolchain manifest and stager."""
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest
import zipfile

import toolchain


class ManifestTests(unittest.TestCase):
    def test_every_component_is_pinned_with_a_digest_and_licence(self):
        manifest = toolchain.load_manifest()
        for name, tool in manifest["tools"].items():
            self.assertTrue(tool["version"] and tool["licence"], name)
            for host in toolchain.HOSTS:
                self.assertTrue(tool[host]["url"].startswith("https://"), name)
                self.assertRegex(tool[host]["sha256"], r"^[0-9a-f]{64}$", name)
        for name, wheel in manifest["wheels"].items():
            hosts = [h for h in wheel if h != "version"]
            self.assertTrue(hosts == ["any"] or sorted(hosts) == ["linux", "macos", "windows"], name)
            for host in hosts:
                self.assertRegex(wheel[host]["sha256"], r"^[0-9a-f]{64}$", name)
            if "macos" in wheel:
                self.assertRegex(wheel["macos"]["file"], r"macosx_\d+_\d+_(arm64|universal2)", name)
        for name, source in manifest["sources"].items():
            self.assertRegex(source["sha256"], r"^[0-9a-f]{64}$", name)
            self.assertTrue(source["licence"], name)
        for name, item in manifest["packaging"].items():
            self.assertTrue(item["url"].startswith("https://"), name)
            self.assertRegex(item["sha256"], r"^[0-9a-f]{64}$", name)

    def test_macos_tools_and_sources_are_pinned_for_apple_silicon(self):
        manifest = toolchain.load_manifest()
        for name in ("cmake", "ninja", "python"):
            self.assertRegex(manifest["tools"][name]["macos"]["sha256"], r"^[0-9a-f]{64}$", name)
        self.assertIn("aarch64-apple-darwin", manifest["tools"]["python"]["macos"]["url"])
        self.assertNotIn("macos", manifest["tools"]["zig"])      # the compiler is Apple's, never bundled
        macos = manifest["macos"]
        self.assertEqual(macos["architecture"], "arm64")
        self.assertRegex(macos["deployment_target"], r"^\d+\.\d+$")
        self.assertEqual(macos["compiler"]["kind"], "apple-command-line-tools")
        for name in ("spirv_cross", "moltenvk"):
            self.assertEqual(manifest["sources"][name]["targets"], ["macos"])
            self.assertRegex(manifest["sources"][name]["sha256"], r"^[0-9a-f]{64}$", name)
        self.assertNotIn("macos", toolchain.source_targets(manifest["sources"]["curl"]))   # the system's libcurl
        names = {name for name, _, _ in toolchain.entries(manifest, "macos", sources=True)}
        self.assertTrue({"cmake", "ninja", "python", "source:sdl3", "source:sdl2_compat", "source:moltenvk"} <= names)
        self.assertFalse(any(n in names for n in ("zig", "source:openssl", "source:curl")))

    def test_lifter_requirements_are_all_pinned(self):
        manifest = toolchain.load_manifest()
        requirements = (toolchain.ROOT / "external/ps3recomp/requirements.txt").read_text()
        for line in requirements.splitlines():
            line = line.split("#")[0].strip()
            if not line or "python_version <" in line:
                continue
            name = line.split(">")[0].split("=")[0].split(";")[0].strip().lower()
            self.assertIn(name, manifest["wheels"], f"{name} from requirements.txt is not in the toolchain")

    def test_targets_are_the_supported_baselines(self):
        self.assertEqual(toolchain.TARGETS, {"linux": "x86_64-linux-gnu.2.31", "windows": "x86_64-windows-gnu"})

    def test_windows_cmake_uses_the_zig_executable_directly(self):
        generated = toolchain.cmake_toolchain("windows", "windows", toolchain.load_manifest()["tools"]["zig"]["version"])
        self.assertIn('set(CMAKE_C_COMPILER "${TB_TOOLCHAIN_ROOT}/zig/zig.exe" cc)', generated)
        self.assertIn('set(CMAKE_CXX_COMPILER "${TB_TOOLCHAIN_ROOT}/zig/zig.exe" c++)', generated)
        linux = toolchain.cmake_toolchain("linux", "windows", toolchain.load_manifest()["tools"]["zig"]["version"])
        self.assertIn('set(CMAKE_C_COMPILER "${TB_TOOLCHAIN_ROOT}/bin/zig-cc")', linux)


class FetchAndExtractTests(unittest.TestCase):
    def test_a_digest_mismatch_is_rejected_and_nothing_is_cached(self):
        with tempfile.TemporaryDirectory() as temporary:
            payload = Path(temporary) / "payload.bin"
            payload.write_bytes(b"tampered")
            wrong = hashlib.sha256(b"original").hexdigest()
            with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                toolchain.fetch_one(Path(temporary) / "cache", payload.as_uri(), wrong)
            self.assertFalse(toolchain.cached(Path(temporary) / "cache", wrong).exists())

    def test_a_matching_download_is_cached_by_digest_and_reused(self):
        with tempfile.TemporaryDirectory() as temporary:
            payload = Path(temporary) / "payload.bin"
            payload.write_bytes(b"pinned")
            digest = hashlib.sha256(b"pinned").hexdigest()
            first = toolchain.fetch_one(Path(temporary) / "cache", payload.as_uri(), digest)
            payload.unlink()   # reuse must not need the network
            self.assertEqual(toolchain.fetch_one(Path(temporary) / "cache", payload.as_uri(), digest), first)

    def test_archives_cannot_escape_the_destination(self):
        with tempfile.TemporaryDirectory() as temporary:
            archive = Path(temporary) / "evil.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("../escaped.txt", "x")
            with self.assertRaisesRegex(ValueError, "Unsafe path"):
                toolchain.safe_extract(archive, Path(temporary) / "out")
            self.assertFalse((Path(temporary) / "escaped.txt").exists())
            tar = Path(temporary) / "evil.tar.gz"
            with tarfile.open(tar, "w:gz") as t:
                info = tarfile.TarInfo("../escaped.txt")
                info.size = 1
                t.addfile(info, io.BytesIO(b"x"))
            with self.assertRaises(Exception):
                toolchain.safe_extract(tar, Path(temporary) / "out2")
            self.assertFalse((Path(temporary) / "escaped.txt").exists())

    def test_wheels_unpack_into_site_packages_without_running_python(self):
        with tempfile.TemporaryDirectory() as temporary:
            wheel = Path(temporary) / "demo-1.0-py3-none-any.whl"
            with zipfile.ZipFile(wheel, "w") as z:
                z.writestr("demo/__init__.py", "VALUE = 7\n")
                z.writestr("demo-1.0.dist-info/METADATA", "Name: demo\n")
            site = Path(temporary) / "site"
            site.mkdir()
            toolchain.install_wheel(wheel, site)
            self.assertEqual((site / "demo/__init__.py").read_text(), "VALUE = 7\n")


@unittest.skipIf(os.name == "nt", "POSIX shell wrapper")
class WrapperTests(unittest.TestCase):
    def test_static_is_dropped_only_from_shared_links(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "zig").mkdir()
            fake = root / "zig/zig"
            fake.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            fake.chmod(0o755)
            toolchain.write_wrappers(root / "bin", "linux")
            run = lambda *a: subprocess.run([str(root / "bin/zig-c++"), *a], capture_output=True, text=True,
                                            check=True, env={"PATH": "/nonexistent"}).stdout.split()
            self.assertEqual(run("-shared", "-static", "-o", "x.dll"), ["c++", "-shared", "-o", "x.dll"])
            self.assertEqual(run("-static", "-o", "x"), ["c++", "-static", "-o", "x"])
            self.assertEqual(run("a b", "-c"), ["c++", "a", "b", "-c"][:1] + ["a", "b", "-c"])


class DownloadTests(unittest.TestCase):
    url = "https://github.com/AppImage/type2-runtime/releases/download/pinned/runtime-x86_64"

    def expired(self):
        return toolchain.urllib.error.HTTPError(self.url, 618, "jwt:expired", {}, io.BytesIO())

    def test_expired_redirect_is_refreshed_and_verified(self):
        from unittest.mock import patch
        payload = b"pinned asset"
        digest = hashlib.sha256(payload).hexdigest()
        with tempfile.TemporaryDirectory() as temp, patch.object(
                toolchain.urllib.request, 'urlopen', side_effect=[self.expired(), io.BytesIO(payload)]) as opened:
            path = toolchain.fetch_one(temp, self.url, digest)
            self.assertEqual(path.read_bytes(), payload)
            first, second = [call.args[0].full_url for call in opened.call_args_list]
            self.assertEqual(first, self.url)
            self.assertTrue(second.startswith(self.url + '?_tb_retry='))
            self.assertEqual(toolchain.fetch_one(temp, self.url, digest), path)
            self.assertEqual(opened.call_count, 2)

    def test_expired_redirect_retries_are_bounded_and_cleaned(self):
        from unittest.mock import patch
        digest = hashlib.sha256(b"pinned").hexdigest()
        with tempfile.TemporaryDirectory() as temp, patch.object(
                toolchain.urllib.request, 'urlopen', side_effect=[self.expired(), self.expired(), self.expired()]) as opened:
            with self.assertRaises(toolchain.urllib.error.HTTPError):
                toolchain.fetch_one(temp, self.url, digest)
            self.assertEqual(opened.call_count, 3)
            self.assertFalse(any(p.is_file() for p in Path(temp).rglob('*')))

    def test_refreshed_asset_must_still_match_digest(self):
        from unittest.mock import patch
        digest = hashlib.sha256(b"pinned").hexdigest()
        with tempfile.TemporaryDirectory() as temp, patch.object(
                toolchain.urllib.request, 'urlopen', side_effect=[self.expired(), io.BytesIO(b"tampered")]):
            with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
                toolchain.fetch_one(temp, self.url, digest)
            self.assertFalse(any(p.is_file() for p in Path(temp).rglob('*')))

    def test_other_errors_are_not_retried(self):
        from unittest.mock import patch
        for url, code in [(self.url, 404), ('https://example.com/file', 618)]:
            with self.subTest(url=url, code=code), patch.object(toolchain.urllib.request, 'urlopen',
                    side_effect=toolchain.urllib.error.HTTPError(url, code, 'error', {}, io.BytesIO())) as opened:
                with self.assertRaises(toolchain.urllib.error.HTTPError):
                    toolchain.open_download(url)
                self.assertEqual(opened.call_count, 1)


if __name__ == "__main__":
    unittest.main()
