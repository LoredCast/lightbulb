# S5 II `IM_RSZ_Osd_Ctrl` & OSD/Overlay Buffer Analysis

**Mode:** strictly offline, read-only analysis of existing workspace dumps. No camera, USB, PTP, network, or write actions performed. No unresolved `0x4_...` address dereferenced.

---

## 1. Executive Summary

1. **Exhaustive xref scan of `0x1_1EB0ACF7` (`IM_RSZ_Osd_Ctrl`) across all existing dumps: 0 hits (`proven`).**
   - In `s5ii_iefw_strings.bin` (base `0x1_1EAF6600`, 97,280 B), `0x1_1EB0ACF7` (`+0x146F7`) is the `IM_RSZ_Osd_Ctrl` substring inside the NUL-terminated format string starting at **`0x1_1EB0ACE8`** (`+0x146E8`):
     `"sdk:%s(%i): %s IM_RSZ_Osd_Ctrl(%d) (ContainerId=%d)\n"`
   - Scanning all 256 `.bin` dumps (`<= 10 MiB`) in `` (including `s5ii_sen_config.bin`, `s5ii_impro_hal.bin`, `s5ii_ipu_core_16k.bin`, `s5ii_sro_core_16k.bin`, `s5ii_sen_core_16k.bin`, `s5ii_addr_helpers_8k.bin`, `s5ii_sen_init_helper_4k.bin`, `s5ii_tk_kernel_128k.bin`) and all `.dis` files produced **zero** references to `0x1_1EB0ACE8`, `0x1_1EB0ACF7`, or any of the five companion RSZ OSD strings (`0x1_1EB0A7E8`, `0x1_1EB0AC38`, `0x1_1EB0AC80`, `0x1_1EB0AD20`, `0x1_1EB0AE68`).
2. **Exact `.text` bounds of `ce_imgpipe_rsz.c` are `0x1_1D49CE00..0x1_1D4AECEF` (`proven` bounds); only the final 240 B are dumped (`proven`).**
   - From `s5ii_tasks.bin` and `s5ii_sen_config.dis`, `ce_imgpipe_rsz.c` lies between `R2Y1AKI` (`0x1_1D49CB50`) and the start of `ce_imgpipe_sen.c` (`0x1_1D4AECF0`).
   - Only the tail and literal pool of `RSZBLE` (`0x1_1D4AEC00..0x1_1D4AECEF`) are present on disk (`s5ii_sen_config.dis:L6-L66`, `s5ii_sen_config.bin +0x00..+0xEF`). All `ce_imgpipe_rsz_*` setup/control functions—including `ce_imgpipe_rsz_set_config` and its `IM_RSZ_Osd_Ctrl` call site—reside in the undumped region `0x1_1D49CE00..0x1_1D4AD0DF`.
3. **`IM_RSZ_Osd_Ctrl` is the RSZ hardware resizer's `bimg[]` blend/OSD input, not necessarily the standalone DISP GUI OSD plane (`proven` for RSZ `bimg[]` / `likely` for architectural split).**
   - Strings in `s5ii_iefw_strings.bin +0x141E8..+0x14868` prove `ce_imgpipe_rsz.c` has a dedicated BLEND/OSD/MASK pipeline (`D_CE_IMGPIPE_SKIPC_RSZ_OSD`, OSD resource semaphore, `IM_RSZ_Osd_Ctrl(%d)`, `bimg[%d] param error`, `IM_RSZ_Mask_Ctrl(%d)`, `mimg[%d] param error`, `IM_RSZ_Blend_Start()`, and `RSZBLE` `F_BFIN`/`F_BAER` interrupts).
   - `s5ii_iefw_strings.bin` contains zero `IM_DISP` or `DISP_OSD` strings, indicating any display-controller OSD plane lives in a separate module outside the `iefw` imgpipe string pool.
