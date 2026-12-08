"""Gate native peer scene requests before they can restart the old Campaign map."""
from pathlib import Path
from patch_campaign_ui import INCLUDE
SIGNATURE='void func_000F015C(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
DECL='extern "C" int tb_campaign_scene_request(ppu_context*);\n'
HOOK='    if (tb_campaign_scene_request(ctx)) return;\n'
ANCHOR='        vm_write32(ctx->gpr[25] + 0x8, ctx->gpr[4]);\n'

def patch_campaign_scene(directory):
    sources={p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    matches=[p for p,s in sources.items() if SIGNATURE in s]
    if not matches:return
    if len(matches)!=1:raise ValueError('Ambiguous native Campaign scene transition')
    path=matches[0];source=sources[path]
    begin=source.index(SIGNATURE);end=source.index('\n}\n',begin)
    if source.count(INCLUDE)!=1 or source.count(SIGNATURE)!=1 or source[begin:end].count(ANCHOR)!=1:
        raise ValueError('Unexpected native Campaign scene transition')
    if SIGNATURE+HOOK in source:
        if source.count(DECL)!=1:raise ValueError('Incomplete Campaign scene declaration')
        return
    if DECL in source or HOOK in source:raise ValueError('Incomplete Campaign scene hook')
    path.write_text(source.replace(INCLUDE,INCLUDE+DECL,1).replace(SIGNATURE,SIGNATURE+HOOK,1))
