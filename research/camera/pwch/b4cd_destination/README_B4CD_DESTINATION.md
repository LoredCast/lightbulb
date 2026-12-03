# B4c/B4d — destination-buffer probe and B4 review corrections

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Run type:** volatile code cave + volatile TSK4302 hooks; no hardware-register writes  
**Result:** B4d captured a real nonzero `PWSAA0` for channel 5: **`0x1_1786_FB38`**. The pointed 256-byte structure is a descriptor/container with fields including 2008, 1376, and 4016 — not yet proven to be pixel data.

---

## 1. Corrections from Astra’s B4 review

### `pwf_hits` was not implemented

Accepted. B4b only implements `pwf_mask` at snapshot `+10`; `+11` is reserved and always zero. The B4b report must not treat `pwf_hits=0` as an independent measurement. The valid B4b negative is:

```text
pwf_mask = 0
```

### B4a clobbered `w2`

Accepted. B4a used `w2` as scratch in the per-channel update. B4b uses `w17`, and B4c/B4d also use `w17`. **B4b is the reference implementation; B4a is retired.** The B4a result is still useful because B4b reproduced the same channel split, but B4a should not be used as code.

### Counter widths and overflow

Accepted. B4a/B4b/B4c/B4d use a compact still-only snapshot:

| Field | Width | Wrap |
| :--- | ---: | ---: |
| `total_hits` | 8-bit | 255 |
| `samples` | 16-bit | 65,535 |
| per-channel hits | 16-bit | 65,535 |
| `PWLSIZE` stored | 16-bit | 65,535 |
| register `PWLSIZE` | 32-bit | 4,294,967,295 |

The still runs are far below these limits (`total_hits=24`), so their counts are valid. This layout is **not suitable for continuous video**; a future design needs 32-bit counters and 32-bit `PWLSIZE` storage.

### “Two all-channel scans” was an overstatement

Accepted. Two hits per channel is consistent with two all-channel scans, but the cumulative table does not preserve the sequence. Four partial-channel scans could produce the same totals. The correct statement is:

> Each channel met the active criterion two times (B4a/B4b) or three times (B4c/B4d); the exact interleaving is not preserved.

## 2. B4c — last-active PWSAA0

B4c adds a 64-bit read of `PWSAA0` for the last active channel and stores it at `0x4_1FCF02C4`.

Result after one still:

```text
samples      = 464
total_hits   = 24
active_mask  = 0xFF
hits/channel = 3
last_ch      = 7
last_pwsa0   = 0
```

So the **last active channel (ch7) had `PWSAA0=0`**. PWSAA0 for the last channel is not a reliable destination indicator. This motivated B4d.

## 3. B4d — last nonzero PWSAA0

B4d stores `PWSAA0` only when it is nonzero, and records the owning channel in snapshot byte `+10`.

Result after one still:

```text
samples      = 602
total_hits   = 24
active_mask  = 0xFF
hits/channel = 3
last_ch      = 7
dma_ch       = 5
last_pwsa0   = 0x1_1786_FB38
```

A second readback five seconds later was identical: `dma_ch=5`, `last_pwsa0=0x1_1786_FB38`, `total_hits=24`.

This address matches the live idle `PWSAA0` of channel 5 observed in the earlier raw dump:

```text
PWSAA0 ch5 = 0x000000011786fb38
```

That is a useful consistency check: the capture is reading the real `PWSAA0` field, not a random value.

### 256-byte descriptor dump

Read-only dump at `0x1_1786_FB38`:

```text
11786fb38  02 00 00 00 00 00 00 00 00 00 00 00 00 00 ff ff
11786fb48  ff ff ff ff ff ff 03 00 ff ff ff ff ff ff ff ff
11786fb58  ff ff 00 00 ff c3 ff 00 a8 2e 86 17 01 00 00 00
11786fb68  0a 00 00 00 00 00 00 00 d8 07 00 00 60 05 00 00
11786fb78  40 bd 78 1d 01 00 00 00 00 00 00 00 00 00 00 00
11786fb88  00 00 ff ff ff ff ff ff ff ff 03 00 ff ff ff ff
11786fb98  ff ff ff ff ff ff ff ff 05 00 ff ff ff ff ff ff
11786fba8  ff ff ff ff ff ff 00 00 00 00 00 00 06 00 00 00
11786fbb8  01 00 00 00 0a 00 00 00 00 00 00 00 d8 07 00 00
11786fbc8  60 05 00 00 00 00 00 00 00 00 00 00 d8 07 00 00
11786fbd8  60 05 00 00 b0 0f 00 00 d8 07 60 05 00 00 00 00
```

Interesting fields:

```text
+0x28  0x1_1786_2EA8   (pointer)
+0x30  0x0000000A
+0x38  0x000007D8 = 2008
+0x3C  0x00000560 = 1376
+0x40  0x1_1D78_BD40   (pointer into firmware/code range)
+0x60  0x00000006
+0x64  0x00000001
+0x68  0x0000000A
+0x70  0x000007D8 = 2008
+0x74  0x00000560 = 1376
+0x80  0x000007D8 = 2008
+0x84  0x00000560 = 1376
+0x88  0x00000FB0 = 4016
+0x8C  0x00000560 = 1376
```

This is a structured descriptor/container, not a raw pixel plane. The repeated 2008 and 1376 values may be line pitch/height or segment geometry. The 2008 value is the same number seen in the old `SAMPLE_RING` lead, but this does not prove that old ring was valid.

The pointer at `+0x28` was read: `0x1_1786_2EA8` contains a short structure (`0,1,0,0x10`), not an obvious pixel plane. The pointer at `+0x40` is in the firmware/code range. The actual pixel buffer has not been identified.

