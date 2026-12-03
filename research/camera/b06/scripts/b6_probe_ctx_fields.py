#!/usr/bin/env python3
"""Read-only scan of SFW video-frame buffer context fields."""
import struct, sys, time
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[4]))
from s5ii_usb_check import S5IIReadOnly
BASE=0x1_116944A8; STRIDE=0x1160
OFFS=[0x8a0,0x8a8,0x8b0,0x8b8,0xbd8,0xbe0,0xcd0,0xcd8,0xd50,0xd58,0xd80,0xd88,0x1148,0x1150]

def rd16(cam,va):
    idx=(va-0x1_0000_0000)//2
    last=None
    for _ in range(6):
        try:
            rcls,rbuf,ok=cam.xfer(0x08,0x75,struct.pack('<I',idx))
            if ok and len(rbuf)>=6 and rbuf[3]==0x36:
                return int.from_bytes(rbuf[4:6],'little')
            last=RuntimeError(rbuf.hex())
        except Exception as e:
            last=e; time.sleep(0.01)
    raise last

def rd(cam,va,n):
    out=bytearray()
    for i in range(0,n,2):
        v=rd16(cam,va+i); out+=v.to_bytes(2,'little')
    return bytes(out)

def rd64(cam,va): return int.from_bytes(rd(cam,va,8),'little')

def main():
    cam=S5IIReadOnly()
    try:
        for cid in range(0,10):
            c=BASE+cid*STRIDE
            vals=[]
            for off in OFFS:
                try: v=rd64(cam,c+off)
                except Exception as e: v=None
                vals.append((off,v))
            if any(v not in (None,0,0xffffffffffffffff) for _,v in vals):
                print(f'ctx {cid} {c:#x}')
                for off,v in vals:
                    if v is None: print(f'  +{off:#05x} ERR')
                    elif v not in (0,0xffffffffffffffff): print(f'  +{off:#05x} {v:#018x}')
    finally: cam.close()
if __name__=='__main__': main()
