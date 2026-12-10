#include "ppu_recomp.h"
#include "rpcn/campaign_input.h"
#include "rpcn/campaign_session.h"
#include "rpcn/client.h"
#include <array>
#include <cassert>
#include <cstring>
#include <vector>

namespace layout=tb::rpcn::campaign::input;
static std::array<uint8_t,0xb00000> memory;
static uint32_t next_command=0x4000;
static unsigned destroyed=0,decoded=0;
static std::vector<unsigned> executed;
extern "C" {
uint8_t vm_read8(uint64_t a) {return memory.at(a);}
uint32_t vm_read32(uint64_t a) {return uint32_t(vm_read8(a))<<24|uint32_t(vm_read8(a+1))<<16|uint32_t(vm_read8(a+2))<<8|vm_read8(a+3);}
void vm_write8(uint64_t a,uint8_t v) {memory.at(a)=v;}
void vm_write32(uint64_t a,uint32_t v) {for(unsigned i=0;i<4;++i)vm_write8(a+i,v>>(24-8*i));}
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*)=nullptr;
unsigned tb_campaign_compact_slots(uint32_t);
unsigned tb_campaign_compact_payload(uint32_t);
void tb_campaign_compact_init(uint32_t);
int tb_campaign_compact_reject(ppu_context*);
int tb_campaign_compact_expand(ppu_context*);
int tb_campaign_compact_load(ppu_context*);
void ps3_indirect_call_to(ppu_context* c,uint32_t address) {
    switch(address) {
    case 0x172f60: { // Stand-in for native decoder: check every slot and absence handling.
        const auto slot=unsigned(c->gpr[5]);assert(slot==decoded++ && slot<16);
        vm_write8(c->gpr[3]+0x1c,vm_read8(c->gpr[4]+layout::data_offset+slot*8+7));
        break;
    }
    case 0x12e44: assert(c->gpr[3]==0x4c);c->gpr[3]=next_command;next_command+=0x50;break;
    case 0x173914:
        assert(c->gpr[4]<16);vm_write32(c->gpr[3]+0x30,c->gpr[4]);break;
    case 0x164274: c->gpr[3]=0x3000;break;
    case 0x162028:
        assert(c->gpr[3]==0x3000);executed.push_back(vm_read32(c->gpr[4]+0x30));break;
    case 0x1234: ++destroyed;break;
    default: assert(false);
    }
}
}
namespace tb::rpcn {
bool guest_range(uint64_t a,uint64_t n) {return a>=0x1000 && a<=memory.size() && n<=memory.size()-a;}
Relationships relationships() {Relationships r;r.endpoint="test";r.npid="Player";r.generation=1;return r;}
}
static void session(bool host) {
    using namespace tb::rpcn::campaign;
    sessions.clear();const Mission mission{0,1,42};
    assert(sessions.begin(mission,"test","Player",1,host?0:99,host));
    auto s=sessions.snapshot("test","Player",1);assert(s);
    assert(sessions.bind(s->epoch,99,mission));sessions.peer(s->epoch,true);
}
int main() {
    using tb::rpcn::campaign::sessions;
    layout::Controls gate;
    gate.begin(42,1,0,1);
    assert(!gate.briefing(true) && !gate.pause(false));
    const auto start=gate.packet();assert(start.flags==1);
    assert(!gate.accept(10,{41,1,0,1,1}));
    assert(!gate.accept(10,{42,2,0,1,1}));
    assert(!gate.accept(10,{42,1,0,2,1}));
    assert(!gate.accept(10,{42,1,0,1,4}));
    assert(gate.accept(10,start) && gate.briefing(false));
    assert(!gate.accept(10,start) && !gate.accept(9,start));
    assert(!gate.pause(true));
    assert(gate.accept(11,gate.packet()) && gate.pause(true));
    gate.pause(false);assert(gate.accept(12,gate.packet()) && !gate.pause(false));
    gate.begin(42,2,0,1);
    assert(!gate.accept(13,start) && !gate.briefing(false)); // Retry retires old controls.
    constexpr uint32_t message=0x2000;
    vm_write32(message,layout::compact_vtable);
    vm_write32(layout::compact_vtable+8,0x1800);vm_write32(0x1800,0x1234);
    vm_write8(message+0xc,9);vm_write8(message+0xe,0xff);
    assert(tb_campaign_compact_payload(message)==36 && tb_campaign_compact_slots(message)==4);
    tb_campaign_compact_init(message);assert(vm_read8(message+0xe)==0xff);
    ppu_context ctx{};ctx.gpr[1]=0x10000;ctx.gpr[4]=message;ctx.lr=0x16273c;
    assert(!tb_campaign_compact_expand(&ctx) && !tb_campaign_compact_reject(&ctx));
    session(false);tb_campaign_compact_init(message);
    assert(vm_read8(message+0xe)==16 && tb_campaign_compact_payload(message)==148);
    assert(tb_campaign_compact_slots(message)==16 && !tb_campaign_compact_reject(&ctx));
    for(unsigned i=32;i<128;++i)assert(vm_read8(message+0x30+i)==0xff);
    ppu_context load{};load.gpr[3]=message;load.gpr[4]=0x3000;load.gpr[5]=148;
    for(unsigned i=0;i<132;++i)vm_write8(0x3000+i,i);
    vm_write32(0x3000+132,0);vm_write32(0x3000+136,42);vm_write32(0x3000+140,1);
    vm_write8(0x3000+144,0);vm_write8(0x3000+145,1);vm_write8(0x3000+146,0);vm_write8(0x3000+147,0);
    assert(tb_campaign_compact_load(&load) && load.gpr[3]==148);
    for(unsigned i=0;i<132;++i)assert(vm_read8(message+0x2c+i)==i);
    const auto sentinel=vm_read8(message+0x30);
    for(const auto size:{0,35,36,131,132,147}) {
        load.gpr[3]=message;load.gpr[5]=size;vm_write8(message+0xe,16);
        assert(tb_campaign_compact_load(&load) && !load.gpr[3]);
        assert(!vm_read8(message+0xe) && vm_read8(message+0x30)==sentinel);
    }
    vm_write8(message+0xe,16);
    for(unsigned i=0;i<16;++i)vm_write8(message+0x30+i*8+7,i==6?0xff:1);
    tb_campaign_input_begin(42,1,0,1);
    vm_write32(message+0x2c,10);
    const auto saved=ctx;
    assert(tb_campaign_compact_expand(&ctx));assert(!std::memcmp(&ctx,&saved,sizeof ctx));
    assert(decoded==16 && executed.size()==15 && executed.back()==15);
    for(auto slot:executed)assert(slot!=6);
    assert(tb_campaign_compact_expand(&ctx) && decoded==16); // Duplicate frame cannot replay a shot.
    tb_campaign_input_begin(42,2,0,1);
    assert(tb_campaign_compact_expand(&ctx) && decoded==16); // Old-attempt input cannot reach new actors.
    for(const auto offset:{132u,144u,145u,146u,147u}) {
        const auto original=vm_read8(0x3000+offset);
        vm_write8(0x3000+offset,255);vm_write8(message+0xe,16);
        load.gpr[3]=message;load.gpr[5]=148;
        assert(tb_campaign_compact_load(&load) && !load.gpr[3] && !vm_read8(message+0xe));
        vm_write8(0x3000+offset,original);
    }
    vm_write8(message+0xe,16);
    sessions.clear();assert(tb_campaign_compact_reject(&ctx) && destroyed==1);
    assert(tb_campaign_compact_payload(message)==148); // Stable across session teardown.
    session(true);assert(tb_campaign_compact_reject(&ctx) && destroyed==2);
    ctx.lr=0x1626d0;assert(!tb_campaign_compact_reject(&ctx)); // Host's local clone.
    ctx.lr=0x16273c;
    for(const auto tag:{0,4,15,17,255}) {
        vm_write8(message+0xe,tag);assert(tb_campaign_compact_reject(&ctx));
    }
    vm_write8(message+0xc,3);
    vm_write8(message+0xe,4);assert(tb_campaign_compact_reject(&ctx));
    vm_write8(message+0xe,15);assert(tb_campaign_compact_reject(&ctx));
    vm_write8(message+0xc,4);assert(tb_campaign_compact_reject(&ctx));
    vm_write8(message+0xc,3);
    vm_write8(message+0xe,0);assert(!tb_campaign_compact_reject(&ctx));
    ctx.lr=0x1626d0;vm_write8(message+0xe,15);assert(!tb_campaign_compact_reject(&ctx));
    sessions.clear();vm_write8(message+0xc,9);vm_write8(message+0xe,255);
    assert(!tb_campaign_compact_reject(&ctx) && !tb_campaign_compact_expand(&ctx));
    assert(tb_campaign_compact_payload(message)==36);
}