## 4. Media verification

| File | Size (B) | SHA-256 | EXIF |
| :--- | ---: | :--- | :--- |
| `PS528824.RW2` | 29,324,288 | `a5ad61e98a6de448dcb0a94c0fd12ce432b4add41d1b09fd53a967e5fe7089cf` | 14:18:27 |
| `PS528824.JPG` | 7,861,760 | `4804c7e01d308799d02ca56505c49ef3b71217a7503df722c0eb2e5cdc716ce4` | 14:18:27 |
| `PS528825.RW2` | 29,068,288 | `79f548005267b077ae9a6922a5583d98657ae284d2c885704215ea226d794b27` | 14:21:51 |
| `PS528825.JPG` | 7,657,984 | `d66dbaf228586808f1662602eca0857260efeeb2d99b3de0604fae340ec32bf6` | 14:21:51 |

Both are RAW+JPEG pairs. JPEGs are 6000x4000, quality 99; RAWs are 6004x4000. All stills: ISO 6400, 1/50 s, F2.8, auto white balance, continuous AF.

The B4c still is `PS528824` (host baseline 14:17:57, check 14:18:33). The B4d still is `PS528825` (host baseline 14:21:03, check 14:21:57).

## 5. PWF completion semantics

See `FIRMWARE_COMPLETION_ANALYSIS.md`. In short:

- `ce_imgpipe_sen_pwch_process` receives the flag word in `w2`; it tests bits 0/4/8.
- `IM_PRO_PWCH_Interrupt_Ctrl` at `0x1_1DAA_5060` writes `+0x20` (likely write-to-clear) and updates `+0x1C`.
- The stock IRQ handler can clear the flag before the next TSK4302 sample.

Therefore B4b’s `pwf_mask=0` is a valid negative at the sampled instants, but not proof that PWF never asserts.

## 6. What this establishes

Established:

- B4c/B4d reproduce the CH0–3 / CH4–7 split: 25600 vs 3008, three hits per channel.
- A real nonzero `PWSAA0` exists for channel 5: `0x1_1786_FB38`.
- The address matches the earlier live idle dump for ch5.
- The pointed structure is a descriptor/container with fields 2008, 1376, 4016.
- B4b `pwf_mask=0` is valid; `pwf_hits` is not implemented.
- B4a’s `w2` clobber is replaced by `w17` in B4b/B4c/B4d.

Not established:

- That `0x1_1786_FB38` is a pixel buffer or that it contains recoverable RAW.
- The meaning of 2008, 1376, 4016, or the descriptor fields.
- Per-channel destination ownership beyond one nonzero ch5 sample.
- PWF assertion or completion semantics.
- Continuous video behavior.

## 7. Next steps

1. Hook `ce_imgpipe_sen_pwch_process` or `0x1_1DAA_5060` to capture the actual flag word and clear value.
2. Capture `PWSAA0..3`/`PWSAB0..3` per channel, not just one slot.
3. Follow descriptor pointers and identify the actual pixel buffer; validate against RAW geometry.
4. Capture-gated video sampling.

No sensor, P2M, or PWCH register was written.

## 8. Files

```
stage_b4c/
  stage_b4c_probe.S
  stage_b4c_probe.bin
  stage_b4c_probe.py
  stage_b4c_backup.json
stage_b4d/
  stage_b4d_probe.S
  stage_b4d_probe.bin
  stage_b4d_probe.py
  stage_b4d_backup.json
disasm/
  stage_b4c_probe.disasm.txt
  stage_b4d_probe.disasm.txt
evidence/
  stage_b4c_install.log
  stage_b4c_reset_test.log
  stage_b4c_still_baseline.log
  stage_b4c_still_check.log
  stage_b4c_still_host_baseline.txt
  stage_b4c_still_host_after.txt
  stage_b4d_install.log
  stage_b4d_reset_test.log
  stage_b4d_still_baseline.log
  stage_b4d_still_check.log
  stage_b4d_still_check_2.log
  stage_b4d_still_host_baseline.txt
  stage_b4d_still_host_after.txt
  b4d_pwsa0_buffer_256.txt
media/
  PS528824_RW2_exiv2.txt
  PS528824_JPG_exiv2.txt
  PS528825_RW2_exiv2.txt
  PS528825_JPG_exiv2.txt
  PS528824_preview_512.jpg
  PS528825_preview_512.jpg
  stat.txt
  SHA256SUMS_MEDIA.txt
reference/
  README_B4_EXPERIMENTS.md
  FIRMWARE_COMPLETION_ANALYSIS.md
  README_THREE_MODE_STILL.md
  PWCH_REGISTER_MAPPING_PROOF_2026-11-29.md
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 9. Hashes

```text
6a86881761038b3bacb4100f393b8b32e034001eb4989cc6d94d1da40c1754a3  stage_b4c_probe.S
897d2ac1cd38e369dac758dc5932d1f292151e15df973e33095032fb826ea3d9  stage_b4c_probe.bin
a66366adacbcb97dbb7b9ad993c431ea441e284d254cba7fd44038e26cf8e268  stage_b4c_probe.py
0c692595daf40819e6d071437f7323d9fcccea67dfb051e529961d4bc06f402e  stage_b4d_probe.S
1f1061908a95d99b5db9f7c0cebf7c700b470604a9aee49c6f7ad52b2774e198  stage_b4d_probe.bin
0406c4c3c413231bab9550206072179240eb35038cea1ba60dfe958fe213d177  stage_b4d_probe.py
```
