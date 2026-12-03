# B11 — RAW and ProRes Profile Families

## RAW family

- Quality IDs: `0x0158`–`0x0162` (except `0x015D`, which maps to `0x3B0`).
- Descriptors: `0x3B1`–`0x3BA`.
- Profiles: `0x42`, `0x43`, `0x44`.
- Master `f2`: `0x0A` (5.7K readout class).
- Bitrates: 1015–2217 Mbps.
- Lowest existing RAW tier: 1015 Mbps.

There is **no stock 600 Mbps RAW descriptor**. The seven-word patch changes
`0x3B1` to 250/600 Mbps; that is a new table value, not an existing tier.

## ProRes 422 family

- Quality IDs: `0x0163`, `0x0165`, `0x0167`, `0x016A`, `0x01DE`–`0x01F2`.
- Descriptors: `0x4C/0x4D` clusters.
- Master `f2=0x06`: 4K ProRes 422 (high `0x4C/0x4D` cluster).
- Master `f2=0x04`: FHD ProRes 422 (low `0x4C/0x4D` cluster).
- FHD selections: `0x01EF` → `0x40F` 151M; `0x0167` → `0x409` 227M.

## The 4.29 ratio

| High `0x4C` | Low `0x4C` | Ratio |
| ---: | ---: | ---: |
| 1944 | 454 | 4.282 |
| 1622 | 378 | 4.291 |
| 972 | 227 | 4.282 |
| 811 | 189 | 4.291 |
| 778 | 181 | 4.298 |
| 779 | 182 | 4.280 |

This matches DCI 4K/FHD (4.27), not a RAW quality ratio. The high cluster is
4K ProRes 422; the low cluster is FHD ProRes 422.

The 519–648 Mbps high-cluster entries are therefore 4K ProRes 422, not RAW
candidates.
