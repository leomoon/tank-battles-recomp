"""Execute the locally lifted native codec and constructors, without distributing game code."""
import argparse
from pathlib import Path
import re
import struct
import subprocess

ROOT=Path(__file__).resolve().parents[1]
FUNCTIONS=('00172DC0','00172F60','00173914','00159D68','00173138','001731AC','00159934','0015AABC','00845368','0084535C','0015A4F0','0015B924','0008B070','00013B38','00177F5C','002F44A8','003E30A4','00036340')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--recompiled',required=True,type=Path)
    parser.add_argument('--elf',required=True,type=Path)
    parser.add_argument('--output',required=True,type=Path)
    args=parser.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    found={};preamble=None
    for path in args.recompiled.glob('ppu_recomp_*.cpp'):
        source=path.read_text()
        for name in FUNCTIONS:
            sig=f'void func_{name}(ppu_context* ctx) {{\n'
            if sig not in source:continue
            if name in found:raise ValueError('Duplicate native codec function '+name)
            start=source.index(sig);end=source.index('\n}\n',start)+3;found[name]=source[start:end]
            if preamble is None:preamble=source[:re.search(r'^void func_',source,re.M).start()]
    if set(found)!=set(FUNCTIONS):raise ValueError('Missing native codec functions')
    source=args.output/'native_codec.cpp'
    body=''.join(found[n] for n in FUNCTIONS)
    # Unsupported factory cases trap if reached; the compact-message case runs
    # the real factory, allocator boundary and native initialization sequence.
    provided=set(FUNCTIONS)|{'00012E44','00154508','001AF47C','007A1C54','00795984','00013004','00012FE0','0093D7E4','0001F2E4','00033AB0','00795F48','0017A798'}
    provided.update({'0001EFE0','0001918C','0001F3A0'})
    calls=set(re.findall(r'func_([0-9A-F]+)\(ctx\)',body))-provided
    traps=''.join(f'void func_{n}(ppu_context*) {{ std::abort(); }}\n' for n in sorted(calls))
    source.write_text(preamble+'\n#include <cstdlib>\n#include "campaign_native_input.h"\n#include "campaign_trace.h"\n'+body+traps)
    elf=args.elf.read_bytes();phoff=struct.unpack_from('>Q',elf,32)[0];stride,count=struct.unpack_from('>HH',elf,54)
    segments=[]
    for n in range(count):
        kind,_,offset,base,_,size,_,_=struct.unpack_from('>IIQQQQQQ',elf,phoff+n*stride)
        if kind==1:segments.append((base,offset,size))
    def word(at):
        for base,offset,size in segments:
            if base<=at and at+4<=base+size:return struct.unpack_from('>I',elf,offset+at-base)[0]
        raise ValueError('Unmapped codec constant')
    toc=0xae26e0
    for offset,target in ((0,0x84535c),(12,0x845368),(20,0x159934)):
        if word(word(0xa78a68+offset))!=target:
            raise ValueError('Unexpected native compact-message virtual method')
    offsets={int(v,16) for v in re.findall(r'ctx->gpr\[2\] \+ -0x([0-9A-F]+)',body)}
    values={toc-o:word(toc-o) for o in offsets}
    values.update({toc+offset:word(toc+offset) for offset in (0x64c,0x658,0x65c,0x1840)})
    table=word(toc-0x2680)
    values.update({table+n*4:word(table+n*4) for n in range(26)})
    (args.output/'native_constants.h').write_text('static const unsigned constants[][2]={'+','.join('{'+str(at)+','+str(value)+'}' for at,value in sorted(values.items()))+'};\n')
    exe=args.output/'native_campaign_input'
    subprocess.run(['c++','-std=c++20','-O1','-ffp-contract=off','-fwrapv','-fno-strict-aliasing',
                    '-DPPU_NO_INLINE_LOADS','-DPPU_NO_INLINE_STORES','-DTB_DEVELOPER_DIAGNOSTICS=0',
                    '-I'+str(args.recompiled.resolve()),'-I'+str(ROOT),'-I'+str(args.output.resolve()),
                    '-I'+str(ROOT/'external/ps3recomp/runtime/ppu'),
                    str(source),str(ROOT/'tests/native_campaign_input.cpp'),str(ROOT/'campaign_native_input.cpp'),
                    str(ROOT/'rpcn/campaign_input.cpp'),str(ROOT/'rpcn/campaign_session.cpp'),'-o',str(exe)],check=True)
    subprocess.run([str(exe.resolve())],check=True)


if __name__=='__main__':main()
