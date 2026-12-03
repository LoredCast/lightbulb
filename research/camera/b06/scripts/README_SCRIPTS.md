# B6 analysis scripts

All scripts are read-only unless explicitly noted. Run them from the repository
root (`.`) so the imports resolve.

| Script | Purpose |
| :--- | :--- |
| `b6_strings.py` | Keyword inventory over the 261 MB RTOS dump |
| `b6_xref.py` | Find `ADRP+ADD`/literal xrefs to a VA and disassemble around them |
| `b6_callers.py` | Fast direct `BL`/`B` caller scan |
| `b6_probe_ctx.py` | Read-only `op 0x75` probe of the context table |
| `b6_probe_ctx_fields.py` | Read-only multi-offset context scan |

`b6_probe_ctx.py` reads `0x1_116944A8 + id*0x1160`. It uses `op 0x75`, which
is a 2-byte read per command; keep scans short and paced. A long scan can
stall the service dispatcher; a USB reset recovers it.

`b6_xref.py` and `b6_callers.py` use the local `rtdump.bin` at
`research/evidence/rtdump_full_2026-11-28/rtdump.bin`.

Requirements: Python 3.11+, `pyusb`, `numpy`, `capstone`, `llvm-objdump`,
`llvm-objcopy`.
