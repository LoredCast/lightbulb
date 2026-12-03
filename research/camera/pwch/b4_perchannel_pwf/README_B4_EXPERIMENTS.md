# B4 experiments — per-channel PWCH history and independent PWF monitoring

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Run type:** volatile code cave + volatile TSK4302 hooks; no hardware-register writes  
**Result:** stable per-channel split — CH0–3 at `PWLSIZE=25600`, CH4–7 at `PWLSIZE=3008` — and **no PWINTFLG bit-0 observed** at 1-in-8 sampling. Reading `PWINTFLG` did not wedge the endpoint.

---

## 1. What was run

Two still experiments after the known-positive B3e result:

| Build | Purpose | Result |
| :--- | :--- | :--- |
| **B4a** | Per-channel history: hits, last/max `PWLSIZE` for each channel | CH0–3 = 25600, CH4–7 = 3008 |
| **B4b** | Same table + independent `PWINTFLG` bit-0 mask | Same table; `pwf_mask=0`, `pwf_hits=0` |

Both used the freeze/reset host design: freeze the hook, clear the 60-byte snapshot, unfreeze, take a still, freeze and read, then resume.

An earlier B4a layout used an 80-byte table that extended into `0x2B4/0x2B8`; that layout reset the camera during install. The shipped B4a/B4b use the compact 60-byte table at `0x264..0x29F`, with counter `0x2A0`, trampoline `0x2B0`, marker `0x2C0`, and freeze `0x2C8`. The failed log is kept as `evidence/stage_b4a_install_failed_first_layout.log`.

## 2. B4a — per-channel result

Baseline:

```text
host        13:58:20 CET
samples     41
total_hits  0
all channels hits=0
```

After one still:

```text
host        14:00:09 CET (operator done)
samples     1160
total_hits  16
active_mask 0xFF
last_ch     7
last_trg    2
pwf_mask    0
```

Per-channel table:

| Channel | Hits | Last LSIZE | Max LSIZE |
| ---: | ---: | ---: | ---: |
| 0 | 2 | 25600 | 25600 |
| 1 | 2 | 25600 | 25600 |
| 2 | 2 | 25600 | 25600 |
| 3 | 2 | 25600 | 25600 |
| 4 | 2 | 3008 | 3008 |
| 5 | 2 | 3008 | 3008 |
| 6 | 2 | 3008 | 3008 |
| 7 | 2 | 3008 | 3008 |

This is two all-channel scans: the first four channels at 25,600; the last four at 3,008. The split is stable and matches the earlier global `first_lsize=25600` / `last_lsize=3008` observations.

The still is `PS528822.RW2` + `.JPG`, `DateTimeOriginal 13:59:59`, inside the host window.

## 3. B4b — independent PWINTFLG

B4b adds one load of `PWINTFLG` (`+0x20`) per channel per sample. If bit 0 is set, the hook sets the corresponding bit in `pwf_mask`. This is independent of the active test.

Baseline:

```text
host        14:04:02 CET
samples     37
total_hits  0
pwf_mask    0
```

After one still:

```text
host        14:04:21 CET (operator done)
samples     258
total_hits  16
active_mask 0xFF
pwf_mask    0
pwf_hits    0
last_ch     7
last_trg    2
```

Second readback five seconds later:

```text
samples     480
total_hits  16
active_mask 0xFF
pwf_mask    0
```

Per-channel table was identical to B4a: CH0–3 = 25600, CH4–7 = 3008, two hits each.

The still is `PS528823.RW2` + `.JPG`, `DateTimeOriginal 14:04:13`, inside the host window.

### Interpretation of the PWF result

- Reading `PWINTFLG` did not wedge the service endpoint.
- `pwf_mask=0` means bit 0 was not observed at any 1-in-8 sample, including the still.
- This is **not** proof that PWF never asserts. The flag may be cleared by the stock IRQ handler before the next TSK4302 sample, or it may be write-1-to-clear.
- A 1-in-1 or IRQ-level monitor is needed to make a stronger PWF statement.

## 4. Media verification

| File | Size (B) | SHA-256 | EXIF |
| :--- | ---: | :--- | :--- |
| `PS528822.RW2` | 29,234,176 | `57405bd7c7cae19c13fb1f94a2de6c4a5b7925cd6c6b4537b262f074f8f4aad6` | 13:59:59 |
| `PS528822.JPG` | 7,226,880 | `e1fe2157cb96d03ffa8b77d6d3a2fd795190ce5153701e8b1d62bd01df5eb263` | 13:59:59 |
| `PS528823.RW2` | 29,097,472 | `64b0ed9d67512cf42c65ce109d4644d8b4fecf4f495e23da4d9aff11cb5103fa` | 14:04:13 |
| `PS528823.JPG` | 7,250,432 | `6d8cf0b1ebe56893934305f63a34a6c3acabbea30798045bc8cb0b1ac8ecaad5` | 14:04:13 |