4. **OSD/overlay buffer fields (CPU VA, pixel format, stride, size, compression, CPU-writability): `unresolved`.**
   - Because neither `ce_imgpipe_rsz_set_config`, the `IM_RSZ_Osd_Ctrl` driver function, the RSZ BSS state table (`0x1_17370148`), nor Slot 11's container body (`0x1_17871A28`) is dumped yet, no OSD buffer address or pixel format can be proven from the current dumps. Five bounded (`<= 256 B`) read-only probes are specified in `s5ii_osd_next_probes.md`.

---

## 2. Inventory & Exhaustive Xref Audit of Existing Dumps (`proven`)

| Workspace File | Address Range / Size | Module / Contents | Xrefs to `0x1_1EB0ACE8` / `0x1_1EB0ACF7` | Confidence |
| :--- | :--- | :--- | :---: | :---: |
| `s5ii_iefw_strings.bin` | `0x1_1EAF6600..0x1_1EB0E1FF` (97,280 B) | `.rodata` strings + callback/switch tables for `ce_imgpipe_*.c` (incl. `ce_imgpipe_rsz.c` and `ce_imgpipe_sen.c`) | Defines `0x1_1EB0ACE8` (`+0x146E8`) & `0x1_1EB0ACF7` (`+0x146F7`); 0 code xrefs | `proven` |
| `s5ii_sen_config.dis` / `.bin` | `0x1_1D4AEC00..0x1_1D4B8A6F` (40,560 B) | Tail + literal pool of `RSZBLE` (`0x1_1D4AEC00..0x1_1D4AECEF`), then `ce_imgpipe_sen.c` (`0x1_1D4AECF0..`) | 0 hits (only references `ce_imgpipe_rsz.c` path `0x1_1EB09FC0` at `+0xD0`) | `proven` |
| `s5ii_sen_core_16k.dis` / `.bin` | `0x1_1D4BA270..0x1_1D4BE26F` (16,384 B) | `ce_imgpipe_sen.c` core (`ce_imgpipe_sen_main_process`, `ce_imgpipe_sen_start`, `SEN_M` prologue at `0x1_1D4BE200`) | 0 hits | `proven` |
| `s5ii_impro_hal.dis` / `.bin` | `0x1_1DAA79C0..0x1_1DAC0CAF` (~103 KB) | Low-level `IM_PRO` sensor/ISP HAL (0 pointers into `s5ii_iefw_strings.bin`) | 0 hits | `proven` |
| `s5ii_ipu_core_16k.bin` *(no `.dis` on disk)* | 16,384 B | `ce_imgpipe_ipu.c` (`ce_imgpipe_ipu_int_process`, `ce_imgpipe_ipu_main_process`, `ce_imgpipe_ipu_set_start`) | 0 hits | `proven` |
| `s5ii_sro_core_16k.bin` *(no `.dis` on disk)* | 16,384 B | `ce_imgpipe_sro.c` (`ce_imgpipe_sro_main_process`, `ce_imgpipe_sro_set_start`, `ce_imgpipe_sro_start`) | 0 hits | `proven` |
| All other 250 `.bin` dumps (`<= 10 MiB`) & `.dis` files | Various (incl. `s5ii_addr_helpers_8k.dis`, `s5ii_sen_init_helper_4k.dis`, `s5ii_tk_kernel_128k.dis`, `s5ii_tasks.bin`, `s5ii_rtos_vbar_16k.bin`) | B2B, container helpers, T-Kernel / `addrconv`, task table, vector/flag tables | 0 hits | `proven` |

---

## 3. Proven `ce_imgpipe_rsz.c` Map & `IM_RSZ_Osd_Ctrl` Control Architecture

### 3.1 `ce_imgpipe_rsz.c` Code Boundaries & Known Entry Points

