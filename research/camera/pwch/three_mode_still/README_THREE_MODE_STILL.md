# Three-mode still comparison — JPEG-only, RAW-only, RAW+JPEG

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Run type:** volatile B3e hook + B3f host reset/read; no hardware-register writes  
**Result:** all three still modes activate PWCH, with the same channel mask and the same `PWLSIZE` range. PWCH is therefore **not RAW-exclusive** in this test.

---

## 1. Why this experiment

Astra’s B3e review correctly distinguished “capture-correlated PWCH register activity” from “proven RAW pixel transfer.” The recommended next test was to compare three still modes under otherwise identical conditions:

1. JPEG only
2. RAW only
3. RAW+JPEG

This package is that comparison.

## 2. Method

- B3e hook: reads `TRG` and `PWLSIZE` for PWCH0..7 every 8th TSK4302 call, cumulative `active_hits`/`active_mask`/`max_lsize`.
- B3f host tool: freezes the hook with `0x5A5A` at snapshot `+40`, resets the snapshot, reads it strictly, then resumes.
- Before each mode: `--reset`; baseline `samples=1`, `active_hits=0`, `last_ch=255`, `first_ch=255`.
- After each still: operator says **done**; host waits 3 s; `--check` freezes and reads.
- The camera clock had been corrected before the run; each still EXIF time falls inside the host action window.

## 3. Results

| Mode | Active hits | Mask | First | Last | Max LSIZE | Samples |
| :--- | ---: | ---: | :--- | :--- | ---: | ---: |
| JPEG only | 16 | 0xFF | ch0 / 25600 | ch7 / 3008 | 25600 | 200 |
| RAW only | 16 | 0xFF | ch0 / 25600 | ch7 / 3008 | 25600 | 234 |
| RAW+JPEG | 24 | 0xFF | ch0 / 25600 | ch7 / 3008 | 25600 | 185 |

`active_hits` is one count per active channel per sample. 16 is consistent with two all-channel scans; 24 is consistent with three. The actual distribution is not preserved; the count difference may be an extra pass or sampling-phase effect, so it is a lead, not a conclusion.

All three modes returned to `TRG=2`, `PWLSIZE=0` in live view after the still.

## 4. Media verification

The files confirm the modes were actually different:

| Mode | File(s) | Size (B) | EXIF `DateTimeOriginal` | Host window |
| :--- | :--- | ---: | :--- | :--- |
| JPEG only | `PS528819.JPG` | 6,782,464 | 13:49:46 | 13:49:36–13:49:54 |
| RAW only | `PS528820.RW2` | 29,284,352 | 13:50:38 | 13:50:20–13:50:46 |
| RAW+JPEG | `PS528821.RW2` + `.JPG` | 29,398,528 + 7,451,136 | 13:51:20 | 13:51:10–13:51:26 |

- JPEG-only produced only a JPEG; no RW2 companion.
- RAW-only produced only an RW2; no JPEG companion.
- RAW+JPEG produced both.
- JPEGs are 6000x4000, quality 99.
- All stills: ISO 6400, 1/50 s, F2.8, auto white balance, continuous AF.
- File `mtime` matches EXIF to the second; no timezone/hour offset.

Hashes:

```text
1264d95a48ab3081a4feb2b52611b91dde8b6f9709179d72ce2a90cf50d5ae66  PS528819.JPG
c8b01b3d8c4385f8879ad6e3d1888bdbc785dbc7fee08fe421fb270b913fb1de  PS528820.RW2
b91b4fcf5598c3fb40609be34702f55f34950c9eb4b68d5a2b75cda7531b3462  PS528821.RW2
80276efd62f9db705a59714c3b345f8c70ddf906a6ea56eaa246be55c4d5d1db  PS528821.JPG
```

## 5. Interpretation

What this establishes:

- PWCH activity is not exclusive to RAW capture. JPEG-only also activates all eight channels.
- The same `active_mask=0xFF`, `first_lsize=25600`, `last_lsize=3008`, `max_lsize=25600` appears in all three modes.
- The register activity is therefore associated with a shared still-image processing path, not a RAW-only DMA path.
- The three-mode test is reproducible with the reset/freeze design.

What it does **not** establish:

- That PWCH is transferring RAW pixels.
- That any channel carries a recoverable RAW plane.
- DMA completion or destination-buffer ownership.
- `PWINTFLG`/PWF semantics.
- That video recording uses PWCH.

The correct summary is:

> All three still modes — JPEG-only, RAW-only, and RAW+JPEG — produced capture-correlated PWCH register activity with the same channel mask and line-size range. This is evidence of a shared still-image processing path, not proof of a RAW transfer.

## 6. Next steps

1. Per-channel historical ring of `TRG`/`PWLSIZE`/`PWINTFLG` to capture the actual sequence, not just cumulative counts.
2. Independent PWF completion monitoring.
3. Destination-buffer identification via `PWSAA/PWSAB`.
4. Video capture-gated sampling; do not infer video behavior from stills.

No sensor, P2M, or PWCH register was written.

## 7. Files

```
stage_b3f/
  stage_b3f_probe.py       B3f host reset/read tool
  stage_b3e_probe.S        B3e hook source
  stage_b3e_probe.bin      B3e payload
disasm/
  stage_b3e_probe.disasm.txt
evidence/
  stage_b3f_install.log
  stage_b3f_reset_test.log
  stage_b3f_jpeg_baseline.log
  stage_b3f_jpeg_check.log
  stage_b3f_jpeg_host_baseline.txt
  stage_b3f_jpeg_host_after.txt
  stage_b3f_raw_baseline.log
  stage_b3f_raw_check.log
  stage_b3f_raw_host_baseline.txt
  stage_b3f_raw_host_after.txt
  stage_b3f_rawjpeg_baseline.log
  stage_b3f_rawjpeg_check.log
  stage_b3f_rawjpeg_host_baseline.txt
  stage_b3f_rawjpeg_host_after.txt
media/
  PS528819_JPG_exiv2.txt
  PS528820_RW2_exiv2.txt
  PS528821_RW2_exiv2.txt
  PS528821_JPG_exiv2.txt
  PS528819_preview_512.jpg
  PS528821_preview_512.jpg
  stat.txt
  SHA256SUMS_MEDIA.txt
reference/
  README_KNOWN_POSITIVE_STILL.md
  PWCH_REGISTER_MAPPING_PROOF_2026-11-29.md
  README_RESPONSE_TO_ASTRA_R3.md
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 8. Hashes

```text
f0f25c189106dbbd28caf641de8efe5836f682ab3e1edecd9f633a3c210988db  stage_b3e_probe.bin
1b8fc28b24b352dad06136213e2bea4c998cf309217388a03c7a4133edba7611  stage_b3f_probe.py
```
