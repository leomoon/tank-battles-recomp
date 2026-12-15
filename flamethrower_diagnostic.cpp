#include "flamethrower_diagnostic.h"
#include "diagnostics_policy.h"
#if TB_DEVELOPER_DIAGNOSTICS
#include "ppu_recomp.h"
#include "rpcn/client.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
extern "C" void ps3_indirect_call_to(ppu_context*, uint32_t);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
namespace {
struct Observation {
    uint64_t world_id=0,grants=0,shots=0;
    uint32_t world=0,tank=0;
    bool rejected=false,supported=false;
} observation;
uint64_t next_world=0;
bool range(uint64_t at, uint64_t size) {
    return vm_base && at >= 0x10000 && at < 0xe0000000ull && size <= 0xe0000000ull-at &&
        (!ppu_vm_size || (at <= ppu_vm_size && size <= ppu_vm_size-at));
}
float scalar(uint32_t at) { return std::bit_cast<float>(vm_read32(at)); }
void call(ppu_context& ctx,uint32_t target) {
    ps3_indirect_call_to(&ctx,target);
    while(g_trampoline_fn){auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&ctx);}
}
uint32_t world() {
    if(!range(0xaf1b38,4))return 0;
    const auto app=vm_read32(0xaf1b38);
    if(!range(app,0x2c) || vm_read32(app+0x28)!=0)return 0;
    const auto scene=vm_read32(app+0x20);
    return range(scene,0x15c0)?scene:0;
}
bool selected() {
    const auto value=tb_runtime_getenv("TB_DIAGNOSTIC_FLAMETHROWER");
    return value && !std::strcmp(value,"1");
}
void reject(const char* reason) {
    observation.supported=false;observation.tank=0;
    if(!observation.rejected)std::fprintf(stderr,"[flamethrower-diagnostic] rejected: %s\n",reason);
    observation.rejected=true;
}
bool single_player(ppu_context& guest,uint32_t scene) {
    // Native offline player classification: GameEngine's four player rows.
    // This reads the configured port/connected state, including CPU slots.
    unsigned humans=0;
    for(unsigned slot=0;slot<4;++slot) {
        guest.gpr[3]=scene+0x152c+0x18+slot*32;
        call(guest,0x0002e498);
        if(guest.gpr[3]){if(slot!=0)return false;++humans;}
    }
    return humans==1;
}
bool flame(uint32_t name) {
    if (vm_read32(name+0x14) != 12) return false;
    const auto data=vm_read32(name+0x18)>15 ? vm_read32(name+4) : name+4;
    if (!range(data,13)) return false;
    constexpr char expected[]="flamethrower";
    for (unsigned n=0;n<sizeof expected;++n) if(vm_read8(data+n)!=expected[n]) return false;
    return true;
}
}
extern "C" void tb_flamethrower_diagnostic_reset(unsigned reason) {
    const auto previous=observation.world_id;
    observation={};
    if(selected() && previous)std::fprintf(stderr,"[flamethrower-diagnostic] reset world=%llu reason=%u\n",
        static_cast<unsigned long long>(previous),reason);
}
extern "C" void tb_flamethrower_diagnostic(void* context) {
    if (!selected()) return;
    if (tb::rpcn::enabled()) {
        reject("requires offline profile");return;
    }
    const auto scene=world();
    if(!scene){reject("requires offline Battle gameplay");return;}
    if(scene!=observation.world){tb_flamethrower_diagnostic_reset(3);observation.world=scene;observation.world_id=++next_world;}
    if(!context)return;
    auto& original=*static_cast<ppu_context*>(context);
    const auto tank=uint32_t(original.gpr[3]);
    if (!range(tank,0xa30) || vm_read32(tank)!=0xa77340 || vm_read32(tank+0x920)!=0 ||
        !vm_read32(tank+0x1b4) || !vm_read32(tank+0x3a4) ||
        !std::isfinite(original.fpr[1]) || original.fpr[1]<=0 ||
        !std::isfinite(scalar(tank+0x1ac)) || scalar(tank+0x1ac)<=0) return;
    // Use the native temporary-weapon grant with a guest ABI small string.
    // Reserve a separate call frame below the untouched caller stack.
    const auto stack=original.gpr[1];
    if (stack<0x12000 || !range(stack-0x2000,0x2000)) return;
    auto guest=original;guest.gpr[1]=stack-0x100;
    if(!single_player(guest,scene)){reject("requires exactly one local human in slot 0");return;}
    observation.supported=true;observation.rejected=false;observation.tank=tank;
    if (flame(tank+0x3dc) && scalar(tank+0x6b4)>0) return;
    const auto name=uint32_t(stack-0x60);
    std::array<uint8_t,32> saved{};
    for(unsigned n=0;n<saved.size();++n){saved[n]=vm_read8(name+n);vm_write8(name+n,0);}
    constexpr char weapon[]="flamethrower";
    for(unsigned n=0;n<sizeof weapon;++n) vm_write8(name+4+n,weapon[n]);
    vm_write32(name+0x14,12);vm_write32(name+0x18,15);
    guest=original;
    guest.gpr[1]=stack-0x100;guest.gpr[3]=tank;guest.gpr[5]=name;guest.fpr[1]=7.5;
    call(guest,0x0006fb68);
    for(unsigned n=0;n<saved.size();++n) vm_write8(name+n,saved[n]);
    if(observation.grants++<128) std::fprintf(stderr,"[flamethrower-diagnostic] world=%llu grant=%llu slot=0 weapon=flamethrower duration=%.3f native=%u\n",
        static_cast<unsigned long long>(observation.world_id),static_cast<unsigned long long>(observation.grants),
        scalar(tank+0x6b4),unsigned(flame(tank+0x3dc)));
}
extern "C" void tb_flamethrower_diagnostic_fire(void* context) {
    if(!selected() || !context || tb::rpcn::enabled() || !observation.supported || world()!=observation.world)return;
    const auto& ctx=*static_cast<ppu_context*>(context);
    const auto tank=observation.tank,weapon=uint32_t(ctx.gpr[30]),projectile=uint32_t(ctx.gpr[28]);
    if(!range(tank,0xa30) || vm_read32(tank)!=0xa77340 || vm_read32(tank+0x920)!=0 ||
       vm_read32(tank+0x3a4)!=weapon || !range(weapon,4) || vm_read32(weapon)!=0xa77670 ||
       !range(projectile,0x3c8) || !flame(tank+0x3dc))return;
    if(observation.shots++<64)std::fprintf(stderr,"[flamethrower-diagnostic] world=%llu grant=%llu shot=%llu slot=0 event=native-projectile-created\n",
        static_cast<unsigned long long>(observation.world_id),static_cast<unsigned long long>(observation.grants),
        static_cast<unsigned long long>(observation.shots));
}
#else
extern "C" void tb_flamethrower_diagnostic(void*) {}
extern "C" void tb_flamethrower_diagnostic_fire(void*) {}
extern "C" void tb_flamethrower_diagnostic_reset(unsigned) {}
#endif
