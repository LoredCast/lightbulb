#!/usr/bin/env python3
"""Read-only probe of the S5 II SFW video-frame buffer context array."""
import argparse, struct, sys, time
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[4]))
from s5ii_usb_check import S5IIReadOnly

BASE=0x1_116944A8
STRIDE=0x1160

def rd16(cam, va):
    idx=(va-0x1_0000_0000)//2
    rcls,rbuf,ok=cam.xfer(0x08,0x75,struct.pack('<I',idx))
    if not ok or len(rbuf)<6 or rbuf[3]!=0x36:
        raise RuntimeError(f'bad 0x75 at {va:#x}: {rbuf.hex()}')
    return int.from_bytes(rbuf[4:6],'little')

def rd(cam, va, n):
    return bytes(rd16(cam,va+i) & 0xff if i%2==0 else (rd16(cam,va+i-1)>>8)&0xff for i in range(n))

def rd32(cam, va):
    b=rd(cam,va,4); return int.from_bytes(b,'little')

def rd64(cam, va):
    b=rd(cam,va,8); return int.from_bytes(b,'little')

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--ids',default='0-32')
    a=ap.parse_args()
    lo,hi=a.ids.split('-'); lo=int(lo,0); hi=int(hi,0)
    cam=S5IIReadOnly()
    try:
        print('base ptr',hex(rd64(cam,0x1_1D2565A8)))
        for cid in range(lo,hi+1):
            c=BASE+cid*STRIDE
            try:
                hdr=rd(cam,c+0x8a0,0x20)
                info0=rd(cam,c+0x8d0,0x20)
            except Exception as e:
                print(cid,'ERR',e); break
            nz=lambda b:any(x not in (0,0xff) for x in b)
            if nz(hdr) or nz(info0):
                print(f'ctx {cid:3d} {c:#x}')
                print('  hdr ',hdr.hex(' '))
                print('  info',info0.hex(' '))
                for off in (0x8a8,0x8b0,0x8c0,0x8cc,0x8d0,0x8e0,0xa18):
                    print(f'   +{off:#05x} {rd64(cam,c+off):#018x}')
    finally:
        cam.close()

if __name__=='__main__': main()
