# B14 trace plan for ASTRA

## Goal
Disable video noise reduction and sharpness processing with a volatile patch.

## T1 — live parameter map (read-only)
1. Read the global pointer at `0x1_1EE8A680`.
2. Read the config at `+0x4000+0x228..0x252` and the parameter block at
   `[ctx+0xc8]` while changing the menu NR and sharpness values.
3. Map the video sharpness field and confirm the color-noise offset `+0x1a`.

## T2 — builder and consumer
Decode the packet built at `0x1_1EE8A350` and received at `0x1_1CE525D0`.
Find which packet field becomes `ipu_in->ucGainEdge` /
`unEdgeNormalizedGain`, and which field becomes the CNR strength.

## T3 — hardware skip
Locate the functions that emit `D_CE_IMGPIPE_SKIPC_CNR_*` and
`r2y_ctrl_edge_cmn = NULL`. Force the CNR and edge-NR skip bits. This is the
cleanest way to disable NR/edge enhancement without touching photo-style
values.

## T4 — patch and validation
Build a volatile patch that zeroes the color-noise value and the edge gain
(or forces the CNR/DGE skip). Record a stock video clip with the patch and
compare noise and edge enhancement. This changes processed output only; it
does not create RAW data.

## Stop conditions
Do not patch blindly. Verify the parameter offsets in live RAM first. If the
ISP pipeline rejects zeroed edge/CNR parameters, restore and stop.
