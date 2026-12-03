# Stage B7 — Native ProRes RAW Backend and Frame Producer

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Scope:** Offline analysis of the native ProRes encoder path, the seven-word
RAW mode patch, the descriptor/profile namespace, and the stock ProRes 422
frame producer. No camera writes, no hook installation, no persistent patch.

Evidence tags: **[PROVEN]**, **[INFERRED]**, **[UNKNOWN]**.

---

## 1. R2 Hook — Withdrawn

The B6 R2 hook is **withdrawn** and must not be installed. The review defects
are accepted:

- CPU 0 slot base overlaps the global ring header.
- The ring reservation is inconsistent with the documented layout.
- Acceptance updates bypass the seqlock.
- Ring-record initialization is incomplete on reuse.
- Same-core reentrancy is not handled.
- The address-normalization instructions were reversed in one document.
- The installation preflight does not establish ring ownership, CPU affinity,
  cache coherency, privileged-register access, or descriptor-pointer safety.

The payload is retained only as a record of the attempt. B7 supersedes it.

---

## 2. RCM Correction — `raw_compress == 3`, Not `pack == 3`

The parameter builder at `0x1_1D2EE080` stores `[x20+0x14]` at entry `+0x08`
(`format.raw_compress`) and then compares the same field to 3:

```
ldr w1, [x20, #0x14]
str w1, [x19, #0x8]       ; raw_compress
ldr w0, [x20, #0x14]
cmp w0, #3
b.eq 0x1_1D2EE1C0
```

The special 8-block RCM path is therefore selected by **`raw_compress == 3`**.
The earlier `pack == 3` statement was wrong. This is a useful clue for the
Panasonic RAW compression enum; the meaning of `raw_compress=0` remains
unresolved.

The RCM arrays are at entry `+0x18` (addresses), `+0x98` (sizes), and `+0x118`
(bit sizes). The enum values and block geometry are still undecoded.

---

## 3. Format Namespace — `fmt=9` Is Not Plugin Format 9

The seven-word patch's UI entry writes `fmt=9` at `0x1_0F9F_EF48`. This is the
**ProRes container/format family**, not the ProRes plug-in's codec profile.

| Layer | Field | Value | Meaning |
| :--- | :--- | ---: | :--- |
| UI/menu format buffer | `fmt` | `0x0009` | ProRes container family |
| Master record `0x0158` | `f1` | `9` | ProRes container class |
| Descriptor `0x3B1` | tag | `RDG` | RAW tier tag |
| Descriptor `0x3B1` | profile | `0x42` | HQ-tier profile code |
| ProRes plug-in config | format enum | `8` | `RAWHQ` |

The UI `fmt=9` and the encoder format `8` are different namespaces. The
descriptor `0x3B1` is the **RDG / profile 0x42** record, consistent with the
patch's "RAW HQ" label. The exact mapping `profile 0x42 -> plug-in format 8`
is still **[INFERRED]**, not proven; it must be traced through the encoder
initialization path.

The adjacent descriptor family provides the missing comparison:

| Descriptor | Tag | Profile | w1 | w2 | Bitrate |
| ---: | :--- | ---: | ---: | ---: | ---: |
| `0x3B1` | `RDG` | `0x42` | `0xA` | `0` | `0x840637C0` (2215 Mbps) |
| `0x3B2` | `RDH` | `0x42` | `0xA` | `0xB` | `0x8424BC40` (2217 Mbps) |
| `0x3B3` | `RDI` | `0x43` | `0x9` | `0x3` | `0x716D79C0` (1903 Mbps) |
| `0x3B4` | `RDJ` | `0x43` | `0x9` | `0x10` | `0x5E97B2C0` (1587 Mbps) |

The records are **0x3C bytes** apart; tag at `+0x34`, profile at `+0x38`.
`0x3B1` is the RDG/0x42 RAW HQ target used by the seven-word patch. The
`0x3B3`/`0x3B4` RDI/RDJ profile-0x43 family is the likely standard-tier
family, matching the earlier patch note. The tag-to-plug-in-format mapping is
not yet proven.

---

## 3A. Compressed RAW Modes — 3K and 6K Open Gate

### 3A.1 Raster availability

The video raster table at `0x1_0FA534CC` contains:

