# B8 scripts

`verify_b8.py` is host-only and requires the external FW 3.7 dump at
`research/evidence/rtdump_full_2026-11-28/rtdump.bin`.

It checks:

- full raster table (including ID `0x1A` = 3840×2560)
- master-table raster counts (`0x1A=0`, `0x04>0`, `0x01>0`, `0x09>0`)
- master `0x0158` bitrate (`0x8A7`)
- all 10 RD descriptors (`0x3B1`–`0x3BA`)
- `raw_compress` string and pointer
- ProRes config-method pointer (`0x1F9B5780 -> 0x1F500450`)

Run from the repository root:

```bash
python3 camera_b8_open_gate_raw_2026-11-29/scripts/verify_b8.py
```

No camera access, no writes.
