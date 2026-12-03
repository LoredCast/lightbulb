#!/usr/bin/env python3
import sys, time, struct
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2]))
from pathlib import Path
import usb.core
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly
def open_cam():
    for _ in range(20):
        try: return S5IIReadOnly(timeout=12000)
        except Exception: time.sleep(0.5)
    raise SystemExit('cannot open')
def recover(cam):
    try: cam.close()
    except Exception: pass
    try:
        d=usb.core.find(idVendor=0x04da,idProduct=0x2370)
        if d is not None: d.reset()
    except Exception: pass
    time.sleep(4); return open_cam()
cam=open_cam()
print('handler',hex(fb.read32(cam,fb.HANDLER_VA)),flush=True)
if fb.read32(cam,fb.HANDLER_UNCACHED)!=fb.HANDLER_ORIG:
    print('restoring handler',flush=True)
    fb.write_block(cam,0x1_1FCF02D0,(0xAA0003E4).to_bytes(4,'little'))
    print('handler now',hex(fb.read32(cam,fb.HANDLER_VA)),flush=True)
def rd75(va,n):
    global cam
    base=(va-0x100000000)//2; out=bytearray(); i=0; fails=0
    while i*2<n:
        ok=False
        for a in range(3):
            try:
                rcls,rbuf,ok2=cam.xfer(0x08,0x75,struct.pack('<I',base+i),verbose=False)
                if ok2 and len(rbuf)>=6 and rbuf[3]==0x36:
                    out+=rbuf[4:6]; i+=1; ok=True; fails=0; break
            except Exception:
                time.sleep(0.05*(a+1))
        if not ok:
            fails+=1
            if fails>2:
                print('wedge at 0x%x, reset'%(va+i*2),flush=True); cam=recover(cam)
    return bytes(out)
LOG=0x1C8C00000; N=18589
buf=bytearray()
step=256
off=0
while off<N:
    chunk=rd75(LOG+off,min(step,N-off))
    if not chunk: print('stopped at',off,flush=True); break
    buf+=chunk; off+=len(chunk)
    if off%2048==0: print('read',off,'/',N,flush=True)
Path('/tmp/evtscan_full.bin').write_bytes(bytes(buf))
txt=''.join(chr(c) if 32<=c<127 or c in (10,13,9) else '.' for c in buf)
Path('/tmp/evtscan_full.txt').write_text(txt)
print('--- TSK1019 / 11f001 / button-like lines ---',flush=True)
for line in txt.splitlines():
    if ('TSK1019' in line or '11f001' in line or '11f0' in line or 'IN ' in line and 'OUT' not in line) and ('TSK1019' in line or '11f001' in line):
        print(line,flush=True)
print('--- unique src/evt keys ---',flush=True)
import re
keys={}
for line in txt.splitlines():
    m=re.search(r'(IN|OUT)\s+src=0x([0-9a-f]+)\(([^)]*)\)\s+evt=0x([0-9a-f]+)',line)
    if m:
        k=(m.group(1),m.group(2),m.group(3),m.group(4)); keys[k]=keys.get(k,0)+1
for k,v in sorted(keys.items(), key=lambda x:-x[1])[:40]:
    print(k,v,flush=True)
print('total lines',len(txt.splitlines()),flush=True)
