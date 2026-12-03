# Codec Parity Gate — Static Read-Only Analysis

**Date:** 2026-11-28  
**Scope:** host-side static analysis of the S5 II Linux `psm` binary and the
S5 II / S5 IIX menu XML. No camera access. No writes.

## Purpose

The 86 S5 IIX-only modes (44 All-Intra MOV + 42 ProRes) are present in
`psm_mode_table.tsv` but absent from the S5 II menu. Before any volatile
experiment, determine whether the model gate is on the Linux `psm` side or the
RTOS side.

## Binary analyzed

- `/tmp/rfs2-menu/usr/pvc/bin/psm`
- ELF64 AArch64, stripped, 692,064 bytes
- Disassembly: `/tmp/psm.dis`

## Findings

### 1. The Linux mode-name table is larger than the 179-mode table

The `psm` binary contains a mode-name lookup at `0x42be70`:

- Iterates **264 entries** (`mov w19, #0x108`).
- `strcmp` against each name.
- Returns the table index, or `-1` if not found.
- No model-number check in this function.

String extraction from the same binary found **260 unique mode-like strings**.
`psm_mode_table.tsv` contains **179**. The difference is **81 names**:

| Extra family | Count | In S5 II/IIX XML? |
|---|---:|---|
| HDMI RAW output modes | 12 | Yes, as `hdmi_raw_mov_*` output modes |
| ProRes 5.7K 422 / 422 HQ | 8 | No |
| ProRes RAW 12-bit / 16-bit | 9 | No |
| MP4 Lite 4:3 | 2 | No |
| Legacy / other-model modes | 50 | No |

The extra ProRes RAW and 5.7K strings are **not evidence** that the S5 II
supports them. The `psm` binary is shared across the L² platform and contains
mode names for other bodies and output paths.

### 2. The videoquality set path does not filter by model

The `videoquality` set path around `0x40c7f0`:

1. Copies the requested mode name.
2. Calls `0x42bfa8` to map the name to `(net_type, net_value)`.
3. Checks `net_type` against `0xab`, `0xac`, `0xad`.
4. Parses the mode value with `strtol`.
5. Calls `0x468e58` to send the request toward the RTOS bridge.

There is no call to `NETUTIL_GetConfigModelNumber` in this path.

### 3. The model-number getter is used elsewhere

`NETUTIL_GetConfigModelNumber` (`0x40a040`) has one caller at `0x4047e8`.
That path checks a model range (`0x135..0x160`) and logs outside it. It is not
part of the videoquality set path.

### 4. Conclusion

The Linux `psm` side can format and send the S5 IIX-only mode names; it does not
appear to be the model gate. The rejection is therefore **RTOS-side**, consistent
with the earlier stock-mode PTP result:

- `0x9409` / property `0x06000013` returned `0x201D` for `0x01E4`, `0x00E5`,
  and `0x017A`.

The open question is whether the S5 II RTOS contains the All-Intra/ProRes
encoder and configuration path but gates it, or whether that code is absent.
No volatile patch is justified until that is answered.

## What this does not prove

- It does not prove the S5 II RTOS lacks the encoder path.
- It does not prove the extra ProRes RAW/5.7K strings are usable on the S5 II.
- It does not prove a menu-only patch will work.
- It does not establish any production capability.

## Next read-only steps

1. Capture the stock-mode accepted quality list for MOV and MP4 via the read-only
   PTP probe. The list is format-specific.
2. Trace the RTOS `nwa` command `0x0002` path and locate the validation table
   that returns `0x201D`.
3. Compare the S5 II and S5 IIX RTOS `program`/`compress_pr` behavior for one
   All-Intra mode, if an S5 IIX body or a suitable live trace is available.
4. Only after the gate location is known, design a bounded volatile experiment.

## Artifacts

- `research/evidence/codec_parity_modes_2026-11-28.csv` — 86 gated modes
  with family, net_type/net_value, XML title, and gate status.
- `research/evidence/codec_unlock_gap_2026-11-28.md` — feature-family gap
  analysis and post-parity sequence.

## Safety

Host-side only. No camera writes, no flash/EEPROM/calibration/boot-chain writes,
no network access.
