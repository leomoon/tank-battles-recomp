#include "ppu_recomp.h"
#include "rpcn/campaign_ui_bridge.h"
#include "rpcn/campaign_recovery.h"
#include "rpcn/matching.h"
#include "rpcn/matching_data.h"
#include "fps_overlay.h"
#include <chrono>
#include <cstring>
#include <optional>
#include <cstdio>
#include "diagnostics_policy.h"
#include "host_services.h"
#include <vector>

extern "C" void ps3_indirect_call(ppu_context*);
extern "C" void tb_campaign_release_waiting(ppu_context*);
extern "C" void tb_campaign_intentional_exit(ppu_context*);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

extern void func_000B4CB0(ppu_context*);
extern void func_0001A1EC(ppu_context*);
extern void func_001694C8(ppu_context*);
extern void func_00169284(ppu_context*);
extern void func_0014B1D4(ppu_context*);
extern void func_000DCE84(ppu_context*);
extern void func_00154508(ppu_context*);
extern void func_001536A0(ppu_context*);
extern void func_00154150(ppu_context*);
extern void func_001AF47C(ppu_context*);
extern void func_00156924(ppu_context*);
extern void func_000C4F50(ppu_context*);
extern void func_000C6B1C(ppu_context*);
extern void func_000DE4C0(ppu_context*);
extern void func_000D5F34(ppu_context*);
extern void func_000DD370(ppu_context*);
extern void func_000F015C(ppu_context*);

namespace {
using namespace tb::rpcn;
constexpr uint32_t application=0xaf1b38,level_callback=0xaae228;
uint32_t pending_menu=0;
uint64_t invite_epoch=0,entered_guest_epoch=0,cancel_epoch=0,waiting_epoch=0;
uint32_t waiting_menu=0,waiting_level=0;
bool campaign_started=false;
bool host_start=false;
bool starting=false;
bool restore_selection=false;
campaign::Recovery recovery;
bool recovery_shown=false,solo_return_pending=false;
size_t recovery_choice=0;
std::chrono::steady_clock::time_point solo_return_deadline;
std::chrono::steady_clock::time_point start_deadline;
uint32_t last_matching_state=~0u;
void drain(ppu_context& ctx) {
    while (g_trampoline_fn) {
        const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&ctx);
    }
}
std::optional<campaign::Selection> selection() {
    const auto who=relationships();
    return campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
}
void trace(const char* event,uint64_t a=0,uint64_t b=0) {
#if TB_DEVELOPER_DIAGNOSTICS
    const auto setting=tb_runtime_getenv("TB_OFFLINE_TRACE");
    if (setting && setting[0]=='1') std::fprintf(stderr,"[campaign-ui] %s a=0x%llx b=0x%llx\n",event,static_cast<unsigned long long>(a),static_cast<unsigned long long>(b));
#endif
}
std::chrono::steady_clock::time_point pending_deadline;

