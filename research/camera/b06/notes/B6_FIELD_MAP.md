# B6 Field Map — RAW / ProRes / Video-Frame Buffers

All addresses are VAs in the 261 MB RTOS dump unless marked otherwise.
`0x1_...` is the cached DRAM alias; `0x4_...` is the uncached alias / PA.

---

## 1. `write_raw_in` (0x300 bytes)

Producer: `0x1_1D2EE080` (parameter builder).  
Consumer: `0x1_1D773E00` (`ISP_WriteRawData`).  
Wrapper: `0x1_1D2ED850` (`mov x0,x1; mov x1,x2; mov x2,x3; b 0x1_1D773E00`).

| Offset | Type | Field | Notes |
| ---: | ---: | :--- | :--- |
| `+0x00` | u32 | `request_id` | Copied from the caller's request |
| `+0x04` | u32 | `process_id` | Packed container/type; dispatcher extracts bits 16–19 and 20–27 |
| `+0x08` | u16 | `picture_id` | |
| `+0x0A` | u16 | pad | |
| `+0x10` | struct | `output_raw_info[0]` | 0x178 bytes |
| `+0x188` | struct | `output_raw_info[1]` | 0x178 bytes |
| `+0x300` | — | end | Builder loop terminates here |

The builder loads from a caller array at `x23` (8 bytes/entry), a format array
at `x20` (0x24 bytes/entry), a size array at `x22` (4 bytes/entry), and a
pointer array at `x25` (8 bytes/entry). The exact caller field meanings are
still being traced; the output record layout is proven by the debug dump.

### 1.1 `output_raw_info` (0x178 bytes)

| Entry offset | Type | Field | Confirmed by |
| ---: | ---: | :--- | :--- |
| `+0x00` | u32 | `format.bit_width` | Dump `0x1_1CF01CDC` loads `[entry+0]`, indexes bit-width table |
| `+0x04` | u32 | `format.pack` | Dump loads `[entry+4]`, indexes pack table |
| `+0x08` | u32 | `format.raw_compress` | Dump loads `[entry+8]`, indexes compression table |
| `+0x0C` | u32 | `format.color_pattern` | Dump loads `[entry+0xC]`, indexes CFA table |
| `+0x10` | u64 | `raw.raw.address_lsi` | Dump prints `raw.raw.address_lsi` as `0x%lx` |
| `+0x158` | u32 | `lineoffset_byte` | Dump prints `lineoffset_byte` as `%u` |
| `+0x15C` | u32 | `size_pix.width` | Dump prints `size_pix.width` |
| `+0x160` | u32 | `size_pix.height` | Dump prints `size_pix.height` |
| `+0x168` | u16 | `surplus.left` | Result dump prints surplus fields |
| `+0x16A` | u16 | `surplus.right` | |
| `+0x16C` | u16 | `surplus.top` | |
| `+0x16E` | u16 | `surplus.bottom` | |
| `+0x170` | u32 | `alignment_strip_byte` | Dump calls `rcd_CnvAlignToS` |
| `+0x174` | u32 | `alignment_lineoffset_byte` | Dump calls `rcd_CnvAlignToS` |

The `raw.rcm.*` fields (`div_num_h`, `div_num_v`, `address_lsi[y][x]`,
`size_pix[y][x]`, `size_bit[y][x]`) are also present in the full RAW-info
structure, but their exact offsets in this 0x178-byte record are not yet
mapped. Do not assume the `+0x10` address is uncompressed; it is the address
printed as `raw.raw.address_lsi`, but the structure also has RCM block
addresses and the compression enum is not decoded.

### 1.2 Bit-depth code — [INFERRED]

`0x1_1D2ECB30` maps code 0..4 to masks:

| Code | Mask | Likely depth |
| ---: | ---: | :--- |
| 0 | `0xFF` | 8-bit |
| 1 | `0x3FF` | 10-bit |
| 2 | `0xFFF` | 12-bit |
| 3 | `0x3FFF` | 14-bit |
| 4 | `0xFFFF` | 16-bit |

The live context entries use code 4 (16-bit container), consistent with a
14-bit sensor stored in 16-bit words.

### 1.3 RCM block fields — [INFERRED]

