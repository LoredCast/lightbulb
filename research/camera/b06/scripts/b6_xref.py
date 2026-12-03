#!/usr/bin/env python3
"""Find code/data xrefs to a VA and disassemble around code hits."""
import argparse, json, sys
from pathlib import Path
sys.path.insert(0,'s5ii_os/tools/instruments')
from rtdump_index import RtdumpIndex, DEFAULT_IMAGE, DEFAULT_RANGES
from rtdump_xrefs import find_adrp_xrefs
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

def disasm(idx, va, before=0x100, after=0x180):
    lo=max(0,va-before); data=idx.read_va(lo, before+after)
    md=Cs(CS_ARCH_ARM64,CS_MODE_ARM)
    out=[]
    for ins in md.disasm(data,lo):
        mark='>>' if ins.address==va else '  '
        out.append(f'{mark} {ins.address:09x}: {ins.bytes.hex():8s} {ins.mnemonic:8s} {ins.op_str}')
    return '\n'.join(out)

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('va',type=lambda s:int(s,0))
    ap.add_argument('--ctx',type=lambda s:int(s,0),default=0x100)
    ap.add_argument('--json',action='store_true')
    a=ap.parse_args()
    with RtdumpIndex(DEFAULT_IMAGE,DEFAULT_RANGES) as idx:
        ptrs=idx.find_ptr64(a.va,a.va,ranges=('program','app','bss','heap'))
        adrps=find_adrp_xrefs(idx,a.va&~0xfff,(a.va&~0xfff)+0xfff)
        exact=[h for h in adrps if any(int(r['target_va'],16)==a.va for r in h['resolved'])]
        if a.json:
            print(json.dumps({'va':hex(a.va),'ptr64':[{'va':hex(v),'off':hex(o),'range':r} for o,v,r,t in ptrs],
                              'adrp':exact},indent=2)); return
        print(f'== xrefs to {a.va:#x} ==')
        for o,v,r,t in ptrs: print(f'ptr64 @ {v:#x} ({r}, off {o:#x})')
        for h in exact:
            print(f"adrp {h['adrp_va']} page={h['page']} reg={h['reg']} resolved={h['resolved']}")
            for r in h['resolved']:
                if int(r['target_va'],16)==a.va:
                    print(disasm(idx,int(r['insn_va'],16),a.ctx,0x40)); print()

if __name__=='__main__': main()
