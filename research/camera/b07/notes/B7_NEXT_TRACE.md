# B7 Next Trace — Offline, No Camera

## 1. Find the entry and callers of `0x1_1F500680`

`0x1_1F500680` is the best current candidate for the ProRes frame/command
helper. It:

- reads `x19+0x230`, `x19+0x238`, `x19+0x240`;
- calls `0x11CE24180` (hardware/DMA helper);
- calls `0x1_1F521B10` with `x0 = x19+0x290`;
- sets `[x0+8]=2` / `[x0+0xC]=7/8` in some paths.

It has no direct `BL`/`B` or literal-pointer xref, so it is likely reached
through a virtual/manager call or a local branch. Find the enclosing function
start (scan back for a prologue), then search for its vtable/manager pointer.

## 2. Trace the frame object fields

| Field | Candidate meaning |
| :--- | :--- |
| `x19+0x230` | source/frame pointer |
| `x19+0x238` | stride/format field |
| `x19+0x240` | flag/format field |
| `x19+0x290` | command object passed to `0x1_1F521B10` |

Map these to the `VCL_IMAGE` / `VCL_VIDEO_ENC_INIT` / `SAvpiVen_Init_Prores`
structures. The stock FHD ProRes 422 recording is the reference: its input is
YC, but the same submission path should reveal where the frame comes from.

## 3. Trace the ProRes plug-in control surface

Vtable `0x1_1F9B5820`:

| Slot | Address | Role |
| ---: | :--- | :--- |
| `+0x28` | `0x1_1F5049B0` | control/start; calls `0x1_1F503E50`, `0x1_1F41C260`, virtual `[x19+0x208]` |
| `+0x30` | `0x1_1F504560` | control/stop; calls `0x1_1F503E50`, `0x1_1F41C290` |
| `+0x50` | `0x1_1F5047E0` | message dispatch (`0x5000501/0x5000502`) |
| `+0x58` | `0x1_1F503EE0` | processing |

The opaque interfaces at `[x19+0x208]` and `[x19+0x158]` are the next layer.
Trace their constructors/factories and the `SAvpiVen_Init_Prores` call.

## 4. Trace the 7-word patch path

- `0x1_1D061880(id)` returns the 40-byte master quality record.
- The ProRes/recorder setup reads `f1=9` (container), `f2=4` (FHD after patch),
  `f3=0` (23.98p), `f5=250` (Mbps).
- The descriptor `0x3B1` is RDG/profile 0x42 (RAW HQ). Map profile 0x42 to
  plug-in format 8 (RAWHQ) in the encoder init.
- Follow the recorder path from `RecStart`/`StcStandardIfRecProres` to
  `VclVideoEncodeManager::SetInitParamEncode(..., Prores*, ...)`.
- Check whether the 1080p Bayer input is produced by the sensor/ISP path or
  whether the encoder still receives YC.

## 5. RCM

- `raw_compress == 3` selects the 8-block RCM setup (see
  `B7_RCM_CORRECTION.md`).
- Search for the RCM consumer that reads `+0x18/+0x98/+0x118` and maps the
  block addresses/sizes to the decompressor.
- Decode `raw_compress` values 0–3 and the `div_num_h/v` geometry.

## 6. `sfw_front_module_prores_raw.c`

- The caller at `0x1_1D2CFC3C` is a still/RAW-development path that calls
  `ISP_WriteRawData`.
- Determine whether it can also feed the ProRes encoder or only a still RAW
  development/output path.
- Do not assume the module name implies movie recording.

## 7. Compressed RAW priorities (3K/6K)

1. **Sensor mode table / SEN driver:** find the 6K open-gate readout mode and
   any 2×2 binning/subsampling fields. The raster table has 5952×3968 but no
   2976×1984; determine whether the sensor can physically produce the latter.
2. **B2B/RSZ Bayer path:** trace `ce_imgpipe_calc_crop_zoom`,
   `ce_imgpipe_mem_set_zoom_b2r`, and the `b2b` container configuration to see
   whether they operate before debayer and can do a Bayer-aware 2×2 downsample.
3. **RCM worker:** trace the message senders to
   `isp_Front_rcm_worker_Main` (`0x1_1D7B1050`) and determine whether encode
   requests can be issued per video frame. Decode `RCM_MODE`, gain-map/Huffman
   quality, and `RCM_ENC_TOTAL_SIZE`.
4. **ProRes rate control:** trace the ProRes init to `VclRateController`; the
   descriptor bitrate is a target, not a hard cap.
5. **3K/6K mode table:** search beyond the 459-entry master table and the
   818-entry bitrate table for latent open-gate RAW records.

---

## 8. No camera interaction

This trace is host-side. Do not install the R2 hook or any new payload until
the encoder backend and the Bayer producer are identified.
