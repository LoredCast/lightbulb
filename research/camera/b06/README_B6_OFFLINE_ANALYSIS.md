# Stage B6 — Offline Analysis of the S5 II Video/RAW Path

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7, Service Mode `04DA:2370`)  
**Inputs:** 261,100,784-byte RTOS dump (`rtdump.bin`, SHA-256
`b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`),
read-only USB peeks (`op 0x75`), and host-side disassembly.  
**Scope:** Offline architecture, buffer descriptors, and instrumentation
selection. No persistent firmware changes, no sensor/P2M/PWCH writes, no
EEPROM/NAND/calibration access.

Evidence tags: **[PROVEN]** = directly observed in disassembly, raw bytes, or a
live read. **[INFERRED]** = strongly supported but not directly exercised.
**[UNKNOWN]** = not resolved.

---

## 1. Executive Summary

1. **[PROVEN] The ProRes encoder plug-in has a complete Bayer RAW input path.**
   The plug-in task `TSK2247` (`0x1_1F5272A0`) validates an encode command whose
   format enum includes ProRes 422/HQ/4444 **and ProRes RAW/RAW HQ** (formats
   8–11), with four CFA patterns (`RGrGbB`, `GrRBGb`, `GbBRGr`, `BGbGrR`).
   The frame descriptor carries six plane pointers and a line offset.
2. **[PROVEN] The ISP exposes a RAW-write descriptor API.**
   `ISP_WriteRawData` (`0x1_1D773E00`) consumes a 0x300-byte `write_raw_in`
   containing up to two `output_raw_info` records. Each record has a format
   word, a 64-bit RAW address, line offset, width, height, crop surplus, and
   alignment fields. `0x1_1D2EE080` is the parameter builder; it writes the
   fields at the offsets used by the debug dump.
3. **[PROVEN] The SFW front-end has a video-frame RAW buffer manager.**
   A per-context table is based at `0x1_116944A8` with stride `0x1160`. The
   RAW buffer header is at `context+0x8A0`; the RAW-info array starts at
   `context+0x8C0` with stride `0x178`. The accessor is
   `0x1_1D256580(id) = 0x1_116944A8 + id*0x1160`.
4. **[PROVEN, negative control] A read-only live probe reached real video
   buffers, but not a live uncompressed Bayer frame.** Contexts 2 and 3 held
   RAW-info entries with `bit_width=4`, `lineoffset=0x3200` (12,800 B),
   `width=0x1788` (6,024), `height=0x0FB8` (4,024), and addresses
   `0x4_8E447400` / `0x4_933DC000`. Their header flags were inactive, and the
   buffer bytes were high-entropy with `0x33` runs, not 14-bit Bayer.
   Context 4 was active and its pointer resolved to a MOV file buffer
   (`ftypqt...moov`). These buffers must **not** be labeled RAW pixels.
5. **[INFERRED] Stock video may not expose an uncompressed Bayer surface to
   DRAM.** The video path may keep RAW inside the SRO/ISP pipeline or use the
   RCM compressed-RAW blocks. The best way to settle this is to hook
   `ISP_WriteRawData` and observe whether it fires during video.
6. **[PROVEN] The ProRes RAW path is present but dormant in the captured S5 II
   code.** The ProRes factory `0x1_1F419040` (0x268-byte object, vtable
   `0x1_1F9B5820`) has no direct `BL`/`B` or `ADRP+ADD` caller in the captured
   `program`/`app` spans. ProRes 422 becomes usable only after the Stage 3a
   menu patch, so the plug-in is reachable indirectly, but a ProRes RAW mode
   selection has not been proven.

**Relationship to the existing internal-RAW plan:** the repo already contains
a byte-verified six-location / seven-word RAM patch
(`s5ii_os/INTERNAL_RAW_SD_BUILD_PLAN.md`,
`s5ii_os/PRORES_RAW_PATCH_STATUS.md`) that turns master `0x0158` +
descriptor `0x3B1` into a 1920×1080 23.98p 12-bit ProRes RAW HQ mode
(~250 Mbps) using the stock encoder/muxer. This B6 analysis independently
confirms the encoder-side premise: the ProRes plug-in really does accept
Bayer RAW formats 8–11 with four CFA patterns, and the frame descriptor is the
one that profile would use. The unresolved Stage 0 is whether the 1080p RAW
front-end actually feeds a 1920×1080 Bayer frame to that encoder. The
`ISP_WriteRawData` descriptor and the context table are the read-only
instrumentation for that question; the B6 hook is a Stage 0 diagnostic, not a
competing recorder design.

