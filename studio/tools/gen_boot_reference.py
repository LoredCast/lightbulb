#!/usr/bin/env python3
"""Regenerates tests/data/boot_reference.json: runs the real rig.py cmd_boot and
b22_isp_pipeline_audit.py against a recording fake camera (no hardware).

    python3 tools/gen_boot_reference.py /path/to/lightbulb > tests/data/boot_reference.json
"""
import argparse, contextlib, io, json, struct, sys, types
root = sys.argv[1]
sys.path[:0] = [root, root + "/s5ii_os/tools"]
usb = types.ModuleType("usb"); usb.core = types.ModuleType("usb.core"); usb.util = types.ModuleType("usb.util")
sys.modules.update({"usb": usb, "usb.core": usb.core, "usb.util": usb.util})
import s5ii_usb_check as u, rig, b22_isp_pipeline_audit as b22
rig.time.sleep = lambda s: None

class Arr(bytes):
    def tobytes(s): return bytes(s)
class Rec(u.S5IIReadOnly):
    def __init__(s, mem, no_reply=False):
        s.reqtype = 0x40; s.timeout = 8000; s.mps = 512; s.log = []; s.q = []; s.mem = dict(mem); s.no_reply = no_reply
        s.ep_in = types.SimpleNamespace(read=lambda n, timeout=0: s.rd())
        s.ep_out = types.SimpleNamespace(write=lambda f, timeout=0: s.on(bytes(f)))
    def close(s): pass
    def setup(s, w): s.log.append("ctrl:%d" % w)
    def rd(s):
        if not s.q: raise TimeoutError("timeout")
        return Arr(s.q.pop(0))
    def w32(s, va): return s.mem.get(va, 0) if va >= 0x100000000 else (va * 2654435761 >> 7) & 0xFFFFFFFF
    def on(s, f):
        s.log.append("out:" + f.hex()); op = f[3]
        r = bytearray(16); r[0] = 8; r[2] = 0xFF
        if op == 0x75:
            va = 0x100000000 + 2 * struct.unpack_from("<I", f, 4)[0]; w = s.w32(va & ~3)
            r[3] = 0x36; r[4:6] = struct.pack("<H", (w >> 16 if va & 2 else w) & 0xFFFF)
        elif op == 0x48:
            r[3] = 0x49; r[4] = 3; r[5:9] = struct.pack("<I", s.w32(struct.unpack_from("<Q", f, 6)[0]))
        elif op == 0x76:
            i, v = struct.unpack_from("<IH", f, 4); va = 0x100000000 + 2 * i; w = s.mem.get(va & ~3, 0)
            s.mem[va & ~3] = (w & 0xFFFF) | v << 16 if va & 2 else (w & 0xFFFF0000) | v; r[3] = 1
        elif op == 0x66:
            if s.no_reply: return
            r[3] = 1
        r[14] = sum(r[1:14]) & 0xFF
        s.q += [bytes([8]), bytes(r)]

clean = {0x11FCF02D0: 0xAA0003E4, 0x11D0ABA10: 0x97FFFCAC, 0x11D0ABB80: 0x97F09EBC}
diag = {0x11FCF02BC: 459808, 0x11FCF02C4: 0x21}
loader4 = int.from_bytes(rig.LOADER_BIN.read_bytes()[:4], "little")
cases = [("cold", {**clean, **diag}, False, False),
         ("warm", {**clean, **diag, 0x11FCF0000: loader4, 0x11FCF0210: 0x4C55425C}, True, False),
         ("warm but not resident", {**clean, **diag}, True, False),
         ("hook armed", {**clean, 0x11D0ABA10: 0x94B11218}, False, False),
         ("warm retry", {**clean, 0x10F937BF0: 3}, False, False),
         ("warm shell", {**clean, 0x10F937BF0: 7}, True, False),
         ("warm loading", {**clean, 0x10F937BF0: 4}, True, False),
         ("warm pending", {**clean, 0x10F937BF0: 6}, False, False),
         ("not clean", {**clean, 0x11D0ABB80: 1}, False, False),
         ("no reply", dict(clean), False, True)]
out = {"boot": []}
for name, mem, warm, nr in cases:
    c = Rec(mem, nr); rig.open_cam = lambda timeout_ms=0: c
    a = argparse.Namespace(duration=0, blocking=False, no_warp=False, no_suppress=False, no_native_key=False, no_hide_gr1=False,
                           no_audio=False, autolaunch="none", warm=warm, execute=True)
    aborted = False
    with contextlib.redirect_stdout(io.StringIO()):
        try: rig.cmd_boot(a)
        except SystemExit: aborted = True
    out["boot"].append({"name": name, "mem": {str(k): v for k, v in mem.items()}, "warm": warm, "no_reply": nr, "aborted": aborted, "log": c.log})
mem = {0x110C85C9C: 1, 0x110C85D08: 0x00050003, 0x10F883E7C: 0xA0808080, 0x10F93601C: 0x157, 0x10F936008: 0x374}
c = Rec(mem); t = b22.LiveReadOnlyTransport.__new__(b22.LiveReadOnlyTransport)
t._fb = __import__("s5ii_m5_fbscan"); t._pace_s = 0; t._cam = c
snap = b22.capture_audit(t)
out["audit"] = {"mem": {str(k): v for k, v in mem.items()}, "log": c.log, "decoded": b22.decode_snapshot(snap)}
json.dump(out, sys.stdout, indent=0)
