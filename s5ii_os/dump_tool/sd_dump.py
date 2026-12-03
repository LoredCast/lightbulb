#!/usr/bin/env python3
"""Copy camera memory ranges to files on the SD card (S5 II, FW 3.7, Service Mode).

  python3 sd_dump.py settings            show the plan, send nothing
  python3 sd_dump.py settings --execute  run it
  python3 sd_dump.py gap --execute       the unexplored gap

ONE FILE PER SESSION: after a run the CPU may keep the stock handler instruction in
its cache and ignore the next start, so pull the battery before running again.

Build the program first (memory dumps and .bin files are not in the repo):
  clang --target=aarch64-none-elf -c sd_dump_payload.s -o p.o
  llvm-objcopy -O binary p.o sd_dump_payload.bin

Writes only to the op 0x66 cave and its handler word (0x1_1FCF_0000..02D3), and
puts both back afterwards. The start command is never sent twice for one file.
"""
import argparse, glob, hashlib, json, os, random, struct, sys, time
from pathlib import Path
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent))
PAYLOAD_SHA = 'b8c14770c9abf75dac8d05edb8f8c37f1d72f42788d11507be94389206db0633'
CAVE, HANDLER, CAVE_LEN = 0x11FCF0000, 0x11FCF02D0, 0x2D0
STOCK, BRANCH, MAGIC, DONE = 0xAA0003E4, 0x17FFFF4C, 0x504D4453, 0x44444444
ANCHORS = {HANDLER: STOCK, 0x11D0ABA10: 0x97FFFCAC, 0x11D0ABB80: 0x97F09EBC}
KNOWN = {0x10F936008: b'\x74\x03', 0x10F93601C: b'\x57\x01', 0x10F936018: b'\x18\x20', 0x10F93601A: b'\x10\x02'}
JOBS = {'settings': (0x10F810000, 0x106400, 'LBSETT.BIN'),
        'gap':      (0x11BF90500, 0xAA8B00, 'LBGAP.BIN')}
STEPS = {0: 'ok', 1: 'could not create the file', 2: 'write error', 3: 'close error',
         4: 'part of this range is not normal memory (nothing was read)', 5: 'bad parameters'}

class Stop(Exception): pass