uint32_t app() {
    if (!guest_range(application,4)) return 0;
    const auto value=vm_read32(application);
    return guest_range(value,0x34)?value:0;
}
std::vector<uint32_t> children(uint32_t widget) {
    std::vector<uint32_t> result;
    if (!guest_range(widget,0x80)) return result;
    const auto head=vm_read32(widget+0x28);
    if (!guest_range(head,12)) return result;
    auto node=vm_read32(head);
    for (unsigned i=0;node!=head && i<64;++i) {
        if (!guest_range(node,12)) return {};
        const auto child=vm_read32(node+8);
        if (!guest_range(child,0x80)) return {};
        result.push_back(child);
        node=vm_read32(node);
    }
    if (node!=head) return {};
    return result;
}
bool named(uint32_t widget,const char* name) {
    if (!guest_range(widget,0x30)) return false;
    const auto size=vm_read32(widget+0x18),capacity=vm_read32(widget+0x1c);
    if (size!=std::strlen(name)) return false;
    const auto data=capacity<=15?widget+8:vm_read32(widget+8);
    if (!guest_range(data,size)) return false;
    for (unsigned i=0;i<size;++i) if (vm_read8(data+i)!=static_cast<unsigned char>(name[i])) return false;
    return true;
}
uint32_t find_bounded(uint32_t widget,const char* name,unsigned& budget,unsigned depth=0) {
    if (!budget) return 0;
    --budget;
    if (depth>8 || !guest_range(widget,0x80) || !vm_read8(widget+0x78)) return 0;
    if (named(widget,name)) return widget;
    for (auto child:children(widget)) if (auto value=find_bounded(child,name,budget,depth+1)) return value;
    return 0;
}
uint32_t find(uint32_t widget,const char* name) {
    unsigned budget=256;
    return find_bounded(widget,name,budget);
}
uint32_t selected_index(ppu_context* ctx,uint32_t widget) {
    auto guest=*ctx;guest.gpr[3]=widget;func_0014B1D4(&guest);drain(guest);
    return guest.gpr[3];
}
bool select_index(ppu_context* ctx,uint32_t widget,unsigned index) {
    if (selected_index(ctx,widget)==index) return true;
    const auto items=children(widget);
    if (index>=items.size()) return false;
    const auto show=[&](uint32_t item,bool visible) {
        if (!guest_range(item,0x80)) return false;
        const auto table=vm_read32(item);
        if (!guest_range(table,0x24)) return false;
        const auto opd=vm_read32(table+0x20);
        if (!guest_range(opd,8)) return false;
        auto guest=*ctx;guest.gpr[3]=item;guest.gpr[4]=visible;guest.gpr[5]=1;
        guest.ctr=vm_read32(opd);guest.gpr[2]=vm_read32(opd+4);
        ps3_indirect_call(&guest);drain(guest);return true;
    };
    // Show the desired item before hiding its predecessor. Native radio lists
    // keep one item active and otherwise restore the previous selection.
    if (!show(items[index],true)) return false;
    for (unsigned i=0;i<items.size();++i)
        if (i!=index && !show(items[i],false)) return false;
    return selected_index(ctx,widget)==index;
}
bool apply_selection(ppu_context* ctx,uint32_t level,uint8_t chapter,uint8_t mission) {
    const auto chapters=find(level,"Chapters");
    if (!chapters || !select_index(ctx,chapters,chapter)) return false;
    const auto missions=find(level,"levellist");
    if (!missions || !select_index(ctx,missions,mission)) return false;
    vm_write32(app()+0x2c,chapter);vm_write32(app()+0x30,mission);
    return true;
}
uint32_t active_level() {
    if (campaign_started && selection()) return 0;
    const auto a=app();
    if (!a || vm_read32(a+0x28)!=1) return 0;
    const auto scene=vm_read32(a+0x20);
    if (!guest_range(scene,0x14dc) || (vm_read32(scene+0xfb8+0x520)!=1 && !selection())) return 0;
    const auto root=vm_read32(scene+0xa4);
    const auto level=find(root,"localmultiplayermap");
    return level && vm_read32(level+0x64)==level_callback?level:0;
}
bool request_invite() {
    const auto level=active_level();
    trace("shortcut",level);
    if (!level) return false;
    const auto current=selection();
    if (current && !current->host) return false;
    if (current && !current->room) return true; // Keep the in-flight room creation.
    pending_menu=level;
    pending_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    return true;
}
bool guest_level_input() {
    if (!active_level()) return false;
    const auto current=selection();
    return current && current->room && (!current->host || starting);
}
void invitation_failed() {
    const auto current=selection();
    if (current && current->host && !current->peer_present) cancel_epoch=current->epoch;
}
struct Register {
    Register() {
        campaign::ui_shortcut.store(request_invite,std::memory_order_release);
        campaign::ui_guest_input.store(guest_level_input,std::memory_order_release);
        campaign::ui_invite_failed.store(invitation_failed,std::memory_order_release);
    }
} registration;
}

