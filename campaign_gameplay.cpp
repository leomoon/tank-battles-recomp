#include "ppu_recomp.h"
#include "rpcn/client.h"
#include "rpcn/campaign_session.h"
#include "rpcn/matching_data.h"
#include "rpcn/matching.h"

extern void func_00034EDC(ppu_context*);
extern void func_00154508(ppu_context*);
extern void func_001551EC(ppu_context*);
extern void func_0001F2E4(ppu_context*);
extern void func_00033AB0(ppu_context*);
extern "C" void ps3_indirect_call(ppu_context*);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

namespace {
uint64_t round_epoch=0;
uint32_t round_serial=0;
uint32_t attempt_object=0,attempt_chapter=0,attempt_mission=0;
void drain(ppu_context& guest) {
    while (g_trampoline_fn) {
        const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&guest);
    }
}
uint32_t mission_object(ppu_context* ctx) {
    auto guest=*ctx;func_0001F2E4(&guest);drain(guest);func_00033AB0(&guest);drain(guest);
    return tb::rpcn::guest_range(guest.gpr[3],0x24)?uint32_t(guest.gpr[3]):0;
}
bool begin_attempt(ppu_context* ctx,const tb::rpcn::campaign::Selection& selected) {
    using namespace tb::rpcn;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34)) return false;
    const auto chapter=vm_read32(app+0x2c),mission=vm_read32(app+0x30);
    const auto object=mission_object(ctx);
    if (chapter>=10 || mission>=5 || !object) return false;
    if (round_epoch!=selected.epoch) {round_epoch=selected.epoch;round_serial=0;attempt_object=0;}
    if (attempt_object==object && attempt_chapter==chapter && attempt_mission==mission) return true;
    if (round_serial==UINT32_MAX) return false;
    attempt_object=object;attempt_chapter=chapter;attempt_mission=mission;
    campaign_begin_round(++round_serial,chapter,mission);
    return true;
}
}

extern "C" void tb_campaign_round_enter(ppu_context*) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    attempt_object=0;
    if (!selected || !selected->room || !selected->peer_present) {round_epoch=0;round_serial=0;return;}
    if (round_epoch!=selected->epoch) {round_epoch=selected->epoch;round_serial=0;}
    // The native Campaign logic can retry internally without another RoundEnter.
    // Start the generation at the first update, once its mission object exists.
}

extern "C" void tb_campaign_attempt_update(ppu_context* ctx) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (selected && selected->room && selected->peer_present) begin_attempt(ctx,*selected);
}

extern "C" int tb_campaign_finish_ready(ppu_context* ctx) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    // Losing an online session must not turn its pending result into a solo
    // completion. A genuine solo RoundEnter clears this remembered epoch.
    if (!selected) return round_epoch?0:1;
    if (!selected->room || !selected->peer_present || round_epoch!=selected->epoch || !round_serial) return 0;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34) || vm_read32(app+0x2c)!=attempt_chapter ||
        vm_read32(app+0x30)!=attempt_mission) return 0;
    const auto logic=mission_object(ctx);
    if (!logic || logic!=attempt_object) return 0;
    auto remaining=vm_read32(logic+4);
    if (!campaign_final_time(remaining)) return 0;
    vm_write32(logic+4,remaining);
    return 1;
}

extern "C" int tb_campaign_briefing_ready(ppu_context* ctx,int confirmed) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    // Preserve the title's original input handling for solo/local Campaign.
    if (!selected) return confirmed!=0;
    if (!selected->room || !selected->peer_present || !begin_attempt(ctx,*selected)) return 0;
    return campaign_briefing_ready(confirmed!=0);
}

extern "C" void tb_campaign_controller_update(ppu_context* ctx) {
    using namespace tb::rpcn;
    const auto controller=ctx->gpr[3];
    if (!guest_range(controller,0x7c) || vm_read32(controller)!=0xa76ac8 ||
        vm_read32(controller+0x30)>=2) return;
    const auto inner=vm_read32(controller+0x74);
    if (!guest_range(inner,4) || vm_read32(inner)!=0xa76af8) return;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present) return;
    auto guest=*ctx;func_00154508(&guest);drain(guest);
    guest.gpr[4]=vm_read32(controller+0x30);
    func_001551EC(&guest);drain(guest);
    // Campaign's local setup can leave a gamepad attached when the roster
    // subsequently assigns this tank to the other member. The original online
    // controller creates local pads but does not retire this inherited one.
    if (guest.gpr[3]!=1) return; // Original registry: 0 local, 1 remote, 2 AI.
    const auto vtable=vm_read32(inner),opd=vm_read32(vtable+4);
    if (!guest_range(opd,8)) return;
    vm_write32(controller+0x74,0);
    guest=*ctx;guest.gpr[3]=inner;guest.ctr=vm_read32(opd);guest.gpr[2]=vm_read32(opd+4);
    ps3_indirect_call(&guest);drain(guest);
}

extern "C" void tb_campaign_match_enter(ppu_context* ctx) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present) return;
    if (!guest_range(0xaf1b38,4)) return;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34)) return;
    const auto scene=vm_read32(app+0x20);
    if (!guest_range(scene,0x14dc)) return;
    vm_write32(app+0x28,1);
    vm_write32(app+0x2c,selected->selected.chapter);
    vm_write32(app+0x30,selected->selected.mission);
    // Keep the original online controller registry and peer loading barrier.
    // Two humans describe the Campaign simulation, not two local devices.
    vm_write32(scene+0xfb8+0x520,2);
    // Battle normally refreshes this roster in its waiting-screen callback.
    // Campaign's selector deliberately keeps that screen out of the GUI tree,
    // so refresh the original roster before actors resolve local/remote owners.
    auto guest=*ctx;guest.gpr[3]=scene+0x152c;
    func_00034EDC(&guest);
    drain(guest);
}
