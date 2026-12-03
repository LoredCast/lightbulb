# Stage B5 result — PWCH completion is still-specific in the tested modes

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`  
**Hook:** `ce_imgpipe_sen_pwch_process` entry at `0x1_1D4BA270`  
**Result:** the completion handler fired **4 times** for a still, but **0 times** for FHD ProRes 422 and 6K open-gate H.265. The intended FHD H.265 test accidentally recorded ProRes and is not valid.

---

## 1. Correction to the test labels

Two labels from the live run were wrong:

- The “RAW still” was actually a **JPEG-only M still** (`PS528833.JPG`, 4272×2848). It is a valid still, but not a RAW positive control.
- The “FHD H.265” recording was actually another **FHD ProRes 422** clip. The camera was still in ProRes mode when it was recorded.

Valid negatives:

- FHD ProRes 422 (two clips).
- 6K open-gate H.265.

Not yet tested:

- True FHD H.265 10-bit.
- True RAW still under the B5 handler hook.

## 2. Event results

| Mode | File | Events | Last args |
| :--- | :--- | ---: | :--- |
| Idle live view | — | 0 | — |
| JPEG M still | `PS528833.JPG` | **4** | `w0=0`, `w1=3`, `w2=1` (PWF), `x30=0x1_1D4BE528` |
| FHD ProRes 422 | `PS528834.MOV` | **0** | — |
| FHD ProRes 422 | `PS528835.MOV` | **0** | — |
| 6K open-gate H.265 | `PS528836.MOV` | **0** | — |

The still is the positive control for the hook: 4 PWF completion events with caller `0x1_1D4BE528`.

## 3. Media verification

| File | Codec / geometry | Duration | Frames | Size | SHA-256 |
| :--- | :--- | ---: | ---: | ---: | :--- |
| `PS528833.JPG` | JPEG 4272×2848 | — | — | 4,599,808 | `09c2933bfd63cc8867270acf153e4d7c68ae000ff65a188b8cdc7e9e8c93edf7` |
| `PS528834.MOV` | ProRes 422, 1920×1080 29.97p | 16.5165 s | 495 | 323,577,372 | `22c1e5bc9419eb6f0c002c1e5dca56aadbb738d74b98816fd3c952dae6645f1b` |
| `PS528835.MOV` | ProRes 422, 1920×1080 29.97p | 18.5185 s | 555 | 362,489,404 | `99a222820b188bcc0b0f190c9b579c2a1b825d3dd1d199f21c03a0e415f16397` |
| `PS528836.MOV` | HEVC Main 10, 5952×3968 23.976p | 16.0160 s | 384 | 413,554,587 | `3c287f1a25262228ea91947e8cd0693c75a7317293c146f1f4883926d1ebec3a` |

## 4. B5 hook crash and fix

The first B5 build patched the handler entry with a **BL**. That overwrote `x30` before the original prologue saved it; the camera crashed on the still.

The corrected build uses an unconditional **B** (`0x14A0D7AC`) at the site, preserving `x30`. The corrected hook installed and survived the still and video tests. The crash is an instrumentation bug, not a PWCH result.

## 5. Interpretation

Supported:

- The PWCH completion handler is called for a still (JPEG M) with PWF.
- It was not called during FHD ProRes 422 or 6K open-gate H.265 in these runs.
- Stock video in these modes appears to use a different completion/buffer path.

Not established:

- Whether true FHD H.265 uses the handler.
- Whether a RAW still uses the handler (the still was JPEG).
- Whether other video modes (C4K, 5.8K, All-I, etc.) use it.
- Any pixel-buffer or RAW-plane conclusion.

## 6. Next experiments

1. True FHD H.265 10-bit under the B5 hook.
2. True RAW still under the B5 hook.
3. If still-only persists, shift to the video producer/encoder buffer path rather than PWCH.

No sensor, PWCH, or P2M register was written.

## 7. Files

```
stage_b5/
  stage_b5_event_probe.S
  stage_b5_event_probe.bin
  stage_b5_event_probe.py
  stage_b5_backup.json
disasm/
  stage_b5_event_probe.disasm.txt
evidence/
  stage_b5_install_corrected.log
  stage_b5_still_check.log
  stage_b5_h265_check.log          (actually ProRes; label invalid)
  stage_b5_prores_check.log
  stage_b5_6k_check.log
  stage_b5_install_failed_bl.log   (first BL build crash)
media/
  PS528833_JPG_exiv2.txt
  PS528833_JPG_identify.txt
  PS528833_preview_512.jpg
  PS528834_ffprobe.json
  PS528835_ffprobe.json
  PS528836_ffprobe.json
  stat.txt
  SHA256SUMS_MEDIA.txt
reference/
  README_B5_PLAN_PRORES.md
  README_B5_OFFLINE_ANALYSIS.md
  verify_b5_handler.py
MANIFEST.json
SHA256SUMS
```
