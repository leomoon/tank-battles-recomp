import tempfile
import unittest
from pathlib import Path
import patch_campaign_progression as patch


class CampaignProgressionPatchTests(unittest.TestCase):
    def fixture(self):
        return (patch.INCLUDE + patch.SIGNATURE + patch.PAUSE + patch.POLL + patch.CONTINUE +
                patch.LOAD + 'loc_000AB150:\n    return;\n}\n')

    def test_native_results_and_loading_gates_are_idempotent(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_001.cpp'
            path.write_text(self.fixture())
            patch.patch_campaign_progression(directory)
            expected = path.read_text()
            for hook in (patch.POLL_HOOK, patch.CONTINUE_HOOK, patch.LOAD_HOOK, patch.PAUSE_HOOK):
                self.assertIn(hook, expected)
            patch.patch_campaign_progression(directory)
            self.assertEqual(path.read_text(), expected)

    def test_unknown_or_partial_progression_layout_never_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_001.cpp'
            original = self.fixture()
            for anchor in (patch.POLL, patch.CONTINUE, patch.LOAD, patch.PAUSE, 'loc_000AB150:\n'):
                bad = original.replace(anchor, '')
                path.write_text(bad)
                with self.assertRaises(ValueError):
                    patch.patch_campaign_progression(directory)
                self.assertEqual(path.read_text(), bad)
            path.write_text(original + patch.DECLS)
            with self.assertRaises(ValueError):
                patch.patch_campaign_progression(directory)
            self.assertEqual(path.read_text(), original + patch.DECLS)

    def test_game_free_fixture_has_no_progression_hooks(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_000.cpp'
            path.write_text(patch.INCLUDE + '// no title\n')
            patch.patch_campaign_progression(directory)
            self.assertEqual(path.read_text(), patch.INCLUDE + '// no title\n')


if __name__ == '__main__':
    unittest.main()
