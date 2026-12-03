# Stage B3c — clean 1-in-8 PWCH recording run

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Run type:** volatile code cave + volatile TSK4302 hook; no hardware-register writes  
**Result:** clean live-view install, explicit operator stop, post-capture readback: **+750 samples, 0 new active hits**. The recording file was independently verified on SD.

---

## 1. Why this run replaces the earlier B3b/B3c capture claims

The earlier B3b/B3c packages were withdrawn because their snapshot readbacks preceded the actual recording/still. The SD-card timestamps exposed that error. See `reference/TIMING_CORRECTION_2026-11-29.md`.

This run used a strict protocol:

1. Install B3c in **live view** (not playback).
2. Read the baseline.
3. Operator records.
4. Operator replies **done, fully stopped**.
5. Host waits 3 s.
6. Host reads the snapshot.

The recording was not read back until after the explicit stop.

## 2. Install

```bash
python3 camera_probe_stage_a/stage_b3c_probe.py --execute --timeout 5000
```

Pre-install live PWCH:

```text
all channels: TRG=2, PWLSIZE=0
```

Install result:

```text
payload sha256 5aad317e07c0382bddf1e40ad910b15d02c44b9573f8aa1ca3d889c5458faf5c
marker       = 0xC0DE5A5A
handler      = 0xAA0003E4
site         = 0x94B11228
tramp0       = 0x58000050
tramp1       = 0xD61F0200
active_mask  = 0
active_hits  = 0
max_lsize    = 0
RESULT: PASS
```

No playback sentinel. Log: `evidence/stage_b3c_install_clean.log`.

## 3. Baseline

```text
counter      = 478
samples      = 184
active_hits  = 0
active_mask  = 0
max_lsize    = 0
last_ch      = 255
```

Log: `evidence/stage_b3c_clean_baseline.log` (13:25:44 CET).

## 4. Operator action and readback

The operator recorded a short stock clip, pressed DISP once, stopped, and replied **done, fully stopped**. The host waited 3 s, then read the snapshot at 13:26:45 CET, and repeated at 13:26:59 CET.

First post-stop readback:

```text
counter      = 6196
samples      = 798
active_hits  = 0
active_mask  = 0
max_lsize    = 0
last_ch      = 255
```

Second readback:

```text
counter      = 7297
samples      = 934
active_hits  = 0
active_mask  = 0
max_lsize    = 0
last_ch      = 255
```

Delta baseline -> second readback:

```text
field              baseline        after        delta
counter                 478         7297         6819
samples                 184          934          750
active_hits               0            0            0
active_mask               0            0            0
max_lsize                 0            0            0
last_ch                 255          255            0
last_lsize                0            0            0
VERDICT: NO_NEW_ACTIVE
```

Logs: `evidence/stage_b3c_clean_record.log`, `evidence/stage_b3c_clean_record_2.log`, `evidence/b3c_clean_delta_to_second.txt`.

## 5. Media verification

The new clip is `PS528817.MOV`:

```text
size         = 113,438,071 B
duration     = 6.0060 s
frames       = 180
video        = HEVC, 3840x2160, 29.97 fps
creation_time= 2026-11-29T12:27:47Z
sha256       = f03cadef2cf604de5fc0e997e2a041e3d644f7bcd20f8ff301953df543e5b1c1
```

It is the only new clip after the clean run. The file is present on the card; no media file is included in this package. The camera-local clock is roughly 1 h ahead of host CET, so the file timestamp is not used as the primary ordering proof; the operator's explicit stop-before-readback is.

Media metadata: `media/PS528817_ffprobe.json`, `media/stat.txt`, `media/SHA256SUMS_MEDIA.txt`.

## 6. What this establishes

Established:

- B3c at 1-in-8 installs cleanly in live view with no playback sentinel.
- Baseline `active_hits=0`; post-capture `active_hits=0`; delta **0** over **750** samples.
- No PWCH channel met `TRG != 2 || PWLSIZE != 0` in the post-baseline interval.
- Live PWCH stayed `TRG=2`, `PWLSIZE=0`.
- The clip exists on SD and is a real 6.006 s 4K HEVC file.

Not established:

- That every one of the 750 samples falls inside the 6.006 s recording. The interval includes idle before/after.
- That a PWCH burst shorter than the ~100 ms sample spacing did not occur.
- PWF / `PWINTFLG` behavior. B3c deliberately does not read it.
- Any conclusion about the passive RAW tap.

## 7. Interpretation

This is the first clean, post-capture 1-in-8 result. It is much stronger than the withdrawn B3b/B3c runs, but it still is not capture-gated and does not monitor PWF.

The remaining options are:

1. a 1-in-1 run with the same stop-before-readback protocol; or
2. a capture-gated sampler that arms on the recording state; or
3. a parallel read-only probe of PRCH/SRO.

Do not write sensor, P2M, or PWCH registers.

## 8. Files

```
stage_b3c/
  stage_b3c_probe.S
  stage_b3c_probe.bin
  stage_b3c_probe.py
  stage_b3c_backup.json
disasm/
  stage_b3c_probe.disasm.txt
evidence/
  stage_b3c_install_clean.log
  stage_b3c_clean_baseline.log
  stage_b3c_clean_record.log
  stage_b3c_clean_record_2.log
  b3c_clean_delta_to_second.txt
media/
  PS528817_ffprobe.json
  stat.txt
  SHA256SUMS_MEDIA.txt
analyze_b3c.py
reference/
  TIMING_CORRECTION_2026-11-29.md
  README_MEDIA_VERIFICATION.md
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 9. Hashes

```text
77ba2b48e6fd0ca1393998bf789072b921b64781aa8d922c20e119607a2512b7  stage_b3c_probe.S
5aad317e07c0382bddf1e40ad910b15d02c44b9573f8aa1ca3d889c5458faf5c  stage_b3c_probe.bin
50d660a708b83ff0ba266b72960b30161910047fddaa7549a24785965e38db65  stage_b3c_probe.py
```