The `format.raw_compress == 3` special path at `0x1_1D2EE1C0` zeroes/initializes
**8-block arrays** inside the `output_raw_info` record:

| Entry offset | Array | Evidence |
| ---: | :--- | :--- |
| `+0x18` | `raw.rcm.address_lsi[y][x]` (8 pointers) | caller address array stored here |
| `+0x98` | `raw.rcm.size_pix[y][x]` (8 entries) | zeroed in the 8-iteration loop |
| `+0x118` | `raw.rcm.size_bit[y][x]` (8 entries) | zeroed in the 8-iteration loop |

The result dump also prints `raw.rcm.div_num_h` / `div_num_v`. The exact
`raw_compress` enum values and the block geometry are **not** decoded. Do not
assume `raw_compress=0` means uncompressed.

---

## 2. `ISP_WriteRawData` Call Sites

Wrapper `0x1_1D2ED850` callers:

| Caller VA | Nearby module / role |
| :--- | :--- |
| `0x1_1D2C0D18` | `sfw_front_capture_seq_monitor.c`, `sfw_FrontStill_CaptureRaw` — still capture sequence monitor |
| `0x1_1D2CFC3C` | `sfw_front_module_prores_raw.c`, `sfw_front_module_raw_development.c` — **ProRes RAW / raw-development still path** |
| `0x1_1D2D6FBC` | `sfw_front_module_still_isp_capturing.c`, readback correction — still ISP capturing |
| `0x1_1D2D90C4` | `sfw_front_module_still_isp_readback_correction.c`, `sfw_front_module_tracking.c` — still readback/tracking |
| `0x1_1D2D9EBC` | same still readback/tracking region |

`ISP_WriteYcData` wrapper `0x1_1D2ED840` has ten callers; it is the normal YC
output path. **None of the five RAW callers is a continuous video recorder
path.** `ISP_WriteRawData` is a still/RAW-development API. The ProRes RAW
module caller is the most promising native-RAW lead, but it is still, not
movie, code.

---

## 3. ProRes Encode Command

Task: `TSK2247`, entry `0x1_1F5272A0`.  
StartEnc dispatch: command type 2 → `0x1_1F527B30`.  
Frame validation: `0x1_1F527958`–`0x1_1F5279BC`.

### 3.1 Message / payload envelope

The task receives a message at `x24`; `[x24+0x10]` is a typed payload pointer.
The target depends on the command type:

- StartEnc/config path: `x4 = [x24+0x10]` → encoder configuration object.
- Frame-submit path: `x0 = [x25+0x10]` → frame-data descriptor.

The payload at `+0x10` is **not** a single structure. Do not merge the two
targets.

### 3.2 Encoder configuration object (`x4`)

| Offset | Type | Check / meaning |
| ---: | ---: | :--- |
| `+0x00` | u32 | format enum |
| `+0x04` | u16 | width |
| `+0x06` | u16 | height |
| `+0x08` | u32 | checked `<= 3` |
| `+0x0C` | u32 | checked `<= 8` |
| `+0x10` | u32 | checked **`<= 1`** — enum/Boolean, **not** a pointer |
| `+0x14` | u8 | bit depth / pack |
| `+0x18` | u32 | checked `<= 3`; CFA index for RAW formats 8–11 |
| `+0x20` | u32 | size check for RAW formats |
| `+0x60` | u32 | checked `<= 0x16`, not in `0x0D..0x15` |
| `+0x64` | u32 | checked `<= 0x12` |
| `+0x68` | u32 | checked `<= 0x0E` |

`+0x10` and `+0x14` do not overlap. The old merged table was wrong.

### 3.3 Frame-data descriptor (`x0`)

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u64 | `videoY` |
| `+0x08` | u64 | `videoC` |
| `+0x10` | u64 | `videoY_F2` |
| `+0x18` | u64 | `videoC_F2` |
| `+0x20` | u64 | `videoCr` |
| `+0x28` | u64 | `videoCr_F2` |
| `+0x30` | u32 | `lineOffset` |

All plane pointers are checked for 0x7F-byte alignment. The plane-presence
flags are in the message/payload envelope (`[x24+0x18]`), not in this
descriptor.

### 3.4 Profile enum

