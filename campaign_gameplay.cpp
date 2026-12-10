#include "ppu_recomp.h"
#include "campaign_guest_calls.h"
#include "rpcn/client.h"
#include "rpcn/campaign_session.h"
#include "rpcn/campaign_input.h"
#include "rpcn/matching_data.h"
#include "rpcn/matching.h"
#include "diagnostics_policy.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>

extern "C" void ps3_indirect_call(ppu_context*);
extern "C" void tb_campaign_recovery_update(ppu_context*);
extern "C" void tb_campaign_scene_flush(ppu_context*);
extern "C" bool tb_campaign_recovery_pending();
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

namespace {
uint64_t round_epoch=0;
uint64_t entered_match_epoch=0;
uint32_t round_serial=0;
uint32_t attempt_object=0,attempt_chapter=0,attempt_mission=0;
#if TB_DEVELOPER_DIAGNOSTICS
void trace_attempt(ppu_context* ctx,uint32_t object,uint32_t chapter,uint32_t mission) {
    if (!std::getenv("TB_OFFLINE_TRACE")) return;
    const auto app=vm_read32(0xaf1b38),scene=vm_read32(app+0x20),state=vm_read32(scene+4);
    const auto rngs=vm_read32(0xae26e0-0x329c);
    std::fprintf(stderr,"[campaign-attempt] round=%u object=%08x mission=%u:%u state=%08x phase=%u dt=%.17g rng=",
        round_serial,object,chapter,mission,vm_read32(state),vm_read32(state+0x6d8),ctx->fpr[1]);
    for (unsigned i=0;i<2;++i) {
        const auto rng=tb::rpcn::guest_range(rngs,8)?vm_read32(rngs+4*i):0;
        std::fprintf(stderr,"%08x:%08x:%08x ",rng,
            tb::rpcn::guest_range(rng,12)?vm_read32(rng+4):0,tb::rpcn::guest_range(rng,12)?vm_read32(rng+8):0);
    }
    std::fprintf(stderr,"\n");
}
#endif
bool continue_requested=false;
bool transition_consumed=false;
bool scene_transition_applied=false;
struct PendingScene {uint64_t epoch;uint32_t round,scene,name;};
std::optional<PendingScene> pending_scene;
std::mutex progress_lock;
std::optional<std::array<uint8_t,0x1f8>> guest_progress;
uint64_t guest_progress_epoch=0;
uint32_t guest_progress_scene=0;
void capture_guest_progress(uint64_t epoch,uint32_t scene) {
    if (!tb::rpcn::guest_range(scene,0x1ff8)) return;
    std::lock_guard guard(progress_lock);
    if (guest_progress_epoch==epoch) return;
    guest_progress.emplace();
    for (unsigned i=0;i<guest_progress->size();++i) (*guest_progress)[i]=vm_read8(scene+0x1e00+i);
    guest_progress_epoch=epoch;guest_progress_scene=scene;
}
void restore_guest_progress() {
    std::lock_guard guard(progress_lock);
    if (guest_progress && tb::rpcn::guest_range(guest_progress_scene,0x1ff8))
        for (unsigned i=0;i<guest_progress->size();++i) vm_write8(guest_progress_scene+0x1e00+i,(*guest_progress)[i]);
    guest_progress.reset();guest_progress_epoch=0;guest_progress_scene=0;
}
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
    if (attempt_object==object)
        return attempt_chapter==chapter && attempt_mission==mission;
    if (round_serial==UINT32_MAX) return false;
    attempt_object=object;attempt_chapter=chapter;attempt_mission=mission;
    continue_requested=false;transition_consumed=false;scene_transition_applied=false;pending_scene.reset();
    campaign_begin_round(++round_serial,chapter,mission);
    tb_campaign_input_begin(selected.selected.session,round_serial,chapter,mission);
#if TB_DEVELOPER_DIAGNOSTICS
    trace_attempt(ctx,object,chapter,mission);
#endif
    return true;
}
struct NextMission {uint8_t chapter,mission;bool terminal;};
std::optional<NextMission> next_mission(ppu_context* ctx) {
    using tb::rpcn::guest_range;
    const auto logic=mission_object(ctx);
    if (!logic || logic!=attempt_object) return {};
    auto guest=*ctx;guest.gpr[3]=logic;func_0002DB30(&guest);drain(guest);
    if (guest.gpr[3]) return NextMission{uint8_t(attempt_chapter),uint8_t(attempt_mission),true};
    const auto a=vm_read32(0xaf1b38);
    if (!guest_range(a,0x34)) return {};
    const auto scene=vm_read32(a+0x20);
    // Native Campaign chapter/mission tables, also used by its Continue branch.
    if (!guest_range(scene,0x1d50)) return {};
    const auto begin=vm_read32(scene+0x1d48),end=vm_read32(scene+0x1d4c);
    if (!guest_range(begin,4) || end<begin || (end-begin)%4 || end-begin>10*4 ||
        attempt_chapter>=(end-begin)/4 || !guest_range(begin,end-begin)) return {};
    const auto chapter=vm_read32(begin+attempt_chapter*4);
    if (!guest_range(chapter,0x68)) return {};
    const auto missions=vm_read32(chapter+0x60),missions_end=vm_read32(chapter+0x64);
    if (!guest_range(missions,4) || missions_end<missions || (missions_end-missions)%4 ||
        missions_end-missions>5*4 || attempt_mission>=(missions_end-missions)/4 ||
        !guest_range(missions,missions_end-missions)) return {};
    if (attempt_mission+1<(missions_end-missions)/4)
        return NextMission{uint8_t(attempt_chapter),uint8_t(attempt_mission+1),false};
    if (attempt_chapter+1<(end-begin)/4)
        return NextMission{uint8_t(attempt_chapter+1),0,false};
    return NextMission{uint8_t(attempt_chapter),uint8_t(attempt_mission),true};
}
}

