#include "campaign_native_input.h"
#include "campaign_trace.h"
#include "ppu_recomp.h"
#include <algorithm>
#include <bit>
#include <cmath>
#if TB_DEVELOPER_DIAGNOSTICS
#include <cstdio>
#endif

extern "C" void ps3_indirect_call_to(ppu_context*,uint32_t);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
extern "C" void tb_campaign_pause_apply(void*,bool);
extern "C" void tb_campaign_flow_apply(void*,const tb::rpcn::campaign::Commit*);
namespace {
namespace wire=tb::rpcn::campaign::input;
using tb::rpcn::campaign::Commit;
struct Runtime {
    tb::rpcn::campaign::Session session;
    wire::FrameGate gate;
    std::array<uint32_t,16> generations{};
    uint8_t host_peer=0xff;
    uint8_t guest_peer=0xff;
    uint64_t tick=0;
    uint32_t delta=0;
    uint32_t model_root=0,model_attempt=0;
    double model_milliseconds=0;
    bool model_advancing=false;
    std::optional<Commit> control;
    std::array<uint32_t,16> controllers{};
    uint16_t retire_inputs=0;
    wire::PauseState pause;
    std::optional<wire::PauseState> pending_pause;
    bool local_ready=false,confirmed=false,retry=false;
    std::optional<tb::rpcn::campaign::ReadyReport> peer_ready;
    uint32_t progress_scene=0;
    // The native save has settings at 0..0x48, scores at 0x48..0x1d8,
    // progress masks/statistics at 0x1d8..0x1f0, then magic/checksum.
    std::array<uint8_t,0x1f0-0x48> progress{};
} runtime;
bool active(){return runtime.session.phase()!=tb::rpcn::campaign::Phase::exited;}
bool range(uint64_t at,uint64_t size) {
    return vm_base && at>=0x10000 && at<0xe0000000ull && size<=0xe0000000ull-at &&
           (!ppu_vm_size || (at<=ppu_vm_size && size<=ppu_vm_size-at));
}
void call(ppu_context& ctx,uint32_t function) {
    ps3_indirect_call_to(&ctx,function);
    while(g_trampoline_fn){const auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&ctx);}
}
void discard(ppu_context* ctx,uint32_t object) {
    if(!range(object,4))return;
    const auto table=vm_read32(object);
    if(!range(table,12))return;
    const auto opd=vm_read32(table+8);
    if(!range(opd,8))return;
    auto guest=*ctx;guest.gpr[3]=object;guest.gpr[2]=vm_read32(opd+4);call(guest,vm_read32(opd));
}
std::optional<wire::Metadata> metadata(uint32_t message) {
    if(!range(message,wire::allocation))return {};
    std::array<uint8_t,wire::metadata_size> bytes{};
    for(unsigned n=0;n<bytes.size();++n)bytes[n]=vm_read8(message+wire::metadata_offset+n);
    return wire::decode(bytes);
}
// Observe transport, admission and expansion separately. Keep this bounded and
// opt-in: these records must never change packet ownership or acceptance.
void diagnostic(unsigned stage,const char* reason,uint32_t object) {
#if TB_DEVELOPER_DIAGNOSTICS
    if(!tb_runtime_getenv("TB_CAMPAIGN_TRACE"))return;
    static uint64_t session=0;
    static uint32_t attempt=0;
    static std::array<unsigned,3> accepted{},rejected{};
    const auto current=runtime.session.descriptor().session;
    if(session!=current || attempt!=runtime.session.attempt()) {
        session=current;attempt=runtime.session.attempt();accepted={};rejected={};
    }
    if(reason) {if(rejected[stage]++>=64)return;}
    else if((accepted[stage]++&255)!=0)return;
    const auto m=metadata(object);
    unsigned changed=0;
    if(m)for(unsigned slot=0;slot<wire::slots;++slot)
        if(m->generations[slot]!=runtime.generations[slot])changed|=1u<<slot;
    std::fprintf(stderr,"[campaign-input] stage=%u result=%s role=%s session=%llu attempt=%u frame=%u packet_session=%llu packet_attempt=%u tick=%llu phase=%u generations=%04x pause=%u/%u packet_pause=%u/%u accepted=%u rejected=%u\n",
        stage,reason?reason:"accepted",runtime.session.host()?"host":"guest",
        static_cast<unsigned long long>(current),runtime.session.attempt(),range(object,48)?vm_read32(object+44):0,
        static_cast<unsigned long long>(m?m->session:0),m?m->attempt:0,static_cast<unsigned long long>(m?m->tick:0),
        unsigned(runtime.session.phase()),changed,runtime.pause.serial,unsigned(runtime.pause.paused),
        m?m->pause.serial:0,unsigned(m && m->pause.paused),accepted[stage],rejected[stage]);
#else
    (void)stage;(void)reason;(void)object;
#endif
}
void reset_gate() {
    runtime.gate.begin(runtime.session.descriptor().session,runtime.session.attempt(),runtime.generations,runtime.pause);
}
void retire_inputs(ppu_context& guest) {
    for(unsigned slot=0;slot<wire::slots;++slot)if(runtime.retire_inputs&(1u<<slot)) {
        for(unsigned type:{3u,4u}) {
            call(guest,0x00164274);guest.gpr[4]=type;guest.gpr[5]=slot;call(guest,0x0015b924);
        }
    }
    runtime.retire_inputs=0;
}
void retire_batches(ppu_context& guest) {
    // Round-start resets the scheduler, but not the message manager's queue.
    // An old compact batch can otherwise consume a new round's frame before
    // expansion rejects its attempt. Keep the new scene's raw seed inputs.
    call(guest,0x00164274);guest.gpr[4]=9;guest.gpr[5]=uint32_t(-1);call(guest,0x0015b924);
}
void restore_progress() {
    const auto scene=runtime.progress_scene;
    // The application owns this persistent scene. Never write through a
    // retired scene address after an application/profile replacement.
    if(!scene || !range(0xaf1b38,4))return;
    const auto app=vm_read32(0xaf1b38);
    if(!range(app,0x24) || vm_read32(app+0x20)!=scene || !range(scene,0x1ff8))return;
    for(unsigned i=0;i<runtime.progress.size();++i)vm_write8(scene+0x1e48+i,runtime.progress[i]);
}
}
namespace tb::campaign_native {
bool open(const rpcn::campaign::Descriptor& d,uint16_t local,const std::array<uint8_t,32>& content,uint8_t host_peer,uint8_t guest_peer,bool native_loading) {
    if(host_peer==0xff || guest_peer==0xff || host_peer==guest_peer || !runtime.session.open(d,local,content,native_loading?rpcn::campaign::Phase::loading:rpcn::campaign::Phase::selection))return false;
    restore_progress();runtime.progress_scene=0;
    runtime.host_peer=host_peer;runtime.guest_peer=guest_peer;runtime.generations.fill(0);runtime.tick=0;runtime.delta=0;runtime.control.reset();runtime.pause={};runtime.pending_pause.reset();reset_gate();
    runtime.local_ready=false;runtime.confirmed=false;runtime.retry=false;runtime.peer_ready.reset();
    runtime.model_root=0;runtime.model_attempt=0;runtime.model_milliseconds=0;runtime.model_advancing=false;
    TB_CAMPAIGN_TRACE_BIND(d.session,runtime.session.attempt());return true;
}
void close(){restore_progress();TB_CAMPAIGN_TRACE_FLUSH(2);TB_CAMPAIGN_TRACE_BIND(0,0);runtime=Runtime{};}
bool players_ready() {
    if(!active())return false;
    for(unsigned slot=0;slot<2;++slot) {
        const auto controller=runtime.controllers[slot];
        if(!range(controller,0x7c) || vm_read32(controller)!=0xa76ac8 || vm_read32(controller+0x30)!=slot)return false;
    }
    return true;
}
void capture_progress(uint32_t scene) {
    if(!active() || runtime.session.host() || runtime.progress_scene || !range(scene,0x1ff8))return;
    for(unsigned i=0;i<runtime.progress.size();++i)runtime.progress[i]=vm_read8(scene+0x1e48+i);
    runtime.progress_scene=scene;
}
rpcn::campaign::Session& session(){return runtime.session;}
void generations(const std::array<uint32_t,16>& values) {
    if(values==runtime.generations)return;
    for(unsigned slot=0;slot<wire::slots;++slot)
        if(values[slot]!=runtime.generations[slot])runtime.retire_inputs|=uint16_t(1u<<slot);
    runtime.generations=values;reset_gate();
}
void simulation(uint64_t tick,float delta) {
    if(!std::isfinite(delta) || delta<0 || delta>0.25f)return;
    runtime.tick=tick;runtime.delta=std::bit_cast<uint32_t>(delta);
}
bool commit(const Commit& value) {
    if(!active() || !runtime.session.host() || !runtime.session.can_commit() ||
       value.session!=runtime.session.descriptor().session || value.attempt!=runtime.session.attempt()+unsigned(value.to==rpcn::campaign::Phase::loading))return false;
    auto candidate=runtime.session;
    if(!candidate.apply(value,runtime.session.descriptor().host,value.tick))return false;
    runtime.control=value;return true;
}
bool paused(){return active() && runtime.pause.paused;}
wire::PauseState pause_state(){return runtime.pause;}
bool pause_request(bool value,uint16_t sender,uint64_t session,uint32_t attempt,uint32_t serial) {
    const auto& d=runtime.session.descriptor();
    if(!active() || !runtime.session.host() || session!=d.session || attempt!=runtime.session.attempt() ||
       (sender!=d.host && sender!=d.guest) || serial!=runtime.pause.serial ||
       serial==UINT32_MAX || value==runtime.pause.paused || runtime.pending_pause)return false;
    runtime.pending_pause=wire::PauseState{serial+1,value};return true;
}
void flow_ready(bool confirmed){runtime.local_ready=true;runtime.confirmed|=confirmed;}
void flow_retry(void* context) {
    using rpcn::campaign::Phase;
    if(active() && (runtime.session.phase()==Phase::playing || runtime.session.phase()==Phase::debrief)) {
        if(context && !runtime.retry) {
            auto guest=*static_cast<ppu_context*>(context);
            runtime.retire_inputs=0xffff;retire_inputs(guest);runtime.controllers.fill(0);
        }
        runtime.local_ready=true;runtime.retry=true;
    }
}
rpcn::campaign::ReadyReport flow_report() {
    const auto& s=runtime.session;const auto& d=s.descriptor();
    return {d.session,s.transition(),s.attempt(),d.chapter,d.mission,s.phase(),runtime.local_ready,runtime.confirmed,runtime.retry};
}
bool flow_peer(const rpcn::campaign::ReadyReport& report,uint16_t sender) {
    const auto& s=runtime.session;const auto& d=s.descriptor();
    if(!active() || !s.host() || sender!=d.guest || report.session!=d.session || report.attempt!=s.attempt() ||
       report.transition!=s.transition() || report.chapter!=d.chapter || report.mission!=d.mission || report.phase!=s.phase())return false;
    if(runtime.peer_ready){runtime.peer_ready->ready|=report.ready;runtime.peer_ready->confirmed|=report.confirmed;runtime.peer_ready->retry|=report.retry;}
    else runtime.peer_ready=report;
    return true;
}
void flow_prepare() {
    using namespace rpcn::campaign;
    auto& s=runtime.session;const auto& d=s.descriptor();
    if(!active() || !s.host() || s.pending() || !runtime.local_ready || !runtime.peer_ready || !runtime.peer_ready->ready || (runtime.pause.paused && !runtime.retry))return;
    auto next=s.phase();auto action=Action::advance;auto chapter=d.chapter,mission=d.mission;
    if(runtime.retry || runtime.peer_ready->retry) {
        if(!runtime.retry || !runtime.peer_ready->retry)return;
        next=Phase::loading;action=Action::retry;
    } else switch(s.phase()) {
    case Phase::loading:next=Phase::briefing;break;
    case Phase::briefing:if(!runtime.confirmed && !runtime.peer_ready->confirmed)return;next=Phase::intro;break;
    case Phase::intro:next=Phase::playing;break;
    case Phase::playing:next=Phase::debrief;break;
    case Phase::debrief:
        if(!runtime.confirmed && !runtime.peer_ready->confirmed)return;
        if(chapter*5+mission==49){next=Phase::exited;action=Action::cancel;}
        else {const auto index=chapter*5+mission+1;chapter=index/5;mission=index%5;next=Phase::loading;}
        break;
    default:return;
    }
    if(const auto c=s.propose(next,action,s.boundary(),chapter,mission,0))s.ready(d.guest,d.session,c->transition);
}
bool flow_menu_apply(void* context,const Commit& c,uint16_t sender) {
    using namespace rpcn::campaign;
    auto& s=runtime.session;const auto& d=s.descriptor();
    // Results suspend the native gameplay producer. Admit their reliable
    // control records only on the title thread, after the local panel is ready.
    // Loading readiness may also use this path, but briefing release starts
    // the native intro clock and must always consume an ordered compact frame.
    if(!active() || !runtime.local_ready || sender!=d.host ||
       !((c.action==Action::retry && runtime.retry && c.to==Phase::loading && (c.from==Phase::playing || c.from==Phase::debrief)) ||
         (s.attempt()>1 && c.from==Phase::loading && c.to==Phase::briefing) ||
         (c.from==Phase::playing && c.to==Phase::debrief) ||
         (c.action!=Action::retry && c.from==Phase::debrief && (c.to==Phase::loading || c.to==Phase::exited))))return false;
    auto next=s;
    if(!next.pending() && !next.stage(c,sender,0))return false;
    if(!next.ready(d.host,d.session,c.transition) || !next.apply(c,sender,c.tick))return false;
    s=next;runtime.control.reset();runtime.local_ready=false;runtime.confirmed=false;runtime.retry=false;runtime.peer_ready.reset();
    if(c.to==Phase::loading) {
        auto guest=*static_cast<ppu_context*>(context);
        retire_batches(guest);
        if(c.action!=Action::retry) {runtime.retire_inputs=0xffff;retire_inputs(guest);runtime.controllers.fill(0);}
        runtime.generations.fill(s.attempt());runtime.pause={};runtime.pending_pause.reset();reset_gate();
        TB_CAMPAIGN_TRACE_BIND(d.session,s.attempt());
    }
    tb_campaign_flow_apply(context,&c);return true;
}
}
extern "C" void tb_campaign_native_save_snapshot(void* context) {
    // Run before the title copies its save snapshot and computes its native
    // checksum. Its asynchronous callback and redundant disk copies stay intact.
    auto* ctx=static_cast<ppu_context*>(context);
    if(runtime.progress_scene && ctx->gpr[4]==runtime.progress_scene+0x1e00)restore_progress();
}
extern "C" int tb_campaign_native_animations_local() {
    if(!active() || !range(0xaf1b38,4))return 0;
    const auto app=vm_read32(0xaf1b38);
    if(!range(app,0x2c) || vm_read32(app+0x28)!=1)return 0;
    const auto scene=vm_read32(app+0x20);
    if(!range(scene,8))return 0;
    const auto state=vm_read32(scene+4);
    return range(state,0x6dc) && vm_read32(state+0x6d8)==1;
}
extern "C" int tb_campaign_native_model_local(void* context) {
    if(!active() || runtime.model_advancing)return 0;
    const auto* ctx=static_cast<ppu_context*>(context);
    if(ctx->lr!=0x000e0e54)return 0;
    const auto application=range(0xaf1b38,4)?vm_read32(0xaf1b38):0;
    if(!range(application,0x2c) || vm_read32(application+0x28)!=1)return 0;
    // Keep the original outer traversal for render transforms and visibility.
    // Additional admitted-pass playback uses the same native root; repeated
    // outer calls receive the same shared clock and cannot advance playback.
    const auto root=uint32_t(static_cast<ppu_context*>(context)->gpr[3]);
    if(!range(root,0x348))return 0;
    runtime.model_root=root;return 0;
}
extern "C" void tb_campaign_native_model_clock(void* context) {
    if(runtime.model_advancing || tb_campaign_native_animations_local())
        static_cast<ppu_context*>(context)->gpr[4]=uint64_t(runtime.model_milliseconds);
}
extern "C" void tb_campaign_native_animations_step(void* context) {
    if(!tb_campaign_native_animations_local() || runtime.pause.paused)return;
    auto guest=*static_cast<ppu_context*>(context);
    const auto delta=guest.fpr[1];
    if(!std::isfinite(delta) || delta<0 || delta>0.25)return;
    // Resolve the native mission logic through its original accessors. The
    // scene's phase-state object is not the mission pause/clock object.
    call(guest,0x0001f2e4);call(guest,0x00033ab0);
    if(!range(guest.gpr[3],0x21) || vm_read8(guest.gpr[3]+0x20))return;
    // The native application advances this world-animation registry before
    // mission work, using its local UI delta. Destruction completion feeds
    // shared RNG in Block::Update. Advance the same registry once per admitted
    // actor pass instead; menus and non-Campaign calls keep their native path.
    if(runtime.model_attempt!=runtime.session.attempt()) {
        runtime.model_attempt=runtime.session.attempt();runtime.model_milliseconds=0;
    }
    runtime.model_milliseconds+=double(float(delta))*1000.;
    // Native outer updates run while waiting for input. Model playback uses
    // their accumulated integer milliseconds, separately from the fade
    // registry. Advance the original root traversal once at this same pass.
    if(range(runtime.model_root,0x348)) {
        guest.gpr[3]=runtime.model_root;guest.gpr[5]=0;
        guest.fpr[1]=double(float(delta))*1000.;
        runtime.model_advancing=true;call(guest,0x003e30a4);runtime.model_advancing=false;
    }
    call(guest,0x001794d4);guest.fpr[1]=delta;call(guest,0x00177f5c);
}
extern "C" unsigned tb_campaign_native_slots(uint32_t message) {
    return range(message,16) && vm_read8(message+14)==wire::campaign_tag?wire::slots:wire::battle_slots;
}
extern "C" void tb_campaign_native_retire_controller(uint32_t controller) {
    for(auto& bound:runtime.controllers)if(bound==controller)bound=0;
}
extern "C" void tb_campaign_native_bind_turret(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);
    const auto object=uint32_t(ctx->gpr[3]);
    if(!active() || !range(object,0x3b0) || vm_read32(object)!=0xa774e0)return;
    const auto slot=vm_read32(object+0x3ac),controller=vm_read32(object+0x3a0);
    if(slot<4 || slot>=wire::slots || !range(controller,0x7c) || vm_read32(controller)!=0xa76ac8)return;
    // Turret::SetPlayerId stores +0x3ac but never forwards it to the online
    // controller. Bind after native construction/configuration, before update.
    auto guest=*ctx;
    if(vm_read32(controller+0x30)!=slot) {
        guest.gpr[3]=controller;guest.gpr[4]=slot;call(guest,0x000489a0);
    }
    guest.gpr[29]=controller;tb_campaign_native_bind_controller(&guest);
}
extern "C" void tb_campaign_native_bind_controller(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);
    const auto controller=uint32_t(ctx->gpr[29]);
    if(!active() || !range(controller,0x7c) || vm_read32(controller)!=0xa76ac8)return;
    const auto slot=vm_read32(controller+0x30);
    if(slot>=wire::slots || runtime.controllers[slot]==controller)return;
    // This installs the native input generator, never the applied input buffer.
    // Human slots and device ports are distinct: both machines use local pad 0.
    const unsigned local_slot=runtime.session.host()?0:1;
    const bool human=slot<2,generate=human?slot==local_slot:(slot>=4 && runtime.session.host());
    auto guest=*ctx;
    uint32_t inner=0;
    if(generate) {
        guest.gpr[3]=uint64_t(vm_read32(controller+0x34))<<32|vm_read32(controller+0x38);
        guest.gpr[4]=uint64_t(vm_read32(controller+0x3c))<<32;
        guest.gpr[5]=human?0:1;guest.gpr[6]=0;
        call(guest,0x0004ac8c);inner=uint32_t(guest.gpr[3]);
        if(!range(inner,0x40))return;
        const auto invoke=[&](unsigned offset,unsigned value) {
            const auto table=vm_read32(inner);
            if(!range(table,offset+4))return false;
            const auto opd=vm_read32(table+offset);
            if(!range(opd,8))return false;
            guest.gpr[3]=inner;guest.gpr[4]=value;guest.gpr[2]=vm_read32(opd+4);
            call(guest,vm_read32(opd));return true;
        };
        if(!invoke(0x14,slot) || (human && !invoke(0x10,0))) {
            // Native generator disposal uses vtable +4, unlike messages (+8).
            const auto opd=vm_read32(vm_read32(inner)+4);
            guest.gpr[3]=inner;guest.gpr[2]=vm_read32(opd+4);call(guest,vm_read32(opd));return;
        }
        vm_write8(inner+0x20,vm_read8(controller+0x70));
    }
    const auto old=vm_read32(controller+0x74);
    if(old && range(old,4)) {
        const auto table=vm_read32(old);
        if(!range(table,8))return;
        const auto opd=vm_read32(table+4);
        if(!range(opd,8))return;
        guest.gpr[3]=old;guest.gpr[2]=vm_read32(opd+4);call(guest,vm_read32(opd));
    }
    vm_write32(controller+0x74,inner);
    runtime.controllers[slot]=controller;
}
extern "C" unsigned tb_campaign_native_payload(uint32_t message) {
    return range(message,16) && vm_read8(message+14)==wire::campaign_tag?wire::payload:wire::battle_payload;
}
extern "C" void tb_campaign_native_init(uint32_t message) {
    if(!active() || !range(message,wire::allocation))return;
    vm_write8(message+14,wire::campaign_tag);
    for(unsigned n=wire::data_offset+wire::battle_slots*wire::record_size;n<wire::metadata_offset;++n)vm_write8(message+n,0xff);
    for(unsigned n=wire::metadata_offset;n<wire::allocation;++n)vm_write8(message+n,0);
}
extern "C" void tb_campaign_native_finalize(uint32_t message) {
    if(!active() || !runtime.session.host() || !range(message,wire::allocation) || vm_read8(message+14)!=wire::campaign_tag)return;
    wire::Metadata m;m.session=runtime.session.descriptor().session;m.attempt=runtime.session.attempt();
    m.tick=vm_read32(message+0x2c);m.delta=vm_read32(message+8);m.generations=runtime.generations;
    const auto& pending=runtime.session.pending();
    const bool menu=pending && (pending->from==tb::rpcn::campaign::Phase::playing || pending->from==tb::rpcn::campaign::Phase::debrief ||
        (runtime.session.attempt()>1 && pending->from==tb::rpcn::campaign::Phase::loading));
    if(!runtime.control && runtime.session.can_commit() && !menu)runtime.control=runtime.session.bind_boundary(m.tick);
    m.transition=runtime.control;
    m.pause=runtime.pending_pause.value_or(runtime.pause);
    // A lifecycle commit's effective tick is explicit, not the packet header frame.
    if(m.transition)m.tick=m.transition->tick;
    const auto bytes=wire::encode(m);
    for(unsigned n=0;n<bytes.size();++n)vm_write8(message+wire::metadata_offset+n,bytes[n]);
}
extern "C" int tb_campaign_native_load(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);const auto object=uint32_t(ctx->gpr[3]);
    if(!range(object,16) || vm_read32(object)!=wire::compact_vtable)return 0;
    const auto tag=vm_read8(object+14);
    if(tag==wire::battle_tag) {
        if(ctx->gpr[5]>=wire::battle_payload && range(ctx->gpr[4],wire::battle_payload))return 0;
        ctx->gpr[3]=0;return 1;
    }
    const auto size=wire::payload;
    if(tag!=wire::campaign_tag || ctx->gpr[5]<size || !range(ctx->gpr[4],size) || !range(object,wire::allocation)) {
        diagnostic(0,"layout",object);
        ctx->gpr[3]=0;return 1;
    }
    // Decode the entire known layout before deciding session eligibility.
    // The native batch parser queries this object's payload size afterward;
    // clearing the tag on a stale attempt would advance by 36 instead of 284.
    for(unsigned n=0;n<size;++n)vm_write8(object+wire::header_size+n,vm_read8(ctx->gpr[4]+n));
    diagnostic(0,nullptr,object);
    ctx->gpr[3]=size;return 1;
}
extern "C" int tb_campaign_native_admit(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);const auto object=uint32_t(ctx->gpr[4]);
    if(!range(object,wire::header_size))return 0;
    const auto type=vm_read8(object+12),tag=vm_read8(object+14);
    const bool remote=uint32_t(ctx->lr)==0x0016273c;
    bool reject=false;
    if(type==9 && vm_read32(object)==wire::compact_vtable) {
        reject=(tag!=wire::battle_tag && tag!=wire::campaign_tag) ||
               (tag==wire::campaign_tag && !active()) ||
               (active() && (tag!=wire::campaign_tag || (remote && (runtime.session.host() || vm_read8(object+13)!=runtime.host_peer))));
        if(tag==wire::campaign_tag && !reject) {
            const auto m=metadata(object);
            reject=!m || m->session!=runtime.session.descriptor().session || m->attempt!=runtime.session.attempt();
        }
    } else if(active() && remote && (type==3 || type==4)) {
        const auto own=runtime.session.human_slot(runtime.session.descriptor().guest);
        // The guest may submit its own human raw input, never AI input or an
        // execution command. The host authors the sole admitted compact stream.
        reject=type==4 || !runtime.session.host() || !own || tag!=*own || vm_read8(object+13)!=runtime.guest_peer;
    }
    if(type==9 && tag==wire::campaign_tag)diagnostic(1,reject?"eligibility":nullptr,object);
    if(!reject)return 0;
    discard(ctx,object);return 1;
}
extern "C" int tb_campaign_native_expand(void* context) {
    auto* ctx=static_cast<ppu_context*>(context);const auto message=uint32_t(ctx->gpr[4]);
    if(!range(message,16) || vm_read8(message+14)!=wire::campaign_tag)return 0;
    const auto m=metadata(message);
    if(!active() || !m){diagnostic(2,"metadata-or-inactive",message);return 1;}
    for(unsigned slot=0;slot<wire::slots;++slot)
        if(!(vm_read8(message+wire::data_offset+slot*8+7)&0x80) && !m->generations[slot]){diagnostic(2,"unbound-slot",message);return 1;}
    auto next_gate=runtime.gate;
    if(!next_gate.accept(vm_read32(message+44),*m,runtime.session.descriptor().host,runtime.session.descriptor().host)){diagnostic(2,"frame-gate",message);return 1;}
    auto next_session=runtime.session;
    if(m->transition) {
        if(!next_session.pending()) {
            // The host already collected this peer's readiness report. Verify
            // our own readiness again before admitting its ordered decision.
            if(!runtime.local_ready || !next_session.stage(*m->transition,runtime.session.descriptor().host,0)){diagnostic(2,"transition-readiness",message);return 1;}
            next_session.ready(runtime.session.descriptor().host,m->session,m->transition->transition);
        }
        if(!next_session.apply(*m->transition,runtime.session.descriptor().host,m->tick)){diagnostic(2,"transition-apply",message);return 1;}
    }
    auto guest=*ctx;
    if(guest.gpr[1]<256 || !range(guest.gpr[1]-256,256)){diagnostic(2,"stack",message);return 1;}
    guest.gpr[1]-=256;const auto input=uint32_t(guest.gpr[1]+0x70);
    retire_inputs(guest);
    std::array<uint32_t,wire::slots> commands{};
    unsigned count=0;
    const bool changing_attempt=m->transition &&
        (m->transition->to==tb::rpcn::campaign::Phase::loading || m->transition->to==tb::rpcn::campaign::Phase::exited);
    for(unsigned slot=0;!changing_attempt && slot<wire::slots;++slot) {
        guest.gpr[3]=input;guest.gpr[4]=message;guest.gpr[5]=slot;call(guest,0x00172f60);
        if(vm_read8(input+28)&0x80)continue;
        guest.gpr[3]=0x4c;call(guest,0x00012e44);const auto command=uint32_t(guest.gpr[3]);
        if(!range(command,0x4c)) {
            for(unsigned n=0;n<count;++n)discard(ctx,commands[n]);
            diagnostic(2,"allocation",message);
            return 1;
        }
        guest.gpr[3]=command;guest.gpr[4]=slot;guest.gpr[5]=input;call(guest,0x00173914);
        commands[count++]=command;
    }
    runtime.gate=next_gate;runtime.session=next_session;
    const bool pause_changed=m->pause!=runtime.pause;
    runtime.pause=m->pause;
    if(runtime.pending_pause==runtime.pause)runtime.pending_pause.reset();
    if(m->transition) {
        runtime.control.reset();
        runtime.local_ready=false;runtime.confirmed=false;runtime.retry=false;runtime.peer_ready.reset();
        if(m->transition->to==tb::rpcn::campaign::Phase::loading) {
            retire_batches(guest);
            runtime.retire_inputs=0xffff;
            runtime.controllers.fill(0);runtime.generations.fill(runtime.session.attempt());
            runtime.pause={};runtime.pending_pause.reset();retire_inputs(guest);
            TB_CAMPAIGN_TRACE_BIND(m->session,runtime.session.attempt());reset_gate();
        }
    }
    for(unsigned n=0;n<count;++n) {call(guest,0x00164274);guest.gpr[4]=commands[n];call(guest,0x00162028);}
    if(pause_changed)tb_campaign_pause_apply(ctx,runtime.pause.paused);
    if(m->transition)tb_campaign_flow_apply(ctx,&*m->transition);
    TB_CAMPAIGN_TRACE(ctx,4,message);
    diagnostic(2,nullptr,message);
    return 1;
}
