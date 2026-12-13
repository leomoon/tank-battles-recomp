#include "campaign_ui_native.h"
#include "campaign_native_input.h"
#include "content_paths.h"
#include "rpcn/basic.h"
#include "rpcn/matching.h"
#include "rpcn/matching_data.h"
#include "fps_overlay.h"
#include "diagnostics_policy.h"
#include "ppu_recomp.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
extern "C" void ps3_indirect_call_to(ppu_context*,uint32_t);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
namespace {
using namespace tb::rpcn;
using Clock=std::chrono::steady_clock;
enum class Stage {idle,requested,content,creating,hosting,joining,guest_selection,tanks};
Stage stage=Stage::idle;
std::optional<campaign::Descriptor> selected;
Clock::time_point deadline;
uint64_t constructions=0,requested_construction=0;
uint32_t owner_widget=0;
std::atomic<bool> invitation_cancelled{false};
uint64_t roster_room=0;
std::vector<uint16_t> roster_members;
std::optional<std::pair<uint16_t,uint16_t>> published_selection;
bool pause_presenting=false,pause_menu_seen=false;
uint32_t pause_menu=0;
struct FlowView {
    uint64_t session=0;
    uint32_t attempt=0;
    bool briefing=false,briefing_confirm=false,briefing_released=false,retrying=false;
    bool debrief=false,debrief_confirm=false,result_closing=false;
    uint64_t result_release=0,result_consumed=0;
    Clock::time_point sent{};
} flow_view;
uint64_t pause_session=0;
Clock::time_point pause_request_sent{};
uint32_t pause_request_serial=~0u;
bool pause_request_value=false;
void trace(const char* event) {
#if TB_DEVELOPER_DIAGNOSTICS
    if(std::getenv("TB_CAMPAIGN_TRACE"))std::fprintf(stderr,"[campaign-ui] %s stage=%u\n",event,unsigned(stage));
#else
    (void)event;
#endif
}
void call(ppu_context& guest,uint32_t function) {
    ps3_indirect_call_to(&guest,function);
    while(g_trampoline_fn){const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&guest);}
}
uint32_t app() {const auto value=vm_read32(0xaf1b38);return guest_range(value,0x34)?value:0;}
uint32_t playing_scene() {
    if(!app() || vm_read32(app()+0x28)!=1 || !tb::campaign_native::session().descriptor().session)return 0;
    const auto scene=vm_read32(app()+0x20);
    if(!guest_range(scene,0xb0))return 0;
    const auto state=vm_read32(scene+4);
    return guest_range(state,0x6dc) && vm_read32(state+0x6d8)==1?scene:0;
}
void request_pause(bool value) {
    auto& session=tb::campaign_native::session();const auto& d=session.descriptor();
    const auto state=tb::campaign_native::pause_state();
    if(value==state.paused)return;
    const auto now=Clock::now();
    if(pause_request_serial==state.serial && pause_request_value==value && now-pause_request_sent<std::chrono::milliseconds(500))return;
    const auto roster=active_room_membership();
    if(!roster || roster->room!=d.room || roster->owner!=d.host || roster->members.size()!=2)return;
    bool sent=false;
    if(session.host())sent=tb::campaign_native::pause_request(value,roster->local,d.session,session.attempt(),state.serial);
    else sent=send_campaign_pause_request(d.room,{d.session,session.attempt(),state.serial,roster->local,value});
    if(sent){pause_request_serial=state.serial;pause_request_value=value;pause_request_sent=now;}
}
bool named(uint32_t widget,const char* name) {
    if(!guest_range(widget,0x80))return false;
    const auto size=vm_read32(widget+0x18),capacity=vm_read32(widget+0x1c);
    if(size!=std::strlen(name))return false;
    const auto text=capacity<=15?widget+8:vm_read32(widget+8);
    if(!guest_range(text,size))return false;
    for(unsigned n=0;n<size;++n)if(vm_read8(text+n)!=uint8_t(name[n]))return false;
    return true;
}
uint32_t find(uint32_t widget,const char* name,unsigned& budget,unsigned depth=0) {
    if(!budget || depth>8 || !guest_range(widget,0x80))return 0;
    --budget;
    if(!vm_read8(widget+0x78))return 0;
    if(named(widget,name))return widget;
    const auto head=vm_read32(widget+0x28);
    if(!guest_range(head,12))return 0;
    auto node=vm_read32(head);
    for(unsigned n=0;n<64 && node!=head;++n) {
        if(!guest_range(node,12))return 0;
        if(const auto result=find(vm_read32(node+8),name,budget,depth+1))return result;
        node=vm_read32(node);
    }
    return 0;
}
uint32_t find(uint32_t widget,const char* name) {unsigned budget=256;return find(widget,name,budget);}
void push(ppu_context&,uint32_t);
// Native radio lists require showing the new page before hiding the old one.
// Keep the previous-selection flag intact so the native update emits its
// selected/unselected actions and changes the highlighted mission row.
bool select_index(ppu_context& guest,uint32_t widget,unsigned index) {
    if(!guest_range(widget,0x80))return false;
    const auto head=vm_read32(widget+0x28);
    if(!guest_range(head,12))return false;
    std::vector<uint32_t> items;
    auto node=vm_read32(head);
    for(unsigned n=0;node!=head && n<64;++n) {
        if(!guest_range(node,12))return false;
        const auto item=vm_read32(node+8);
        if(!guest_range(item,0x80))return false;
        items.push_back(item);node=vm_read32(node);
    }
    if(node!=head || index>=items.size())return false;
    guest.gpr[3]=widget;call(guest,0x0014b1d4);
    if(guest.gpr[3]==index)return true;
    const auto show=[&](uint32_t item,bool visible) {
        const auto table=vm_read32(item);
        if(!guest_range(table,0x24))return false;
        const auto opd=vm_read32(table+0x20);
        if(!guest_range(opd,8))return false;
        guest.gpr[3]=item;guest.gpr[4]=visible;guest.gpr[5]=0;
        guest.gpr[2]=vm_read32(opd+4);call(guest,vm_read32(opd));return true;
    };
    if(!show(items[index],true))return false;
    for(unsigned n=0;n<items.size();++n)if(n!=index && !show(items[n],false))return false;
    guest.gpr[3]=widget;call(guest,0x0014b1d4);return guest.gpr[3]==index;
}
void named_widgets(uint32_t widget,const char* name,std::vector<uint32_t>& result,unsigned& budget,unsigned depth=0) {
    if(!budget || depth>12 || !guest_range(widget,0x80))return;
    --budget;if(named(widget,name))result.push_back(widget);
    const auto head=vm_read32(widget+0x28);if(!guest_range(head,12))return;
    auto node=vm_read32(head);
    for(unsigned n=0;n<64 && node!=head;++n) {
        if(!guest_range(node,12))return;
        named_widgets(vm_read32(node+8),name,result,budget,depth+1);node=vm_read32(node);
    }
}
bool apply_selection(ppu_context& guest,uint32_t level,unsigned chapter,unsigned mission) {
    const auto chapters=find(level,"Chapters");
    if(!select_index(guest,chapters,chapter))return false;
    guest.gpr[3]=chapters;call(guest,0x0014a7e8);
    const auto page=uint32_t(guest.gpr[3]);
    std::vector<uint32_t> lists;unsigned budget=512;
    // The active chapter draws an additional radio list whose children use
    // visibility as selection state. Include that list's inactive descendants.
    named_widgets(page,"levellist",lists,budget);
    if(lists.empty())return false;
    for(const auto list:lists)if(!select_index(guest,list,mission))return false;
#if TB_DEVELOPER_DIAGNOSTICS
    static uint32_t logged_page=0;static unsigned logged_mission=~0u;
    if(std::getenv("TB_CAMPAIGN_TRACE") && (page!=logged_page || mission!=logged_mission)) {
        std::fprintf(stderr,"[campaign-ui] mirrored-selection chapter=%u mission=%u lists=%zu budget=%u\n",chapter,mission,lists.size(),budget);
        logged_page=page;logged_mission=mission;
    }
#endif
    vm_write32(app()+0x2c,chapter);vm_write32(app()+0x30,mission);return true;
}
bool native_roster_ready(ppu_context& guest) {
    call(guest,0x00154508);const auto engine=uint32_t(guest.gpr[3]);
    return guest_range(engine,0xa0) && vm_read32(engine+0x28)==2;
}
// These are Battle's original reliable configuration and start messages. The
// native queue retains ownership; consuming sets its existing processed flag.
bool publish_selection(ppu_context& guest,unsigned chapter,unsigned mission,bool start) {
    call(guest,0x0001f3a0);const auto config=uint32_t(guest.gpr[3])+0x514;
    if(!guest_range(config,0x1c))return false;
    guest.gpr[3]=0x4c;call(guest,0x00012e44);const auto message=uint32_t(guest.gpr[3]);
    if(!guest_range(message,0x4c))return false;
    guest.gpr[3]=message;guest.gpr[4]=chapter;guest.gpr[5]=mission;guest.gpr[6]=config;
    call(guest,start?0x00175eac:0x00173c14);
    call(guest,0x00164274);guest.gpr[4]=message;call(guest,0x001625a8);
    trace(start?"native-selection-start-sent":"native-selection-preview-sent");return true;
}
bool service_selection(ppu_context& guest,uint32_t level) {
    if((stage!=Stage::hosting && stage!=Stage::guest_selection) || !selected)return false;
    const auto room=active_room_membership();
    if(!room || !room->campaign || room->campaign->session!=selected->session ||
       room->members.size()!=2 || roster_room!=room->room)return false;
    if(room->local==room->owner) {
        const auto chapters=find(level,"Chapters"),missions=find(level,"levellist");
        if(!chapters || !missions)return false;
        guest.gpr[3]=chapters;call(guest,0x0014b1d4);const auto chapter=unsigned(guest.gpr[3]);
        guest.gpr[3]=missions;call(guest,0x0014b1d4);const auto mission=unsigned(guest.gpr[3]);
        if(chapter>=10 || mission>=5)return false;
        const auto choice=std::pair{uint16_t(chapter),uint16_t(mission)};
        if(published_selection!=choice && publish_selection(guest,chapter,mission,false)) {
            published_selection=choice;selected->chapter=chapter;selected->mission=mission;
        }
        return false;
    }
    for(unsigned type:{12u,1u})for(unsigned n=0;n<16;++n) {
        call(guest,0x00164274);guest.gpr[4]=type;call(guest,0x0015bc28);
        const auto message=uint32_t(guest.gpr[3]);
        if(!message)break;
        if(!guest_range(message,0x4c))break;
        const auto chapter=vm_read8(message+0x2c),mission=vm_read8(message+0x2d);
        const bool valid=vm_read8(message+13)==room->owner && chapter<10 && mission<5;
        // Leave a valid start pending until the native roster has arrived.
        if(valid && type==1 && !native_roster_ready(guest))break;
        vm_write8(message+0x24,1);
        if(!valid || !apply_selection(guest,level,chapter,mission))continue;
        selected->chapter=chapter;selected->mission=mission;
        call(guest,0x0001f3a0);const auto config=uint32_t(guest.gpr[3])+0x514;
        if(guest_range(config,0x1c))for(unsigned n=0;n<0x1c;++n)vm_write8(config+n,vm_read8(message+0x30+n));
        if(type==1) {
            const auto scene=vm_read32(app()+0x20);
            vm_write32(scene+0xfb8+0x520,2);
            stage=Stage::tanks;call(guest,0x000d5f34);
            push(guest,uint32_t(guest.gpr[3]));trace("native-tank-selector-remote");return true;
        }
        trace("native-selection-preview-received");
    }
    // Restore any local navigation to the host's current authoritative choice.
    apply_selection(guest,level,selected->chapter,selected->mission);
    return false;
}
uint32_t selector() {
    const auto a=app();if(!a || vm_read32(a+0x28)!=1)return 0;
    const auto scene=vm_read32(a+0x20);
    if(!guest_range(scene,0x2000))return 0;
    const auto level=find(vm_read32(scene+0xa4),"localmultiplayermap");
    return level && vm_read32(level+0x64)==0xaae228?level:0;
}
bool shortcut() {
    const auto level=selector();if(!level)return false;
    const auto scene=vm_read32(app()+0x20);
    if(stage==Stage::idle && vm_read32(scene+0xfb8+0x520)!=1)return false;
    if(stage==Stage::joining || stage==Stage::guest_selection || stage==Stage::tanks)return false;
    if(stage==Stage::idle || stage==Stage::hosting) {
        invitation_cancelled.store(false,std::memory_order_release);
        stage=Stage::requested;deadline=Clock::now()+std::chrono::seconds(15);
        owner_widget=level;
        trace("shortcut");
    }
    return true;
}
bool attachment(BasicMessage& message) {
    if(stage==Stage::idle)return true;
    const auto offer=current_campaign_offer();
    if(stage!=Stage::hosting || !offer || !selected || offer->session!=selected->session)return false;
    message.campaign=offer;return true;
}
bool accept(const campaign::Descriptor& descriptor,std::string_view sender) {
    if(stage==Stage::joining && Clock::now()>=deadline) {
        cancel_campaign_offer();stage=Stage::idle;selected.reset();
    }
    const auto identity=tank_battles_campaign_identity();
    if(stage!=Stage::idle || !identity || descriptor.content!=*identity || !expect_campaign_invitation(descriptor,sender)) {trace("invitation-rejected");return false;}
    selected=descriptor;stage=Stage::joining;deadline=Clock::now()+std::chrono::seconds(15);trace("invitation-accepted");return true;
}
struct Register {
    Register(){campaign_shortcut(shortcut);campaign_attachment(attachment);campaign::invitation_validator(accept);
        campaign_invite_result(+[](int32_t result){if(result)invitation_cancelled.store(true,std::memory_order_release);});}
} registration;
void push(ppu_context& guest,uint32_t menu) {
    guest.gpr[3]=app();call(guest,0x0001a1ec);const auto manager=uint32_t(guest.gpr[3]);
    if(!guest_range(manager,4))return;
    const auto table=vm_read32(manager);if(!guest_range(table,0x1c))return;
    const auto opd=vm_read32(table+0x18);if(!guest_range(opd,8))return;
    guest.gpr[3]=manager;guest.gpr[4]=menu;guest.gpr[2]=vm_read32(opd+4);call(guest,vm_read32(opd));
}
void cancel(ppu_context& guest) {
    tb::campaign_native::close();
    call(guest,0x001694c8);guest.gpr[4]=0;call(guest,0x00169284);
    cancel_campaign_offer();call(guest,0x00154508);call(guest,0x001536a0);
    invitation_cancelled.store(false,std::memory_order_release);
    stage=Stage::idle;selected.reset();owner_widget=0;roster_room=0;roster_members.clear();published_selection.reset();
    flow_view={};pause_presenting=false;pause_menu_seen=false;pause_menu=0;
    pause_session=0;pause_request_sent={};pause_request_serial=~0u;pause_request_value=false;
}
void bind_native_roster(ppu_context& guest) {
    if(stage!=Stage::hosting && stage!=Stage::guest_selection)return;
    const auto room=active_room_membership();
    if(!selected || !room || !room->campaign || room->campaign->session!=selected->session)return;
    // A reinvited peer receives a new member ID in the same room. Its native
    // join waits for configuration, even when the selected map is unchanged.
    if(room->members!=roster_members) {
        roster_members=room->members;roster_room=0;published_selection.reset();
    }
    if(room->room==roster_room || room->members.size()!=2)return;
    call(guest,0x00154508);const auto engine=uint32_t(guest.gpr[3]);
    if(!guest_range(engine,0xa0))return;
    call(guest,0x001af47c);
    if(guest.gpr[3]!=room->local)return;
    guest.gpr[3]=engine;guest.gpr[4]=2;call(guest,0x00154150);
    guest.gpr[3]=engine;guest.gpr[4]=room->local;guest.gpr[5]=0;call(guest,0x00156924);
#if TB_DEVELOPER_DIAGNOSTICS
    if(std::getenv("TB_CAMPAIGN_TRACE"))std::fprintf(stderr,"[campaign-ui] roster member=%u local-pad=0 accepted=%u native-count=%u\n",
        unsigned(room->local),unsigned(guest.gpr[3]),unsigned(vm_read32(engine+0x28)));
#endif
    roster_room=room->room;
    trace("native-local-roster-request");
}
bool consume_guest_confirm(ppu_context* ctx) {
    if(stage!=Stage::guest_selection || ctx->gpr[3]!=owner_widget || ctx->gpr[5]!=2)return false;
    // Consumed input must return true. Returning false lets the parent menu
    // process Cross and play its confirmation feedback despite rejecting it.
    ctx->gpr[3]=1;return true;
}
}
extern "C" void tb_campaign_network_reset() {
    // Native teardown also runs while an invitation is being established.
    // A room can end in shared level/tank selection before gameplay is bound.
    // Keep only the invitation creation/join stages protected from the native
    // setup reset, otherwise a departed guest rejects every later invitation.
    if(!tb::campaign_native::session().descriptor().session && stage!=Stage::tanks &&
       stage!=Stage::hosting && stage!=Stage::guest_selection)return;
    tb::campaign_native::close();cancel_campaign_offer();
    stage=Stage::idle;selected.reset();owner_widget=0;roster_room=0;roster_members.clear();published_selection.reset();
    invitation_cancelled.store(false,std::memory_order_release);
    flow_view={};pause_presenting=false;pause_menu_seen=false;pause_menu=0;
    pause_session=0;pause_request_sent={};pause_request_serial=~0u;pause_request_value=false;
    trace("network-teardown-reset");
}
extern "C" int tb_campaign_selector_event(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);
    if(ctx->gpr[5]==6 && ctx->gpr[3]==owner_widget &&
       (stage==Stage::hosting || stage==Stage::joining || stage==Stage::guest_selection || stage==Stage::requested || stage==Stage::content || stage==Stage::creating)) {
        auto guest=*ctx;cancel(guest);return 0;
    }
    if(consume_guest_confirm(ctx))return 1;
    if(stage==Stage::idle || ctx->gpr[5]!=1 || ctx->gpr[3]!=selector())return 0;
    owner_widget=ctx->gpr[3];
    auto guest=*ctx;
    if(invitation_cancelled.exchange(false,std::memory_order_acq_rel) && stage==Stage::hosting) {
        cancel(guest);return 0;
    }
    if(Clock::now()>=deadline && stage!=Stage::hosting && stage!=Stage::guest_selection) {
        cancel(guest);tb_show_network_toast("CAMPAIGN INVITATION TIMED OUT","TRY INVITING AGAIN");return 0;
    }
    bind_native_roster(guest);
    if(service_selection(guest,uint32_t(ctx->gpr[3]))) {ctx->gpr[3]=0;return 1;}
    if(stage==Stage::guest_selection) {ctx->gpr[3]=0;return 1;}
    if(stage==Stage::requested) {
        if(const auto existing=current_campaign_offer()) {
            selected=existing;stage=Stage::hosting;call(guest,0x000dce84);ctx->gpr[3]=0;return 1;
        }
        const auto level=uint32_t(ctx->gpr[3]);
        const auto chapters=find(level,"Chapters"),missions=find(level,"levellist");
        if(!chapters || !missions){stage=Stage::idle;return 0;}
        guest.gpr[3]=chapters;call(guest,0x0014b1d4);const auto chapter=uint32_t(guest.gpr[3]);
        guest.gpr[3]=missions;call(guest,0x0014b1d4);const auto mission=uint32_t(guest.gpr[3]);
        if(chapter>=10 || mission>=5){stage=Stage::idle;return 0;}
        std::random_device random;uint64_t nonce=(uint64_t(random())<<32)|random();if(!nonce)nonce=1;
        selected=campaign::Descriptor{nonce,0,0,0,uint16_t(chapter),uint16_t(mission),{}};
        requested_construction=constructions;
        stage=Stage::content;
    }
    if(stage==Stage::content) {
        const auto identity=tank_battles_campaign_identity();if(!identity)return 0;
        selected->content=*identity;
        // Native teardown also clears Matching2 intents, so finish it before
        // binding this offer, as in the original Campaign invitation flow.
        call(guest,0x00154508);call(guest,0x001536a0);
        if(!prepare_campaign_offer(*selected)) {
            stage=Stage::idle;selected.reset();tb_show_network_toast("CAMPAIGN INVITATION UNAVAILABLE","CHECK YOUR ONLINE ACCOUNT");return 0;
        }
        vm_write32(app()+0x2c,selected->chapter);vm_write32(app()+0x30,selected->mission);
        call(guest,0x001694c8);guest.gpr[4]=1;call(guest,0x00169284);
        guest.gpr[3]=0;call(guest,0x000b4cb0);const auto menu=uint32_t(guest.gpr[3]);
        stage=Stage::creating;push(guest,menu);
        trace("creating-private-room");
        ctx->gpr[3]=0;return 1;
    } else if(stage==Stage::creating) {
        if(constructions==requested_construction)return 0;
        const auto offer=current_campaign_offer();if(!offer)return 0;
        selected=offer;
        // Native online setup constructs a fresh selector at Mission 1.
        // Restore the retained choice before its first preview can replace it.
        if(!apply_selection(guest,uint32_t(ctx->gpr[3]),selected->chapter,selected->mission))return 0;
        stage=Stage::hosting;call(guest,0x000dce84);
        trace("invite-picker");
        ctx->gpr[3]=0;return 1;
    }
    return 0;
}
extern "C" void tb_campaign_selector_construct() {
    ++constructions;
    if(!selected || (stage!=Stage::creating && stage!=Stage::joining))return;
    const auto a=app();if(!a)return;
    vm_write32(a+0x28,1);vm_write32(a+0x2c,selected->chapter);vm_write32(a+0x30,selected->mission);
    const auto scene=vm_read32(a+0x20);
    if(guest_range(scene,0x2000))vm_write32(scene+0xfb8+0x520,stage==Stage::creating?1:2);
}
extern "C" void tb_campaign_selector_label(void* context) {
    if(selected && stage!=Stage::idle && app() && vm_read32(app()+0x28)==1)
        static_cast<ppu_context*>(context)->gpr[3]=0;
}
extern "C" int tb_campaign_join_selector(void* context) {
    if(stage!=Stage::joining || !selected)return 0;
    const auto room=active_room_membership();
    if(!room || !room->campaign || *room->campaign!=*selected || room->room!=selected->room || room->owner!=selected->host)return 0;
    const auto a=app();if(!a)return 0;
    auto* ctx=static_cast<ppu_context*>(context);
    auto guest=*ctx;call(guest,0x001694c8);guest.gpr[4]=1;call(guest,0x00169284);
    vm_write32(a+0x28,1);vm_write32(a+0x2c,selected->chapter);vm_write32(a+0x30,selected->mission);
    const auto scene=vm_read32(a+0x20);if(!guest_range(scene,0x2000))return 0;
    vm_write32(scene+0xfb8+0x520,2);
    call(*ctx,0x000c6b1c);
    stage=Stage::guest_selection;trace("joined-campaign-selector");return 1;
}
extern "C" void tb_campaign_match_enter(void* context) {
    if(!selected || stage!=Stage::tanks)return;
    const auto room=active_room_membership();
    if(!room || !room->campaign || room->campaign->session!=selected->session || room->members.size()!=2)return;
    const auto other=std::find_if(room->members.begin(),room->members.end(),[&](auto id){return id!=room->owner;});
    if(other==room->members.end() || room->owner>=255 || *other>=255)return;
    auto descriptor=*selected;descriptor.guest=*other;
    auto guest=*static_cast<ppu_context*>(context);call(guest,0x00154508);call(guest,0x001af47c);
    if(guest.gpr[3]!=room->local)return;
    if(!tb::campaign_native::open(descriptor,room->local,descriptor.content,uint8_t(room->owner),uint8_t(*other),true))return;
    std::array<uint32_t,16> generations;generations.fill(1);tb::campaign_native::generations(generations);
    const auto a=app();vm_write32(a+0x28,1);vm_write32(a+0x2c,descriptor.chapter);vm_write32(a+0x30,descriptor.mission);
    const auto scene=vm_read32(a+0x20);vm_write32(scene+0xfb8+0x520,2);
    tb::campaign_native::capture_progress(scene);
    guest.gpr[3]=scene+0x152c;call(guest,0x00034edc);
}
extern "C" int tb_campaign_start_selection(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);
    if(stage==Stage::idle){call(*ctx,0x000d5f34);return 1;}
    const auto room=active_room_membership();
    if(room && room->local!=room->owner)return 0;
    if(selected && room && room->campaign && room->campaign->session==selected->session &&
       room->members.size()==2 && roster_room==room->room) {
        auto guest=*ctx;
        if(native_roster_ready(guest)) {
            const auto chapter=vm_read32(app()+0x2c),mission=vm_read32(app()+0x30);
            if(chapter>=10 || mission>=5 || !publish_selection(guest,chapter,mission,true))return 0;
            selected->chapter=chapter;selected->mission=mission;
            const auto scene=vm_read32(app()+0x20);
            if(!guest_range(scene,0x2000))return 0;
            vm_write32(scene+0xfb8+0x520,2);
            stage=Stage::tanks;
            call(*ctx,0x000d5f34);trace("native-tank-selector-host");return 1;
        }
    }
    tb_show_network_toast("WAITING FOR CAMPAIGN PARTNER","WAITING FOR BOTH ONLINE CONTROLLERS");return 0;
}
extern "C" unsigned tb_campaign_selection_player(unsigned physical) {
    if(stage!=Stage::tanks || !selected)return physical;
    const auto room=active_room_membership();
    if(!room || !room->campaign || room->campaign->session!=selected->session || room->members.size()!=2)
        return ~0u;
    // The Campaign provider reports a local device port, while the shared
    // camouflage widget compares a human slot. Each online peer owns pad 0.
    if(physical!=0)return ~0u;
    return room->local==room->owner?0u:1u;
}

