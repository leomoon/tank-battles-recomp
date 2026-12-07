#include "ppu_recomp.h"
#include "rpcn/campaign_ui_bridge.h"
#include "rpcn/matching_data.h"
#include <array>
#include <cassert>
#include <cstring>

static std::array<uint8_t,0xb00000> memory;
static unsigned creates=0,transitions=0,toasts=0,leaves=0;
static bool online=true;
extern "C" {
uint8_t vm_read8(uint64_t a) {return memory.at(a);}
uint16_t vm_read16(uint64_t a) {return (vm_read8(a)<<8)|vm_read8(a+1);}
uint32_t vm_read32(uint64_t a) {return (uint32_t(vm_read16(a))<<16)|vm_read16(a+2);}
void vm_write8(uint64_t a,uint8_t v) {memory.at(a)=v;}
void vm_write16(uint64_t a,uint16_t v) {vm_write8(a,v>>8);vm_write8(a+1,v);}
void vm_write32(uint64_t a,uint32_t v) {vm_write16(a,v>>16);vm_write16(a+2,v);}
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*)=nullptr;
void ps3_indirect_call(ppu_context* c) {assert(c->ctr==0x1234 && c->gpr[3]==0x8000 && c->gpr[4]==0x9000);++transitions;}
int tb_campaign_level_event(ppu_context*);
int tb_campaign_join_level(ppu_context*);
void tb_campaign_level_label(ppu_context*);
}
namespace tb::rpcn {
bool guest_range(uint64_t a,uint64_t n) {return a>=0x1000 && a<=memory.size() && n<=memory.size()-a;}
Relationships relationships() {Relationships who;who.endpoint="server";who.npid="Guest";who.generation=1;return who;}
bool select_campaign(uint8_t chapter,uint8_t mission) {assert(chapter==1 && mission==2);return online;}
}
void func_000DCE84(ppu_context*) {assert(false);}
void func_001694C8(ppu_context* c) {c->gpr[3]=0xa000;}
void func_00169284(ppu_context* c) {assert(c->gpr[3]==0xa000 && c->gpr[4]<=1);}
void func_00154508(ppu_context* c) {c->gpr[3]=0xb000;}
void func_001536A0(ppu_context* c) {assert(c->gpr[3]==0xb000);++leaves;}
void func_000B4CB0(ppu_context* c) {assert(c->gpr[3]==0);++creates;c->gpr[3]=0x9000;}
void func_0001A1EC(ppu_context* c) {assert(c->gpr[3]==0x1000);c->gpr[3]=0x8000;}
void func_0014B1D4(ppu_context* c) {c->gpr[3]=vm_read32(c->gpr[3]+0x2bc);}
void tb_show_network_toast(const char*,const char*) {++toasts;}