| Format | Profile | CFA source |
| ---: | :--- | :--- |
| 1 | 422 HQ | — |
| 2 | 422 LT | — |
| 3 | 422 Proxy | — |
| 5 | 4444 | — |
| 6, 7 | 4444 XQ | — |
| 8 | RAW HQ (`RAWHQ`) | `[obj+0x18]` |
| 9 | RAW (`RAW`) | `[obj+0x18]` |
| 10 | RAW HQ 1-pass (`RAWHQ1pass`) | `[obj+0x18]` |
| 11 | RAW 1-pass (`RAW1pass`) | `[obj+0x18]` |

### 3.5 Existing 1080p RAW target

The repo's byte-verified plan (`s5ii_os/INTERNAL_RAW_SD_BUILD_PLAN.md`,
`PRORES_RAW_PATCH_STATUS.md`) targets master record `0x0158`
(`0x1_0FA52138`) and descriptor `0x3B1` (`0x1_1E6CA8D8`) for a 1920×1080
23.98p 12-bit ProRes RAW HQ mode (~250 Mbps). Formats 8–11 and the CFA enum in
this section are the encoder side of that target. Stage 0 must prove the
front-end produces a 1920×1080 Bayer frame; the candidate read-only oracle is
the low16 width/height at `0x1_171500B0`/`0x1_171500B4`, compared between a
stock FHD ProRes mode and a 5.7K RAW-class mode.

### 3.6 CFA enum (`[obj+0x18]` for formats 8–11)

| Value | Pattern |
| ---: | :--- |
| 0 | `RGrGbB` |
| 1 | `GrRBGb` |
| 2 | `GbBRGr` |
| 3 | `BGbGrR` |

---

## 4. Video-Frame Buffer Context Table

Base: `0x1_116944A8` (literal at `0x1_1D2565A8`).  
Stride: `0x1160`.  
Mapping: `0x1_1D256580(id)` returns `base + id*0x1160` (with special handling
for IDs > 0xFF).

| Context offset | Accessor | Use |
| ---: | :--- | :--- |
| `+0x8A0` | `0x1_1D2ED4E0` | Video-frame RAW header (flags/pointers) |
| `+0x8C0` | — | `raw_info[0]` (0x178 bytes) |
| `+0xA38` | — | `raw_info[1]` (0x178 bytes) |
| `+0xBD8` | `0x1_1D2ED500` | Video-frame YC header |
| `+0xCD0` | `0x1_1D2ED520` | Map buffer |
| `+0xD50` | `0x1_1D2ED540` | BM buffer |
| `+0xD80` | `0x1_1D2ED560` | Aux buffer |
| `+0x1148` | `0x1_1D2ED580` | Aux buffer |

`SFW_FrontStillBuf_AddRefVideoFrameRawBuffer` is `0x1_1D2D3E00`; the YC
counterpart is `0x1_1D2D3EB0`. The reference functions operate on the
`+0x8A0` header.

### 4.1 Live read-only values (2026-11-29)

| Context | `+0x8A0` flags | `+0x8C0` raw-info | Address | Dimensions |
| ---: | :--- | :--- | :--- | :--- |
| 0 | `00 00 01 ff...` | uninitialized | — | — |
| 2 | `00 00 ...` inactive | `bit_width=4, pack=0, compress=0, CFA=0` | `0x4_8E447400` | lineoffset `0x3200`, width `0x1788` (**6024**), height `0x0FB8` (**4024**), surplus `12/12/12/12` |
| 3 | `00 00 ...` inactive | same format shape | `0x4_933DC000` | lineoffset `0x3200`, width `0x1778` (**6008**); height/surplus **not read** |
| 4 | `00 01` active | zero | `+0x8B0 = 0x0100000111E5E5C0` | descriptor, then MOV buffer |

The context 2/3 buffer bytes are high-entropy with `0x33` runs; see
`../evidence/live_ctx2_buffer_peek.txt` and
`../evidence/live_ctx3_buffer_peek.txt`. They are **not** claimed as Bayer RAW.

