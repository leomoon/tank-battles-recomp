import tempfile
import unittest
from pathlib import Path
from patch_campaign_ui import DECLARATION, HOOK, INCLUDE, SIGNATURE, ENTER_SIGNATURE, LABEL, JOIN_SIGNATURE, JOIN, patch_campaign_ui

CONSTRUCTOR = ENTER_SIGNATURE + LABEL + "    return;\n}\n" + JOIN_SIGNATURE + JOIN + "    return;\n}\n"


class CampaignUiPatchTests(unittest.TestCase):
    def test_exact_anchor_and_idempotence(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_001.cpp'
            path.write_text(INCLUDE + SIGNATURE + '    return;\n}\n' + CONSTRUCTOR)
            patch_campaign_ui(directory)
            first = path.read_text()
            self.assertEqual(first.count(DECLARATION), 1)
            self.assertIn(SIGNATURE + HOOK, first)
            patch_campaign_ui(directory)
            self.assertEqual(path.read_text(), first)

    def test_bad_or_ambiguous_layout_never_writes(self):
        for source in (INCLUDE + SIGNATURE.replace('PPU_MM_SNAP', 'changed'),
                       INCLUDE + SIGNATURE + SIGNATURE,
                       INCLUDE + DECLARATION + SIGNATURE,
                       SIGNATURE):
            with self.subTest(source=source), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / 'ppu_recomp_001.cpp'
                source += CONSTRUCTOR
                path.write_text(source)
                with self.assertRaises(ValueError):
                    patch_campaign_ui(directory)
                self.assertEqual(path.read_text(), source)
        with tempfile.TemporaryDirectory() as directory:
            for n in (1, 2):
                (Path(directory) / f'ppu_recomp_{n:03d}.cpp').write_text(INCLUDE + SIGNATURE)
            with self.assertRaises(ValueError):
                patch_campaign_ui(directory)

    def test_game_free_fixture_is_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_000.cpp'
            path.write_text(INCLUDE + '// game-free fixture\n')
            patch_campaign_ui(directory)
            self.assertEqual(path.read_text(), INCLUDE + '// game-free fixture\n')


if __name__ == '__main__':
    unittest.main()
