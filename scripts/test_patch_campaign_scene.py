import tempfile
import unittest
from pathlib import Path
import patch_campaign_scene as patch

class CampaignScenePatch(unittest.TestCase):
    def test_native_transition_is_guarded_once(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'ppu_recomp_002.cpp'
            p.write_text(patch.INCLUDE+patch.SIGNATURE+patch.ANCHOR+'    return;\n}\n')
            patch.patch_campaign_scene(d);s=p.read_text()
            self.assertIn(patch.SIGNATURE+patch.HOOK,s)
            patch.patch_campaign_scene(d);self.assertEqual(p.read_text(),s)
    def test_partial_or_changed_title_is_rejected_without_writes(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'ppu_recomp_002.cpp'
            for s in (patch.INCLUDE+patch.SIGNATURE+'    return;\n}\n',patch.INCLUDE+patch.DECL+patch.SIGNATURE+patch.ANCHOR+'    return;\n}\n'):
                p.write_text(s)
                with self.assertRaises(ValueError):patch.patch_campaign_scene(d)
                self.assertEqual(p.read_text(),s)
    def test_synthetic_title_is_unchanged(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'ppu_recomp_000.cpp';p.write_text(patch.INCLUDE)
            patch.patch_campaign_scene(d);self.assertEqual(p.read_text(),patch.INCLUDE)

if __name__=='__main__':unittest.main()
