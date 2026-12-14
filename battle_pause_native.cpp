#include "battle_pause_native.h"
#include "rpcn/matching.h"
#include "rpcn/matching_data.h"
#include "rpcn/online_pause_driver.h"
#include "ppu_recomp.h"
#include "diagnostics_policy.h"
#include "fps_overlay.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <limits>
#include <cstring>
extern "C" void ps3_indirect_call_to(ppu_context*,uint32_t);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
namespace {
namespace pause=tb::rpcn::online_pause;
using Clock=std::chrono::steady_clock;
pause::Driver driver;
uint64_t room_id=0,nonce=0;
uint32_t round_epoch=0,menu=0,closing_menu=0,last_frame=0;
uint64_t frame_high=0;
bool presenting=false,menu_seen=false,view_paused=false,want_pause=false,seen_frame=false,broken=false,barrier_parked=false;
Clock::time_point retried{};
bool start_down=false;
void call(ppu_context& ctx,uint32_t function) {
    ps3_indirect_call_to(&ctx,function);
    while(g_trampoline_fn){auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&ctx);}
}
bool range(uint64_t address,uint64_t size){return tb::rpcn::guest_range(address,size);}
uint32_t scene() {
    if(!range(0xaf1b38,4))return 0;
    auto app=vm_read32(0xaf1b38);if(!range(app,0x34) || vm_read32(app+0x28)!=0)return 0;
    auto s=vm_read32(app+0x20);return range(s,0xb0)?s:0;
}
bool active(){return room_id && round_epoch && driver.coordinator().phase()!=pause::Phase::inactive;}
auto sender(){return [](const pause::Record& r,bool retry){return tb::rpcn::queue_online_pause_record(r.binding.room,r,retry);};}
void trace(const char* event,uint64_t frame=0) {
#if TB_DEVELOPER_DIAGNOSTICS
    if(tb_runtime_getenv("TB_OFFLINE_TRACE"))std::fprintf(stderr,"[battle-pause] event=%s room=%llu round=%u serial=%llu frame=%llu paused=%u failed=%u ms=%llu\n",event,
        static_cast<unsigned long long>(room_id),round_epoch,static_cast<unsigned long long>(driver.coordinator().serial()),
        static_cast<unsigned long long>(frame),unsigned(driver.coordinator().paused()),unsigned(driver.failed()),
        static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count()));
#else
    (void)event;(void)frame;
