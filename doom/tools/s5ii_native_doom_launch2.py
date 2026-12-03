#!/usr/bin/env python3
import sys, time, struct
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2]))
from pathlib import Path
import usb.core
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly
readp=Path('s5ii_m5_dfs_wad_chunk_read_payload.bin').read_bytes()
verp=Path('s5ii_m5_wad_verify_payload.bin').read_bytes()
loader=Path('s5ii_doom/build/s5ii_m6_doom_loader_payload.bin').read_bytes()
total=28795076; chunk=1<<20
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
wa=fb.read32(cam,0x1_1D0A_BA10); wb=fb.read32(cam,0x1_1D0A_BB80)
print('Site A',hex(wa),'OK' if wa==0x97FFFCAC else 'MISMATCH',flush=True)
print('Site B',hex(wb),'OK' if wb==0x97F09EBC else 'MISMATCH',flush=True)
if wa!=0x97FFFCAC or wb!=0x97F09EBC: raise SystemExit('stock mismatch')
slot=fb.read_block(cam,0x4_1FCF0270,32)
if any(slot): fb.write_block(cam,0x1_1FCF0270,b'\x00'*32); print('trampoline zeroed',flush=True)
fb.write_block(cam,fb.PAYLOAD_VA,readp)
off=0x100000; idx=1; t_start=time.time()
while off<total:
    ln=min(chunk,total-off); ok=False
    for attempt in range(3):
        try:
            fb.write_block(cam,0x1_1FCF02C0,(0).to_bytes(4,'little'))
            fb.write_block(cam,0x1_1FCF0220,off.to_bytes(8,'little'))
            fb.write_block(cam,0x1_1FCF0228,ln.to_bytes(4,'little'))
            fb.arm_branch(cam)
            try: fb.trigger(cam)
            except Exception: pass
            t0=time.time()
            while True:
                m=fb.read32(cam,0x4_1FCF02C0)
                if m==0x44444444: break
                if time.time()-t0>45: raise TimeoutError
                time.sleep(0.15)
            op=fb.read32(cam,0x4_1FCF0000+0x2B0)&0xFFFF
            rd=fb.read32(cam,0x4_1FCF0000+0x2B4)&0xFFFF
            cl=fb.read32(cam,0x4_1FCF0000+0x2B8)&0xFFFF
            n=fb.read32(cam,0x4_1FCF02BC)
            if op==0 and rd==0 and cl==0 and n==ln: ok=True; break
            print('  chunk %d status o=%x r=%x c=%x n=%x'%(idx,op,rd,cl,n),flush=True)
        except Exception as e:
            print('  chunk %d retry %s'%(idx,type(e).__name__),flush=True); cam=recover(cam)
    if not ok: raise SystemExit('chunk %d failed'%idx)
    off+=ln; idx+=1
    if idx%7==0: print('  %d MiB %.0fs'%(off/1048576,time.time()-t_start),flush=True)
print('WAD preload %.0fs'%(time.time()-t_start),flush=True)
fb.write_block(cam,fb.PAYLOAD_VA,verp); fb.arm_branch(cam)
try: fb.trigger(cam)
except Exception: pass
time.sleep(0.3)
v={n:fb.read32(cam,0x4_1FCF0000+o) for n,o in (('header',0x2C4),('numlumps',0x2C8),('playpal',0x2CC))}
print('verify',{k:hex(x) for k,x in v.items()},flush=True)
if not (v['header']==0x44415749 and v['numlumps']==3163 and v['playpal']==0x14700): raise SystemExit('WAD verify failed')
param0=0x0005012C
fb.write_block(cam,0x1_1FCF0200,param0.to_bytes(8,'little'))
fb.write_block(cam,fb.PAYLOAD_VA,loader); fb.arm_branch(cam)
print('LAUNCH native DOOM param0=0x%x'%param0,flush=True)
try: fb.trigger(cam)
except Exception as e: print('trigger',type(e).__name__,flush=True)
time.sleep(0.5)
for name,o in (('open',0x2B0),('read',0x2B4),('close',0x2B8),('marker',0x2C0),('bytes',0x2BC),('tskid',0x2C4)):
    print(' ',name,hex(fb.read32(cam,0x4_1FCF0000+o)),flush=True)
print('WATCH LCD FOR E1M1',flush=True)
