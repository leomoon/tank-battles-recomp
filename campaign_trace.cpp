#include "campaign_trace.h"
#if TB_DEVELOPER_DIAGNOSTICS
#include "campaign_trace_ring.h"
#include "ppu_recomp.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace {
using tb::campaign_trace::Event;
struct CurrentObject {uint32_t address=0,id=0,table=0;};
thread_local CurrentObject current_object;
// Local observation identity is deliberately not negotiated identity.
struct Observer {
    tb::campaign_trace::Ring<32768> ring;
    std::mutex mutex;
    std::thread worker;
    std::atomic<bool> stop{false};
    std::atomic<bool> requested{false};
    std::string path;
    uint64_t tick=0,session=0;
    uint32_t attempt=0,network_frame=0xffffffffu,frame=0xffffffffu;
    uint64_t dropped=0;
    uint32_t delta=0;
    std::array<uint32_t,16> actors{},generations{};
    std::array<uint32_t,2> draws{};
    tb::campaign_trace::Lifetimes<4096> objects;
    struct ObjectState {uint32_t id=0;std::array<uint32_t,5> values{};};
    std::array<ObjectState,4096> object_states{};
    struct AnimationState {uint32_t id=0;std::array<uint32_t,12> values{};};
    std::array<AnimationState,4096> animation_states{};
    struct PlaybackOwner {uint32_t address=0,id=0;};
    std::array<PlaybackOwner,4096> playback_owners{};
    std::array<std::array<uint32_t,9>,16> result_states{};
    std::array<bool,16> result_seen{};
    bool active=false;
    bool frozen=false;
    Observer() {
        const char* p=tb_runtime_getenv("TB_CAMPAIGN_TRACE");
        if(!p || !*p)return;
        path=p;active=true;
        worker=std::thread([this] {
            while(!stop.load()) {
                std::error_code ec;
                const auto trigger_path=std::filesystem::path(std::u8string(path.begin(),path.end())+u8".trigger");
                std::ifstream trigger_file(trigger_path);std::string reason;trigger_file>>reason;trigger_file.close();
                const bool trigger=std::filesystem::remove(std::filesystem::path(std::u8string(path.begin(),path.end())+u8".trigger"),ec);
                if(trigger && reason=="mismatch") {std::lock_guard guard(mutex);frozen=true;}
                if(trigger || requested.exchange(false))flush();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            flush();
        });
    }
    void shutdown(){stop.store(true);if(worker.joinable())worker.join();}
    void flush() {
        std::vector<Event> events;uint64_t overwritten,identity,lost;
        {std::lock_guard guard(mutex);events=ring.snapshot();overwritten=ring.overwritten();identity=session;lost=dropped;}
        // Only one bounded retained window is written. No process-wide trace quota.
        const auto destination=std::filesystem::path(std::u8string(path.begin(),path.end()));
        const auto temporary=std::filesystem::path(std::u8string(path.begin(),path.end())+u8".tmp");
        std::ofstream file(temporary,std::ios::trunc);
        if(!file)return;
        file<<"{\"schema\":1,\"session\":"<<identity<<",\"complete\":false,\"tick_basis\":\"actor_update_pass\",\"shared_rng_domains\":[1],\"simulation_phases\":[1],\"batch_layout\":2,\"execution_layout\":2,\"capacity\":32768,\"dropped\":"<<lost<<",\"overwritten\":"<<overwritten<<"}\n";
        for(const auto& e:events) {
            file<<"{\"serial\":"<<e.serial<<",\"session\":"<<e.session<<",\"attempt\":"<<e.attempt
                <<",\"chapter\":"<<e.chapter<<",\"mission\":"<<e.mission
                <<",\"tick\":"<<e.tick<<",\"kind\":"<<e.kind<<",\"slot\":"<<e.slot
                <<",\"generation\":"<<e.generation<<",\"frame\":"<<e.frame
                <<",\"network_frame\":"<<e.network_frame<<",\"caller\":"<<e.caller<<",\"words\":[";
            for(unsigned i=0;i<e.words.size();++i){if(i)file<<',';file<<e.words[i];}
            file<<"]}\n";
        }
        file.close();
        if(!file)return;
        // Keep one preceding window, with a bounded disk footprint. Readers
        // see a complete file after rename rather than a half-written JSONL.
        std::error_code ec;
        const auto previous=std::filesystem::path(std::u8string(path.begin(),path.end())+u8".previous");
        std::filesystem::remove(previous,ec);ec.clear();
        if(std::filesystem::exists(destination,ec))std::filesystem::rename(destination,previous,ec);
        if(ec)return;
        std::filesystem::rename(temporary,destination,ec);
    }
};
Observer& observer(){static auto* value=[] {auto* p=new Observer;std::atexit([] {observer().shutdown();});return p;}();return *value;}
bool valid(uint64_t p,uint64_t n){return vm_base && p>=0x10000 && p<0xe0000000ull && n<=0xe0000000ull-p && (!ppu_vm_size || (p<=ppu_vm_size && n<=ppu_vm_size-p));}
uint32_t word(uint32_t p){return valid(p,4)?vm_read32(p):0;}
void copy(Event& e,unsigned index,uint32_t p,unsigned count){if(!valid(p,count*4)||index+count>e.words.size())return;for(unsigned i=0;i<count;++i)e.words[index+i]=vm_read32(p+i*4);}
}
extern "C" void tb_campaign_trace_bind(uint64_t session,uint32_t attempt) {
    auto& o=observer();if(!o.active)return;
    std::lock_guard guard(o.mutex);
    if(o.session==session && o.attempt==attempt)return;
    o.requested.store(true);o.session=session;o.attempt=attempt;o.tick=0;
    o.frozen=false;
    o.frame=o.network_frame=0xffffffffu;o.actors={};o.generations={};o.draws={};o.objects={};o.object_states={};o.animation_states={};o.playback_owners={};o.result_seen={};
}
extern "C" void tb_campaign_trace_flush(unsigned reason) {
    auto& o=observer();if(!o.active)return;
    {std::lock_guard guard(o.mutex);Event event;event.session=o.session;event.attempt=o.attempt;
     event.tick=o.tick;event.kind=21;event.words[0]=reason;o.ring.push(event);}
    if(reason==1){std::lock_guard guard(o.mutex);o.frozen=true;}
    o.requested.store(true);
}
extern "C" void tb_campaign_trace(void* context,unsigned kind,unsigned object) {
    auto& o=observer();if(!o.active)return;
    auto* ctx=static_cast<ppu_context*>(context);
    const auto app=word(0xaf1b38);
    if(!valid(app,0x34) || word(app+0x28)!=1)return;
    std::lock_guard guard(o.mutex);
    if(o.frozen && kind!=12)return;
    if(kind==12)o.frozen=false;
    if(kind==12){o.requested.store(true);if(!o.session)++o.attempt;o.tick=0;o.actors={};o.generations={};o.draws={};o.objects={};o.object_states={};o.animation_states={};o.playback_owners={};o.result_seen={};o.frame=o.network_frame=0xffffffffu;}
    if(kind==1 || kind==2 || kind==12)current_object={};
    if(kind==26) {
        // The base update can be reached through a native trampoline after
        // the per-actor observation scope has ended. Bind context without
        // allocating an identity or adding unchanged scenery to the ring.
        current_object=valid(object,4)?CurrentObject{object,o.objects.lookup(object).id,word(object)}:CurrentObject{};
        const float delta=float(ctx->fpr[1]);uint32_t bits;std::memcpy(&bits,&delta,4);
        if(current_object.table==0xa77340 || bits!=o.delta) {
            Event base;base.kind=27;base.session=o.session;base.attempt=o.attempt;base.tick=o.tick;
            base.chapter=word(app+0x2c);base.mission=word(app+0x30);base.slot=current_object.id;
            base.frame=o.frame;base.network_frame=o.network_frame;base.caller=uint32_t(ctx->lr);
            base.words[0]=bits;base.words[1]=word(word(word(app+0x20)+4)+0x6d8);
            base.words[2]=o.delta;std::memcpy(&base.words[14],&ctx->fpr[1],8);
            base.words[16]=current_object.table;
            o.ring.push(base);
        }
        return;
    }
    if(kind==1)++o.tick;
    Event e;e.kind=kind;e.tick=o.tick;e.session=o.session;e.attempt=o.attempt;e.chapter=word(app+0x2c);e.mission=word(app+0x30);e.caller=uint32_t(ctx->lr);e.frame=o.frame;e.network_frame=o.network_frame;
    float dt=float(ctx->fpr[1]);std::memcpy(&e.words[0],&dt,4);
    if(kind==1)o.delta=e.words[0];
    // Copy/codec/RNG calls do not carry a delta in fpr1. Preserve only
    // documented floating arguments; use the enclosing pass delta elsewhere.
    if(kind!=1 && kind!=7 && kind!=9)e.words[0]=o.delta;
    const auto scene=word(app+0x20),state=word(scene+4);
    e.words[1]=word(state+0x6d8);
    const auto begin=word(scene+0x152c+0x7a4),end=word(scene+0x152c+0x7a8);
    const auto logic=end>=begin+4 && end-begin<=128?word(end-4):0;
    copy(e,2,logic+4,8); // Native clock, tries/flags. No pointer enters compared words.
    const auto rngs=word(0xae26e0-0x329c);
    for(unsigned i=0;i<2;++i)copy(e,10+i*2,word(rngs+i*4)+4,2);
    for(unsigned i=0;i<2;++i)copy(e,32+i*2,word(rngs+i*4)+0x28,2);
    if(kind==3 || kind==4) {
        o.network_frame=e.network_frame=word(object+0x2c);
        // Observe the admitted extended batch too: its adapter returns before
        // the original four-slot expansion observer can run.
        const bool extended=valid(object,176) && vm_read8(object+14)==0x21;
        copy(e,14,object+0x30,extended?32:8);
        if(kind==4) {
            e.frame=o.frame=word(object+0x2c);
            // Admission precedes the next actor pass; do not attach this
            // batch to the preceding already completed pass.
            e.tick=o.tick+1;
        }
    } else if(kind==5 || kind==6 || kind==24) {
        e.slot=word(object+0x30);copy(e,14,object+4,8);
        e.words[22]=valid(object+0x70,1)?vm_read8(object+0x70):0;
        if(kind==5) {
            copy(e,24,object+0x40,8);
            copy(e,14,word(object+0x74)+4,8);
        }
        if(kind==6) {
            // 007A1D28 is memcmp, not a copy. At this boundary r29 points to
            // the incoming execution payload and controller +4 is still the
            // previous input. Keep both, with the incoming data first.
            copy(e,24,object+4,8);copy(e,14,uint32_t(ctx->gpr[29]),8);
            // Native admission writes its manager frame into command +0x20;
            // r30 still owns that command at the comparison return.
            e.frame=o.frame=word(uint32_t(ctx->gpr[30])+0x20);
            e.words[23]=valid(uint32_t(ctx->gpr[30])+0x48,1)?vm_read8(uint32_t(ctx->gpr[30])+0x48):0;
        }
    } else if(kind==7 || kind==8 || kind==9) {
        if(!valid(object,0x924))return;
        e.slot=word(object+0x920);
        if(e.slot>=16)return;
        if(o.actors[e.slot]!=object){o.actors[e.slot]=object;++o.generations[e.slot];}
        // Native Tank damage at 0007C43C subtracts the incoming amount from
        // +0x1ac and takes the destruction path at zero: this is health.
        e.generation=o.generations[e.slot];copy(e,14,object+0x130,3);e.words[17]=word(object+0x1ac);
        if(kind==9) {
            // Damage amount and the native scalar argument 7. Its semantic
            // meaning is not treated as a projectile identity without audit.
            std::memcpy(&e.words[18],&dt,4);
            e.words[19]=uint32_t(ctx->gpr[7]);
        }
        if(kind==8)o.actors[e.slot]=0;
    } else if(kind==10) {
        e.slot=object; // RNG domain argument at context lookup entry, not a random result.
    } else if(kind==22) {
        // Float-range RNG wrapper: its verified domain argument is r6.
        // Retain the original caller before indirect draws replace LR.
        e.slot=uint32_t(ctx->gpr[6]);
        std::memcpy(&e.words[14],&ctx->fpr[1],sizeof(double));
        std::memcpy(&e.words[16],&ctx->fpr[2],sizeof(double));
    } else if(kind==23) {
        // Integer RNG wrapper uses r4 for its domain. Record its caller before
        // the four concrete draws overwrite LR, as with the float wrapper.
        e.slot=uint32_t(ctx->gpr[4]);
        e.words[18]=current_object.id;e.words[19]=current_object.table;
        // PPC callers save LR at their incoming SP + 16. Follow the bounded
        // guest backchain to identify the consumer above a shared helper.
        auto stack=uint32_t(ctx->gpr[1]);
        for(unsigned i=0;i<3 && valid(stack,8);++i) {
            const auto previous=word(stack+4);
            if(previous<=stack || !valid(previous,24))break;
            e.words[14+i]=word(previous+20);stack=previous;
        }
    } else if(kind==28) {
        // GameObject::SetAnimation receives the actual object, unlike a draw
        // observed later in a helper. Keep the request and prior common-base
        // state as diagnostics only, including when no generic ID is known.
        if(!valid(object,0x340))return;
        const auto table=word(object);
        current_object={object,o.objects.lookup(object).id,table};
        e.slot=current_object.id;e.words[14]=table;
        for(unsigned i=0;i<4;++i)e.words[15+i]=uint32_t(ctx->gpr[4+i]);
        e.words[19]=word(object+0x338);e.words[20]=word(object+0x33c);
        const auto animation_kind=word(object+0x338);
        const auto animation=animation_kind<=4?word(object+0x320+animation_kind*4):0;
        const auto playback=word(animation+0x0c);
        e.words[21]=word(animation+0x14);e.words[22]=word(animation+0x18);
        e.words[23]=word(playback);e.words[24]=word(word(e.words[23]+0x1c));
        e.words[25]=word(playback+4);e.words[26]=word(playback+0x14);
        std::memcpy(&e.words[27],&ctx->fpr[1],sizeof(double));
    } else if(kind==29) {
        // Native playback receives an integer clock, independently of the
        // registry's floating fade delta. Associate only previously observed
        // Block playback handles; local allocation addresses never leave here.
        if(!valid(object,0x40) || word(object)!=0xa80904)return;
        const auto owner=o.playback_owners[(object>>4)%o.playback_owners.size()];
        if(owner.address!=object || !owner.id)return;
        e.slot=owner.id;e.words[14]=word(object);
        e.words[15]=uint32_t(ctx->gpr[4]);e.words[26]=uint32_t(ctx->gpr[4]>>32);
        e.words[16]=word(object+0x24);e.words[17]=word(object+0x28);
        e.words[18]=word(object+4);e.words[19]=word(object+0x14);
        e.words[20]=word(object+0x2c);
        e.words[21]=vm_read8(object+0x38);e.words[22]=vm_read8(object+0x39);
        auto stack=uint32_t(ctx->gpr[1]);
        for(unsigned i=0;i<11 && valid(stack,8);++i) {
            const auto previous=word(stack+4);
            if(previous<=stack || !valid(previous,24))break;
            e.words[i<3?23+i:39+i-3]=word(previous+20);stack=previous;
        }
    } else if(kind==13) {
        // The concrete native draw updates the 64-bit LCG at +0x28. Domain
        // identity is established from the two native registry entries.
        e.slot=0xffffffffu;
        for(unsigned i=0;i<2;++i)if(word(rngs+i*4)==object)e.slot=i;
        if(e.slot<2)++o.draws[e.slot];
        copy(e,14,object+4,2);copy(e,16,object+0x28,2);
    } else if(kind>=14 && kind<=18) {
        if(kind==14 || kind==15)current_object={};
        if(!valid(object,0x1b0))return;
        const auto handle=o.objects.observe(object);
        if(!handle.id){++o.dropped;return;}
        e.slot=handle.id;e.generation=handle.generation;
        // Static guest vtable address is a class marker from the same content,
        // not an allocation address. Only verified base scalar fields follow.
        e.words[14]=word(object);copy(e,15,object+0x130,3);e.words[18]=word(object+0x1ac);
        if(kind==14) {
            current_object={object,handle.id,e.words[14]};
            if(e.words[14]==0xa763d0 && valid(object,0x4b8)) {
                // Native Block update inputs, not a claim that render state
                // is shared gameplay state. Never serialize local pointers.
                auto animation=e;animation.kind=25;
                animation.words[14]=word(object+0x338);
                animation.words[15]=word(object+0x39c);
                animation.words[16]=vm_read8(object+0x3a0);
                animation.words[17]=word(object+0x4b0);
                animation.words[18]=word(object+0x4b4);
                animation.words[19]=word(object+0x264);
                const auto animation_kind=word(object+0x338);
                const auto active=animation_kind<=4?word(object+0x320+animation_kind*4):0;
                animation.words[20]=word(active+0x14);
                animation.words[21]=word(active+0x18);
                const auto playback=word(active+0x0c),table=word(playback);
                animation.words[22]=table;
                animation.words[23]=word(word(table+0x1c));
                if(valid(playback,0x40))
                    o.playback_owners[(playback>>4)%o.playback_owners.size()]={playback,handle.id};
                animation.words[24]=word(playback+4);
                animation.words[25]=word(playback+0x14);
                auto& previous=o.animation_states[handle.id%o.animation_states.size()];
                std::array<uint32_t,12> values{};std::copy_n(animation.words.begin()+14,12,values.begin());
                if(previous.id!=handle.id || previous.values!=values)o.ring.push(animation);
                previous={handle.id,values};
            }
        }
        if(handle.born) {auto birth=e;birth.kind=17;o.ring.push(birth);}
        auto& cached=o.object_states[handle.id%o.object_states.size()];
        std::array<uint32_t,5> values{};std::copy_n(e.words.begin()+14,5,values.begin());
        const bool changed=cached.id!=handle.id || cached.values!=values;
        cached={handle.id,values};
        if((kind==14 || kind==15) && !changed && !handle.born)return;
        if(kind==16) {
            const auto target=o.objects.observe(uint32_t(ctx->gpr[3]));
            e.words[19]=target.id;e.words[20]=target.generation;
            std::memcpy(&e.words[21],&dt,4);
        }
        if(kind==18)o.objects.retire(object);
    }
    // The batch occupies words 14..45, including slots 9..11. Keep its RNG
    // counters outside that range instead of overwriting serialized input.
    e.words[kind==3 || kind==4?46:36]=o.draws[0];
    e.words[kind==3 || kind==4?47:37]=o.draws[1];
    if(kind==2 && valid(logic,0x2bc)) {
        // Sixteen native 40-byte player/controller result rows. Byte flags
        // are normalized so padding never becomes compared gameplay state.
        for(unsigned slot=0;slot<16;++slot) {
            auto row=e;row.kind=19;row.slot=slot;
            const auto base=logic+0x3c+40*slot;
            row.words[14]=vm_read8(base);copy(row,15,base+4,3);
            row.words[18]=vm_read8(base+0x14);copy(row,19,base+0x18,2);
            row.words[21]=vm_read8(base+0x20);row.words[22]=word(base+0x24);
            std::array<uint32_t,9> values{};std::copy_n(row.words.begin()+14,9,values.begin());
            if(!o.result_seen[slot] || o.result_states[slot]!=values) {
                o.result_seen[slot]=true;o.result_states[slot]=values;o.ring.push(row);
            }
        }
    }
    o.ring.push(e);
    if(kind==11)o.requested.store(true);
}
#endif
