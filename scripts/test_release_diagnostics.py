"""Production diagnostic entry points must remain inert under inherited tracing."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class ReleaseDiagnosticsTests(unittest.TestCase):
    def test_production_entry_points_are_inert(self):
        code=r'''
#include "execution_policy_api.h"
#include "frame_budget.h"
#include <cassert>
int main() {
 tb_frame_budget_init();
 assert(!tb_frame_budget_on() && !tb_frame_budget_now());
 assert(!tb_render_clock(0));
 for(int i=0;i<10000;++i) {
  tb_render_finish(0,1);tb_render_frame();tb_gameplay_event(0,i);
  tb_frame_event(0,1,2,3,4);tb_scanout_sample(1,2,3);
  tb_frame_order(0,0,i,i);tb_frame_history(nullptr,1280,720,i);
  tb_resource_read(-1,0,nullptr,1,0);tb_resource_hle(1);tb_input_sample(0,0,1);
  tb_vulkan_event(2,1,2,3);tb_frame_budget_mark(1,2,3);tb_frame_budget_count(1,1);
 }
 tank_battles_vulkan_report();
}'''
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp);src=out/'test.cpp';src.write_text(code)
            exe=out/'test'
            sources=['rendering_profile.cpp','frame_history.cpp','resource_diagnostics.cpp',
                     'vulkan_diagnostics.cpp','frame_budget.cpp']
            subprocess.run(['c++','-std=c++20','-O2','-DTB_DEVELOPER_DIAGNOSTICS=0',
                '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                '-I'+str(ROOT),
                '-I'+str(ROOT/'external/ps3recomp/include'),
                '-I'+str(ROOT/'external/ps3recomp/runtime/ppu'),
                str(src),*[str(ROOT/p) for p in sources],'-pthread','-o',str(exe)],check=True)
            env=dict(os.environ)
            for name in ['TB_FRAME_BUDGET','TB_RENDER_PROFILE','TB_GAMEPLAY_TIMING',
                         'TB_FRAME_HISTORY','TB_FRAME_ORDER_TRACE','TB_RESOURCE_TRACE','TB_INPUT_TRACE']:
                env[name]=str(out/'capture')
            result=subprocess.run([str(exe)],env=env,check=True,capture_output=True,text=True,timeout=10)
            self.assertIn('disabled in production',result.stderr)
            self.assertNotIn('[vulkan-event]',result.stderr)
            self.assertFalse((out/'capture').exists())