// Called after the title has constructed both native USR-DATA copies. Keep
// callback allocation, completion and normal save error handling unchanged.
extern "C" void tb_campaign_save_payload(ppu_context* ctx) {
    using namespace tb::rpcn;
    if (!guest_range(ctx->gpr[30],0x408)) return;
    const auto buffer=vm_read32(ctx->gpr[30]+0x404);
    if (!guest_range(buffer,0x3f0)) return;
    std::lock_guard guard(progress_lock);
    if (!guest_progress) return;
    for (unsigned i=0;i<guest_progress->size();++i) {
        vm_write8(buffer+i,(*guest_progress)[i]);
        vm_write8(buffer+0x1f8+i,(*guest_progress)[i]);
    }
}

extern "C" void tb_campaign_progress_cleanup(ppu_context* ctx) {
    tb_campaign_recovery_update(ctx);
    tb_campaign_scene_flush(ctx);
    if (round_epoch && tb_campaign_recovery_pending()) {
        const auto logic=mission_object(ctx);
        if (logic && !vm_read8(logic+0x20)) {
            auto guest=*ctx;guest.gpr[3]=logic;guest.gpr[4]=1;func_0002E748(&guest);drain(guest);
        }
    }
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    // The main application update runs before autosave scheduling even after
    // leaving Campaign, so later solo or Battle saves cannot inherit progress.
    if (!selected || selected->host || selected->epoch!=guest_progress_epoch) restore_guest_progress();
}

extern "C" void tb_campaign_round_enter(ppu_context*) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    attempt_object=0;
    if (!selected || !selected->room || !selected->peer_present) {
        restore_guest_progress();round_epoch=0;round_serial=0;return;
    }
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

extern "C" void tb_campaign_pause_update(ppu_context* ctx,uint32_t state) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present ||
        !guest_range(state,0x6dc) || vm_read32(state+0x6d8)!=1) return;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34)) return;
    const auto scene=vm_read32(app+0x20);
    if (!guest_range(scene,0xa8)) return;
    const auto menu=vm_read32(scene+0xa4);
    // The native pause menu root is menubackdrop, not the Friends overlay.
    const bool local_menu=guest_range(menu,0x80) && vm_read32(menu+0x64)==0xaadef0 && vm_read8(menu+0x78);
    const bool paused=tb_campaign_recovery_pending() || tb_campaign_input_pause(campaign_pause(local_menu));
    const auto logic=mission_object(ctx);
    if (logic && logic==attempt_object && bool(vm_read8(logic+0x20))!=paused) {
        auto guest=*ctx;guest.gpr[3]=logic;guest.gpr[4]=paused;
        func_0002E748(&guest);drain(guest);
    }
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
    if (!selected) return round_epoch?0:confirmed!=0;
    if (!selected->room || !selected->peer_present || !begin_attempt(ctx,*selected)) return 0;
    return tb_campaign_input_briefing(campaign_briefing_ready(confirmed!=0));
}

