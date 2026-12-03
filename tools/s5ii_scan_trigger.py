#!/usr/bin/env python3
r"""Arm the \SCAN.TXT loader, wait for the user, run a 30 s INPUTSCAN, dump the log."""
import sys, time, subprocess
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
from pathlib import Path
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly

loader = Path(__file__).resolve().parents[1].joinpath('research/payloads/s5ii_m6_scan_loader_payload.bin').read_bytes()
cam = S5IIReadOnly(timeout=12000)
print('handler', hex(fb.read32(cam, fb.HANDLER_VA)))
if fb.read32(cam, fb.HANDLER_UNCACHED) != fb.HANDLER_ORIG:
    raise SystemExit('handler armed')

param0 = 0x1E01  # 30 s scan, include rotary counters
fb.write_block(cam, 0x1_1FCF0200, param0.to_bytes(8, 'little'))
fb.write_block(cam, fb.PAYLOAD_VA, loader)
fb.arm_branch(cam)
print('SCAN ARMED param0=0x%x (30 s, main+PMC+rotary)' % param0, flush=True)
time.sleep(25)
print('TRIGGERING SCAN NOW', flush=True)
t0 = time.time()
try:
    fb.trigger(cam)
except Exception as e:
    print('trigger timed out (expected):', type(e).__name__, flush=True)
print('trigger elapsed %.1fs' % (time.time() - t0), flush=True)
time.sleep(40)
# The scan writes the log to 0x4_C8C0_0000; read it with op 0x75 (cached VA).
out = subprocess.run(
    [sys.executable, str(Path(__file__).resolve().parents[1] / 's5ii_usb_check.py'),
     '--peek75', '0x1c8c00000', '2048'],
    capture_output=True, text=True, timeout=120,
)
Path('/tmp/scan_log.txt').write_text(out.stdout + out.stderr)
print('LOG START')
print(out.stdout)
print(out.stderr)
print('LOG END')