- **5952×3968** (6K open gate 3:2) — present.
- **3328×2496** (3.3K 4:3) — present, but a crop, not open gate.
- **2976×1984** (3K open gate) — **absent**. A byte search for the u16 and u32
  pair across the whole `program`/`app` image returns zero hits.

The 3K open-gate raster is therefore not a stock mode. A 2×2 binning of
5952×3968 would produce 2976×1984, but the firmware does not expose that
raster. Changing an encoder width/height field cannot create it; a new sensor
readout / ISP Bayer path is required.

### 3A.2 Bayer binning and pre-debayer scaling

There is no literal “binning”/“subsampling” string in the dump. The B2B
(Bayer-to-Bayer), SRO (sensor readout), and RSZ (resize) blocks are the
candidates:

- `ce_imgpipe_calc_crop_zoom`, `ce_imgpipe_calc_zoom`, `ce_imgpipe_mem_set_zoom_b2r`,
  `ce_imgpipe_mem_set_zoom_rsz`, `ce_imgpipe_mem_set_zoom_sro_xrb`
- `STL_SRO_TO_B2B_1PIPE`, `STL_SRO_TO_B2B_2PIPE`, `MOV_SRO_TO_B2B_1PIPE`,
  `MOV_SRO_TO_B2B_2PIPE`

Whether these operate on Bayer before debayer and can do a 2×2 downsample is
not yet proven. The `B2B` path is the natural place; `RSZ` is more likely
post-debayer.

### 3A.3 RCM compression hardware

The firmware contains a dedicated RCM block with a full register map
(`0x1_0FAB2858`): control/mode/status, gain map (`GM_1..5`, `GM_SLOPE_*`,
`GM_CLIP`, `INIT_VAL_*`), Huffman tables (`HUFF_0..16`, `HUFF_CLIP`), raster
window (`HSTART/HSIZE/VSTART/VSIZE`), encode/decode addresses and total sizes,
IRQ/clock/SRAM.

The debug string `raw_compress = %d (0:uncomp, 4:dng)` establishes that 0 is
uncompressed and 4 is DNG. `raw_compress=3` selects the separate 8-block RCM
path. The RCM worker `isp_Front_rcm_worker_Main` at `0x1_1D7B1050` is a
message-driven task (command IDs 1–0x14), and `F_RCM_WRK` /
`STL_RCM_RAW_DECODE` show RAW-development/decode use.

**Not proven:** continuous encode for video, lossy/lossless behavior,
compression ratio at 3K/6K, and whether the output can be muxed. This is the
highest-value B8 trace.

### 3A.4 ProRes RAW rate control and SD

ProRes RAW is VBR. The descriptor bitrate is a target, not a hard cap; the
`VclRateController` adjusts target/image size. A strict 600 Mbps target needs
a proven rate-control policy or a fixed-rate block codec.

At 600 Mbps (75 MB/s), a V90 card has only 15 MB/s headroom below its 90 MB/s
floor; 3K 400 Mbps (50 MB/s) is the safe practical target. 6K 600 Mbps is a
longer-term ambition, not a guaranteed SD mode.

Full analysis and the B7–B11 ladder: `notes/B7_COMPRESSED_RAW_MODES.md`.

---

## 4. ProRes Backend Trace — Starting Points

The plug-in task `TSK2247` (`0x1_1F5272A0`) receives command messages and
dispatches `StartEnc` (`0x1_1F527B30`) and frame-submit paths. The command
submission helpers are:

| Function | Role | Evidence |
| :--- | :--- | :--- |
| `0x1_1F521A60` | Build/submit a control command; called by the ProRes boot manager `0x1_1F5938A0` | `evidence/prores_command_submit.dis` |
| `0x1_1F521B10` | Build/submit a frame/command object; called from `0x1_1F500724` | same |
| `0x1_1F500680` | ProRes plug-in frame/command helper; calls `0x11CE24180` then `0x1_1F521B10` with `x0 = x19+0x290` | same |
| `0x1_1F5938A0` | ProRes boot manager; allocates a 0x18-byte object, calls `0x1_1F521A60`; on failure logs `VclProResBootManager::callbackProResCodec` | same |

`0x1_1F500680` reads fields at `x19+0x230`, `x19+0x238`, `x19+0x240`, and uses
`x19+0x290` as the command object. This is the best current candidate for the
**ProRes 422 frame submission** path. The function entry and its caller are not
yet resolved; it has no direct `BL`/`B` or literal-pointer xref in the captured
spans, which suggests an indirect/virtual call. The next step is to find the
function start and its vtable/manager caller, then trace the `x19+0x230`/
`+0x238`/`+0x240` fields back to the VCL video encode manager and the ISP/YC
producer.

