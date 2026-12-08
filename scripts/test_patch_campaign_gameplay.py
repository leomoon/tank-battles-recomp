import tempfile
import unittest
from pathlib import Path
import patch_campaign_ui as ui
import patch_campaign_gameplay as game


class CampaignGameplayPatchTests(unittest.TestCase):
    def fixture(self):
        return (ui.INCLUDE + ui.SIGNATURE + game.START + '    return;\n}\n' +
                ui.ENTER_SIGNATURE + ui.LABEL + '    return;\n}\n' +
                ui.JOIN_SIGNATURE + game.HOST + ui.JOIN + '    return;\n}\n' +
                game.MATCH + ''.join(game.MATCH_ANCHORS) + '    return;\n}\n' +
                game.DESTROY + game.DESTROY_ANCHOR + '    return;\n}\n' +
                game.CONTROLLER + game.CONTROLLER_ANCHOR + '    return;\n}\n' +
                game.ROUND + game.ROUND_ANCHOR + game.BRIEFING_CONTENT + game.BRIEFING_SOURCE + game.ROUND_BRIEFING +
                'loc_0009E1E8:\n    return;\n}\n' +
                game.UPDATE + game.UPDATE_ANCHOR + '    return;\n}\n' +
                game.EXIT + game.EXIT_ANCHOR + '    return;\n}\n' +
                'void func_000A84C0(ppu_context* ctx) {\n' + game.FINISH +
                'loc_000A84F4:\n    return;\n}\n' +
                'void func_000AACD0(ppu_context* ctx) {\n' + game.BRIEFING_POLL +
                game.BRIEFING_INPUT + 'loc_000AB150:\n    return;\n}\n')

    def test_pipeline_is_idempotent_and_preserves_original_join(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_001.cpp'
            path.write_text(self.fixture())
            ui.patch_campaign_ui(directory)
            game.patch_campaign_gameplay(directory)
            source = path.read_text()
            self.assertIn(game.MATCH + game.MATCH_HOOK, source)
            self.assertIn('else func_000C4F50(ctx);', source)
            self.assertIn(game.CREATE_HOOK, source)
            self.assertIn(game.HOST_HOOK, source)
            self.assertIn(game.ROUND_BRIEFING_HOOK, source)
            self.assertIn(game.BRIEFING_SOURCE_HOOK, source)
            self.assertIn(game.BRIEFING_CONTENT_HOOK, source)
            for _ in range(2):
                ui.patch_campaign_ui(directory)
                game.patch_campaign_gameplay(directory)
                self.assertEqual(path.read_text(), source)

    def test_unknown_match_instructions_or_partial_hook_never_write(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_001.cpp'
            path.write_text(self.fixture())
            ui.patch_campaign_ui(directory)
            good = path.read_text()
            for source in (good.replace(game.MATCH_ANCHORS[0], ''),
                           good.replace(game.MATCH_ANCHORS[1], ''),
                           good + game.MATCH_DECL,
                           good.replace(ui.JOIN_HOOK, ''),
                           good + game.MATCH,
                           good.replace(game.HOST, ""),
                           good.replace(game.START, ""),
                           good.replace(game.DESTROY_ANCHOR, ""),
                           good.replace(game.CONTROLLER_ANCHOR, ""),
                           good + game.CONTROLLER_DECL,
                           good.replace(game.ROUND, ''),
                           good.replace(game.ROUND_ANCHOR, ''),
                           good.replace(game.ROUND_BRIEFING, ''),
                           good.replace(game.BRIEFING_SOURCE, ''),
                           good.replace(game.BRIEFING_CONTENT, ''),
                           good + game.BRIEFING_CONTENT_DECL,
                           good + game.BRIEFING_SOURCE_DECL,
                           good.replace('loc_0009E1E8:\n', ''),
                           good.replace(game.UPDATE_ANCHOR, ''),
                           good + game.UPDATE_DECL,
                           good.replace(game.EXIT_ANCHOR, ''),
                           good + game.EXIT_DECL,
                           good.replace(game.FINISH, ''),
                           good.replace(game.BRIEFING_POLL, ''),
                           good.replace(game.BRIEFING_INPUT, ''),
                           good + game.BRIEFING_DECL,
                           good.replace('loc_000A84F4:\n', ''),
                           good + game.START_DECL,
                           good + game.DESTROY_DECL):
                with self.subTest(source=source[-80:]):
                    path.write_text(source)
                    with self.assertRaises(ValueError):
                        game.patch_campaign_gameplay(directory)
                    self.assertEqual(path.read_text(), source)

    def test_game_free_fixture_has_no_campaign_gameplay_dependency(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'ppu_recomp_000.cpp'
            path.write_text(ui.INCLUDE + '// game-free fixture\n')
            game.patch_campaign_gameplay(directory)
            self.assertEqual(path.read_text(), ui.INCLUDE + '// game-free fixture\n')


if __name__ == '__main__':
    unittest.main()
