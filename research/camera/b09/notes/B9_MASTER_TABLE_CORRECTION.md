# B9 — Master-Table Correction: `w2` Is a Readout/Class

## 1. The FHD contradiction

The master quality table at `0x1_0FA4ECE0` has 459 records of 0x28 bytes.
B8 treated `w2` as the final recording raster and concluded that `0x04`
(5376×3584) meant “5.4K recording” and that the absence of `0x1A` ruled out
3840×2560.

The known FHD ProRes records contradict that reading:

| Master ID | `w1` | `w2` | `w3` | `w5` | Live output |
| ---: | ---: | ---: | ---: | ---: | :--- |
| `0x0167` | 9 | 4 | 3 | 227 Mbps | 1920×1080 ProRes 422 HQ, 226.4 Mbps |
| `0x01EF` | 9 | 4 | 3 | 151 Mbps | 1920×1080 ProRes 422, 150.9 Mbps |
| `0x01EE` | 9 | 4 | 6 | 252 Mbps | FHD ProRes family |

Both live-proven FHD rows use `w2=4`, the 5376×3584 readout class, not
`w2=0x0E` (1920×1080). Therefore `w2` is not the final output raster.

## 2. Correct interpretation

`w2` selects a sensor/readout or processing class. The ISP produces the final
recording raster from that class. The 459-table counts are class-usage counts:

| `w2` | Raster at that ID | Count |
| ---: | :--- | ---: |
| `0x01` | 5952×3968 | 3 |
| `0x04` | 5376×3584 | 141 |
| `0x09` | 3328×2496 | 11 |
| `0x0E` | 1920×1080 | 0 |
| `0x1A` | 3840×2560 | 0 |

The 141 `0x04` records are not 141 5.4K recording modes. They are modes that
use the 5.4K readout/class, including FHD ProRes. The absence of `w2=0x1A`
does not rule out a 3840×2560 mode; the separate mode table proves one exists.

## 3. The raster table is shared or photo-inclusive

The raster table contains entries larger than the S5 II sensor:

- 5824×4368 (25.4 MP 4:3)
- 8064×5376, 8128×5418, 8128×4302, 7232×4820

These cannot all be S5 II video readouts. The namespace is shared across
models or includes photo/pixel-shift surfaces. Treating every raster entry as
an S5 II video mode is not justified.

## 4. What to use instead

- For the **output** raster, use the mode table (0x60-byte records) and the
  RCP mode names, not the master `w2`.
- For the **sensor readout/class**, use `w2` and the raster table.
- For a known working reference, use the FHD ProRes rows `0x0167`/`0x01EF`
  and the live clips `PS528802.MOV`/`PS528803.MOV`.
