# B7 — Compressed RAW Modes: 3K and 6K Open Gate

**Scope:** offline analysis of raster availability, Bayer binning/subsampling,
RCM RAW compression, ProRes RAW rate control, and SD bandwidth. No camera
writes.

---

## 1. Raster Availability

The video raster table at `0x1_0FA534CC` contains 12-byte entries
`{u32 id, u32 width, u32 height}`:

| id | Raster | Ratio | Note |
| ---: | :--- | ---: | :--- |
| 1 | **5952×3968** | 3:2 | **6K open gate** |
| 2 | 5952×3136 | 17:9 | 6K wide |
| 3 | 4992×3744 | 4:3 | |
| 4 | 5376×3584 | 3:2 | |
| 5 | 5888×3312 | 16:9 | |
| 6 | 5824×4368 | 4:3 | |
| 7 | 5728×3024 | 17:9 | |
| 8 | 4352×3264 | 4:3 | |
| 9 | **3328×2496** | 4:3 | **3.3K 4:3 crop, not open gate** |
| A | 4096×2160 | DCI | |
| B | 3840×2160 | 16:9 | |
| E | 1920×1080 | 16:9 | |
| F | 1280×720 | 16:9 | |
| 10 | 640×480 | 4:3 | |
| 11 | 800×480 | 5:3 | |

The table continues with `320×240`, `4128×2176`, `4096×2160`, `3680×2760`,
`3536×2656`, `5760×4320`, `5728×3024`, `4352×3264`, `5776×3056`, `3840×2560`,
and `3840×2880`. None is `2976×1984`.

**No 2976×1984 entry exists.** A byte search for the u16 and u32 pairs
`(2976,1984)` across the entire `program`/`app` image returns zero hits. The
3K open-gate raster is therefore **not a stock mode**. A 2×2 Bayer binning of
the 6K open-gate 5952×3968 would produce exactly 2976×1984, but the firmware
does not expose that raster.

The 6K open-gate mode itself is real: `RCP_MODE_5952x3968_HEVC_420_IPPP_200M_*`
exists for 23/24/25/29p. The 3.3K 3328×2496 mode is a 4:3 crop, not a
full-field 3:2 open gate.

**Consequence:** changing an encoder width/height field cannot create a 3K
open-gate mode. A new sensor readout / ISP Bayer path (2×2 binning or
Bayer-aware resampling) is required, and the sensor mode table must be
checked for support.

---

## 2. Bayer Binning / Subsampling

The image pipeline strings show:

- `ce_imgpipe_calc_zoom`, `ce_imgpipe_calc_crop_zoom`,
  `ce_imgpipe_calc_zoom_pre`, `ce_imgpipe_calc_zoom_xrb`
- `ce_imgpipe_mem_set_zoom_rsz`, `ce_imgpipe_mem_set_zoom_b2r`,
  `ce_imgpipe_mem_set_zoom_ipu`, `ce_imgpipe_mem_set_zoom_sro_xrb`
- `ce_imgpipe_rsz_*` (resize), `ce_imgpipe_b2b_*` (Bayer-to-Bayer),
  `ce_imgpipe_sro_*` (sensor readout)
- `STL_SRO_TO_B2B_1PIPE`, `STL_SRO_TO_B2B_2PIPE`, `MOV_SRO_TO_B2B_1PIPE`,
  `MOV_SRO_TO_B2B_2PIPE`
- `STL_RCM_RAW_DECODE`, `F_RCM_WRK`, `Isp_Front_rcm_worker_task`

There is **no literal "binning" or "subsampling" string** in the dump. The
crop/zoom/resize functions are candidates for pre-debayer scaling, but their
pixel format and whether they operate on Bayer before debayer is not yet
proven. The `B2B` block is the natural place for a Bayer-aware 2×2 operation;
the `RSZ` block is more likely a post-debayer resizer. This needs a targeted
trace of `ce_imgpipe_calc_crop_zoom` / `ce_imgpipe_mem_set_zoom_b2r` and the
B2B container configuration.

**Working hypothesis:** the S5 II can crop (3.3K 4:3) and can read the full 6K
open gate, but a stock 3K full-field 2×2 Bayer binning mode is not exposed.
A 3K open-gate target requires either a hidden sensor binning mode or a custom
Bayer-aware downsample in the B2B path.

---

## 3. RCM RAW Compression Hardware

The firmware contains a dedicated **RCM** block with a register map at
`0x1_0FAB2858` and debug names including:

