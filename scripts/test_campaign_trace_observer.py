"""Exercise the real observer with an inert, bounded guest-memory fixture."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


class CampaignObserverTests(unittest.TestCase):
    def test_recording_is_read_only_bounded_and_survives_retry(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            (root/'ppu_recomp.h').write_text('''#pragma once
#include <cstdint>
struct ppu_context {uint64_t gpr[32]{};double fpr[32]{};uint64_t lr=0;};
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;
uint8_t vm_read8(uint64_t);
uint32_t vm_read32(uint64_t);
''')
            (root/'main.cpp').write_text('''#include "ppu_recomp.h"
#include "campaign_trace.h"
#include <cstdlib>
#include <cstring>
#include <vector>
uint8_t* vm_base;
uint32_t ppu_vm_size=0xc00000;
uint8_t vm_read8(uint64_t p){if(p>=ppu_vm_size)std::abort();return vm_base[p];}
uint32_t vm_read32(uint64_t p){if(p+4>ppu_vm_size)std::abort();return (uint32_t(vm_base[p])<<24)|(uint32_t(vm_base[p+1])<<16)|(uint32_t(vm_base[p+2])<<8)|vm_base[p+3];}
void put(uint32_t p,uint32_t value){for(unsigned i=0;i<4;++i)vm_base[p+i]=uint8_t(value>>(24-i*8));}
int main(){
 std::vector<uint8_t> memory(ppu_vm_size);vm_base=memory.data();
 put(0xaf1b38,0x10000);put(0x10028,1);
 put(0x20030,1);put(0x30020,77);memory[0x30048]=7;
 put(0x20004,0x3f800000);put(0x3002c,0xbf800000);
 put(0x20074,0x70000);put(0x70004,0x3f000000);put(0x20040,0xbe800000);
 put(0x5002c,88);memory[0x5000e]=0x21;put(0x500ac,0x12345678);
 put(0x50088,0x11112222);put(0x5008c,0x33334444);
 put(0x60920,4);put(0x601ac,0x3f800000);
 put(0x60000,0xa763d0);put(0x60338,3);put(0x6032c,0x90000);put(0x90018,0x3f000000);put(0x9000c,0x91000);put(0x91000,0xa80904);
 put(0x91024,0x3f800000);put(0x91028,0x3f000000);put(0x9102c,0x3f800000);
 put(0x80004,0x80100);put(0x80114,0x7a9e4);
 const auto original=memory;
 ppu_context ctx;ctx.fpr[1]=0.125;
 tb_campaign_trace(&ctx,12,0);
 for(unsigned i=0;i<20000;++i){tb_campaign_trace(&ctx,1,0);ctx.fpr[1]=9;tb_campaign_trace(&ctx,2,0);ctx.fpr[1]=0.125;}
 tb_campaign_trace(&ctx,12,0);
 tb_campaign_trace(&ctx,1,0);ctx.fpr[1]=9;tb_campaign_trace(&ctx,2,0);
 tb_campaign_trace_bind(0x123456789ull,42);
 tb_campaign_trace(&ctx,12,0);
 tb_campaign_trace(&ctx,4,0x50000);
 tb_campaign_trace(&ctx,7,0x60000);
 ctx.lr=0x4ce04;ctx.gpr[6]=1;ctx.fpr[1]=0.25;ctx.fpr[2]=0.75;
 tb_campaign_trace(&ctx,22,0);
 ctx.lr=0x34950;ctx.gpr[4]=1;ctx.gpr[1]=0x80000;tb_campaign_trace(&ctx,23,0);
 ctx.gpr[30]=0x30000;ctx.gpr[29]=0x3002c;tb_campaign_trace(&ctx,6,0x20000);
 tb_campaign_trace(&ctx,5,0x20000);tb_campaign_trace(&ctx,24,0x20000);
 tb_campaign_trace(&ctx,14,0x40000);tb_campaign_trace(&ctx,15,0x40000);
 tb_campaign_trace(&ctx,16,0x40000);tb_campaign_trace(&ctx,18,0x40000);
 tb_campaign_trace(&ctx,14,0x40000);
 tb_campaign_trace(&ctx,26,0x65000);
 tb_campaign_trace(&ctx,14,0x60000);tb_campaign_trace(&ctx,15,0x60000);
 tb_campaign_trace(&ctx,26,0x60000);tb_campaign_trace(&ctx,23,0);
 ctx.fpr[1]=0.125;tb_campaign_trace(&ctx,1,0);ctx.fpr[1]=9;tb_campaign_trace(&ctx,2,0);
 ctx.gpr[4]=2;ctx.gpr[5]=7;ctx.gpr[6]=8;ctx.gpr[7]=9;ctx.lr=0x3fce4;
 tb_campaign_trace(&ctx,28,0x60000);tb_campaign_trace(&ctx,23,0);
 tb_campaign_trace(&ctx,28,0); // Invalid object must neither read nor rebind.
 ctx.gpr[4]=123456;ctx.lr=0x123450;tb_campaign_trace(&ctx,29,0x91000);
 tb_campaign_trace(&ctx,29,0);tb_campaign_trace(&ctx,29,0x90000);
 tb_campaign_trace_flush(1);tb_campaign_trace(&ctx,99,0);
 return original==memory?0:1;
}
''')
            exe=root/'observer'
            subprocess.run(['c++','-std=c++20','-pthread','-DTB_DEVELOPER_DIAGNOSTICS=1',
                            '-I'+str(root),'-I'+str(ROOT),str(root/'main.cpp'),
                            str(ROOT/'campaign_trace.cpp'),'-o',str(exe)],check=True,capture_output=True)
            path=root/'trace.jsonl';env=dict(os.environ,TB_CAMPAIGN_TRACE=str(path))
            subprocess.run([str(exe)],env=env,check=True,timeout=10)
            rows=[json.loads(line) for line in path.read_text().splitlines()]
            self.assertEqual(rows[0]['capacity'],32768)
            self.assertGreater(rows[0]['overwritten'],0)
            self.assertEqual(len(rows)-1,32768)
            self.assertEqual(rows[-1]['attempt'],42)
            self.assertEqual(rows[-1]['tick'],1)
            completed=next(row for row in reversed(rows[1:]) if row['kind']==2)
            self.assertEqual(completed['words'][0],0x3e000000)
            self.assertEqual([r['serial'] for r in rows[1:]],list(range(rows[1]['serial'],rows[-1]['serial']+1)))
            self.assertFalse(rows[0]['complete'])
            self.assertEqual(rows[0]['session'],0x123456789)
            self.assertEqual(rows[-1]['session'],0x123456789)
            self.assertEqual(completed['frame'],77)
            self.assertEqual(completed['network_frame'],88)
            batch=next(row for row in rows[1:] if row['kind']==4)
            tank=next(row for row in rows[1:] if row['kind']==7)
            self.assertEqual((tank['slot'],tank['words'][17]),(4,0x3f800000))
            self.assertEqual(batch['frame'],88)
            self.assertEqual(batch['tick'],1)
            self.assertEqual(batch['words'][45],0x12345678)
            self.assertFalse(any(row['kind']==99 for row in rows[1:]))
            playback=[row for row in rows[1:] if row['kind']==29]
            self.assertEqual(len(playback),1)
            self.assertGreater(playback[0]['slot'],0)
            self.assertEqual(playback[0]['words'][14:18],[0xa80904,123456,0x3f800000,0x3f000000])
            self.assertEqual(playback[0]['caller'],0x123450)
            self.assertNotIn(0x91000,playback[0]['words'])
            admitted=next(row for row in reversed(rows[1:]) if row['kind']==6)
            self.assertEqual(admitted['words'][23],7)
            self.assertEqual(admitted['words'][14],0xbf800000)
            self.assertEqual(admitted['words'][24],0x3f800000)
            self.assertEqual(rows[0]['execution_layout'],2)
            generated=next(row for row in rows[1:] if row['kind']==5)
            self.assertEqual((generated['words'][14],generated['words'][24]),(0x3f000000,0xbe800000))
            applied=next(row for row in rows[1:] if row['kind']==24)
            self.assertEqual((applied['slot'],applied['words'][14]),(1,0x3f800000))
            batch=next(row for row in reversed(rows[1:]) if row['kind']==4)
            self.assertEqual(batch['words'][36:38],[0x11112222,0x33334444])
            request=next(row for row in rows[1:] if row['kind']==22)
            self.assertEqual(request['caller'],0x4ce04)
            self.assertEqual(request['slot'],1)
            integer=next(row for row in rows[1:] if row['kind']==23)
            self.assertEqual((integer['caller'],integer['slot']),(0x34950,1))
            self.assertEqual(integer['words'][14],0x7a9e4)
            animation=next(row for row in rows[1:] if row['kind']==25)
            self.assertEqual((animation['words'][14],animation['words'][21]),(3,0x3f000000))
            self.assertEqual(animation['slot'],3)
            self.assertFalse(any(row['kind']==26 for row in rows[1:]))
            scoped=next(row for row in reversed(rows[1:]) if row['kind']==23)
            self.assertEqual(scoped['words'][19],0xa763d0)
            self.assertEqual(scoped['words'][18],animation['slot'])
            request=next(row for row in rows[1:] if row['kind']==28)
            self.assertEqual(request['slot'],animation['slot'])
            self.assertEqual(request['caller'],0x3fce4)
            self.assertEqual(request['words'][14:21],[0xa763d0,2,7,8,9,3,0])
            self.assertEqual(request['words'][22],0x3f000000)
            self.assertEqual(sum(row['kind']==28 for row in rows[1:]),1)
            births=[row for row in rows[1:] if row['kind']==17 and row['words'][14]==0]
            self.assertEqual(len(births),2)
            self.assertEqual([row['generation'] for row in births],[1,2])
            self.assertNotEqual(births[0]['slot'],births[1]['slot'])
            self.assertFalse(any(row['kind']==15 for row in rows[1:]))
            self.assertEqual(sum(row['kind']==16 for row in rows[1:]),1)


if __name__=='__main__':unittest.main()
