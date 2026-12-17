from pathlib import Path
import subprocess
import tempfile
import unittest
from patch_campaign_ui import INCLUDE,ADAPTER,NAMES,SIGNATURES,changes,patch_ui


class CampaignUiPatchTests(unittest.TestCase):
    def source(self):
        return INCLUDE+''.join(SIGNATURES[n]+''.join(before for before,_ in changes(n) if before!=SIGNATURES[n])+'}\n' for n in NAMES)
    def test_native_boundaries_and_idempotence(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'ppu_recomp_000.cpp';path.write_text(self.source());patch_ui(tmp)
            once=path.read_text();patch_ui(tmp);self.assertEqual(path.read_text(),once)
            self.assertEqual(once.count(ADAPTER),1)
            for name in NAMES:
                for _,after in changes(name):self.assertIn(after,once)
    def test_failed_anchor_is_atomic(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'ppu_recomp_000.cpp';source=self.source().replace('0x000B4C50','0x000B4C54');path.write_text(source)
            with self.assertRaises(ValueError):patch_ui(tmp)
            self.assertEqual(path.read_text(),source)
    def test_shared_mission_close_uses_mission_animation(self):
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp);path=out/'ppu_recomp_000.cpp'
            path.write_text(self.source());patch_ui(out)
            # Execute the patched title instructions with distinct mission and
            # chapter-summary animation pointers. Offline keeps its native path.
            lines=path.read_text().split('loc_000AC454:\n',1)[1].splitlines()[:2]
            body='\n'.join(lines)
            fixture=out/'close.cpp'
            fixture.write_text('''#include <cassert>
#include <cstdint>
struct Context {uint64_t gpr[32]{};};
static bool shared=false;
int tb_campaign_shared_flow(){return shared;}
uint32_t vm_read32(uint64_t at){
 if(at==0xae26e0-0x48c0)return 0x111111; // TransitionOut
 assert(at==0xae26e0-0x48c4);return 0x222222; // TransitionOut2
}
void close_animation(Context* ctx){
'''+body+'''
}
int main(){
 Context ctx;ctx.gpr[1]=0x20000;ctx.gpr[2]=0xae26e0;
 close_animation(&ctx);assert(ctx.gpr[4]==0x222222);
 shared=true;close_animation(&ctx);assert(ctx.gpr[4]==0x111111);
 assert(ctx.gpr[21]==0x2024c);
}
''')
            binary=out/'close'
            subprocess.run(['c++','-std=c++17',str(fixture),'-o',str(binary)],check=True)
            subprocess.run([str(binary)],check=True)
    def test_partial_title_rejected_and_game_free_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'ppu_recomp_000.cpp';path.write_text(INCLUDE+SIGNATURES[NAMES[0]]+'}\n')
            with self.assertRaises(ValueError):patch_ui(tmp)
            path.write_text(INCLUDE+'void fixture() {}\n');patch_ui(tmp)
            self.assertEqual(path.read_text(),INCLUDE+'void fixture() {}\n')


if __name__=='__main__':unittest.main()
