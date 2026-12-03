# RTOS Next-Gate Map — 600/800 Mbps All-I and ProRes

**Status:** ready for handoff  
**Scope:** host-side, read-only static analysis of the existing 261 MB RTOS
image. No camera, USB, PTP, rig/rigctl execution, no device writes, and no
patch execution.

## Context

Stage 2b passed on 2026-11-28. A three-region volatile substitution exposed
`0x00A2` (`0x017A`, C4K 29.97p 400 Mbps All-I) and the S5 II produced a
validated clip:

- 4096×2160, H.264 High 4:2:2 Intra, 10-bit, 29.97p
- 399,875,253 bps
- 195/195 I-frames
- clean MOV finalization

Evidence: [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md),
`evidence/clips/PS528801.MOV`,
[`evidence/stage2b_clip_validation_2026-11-28.json`](../../../research/evidence/stage2b_clip_validation_2026-11-28.json).

The write gate is now proven as:

1. master-table existence,
2. container + `P000`–`P004` whitelist,
3. live UI buffer entry with `vis == 4`.

The tables are packed; there is no free slot. Any new mode requires a
substitution, not an append.

## Inputs

- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
- [`RTDUMP_GATE_REPORT.md`](RTDUMP_GATE_REPORT.md)
- [`RTDUMP_PTP_REPORT.md`](RTDUMP_PTP_REPORT.md)
- [`RTDUMP_GATE_REVIEW.md`](RTDUMP_GATE_REVIEW.md)
- [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md)
- `master_459.csv`, `iix_mode_map.csv`, `gate_map.json`, `gate_map_ptp.json`
- `psm_mode_table.tsv`, `codec_parity_modes_2026-11-28.csv`
- Existing tools: `rtdump_index.py`, `rtdump_tables.py`, `rtdump_xrefs.py`,
  `rtdump_gate.py`, `rtdump_ptp.py`

## Work package A — 600/800 Mbps All-I substitution map

For every remaining All-I mode in the 86-mode CSV:

1. Record internal ID, master VA/offset, `f1`, raster, fps, Mbps, GOP/profile,
   whitelist group (if any), and current template presence.
2. Identify the exact **P00x pair** that would be replaced, and the exact
   **UI-template 16-byte slot** that would be replaced.
   - Prefer sacrificial entries that are not in the active MOV template or are
     hidden bit-15 alternates.
   - Record the original bytes and proposed bytes.
   - Check that the substitution does not collide with another mode or break a
     sentinel/pair.
3. Map the bitrate-table rows and `RCP_MODE_*` strings for each candidate.
4. Identify any additional firmware checks: thermal, media speed, USB-SSD,
   APS-C crop, recording-limit, or encoder-config deltas.
5. Rank one **600 Mbps** and one **800 Mbps** candidate for the next live test,
   with:
   - exact addresses and original/proposed bytes,
   - expected stock/patched gate result,
   - known thermal/bandwidth risks,
   - pass/fail criteria.

## Work package B — ProRes go/no-go map

Focus on one C4K ProRes 422 candidate and one 5.8K 17:9 candidate.

1. **Format gate:** map the live Recording File Format buffer
   `0x1_0F9F_EF48` and its template. Can `0x09` replace an existing entry
   (for example MP4 Lite `0x0B`) without breaking the menu? Record exact bytes.
2. **Runtime flag:** map the writers and readers of
   `0x1_1608_CBE0 + 0x5AD2` and determine what state would be required.
3. **Whitelist:** identify the exact `P00x` pair substitutions needed for the
   selected ProRes IDs. There are 42 UI-template entries but 0 whitelisted.
4. **Container/quality fallback:** trace `0x1_1D03_0080` /
   `0x1_1D00_1C40` when switching to `fmt==9`; determine whether a valid
   quality can settle after the substitution.
5. **Media / USB-SSD gate:** locate any firmware check that requires USB-SSD or
   a minimum card speed for ProRes, and state whether it is a hard gate.
6. **Silicon evidence:** summarize firmware evidence for the ProRes IP block
   and separate “firmware path present” from “SoC block enabled.”
7. Produce a **go/no-go** verdict for a future volatile ProRes test, with the
   minimal substitution set and the unresolved risks.

## Deliverables

- `s5ii_os/RTDUMP_NEXT_GATE_REPORT.md`
- `dumps/full_ram_dump_261MB_2026-11-28/next_gate_map.json`
- `dumps/full_ram_dump_261MB_2026-11-28/next_gate_candidates.csv`
- Any small read-only analysis additions under `tools/instruments/`

## Acceptance

- Every remaining All-I mode has an exact substitution candidate or an explicit
  “no safe slot” result.
- One 600 Mbps and one 800 Mbps candidate are ranked with exact bytes and
  risks.
- ProRes has a format/flag/whitelist/fallback/media/silicon map and a clear
  go/no-go verdict.
- No camera/USB/PTP/rig execution; no device writes; no patch execution.
- Every claim marked proven / inferred / unknown.
- Existing `make -C s5ii_os audit test hil` remains green.

## Constraints

- Host-side static analysis only; do not modify `rtdump.bin`.
- Use chunked/mmap reads; do not reload the 261 MB image repeatedly.
- Address/byte tables are planning evidence, not an install recipe.
- Avoid “unlock/enable/bypass” framing; use “characterize/map/validate.”
- Keep the report strictly technical.