| Address (CPU VA) | Symbol / Role | Source Citation | Confidence |
| :--- | :--- | :--- | :---: |
| `0x1_1D49CB50` | `R2Y1AKI` (last task of preceding `ce_imgpipe_r2y.c` module) | `s5ii_tasks.bin +0x0D18` | `proven` |
| `0x1_1D49CE00..0x1_1D4AD0DF` *(undumped)* | All `ce_imgpipe_rsz_*` helper/config/control functions (`ce_imgpipe_rsz_set_config`, `ce_imgpipe_rsz_start`, `ce_imgpipe_rsz_set_addr`, `ce_imgpipe_rsz_update_addr`, `ce_imgpipe_rsz_main_process`, etc.) — **contains the `IM_RSZ_Osd_Ctrl` call site** | Bounded by `s5ii_tasks.bin +0x0D18` (`R2Y1AKI`) and `+0x14D0` (`RSZMAIN`); function names in `s5ii_iefw_strings.bin +0x12E10..+0x13438` | `proven` (bounds) / `likely` (contains `IM_RSZ_Osd_Ctrl` caller) |
| `0x1_1D4A17C0..0x1_1D4A1D70` (8 entries, stride `0xD0`) | 8-entry RSZ callback function-pointer table (`0x11D4A1D70`, `0x11D4A1CA0`, `0x11D4A1BD0`, `0x11D4A1B00`, `0x11D4A1A30`, `0x11D4A1960`, `0x11D4A1890`, `0x11D4A17C0`) | `s5ii_iefw_strings.bin +0x15790..+0x157C8` (VA `0x1_1EB0BD90..0x1_1EB0BDC8`); 8 callback names `ce_imgpipe_rsz_cb_int_{input0..2,output0..4}` at `+0x13198..+0x13278` | `proven` (pointers) / `likely` (8 `cb_int_*` mapping) |
| `0x1_1D4AD0E0` *(undumped)* | `RSZMAIN` (`ce_imgpipe_rsz_task_main`) | `s5ii_tasks.bin +0x14D0` (name at `+0x1510`) | `proven` |
| `0x1_1D4AD240` *(context known from live capture)* | `RSZMAIN` literal pool / context block (`0x1_178AB390`, `0x1_0FA6F6B8`, `0x1_0FAB21C0`, `0x1_1786FB38`, `0x1_1EB09A58`, `0x1_1EB098D8`, `0x1_1EB0B4A8`, `0x1_1EB09FC0`, `0x1_1EB0B500`) | Live capture + string resolution in `s5ii_iefw_strings.bin` | `proven` |
| `0x1_1D4AD290` *(undumped)* | `RSZIN` (`ce_imgpipe_rsz_task_int_input`) | `s5ii_tasks.bin +0x1538` | `proven` |
| `0x1_1D4ADC40` *(undumped)* | `RSZOUT` (`ce_imgpipe_rsz_task_int_output`) | `s5ii_tasks.bin +0x15A0` | `proven` |
| `0x1_1D4AE880` *(undumped)* | `RSZAKI` (`ce_imgpipe_rsz_task_int_akick`) | `s5ii_tasks.bin +0x1608` | `proven` |
| `0x1_1D4AEA60` *(entry undumped; tail `0x1_1D4AEC00..0x1_1D4AECEF` dumped)* | `RSZBLE` (`ce_imgpipe_rsz_task_int_blend` + `ce_imgpipe_rsz_int_blend_process`) | `s5ii_tasks.bin +0x1670`; `s5ii_sen_config.dis:L6-L66`; `s5ii_sen_config.bin +0x00..+0xEF` | `proven` |
| `0x1_1D4AECF0` | Start of `ce_imgpipe_sen.c` (immediately after `RSZBLE` literal pool) | `s5ii_sen_config.dis:L67-L80` | `proven` |
| `IM_RSZ_Osd_Ctrl` driver function VA | Low-level `IM_RSZ` HAL implementation called by `ce_imgpipe_rsz.c` | Not in any current dump (`s5ii_impro_hal.dis` is `IM_PRO`, not `IM_RSZ`) | `unresolved` |

### 3.2 `IM_RSZ_Osd_Ctrl` String Sequence in `s5ii_iefw_strings.bin` (`proven`)