**Recommended next steps:** (1) reconnect the camera and run
`s5ii_os/tools/preflight_prores_raw_patch.py` read-only; it must report
PASS with `active_fmt=6`, proxy OFF, stock handler, and all stock anchors.
(2) Trace the native ProRes RAW backend and the
`sfw_front_module_prores_raw.c` caller offline; read the candidate block
`0x1_171500B0/B4` on a stock FHD ProRes mode as a **baseline only**. Do not
make a 5.7K RAW-class mode a mandatory prerequisite; HDMI RAW is unavailable
on this body and an accessible RAW-class mode has not been demonstrated.
(3) Decode the RCM block fields and identify the producer-to-encoder handoff.
If the input path remains ambiguous, use a redesigned diagnostic that
distinguishes request, acceptance, completion, and valid pixels; the old
last-event hook is withdrawn.

**Camera note:** the last read-only preflight attempt could not run because
the camera disappeared from USB before it started; no write was made. A USB
reset had recovered an earlier dispatcher stall. Reconnect the body before the
next live step.

---

## 1A. Review R1 Response

The first package had four factual errors. They are corrected in
`notes/B6_REVIEW_R1_CORRECTIONS.md`:

1. **Context 4 MOV chain.** The context pointer is
   `0x0100000111E5E5C0`, not `0x1_80000000`. Masking the high flag bits points
   to a descriptor at `0x1_11E5E5C0`, which contains `0x4_80000000` and a
   `0x06400000` size; the cached alias `0x1_80000000` contains `ftypqt`. The
   high-bit semantics and descriptor fields are inferred, not proven.
2. **Context 3 width.** Context 2 is 6024×4024; context 3 is **6008** wide.
   Context 3 height and surplus were not read and are not claimed.
3. **ProRes descriptors.** The encoder configuration object and the frame-data
   descriptor are separate. The configuration's `+0x10` is an enum `<= 1`, not
   a pointer; `+0x14` is the bit depth. The old merged table is withdrawn.
4. **Caller mapping.** All five `ISP_WriteRawData` callers are in still /
   RAW-development modules, not continuous video. `ISP_WriteRawData` is a
   still/RAW-development API; a positive still count validates the hook but
   does not prove a video RAW path.

Additional offline evidence added:

- RCM block-field partial decode (`+0x18`, `+0x98`, `+0x118` arrays).
- Seven-word ProRes RAW patch verifier: 26 checks, 0 failures
  (`evidence/verify_prores_raw_patch_2026-11-29.json`).
- Hook design R2: 720-byte payload, request + acceptance lifecycle, per-CPU
  ring, timestamps. It is **withdrawn** after review (CPU 0 slot/header
  overlap, acceptance bypasses the seqlock, incomplete record init,
  same-core reentrancy, address-normalization conflict). B7 supersedes it.
  See `notes/B6_HOOK_DESIGN_R2.md` and `stage_b6/`.

The review's conclusion is accepted: native ProRes RAW remains a hypothesis,
and the encoder-side RAW logic is not proof of a working backend.

## 2. ProRes Encoder Plug-In

### 2.1 Task and command dispatch — [PROVEN]

- Task control block name `TSK2247`; entry `0x1_1F5272A0`.
- Task loop receives a command message, loads `x24 = [sp+0x48]` (message) and
  `x25 = [x24+0x10]` (command payload), and classifies the command with
  `0x1_1F526420`.
- Command type `2` maps to `StartEnc`; it dispatches to `0x1_1F527B30`.
- Command strings in the same module: `Sleep`, `Idle`, `Encode`, `Decode`,
  `NOINFO`, `Activate`, `Suspend`, `StartEnc`, `StopEnc`, `EncReq`,
  `EncDone`, `EncErr`, `RelProtect`.
- Evidence: `evidence/prores_task_encode_handler.dis`.

### 2.2 Encoder configuration object — [PROVEN]

The StartEnc validation path reads a configuration object from
`x4 = [x24+0x10]` and checks:

