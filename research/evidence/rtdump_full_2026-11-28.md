# Full RTOS Code/Data Dump — 2026-11-28

**Body:** DC-S5M2 (`MC8223`, FW 3.7)  
**Build:** `BULB.TXT` 420,496 B, SHA-256
`c6a7988a5ab1c56c80d5dce0e42b554d6b5d2a0b3cf427fb911b3251045fb271`  
**Mode:** Service Mode, read-only; SD-only writes

## Run

- Range plan: `program` 77.16 MiB, `bss` 54.90 MiB, `heap` 66.36 MiB,
  `app` 50.59 MiB.
- **64 chunks × 4 MiB** (last chunk short): **261,100,784 bytes** total.
- `dump_errors=0`; clean `CLEAN_EXIT`.
- The run resumed from the 4-chunk smoke state and completed all 64 chunks.

## Image

Canonical location: `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`.

- `rtdump.bin` — **261,100,784 B**
- SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`
- Range map: `s5ii_rtdump_full_ranges.json`
- Manifest: `RTDMP.TXT`; state: `DUMP.STATE`

FNV verification: **22 / 64 chunks** mismatched. Fresh 4 KiB samples at
several offsets matched the SD data; the manifest FNV is a pre/post-write
snapshot of dynamic memory, not a strict image checksum. The host tool supports
`--allow-mismatch` and records per-chunk `fnv_ok`.

## Key findings

### 1. `0x06000013` is not a raw literal in these ranges

- 7 raw hits, **all unaligned**; 0 aligned 4-byte hits.
- The aligned-looking cluster at VA `0x1_1F068000` is an 8-byte
  `{u32 id, u32 value}` table; the hits cross entry boundaries and are false
  positives.
- The PTP property constant is likely built in code (e.g. `movz/movk`) or
  stored outside the dumped ranges, not as a plain 32-bit literal.

### 2. Correction: internal RTOS quality IDs, not NetValues

A later full analysis corrected this section:

- `P000`–`P004` are **Internal RTOS Movie-Quality IDs**, not `psm`
  `NetValue`s and not PTP QIDs.
- The first pair begins at VA `0x1_1E757060` (file offset `0xE388550`), not
  `0x1_1E757050`.
- All 179 pairs resolve into the **Master RTOS Movie-Quality Table** at
  `0x1_0FA4_ECE0` (`program`, 459 × 40-byte records, sentinel `0x81FA`).
- **147** unique IDs are whitelisted; **312** are excluded.
- **All 55 ProRes entries are present in the master table and 0/55 are
  whitelisted.**
- **All 61 MOV entries at ≥300 Mbps are present in the master table and 0/61
  are whitelisted** (20×300M, 16×400M, 11×600M, 14×800M).
- ProRes UI menu templates and an 818-row encoder bitrate table are present in
  the S5 II image.
- The four `ModelNumber` readers are metadata/header serializers; none gate
  the codecs.

This means the S5 II has the mode rows and strong backend evidence, but the
active whitelist/UI selection excludes the IIX families. The gate is static
whitelist/UI selection, not an absent master table.

### 3. `0x201D`

- 24 raw hits; 7 aligned.
- The app hit at `0x1_1E6C6C54` is a **false positive**: a sequential record ID
  inside the 60-byte bitrate table, not a PTP rejection.
- A real `PTP_RC_InvalidParameter` store exists at `0x1_1F8B_E9D0` in
  `ptp_command_p.c`, but belongs to an ObjectHandle/file-read handler, not the
  `0x06000013`/`0x9409` property setter.
- The RTOS remote setter is now mapped (`0x1_1D29_9F90` → `0x1_1D29_8600` →
  `0x1_1D29_9428`); it enforces master existence, container/whitelist, and a
  live UI `vis==4` check. The external QID↔internal-ID translation remains
  outside the RTOS dump.

### 4. Strings

- `Quality` — 10 hits (app)
- `PTP` — 3 hits (app)
- `USB` — 20 hits (app)
- `prop` — 1 hit (app)
- `videoquality` — 0 hits

## Follow-up analysis

Completed:

1. All 459 × 40-byte master records decoded.
2. All 86 IIX modes mapped 1-to-1 to internal IDs; 85 excluded, 1 whitelisted
   but absent from every UI template.
3. `0x1_1D00_1820` / `0x1_1D00_1B20` / `0x1_1D00_1C40` and the
   `MenuDispSet.c` builder disassembled.
4. All-I and ProRes backend evidence mapped; ProRes silicon status remains
   unknown.
5. RTOS remote setter mapped; all three stock PTP probes (`0x0296`, `0x00A2`,
   `0x01E6`) are predicted to return `2`/`0x201D`.
6. ProRes `fmt==9` container gate mapped: `0x09` is absent from the live format
   buffer, and the `+0x5AD2` runtime flag is clear.
7. **Stage 2b live test PASSED (2026-11-28):** a three-region volatile
   substitution exposed `0x00A2`; the S5 II produced a validated C4K 29.97p
   400 Mbps All-I clip (H.264 High 4:2:2 Intra, 10-bit, 195/195 I-frames).
   The regions were restored; see
   [`STAGE2B_RESULT.md`](../../s5ii_os/docs/stages/STAGE2B_RESULT.md).

Next offline:

1. Map UI-buffer rebuild triggers and whether a `vis=4` entry survives refresh.
2. Map the writers of `0x1_1608_CBE0 + 0x5AD2` and the ProRes media gate.
3. If a Core-0 Linux image becomes available, map the external QID translation.

Reports:

- [`RTDUMP_GATE_REPORT.md`](../../s5ii_os/docs/rtdump/RTDUMP_GATE_REPORT.md)
- [`RTDUMP_PTP_REPORT.md`](../../s5ii_os/docs/rtdump/RTDUMP_PTP_REPORT.md)
- [`RTDUMP_GATE_REVIEW.md`](../../s5ii_os/docs/rtdump/RTDUMP_GATE_REVIEW.md)
- [`RTDUMP_PTP_NEXT.md`](../../s5ii_os/docs/rtdump/RTDUMP_PTP_NEXT.md)

The earlier findings and tools are in
[`RTDUMP_ANALYSIS_REPORT.md`](../../s5ii_os/docs/rtdump/RTDUMP_ANALYSIS_REPORT.md).

## Artifacts

- `rtdump.bin` — 261,100,784 B
- [`s5ii_rtdump_full_ranges.json`](../tables/rtdump/s5ii_rtdump_full_ranges.json)
- `netvalue_table_1e757000.bin` — 16 KiB window
- `RTDMP.TXT`, `DUMP.STATE`

## Safety

Read-only camera memory; SD-only writes; no flash/EEPROM/calibration/boot-chain
writes. The card currently carries the dump build and the 261 MB dump; the v0.4
build backup is at `s5ii_os/build/BULB.v0.4.407520.bin`.