All RSZ OSD / BLEND / MASK diagnostic strings sit contiguously inside the `ce_imgpipe_rsz.c` string section of `s5ii_iefw_strings.bin` (base `0x1_1EAF6600`):

| String VA | File Offset | Exact String | Control-Flow Meaning |
| :--- | :--- | :--- | :--- |
| `0x1_1EB09FC0` | `+0x139C0` | `"../camera_element/imgpipe/src/ce_imgpipe_rsz.c"` | Owning source module |
| `0x1_1EB0A0D0` | `+0x13AD0` | `"sdk:%s(%i): %s IM_RSZ_Blend_Start() ( InCH=%d CID=%d )\n"` | Starts RSZ hardware blend engine per input channel + `CID` |
| `0x1_1EB0A7E8` | `+0x141E8` | `"sdk:%s(%i): %s Release OSD semaphore. (ContainerId=%d)\n"` | Releases dedicated OSD semaphore on stop/cleanup |
| `0x1_1EB0A820` | `+0x14220` | `"sdk:%s(%i): %s Release MASK semaphore. (ContainerId=%d)\n"` | Releases dedicated MASK semaphore on stop/cleanup |
| `0x1_1EB0ABF0` | `+0x145F0` | `"sdk:%s(%i): %s D_CE_IMGPIPE_SKIPC_RSZ_BLEND is not skipped. ( CID=%d )\n"` | Skip-control gate for RSZ BLEND |
| `0x1_1EB0AC38` | `+0x14638` | `"sdk:%s(%i): %s D_CE_IMGPIPE_SKIPC_RSZ_OSD is not skipped. ( CID=%d )\n"` | Skip-control gate for RSZ OSD |
| `0x1_1EB0AC80` | `+0x14680` | `"%d:%s:%s(%i): %s Could not acquire OSD resource. (ContainerId=%d)\n"` | Acquires OSD semaphore/resource before `IM_RSZ_Osd_Ctrl` |
| **`0x1_1EB0ACE8`** *(substring `0x1_1EB0ACF7`)* | **`+0x146E8`** *(+`0x146F7`)* | **`"sdk:%s(%i): %s IM_RSZ_Osd_Ctrl(%d) (ContainerId=%d)\n"`** | Calls `IM_RSZ_Osd_Ctrl(ch)` for `ContainerId` |
| **`0x1_1EB0AD20`** | **`+0x14720`** | **`"%d:%s:%s(%i): %s bimg[%d] param error. (ContainerId=%d)\n"`** | Validates blend/bitmap image descriptor array `bimg[i]` immediately alongside `IM_RSZ_Osd_Ctrl` |
| `0x1_1EB0AD60` | `+0x14760` | `"sdk:%s(%i): %s D_CE_IMGPIPE_SKIPC_RSZ_MASK is not skipped. ( CID=%d )\n"` | Skip-control gate for RSZ MASK |
| `0x1_1EB0ADF0` | `+0x147F0` | `"sdk:%s(%i): %s IM_RSZ_Mask_Ctrl(%d) (ContainerId=%d)\n"` | Companion mask controller `IM_RSZ_Mask_Ctrl(ch)` |
| `0x1_1EB0AE28` | `+0x14828` | `"%d:%s:%s(%i): %s mimg[%d] param error. (ContainerId=%d)\n"` | Validates mask image descriptor array `mimg[i]` |
| `0x1_1EB0AE68` | `+0x14868` | `"sdk:%s(%i): %s D_CE_IMGPIPE_SKIPC_RSZ_BLEND/OSD/MASK is not skipped. ( CID=%d )\n"` | Combined skip-control gate for BLEND/OSD/MASK |
| `0x1_1EB0B160` | `+0x14B60` | `"sdk:%s(%i): %s RSZ F_BFIN Interrupt has been occurred.\n"` | RSZ blend finish interrupt (referenced in `RSZBLE` @ `0x1_1D4AECC8`) |
| `0x1_1EB0B198` | `+0x14B98` | `"%d:%s:%s(%i): %s RSZ F_BAER Interrupt has been occurred.\n"` | RSZ blend bus/access error interrupt (referenced in `RSZBLE` @ `0x1_1D4AECD8`) |
| `0x1_1EB0B6E0` | `+0x150E0` | `"sdk:%s(%i): %s r_addr(DECOMP)={ 0x%016llX, 0x%016llX }, r_addr(RSZ)={ 0x%016llX, 0x%016llX }\n"` | Confirms RSZ supports YComp/DECOMP dual-plane addresses alongside linear RSZ read addresses |

