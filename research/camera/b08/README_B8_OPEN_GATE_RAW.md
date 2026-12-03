# Stage B8 — Open-Gate RAW Raster and ProRes Backend Corrections

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Scope:** Offline correction of the B7 review items and B8 analysis of the
3840×2560 raster, master-table usage, RAW descriptor tiers, `raw_compress`
enum, and the ProRes configuration-vs-frame distinction. No camera writes.

---

## 1. Review Corrections

### 1.1 The 3840×2560 raster exists, but no master recording mode uses it

The raster table contains ID `0x1A` = **3840×2560 (3:2)**, as noted in the
review. However, the 459-entry master quality table uses these raster IDs:

| Raster ID | Resolution | Master records |
| ---: | :--- | ---: |
| `0x01` | 5952×3968 (6K 3:2) | 3 |
| `0x04` | **5376×3584 (5.4K 3:2)** | **141** |
| `0x09` | 3328×2496 (3.3K 4:3) | 11 |
| **`0x1A`** | **3840×2560 (4K 3:2)** | **0** |

So 3840×2560 is a valid **raster lookup entry**, but it is not selected by any
stock recording quality record. It may be an internal/processed surface, a
photo path, or a shared/dormant firmware mode. It is not evidence of a 4K
open-gate recording mode.

The real 3:2 intermediate raster is **5376×3584 (ID 0x04)**, used by 141
master records. At 600 Mbps it needs ~9.25:1 compression; at 24 fps the
uncompressed rate is ~5.55 Gbps.

### 1.2 `raw_compress=0` is resolved by the debug string

The string is at `0x1_1EBBB208`:

```
raw_compress = %d (0:uncomp, 4:dng)
```

The pointer at `0x1_1D7AC380` loads it in the RCM worker/parser. The logger
call sites are `0x1_1D7AA73C`, `0x1_1D7AA9E8`, and `0x1_1D7AAC1C`; the value
printed comes from `w4 = [struct+0x18]`. This is the same `raw_compress` field
used by the RAW-info structure.

Corrected enum:

| Value | Meaning | Status |
| ---: | :--- | :--- |
| 0 | uncompressed | documented by debug string |
| 1 | unknown | unresolved |
| 2 | unknown | unresolved |
| 3 | RCM block representation | selects the 8-block RCM path |
| 4 | DNG | documented by debug string |

The earlier “do not claim 0 means uncompressed” note was too conservative; the
string and referencing disassembly now support 0/4 explicitly.

### 1.3 ProRes `0x1F500680` is configuration, not proven per-frame submission

The enclosing function starts at `0x1_1F500450` and is referenced by the
ProRes plug-in data/vtable slot at `0x1_1F9B5780`. It:

- reads width/height from `x19+0x1ac`/`+0x1b0`;
- fills a large configuration struct at `x19+0x2c0` with format/stride/flags;
- calls `0x1_1F5000C0` with `w1=10`;
- calls `0x1_1F521B10` with `x0=x19+0x290`.

That is consistent with **encoder initialization/configuration**, not a
per-frame submission. The `x19+0x230/+0x238/+0x240` fields are configuration
inputs, not proven frame planes. The per-frame path remains unresolved.

### 1.4 RCM fixed-rate/lossy claims are withdrawn

The RCM block has Huffman tables, gain maps, init values, geometry, and
encode/decode addresses/sizes. Huffman coding is variable-length; there is no
evidence of fixed-rate output. Gain mapping does not prove lossy compression.
The correct status is:

| Capability | Status |
| :--- | :--- |
| Hardware encode/decode | Strong evidence |
| Configurable compression parameters | Plausible |
| Lossy compression | Unproven |
| Fixed compression ratio | Unproven |
| Continuous 24/25 fps | Unproven |
| Standard-format compatibility | Unknown |

### 1.5 Verifier defects fixed

`scripts/verify_b8.py` now:

- scans the complete raster table, including ID `0x1A`;
- checks master-table usage counts, including `0x1A=0` and `0x04>0`;
- includes the master `0x0158` bitrate (`0x8A7`) in pass/fail;
- checks all 10 RD descriptors and the `raw_compress` string/pointer;
- checks the ProRes config-method pointer.

All 17 checks pass. The script still requires the external FW 3.7 dump; the
archive includes the expected addresses/values and the verifier output.

---

## 2. RAW Descriptor Tiers

The RD table at `0x1_1E6CA8D8` has 10 records (0x3C bytes each, tag at
`+0x34`, profile at `+0x38`):

