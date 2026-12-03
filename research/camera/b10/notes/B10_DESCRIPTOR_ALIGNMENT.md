# B10 — Descriptor Alignment Correction

## 1. B9 error

B9 used two parsers:

- `0x1_1E6CA8D8`, 65 records, IDs `0x3B1`–`0x3F1`;
- `0x1_1E6CB800`, 34 records, IDs `0x3F2`–`0x413`.

The next 0x3C record after `0x3F1` is at `0x1_1E6CB814`. The second parser
started 20 bytes early at `0x1E6CB800`, so it read the previous record’s
tag/profile and the current record’s ID/bitrate. The B9 “ProRes” tags and
profiles are shifted by one record.

## 2. Corrected table

- Base: `0x1_1E6CA8D8`
- Record: 0x3C bytes
- Layout: ID `+0x00`, `w1 +0x04`, `w2 +0x08`, `w3 +0x0C`, `w4 +0x10`,
  `w5 +0x14`, bitrate `+0x18`, `w7 +0x1C`, `w8 +0x20`, `w9 +0x24`,
  `w10 +0x28`, `w11 +0x2C`, `w12 +0x30`, tag `+0x34`, profile `+0x38`.
- Records: 98
- IDs: `0x3B1`–`0x412`
- Last: `0x412` `RIL`, profile `0x4D`, 121 Mbps
- Next slot: `0x1_1E6CBFD0`, ID `0x413`, tag `PIG`, profile `0x48` — not a
  descriptor.

Profile counts:

| Profile | Count |
| ---: | ---: |
| `0x42` | 34 |
| `0x43` | 20 |
| `0x44` | 20 |
| `0x4C` | 12 |
| `0x4D` | 12 |

The codec boundary is not a table boundary. `0x42/0x43/0x44` and
`0x4C/0x4D` are in the same table. The boundary between RAW and ProRes 422
is unresolved.

## 3. 0x4C/0x4D pairs

12 pairs, two clusters, all ~2/3, `w5` 3→2:

- high: `0x3D7`–`0x3DC` / `0x3DD`–`0x3E2`;
- low: `0x407`–`0x40C` / `0x40D`–`0x412`.

See `evidence/descriptor_4c4d_pairs.txt`.

## 4. 1000 Mbps group

`0x3BB`–`0x3CA`, 16 records, all exactly 1000 Mbps, `w8=0x18`, profiles
`0x42/0x43/0x44`. It may be a transport/bandwidth spec rather than an
encoder target. Unresolved.
