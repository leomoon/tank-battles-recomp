"""Attach Campaign invitations to the original level-selector menu."""
from pathlib import Path

INCLUDE = '#include "ppu_recomp.h"\n'
SIGNATURE = 'void func_000C7984(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
DECLARATION = 'extern "C" int tb_campaign_level_event(ppu_context*);\n'
HOOK = '    if (tb_campaign_level_event(ctx)) return;\n'
ENTER_SIGNATURE = 'void func_000C6B1C(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
ENTER_DECLARATION = 'extern "C" void tb_campaign_level_enter(ppu_context*);\n'
ENTER_HOOK = '    tb_campaign_level_enter(ctx);\n'
LABEL = '        ctx->lr = 0x000C6C4C; func_0001918C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
LABEL_DECLARATION = 'extern "C" void tb_campaign_level_label(ppu_context*);\n'
LABEL_HOOK = '        tb_campaign_level_label(ctx);\n'
JOIN_SIGNATURE = 'void func_000B495C(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
JOIN = '        ctx->lr = 0x000B4C50; func_000C4F50(ctx); DRAIN_TRAMPOLINE(ctx);\n'
JOIN_DECLARATION = 'extern "C" int tb_campaign_join_level(ppu_context*);\n'
JOIN_HOOK = ('        ctx->lr = 0x000B4C50;\n'
             '        if (tb_campaign_join_level(ctx)) func_000C6B1C(ctx);\n'
             '        else func_000C4F50(ctx);\n'
             '        DRAIN_TRAMPOLINE(ctx);\n')
GAMEPLAY_JOIN_HOOK = JOIN_HOOK.replace('func_000C6B1C(ctx)', 'tb_campaign_create_join_menu(ctx)')


def patch_campaign_ui(directory):
    sources = {p: p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    hooks = [(SIGNATURE, DECLARATION, HOOK),
             (ENTER_SIGNATURE, ENTER_DECLARATION, ENTER_HOOK)]
    if not any(sig.split('(ppu_context*')[0] in s for sig, _, _ in hooks for s in sources.values()):
        return  # Game-free fixtures have no Campaign selector.
    edits = dict(sources)
    for signature, declaration, hook in hooks:
        matches = [p for p, s in sources.items() if signature.split('(ppu_context*')[0] in s]
        if len(matches) != 1:
            raise ValueError('Missing or ambiguous Campaign level-selector function')
        path = matches[0]
        source = edits[path]
        if source.count(signature) != 1 or source.count(INCLUDE) != 1:
            raise ValueError('Unexpected Campaign level-selector layout')
        if signature + hook not in source:
            if declaration in source or hook in source:
                raise ValueError('Incomplete Campaign level-selector hook')
            source = source.replace(INCLUDE, INCLUDE + declaration, 1)
            source = source.replace(signature, signature + hook, 1)
        elif source.count(declaration) != 1:
            raise ValueError('Incomplete Campaign level-selector declaration')
        if signature == ENTER_SIGNATURE:
            if source.count(LABEL) != 1:
                raise ValueError('Unexpected Campaign level-selector label layout')
            if LABEL + LABEL_HOOK not in source:
                if LABEL_DECLARATION in source or LABEL_HOOK in source:
                    raise ValueError('Incomplete Campaign level-selector label hook')
                source = source.replace(INCLUDE, INCLUDE + LABEL_DECLARATION, 1)
                source = source.replace(LABEL, LABEL + LABEL_HOOK, 1)
            elif source.count(LABEL_DECLARATION) != 1:
                raise ValueError('Incomplete Campaign level-selector label declaration')
        edits[path] = source
    joins = [p for p, s in sources.items() if JOIN_SIGNATURE in s]
    if len(joins) != 1:
        raise ValueError('Missing or ambiguous Campaign join-menu function')
    path = joins[0]
    source = edits[path]
    if JOIN_HOOK not in source and GAMEPLAY_JOIN_HOOK not in source:
        if source.count(JOIN) != 1 or JOIN_DECLARATION in source:
            raise ValueError('Unexpected Campaign join-menu layout')
        source = source.replace(JOIN, JOIN_HOOK, 1)
        source = source.replace(INCLUDE, INCLUDE + JOIN_DECLARATION, 1)
    elif source.count(JOIN_DECLARATION) != 1:
        raise ValueError('Incomplete Campaign join-menu declaration')
    edits[path] = source
    # Validate every anchor before writing any generated file.
    for path, source in edits.items():
        if source != sources[path]:
            path.write_text(source)
