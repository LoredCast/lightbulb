# Stage B6 R2 payload — WITHDRAWN, do not install

Review found CPU 0 slot/header overlap, acceptance updates that bypass the
seqlock, incomplete record initialization, same-core reentrancy risk, and
conflicting address-normalization instructions. B7 supersedes this hook.
Retained only as a record of the attempt.

Files:

| File | Purpose |
| :--- | :--- |
| `stage_b6_raw_hook_r2.S` | Source: installer + entry/acceptance trampolines |
| `stage_b6_raw_hook_r2.bin` | Assembled 720-byte payload |
| `stage_b6_raw_hook_r2.disasm.txt` | Disassembly at `0x1_1FCF0000` |
| `verify_b6_raw_hook_r2.py` | Host-only size/branch/layout checks |
| `check_sites_readonly.py` | Live read-only check of both sites, the op 0x66 handler, and the zero cave |

Run the host verifier:

```bash
python3 verify_b6_raw_hook_r2.py
```

It checks the 720-byte size, the MOVZ/MOVK sequences that build both branch
words and the marker, and the direct return branch at `+0x2CC`.

When the camera is reconnected, run the read-only preflight:

```bash
python3 check_sites_readonly.py
```

It must print `"ok": true` before any payload write. It reads only; it does
not patch or trigger anything.

## Sites

| Site | Stock | Hook |
| :--- | :--- | :--- |
| `0x1_1D2ED850` | `0xAA0103E0` (`mov x0,x1`) | `B 0x1_1FCF0140` (`0x14A80A3C`) |
| `0x1_1D773FD0` | `0xD2806002` (`mov x2,#0x300`) | `B 0x1_1FCF0250` (`0x1495F0A0`) |

## Important

- The installer no longer verifies the stock site words. The host preflight
  **must** read and verify both sites and the zero cave before writing.
- The host must zero the ring header and slot headers at `0x1_C8C1_0000`
  before triggering the installer.
- The payload is volatile. Restore the two stock words, `dc cvac`,
  `ic ialluis`, `dsb sy`, `isb`, and verify afterward.
- Do not install until `notes/B6_HOOK_DESIGN_R2.md` is reviewed and the camera
  is reconnected and responsive.
