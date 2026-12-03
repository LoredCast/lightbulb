# B15 differential measurement plan

## Setup
V-Log, fixed exposure, ISO, white balance, and lighting. No auto settings.
Camera in a stable video mode.

## Sweep
Change sharpness and NR independently: -5, 0, +5. For each setting, read-only
capture:

1. `[0x1_1DABF590] + (pipe << 19) + 0x2f88..0x2fe4` — R2Y edge-NR block.
2. `[x26+0xb8..0xbb]` — the four bytes passed to
   `IM_R2Y_Ctrl_Edge_NoiseReduction`.
3. `ipu_in->ucGainEdge`, `unEdgeNormalizedGain`, `unEdgeNormalizedCore`.
4. CNR/DGE skip state if reachable.

## Interpretation
Only fields that move consistently with the menu value are candidates. A zero
gain is not proof of disabled processing; prefer explicit skip/bypass bits.

## Patch
Target the R2Y edge-NR control and/or the CNR/DGE skip. Keep the
`MakeYC`/`AVS_AVP_Dev_RAW_Make_YC` stills path out of the patch.

## Validation
Record controlled clips: fine texture, moving subjects, uniform shadows,
high-contrast edges. Compare with the unpatched baseline.
