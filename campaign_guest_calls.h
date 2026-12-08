#pragma once
#include "ppu_recomp.h"

// Resolve title functions through the existing guest dispatch table. Synthetic
// consumers can link these adapters without shipping any purchased title code.
// Their unset UI callbacks never execute title hooks. Focused fixtures provide
// direct stand-ins for the same native calls.
extern "C" void ps3_indirect_call_to(ppu_context*, uint32_t);
#ifdef TB_CAMPAIGN_DIRECT_CALLS
extern void func_0001A1EC(ppu_context*);
extern void func_0001F2E4(ppu_context*);
extern void func_0002DB30(ppu_context*);
extern void func_0002E748(ppu_context*);
extern void func_00033AB0(ppu_context*);
extern void func_00034EDC(ppu_context*);
extern void func_000B4CB0(ppu_context*);
extern void func_000C4F50(ppu_context*);
extern void func_000C6B1C(ppu_context*);
extern void func_000D5F34(ppu_context*);
extern void func_000DCE84(ppu_context*);
extern void func_000DD370(ppu_context*);
extern void func_000DE4C0(ppu_context*);
extern void func_000F015C(ppu_context*);
extern void func_0014B1D4(ppu_context*);
extern void func_001536A0(ppu_context*);
extern void func_00154150(ppu_context*);
extern void func_00154508(ppu_context*);
extern void func_001551EC(ppu_context*);
extern void func_00156924(ppu_context*);
extern void func_00169284(ppu_context*);
extern void func_001694C8(ppu_context*);
extern void func_001AF47C(ppu_context*);
#else
#define TB_CAMPAIGN_GUEST(name, address) \
    inline void name(ppu_context* ctx) {ps3_indirect_call_to(ctx,address);}
TB_CAMPAIGN_GUEST(func_0001A1EC,0x0001A1EC)
TB_CAMPAIGN_GUEST(func_0001F2E4,0x0001F2E4)
TB_CAMPAIGN_GUEST(func_0002DB30,0x0002DB30)
TB_CAMPAIGN_GUEST(func_0002E748,0x0002E748)
TB_CAMPAIGN_GUEST(func_00033AB0,0x00033AB0)
TB_CAMPAIGN_GUEST(func_00034EDC,0x00034EDC)
TB_CAMPAIGN_GUEST(func_000B4CB0,0x000B4CB0)
TB_CAMPAIGN_GUEST(func_000C4F50,0x000C4F50)
TB_CAMPAIGN_GUEST(func_000C6B1C,0x000C6B1C)
TB_CAMPAIGN_GUEST(func_000D5F34,0x000D5F34)
TB_CAMPAIGN_GUEST(func_000DCE84,0x000DCE84)
TB_CAMPAIGN_GUEST(func_000DD370,0x000DD370)
TB_CAMPAIGN_GUEST(func_000DE4C0,0x000DE4C0)
TB_CAMPAIGN_GUEST(func_000F015C,0x000F015C)
TB_CAMPAIGN_GUEST(func_0014B1D4,0x0014B1D4)
TB_CAMPAIGN_GUEST(func_001536A0,0x001536A0)
TB_CAMPAIGN_GUEST(func_00154150,0x00154150)
TB_CAMPAIGN_GUEST(func_00154508,0x00154508)
TB_CAMPAIGN_GUEST(func_001551EC,0x001551EC)
TB_CAMPAIGN_GUEST(func_00156924,0x00156924)
TB_CAMPAIGN_GUEST(func_00169284,0x00169284)
TB_CAMPAIGN_GUEST(func_001694C8,0x001694C8)
TB_CAMPAIGN_GUEST(func_001AF47C,0x001AF47C)
#undef TB_CAMPAIGN_GUEST
#endif
