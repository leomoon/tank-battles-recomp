"""Validate diagnostic hook placement without shipping title translations."""
from pathlib import Path
import tempfile
import unittest
from patch_flamethrower_diagnostic import INCLUDE, ADAPTER, SIGNATURE, ANCHORS, HOOK, NAMES, SIGNATURES, RULES, FIRE_HOOK, RESET, patch_flamethrower

class FlamethrowerPatchTests(unittest.TestCase):
    def source(self):
        return INCLUDE+''.join(SIGNATURES[n]+''.join(a for a,_ in RULES[n])+'}\n' for n in NAMES)
    def test_placement_and_idempotence(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_001.cpp';p.write_text(self.source())
            patch_flamethrower(tmp);first=p.read_bytes();patch_flamethrower(tmp)
            self.assertEqual(first,p.read_bytes())
            self.assertEqual(p.read_text().count(ADAPTER),1)
            self.assertIn(HOOK+ANCHORS[0],p.read_text())
            self.assertLess(p.read_text().index(HOOK),p.read_text().index(ANCHORS[0]))
            self.assertIn(FIRE_HOOK,p.read_text())
            self.assertIn(RESET(1),p.read_text());self.assertIn(RESET(2),p.read_text())
    def test_changed_or_ambiguous_boundary_is_atomic(self):
        for kind in ('changed','duplicate'):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as tmp:
                p=Path(tmp)/'ppu_recomp_001.cpp'
                text=self.source().replace('-0x490','-0x480') if kind=='changed' else self.source()
                p.write_text(text)
                if kind=='duplicate':(Path(tmp)/'ppu_recomp_002.cpp').write_text(text)
                with self.assertRaises(ValueError):patch_flamethrower(tmp)
                self.assertEqual(p.read_text(),text)
    def test_late_failure_does_not_patch_other_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            original={}
            for i,n in enumerate(NAMES):
                p=Path(tmp)/f'ppu_recomp_{i:03}.cpp'
                text=INCLUDE+SIGNATURES[n]+''.join(a for a,_ in RULES[n])+'}\n'
                if n==NAMES[-1]:text=text.replace('-0xC0','-0xD0')
                p.write_text(text);original[p]=text
            with self.assertRaises(ValueError):patch_flamethrower(tmp)
            for p,text in original.items():self.assertEqual(p.read_text(),text)
    def test_unrelated_fixture_is_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(INCLUDE+'void fixture() {}\n')
            old=p.read_bytes();patch_flamethrower(tmp);self.assertEqual(old,p.read_bytes())

if __name__=='__main__':unittest.main()
