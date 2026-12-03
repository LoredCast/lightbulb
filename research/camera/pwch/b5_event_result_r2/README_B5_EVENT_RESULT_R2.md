# Stage B5 result r2 — true RAW still positive, video negatives

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`  
**Hook:** `ce_imgpipe_sen_pwch_process` entry, corrected B (`0x14A0D7AC`)  
**Result:** a true RAW+JPEG still produced **4 PWF completion events**. FHD H.264 10-bit, FHD ProRes 422, and 6K open-gate H.265 produced **0** events in the tested runs.

---

## 1. Corrections to earlier labels

- The earlier “RAW still” was a JPEG-only M still. The new still is a true **RAW+JPEG full-size** pair: `PS528837.RW2` + `.JPG`.
- The earlier “FHD H.265” was actually ProRes. The new FHD clip `PS528838.MOV` is **H.264 High 4:2:2 10-bit**, not H.265.
- True **FHD H.265** remains untested.

## 2. Event results

| Mode | File | Events | Last args |
| :--- | :--- | ---: | :--- |
| Idle live view | — | 0 | — |
| **RAW+JPEG still** | `PS528837.RW2/.JPG` | **4** | `w0=0`, `w1=3`, `w2=1` (PWF), `x30=0x1_1D4BE528` |
| FHD H.264 10-bit 4:2:2 | `PS528838.MOV` | **0 delta** | count stayed at 4 after the clip |
| FHD ProRes 422 | `PS528834/835.MOV` | **0** | — |
| 6K open-gate H.265 | `PS528836.MOV` | **0** | — |

The FHD H.264 test was not reset immediately before recording, but the count remained exactly 4 from the preceding RAW still; the delta is 0.

## 3. Media verification

| File | Codec / geometry | Duration | Frames | Size | SHA-256 |
| :--- | :--- | ---: | ---: | ---: | :--- |
| `PS528837.RW2` | RAW 6008×4008 | — | — | 29,724,672 | `53d91da802d493edad69828bddeb9b17d7a51b79ec31325088c953be8e90f23e` |
| `PS528837.JPG` | JPEG 6000×4000 | — | — | 9,403,904 | `ff9046dd40c87cb65d8dbfb3148a056744ab02dee4d8dfb1937bda88498b6088` |
| `PS528838.MOV` | **H.264 High 4:2:2 10-bit**, 1920×1080 29.97p | 16.5165 s | 495 | 228,889,848 | `0811cd749086940104f23530dad28b91fdc5fc62e52c1d7aad830d8b9131f823` |
| `PS528834.MOV` | ProRes 422, 1920×1080 29.97p | 16.5165 s | 495 | 323,577,372 | `22c1e5bc9419eb6f0c002c1e5dca56aadbb738d74b98816fd3c952dae6645f1b` |
| `PS528835.MOV` | ProRes 422, 1920×1080 29.97p | 18.5185 s | 555 | 362,489,404 | `99a222820b188bcc0b0f190c9b579c2a1b825d3dd1d199f21c03a0e415f16397` |
| `PS528836.MOV` | HEVC Main 10, 5952×3968 23.976p | 16.0160 s | 384 | 413,554,587 | `3c287f1a25262228ea91947e8cd0693c75a7317293c146f1f4883926d1ebec3a` |

## 4. Interpretation

Supported:

- The PWCH completion handler is called for a true RAW+JPEG still with PWF.
- It was not called during FHD H.264 10-bit, FHD ProRes 422, or 6K open-gate H.265.
- The tested stock video modes appear to use a different completion/buffer path.

Not established:

- True FHD H.265 behavior.
- Whether other video modes (C4K, 5.8K, All-I) use the handler.
- Any accessible pixel buffer or RAW-plane conclusion.

## 5. Hook crash and fix

The first B5 build used `BL` at the handler entry, overwriting `x30`; the camera crashed on the first still. The corrected build uses `B` (`0x14A0D7AC`) and preserves `x30`. The corrected hook installed and survived the RAW still and video tests.

## 6. Next steps

1. True FHD H.265 10-bit under B5, if the camera can be set to HEVC rather than H.264.
2. If still-only persists, shift to the video producer/encoder buffer path.
3. Do not collect more PWCH activity counts without a buffer/completion question.

No sensor, PWCH, or P2M register was written.

## 7. Files

```
stage_b5/
  stage_b5_event_probe.S
  stage_b5_event_probe.bin
  stage_b5_event_probe.py
  stage_b5_event_backup.json
disasm/
  stage_b5_event_probe.disasm.txt
evidence/
  stage_b5_install_corrected.log
  stage_b5_raw_still_check.log
  stage_b5_true_h265_check.log   (file is actually H.264)
  stage_b5_prores_check.log
  stage_b5_6k_check.log
  stage_b5_install_failed_bl.log
media/
  PS528837_RW2_exiv2.txt
  PS528837_JPG_exiv2.txt
  PS528837_JPG_identify.txt
  PS528837_preview_512.jpg
  PS528838_ffprobe.json
  stat.txt
  SHA256SUMS_MEDIA.txt
reference/
  README_B5_EVENT_RESULT.md
  README_B5_PLAN_PRORES.md
  README_B5_OFFLINE_ANALYSIS.md
MANIFEST.json
SHA256SUMS
```
