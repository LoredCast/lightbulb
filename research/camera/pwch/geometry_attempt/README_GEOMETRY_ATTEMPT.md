# Geometry attempt — picture-size comparison inconclusive

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`  
**Purpose:** test whether PWCH `PWLSIZE` scales with still-picture size  
**Result:** the camera did **not** change the output dimensions in any of the attempted M/S settings. All files are still 6000×4000 JPEG / 6008×4008 RAW, so the geometry comparison is inconclusive.

---

## 1. Runs

| Attempt | Camera setting | File | Dimensions | PWLSIZE | Hits | Last nonzero `+0x40` |
| :--- | :--- | :--- | :--- | :--- | ---: | :--- |
| 1 | RAW+JPEG, “M” | `PS528826.RW2/.JPG` | 6008×4008 / 6000×4000 | 25600 / 3008 | 16 (2/ch) | ch6 `0x1_190BA810` |
| 2 | RAW+JPEG, “S” | `PS528827.RW2/.JPG` | 6008×4008 / 6000×4000 | 25600 / 3008 | 88 cumulative (M+S); delta +72 (9/ch) | ch6 `0x1_190BA810` |
| 3 | JPEG only, “M” | `PS528828.JPG` | 6000×4000 | 25600 / 3008 | 24 (3/ch) | ch5 `0x1_1786FB38` |

The JPEG dimensions were checked with `identify`; the RAW dimensions with `exiv2`/`identify`. All three are full-size.

## 2. Interpretation

Because the output dimensions never changed, this run does **not** test the geometry hypothesis. The invariant `PWLSIZE=25600/3008` is consistent with a sensor/display pipeline that is independent of JPEG output size, but it is not evidence for that because the size setting did not apply.

The S readback was cumulative because the snapshot was not reset between M and S: `88 = 16 (M) + 72 (S)`. The S delta is 72 hits, or 9 per channel, not 11. That is still much larger than M's 2 per channel, but it is not a size effect and may reflect repeated PWCH passes, a longer processing sequence, or run-to-run variance. The file list shows one RW2/JPG pair, not a burst of files.

## 3. What is still valid

- The CH0–3 / CH4–7 split reproduced again in all three attempts.
- The JPEG-only run again activated PWCH with the same channel mask and line sizes.
- The last nonzero `+0x40` value returned to the same persistent addresses:
  - ch6 `0x1_190BA810` in the RAW+JPEG runs;
  - ch5 `0x1_1786FB38` in the JPEG-only run.
- These are persistent software/pipeline objects, not evidence of per-capture RAW buffers.

## 4. Next step

To make the geometry comparison meaningful, the camera must be put in a mode where the captured file dimensions actually change. The current “M/S” attempts did not do that. A future run should:

1. Confirm the picture-size menu path and that the live-view/recording dimensions change;
2. Take a still and verify the JPEG/RW2 dimensions before trusting the PWCH comparison;
3. Repeat the B4d probe only after the dimension change is confirmed.

Do not interpret the invariant `PWLSIZE` as size-independent until that control is established.

## 5. Media

```text
PS528826.RW2  29,187,072 B
PS528826.JPG   8,357,376 B
PS528827.RW2  29,184,512 B
PS528827.JPG   8,337,408 B
PS528828.JPG   8,332,288 B
```

Hashes are in `media/SHA256SUMS_MEDIA.txt`.

No sensor, P2M, or PWCH register was written.

## 6. Files

```
README_GEOMETRY_ATTEMPT.md
evidence/
  stage_b4d_m_install.log
  stage_b4d_m_reset.log
  stage_b4d_m_baseline.log
  stage_b4d_m_check.log
  stage_b4d_m_host_baseline.txt
  stage_b4d_m_host_after.txt
  stage_b4d_s_check.log
  stage_b4d_s_host_after.txt
  stage_b4d_jpegm_install.log
  stage_b4d_jpegm_reset.log
  stage_b4d_jpegm_baseline.log
  stage_b4d_jpegm_check.log
  stage_b4d_jpegm_host_baseline.txt
  stage_b4d_jpegm_host_after.txt
media/
  PS528826_RW2_exiv2.txt
  PS528826_JPG_exiv2.txt
  PS528826_JPG_identify.txt
  PS528827_RW2_exiv2.txt
  PS528827_JPG_exiv2.txt
  PS528827_JPG_identify.txt
  PS528828_JPG_exiv2.txt
  PS528828_JPG_identify.txt
  PS528828_preview_512.jpg
  stat.txt
  SHA256SUMS_MEDIA.txt
MANIFEST.json
SHA256SUMS
```
