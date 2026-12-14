"""Gate negotiated Battle admission before stock compact input is removed."""
from pathlib import Path
INCLUDE='#include "ppu_recomp.h"\n'
ADAPTER='#include "battle_pause_native.h"\n'
NAMES=('00143FF4','008184B8','0080EEE8','00169238','00170F30','0016C59C','0016D6D0','0001F518','0009D704','000BC1C4','000BC1EC','0002E748','001536A0')
SIGNATURES={name:f'void func_{name}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for name in NAMES}
def changes(name):
    if name=='00143FF4':
        anchor='        ctx->lr = 0x0014415C; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(anchor,'        ctx->fpr[1] = tb_battle_pause_menu_delta(uint32_t(ctx->gpr[3]),ctx->fpr[1]);\n'+anchor)]
    if name=='008184B8':return [('loc_008186C8:\n','loc_008186C8:\n        if (tb_battle_pause_start(ctx)) goto loc_008186C0;\n')]
    if name=='0080EEE8':
        anchor='        ctx->lr = 0x0080EF50; func_0014A7E8(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(anchor,anchor+'        if (tb_battle_pause_action(ctx,uint32_t(ctx->gpr[3]))) goto loc_0080EFC0;\n')]
    if name=='00169238':return [(SIGNATURES[name],SIGNATURES[name]+'    if (tb_battle_pause_frame_advance()) return;\n')]
    if name=='00170F30':
        wait=('        ctx->gpr[7] = vm_read8(ctx->gpr[3] + 0x20);\n'
              '        { int64_t a = (int32_t)ctx->gpr[7]; int64_t b = (int64_t)0; uint32_t cr_val = ((a < b) ? 8 : (a > b) ? 4 : 2) | ((ctx->xer >> 31) & 1u); ctx->cr = (ctx->cr & ~(0xFu << 4)) | (cr_val << 4); }\n'
              '        if (((ctx->cr >> 5) & 1)) goto loc_00170F70;\n')
        return [(wait,wait.replace('if (((ctx->cr >> 5) & 1))','if (((ctx->cr >> 5) & 1) && !tb_battle_pause_scheduler_continue(ctx))')),
                ('loc_00171208:\n','loc_00171208:\n        if (!tb_battle_pause_admit(ctx)) goto loc_00170F70;\n')]
    if name=='0016C59C':
        anchor='    if (tb_campaign_native_expand(ctx)) return;\n'
        return [(anchor,anchor+'    if (tb_battle_pause_expand(ctx)) return;\n')]
    if name=='0016D6D0':
        anchor='        TB_CAMPAIGN_TRACE(ctx, 3, ctx->gpr[27]);\n'
        return [(anchor,'        tb_battle_pause_pack(uint32_t(ctx->gpr[27]));\n'+anchor)]
    if name=='0009D704':
        anchor='    tb_campaign_flow_round(ctx);\n'
        return [(anchor,anchor+'    tb_battle_pause_round(ctx);\n')]
    if name=='001536A0':
        anchor='    tb_campaign_network_reset();\n'
        return [(anchor,anchor+'    tb_battle_pause_reset();\n')]
    if name=='0002E748':
        anchor='    tb_campaign_pause_hold(ctx);\n'
        return [(anchor,anchor+'    tb_battle_pause_hold(ctx);\n')]
    if name in ('000BC1C4','000BC1EC'):
        anchor='    if (tb_campaign_pause_open(ctx)) return;\n'
        return [(anchor,anchor+'    if (tb_battle_pause_open(ctx)) return;\n')]
    input_updated='        ctx->lr = 0x0001F608; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n'
    return [(SIGNATURES[name],SIGNATURES[name]+'    tb_battle_pause_poll(ctx);\n'),
            (input_updated,input_updated+'        tb_battle_pause_input(ctx);\n')]
def patch_battle_pause(directory):
    sources={p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    locations={name:[p for p,s in sources.items() if SIGNATURES[name] in s] for name in NAMES}
    if not any(locations.values()):return
    if any(len(paths)!=1 for paths in locations.values()):raise ValueError('Missing or ambiguous Battle pause boundary')
    edits={}
    for name in NAMES:
        p=locations[name][0];s=edits.get(p,sources[p]);a=s.index(SIGNATURES[name]);b=s.index('\n}\n',a)+3;body=s[a:b]
        for before,after in changes(name):
            if body.count(after)==1:continue
            if body.count(before)!=1:raise ValueError('Unexpected native Battle pause instructions: '+name)
            body=body.replace(before,after,1)
        s=s[:a]+body+s[b:]
        if s.count(INCLUDE)!=1:raise ValueError('Missing title include')
        if ADAPTER not in s:s=s.replace(INCLUDE,INCLUDE+ADAPTER,1)
        edits[p]=s
    for p,s in edits.items():
        if s!=sources[p]:p.write_text(s)