static void campaign_briefing_source(ppu_context* ctx,uint32_t offset) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present ||
        !guest_range(ctx->gpr[4],0x1c) || vm_read32(ctx->gpr[4]+0x14)) return;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34)) return;
    const auto scene=vm_read32(app+0x20);
    if (!guest_range(scene,0x1d50)) return;
    const auto chapters=vm_read32(scene+0x1d48),end=vm_read32(scene+0x1d4c);
    const auto index=vm_read32(app+0x2c);
    if (!guest_range(chapters,4) || end<=chapters || (end-chapters)%4 || end-chapters>40 ||
        index>=(end-chapters)/4 || !guest_range(chapters,end-chapters)) return;
    const auto chapter=vm_read32(chapters+index*4);
    if (!guest_range(chapter,0x68)) return;
    const auto missions=vm_read32(chapter+0x60),missions_end=vm_read32(chapter+0x64);
    if (!guest_range(missions,4) || missions_end<=missions || (missions_end-missions)%4 || missions_end-missions>20) return;
    const auto mission=vm_read32(missions);
    if (!guest_range(mission,0xe8)) return;
    // Reuse this chapter's native briefing content and frame when a mission
    // supplies no custom prologue. Do not mutate mission definitions or saves.
    const auto source=mission+offset;
    if (vm_read32(source+0x14) && vm_read32(source+0x14)<=4096) ctx->gpr[4]=source;
}

extern "C" void tb_campaign_briefing_source(ppu_context* ctx) {campaign_briefing_source(ctx,0xcc);}
extern "C" void tb_campaign_briefing_content_source(ppu_context* ctx) {campaign_briefing_source(ctx,0xb0);}

extern "C" int tb_campaign_results_ready(ppu_context* ctx,int confirmed) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected) return round_epoch?0:confirmed!=0;
    if (!selected->room || !selected->peer_present || round_epoch!=selected->epoch || !round_serial) return 0;
    // Native Continue increments the current app indices. Its debrief can be
    // polled again before the asynchronous scene change finishes, so consume
    // the committed transition once per actual mission object.
    if (transition_consumed) return 0;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34) || vm_read32(app+0x2c)!=attempt_chapter ||
        vm_read32(app+0x30)!=attempt_mission) return 0;
    const auto next=next_mission(ctx);
    if (!next) return 0;
    bool ready=false;
    continue_requested|=confirmed!=0;
    if (selected->host) {
        ready=campaign_offer_mission(campaign::MissionPhase::progression,next->chapter,next->mission,
                                     continue_requested,next->terminal);
    } else {
        const auto choice=campaign_mission_choice(campaign::MissionPhase::progression);
        if (!choice || choice->chapter!=next->chapter || choice->mission!=next->mission || choice->terminal!=next->terminal)
            return 0;
        campaign_apply_mission(campaign::MissionPhase::progression,choice->sequence,continue_requested);
        ready=campaign_committed_mission(campaign::MissionPhase::progression).has_value();
    }
    transition_consumed=ready;
    return ready;
}

extern "C" int tb_campaign_progression_ready(ppu_context*) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected) return round_epoch?0:1;
    if (!selected->room || !selected->peer_present || round_epoch!=selected->epoch) return 0;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34)) return 0;
    // This native label also updates ordinary play. Gate only a changed map;
    // otherwise initial countdown/gameplay and same-map retries must proceed.
    if (vm_read32(app+0x2c)==attempt_chapter && vm_read32(app+0x30)==attempt_mission) return 1;
    const auto choice=campaign_committed_mission(campaign::MissionPhase::progression);
    return choice && vm_read32(app+0x2c)==choice->chapter &&
        vm_read32(app+0x30)==choice->mission;
}

extern "C" void tb_campaign_controller_update(ppu_context* ctx) {
    using namespace tb::rpcn;
    const auto controller=ctx->gpr[3];
#if TB_DEVELOPER_DIAGNOSTICS
    static unsigned counts[16]={},traced_round=0,total=0;
    if(traced_round!=round_serial) {
        traced_round=round_serial;
        for(auto& count:counts)count=0;
    }
    if (round_epoch && std::getenv("TB_OFFLINE_TRACE") && guest_range(controller,0x7c) &&
        vm_read32(controller)==0xa76ac8 && total<16000 &&
        guest_range(attempt_object,0x24) && !vm_read8(attempt_object+0x20) &&
        !vm_read32(attempt_object+0x14)) {
        const auto slot=vm_read32(controller+0x30),actor=vm_read32(controller+0x38);
        if(slot<16 && counts[slot]<1200 && guest_range(actor,0x1b0)) {
            ++counts[slot];++total;
            std::fprintf(stderr,"[campaign-controller-frame] round=%u frame=%u slot=%u dt=%.17g x=%08x y=%08x hp=%08x input=%08x,%08x,%08x,%08x,%08x\n",
                round_serial,tb_campaign_input_frame(),slot,ctx->fpr[1],vm_read32(actor+0x130),
                vm_read32(actor+0x134),vm_read32(actor+0x1ac),vm_read32(controller+4),vm_read32(controller+8),
                vm_read32(controller+12),vm_read32(controller+16),vm_read32(controller+20));
        }
    }
#endif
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
    if (!selected || !selected->room || !selected->peer_present) {restore_guest_progress();return;}
    if (!guest_range(0xaf1b38,4)) return;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34)) return;
    const auto scene=vm_read32(app+0x20);
    if (!guest_range(scene,0x14dc)) return;
    if (!selected->host) capture_guest_progress(selected->epoch,scene);
    else restore_guest_progress();
    vm_write32(app+0x28,1);
    if (entered_match_epoch!=selected->epoch) {
        const auto chosen=campaign_committed_mission(campaign::MissionPhase::selection);
        vm_write32(app+0x2c,chosen?chosen->chapter:selected->selected.chapter);
        vm_write32(app+0x30,chosen?chosen->mission:selected->selected.mission);
        entered_match_epoch=selected->epoch;
    }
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


