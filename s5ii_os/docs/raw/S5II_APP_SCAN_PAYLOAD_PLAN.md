# S5 II App-Region Scanner Payload — Plan Only

**Status:** plan only, not executed  
**Date:** 2026-11-28  
**Scope:** read-only scan of the 17.7 MB application code region, with hits
written only to SD. No camera memory writes, no feature changes.

## 1. Goal

Search the secondary application code region for the PTP property handler and
mode-table signatures that the host-side dumps did not reach:

- region: `0x1_1CA3_9000..0x1_1DB1_9000` (17.7+ MB)
- veneer table: `0x1_0F93_6F94..0x1_0F93_7F80` (76 entry points)

Patterns:

- `0x06000013` little-endian (PTP quality property)
- `0x201D` little-endian (InvalidParameter)
- the 30/38-entry MOV allowlist as a 16-bit sequence
- any three consecutive MOV mode IDs
- any `qid, 0x8000|qid` pair
- ASCII `videoquality`, `Quality`, `PTP`, `USB`, `prop`

## 2. Non-goals

- No camera memory writes.
- No model, quality, menu, or feature changes.
- No hook installation.
- Volatile as of now; only SD log files are kept.

## 3. Why a payload

A host dump of 17.7 MB at ~300 B/s is impractical. A payload on the camera can
scan the region at CPU speed in seconds and write only hits to SD.

The host-side probe already read the 76 veneer targets and 39 shallow entry
windows before the USB link dropped. The payload extends this to the whole
region.

## 4. Implementation options

### Option A — Lightbulb module (recommended)

Add a `scan` module using the v0.4 module ABI:

- service mask: `LANTERN_SVC_FILE_WRITE` (+ optional `DISP`/`INPUT`)
- scans the region on a button press
- writes hits to `\DATA\APPSCAN.TXT` and a binary hit-window file
- shows progress/hit count on the camera
- clean module exit; OS remains

Pros: existing `file_write` service, display/input, job/lifecycle, clean exit,
manifests, and HIL harness.
Cons: requires a new `BULB.TXT` build and live module test.

### Option B — Standalone payload

A small AArch64 scanner loaded by the existing Stage-1 loader:

- reuses the DFS open/write/close VAs from `kern_broker.c`
- scans, writes hits to SD, exits or powers down
- no Lightbulb UI

Pros: smaller runtime, no OS rebuild.
Cons: needs a proven standalone DFS write/exit ABI; more low-level work.

**Recommendation:** Option A. The v0.4 ABI already provides the file-write,
display, lifecycle, and clean-exit pieces; the scanner is a normal module, not
a new platform.

## 5. Scan design

### Range

- Start: `0x1_1CA3_9000`
- End: `0x1_1DB1_9000` (confirm the exact upper bound and any unmapped gaps)
- Scan 8-byte aligned words; handle the final partial word.

### Per-word checks

For each 8-byte chunk:

1. 32-bit LE compare against `0x06000013` and `0x201D`.
2. 16-bit sliding window for the 30/38-ID sequence and any 3-ID run.
3. `qid, 0x8000|qid` pair check.
4. Optional ASCII string scan on 16-byte boundaries.

On a hit:

- record address, pattern type, and a 64-byte window
- increment hit count
- stop at a configurable cap (default 256) to bound the log

### Output

- `\DATA\APPSCAN.TXT` — one line per hit:
  `addr=0x... pattern=... window=<hex>`
- `\DATA\APPSCAN.BIN` — raw hit windows, 64 B each
- `\DATA\APPSCAN.LOG` — start/end, bytes scanned, hit count, stop reason

