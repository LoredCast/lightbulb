# B7 RCM Correction — The Branch Tests `raw_compress == 3`

## 1. The builder sequence

At `0x1_1D2EE080`:

```
11d2ee0f0: b9400e81   ldr  w1, [x20, #0xc]    ; w1 -> entry+0x00 (bit_width)
11d2ee0fc: b9000261   str  w1, [x19]
11d2ee100: b9401281   ldr  w1, [x20, #0x10]   ; w1 -> entry+0x04 (pack)
11d2ee104: b9000661   str  w1, [x19, #4]
11d2ee108: b9401681   ldr  w1, [x20, #0x14]   ; w1 -> entry+0x08 (raw_compress)
11d2ee10c: b9000a61   str  w1, [x19, #8]
11d2ee110: b9401a80   ldr  w0, [x20, #0x18]   ; w0 -> entry+0x0c (color_pattern)
11d2ee114: b9000e60   str  w0, [x19, #0xc]
11d2ee118: b9401680   ldr  w0, [x20, #0x14]   ; reload raw_compress
11d2ee11c: 71000c1f   cmp  w0, #3
11d2ee120: 54000500   b.eq 0x11d2ee1c0        ; RCM special path
```

The field at `[x20+0x14]` is stored at entry `+0x08`, which the corrected field
map identifies as `format.raw_compress`. The comparison is therefore
`raw_compress == 3`, not `pack == 3` (`+0x04`).

## 2. RCM special path

At `0x1_1D2EE1C0` the builder initializes 8-block arrays inside the
`output_raw_info` record:

| Entry offset | Array |
| ---: | :--- |
| `+0x18` | `raw.rcm.address_lsi[y][x]` (8 pointers) |
| `+0x98` | `raw.rcm.size_pix[y][x]` (8 entries) |
| `+0x118` | `raw.rcm.size_bit[y][x]` (8 entries) |

The caller’s address-array pointer is stored at `+0x18`.

## 3. What is still unknown

- The numeric meaning of `raw_compress` values 0–3 (especially 0).
- The block geometry (`div_num_h`/`div_num_v`) and the bit-size encoding.
- Whether the `+0x10` address is the uncompressed RAW plane or the first RCM
  compressed block.

Do not claim `raw_compress=0` means uncompressed. The evidence only establishes
that value 3 selects the 8-block RCM setup.
