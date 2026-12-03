# B6 Experiment Plan — RAW Descriptor Hook

> **Status:** the original 176-byte trampoline plan in this file is
> **withdrawn** after review. See `B6_HOOK_DESIGN_R2.md` for the revised design.
> Do not install the old hook.

**Goal:** determine whether the stock video pipeline submits RAW frames through
`ISP_WriteRawData`, and if so capture the exact buffer address, format, line
offset, and dimensions. This is the shortest path from “register activity” to
real pixel data.

**Scope:** volatile DRAM. Use the zero cave
`0x1_1FCF_0000..0x1_1FCF_02CF`. Do not touch `0x1_1FCF_02D0` (op 0x66 handler),
`0x1_1FCF_0400+` (live service/USB dispatcher), sensor registers, P2M, PWCH, or
EEPROM/NAND. Restore the hook after the run.

---

## 0. Prerequisite — Stage 0 Preflight (read-only)

Before installing any hook, close or refute the 1080p RAW front-end question
from `s5ii_os/INTERNAL_RAW_SD_BUILD_PLAN.md`:

1. Reconnect the camera; confirm `04DA:2370` enumerates and the service
   dispatcher responds to a small `op 0x75` peek.
2. Run `python3 s5ii_os/tools/preflight_prores_raw_patch.py --json ...`
   read-only. It must report PASS with `active_fmt=6`, proxy OFF, stock op 0x66
   handler `0xAA0003E4`, zero cave, and all six stock anchor bytes.
3. Read the candidate ProRes format block at `0x1_171500B0`/`0x1_171500B4`
   (low16 width/height) in a stock FHD ProRes mode as a **baseline only**.
   Do not require a 5.7K RAW-class mode: HDMI RAW is unavailable on this body
   and no accessible RAW-class mode has been demonstrated. A metadata block
   reporting 1920×1080 is not sufficient; Stage 0 is positive only if the
   actual encoder input geometry, stride, packing, and buffer ownership are
   Bayer 1920×1080.
4. Trace the `sfw_front_module_prores_raw.c` caller
   (`0x1_1D2CFC3C`) and the encoder input path offline. If the producer route
   is still ambiguous, continue with a redesigned diagnostic that distinguishes
   request, acceptance, completion, and valid pixels; the old last-event hook
   is withdrawn.

The last preflight attempt could not run because the body disappeared from USB
before the read; no write was made. Do not install the hook until the body is
back and the preflight passes.

---

## 1. Hook Site

Use the public `ISP_WriteRawData` wrapper, not the inner dispatcher:

```
0x1_1D2ED850:  aa0103e0   mov x0, x1     ; x1 = write_raw_in*
0x1_1D2ED854:  aa0203e1   mov x1, x2
0x1_1D2ED858:  aa0303e2   mov x2, x3
0x1_1D2ED85C:  14121969   b   0x1_1D773E00
```

Why this site:

- `x1` is the `write_raw_in` pointer before any register shuffle.
- The first instruction is a `mov`, so the trampoline only has to reproduce one
  non-stack instruction.
- The branch range to the cave is
  `0x1_1FCF0000 - 0x1_1D2ED850 = 0x2A027B0` (~42.0 MiB), inside the AArch64
  `B` range (±128 MiB).
- It captures every caller of the RAW API, including the five known call sites.

**Alternative site (if the wrapper is already patched or shared):**
`0x1_1D773E00` (`stp x19,x20,[sp,#-0x50]!`). The trampoline must execute the
original `stp` before returning to `0x1_1D773E04`.

---

## 2. Cave Layout

Reuse the B5 payload region and the B5 installer flow. Keep the payload
≤ `0x2D0` bytes.

| Cave offset | VA (cached) | Size | Use |
| ---: | :--- | ---: | :--- |
| `0x000` | `0x1_1FCF0000` | `0x120` | Installer / verifier / trigger return |
| `0x120` | `0x1_1FCF0120` | `0xB0` | RAW hook trampoline |
| `0x1D0` | `0x1_1FCF01D0` | `0xC0` | Snapshot (192 bytes) |
| `0x290` | `0x1_1FCF0290` | 4 | Freeze word |
| `0x294` | `0x1_1FCF0294` | 4 | Marker |
| `0x298` | `0x1_1FCF0298` | `0x38` | Reserved / status |

The op 0x66 handler remains at `0x1_1FCF02D0`. Do not write past `0x2CF`.

The installer must:

