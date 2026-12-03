# Geometry-M correction — this was a 1.4× Crop Zoom, not ordinary M resizing

**Date:** 2026-11-29  
**Status:** Astra’s EXIF observation is accepted. The 4272×2848 capture is consistent with the S5 II’s 1.4× Crop Zoom at M size, not a standard full-frame M resize.

---

## 1. EXIF evidence

`PS528832.JPG`:

```text
Lens                         VILTROX AF 20mm F2.8 L
FocalLength                  20.0 mm
FocalLengthIn35mmFilm        28.0 mm
DigitalZoomRatio             0.0
OpticalZoomMode              Standard
Image dimensions             4272×2848
```

The equivalent-focal multiplier is:

```text
28 / 20 = 1.4×
```

This matches the S5 II 1.4× Crop Zoom at M size.

## 2. Corrected interpretation

Earlier wording:

> “JPEG M size changed but PWLSIZE stayed the same; PWLSIZE does not scale with JPEG output size.”

That was too broad. The correct statement is:

> A 1.4× Crop Zoom at 4272×2848 produced the same `PWLSIZE=25600/3008` values as the full-frame 6000×4000 capture. This is consistent with PWCH operating upstream of the crop or using a fixed intermediate geometry. It does **not** establish ordinary full-frame JPEG-M resize behavior.

The crop interpretation makes the result more interesting: the field of view changed, but the PWCH line sizes did not.

## 3. What this does and does not show

Consistent with:

- PWCH operates before the 1.4× crop;
- PWCH uses fixed internal geometry;
- the crop is applied downstream of the PWCH configuration.

Not established:

- ordinary full-frame JPEG-M resize behavior;
- a true APS-C capture;
- that PWCH carries RAW pixels;
- that the 1.4× crop is upstream or downstream of the RAW/JPEG branch.

## 4. Controlled comparison needed

Use the same lens, camera position, and subject:

| Test | Output | Equivalent focal length |
| :--- | :--- | :--- |
| Full-frame JPEG L | 6000×4000 | 20 mm |
| Full-frame JPEG M, zoom off | 4272×2848 | 20 mm |
| JPEG M, 1.4× Crop Zoom | 4272×2848 | 28 mm |
| JPEG S, 2× Crop Zoom | 3024×2016 | 40 mm |
| Actual APS-C capture | 3984×2656 | ~30 mm |

The second and third tests are the key pair: same dimensions, different field of view.

## 5. CH6 pointer movement

The ch6 retained `+0x40` moved:

```text
0x1_190BA810 -> 0x1_190BAA10   (+0x200)
```

This may be a rotating or consecutive software record. Two observations do not establish a ring or an object size. The earlier 512-byte read length does not imply the object is 512 bytes.

## 6. USB reset reliability

The reset log contains two `USBTimeoutError` failures before recovery. The reset procedure is **not fully stable**; this should be treated as an instrumentation limitation, not hidden.

## 7. Next priorities

1. Verify PWSAA/PWSAB semantics from the active driver path.
2. Compare the full-frame M (zoom off) vs M 1.4× Crop Zoom pair.
3. Decode the CH6 software records.
4. Genuine APS-C comparison.
5. Completion-event semantics.

## 8. Files

```
README_CROP_CORRECTION.md
evidence/PS528832_JPG_exiv2.txt
MANIFEST.json
SHA256SUMS
```