| Offset | Type | Check / meaning |
| ---: | ---: | :--- |
| `+0x00` | u32 | format enum |
| `+0x04` | u16 | width |
| `+0x06` | u16 | height |
| `+0x08` | u32 | `<= 3` |
| `+0x0C` | u32 | `<= 8` |
| `+0x10` | u32 | **`<= 1`** — enum/Boolean, **not** a pointer |
| `+0x14` | u8 | bit depth / pack |
| `+0x18` | u32 | `<= 3`; CFA index for RAW formats 8–11 |
| `+0x20` | u32 | size check for RAW formats |
| `+0x60` | u32 | `<= 0x16`, not in `0x0D..0x15` |
| `+0x64` | u32 | `<= 0x12` |
| `+0x68` | u32 | `<= 0x0E` |

`+0x10` and `+0x14` do not overlap. The earlier field map's
"`+0x10` pointer / `+0x14` bit depth" merged this object with the separate
frame-data descriptor.

### 2.3 Frame-data descriptor — [PROVEN]

The frame-submit validation path reads a different object from
`x0 = [x25+0x10]` and checks six plane pointers plus a line offset:

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u64 | `videoY` |
| `+0x08` | u64 | `videoC` |
| `+0x10` | u64 | `videoY_F2` |
| `+0x18` | u64 | `videoC_F2` |
| `+0x20` | u64 | `videoCr` |
| `+0x28` | u64 | `videoCr_F2` |
| `+0x30` | u32 | `lineOffset` |

The plane-presence flags are read from the message/payload envelope
(`[x24+0x18]`):

- bit 0: `videoC`
- bit 1: `videoCr`
- bit 2: second field (`*_F2`)

The payload at `+0x10` is a **typed pointer**: it points to the configuration
object in the StartEnc path and to the frame-data descriptor in the
frame-submit path. The two structures must not be merged. The exact command
type that binds them is still being traced.

### 2.4 ProRes profile and CFA enum — [PROVEN]

`0x1_1F526C10` maps the format word to a profile string:

| Format | Profile | String |
| ---: | :--- | :--- |
| 1 | 422 HQ | `422HQ` |
| 2 | 422 LT | `422LT` |
| 3 | 422 Proxy | `422PROXY` |
| 5 | 4444 | `4444` |
| 6, 7 | 4444 XQ | `4444XQ` |
| **8** | **RAW HQ** | **`RAWHQ`** |
| **9** | **RAW** | **`RAW`** |
| **10** | **RAW HQ 1-pass** | **`RAWHQ1pass`** |
| **11** | **RAW 1-pass** | **`RAW1pass`** |

When the format is 8–11, the same function maps `[obj+0x18]` to a CFA string:

| CFA | Pattern |
| ---: | :--- |
| 0 | `RGrGbB` |
| 1 | `GrRBGb` |
| 2 | `GbBRGr` |
| 3 | `BGbGrR` |

Evidence: `evidence/prores_format_cfa.dis`.

### 2.5 Plug-in object and factory — [PROVEN]

- Vtable: `0x1_1F9B5820`.
- Constructor: `0x1_1F502E00`; it initializes a 0x268-byte object, installs the
  vtable, zeroes the plane/format state, and calls the base initializer.
- Destructor: `0x1_1F502B70` / deleting destructor `0x1_1F502BE0`.
- Factory: `0x1_1F419040` allocates `0x268` bytes with `0x1_1CA3A8C0`,
  calls the constructor, calls `0x1_1F502C00`, and returns the object or
  deletes it on failure.
- The factory has **no direct callers** in the captured `program`/`app` spans
  (no `BL`/`B`, no `ADRP+ADD`, no literal pointer). The plug-in is therefore
  selected through an indirect table or outside the captured spans. This is
  consistent with the existing Stage 3a finding that the S5 II menu/whitelist
  gates ProRes, while the encoder itself is present and becomes reachable once
  the menu selects it.
- Evidence: `evidence/prores_plugin_factory.dis`.

---

## 3. RAW Write Descriptor (`ISP_WriteRawData`)

### 3.1 Entry point and wrapper — [PROVEN]

- Public wrapper: `0x1_1D2ED850`:
  ```
  mov x0, x1
  mov x1, x2
  mov x2, x3
  b   0x1_1D773E00
  ```
