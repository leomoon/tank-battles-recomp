"""Attach the opt-in diagnostic grant at the native Tank update boundary."""
from pathlib import Path

INCLUDE = '#include "ppu_recomp.h"\n'
ADAPTER = '#include "flamethrower_diagnostic.h"\n'
SIGNATURE = 'void func_0007F5AC(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
HOOK = '#if TB_DEVELOPER_DIAGNOSTICS\n    tb_flamethrower_diagnostic(ctx);\n#endif\n'
# Validate instructions in the native update, not just its address/name.
ANCHORS = ('        vm_write64(ctx->gpr[1] + -0x490, ctx->gpr[1]); ctx->gpr[1] += -0x490;\n',
           '        ctx->lr = 0x0007F65C; func_00020084(ctx); DRAIN_TRAMPOLINE(ctx);\n')

def patch_flamethrower(directory):
    sources = {p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    matches = [(p,s) for p,s in sources.items() if SIGNATURE in s]
    if not matches:
        return  # Game-free fixture.
    if len(matches)!=1 or matches[0][1].count(SIGNATURE)!=1:
        raise ValueError('Ambiguous flamethrower Tank update')
    p,s=matches[0]
    start=s.index(SIGNATURE);end=s.index('\n}\n',start)+3
    body=s[start:end]
    if any(body.count(anchor)!=1 for anchor in ANCHORS) or s.count(INCLUDE)!=1:
        raise ValueError('Unexpected native flamethrower Tank update instructions')
    if HOOK not in body:
        body=body.replace(ANCHORS[0],HOOK+ANCHORS[0],1)
    elif body.count(HOOK)!=1:
        raise ValueError('Ambiguous flamethrower hook')
    result=s[:start]+body+s[end:]
    if ADAPTER not in result:result=result.replace(INCLUDE,INCLUDE+ADAPTER,1)
    if result!=s:p.write_text(result)
