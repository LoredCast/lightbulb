# App-Region Veneer Probe — Partial

**Date:** 2026-11-28  
**Body:** DC-S5M2 (`MC8223`, FW 3.7)  
**Mode:** Service Mode (`04DA:2370`)  
**Scope:** read-only `op 0x48` reads. No writes.

## Target

The secondary application code region:

- `0x1_1CA3_9000..0x1_1DB1_9000+` (17.7+ MB)
- Reached via 76 AArch64 long-branch veneers at
  `0x1_0F93_6F94..0x1_0F93_7F80`

The veneer table was read (1,536 B) and all 76 targets decoded. Examples:

- `0x1_1CA3_91A8`, `0x1_1CA3_91E0`
- `0x1_1D4E_1280 .. 0x1_1D4E_69A0`
- `0x1_1DAE_46C0 .. 0x1_1DAE_5700`
- `0x1_1DB1_2DF0 .. 0x1_1DB1_8D50`

The full target list is in
[`app_targets_256_manifest.json`](app_region_probe_2026-11-28/app_targets_256_manifest.json).

## Partial read

Read 0x100 bytes at each target, sequentially, in one camera session. The USB
device disconnected at target 39 (`0x1_1D4E_2C70`), after 9,984 bytes.

Search across the 39 captured windows:

- `0x06000013` little-endian: **0 hits**
- `0x201D` little-endian: **0 hits**
- First five 16-bit MOV allowlist IDs: **0 hits**
- ASCII `videoquality`, `Quality`, `PTP`, `USB`, `prop`: **0 hits**

## Interpretation

The veneer entry points are real app code, but a 0x100-byte window is only a
prologue. Literal pools, property tables, and larger functions may sit farther
into each target. The PTP handler may also be an internal app function rather
than a veneer entry.

This is a negative result for the shallow entry windows, not evidence that the
constants are absent from the 17.7 MB region.

## Why it stopped

The camera dropped off USB at target 39 and did not re-enumerate. A power cycle
is required before further reads.

## Next options

1. **Resume the veneer probe** in smaller batches with a power cycle between
   sessions, using larger windows only on promising targets.
2. **Live scanner payload** over the whole 17.7 MB region: read-only memory
   scan for `0x06000013`, `0x201D`, the 30-ID sequence, and `qid/0x8000`
   pairs, with hits written to SD. This is Class V (executes a payload, writes
   only SD logs).
3. **Stop** if the region is not worth the camera time.

## Artifacts

- `app_veneers.bin` — 76 veneer
  entries, 1,536 B
- `app_targets_256.bin` —
  39 × 0x100 target windows, 9,984 B
- [`app_targets_256_manifest.json`](app_region_probe_2026-11-28/app_targets_256_manifest.json)
  — target list, offsets, hashes, failure point
