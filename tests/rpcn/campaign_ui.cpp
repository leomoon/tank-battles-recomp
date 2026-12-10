#include "ppu_recomp.h"
#include "fps_overlay.h"
#include "rpcn/campaign_ui_bridge.h"
#include "rpcn/matching_data.h"
#include "rpcn/matching.h"
#include <array>
#include <cassert>
#include <cstring>

static std::array<uint8_t,0xb00000> memory;
static unsigned creates=0,transitions=0,toasts=0,leaves=0,readiness=0,deletes=0;
static unsigned starts=0,pad_deletes=0,owner_status=0,next_matching=0;
static bool online=true;
static bool outcome_ready=false;
static bool briefing_ready=false,briefing_confirmed=false;
static unsigned begun_round=0;
static unsigned mission_object=0xf000;
static bool mission_choice_ready=false;
static bool progression_choice=false,progression_ready=false;
static uint8_t progression_chapter=1,progression_mission=3;
static bool progression_terminal=false;
static unsigned failed_objectives=0;
static unsigned applied_missions=0,map_loads=0;
static bool recovery_panel=false;
static unsigned recovery_panels=0,scene_returns=0;
static uint32_t recovery_buttons=0;
extern "C" {
uint8_t vm_read8(uint64_t a) {return memory.at(a);}
uint16_t vm_read16(uint64_t a) {return (vm_read8(a)<<8)|vm_read8(a+1);}
uint32_t vm_read32(uint64_t a) {return (uint32_t(vm_read16(a))<<16)|vm_read16(a+2);}
void vm_write8(uint64_t a,uint8_t v) {memory.at(a)=v;}
void vm_write16(uint64_t a,uint16_t v) {vm_write8(a,v>>8);vm_write8(a+1,v);}
void vm_write32(uint64_t a,uint32_t v) {vm_write16(a,v>>16);vm_write16(a+2,v);}
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*)=nullptr;
void tb_campaign_input_begin(uint64_t,uint32_t,unsigned,unsigned) {}
int tb_campaign_input_briefing(int ready) {return ready;}
int tb_campaign_input_pause(int paused) {return paused;}
unsigned tb_campaign_input_frame() {return 0;}
void ps3_indirect_call(ppu_context* c) {
    if (c->ctr==0x6789) {assert(c->gpr[3]==0xd000);++pad_deletes;return;}
    if (c->ctr==0x5678) {assert(c->gpr[3]==0x9000);++deletes;return;}
    assert(c->ctr==0x1234 && c->gpr[3]==0x8000 && c->gpr[4]==0x9000);++transitions;
}
int tb_campaign_level_event(ppu_context*);
int tb_campaign_join_level(ppu_context*);
void tb_campaign_level_label(ppu_context*);
void tb_campaign_create_join_menu(ppu_context*);
void tb_campaign_match_enter(ppu_context*);
void tb_campaign_start_or_solo(ppu_context*);
void tb_campaign_widget_destroy(ppu_context*);
void tb_campaign_controller_update(ppu_context*);
void tb_campaign_round_enter(ppu_context*);
void tb_campaign_attempt_update(ppu_context*);
int tb_campaign_finish_ready(ppu_context*);
int tb_campaign_briefing_ready(ppu_context*,int);
void tb_campaign_briefing_source(ppu_context*);
void tb_campaign_briefing_content_source(ppu_context*);
int tb_campaign_results_ready(ppu_context*,int);
int tb_campaign_progression_ready(ppu_context*);
void tb_campaign_save_payload(ppu_context*);
void tb_campaign_progress_cleanup(ppu_context*);
void tb_campaign_intentional_exit(ppu_context*);
int tb_campaign_scene_request(ppu_context*);
void tb_campaign_scene_flush(ppu_context*);
}
namespace tb::rpcn {
bool guest_range(uint64_t a,uint64_t n) {return a>=0x1000 && a<=memory.size() && n<=memory.size()-a;}
Relationships relationships() {Relationships who;who.endpoint="server";who.npid="Guest";who.generation=1;return who;}
bool select_campaign(uint8_t chapter,uint8_t mission) {assert(chapter==1 && mission==2);return online;}
void campaign_begin_round(uint32_t round,uint8_t chapter,uint8_t mission) {begun_round=round;assert(chapter==1 && mission==2);}
bool campaign_final_time(uint32_t& bits) {if(!outcome_ready)return false;bits=0x422c0000;return true;}
bool campaign_briefing_ready(bool confirmed) {briefing_confirmed|=confirmed;return briefing_ready;}
bool campaign_pause(bool open) {return open;}
bool campaign_control_failed() {return false;}
bool campaign_offer_mission(campaign::MissionPhase,uint8_t chapter,uint8_t mission,bool,bool) {
    assert(chapter==1 && mission==2);return mission_choice_ready;
}
std::optional<campaign::MissionChange> campaign_mission_choice(campaign::MissionPhase phase) {
    if (phase==campaign::MissionPhase::progression && progression_choice)
        return campaign::MissionChange{99,1,begun_round,progression_chapter,progression_mission,phase,campaign::MissionAction::offer,progression_terminal};
    return {};
}
bool campaign_apply_mission(campaign::MissionPhase,uint32_t,bool) {++applied_missions;return true;}
std::optional<campaign::MissionChange> campaign_committed_mission(campaign::MissionPhase phase) {
    if (phase==campaign::MissionPhase::progression)
        return progression_ready?campaign_mission_choice(phase):std::nullopt;
    if (!mission_choice_ready) return {};
    return campaign::MissionChange{99,1,0,1,2};
}
}
void func_000DCE84(ppu_context*) {assert(false);}
void func_000C4F50(ppu_context* c) {vm_write32(0x9064,0xaae108);vm_write32(0x9000,0x9300);vm_write32(0x9304,0x9400);vm_write32(0x9400,0x5678);c->gpr[3]=0x9000;}
void func_000C6B1C(ppu_context* c) {c->gpr[3]=0x5000;}
void func_000DE4C0(ppu_context* c) {assert(c->gpr[3]==0xa100 && c->gpr[5]==1);++readiness;if(next_matching)vm_write32(0xa3bc,next_matching);vm_write8(0x1464,0);vm_write8(0x20a0,0);}
void func_000DD370(ppu_context* c) {assert(c->gpr[3]==0xa100);++starts;vm_write32(0xa3bc,2);}
void func_000D5F34(ppu_context* c) {c->gpr[3]=0x9000;}
void func_001694C8(ppu_context* c) {c->gpr[3]=0xa000;}
void func_00169284(ppu_context* c) {assert(c->gpr[3]==0xa000 && c->gpr[4]<=1);}
void func_00154508(ppu_context* c) {c->gpr[3]=0xb000;}
void func_001AF47C(ppu_context* c) {assert(c->gpr[3]==0xb000);c->gpr[3]=16;}
void func_00156924(ppu_context* c) {assert(c->gpr[3]==0xb000 && c->gpr[4]==16 && !c->gpr[5]);c->gpr[3]=0;}
void func_00154150(ppu_context* c) {assert(c->gpr[3]==0xb000 && c->gpr[4]==2);}
void func_001551EC(ppu_context* c) {assert(c->gpr[3]==0xb000 && c->gpr[4]<2);c->gpr[3]=owner_status;}
void func_00034EDC(ppu_context* c) {assert(c->gpr[3]==0x2000+0x152c);}
void func_0001F2E4(ppu_context* c) {c->gpr[3]=0x2000+0x152c;}
void func_00033AB0(ppu_context* c) {c->gpr[3]=mission_object;}
void func_0002DB30(ppu_context* c) {c->gpr[3]=failed_objectives;}
void func_0002E748(ppu_context* c) {vm_write8(c->gpr[3]+0x20,c->gpr[4]);}
void func_001536A0(ppu_context* c) {assert(c->gpr[3]==0xb000);++leaves;}
void func_000B4CB0(ppu_context* c) {assert(c->gpr[3]==0);++creates;c->gpr[3]=0x9000;}
void func_0001A1EC(ppu_context* c) {assert(c->gpr[3]==0x1000);c->gpr[3]=0x8000;}
void func_0014B1D4(ppu_context* c) {c->gpr[3]=vm_read32(c->gpr[3]+0x2bc);}
void tb_show_network_toast(const char*,const char*) {++toasts;}
bool tb_panel_visible(InvitePicker kind) {return kind==InvitePicker::campaign_recovery && recovery_panel;}
void tb_panel_show(InvitePicker kind,std::span<const std::string> choices,size_t) {
    assert(kind==InvitePicker::campaign_recovery && !choices.empty());recovery_panel=true;++recovery_panels;
}
void tb_panel_update(InvitePicker,std::span<const std::string>,size_t) {}
void tb_panel_close() {recovery_panel=false;}
void tb_panel_close_if(InvitePicker kind) {if(kind==InvitePicker::campaign_recovery)recovery_panel=false;}
void tb_friends_panel_close() {}
uint32_t tb_panel_take_input() {auto buttons=recovery_buttons;recovery_buttons=0;return buttons;}
void func_000F015C(ppu_context* c) {
    assert(c->gpr[3]==0x2000);
    if (c->gpr[4]==0xa3e180) {++scene_returns;return;}
    if (tb_campaign_scene_request(c)) return;
    assert(c->gpr[4]==0x19000);++map_loads; // Preserve native StateRound, including its handshake.
}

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
    ppu_context solo{};tb_campaign_start_or_solo(&solo);assert(solo.gpr[3]==0x9000);
    assert(!tb_campaign_briefing_ready(&solo,0) && tb_campaign_briefing_ready(&solo,1));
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
    vm_write32(0xc000,0xa76ac8);vm_write32(0xc030,0);vm_write32(0xc074,0xd000);
    vm_write32(0xd000,0xa76af8);vm_write32(0xa76afc,0xe000);vm_write32(0xe000,0x6789);
    auto controller=ctx;controller.gpr[3]=0xc000;
    tb_campaign_controller_update(&controller);assert(vm_read32(0xc074)==0xd000 && !pad_deletes);
    owner_status=2;tb_campaign_controller_update(&controller);assert(vm_read32(0xc074)==0xd000);
    owner_status=1;tb_campaign_controller_update(&controller);
    assert(!vm_read32(0xc074) && pad_deletes==1 && controller.gpr[3]==0xc000);
    tb_campaign_controller_update(&controller);assert(pad_deletes==1);
    vm_write32(0xc074,0xd000);vm_write32(0xd000,0xa773d8);
    tb_campaign_controller_update(&controller);assert(vm_read32(0xc074)==0xd000); // Preserve AI.
    vm_write32(0xd000,0xa76af8);vm_write32(0xc030,4);
    tb_campaign_controller_update(&controller);assert(vm_read32(0xc074)==0xd000); // Human slots only.
    tb_campaign_start_or_solo(&ctx);assert(ctx.gpr[3]==0); // Guest cannot enter independently.
    tb_campaign_create_join_menu(&ctx);assert(ctx.gpr[3]==0x5000);
    widget(0xa100,"matching");vm_write32(0xa100,0xa77e18);child(0x9000,0xa100);
    vm_write32(0x4110,0x4120);vm_write32(0x4120,0x4100);vm_write32(0x4128,0x9000);
    ctx.gpr[3]=0x5000;ctx.gpr[4]=0x5000;ctx.gpr[5]=1;
    vm_write8(0x1464,1);
    vm_write8(0x20a0,1);
    assert(!tb_campaign_level_event(&ctx) && readiness==1 && !vm_read8(0x1464));
    assert(vm_read8(0x20a0)==1); // Preserve an in-flight native confirm transition.
    vm_write8(0x20a0,0);
    ctx.gpr[3]=0x6000;tb_campaign_widget_destroy(&ctx);assert(deletes==0);
    ctx.gpr[3]=0x5000;tb_campaign_widget_destroy(&ctx);assert(deletes==1);
    tb_campaign_widget_destroy(&ctx);assert(deletes==1);
    assert(!tb_campaign_level_event(&ctx) && readiness==1); // Destruction retires private protocol controls.
    tb_campaign_match_enter(&ctx);
    assert(vm_read32(0x2000+0xfb8+0x520)==2);
    vm_write8(0x2000+0x1e00,42); // Change only the guest's transient runtime progress.
    vm_write32(0x17404,0x18000);auto save=ctx;save.gpr[30]=0x17000;
    vm_write8(0x18000,42);vm_write8(0x181f8,42);tb_campaign_save_payload(&save);
    assert(vm_read8(0x18000)==0 && vm_read8(0x181f8)==0); // Both serialized copies retain pre-join progress.
    tb_campaign_round_enter(&ctx);assert(!begun_round);
    assert(!tb_campaign_briefing_ready(&ctx,0) && !briefing_confirmed);
    assert(begun_round==1);
    assert(!tb_campaign_briefing_ready(&ctx,1) && briefing_confirmed);
    briefing_ready=true;assert(tb_campaign_briefing_ready(&ctx,0));
    assert(!tb_campaign_finish_ready(&ctx));
    outcome_ready=true;assert(tb_campaign_finish_ready(&ctx) && vm_read32(0xf004)==0x422c0000);
    vm_write32(0x1030,3);assert(!tb_campaign_finish_ready(&ctx));vm_write32(0x1030,2);
    // A native failed-attempt retry allocates another mission object without
    // re-entering the outer round. It must retire both the old release and time.
    mission_object=0xf100;briefing_ready=false;outcome_ready=false;
    assert(!tb_campaign_finish_ready(&ctx));
    assert(!tb_campaign_briefing_ready(&ctx,0) && begun_round==2);
    assert(!tb_campaign_briefing_ready(&ctx,0) && begun_round==2);
    assert(!tb_campaign_finish_ready(&ctx));
    outcome_ready=true;assert(tb_campaign_finish_ready(&ctx) && vm_read32(0xf104)==0x422c0000);
    tb_campaign_round_enter(&ctx);
    assert(!tb_campaign_finish_ready(&ctx));
    // Later missions may skip briefing entirely. Their ordinary update must
    // still establish completion authority, without waiting for a briefing poll.
    tb_campaign_attempt_update(&ctx);assert(begun_round==3);
    assert(!tb_campaign_briefing_ready(&ctx,0) && begun_round==3);
    vm_write32(0x2000+0x1d48,0x16000);vm_write32(0x2000+0x1d4c,0x16008);
    vm_write32(0x16004,0x16100);vm_write32(0x16160,0x16200);vm_write32(0x16164,0x16214);
    assert(!tb_campaign_results_ready(&ctx,0));
    progression_choice=true;
    assert(!tb_campaign_results_ready(&ctx,1) && applied_missions==1); // Guest requests shared Continue; it still waits for the host commit.
    progression_ready=true;
    assert(tb_campaign_results_ready(&ctx,0) && tb_campaign_progression_ready(&ctx));
    assert(vm_read32(0x1030)==2); // Only the original native Continue advances the level.
    assert(!tb_campaign_results_ready(&ctx,0)); // One commit cannot advance twice, even before indices change.
    assert(!tb_campaign_results_ready(&ctx,1)); // A held/repeated confirm cannot replay it.
    vm_write32(0x1030,3);
    assert(!tb_campaign_results_ready(&ctx,0)); // Loading still uses the old mission object.
    tb_campaign_attempt_update(&ctx);assert(begun_round==3); // Old object during next-map loading.
    assert(tb_campaign_progression_ready(&ctx));
    vm_write32(0x1030,2);vm_write32(0x16164,0x161ff);
    assert(!tb_campaign_results_ready(&ctx,0)); // Malformed title table cannot authorize a map.
    vm_write32(0x16164,0x16214);
    // Crossing a chapter is permitted only after its last mission. Native
    // tables, rather than an unconditional chapter jump, determine that edge.
    mission_object=0xf200;tb_campaign_attempt_update(&ctx);assert(begun_round==4);
    progression_chapter=2;progression_mission=0;
    assert(!tb_campaign_results_ready(&ctx,0)); // Current chapter still has levels 3 and 4.
    vm_write32(0x16164,0x1620c); // Current level 2 is now the last of three.
    vm_write32(0x2000+0x1d4c,0x1600c); // One more chapter exists.
    assert(tb_campaign_results_ready(&ctx,0));
    assert(!tb_campaign_results_ready(&ctx,0));
    mission_object=0xf300;tb_campaign_attempt_update(&ctx);assert(begun_round==5);
    vm_write32(0x2000+0x1d4c,0x16008); // Final chapter, final mission.
    progression_chapter=1;progression_mission=2;progression_terminal=true;
    assert(tb_campaign_results_ready(&ctx,0));
    assert(!tb_campaign_results_ready(&ctx,1)); // Terminal completion is also single-use.
    mission_object=0xf400;tb_campaign_attempt_update(&ctx);assert(begun_round==6);
    failed_objectives=1;
    assert(tb_campaign_results_ready(&ctx,0)); // Native failure exits, it cannot advance to another map.
    assert(!tb_campaign_results_ready(&ctx,0));
    failed_objectives=0;
    outcome_ready=false;assert(!tb_campaign_finish_ready(&ctx));
    vm_write32(0x2000+0xfb8+0x520,1);
    assert(!claim_ui_shortcut()); // Guests use Friends, not another host invitation.
    ctx.gpr[3]=1;tb_campaign_level_label(&ctx);assert(ctx.gpr[3]==0);
    vm_write32(0x2000+0xfb8+0x520,2);vm_write8(0x5078,0);
    assert(!campaign::capture_guest_level_input()); // Gameplay inputs stay available.
    vm_write8(0x5078,1);campaign::sessions.clear();
    tb_campaign_progress_cleanup(&ctx);
    assert(vm_read8(0x2000+0x1e00)==0); // Restore before the next native autosave is scheduled.
    vm_write8(0x18000,19);vm_write8(0x181f8,19);tb_campaign_save_payload(&save);
    assert(vm_read8(0x18000)==19 && vm_read8(0x181f8)==19); // Later solo saves use their real payload.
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
    ctx.gpr[3]=0x5000;tb_campaign_match_enter(&ctx);
    assert(vm_read32(0x2000+0xfb8+0x520)==1); // No second human before a peer is present.
    campaign::sessions.peer(host->epoch,true);
    tb_campaign_match_enter(&ctx);
    vm_write8(0x18000,23);vm_write8(0x181f8,23);tb_campaign_save_payload(&save);
    assert(vm_read8(0x18000)==23 && vm_read8(0x181f8)==23); // Host saves keep native progress.
    campaign::invitation_failed();ctx.gpr[3]=0x5000;
    assert(!tb_campaign_level_event(&ctx) && leaves==before_cancel+1); // Keep a joined peer.
    campaign::sessions.peer(host->epoch+1,false);
    assert(campaign::sessions.snapshot("server","Guest",1)->peer_present);
    ctx.gpr[3]=0x5000;tb_campaign_create_join_menu(&ctx);
    ctx.gpr[3]=0x5000;tb_campaign_start_or_solo(&ctx);assert(ctx.gpr[3]==0);
    assert(campaign::capture_guest_level_input()); // Freeze host selection during start.
    ctx.gpr[3]=0x5000;ctx.gpr[5]=1;assert(!tb_campaign_level_event(&ctx) && starts==0);
    mission_choice_ready=true; // Peer has applied and acknowledged both indices.
    ctx.gpr[3]=0x5000;ctx.gpr[5]=1;assert(!tb_campaign_level_event(&ctx) && starts==1);
    next_matching=5;
    ctx.gpr[3]=0x5000;assert(tb_campaign_level_event(&ctx));
    assert(vm_read32(0x2000+0xfb8+0x520)==2 && !campaign::capture_guest_level_input());
    const auto started_transitions=transitions;
    ctx.gpr[3]=0x5000;assert(!tb_campaign_level_event(&ctx) && transitions==started_transitions);
    assert(vm_read32(0x2000+0xfb8+0x520)==2); // Old selector updates cannot reset gameplay.
    tb_campaign_widget_destroy(&ctx);
    campaign::sessions.clear();
    assert(!tb_campaign_finish_ready(&ctx)); // Lost Campaign cannot apply solo rewards.
    tb_campaign_round_enter(&ctx);
    assert(tb_campaign_finish_ready(&ctx)); // A newly entered solo round is unaffected.
    assert(vm_read8(0x2000+0x1e00)==0); // Guest transient progress cannot leak into later solo saves.
    // A malformed child cycle must terminate and refuse to claim the shortcut.
    vm_write32(0x4100+16,0x4100+16);
    assert(!claim_ui_shortcut());
    // Loss while waiting, playing or in results shares one owner and one exit.
    assert(campaign::sessions.begin(chosen,"server","Guest",1,0,true));
    host=campaign::sessions.snapshot("server","Guest",1);
    assert(campaign::sessions.bind(host->epoch,25,chosen));
    campaign::sessions.peer(host->epoch,true);
    tb_campaign_progress_cleanup(&ctx);assert(!recovery_panel);
    campaign::sessions.peer(host->epoch,false);
    tb_campaign_progress_cleanup(&ctx);assert(recovery_panel && recovery_panels==1);
    tb_campaign_progress_cleanup(&ctx);assert(recovery_panels==1);
    recovery_buttons=0x2000;tb_campaign_progress_cleanup(&ctx);
    assert(!recovery_panel && scene_returns==1);
    tb_campaign_progress_cleanup(&ctx);assert(!recovery_panel && recovery_panels==1 && scene_returns==1);
    assert(campaign::sessions.begin(chosen,"server","Guest",1,26,false));
    host=campaign::sessions.snapshot("server","Guest",1);
    assert(campaign::sessions.bind(host->epoch,26,chosen));
    tb_campaign_progress_cleanup(&ctx);assert(!recovery_panel);
    campaign::sessions.clear();tb_campaign_progress_cleanup(&ctx);
    assert(recovery_panel && recovery_panels==2);
    recovery_buttons=0x4000;tb_campaign_progress_cleanup(&ctx);
    assert(!recovery_panel && scene_returns==2);
    tb_campaign_progress_cleanup(&ctx);assert(recovery_panels==2 && scene_returns==2);

    assert(campaign::sessions.begin(chosen,"server","Guest",1,0,true));
    host=campaign::sessions.snapshot("server","Guest",1);
    assert(campaign::sessions.bind(host->epoch,27,chosen));campaign::sessions.peer(host->epoch,true);
    tb_campaign_progress_cleanup(&ctx);tb_campaign_intentional_exit(&ctx);
    tb_campaign_progress_cleanup(&ctx);
    assert(!recovery_panel && recovery_panels==2); // Voluntary native quit is not a remote departure.
    assert(campaign::sessions.begin(chosen,"server","Guest",1,0,true));
    host=campaign::sessions.snapshot("server","Guest",1);
    assert(campaign::sessions.bind(host->epoch,28,chosen));campaign::sessions.peer(host->epoch,true);
    tb_campaign_progress_cleanup(&ctx);tb_campaign_create_join_menu(&ctx);
    ctx.gpr[3]=0x5000;ctx.gpr[5]=6;
    assert(!tb_campaign_level_event(&ctx));
    assert(!campaign::sessions.snapshot("server","Guest",1));
    tb_campaign_progress_cleanup(&ctx);assert(!recovery_panel && recovery_panels==2);

    // Reproduce the actual UDP-before-room-commit path: no local debrief hook
    // has run, but the peer requests StateRound with the old mission selected.
    assert(campaign::sessions.begin(chosen,"server","Guest",1,29,false));
    host=campaign::sessions.snapshot("server","Guest",1);assert(campaign::sessions.bind(host->epoch,29,chosen));
    tb_campaign_match_enter(&ctx);tb_campaign_round_enter(&ctx);
    mission_object=0xf500;tb_campaign_attempt_update(&ctx);
    // Missions without a custom prologue still need a visible native panel.
    vm_write32(0x16200,0x16500);vm_write32(0x165cc+0x14,53);vm_write32(0x165b0+0x14,43);
    auto briefing=ctx;briefing.gpr[4]=0x17000;
    tb_campaign_briefing_source(&briefing);assert(briefing.gpr[4]==0x165cc);
    briefing.gpr[4]=0x17000;
    tb_campaign_briefing_content_source(&briefing);assert(briefing.gpr[4]==0x165b0);
    vm_write32(0x17000+0x14,37);briefing.gpr[4]=0x17000;
    tb_campaign_briefing_source(&briefing);assert(briefing.gpr[4]==0x17000); // Custom sprite preserved.
    vm_write32(0x17000+0x14,0);
    vm_write32(0x2000+0x1d4c,0x16008);vm_write32(0x16164,0x16214);
    vm_write8(mission_object+0x21,1);
    std::memcpy(memory.data()+0x19000,"StateRound",11);
    auto scene_request=ctx;scene_request.gpr[3]=0x2000;scene_request.gpr[4]=0x19000;
    progression_chapter=1;progression_mission=3;progression_terminal=false;progression_ready=false;
    assert(tb_campaign_scene_request(&scene_request));
    assert(vm_read32(0x1030)==2 && !map_loads);
    tb_campaign_scene_flush(&ctx);assert(!map_loads); // No early load or restarted old briefing.
    progression_ready=true;tb_campaign_scene_flush(&ctx);
    assert(map_loads==1 && vm_read32(0x102c)==1 && vm_read32(0x1030)==3);
    tb_campaign_scene_flush(&ctx);assert(map_loads==1);
    scene_request.gpr[4]=0x19000;
    assert(tb_campaign_scene_request(&scene_request)); // Duplicate request cannot load twice.
    campaign::sessions.clear();tb_campaign_round_enter(&ctx);
    tb_campaign_briefing_source(&briefing);assert(briefing.gpr[4]==0x17000); // Solo remains native.
    assert(!tb_campaign_scene_request(&scene_request)); // Genuine solo scene changes remain native.

}