- The wrapper is called from five sites: `0x1_1D2C0D18`, `0x1_1D2CFC3C`,
  `0x1_1D2D6FBC`, `0x1_1D2D90C4`, `0x1_1D2D9EBC`. Nearby module strings map
  them to still / RAW-development code:
  - `0x1_1D2C0D18`: `sfw_front_capture_seq_monitor.c` (still capture).
  - `0x1_1D2CFC3C`: `sfw_front_module_prores_raw.c` / raw development.
  - `0x1_1D2D6FBC`: still ISP capturing / readback correction.
  - `0x1_1D2D90C4`, `0x1_1D2D9EBC`: still readback correction / tracking.
  None is a continuous video recorder path. `ISP_WriteRawData` is a
  still/RAW-development API, not the video frame producer.
- The dispatcher `0x1_1D773E00` selects a per-container state array by the
  packed process ID at `[param+4]`, copies 0x300 bytes of the input struct
  into the state, stores the result pointer, and returns a status.
- Evidence: `evidence/isp_write_raw_data.dis`.

### 3.2 `write_raw_in` layout — [PROVEN]

The parameter builder `0x1_1D2EE080` zeroes a 0x300-byte buffer and fills two
`output_raw_info` records. The debug dump `0x1_1CF01C10` confirms the field
offsets by loading them and printing the corresponding strings.

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u32 | `request_id` |
| `+0x04` | u32 | `process_id` (packed container/type) |
| `+0x08` | u16 | `picture_id` |
| `+0x10` | struct | `output_raw_info[0]` |
| `+0x188` | struct | `output_raw_info[1]` |

Each `output_raw_info` is `0x178` bytes:

| Entry offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u32 | `format.bit_width` |
| `+0x04` | u32 | `format.pack` |
| `+0x08` | u32 | `format.raw_compress` |
| `+0x0C` | u32 | `format.color_pattern` |
| `+0x10` | u64 | `raw.raw.address_lsi` |
| `+0x158` | u32 | `lineoffset_byte` |
| `+0x15C` | u32 | `size_pix.width` |
| `+0x160` | u32 | `size_pix.height` |
| `+0x168` | 4×u16 | `surplus.left/right/top/bottom` |
| `+0x170` | u32 | `alignment_strip_byte` |
| `+0x174` | u32 | `alignment_lineoffset_byte` |

The builder loop terminates when the entry pointer reaches `param+0x300`
(`0x10 + 2*0x178 = 0x300`), so there are **two** records in this structure.
Evidence: `evidence/isp_write_raw_param_builder.dis` and
`evidence/raw_info_dump_fields.dis`.

### 3.3 Bit-depth and compression enums — [INFERRED]

`0x1_1D2ECB30` maps the RAW bit-depth code to masks `0xFF`, `0x3FF`, `0xFFF`,
`0x3FFF`, `0xFFFF` for codes 0–4, consistent with 8/10/12/14/16-bit. The
`pack`/`raw_compress` values are not yet decoded; do not assume `0` means
"uncompressed" without a positive test.

---

## 4. Video-Frame RAW Buffer Manager

### 4.1 Context table — [PROVEN]

- `0x1_1D256580(id)`:
  ```
  base = *(0x1_1D2565A8) = 0x1_116944A8
  return base + (id & 0xFF or 0x100 + (id & 0x1F)) * 0x1160
  ```
- The table is 0x1160 bytes per context. The accessors for the buffer types:
  - `0x1_1D2ED4E0` → `context + 0x8A0` (video-frame RAW header)
  - `0x1_1D2ED500` → `context + 0xBD8` (YC)
  - `0x1_1D2ED520` → `context + 0xCD0` (Map)
  - `0x1_1D2ED540` → `context + 0xD50` (BM)
  - `0x1_1D2ED560` → `context + 0xD80`
  - `0x1_1D2ED580` → `context + 0x1148`
- The RAW-info array starts at `context + 0x8C0`, stride `0x178`. The first
  entry's fields match the `write_raw_in` record exactly.
- `SFW_FrontStillBuf_AddRefVideoFrameRawBuffer` (`0x1_1D2D3E00`) uses the
  `+0x8A0` header and reference-counts the buffer; the corresponding YC
  function is at `0x1_1D2D3EB0`.