#endif
}
void mission(ppu_context& guest,bool value) {
    call(guest,0x0001f2e4);call(guest,0x00033ab0);
    if(range(guest.gpr[3],0x24)){guest.gpr[4]=value;call(guest,0x0002e748);}
}
void present(ppu_context& ctx,bool paused) {
    auto s=scene();if(!s)return;
    auto guest=ctx;
    if(paused) {
        closing_menu=0;presenting=true;call(guest,0x000bc1c4);presenting=false;
        menu=uint32_t(guest.gpr[3]);menu_seen=false;
        if(range(menu,0x80)){guest.gpr[3]=s+0x9c;guest.gpr[4]=menu;call(guest,0x001434b8);}
    } else {
        closing_menu=menu;guest.gpr[3]=s+0x9c;guest.gpr[4]=0;call(guest,0x001434b8);menu=0;menu_seen=false;
    }
    view_paused=paused;barrier_parked=false;mission(guest,paused);trace(paused?"paused":"resumed",driver.coordinator().latest_frame());
}
void synchronize_view(ppu_context& ctx) {
    if(driver.coordinator().paused()!=view_paused)present(ctx,driver.coordinator().paused());
}
std::optional<uint64_t> compatible(const tb::rpcn::RoomMembership& room) {
    if(room.campaign || room.members.size()<2 || room.members.size()>4)return {};
    uint64_t owner_nonce=0;
    for(auto member:room.members) {
        auto found=std::find_if(room.pause_capabilities.begin(),room.pause_capabilities.end(),[&](const auto& cap){return cap.first==member && cap.second;});
        if(found==room.pause_capabilities.end())return {};
        if(member==room.owner)owner_nonce=found->second;
    }
    return owner_nonce?std::optional(owner_nonce):std::nullopt;
}
bool named(uint32_t widget,const char* name) {
    if(!range(widget,0x80))return false;
    const auto length=vm_read32(widget+0x18),capacity=vm_read32(widget+0x1c);
    if(length!=std::strlen(name))return false;
    const auto text=capacity<=15?widget+8:vm_read32(widget+8);
    if(!range(text,length))return false;
    for(unsigned i=0;i<length;++i)if(vm_read8(text+i)!=uint8_t(name[i]))return false;
    return true;
}
uint32_t revision(std::vector<uint16_t> members) {
    std::sort(members.begin(),members.end());uint32_t hash=2166136261u;
    for(auto member:members){hash=(hash^uint8_t(member>>8))*16777619u;hash=(hash^uint8_t(member))*16777619u;}
    return hash?hash:1;
}
}
extern "C" void tb_battle_pause_reset() {
    if(room_id)tb::rpcn::close_online_pause_channel(room_id);
    driver.retire();room_id=nonce=0;round_epoch=menu=closing_menu=last_frame=0;frame_high=0;
    presenting=menu_seen=view_paused=want_pause=seen_frame=broken=barrier_parked=start_down=false;retried={};
}
extern "C" void tb_battle_pause_round(void*) {
    const auto room=tb::rpcn::active_room_membership();
    if(!scene() || !room || !compatible(*room)){tb_battle_pause_reset();return;}
    const auto owner_nonce=*compatible(*room);
    if(room_id!=room->room || nonce!=owner_nonce){tb_battle_pause_reset();room_id=room->room;nonce=owner_nonce;}
    if(round_epoch==std::numeric_limits<uint32_t>::max()){broken=true;return;}
    tb::rpcn::close_online_pause_channel(room_id);driver.retire();++round_epoch;
    menu=closing_menu=last_frame=0;frame_high=0;menu_seen=view_paused=want_pause=seen_frame=broken=barrier_parked=false;retried={};
    // A round can replace the world while Start is still asserted. Require a
    // released sample before accepting a new edge in the replacement round.
    start_down=true;
    pause::Binding binding{nonce,room_id,round_epoch,revision(room->members),room->owner};
    if(!tb::rpcn::open_online_pause_channel(binding) || !driver.open(binding,room->local,room->members,6)){broken=true;return;}
    trace("round");
}
extern "C" void tb_battle_pause_poll(void* context) {
    if(!active())return;
    const auto roster=tb::rpcn::active_room_membership();
    if(!roster || roster->room!=room_id || roster->campaign){tb_battle_pause_reset();return;}
    if(roster->owner!=driver.coordinator().binding().owner || revision(roster->members)!=driver.coordinator().binding().roster_revision){broken=true;tb::rpcn::fail_online_pause_channel(room_id);return;}
    auto& ctx=*static_cast<ppu_context*>(context);
    if(closing_menu && scene() && vm_read32(scene()+0xa4)!=closing_menu && vm_read32(scene()+0xa8)!=closing_menu)closing_menu=0;
    const auto incoming=tb::rpcn::take_online_pause_records(room_id);
    const auto results=tb::rpcn::take_online_pause_results(room_id);
    driver.poll(incoming,results,sender());
    if(driver.failed() || broken){tb::rpcn::fail_online_pause_channel(room_id);return;}
    const auto now=Clock::now();
    if(now-retried>std::chrono::milliseconds(750)){driver.retry(sender());retried=now;}
    synchronize_view(ctx);
    if(want_pause && driver.coordinator().enabled()) {
        if(driver.request(true,sender()) || driver.coordinator().paused())want_pause=false;
    }
    if(view_paused && menu && scene()) {
        const auto current=vm_read32(scene()+0xa4);
        if(current==menu && range(menu,0x80) && vm_read8(menu+0x78))menu_seen=true;
        if(menu_seen && ((!current && !vm_read32(scene()+0xa8)) || (current==menu && !vm_read8(menu+0x78))))driver.request(false,sender());
    }
}
extern "C" int tb_battle_pause_open(void* context) {
    if(presenting || !active() || !scene())return 0;
    want_pause=true;static_cast<ppu_context*>(context)->gpr[3]=0;trace("request");return 1;
}
extern "C" void tb_battle_pause_hold(void* context) {
    if(active() && scene() && (driver.coordinator().paused() || barrier_parked || broken || driver.failed()))static_cast<ppu_context*>(context)->gpr[4]=1;
}
extern "C" int tb_battle_pause_admit(void* context) {
    if(!active())return 1;
    tb_battle_pause_poll(context);
    if(!active())return 1; // Polling may observe native room teardown.
    if(broken || driver.failed()){barrier_parked=true;auto guest=*static_cast<ppu_context*>(context);mission(guest,true);return 0;}
    auto& ctx=*static_cast<ppu_context*>(context);auto scheduler=uint32_t(ctx.gpr[31]);
    if(!range(scheduler,0x18)){broken=true;return 0;}
    const auto frame=vm_read32(scheduler+4);
    if(seen_frame && frame<last_frame) {
        if(last_frame-frame<0x80000000u){broken=true;return 0;}
        frame_high+=uint64_t(1)<<32;
    }
    seen_frame=true;last_frame=frame;
    const auto admitted=driver.admit(frame_high+frame,sender());synchronize_view(ctx);
    const bool park=admitted==pause::Admission::parked;
    if(park!=barrier_parked){barrier_parked=park;auto guest=ctx;mission(guest,park || driver.coordinator().paused());}
    return !park;
}
extern "C" int tb_battle_pause_scheduler_continue(void* context) {
    // Shared pause freezes the mission, but still consumes ordered stock frames.
    // The title's own missing-input wait must continue to hold admission.
    const auto scheduler=uint32_t(static_cast<ppu_context*>(context)->gpr[31]);
    return active() && driver.coordinator().paused() && range(scheduler,0x18) && !vm_read8(scheduler+0xd);
}
extern "C" int tb_battle_pause_expand(void* context) {
    if(!active() || !driver.coordinator().paused())return 0;
    auto guest=*static_cast<ppu_context*>(context);
    const auto message=uint32_t(guest.gpr[4]);
    if(!range(message,0x50) || vm_read32(message)!=0xa78a68 || vm_read8(message+14)!=0xff)return 0;
    // Do not queue gameplay commands from menus. Keep the compact packet's
    // ownership and frame retirement in the native caller.
    for(unsigned slot=0;slot<4;++slot){call(guest,0x00164274);guest.gpr[4]=4;guest.gpr[5]=slot;call(guest,0x0015b924);}
    return 1;
}
extern "C" void tb_battle_pause_pack(uint32_t message) {
    if(!active() || !driver.coordinator().paused() || !range(message,0x50) || vm_read8(message+14)!=0xff)return;
    // Keep the stock 36-byte payload, four slots, frame and delta unchanged.
    // Native invalid-input bits suppress per-player command construction.
    for(unsigned slot=0;slot<4;++slot)for(unsigned byte=0;byte<8;++byte)vm_write8(message+0x30+slot*8+byte,0xff);
}

