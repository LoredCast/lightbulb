# B4cd correction r2 — geometry, container wording, channel-6 lead

**Date:** 2026-11-29  
**Status:** geometry experiment accepted as inconclusive; descriptor identification confirmed; several overstatements corrected.

---

## 1. Geometry experiment — inconclusive, as Astra concluded

All three attempts produced full-size output:

```text
PS528826  JPEG 6000x4000  RAW 6008x4008
PS528827  JPEG 6000x4000  RAW 6008x4008
PS528828  JPEG 6000x4000
```

The intended M/S variable never changed. Panasonic’s S5 II manual says RAW is always L/3:2, which explains the RAW side; the JPEG-only M attempt also stayed 6000×4000, so the menu path used did not change the JPEG size either.

The correct result is:

> The geometry experiment did not vary the independent variable. `PWLSIZE=25600/3008` was reproduced again, but it is not evidence of size independence.

Next geometry test should use an **APS-C crop** comparison, which changes sensor readout geometry rather than JPEG scaling. JPEG L/M/S remains medium priority.

## 2. Container wording — corrected

The descriptor identification is confirmed, but the earlier sentence “a 2008×1376 (3:2) pipeline surface, not a RAW Bayer plane” overstates the format conclusion.

Corrected:

> `0x1_1786_FB38` is a software container descriptor. Its associated surface format is unknown; it could be RAW, YUV, RGB, or another intermediate.

Also, 2008×1376 is **1.459:1**, not exactly 3:2 (1.5:1). Padding/margins can explain the difference, but it should not be called a 3:2 surface without qualification.

## 3. Channel-6 object — unresolved lead

The channel-6 address `0x1_190BA810` is **not** identified by the evidence. The earlier generalization “persistent software/pipeline objects” is justified for the known channel-5 container, but not for channel 6.

Also, the S run did not reset the retained address after M, so the repeated channel-6 address does **not** prove S independently observed it. The sampler may simply have retained the M value.

A 256-byte read-only dump at `0x1_190BA810` shows a pointer-rich structure:

```text
1190ba810  00 00 00 00 00 00 00 00 e1 01 00 01 de 01 00 01
1190ba820  08 00 00 00 02 9a 24 00 03 00 00 00 00 00 00 00
...
1190ba840  58 e3 e9 16 01 00 00 00 f8 f9 e9 16 01 00 00 00
1190ba850  c0 4d b7 17 01 00 00 00 ...
```

It contains several `0x1_...` pointers and is clearly a software object, but its role and data format are unknown. It remains a high-priority lead.

## 4. The 4016 field

`4016 = 2008 × 2` is a useful stride hypothesis. If 4016 is a byte stride, the surface would be about 5.27 MiB, which is compatible with several 2-byte/pixel formats (16-bit Bayer, YUV422, RGB565, 16-bit luminance). It is **not** sufficient to identify the format.

The repeated 2008/1376/4016 fields are structured geometry, but the pixel format remains unknown.

## 5. Hit counts

The increased hit counts track longer observation intervals, not proven additional processing passes:

| Run | Additional scans | Additional hits |
| :--- | ---: | ---: |
| RAW+JPEG M | 189 | 16 |
| RAW+JPEG S | 692 | 72 |
| JPEG-only M | 310 | 24 |

The sampler counts active register observations, not transfers. The S address also was not reset from M.

## 6. Implementation fixes in r3

- Stale freeze-address docstring fixed: `0x1_1FCF02CC`, not `0x1_1FCF02BC`.
- Freeze now waits for the snapshot sequence to stop changing and be even (explicit quiescence acknowledgement, not just a fixed delay).
- `PWSAA0` is read twice inside the frozen window and must match; the address is no longer accepted from a single read.
- `last_nonzero_addr_ch` naming retained.
- Still not fixed: 8-bit `total_hits`, 16-bit `samples`/`PWLSIZE`, no per-channel address history, no PWF monitoring. These remain still-only limitations.

## 7. Next priorities

1. Identify the channel-6 object `0x1_190BA810`.
2. Determine the format of the known container surfaces (2008×1376, stride 4016 hypothesis).
3. Verify `PWSAA/PWSAB` register semantics.
4. Compare full-frame vs APS-C geometry.
5. Establish genuine completion-event semantics.
6. Repeat JPEG L/M/S only if a real dimension change is confirmed.

## 8. Files

```
README_CORRECTION_R2.md
stage_b4d_r3/
  stage_b4d_probe_r3.py
  stage_b4d_probe.S
  stage_b4d_probe.bin
evidence/
  ch6_object_256.txt
  b4d_pwsa0_buffer_256.txt
  b4d_container_cb_256.txt
  b4d_container_cb_256.disasm.txt
reference/
  s5ii_doom_plan_excerpt.md
MANIFEST.json
SHA256SUMS
```