Context 4 chain: `+0x8B0` has high flag bits; masking them gives
`0x1_11E5E5C0`. That descriptor contains `+0x08 = 0x4_80000000` and
`+0x10 = 0x06400000`. The cached alias `0x1_80000000` contains
`ftypqt...moov`. The high-bit semantics and descriptor field meanings are
inferred; the MOV address is the buffer, not the context pointer.

### 4.2 Address translation

- Cached VA `0x1_XXXXXXXX` ↔ uncached/PA `0x4_XXXXXXXX` by adding/subtracting
  `0x3_0000_0000` for the DRAM window.
- `op 0x75` takes the cached `0x1_...` VA and reads the `0x4_...` alias.
- Do not use `op 0x48` on addresses with bit 31 set (the known `sxtw` bug).

---

## 5. ProRes Plug-In Object

| Item | Address |
| :--- | :--- |
| Vtable | `0x1_1F9B5820` |
| Constructor | `0x1_1F502E00` |
| Destructor | `0x1_1F502B70` |
| Deleting destructor | `0x1_1F502BE0` |
| Init method | `0x1_1F502C00` |
| Factory | `0x1_1F419040` |
| Object size | `0x268` |
| Allocator | `0x1_1CA3A8C0` |

Vtable slots (selected):

| Slot | Address | Likely role |
| ---: | :--- | :--- |
| `+0x00` | `0x1_1F502B70` | destructor |
| `+0x08` | `0x1_1F502BE0` | deleting destructor |
| `+0x18` | `0x1_1F502C00` | init/registration |
| `+0x28` | `0x1_1F5049B0` | start/control |
| `+0x30` | `0x1_1F504560` | stop/control |
| `+0x50` | `0x1_1F5047E0` | processing |
| `+0x58` | `0x1_1F503EE0` | processing |
| `+0x120` | `0x1_1F502A20` | tiny getter |

The exact C++ method names are not resolved; the table is provided so the
instrumentation can identify the encode path by call graph rather than by
symbol name.

---

## 6. Key Negative Results

- The ProRes factory has no direct `BL`/`B`, `ADRP+ADD`, or literal-pointer
  caller in the captured `program`/`app` spans. Do not claim a ProRes RAW mode
  is selectable from the stock S5 II menu.
- The live context 2/3 RAW-info entries are inactive, and their buffer data is
  not uncompressed 14-bit Bayer. Do not claim a live RAW frame from those
  addresses.
- The context 4 pointer is a MOV file buffer, not RAW.
- No sensor/P2M/PWCH register was written during this analysis.

---

## 7. Seven-Word ProRes RAW Patch — Evidence

The host-side verifier `s5ii_os/tools/verify_prores_raw_patch.py` was run
against the exact FW 3.7 dump: **26 checks, 0 failures**, dump SHA-256
`b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`.

| Target | Stock | Patch |
| :--- | :--- | :--- |
| master `0x0158` f2 | `0x0000000A` (5.7K) | `0x00000004` (FHD) |
| master `0x0158` bitrate | `0x000008A7` (2215) | `0x000000FA` (250) |
| descriptor `0x3B1` +0x18 | `0x840637C0` | `0x0EE6B280` |
| gate `0x1_1D063FCC` | `0xD2804861` (`#0x243`) | `0xD2804821` (`#0x241`) |
| P001 sentinel | `0x0000FFFF` | `0xFFFF0158` |
| UI hidden alternate | `0x81EF/1/1` | `0x0158/1/1` |
| format buffer | `0b 00 04 00` | `09 00 04 00` |

Full JSON: `../evidence/verify_prores_raw_patch_2026-11-29.json`.

**Still unproven:** a working RAW backend, a 1080p Bayer producer, and a
successful `aprh` recording. The patch is a byte-verified hypothesis, not a
recording result.

---

## 8. Open Questions

1. What do `pack` and `raw_compress` mean, and is the `+0x10` address the
   uncompressed plane or the first RCM block?
2. Which of the five `ISP_WriteRawData` callers is active during video?
3. Does the video path ever activate a context `+0x8A0` RAW header?
4. Can the ProRes plug-in accept a Bayer frame with format 8–11 from the stock
   pipeline, or only from an external RAW route?
5. Where does the SRO block write its RAW output (`ce_imgpipe_sro_update_addr`
   targets), and is that surface continuously updated during video?