extern "C" int tb_campaign_level_event(ppu_context* ctx) {
    if (ctx->gpr[5]==6 && ctx->gpr[3]==waiting_level && !starting && last_matching_state!=5) {
        // Native selector deactivation from Back is an intentional local exit,
        // unlike a peer departure. The hidden online protocol must leave too.
        tb_campaign_intentional_exit(ctx);
        const auto a=app(),scene=a?vm_read32(a+0x20):0;
        if (guest_range(scene,0x14dc)) vm_write32(scene+0xfb8+0x520,1);
        auto guest=*ctx;func_001694C8(&guest);drain(guest);
        guest.gpr[4]=0;func_00169284(&guest);drain(guest);
        func_00154508(&guest);drain(guest);func_001536A0(&guest);drain(guest);
    }
    if (campaign_started && selection()) return 0;
    if (active_level()==ctx->gpr[3] && selection()) {
        const auto scene=vm_read32(app()+0x20);
        vm_write32(scene+0xfb8+0x520,1);
    }
    if (waiting_menu && !campaign_started && ctx->gpr[5]==1 && active_level()==ctx->gpr[3]) {
        const auto current=selection();
        if (!current || current->epoch!=waiting_epoch) tb_campaign_release_waiting(ctx);
        else {
            const auto a=app();
            if (ctx->gpr[3]!=waiting_level || !guest_range(waiting_menu,0x80) || vm_read32(waiting_menu+0x64)!=0) {
                waiting_menu=0;return 0;
            }
            if (restore_selection && apply_selection(ctx,waiting_level,current->selected.chapter,current->selected.mission))
                restore_selection=false;
            if (!current->host) {
                if (const auto choice=campaign_mission_choice(campaign::MissionPhase::selection);
                    choice && apply_selection(ctx,waiting_level,choice->chapter,choice->mission))
                    campaign_apply_mission(campaign::MissionPhase::selection,choice->sequence);
            }
            // The matching widget owns the existing setup/start protocol. Its
            // update normally stops when a different menu is on top. Keep only
            // that protocol running beneath the visible Campaign selector.
            uint32_t matching=0;
            for (auto child:children(waiting_menu)) if (named(child,"matching")) {matching=child;break;}
            if (matching && guest_range(matching,0x590) && vm_read32(matching)==0xa77e18) {
                const auto scene=vm_read32(a+0x20);
                const auto transition=vm_read8(scene+0xa0);
                auto guest=*ctx;func_00154508(&guest);guest.gpr[4]=2;func_00154150(&guest);drain(guest);
                guest=*ctx;guest.gpr[3]=matching;
                const auto delta_bits=vm_read32(0xae9df0);
                float delta;std::memcpy(&delta,&delta_bits,sizeof delta);
                guest.fpr[1]=delta;
                func_000DE4C0(&guest);drain(guest);
                // The private Battle protocol owns a separate countdown UI.
                // Preserve the visible selector's in-flight menu transition.
                vm_write8(a+0x464,0);
                vm_write8(scene+0xa0,transition);
                const auto state=vm_read32(matching+0x2bc);
                if (state!=last_matching_state) {last_matching_state=state;trace("readiness",state,current->host);}
                guest=*ctx;func_00154508(&guest);guest.gpr[4]=2;func_00154150(&guest);drain(guest);
                const auto chapters=find(waiting_level,"Chapters"),missions=find(waiting_level,"levellist");
                bool choice_ready=false;
                if (current->host && !restore_selection && chapters && missions) {
                    const auto chapter=selected_index(ctx,chapters),mission=selected_index(ctx,missions);
                    if (chapter<10 && mission<5) {
                        vm_write32(a+0x2c,chapter);vm_write32(a+0x30,mission);
                        choice_ready=campaign_offer_mission(campaign::MissionPhase::selection,chapter,mission,host_start);
                    }
                }
                if (current->host && host_start && current->peer_present && choice_ready) {
                    guest=*ctx;guest.gpr[3]=matching;
                    func_000DD370(&guest);drain(guest);
                    trace("start-request-result",guest.gpr[3]);
                    host_start=false;
                }
                if (starting && std::chrono::steady_clock::now()>=start_deadline && state!=5) {
                    starting=false;host_start=false;
                    tb_show_network_toast("CAMPAIGN START TIMED OUT","TRY AGAIN OR LEAVE THE SESSION");
                }
                if (state==5 && current->peer_present) {
                    const auto agreed=campaign_committed_mission(campaign::MissionPhase::selection);
                    if (!agreed) return 0;
                    vm_write32(a+0x2c,agreed->chapter);vm_write32(a+0x30,agreed->mission);
                    vm_write32(vm_read32(a+0x20)+0xfb8+0x520,2);
                    guest=*ctx;guest.gpr[3]=waiting_menu;
                    func_000D5F34(&guest);drain(guest);
                    const auto next_menu=guest.gpr[3];
                    guest.gpr[3]=a;func_0001A1EC(&guest);drain(guest);
                    const auto manager=guest.gpr[3];
                    const auto opd=vm_read32(vm_read32(manager)+0x18);
                    guest.gpr[4]=next_menu;guest.gpr[3]=manager;
                    guest.ctr=vm_read32(opd);guest.gpr[2]=vm_read32(opd+4);
                    ps3_indirect_call(&guest);drain(guest);
                    campaign_started=true;starting=false;
                    trace("start-campaign",current->room);
                    ctx->gpr[3]=0;return 1;
                }
            }
            if (active_level()!=ctx->gpr[3]) {ctx->gpr[3]=0;return 1;}
        }
    }
    if (ctx->gpr[5]!=1) return 0;
    if (cancel_epoch && active_level()==ctx->gpr[3]) {
        const auto epoch=cancel_epoch;cancel_epoch=0;
        const auto current=selection();
        if (current && current->epoch==epoch && current->host && !current->peer_present) {
            campaign::sessions.clear(epoch);invite_epoch=0;
            auto guest=*ctx;
            func_001694C8(&guest);guest.gpr[4]=0;func_00169284(&guest);
            func_00154508(&guest);func_001536A0(&guest);
            trace("cancel-to-solo",current->room);
            ctx->gpr[3]=0;return 1;
        }
    }
    if (invite_epoch && active_level()==ctx->gpr[3]) {
        const auto current=selection();
        if (!current || current->epoch!=invite_epoch) invite_epoch=0;
        else if (current->host && current->room) {
            invite_epoch=0;
            auto guest=*ctx;func_000DCE84(&guest);
            trace("invite-open",current->room);
            ctx->gpr[3]=0;return 1;
        }
    }
    if (!pending_menu || ctx->gpr[3]!=pending_menu) return 0;
    const auto menu=pending_menu;
    pending_menu=0;
    if (std::chrono::steady_clock::now()>=pending_deadline || active_level()!=menu) return 0;
    auto guest=*ctx;
    if (const auto current=selection();current && current->host && current->room) {
        func_000DCE84(&guest);ctx->gpr[3]=0;return 1;
    }
    const auto chapters=find(menu,"Chapters"),missions=find(menu,"levellist");
    if (!chapters || !missions) return 0;
    guest.gpr[3]=chapters;func_0014B1D4(&guest);
    const auto chapter=guest.gpr[3];
    guest.gpr[3]=missions;func_0014B1D4(&guest);
    const auto mission=guest.gpr[3];
    trace("selected",chapter,mission);
    if (chapter>=10 || mission>=5) return 0;
    // Retire an old guest network context before binding the new selection;
    // its original teardown invalidates Campaign metadata as well.
    func_00154508(&guest);func_001536A0(&guest);
    if (!select_campaign(chapter,mission)) {
        tb_show_network_toast("CAMPAIGN INVITATION UNAVAILABLE","CHECK YOUR ONLINE ACCOUNT");
        return 0;
    }
    if (const auto current=selection()) invite_epoch=current->epoch;
    const auto a=app();
    vm_write32(a+0x2c,chapter);vm_write32(a+0x30,mission);
    guest.gpr[3]=a;func_0001A1EC(&guest);
    const auto manager=guest.gpr[3];
    if (!guest_range(manager,4) || !guest_range(vm_read32(manager),0x1c)) {
        campaign::sessions.clear();return 0;
    }
    const auto opd=vm_read32(vm_read32(manager)+0x18);
    if (!guest_range(opd,8)) {campaign::sessions.clear();return 0;}
    func_001694C8(&guest);
    guest.gpr[4]=1;func_00169284(&guest);
    trace("creating",chapter,mission);
    guest.gpr[3]=0;func_000B4CB0(&guest);
    guest.gpr[4]=guest.gpr[3];guest.gpr[3]=manager;
    guest.ctr=vm_read32(opd);guest.gpr[2]=vm_read32(opd+4);
    ps3_indirect_call(&guest);
    while (g_trampoline_fn) {
        const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&guest);
    }
    ctx->gpr[3]=0;
    return 1;
}