extern "C" int tb_campaign_level_input(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);
    if(stage!=Stage::guest_selection || !selected || (ctx->gpr[4]>=3 && ctx->gpr[4]<=6))return 0;
    // Keep native activation/deactivation and updates; only the host navigates
    // the mission widgets. This does not change any device or focus setting.
    const auto room=active_room_membership();
    if(!room || !room->campaign || room->campaign->session!=selected->session || room->local==room->owner)return 0;
    ctx->gpr[3]=1;return 1;
}

extern "C" int tb_campaign_pause_open(void* context) {
    if(pause_presenting || !playing_scene())return 0;
    request_pause(true);
    // The original constructor is invoked only by the admitted host decision.
    static_cast<ppu_context*>(context)->gpr[3]=0;return 1;
}
extern "C" void tb_campaign_pause_hold(void* context) {
    if(playing_scene() && tb::campaign_native::paused())
        static_cast<ppu_context*>(context)->gpr[4]=1;
}
extern "C" void tb_campaign_pause_poll(void*) {
    auto& session=tb::campaign_native::session();const auto& d=session.descriptor();
    if(d.session!=pause_session) {
        pause_session=d.session;pause_menu=0;pause_menu_seen=false;
        pause_request_serial=~0u;pause_request_sent={};
    }
    if(!playing_scene())return;
    for(const auto& request:take_campaign_pause_requests(d.room))
        tb::campaign_native::pause_request(request.paused,request.sender,request.session,request.attempt,request.serial);
    if(!tb::campaign_native::paused() || !pause_menu)return;
    const auto scene=playing_scene(),current=vm_read32(scene+0xa4);
    if(current==pause_menu && guest_range(current,0x80) && vm_read8(current+0x78))pause_menu_seen=true;
    // Options may temporarily replace a root. That is not a Resume request.
    if(pause_menu_seen && ((!current && !vm_read32(scene+0xa8)) ||
        (current==pause_menu && guest_range(current,0x80) && !vm_read8(current+0x78))))request_pause(false);
}
extern "C" void tb_campaign_pause_apply(void* context,bool paused) {
    const auto scene=playing_scene();if(!scene)return;
    auto guest=*static_cast<ppu_context*>(context);
    if(paused) {
        pause_presenting=true;call(guest,0x000bc1c4);pause_presenting=false;
        pause_menu=uint32_t(guest.gpr[3]);pause_menu_seen=false;
        if(!guest_range(pause_menu,0x80))return;
        guest.gpr[3]=scene+0x9c;guest.gpr[4]=pause_menu;call(guest,0x001434b8);
    } else {
        // Shared Resume also closes an Options page opened under this pause.
        guest.gpr[3]=scene+0x9c;guest.gpr[4]=0;call(guest,0x001434b8);
        pause_menu=0;pause_menu_seen=false;
    }
    call(guest,0x0001f2e4);call(guest,0x00033ab0);
    if(!guest_range(guest.gpr[3],0x24))return;
    guest.gpr[4]=paused;call(guest,0x0002e748);
    trace(paused?"shared-pause-admitted":"shared-resume-admitted");
}