- Evidence: `evidence/sfw_front_stillbuf.dis`.

### 4.2 Live read-only probe — [PROVEN, negative control]

`op 0x75` was used to read `0x1_116944A8 + id*0x1160` and the candidate
buffers. Results (`evidence/live_ctx_probe_2026-11-29.txt`):

| Context | `+0x8A0` flags | `+0x8C0` raw-info | Address | Dimensions |
| ---: | :--- | :--- | :--- | :--- |
| 0 | `00 00 01 ff...` | `ff...` (uninitialized) | — | — |
| 2 | `00 00 ...` (inactive) | `bit_width=4`, pack=0, compress=0, CFA=0 | `0x4_8E447400` | lineoffset `0x3200`, width `0x1788` (**6024**), height `0x0FB8` (**4024**), surplus 12/12/12/12 |
| 3 | `00 00 ...` (inactive) | same format shape | `0x4_933DC000` | lineoffset `0x3200`, width `0x1778` (**6008**); height/surplus **not read** |
| 4 | `00 01` (active) | zero | `+0x8B0 = 0x0100000111E5E5C0` | see chain below |

- Context 3's width of **6008** matches the earlier RAW still metadata
  (`6008×4008`). Its height and surplus were not read; do not infer them from
  context 2.
- The context 2 and 3 addresses contain high-entropy bytes with repeated
  `0x33` runs; a 64-byte peek is in
  `evidence/live_ctx2_buffer_peek.txt` and
  `evidence/live_ctx3_buffer_peek.txt`.
- **Context 4 chain:** the `+0x8B0` value `0x0100000111E5E5C0` has high flag
  bits. After masking them (an interpretation, not a proven field decode),
  the descriptor at `0x1_11E5E5C0` contains `+0x08 = 0x4_80000000` and
  `+0x10 = 0x06400000` (100 MiB). The cached alias `0x1_80000000` contains
  the QuickTime header `00 00 00 18 66 74 79 70 71 74 ...` (`ftypqt...moov`).
  This is consistent with a movie mux buffer, but the high-bit semantics and
  descriptor field meanings are **not** proven. The MOV dump address
  `0x1_80000000` is the buffer, not the context pointer.
- **Conclusion:** the context table is a real, readable video/still buffer
  manager, but the probed buffers are not a live uncompressed Bayer frame.
  The context 2/3 entries are inactive and their data is not 14-bit Bayer.
  They may be stale, compressed, or a different buffer type.

### 4.3 What is still unresolved — [UNKNOWN]

- Whether the RAW-info entry `raw_compress=0` means "no compression" or a
  specific RCM compression mode.
- Whether the `+0x10` address is the uncompressed RAW plane or the first RCM
  compressed block.
- Whether any context ever holds a continuously updated uncompressed Bayer
  surface during video.
- Whether the ProRes RAW formats 8–11 can be selected and fed by the stock
  video pipeline.

---

## 5. Hypotheses and Research Direction

1. **Video RAW is likely internal or compressed.** The SRO/ISP path may consume
   Bayer internally and write only YC to DRAM; the five `ISP_WriteRawData`
   callers are still/RAW-development paths, not the continuous video recorder.
   The `raw.rcm` fields and the `0x33` runs in the probed buffers suggest
   block-based RAW compression, not a plain 16-bit plane.
2. **ProRes RAW is the most promising native route.** The plug-in accepts
   Bayer with a CFA pattern; the `sfw_front_module_prores_raw.c` caller is the
   only RAW-write caller in that module. If a Bayer frame can be routed to the
   encode command with format 8–11, the hardware can produce ProRes RAW. The
   missing link is the producer/route and the backend activation, not the
   codec's format validation.
3. **The descriptor hook is now a still positive-control, not the video
   answer.** It can prove that the still/RAW-development path reaches
   `ISP_WriteRawData` and capture the exact descriptor. A zero video count
   would be expected given the caller mapping; the next target is the
   `sfw_front_module_prores_raw.c` producer and the RCM/SRO path, not more
   PWCH work.

---

## 6. Recommended Instrumentation

**Primary:** volatile hook at `0x1_1D2ED850` (the `ISP_WriteRawData` wrapper).

