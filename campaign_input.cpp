#include "ppu_recomp.h"
#include "rpcn/campaign_input.h"
#include "rpcn/campaign_session.h"
#include "rpcn/client.h"
#include "rpcn/matching_data.h"
#include "diagnostics_policy.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" void ps3_indirect_call_to(ppu_context*,uint32_t);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

namespace {
using namespace tb::rpcn;
namespace layout=tb::rpcn::campaign::input;
layout::Controls controls;
layout::Control read_control(uint32_t message) {
    const auto at=message+layout::control_offset;
    return {uint64_t(vm_read32(at))<<32|vm_read32(at+4),vm_read32(at+8),
        vm_read8(at+12),vm_read8(at+13),vm_read8(at+14)};
}
void call(ppu_context& guest,uint32_t address) {
    ps3_indirect_call_to(&guest,address);
    while (g_trampoline_fn) {
        const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&guest);
    }
}

extern "C" void tb_campaign_input_begin(uint64_t nonce,uint32_t round,unsigned chapter,unsigned mission) {
    controls.begin(nonce,round,chapter,mission);
}
extern "C" int tb_campaign_input_briefing(int ready) {return controls.briefing(ready);}
extern "C" int tb_campaign_input_pause(int paused) {return controls.pause(paused);}
extern "C" unsigned tb_campaign_input_frame() {return controls.frame();}
std::optional<campaign::Selection> session() {
    const auto who=relationships();
    auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present) return {};
    return selected;
}
void discard(ppu_context* ctx,uint32_t message) {
    const auto vtable=vm_read32(message);
    if (!guest_range(vtable,12)) return;
    const auto descriptor=vm_read32(vtable+8);
    if (!guest_range(descriptor,8)) return;
    auto guest=*ctx;guest.gpr[3]=message;guest.gpr[2]=vm_read32(descriptor+4);
    call(guest,vm_read32(descriptor));
}
void trace(uint32_t message,bool expanding) {
#if TB_DEVELOPER_DIAGNOSTICS
    static unsigned reports[2]={};
    if (!std::getenv("TB_OFFLINE_TRACE") || reports[expanding]>=900 ||
        !tb::rpcn::guest_range(message,layout::allocation) ||
        vm_read8(message+0xe)!=layout::campaign_tag) return;
    bool active=false;
    for (unsigned i=0;i<layout::campaign_slots;++i)
        active|=!(vm_read8(message+layout::data_offset+8*i+7)&0x80);
    if (!active) return;
    ++reports[expanding];
    const auto app=vm_read32(0xaf1b38),scene=vm_read32(app+0x20),state=vm_read32(scene+4);
    const auto end=vm_read32(scene+0x152c+0x7a8);
    const auto logic=tb::rpcn::guest_range(end-4,4)?vm_read32(end-4):0;
    char encoded[layout::campaign_slots*16+1];
    constexpr char hex[]="0123456789abcdef";
    for (unsigned i=0;i<layout::campaign_slots*8;++i) {
        const auto value=vm_read8(message+layout::data_offset+i);
        encoded[2*i]=hex[value>>4];encoded[2*i+1]=hex[value&15];
    }
    encoded[sizeof encoded-1]=0;
    std::fprintf(stderr,"[campaign-compact-frame] stage=%s frame=%u phase=%u remaining=%08x data=%s\n",
        expanding?"apply":"pack",vm_read32(message+0x2c),vm_read32(state+0x6d8),
        tb::rpcn::guest_range(logic,8)?vm_read32(logic+4):0,encoded);
#else
    (void)message;(void)expanding;
#endif
}
}

extern "C" unsigned tb_campaign_compact_slots(uint32_t message) {
    return layout::slots(tb::rpcn::guest_range(message,0x10)?vm_read8(message+0xe):layout::battle_tag);
}

extern "C" unsigned tb_campaign_compact_payload(uint32_t message) {
    return layout::payload(tb::rpcn::guest_range(message,0x10)?vm_read8(message+0xe):layout::battle_tag);
}

extern "C" void tb_campaign_compact_init(uint32_t message) {
    if (!session() || !tb::rpcn::guest_range(message,layout::allocation)) return;
    vm_write8(message+0xe,layout::campaign_tag);
    // The original constructor already initialized slots 0..3. Each extra
    // record starts absent, including its sequence byte, just like Battle.
    for (unsigned i=layout::battle_slots*8;i<layout::campaign_slots*8;++i)
        vm_write8(message+layout::data_offset+i,0xff);
    for(unsigned i=0;i<layout::control_size;++i)vm_write8(message+layout::control_offset+i,0);
}

