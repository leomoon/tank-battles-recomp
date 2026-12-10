"""Verify observation hooks fail atomically and disappear in production."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from patch_campaign_trace import ANCHORS,ENTRIES,INCLUDE,patch_trace

ROOT=Path(__file__).resolve().parents[1]


class CampaignTracePatchTests(unittest.TestCase):
    def test_partial_title_is_rejected_without_writes(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp'
            source=INCLUDE+'void func_0009D704(ppu_context* ctx) {\n    PPU_MM_SNAP\n}\n'
            p.write_text(source)
            with self.assertRaisesRegex(ValueError,'Missing'):patch_trace(tmp)
            self.assertEqual(p.read_text(),source)
    def test_complete_patch_is_idempotent_and_failed_anchor_is_atomic(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp'
            source=INCLUDE
            for name in sorted(set(ENTRIES)|set(ANCHORS)):
                source+=f'void func_{name}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n'
                source+=''.join(anchor for anchor,_,_ in ANCHORS.get(name,[]))+'}\n'
            p.write_text(source.replace('0x00049150','0x00049154'))
            before=p.read_text()
            with self.assertRaisesRegex(ValueError,'instructions'):patch_trace(tmp)
            self.assertEqual(p.read_text(),before)
            p.write_text(source);patch_trace(tmp);once=p.read_text();patch_trace(tmp)
            self.assertEqual(p.read_text(),once)
            self.assertIn('TB_CAMPAIGN_TRACE(ctx, 2',once)
    def test_production_macro_evaluates_no_arguments_and_links_no_observer(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'main.cpp';exe=Path(tmp)/'check'
            p.write_text('#include "campaign_trace.h"\nint main(){int changed=0;TB_CAMPAIGN_TRACE(++changed,++changed,++changed);TB_CAMPAIGN_TRACE_BIND(++changed,++changed);TB_CAMPAIGN_TRACE_FLUSH(++changed);return changed;}\n')
            subprocess.run(['c++','-std=c++20','-DTB_DEVELOPER_DIAGNOSTICS=0','-I'+str(ROOT),str(p),str(ROOT/'campaign_trace.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True)
    def test_game_free_lift_is_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'ppu_recomp_000.cpp';p.write_text(INCLUDE+'void synthetic() {}\n')
            patch_trace(tmp);self.assertEqual(p.read_text(),INCLUDE+'void synthetic() {}\n')


if __name__=='__main__':unittest.main()
