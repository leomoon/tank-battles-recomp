#include "ppu_recomp.h"
#include "campaign_native_input.h"
#include "native_constants.h"
#include <array>
#include <cassert>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
namespace wire=tb::rpcn::campaign::input;
static std::vector<uint8_t> memory(16*1024*1024);
static std::vector<uint32_t> admitted;
static uint32_t heap=0x200000;
static std::vector<unsigned> generator_types;
static unsigned disposed_generators=0;
static int allocations_until_failure=-1;
static unsigned discarded_commands=0;
static unsigned assigned_slots=0;
static std::vector<std::pair<unsigned,unsigned>> retired_inputs;
static std::vector<unsigned> allocation_sizes;
static unsigned pause_presentations=0;
static bool presented_pause=false;
static uint32_t animation_pause_fixture=0;
extern "C" void tb_campaign_pause_apply(void*,bool value) {++pause_presentations;presented_pause=value;}
extern "C" void tb_campaign_flow_apply(void*,const tb::rpcn::campaign::Commit*) {}
extern "C" {
uint8_t* vm_base=memory.data();uint32_t ppu_vm_size=memory.size(),ppu_hle_inject_base=0;
int vm_inline_ok=0,vm_inline_st_ok=0;
PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*)=nullptr;
uint8_t vm_read8(uint64_t a){return memory.at(a);}
uint16_t vm_read16(uint64_t a){return uint16_t(vm_read8(a))<<8|vm_read8(a+1);}
uint32_t vm_read32(uint64_t a){return uint32_t(vm_read16(a))<<16|vm_read16(a+2);}
uint64_t vm_read64(uint64_t a){return uint64_t(vm_read32(a))<<32|vm_read32(a+4);}
void vm_write8(uint64_t a,uint8_t v){memory.at(a)=v;}
void vm_write16(uint64_t a,uint16_t v){vm_write8(a,v>>8);vm_write8(a+1,v);}
void vm_write32(uint64_t a,uint32_t v){vm_write16(a,v>>16);vm_write16(a+2,v);}
void vm_write64(uint64_t a,uint64_t v){vm_write32(a,v>>32);vm_write32(a+4,v);}
void ps3_indirect_call_to(ppu_context* c,uint32_t target) {
    switch(target) {
    case 0x0001f2e4:c->gpr[3]=vm_read32(0xaf1b38);break;
    case 0x00033ab0:c->gpr[3]=animation_pause_fixture;break;
    case 0x003e30a4:func_003E30A4(c);break;
    case 0x002f44a8:c->gpr[3]=0xc4000;func_002F44A8(c);break;
    case 0x001794d4:c->gpr[3]=0xc0000;break;
    case 0x00177f5c:func_00177F5C(c);break;
    case 0x00172f60:func_00172F60(c);break;
    case 0x00173914:func_00173914(c);break;
    case 0x00012e44:
        allocation_sizes.push_back(c->gpr[3]);
        if(allocations_until_failure==0){c->gpr[3]=0;break;}
        if(allocations_until_failure>0)--allocations_until_failure;
        { const auto size=unsigned(c->gpr[3]);c->gpr[3]=heap;heap+=(size+31)&~15u; }break;
    case 0x00164274:c->gpr[3]=0x10000;break;
    case 0x00162028:admitted.push_back(c->gpr[4]);break;
    case 0x0015b924:retired_inputs.emplace_back(c->gpr[4],c->gpr[5]);break;
    case 0x000489a0:
        ++assigned_slots;vm_write32(c->gpr[3]+0x30,c->gpr[4]);vm_write8(c->gpr[3]+0x70,c->gpr[4]);break;
    case 0x00845368:func_00845368(c);break;
    case 0x0084535c:func_0084535C(c);break;
    case 0x00159934:func_00159934(c);break;
    case 0x0004ac8c: {
        generator_types.push_back(c->gpr[5]);
        const auto object=heap;heap+=0x200;
        vm_write32(object,0x70000);c->gpr[3]=object;break;
    }
    case 0x00feed01:vm_write32(c->gpr[3]+0x30,c->gpr[4]);break;
    case 0x00feed02:vm_write32(c->gpr[3]+0x2c,c->gpr[4]);break;
    case 0x00feed03:++disposed_generators;break;
    case 0x00feed04:++discarded_commands;break;
    default:std::fprintf(stderr,"Unexpected native fixture call %08x lr=%08x object=%08x\n",target,unsigned(c->lr),unsigned(c->gpr[3]));std::abort();
    }
}
void ps3_indirect_call(ppu_context* c){ps3_indirect_call_to(c,c->ctr);}
}
void func_00154508(ppu_context* c){c->gpr[3]=0x10000;}
void func_001AF47C(ppu_context* c){c->gpr[3]=0;}
void func_007A1C54(ppu_context* c){for(unsigned i=0;i<c->gpr[5];++i)vm_write8(c->gpr[3]+i,c->gpr[4]);}
void func_00795984(ppu_context* c){std::memmove(memory.data()+c->gpr[3],memory.data()+c->gpr[4],c->gpr[5]);}
void func_00012E44(ppu_context* c){ps3_indirect_call_to(c,0x00012e44);}
// The native queue retirement routine holds its own manager mutex.
void func_00013004(ppu_context*){}
void func_00012FE0(ppu_context*){}
void func_0093D7E4(ppu_context* c){c->gpr[3]=0;}
void func_0001F2E4(ppu_context* c){c->gpr[3]=vm_read32(0xaf1b38);}
void func_00033AB0(ppu_context* c){c->gpr[3]=animation_pause_fixture?animation_pause_fixture:vm_read32(vm_read32(c->gpr[3]+0x20)+4);}
void func_00795F48(ppu_context* c){std::memmove(memory.data()+c->gpr[3],memory.data()+c->gpr[4],c->gpr[5]);}
void func_0017A798(ppu_context*){} // Rendering opacity does not affect the countdown.
// Accessors expose an isolated mission fixture to the original outcome update.
// No replacement outcome predicate or live game memory writes are involved.
void func_0001EFE0(ppu_context* c){c->gpr[3]=0xd0000;}
void func_0001918C(ppu_context* c){c->gpr[3]=0;}
void func_0001F3A0(ppu_context* c){c->gpr[3]=0xd4000;}
static void native_outcomes() {
    constexpr uint32_t app=0xd0000,data=0xd8000,scene=0xe0000,logic=0xe1000;
    // Run the original mission update against every survivor combination,
    // including simultaneous removal of the last enemy and both humans.
    // Stage 1 is still counting down; stage 2 expires during this update.
    for(unsigned stage=0;stage<3;++stage)
    for(unsigned alive=0;alive<4;++alive)for(bool enemies_dead:{false,true}) {
        std::memset(memory.data()+app,0,0x12000);
        vm_write32(app+0x20,data);vm_write32(app+0x28,1); // Native Campaign mode.
        vm_write32(0xaf1b38,scene);vm_write32(scene+0x7a4,0xe0800);vm_write32(scene+0x7a8,0xe0804);
        vm_write32(0xe0800,logic);vm_write32(logic,scene);
        vm_write32(scene+0xc,std::bit_cast<uint32_t>(120.f));
        vm_write32(logic+4,std::bit_cast<uint32_t>(stage==2?.001f:120.f));
        vm_write32(logic+0x14,std::bit_cast<uint32_t>(stage==1?1.f:0.f));
        for(unsigned slot=0;slot<16;++slot) {
            vm_write32(scene+0x20+32*slot,slot<2?0:slot==4?1:unsigned(-1));
            vm_write8(logic+0x3c+40*slot,slot<2?bool(alive&(1u<<slot)):slot==4&&!enemies_dead);
            vm_write8(logic+0x50+40*slot,0); // Native per-slot winner flags.
        }
        ppu_context c{};c.gpr[1]=0x100000;c.gpr[2]=0xae26e0;c.gpr[3]=logic;c.fpr[1]=1./60.;
        func_00036340(&c);assert(!g_trampoline_fn);
        assert(vm_read8(logic+0x21)==(stage!=1&&(!alive||enemies_dead||stage==2)));
        assert(!vm_read8(logic+0x22));
        for(unsigned slot=0;slot<2;++slot)
            assert(vm_read8(logic+0x50+40*slot)==bool(stage!=1&&alive&&enemies_dead));
    }
}
int main() {
    for(const auto& value:constants)vm_write32(value[0],value[1]);
    native_outcomes();
    vm_write32(wire::compact_vtable,0x60000);vm_write32(0x60000,0x0084535c);vm_write32(0x60004,0xae26e0);
    vm_write32(wire::compact_vtable+12,0x60010);vm_write32(0x60010,0x00845368);vm_write32(0x60014,0xae26e0);
    vm_write32(wire::compact_vtable+20,0x60020);vm_write32(0x60020,0x00159934);vm_write32(0x60024,0xae26e0);
    vm_write32(0xa78ac8+8,0x60030);vm_write32(0x60030,0x00feed04);vm_write32(0x60034,0xae26e0);
    ppu_context ctx{};ctx.gpr[1]=0x100000;ctx.gpr[2]=0xae26e0;
    // Execute the lifted retirement code against queued old compact batches
    // alongside new-scene raw/exec seeds and unrelated lifecycle messages.
    constexpr uint32_t manager=0x90000,head=0x91000;
    vm_write32(manager+0xcc,head);vm_write32(head,head+16);
    for(unsigned i=0;i<4;++i) {
        const auto node=head+16*(i+1),message=0x92000+0x100*i;
        vm_write32(node,i==3?head:node+16);vm_write32(node+8,message);
        vm_write8(message+12,std::array<unsigned,4>{9,3,4,8}[i]);
        vm_write8(message+13,i);
    }
    ctx.gpr[3]=manager;ctx.gpr[4]=9;ctx.gpr[5]=UINT32_MAX;func_0015B924(&ctx);
    assert(vm_read8(0x92000+0x24)==1);
    for(unsigned i=1;i<4;++i)assert(vm_read8(0x92000+0x100*i+0x24)==0);
    constexpr uint32_t packet=0x30000,input=0x20000,decoded=0x21000;
    vm_write32(packet-4,0xcafe1234);vm_write32(packet+wire::allocation,0x1234cafe);
    ctx.gpr[3]=packet;ctx.gpr[4]=10;func_00173138(&ctx);
    assert(vm_read8(packet+14)==wire::battle_tag && tb_campaign_native_payload(packet)==36);
    tb::rpcn::campaign::Descriptor d{123,456,1,2,0,0,{}};d.content[0]=7;
    assert(!tb::campaign_native::open(d,1,d.content,0,0));
    assert(tb::campaign_native::open(d,1,d.content,0,1));
    std::array<uint32_t,16> generations;generations.fill(1);tb::campaign_native::generations(generations);
    ctx.gpr[3]=packet;ctx.gpr[4]=10;func_00173138(&ctx);
    assert(vm_read8(packet+14)==wire::campaign_tag);
    for(unsigned slot=0;slot<16;++slot) {
        assert(vm_read8(packet+wire::data_offset+slot*8+7)==0xff);
        for(unsigned n=0;n<7;++n)vm_write32(input+n*4,std::bit_cast<uint32_t>(n<4?(slot&1?1.f:-1.f):float(n-4)));
        vm_write8(input+28,slot);
        ctx.gpr[3]=packet;ctx.gpr[4]=slot;
        for(unsigned n=0;n<4;++n)ctx.gpr[5+n]=vm_read64(input+8*n);
        func_00172DC0(&ctx);
        ctx.gpr[3]=decoded;ctx.gpr[4]=packet;ctx.gpr[5]=slot;func_00172F60(&ctx);
        assert(vm_read8(decoded+28)==slot);
        // Native axes are quantized to bytes and decoded in 1/128 increments.
        for(unsigned n=0;n<4;++n)assert(std::fabs(std::bit_cast<float>(vm_read32(decoded+n*4))-(slot&1?1.f:-1.f))<=1.f/128);
        for(unsigned n=4;n<7;++n)assert(std::fabs(std::bit_cast<float>(vm_read32(decoded+n*4))-(n==4?0.f:1.f))<0.004f);
    }
    tb_campaign_native_finalize(packet);
    ctx.gpr[3]=packet;func_0015AABC(&ctx);const auto clone=uint32_t(ctx.gpr[3]);
    assert(vm_read8(clone+14)==wire::campaign_tag);
    assert(allocation_sizes.back()==wire::allocation);
    assert(vm_read32(packet-4)==0xcafe1234 && vm_read32(packet+wire::allocation)==0x1234cafe);
    assert(!std::memcmp(memory.data()+packet+44,memory.data()+clone+44,wire::payload));
    ctx.gpr[4]=clone;assert(tb_campaign_native_expand(&ctx));assert(admitted.size()==16);
    assert(retired_inputs.size()==32);
    for(unsigned slot=0;slot<16;++slot) {
        assert(retired_inputs[slot*2]==std::make_pair(3u,slot));
        assert(retired_inputs[slot*2+1]==std::make_pair(4u,slot));
    }
    for(unsigned slot=0;slot<16;++slot) {
        const auto command=admitted[slot];
        assert(vm_read8(command+12)==4 && vm_read8(command+14)==slot && vm_read8(command+0x48)==slot);
    }
    assert(tb_campaign_native_expand(&ctx) && admitted.size()==16);
    assert(!tb::campaign_native::players_ready());
    // Native binding installs generators for the owning human and host AI.
    for(unsigned i=0;i<3;++i) {
        const unsigned offset=i==0?0x14:i==1?0x10:4;
        vm_write32(0x70000+offset,0x71000+i*8);
        vm_write32(0x71000+i*8,0x00feed01+i);vm_write32(0x71004+i*8,0xae26e0);
    }
    const auto bind=[&](unsigned slot) {
        const uint32_t wrapper=0x80000+slot*0x100;
        vm_write32(wrapper,0xa76ac8);vm_write32(wrapper+0x30,slot);vm_write8(wrapper+0x70,slot);
        ctx.gpr[29]=wrapper;tb_campaign_native_bind_controller(&ctx);
        return vm_read32(wrapper+0x74);
    };
    auto local=bind(0);assert(local && vm_read32(local+0x30)==0 && vm_read32(local+0x2c)==0);
    assert(!bind(1) && !bind(2) && !bind(3));
    for(unsigned slot=4;slot<16;++slot) {
        const auto ai=bind(slot);assert(ai && vm_read32(ai+0x30)==slot && vm_read8(ai+0x20)==slot);
    }
    assert(generator_types.size()==13 && generator_types[0]==0);
    for(unsigned i=1;i<13;++i)assert(generator_types[i]==1);
    assert(bind(0)==local && generator_types.size()==13);
    assert(tb::campaign_native::players_ready());
    vm_write32(0x80000+0x30,1);assert(!tb::campaign_native::players_ready());
    vm_write32(0x80000+0x30,0);vm_write32(0x80000,0);assert(!tb::campaign_native::players_ready());
    vm_write32(0x80000,0xa76ac8);
    tb_campaign_native_retire_controller(0x80000);
    assert(!tb::campaign_native::players_ready());
    assert(bind(0)!=local && disposed_generators==1);
    assert(tb::campaign_native::players_ready());
    constexpr uint32_t raw=0x90000;
    vm_write32(raw,0xa78ac8);vm_write8(raw+12,3);vm_write8(raw+13,1);vm_write8(raw+14,1);
    ctx.lr=0x0016273c;ctx.gpr[4]=raw;
    assert(!tb_campaign_native_admit(&ctx));
    vm_write8(raw+13,2);assert(tb_campaign_native_admit(&ctx));
    vm_write8(raw+13,1);vm_write8(raw+14,4);assert(tb_campaign_native_admit(&ctx));
    vm_write8(raw+14,1);vm_write8(raw+12,4);assert(tb_campaign_native_admit(&ctx));
    // A repeated roster notification cannot reset replay protection.
    tb::campaign_native::generations(generations);
    ctx.gpr[4]=clone;
    assert(tb_campaign_native_expand(&ctx) && admitted.size()==16);
    vm_write32(clone+44,11);
    allocations_until_failure=3;
    const auto before_rollback=discarded_commands;
    assert(tb_campaign_native_expand(&ctx) && admitted.size()==16 && discarded_commands==before_rollback+3);
    allocations_until_failure=-1;
    assert(tb_campaign_native_expand(&ctx) && admitted.size()==32);
    // Absent input does not turn into a synthesized neutral execution command.
    vm_write32(clone+44,12);
    for(unsigned slot=0;slot<16;++slot)vm_write8(clone+wire::data_offset+slot*8+7,0xff);
    assert(tb_campaign_native_expand(&ctx) && admitted.size()==32);
    // Requests do not mutate the world or menus. A single host-authored
    // compact boundary applies pause/resume on either peer exactly once.
    assert(!tb::campaign_native::pause_request(true,3,123,0,0));
    assert(!tb::campaign_native::pause_request(true,2,124,0,0));
    assert(!tb::campaign_native::pause_request(true,2,123,1,0));
    assert(tb::campaign_native::pause_request(true,2,123,0,0));
    assert(!tb::campaign_native::paused() && !pause_presentations);
    assert(!tb::campaign_native::pause_request(true,1,123,0,0));
    tb_campaign_native_finalize(clone);vm_write32(clone+44,13);ctx.gpr[4]=clone;
    assert(tb_campaign_native_expand(&ctx) && tb::campaign_native::paused() && presented_pause && pause_presentations==1);
    assert(tb_campaign_native_expand(&ctx) && pause_presentations==1);
    assert(!tb::campaign_native::pause_request(false,2,123,0,0));
    assert(tb::campaign_native::pause_request(false,1,123,0,1));
    tb_campaign_native_finalize(clone);vm_write32(clone+44,14);
    assert(tb_campaign_native_expand(&ctx) && !tb::campaign_native::paused() && !presented_pause && pause_presentations==2);
    ctx.gpr[3]=clone;ctx.gpr[4]=packet+44;ctx.gpr[5]=wire::payload-1;
    assert(tb_campaign_native_load(&ctx) && ctx.gpr[3]==0);
    assert(tb_campaign_native_payload(clone)==wire::payload);
    // A stale first frame must retain its native wire length, otherwise the
    // batch decoder mistakes its remaining payload for a second message.
    constexpr uint32_t stale_body=0x80000;
    for(unsigned n=0;n<wire::payload;++n)vm_write8(stale_body+n,vm_read8(packet+wire::header_size+n));
    wire::Metadata stale_meta;stale_meta.session=124;
    const auto stale_bytes=wire::encode(stale_meta);
    for(unsigned n=0;n<stale_bytes.size();++n)vm_write8(stale_body+wire::metadata_offset-wire::header_size+n,stale_bytes[n]);
    vm_write8(stale_body+wire::payload+8,9);
    ctx.gpr[3]=clone;ctx.gpr[4]=stale_body;ctx.gpr[5]=wire::payload+12;
    assert(tb_campaign_native_load(&ctx) && ctx.gpr[3]==wire::payload);
    ctx.gpr[3]=clone;func_00845368(&ctx);
    assert(ctx.gpr[3]==wire::payload && vm_read8(stale_body+ctx.gpr[3]+8)==9);
    const auto destructor=vm_read32(wire::compact_vtable+8);
    vm_write32(0x72000,0x00feed04);vm_write32(0x72004,0);
    vm_write32(wire::compact_vtable+8,0x72000);
    const auto discarded_stale=discarded_commands;
    ctx.gpr[4]=clone;assert(tb_campaign_native_admit(&ctx) && discarded_commands==discarded_stale+1);
    vm_write32(wire::compact_vtable+8,destructor);
    tb::campaign_native::close();
    assert(tb_campaign_native_payload(packet)==wire::payload); // Layout survives teardown.
    assert(tb::campaign_native::open(d,2,d.content,0,1));
    tb::campaign_native::generations(generations);
    assert(!tb::campaign_native::pause_request(true,2,123,0,0));
    wire::Metadata guest_pause;guest_pause.session=123;guest_pause.generations=generations;guest_pause.pause={1,true};
    const auto pause_bytes=wire::encode(guest_pause);
    for(unsigned n=0;n<pause_bytes.size();++n)vm_write8(clone+wire::metadata_offset+n,pause_bytes[n]);
    vm_write8(clone+14,wire::campaign_tag);vm_write32(clone+44,15);ctx.gpr[4]=clone;
    assert(tb_campaign_native_expand(&ctx) && tb::campaign_native::paused() && pause_presentations==3);
    vm_write8(raw+12,3);ctx.gpr[4]=raw;assert(tb_campaign_native_admit(&ctx));
    ctx.gpr[4]=packet;assert(!tb_campaign_native_admit(&ctx));
    vm_write8(packet+13,1);assert(tb_campaign_native_admit(&ctx));vm_write8(packet+13,0);
    generator_types.clear();
    // The invitee uses pad 0 for human slot 1 and generates no enemy input.
    assert(!bind(0));local=bind(1);
    assert(local && vm_read32(local+0x30)==1 && vm_read32(local+0x2c)==0);
    for(unsigned slot=4;slot<16;++slot)assert(!bind(slot));
    assert(generator_types.size()==1 && generator_types[0]==0);
    tb::campaign_native::close();
    // Run the actual runtime coordinator from the native loading barrier,
    // then replay its frames on the guest. No local UI request applies a
    // phase or increments a mission before the compact boundary is admitted.
    assert(tb::campaign_native::open(d,1,d.content,0,1,true));
    tb::campaign_native::generations(generations);
    std::vector<std::vector<uint8_t>> lifecycle_frames;
    std::vector<tb::rpcn::campaign::Commit> menu_controls;
    unsigned frame=30;
    using tb::rpcn::campaign::Phase;
    for(const auto expected:{Phase::briefing,Phase::intro,Phase::playing,Phase::debrief,Phase::loading}) {
        auto& session=tb::campaign_native::session();const auto previous=session.phase();
        tb::campaign_native::flow_ready();
        auto ready=tb::campaign_native::flow_report();ready.confirmed=previous==Phase::briefing || previous==Phase::debrief;
        assert(!tb::campaign_native::flow_peer(ready,3));
        auto stale=ready;stale.attempt++;assert(!tb::campaign_native::flow_peer(stale,2));
        assert(tb::campaign_native::flow_peer(ready,2));tb::campaign_native::flow_prepare();
        assert(session.phase()==previous);
        if(previous==Phase::playing || previous==Phase::debrief) {
            const auto c=*session.pending();menu_controls.push_back(c);
            assert(!tb::campaign_native::flow_menu_apply(&ctx,c,2));
            assert(tb::campaign_native::flow_menu_apply(&ctx,c,1));assert(session.phase()==expected);
            assert(!tb::campaign_native::flow_menu_apply(&ctx,c,1));continue;
        }
        ctx.gpr[3]=packet;ctx.gpr[4]=frame++;func_00173138(&ctx);tb_campaign_native_finalize(packet);
        lifecycle_frames.emplace_back(memory.begin()+packet,memory.begin()+packet+wire::allocation);
        ctx.gpr[4]=packet;assert(tb_campaign_native_expand(&ctx));assert(session.phase()==expected);
        const auto transition=session.transition();assert(tb_campaign_native_expand(&ctx));assert(session.transition()==transition);
    }
    assert(tb::campaign_native::session().attempt()==2 && tb::campaign_native::session().descriptor().mission==1);
    tb::campaign_native::close();assert(tb::campaign_native::open(d,2,d.content,0,1,true));
    tb::campaign_native::generations(generations);
    for(const auto& bytes:lifecycle_frames) {
        std::copy(bytes.begin(),bytes.end(),memory.begin()+packet);
        const auto previous=tb::campaign_native::session().phase();ctx.gpr[4]=packet;
        assert(tb_campaign_native_expand(&ctx));assert(tb::campaign_native::session().phase()==previous); // Local load/UI not ready.
        tb::campaign_native::flow_ready();assert(tb_campaign_native_expand(&ctx));
        assert(tb::campaign_native::session().phase()!=previous);
    }
    for(const auto& c:menu_controls) {
        assert(!tb::campaign_native::flow_menu_apply(&ctx,c,1)); // Local results not ready.
        tb::campaign_native::flow_ready();
        assert(!tb::campaign_native::flow_menu_apply(&ctx,c,2)); // Guest cannot author decisions.
        assert(tb::campaign_native::flow_menu_apply(&ctx,c,1));
        assert(!tb::campaign_native::flow_menu_apply(&ctx,c,1));
    }
    assert(tb::campaign_native::session().attempt()==2 && tb::campaign_native::session().descriptor().mission==1);
    tb::campaign_native::close();
    // A native automatic retry can rebuild the same mission without entering
    // debrief. Both peers must acknowledge that rebuild before a new attempt.
    tb::rpcn::campaign::Commit retry_commit;
    std::vector<tb::rpcn::campaign::Commit> retry_controls;
    std::vector<uint8_t> retry_play_frame, retry_intro_frame;
    for(const auto local:{1u,2u}) {
        assert(tb::campaign_native::open(d,local,d.content,0,1,true));tb::campaign_native::generations(generations);
        for(const auto& bytes:lifecycle_frames) {
            std::copy(bytes.begin(),bytes.end(),memory.begin()+packet);tb::campaign_native::flow_ready();ctx.gpr[4]=packet;
            if(local==1) {
                const auto m=wire::decode(std::span(bytes).subspan(wire::metadata_offset,wire::metadata_size));assert(m && m->transition);
                auto& s=tb::campaign_native::session();assert(s.stage(*m->transition,1,0));assert(s.ready(2,d.session,m->transition->transition));
            }
            assert(tb_campaign_native_expand(&ctx));
        }
        auto& s=tb::campaign_native::session();assert(s.phase()==Phase::playing);
        if(local==1) {
            tb::campaign_native::flow_ready();auto peer=tb::campaign_native::flow_report();peer.retry=true;
            assert(tb::campaign_native::flow_peer(peer,2));tb::campaign_native::flow_prepare();assert(!s.pending());
            const auto retired=retired_inputs.size();tb::campaign_native::flow_retry(&ctx);assert(retired_inputs.size()==retired+32);
            tb::campaign_native::flow_retry(&ctx);assert(retired_inputs.size()==retired+32);
            tb::campaign_native::flow_prepare();assert(s.pending());retry_commit=*s.pending();
            assert(retry_commit.action==tb::rpcn::campaign::Action::retry && retry_commit.mission==0);
        } else {
            tb::campaign_native::flow_ready();assert(!tb::campaign_native::flow_menu_apply(&ctx,retry_commit,1));
            tb::campaign_native::flow_retry(&ctx);
        }
        const auto retired_before_commit=retired_inputs.size();
        assert(tb::campaign_native::flow_menu_apply(&ctx,retry_commit,1));
        assert(retired_inputs.size()==retired_before_commit+1);
        assert(retired_inputs.back()==std::make_pair(9u,UINT32_MAX)); // Retire old batches, preserve new raw seed inputs.
        assert(s.phase()==Phase::loading && s.attempt()==2 && s.descriptor().mission==0);
        assert(!tb::campaign_native::flow_menu_apply(&ctx,retry_commit,1));
        if(local==1) {
            for(const auto next:{Phase::briefing,Phase::intro}) {
                tb::campaign_native::flow_ready(next==Phase::intro);const auto peer=tb::campaign_native::flow_report();
                assert(!peer.retry);assert(tb::campaign_native::flow_peer(peer,2));tb::campaign_native::flow_prepare();
                assert(s.pending());retry_controls.push_back(*s.pending());
                if(next==Phase::briefing) {
                    assert(tb::campaign_native::flow_menu_apply(&ctx,retry_controls.back(),1));
                } else {
                    // Intro may never start on reliable-message arrival. It
                    // must be consumed at the same compact frame by both peers.
                    assert(!tb::campaign_native::flow_menu_apply(&ctx,retry_controls.back(),1));
                    ctx.gpr[3]=packet;ctx.gpr[4]=10;func_00173138(&ctx);tb_campaign_native_finalize(packet);
                    retry_intro_frame.assign(memory.begin()+packet,memory.begin()+packet+wire::allocation);
                    ctx.gpr[4]=packet;assert(tb_campaign_native_expand(&ctx));
                }
                assert(s.phase()==next);
            }
        } else for(const auto& control:retry_controls) {
            tb::campaign_native::flow_ready();
            if(control.to==Phase::briefing)assert(tb::campaign_native::flow_menu_apply(&ctx,control,1));
            else {
                assert(!tb::campaign_native::flow_menu_apply(&ctx,control,1));
                std::copy(retry_intro_frame.begin(),retry_intro_frame.end(),memory.begin()+packet);
                ctx.gpr[4]=packet;assert(tb_campaign_native_expand(&ctx));
            }
        }
        assert(s.phase()==Phase::intro && s.attempt()==2 && s.descriptor().mission==0);
        tb::campaign_native::flow_ready();
        if(local==1) {
            assert(tb::campaign_native::flow_peer(tb::campaign_native::flow_report(),2));tb::campaign_native::flow_prepare();
            ctx.gpr[3]=packet;ctx.gpr[4]=11;func_00173138(&ctx);tb_campaign_native_finalize(packet);
            retry_play_frame.assign(memory.begin()+packet,memory.begin()+packet+wire::allocation);
        } else std::copy(retry_play_frame.begin(),retry_play_frame.end(),memory.begin()+packet);
        ctx.gpr[4]=packet;assert(tb_campaign_native_expand(&ctx));assert(s.phase()==Phase::playing);
        tb::campaign_native::close();
    }
    for(unsigned peer:{1u,2u}) {
        assert(tb::campaign_native::open(d,peer,d.content,0,1,true));
        const auto before=assigned_slots;
        for(unsigned slot:{5u,6u}) {
            const uint32_t turret=0xb0000+slot*0x1000,wrapper=turret+0x800;
            vm_write32(turret,0xa774e0);vm_write32(turret+0x3ac,UINT32_MAX);vm_write32(turret+0x3a0,wrapper);
            vm_write32(wrapper,0xa76ac8);vm_write32(wrapper+0x30,UINT32_MAX);vm_write32(wrapper+0x74,0);
            ctx.gpr[3]=turret;ctx.gpr[4]=slot;func_0008B070(&ctx);
            assert(vm_read32(turret+0x3ac)==slot && vm_read32(wrapper+0x30)==UINT32_MAX);
            ctx.gpr[3]=turret;ctx.gpr[4]=0xabcdef;const auto saved=ctx;
            tb_campaign_native_bind_turret(&ctx);
            assert(ctx.gpr[3]==saved.gpr[3] && ctx.gpr[4]==saved.gpr[4] && ctx.gpr[29]==saved.gpr[29]);
            assert(vm_read32(wrapper+0x30)==slot);
            const auto generator=vm_read32(wrapper+0x74);
            assert(bool(generator)==(peer==1));
            if(generator)assert(vm_read32(generator+0x30)==slot);
            const auto count=generator_types.size();tb_campaign_native_bind_turret(&ctx);
            assert(vm_read32(wrapper+0x74)==generator && generator_types.size()==count);
            vm_write32(turret+0x3ac,UINT32_MAX);tb_campaign_native_bind_turret(&ctx);
            assert(vm_read32(wrapper+0x30)==slot);
        }
        assert(assigned_slots==before+2);
        tb::campaign_native::close();
        const auto before_close=assigned_slots;tb_campaign_native_bind_turret(&ctx);
        assert(assigned_slots==before_close);
    }
    constexpr uint32_t save_app=0xd0000,save_scene=0xe0000,save_state=0xf0000;
    vm_write32(0xaf1b38,save_app);vm_write32(save_app+0x20,save_scene);
    for(unsigned peer:{1u,2u}) {
        assert(tb::campaign_native::open(d,peer,d.content,0,1,true));
        for(unsigned i=0;i<0x1f8;++i)vm_write8(save_scene+0x1e00+i,uint8_t(i));
        tb::campaign_native::capture_progress(save_scene);
        // Keep changed Options, but isolate both score tables and progress.
        vm_write8(save_scene+0x1e04,77);vm_write8(save_scene+0x1e48,91);vm_write8(save_scene+0x1fd8,92);
        tb::campaign_native::capture_progress(save_scene); // Never recapture mutated progress.
        ctx.gpr[4]=save_scene+0x1e00;const auto saved=ctx;
        tb_campaign_native_save_snapshot(&ctx);
        assert(ctx.gpr[4]==saved.gpr[4]);
        assert(vm_read8(save_scene+0x1e04)==77);
        assert(vm_read8(save_scene+0x1e48)==(peer==2?0x48:91));
        assert(vm_read8(save_scene+0x1fd8)==(peer==2?0xd8:92));
        ctx.gpr[3]=save_state;ctx.gpr[4]=save_scene+0x1e00;func_00013B38(&ctx);
        uint32_t checksum=0x12343210;
        for(unsigned i=0;i<500;++i)checksum+=vm_read8(save_state+8+i);
        assert(vm_read32(save_state+0x1fc)==checksum);
        assert(vm_read8(save_state+8+4)==77);
        assert(vm_read8(save_state+8+0x48)==(peer==2?0x48:91));
        vm_write8(save_scene+0x1f10,93);tb::campaign_native::close();
        assert(vm_read8(save_scene+0x1f10)==(peer==2?0x10:93));
        vm_write8(save_scene+0x1e48,94);tb_campaign_native_save_snapshot(&ctx);
        assert(vm_read8(save_scene+0x1e48)==94);
    }
    assert(tb::campaign_native::open(d,2,d.content,0,1,true));
    tb::campaign_native::capture_progress(save_scene);
    vm_write8(save_scene+0x1e48,95);vm_write32(save_app+0x20,save_scene+0x3000);
    ctx.gpr[4]=save_scene+0x1e00;tb_campaign_native_save_snapshot(&ctx);
    tb::campaign_native::close();assert(vm_read8(save_scene+0x1e48)==95);
    // Run the actual native world-animation registry with different outer
    // frame cadences. Only the common actor pass advances destruction time.
    constexpr uint32_t animation_registry=0xc0000,animation_array=0xc1000,animation=0xc2000,state=0xc3000,pause_logic=0xc8000;
    vm_write32(save_app+0x20,save_scene);vm_write32(save_app+0x28,1);vm_write32(save_scene+4,state);
    vm_write32(state+0x6d8,1);vm_write8(state+0x20,1);
    animation_pause_fixture=pause_logic;vm_write8(pause_logic+0x20,0); // A different native object owns pause.
    auto setup_animation=[&] {
        vm_write32(animation_registry+8,animation_array);vm_write32(animation_registry+12,animation_array+4);
        vm_write32(animation_array,animation);vm_write32(animation+4,2);vm_write32(animation+12,0);
        vm_write8(animation+0x14,0);vm_write8(animation+0x15,1);vm_write8(animation+0x16,1);
        vm_write32(animation+0x18,std::bit_cast<uint32_t>(1.f));vm_write32(animation+0x20,std::bit_cast<uint32_t>(1.f));
    };
    // Reproduce the original coupling: local application cadence changes
    // completion state even when both peers later receive identical input.
    std::array<uint32_t,2> local_countdowns{};
    for(unsigned role=0;role<2;++role) {
        setup_animation();
        for(unsigned render=0;render<role+1;++render) {
            ctx.gpr[3]=animation_registry;ctx.fpr[1]=.25;func_00177F5C(&ctx);
        }
        local_countdowns[role]=vm_read32(animation+0x18);
    }
    assert(local_countdowns[0]!=local_countdowns[1]);
    std::array<std::array<uint32_t,4>,2> countdowns{};
    for(unsigned role=0;role<2;++role) {
        assert(tb::campaign_native::open(d,role+1,d.content,0,1,true));setup_animation();
        for(unsigned frame=0;frame<4;++frame) {
            for(unsigned render=0;render<(role?7u:2u);++render) {
                ctx.gpr[3]=animation_registry;ctx.fpr[1]=1./60;
                if(!tb_campaign_native_animations_local())func_00177F5C(&ctx);
            }
            assert(std::bit_cast<float>(vm_read32(animation+0x18))==1.f-frame*.25f);
            ctx.fpr[1]=.25;const auto saved=ctx;tb_campaign_native_animations_step(&ctx);
            assert(std::memcmp(&ctx,&saved,sizeof(ctx))==0);
            countdowns[role][frame]=vm_read32(animation+0x18);
        }
        assert(vm_read32(animation_registry+12)==animation_array); // Native completion/removal.
        assert(vm_read32(animation+4)==1); // Original object-owned reference survives.
        tb::campaign_native::close();assert(!tb_campaign_native_animations_local());
    }
    assert(countdowns[0]==countdowns[1] && countdowns[0][3]==0);
    // Playback uses a separate absolute integer clock. Equal registry deltas
    // alone cannot align completion when peer clock phases differ by <1 ms.
    constexpr uint32_t playback=0xc4000;
    std::array<unsigned,2> completed_at{};
    for(unsigned role=0;role<2;++role) {
        std::fill(memory.begin()+playback,memory.begin()+playback+0x40,0);
        vm_write32(playback+0x14,35);vm_write8(playback+0x18,0);
        vm_write32(playback+0x2c,std::bit_cast<uint32_t>(1.f));vm_write8(playback+0x39,0);
        for(unsigned frame=0;frame<10;++frame) {
            ctx.gpr[3]=playback;ctx.gpr[4]=1000+uint64_t(frame*1000./60+(role?0.:.9));
            ctx.gpr[2]=0xae26e0;func_002F44A8(&ctx);
            if(vm_read32(playback+4)>=34) {completed_at[role]=frame;break;}
        }
        assert(completed_at[role]);
    }
    assert(completed_at[0]!=completed_at[1]); // Reproduces the impaired-link playback split.
    constexpr uint32_t model=0xc5000,model_table=0xc6000,model_opd=0xc7000;
    // Root virtual traversal is a fixture boundary forwarding to the actual
    // lifted playback updater. The root clock conversion body is also real.
    vm_write32(model+4,model_table);vm_write32(model_table+0x14,model_opd);vm_write32(model_table+0x18,model_opd);
    vm_write32(model_opd,0x002f44a8);vm_write32(model_opd+4,0xae26e0);
    // Use a fixture root method to pass the original playback receiver.
    std::array<std::array<uint32_t,8>,2> playback_frames{};
    for(unsigned role=0;role<2;++role) {
        assert(tb::campaign_native::open(d,role+1,d.content,0,1,true));setup_animation();
        vm_write32(model+0x344,std::bit_cast<uint32_t>(role?3000.9f:1000.1f));
        std::fill(memory.begin()+playback,memory.begin()+playback+0x40,0);
        vm_write32(playback+0x14,2166);vm_write8(playback+0x18,1);
        vm_write32(playback+0x2c,std::bit_cast<uint32_t>(1.f));
        vm_write32(state+0x6d8,0);ctx.gpr[3]=model;ctx.lr=0x000e0e54;
        assert(!tb_campaign_native_model_local(&ctx)); // Cache while native briefing is visible.
        vm_write32(state+0x6d8,1);ctx.lr=0x1234;assert(!tb_campaign_native_model_local(&ctx));
        for(unsigned frame=0;frame<8;++frame) {
            for(unsigned outer=0;outer<(role?9u:2u);++outer) {
                ctx.gpr[3]=model;ctx.lr=0x000e0e54;ctx.fpr[1]=16.7;
                const auto saved=ctx;assert(!tb_campaign_native_model_local(&ctx));assert(!std::memcmp(&saved,&ctx,sizeof(ctx)));
                func_003E30A4(&ctx); // Original outer traversal remains active.
            }
            ctx.fpr[1]=float(1.f/60);const auto saved=ctx;tb_campaign_native_animations_step(&ctx);
            assert(!std::memcmp(&saved,&ctx,sizeof(ctx)));
            playback_frames[role][frame]=vm_read32(playback+4);
        }
        const auto before_pause=vm_read32(playback+4);
        vm_write8(pause_logic+0x20,1);ctx.fpr[1]=.25;tb_campaign_native_animations_step(&ctx);
        assert(vm_read32(playback+4)==before_pause);vm_write8(pause_logic+0x20,0);
        ctx.fpr[1]=NAN;tb_campaign_native_animations_step(&ctx);assert(vm_read32(playback+4)==before_pause);
        tb::campaign_native::close();ctx.gpr[3]=model;assert(!tb_campaign_native_model_local(&ctx));
    }
    assert(playback_frames[0]==playback_frames[1] && playback_frames[0][7]>100);
    assert(tb::campaign_native::open(d,1,d.content,0,1,true));setup_animation();
    vm_write32(state+0x6d8,0);assert(!tb_campaign_native_animations_local());
    ctx.fpr[1]=.25;tb_campaign_native_animations_step(&ctx);assert(std::bit_cast<float>(vm_read32(animation+0x18))==1.f);
    vm_write32(state+0x6d8,1);vm_write32(save_app+0x28,2);assert(!tb_campaign_native_animations_local());
    tb_campaign_native_animations_step(&ctx);assert(std::bit_cast<float>(vm_read32(animation+0x18))==1.f);
    vm_write32(save_app+0x28,1);vm_write8(pause_logic+0x20,1);tb_campaign_native_animations_step(&ctx);
    assert(std::bit_cast<float>(vm_read32(animation+0x18))==1.f); // Native paused mission.
    vm_write8(pause_logic+0x20,0);ctx.fpr[1]=NAN;tb_campaign_native_animations_step(&ctx);
    assert(std::bit_cast<float>(vm_read32(animation+0x18))==1.f);
    tb::campaign_native::close();
    ctx.gpr[3]=packet;ctx.gpr[4]=20;func_00173138(&ctx);
    assert(tb_campaign_native_slots(packet)==4 && tb_campaign_native_payload(packet)==36);
    ctx.gpr[3]=packet;func_0015AABC(&ctx);
    const auto battle_clone=uint32_t(ctx.gpr[3]);
    assert(tb_campaign_native_payload(battle_clone)==36 && vm_read8(battle_clone+14)==wire::battle_tag);
    assert(!std::memcmp(memory.data()+packet+44,memory.data()+battle_clone+44,36));
    std::puts("PASS: native codec/factory/clone, 16 execution constructors, rollback, ownership, generations, pause admission, 24 native Campaign outcome/countdown/timeout cases and host/guest lifecycle replay with exactly-one mission advance");
}