extern "C" int tb_battle_pause_frame_advance(){return active() && (barrier_parked || broken || driver.failed());}

extern "C" int tb_battle_pause_action(void* context,uint32_t selected) {
    auto& ctx=*static_cast<ppu_context*>(context);
    if(!active() || !view_paused || uint32_t(ctx.gpr[30])!=5 || !scene() || vm_read32(scene()+0xa4)!=menu)return 0;
    if(!named(selected,"Resume"))return 0;
    driver.request(false,sender());trace("resume-request");
    // Consume the activation before native code sets the close flag. Keep all
    // menus visible, including this one, until the shared release is admitted.
    ctx.gpr[3]=1;return 1;
}

extern "C" int tb_battle_pause_start(void*) {
    const auto room=tb::rpcn::active_room_membership();
    if(!room || room->campaign)return 0;
    if(compatible(*room))return 0; // Native code retains host Start versus guest Ready authority.
    static Clock::time_point notified{};
    const auto now=Clock::now();
    if(now-notified>std::chrono::seconds(3)) {
        tb_show_network_toast("ONLINE BATTLE","Shared pause requires updated players on every connection.");
        notified=now;
    }
    return 1;
}

extern "C" void tb_battle_pause_input(void* context) {
    if(!active() || !scene())return;
    auto guest=*static_cast<ppu_context*>(context);
    // Read the same native local input object used by Tank::Update, after the
    // application's input update. No actor must survive to request a menu.
    call(guest,0x0019f87c);
    if(!range(guest.gpr[3],4))return;
    const auto table=vm_read32(guest.gpr[3]);if(!range(table,12))return;
    const auto opd=vm_read32(table+8);if(!range(opd,8))return;
    guest.gpr[4]=0;guest.gpr[2]=vm_read32(opd+4);call(guest,vm_read32(opd));
    if(!range(guest.gpr[3],0x605))return;
    const bool pressed=vm_read8(guest.gpr[3]+0x604)!=0;
    if(pressed && !start_down && !view_paused && !driver.coordinator().pending() && !vm_read32(scene()+0xa4))want_pause=true;
    start_down=pressed;
}

extern "C" double tb_battle_pause_menu_delta(uint32_t root,double delta) {
    // Only this session's pause backdrop gets a shorter native animation.
    // The manager retains its original delta for input, simulation and other UI.
    if(active() && root && (root==menu || root==closing_menu) && delta>0 && delta<1)return delta*3;
    return delta;
}
