import tempfile
import unittest
from pathlib import Path
import patch_campaign_team as patch


class CampaignTeamPatch(unittest.TestCase):
    def source(self):
        return patch.INCLUDE + patch.FUNCTION + patch.ANCHOR + ''.join(patch.CHECKS) + '}\n'

    def test_only_elimination_branch_changes_and_repeated_patch_is_stable(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory) / 'ppu_recomp_000.cpp'
            p.write_text(self.source())
            patch.patch_campaign_team(directory)
            changed = p.read_text()
            self.assertIn(patch.ANCHOR + patch.HOOK, changed)
            for instruction in patch.CHECKS:
                self.assertIn(instruction, changed)
            patch.patch_campaign_team(directory)
            self.assertEqual(changed, p.read_text())

    def test_unexpected_layout_does_not_write(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory) / 'ppu_recomp_000.cpp'
            original = self.source().replace(patch.CHECKS[-1], '')
            p.write_text(original)
            with self.assertRaises(ValueError):
                patch.patch_campaign_team(directory)
            self.assertEqual(original, p.read_text())

    def test_synthetic_player_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory) / 'ppu_recomp_000.cpp'
            p.write_text('// synthetic\n')
            patch.patch_campaign_team(directory)
            self.assertEqual('// synthetic\n', p.read_text())
