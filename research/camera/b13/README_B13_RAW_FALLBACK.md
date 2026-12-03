# B13 — RAW fallback post-mortem and next trace

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2 (`MC8223`), FW 3.7  
**Result:** **No native RAW clip.** The selected 5.7K RAW quality
(`0x0158`) was rejected by the recorder and fell back to FHD ProRes 422
(`0x01EF`). The camera then crashed during finalization.

This package is the handoff for an independent trace of the rejection and
fallback path. It is a negative result, not a RAW proof.

---

## 1. What is in the crash take

`evidence/clips/PS528845.MOV` is the full crash file (21,954,888 bytes,
SHA-256 `d5deba8651986b8e496d89567c9c901609c9844862d458201ec224aef845870c`).

| Property | Value |
| :--- | :--- |
| Container | QuickTime MOV |
| Sample entry | `apcn` — **Apple ProRes 422** |
| Raster | 1920×1080 |
| Frame rate | 29.97p |
| Bit depth / chroma | 10-bit 4:2:2 |
| Duration | 1.001 s |
| Samples (`stsz`) | 30 |
| Measured bitrate | ~169 Mbps |
| `mdat` size | **1** (unfinalized) |

The camera recorded the **fallback ProRes 422 mode**, not RAW. There is no
`aprn`/`aprh` sample entry and no RAW frame in the file. The 30 ProRes frames
are present in the `moov` sample table, but the media atom was never finalized
before the crash.

Two earlier FHD ProRes 422 references are included as metadata only:

| File | Size | SHA-256 | Duration |
| :--- | ---: | :--- | ---: |
| `PS528843.MOV` | 31,684,100 | `7ee372b424ee52481efb10334288cf1e1bf4073a1494a7642d9de21cc2adac41` | 1.5015 s |
| `PS528844.MOV` | 31,677,860 | `d9ad6faa350772ff2f94a791844d4998d7f0a83e8963fed3d52d79fbfa83f1e8` | 1.5015 s |

Both are `apcn` 1920×1080 29.97p 10-bit ProRes 422. They confirm the normal
record path is healthy.

---

## 2. Sequence that produced the fallback

1. **T1a** exposed quality `0x0158` (descriptor `0x3B1`, profile `0x42`,
   master `f8/f9=3/2`) with four volatile words. Live read confirmed
   `active_fmt=9`, `eep_qual=0x0158`.
2. The stock 2215 Mbps mode did not record: `0x1D064EE0` saw master `w5 > 799`
   and required the USB-SSD flag `+0x6BF5 == 1`; it was 0.
3. **T1b** lowered master `w5`, descriptor bps and mode-row bps to 600 Mbps.
   The recording-time display changed, but the record button still did nothing.
4. The card reports `[0x1_15D7_1B18] = 0x0000001E` (**V30**). The 600 Mbps
   branch at `0x1CF8546C` requires V90 (>89). T1b-V30
   redirected that branch and spoofed the speed struct to 90/90.
5. **T1d** changed the mode row to 1920×1080, `f3c=9`, 600M. Still no record.
6. **T1e** also changed master `f2` from `0x0A` (5.7K class) to `4` (FHD class).
   The camera recorded for the requested ~0.3 s, produced 30 frames of
   **ProRes 422**, and crashed during finalization.

The fallback is deterministic across the raster/rate/class changes: the
recorder never reached the RAW encoder.

---

## 3. Interpretation

**Proven:**

- The FHD ProRes 422 path (`0x01EF`, `apcn`) records normally.
- The crash take is `apcn`, not `aprn`/`aprh`; no RAW frames exist.
- The selected quality was `0x0158` (`eep_qual=0x0158`, `active_fmt=9`).
- The recorder fell back to `0x01EF` before the encoder.
- The `mdat` was unfinalized when the camera crashed.

**Not proven:**

- Which field causes the rejection: descriptor profile `0x42`, master
  `f8/f9=3/2`, mode-row `f3c=9`, or a body/model capability flag.
- Whether the S5 II body has a ProRes RAW capability gate that the S5 II X
  does not.
- Whether the Bayer input path exists at all.
- Whether `f3c=9` and `VCL_INIT_PARAM.format=9` share an enumeration.

The rejection is at the **quality/profile validation / fallback** layer, not
the encoder rate or raster. More bitrate or geometry patches are not indicated.

---

## 4. Recommended next trace (for ASTRA)

1. **Find the quality-validation/fallback function.** It reads quality
   `0x0158`, rejects the profile and writes `0x01EF` (or leaves the previous
   mode). Trace the readers of:
   - descriptor profile `0x3B1 +0x38` (`0x42`);
   - master `0x0158` `f8/f9` (`3/2`);
   - mode row `0x1DC3D1A0 +0x3C` (`9`).
   Look for a fallback store of `0x01EF` or a "default quality" constant.
2. **Isolate the gate with a control.** Clone `0x0158` to a ProRes 422 shape:
   descriptor `0x3B1` profile `0x4D`, master `f8/f9=1/1`, mode row `f3c=7`.
   If it records, profile `0x42`/`f3c=9` is the rejection point. If it still
   falls back, the `0x0158` quality→mode mapping is broken.
3. **Profile → plug-in format.** Prove or disprove `0x42 → format 8/9` and
   `0x4C/0x4D → format 0/1`. The encoder init copies
   `VCL_INIT_PARAM+0x4` → `Prores+0x1D0` → config `+0x0`; the CFA copy is
   `Prores+0x1D8` → config `+0x18`.
4. **Body capability diff.** Compare the S5 II and S5 II X app/postboot
   ProRes plug-in capability flags (`0x1F5254F0`, `0x1F5226D0`, `0x1F527B80`,
   `0x1F593A60`) without recording. A IIX-only RAW flag would explain the
   fallback.
5. **Do not** apply further blind table patches. The T1e crash shows that an
   inconsistent quality/profile state can destabilize finalization.

---

## 5. Recovery

- The camera crashed; recover with a battery pull ≥5 s. All B13 changes were
  volatile DRAM. The saved `eep_qual=0x0158` may persist; use the stock Reset
  if the camera does not boot cleanly.
- The card was mounted read-only and the crash clip copied before any write.
  Do not format or repair the original card.
- No NAND, boot-chain, EEPROM, calibration, sensor, P2M or PWCH write was made
  for B13. The only writes were volatile DRAM/op-0x66 cave words.

---

## 6. Verifier

`scripts/verify_b13.py` checks:

- the crash clip's `apcn` sample entry, 1920×1080, 30 samples, `mdat` size 1;
- no `aprn`/`aprh` sample entry;
- the two reference hashes and the crash-clip hash;
- the five patch payload hashes;
- the live preflight and T1a/T1b/T1b-V30/T1d/T1e apply results;
- `active_fmt=9`, `eep_qual=0x0158` at selection.

Run it from the package root:

```bash
python3 scripts/verify_b13.py
```
