# B8 — Raster ID 0x1A (3840×2560): What It Is and Is Not

## 1. Table and lookup

The video raster table is at `0x1_0FA534C0`. The first word is a header (0);
entries start at `+0xC`, 12 bytes each:

```
{ u32 id, u32 width, u32 height }
```

The lookup function `0x1_1D0659B0(width, height)` walks the table, stops at
sentinel `id == 0x32`, and returns `id & 0xFF` when width/height match.

- Caller `0x1_1CCC7704` — PSM/recording-mode path.
- Caller `0x1_1D27E4AC` — SFW front mode-descriptor builder; stores the
  returned raster ID at `[x19+0x5E]`.

So `0x1A` is a **valid raster ID** that the firmware can return for
3840×2560.

## 2. Master-table usage

The 459-entry master quality table at `0x1_0FA4ECE0` uses `w2` as the raster
ID. Counts:

| Raster ID | Resolution | Count |
| ---: | :--- | ---: |
| `0x01` | 5952×3968 | 3 |
| `0x04` | 5376×3584 | 141 |
| `0x09` | 3328×2496 | 11 |
| **`0x1A`** | **3840×2560** | **0** |

No master recording quality record selects `0x1A`. Therefore:

- It is **not** a stock 4K open-gate recording mode.
- It may be an internal/processed surface, a photo path, a lookup entry used by
  a non-recording mode, or a dormant/shared firmware mode.
- It is not evidence that the sensor can produce 3840×2560 Bayer at 24/25 fps.

The real 3:2 intermediate raster is `0x04` = 5376×3584, used by 141 master
records. The 6K 3:2 raster `0x01` is used by 3 HEVC records.

## 3. What would prove 0x1A usable

1. A caller that maps a recording mode/quality ID to `0x1A`.
2. A sensor readout/SEN mode that produces 3840×2560 Bayer.
3. A B2B/RSZ path that preserves the Bayer mosaic at that raster.
4. An encoder/quality record that accepts the raster.

Until then, treat 3840×2560 as a **candidate surface**, not a recording mode.