| ID | Tag | Profile | Bitrate |
| ---: | :--- | ---: | ---: |
| `0x3B1` | RDG | `0x42` | 2215 Mbps |
| `0x3B2` | RDH | `0x42` | 2217 Mbps |
| `0x3B3` | RDI | `0x43` | 1903 Mbps |
| `0x3B4` | RDJ | `0x43` | 1587 Mbps |
| `0x3B5` | RDK | `0x43` | 1522 Mbps |
| `0x3B6` | RDL | `0x43` | 1524 Mbps |
| `0x3B7` | RDM | `0x44` | 1268 Mbps |
| `0x3B8` | RDN | `0x44` | 1058 Mbps |
| `0x3B9` | RDO | `0x44` | 1015 Mbps |
| `0x3BA` | RDP | `0x44` | 1016 Mbps |

Profile tiers are clear: `0x42` = RAW HQ, `0x43` = RAW standard,
`0x44` = RAW light/proxy. The mapping to plug-in format 8–11 is still
inferred.

**No 600 Mbps RAW descriptor exists.** The lowest is 1015 Mbps. The seven-word
patch changes `0x3B1` to 250 Mbps, but that is a table value, not a proven
encoder cap. A 600 Mbps target requires a new descriptor/rate-control setting
or a different compression path (RCM). This is the central open question for
the 4K/6K 600 Mbps ambitions.

---

## 3. Raster Findings and the 4K Question

| Raster | ID | Use |
| :--- | ---: | :--- |
| 5952×3968 (6K 3:2) | `0x01` | 3 HEVC master records |
| 5376×3584 (5.4K 3:2) | `0x04` | 141 master records, including ProRes family |
| 3840×2560 (4K 3:2) | `0x1A` | **0 master records**; internal/processed/dormant candidate |
| 3328×2496 (3.3K 4:3) | `0x09` | 11 master records; 4:3 crop |
| 2976×1984 (3K 3:2) | — | absent from the raster table and the whole image |

The 4K 3:2 mode is attractive on paper (9.83 MP, 4.72:1 at 600 Mbps), but the
firmware does not select it in any recording quality record. B10 must prove
what `0x1A` actually is before treating it as a recording target.

The 5.4K 3:2 raster is real and heavily used, but its 600 Mbps compression
requirement is 9.25:1, close to the 6K 11.3:1 challenge. The practical 600 Mbps
compromise may therefore be neither 3K nor 6K, but a **new 4K 3:2 descriptor**
if `0x1A` can be produced, or a 5.4K mode with a much stronger codec.

---

## 4. Revised Roadmap

| Stage | Objective |
| :--- | :--- |
| **B8** | Prove native ProRes RAW backend and Bayer routing |
| **B9** | Record first short valid RAW clip |
| **B10** | Investigate existing 3840×2560 raster ID `0x1A` |
| **B11** | 4K open-gate compressed RAW at 600 Mbps |
| **B12** | 6K open-gate compressed RAW at 600 Mbps |
| Alternative | 3K full-field Bayer downsampling |

FHD remains the first proof. The 4K 3:2 raster is now the preferred practical
target **only if** ID `0x1A` proves to be a real full-field producer; otherwise
the 5.4K/6K or custom 3K paths remain.

---

## 5. Next Offline Traces

1. **Raster ID `0x1A` references:** trace the raster lookup callers
   (`0x1_1D0659B0`, callers `0x1_1CCC7704`, `0x1_1D27E4AC`) and all consumers of
   the returned ID. Determine whether `0x1A` is a sensor readout, a processed
   surface, a photo mode, or dormant.
2. **Raster ID `0x04` consumers:** identify the 141 master records and their
   sensor/encoder path; this is the real 5.4K 3:2 raster.
3. **ProRes per-frame path:** find the sender of command type `0x10`/`EncReq`
   and the `VclVideoEncodeManager::inputVideoFrame` path; the config method
   `0x1_1F500450` is not it.
4. **RAW descriptor rate control:** trace how `0x3B1`/`0x3B3` bitrates reach
   `VclRateController`; determine whether a 600 Mbps target is a cap.
5. **RCM continuous encode:** trace the RCM worker message senders and
   `RCM_ENC_TOTAL_SIZE`; determine whether per-frame encode is possible and
   whether the output can be decoded externally.

---

## 6. Evidence

| File | Contents |
| :--- | :--- |
| `evidence/raster_master_rd.txt` | Full raster table, master counts, 10 RD descriptors |
| `evidence/raw_compress_enum.dis` | String address, pointer, logger call sites |
| `evidence/prores_config_method.dis` | `0x1F500450` config method and vtable slot |
| `scripts/verify_b8.py` | 17 host-only checks; full table, master bitrate, RD, raw_compress, config pointer |

## 7. Limits

- The full firmware dump and encoder backend are external; the verifier
  requires the dump.
- `0x1A` is not proven to be a sensor/recording raster.
- The ProRes per-frame submission path is still unidentified.
- RCM continuous/lossy/fixed-rate behavior is unproven.
- No camera interaction was performed.
