# Nested `pq_r2y` Sharpness LUT measurement — 2026-12-01

**Fixed:** V-Log, NR 0, Service Mode `04DA:2370`  
**Compared:** Sharpness 0 (2 reads) vs Sharpness 10 (4 reads)  
**Regions:** `0x1_10C8_B000..B15F` (HighEdge), `0x1_10C8_B900..BA3F` (MediumEdge)  
**Host actions:** read-only op `0x75`; no writes.

## Measured bytes

HighEdge LUT window `+0x50..+0x5F`:

```text
Sharpness 0:  28 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00
Sharpness 10: 28 02 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0
```

MediumEdge LUT window `+0x10..+0x1F`:

```text
Sharpness 0:  28 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00
Sharpness 10: 28 02 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0
```

`0xA0` is 160; `160/128 = 1.25`.

## Sample counts

- Sharpness 0: 2 reads across sessions; both gave the zero-filled LUT.
- Sharpness 10: 4 reads; all gave the `0xA0`-filled LUT.
- The second Sharpness 0 repeat could not be taken because the USB endpoint
  timed out after the first repeat.

These are the measured bytes under the stated conditions. No claim is made
about active recording or Normal Mode.
