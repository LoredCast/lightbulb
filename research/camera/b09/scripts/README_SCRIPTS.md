# B9 scripts

All scripts are host-only and read-only. They require the FW 3.7 RTOS dump at
`research/evidence/rtdump_full_2026-11-28/rtdump.bin` and its ranges JSON.

## verify_b9.py

Runs 69 checks:

- full raster table through sentinel `0x32`;
- exact ID→dimension checks for `0x01`, `0x04`, `0x09`, `0x0E`, `0x1A`;
- master-table count 459 and `w2` counts;
- known FHD ProRes records `0x0167`, `0x01EF`, `0x01EE`;
- RAW descriptor family 65 records, sequential IDs, known tags/profiles,
  and 0x43/0x44 ratios;
- ProRes descriptor family 34 records, sequential IDs, known tags/profiles,
  and FHD 151/226–227 Mbps tiers;
- four 3840×2560 mode records and RCP names;
- ProRes format 8–11 strings and `aprn`/`aprh` fourccs;
- whole-image absence of 2976×1984.

Run from the repository root:

```bash
python3 camera_b9_native_raw_2026-11-29/scripts/verify_b9.py \
  > camera_b9_native_raw_2026-11-29/evidence/verifier_output.json
```

Expected: exit code 0, JSON with `"ok": true`, 69 checks, 0 failures.

## build_b9_evidence.py

Regenerates the table evidence files:

- `raster_full.txt`
- `master_fhd.txt`
- `raw_descriptor_family.txt`
- `prores_descriptor_family.txt`
- `mode_table_4k32.txt`
- `rcp_names_4k32.txt`

## dump_b9_disasm.py

Regenerates the disassembly excerpts:

- `prores_format_enum.dis`
- `prores_mov_fourcc.dis`
- `prores_task_dispatch.dis`
- `prores_config_method.dis`

No camera access; no writes.