extern "C" void tb_campaign_start_or_solo(ppu_context* ctx) {
    const auto current=selection();
    if (!current) {func_000D5F34(ctx);drain(*ctx);return;}
    if (starting) {ctx->gpr[3]=0;return;}
    if (!current->host || !current->peer_present || !waiting_menu || waiting_epoch!=current->epoch) {
        tb_show_network_toast("WAITING FOR CAMPAIGN PARTNER","WAIT FOR YOUR FRIEND TO JOIN");
        ctx->gpr[3]=0;return;
    }
    const auto level=active_level();
    const auto chapters=find(level,"Chapters"),missions=find(level,"levellist");
    if (chapters && missions) {
        auto guest=*ctx;guest.gpr[3]=chapters;func_0014B1D4(&guest);
        const auto chapter=guest.gpr[3];guest.gpr[3]=missions;func_0014B1D4(&guest);
        if (chapter<10 && guest.gpr[3]<5) {
            vm_write32(app()+0x2c,chapter);vm_write32(app()+0x30,guest.gpr[3]);
            host_start=true;starting=true;
            start_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
            trace("host-start-request",chapter,guest.gpr[3]);
        }
    }
    // The original menu stack ignores a null constructor result. Retain the
    // Campaign selector while the existing start/readiness exchange completes.
    ctx->gpr[3]=0;
}

