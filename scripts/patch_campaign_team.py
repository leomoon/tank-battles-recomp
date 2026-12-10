"""Keep Battle elimination events out of negotiated Campaign co-op."""
from pathlib import Path

INCLUDE = '#include "ppu_recomp.h"\n'
FUNCTION = 'void func_0003F8E0(ppu_context* ctx) {\n'
ANCHOR = 'loc_00040344:\n'
DECL = 'extern "C" int tb_campaign_has_room();\n'
HOOK = '        if (tb_campaign_has_room()) goto loc_000402D4;\n'
CHECKS = ('loc_000402B0:\n', 'loc_000402D4:\n',
          '        ctx->lr = 0x000402D0; func_0002F91C(ctx); DRAIN_TRAMPOLINE(ctx);\n',
          '        vm_write8(ctx->gpr[3] + 0x21, ctx->gpr[9]);\n')


def patch_campaign_team(directory):
    matches = [(p, p.read_text()) for p in Path(directory).glob('ppu_recomp_*.cpp') if FUNCTION in p.read_text()]
    if not matches:
        return
    if len(matches) != 1:
        raise ValueError('Ambiguous Campaign team elimination function')
    path, source = matches[0]
    begin = source.index(FUNCTION)
    end = source.index('\n}\n', begin) + 1
    body = source[begin:end]
    if source.count(INCLUDE) != 1 or body.count(ANCHOR) != 1 or any(body.count(c) != 1 for c in CHECKS):
        raise ValueError('Unexpected Campaign team elimination layout')
    if ANCHOR + HOOK in body:
        if source.count(DECL) != 1:
            raise ValueError('Incomplete Campaign team declaration')
        return
    if HOOK in source:
        raise ValueError('Misplaced Campaign team hook')
    if DECL not in source:
        source = source.replace(INCLUDE, INCLUDE + DECL, 1)
    path.write_text(source.replace(ANCHOR, ANCHOR + HOOK, 1))
