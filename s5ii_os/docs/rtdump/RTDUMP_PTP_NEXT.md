# RTOS PTP Setter / QID Map — Follow-up Task

**Status:** ready for handoff  
**Scope:** host-side, read-only static analysis of the existing 261 MB RTOS
image. No camera, USB, PTP, rig/rigctl execution, no device writes, and no patch
or install design.

## Input

- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
  — 261,100,784 B, SHA-256
  `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`
- [`RTDUMP_GATE_REPORT.md`](RTDUMP_GATE_REPORT.md)
- [`RTDUMP_GATE_REVIEW.md`](RTDUMP_GATE_REVIEW.md)
- [`dumps/full_ram_dump_261MB_2026-11-28/gate_map.json`](../../../research/tables/rtdump/gate_map.json)
- [`dumps/full_ram_dump_261MB_2026-11-28/master_459.csv`](../../../research/tables/rtdump/master_459.csv)
- [`dumps/full_ram_dump_261MB_2026-11-28/iix_mode_map.csv`](../../../research/tables/rtdump/iix_mode_map.csv)
- PTP evidence:
  - [`evidence/ptp_quality_mov_2026-11-28.json`](../../../research/evidence/ptp_quality_mov_2026-11-28.json)
  - [`evidence/ptp_quality_mov_any_2026-11-28.json`](../../../research/evidence/ptp_quality_mov_any_2026-11-28.json)
  - `evidence/ptp_core0_dump_2026-11-28/`
- Existing tools: `rtdump_index.py`, `rtdump_tables.py`, `rtdump_xrefs.py`,
  `rtdump_gate.py`

## Established facts

- `0x1_0FA4_ECE0` is the 459 × 40-byte master quality table.
- `0x1_1D00_1820` is the whitelist validator; `0x1_1D00_1B20` adds the
  container check; `0x1_1D00_1C40` is the fallback selector.
- `0x1_1D06_1880` is the master lookup.
- `0x0296` maps to internal `0x0116`; `0x0116` is in `P002` but not in the PAL
  MOV UI template `0x1_0FA0_0808`.
- `0x00A2` is absent from `P001`.
- The `0x06000013` / `0x9409` setter and the external QID → internal-ID
  translation remain unmapped.

## Goals

1. **Locate the property setter.**
   - Follow the Core 0 PTP chain (`0x1_1D12_7C10` / `0x1_1D3B_2010` / `TSK1156`)
     and find the handler for property `0x06000013` / opcode `0x9409`.
   - Identify the exact validation call before the value is stored.

2. **Map the external QID translation.**
   - Find the table or function that converts `psm`/PTP QIDs such as `0x0296`,
     `0x017A`, `0x01E4` to internal master-table IDs.
   - Record whether the translation is table-driven, arithmetic, or
     descriptor-driven.

3. **Resolve the setter gate.**
   - Determine whether the setter calls `0x1_1D00_1820`, `0x1_1D00_1B20`,
     a separate descriptor list, or another check.
   - State whether `0x0296` (`0x0116`) should be accepted or rejected by the
     stock setter, with byte/disassembly evidence.
   - State the same for `0x00A2` and one ProRes QID (`0x01E6`).

4. **Map the ProRes container gate.**
   - Trace `fmt==9` handling and how the active container selects the ProRes UI
     template. Identify what would still block ProRes after whitelist/UI.

5. **Update the gate index.**
   - Add the setter, translation table/function, and validation call to
     `gate_map.json` (or a new `gate_map_ptp.json`).
   - Keep every claim labeled proven / inferred / unknown.

## Deliverables

- `s5ii_os/RTDUMP_PTP_REPORT.md`
- `dumps/full_ram_dump_261MB_2026-11-28/gate_map_ptp.json`
- Any small read-only script additions under `tools/instruments/`

## Acceptance

- Setter entry point and validation call have exact VAs and file offsets.
- External QID → internal-ID mapping is shown with a table or a proven formula.
- `0x0296`, `0x00A2`, and `0x01E6` each have a predicted setter outcome with
  evidence.
- ProRes `fmt==9` gate is mapped or explicitly marked unknown.
- No camera/USB/PTP/rig execution; no device writes; no patch design.
- Existing `make -C s5ii_os audit test hil` remains green.

## Constraints

- Host-side static analysis only; do not modify `rtdump.bin`.
- Use chunked/mmap reads; do not reload the 261 MB image repeatedly.
- Avoid “unlock/enable/bypass” framing; use “characterize/map/validate.”
- Keep the report strictly technical.
