# Neon Input Manifest — Persistence & USB-SSD Map

**Task:** [`RTDUMP_PERSIST_USBSSD_NEXT.md`](RTDUMP_PERSIST_USBSSD_NEXT.md)  
**Mode:** host-side, read-only static analysis. No camera/USB/PTP/rig execution,
no device writes, no patch execution.

**Bundle:** give Neon the whole `s5ii_os/` tree, plus the repo-root files
marked **(root)** below. Paths are relative to `s5ii_os/` unless marked
root.

## Required

| File | Why |
|---|---|
| [`RTDUMP_PERSIST_USBSSD_NEXT.md`](RTDUMP_PERSIST_USBSSD_NEXT.md) | Task definition and acceptance criteria |
| `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin` | 261 MB plaintext RTOS image; source of all code/data claims |
| [`dumps/full_ram_dump_261MB_2026-11-28/s5ii_rtdump_full_ranges.json`](../../../research/tables/rtdump/s5ii_rtdump_full_ranges.json) | File-offset ↔ VA ↔ range mapping |
| `dumps/full_ram_dump_261MB_2026-11-28/RTDMP.TXT` | Per-chunk manifest and FNV status |
| [`RTDUMP_NEXT_GATE_REPORT.md`](../rtdump/RTDUMP_NEXT_GATE_REPORT.md) | 600/800M and ProRes gate map, exact substitution slots, USB-SSD gate callers |
| [`dumps/full_ram_dump_261MB_2026-11-28/next_gate_candidates.csv`](../../../research/tables/rtdump/next_gate_candidates.csv) | 48-row candidate table with exact slots/bytes/gates |
| [`dumps/full_ram_dump_261MB_2026-11-28/next_gate_map.json`](../../../research/tables/rtdump/next_gate_map.json) | Machine-readable next-gate map |
| [`RTDUMP_GATE_REPORT.md`](../rtdump/RTDUMP_GATE_REPORT.md) | Master table, 86-mode map, whitelist/UI gate |
| [`RTDUMP_PTP_REPORT.md`](../rtdump/RTDUMP_PTP_REPORT.md) | RTOS setter, three-gate chain, `fmt==9` path |
| [`RTDUMP_GATE_REVIEW.md`](../rtdump/RTDUMP_GATE_REVIEW.md) | Staged experiment history and review |
| [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md) | 400M All-I produced result |
| [`STAGE3A_RESULT.md`](../stages/STAGE3A_RESULT.md) | ProRes menu/commit result and persistent-setting side effect |
| [`STAGE3B_RESULT.md`](../stages/STAGE3B_RESULT.md) | FHD ProRes 422 produced result and reset behavior |
| [`dumps/full_ram_dump_261MB_2026-11-28/master_459.csv`](../../../research/tables/rtdump/master_459.csv) | 459 master records |
| [`dumps/full_ram_dump_261MB_2026-11-28/iix_mode_map.csv`](../../../research/tables/rtdump/iix_mode_map.csv) | 86 IIX-mode mapping |
| [`dumps/full_ram_dump_261MB_2026-11-28/gate_map.json`](../../../research/tables/rtdump/gate_map.json) | Master/UI/PTP gate index |
| [`dumps/full_ram_dump_261MB_2026-11-28/gate_map_ptp.json`](../../../research/tables/rtdump/gate_map_ptp.json) | PTP setter and descriptor map |
| `MC8223_allmenu.xml` **(root)** | S5 II menu context |
| `MC8223X_allmenu.xml` **(root)** | S5 IIX menu comparison |

## Tools to run

| Tool | Use |
|---|---|
| [`tools/instruments/rtdump_index.py`](../../tools/instruments/rtdump_index.py) | VA ↔ file offset, chunked search, AArch64 disassembly |
| [`tools/instruments/rtdump_tables.py`](../../tools/instruments/rtdump_tables.py) | Packed/strided table discovery |
| [`tools/instruments/rtdump_xrefs.py`](../../tools/instruments/rtdump_xrefs.py) | `ptr64`, ADRP+ADD, MOVZ/MOVK scanners |
| [`tools/instruments/rtdump_gate.py`](../../tools/instruments/rtdump_gate.py) | Master table / 86-mode / gate regeneration |
| [`tools/instruments/rtdump_ptp.py`](../../tools/instruments/rtdump_ptp.py) | Setter/format-gate verifier |
| [`tools/instruments/rtdump_next_gates.py`](../../tools/instruments/rtdump_next_gates.py) | 44 All-I + ProRes next-gate generator |

## Supporting evidence (small JSONs; no clips needed)

| File | Why |
|---|---|
| [`evidence/stage2b_clip_validation_2026-11-28.json`](../../../research/evidence/stage2b_clip_validation_2026-11-28.json) | 400M All-I clip proof |
| [`evidence/stage3b_prores_clip_validation_2026-11-28.json`](../../../research/evidence/stage3b_prores_clip_validation_2026-11-28.json) | FHD ProRes clip proof |
| [`evidence/stage3a_prores_menu_2026-11-28.json`](../../../research/evidence/stage3a_prores_menu_2026-11-28.json) | ProRes menu/commit patch log |
| [`evidence/stage2b_ntsc_400m_2026-11-28.json`](../../../research/evidence/stage2b_ntsc_400m_2026-11-28.json) | 400M patch log |
| `psm_mode_table.tsv` **(root)** | 179-mode Linux table / NetValue context |
| [`evidence/codec_parity_modes_2026-11-28.csv`](../../../research/evidence/codec_parity_modes_2026-11-28.csv) | 86 IIX-only mode inventory |
| `s5ii_eep_fix_18000_28k.bin` **(root)** | 28 KiB eepfix window; useful for persistent-setting search |
| `s5iiresearch/s5ii_eep_destination_map.tsv` **(root)** | eepfix destination map |

## Optional / only if needed

| File | Why |
|---|---|
| `S5m2_V37.bin`, `S5m2XV27.bin` **(root)** | Full encrypted/compressed firmware images; only for model-partition comparison. Not needed for the RTOS stack map. |
| `evidence/clips/PS528801.MOV`, `PS528802.MOV` | Full clips; large. The validation JSONs are sufficient for static analysis. |
| `dumps/full_ram_dump_261MB_2026-11-28/RTDMP00.BIN…` | Raw chunks; the assembled `rtdump.bin` is sufficient. |

## Not included

- SD-card dump artifacts (`RTDMP*.BIN` chunks) when the assembled image is available.
- Camera state or live USB access; the task is static.
