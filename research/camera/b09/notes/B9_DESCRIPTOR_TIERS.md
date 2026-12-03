# B9 — Descriptor Families and the Two-Thirds Tier

## 1. Two adjacent tables

### RAW family

- Base: `0x1_1E6CA8D8`
- Record: 0x3C bytes
- ID at `+0x00`, tag at `+0x34`, profile at `+0x38`, bitrate at `+0x18`
- IDs: `0x3B1`–`0x3F1` (65 records)

### ProRes 422 family

- Base: `0x1_1E6CB800`
- Record: 0x3C bytes
- Tag at `+0x0C`, profile at `+0x10`, ID at `+0x14`, bitrate at `+0x2C`
- IDs: `0x3F2`–`0x413` (34 records)
- The first record shares its tag/profile header with RAW `0x3F1`.

B8 reported only the first 10 RAW records (`0x3B1`–`0x3BA`). The table is much
larger.

## 2. RAW 0x43/0x44 pairs

| 0x43 | Bitrate | 0x44 | Bitrate | Ratio |
| ---: | ---: | ---: | ---: | ---: |
| `0x3B3` RDI | 1903 | `0x3B7` RDM | 1268 | 0.6663 |
| `0x3B4` RDJ | 1587 | `0x3B8` RDN | 1058 | 0.6667 |
| `0x3B5` RDK | 1522 | `0x3B9` RDO | 1015 | 0.6669 |
| `0x3B6` RDL | 1524 | `0x3BA` RDP | 1016 | 0.6667 |

The 0x44 tier is a deliberate lower-bitrate tier. It is not proof that the
encoder enforces a fixed ratio.

## 3. ProRes 0x4C/0x4D pairs

| 0x4C | Bitrate | 0x4D | Bitrate | Ratio |
| ---: | ---: | ---: | ---: | ---: |
| `0x409` RIB | 227 | `0x40F` RIH | 151 | 0.6652 |
| `0x40A` RIC | 189 | `0x410` RII | 126 | 0.6667 |
| `0x40B` RID | 181 | `0x411` RIJ | 121 | 0.6685 |
| `0x40C` RIE | 182 | `0x412` RIK | 121 | 0.6648 |

The 227/151 Mbps tiers match the live-proven FHD ProRes 422 HQ/standard clips
(226.4/150.9 Mbps). This is strong evidence that the table is the real quality
table. The exact family used by the stock recorder (`0x43/0x44` vs
`0x4C/0x4D`) is not yet proven; both contain matching 226/151 Mbps tiers.

## 4. Low-bitrate candidates

RAW:

| ID | Tag | Profile | Bitrate |
| ---: | :--- | ---: | ---: |
| `0x3DF` | RFU | `0x4D` | 648 Mbps |
| `0x3E0` | RFV | `0x4D` | 541 Mbps |
| `0x3E1` | RFW | `0x4D` | 519 Mbps |
| `0x3E2` | RFX | `0x4D` | 519 Mbps |

ProRes:

| ID | Tag | Profile | Bitrate |
| ---: | :--- | ---: | ---: |
| `0x3F8` | RGU | `0x44` | 553 Mbps |
| `0x3F9` | RGV | `0x44` | 530 Mbps |
| `0x3FA` | RGW | `0x44` | 530 Mbps |
| `0x3FB` | RGX | `0x44` | 566 Mbps |

These are candidates for a 600 Mbps target, not proof of one. The descriptor’s
target raster/frame rate is not decoded, and the field is a target, not a cap.

## 5. Verifier

`scripts/verify_b9.py` parses both families and checks the key IDs, profiles,
bitrates, and ratios. Actual output: `evidence/verifier_output.json`.
