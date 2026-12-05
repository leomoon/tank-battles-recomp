"""Check production buffering, inherited selector removal and preserved logs."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
class ProductionSessionTests(unittest.TestCase):
    def test_session_policy(self):
        code=r'''
#include "player_session.h"
#include "diagnostics_policy.h"
#include <cassert>
#include <cstdio>
int main(int argc,char**) {
 tb_player_session_begin();
 assert((getenv("TB_GPU_TIMING") != nullptr)==TB_DEVELOPER_DIAGNOSTICS);
 assert((getenv("SPURS_TRACE") != nullptr)==TB_DEVELOPER_DIAGNOSTICS);
 assert((getenv("PS3_TPROF") != nullptr)==TB_DEVELOPER_DIAGNOSTICS);
 assert((getenv("PPU_RETWATCH") != nullptr)==TB_DEVELOPER_DIAGNOSTICS);
 assert(getenv("TB_RENDER_SCALE"));
 puts("startup configuration");fflush(stdout);
 fprintf(stderr,"actionable failure detail\n");
 puts("normal shutdown");
 return argc>1?3:0;
}'''
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp);src=out/'test.cpp';src.write_text(code)
            for mode in (0,1):
                exe=out/f'test{mode}'
                subprocess.run(['c++','-std=c++20','-O2',f'-DTB_DEVELOPER_DIAGNOSTICS={mode}',
                    '-I'+str(ROOT),str(src),str(ROOT/'player_session.cpp'),'-o',str(exe)],check=True)
                for failure in (False,True):
                    logs=out/f'logs{mode}-{failure}'
                    env=dict(os.environ,TB_LOG_DIR=str(logs),TB_GPU_TIMING='0',SPURS_TRACE='1',PS3_TPROF='unused',PPU_RETWATCH='1',TB_RENDER_SCALE='100')
                    for key in ('TB_LOG_CONSOLE','TB_SESSION_CAPTURED','TB_EXECUTION_PROBE','TB_DIAGNOSTIC_STALL'):
                        env.pop(key,None)
                    result=subprocess.run([str(exe),*(['fail'] if failure else [])],env=env,capture_output=True,text=True,timeout=5)
                    self.assertEqual(result.returncode,3 if failure else 0,result.stderr)
                    content=next(logs.glob('session-*.log')).read_text()
                    for message in ('startup configuration','actionable failure detail','normal shutdown'):
                        self.assertIn(message,content)