| Group | Registers | Meaning |
| :--- | :--- | :--- |
| Control | `RCM_ON`, `RCM_MODE`, `RCM_DEC_START`, `RCM_STATUS`, `RCM_ABORT`, `RCM_SOFTRESET` | start/mode/status |
| Preprocessing | `RCM_IN_SFT`, `RCM_OFFSET`, `RCM_GM_1..5`, `RCM_GM_SLOPE_0..5`, `RCM_GM_CLIP`, `RCM_INIT_VAL_0..3` | gain map / offset / init |
| Entropy | `RCM_HUFF_0..16`, `RCM_HUFF_CLIP` | Huffman coding |
| Geometry | `RCM_HSTART`, `RCM_HSIZE`, `RCM_VSTART`, `RCM_VSIZE` | raster window |
| Buffers | `RCM_START_WADDR_L/H`, `RCM_LINE_OFFSET_L/H`, `RCM_START_RADDR_L/H`, `RCM_ENC_TOTAL_SIZE`, `RCM_DEC_TOTAL_SIZE` | encode/decode addresses and sizes |
| Decode | `RCM_DEC_FMT8BIT` | decode output format |
| IRQ/clock | `RCM_IRQ_*`, `RCM_CLKCFG_*`, `RCM_SRAM_*` | interrupts, clocks, SRAM |

The debug string `raw_compress = %d (0:uncomp, 4:dng)` establishes:

- `raw_compress=0` = uncompressed.
- `raw_compress=4` = DNG.
- `raw_compress=3` selects the separate 8-block RCM path (B6 correction).

The RCM worker `isp_Front_rcm_worker_Main` at `0x1_1D7B1050` is a
message-driven task with command IDs 1–0x14. The `F_RCM_WRK` task and
`STL_RCM_RAW_DECODE` strings show it is used for RAW development/decode. The
RCM block has **encode and decode** paths, gain-map/Huffman quality controls,
and total-size reporting.

**What is not proven:** whether the RCM encode path runs continuously for
video, whether its compression is lossy or lossless, its ratio at 3K/6K, and
whether its output can be muxed into a recording. The current evidence points
to still RAW development/decode, not movie recording. This is the highest-value
B8 trace.

---

## 4. ProRes RAW Rate Control

The VCL layer has a `VclRateController` with methods such as
`getRateControlInfo`, `setRateControlInfo`, `adjustTarget`,
`tryToUpImageSize`, and `isIncreaseFramerateGradually`. ProRes RAW is a
variable-bitrate codec; the descriptor `w6` bitrate (2215 Mbps stock, 250 Mbps
in the patch) is a **target**, not a hard cap. The patch's 250/600 Mbps field
does not guarantee a fixed output rate. A strict 600 Mbps target would need
either a rate-control policy that is proven to cap the encoder or a
fixed-rate block codec such as RCM.

---

## 5. SD Bandwidth

| Target | Bitrate | MB/s | V90 headroom |
| :--- | ---: | ---: | :--- |
| FHD RAW | 250 Mbps | 31.25 | comfortable |
| 3K open gate 400 | 400 Mbps | 50.0 | comfortable |
| 3K open gate 600 | 600 Mbps | 75.0 | 15 MB/s below 90 |
| 6K open gate 600 | 600 Mbps | 75.0 | 15 MB/s below 90 |
| 6K uncompressed 12-bit 24p | ~6.8 Gbps | ~850 | not SD |

The camera path is ~90–110 MB/s; 600 Mbps leaves 15–35 MB/s for container,
audio, filesystem, and bitrate spikes. 3K 400 Mbps is the safe practical
target; 3K/6K 600 Mbps need measured sustained throughput and spike behavior.

---

## 6. Proposed B7–B11 Ladder

| Stage | Target | Purpose |
| :--- | :--- | :--- |
| **B7** | FHD ProRes RAW HQ | Prove native encoding works |
| **B8** | 3K open-gate RAW, 400 Mbps | First useful compressed RAW; needs Bayer binning/route |
| **B9** | 3K open-gate RAW, 600 Mbps | Higher quality; rate-control proof |
| **B10** | 6K open-gate RAW, 600 Mbps | Full-resolution compressed RAW; RCM/ProRes path |
| **B11** | Long-duration recording | Thermal/reliability validation |

FHD remains the first proof because it minimizes variables. The 3K/6K work is
a parallel routing/compression investigation, not a reason to skip the FHD
proof.

---

## 7. Next Offline Traces

1. **Sensor mode table / SEN driver:** find the 6K open-gate readout mode and
   any 2×2 binning/subsampling fields; confirm whether 2976×1984 is physically
   supported.
2. **B2B/RSZ Bayer path:** determine whether `ce_imgpipe_calc_crop_zoom` /
   `mem_set_zoom_b2r` operate before debayer and can do a Bayer-aware 2×2
   downsample.
3. **RCM worker:** trace the message senders to `isp_Front_rcm_worker_Main`
   and determine whether encode requests can be issued per video frame; decode
   `RCM_MODE`, gain-map/Huffman quality, and `ENC_TOTAL_SIZE`.
4. **ProRes rate control:** trace the ProRes encoder init to
   `VclRateController` and determine whether the descriptor bitrate is a cap
   or a target.
5. **Mode table:** search for latent 3K/6K RAW records beyond the 459-entry
   master table and the 818-entry bitrate table.
