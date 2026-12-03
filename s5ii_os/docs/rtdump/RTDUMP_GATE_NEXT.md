# RTOS Whitelist/UI Gate — Follow-up Analysis

**Status:** ready for handoff  
**Scope:** host-side, read-only static analysis of the existing 261 MB image.
No camera, USB, PTP, rig/rigctl, or device writes. No patch or install design.

## Input

- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
- [`RTDUMP_ANALYSIS_REPORT.md`](RTDUMP_ANALYSIS_REPORT.md)
- [`dumps/full_ram_dump_261MB_2026-11-28/tables.json`](../../../research/tables/rtdump/tables.json) / `tables.csv`
- `psm_mode_table.tsv`
- `research/evidence/codec_parity_modes_2026-11-28.csv` (86 S5 IIX-only modes)
- `MC8223_allmenu.xml`, `MC8223X_allmenu.xml`
- Existing tools: `rtdump_index.py`, `rtdump_tables.py`, `rtdump_xrefs.py`

## Key established facts

- `P000`–`P004` are internal RTOS movie-quality IDs; 179 pairs, 147 unique.
- The master RTOS table at `0x1_0FA4_ECE0` has 459 × 40-byte records.
- 147 IDs are whitelisted; 312 excluded.
- **All 55 ProRes entries** and **all 61 MOV entries ≥300 Mbps** are present in
  the master table and 0 are whitelisted.
- ProRes UI templates (`0x1_0FA0_13F8`, `0x1_0FA0_14E8`, `0x1_0FA0_1738`) and
  an 818-row encoder bitrate table (`0x1_1E6C_47FC..0x1_1E6D_07B4`) exist.
- The four `ModelNumber` readers are metadata, not codec gates.
- Gate functions: master lookup `0x1_1D06_1880`, whitelist validator
  `0x1_1D00_1820`, container+whitelist `0x1_1D00_1B20`, fallback
  `0x1_1D00_1C40`, UI builder `0x1_1CB4_A120`.

## Goals

1. **Decode the master 40-byte records.**
   - Produce `master_459.csv` with internal ID, `f1`, raster/fps/bitrate fields,
     flags, whitelist status, and mapped `psm` mode where possible.
   - Clearly separate proven fields from inferred fields.

2. **Map all 86 S5 IIX-only modes.**
   - Internal RTOS ID, `f1`, bitrate, raster/fps, whitelist group/status, UI
     template entry, and encoder-family evidence.
   - Identify any mode that cannot be mapped; mark unknown.
   - Produce `iix_mode_map.csv`.

3. **Disassemble the gate/UI path.**
   - `0x1_1D00_1820`, `0x1_1D00_1B20`, `0x1_1D00_1C40`, `0x1_1D06_1880`,
     `0x1_1CB4_A120`, `0x1_1CCD_0540`.
   - Pseudocode for the 3–8 most decision-relevant functions.
   - Identify the exact membership/selection checks and the UI visibility stamp.
   - Distinguish RTOS on-camera UI from Linux-side menu XML; state which layer
     is authoritative for the camera menu.

4. **Encoder/backend matrix.**
   - For All-I 400/600/800 and ProRes families, identify backend evidence:
     encoder tasks, pipe configuration, bitrate table rows, profile strings,
     and code paths.
   - Classify each family: present-but-gated / config-delta / backend-absent /
     unknown.

5. **Minimal volatile one-mode test plan.**
   - Pick one mode with the strongest evidence (prefer one 400 Mbps All-I or one
     ProRes C4K mode).
   - Specify exact preconditions, expected menu/validator change, read-only
     verification, auto-restore, and stop conditions.
   - Plan only; no execution, no patch bytes as an install recipe.

## Deliverables

- `s5ii_os/RTDUMP_GATE_REPORT.md`
- `dumps/full_ram_dump_261MB_2026-11-28/master_459.csv`
- `dumps/full_ram_dump_261MB_2026-11-28/iix_mode_map.csv`
- Optional `gate_map.json` with function/table addresses and checks.

## Acceptance

- All 459 master records parsed; all 86 IIX modes mapped or explicitly unknown.
- Gate/UI functions have pseudocode and exact addresses.
- Backend matrix has one line of evidence per family.
- One-mode test plan has preconditions, restore, and stop conditions.
- No camera/USB/writes; no patch/install design.
- Every claim marked proven / inferred / unknown.

## Constraints

- Host-side static analysis only; do not modify `rtdump.bin`.
- No `op 0x76`/`0x9C`, no camera writes in this task.
- Avoid “unlock/enable/bypass” framing; use “characterize/map/validate.”
