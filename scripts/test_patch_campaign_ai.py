import tempfile
import unittest
from pathlib import Path
import patch_campaign_ai as patch


class CampaignAiPatch(unittest.TestCase):
    def source(self):
        bodies=[]
        for name in patch.FUNCTIONS:
            anchors=''.join(before if before!=patch.SIGNATURES[name] else '' for before,_ in patch.substitutions(name))
            bodies.append(patch.SIGNATURES[name]+anchors+'    return;\n}\n')
        return patch.INCLUDE+''.join(bodies)

    def test_native_frame_layout_and_patch_are_idempotent(self):
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory)/'ppu_recomp_003.cpp';p.write_text(self.source())
            patch.patch_campaign_ai(directory);first=p.read_text()
            for name in patch.FUNCTIONS:
                for _,after in patch.substitutions(name):self.assertIn(after,first)
            self.assertNotIn('tb_campaign_raw_',first)
            patch.patch_campaign_ai(directory);self.assertEqual(first,p.read_text())

    def test_changed_layout_validates_all_files_before_writing(self):
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory)/'ppu_recomp_003.cpp'
            original=self.source().replace(patch.SIZE,'')
            p.write_text(original)
            with self.assertRaises(ValueError):patch.patch_campaign_ai(directory)
            self.assertEqual(original,p.read_text())

    def test_missing_or_duplicate_native_function_is_rejected(self):
        for duplicate in (False,True):
            with self.subTest(duplicate=duplicate),tempfile.TemporaryDirectory() as directory:
                p=Path(directory)/'ppu_recomp_003.cpp';source=self.source()
                p.write_text(source if duplicate else source.replace(patch.SIGNATURES['00162028'],'void changed() {\n'))
                if duplicate:(Path(directory)/'ppu_recomp_001.cpp').write_text(source)
                with self.assertRaises(ValueError):patch.patch_campaign_ai(directory)

    def test_raw_prototype_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory)/'ppu_recomp_003.cpp';p.write_text(self.source()+'// tb_campaign_raw_input_probe\n')
            with self.assertRaises(ValueError):patch.patch_campaign_ai(directory)

    def test_synthetic_consumer_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory)/'ppu_recomp_000.cpp';p.write_text('// synthetic\n')
            patch.patch_campaign_ai(directory);self.assertEqual('// synthetic\n',p.read_text())