### 3.3 Live RSZ Blend/OSD Control Structures & Globals from `RSZBLE` Tail (`proven`)

Decoded directly from `s5ii_sen_config.bin +0x00..+0xEF` (`0x1_1D4AEC00..0x1_1D4AECEF`) and cross-checked with `s5ii_sen_init_helper_4k.dis`, `s5ii_sen_core_16k.dis`, and `s5ii_rtos_vbar_16k.bin`:

| Address (CPU VA) | Literal Pool Site | Role / Layout Evidence | Confidence |
| :--- | :--- | :--- | :---: |
| `0x1_178AB2DC` | `s5ii_sen_config.bin +0xB0` (`0x1_1D4AECB0`); also in `s5ii_rtos_vbar_16k.bin +0x3DD8` | 4-byte OSAL event-flag / semaphore ID for `RSZBLE` (`s5ii_rtos_vbar_16k.bin +0x3DB0..+0x3E08` lists 4-byte-strided ID pointers `0x1178AB2D8`, `0x1178AB2DC`, `0x1178AB2E0`, `0x1178AB2E4`; mirrors `ce_imgpipe_sen.c` loading `w0` from `0x1_178AB4F8` for OSAL wait/signal in `s5ii_sen_core_16k.dis:0x11D4BAE6C..0x11D4BAE74`) | `proven` (address & 4-byte OSAL ID slot) |
| `0x1_17370148` | `s5ii_sen_config.bin +0xB8` (`0x1_1D4AECB8`) | RSZ blend/interrupt per-channel BSS state array (`uint32[]` or struct array; mirrors `ce_imgpipe_sen.c` indexing `0x1_17370488` via `ldr w0, [x22, x20, lsl #2]` in `s5ii_sen_core_16k.dis:0x11D4BAB74..0x11D4BAB78`) | `proven` (address) / `likely` (channel/CID state table) |
| `0x1_1786FB38` | `s5ii_sen_config.bin +0xE8` (`0x1_1D4AECE8`) | Pipeline container table (`stride 0x2D0`). Known offsets from `s5ii_sen_init_helper_4k.dis:0x11D3FE840..0x11D3FE878` & `s5ii_sen_config.dis:0x11D4AED00..0x11D4AED18`: `+0x00` (u32), `+0x04` (u16), `+0x08` (u32), `+0x40` (u64 callback fn ptr), `+0x5E` / `+0x60` (i16 linked container IDs), `+0x148` (u64 extended context/config ptr). Slot 11 sits at `0x1_1786FB38 + 11 * 0x2D0 = 0x1_17871A28`. | `proven` |
| `0x1_172E01E0` | `s5ii_sen_config.bin +0xE0` (`0x1_1D4AECE0`) | Shared `iefw` global pipeline state struct (also referenced in `s5ii_sen_init_helper_4k.dis:0x11D3FEFE8` and `s5ii_addr_helpers_8k.dis:0x11D40EE08`) | `proven` |
| `0x1_0FA6F6B8` | `s5ii_sen_config.bin +0x88` (`0x1_1D4AEC88`) | Companion trace/flag table (bit 3 enables SDK log output) | `proven` |
| `0x1_0FAB21C0` | `s5ii_sen_config.bin +0x90` (`0x1_1D4AEC90`) | SDK debug-log enable pointer (`ldrh w0, [x0]; tbz w0, #3` @ `0x1_1D4AEC44..0x1_1D4AEC50`) | `proven` |
| `0x1_1D3FE840` | Called via `bl 0x11d3fe840` at `s5ii_sen_config.dis:0x11D4AEC24` | Container callback dispatcher (`w0=cid`, `w1=0x21` for RSZ blend interrupt). Before calling `0x1_1D3FE840`, `RSZBLE` checks byte flags `[x2 + 0x8]` and `[x2 + 0x9]` (`0x1_1D4AEC08..0x1_1D4AEC38`). | `proven` |