extern "C" void tb_campaign_flow_round(void* context) {
    const auto& session=tb::campaign_native::session();const auto& d=session.descriptor();
    if(!d.session)return;
    // Match entry already used the native two-player tank/load barrier. A
    // subsequent attempt's destination comes only from its admitted commit.
    flow_view=FlowView{};flow_view.session=d.session;flow_view.attempt=session.attempt();
    if(session.phase()==campaign::Phase::playing || session.phase()==campaign::Phase::debrief) {
        flow_view.retrying=true;tb::campaign_native::flow_retry(context);
    }
    vm_write32(app()+0x2c,d.chapter);vm_write32(app()+0x30,d.mission);
    if(selected){selected->chapter=d.chapter;selected->mission=d.mission;}
}
extern "C" int tb_campaign_briefing_copy(void* context,unsigned background) {
    const auto& session=tb::campaign_native::session();
    if(!session.descriptor().session || !app())return 0;
    auto* ctx=static_cast<ppu_context*>(context);
    if(!guest_range(ctx->gpr[4],0x1c) || vm_read32(ctx->gpr[4]+0x14))return 0;
    const auto chapter=vm_read32(app()+0x2c);if(chapter>=10)return 0;
    // These are the title's chapter briefing and common frame assets. No
    // mission definition, objective string or save is copied from Mission 1.
    const auto path=background?std::string("data/2d/sprites/prologues/basicwindow/basicwindow.xml"):
        "data/2d/sprites/prologues/chapter"+std::to_string(chapter+1)+"/chapter"+std::to_string(chapter+1)+".xml";
    if(ctx->gpr[1]<0x200 || !guest_range(ctx->gpr[1]-0x200,0x200))return 0;
    auto guest=*ctx;guest.gpr[1]-=0x200;
    const auto text=uint32_t(guest.gpr[1]+0xc0),temporary=uint32_t(guest.gpr[1]+0x80);
    for(unsigned n=0;n<=path.size();++n)vm_write8(text+n,n==path.size()?0:uint8_t(path[n]));
    guest.gpr[3]=temporary;guest.gpr[4]=text;call(guest,0x007cb718);
    guest.gpr[3]=ctx->gpr[3];guest.gpr[4]=temporary;guest.gpr[5]=ctx->gpr[5];guest.gpr[6]=ctx->gpr[6];call(guest,0x007c8de8);
    const auto result=guest.gpr[3];guest.gpr[3]=temporary;call(guest,0x007cb480);
    ctx->gpr[3]=result;return 1;
}
extern "C" int tb_campaign_briefing_gate(void*,int confirmed) {
    const auto& session=tb::campaign_native::session();
    if(!session.descriptor().session)return confirmed!=0;
    if(flow_view.session!=session.descriptor().session || flow_view.attempt!=session.attempt())return 0;
    flow_view.briefing=true;flow_view.briefing_confirm|=confirmed!=0;
    if((session.phase()==campaign::Phase::loading || session.phase()==campaign::Phase::briefing) && tb::campaign_native::players_ready())
        tb::campaign_native::flow_ready(flow_view.briefing_confirm);
    if(session.phase()!=campaign::Phase::intro || flow_view.briefing_released)return 0;
    flow_view.briefing_released=true;return 1;
}
extern "C" int tb_campaign_results_gate(void*,int confirmed) {
    const auto& session=tb::campaign_native::session();
    if(!session.descriptor().session)return confirmed!=0;
    flow_view.debrief=true;flow_view.debrief_confirm|=confirmed!=0;
    if(flow_view.attempt==session.attempt() && (session.phase()==campaign::Phase::playing || session.phase()==campaign::Phase::debrief))
        tb::campaign_native::flow_ready(flow_view.debrief_confirm);
    if(!confirmed || !flow_view.result_release || flow_view.result_consumed==flow_view.result_release)return 0;
    flow_view.result_consumed=flow_view.result_release;return 1;
}
extern "C" int tb_campaign_results_dismiss(void*,int confirmed) {
    if(!tb::campaign_native::session().descriptor().session)return confirmed!=0;
    flow_view.debrief_confirm|=confirmed!=0;
    if(flow_view.result_closing || !flow_view.result_release)return 0;
    flow_view.result_closing=true;return 1;
}
extern "C" int tb_campaign_shared_flow() {return tb::campaign_native::session().descriptor().session!=0;}
extern "C" int tb_campaign_results_continue(void* context) {
    const auto& session=tb::campaign_native::session();
    if(!session.descriptor().session || session.phase()!=campaign::Phase::loading)return 0;
    // ACBC8 advances the original mission index and requests reconstruction.
    // The admitted commit already assigned the index; retain its reload request.
    auto guest=*static_cast<ppu_context*>(context);call(guest,0x0001f2e4);
    if(!guest_range(guest.gpr[3],0x17))return 0;
    vm_write8(guest.gpr[3]+0x16,1);
    trace("shared-next-mission-reload");return 1;
}
extern "C" void tb_campaign_flow_poll(void* context) {
    auto& session=tb::campaign_native::session();const auto& d=session.descriptor();
    if(!d.session || session.phase()==campaign::Phase::exited || !app())return;
    if(flow_view.session==d.session && flow_view.attempt==session.attempt()) {
        if(flow_view.retrying)tb::campaign_native::flow_retry();
        if(flow_view.briefing && tb::campaign_native::players_ready() && (session.phase()==campaign::Phase::loading || session.phase()==campaign::Phase::briefing))
            tb::campaign_native::flow_ready(flow_view.briefing_confirm);
        if(flow_view.debrief && (session.phase()==campaign::Phase::playing || session.phase()==campaign::Phase::debrief))
            tb::campaign_native::flow_ready(flow_view.debrief_confirm);
        if(session.phase()==campaign::Phase::intro && flow_view.briefing_released) {
            auto guest=*static_cast<ppu_context*>(context);call(guest,0x0001f2e4);call(guest,0x00033ab0);
            if(guest_range(guest.gpr[3],0x18) && !vm_read32(guest.gpr[3]+0x14))tb::campaign_native::flow_ready();
        }
    }
    for(const auto& message:take_campaign_ready(d.room))tb::campaign_native::flow_peer(message.report,message.sender);
    for(const auto& message:take_campaign_control(d.room))tb::campaign_native::flow_menu_apply(context,message.commit,message.sender);
    const auto now=Clock::now();
    if(!session.host() && now-flow_view.sent>=std::chrono::milliseconds(100)) {
        if(send_campaign_ready(d.room,tb::campaign_native::flow_report()))flow_view.sent=now;
    }
    tb::campaign_native::flow_prepare();
    if(session.host() && session.pending() &&
       (session.pending()->from==campaign::Phase::playing || session.pending()->from==campaign::Phase::debrief ||
        (session.attempt()>1 && session.pending()->from==campaign::Phase::loading))) {
        const auto decision=*session.pending();
        if(send_campaign_control(d.room,decision))tb::campaign_native::flow_menu_apply(context,decision,d.host);
    }
#if TB_DEVELOPER_DIAGNOSTICS
    if(std::getenv("TB_CAMPAIGN_TRACE")) {
        const auto report=tb::campaign_native::flow_report();
        const auto state=unsigned(session.phase()) | (unsigned(report.ready)<<8) | (unsigned(report.confirmed)<<9) |
            (unsigned(flow_view.briefing)<<10) | (unsigned(flow_view.debrief)<<11) | (unsigned(bool(session.pending()))<<12);
        static uint64_t previous_session=0;static unsigned previous_state=~0u;
        if(previous_session!=d.session || previous_state!=state) {
            std::fprintf(stderr,"[campaign-ui] flow phase=%u attempt=%u transition=%llu ready=%u confirm=%u briefing=%u debrief=%u pending=%u\n",
                unsigned(session.phase()),session.attempt(),static_cast<unsigned long long>(session.transition()),unsigned(report.ready),unsigned(report.confirmed),
                unsigned(flow_view.briefing),unsigned(flow_view.debrief),unsigned(bool(session.pending())));
            previous_session=d.session;previous_state=state;
        }
    }
#endif
}
extern "C" void tb_campaign_flow_apply(void* context,const campaign::Commit* c) {
    if(!c)return;
    if(c->to==campaign::Phase::loading) {
        vm_write32(app()+0x2c,c->chapter);vm_write32(app()+0x30,c->mission);
        if(selected){selected->chapter=c->chapter;selected->mission=c->mission;}
        if(c->action==campaign::Action::retry) {
            flow_view.attempt=tb::campaign_native::session().attempt();flow_view.retrying=false;
            flow_view.briefing_released=false;flow_view.debrief=false;flow_view.debrief_confirm=false;
            flow_view.result_release=0;flow_view.result_consumed=0;flow_view.result_closing=false;
            // Internal Campaign reconstruction skips Battle's outer round
            // start callback. Reuse it to reset and arm the native scheduler.
            auto guest=*static_cast<ppu_context*>(context);call(guest,0x000ad8a4);
            trace("native-retry-round-start");
        }
    }
    if(c->action!=campaign::Action::retry && c->from==campaign::Phase::debrief && (c->to==campaign::Phase::loading || c->to==campaign::Phase::exited))
        flow_view.result_release=c->transition;
    trace("shared-lifecycle-admitted");
}
