#!/usr/bin/env python3
"""Regenerates tests/data/s5_reference.json from the Lightbulb Python USB tools.

Runs the real s5ii_usb_check.build_frame and fbscan's read_bytes75 / read32 /
write_block against a recording fake camera (no hardware, no pyusb needed), so
the C++ port in src/core/s5_protocol.cpp can be checked byte for byte.

    python3 tools/gen_s5_reference.py /path/to/lightbulb > tests/data/s5_reference.json
"""
import json, struct, sys, types
sys.path.insert(0, sys.argv[1])
usb = types.ModuleType("usb")
usb.core = types.ModuleType("usb.core")
usb.util = types.ModuleType("usb.util")
sys.modules.update({"usb": usb, "usb.core": usb.core, "usb.util": usb.util})
import s5ii_usb_check as u, s5ii_poke76 as p, s5ii_m5_fbscan as fb

class Ep:
    def __init__(s, cam): s.cam = cam; s.wMaxPacketSize = 512
    def read(s, n, timeout=0): return s.cam.ep_read(n)
class Arr(bytes):
    def tobytes(s): return bytes(s)
class Rec(u.S5IIReadOnly):
    def __init__(s):
        s.reqtype=0x40; s.timeout=8000; s.mps=512; s.log=[]; s.q=[]; s.ep_in=Ep(s)
        s.mem={}
        class O:
            def __init__(o, cam): o.cam=cam
            def write(o, f, timeout=0): o.cam.on_frame(bytes(f))
        s.ep_out=O(s)
    def setup(s, w): s.log.append(["ctrl", w])
    def ep_read(s, n): return Arr(s.q.pop(0)) if s.q else Arr(b"")
    def on_frame(s, f):
        s.log.append(["out", f.hex()])
        op=f[3]
        r=bytearray(16); r[0]=8; r[2]=0xFF
        if op==0x75:
            idx=struct.unpack_from("<I",f,4)[0]; v=s.mem.get(idx, (idx*7)&0xFFFF)
            r[3]=0x36; r[4:6]=struct.pack("<H",v)
        elif op==0x48:
            va=struct.unpack_from("<Q",f,6)[0]; r[3]=0x49; r[4]=3; r[5:9]=struct.pack("<I",(va*3)&0xFFFFFFFF)
        elif op==0x76:
            idx,v=struct.unpack_from("<IH",f,4); s.mem[idx]=v; r[3]=0x01
        r[14]=sum(r[1:14])&0xFF
        s.q += [bytes([8]), bytes(r)]

out={"frames":[], "sessions":[]}
for cls,op,ops in [(8,0x75,struct.pack("<I",0x0E46000A)),(8,0x48,bytes((0,3))+struct.pack("<Q",0x16D00004)),
                   (8,0x76,struct.pack("<IH",0x0E460082,0xBEEF)),(1,0x5C,struct.pack("<II",0x1000,0x1400)),(8,0x35,b"")]:
    out["frames"].append({"cls":cls,"op":op,"operands":ops.hex(),"frame":u.build_frame(cls,op,ops).hex()})
c=Rec(); data=fb.read_bytes75(c,0x4_C8C0F000,6)
out["sessions"].append({"call":"read_bytes75","va":0x4_C8C0F000,"len":6,"result":data.hex(),"log":c.log})
c=Rec(); v=fb.read32(c,0x16D00004)
out["sessions"].append({"call":"read32","va":0x16D00004,"result":v,"log":c.log})
c=Rec(); fb.write_block(c,0x1_C8C0F104,struct.pack("<I",0x12345678))
out["sessions"].append({"call":"write_block","va":0x1_C8C0F104,"data":struct.pack("<I",0x12345678).hex(),"log":c.log})
print(json.dumps(out, indent=1))
