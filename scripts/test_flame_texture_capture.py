"""Scene-armed byte changes and alpha preservation using synthetic pixels."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class TextureCaptureTests(unittest.TestCase):
    def test_scene_arming_and_reused_address(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)
            (p/'first').mkdir(); (p/'second').mkdir()
            source=p/'probe.cpp'
            source.write_text(r'''
#include <cstdint>
#include <cstdio>
extern "C" void tb_rsx_texture_capture(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,const void*,uint32_t,const void*,uint32_t,uint32_t);
int main(int argc,char**argv) {
 uint8_t rgba[]={10,20,30,40};
 auto capture=[&](){tb_rsx_texture_capture(0,123,0x85,1,1,4,rgba,4,rgba,4,1);};
 capture(); // No arm file: startup must not consume the limit.
 FILE*f=fopen(argv[1],"w");fputs("first",f);fclose(f);
 capture();capture();rgba[3]=99;capture(); // Same address, new alpha.
 f=fopen(argv[1],"w");fputs("second",f);fclose(f);capture();
}
''')
            for mode in (0,1):
                exe=p/f'probe-{mode}'
                subprocess.run(['c++','-std=c++17',f'-DTB_DEVELOPER_DIAGNOSTICS={mode}','-I'+str(ROOT),str(source),str(ROOT/'rsx_texture_diagnostics.cpp'),'-o',str(exe)],check=True)
                arm=p/'request'; arm.unlink(missing_ok=True)
                subprocess.run([str(exe),str(arm)],env=dict(os.environ,TB_RSX_TEXTURE_CAPTURE=str(p),TB_RSX_TEXTURE_CAPTURE_ARM=str(arm)),check=True)
                files=sorted((p/'first').glob('*.rgba'))
                if mode:
                    self.assertEqual([f.read_bytes() for f in files],[bytes([10,20,30,40]),bytes([10,20,30,99])])
                    self.assertEqual(len(list((p/'second').glob('*.rgba'))),1)
                else:
                    self.assertEqual(files,[])
