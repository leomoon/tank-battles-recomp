"""Safety checks for the disposable Campaign investigation patch."""
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch as mock_patch

import campaign_coop_probe as probe


class ProbePatch(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.elf = self.root / "EBOOT.elf"
        self.elf.write_bytes(b"test fixture, no purchased content")
        digest = hashlib.sha256(self.elf.read_bytes()).hexdigest()
        patcher = mock_patch.object(probe, "TITLE_SHA256", digest)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.source = probe.INCLUDE + probe.SIGNATURE + "".join(probe.ANCHORS) + "        return;\n}\n"
        self.path = self.root / "ppu_recomp_000.cpp"
        self.path.write_text(self.source)

    def apply(self, **kwargs):
        return probe.patch(self.root, self.elf, **kwargs)

    def test_idempotent_apply_retarget_and_exact_restore(self):
        self.apply()
        first = self.path.read_bytes()
        self.apply()
        self.assertEqual(self.path.read_bytes(), first)
        self.apply(chapter=1)
        self.assertNotEqual(self.path.read_bytes(), first)
        self.apply(restore=True)
        self.assertEqual(self.path.read_text(), self.source)
        self.apply(restore=True)
        self.assertEqual(self.path.read_text(), self.source)

    def test_unexpected_title_layout_or_incomplete_patch_never_writes(self):
        cases = [self.source.replace(probe.ANCHORS[0], ""),
                 self.source.replace("PPU_MM_SNAP", "UNEXPECTED_LAYOUT"),
                 self.source + probe.BEGIN,
                 self.source + self.source]
        for source in cases:
            with self.subTest(source=source[:40]):
                self.path.write_text(source)
                with self.assertRaises(ValueError):
                    self.apply()
                self.assertEqual(self.path.read_text(), source)

    def test_wrong_elf_missing_entry_or_invalid_mission_never_writes(self):
        self.elf.write_bytes(b"wrong title")
        with self.assertRaises(ValueError):
            self.apply()
        self.assertEqual(self.path.read_text(), self.source)
        self.elf.write_bytes(b"test fixture, no purchased content")
        for kwargs in ({"chapter": -1}, {"chapter": 10}, {"mission": 5}):
            with self.assertRaises(ValueError):
                self.apply(**kwargs)
            self.assertEqual(self.path.read_text(), self.source)
        self.path.unlink()
        with self.assertRaises(ValueError):
            self.apply()

    @unittest.skipUnless(shutil.which("c++"), "requires a native C++ compiler")
    def test_runtime_opt_in_and_production_exclusion(self):
        # Exercise actual generated code against sparse guest memory. Offline
        # Campaign and production builds must not acquire a network test mode.
        source = r'''
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <cassert>
std::map<uint32_t,uint32_t> memory;
uint32_t vm_read32(uint32_t address) { return memory[address]; }
uint8_t vm_read8(uint32_t address) { return uint8_t(memory[address]); }
void vm_write32(uint32_t address,uint32_t value) { memory[address]=value; }
void run_probe() {
''' + probe.insertion(0, 0) + r'''
}
void reset(bool online, unsigned mode) {
    memory={{0xAF1B38,0x1000},{0xAFCDF0,0x2000},
            {0x2008,unsigned(online)},{0x1020,0x3000},{0x1028,mode},
            {0x102C,7},{0x1030,3},{0x3000+0xFB8+0x520,1}};
}
int main() {
    unsetenv("TB_CAMPAIGN_COOP_PROBE");reset(true,0);run_probe();assert(memory[0x1028]==0);
    setenv("TB_CAMPAIGN_COOP_PROBE","misspelled",1);run_probe();assert(memory[0x1028]==0);
    setenv("TB_CAMPAIGN_COOP_PROBE","battle-to-campaign",1);
    reset(false,0);run_probe();assert(memory[0x1028]==0 && memory[0x102C]==7);
    reset(true,1);run_probe();assert(memory[0x102C]==7 && memory[0x1030]==3);
    reset(true,0);run_probe();
#if TB_DEVELOPER_DIAGNOSTICS
    assert(memory[0x1028]==1 && memory[0x102C]==0 && memory[0x1030]==0);
    assert(memory[0x3000+0xFB8+0x520]==2);
#else
    assert(memory[0x1028]==0 && memory[0x102C]==7 && memory[0x1030]==3);
#endif
}
'''
        path = self.root / "fixture.cpp"
        path.write_text(source)
        for enabled in (0, 1):
            executable = self.root / f"probe-{enabled}"
            subprocess.run([shutil.which("c++"), "-std=c++17", "-O1",
                            f"-DTB_DEVELOPER_DIAGNOSTICS={enabled}", str(path),
                            "-o", str(executable)], check=True, capture_output=True)
            subprocess.run([str(executable)], check=True, capture_output=True)


if __name__ == "__main__":
    unittest.main()
