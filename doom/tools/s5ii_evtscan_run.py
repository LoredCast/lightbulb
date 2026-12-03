#!/usr/bin/env python3
import sys, time, struct
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2]))
from pathlib import Path
import usb.core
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
def rd75(cam, va, nbytes):
    base=(va-0x100000000)//2
    buf=bytearray(); fails=0
    for i in range((nbytes+1)//2):
        got=False
        for a in range(4):
            try:
                rcls,rbuf,ok=cam.xfer(0x08,0x75,struct.pack('<I',base+i),verbose=False)
                if ok and len(rbuf)>=6 and rbuf[3]==0x36:
                    buf+=rbuf[4:6]; got=True; fails=0; break
            except Exception:
                time.sleep(0.05*(a+1))
        if not got:
            fails+=1
            if fails>3: break
    return bytes(buf)
cam=open_cam()
print('handler',hex(__import__('s5ii_m5_fbscan').read32(cam,__import__('s5ii_m5_fbscan').HANDLER_VA)),flush=True)
# 60 s scan
__import__('s5ii_m5_fbscan').write_block(cam,0x1_1FCF0200,(0x0004003C).to_bytes(8,'little'))
print('EVTSCAN starts in 25 s, runs 60 s',flush=True)
time.sleep(25)
print('TRIGGERING EVTSCAN NOW',flush=True)
t0=time.time()
try: cam.trigger if False else None
except Exception: pass
try:
    __import__('s5ii_m5_fbscan').trigger(cam)
except Exception as e:
    print('trigger timeout',type(e).__name__,flush=True)
print('trigger %.1fs'%(time.time()-t0),flush=True)
time.sleep(70)
for a in range(3):
    try:
        tel=rd75(cam,0x1C8C0F000,64); break
    except Exception as e:
        print('tel fail',e,flush=True); cam=recover(cam)
else: raise SystemExit('telemetry fail')
if len(tel)>=56:
    v=struct.unpack('<14I',tel[:56])
    print('TELEM magic=0x%08x stage=%d in_hits=%d out_hits=%d num_lumps=%d log_len=%d'%(v[0],v[1],v[2],v[3],v[7],v[9]),flush=True)
    loglen=v[9]
else:
    print('short telemetry',len(tel),flush=True); loglen=0
if loglen and loglen<65536:
    log=rd75(cam,0x1C8C00000,loglen)
    Path('/tmp/evtscan_log.txt').write_bytes(log)
    txt=''.join(chr(c) if 32<=c<127 or c in (10,13,9) else '.' for c in log)
    print('--- LOG (%d bytes) ---'%len(log),flush=True)
    print(txt,flush=True)
else:
    print('no log or bad len',loglen,flush=True)