static void widget(uint32_t a,const char* name) {
    const auto length=std::strlen(name);
    const auto data=length<=15?a+8:a+0x180;
    if (length>15) vm_write32(a+8,data);
    std::memcpy(memory.data()+data,name,length);
    vm_write32(a+0x18,length);vm_write32(a+0x1c,length<=15?15:31);
    vm_write8(a+0x78,1);
}
static void child(uint32_t parent,uint32_t value) {
    const auto head=parent+0x100,node=head+16;
    vm_write32(parent+0x28,head);vm_write32(head,node);
    vm_write32(node,head);vm_write32(node+8,value);
}
int main() {
    using tb::rpcn::campaign::claim_ui_shortcut;
    assert(!claim_ui_shortcut());
    vm_write32(0xaf1b38,0x1000);vm_write32(0x1020,0x2000);vm_write32(0x1028,1);
    vm_write32(0x2000+0xfb8+0x520,1);vm_write32(0x20a4,0x4000);
    widget(0x4000,"menustack");widget(0x5000,"localmultiplayermap");
    vm_write32(0x5064,0xaae228);child(0x4000,0x5000);
    widget(0x6000,"Chapters");widget(0x7000,"levellist");
    child(0x5000,0x6000);child(0x6000,0x7000);
    vm_write32(0x62bc,1);vm_write32(0x72bc,2);
    vm_write32(0x8000,0x8100);vm_write32(0x8118,0x8200);vm_write32(0x8200,0x1234);
    ppu_context ctx{};ctx.gpr[3]=0x5000;ctx.gpr[5]=1;
    vm_write32(0x1028,0);assert(!claim_ui_shortcut()); // Ordinary Battle retains F2.
    vm_write32(0x1028,1);vm_write32(0x2000+0xfb8+0x520,2);
    assert(!claim_ui_shortcut()); // Local co-op retains its original controls.
    vm_write32(0x2000+0xfb8+0x520,1);
    vm_write8(0x5078,0);assert(!claim_ui_shortcut());vm_write8(0x5078,1);
    assert(claim_ui_shortcut());ctx.gpr[5]=5;assert(!tb_campaign_level_event(&ctx));
    ctx.gpr[5]=1;assert(tb_campaign_level_event(&ctx));
    assert(creates==1 && transitions==1 && ctx.gpr[3]==0);
    assert(vm_read32(0x102c)==1 && vm_read32(0x1030)==2);
    ctx.gpr[3]=0x5000;assert(!tb_campaign_level_event(&ctx)); // Consume once.
    assert(claim_ui_shortcut());vm_write8(0x5078,0);
    assert(!tb_campaign_level_event(&ctx) && creates==1); // Screen changed before dispatch.
    vm_write8(0x5078,1);online=false;assert(claim_ui_shortcut());
    assert(!tb_campaign_level_event(&ctx) && toasts==1 && creates==1);
    using namespace tb::rpcn;
    campaign::Mission chosen{1,2,99};
    assert(campaign::sessions.begin(chosen,"server","Guest",1,12,false));
    const auto session=campaign::sessions.snapshot("server","Guest",1);
    assert(session && campaign::sessions.bind(session->epoch,12,chosen));
    vm_write32(0x1028,0);
    assert(tb_campaign_join_level(&ctx));
    assert(vm_read32(0x1028)==1 && vm_read32(0x102c)==1 && vm_read32(0x1030)==2);
    assert(campaign::capture_guest_level_input());
    assert(!claim_ui_shortcut()); // Guests use Friends, not another host invitation.
    ctx.gpr[3]=1;tb_campaign_level_label(&ctx);assert(ctx.gpr[3]==0);
    vm_write32(0x2000+0xfb8+0x520,2);
    assert(!campaign::capture_guest_level_input()); // Gameplay inputs stay available.
    campaign::sessions.clear();
    assert(!tb_campaign_join_level(&ctx));
    ctx.gpr[3]=1;tb_campaign_level_label(&ctx);assert(ctx.gpr[3]==1);
    vm_write32(0x2000+0xfb8+0x520,1);
    assert(campaign::sessions.begin(chosen,"server","Guest",1,0,true));
    auto host=campaign::sessions.snapshot("server","Guest",1);
    assert(campaign::sessions.bind(host->epoch,20,chosen));
    const auto before_cancel=leaves;
    campaign::invitation_failed();
    ctx.gpr[3]=0x5000;ctx.gpr[5]=1;
    assert(tb_campaign_level_event(&ctx) && leaves==before_cancel+1);
    assert(!campaign::sessions.snapshot("server","Guest",1));
    assert(campaign::sessions.begin(chosen,"server","Guest",1,0,true));
    host=campaign::sessions.snapshot("server","Guest",1);
    assert(campaign::sessions.bind(host->epoch,21,chosen));
    campaign::sessions.peer(host->epoch,true);
    campaign::invitation_failed();ctx.gpr[3]=0x5000;
    assert(!tb_campaign_level_event(&ctx) && leaves==before_cancel+1); // Keep a joined peer.
    campaign::sessions.peer(host->epoch+1,false);
    assert(campaign::sessions.snapshot("server","Guest",1)->peer_present);
    campaign::sessions.clear();
    // A malformed child cycle must terminate and refuse to claim the shortcut.
    vm_write32(0x4100+16,0x4100+16);
    assert(!claim_ui_shortcut());
}
