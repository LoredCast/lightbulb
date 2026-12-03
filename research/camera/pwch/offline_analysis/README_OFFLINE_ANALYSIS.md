# Offline analysis — channel-6 object and container surface

**Date:** 2026-11-29  
**Scope:** read-only DRAM/firmware inspection after the B4cd correction  
**Result:** the channel-6 object is a pointer-rich software structure, not identified as image data. The known container’s data pointer is mostly zero/metadata at sampled offsets. No RAW pixel buffer was identified.

---

## 1. Channel-6 object `0x1_190BA810`

A 512-byte read-only dump shows a pointer-rich structure:

```text
1190ba810  00 00 00 00 00 00 00 00 de 01 00 01 e1 01 00 01
1190ba820  02 00 00 00 02 16 23 00 03 00 00 00 00 00 00 00
...
1190ba840  58 e3 e9 16 01 00 00 00 f8 f9 e9 16 01 00 00 00
1190ba850  c0 4d b7 17 01 00 00 00 ...
```

Header-like values at `+0x08..+0x1F`:

```text
0x010001DE
0x010001E1
0x00000002
0x00231602
0x00000003
```

Pointer targets sampled:

- `0x1_16E9E358`: small struct `0, 0x0020F402, 0...`
- `0x1_16E9F9F8`: small struct `3, 0x00200802, 1, 0x0E96, 6, ...`
- `0x1_17B74DC0`: small struct `8, 0x0021FA02, 1, 4, 2, ...`

These are not image planes. The object is a software manager/table. Its role is **unresolved**; it is not evidence of a RAW buffer.

## 2. Known container slot 0 data pointer `0x1_17862EA8`

The container table `0x1_1786FB38` slot 0 points to data `0x1_17862EA8`. Sampled 64-byte reads:

```text
+0x000000: 00 00 00 00 01 00 00 00 00 00 00 00 10 00 00 00 ...
+0x001000: 00 ... 01 00 00 00 00 00 00 00 01 00 20 00 ...
+0x100000: all zero at this sample
```

The sampled data is zero/metadata, not image-like. This is consistent with a header or an unpopulated surface in service mode. The actual pixel buffer, if any, is not at these sampled offsets.

The `4016 = 2008 × 2` stride hypothesis remains plausible but unproven; the surface format is still unknown.

## 3. PWSAA semantics

The PWCH configuration setter writes `+0x40` from a 64-bit config field. That establishes the register write path, not that the value is a DMA destination. The channel-5 value points to the known container descriptor; the channel-6 value points to an unidentified software object. Neither is proven to be a RAW capture buffer.

## 4. What remains

1. Identify the channel-6 object (module header/pointers).
2. Determine the container surface format (sample non-zero regions, stride tests).
3. Verify PWSAA/PWSAB semantics against the driver.
4. Run an **APS-C crop** geometry test, which actually changes sensor readout.
5. Hook the PWCH IRQ/HAL path for completion flags.

## 5. Files

```
README_OFFLINE_ANALYSIS.md
evidence/
  ch6_object_512.txt
  ch6_ptr_16e9e358.txt
  ch6_ptr_16e9f9f8.txt
  ch6_ptr_17b74dc0.txt
  container_slot0_data_0x0.txt
  container_slot0_data_0x1000.txt
  container_slot0_data_0x100000.txt
MANIFEST.json
SHA256SUMS
```