The existing `file_write` service writes to `\DATA\` and falls back to the SD
root if needed.

## 6. Safety envelope

- Payload reads camera memory only; no `op 0x76`, no `op 0x9C`.
- Writes only SD log files.
- No hook, no model/quality change.
- Verify stock anchors before load:
  - handler `0x1_1FCF_02D0 == 0xAA0003E4`
  - site A `0x1_1D0A_BA10 == 0x97FFFCAC`
  - site B `0x1_1D0A_BB80 == 0x97F09EBC`
- Battery pull is the final recovery.
- Stop on fault, hang, USB wedge, display corruption, or thermal warning.

## 7. Steps

1. **Host-side build + unit test:** no camera access.
2. **Small-window live run:** Class V; scan 1 MB and verify
   SD output + clean exit.
3. **Full 17.7 MB scan:** separate step.
4. **Any address/range change:** new step.

## 8. Test plan

1. **Host unit test:** synthetic buffer with known constants, ID sequence, and
   `qid/0x8000` pair; scanner must find all and report no false negatives.
2. **Offline verify:** AArch64 build, no undefined symbols, size limit, module
   manifest.
3. **Small live run:** 1 MB window; verify log file, hit count, clean exit,
   stock anchors after.
4. **Full run:** 17.7 MB; compare hits with the veneer probe and Core 0 dumps.
5. **Battery pull:** verify stock and SD logs persist.

## 9. Open questions

- Exact end address and page map of the 17.7 MB region; are there unmapped gaps?
- Can the Lightbulb module read the region directly without faulting?
- File-write size limits and SD free space.
- Scan time/watchdog budget; does the RTOS tolerate a multi-second busy loop?
- Does the module need to yield to keep display/input alive?
- Hit-window size (64 B vs 256 B) and log cap.
- Whether the 30/38-ID table is 16-bit, 32-bit, or `(qid, flags)` pairs; the
  scanner should cover the documented variants.

## 10. Acceptance

- Host unit test passes.
- Small live run produces a valid SD log and clean stock return.
- Full run produces hit addresses/windows for offline disassembly, or a
  documented negative result.
- No camera memory writes; no feature changes.

## 11. Implementation status (2026-11-28)

Host core:

- `include/lantern_scan.h`, `modules/lantern_scan.c`
- `host_test/scan_host_test.c`
- `make -C s5ii_os scan-test` — all cases pass

Kernel integration:

- `kernel/kern_scan.c` — bounded app-region scan instrument
- `scan` recipe verb: `scan` (1 MiB default) or `scan full` (17.7 MB)
- writes only `\DATA\APPSCAN.TXT`
- `rigctl run app-scan` / `app-scan-full` builtins
- no Home/module-count change; v0.4 registry stays at 4 modules

Build/verification:

- `BULB.TXT` **410,624 B**, SHA-256 `be8ab76ab15ccbcc7ecc636e91cfb31d9b8adb2e2ff778cbaf44468e25ed2cf6`
- layout audit: 0 undefined symbols, 0 FP/NEON, 0 LSE
- `make -C s5ii_os audit test hil` — **13/13 HIL gates pass**
- standalone `DOOM.TXT` unchanged

Live 1 MiB run (2026-11-28):

- Booted the scanner build, ran `mark app_scan_start; scan; status`,
  `steps_ok=3`, clean shutdown.
- Range `0x1_1CA3_9000..0x1_1CB3_9000`, 1,048,576 bytes.
- **0 hits**, not truncated.
- Log: `\DATA\APPSCAN.TXT` (75 B, SHA
  `66dbf4d017d03fb2eab5219088cde17abd25467ce249d02b8ce3c7e19f8cf89d`).
- Evidence: [`evidence/app_scan_live_1m_2026-11-28.md`](../../../research/evidence/app_scan_live_1m_2026-11-28.md).

Not done:

- The remaining 16.9 MB of the documented region has not been scanned.
- A full-scan retry was attempted; the USB link wedged after the boot trigger,
  and a host reset did not recover it. No full-scan log was written.
- The card now carries the scanner build; the v0.4 build backup is
  `s5ii_os/build/BULB.v0.4.407520.bin`.
- The full scan (`app-scan-full`) remains pending a stable boot/recipe run.
