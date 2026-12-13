"""Extend the verified native type-9 input path for negotiated Campaign peers."""
from pathlib import Path

INCLUDE='#include "ppu_recomp.h"\n'
ADAPTER='#include "campaign_native_input.h"\n'
NAMES=('0016D6D0','0015A4F0','00173138','001731AC','0016C59C','00845368','00162028','00159934','000489A0','00049640','0008C4B0','00013B38','0001F518','00063D4C','003E30A4')
SIGNATURES={n:f'void func_{n}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for n in NAMES}
ALLOC='        ctx->gpr[3] = (int64_t)(int32_t)(0x50);\n'
FACTORY='loc_0015A734:\n'+ALLOC+'        ctx->lr = 0x0015A73C; func_00012E44(ctx); DRAIN_TRAMPOLINE(ctx);\n'
CLEAR='        ctx->lr = 0x0016D788; func_0015B924(ctx); DRAIN_TRAMPOLINE(ctx);\n'
SIZE='        ctx->gpr[3] = (int64_t)(int32_t)(0x24);\n'


def changes(name):
    if name=='003E30A4':
        clock='        ctx->gpr[4] = vm_read64(ctx->gpr[1] + 0x70);\n'
        return [(SIGNATURES[name],SIGNATURES[name]+'    if (tb_campaign_native_model_local(ctx)) return;\n'),
                (clock,clock+'        tb_campaign_native_model_clock(ctx);\n')]

    if name=='0001F518':
        anchor='        ctx->lr = 0x0001F5C8; func_00177F5C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(anchor,'        ctx->lr = 0x0001F5C8; if (!tb_campaign_native_animations_local()) func_00177F5C(ctx); DRAIN_TRAMPOLINE(ctx);\n')]
    if name=='00063D4C':
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_native_animations_step(ctx);\n')]
    if name=='00013B38':
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_native_save_snapshot(ctx);\n')]
    if name=='0008C4B0':
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_native_bind_turret(ctx);\n')]
    if name=='000489A0':
        anchor='        vm_write8(ctx->gpr[29] + 0x70, ctx->gpr[3]);\n'
        return [(anchor,anchor+'        tb_campaign_native_bind_controller(ctx);\n')]
    if name=='00049640':
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_native_retire_controller(ctx->gpr[3]);\n')]
    if name=='0016D6D0':
        return [(ALLOC,'        ctx->gpr[3] = tb::rpcn::campaign::input::allocation;\n'),
                ('int64_t b = (int64_t)3;','int64_t b = tb_campaign_native_slots(ctx->gpr[27])-1;'),
                (CLEAR,'        tb_campaign_native_finalize(ctx->gpr[27]);\n'+CLEAR)]
    if name=='0015A4F0':
        return [(FACTORY,FACTORY.replace(ALLOC,'        ctx->gpr[3] = tb::rpcn::campaign::input::allocation;\n'))]
    if name in ('00173138','001731AC'):
        address='0017318C' if name=='00173138' else '00173200'
        anchor=f'        ctx->lr = 0x{address}; func_007A1C54(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(anchor,anchor+'        tb_campaign_native_init(ctx->gpr[28]);\n')]
    if name=='00845368':return [(SIZE,'        ctx->gpr[3] = tb_campaign_native_payload(ctx->gpr[3]);\n')]
    entry={'0016C59C':'expand','00162028':'admit','00159934':'load'}[name]
    return [(SIGNATURES[name],SIGNATURES[name]+f'    if (tb_campaign_native_{entry}(ctx)) return;\n')]


def patch_input(directory):
    sources={p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    locations={name:[p for p,s in sources.items() if SIGNATURES[name] in s] for name in NAMES}
    if not any(locations.values()):return
    if any(len(p)!=1 for p in locations.values()):raise ValueError('Missing or ambiguous Campaign input boundary')
    edits={}
    for name in NAMES:
        path=locations[name][0];source=edits.get(path,sources[path]);start=source.index(SIGNATURES[name]);end=source.index('\n}\n',start)+3
        body=source[start:end]
        for before,after in changes(name):
            if body.count(after)==1:continue
            if body.count(before)!=1:raise ValueError('Unexpected native Campaign input instructions: '+name)
            body=body.replace(before,after,1)
        source=source[:start]+body+source[end:]
        if source.count(INCLUDE)!=1:raise ValueError('Missing title include')
        if ADAPTER not in source:source=source.replace(INCLUDE,INCLUDE+ADAPTER,1)
        edits[path]=source
    for p,s in edits.items():
        if s!=sources[p]:p.write_text(s)
