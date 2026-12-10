"""Keep packaged Campaign adapters and validated hooks on the consumer path."""
from pathlib import Path
import re
import unittest
from package_resources import ROOT, resource_files, audit


class CampaignPackaging(unittest.TestCase):
    def test_packaged_inputs_cover_title_adapters_and_local_headers(self):
        files=set(resource_files())
        audit(files)
        needed={'campaign_ui.cpp','campaign_gameplay.cpp','campaign_input.cpp','campaign_guest_calls.h',
                'scripts/patch_campaign_gameplay.py','scripts/patch_campaign_progression.py',
                'scripts/patch_campaign_save.py','scripts/patch_campaign_ui.py','scripts/patch_campaign_scene.py',
                'scripts/patch_campaign_ai.py','scripts/patch_campaign_team.py'}
        for name in ('campaign_ui.cpp','campaign_gameplay.cpp','campaign_input.cpp','campaign_guest_calls.h'):
            for header in re.findall(r'^#include "([^"]+)"', (ROOT/name).read_text(),re.M):
                if header!='ppu_recomp.h':needed.add(header)
        self.assertFalse(needed-files,needed-files)
        consumer=(ROOT/'cmake/player-consumer/CMakeLists.txt').read_text()
        for source in ('campaign_ui.cpp','campaign_gameplay.cpp','campaign_input.cpp'):
            self.assertIn('${TB_PORT_ROOT}/'+source,consumer)
        self.assertIn('patch_campaign_*.py',consumer)

    def test_relocated_consumer_compiles_both_adapters(self):
        script=(ROOT/'scripts/verify_runtime_consumer.py').read_text()
        pack=(ROOT/'scripts/runtime_bundle.py').read_text()
        for source in ('campaign_ui.cpp','campaign_gameplay.cpp','campaign_input.cpp'):
            self.assertIn('"@BUNDLE@/src/'+source+'"',script)
            self.assertIn("'"+source+"'",pack)
        self.assertIn("'src/rpcn/'",pack)
        self.assertIn('campaign_guest_calls.h',pack)
        # Synthetic consumers cannot depend on named, purchased title symbols.
        guest=(ROOT/'campaign_guest_calls.h').read_text()
        self.assertIn('ps3_indirect_call_to(ctx,address)',guest)
        self.assertIn('#ifdef TB_CAMPAIGN_DIRECT_CALLS',guest)


if __name__=='__main__':unittest.main()
