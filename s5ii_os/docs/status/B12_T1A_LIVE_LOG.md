# B12 T1a live log — exposure-only 5.7K RAW

**Date:** 2026-11-29  
**Camera:** DC-S5M2, FW 3.7, Service Mode `04DA:2370`  
**Payload:** `build/prores_raw_expose.bin`, 296 bytes, SHA-256
`0eadb294328bdbecd4aa1ae1354d15573fa2ccb654aa3ec6b98443a0d206f0d6`

## Pre-install read-only state (op 0x75, no writes)

| Item | Value | Expected |
| :--- | ---: | ---: |
| Model | `0x0157` | `0x0157` |
| FW low16 | `0x0374` | `0x0374` |
| `sys_freq` | `0` | `0` |
| `active_fmt` | `6` (MOV) | `6` |
| `eep_fmt` / `eep_qual` | `0x0206` / `0x01EF` | stock MOV / FHD ProRes 422 |
| Handler `0x1FCF02D0` | `0xAA0003E4` | stock |
| Cave first word | `0` | zero |
| Gate `0x1D063FCC` | `0xD2804861` | stock |
| P001 `0x1E75722C` | `0x0000FFFF` | stock |
| UI `0x1FA016D8` | `0x010181EF` | stock |
| Format buffer `0x1F9FEF48` | `0x0004000B` | stock |
| Master `0x0158` `f2/f5` | `0x0A` / `2215` | stock |
| Descriptor `0x3B1` bps/profile | `0x840637C0` / `0x42` | stock |
| Mode row `0x1DC3D1A0` | `5728×3024`, `f3c=9`, `0x840533EB` | stock |

Result: **PASS**, no writes.

## Applied words (volatile DRAM only)

| Address | Stock | Applied |
| ---: | ---: | ---: |
| `0x1_1D063FCC` | `0xD2804861` | `0xD2804821` |
| `0x1_1E75722C` | `0x0000FFFF` | `0xFFFF0158` |
| `0x1_0FA016D8` | `0x010181EF` | `0x01010158` |
| `0x1_0F9FEF48` | `0x0004000B` | `0x00040009` |

No master bitrate, descriptor bitrate, mode-row geometry/bitrate/profile, or
persistent region was changed.

## Apply result

- Cave marker: `0x50524150` at `0x1FCF02C0`.
- Handler after: `0xAA0003E4` (stock restored by the payload).
- All four words read back as applied.
- Cave cleared and verified zero.
- `stage: applied`, `ok: true`.

## Open verification items (not yet proven)

1. **Mode-row uniqueness:** the `0x0158` bitrate matches two rows,
   `2214.9M` and `2217.1M`. Both are `5728×3024`, `f3c=9`; the ambiguity does
   not change the geometry or profile of T1a, but the exact row must be read
   live after selection.
2. **`f3c` vs `VCL_INIT_PARAM.format`:** both are `9`, but they are not proven
   to share an enumeration. Read the active encoder config after selection.
3. **Bayer plane layout:** the init-param base pointer is passed with a plane
   index; the exact array stride/format is not proven. The clip's CFA and
   decoded image are the final check.
4. **Buffer duration:** the idle video ring is
   `0x1_C27E_0000..0x1_CDBE_0000` (180 MiB, layout-verified), but the
   recorder's usable stream-buffer fraction is not measured. T1a uses
   `0.25–0.5 s` (≈69–138 MB at 2215 Mbps) to stay conservative.

## Next step

Select **ProRes** and the **5.7K RAW quality (`0x0158`)** in the camera menu
(the patched UI entry replaces the FHD ProRes 422 entry). Then read
`active_fmt`, `eep_qual`, and the active config before recording.

Recovery: stock menu Reset or battery pull. The op-0x66 handler is already
stock and the cave is clear; a power cycle removes all four words.

---

## T1b — the record button was blocked by the >799 Mbps USB-SSD gate

Live read after selecting 5.7K 24p RAW:

