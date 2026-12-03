# App-Region Scan — Live 1 MiB Run

**Date:** 2026-11-28  
**Body:** DC-S5M2 (`MC8223`, FW 3.7)  
**Build:** `BULB.TXT` 410,624 B, SHA-256
`be8ab76ab15ccbcc7ecc636e91cfb31d9b8adb2e2ff778cbaf44468e25ed2cf6`  
**Mode:** Service Mode (`04DA:2370`); read-only scan; SD-only output

## Run

- Booted the scanner build via the existing volatile loader.
- Ran the `app-scan` recipe:
  - `mark app_scan_start`
  - `scan` (1 MiB safety window)
  - `status`
- Recipe result: `steps_ok=3`, `steps_err=0`, `result_vocab=OK`.
- Clean shutdown requested; stock anchors verified.

## Scan range

`0x1_1CA3_9000 .. 0x1_1CB3_9000` (1,048,576 bytes).

## Result

`APPSCAN.TXT` (75 B, SHA-256
`66dbf4d017d03fb2eab5219088cde17abd25467ce249d02b8ce3c7e19f8cf89d`):

```
APPSCAN v1
start=0x11ca39000 len=0x100000 bytes=1048576 hits=0 truncated=0
```

**No hits** in the first 1 MiB:

- no `0x06000013`
- no `0x201D`
- no 30/38-ID MOV sequence
- no three-ID run
- no `qid/0x8000` pair
- no matching ASCII strings

## Interpretation

This is a valid negative result for the **first 1 MiB only**. It does not cover
the rest of the 17.7 MB region or the veneer targets spread across it. The scan
instrument itself is proven end-to-end: boot, read, SD write, clean shutdown.

## Caveats

- The 1 MiB window is at the start of the region; the PTP handler may be deeper.
- The full 17.7 MB range has not been scanned.
- No camera memory writes; only `\DATA\APPSCAN.TXT` was written.
- The SD card now carries the scanner build, not the v0.4 build; the v0.4
  backup is at `s5ii_os/build/BULB.v0.4.407520.bin`.

## Full-scan retry (same date)

A full `app-scan-full` retry was attempted:

- `rig.py boot --execute` armed and triggered the handler; the trigger RX
  timed out, as usual.
- The USB link then wedged; `rig.py status` timed out.
- A host `dev.reset()` succeeded but did not recover the link; status still
  timed out.
- No recipe was sent and no full-scan log was written. The 1 MiB
  `APPSCAN.TXT` on the card is unchanged.

The camera needs a power cycle / battery pull. The retry is not counted as a
full-scan result.

## Next

- Run `app-scan-full` (17.7 MB) later with a more robust boot/recipe sequence,
  or scan a targeted sub-window based on the veneer targets.
