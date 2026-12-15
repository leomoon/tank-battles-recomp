"""Attach the opt-in diagnostic grant at the native Tank update boundary."""
from pathlib import Path

INCLUDE = '#include "ppu_recomp.h"\n'
ADAPTER = '#include "flamethrower_diagnostic.h"\n'
SIGNATURE = 'void func_0007F5AC(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
HOOK = '#if TB_DEVELOPER_DIAGNOSTICS\n    tb_flamethrower_diagnostic(ctx);\n#endif\n'
# Validate instructions in the native update, not just its address/name.
ANCHORS = ('        vm_write64(ctx->gpr[1] + -0x490, ctx->gpr[1]); ctx->gpr[1] += -0x490;\n',
           '        ctx->lr = 0x0007F65C; func_00020084(ctx); DRAIN_TRAMPOLINE(ctx);\n')
FIRE_ANCHOR='        ctx->lr = 0x00090330; func_00043BB4(ctx); DRAIN_TRAMPOLINE(ctx);\n'
FIRE_HOOK='#if TB_DEVELOPER_DIAGNOSTICS\n        tb_flamethrower_diagnostic_fire(ctx);\n#endif\n'
NAMES=('0007F5AC','00090200','0009D704','001536A0')
SIGNATURES={n:f'void func_{n}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for n in NAMES}
ROUND_ANCHOR='        vm_write64(ctx->gpr[1] + -0x2A0, ctx->gpr[1]); ctx->gpr[1] += -0x2A0;\n'
EXIT_ANCHOR='        vm_write64(ctx->gpr[1] + -0xC0, ctx->gpr[1]); ctx->gpr[1] += -0xC0;\n'
RESET=lambda reason:f'#if TB_DEVELOPER_DIAGNOSTICS\n    tb_flamethrower_diagnostic_reset({reason});\n#endif\n'
RULES={
    NAMES[0]:((ANCHORS[0],HOOK+ANCHORS[0]),(ANCHORS[1],ANCHORS[1])),
    NAMES[1]:((FIRE_ANCHOR,FIRE_ANCHOR+FIRE_HOOK),),
    NAMES[2]:((ROUND_ANCHOR,RESET(1)+ROUND_ANCHOR),),
    NAMES[3]:((EXIT_ANCHOR,RESET(2)+EXIT_ANCHOR),),
}

def patch_flamethrower(directory):
    sources = {p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    locations={name:[p for p,s in sources.items() if SIGNATURES[name] in s] for name in NAMES}
    if not any(locations.values()):
        return  # Game-free fixture.
    if any(len(paths)!=1 or sources[paths[0]].count(SIGNATURES[name])!=1 for name,paths in locations.items()):
        raise ValueError('Missing or ambiguous flamethrower boundary')
    edits={}
    for name in NAMES:
        p=locations[name][0];s=edits.get(p,sources[p]);signature=SIGNATURES[name]
        start=s.index(signature);end=s.index('\n}\n',start)+3;body=s[start:end]
        if s.count(INCLUDE)!=1:raise ValueError('Missing native title include')
        for anchor,replacement in RULES[name]:
            if body.count(replacement)==1:continue
            if body.count(anchor)!=1:raise ValueError('Unexpected native flamethrower instructions: '+name)
            body=body.replace(anchor,replacement,1)
        result=s[:start]+body+s[end:]
        if ADAPTER not in result:result=result.replace(INCLUDE,INCLUDE+ADAPTER,1)
        edits[p]=result
    for p,s in edits.items():
        if s!=sources[p]:p.write_text(s)