Both are RAW+JPEG pairs. JPEGs are 6000x4000, quality 99; RAWs are 6004x4000. All stills: ISO 6400, 1/50 s, F2.8, auto white balance, continuous AF.

## 5. What this establishes

Established:

- Per-channel PWCH activity is stable across two independent still runs.
- CH0–3 consistently report `PWLSIZE=25600`; CH4–7 report `3008`.
- Each channel is active in two sampled passes; total hits are 16.
- `PWINTFLG` bit 0 was not observed at the TSK4302 1-in-8 sampling points.
- Reading `PWINTFLG` for all channels is survivable in this run.
- Both stills are real RAW+JPEG files with EXIF times inside the host action windows.

Not established:

- Which channel group maps to which RAW plane, ring, or destination buffer.
- That `PWLSIZE` is in bytes for a specific plane; the units and plane mapping are still inferred.
- That PWF never asserts; the flag may be cleared before sampling.
- DMA completion or destination addresses (`PWSAA/PWSAB`).
- Video capture-gated behavior.

## 6. Relationship to the three-mode result

The earlier three-mode package showed that JPEG-only, RAW-only, and RAW+JPEG all activate PWCH with the same channel mask and line-size range. B4a/B4b now add:

- per-channel split: CH0–3 = 25600, CH4–7 = 3008;
- independent PWF bit-0 negative at 1-in-8;
- real still-file verification for both runs.

The three-mode result remains the evidence that PWCH is not RAW-exclusive. B4 does not change that; it refines the channel pattern.

## 7. Next steps

1. **1-in-1 or IRQ-level PWF**: catch short completion pulses; current 1-in-8 sampling may miss them.
2. **Destination-buffer capture**: add `PWSAA0/PWSAB0` for active channels; this needs a larger safe buffer or a redesigned code-cave layout.
3. **Capture-gated video**: do not infer video behavior from stills.
4. **Plane mapping**: correlate CH0–3/CH4–7 with P2M/PRCH/SRO geometry.

No sensor, P2M, or PWCH register was written.

## 8. Files

```
stage_b4a/
  stage_b4a_probe.S
  stage_b4a_probe.bin
  stage_b4a_probe.py
  stage_b4a_backup.json
stage_b4b/
  stage_b4b_probe.S
  stage_b4b_probe.bin
  stage_b4b_probe.py
  stage_b4b_backup.json
disasm/
  stage_b4a_probe.disasm.txt
  stage_b4b_probe.disasm.txt
evidence/
  stage_b4a_install.log
  stage_b4a_install_failed_first_layout.log
  stage_b4a_reset_test.log
  stage_b4a_still_baseline.log
  stage_b4a_still_check.log
  stage_b4a_still_host_baseline.txt
  stage_b4a_still_host_after.txt
  stage_b4b_install.log
  stage_b4b_reset_test.log
  stage_b4b_still_baseline.log
  stage_b4b_still_check.log
  stage_b4b_still_check_2.log
  stage_b4b_still_host_baseline.txt
  stage_b4b_still_host_after.txt
media/
  PS528822_RW2_exiv2.txt
  PS528822_JPG_exiv2.txt
  PS528823_RW2_exiv2.txt
  PS528823_JPG_exiv2.txt
  PS528822_preview_512.jpg
  PS528823_preview_512.jpg
  stat.txt
  SHA256SUMS_MEDIA.txt
reference/
  README_KNOWN_POSITIVE_STILL.md
  README_THREE_MODE_STILL.md
  PWCH_REGISTER_MAPPING_PROOF_2026-11-29.md
  README_RESPONSE_TO_ASTRA_R3.md
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 9. Hashes

```text
16f5d49582f0caf456e2bcd2d46a309e324a6855ec1f8c1c04264eb2173423aa  stage_b4a_probe.S
bb036b6e133c80f6f2da0012980f7386853027e2b293c0a2f07e842576f19be0  stage_b4a_probe.bin
27ead0317e2a0bf95f043f6ec417ad32d4f0ca6ce32cc3863472aea80c8cd209  stage_b4a_probe.py
21825165cf09386f6ab1517ceeacfd1acd78f9629f79350a5c28a61a7e5dea68  stage_b4b_probe.S
ec913c4d69499a3db48bc781e73294bbd44fc781754c136abb2c6f4bf2d42b8d  stage_b4b_probe.bin
5d0b9b7cc05d21e73b6d0719c78db1d3ff4718c41d78844d4477ef6adfebb331  stage_b4b_probe.py
```