The ProRes plug-in vtable (`0x1_1F9B5820`) methods at `+0x28` (`0x1_1F5049B0`),
`+0x30` (`0x1_1F504560`), `+0x50` (`0x1_1F5047E0`), and `+0x58`
(`0x1_1F503EE0`) are the control/processing surface. They call through the
opaque interfaces at `[x19+0x208]`/`[x19+0x158]`; the actual encoder backend is
behind those interfaces. The exact `SAvpiVen`/hardware submission call is still
**[UNKNOWN]**.

---

## 5. `sfw_front_module_prores_raw.c` — Still/RAW Development

The caller at `0x1_1D2CFC3C` is in the `sfw_front_module_prores_raw.c` /
`sfw_front_module_raw_development.c` region. It builds a `write_raw_in` and
calls `ISP_WriteRawData`; it is a **still/RAW-development** path, not the movie
recorder. All five `ISP_WriteRawData` callers map to still/RAW-development
modules. The module name alone does not prove recording capability.

This is why B7 does not install another hook on `ISP_WriteRawData`: it is likely
the wrong subsystem for continuous video.

---

## 6. Seven-Word Patch — Trace Status

The patch is byte-verified against the FW 3.7 dump (26 checks, 0 failures), but
it is not a recording result. The trace so far:

1. The UI/master `fmt=9` selects the ProRes container, not the RAW profile.
2. The master record `0x0158` selects the quality row; the descriptor `0x3B1`
   is RDG/profile 0x42, the RAW HQ tier.
3. The patch changes raster `0xA -> 4` (FHD) and bitrate `2215 -> 250 Mbps`.
4. The recorder must still derive the plug-in format (8–11), the Bayer input
   geometry, the sensor mode, the frame routing, and the MOV `aprh` mux from
   the selected row.
5. The exact `profile 0x42 -> plug-in format` mapping, the 1080p Bayer
   producer, and backend acceptance are **unproven**.

---

## 7. B7 Next Trace List (Offline)

1. Find the entry and callers of `0x1_1F500680`; trace `x19+0x230/+0x238/
   +0x240` to the VCL video encode manager.
2. Trace `VclVideoEncodeManager::SetInitParamEncode(..., Prores*, ...)` and the
   `SAvpiVen` init/submit calls; identify the actual hardware submission.
3. Identify the stock ProRes 422 input frame descriptor and its producer; use
   the working FHD ProRes 422 path as the reference.
4. Map descriptor `tag/profile` (`RDG/0x42`, `RDH/0x42`, `RDI/0x43`,
   `RDJ/0x43`) to plug-in formats 8–11.
5. Decode `raw_compress` values, especially `0` and `3`, and the RCM block
   geometry.
6. Determine whether any RAW-specific producer can feed the encoder; do not
   assume the still/RAW-development path can run continuously.
7. Do not install the R2 hook; no camera interaction is required for this
   trace.

---

## 8. Evidence

| File | Contents |
| :--- | :--- |
| `evidence/prores_descriptor_table.txt` | Four 0x3C-byte descriptor records and field dump |
| `evidence/prores_command_submit.dis` | Command/frame submission helpers and boot-manager caller |
| `evidence/raster_table.txt` | Video raster table; 6K open gate present, 3K absent |
| `evidence/rcm_register_map.txt` | RCM control/gain-map/Huffman/geometry/buffer register names |
| `notes/B7_COMPRESSED_RAW_MODES.md` | 3K/6K raster, Bayer binning, RCM, rate control, SD ladder |
| `notes/B7_FORMAT_NAMESPACE.md` | UI `fmt=9` vs descriptor profile vs plug-in format |
| `notes/B7_RCM_CORRECTION.md` | `raw_compress == 3` correction |
| `notes/B7_HOOK_WITHDRAWN.md` | R2 defects and withdrawal |
| `notes/B7_NEXT_TRACE.md` | Detailed next trace plan |

## 9. Limits

- The full encoder backend and the actual hardware submission are not yet
  resolved.
- The descriptor tag/profile -> plug-in format mapping is inferred.
- No camera test was run; the camera is not enumerating on USB.
- The seven-word patch remains a static hypothesis, not a recording result.
