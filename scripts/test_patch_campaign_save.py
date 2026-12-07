import tempfile
import unittest
from pathlib import Path
import patch_campaign_save as patch


class CampaignSavePatchTests(unittest.TestCase):
    def fixture(self):
        return (patch.INCLUDE + patch.SIGNATURE + patch.ANCHOR + patch.COPY + '    return;\n}\n' +
                patch.CLEANUP + patch.CLEANUP_ANCHOR + '    return;\n}\n')

    def test_both_native_save_copies_are_guarded_once(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_000.cpp'
            path.write_text(self.fixture())
            patch.patch_campaign_save(directory)
            expected = path.read_text()
            self.assertIn(patch.HOOK, expected)
            patch.patch_campaign_save(directory)
            self.assertEqual(path.read_text(), expected)

    def test_unknown_save_layout_and_partial_hook_never_write(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_000.cpp'
            for source in (self.fixture().replace(patch.COPY, ''),
                           self.fixture().replace(patch.ANCHOR, ''),
                           self.fixture().replace(patch.CLEANUP_ANCHOR, ''),
                           self.fixture() + patch.DECL):
                path.write_text(source)
                with self.assertRaises(ValueError):
                    patch.patch_campaign_save(directory)
                self.assertEqual(path.read_text(), source)

    def test_game_free_fixture_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_000.cpp'
            path.write_text(patch.INCLUDE)
            patch.patch_campaign_save(directory)
            self.assertEqual(path.read_text(), patch.INCLUDE)


if __name__ == '__main__':
    unittest.main()
