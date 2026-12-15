"""Compile capture hooks ON/OFF using synthetic geometry and shader words."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class GpuCaptureTests(unittest.TestCase):
    def test_module_bytes_and_armed_geometry(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp); (p/'burst').mkdir()
            source=p/'probe.cpp'
            source.write_text('''#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t; using VkShaderModule=uint64_t;
#include "sdk_overrides/flame_gpu_capture.inc"
int main(int argc,char**argv){
 u32 words[]={0x07230203,0x10000}; float vertices[]={1,2,3,4};u32 indices[]={0};
 tb_flame_module(words,2,123);
 tb_flame_draw(vertices,1,16,indices,1,7,3,123,124); // not armed
 FILE*f=fopen(argv[1],"w");fputs("burst",f);fclose(f);
 tb_flame_draw(vertices,1,16,indices,1,7,3,123,124);
}
''')
            for mode in (0,1):
                exe=p/f'probe-{mode}'
                subprocess.run(['c++','-std=c++17',f'-DTB_DEVELOPER_DIAGNOSTICS={mode}','-I'+str(ROOT),str(source),'-o',str(exe)],check=True)
                arm=p/'request'; arm.unlink(missing_ok=True)
                subprocess.run([str(exe),str(arm)],env=dict(os.environ,TB_FLAME_GPU_CAPTURE=str(p)),check=True)
                modules=list(p.glob('*.spv'));geometry=list((p/'burst').glob('*.vertices'))
                if mode:
                    self.assertEqual(len(modules),1);self.assertEqual(modules[0].stat().st_size,8)
                    self.assertEqual(len(geometry),1);self.assertEqual(geometry[0].stat().st_size,16)
                    self.assertIn('"pipeline":7',(p/'burst/draws.jsonl').read_text())
                else:self.assertEqual(modules+geometry,[])
