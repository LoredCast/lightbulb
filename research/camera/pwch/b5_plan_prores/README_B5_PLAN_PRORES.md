# Stage B5 plan — event-driven PWCH tracing with ProRes/H.265 video modes

**Date:** 2026-11-29  
**Status:** offline analysis/design complete; no camera run yet  
**Goal:** determine whether the stock PWCH completion path is active continuously in any video mode, and whether its container/buffer references expose an accessible image surface.

---

## 1. Why this plan changed

The earlier Stage B5 proposal assumed HDMI RAW. HDMI RAW is out of scope for this body.

The revised plan uses internal video modes:

| Test | Duration | Purpose |
| :--- | :--- | :--- |
| Idle live view | 15 s | background event baseline |
| RAW still | 1 capture | known RAW-producing positive control |
| FHD H.265 10-bit | 15 s | conventional video pipeline |
| **FHD ProRes 422** | 15 s | alternative video pipeline |
| **FHD ProRes 422 HQ** | 15 s | encoder-configuration comparison |
| 6K open-gate H.265 | 15 s | full-sensor video pipeline |

Match frame rate and chroma where possible. Verify every recorded file with `ffprobe`/`mediainfo`; do not assume the selected mode took effect.

## 2. Offline finding that drives B5

`ce_imgpipe_sen_pwch_process` loads the container-table base `0x1_1786FB38` from the literal at `0x1_1D4BA788`. It indexes entries with a `0x2D0` stride, follows signed 16-bit links at `+0x5E/+0x62/+0x64`, and calls `0x1D3FE840`.

Container entry fields:

```text
+0x00  state word
+0x28  data pointer
+0x38  dimension A
+0x3C  dimension B
+0x40  callback pointer
+0x5E  signed link
+0x62  signed link
+0x64  signed link
```

The next question is which of these entries receive completion events during each operating mode, and whether the `+0x28` data pointers reference accessible image data.

## 3. B5 event hook design

Site:

```text
0x1_1D4BA270: a9b553f3  stp x19, x20, [sp, #-0xb0]!
```

Patch the first instruction with a BL to a code-cave trampoline. The trampoline:

- saves `x0..x5` and `x30`;
- records a 32-bit event count;
- records `w0` (channel/ID), `w1` (event), `w2` (flags);
- records `x3` (container/argument pointer) and `x30` (caller);
- writes a seqlock snapshot;
- executes the original `stp x19,x20,[sp,#-0xb0]!`;
- branches back to `0x1_1D4BA274`.

Proposed snapshot:

```text
+0  u32 seq
+4  u32 events
+8  u16 last_w0
+10 u16 last_w1
+12 u32 last_w2
+16 u64 last_x30
+24 u64 last_x3
+32 u32 first_w0
+36 u32 reserved
```

Use a separate freeze word so the host can stop updates before reading. No USB inside the handler.

## 4. Test sequence

1. Idle live view, 15 s → read event count and last args.
2. One RAW still → positive control; verify `.RW2`.
3. FHD H.265 10-bit, 15 s → read events.
4. FHD ProRes 422, 15 s → read events.
5. FHD ProRes 422 HQ, 15 s → read events.
6. 6K open-gate H.265, 15 s → read events.

After each mode:

- freeze/read/resume;
- record event delta;
- verify the actual file codec, dimensions, duration, and frame count;
- keep the camera position, lens, exposure, and frame rate fixed where possible.

## 5. Interpretation

| Observation | Next direction |
| :--- | :--- |
| PWCH events continuously in ProRes | investigate its buffer path |
| PWCH events in both codecs | investigate their common producer |
| PWCH events only in stills | shift to other video blocks |
| Accessible ProRes YUV buffers | trace upstream toward ISP input |
| Accessible Bayer buffers | validate and extract successive RAW frames |

The decisive milestone is one independently validated RAW frame, not another activity count.

## 6. Safety

- No sensor, PWCH, or P2M register writes.
- Volatile as of now.
- Volatile code cave only.
- Battery pull after the run.
- Do not read USB inside the event handler.

## 7. Files

```
README_B5_PLAN_PRORES.md
reference/README_B5_OFFLINE_ANALYSIS.md
reference/verify_b5_handler.py
MANIFEST.json
SHA256SUMS
```