extern "C" void tb_campaign_level_enter(ppu_context*) {
    const auto current=selection();
    const auto a=app();
    if (!current || !a) return;
    // Invitation metadata was validated before the original title join path.
    // The room constructor is shared with Battle, but its screen must use the
    // agreed Campaign mode and initial selection.
    vm_write32(a+0x28,1);
    if (!current->host && entered_guest_epoch!=current->epoch) {
        entered_guest_epoch=current->epoch;
        vm_write32(a+0x2c,current->selected.chapter);
        vm_write32(a+0x30,current->selected.mission);
    }
}
extern "C" void tb_campaign_level_label(ppu_context* ctx) {
    const auto a=app();
    if (a && vm_read32(a+0x28)==1 && selection())
        ctx->gpr[3]=0; // Choose original Campaign labels without changing the online flag.
}

extern "C" int tb_campaign_join_level(ppu_context* ctx) {
    const auto current=selection();
    if (!current || current->host || !current->room) return 0;
    tb_campaign_level_enter(ctx);
    const auto a=app();
    const auto scene=a?vm_read32(a+0x20):0;
    if (!guest_range(scene,0x14dc)) return 0;
    vm_write32(scene+0xfb8+0x520,1);
    tb_show_network_toast("CAMPAIGN CO-OP","WAITING FOR HOST TO START");
    trace("guest-level",current->room,current->epoch);
    return 1;
}

extern "C" void tb_campaign_release_waiting(ppu_context* ctx) {
    const auto lobby=waiting_menu;
    waiting_menu=0;waiting_level=0;waiting_epoch=0;starting=false;host_start=false;restore_selection=false;
    if (!guest_range(lobby,0x80)) return;
    const auto vtable=vm_read32(lobby);
    if (!guest_range(vtable,8)) return;
    const auto opd=vm_read32(vtable+4);
    if (!guest_range(opd,8)) return;
    auto guest=*ctx;guest.gpr[3]=lobby;
    guest.ctr=vm_read32(opd);guest.gpr[2]=vm_read32(opd+4);
    ps3_indirect_call(&guest);drain(guest);
}
extern "C" void tb_campaign_widget_destroy(ppu_context* ctx) {
    if (waiting_level && ctx->gpr[3]==waiting_level) tb_campaign_release_waiting(ctx);
}

extern "C" void tb_campaign_create_join_menu(ppu_context* ctx) {
    const auto current=selection();
    tb_campaign_release_waiting(ctx);
    waiting_epoch=0;host_start=false;campaign_started=false;last_matching_state=~0u;
    auto guest=*ctx;
    uint32_t lobby=0;
    if (current && current->room) {
        func_000C4F50(&guest);drain(guest);
        if (guest_range(guest.gpr[3],0x80) && vm_read32(guest.gpr[3]+0x64)==0xaae108)
            lobby=guest.gpr[3];
    }
    if (current && current->room) {
        guest=*ctx;func_00154508(&guest);drain(guest);
        const auto engine=guest.gpr[3];
        guest.gpr[4]=2;func_00154150(&guest);drain(guest);
        guest.gpr[3]=engine;func_001AF47C(&guest);drain(guest);
        const auto local_member=guest.gpr[3];
        if (local_member && local_member<=0xffff) {
            guest.gpr[3]=engine;guest.gpr[4]=local_member;guest.gpr[5]=0;
            func_00156924(&guest);drain(guest);
            trace("bind-local-player",local_member,guest.gpr[3]);
            trace("local-registry",vm_read32(engine+0x28),vm_read32(engine+0x60));
        }
    }
    guest=*ctx;func_000C6B1C(&guest);drain(guest);
    const auto level=guest.gpr[3];
    if (lobby && guest_range(level,0x80)) {
        // Keep protocol controls outside the GUI update/render/input tree.
        // The selector destructor below owns their original native deletion.
        vm_write32(lobby+0x64,0); // Protocol/roster updates only, no menu callback.
        waiting_menu=lobby;waiting_level=level;waiting_epoch=current->epoch;
        restore_selection=true;
    }
    if (current && current->room) {
        const auto a=app(),scene=a?vm_read32(a+0x20):0;
        if (guest_range(scene,0x14dc)) {
            vm_write32(scene+0xfb8+0x520,1);
            vm_write8(scene+0xa0,0);vm_write8(a+0x464,0);
        }
    }
    ctx->gpr[3]=level;
}

