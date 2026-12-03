# tools

Standalone live USB/PTP scripts. The three core transport modules stay at the
repository root:

- `../s5ii_usb_check.py`
- `../s5ii_poke76.py`
- `../s5ii_m5_fbscan.py`

Run a script from the repository root, for example:

```bash
python3 tools/s5ii_ptp_quality_read.py
python3 tools/s5ii_m5_xref.py
```

Scripts that touch the camera are read-only unless their own help says
otherwise. The current camera write/apply tools live under
`s5ii_os/tools/` because they are tied to a specific stage and verifier.

## Historical payloads

The M5 scripts default to payload/backup filenames in the current directory.
The actual payloads and backups are in `../research/firmware/m5/`; pass
`--payload` and `--backup` explicitly if a default does not resolve.
