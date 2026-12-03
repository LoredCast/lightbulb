#!/usr/bin/env python3
import sys, time, struct
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2]))
from pathlib import Path
import usb.core
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly
copy2=Path(__file__).resolve().parents[2].joinpath('s5ii_log_copy2_payload.bin').read_bytes()
dfsw=Path(__file__).resolve().parents[2].joinpath('s5ii_m5_dfs_evtlog_write2_payload.bin').read_bytes()
def open_cam():
    for _ in range(20):
        try: return S5IIReadOnly(timeout=12000)
        except Exception: time.sleep(0.5)
    raise SystemExit('cannot open')
cam=open_cam()
def rd75(va,n):
    global cam
    base=(va-0x100000000)//2; out=bytearray(); i=0; fails=0
    while i*2<n:
        ok=False
        for a in range(4):
            try:
                rcls,rbuf,ok2=cam.xfer(0x08,0x75,struct.pack('<I',base+i),verbose=False)
                if ok2 and len(rbuf)>=6 and rbuf[3]==0x36:
                    out+=rbuf[4:6]; i+=1; ok=True; fails=0; break
            except Exception:
                time.sleep(0.05*(a+1))
        if not ok:
            fails+=1
            if fails>3:
                print('wedge',flush=True)
                try: cam.close()
                except Exception: pass
                try:
                    d=usb.core.find(idVendor=0x04da,idProduct=0x2370)
                    if d is not None: d.reset()
                except Exception: pass
                time.sleep(4); cam=open_cam()
    return bytes(out)
print('EVTSCAN v2 starts in 25 s, runs 90 s',flush=True)
time.sleep(25)
print('TRIGGERING NOW',flush=True)
t0=time.time()
try: fb.trigger(cam)
except Exception as e: print('trigger timeout',type(e).__name__,flush=True)
print('trigger %.1fs'%(time.time()-t0),flush=True)
time.sleep(100)
tel=rd75(0x1C8C0F000,64)
if len(tel)<56:
    print('telemetry short',len(tel),flush=True); raise SystemExit
v=struct.unpack('<14I',tel[:56])
print('TELEM magic=0x%08x stage=%d in=%d out=%d lines=%d log_len=%d'%(v[0],v[1],v[2],v[3],v[7],v[9]),flush=True)
loglen=v[9]
fb.write_block(cam,0x1_1FCF0228,loglen.to_bytes(4,'little'))
fb.write_block(cam,0x1_1FCF0230,loglen.to_bytes(4,'little'))
# copy high ring -> low mirror
fb.write_block(cam,fb.PAYLOAD_VA,copy2); fb.arm_branch(cam)
try: fb.trigger(cam)
except Exception as e: print('copy trigger',type(e).__name__,flush=True)
time.sleep(0.3)
print('copy marker',hex(fb.read32(cam,0x4_1FCF02C0)),flush=True)
# DFS write low mirror -> \EVTLOG.TXT
fb.write_block(cam,fb.PAYLOAD_VA,dfsw); fb.arm_branch(cam)
try: fb.trigger(cam)
except Exception as e: print('dfs trigger',type(e).__name__,flush=True)
time.sleep(0.3)
for name,o in (('open',0x2B0),('write',0x2B4),('close',0x2B8),('marker',0x2C0)):
    print(' ',name,hex(fb.read32(cam,0x4_1FCF0000+o)),flush=True)
print('  bytes',fb.read32(cam,0x4_1FCF02BC),flush=True)
try:
    fb.write_block(cam,fb.PAYLOAD_VA,b'\x00'*fb.CAVE_CLEAR_LEN)
    print('cave zero:',not any(fb.read_block(cam,0x4_1FCF0000,fb.CAVE_CLEAR_LEN)),flush=True)
except Exception as e: print('cleanup',e,flush=True)
