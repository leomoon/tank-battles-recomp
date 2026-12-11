"""Connect Campaign level-select invitations to the native room/menu lifecycle."""
from pathlib import Path

INCLUDE='#include "ppu_recomp.h"\n'
ADAPTER='#include "campaign_ui_native.h"\n'
NAMES=('000C7984','000C6B1C','000B495C','000981F4','00812358','000D6C4C')
SIGNATURES={name:f'void func_{name}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for name in NAMES}
JOIN='        ctx->lr = 0x000B4C50; func_000C4F50(ctx); DRAIN_TRAMPOLINE(ctx);\n'
START='        ctx->lr = 0x000C80C8; func_000D5F34(ctx); DRAIN_TRAMPOLINE(ctx);\n'


def changes(name):
    if name=='000D6C4C':
        return [(SIGNATURES[name],SIGNATURES[name]+'    if (tb_campaign_level_input(ctx)) return;\n')]
    if name=='00812358':
        provider=('        ctx->lr = 0x008123C0; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n'
                  '        ctx->gpr[2] = 0x00AE26E0ULL; /*TOCFIX ld r2,N(r1)*/\n')
        return [(provider,provider+'        ctx->gpr[3] = tb_campaign_selection_player(uint32_t(ctx->gpr[3]));\n')]
    if name=='000C6B1C':
        label='        ctx->lr = 0x000C6C4C; func_0001918C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_selector_construct();\n'),
                (label,label+'        tb_campaign_selector_label(ctx);\n')]
    if name=='000C7984':
        return [(SIGNATURES[name],SIGNATURES[name]+'    if (tb_campaign_selector_event(ctx)) return;\n'),
                (START,'        ctx->lr = 0x000C80C8;\n        if (!tb_campaign_start_selection(ctx)) { ctx->gpr[0] = 0; goto loc_000C7AD0; }\n        DRAIN_TRAMPOLINE(ctx);\n')]
    if name=='000B495C':
        return [(JOIN,'        ctx->lr = 0x000B4C50;\n        if (!tb_campaign_join_selector(ctx)) func_000C4F50(ctx);\n        DRAIN_TRAMPOLINE(ctx);\n')]
    hook='tb_campaign_match_enter(ctx);'
    return [(SIGNATURES[name],SIGNATURES[name]+'    '+hook+'\n')]


def patch_ui(directory):
    sources={p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    locations={name:[p for p,s in sources.items() if SIGNATURES[name] in s] for name in NAMES}
    if not any(locations.values()):return
    if any(len(paths)!=1 for paths in locations.values()):raise ValueError('Missing or ambiguous Campaign UI boundary')
    edits={}
    for name in NAMES:
        path=locations[name][0];source=edits.get(path,sources[path]);start=source.index(SIGNATURES[name]);end=source.index('\n}\n',start)+3
        body=source[start:end]
        for before,after in changes(name):
            if body.count(after)==1:continue
            if body.count(before)!=1:raise ValueError('Unexpected native Campaign UI instructions: '+name)
            body=body.replace(before,after,1)
        source=source[:start]+body+source[end:]
        if source.count(INCLUDE)!=1:raise ValueError('Missing title include')
        if ADAPTER not in source:source=source.replace(INCLUDE,INCLUDE+ADAPTER,1)
        edits[path]=source
    for path,source in edits.items():
        if source!=sources[path]:path.write_text(source)