1. Restore the op 0x66 handler word `0xAA0003E4` at `0x1_1FCF02D0`.
2. Verify the hook site stock word `0xAA0103E0` at `0x1_1D2ED850`.
3. Zero the snapshot, freeze, and marker.
4. Write the payload.
5. Patch the site with `B 0x1_1FCF0120`.
6. `dc cvac` + `ic ialluis` + `dsb sy` + `isb`.
7. Set the marker `0xC0DE5A5A`.
8. Return through the op 0x66 handler.

The B5 installer (`camera_probe_stage_a/stage_b5_event_probe.py`) already
implements this sequence; clone it and change the site, stock word, branch
word, snapshot address/size, and payload.

---

## 3. Snapshot Structure

Use a seqlock (`seq` odd while writing, even when stable) like B5. All fields
little-endian.

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u32 | `seq` |
| `+0x04` | u32 | `events` (increment on every hook) |
| `+0x08` | u32 | `last_cpu` (`MPIDR_EL1 & 0xFF`) |
| `+0x0C` | u32 | `last_x1_low` (debug) |
| `+0x10` | u64 | `param` (`x1`) |
| `+0x18` | u64 | `caller` (`x30`) |
| `+0x20` | u32 | `request_id` (`param+0x00`) |
| `+0x24` | u32 | `process_id` (`param+0x04`) |
| `+0x28` | u16 | `picture_id` (`param+0x08`) |
| `+0x2A` | u16 | reserved |
| `+0x2C` | u32 | `entry0.bit_width` (`param+0x10+0x00`) |
| `+0x30` | u32 | `entry0.pack` (`+0x04`) |
| `+0x34` | u32 | `entry0.raw_compress` (`+0x08`) |
| `+0x38` | u32 | `entry0.color_pattern` (`+0x0C`) |
| `+0x40` | u64 | `entry0.raw_addr` (`+0x10`) |
| `+0x48` | u32 | `entry0.lineoffset` (`+0x158`) |
| `+0x4C` | u32 | `entry0.width` (`+0x15C`) |
| `+0x50` | u32 | `entry0.height` (`+0x160`) |
| `+0x54` | u16×4 | `entry0.surplus` (`+0x168..+0x16E`) |
| `+0x5C` | u32 | `entry0.align_strip` (`+0x170`) |
| `+0x60` | u32 | `entry0.align_line` (`+0x174`) |
| `+0x64` | u32 | `entry1.bit_width` (`param+0x188+0x00`) |
| `+0x68` | u32 | `entry1.pack` |
| `+0x6C` | u32 | `entry1.raw_compress` |
| `+0x70` | u32 | `entry1.color_pattern` |
| `+0x78` | u64 | `entry1.raw_addr` |
| `+0x80` | u32 | `entry1.lineoffset` |
| `+0x84` | u32 | `entry1.width` |
| `+0x88` | u32 | `entry1.height` |
| `+0x8C` | u16×4 | `entry1.surplus` |
| `+0x94` | u32 | `entry1.align_strip` |
| `+0x98` | u32 | `entry1.align_line` |
| `+0x9C` | u64 | `x2` (second wrapper argument, debug) |
| `+0xA4` | u64 | `x3` (third wrapper argument, debug) |
| `+0xAC` | u32 | `magic` (`0x42365241`, “AR6B”) |

The trampoline must save at least `x0..x5`, `x9..x12`, `x30`, and `NZCV`.
`MPIDR_EL1` is readable at EL1.

### 3.1 Trampoline outline

```
tramp:
    stp x0, x1, [sp, #-16]!
    stp x2, x3, [sp, #-16]!
    stp x4, x5, [sp, #-16]!
    stp x9, x10, [sp, #-16]!
    stp x11, x12, [sp, #-16]!
    stp x30, xzr, [sp, #-16]!
    mrs x12, nzcv
    stp x12, x13, [sp, #-16]!

    ; freeze check
    movz x9, #0x0290
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    movz w11, #0x5A5A
    cmp  w10, w11
    b.eq orig

    ; snapshot base x9 = 0x4_1FCF01D0
    ...
    ; seq odd
    ; events++
    ; capture fields
    ; seq even

orig:
    ldp x12, x13, [sp], #16
    msr nzcv, x12
    ldp x30, xzr, [sp], #16
    ldp x11, x12, [sp], #16
    ldp x9, x10, [sp], #16
    ldp x4, x5, [sp], #16
    ldp x2, x3, [sp], #16
    ldp x0, x1, [sp], #16
    mov x0, x1                 ; original first instruction
    movz x16, #0xD854
    movk x16, #0x1D2E, lsl #16
    movk x16, #0x1, lsl #32
    br  x16                    ; return to 0x1_1D2ED854
```

