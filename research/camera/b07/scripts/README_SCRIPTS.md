# B7 scripts

`verify_b7_descriptors.py` is host-only and reads the FW 3.7 dump. It checks:

- descriptor IDs `0x3B1`–`0x3B4`
- tags `RDG`/`RDH`/`RDI`/`RDJ`
- profiles `0x42`/`0x43`
- bitrates `0x840637C0`, `0x8424BC40`, `0x716D79C0`, `0x5E97B2C0`
- master `0x0158` (`f1=9`, 2215 Mbps)
- stock UI format buffer `0b 00 04 00`

Run from the repository root:

```bash
python3 camera_b7_prores_backend_2026-11-29/scripts/verify_b7_descriptors.py
```

It does not contact the camera and does not write anything.
