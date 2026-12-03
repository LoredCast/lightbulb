# B4c/B4d correction — descriptor offsets and address interpretation

**Date:** 2026-11-29  
**Status:** Astra’s descriptor-offset correction is accepted. The `0x1_1786_FB38` address is **not** evidence of a RAW destination buffer; it matches a known pipeline container table.

---

## 1. Descriptor offsets — corrected

The earlier report displaced the later fields by 28 bytes. Corrected table from the 256-byte dump at `0x1_1786_FB38`:

| Offset | Value | Note |
| ---: | ---: | :--- |
| `+0x28` | `0x1_1786_2EA8` | pointer |
| `+0x30` | `10` | followed by zero |
| `+0x38` | `2008` | dimension A |
| `+0x3C` | `1376` | dimension B |
| `+0x40` | `0x1_1D78_BD40` | callback pointer |
| `+0x7C` | `6` | |
| `+0x80` | `1` | |
| `+0x84` | `10` | |
| `+0x8C` | `2008` | |
| `+0x90` | `1376` | |
| `+0x9C` | `2008` | |
| `+0xA0` | `1376` | |
| `+0xA4` | `4016` | |
| `+0xA8` | `2008` (u16) | |
| `+0xAA` | `1376` (u16) | |

The repeated 2008/1376 pair is real. The earlier `+0x60`/`+0x64`/`+0x68`/`+0x70`/`+0x74`/`+0x80`/`+0x84`/`+0x88` offsets were wrong.

## 2. The address is a known pipeline container table

The address `0x1_1786_FB38` is already documented in `s5ii_doom_plan.md` as the **pipeline container table** with stride `0x2D0`. Slot 0 is:

```text
2008x1376, data 0x1_17862EA8, cb 0x1_1D78BD40
```

That matches our dump exactly:

- `+0x28` = data pointer `0x1_1786_2EA8`
- `+0x38/+0x3C` = 2008 × 1376
- `+0x40` = callback `0x1_1D78_BD40`

The callback at `0x1_1D78_BD40` disassembles as a normal function prologue:

```text
11d78bd40: b4000ec5  cbz  x5, ...
11d78bd44: d10443ff  sub  sp, sp, #0x110
11d78bd48: a90153f3  stp  x19, x20, [sp, #0x10]
...
```

So `+0x40` is a **code pointer**, not a pixel address. The structure is a software container descriptor for a 2008×1376 (3:2) pipeline surface, not a RAW Bayer plane.

This also means:

- `0x1_1786_FB38` was present at idle because it is a **persistent software object**, not a per-capture allocation.
- PWSAA0 channel 5 pointing at this address does not establish that PWCH writes RAW pixels there.
- The “destination buffer” interpretation is **retracted**.

## 3. What PWSAA0 may be

The address is real and the hook reads it correctly, but its semantics remain unproven. Possibilities:

- PWSAA0 is a pointer to a persistent pipeline container, not a DMA destination.
- The register at `+0x40` may not be a raw DMA address for this channel/mode.
- The channel-5 value may be a configuration pointer reused by the display/OSD path.

The correct conclusion is:

> The B4d probe captured a real non-zero value from the PWCH `+0x40` field for channel 5, and that value points to a known 2008×1376 pipeline container descriptor. It does not identify a RAW destination buffer.

## 4. Naming and documentation fixes

- `dma_ch` is renamed to `last_nonzero_addr_ch` in the corrected host tool.
- `last_pwsa0` is retained only as the raw captured field; it is not labeled a DMA destination.
- The B4d docstring now states that it reads `PWSAA0` and records the last nonzero value; it no longer claims to avoid PWSAA0.
- The descriptor offsets in the report are corrected as above.

## 5. PWF completion caveat

A write to `+0x20` is consistent with interrupt acknowledgement/status updating, but write-one-to-clear semantics are still not proven. The correct next step is to hook `ce_imgpipe_sen_pwch_process` or the HAL at `0x1_1DAA_5060` and log the actual flag word and clear value.

## 6. What remains

The decisive next step is **not** another activity count. It is:

1. Trace the firmware’s use of the `0x1_1786FB38` container table and its callback.
2. Verify PWSAA/PWSAB register semantics against the full PWCH configuration path.
3. Find a memory region whose contents can be validated against the captured RW2.
4. Only then consider capture-gated video.

No sensor, P2M, or PWCH register was written.

## 7. Files

```
README_B4CD_CORRECTION.md
stage_b4d_r2/stage_b4d_probe_r2.py
evidence/b4d_pwsa0_buffer_256.txt
evidence/b4d_container_cb_256.txt
reference/s5ii_doom_plan_excerpt.md
MANIFEST.json
SHA256SUMS
```
