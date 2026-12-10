"""Extend the native Battle compact input frame for negotiated Campaign peers."""
from pathlib import Path

INCLUDE = '#include "ppu_recomp.h"\n'
DECLS = ('extern "C" unsigned tb_campaign_compact_slots(uint32_t);\n'
         'extern "C" unsigned tb_campaign_compact_payload(uint32_t);\n'
         'extern "C" void tb_campaign_compact_init(uint32_t);\n'
         'extern "C" int tb_campaign_compact_expand(ppu_context*);\n'
         'extern "C" int tb_campaign_compact_reject(ppu_context*);\n'
         'extern "C" int tb_campaign_compact_load(ppu_context*);\n'
         'extern "C" void tb_campaign_compact_finalize(uint32_t);\n')
FUNCTIONS = ('0016D6D0','0015A4F0','00173138','001731AC','0016C59C','00845368','00162028','00159934')
SIGNATURES = {name: f'void func_{name}(ppu_context* ctx) {{\n    PPU_MM_SNAP\n' for name in FUNCTIONS}
ALLOC = '        ctx->gpr[3] = (int64_t)(int32_t)(0x50);\n'
FACTORY_ALLOC = ('loc_0015A734:\n'+ALLOC+
                 '        ctx->lr = 0x0015A73C; func_00012E44(ctx); DRAIN_TRAMPOLINE(ctx);\n')
PACK_BOUND = 'int64_t b = (int64_t)3;'
CLEAR = '        ctx->lr = 0x0016D788; func_0015B924(ctx); DRAIN_TRAMPOLINE(ctx);\n'
INIT_CALLS = {'00173138':'0017318C','001731AC':'00173200'}
INIT_MEMSET = '        ctx->gpr[5] = (int64_t)(int32_t)(0x20);\n'
SIZE = '        ctx->gpr[3] = (int64_t)(int32_t)(0x24);\n'


def substitutions(name):
    if name=='0016D6D0':
        return [(ALLOC,ALLOC.replace('0x50','0xC0')),
                (PACK_BOUND,'int64_t b = tb_campaign_compact_slots(ctx->gpr[27])-1;'),
                (CLEAR,'        tb_campaign_compact_finalize(ctx->gpr[27]);\n'+CLEAR)]
    if name=='0015A4F0':
        return [(FACTORY_ALLOC,FACTORY_ALLOC.replace('0x50','0xC0'))]
    if name in INIT_CALLS:
        address=INIT_CALLS[name]
        anchor=f'        ctx->lr = 0x{address}; func_007A1C54(ctx); DRAIN_TRAMPOLINE(ctx);\n'
        return [(anchor,anchor+'        tb_campaign_compact_init(ctx->gpr[28]);\n')]
    if name=='00845368':
        return [(SIZE,'        ctx->gpr[3] = tb_campaign_compact_payload(ctx->gpr[3]);\n')]
    if name=='00159934':
        return [(SIGNATURES[name],SIGNATURES[name]+'    if (tb_campaign_compact_load(ctx)) return;\n')]
    hook='    if (tb_campaign_compact_expand(ctx)) return;\n' if name=='0016C59C' else '    if (tb_campaign_compact_reject(ctx)) return;\n'
    return [(SIGNATURES[name],SIGNATURES[name]+hook)]


def patch_campaign_ai(directory):
    sources={p:p.read_text() for p in Path(directory).glob('ppu_recomp_*.cpp')}
    present={n:[p for p,s in sources.items() if SIGNATURES[n] in s] for n in FUNCTIONS}
    if not any(present.values()):return
    if any(len(paths)!=1 for paths in present.values()):
        raise ValueError('Missing or ambiguous native compact input functions')
    edits={}
    for name in FUNCTIONS:
        path=present[name][0];source=edits.get(path,sources[path])
        if any(probe in source for probe in ('tb_campaign_raw_input_probe','tb_campaign_raw_receive_probe')):
            raise ValueError('Retired raw-input prototype still present')
        begin=source.index(SIGNATURES[name]);end=source.index('\n}\n',begin)+2
        body=source[begin:end]
        # Migrate the earlier bounded discard observer; this point now follows
        # successful packing of all sixteen slots and must not claim a discard.
        body=body.replace('        tb_campaign_ai_pack_trace(ctx);\n','')
        for before,after in substitutions(name):
            if body.count(after)==1:continue
            if body.count(before)!=1:
                raise ValueError('Unexpected native compact input layout: '+name)
            body=body.replace(before,after,1)
        source=source[:begin]+body+source[end:]
        if source.count(INCLUDE)!=1:raise ValueError('Missing compact input include')
        if DECLS not in source:
            if 'extern "C" unsigned tb_campaign_compact_slots' in source:
                raise ValueError('Incomplete compact input declarations')
            source=source.replace(INCLUDE,INCLUDE+DECLS,1)
        edits[path]=source
    # Validate every affected function before writing any file.
    for path,source in edits.items():
        if source!=sources[path]:path.write_text(source)