extern "C" int tb_campaign_has_room() {
    const auto current=selection();
    return current && current->room;
}


extern "C" bool tb_campaign_recovery_pending() {return recovery.pending();}

extern "C" void tb_campaign_recovery_update(ppu_context* ctx) {
    const auto current=selection();
    recovery.observe(current,campaign_control_failed());
    const auto a=app();
    const auto scene=a?vm_read32(a+0x20):0;
    if (!guest_range(scene,0x14dc)) return;
    if (solo_return_pending) {
        // Scene changes are deferred by the original state machine. Wait for
        // StateLobby to be current before replacing its menu with solo select.
        const auto state=vm_read32(scene+4);
        bool lobby=guest_range(state,8);
        const auto name=lobby?vm_read32(state+4):0;
        constexpr char expected[]="StateLobby";
        lobby=lobby && guest_range(name,sizeof expected);
        for (unsigned i=0;lobby && i<sizeof expected;++i) lobby=vm_read8(name+i)==expected[i];
        if (lobby && !vm_read32(scene+8)) {
            auto guest=*ctx;guest.gpr[3]=a;func_0001A1EC(&guest);drain(guest);
            const auto manager=uint32_t(guest.gpr[3]);
            if (guest_range(manager,4) && guest_range(vm_read32(manager),0x1c)) {
                const auto opd=vm_read32(vm_read32(manager)+0x18);
                if (guest_range(opd,8)) {
                    solo_return_pending=false;
                    guest=*ctx;guest.gpr[3]=0;func_000C6B1C(&guest);drain(guest);
                    guest.gpr[4]=guest.gpr[3];guest.gpr[3]=manager;
                    guest.ctr=vm_read32(opd);guest.gpr[2]=vm_read32(opd+4);
                    ps3_indirect_call(&guest);drain(guest);
                }
            }
        }
        if (std::chrono::steady_clock::now()>=solo_return_deadline) solo_return_pending=false;
    }
    if (!recovery.pending()) return;
    const auto departed=*recovery.session();
    const std::vector<std::string> choices=departed.host
        ?std::vector<std::string>{"CONTINUE SOLO AT LEVEL SELECT","RETURN TO MENU"}
        :std::vector<std::string>{"HOST LEFT - RETURN TO MENU"};
    if (!recovery_shown) {
        tb_friends_panel_close();tb_panel_close();recovery_choice=0;recovery_shown=true;
    }
    if (!tb_panel_visible(InvitePicker::campaign_recovery))
        tb_panel_show(InvitePicker::campaign_recovery,choices,recovery_choice);
    const auto buttons=tb_panel_take_input();
    if (departed.host && (buttons&0x50)) recovery_choice=1-recovery_choice;
    tb_panel_update(InvitePicker::campaign_recovery,choices,recovery_choice);
    if (!(buttons&0x6000)) return;
    const bool solo=departed.host && recovery_choice==0 && !(buttons&0x2000);
    recovery.dismiss();recovery_shown=false;
    tb_panel_close_if(InvitePicker::campaign_recovery);
    campaign::sessions.clear(departed.epoch);
    tb_campaign_release_waiting(ctx);
    pending_menu=0;invite_epoch=cancel_epoch=0;campaign_started=false;
    entered_guest_epoch=0;
    auto guest=*ctx;func_001694C8(&guest);drain(guest);
    guest.gpr[4]=0;func_00169284(&guest);drain(guest);
    func_00154508(&guest);drain(guest);func_001536A0(&guest);drain(guest);
    vm_write32(scene+0xfb8+0x520,1);
    if (solo) vm_write32(a+0x28,1);
    guest=*ctx;guest.gpr[3]=scene;guest.gpr[4]=0xa3e180; // Native StateLobby string.
    func_000F015C(&guest);drain(guest);
    solo_return_pending=solo;
    solo_return_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
}


extern "C" void tb_campaign_intentional_exit(ppu_context*) {
    const auto current=selection();
    if (current && current->peer_present && !recovery.pending() && !campaign_control_failed()) {
        recovery.dismiss();
        campaign::sessions.clear(current->epoch);
        pending_menu=0;invite_epoch=cancel_epoch=0;
    }
}