// The generic native deserializer ignores its remaining-byte argument. Check
// the new layout before it can copy a short or incompatible compact frame.
extern "C" int tb_campaign_compact_load(ppu_context* ctx) {
    const auto message=uint32_t(ctx->gpr[3]);
    if (!tb::rpcn::guest_range(message,0x10) || vm_read32(message)!=layout::compact_vtable) return 0;
    const auto tag=vm_read8(message+0xe);
    const auto size=layout::payload(tag);
    const auto selected=session();
    if (!layout::valid_tag(tag) || (tag==layout::campaign_tag && !selected) ||
        (selected && tag!=layout::campaign_tag) || ctx->gpr[5]<size ||
        !tb::rpcn::guest_range(ctx->gpr[4],size) ||
        !tb::rpcn::guest_range(message,layout::allocation)) {
        vm_write8(message+0xe,0);ctx->gpr[3]=0;return 1;
    }
    for(unsigned i=0;i<size;++i)vm_write8(message+0x2c+i,vm_read8(ctx->gpr[4]+i));
    if(tag==layout::campaign_tag) {
        const auto control=read_control(message);
        if(control.session!=selected->selected.session || control.chapter>=10 || control.mission>=5 ||
            (control.flags&~3u) || vm_read8(message+layout::control_offset+15)) {
            vm_write8(message+0xe,0);ctx->gpr[3]=0;return 1;
        }
    }
    ctx->gpr[3]=size;return 1;
}

// Keep the existing native input queue and its frame lookup. Extended frames
// may enter it only in a negotiated Campaign session. AI commands are host-owned.
extern "C" int tb_campaign_compact_reject(ppu_context* ctx) {
    const auto message=uint32_t(ctx->gpr[4]);
    if (!tb::rpcn::guest_range(message,0x2c)) return 0;
    const auto selected=session();
    const auto type=vm_read8(message+0xc),tag=vm_read8(message+0xe);
    const bool from_network=ctx->lr==0x0016273c;
    bool rejected=false;
    if (type==9 && vm_read32(message)==layout::compact_vtable) {
        rejected=!layout::valid_tag(tag) || (tag==layout::campaign_tag && !selected) ||
            (selected && (tag!=layout::campaign_tag || (selected->host && from_network)));
    } else if ((type==3 || type==4) && selected && from_network && tag>=layout::battle_slots) {
        rejected=true;
    }
    if (!rejected) return 0;
    discard(ctx,message);
    return 1;
}

extern "C" int tb_campaign_compact_expand(ppu_context* ctx) {
    const auto message=uint32_t(ctx->gpr[4]);
    if (!tb::rpcn::guest_range(message,0x10) || vm_read8(message+0xe)!=layout::campaign_tag) return 0;
    if (!session() || !tb::rpcn::guest_range(message,layout::allocation)) return 1;
    if(!controls.accept(vm_read32(message+0x2c),read_control(message)))return 1;
    trace(message,true);
    auto guest=*ctx;
    // Native decoding needs a 32-byte temporary input value. Reserve a normal
    // guest stack frame, separate from each called function's own stack frame.
    if (guest.gpr[1]<0x100 || !tb::rpcn::guest_range(guest.gpr[1]-0x100,0x100)) return 1;
    guest.gpr[1]-=0x100;
    const auto input=uint32_t(guest.gpr[1]+0x70);
    for (unsigned slot=0;slot<layout::campaign_slots;++slot) {
        guest.gpr[3]=input;guest.gpr[4]=message;guest.gpr[5]=slot;
        call(guest,0x00172f60); // Original Battle quantized-input decoder.
        if (vm_read8(input+0x1c)&0x80) continue; // Original absent-input marker.
        guest.gpr[3]=0x4c;call(guest,0x00012e44);
        const auto command=uint32_t(guest.gpr[3]);
        if (!tb::rpcn::guest_range(command,0x4c)) return 1;
        guest.gpr[3]=command;guest.gpr[4]=slot;guest.gpr[5]=input;
        call(guest,0x00173914); // Original CMsgKeyCommandExec, including sequence.
        call(guest,0x00164274);
        guest.gpr[4]=command;call(guest,0x00162028);
    }
    return 1;
}

extern "C" void tb_campaign_compact_finalize(uint32_t message) {
    const auto selected=session();
    if(!selected || !selected->host || !tb::rpcn::guest_range(message,layout::allocation) ||
        vm_read8(message+0xe)!=layout::campaign_tag)return;
    auto control=controls.packet();
    if(control.session!=selected->selected.session)control={selected->selected.session};
    const auto at=message+layout::control_offset;
    vm_write32(at,control.session>>32);vm_write32(at+4,control.session);
    vm_write32(at+8,control.round);vm_write8(at+12,control.chapter);
    vm_write8(at+13,control.mission);vm_write8(at+14,control.flags);vm_write8(at+15,0);
    trace(message,false);
}
