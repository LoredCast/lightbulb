# Known-positive PWCH observation during a RAW+JPEG still

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Run type:** volatile code cave + volatile TSK4302 hook; no hardware-register writes  
**Result:** a still produced **16 active PWCH hits across all eight channels**, with `max_lsize=25600`. This is the first known-positive PWCH observation.

---

## 1. Why this run matters

Previous recording runs observed no active PWCH, but they were not capture-gated and their timestamps were disputed. This run used:

- a live-view baseline with `active_hits=0`;
- a host-controlled freeze word so the snapshot is read statically;
- a strict seqlock read;
- an explicit operator `done` before the readback;
- a camera clock that had just been corrected and was checked against the host.

The still triggered PWCH. This proves the hook, the register offsets, and the active test can detect real PWCH activity. The passive RAW tap is therefore still viable.

## 2. B3e freeze-controlled reader

B3e adds a 16-bit freeze word at snapshot `+40`:

- host writes `0x5A5A` to cached alias `0x1_1FCF028C`;
- the hook stops updating the snapshot;
- host reads the static 15-word snapshot with the strict seqlock check;
- host writes `0` to resume.

This avoids the B3c reader race. All readbacks in this run used `read_attempts=1`.

### Install note

The first B3e install log ends with a host-side `struct.error` in `freeze()`: the script tried to pass the uncached alias `0x4_1FCF028C` through the 32-bit op-0x76 index. The hook itself installed successfully. The host script was corrected to use the cached alias `0x1_1FCF028C`; all subsequent readbacks worked. This was a host bug, not a camera fault.

## 3. Baseline

Host time: **2026-11-29 13:41:30 CET**

```text
counter      = 1133
seq          = 276
samples      = 138
active_mask  = 0
active_hits  = 0
max_lsize    = 0
last_ch      = 255
first_ch     = 255
snapshot_frozen = true
read_attempts   = 1
```

Live PWCH: all channels `TRG=2`, `PWLSIZE=0`.

Log: `evidence/stage_b3e_still_baseline.log`.

## 4. Still action and readback

The operator took one RAW+JPEG still and replied **done**. Host time at reply: **13:42:03 CET**. The host waited 3 s, then read the frozen snapshot:

```text
counter      = 4113
seq          = 1016
samples      = 508
active_mask  = 255
active_hits  = 16
first_ch     = 0
first_lsize  = 25600
last_ch     = 7
last_lsize   = 3008
max_lsize    = 25600
snapshot_frozen = true
read_attempts   = 1
```

A second readback five seconds later:

```text
samples      = 606
active_hits  = 16
active_mask  = 255
max_lsize    = 25600
```

The active count did not increase after the still, so the 16 hits were a transient still-capture event.

Logs:

- `evidence/stage_b3e_still_check.log`
- `evidence/stage_b3e_still_check_2.log`
- `evidence/stage_b3e_still_host_baseline.txt`
- `evidence/stage_b3e_still_host_after.txt`

## 5. Timestamp calibration

The camera clock was corrected immediately before this run.

| Event | Host time (CET) |
| :--- | :--- |
| Baseline check | 13:41:30.27–13:41:30.95 |
| Operator reply `done` | 13:42:03.03 |
| Still EXIF `DateTimeOriginal` | **13:41:52** |
| Still file `mtime` | **13:41:52** |

The still timestamp falls inside the host action window, and the file `mtime` matches the EXIF second. There is no hour-scale offset. The residual uncertainty is the human action window, not a clock error.

## 6. Media verification

The new still is a RAW+JPEG pair:

```text
PS528818.RW2   29,714,944 B   SHA-256 ea6dbab0fa3babfc5900c8a8cc92f07d27e2b16db7321a7a1e4073581fd7c2a9
PS528818.JPG    7,702,016 B   SHA-256 7cde142166112b53ce3429375505996c9df728d918a326c706c04704861f36f1
```

Both have:

```text
DateTimeOriginal = 2026:11:29 13:41:52
ExposureTime     = 1/50 s
FNumber          = F2.8
ISO              = 6400
WhiteBalance     = Auto
FocusMode        = Auto, continuous
```

The JPEG is full **6000x4000**, quality 99. The RAW is **6004x4000**. A 512-pixel preview is included.

## 7. What this proves

Proven:

- PWCH0..7 are all used during a still capture.
- The hook and register offsets detect real activity.
- `PWLSIZE` reached **25600** during the still.
- The active state was transient: live view returned to all-zero.
- The freeze-controlled snapshot is race-free in practice (`read_attempts=1`).
- The camera clock is now consistent with the host at the minute/second level.

Not yet proven:

- Which channel/LSIZE corresponds to which RAW plane or ring.
- Whether the stock video recorder uses PWCH. The previous video runs remain capture-coverage-limited.
- `PWINTFLG`/PWF semantics.
- The exact mapping from `PWLSIZE=25600` and `3008` to image geometry.

## 8. Next steps

1. Repeat the still at **1-in-1** or with a ring of per-sample records to resolve the channel/LSIZE sequence.
2. Map `PWCH` channels to P2M/PRCH/SRO geometry.
3. Add independent `PWINTFLG`/PWF monitoring now that a known-positive exists.
4. Revisit video with a capture-gated sampler; do not assume the still result applies to video.

No sensor, P2M, or PWCH register was written.

## 9. Files

```
stage_b3e/
  stage_b3e_probe.S
  stage_b3e_probe.bin
  stage_b3e_probe.py
  stage_b3e_backup.json
disasm/
  stage_b3e_probe.disasm.txt
evidence/
  stage_b3e_install.log
  stage_b3e_still_baseline.log
  stage_b3e_still_check.log
  stage_b3e_still_check_2.log
  stage_b3e_still_host_baseline.txt
  stage_b3e_still_host_after.txt
media/
  PS528818_JPG_exiv2.txt
  PS528818_RW2_exiv2.txt
  PS528818_preview_512.jpg
  stat.txt
  SHA256SUMS_MEDIA.txt
reference/
  README_RESPONSE_TO_ASTRA_R3.md
  PWCH_REGISTER_MAPPING_PROOF_2026-11-29.md
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 10. Hashes

```text
5bdf3ec26f436aba5eb052b18eb1566e1d47fc607d6af98ae9e16f2ba9e2c4be  stage_b3e_probe.S
f0f25c189106dbbd28caf641de8efe5836f682ab3e1edecd9f633a3c210988db  stage_b3e_probe.bin
e865f989fe7fed9009c10efa05b185820fa9580a6f55d4bf4bc3fe5c04c0ff46  stage_b3e_probe.py
```
