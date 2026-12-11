"""Exercise the production Campaign widget bridge against separate native radio lists."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


class CampaignSelectionWidgetsTests(unittest.TestCase):
    def test_guest_mirrors_both_lists_and_cannot_navigate(self):
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp)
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
#include "rpcn/basic.h"
#include "rpcn/matching.h"
#include <cassert>
#include <cstring>
#include <vector>
static std::vector<uint8_t> memory(0xb00000);
static std::optional<tb::rpcn::RoomMembership> room;
uint8_t vm_read8(uint64_t at){return memory.at(at);}
uint32_t vm_read32(uint64_t at){uint32_t n=0;for(unsigned i=0;i<4;++i)n=n*256+vm_read8(at+i);return n;}
void vm_write8(uint64_t at,uint8_t n){memory.at(at)=n;}
void vm_write32(uint64_t at,uint32_t n){for(unsigned i=0;i<4;++i)vm_write8(at+i,n>>(24-i*8));}
namespace tb::rpcn {
bool guest_range(uint64_t at,uint64_t size){return at>=0x10000 && at<memory.size() && size<=memory.size()-at;}
void campaign_shortcut(CampaignShortcut){}
void campaign_attachment(CampaignAttachment){}
void campaign_invite_result(CampaignInviteResult){}
std::optional<RoomMembership> active_room_membership(){return room;}
namespace campaign {void invitation_validator(InvitationValidator){} }
}
extern "C" {thread_local void (*g_trampoline_fn)(void*)=nullptr;}
static uint32_t selected_child(uint32_t widget,bool index) {
 const auto head=vm_read32(widget+0x28);auto node=vm_read32(head);unsigned n=0;
 while(node!=head){const auto child=vm_read32(node+8);if(vm_read8(child+0x78))return index?n:child;node=vm_read32(node);++n;}
 return index?~0u:0;
}
extern "C" void ps3_indirect_call_to(ppu_context* ctx,uint32_t function) {
 const auto widget=uint32_t(ctx->gpr[3]);
 if(function==0x14b1d4)ctx->gpr[3]=selected_child(widget,true);
 else if(function==0x14a7e8)ctx->gpr[3]=selected_child(widget,false);
 else if(function==0x14b384){vm_write8(widget+0x78,ctx->gpr[4]);if(ctx->gpr[5])vm_write8(widget+0x79,ctx->gpr[4]);}
 else std::abort();
}
#include "campaign_ui_native.cpp"
static uint32_t next=0x20000;
static uint32_t allocate(unsigned size){auto at=next;next+=size;return at;}
static uint32_t widget(const char* name,bool visible=true) {
 auto at=allocate(0x500);vm_write32(at,0x18000);vm_write32(at+0x18,std::strlen(name));vm_write32(at+0x1c,15);
 for(unsigned i=0;i<std::strlen(name);++i)vm_write8(at+8+i,name[i]);vm_write8(at+0x78,visible);vm_write8(at+0x79,visible);return at;
}
static void children(uint32_t parent,std::initializer_list<uint32_t> items) {
 auto head=allocate(12),last=head;vm_write32(parent+0x28,head);
 for(auto child:items){auto node=allocate(12);vm_write32(last,node);vm_write32(node+8,child);last=node;}
 vm_write32(last,head);
}
static uint32_t radio(const char* name,bool visible=true) {
 auto list=widget(name,visible),a=widget("first"),b=widget("second",false);children(list,{a,b});return list;
}
int main(){
 vm_write32(0xaf1b38,0x10000);vm_write32(0x18020,0x19000);vm_write32(0x19000,0x14b384);vm_write32(0x19004,0xae26e0);
 auto level=widget("level"),chapters=widget("Chapters"),page=widget("levelinfo"),other=widget("levelinfo",false);
 auto preview=radio("levellist"),rows=radio("levellist",false),untouched=radio("levellist");
 children(page,{preview,rows});children(other,{untouched});children(chapters,{page,other});children(level,{chapters});
 ppu_context ctx;assert(apply_selection(ctx,level,0,1));
 assert(selected_child(preview,true)==1);assert(selected_child(rows,true)==1);assert(selected_child(untouched,true)==0);
 auto head=vm_read32(preview+0x28),first_node=vm_read32(head),second_node=vm_read32(first_node);
 assert(vm_read8(vm_read32(first_node+8)+0x79)==1);
 assert(vm_read8(vm_read32(second_node+8)+0x79)==0);
 assert(vm_read32(0x1002c)==0 && vm_read32(0x10030)==1);
 selected=campaign::Descriptor{};selected->session=17;
 room=tb::rpcn::RoomMembership{42,16,33,{16,33},selected};stage=Stage::guest_selection;
 ctx.gpr[4]=1;assert(tb_campaign_level_input(&ctx)==1);
 ctx.gpr[4]=3;assert(tb_campaign_level_input(&ctx)==0);
 ctx.gpr[4]=4;assert(tb_campaign_level_input(&ctx)==0);
 ctx.gpr[4]=5;assert(tb_campaign_level_input(&ctx)==0);
 ctx.gpr[4]=6;assert(tb_campaign_level_input(&ctx)==0);
 room->local=16;ctx.gpr[4]=1;assert(tb_campaign_level_input(&ctx)==0);
 stage=Stage::tanks;assert(tb_campaign_selection_player(0)==0);
 room->local=33;assert(tb_campaign_selection_player(0)==1);assert(tb_campaign_selection_player(1)==~0u);
 stage=Stage::idle;assert(tb_campaign_selection_player(0)==0);
}
''')
            exe=out/'selection'
            result=subprocess.run(['c++','-std=c++20','-O2','-ffunction-sections','-fdata-sections',
                                   '-DTB_DEVELOPER_DIAGNOSTICS=0','-I'+str(out),'-I'+str(ROOT),
                                   str(out/'main.cpp'),'-Wl,--gc-sections','-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            subprocess.run([str(exe)],check=True,timeout=10)


if __name__=='__main__':unittest.main()
