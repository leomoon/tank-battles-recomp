"""Attach read-only Campaign observations to verified native boundaries."""
from pathlib import Path

INCLUDE='#include "ppu_recomp.h"\n'
TRACE='#include "campaign_trace.h"\n'
# Entry hooks preserve the guest register context; observers never call guest code.
ENTRIES={'0009D704':12,'0016C59C':4,'0007F5AC':7,'00073958':8,
         '0007C3B4':9,'000F015C':11,'00827590':13,'000F3580':22,'000F3454':23,'0003F8E0':26,
         '0005AA50':28,'002F44A8':29}
ANCHORS={
 '00063D4C':[
  ('        ctx->gpr[4] = vm_read32(ctx->gpr[10] + 0x28);\n        ctx->gpr[11] = vm_read32(ctx->gpr[4] + 0x0);\n        vm_write64(ctx->gpr[1] + 0x28, ctx->gpr[2]);\n        ctx->lr = ctx->gpr[11];\n        ctx->gpr[2] = vm_read32(ctx->gpr[4] + 0x4);\n        ctx->ctr = (uint32_t)ctx->lr; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 14, ctx->gpr[30]);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 15, ctx->gpr[30]);\n')],
 '0005F7B0':[
  ('        ctx->lr = 0x0005F83C; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 18, ctx->gpr[3]);\n','')],
 '00044018':[
  ('        ctx->gpr[2] = vm_read32(ctx->gpr[12] + 0x4);\n        ctx->ctr = (uint32_t)ctx->lr; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 16, ctx->gpr[25]);\n','')],
 '000AACD0':[
  ('        ctx->lr = 0x000AB200; func_00063D4C(ctx); DRAIN_TRAMPOLINE(ctx);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 1, ctx->gpr[3]);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 2, ctx->gpr[3]);\n')],
 '00048F30':[
  ('loc_000491C4:\n', '', '        TB_CAMPAIGN_TRACE(ctx, 24, ctx->gpr[31]);\n'),
  ('        ctx->lr = 0x00049018; func_007A1D28(ctx); DRAIN_TRAMPOLINE(ctx);\n','',
   '        TB_CAMPAIGN_TRACE(ctx, 5, ctx->gpr[31]);\n'),
  ('        ctx->lr = 0x00049150; func_007A1D28(ctx); DRAIN_TRAMPOLINE(ctx);\n','',
   '        TB_CAMPAIGN_TRACE(ctx, 6, ctx->gpr[31]);\n')],
 '0016D6D0':[
  ('        ctx->lr = 0x0016D788; func_0015B924(ctx); DRAIN_TRAMPOLINE(ctx);\n',
   '        TB_CAMPAIGN_TRACE(ctx, 3, ctx->gpr[27]);\n','')],
}


def patch_trace(directory):
    sources={p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    names=set(ENTRIES)|set(ANCHORS)
    signatures={n:f'void func_{n}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for n in names}
    present={n:[p for p,s in sources.items() if signatures[n] in s] for n in names}
    if not any(present.values()):return
    if any(len(paths)!=1 for paths in present.values()):
        raise ValueError('Missing or ambiguous Campaign observation boundary')
    edits={}
    for name in sorted(names):
        path=present[name][0];source=edits.get(path,sources[path]);sig=signatures[name]
        a=source.index(sig);b=source.index('\n}\n',a)+3;body=source[a:b]
        changes=list(ANCHORS.get(name,[]))
        if name in ENTRIES:
            obj='ctx->gpr[4]' if name=='0016C59C' else 'ctx->gpr[3]'
            changes.append((sig,'',f'    TB_CAMPAIGN_TRACE(ctx, {ENTRIES[name]}, {obj});\n'))
        for original,before,after in changes:
            replacement=before+original+after
            if body.count(replacement)==1:continue
            if name=='0016C59C' and original==sig and any(body.startswith(sig+'    if (tb_campaign_native_expand(ctx)) return;\n'+hook+after) for hook in ('','    if (tb_battle_pause_expand(ctx)) return;\n')):continue
            if name=='0009D704' and original==sig and any(body.startswith(sig+'    tb_campaign_flow_round(ctx);\n'+hook+after) for hook in ('','    tb_battle_pause_round(ctx);\n')):continue
            if name=='0016D6D0' and body.count(before+'        tb_campaign_native_finalize(ctx->gpr[27]);\n'+original+after)==1:continue
            if body.count(original)!=1 or before and before in body or after and after in body:
                raise ValueError('Unexpected Campaign observation instructions: '+name)
            body=body.replace(original,replacement,1)
        source=source[:a]+body+source[b:]
        if source.count(INCLUDE)!=1:raise ValueError('Missing native include')
        if TRACE not in source:source=source.replace(INCLUDE,INCLUDE+TRACE,1)
        edits[path]=source
    for p,s in edits.items():
        if s!=sources[p]:p.write_text(s)
