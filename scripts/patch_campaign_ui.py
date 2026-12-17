"""Connect Campaign level-select invitations to the native room/menu lifecycle."""
from pathlib import Path

INCLUDE='#include "ppu_recomp.h"\n'
ADAPTER='#include "campaign_ui_native.h"\n'
NAMES=('000C7984','000C6B1C','000B495C','000981F4','00812358','000D6C4C',
       '000BC1C4','000BC1EC','0002E748','000AACD0','0009D704','001536A0')
SIGNATURES={name:f'void func_{name}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for name in NAMES}
JOIN='        ctx->lr = 0x000B4C50; func_000C4F50(ctx); DRAIN_TRAMPOLINE(ctx);\n'
START='        ctx->lr = 0x000C80C8; func_000D5F34(ctx); DRAIN_TRAMPOLINE(ctx);\n'


def changes(name):
    if name=='001536A0':
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_network_reset();\n')]
    if name in ('000BC1C4','000BC1EC'):
        return [(SIGNATURES[name],SIGNATURES[name]+'    if (tb_campaign_pause_open(ctx)) return;\n')]
    if name=='0002E748':
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_pause_hold(ctx);\n')]
    if name=='000AACD0':
        boundary='        ctx->lr = 0x000AACE8; func_0009FFF8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        briefing='        ctx->lr = 0x000AB690; func_0002E748(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        dismiss=('        ctx->gpr[18] = ctx->gpr[1] + (int64_t)(0x188);\n'
                 '        ctx->lr = 0x000AB710; func_00126FF0(ctx); DRAIN_TRAMPOLINE(ctx);\n')
        results='        ctx->lr = 0x000AC198; func_0002E748(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        advance='        ctx->lr = 0x000AC268; func_0001EFE0(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        increment='loc_000AC6E0:\n'
        first_close='loc_000ACA38:\n'
        close=('        ctx->gpr[31] = ctx->gpr[1] + (int64_t)(0x2F4);\n'
               '        ctx->lr = 0x000AC414; func_00126FF0(ctx); DRAIN_TRAMPOLINE(ctx);\n')
        close_animation=('loc_000AC454:\n'
                         '        ctx->gpr[21] = ctx->gpr[1] + (int64_t)(0x24C);\n'
                         '        ctx->gpr[4] = vm_read32(ctx->gpr[2] + -0x48C4);\n')
        return [(boundary,'        tb_campaign_pause_poll(ctx);\n        tb_campaign_flow_poll(ctx);\n'+boundary),
                (briefing,briefing+'        if (tb_campaign_briefing_gate(ctx,0)) goto tb_shared_briefing_release;\n'),
                (dismiss,'        if (!tb_campaign_briefing_gate(ctx,1)) goto loc_000AB150;\ntb_shared_briefing_release:\n'+dismiss),
                (results,results+'        tb_campaign_results_gate(ctx,0);\n        if (tb_campaign_results_dismiss(ctx,0)) goto tb_shared_result_close;\n'),
                (close,'        if (!tb_campaign_results_dismiss(ctx,1)) goto loc_000AB150;\ntb_shared_result_close:\n'+close),
                # The shared barrier bypasses the chapter-summary page. Its
                # mission-results close must use TransitionOut, not the native
                # summary branch's TransitionOut2 with unpopulated score labels.
                (close_animation,close_animation.replace('+ -0x48C4',
                    '+ (tb_campaign_shared_flow() ? -0x48C0 : -0x48C4)')),
                (first_close,first_close+'        if (tb_campaign_shared_flow()) { tb_campaign_results_dismiss(ctx,1); goto loc_000AB150; }\n'),
                (advance,'        if (!tb_campaign_results_gate(ctx,1)) goto loc_000AB150;\ntb_shared_result_release:\n'+advance),
                (increment,increment+'        if (tb_campaign_shared_flow()) { if (tb_campaign_results_continue(ctx)) goto loc_000AB150; goto loc_000AC278; }\n')]
    if name=='0009D704':
        content='        ctx->lr = 0x0009D8E0; func_007C8DE8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        frame='        ctx->lr = 0x0009D9B8; func_007C8DE8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(SIGNATURES[name],SIGNATURES[name]+'    tb_campaign_flow_round(ctx);\n'),
                (content,'        ctx->lr = 0x0009D8E0; if (!tb_campaign_briefing_copy(ctx,0)) func_007C8DE8(ctx); DRAIN_TRAMPOLINE(ctx);\n'),
                (frame,'        ctx->lr = 0x0009D9B8; if (!tb_campaign_briefing_copy(ctx,1)) func_007C8DE8(ctx); DRAIN_TRAMPOLINE(ctx);\n')]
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
        local='        ctx->lr = 0x000B4ADC; func_000C6B1C(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(JOIN,'        ctx->lr = 0x000B4C50;\n        if (!tb_campaign_join_selector(ctx)) func_000C4F50(ctx);\n        DRAIN_TRAMPOLINE(ctx);\n'),
                (local,'        ctx->lr = 0x000B4ADC;\n        if (!tb_campaign_join_selector(ctx)) func_000C6B1C(ctx);\n        DRAIN_TRAMPOLINE(ctx);\n')]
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
        if name=='000AACD0':
            body=body.replace('        if (tb_campaign_results_gate(ctx,0)) goto tb_shared_result_release;\n','')
            body=body.replace('        if (tb_campaign_shared_flow()) goto loc_000AC278;\n','')
        if name=='000AACD0' and 'tb_campaign_flow_poll(ctx);' not in body:
            body=body.replace('        tb_campaign_pause_poll(ctx);\n','')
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
