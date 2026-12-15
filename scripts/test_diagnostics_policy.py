"""Compile the shared C/C++ diagnostics environment contract in both modes."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

class DiagnosticsPolicyTests(unittest.TestCase):
    def test_environment_contract(self):
        source = r'''
#include "diagnostics_policy.h"
#include <assert.h>
#if TB_DEVELOPER_DIAGNOSTICS != EXPECTED_DIAGNOSTICS
#error Unexpected diagnostics default or explicit policy
#endif
int main(void) {
 const char* traces[]={"TB_FLAME_GPU_CAPTURE","TB_DIAGNOSTIC_FLAMETHROWER","TB_CAMPAIGN_TRACE","TB_GPU_TIMING","TB_FRAME_BUDGET","TB_PACING_TRACE",
 "TB_RSX_TRACE","PS3_HLE_TRACE","SPURS_TRACE","TB_VK_ASYNC","TB_RAW_SPU_IDLE"};
 for(unsigned i=0;i<sizeof(traces)/sizeof(traces[0]);++i) {
  assert(tb_diagnostic_environment(traces[i]));
  assert((tb_runtime_getenv(traces[i]) != NULL) == TB_DEVELOPER_DIAGNOSTICS);
 }
 const char* required[]={"TB_RENDER_SCALE","TB_FXAA","TB_FPS_OVERLAY",
 "TB_EXECUTION_MODE","TB_PAD_BACKEND","PS3_HDD0_ROOT","TB_LOG_DIR"};
 for(unsigned i=0;i<sizeof(required)/sizeof(required[0]);++i) {
  assert(!tb_diagnostic_environment(required[i]));
  assert(tb_runtime_getenv(required[i]));
 }
 return 0;
}'''
        env = dict(os.environ)
        for name in ('TB_FLAME_GPU_CAPTURE','TB_DIAGNOSTIC_FLAMETHROWER','TB_CAMPAIGN_TRACE','TB_GPU_TIMING','TB_FRAME_BUDGET','TB_PACING_TRACE','TB_RSX_TRACE',
                     'PS3_HLE_TRACE','SPURS_TRACE','TB_VK_ASYNC','TB_RAW_SPU_IDLE',
                     'TB_RENDER_SCALE','TB_FXAA','TB_FPS_OVERLAY','TB_EXECUTION_MODE',
                     'TB_PAD_BACKEND','PS3_HDD0_ROOT','TB_LOG_DIR'):
            env[name] = '0'
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/'policy.c'
            path.write_text(source)
            for compiler in ('cc','c++'):
                for mode in (None,0,1):
                    exe = Path(tmp)/f'policy-{compiler}-{mode}'
                    options=[] if mode is None else [f'-DTB_DEVELOPER_DIAGNOSTICS={mode}']
                    subprocess.run([compiler, '-O2', '-I'+str(ROOT),
                                    f'-DEXPECTED_DIAGNOSTICS={mode or 0}', *options, str(path),
                                    '-o', str(exe)], check=True)
                    subprocess.run([str(exe)], env=env, check=True, timeout=5)
