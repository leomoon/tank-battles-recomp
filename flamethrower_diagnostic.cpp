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
bool range(uint64_t at, uint64_t size) {
    return vm_base && at >= 0x10000 && at < 0xe0000000ull && size <= 0xe0000000ull-at &&
        (!ppu_vm_size || (at <= ppu_vm_size && size <= ppu_vm_size-at));
}
float scalar(uint32_t at) { return std::bit_cast<float>(vm_read32(at)); }
bool flame(uint32_t name) {
    if (vm_read32(name+0x14) != 12) return false;
    const auto data=vm_read32(name+0x18)>15 ? vm_read32(name+4) : name+4;
    if (!range(data,13)) return false;
    constexpr char expected[]="flamethrower";
    for (unsigned n=0;n<sizeof expected;++n) if(vm_read8(data+n)!=expected[n]) return false;
    return true;
}
}
extern "C" void tb_flamethrower_diagnostic(void* context) {
    const auto selected=tb_runtime_getenv("TB_DIAGNOSTIC_FLAMETHROWER");
    if (!selected || std::strcmp(selected,"1")) return;
    static bool rejected=false;
    if (tb::rpcn::enabled()) {
        if(!rejected) std::fprintf(stderr,"[flamethrower-diagnostic] rejected: requires offline profile\n");
        rejected=true;return;
    }
    auto& original=*static_cast<ppu_context*>(context);
    const auto tank=uint32_t(original.gpr[3]);
    if (!range(tank,0xa30) || vm_read32(tank)!=0xa77340 || vm_read32(tank+0x920)!=0 ||
        !vm_read32(tank+0x1b4) || !vm_read32(tank+0x3a4) ||
        !std::isfinite(original.fpr[1]) || original.fpr[1]<=0 ||
        !std::isfinite(scalar(tank+0x1ac)) || scalar(tank+0x1ac)<=0) return;
    if (flame(tank+0x3dc) && scalar(tank+0x6b4)>0) return;
    // Use the native temporary-weapon grant with a guest ABI small string.
    // Reserve a separate call frame below the untouched caller stack.
    const auto stack=original.gpr[1];
    if (stack<0x12000 || !range(stack-0x2000,0x2000)) return;
    const auto name=uint32_t(stack-0x60);
    std::array<uint8_t,32> saved{};
    for(unsigned n=0;n<saved.size();++n){saved[n]=vm_read8(name+n);vm_write8(name+n,0);}
    constexpr char weapon[]="flamethrower";
    for(unsigned n=0;n<sizeof weapon;++n) vm_write8(name+4+n,weapon[n]);
    vm_write32(name+0x14,12);vm_write32(name+0x18,15);
    auto guest=original;
    guest.gpr[1]=stack-0x100;guest.gpr[3]=tank;guest.gpr[5]=name;guest.fpr[1]=7.5;
    ps3_indirect_call_to(&guest,0x0006fb68);
    while(g_trampoline_fn){auto next=g_trampoline_fn;g_trampoline_fn=nullptr;next(&guest);}
    for(unsigned n=0;n<saved.size();++n) vm_write8(name+n,saved[n]);
    static unsigned grants=0;
    if(grants++<128) std::fprintf(stderr,"[flamethrower-diagnostic] grant=%u slot=0 weapon=flamethrower duration=%.3f native=%u\n",
        grants,scalar(tank+0x6b4),unsigned(flame(tank+0x3dc)));
}
#else
extern "C" void tb_flamethrower_diagnostic(void*) {}
#endif