Do **not** read the RAW buffer in the trampoline. Only read the descriptor
fields. A bad plane address must not be able to fault the ISP task; the host
validates the address and performs the pixel peek afterward.

### 3.2 Address validation for host reads

Before peeking a captured address:

- Accept only `0x1_0000_0000..0x1_FFFF_FFFF` (cached) or
  `0x4_0000_0000..0x4_FFFF_FFFF` (uncached).
- Reject addresses inside the EEPROM mirrors
  `0x1_0F81_0000..0x1_0F88_FFFF`.
- Reject addresses inside the live service handler region
  `0x1_1FCF_0400..0x1_1FD7_FFFF`.
- Cap the peek at 256 bytes and pace it; the service dispatcher stalled once
  during a long read-only scan and recovered with a USB reset.

For a cached `0x1_...` address, `op 0x75` reads the uncached alias
`0x4_...`; for a `0x4_...` address, use the same `0x1_...` alias by
subtracting `0x3_0000_0000`.

---

## 4. Run Matrix

| Run | Mode | Expected RAW hook | Purpose |
| ---: | :--- | :--- | :--- |
| 0a | Stock FHD ProRes 422 | none | Read `0x1_171500B0/B4`; baseline raster oracle |
| 0b | Stock 6K open-gate H.265 (optional) | none | Read the same block; different-raster comparison, not a RAW-class mode |
| 0c | Preflight | none | `preflight_prores_raw_patch.py` must PASS; no writes |
| 1 | Idle live view | 0 or low | Baseline; ensure no false positives |
| 2 | RAW+JPEG still (full size) | **> 0** | Positive control; validates the hook and offsets |
| 3 | FHD H.264 10-bit 4:2:2, 10 s | ? | First video test |
| 4 | 6K open-gate H.265, 10 s | ? | High-resolution video test |
| 5 | FHD ProRes 422 (Stage 3a), 10 s | ? | ProRes path comparison |
| 6 | FHD H.265 true HEVC, 10 s | ? | Only if the camera actually produces HEVC |

For each run, record:

- `events` (delta from before the run),
- the full snapshot (freeze, read, resume),
- whether the captured `raw_addr` is in a valid DRAM range,
- a 64–256-byte peek at the captured address (only if valid),
- whether the bytes look like 16-bit Bayer (low entropy, values within the
  expected bit depth, CFA-consistent 2×2 pattern) or like compressed data.

### 4.1 Pass / fail interpretation

- **Pass (RAW video found):** run 2 fires; a video run also fires; the captured
  descriptor has a valid address, plausible width/height/line offset, and the
  peeked bytes are consistent with Bayer RAW.
- **Still-only:** run 2 fires, all video runs are zero. This confirms the
  stock video path does not use `ISP_WriteRawData`; pivot to SRO/B2B/RCM or the
  ProRes input path.
- **No positive control:** run 2 is zero. The hook or the offsets are wrong;
  stop and re-verify the site and the descriptor before interpreting video.

### 4.2 Secondary read-only monitor

In parallel, read:

```
0x1_116944A8 + id*0x1160 + 0x8A0   (header flags/pointers)
0x1_116944A8 + id*0x1160 + 0x8C0   (raw_info[0])
0x1_116944A8 + id*0x1160 + 0xA38   (raw_info[1])
```

for `id = 0..7` before and after each run. This is already proven to work and
may show which context becomes active in each mode. Keep each scan short
(≤ 8 contexts × 0x18 bytes) and paced.

---

## 5. Restore and Abort

- After the run, restore the stock word `0xAA0103E0` at `0x1_1D2ED850`,
  `dc cvac`, `ic ialluis`, `dsb sy`, `isb`.
- Zero the payload cave and snapshot.
- Verify the site is stock and the op 0x66 handler is `0xAA0003E4`.
- If the camera crashes, power-cycle (battery pull) and do not reinstall until
  the site and cave are verified stock.
- If the service dispatcher stalls, USB-reset the device and wait; do not
  hammer it with reads.

---

## 6. Why This Is the Right Next Step

- It tests the only stock API that carries an explicit RAW address, format,
  line offset, and dimensions.
- It requires no sensor/P2M/PWCH writes and no persistent patch.
- Given the five-caller mapping, a positive **still** and zero video is the
  expected outcome. The hook is a positive control for the still/RAW-development
  path, not a video discovery tool.
- If it does fire during video, it gives a real buffer address and format,
  which is the “actual image data” milestone.
- A clean still-only result is equally valuable: it rules out the ISP RAW-write
  path for video and justifies moving to the SRO/B2B/RCM producer path or the
  ProRes Bayer input path.

The companion field map is in `notes/B6_FIELD_MAP.md`.
