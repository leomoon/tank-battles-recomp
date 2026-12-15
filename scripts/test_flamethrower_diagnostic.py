"""Exercise the diagnostic grant ABI and guards with synthetic guest memory."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class FlamethrowerDiagnosticTests(unittest.TestCase):
    def test_grant_guards_context_and_expiry(self):
        header='''#pragma once
#include "ppu_context.h"
extern "C" {
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;
uint8_t vm_read8(uint64_t);
uint32_t vm_read32(uint64_t);
void vm_write8(uint64_t,uint8_t);
void vm_write32(uint64_t,uint32_t);
}
'''
        source=r'''
#include "ppu_recomp.h"
#include "flamethrower_diagnostic.h"
#include <array>
#include <bit>
#include <cassert>
#include <cstring>
#include <cstdlib>
#include <vector>
static std::vector<uint8_t> mem(0xb10000);
static unsigned calls=0;
static bool online=false;
static unsigned humans=1;
static uint32_t scene=0x30000;
namespace tb::rpcn {bool enabled(){return online;}}
extern "C" {
uint8_t* vm_base=mem.data();uint32_t ppu_vm_size=mem.size();
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*)=nullptr;
uint8_t vm_read8(uint64_t a){return mem.at(a);}
uint32_t vm_read32(uint64_t a){return uint32_t(mem.at(a))<<24|uint32_t(mem.at(a+1))<<16|uint32_t(mem.at(a+2))<<8|mem.at(a+3);}
void vm_write8(uint64_t a,uint8_t v){mem.at(a)=v;}
void vm_write32(uint64_t a,uint32_t v){for(int n=0;n<4;++n)mem.at(a+n)=v>>(24-8*n);}
void ps3_indirect_call_to(ppu_context* c,uint32_t target){
 if(target==0x2e498){const auto slot=(c->gpr[3]-(scene+0x152c+0x18))/32;assert(slot<4);c->gpr[3]=slot<humans;return;}
 assert(target==0x6fb68);assert(c->gpr[3]==0x10000);assert(c->fpr[1]==7.5);
 const auto name=c->gpr[5];assert(vm_read32(name+0x14)==12 && vm_read32(name+0x18)==15);
 assert(!std::memcmp(mem.data()+name+4,"flamethrower",13));
 ++calls;std::memcpy(mem.data()+0x103dc,mem.data()+name,28);
 vm_write32(0x106b4,std::bit_cast<uint32_t>(7.5f));
 c->gpr[3]=0xdead;c->fpr[1]=99;
}
}
int main(){
 ppu_context c{};c.gpr[1]=0x28000;c.gpr[3]=0x10000;c.fpr[1]=1./60;
 vm_write32(0x10000,0xa77340);vm_write32(0x101ac,std::bit_cast<uint32_t>(1.f));
 vm_write32(0x101b4,0x20000);vm_write32(0x103a4,0x21000);
 vm_write32(0xaf1b38,0x18000);vm_write32(0x18020,0x30000);
 const auto before=c;auto saved=mem;
 tb_flamethrower_diagnostic(&c);assert(!calls); // selector absent
#if TB_DEVELOPER_DIAGNOSTICS
 setenv("TB_DIAGNOSTIC_FLAMETHROWER","true",1);tb_flamethrower_diagnostic(&c);assert(!calls);
 setenv("TB_DIAGNOSTIC_FLAMETHROWER","1",1);
 online=true;tb_flamethrower_diagnostic(&c);assert(!calls);online=false;
 vm_write32(0x18028,1);tb_flamethrower_diagnostic(&c);assert(!calls);vm_write32(0x18028,0);
 vm_write32(0x18028,2);tb_flamethrower_diagnostic(&c);assert(!calls);vm_write32(0x18028,0);
 humans=2;tb_flamethrower_diagnostic(&c);assert(!calls);humans=1;
 vm_write32(0x10920,1);tb_flamethrower_diagnostic(&c);assert(!calls);vm_write32(0x10920,0);
 vm_write32(0x101ac,0);tb_flamethrower_diagnostic(&c);assert(!calls);vm_write32(0x101ac,std::bit_cast<uint32_t>(1.f));
 c.fpr[1]=0;tb_flamethrower_diagnostic(&c);assert(!calls);c=before;
 tb_flamethrower_diagnostic(&c);assert(calls==1 && !std::memcmp(&c,&before,sizeof c));
 assert(!std::memcmp(mem.data()+0x27fa0,saved.data()+0x27fa0,32));
 tb_flamethrower_diagnostic(&c);assert(calls==1); // no per-frame reinitialization
 ppu_context fire{};fire.gpr[30]=0x21000;fire.gpr[28]=0x22000;
 vm_write32(0x21000,0xa77670);const auto fire_before=fire;
 for(unsigned n=0;n<100;++n)tb_flamethrower_diagnostic_fire(&fire);assert(!std::memcmp(&fire,&fire_before,sizeof fire));
 humans=2;tb_flamethrower_diagnostic(&c);assert(calls==1);tb_flamethrower_diagnostic_fire(&fire);
 humans=1;tb_flamethrower_diagnostic(&c);assert(calls==1);
 vm_write32(0x106b4,0);tb_flamethrower_diagnostic(&c);assert(calls==2); // expired
 vm_write32(0x103f0,0);tb_flamethrower_diagnostic(&c);assert(calls==3); // respawn/new weapon
 tb_flamethrower_diagnostic_reset(1);tb_flamethrower_diagnostic_fire(&fire); // world reset invalidates actor tracking
 vm_write32(0x103f0,0);tb_flamethrower_diagnostic(&c);assert(calls==4);
 scene=0x32000;vm_write32(0x18020,scene);vm_write32(0x103f0,0);
 tb_flamethrower_diagnostic(&c);assert(calls==5); // replacement world, new player rows
 tb_flamethrower_diagnostic_reset(2);tb_flamethrower_diagnostic_fire(&fire);
 vm_write32(0x103f0,0);tb_flamethrower_diagnostic(&c);assert(calls==6);
#else
 setenv("TB_DIAGNOSTIC_FLAMETHROWER","1",1);tb_flamethrower_diagnostic(&c);assert(!calls);
#endif
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp);(p/'ppu_recomp.h').write_text(header);(p/'test.cpp').write_text(source)
            for mode in (0,1):
                exe=p/f'grant-{mode}'
                subprocess.run(['c++','-std=c++20','-O1',f'-DTB_DEVELOPER_DIAGNOSTICS={mode}',
                    '-I'+str(p),'-I'+str(ROOT),'-I'+str(ROOT/'external/ps3recomp/runtime/ppu'),
                    str(p/'test.cpp'),str(ROOT/'flamethrower_diagnostic.cpp'),'-o',str(exe)],check=True)
                env=dict(os.environ);env.pop('TB_DIAGNOSTIC_FLAMETHROWER',None)
                result=subprocess.run([str(exe)],env=env,check=True,timeout=5,capture_output=True,text=True)
                if mode:
                    self.assertEqual(result.stderr.count('event=native-projectile-created'),64)
                    for reason in (1,2,3):self.assertIn(f'reason={reason}',result.stderr)
                    self.assertIn('world=4 grant=1',result.stderr)
                else:self.assertEqual(result.stderr,'')

if __name__=='__main__':unittest.main()
