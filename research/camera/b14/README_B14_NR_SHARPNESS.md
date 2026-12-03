# B14 — Video Noise Reduction and Sharpness Processing

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2 (`MC8223`), FW 3.7  
**Objective:** identify the video noise-reduction (NR) and sharpness controls,
with the goal of disabling them by a volatile patch.

**Result:** the parameter names and the video parameter builder are identified.
The color-noise (NR) field and the IPU edge/sharpness parameter block are
located. The exact video **sharpness** value in the photo-style parameter
enum is **not** identified, and the mapping from the photo-style values to the
ISP CNR/DGE registers is unresolved. No patch was applied; the camera was
disconnected before the live RAM read.

---

## 1. The photo-style adjustment layer (video)

The app contains the `MakeYCParam` / `GUI_SKT_MakeYC_SetParam_*` debug strings
at `0x1_F0E3E00..0x1_F0E5400`. They name the photo-style adjustment array
`MakeYCParam[..].effect.ucFilmMode_Set[]` with these indices:

| Enum | Meaning | Address |
| :--- | :--- | ---: |
| `M_FILMMODE_ADJ_CONTRAST` | contrast | `0x1_F0E4355` |
| `M_FILMMODE_ADJ_SATURATION` | saturation | `0x1_F0E4487` |
| `M_FILMMODE_ADJ_CHROMA_PHASE` | chroma phase | `0x1_F0E4500` |
| `M_FILMMODE_ADJ_FILTER` | monochrome filter | `0x1_F0E4577` |
| `M_FILMMODE_ADJ_GRAIN_EFFECT` | grain | `0x1_F0E3F98` |
| `M_FILMMODE_ADJ_COLOR_NOISE` | **video color NR** | `0x1_F0E4038` |

**There is no `M_FILMMODE_ADJ_SHARP`.** The video photo-style sharpness item in
the XML (`menu_item_id_ph_sty_sharpness`) is therefore not stored in this
`ucFilmMode_Set[]` array. Its value must be carried by a separate field or a
separate edge/IPU path.

The RAW stills-development path is separate and does contain both:

| Enum | Meaning | Address |
| :--- | :--- | ---: |
| `M_RAW_DEVELOPMENT_EFFECT_NR` | RAW stills NR | `0x1_F0E4EB8` |
| `M_RAW_DEVELOPMENT_EFFECT_SHARP` | RAW stills sharpness | `0x1_F0E4F78` |

These are **not** the video controls.

---

## 2. The video parameter builder

| Address | Role |
| ---: | :--- |
| `0x1_1EE8A350` | `MakeYCParam` builder for the video packet; reads a global config at `[0x1_1EE8A680] + 0x4000 + 0x228..` |
| `0x1_1EE8A2B0` | helper that unpacks a received parameter packet into caller pointers |
| `0x1_1EE89720` | debug/apply function; reads the parameter block at `[ctx+0xc8]` |
| `0x1_1EE8A0C0` | table of format-string pointers used by the `MakeYC` debug messages |
| `0x1_1CE525D0` | packet receiver called by the builder |

The debug/apply function at `0x1_1EE89720` accesses the parameter block at
`[ctx+0xc8]`:

- `[param+0x1a]` — **color-noise value** (NR); printed with
  `M_FILMMODE_ADJ_COLOR_NOISE`.
- `[param+0x47]` / `[param+0x48]` — grain-related fields.
- An existing reset path at `0x1_1EE89778` / `0x1_1EE89784` clears
  `[param+0x1a]` and `[param+0x48]` when the corresponding flag is zero.
  This is a real anchor for a “zero the video NR” patch.

The builder at `0x1_1EE8A350` copies fields from the global config into a
packet and sends it to `0x1_1CE525D0`. The exact field at `+0x4000+0x228..`
that carries the video sharpness is not decoded.

---

## 3. The ISP/IPU edge and CNR layer

The IPU/DSP parameter names are in `0x1_EAC3700..0x1_EAC5400`. The relevant
edge/sharpness fields are:

| Field | Address |
| :--- | ---: |
| `ipu_in->ucGainEdge` | `0x1_EAC37E0` |
| `ipu_in->unEdgeNormalizedGain` | `0x1_EAC38C0` |
| `ipu_in->unEdgeNormalizedCore` | `0x1_EAC38E8` |
| `ipu_in->unRBedge_gain` | `0x1_EAC3D90` |
| `ipu_in->unGdiff_edge_gain` | `0x1_EAC3DB0` |
| `ipu_in->unBuf_edge_gain` | `0x1_EAC3DD8` |

These are the hardware edge-enhancement/sharpness parameters. The string
pointer table is at `0x1_D2E27C0`; the `unEdgeNormalizedGain` entry is at
`0x1_D2E28B0 -> 0x1_EAC38C0`.

The SDK chroma-noise-reduction (CNR) skip controls are also present:

```
D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL is not skipped
D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL is skipped
D_CE_IMGPIPE_SKIPC_CNR_INT is skipped
D_CE_IMGPIPE_SKIPC_CNR_OTF_CTRL is not skipped
```

and the R2Y edge-NR control:

```
IM_R2Y_Ctrl_Edge_NoiseReduction error. r2y_ctrl_edge_cmn = NULL
```

The skip functions and their callers are not yet located. These are the most
direct hardware-level way to disable NR and edge enhancement without touching
the photo-style values.

---

## 4. What is proven / unresolved

**Proven:**

- The `M_FILMMODE_ADJ_*` and `M_RAW_DEVELOPMENT_EFFECT_*` names and addresses.
- The video builder, debug/apply function, and string-pointer table.
- The color-noise field at `[param+0x1a]` and the existing clear path.
- The IPU edge-parameter block and the CNR/DGE SDK skip strings.
- The video photo-style enum has no sharpness entry.

**Unresolved:**

- Which field carries the video sharpness value and where it is stored.
- The mapping from the video packet to `ipu_in->ucGainEdge` /
  `unEdgeNormalizedGain`.
- The CNR/DGE skip functions and whether a volatile patch can force them.
- Whether zeroing the edge gains disables sharpening cleanly or breaks the
  ISP pipeline.

No camera write was made for B14. The camera was disconnected before the live
RAM read of `0x1_1EE8A680` and the parameter block.

---

## 5. Patch strategy (for the next stage)

1. **Live struct read (read-only):** read `[0x1_1EE8A680]` and the config at
   `+0x4000+0x228..` while changing the menu NR and sharpness values. This
   maps the video sharpness field and confirms the color-noise offset.
2. **Zero the NR field:** patch `[MakeYCParam+0x1a]` to 0 after the UI sets it,
   or force the reset path at `0x1_1EE89778`.
3. **Zero the edge gain:** find the consumer that writes
   `ipu_in->ucGainEdge` / `unEdgeNormalizedGain` and patch it to 0.
4. **Hardware skip:** locate the `D_CE_IMGPIPE_SKIPC_CNR_*` and R2Y edge-NR
   skip functions and force the skip bits.
5. Validate with a stock video clip, comparing noise and edge enhancement.
   This changes the processed image only; it does not create RAW data.

Do not apply a blind patch. The camera was last in Service Mode; the live
parameter block was not read.

---

## 6. Verifier

`scripts/verify_b14.py` checks the named strings, the table entries, the
color-noise/grain offsets in the disassembly, the IPU edge strings, and the
CNR/DGE SDK strings against the FW 3.7 dump. It reports the missing
`M_FILMMODE_ADJ_SHARP` entry as a documented gap.

Run:

```bash
python3 scripts/verify_b14.py
```
