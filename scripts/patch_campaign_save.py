"""Preserve an invited Campaign player's native progress in serialized saves."""
from pathlib import Path
from patch_campaign_ui import INCLUDE

SIGNATURE = 'void func_00013FE0(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
COPY = '        ctx->lr = 0x000144DC; func_00795984(ctx); DRAIN_TRAMPOLINE(ctx);\n'
HOOK = COPY + '        tb_campaign_save_payload(ctx);\n'
DECL = 'extern "C" void tb_campaign_save_payload(ppu_context*);\n'
ANCHOR = '        ctx->gpr[23] = (int64_t)(int32_t)(0x3F0);\n'
CLEANUP = 'void func_0001F518(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
CLEANUP_HOOK = '    tb_campaign_progress_cleanup(ctx);\n'
CLEANUP_DECL = 'extern "C" void tb_campaign_progress_cleanup(ppu_context*);\n'
CLEANUP_ANCHOR = '        ctx->lr = 0x0001FAF0; func_00013B38(ctx); DRAIN_TRAMPOLINE(ctx);\n'


def patch_campaign_save(directory):
    sources = {p: p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    matches = []
    for path, source in sources.items():
        if SIGNATURE in source:
            matches.append((path, source))
    if not matches:
        return
    if len(matches) != 1:
        raise ValueError('Ambiguous Campaign save callback')
    path, source = matches[0]
    begin = source.index(SIGNATURE)
    end = source.index('\n}\n', begin)
    body = source[begin:end]
    if source.count(INCLUDE) != 1 or body.count(COPY) != 1 or body.count(ANCHOR) != 1:
        raise ValueError('Unexpected Campaign save buffer layout')
    if HOOK in body:
        if source.count(DECL) != 1:
            raise ValueError('Incomplete Campaign save declaration')
    else:
        if DECL in source or 'tb_campaign_save_payload(ctx)' in source:
            raise ValueError('Incomplete Campaign save hook')
        source = source.replace(INCLUDE, INCLUDE + DECL, 1).replace(COPY, HOOK, 1)
    edits={path:source}
    cleanup=[p for p, s in sources.items() if CLEANUP in s]
    if len(cleanup)!=1:
        raise ValueError('Missing or ambiguous Campaign progress cleanup')
    path=cleanup[0];source=edits.get(path,sources[path])
    begin=source.index(CLEANUP);end=source.index('\n}\n',begin)
    if source.count(INCLUDE)!=1 or source[begin:end].count(CLEANUP_ANCHOR)!=1:
        raise ValueError('Unexpected Campaign autosave scheduling layout')
    if CLEANUP+CLEANUP_HOOK not in source:
        if CLEANUP_DECL in source or CLEANUP_HOOK in source:
            raise ValueError('Incomplete Campaign progress cleanup')
        source=source.replace(INCLUDE,INCLUDE+CLEANUP_DECL,1).replace(CLEANUP,CLEANUP+CLEANUP_HOOK,1)
    elif source.count(CLEANUP_DECL)!=1:
        raise ValueError('Incomplete Campaign progress cleanup declaration')
    edits[path]=source
    for path,source in edits.items():
        if source!=sources[path]:path.write_text(source)
