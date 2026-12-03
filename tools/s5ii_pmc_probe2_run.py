#!/usr/bin/env python3
import sys, time, struct
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
from pathlib import Path
import usb.core
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly
p=Path(__file__).resolve().parents[1].joinpath('research/payloads/s5ii_pmc_probe2_payload.bin').read_bytes()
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
if fb.read32(cam,fb.HANDLER_UNCACHED)!=fb.HANDLER_ORIG: raise SystemExit('armed')
fb.write_block(cam,0x1_1FCF0230,(30000).to_bytes(4,'little'))
fb.write_block(cam,fb.PAYLOAD_VA,p); fb.arm_branch(cam)
print('DEBOUNCED PMC PROBE ARMED: starts in 25 s, lasts 30 s',flush=True)
time.sleep(25)
print('PROBE STARTED',flush=True)
t0=time.time()
try: fb.trigger(cam)
except Exception as e: print('trigger timeout (expected)',type(e).__name__,flush=True)
print('trigger returned %.1fs'%(time.time()-t0),flush=True)
time.sleep(35)
for a in range(4):
    try:
        raw=fb.read_block(cam,0x4_23F30000,1040)
        break
    except Exception as e:
        print('log read fail',type(e).__name__,flush=True); cam=recover(cam)
else: raise SystemExit('log read failed')
count=int.from_bytes(raw[:4],'little')
print('count',count,flush=True)
for i in range(min(count,64)):
    off=8+i*16
    ms,p0,p1=struct.unpack('<III',raw[off:off+12])
    print(f'  {ms:5d} ms  PMC0m=0x{p0:08x} PMC1m=0x{p1:08x}',flush=True)
try:
    fb.write_block(cam,fb.PAYLOAD_VA,b'\x00'*fb.CAVE_CLEAR_LEN)
    print('cave zero:',not any(fb.read_block(cam,0x4_1FCF0000,fb.CAVE_CLEAR_LEN)),flush=True)
except Exception as e: print('cleanup',e,flush=True)