---

## 4. OSD / Overlay Buffer Identification Status

| Property | Value from Current Dumps | Confidence | Source / Reason |
| :--- | :--- | :---: | :--- |
| OSD / Overlay Buffer CPU VA | **Not present in current dumps** | `unresolved` | `ce_imgpipe_rsz_set_config`, `IM_RSZ_Osd_Ctrl`, `0x1_17370148`, and Slot 11 container (`0x1_17871A28`) are not dumped. |
| OSD / Overlay `hw_addr` | **Not present in current dumps** | `unresolved` | Same; note that if a `0x4_4...`/`0x4_5...` `hw_addr` is later discovered inside `bimg[]`, the only proven conversion is `CPU VA = hw_addr - 0x3_00000000` for `0x4_40000000..0x4_5FFFFFFF`. |
| Descriptor Array Name | `bimg[%d]` (for `IM_RSZ_Osd_Ctrl`), parallel to `mimg[%d]` (for `IM_RSZ_Mask_Ctrl`) | `proven` (name) / `unresolved` (struct layout) | `s5ii_iefw_strings.bin +0x14720` (`0x1_1EB0AD20`) & `+0x14828` (`0x1_1EB0AE28`) |
| Pixel Format (ARGB/RGBA/CLUT/bitmap) | **Unknown** | `unresolved` | Requires disassembling `ce_imgpipe_rsz_set_config` / `IM_RSZ_Osd_Ctrl` parameter validation (`bimg[%d] param error`). |
| Stride & Dimensions / Buffer Size | **Unknown** | `unresolved` | Same. |
| Uncompressed & CPU-Writable? | **Unknown** *(architecturally `likely` uncompressed bitmap input to RSZ hardware blend before YComp output, OR unused if camera UI uses a separate DISP OSD plane)* | `unresolved` | Must verify live `bimg[]` state in `0x1_17370148` / Slot 11 (`0x1_17871A28..+0x1FF`) and `IM_RSZ_Osd_Ctrl` code. |

### Architectural Note (`likely`)
`IM_RSZ_Osd_Ctrl` belongs to the **RSZ hardware resizer's internal blend/OSD/mask engine** (`ce_imgpipe_rsz.c`). That has two distinct outcomes to distinguish with the next probes:
1. If liveview uses RSZ OSD (`bimg[]`) to composite overlays *before* RSZ writes YComp-compressed scanout frames, an uncompressed `bimg[]` buffer would bypass the YComp compression blocker on Slot 11's output.
2. If RSZ OSD is idle during liveview (all channels skipped via `D_CE_IMGPIPE_SKIPC_RSZ_OSD`) and the camera's LCD menu/HUD is driven by a separate `DISP` hardware OSD plane outside `ce_imgpipe_rsz.c`, Probe 3 (`0x1_17370148`) and Probes 4–5 (Slot 11 container) will show RSZ blend/OSD inactive, redirecting the search to `DISP` (`dispcontrol.c` / `IM_DISP`) rather than guessing on RSZ.

---

## 5. Next Bounded Read-Only Probes

See s5ii_osd_next_probes.md for the exact 5 read-only probes (`<= 256 B` each, all within proven EL1 `L2[8]` Normal Cacheable RTOS RAM `0x1_0000_0000..0x1_1FFF_FFFF`).
