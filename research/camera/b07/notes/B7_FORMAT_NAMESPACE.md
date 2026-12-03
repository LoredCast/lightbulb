# B7 Format Namespace — UI `fmt=9`, Descriptor Profile, Plug-In Format

## 1. Three different fields

| Layer | Field | Example | Meaning |
| :--- | :--- | ---: | :--- |
| UI/menu format buffer `0x1_0F9F_EF48` | `u16 fmt` + `u16 vis` | `09 00 04 00` | ProRes **container family** (`fmt=9`, visible) |
| Master quality record `0x0158` | `f1` (`w1`) | `9` | ProRes container class |
| Descriptor `0x3B1` | `tag` at `+0x34` | `RDG` | RAW tier tag |
| Descriptor `0x3B1` | `profile` at `+0x38` | `0x42` | HQ-tier profile code |
| ProRes plug-in config | `format` at `+0x00` | `8` | `RAWHQ` |

These are not the same enumeration. The patch's `fmt=9` does **not** mean
"plug-in format 9 = RAW"; it selects the ProRes container. The RAW tier is
selected by the quality row and its descriptor tag/profile.

## 2. Descriptor table records (0x3C bytes each)

| Descriptor | Tag | Profile | `w1` | `w2` | Bitrate |
| ---: | :--- | ---: | ---: | ---: | ---: |
| `0x3B1` | `RDG` | `0x42` | `0xA` | `0` | `0x840637C0` (2215 Mbps) |
| `0x3B2` | `RDH` | `0x42` | `0xA` | `0xB` | `0x8424BC40` (2217 Mbps) |
| `0x3B3` | `RDI` | `0x43` | `0x9` | `0x3` | `0x716D79C0` (1903 Mbps) |
| `0x3B4` | `RDJ` | `0x43` | `0x9` | `0x10` | `0x5E97B2C0` (1587 Mbps) |

- Tag at `+0x34`, profile at `+0x38`.
- `0x3B1` is the RDG/profile-0x42 RAW HQ target used by the seven-word patch.
- `0x3B3`/`0x3B4` are the RDI/RDJ profile-0x43 family, the likely standard
  tier.
- The tag-to-plug-in-format mapping is **inferred**:
  - `RDG/0x42 -> format 8 (RAWHQ)` is the most likely mapping.
  - `RDI/0x43` and `RDJ/0x43` likely map to formats 9–11, but the exact order
    is not proven.

## 3. Why this matters

The earlier "format 9 vs 8" concern is resolved as a namespace confusion:
- UI `fmt=9` = ProRes container.
- Encoder `format 8` = RAW HQ profile.
- Descriptor `profile 0x42` = HQ-tier profile code.

The patch targets the RDG/profile-0x42 RAW HQ tier. The remaining task is to
prove the downstream `profile 0x42 -> plug-in format 8` mapping in the encoder
initialization code, not to reinterpret the UI `fmt=9`.

## 4. Evidence

`../evidence/prores_descriptor_table.txt` contains the raw 15-word records and
field offsets. The plugin format enum 8–11 is documented in the B6 field map
(`prores_format_cfa.dis`).
