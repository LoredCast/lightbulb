# Geometry M run — PWLSIZE unchanged at 4272×2848 JPEG

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`  
**Attempted setting:** APS-C crop via internal zoom  
**Actual result:** the camera wrote a **4272×2848 JPEG**, which is the **M** JPEG size, not APS-C (~3984×2656). This is a valid JPEG-M geometry data point, not an APS-C test.

---

## 1. Result

| Measurement | Value |
| :--- | :--- |
| JPEG dimensions | **4272×2848** |
| JPEG size | 4,624,896 B |
| JPEG quality | 99 |
| EXIF `DateTimeOriginal` | 14:54:06 |
| HWCH active hits | 24 (3 per channel) |
| Active mask | 0xFF |
| CH0–3 `PWLSIZE` | 25600 |
| CH4–7 `PWLSIZE` | 3008 |
| Last nonzero `+0x40` | ch6 `0x1_190BAA10` |

The full-frame baseline was:

| Measurement | Value |
| :--- | :--- |
| JPEG dimensions | 6000×4000 |
| CH0–3 `PWLSIZE` | 25600 |
| CH4–7 `PWLSIZE` | 3008 |

So the JPEG output width changed from 6000 to 4272, but `PWLSIZE` stayed exactly the same.

## 2. Interpretation

This is the first successful change of the JPEG dimension variable. The result is:

> `PWLSIZE=25600/3008` does not scale with JPEG M output size. It is likely tied to an upstream sensor/display/intermediate geometry, not the JPEG encoder dimensions.

This is consistent with Astra’s caution that a JPEG size comparison might only show that PWCH operates before JPEG scaling. It does not identify the pixel format or prove a RAW path.

## 3. The channel-6 pointer moved by 0x200

The last nonzero `+0x40` for channel 6 was:

```text
previous full-frame run: 0x1_190BA810
this M run:              0x1_190BAA10
```

The +0x200 offset is a ring/offset clue, but the object is not identified. It is not proof of a capture buffer.

## 4. Endpoint note

The first reset attempt timed out the service endpoint. A USB configuration reset recovered it; the hook remained installed and the snapshot was reset. The successful baseline read was `samples=0`, `total_hits=0`. Logs are included.

## 5. Media

```text
PS528832.JPG  4,624,896 B  4272×2848  quality 99
SHA-256 d61e0822dd3228e08f79f49090c6330fb702bddc8f80818510faf4a79ce76e63
EXIF 2026:11:29 14:54:06
```

## 6. What remains

- A true APS-C crop test, verified by the resulting dimensions (~3984×2656).
- Channel-6 object identification.
- Container surface format.
- `PWSAA/PWSAB` semantics.

## 7. Files

```
README_GEOMETRY_M.md
evidence/
  stage_b4d_apsc_install.log
  stage_b4d_apsc_reset.log
  stage_b4d_apsc_baseline2.log
  stage_b4d_apsc_check.log
  stage_b4d_apsc_host_baseline.txt
  stage_b4d_apsc_host_after.txt
media/
  PS528832_JPG_exiv2.txt
  PS528832_JPG_identify.txt
  PS528832_preview_512.jpg
  stat.txt
  SHA256SUMS_MEDIA.txt
MANIFEST.json
SHA256SUMS
```