class Link:
    """Paced 0x75 reads and cave-only 0x76 writes over a transport with raw(), drain(), trigger()."""
    def __init__(self, port, delay=0.008, log=print):
        self.p, self.delay, self.log, self.timeouts = port, delay, log, 0
    def r16(self, va):
        r = self.p.raw(0x75, struct.pack('<I', (va - 0x100000000) // 2))
        if len(r) < 6 or r[3] != 0x36: raise IOError(f'bad read reply at {va:#x}')
        time.sleep(self.delay); return bytes(r[4:6])
    def w16(self, va, two):
        if va & 1 or not CAVE <= va <= HANDLER + 2: raise SystemExit(f'refused write address {va:#x}')
        r = self.p.raw(0x76, struct.pack('<I', (va - 0x100000000) // 2) + two)
        if len(r) < 6 or r[3] != 0x01: raise IOError(f'bad write reply at {va:#x}')
        time.sleep(self.delay)
    def resync(self):
        for n in range(8):
            time.sleep((0.3 + 0.2 * n) if self.delay else 0); self.p.drain()
            try:
                seq = [random.choice(list(KNOWN)) for _ in range(8)]
                if all([self.r16(v) == KNOWN[v] for v in seq]): return
            except OSError: pass
        raise Stop('could not get back in sync with the camera')
    def read(self, va, n):
        out = b''
        for o in range(0, n, 64):
            for _ in range(8):
                try: blk = b''.join(self.r16(va + o + i) for i in range(0, min(64, n - o), 2)); break
                except OSError: self.timeouts += 1; self.resync()
            else: raise Stop(f'could not read {va + o:#x}')
            out += blk
        return out
    def u32(self, va): return int.from_bytes(self.read(va, 4), 'little')
    def write(self, va, data):
        """Write, read back, and rewrite only what differs. Same value twice is harmless."""
        for _ in range(6):
            back = self.read(va, len(data)); bad = [i for i in range(0, len(data), 2) if back[i:i+2] != data[i:i+2]]
            if not bad: return
            for i in bad:
                try: self.w16(va + i, data[i:i+2])
                except OSError: self.timeouts += 1; self.resync()
            self.resync()
        raise Stop(f'write at {va:#x} did not stick')

def preflight(l):
    l.resync()
    ident = l.read(0x10F936000, 0x20)
    if struct.unpack_from('<H', ident, 8)[0] != 0x374 or struct.unpack_from('<H', ident, 0x1C)[0] != 0x157:
        raise Stop('this is not an S5 II on firmware 3.7')
    for va, want in ANCHORS.items():
        got = l.u32(va)
        if got != want: raise Stop(f'{va:#x} is {got:#010x}, expected {want:#010x}: battery pull, then a clean Service Mode')
    if any(l.read(CAVE, CAVE_LEN)): raise Stop('the cave is not empty: battery pull, then a clean Service Mode')

def run_one(l, src, length, name, wait=60.0):
    path = ('\\' + name).encode()
    l.write(CAVE + 0x270, struct.pack('<QII', src, length, MAGIC) + path.ljust(32, b'\0'))
    l.write(CAVE + 0x2C0, b'\0' * 16)
    l.write(HANDLER, struct.pack('<I', BRANCH))
    l.log(f'  starting {name}: {src:#x}, {length:,} bytes')
    try: l.p.trigger(wait)
    except OSError as e: l.log(f'  no reply to the start command ({type(e).__name__}); checking the result, not sending it again')
    end = time.time() + wait
    while True:
        l.resync(); done, status, n, fnv = struct.unpack('<IIII', l.read(CAVE + 0x2C0, 16))
        if done == DONE or time.time() > end: break
        time.sleep(1 if l.delay else 0)
    if done != DONE: raise Stop(f'{name}: the program never reported back')
    if l.u32(HANDLER) != STOCK: raise Stop(f'{name}: the handler was not put back')
    step, rc = status >> 16, status & 0xFFFF
    res = dict(file=name, src=hex(src), length=length, bytes=n, fnv=f'{fnv:08x}', step=step, rc=rc, ok=status == 0 and n == length)
    l.log(f"  {name}: {'ok' if res['ok'] else STEPS.get(step, step)}, {n:,} bytes, checksum {fnv:08x}" + (f', rc {rc:#x}' if rc else ''))
    return res

def cleanup(l):
    l.resync()
    if l.u32(HANDLER) != STOCK: l.write(HANDLER, struct.pack('<I', STOCK)); l.log('handler was still armed: put the stock word back')
    l.write(CAVE, b'\0' * CAVE_LEN)
    if l.u32(HANDLER) != STOCK or any(l.read(CAVE, CAVE_LEN)): raise Stop('cleanup could not be confirmed')

def run(l, jobs, payload, save=lambda r: None):
    if len(jobs) != 1: raise SystemExit('one file per session')
    results, armed_once = [], False
    preflight(l); l.log('camera checks passed')
    try:
        armed_once = True
        l.write(CAVE, payload); l.log('program loaded and verified')
        for j in jobs:
            r = run_one(l, *j); results.append(r); save(results)
            if not r['ok']: raise Stop(f"{r['file']} failed, stopping")
    finally:
        if armed_once:
            for n in range(4):
                try: cleanup(l); l.log('cleaned up: cave empty, handler stock'); break
                except (Stop, OSError) as e: l.log(f'cleanup try {n + 1} failed: {e}')
            else:
                l.log('CLEANUP FAILED. Unplug USB and pull the battery for 30 seconds.')
                raise Stop('cleanup could not be confirmed: pull the battery')
    return results

def holders(dev):
    node, h = f'/dev/bus/usb/{dev.bus:03d}/{dev.address:03d}', set()
    for p in glob.glob('/proc/[0-9]*/fd/*'):
        try:
            if os.readlink(p) == node and int(p.split('/')[2]) != os.getpid(): h.add(int(p.split('/')[2]))
        except OSError: pass
    return sorted(h)

def usb_port():
    import usb.core, usb.util
    from s5ii_usb_check import CLASS_LEN, S5IIReadOnly, build_frame
    dev = usb.core.find(idVendor=0x04DA, idProduct=0x2370)
    if dev is None: raise SystemExit('camera not in Service Mode')
    if holders(dev): raise SystemExit(f'the camera is in use by process {holders(dev)}: close it first')
    class Port(S5IIReadOnly):
        def __init__(self):                      # no reset, no set_configuration
            self.reqtype, self.timeout, self.dev = 0x40, 1500, dev
            self.cfg = dev.get_active_configuration(); self.intf = self.cfg[(0, 0)]
            usb.util.claim_interface(dev, self.intf.bInterfaceNumber)
            bulk = [e for e in self.intf if usb.util.endpoint_type(e.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK]
            self.ep_out = next(e for e in bulk if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT)
            self.ep_in = next(e for e in bulk if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_IN)
            self.mps = self.ep_in.wMaxPacketSize
        def raw(self, op, operands):
            if op not in (0x75, 0x76): raise SystemExit('refused command')
            c, r, ok = self.xfer(0x08, op, operands)
            if not ok: raise IOError('bad checksum')
            return r
        def drain(self):
            for _ in range(8):
                try: self.ep_in.read(self.mps, timeout=150)
                except usb.core.USBError: break
        def trigger(self, wait):
            old, self.timeout = self.timeout, int(wait * 1000)
            try:
                self.setup(0); self.ep_out.write(build_frame(0x08, 0x66, b'\x01'), timeout=2000)
                self.setup(1); t = self.ep_in.read(self.mps, timeout=self.timeout).tobytes()
                self.setup(1); return self.read_bulk_exact(CLASS_LEN.get(t[0], 16) if len(t) == 1 else 16)
            finally: self.timeout = old
    return Port()

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('job', choices=list(JOBS)); ap.add_argument('--execute', action='store_true')
    ap.add_argument('--results', default='sd_dump_results.json')
    a = ap.parse_args(); jobs = [JOBS[a.job]]
    payload = (HERE / 'sd_dump_payload.bin').read_bytes()
    if hashlib.sha256(payload).hexdigest() != PAYLOAD_SHA or len(payload) > 0x270: raise SystemExit('wrong program file')
    for s, n, f in jobs: print(f'{f:<12} {s:#x}  {n:>10,} bytes')
    if not a.execute: print('plan only, nothing was sent'); return 0
    log = lambda *m: print(time.strftime('%H:%M:%S'), *m, flush=True)
    port = usb_port(); l = Link(port, log=log)
    save = lambda r: Path(a.results).write_text(json.dumps(r, indent=1))
    try: run(l, jobs, payload, save); log(f'ALL DONE, {l.timeouts} timeouts recovered'); return 0
    except Stop as e: log('STOPPED:', e); return 1
    finally: port.close()

if __name__ == '__main__': raise SystemExit(main())
