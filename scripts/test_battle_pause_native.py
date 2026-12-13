"""Exercise the production native Battle adapter against bounded guest memory."""
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
class NativeBattlePauseTests(unittest.TestCase):
    def test_gate_and_frozen_stock_frames(self):
        with tempfile.TemporaryDirectory() as temporary:
            out=Path(temporary)
            (out/'ppu_recomp.h').write_text('''#pragma once
#include <cstdint>
#define PPU_THREAD_LOCAL thread_local
struct ppu_context {uint64_t gpr[32]{};double fpr[32]{};uint64_t lr=0;};
uint8_t vm_read8(uint64_t);
uint32_t vm_read32(uint64_t);
void vm_write8(uint64_t,uint8_t);
void vm_write32(uint64_t,uint32_t);
''')
            (out/'main.cpp').write_text(r'''
#include "ppu_recomp.h"
#include "rpcn/matching.h"
#include <cassert>
#include <cstring>
#include <utility>
#include <vector>
static std::vector<uint8_t> memory(0xb00000);
uint8_t vm_read8(uint64_t a){return memory.at(a);}
uint32_t vm_read32(uint64_t a){uint32_t n=0;for(unsigned i=0;i<4;++i)n=(n<<8)|vm_read8(a+i);return n;}
void vm_write8(uint64_t a,uint8_t n){memory.at(a)=n;}
void vm_write32(uint64_t a,uint32_t n){for(unsigned i=0;i<4;++i)vm_write8(a+i,n>>(24-i*8));}
namespace op=tb::rpcn::online_pause;
static std::optional<tb::rpcn::RoomMembership> room;
static std::vector<op::Received> incoming;
static std::vector<op::SendResult> results;
static unsigned sends=0,closed=0,menus=0,clears=0;
namespace tb::rpcn {
bool guest_range(uint64_t at,uint64_t size){return at>=0x10000 && at<memory.size() && size<=memory.size()-at;}
std::optional<RoomMembership> active_room_membership(){return room;}
bool open_online_pause_channel(const op::Binding&){return true;}
void close_online_pause_channel(uint64_t){++closed;}
op::Queued queue_online_pause_record(uint64_t,const op::Record&r,bool){++sends;results.push_back({r,true});return op::Queued::queued;}
std::vector<op::Received> take_online_pause_records(uint64_t){return std::exchange(incoming,{});}
std::vector<op::SendResult> take_online_pause_results(uint64_t){return std::exchange(results,{});}
}
extern "C" {thread_local void (*g_trampoline_fn)(void*)=nullptr;}
#include "battle_pause_native.cpp"
extern "C" void ps3_indirect_call_to(ppu_context* c,uint32_t fn){
 if(fn==0x1f2e4)c->gpr[3]=0x20000;
 else if(fn==0x33ab0)c->gpr[3]=0x21000;
 else if(fn==0x2e748){tb_battle_pause_hold(c);vm_write8(c->gpr[3]+0x20,c->gpr[4]);}
 else if(fn==0xbc1c4){assert(!tb_battle_pause_open(c));++menus;c->gpr[3]=0x22000;vm_write8(0x22078,1);}
 else if(fn==0x1434b8)vm_write32(c->gpr[3]+8,c->gpr[4]);
 else if(fn==0x164274)c->gpr[3]=0x23000;
 else if(fn==0x15b924){assert(c->gpr[4]==4 && c->gpr[5]<4);++clears;}
 else assert(false);
}
static void deliver(op::Kind kind,uint64_t serial=0,uint64_t frame=0,bool value=false){
 auto b=driver.coordinator().binding();incoming.push_back({33,{kind,b,serial,frame,kind==op::Kind::arrived?frame:0,uint16_t(kind==op::Kind::capability?1:0),value}});
}
int main(){
 ppu_context c;c.gpr[31]=0x24000;vm_write32(0xaf1b38,0x10000);vm_write32(0x10020,0x11000);
 room=tb::rpcn::RoomMembership{9,16,16,{16,33},{},{{16,123},{33,456}}};
 tb_battle_pause_round(&c);assert(active() && round_epoch==1);
 deliver(op::Kind::capability);tb_battle_pause_poll(&c);deliver(op::Kind::activation_ack);tb_battle_pause_poll(&c);
 assert(driver.ready_to_start());assert(tb_battle_pause_open(&c));tb_battle_pause_poll(&c);
 auto prep=*driver.coordinator().pending();assert(prep.frame==30 && prep.paused);
 vm_write32(0x24004,29);assert(tb_battle_pause_admit(&c));
 vm_write32(0x24004,30);auto original=c;assert(!tb_battle_pause_admit(&c));assert(tb_battle_pause_frame_advance());assert(vm_read8(0x21020)==1);assert(c.gpr[31]==original.gpr[31]);
 vm_write32(0x24004,31);assert(!tb_battle_pause_admit(&c));vm_write32(0x24004,30);
 deliver(op::Kind::arrived,prep.serial,prep.frame,true);tb_battle_pause_poll(&c);assert(!view_paused);
 tb_battle_pause_poll(&c);assert(!tb_battle_pause_frame_advance());assert(view_paused && menus==1 && vm_read8(0x21020)==1);
 for(unsigned i=0;i<100;++i)tb_battle_pause_poll(&c);assert(menus==1);
 assert(tb_battle_pause_scheduler_continue(&c));vm_write8(0x2400d,1);assert(!tb_battle_pause_scheduler_continue(&c));vm_write8(0x2400d,0);
 const uint32_t packet=0x25000;vm_write32(packet,0xa78a68);vm_write8(packet+14,0xff);vm_write32(packet+0x2c,31);
 c.gpr[4]=packet;assert(tb_battle_pause_expand(&c) && clears==4);tb_battle_pause_pack(packet);
 assert(vm_read32(packet+0x2c)==31 && vm_read8(packet+14)==0xff);
 for(unsigned i=0x30;i<0x50;++i)assert(vm_read8(packet+i)==0xff);
 vm_write32(0x24004,31);assert(tb_battle_pause_admit(&c));assert(driver.coordinator().paused());
 // Menu Resume is a request. Only the admitted common release clears pause.
 vm_write8(0x22078,0);tb_battle_pause_poll(&c);prep=*driver.coordinator().pending();assert(!prep.paused);
 vm_write32(0x24004,uint32_t(prep.frame-1));assert(tb_battle_pause_admit(&c) && view_paused);
 vm_write32(0x24004,uint32_t(prep.frame));assert(!tb_battle_pause_admit(&c));
 deliver(op::Kind::arrived,prep.serial,prep.frame,false);tb_battle_pause_poll(&c);tb_battle_pause_poll(&c);
 assert(!view_paused && vm_read8(0x21020)==0 && !tb_battle_pause_expand(&c));
 vm_write32(0x24004,0xfffffffeu);assert(tb_battle_pause_admit(&c));
 vm_write32(0x24004,1);assert(tb_battle_pause_admit(&c));assert(driver.coordinator().latest_frame()==(uint64_t(1)<<32)+1);
 vm_write32(0x24004,0);assert(!tb_battle_pause_admit(&c) && tb_battle_pause_frame_advance());
 tb_battle_pause_round(&c);assert(round_epoch==2);tb_battle_pause_reset();assert(!active());
 assert(tb_battle_pause_admit(&c));assert(!tb_battle_pause_open(&c));
 // Transport failure holds both world pause and the native frame counter.
 tb_battle_pause_round(&c);auto binding=driver.coordinator().binding();
 results.push_back({{op::Kind::capability,binding,0,0,0,1,false},false});
 tb_battle_pause_poll(&c);assert(driver.failed());assert(!tb_battle_pause_admit(&c));
 assert(vm_read8(0x21020)==1 && tb_battle_pause_frame_advance());tb_battle_pause_reset();
 // A room disappearing during control polling restores the unmodified path.
 tb_battle_pause_round(&c);assert(active());auto saved=room;room.reset();
 assert(tb_battle_pause_admit(&c) && !active());room=saved;
 room->campaign=tb::rpcn::campaign::Descriptor{};tb_battle_pause_round(&c);assert(!active());
 room->campaign.reset();room->pause_capabilities.pop_back();tb_battle_pause_round(&c);assert(!active());
}
''')
            exe=out/'native-battle-pause'
            run=subprocess.run(['c++','-std=c++20','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-DTB_DEVELOPER_DIAGNOSTICS=0',
                '-I'+str(out),'-I'+str(ROOT),str(out/'main.cpp'),str(ROOT/'rpcn/online_pause.cpp'),
                str(ROOT/'rpcn/online_pause_transport.cpp'),str(ROOT/'rpcn/online_pause_driver.cpp'),'-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(run.returncode,0,run.stderr)
            run=subprocess.run([str(exe)],capture_output=True,text=True);self.assertEqual(run.returncode,0,run.stderr)
if __name__=='__main__':unittest.main()
