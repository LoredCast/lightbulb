# Timing correction — B3b/B3c snapshot results are idle-only

**Date:** 2026-11-29  
**Status:** the B3b and B3c `NO_ACTIVE` snapshot results must **not** be used as capture results.  
**Reason:** the host read the snapshot before the operator's recording/still, not after it. The SD-card media verification exposed the mismatch.

---

## Evidence

The SD card was mounted read-only and the recent files were inspected. Camera-local time is UTC+2; the host is CET (UTC+1). MOV `creation_time` is the recording start in UTC; file `mtime` is the close time in camera-local time.

| Event | Host time (CET) | Camera-file evidence |
| :--- | :--- | :--- |
| B3b recording | **13:13:12–13:13:23** | `PS528814.MOV`, creation `12:13:12Z`, duration 9.5095 s |
| B3b still | **13:15:37** | `PS528815.RW2` + `.JPG`, `DateTimeOriginal 2026:11:29 14:15:37` |
| B3c recording | **13:19:29–13:19:38** | `PS528816.MOV`, creation `12:19:29Z`, duration 8.5085 s |

Snapshot readbacks:

| Readback | Host log time | Before/after capture |
| :--- | :--- | :--- |
| B3b install | 13:11:29 | before B3b recording |
| B3b check 1 | 13:12:03 | before B3b recording |
| B3b check 2 | 13:12:28 | before B3b recording |
| B3b still check | 13:14:24 | before B3b still |
| B3c install | 13:16:23 | before B3c recording |
| B3c live baseline | 13:17:30 | before B3c recording |
| B3c check 1 | 13:18:53 | before B3c recording |
| B3c check 2 | 13:19:14 | before B3c recording |

Therefore:

- B3b `samples=45/80/232`, `active_hits=0` are **idle samples**, not recording or still samples.
- B3c `samples=690 -> 1518`, `active_hits=4216 -> 4216` are **idle samples**. The 828-sample delta occurred before the B3c recording started.
- The B3b/B3c “NO_ACTIVE” capture conclusions are invalid.

## What is still valid

- The B3b and B3c hooks installed and survived without wedging the endpoint.
- The B3c playback sentinel `PWLSIZE=0xFFFFFFF8` is real and documented.
- The media files exist and were independently hashed:
  - B3b recording `PS528814.MOV` (9.5095 s, 4K HEVC, 178,067,040 B).
  - B3b still `PS528815.RW2` + `.JPG` (RAW+JPEG; JPEG 6000x4000, quality 99).
  - B3c recording `PS528816.MOV` (8.5085 s, 4K HEVC, 162,312,016 B).
- Media verification package: `camera_media_verification_2026-11-29.zip`.

## Required correction

A fresh run must:

1. Reinstall the hook after a battery pull.
2. Take the baseline immediately before the operator starts.
3. **Wait for the operator's explicit “done” after stopping.**
4. Wait 2–3 seconds for file finalization.
5. Only then read the snapshot.
6. Confirm the media file start/end time brackets the readback window.

Until that run, treat the B3b/B3c capture claims as withdrawn.

## Resolution

A clean live-view rerun with the stop-before-readback protocol is complete:

- Package: `camera_pwch/camera_probe_b3c_clean_record_2026-11-29.zip`
- Baseline `active_hits=0`, post-capture `active_hits=0`
- Delta: **+750 samples, 0 new active hits**
- Media: `PS528817.MOV`, 6.006 s, 4K HEVC, SHA-256 `f03cadef...`

The clean run supersedes the B3b/B3c capture claims. The earlier packages remain in the folder for history and for the playback-sentinel observation.