- `active_fmt = 9`, `eep_fmt = 0x0209`, `eep_qual = 0x0158`, Proxy 0.
- `[0x1_1608_CBE0 + 0x6BF5] = 0` (no USB-SSD).
- master `0x0158` `w5 = 2215` (>799).

`0x1_1D064EE0(id)` returns true when the master `w5 > 799`; its callers
require the USB-SSD flag `+0x6BF5 == 1`. With the flag 0, the recorder clears
the SD slots and the record button does nothing. This is the "SSD record
lock", not the card lock.

T1b applied (payload `build/prores_raw_600.bin`, 404 bytes, SHA-256
`6e858756a396fe95866f89e0b07425acca92b892971704aedd072ba64c2f96e2`):

| Address | Stock | T1b |
| ---: | ---: | ---: |
| master `0x0158` `w5` | `0x000008A7` (2215) | `0x00000258` (600) |
| descriptor `0x3B1` bps | `0x840637C0` | `0x23C34600` (600M) |
| mode row `0x1DC3D1A0` bps | `0x840533EB` | `0x23C34600` (600M) |

The four exposure words remain applied. Marker `0x50524150`, handler
`0xAA0003E4`, all seven words read back, cave cleared.

With master `w5 = 600`, `0x1D064EE0` returns false and the >799 USB-SSD gate
no longer blocks the SD path. Geometry 5728×3024 and `f3c=9` are unchanged.

## T1b-V30 — speed-class gate override

The inserted card reports `[0x1_15D7_1B18] = 0x0000001E` (V30). The 600 Mbps
branch at `0x1_1CF8546C` requires both speed fields `> 0x59` (V90). Two volatile changes were applied:

| Address | Stock | Applied |
| ---: | ---: | ---: |
| `0x1_1CF8546C` | `0x90000000` (`adrp`) | `0x17FFFFB0` (`b 0x1CF8532C`) |
| `0x1_15D7_1B18` | `0x0000001E` (V30, 0) | `0x005A005A` (90, 90) |

Payload: `build/prores_raw_600_v30.bin`, 484 bytes, SHA-256
`fbb240fb1eaaa2c9b5c3730b735f46fad4c7151acf2316e4ad7f2923cd837e06`.
Marker `0x50524150`, handler stock, all nine words read back, cave cleared.

This is a short-buffer V30 test, **not** a sustained 600 Mbps validation.
A 0.3 s clip is ~22.5 MB and the 180 MiB ring can absorb it, but the card may
still backpressure or stop the take.

## T1e result — fallback to FHD ProRes 422, then crash

The camera recorded for ~0.3 s and crashed. The card was mounted read-only and
the last three clips copied:

| File | Size | ffprobe |
| :--- | ---: | :--- |
| `PS528843.MOV` | 31,684,100 | `apcn`, 1920×1080, 29.97p, 10-bit, 1.5015 s |
| `PS528844.MOV` | 31,677,860 | `apcn`, 1920×1080, 29.97p, 10-bit, 1.5015 s |
| `PS528845.MOV` | 21,954,888 | `apcn`, 1920×1080, 29.97p, 10-bit, 1.001 s |

`PS528845.MOV` is the crash take. Its `stsd` sample entry is `apcn`
("Apple ProRes 422"), `stsz` sample count 30, and the top-level `mdat` size is
`1` (unfinalized). **There is no `aprn`/`aprh` RAW clip and no RAW frame.**

The selected quality was `0x0158`, but the recorder used the FHD ProRes 422
mode `0x01EF` (151 Mbps target, ~169 Mbps measured). The 5.7K/RAW selection
was rejected and fell back **before** the encoder. The crash happened during
finalization of the fallback ProRes 422 take, consistent with the inconsistent
patched tables.

Conclusion: changing raster, bitrate, master `f2`, and the mode-row `f3c` did
not make the recorder accept the RAW profile. The rejection/fallback is at the
quality/profile validation layer, not the encoder rate or raster.