extern "C" int tb_campaign_scene_request(ppu_context* ctx) {
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present || selected->epoch!=round_epoch || !round_serial)
        return 0;
    const auto name=uint32_t(ctx->gpr[4]);
    const auto named=[&](const char* text) {
        for (unsigned i=0;;++i) {
            if (!guest_range(name+i,1) || vm_read8(name+i)!=uint8_t(text[i])) return false;
            if (!text[i]) return true;
        }
    };
    if (!named("StateRound") && !named("StateMatch")) return 0;
    const auto app=vm_read32(0xaf1b38);
    if (!guest_range(app,0x34) || vm_read32(app+0x28)!=1 || ctx->gpr[3]!=vm_read32(app+0x20)) return 0;
    const auto logic=mission_object(ctx);
    if (!logic || logic!=attempt_object || !vm_read8(logic+0x21)) return 0;
    const auto next=next_mission(ctx);
    if (!next || next->terminal) return 0; // Native failure/retry and final completion are separate paths.
    const auto choice=campaign_committed_mission(campaign::MissionPhase::progression);
    if (!choice || choice->chapter!=next->chapter || choice->mission!=next->mission || choice->terminal) {
        pending_scene=PendingScene{selected->epoch,round_serial,uint32_t(ctx->gpr[3]),name};
        return 1;
    }
    if (scene_transition_applied) return 1;
    // Native peer scene messages can overtake the RPCN commit. Preserve their
    // native loading/round handshake, but select the agreed Campaign mission
    // before the next state constructs its mission. Forcing StateMatch here
    // would introduce an extra guest-only online loading handshake.
    vm_write32(app+0x2c,choice->chapter);vm_write32(app+0x30,choice->mission);
    pending_scene.reset();scene_transition_applied=true;
    return 0;
}

extern "C" void tb_campaign_scene_flush(ppu_context* ctx) {
    if (!pending_scene) return;
    using namespace tb::rpcn;
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || selected->epoch!=pending_scene->epoch || pending_scene->round!=round_serial ||
        !selected->peer_present) {pending_scene.reset();return;}
    if (!campaign_committed_mission(campaign::MissionPhase::progression)) return;
    const auto request=*pending_scene;pending_scene.reset();
    auto guest=*ctx;guest.gpr[3]=request.scene;guest.gpr[4]=request.name;
    func_000F015C(&guest);drain(guest);
}

extern "C" void tb_campaign_damage_trace(ppu_context* ctx) {
#if TB_DEVELOPER_DIAGNOSTICS
    static unsigned count=0;
    if (!std::getenv("TB_OFFLINE_TRACE") || !round_epoch || count>=512) return;
    const auto actor=uint32_t(ctx->gpr[3]);
    if (!tb::rpcn::guest_range(actor,0xc50)) return;
    ++count;
    float hp=0,x=0,y=0;auto bits=vm_read32(actor+0x1ac);std::memcpy(&hp,&bits,4);
    bits=vm_read32(actor+0x130);std::memcpy(&x,&bits,4);bits=vm_read32(actor+0x134);std::memcpy(&y,&bits,4);
    const auto app=vm_read32(0xaf1b38),scene=vm_read32(app+0x20),state=vm_read32(scene+4);
    std::fprintf(stderr,"[campaign-damage] round=%u mission=%u:%u slot=%u hp=%.9g damage=%.9g pos=%.9g,%.9g phase=%u intro=%.9g lr=%08x source=%llx,%llx,%llx flag=%llu\n",
        round_serial,attempt_chapter,attempt_mission,vm_read32(actor+0x920),hp,ctx->fpr[1],x,y,vm_read32(state+0x6d8),
        0.,uint32_t(ctx->lr),(unsigned long long)ctx->gpr[4],(unsigned long long)ctx->gpr[5],(unsigned long long)ctx->gpr[6],(unsigned long long)ctx->gpr[7]);
#endif
}
