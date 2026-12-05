"""The consumer audit must accept shipped SDL drivers and reject extra payloads."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import player_folder
import verify_builder


class PlayerAuditTests(unittest.TestCase):
    def fixture(self, directory, platform):
        folder = Path(directory)
        launcher = folder / player_folder.launcher_name()
        names = {launcher.name, "player/" + player_folder.executable_name("TankBattlesRecomp"),
                 player_folder.TITLE + "/PARAM.SFO", player_folder.TITLE + "/USRDIR/EBOOT.elf"}
        names |= ({"SDL2.dll", "SDL3.dll", "player/SDL2.dll", "player/SDL3.dll"} if platform == "win32"
                  else {"lib/libSDL2-2.0.so.0", "lib/libSDL3.so.0"})
        for name in names:
            path = folder / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"synthetic fixture")
        manifest = {"format": player_folder.FORMAT, "source_commit": "fixture",
                    "files": {name: player_folder.sha256(folder / name) for name in names}}
        (folder / player_folder.MANIFEST).write_text(json.dumps(manifest))
        return launcher, manifest

    def test_shipped_drivers_pass_on_both_platforms(self):
        for platform in ("linux", "win32"):
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as directory:
                launcher, _ = self.fixture(directory, platform)
                with patch.object(verify_builder.sys, "platform", platform):
                    verify_builder.audit_player(launcher, "fixture")

    def test_missing_driver_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher, _ = self.fixture(directory, "linux")
            (launcher.parent / "lib/libSDL3.so.0").unlink()
            with patch.object(verify_builder.sys, "platform", "linux"), self.assertRaises(SystemExit):
                verify_builder.audit_player(launcher, "fixture")

    def test_even_manifested_extra_dll_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher, manifest = self.fixture(directory, "win32")
            path = launcher.parent / "unexpected.dll"
            path.write_bytes(b"unexpected")
            manifest["files"][path.name] = player_folder.sha256(path)
            (launcher.parent / player_folder.MANIFEST).write_text(json.dumps(manifest))
            with patch.object(verify_builder.sys, "platform", "win32"), self.assertRaises(SystemExit):
                verify_builder.audit_player(launcher, "fixture")

    def test_changed_driver_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher, _ = self.fixture(directory, "win32")
            (launcher.parent / "player/SDL3.dll").write_bytes(b"changed")
            with patch.object(verify_builder.sys, "platform", "win32"), self.assertRaisesRegex(SystemExit, "checksum"):
                verify_builder.audit_player(launcher, "fixture")


if __name__ == "__main__":
    unittest.main()
