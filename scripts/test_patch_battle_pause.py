"""Validate Battle pause hooks without distributing lifted title code."""
from pathlib import Path
import tempfile
import unittest
from patch_battle_pause import INCLUDE,ADAPTER,NAMES,SIGNATURES,changes,patch_battle_pause
class BattlePausePatchTests(unittest.TestCase):
    def source(self):
        return INCLUDE+''.join(SIGNATURES[n]+''.join(before for before,_ in changes(n) if before!=SIGNATURES[n])+'}\n' for n in NAMES)
    def test_boundaries_and_idempotence(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(self.source());patch_battle_pause(tmp)
            once=p.read_bytes();patch_battle_pause(tmp);self.assertEqual(p.read_bytes(),once)
            text=p.read_text();self.assertEqual(text.count(ADAPTER),1)
            self.assertIn('if (!tb_battle_pause_admit(ctx)) goto loc_00170F70;',text)
            self.assertIn('!tb_battle_pause_scheduler_continue(ctx)',text)
            self.assertNotIn('tb_campaign_native_admit(ctx)',text) # Packet reception is untouched.
    def test_atomic_rejection(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';original=self.source().replace('loc_00171208:', 'loc_00171209:');p.write_text(original)
            with self.assertRaises(ValueError):patch_battle_pause(tmp)
            self.assertEqual(p.read_text(),original)
    def test_partial_and_ambiguous_title_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(INCLUDE+SIGNATURES[NAMES[0]]+'}\n')
            with self.assertRaises(ValueError):patch_battle_pause(tmp)
            p.write_text(self.source());(Path(tmp)/'ppu_recomp_001.cpp').write_text(p.read_text())
            with self.assertRaises(ValueError):patch_battle_pause(tmp)
    def test_game_free_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(INCLUDE+'void fixture() {}\n');once=p.read_bytes();patch_battle_pause(tmp)
            self.assertEqual(p.read_bytes(),once)
if __name__=='__main__':unittest.main()