- Replace the first instruction (`mov x0,x1`) with an unconditional `B` to the
  zero cave at `0x1_1FCF_0000`.
- The cave saves the caller registers, snapshots the descriptor fields
  (`x1+0x00..0x0C`, `x1+0x10+0x10`, `x1+0x10+0x158..0x174`), increments a
  counter, restores, executes `mov x0,x1`, and branches to `0x1_1D2ED854`.
- The hook does not call USB or DFS and does not copy the frame. The host
  reads the snapshot and, if the address is valid, peeks a small tile.
- Positive control: RAW+JPEG still, where the hook must fire.
- Test matrix: idle live view, FHD H.264 10-bit, 6K open-gate H.265,
  ProRes 422 (after Stage 3a), and RAW+JPEG still.

**Secondary (read-only):** monitor `0x1_116944A8 + id*0x1160 + 0x8C0` over
`op 0x75` during the same modes. This is already proven to work and requires
no code changes.

**Tertiary:** hook the ProRes encode handler at `0x1_1F527B4C` in ProRes 422
mode to capture the actual `videoY/C/Cr` pointers and format. If the format
field is 1/2/3, the plug-in is receiving YC; that confirms the stock route and
shows what would need to change to feed Bayer with format 8–11.

The detailed hook layout, snapshot structure, run order, and stop conditions
are in `B6_EXPERIMENT_PLAN.md`.

---

## 7. Evidence Index

| File | Contents |
| :--- | :--- |
| `evidence/prores_task_encode_handler.dis` | Encode dispatch and frame/plane validation |
| `evidence/prores_format_cfa.dis` | Format enum and CFA pattern mapping |
| `evidence/prores_plugin_factory.dis` | 0x268-byte ProRes object, vtable, factory |
| `evidence/isp_write_raw_data.dis` | `ISP_WriteRawData` dispatcher |
| `evidence/isp_write_raw_param_builder.dis` | 0x300-byte `write_raw_in` builder |
| `evidence/raw_info_dump_fields.dis` | Field offsets confirmed by the debug dump |
| `evidence/sfw_front_stillbuf.dis` | Context table, RAW/YC add-ref, RAW-info builder |
| `evidence/live_ctx_probe_2026-11-29.txt` | Live context 0–4 read-only probe |
| `evidence/live_ctx_fields_2026-11-29.txt` | Live multi-offset context scan |
| `evidence/live_ctx2_buffer_peek.txt` | 64-byte peek at context 2 candidate buffer |
| `evidence/live_ctx3_buffer_peek.txt` | 64-byte peek at context 3 candidate buffer |
| `evidence/live_mov_buffer_peek.txt` | 64-byte peek at context 4 MOV buffer |
| `evidence/isp_raw_callers_strings.txt` | Module/function strings near all five RAW-write callers |
| `evidence/verify_prores_raw_patch_2026-11-29.json` | Host-side verifier: 26 checks, 0 failures |
| `notes/B6_REVIEW_R1_CORRECTIONS.md` | Review corrections and added evidence |
| `notes/B6_FIELD_MAP.md` | Corrected config/frame/RAW field map |
| `notes/B6_HOOK_DESIGN_R2.md` | Revised request+acceptance hook design |
| `stage_b6/stage_b6_raw_hook_r2.S` | 720-byte hook assembly |
| `stage_b6/stage_b6_raw_hook_r2.bin` | Assembled payload (720 bytes) |
| `stage_b6/stage_b6_raw_hook_r2.disasm.txt` | Disassembly at `0x1_1FCF0000` |
| `stage_b6/verify_b6_raw_hook_r2.py` | Host-only branch/size/layout checks |
| `stage_b6/check_sites_readonly.py` | Live read-only site/handler/cave preflight |

## 8. Limits

- The 261 MB dump is a Service Mode snapshot; runtime buffer contents are not
  in it.
- The live context probe is read-only and was paced; one long scan stalled the
  service dispatcher and was recovered with a USB reset. Keep future probes
  short and paced.
- No claim is made that the probed context 2/3 addresses are Bayer RAW. They
  are explicitly labeled as unverified/negative.
- No sensor, P2M, PWCH, EEPROM, NAND, or calibration register was written.
- The ProRes RAW mode selection and the video RAW route remain unproven until
  the B6 hook fires and returns a valid descriptor.
