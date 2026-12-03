# B15 — Correction: MakeYC Is RAW Stills, Not Video

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2 (`MC8223`), FW 3.7  
**Purpose:** correct the B14 pipeline attribution and identify the video
edge/NR consumer.

---

## 1. Correction to B14

B14 treated `MakeYCParam[..].effect.ucFilmMode_Set[M_FILMMODE_ADJ_COLOR_NOISE]`
as a video control. The surrounding strings show it is the **RAW stills
development** path:

```
CALL  ----- AVS_AVP_Dev_RAW_Make_YC
RETURN ----- AVS_AVP_Dev_RAW_Make_YC
RAW2YC
```

- The builder at `0x1_1EE8A350` is called from `0x1_1EE8AFD0`, whose block is
  the `AVS_AVP_Dev_RAW_Make_YC` function.
- The only `AVS_AVP_Dev_*` name in the app is `AVS_AVP_Dev_RAW_Make_YC`; there
  is no video equivalent in that namespace.
- The `M_RAW_DEVELOPMENT_EFFECT_NR` / `_SHARP` entries are stills-only and are
  the correct companions to this path.

**Conclusion:** `MakeYC`/`M_FILMMODE_ADJ_COLOR_NOISE` is not proven to run
during continuous video. The B14 color-noise field `[param+0x1a]` is therefore
a stills/RAW-development field, not the video NR control.

---

## 2. The actual video edge-NR consumer

The app contains a dedicated R2Y edge noise-reduction control:

| Address | Role |
| ---: | :--- |
| `0x1_1DABF0D0` | `IM_R2Y_Ctrl_Edge_NoiseReduction` |
| `0x1_1DABF0B0` | debug-string table: `r2y_ctrl_edge_cmn = NULL`, `pipe_no>D_IM_R2Y_PIPE1` |
| `0x1_1D494328` | caller in the video ISP/record path |
| `[x26+0xb8..0xbb]` | four edge-NR bytes copied into the call argument |
| `[0x1_1DABF590] + (pipe << 19) + 0x2f88..0x2fe4` | edge-NR parameter block read by the control function |
| `[x4+0x2]` | control byte written with four 2-bit fields |

The caller copies four bytes from the video parameter struct and calls the
control function. The control function reads the edge-NR parameter block and
writes the packed control byte. This is a **video** consumer, unlike the
`MakeYC` stills path.

The function also references `D_IM_R2Y_PIPE1`, `r2y_ctrl_edge_cmn`, and the
`D_CE_IMGPIPE_SKIPC_CNR_*` skip controls. These are the right targets for a
video NR/edge bypass.

---

## 3. The sharpness side

The IPU/DSP edge block remains the best sharpness candidate:

| Field | Address |
| :--- | ---: |
| `ipu_in->ucGainEdge` | `0x1_EAC37E0` |
| `ipu_in->unEdgeNormalizedGain` | `0x1_EAC38C0` |
| `ipu_in->unEdgeNormalizedCore` | `0x1_EAC38E8` |
| `ipu_in->unRBedge_gain` | `0x1_EAC3D90` |
| `ipu_in->unGdiff_edge_gain` | `0x1_EAC3DB0` |
| `ipu_in->unBuf_edge_gain` | `0x1_EAC3DD8` |

The mapping from the video photo-style sharpness value to these fields is not
proven. The R2Y edge-NR control may also affect edge contrast, so zeroing a
gain is not automatically “NR off.”

---

## 4. Corrected status

**Proven:**

- `MakeYC`/`AVS_AVP_Dev_RAW_Make_YC` is the RAW stills path, not video.
- The video R2Y edge-NR control exists at `0x1_1DABF0D0`.
- Its caller copies `[x26+0xb8..0xbb]` and reads the parameter block at
  `[0x1_1DABF590]+0x2f88..0x2fe4`.
- The IPU edge parameter names and addresses.

**Unresolved:**

- The source of `[x26+0xb8..0xbb]` and whether it responds to the video NR
  menu item.
- The video sharpness field and its mapping to the IPU edge gains.
- Whether zeroing a gain or strength is equivalent to a bypass.
- The explicit CNR/DGE skip control and its safety.

No camera write was made for B15. The camera was disconnected before the
read-only differential measurement.

---

## 5. Recommended differential measurement

Use **V-Log**, fixed exposure, ISO, and white balance. Change sharpness and NR
independently between **−5, 0, +5**. For each setting, read-only capture:

1. the R2Y edge-NR parameter block at `[0x1_1DABF590] + (pipe << 19) +
   0x2f88..0x2fe4`;
2. the four bytes `[x26+0xb8..0xbb]` in the video parameter struct;
3. the IPU edge fields (`ucGainEdge`, `unEdgeNormalizedGain`,
   `unEdgeNormalizedCore`);
4. the CNR/DGE skip state if reachable.

Only fields that move consistently with the menu value are candidates. Do not
patch until the response is mapped.

## 6. Patch strategy

- Prefer an explicit **skip/bypass** control over zeroing a gain.
- Target the R2Y edge-NR control and the CNR/DGE skip path; keep the `MakeYC`
  stills path out of the patch.
- Validate with controlled recordings: fine texture, moving subjects, uniform
  shadows, high-contrast edges. Zero gain is not proof of “processing off.”

## 7. Verifier

`scripts/verify_b15.py` checks the correction evidence, the R2Y control, its
caller, the parameter offsets, and the IPU edge strings against the FW 3.7
dump. It reports the stills/video attribution explicitly.
