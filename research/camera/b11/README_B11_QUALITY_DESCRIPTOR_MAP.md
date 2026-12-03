# Stage B11 — Quality-ID → Descriptor-ID Selection Map

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Scope:** Resolve the recording-quality → descriptor selection, separate the
RAW and ProRes 422 descriptor families, and identify the exact descriptor used
by the live FHD ProRes modes. Offline dump analysis; no camera writes.

Evidence tags: **[PROVEN]**, **[INFERRED]**, **[UNKNOWN]**.

---

## 1. Result

The selection function is at `0x1_1CF7DD90`:

- It masks the quality ID to 16 bits and compares it with `0x1F9`.
- It indexes a `u16` table at `0x1_1E7480EC`.
- The table pointer is stored at `0x1_1CF7ECF8`.
- Each entry is a signed offset (×4) from the case base `0x1_1CF7DDD8`.
- The case returns the descriptor ID in `w1`.

The key mappings are:

| Quality ID | Descriptor | Tag | Profile | Bitrate | Family |
| ---: | ---: | :--- | ---: | ---: | :--- |
| `0x0158` | `0x3B1` | RDG | `0x42` | 2215 Mbps | RAW HQ |
| `0x0159` | `0x3B3` | RDI | `0x43` | 1903 Mbps | RAW |
| `0x015B` | `0x3B7` | RDM | `0x44` | 1268 Mbps | RAW |
| `0x0160` | `0x3B2` | RDH | `0x42` | 2217 Mbps | RAW HQ |
| `0x0167` | `0x409` | RIC | `0x4C` | 227 Mbps | **FHD ProRes 422 HQ** |
| `0x01EF` | `0x40F` | RII | `0x4D` | 151 Mbps | **FHD ProRes 422** |

The live ProRes state used `active_fmt=9`, quality `0x01EF`; that selects
`0x40F` (RII / profile `0x4D` / 151 Mbps). The live ProRes HQ quality `0x0167`
selects `0x409` (RIC / profile `0x4C` / 227 Mbps). This is the direct
confirmation the review requested.

---

## 2. The RAW family

Quality IDs `0x0158`–`0x0162` map to descriptors `0x3B1`–`0x3BA`:

| Quality IDs | Descriptor IDs | Profiles | Master `f2` | Bitrates |
| :--- | :--- | :--- | ---: | ---: |
| `0x0158`–`0x0162` | `0x3B1`–`0x3BA` | `0x42/0x43/0x44` | `0x0A` | 1015–2217 Mbps |

These are the RAW-related descriptors. `0x3B1` (RDG/`0x42`) is the seven-word
patch target. The master records all use `f2=0x0A`, the 5.7K readout class.

`0x015D` maps to `0x3B0`, immediately before the 98-record R-prefixed group.
That is further evidence that `0x3B1` is not an absolute table start; the
quality namespace references a record just below it.

**No stock RAW descriptor is at 600 Mbps.** The lowest RAW entry is
`0x3B9`/`0x3BA` at 1015 Mbps. A 600 Mbps RAW mode requires changing a
descriptor target, not selecting an existing tier.

---

## 3. The ProRes 422 family

Quality IDs `0x0163`, `0x0165`, `0x0167`, `0x016A`, and `0x01DE`–`0x01F2`
map to the `0x4C/0x4D` descriptors:

| Quality IDs | Master `f2` | Descriptor cluster | Meaning |
| :--- | ---: | :--- | :--- |
| `0x0163`, `0x01DE`–`0x01E3` | `0x06` | high `0x4C` | 4K ProRes 422 HQ |
| `0x01E4`–`0x01E9` | `0x06` | high `0x4D` | 4K ProRes 422 |
| `0x0165`, `0x0167`, `0x016A` | `0x04` | low `0x4C` | FHD ProRes 422 HQ |
| `0x01EA`–`0x01F2` | `0x04` | low `0x4D` | FHD ProRes 422 |

The high/low `0x4C` ratio is ~4.29:1, matching DCI 4K/FHD (4.27). The
`w8=0x07` high cluster and `w8=0x0C` low cluster are therefore **4K vs FHD
ProRes 422**, not two RAW tiers. The 519–648 Mbps high-cluster entries are 4K
ProRes 422, not RAW candidates.

This resolves the review’s open question:

- `0x01EF` → `0x40F` (FHD ProRes 422, 151 Mbps).
- `0x0167` → `0x409` (FHD ProRes 422 HQ, 227 Mbps).
- The 227/151 Mbps matches are the FHD ProRes family, as suspected.

---

## 4. What is still missing

The selection map proves the **quality/descriptor** path. It does not yet
prove the **descriptor profile → ProRes plug-in format** mapping:

- `0x3B1` profile `0x42` should map to plug-in format 8 (`RAWHQ`), but that
  mapping is still inferred.
- The RAW encoder boot path and Bayer input are still unidentified.
- The seven-word patch changes `0x0158` to `w2=4` and `0x3B1` to 250 Mbps,
  but it does not change the descriptor profile `0x42` or prove the plug-in
  format/CFA routing.

The next trace is the profile → format mapping and the RAW boot path, not
more descriptor tables.

---

## 5. Verifier

`scripts/verify_b11.py` performs **21 checks**, all passing:

- selection-table pointer;
- exact RAW family `0x0158`–`0x0162` → `0x3B1`–`0x3BA`;
- FHD ProRes `0x0167` → `0x409`, `0x01EF` → `0x40F`;
- 4K ProRes `0x01E4` → `0x3DD`;
- family profile checks (`0x42/0x43/0x44` vs `0x4C/0x4D`);
- master `f2` checks (`0x0A` RAW, `0x06` 4K ProRes, `0x04` FHD ProRes);
- no stock RAW descriptor below 1015 Mbps;
- the ~4.29 high/low 0x4C ratio.

Actual output: `evidence/verifier_output.json` (21 PASS, 0 FAIL).

## 6. Evidence

| File | Contents |
| :--- | :--- |
| `evidence/quality_to_descriptor_full.txt` | quality ID → descriptor ID/tag/profile/bitrate |
| `evidence/quality_family_map.txt` | same, joined to the master record fields |
| `evidence/verifier_output.json` | 21-check output |
| `scripts/build_b11_map.py` | regenerates the maps from the dump |
| `scripts/verify_b11.py` | host-only verifier |

## 7. Limits

- The selection function is proven for the mapped quality IDs; not every
  quality ID in the table was interpreted.
- The profile → plug-in format and RAW boot path remain unresolved.
- No camera test was run in B11; the live ProRes state was used earlier.
- No persistent or volatile camera write was made for this analysis.
