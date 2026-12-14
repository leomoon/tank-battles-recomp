from pathlib import Path
import tempfile
import unittest
from patch_campaign_ui import INCLUDE,ADAPTER,NAMES,SIGNATURES,changes,patch_ui


class CampaignUiPatchTests(unittest.TestCase):
    def source(self):
        return INCLUDE+''.join(SIGNATURES[n]+''.join(before for before,_ in changes(n) if before!=SIGNATURES[n])+'}\n' for n in NAMES)
    def test_native_boundaries_and_idempotence(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'ppu_recomp_000.cpp';path.write_text(self.source());patch_ui(tmp)
            once=path.read_text();patch_ui(tmp);self.assertEqual(path.read_text(),once)
            self.assertEqual(once.count(ADAPTER),1)
            for name in NAMES:
                for _,after in changes(name):self.assertIn(after,once)
    def test_failed_anchor_is_atomic(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'ppu_recomp_000.cpp';source=self.source().replace('0x000B4C50','0x000B4C54');path.write_text(source)
            with self.assertRaises(ValueError):patch_ui(tmp)
            self.assertEqual(path.read_text(),source)
    def test_partial_title_rejected_and_game_free_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'ppu_recomp_000.cpp';path.write_text(INCLUDE+SIGNATURES[NAMES[0]]+'}\n')
            with self.assertRaises(ValueError):patch_ui(tmp)
            path.write_text(INCLUDE+'void fixture() {}\n');patch_ui(tmp)
            self.assertEqual(path.read_text(),INCLUDE+'void fixture() {}\n')


if __name__=='__main__':unittest.main()
