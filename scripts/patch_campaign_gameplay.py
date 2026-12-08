"""Attach negotiated Campaign readiness and gameplay to original title paths."""
from pathlib import Path
from patch_campaign_ui import INCLUDE, JOIN_HOOK

MATCH = 'void func_000981F4(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
MATCH_DECL = 'extern "C" void tb_campaign_match_enter(ppu_context*);\n'
MATCH_HOOK = '    tb_campaign_match_enter(ctx);\n'
MATCH_ANCHORS = (
    '        ctx->lr = 0x0009823C; func_0001EFE0(ctx); DRAIN_TRAMPOLINE(ctx);\n',
    '        vm_write32(ctx->gpr[30] + 0xA4, ctx->gpr[5]);\n',
)
HOST = '        ctx->lr = 0x000B4ADC; func_000C6B1C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
HOST_HOOK = ('        ctx->lr = 0x000B4ADC;\n'
             '        if (tb_campaign_has_room()) tb_campaign_create_join_menu(ctx);\n'
             '        else func_000C6B1C(ctx);\n'
             '        DRAIN_TRAMPOLINE(ctx);\n')
HOST_DECL = 'extern "C" int tb_campaign_has_room();\n'
CREATE_DECL = 'extern "C" void tb_campaign_create_join_menu(ppu_context*);\n'
CREATE_HOOK = JOIN_HOOK.replace('func_000C6B1C(ctx)', 'tb_campaign_create_join_menu(ctx)')

START = '        ctx->lr = 0x000C80C8; func_000D5F34(ctx); DRAIN_TRAMPOLINE(ctx);\n'
START_HOOK = START.replace('func_000D5F34', 'tb_campaign_start_or_solo')
START_DECL = 'extern "C" void tb_campaign_start_or_solo(ppu_context*);\n'
DESTROY = 'void func_0014E120(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
DESTROY_DECL = 'extern "C" void tb_campaign_widget_destroy(ppu_context*);\n'
DESTROY_HOOK = '    tb_campaign_widget_destroy(ctx);\n'
DESTROY_ANCHOR = '        ctx->gpr[23] = ctx->gpr[3] + (int64_t)(0x24);\n'
CONTROLLER = 'void func_00048F30(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
CONTROLLER_DECL = 'extern "C" void tb_campaign_controller_update(ppu_context*);\n'
CONTROLLER_HOOK = '    tb_campaign_controller_update(ctx);\n'
CONTROLLER_ANCHOR = '        ctx->lr = 0x000494B4; func_001551EC(ctx); DRAIN_TRAMPOLINE(ctx);\n'
ROUND = 'void func_0009D704(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
ROUND_HOOK = '    tb_campaign_round_enter(ctx);\n'
ROUND_DECL = 'extern "C" void tb_campaign_round_enter(ppu_context*);\n'
ROUND_ANCHOR = '        ctx->lr = 0x0009D794; func_0001918C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
ROUND_BRIEFING = ('loc_0009D9BC:\n'
                  '        ctx->gpr[0] = vm_read32(ctx->gpr[1] + 0x11C);\n')
ROUND_BRIEFING_HOOK = ROUND_BRIEFING + '        if (tb_campaign_has_room()) goto loc_0009E1E8;\n'
BRIEFING_SOURCE = '        ctx->lr = 0x0009D9B8; func_007C8DE8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
BRIEFING_SOURCE_HOOK = '        tb_campaign_briefing_source(ctx);\n' + BRIEFING_SOURCE
BRIEFING_SOURCE_DECL = 'extern "C" void tb_campaign_briefing_source(ppu_context*);\n'
BRIEFING_CONTENT = '        ctx->lr = 0x0009D8E0; func_007C8DE8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
BRIEFING_CONTENT_HOOK = '        tb_campaign_briefing_content_source(ctx);\n' + BRIEFING_CONTENT
BRIEFING_CONTENT_DECL = 'extern "C" void tb_campaign_briefing_content_source(ppu_context*);\n'
UPDATE = 'void func_000AAC5C(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
UPDATE_DECL = 'extern "C" void tb_campaign_attempt_update(ppu_context*);\n'
UPDATE_HOOK = '    tb_campaign_attempt_update(ctx);\n'
UPDATE_ANCHOR = '        ctx->gpr[19] = ppc_rldicl(ctx->gpr[3], 0, 32);\n'
FINISH = '        ctx->lr = 0x000A8A10; func_0009CE9C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
FINISH_HOOK = '        if (!tb_campaign_finish_ready(ctx)) goto loc_000A84F4;\n' + FINISH
FINISH_DECL = 'extern "C" int tb_campaign_finish_ready(ppu_context*);\n'
BRIEFING_POLL = '        ctx->lr = 0x000AB690; func_0002E748(ctx); DRAIN_TRAMPOLINE(ctx);\n'
BRIEFING_POLL_HOOK = BRIEFING_POLL + '        if (tb_campaign_briefing_ready(ctx, 0)) goto tb_campaign_dismiss_briefing;\n'
BRIEFING_CONFIRM = '        ctx->lr = 0x000AB710; func_00126FF0(ctx); DRAIN_TRAMPOLINE(ctx);\n'
BRIEFING_INPUT = '        ctx->gpr[18] = ctx->gpr[1] + (int64_t)(0x188);\n' + BRIEFING_CONFIRM
BRIEFING_INPUT_HOOK = ('        if (!tb_campaign_briefing_ready(ctx, 1)) goto loc_000AB150;\n'
                       'tb_campaign_dismiss_briefing:\n') + BRIEFING_INPUT
