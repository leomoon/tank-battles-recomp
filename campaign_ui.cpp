#include "ppu_recomp.h"
#include "rpcn/campaign_ui_bridge.h"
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
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

extern void func_000B4CB0(ppu_context*);
extern void func_0001A1EC(ppu_context*);
extern void func_001694C8(ppu_context*);
extern void func_00169284(ppu_context*);
extern void func_0014B1D4(ppu_context*);
extern void func_000DCE84(ppu_context*);
extern void func_00154508(ppu_context*);
extern void func_001536A0(ppu_context*);

namespace {
using namespace tb::rpcn;
constexpr uint32_t application=0xaf1b38,level_callback=0xaae228;
uint32_t pending_menu=0;
uint64_t invite_epoch=0,entered_guest_epoch=0,cancel_epoch=0;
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
uint32_t active_level() {
    const auto a=app();
    if (!a || vm_read32(a+0x28)!=1) return 0;
    const auto scene=vm_read32(a+0x20);
    if (!guest_range(scene,0x14dc) || vm_read32(scene+0xfb8+0x520)!=1) return 0;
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
    return current && !current->host && current->room;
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
