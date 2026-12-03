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
            if fails>2: break
            print('  read wedge, reset',flush=True); cam=recover(cam)
    return bytes(out)
print('EVTSCAN starts in 25 s, runs 60 s; snapshots at 10/25/40/55 s',flush=True)
time.sleep(25)
print('TRIGGERING NOW',flush=True)
t0=time.time()
try: fb.trigger(cam)
except Exception as e: print('trigger timeout',type(e).__name__,flush=True)
print('trigger %.1fs'%(time.time()-t0),flush=True)
for target in (10,25,40,55):
    while time.time()-t0 < target: time.sleep(0.5)
    tel=rd75(0x1C8C0F000,64)
    if len(tel)<56:
        print('t=%ds short telemetry %d'%(target,len(tel)),flush=True); continue
    v=struct.unpack('<14I',tel[:56])
    print('t=%2ds magic=0x%08x stage=%d in=%d out=%d lines=%d log_len=%d'%(target,v[0],v[1],v[2],v[3],v[7],v[9]),flush=True)
    ll=v[9]; start=max(0,(ll-768)&~1)
    log=rd75(0x1C8C00000+start, ll-start)
    Path('/tmp/evtscan_snap_%d.txt'%target).write_bytes(log)
    txt=''.join(chr(c) if 32<=c<127 or c in (10,13,9) else '.' for c in log)
    print('--- tail @%d (%d B from 0x%x) ---'%(target,len(log),start),flush=True)
    print(txt,flush=True)
print('DONE',flush=True)
