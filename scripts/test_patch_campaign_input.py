from pathlib import Path
import tempfile
import unittest
from patch_campaign_input import INCLUDE,SIGNATURES,NAMES,changes,patch_input
import patch_campaign_trace as trace


class CampaignInputPatchTests(unittest.TestCase):
    def source(self):
        source=INCLUDE
        for n in NAMES:
            source+=SIGNATURES[n]+''.join(a for a,_ in changes(n) if a!=SIGNATURES[n])+'}\n'
        return source
    def test_idempotent_and_complete(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(self.source());patch_input(tmp);once=p.read_text();patch_input(tmp)
            self.assertEqual(once,p.read_text())
            for n in NAMES:
                for _,after in changes(n):self.assertIn(after,once)
    def test_failed_anchor_does_not_write_any_source(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';s=self.source().replace('0x00173200','0x00173204');p.write_text(s)
            with self.assertRaises(ValueError):patch_input(tmp)
            self.assertEqual(p.read_text(),s)
    def test_partial_title_is_rejected_and_synthetic_is_untouched(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(INCLUDE+SIGNATURES[NAMES[0]]+'}\n')
            with self.assertRaises(ValueError):patch_input(tmp)
            p.write_text(INCLUDE+'void fixture() {}\n');patch_input(tmp)
            self.assertEqual(p.read_text(),INCLUDE+'void fixture() {}\n')
    def test_input_and_observation_hooks_compose_on_reconfigure(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';source=INCLUDE
            for n in sorted(set(NAMES)|set(trace.ENTRIES)|set(trace.ANCHORS)):
                sig=f'void func_{n}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n';source+=sig
                originals=[a for a,_ in changes(n) if a!=sig] if n in NAMES else []
                originals += [a for a,_,_ in trace.ANCHORS.get(n,[]) if a not in originals]
                source+=''.join(originals)+'}\n'
            p.write_text(source);trace.patch_trace(tmp);patch_input(tmp);once=p.read_text()
            trace.patch_trace(tmp);patch_input(tmp);self.assertEqual(p.read_text(),once)


if __name__=='__main__':unittest.main()
