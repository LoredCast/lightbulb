#!/usr/bin/env python3
"""Fast direct BL/B caller scan over the RTOS dump."""
import sys, argparse
from pathlib import Path
sys.path.insert(0,'s5ii_os/tools/instruments')
from rtdump_index import RtdumpIndex, DEFAULT_IMAGE, DEFAULT_RANGES
import numpy as np

def scan(idx, targets, kinds=('bl','b')):
    ts=set(targets)
    res={t:[] for t in ts}
    for seg in idx.iter_spans(('program','app')):
        adj=(4-(seg.va_start&3))&3
        off=seg.file_off+adj; n=(seg.length-adj)//4
        if n<=0: continue
        a=np.frombuffer(idx.mm,dtype='<u4',count=n,offset=off)
        pcs=seg.va_start+adj+np.arange(n,dtype=np.int64)*4
        for kind,mask,op in [('bl',0xFC000000,0x94000000),('b',0xFC000000,0x14000000)]:
            if kind not in kinds: continue
            pos=np.nonzero((a & np.uint32(mask))==np.uint32(op))[0]
            if len(pos)==0: continue
            words=a[pos].astype(np.int64)
            imm=words & 0x3FFFFFF
            imm=np.where(imm & 0x2000000, imm-0x4000000, imm)
            tg=pcs[pos]+(imm<<2)
            for i,t in zip(pos.tolist(),tg.tolist()):
                if t in ts:
                    res[t].append((int(pcs[i]),kind,seg.name))
    return res

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('targets',nargs='+',type=lambda s:int(s,0))
    ap.add_argument('--kinds',default='bl,b')
    a=ap.parse_args()
    with RtdumpIndex(DEFAULT_IMAGE,DEFAULT_RANGES) as idx:
        r=scan(idx,a.targets,tuple(a.kinds.split(',')))
    for t in a.targets:
        print(f'== callers of {t:#x} ==')
        for va,k,rng in sorted(r.get(t,[])):
            print(f'  {va:#x} {k} {rng}')
if __name__=='__main__': main()
