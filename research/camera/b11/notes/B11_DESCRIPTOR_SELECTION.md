# B11 — Quality-ID → Descriptor-ID Selection

## Function

`0x1_1CF7DD90`:

1. `w5 = w0 & 0xFFFF7FFF`
2. if `w5 > 0x1F9`, return 4
3. `table = [0x1_1CF7ECF8]` = `0x1_1E7480EC`
4. `entry = table[w5]` (signed u16)
5. `target = 0x1_1CF7DDD8 + (entry << 2)`
6. each case returns a descriptor ID in `w1`

The table has 0x1FA entries (0x0000–0x01F9).

## Examples

| Quality | Descriptor | Tag | Profile | Bitrate |
| ---: | ---: | :--- | ---: | ---: |
| `0x0158` | `0x3B1` | RDG | `0x42` | 2215 |
| `0x0159` | `0x3B3` | RDI | `0x43` | 1903 |
| `0x015B` | `0x3B7` | RDM | `0x44` | 1268 |
| `0x0160` | `0x3B2` | RDH | `0x42` | 2217 |
| `0x0167` | `0x409` | RIC | `0x4C` | 227 |
| `0x01EF` | `0x40F` | RII | `0x4D` | 151 |
| `0x01E4` | `0x3DD` | RFS | `0x4D` | 1296 |

`0x015D` maps to `0x3B0`, just before the 98-record R-prefixed group. The
quality namespace therefore references a descriptor below `0x3B1`; `0x3B1`
is not an absolute table start.

## Consequence

The FHD ProRes recordings use:

- `0x01EF` → `0x40F` (RII / `0x4D` / 151 Mbps)
- `0x0167` → `0x409` (RIC / `0x4C` / 227 Mbps)

The seven-word RAW patch uses:

- `0x0158` → `0x3B1` (RDG / `0x42` / 2215 Mbps)

This is the exact descriptor separation the review requested.