BRIEFING_DECL = 'extern "C" int tb_campaign_briefing_ready(ppu_context*, int);\n'

EXIT = 'void func_0009C258(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
EXIT_HOOK = '    tb_campaign_intentional_exit(ctx);\n'
EXIT_DECL = 'extern "C" void tb_campaign_intentional_exit(ppu_context*);\n'
EXIT_ANCHOR = '        ctx->lr = 0x0009C340; func_001536A0(ctx); DRAIN_TRAMPOLINE(ctx);\n'


def patch_campaign_gameplay(directory):
    sources = {p: p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    if not any(MATCH.split('(ppu_context*')[0] in s for s in sources.values()):
        return
    edits = dict(sources)
    matches = [p for p, s in sources.items() if MATCH in s]
    joins = [p for p, s in sources.items() if JOIN_HOOK in s or CREATE_HOOK in s]
    if len(matches) != 1 or len(joins) != 1:
        raise ValueError('Missing or ambiguous Campaign gameplay anchors')
    path = matches[0]
    source = edits[path]
    if source.count(MATCH) != 1 or source.count(INCLUDE) != 1:
        raise ValueError('Unexpected Campaign match-entry layout')
    start = source.index(MATCH)
    end = source.index('\n}\n', start)
    body = source[start:end]
    if any(body.count(anchor) != 1 for anchor in MATCH_ANCHORS):
        raise ValueError('Unexpected Campaign match-entry instructions')
    if MATCH + MATCH_HOOK not in source:
        if MATCH_DECL in source or MATCH_HOOK in source:
            raise ValueError('Incomplete Campaign match-entry hook')
        source = source.replace(INCLUDE, INCLUDE + MATCH_DECL, 1)
        source = source.replace(MATCH, MATCH + MATCH_HOOK, 1)
    elif source.count(MATCH_DECL) != 1:
        raise ValueError('Incomplete Campaign match-entry declaration')
    edits[path] = source
    path = joins[0]
    source = edits[path]
    if CREATE_HOOK not in source:
        if source.count(JOIN_HOOK) != 1 or CREATE_DECL in source:
            raise ValueError('Unexpected Campaign guest readiness layout')
        source = source.replace(JOIN_HOOK, CREATE_HOOK, 1)
        source = source.replace(INCLUDE, INCLUDE + CREATE_DECL, 1)
    elif source.count(CREATE_DECL) != 1:
        raise ValueError('Incomplete Campaign guest readiness declaration')
    if HOST_HOOK not in source:
        if source.count(HOST) != 1 or HOST_DECL in source:
            raise ValueError('Unexpected Campaign host readiness layout')
        source = source.replace(HOST, HOST_HOOK, 1)
        source = source.replace(INCLUDE, INCLUDE + HOST_DECL, 1)
    elif source.count(HOST_DECL) != 1:
        raise ValueError('Incomplete Campaign host readiness declaration')
    edits[path] = source
    starters = [p for p, source in edits.items() if START in source or START_HOOK in source]
    if len(starters) != 1:
        raise ValueError('Missing or ambiguous Campaign Start action')
    path = starters[0]
    source = edits[path]
    if START_HOOK not in source:
        if source.count(START) != 1 or START_DECL in source:
            raise ValueError('Unexpected Campaign Start action layout')
        source = source.replace(INCLUDE, INCLUDE + START_DECL, 1)
        source = source.replace(START, START_HOOK, 1)
    elif source.count(START_DECL) != 1:
        raise ValueError('Incomplete Campaign Start action declaration')
    edits[path] = source
    destructors = [p for p, source in sources.items() if DESTROY in source]
    if len(destructors) != 1:
        raise ValueError('Missing or ambiguous Campaign selector lifetime anchor')
    path = destructors[0]
    source = edits[path]
    begin = source.index(DESTROY)
    end = source.index('\n}\n', begin)
    if source[begin:end].count(DESTROY_ANCHOR) != 1:
        raise ValueError('Unexpected Campaign selector destructor layout')
    if DESTROY + DESTROY_HOOK not in source:
        if DESTROY_DECL in source or DESTROY_HOOK in source:
            raise ValueError('Incomplete Campaign selector lifetime hook')
        source = source.replace(INCLUDE, INCLUDE + DESTROY_DECL, 1)
        source = source.replace(DESTROY, DESTROY + DESTROY_HOOK, 1)
    elif source.count(DESTROY_DECL) != 1:
        raise ValueError('Incomplete Campaign selector lifetime declaration')
    edits[path] = source
    controllers = [p for p, source in sources.items() if CONTROLLER in source]
    if len(controllers) != 1:
        raise ValueError('Missing or ambiguous Campaign controller update')
    path = controllers[0]
    source = edits[path]
    begin = source.index(CONTROLLER)
    end = source.index('\n}\n', begin)
    if source[begin:end].count(CONTROLLER_ANCHOR) != 1:
        raise ValueError('Unexpected Campaign controller ownership instructions')
    if CONTROLLER + CONTROLLER_HOOK not in source:
        if CONTROLLER_DECL in source or CONTROLLER_HOOK in source:
            raise ValueError('Incomplete Campaign controller ownership hook')
        source = source.replace(INCLUDE, INCLUDE + CONTROLLER_DECL, 1)
        source = source.replace(CONTROLLER, CONTROLLER + CONTROLLER_HOOK, 1)
    elif source.count(CONTROLLER_DECL) != 1:
        raise ValueError('Incomplete Campaign controller ownership declaration')
    edits[path] = source
    rounds = [p for p, source in sources.items() if ROUND in source]
    finishers = [p for p, source in sources.items() if FINISH in source]
    if len(rounds)!=1 or len(finishers)!=1:
        raise ValueError('Missing or ambiguous Campaign outcome anchors')
    path = rounds[0]
    source = edits[path]
    begin=source.index(ROUND)
    end=source.index('\n}\n',begin)
    if source[begin:end].count(ROUND_ANCHOR)!=1:
        raise ValueError('Unexpected Campaign round-entry instructions')
    if ROUND + ROUND_HOOK not in source:
        if ROUND_DECL in source or ROUND_HOOK in source:
            raise ValueError('Incomplete Campaign round generation hook')
        source=source.replace(INCLUDE,INCLUDE+ROUND_DECL,1).replace(ROUND,ROUND+ROUND_HOOK,1)
    elif source.count(ROUND_DECL)!=1:
        raise ValueError('Incomplete Campaign round declaration')
    # Some native missions have no extra briefing text and skip the entire
    # instructions panel. Online co-op always enters that original panel so
    # every new mission waits at the shared briefing/countdown barrier.
    begin=source.index(ROUND);end=source.index('\n}\n',begin)
    if source[begin:end].count(ROUND_BRIEFING)!=1 or source[begin:end].count('loc_0009E1E8:\n')!=1:
        raise ValueError('Unexpected Campaign per-mission briefing instructions')
    if ROUND_BRIEFING_HOOK not in source:
        source=source.replace(ROUND_BRIEFING,ROUND_BRIEFING_HOOK,1)
    if HOST_DECL not in source:
        source=source.replace(INCLUDE,INCLUDE+HOST_DECL,1)
    if source.count(BRIEFING_SOURCE)!=1:
        raise ValueError('Unexpected Campaign briefing sprite source')
    if BRIEFING_SOURCE_HOOK not in source:
        if BRIEFING_SOURCE_DECL in source:
            raise ValueError('Incomplete Campaign briefing source hook')
        source=source.replace(INCLUDE,INCLUDE+BRIEFING_SOURCE_DECL,1)
        source=source.replace(BRIEFING_SOURCE,BRIEFING_SOURCE_HOOK,1)
    elif source.count(BRIEFING_SOURCE_DECL)!=1:
        raise ValueError('Incomplete Campaign briefing source declaration')
    if source.count(BRIEFING_CONTENT)!=1:
        raise ValueError('Unexpected Campaign briefing content source')
    if BRIEFING_CONTENT_HOOK not in source:
        if BRIEFING_CONTENT_DECL in source:
            raise ValueError('Incomplete Campaign briefing content hook')
        source=source.replace(INCLUDE,INCLUDE+BRIEFING_CONTENT_DECL,1)
        source=source.replace(BRIEFING_CONTENT,BRIEFING_CONTENT_HOOK,1)
    elif source.count(BRIEFING_CONTENT_DECL)!=1:
        raise ValueError('Incomplete Campaign briefing content declaration')
    edits[path]=source
    updates=[p for p, source in edits.items() if UPDATE in source]
    if len(updates)!=1:
        raise ValueError('Missing or ambiguous Campaign attempt update')
    path=updates[0]
    source=edits[path]
    begin=source.index(UPDATE)
    end=source.index('\n}\n',begin)
    if source[begin:end].count(UPDATE_ANCHOR)!=1:
        raise ValueError('Unexpected Campaign attempt update instructions')
    if UPDATE+UPDATE_HOOK not in source:
        if UPDATE_DECL in source or UPDATE_HOOK in source:
            raise ValueError('Incomplete Campaign attempt update hook')
        source=source.replace(INCLUDE,INCLUDE+UPDATE_DECL,1).replace(UPDATE,UPDATE+UPDATE_HOOK,1)
    elif source.count(UPDATE_DECL)!=1:
        raise ValueError('Incomplete Campaign attempt update declaration')
    edits[path]=source
    path=finishers[0]
    source=edits[path]
    if source.count(FINISH)!=1 or source.count('loc_000A84F4:\n')!=1:
        raise ValueError('Unexpected Campaign completion instructions')
    if FINISH_HOOK not in source:
        if FINISH_DECL in source:
            raise ValueError('Incomplete Campaign completion hook')
        source=source.replace(INCLUDE,INCLUDE+FINISH_DECL,1).replace(FINISH,FINISH_HOOK,1)
    elif source.count(FINISH_DECL)!=1:
        raise ValueError('Incomplete Campaign completion declaration')
    edits[path]=source
    briefings=[p for p, source in edits.items() if BRIEFING_POLL in source]
    if len(briefings)!=1:
        raise ValueError('Missing or ambiguous Campaign briefing transition')
    path=briefings[0]
    source=edits[path]
    if source.count(BRIEFING_POLL)!=1 or source.count(BRIEFING_INPUT)!=1 or source.count('loc_000AB150:\n')!=1:
        raise ValueError('Unexpected Campaign briefing instructions')
    if BRIEFING_POLL_HOOK not in source:
        if BRIEFING_DECL in source or BRIEFING_INPUT_HOOK in source:
            raise ValueError('Incomplete Campaign shared briefing hook')
        source=source.replace(INCLUDE,INCLUDE+BRIEFING_DECL,1)
        source=source.replace(BRIEFING_POLL,BRIEFING_POLL_HOOK,1).replace(BRIEFING_INPUT,BRIEFING_INPUT_HOOK,1)
    elif source.count(BRIEFING_DECL)!=1 or source.count(BRIEFING_INPUT_HOOK)!=1:
        raise ValueError('Incomplete Campaign shared briefing declaration')
    edits[path]=source
    exits=[p for p, source in edits.items() if EXIT in source]
    if len(exits)!=1:
        raise ValueError('Missing or ambiguous Campaign native exit')
    path=exits[0];source=edits[path]
    begin=source.index(EXIT);end=source.index('\n}\n',begin)
    if source[begin:end].count(EXIT_ANCHOR)!=1:
        raise ValueError('Unexpected Campaign native exit cleanup')
    if EXIT+EXIT_HOOK not in source:
        if EXIT_DECL in source or EXIT_HOOK in source:
            raise ValueError('Incomplete Campaign native exit hook')
        source=source.replace(INCLUDE,INCLUDE+EXIT_DECL,1).replace(EXIT,EXIT+EXIT_HOOK,1)
    elif source.count(EXIT_DECL)!=1:
        raise ValueError('Incomplete Campaign native exit declaration')
    edits[path]=source
    for path, source in edits.items():
        if source != sources[path]:
            path.write_text(source)
