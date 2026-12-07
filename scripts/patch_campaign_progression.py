"""Keep native Campaign Continue and loading behind an agreed mission gate."""
from pathlib import Path
from patch_campaign_ui import INCLUDE

SIGNATURE = 'void func_000AACD0(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
POLL = '        ctx->lr = 0x000AC198; func_0002E748(ctx); DRAIN_TRAMPOLINE(ctx);\n'
POLL_HOOK = POLL + '        if (tb_campaign_results_ready(ctx, 0)) goto tb_campaign_continue_debrief;\n'
CONTINUE = '        ctx->lr = 0x000AC268; func_0001EFE0(ctx); DRAIN_TRAMPOLINE(ctx);\n'
CONTINUE_HOOK = ('        if (!tb_campaign_results_ready(ctx, 1)) goto loc_000AB150;\n'
                 'tb_campaign_continue_debrief:\n') + CONTINUE
LOAD = 'loc_000AAE6C:\n'
LOAD_HOOK = LOAD + '        if (!tb_campaign_progression_ready(ctx)) goto loc_000AB150;\n'
DECLS = ('extern "C" int tb_campaign_results_ready(ppu_context*, int);\n'
         'extern "C" int tb_campaign_progression_ready(ppu_context*);\n'
         'extern "C" void tb_campaign_pause_update(ppu_context*, uint32_t);\n')
PAUSE = '        ctx->lr = 0x000AACE8; func_0009FFF8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
PAUSE_HOOK = PAUSE + '        tb_campaign_pause_update(ctx, ctx->gpr[19]);\n'
OLD_DECLS = DECLS.rsplit('extern "C" void tb_campaign_pause_update', 1)[0]


def patch_campaign_progression(directory):
    sources = {p: p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    matches = [p for p, source in sources.items() if SIGNATURE in source]
    if not matches:
        return
    if len(matches) != 1:
        raise ValueError('Ambiguous Campaign progression update')
    path = matches[0]
    source = sources[path]
    # Extend the validated earlier progression insertion without disturbing it.
    if OLD_DECLS in source and DECLS not in source:
        if source.count(PAUSE)!=1 or any(source.count(a)!=1 for a in (POLL_HOOK, CONTINUE_HOOK, LOAD_HOOK)):
            raise ValueError('Incomplete earlier Campaign progression hooks')
        source=source.replace(OLD_DECLS,DECLS,1).replace(PAUSE,PAUSE_HOOK,1)
    begin = source.index(SIGNATURE)
    end = source.index('\n}\n', begin)
    body = source[begin:end]
    if source.count(INCLUDE) != 1 or any(body.count(a) != 1 for a in (POLL, CONTINUE, LOAD, PAUSE, 'loc_000AB150:\n')):
        raise ValueError('Unexpected Campaign progression instructions')
    if DECLS in source:
        if any(body.count(a) != 1 for a in (POLL_HOOK, CONTINUE_HOOK, LOAD_HOOK, PAUSE_HOOK)):
            raise ValueError('Incomplete Campaign progression hooks')
        if source!=sources[path]: path.write_text(source)
        return
    if any(a in source for a in ('tb_campaign_results_ready', 'tb_campaign_progression_ready')):
        raise ValueError('Incomplete Campaign progression declarations')
    source = source.replace(INCLUDE, INCLUDE + DECLS, 1)
    for before, after in ((POLL, POLL_HOOK), (CONTINUE, CONTINUE_HOOK), (LOAD, LOAD_HOOK), (PAUSE, PAUSE_HOOK)):
        source = source.replace(before, after, 1)
    path.write_text(source)
