# RTOS Dump Analysis — Neon Task

**Status:** ready for handoff  
**Scope:** host-side static analysis of the 261 MB `rtdump.bin`. No camera,
USB, PTP, rig/rigctl, or device writes. No patch or feature-enablement design.

## Input

- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
  — **261,100,784 B**, SHA-256
  `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`
- [`s5ii_rtdump_full_ranges.json`](../../../research/tables/rtdump/s5ii_rtdump_full_ranges.json)
  — chunk file offsets, VA starts, lengths, range names
- `RTDMP.TXT` — per-chunk manifest
- `netvalue_table_1e757000.bin`
  — 16 KiB table window
- `psm_mode_table.tsv` (179 modes)
- `research/evidence/codec_parity_modes_2026-11-28.csv` (86 S5 IIX-only modes)
- `MC8223_allmenu.xml`, `MC8223X_allmenu.xml`
- Existing reports:
  `RTOS_CODEC_GATE_REPORT.md`, `S5II_DORMANT_TABLE_REPORT.md`,
  `evidence/rtdump_full_2026-11-28.md`

## Goal

Analyze the **whole image**, not just the known table cluster:

1. Build a reliable file-offset ↔ VA ↔ range index.
2. Find every `u16 v, u16 v|0x8000` table group in the image.
3. Map each group to NetType/modes and the 86-mode CSV.
4. Find code xrefs/readers of the table bases.
5. Locate the model/feature check and the PTP `0x06000013`/`0x201D` path.
6. Produce an evidence-backed report and reusable tools.

## Work plan

### Phase 1 — Index

- Implement `tools/instruments/rtdump_index.py`:
  - load the ranges JSON
  - `file_off <-> va` conversion
  - range lookup
  - chunked search helpers (`find_u32`, `find_u16_pair`, `find_ptr64`)
- Verify the index against known points (table at VA `0x1_1E757050`,
  `0x201D` app hit, program start).

### Phase 2 — Table discovery

- Scan the full image for aligned `u16 v, u16 (v|0x8000)` pairs with
  `v < 0x8000`.
- Group contiguous pairs; record file offset, VA, count, sentinel boundaries.
- For each group, count matches against:
  - `psm_mode_table.tsv` `net_value` by `net_type`
  - qid (`id_hex`)
  - the 38 MOV PTP list
  - the 86 S5 IIX-only CSV
- Output `tables.json` / `tables.csv` with group ID, VA, values, matched
  modes, unmatched values, and confidence.
- Classify each group by dominant NetType (MOV, ProRes, MP4, mixed, unknown).

### Phase 3 — Xrefs and readers

- Search for 64-bit little-endian pointers to each group base and nearby bases.
- Search for AArch64 ADRP/ADD pairs that resolve to those VAs (if feasible).
- Disassemble windows around every xref; identify:
  - table reader / validator loop
  - sentinel handling (`0xFFFF`)
  - model or feature comparison
  - callers and task context
- Record exact VAs/file offsets for each finding.

### Phase 4 — PTP path

- Search for `0x06000013` as:
  - aligned 32-bit literal
  - `movz`/`movk`-style immediate construction
  - nearby `0x201D` / `InvalidParameter` patterns
- Analyze the aligned `0x201D` app hit at VA `0x1_1E6C6C54`.
- Distinguish false positives from a real handler; mark unknown if unresolved.

### Phase 5 — Structure comparison

Compare against the S5-unlocker structures:

- live movie-quality table
- validator whitelist
- master ROM-in-RAM template
- active MOV source template
- live UI menu buffer
- recording-limit getter

For each: candidate S5 II VA/file offset, evidence, confidence.

### Phase 6 — Report

Write `RTDUMP_ANALYSIS_REPORT.md` with:

- image/index verification
- table group inventory and mode mapping
- xref/reader map
- model-gate findings
- PTP-path findings
- S5-unlocker structure comparison
- explicit unknowns and next read-only steps
- no patch design, no feature-enablement claim

## Deliverables

- `tools/instruments/rtdump_index.py`
- `tools/instruments/rtdump_tables.py`
- `tools/instruments/rtdump_xrefs.py` (optional if time-limited)
- `dumps/full_ram_dump_261MB_2026-11-28/tables.json` / `tables.csv`
- `s5ii_os/RTDUMP_ANALYSIS_REPORT.md`

## Acceptance

- Offset ↔ VA mapping is verified against at least three known points.
- Every located pair group is listed with count and mapped modes.
- Xrefs/readers are either identified with exact addresses or explicitly
  marked unknown.
- `0x06000013`/`0x201D` findings separate proven evidence from false positives.
- No camera/USB/PTP/rig execution; no device writes; no patch design.
- Tools are host-tested or dry-run verified; existing `audit test hil` remains
  green.

## Constraints

- Host-side static analysis only.
- Do not modify `rtdump.bin`.
- Use chunked/mmap reads; do not reload the 261 MB image repeatedly.
- Cite file offsets and VAs for every claim.
- Mark **proven / inferred / unknown**.
- Avoid “unlock,” “bypass,” “enable,” or patch-design framing. This is an
  architecture and evidence report.

## External briefing notes (Kimi/DeepSeek)

A separate briefing describes a **full flash dump** with Linux 4.19.124,
zboot, DTB, SquashFS, eepfix, and compressed `compress_pr`. Do **not** assume
those are in this `rtdump.bin`.

This image is **RTOS code/data only**:

- `program`, `bss`, `heap`, `app`
- no Linux/zboot/DTB/SquashFS
- no eepfix
- no compressed `compress_pr`

Useful parts of that briefing to reuse here:

- WP1 Phase E structure: cmd2 → subscriber → NetType/NetValue → table →
  validator → encoder.
- WP2 backend matrix: per-family proof of encoder/config presence or absence.
- String-driven RE: resolve source/function names from the embedded debug
  strings before reading assembly.
- The verified address map entries that match this image.

Do not import into this task:

- WP0 `compresspr` decompressor (no compressed segment in this image).
- WP4 boot-hook site selection (separate track).
- WP5 eepfix catalog (not in this image).
- “Unlock/enable” framing; use “characterize/map/validate.”

If a genuine full flash dump arrives, treat it as a **new artifact**: verify
its hash/partition table and confirm the Linux/zboot/DTB/SquashFS/eepfix
contents before running WP0. Do not merge it with this RTOS image.
