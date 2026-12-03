# S5 II Display Address Translation & Slot 11 Buffer Analysis

**Mode:** strictly offline, read-only analysis of existing workspace dumps. No camera, USB, PTP, network, or write actions performed. No `0x4_5...` address dereferenced.

---

## 1. Executive Summary

1. **`s5ii_addr_helpers_8k.dis` (`0x11D40D000..0x11D40EFFF`) is NOT `addrconv` (`proven`).** Resolving its literal-pool strings against `s5ii_iefw_strings.bin` (base `0x11EAF6600`) proves it is `../camera_element/imgpipe/src/ce_imgpipe_b2b.c` (`[B2B]`), which validates container formats and computes Bayer-to-Bayer strip/overlap offsets on `0x1_1786FB38`. It performs **zero** `hw_addr <-> CPU VA` translation.
2. **The real `iefw:[addrconv]` hardware-translation layer is in `s5ii_tk_kernel_128k.dis` (`0x10F9520A0..0x10F954708`) (`proven`).** Its dispatcher at `0x10F954640` indexes a 93-entry function-pointer table at **`0x10FABD4B0`** (`master_id <= 0x5C`), selecting among four translation modes: identity, 32-bit mask, `+0x4_0000_0000`, or **NoC compression-bridge remapping** (`±0x4_0000_0000` / `-0x8_0000_0000` via MMIO `0x16640000`).
3. **CPU VA mapping for the five `0x4_5...` values is currently `unresolved`.** While `s5ii_ttbr0_l2_64k.bin` (`TTBR0_EL1 = 0x4_0FBD_0000`) maps `VA 0x1_4000_0000..0x1_5FFF_FFFF` (cached, `L2[10]`) and `VA 0x4_4000_0000..0x4_5FFF_FFFF` (uncached, `L2[34]`) to `PA 0x4_4000_0000..0x4_5FFF_FFFF`, `TTBR0_EL1` maps the entire 48 GiB window `0x4_0000_0000..0xF_FFFF_FFFF` regardless of physical DRAM holes or NoC compression remapping. Because neither `0x10FABD4B0` nor the RSZ/Disp `master_id`/compression setting is dumped yet—and reading `0x4_4800_0000` crashed the camera—`CPU VA = hw_addr - 0x3_0000_0000` is **not proven** and must not be assumed.
4. **Slot 11 (`0x1_1774AF10`) exact ring/plane lattice (`proven` algebra / `likely` plane role / `unresolved` LCD scanout identity):** All five observed `0x4_5...` addresses lie on an exact lattice `B0 + k * 0x0120_0080 + p * 0x0010_CC00` (`B0 = 0x4_543D2000`, ring stride `18 MiB + 128 B`, plane delta `0x0010_CC00 = 1,100,800 B = 2560 × 430 = 1280 × 860`). This strongly indicates a 2-plane (Y/UV) semi-planar layout (`+0x08` = Plane 0 / Y, `+0x10` = Plane 1 / UV), but whether Slot 11 drives the active LCD scanout vs. another 3:2 RSZ consumer is `unresolved` until Slot 11's container header (`0x1_1787_1A28`) is read.

---

## 2. Module Identification & Address-Translation Mechanics

### 2.1 Why `s5ii_addr_helpers_8k.dis` Is `[B2B]` Geometry, Not `addrconv` (`proven`)

Literal pool verification in `s5ii_addr_helpers_8k.bin` (8,192 B, base `0x11D40D000`) against `s5ii_iefw_strings.bin` (base `0x11EAF6600`):

| Literal VA (`s5ii_addr_helpers_8k.bin`) | Target VA | Resolved String (`s5ii_iefw_strings.bin`) |
| :--- | :--- | :--- |
| `0x11D40D4A8`, `0x11D40D4D8` | `0x1172D9988` | 32-entry × `0x62`-byte lookup table (`0x11D40D430`, `0x11D40D4B0`) |
| `0x11D40DA00`, `0x11D40ED10` | `0x11786FB38` | `0x2D0`-byte per-slot pipeline container table |
| `0x11D40DA08`, `0x11D40ED18` | `0x10FA6F6B8` | Companion trace/flag table (bit 3 enables debug prints) |
| `0x11D40DA18`, `0x11D40ED28` | `0x11EAF6988` | `"[B2B]"` |
| `0x11D40DA28` | `0x11EAF6990` | `"sdk:%s(%i): %s overlap=%d, post_sum=%d ( CID=%d )\n"` |
| `0x11D40ED38` | `0x11EAF6F28` | `"../camera_element/imgpipe/src/ce_imgpipe_b2b.c"` |
| `0x11D40EDB0` | `0x11EAF71F0` | `"sdk:%s(%i): %s Container information ( usecase_num=%d, CID=%d, unit=%d, bypass=%d )  \n"` |
| `0x11D40EDF8` | `0x11EAF73E8` | `"sdk:%s(%i): %s                  h_byte=(%d, %d, %d, %d)  addr_ofs   =(%d, %d, %d, %d)  \n"` |

- **`0x11D40D430(int16_t id, uint8_t slot)`:** scans up to 32 records (`cmp w2, #0x20` @ `0x11D40D450`, stride `0x62` @ `0x11D40D44C`) at `0x1172D9988`, returning `+0x02`, `+0x22`, or `+0x42` (32-byte fields).
- **`0x11D40D4E0(uint32_t comp_id)`:** classifies `comp_id & 0xF000` (`0x0000 -> 0`, `0x1000 -> 1` or `9`, `0x2000 -> 2` or `10`, `0x3000 -> 3`, `0x4000 -> 4`).
- **`0x11D40D5B0` & `0x11D40DA44..0x11D40EFFC`:** read `slot * 0x2D0` off `0x11786FB38`, inspect linked neighbor slot indices at `+0x5A/+0x5C` (side 0) and `+0x19A/+0x19C` (side 1), and compute strip/overlap pixel & byte offsets (`+0x13C..+0x144` / `+0x27C..+0x284`). No 64-bit bus/VA arithmetic exists in this file.

### 2.2 The Real `iefw:[addrconv]` Engine in `s5ii_tk_kernel_128k.dis` (`proven`)

Source: `s5ii_tk_kernel_128k.dis` (base `0x10F950000`), `s5ii_task_names.bin` (`+0x07A0..+0x0FB0`: `iefw:[addrconv]...`, including `Disp LchID` at `+0x0838/+0x0870` and `fw addr is out of 0x%09lx - 0x%09lx` at `+0x0930`).

- **Registration (`0x10F954610`):** `if (master_id <= 0x5C) ((void **)0x10FABD4B0)[master_id] = fn;`
- **Dispatcher (`0x10F954640`):**
  - Signature: `int addrconv_dispatch(int master_id, uint8_t port, uint64_t fw_addr, uint64_t *hw_addr_out, int dir, int flag, struct comp_info *comp)`
  - Validates `master_id <= 0x5C` (`0x10F95466C`) and `dir <= 2` (`0x10F954674`), calls `((fn_t *)0x10FABD4B0)master_id` at `0x10F95469C`, and optionally calls a post-hook at `*(uint64_t *)0x117D23500` (`0x10F9546A8..0x10F9546D4`).
- **Implemented handler families in `0x10F9520A0..0x10F954608`:**

| Handler VA(s) | Condition (`dir`, `comp`) | Exact Formula (`*hw_addr_out`) | Hardware Side Effects | Source Citation |
| :--- | :--- | :--- | :--- | :--- |
| `0x10F9520A0`, `0x10F954590` | `dir <= 2` | `hw_addr = fw_addr` | None | `s5ii_tk_kernel_128k.dis:0x10F9520A0..0x10F9520B4` |
| `0x10F9520C0`, `0x10F9545B0`, `0x10F9545F0` | `dir <= 2` | `hw_addr = fw_addr & 0xFFFFFFFF` | None | `s5ii_tk_kernel_128k.dis:0x10F9520C0..0x10F9520D8` |
| `0x10F9520E0`, `0x10F9545D0` | `dir <= 2` | `hw_addr = fw_addr + 0x4_0000_0000` | None | `s5ii_tk_kernel_128k.dis:0x10F9520E0..0x10F9520FC` |
| `0x10F952100`, `0x10F952150`, `0x10F9521A0` | `comp == NULL` or `*(comp+0x0C) == 5` -> identity; else `dir == 0` / `<= 1` / `== 1` | `hw_addr = fw_addr` or `fw_addr + 0x4_0000_0000` | None | `s5ii_tk_kernel_128k.dis:0x10F952100..0x10F9521E4` |
| `0x10F9521F0`, `0x10F952630`, `0x10F952AA0`, `0x10F953260`, `0x10F9536A0`, `0x10F953C80`, `0x10F9540B0` | `comp != NULL` and `*(comp+0x0C) != 5` | Adjusts `fw_addr` by `+0x4_0000_0000`, `-0x4_0000_0000`, or `-0x8_0000_0000` depending on `master_id`/`port`/`dir` | Programs **NoC compression bridge at MMIO `0x16640000`** (`+0x08000`, `+0x20000`, `+0x40000`, `+0x48000`) via `0x10F94FE70`/`0x10F94FF80`/`0x10F9501E0`/`0x10F950430` | `s5ii_tk_kernel_128k.dis:0x10F9521F0..0x10F95456C` |

### 2.3 EL1 MMU Page Table (`s5ii_ttbr0_l2_64k.bin`) vs. Physical DRAM Caveat (`proven`)

Decoded from `s5ii_ttbr0_l2_64k.bin` (`TTBR0_EL1 = 0x4_0FBD_0000`, 64 KiB granule, 512 MiB per L2 block, `MAIR_EL1 = 0x0044_00FF`):

| L2 Index | CPU VA Range | Physical Address (PA) Range | Descriptor | Attributes |
| :---: | :--- | :--- | :--- | :--- |
| `8` | `0x1_0000_0000..0x1_1FFF_FFFF` | `0x4_0000_0000..0x4_1FFF_FFFF` | `0x0000000400000721` | Normal Cacheable (`MAIR[0]`, `SH=3`, `AF=1`) |
| `9` | `0x1_2000_0000..0x1_3FFF_FFFF` | `0x4_2000_0000..0x4_3FFF_FFFF` | `0x0000000420000721` | Normal Cacheable (`MAIR[0]`, `SH=3`, `AF=1`) |
| **`10`** | **`0x1_4000_0000..0x1_5FFF_FFFF`** | **`0x4_4000_0000..0x4_5FFF_FFFF`** | **`0x0000000440000721`** | Normal Cacheable (`VA = PA - 0x3_0000_0000`) |
| `32` | `0x4_0000_0000..0x4_1FFF_FFFF` | `0x4_0000_0000..0x4_1FFF_FFFF` | `0x0000000400000729` | Normal Non-Cacheable (`MAIR[2]`, `VA = PA`) |
| `33` | `0x4_2000_0000..0x4_3FFF_FFFF` | `0x4_2000_0000..0x4_3FFF_FFFF` | `0x0000000420000729` | Normal Non-Cacheable (`VA = PA`) |
| **`34`** | **`0x4_4000_0000..0x4_5FFF_FFFF`** | **`0x4_4000_0000..0x4_5FFF_FFFF`** | **`0x0000000440000729`** | Normal Non-Cacheable (`VA = PA`) |
| `35..127` | `0x4_6000_0000..0xF_FFFF_FFFF` | `0x4_6000_0000..0xF_FFFF_FFFF` | `0x0000000460000729..` | Normal Non-Cacheable (48 GiB blanket map) |

**Why CPU VA is NOT yet proven for `0x4_5...`:**
1. `TTBR0_EL1` blanket-maps `PA 0x4_0000_0000..0xF_FFFF_FFFF` in 512 MiB blocks regardless of physical DRAM population or bus firewalling (which is why reading `0x4_4800_0000` crashed despite `L2[34]` being valid).
2. `s5ii_dtb.dts` confirms high LPDDR4 pools exist at `0x4_AC10_0000` (`buf`), `0x4_ACF0_8000` (`audio`), and `0x4_C27E_0000` (`video`, 180 MiB), but does **not** document whether `0x4_543D2000..0x4_58CDEE00` is a direct physical DRAM range or a NoC-remapped compressed bus alias (`PA ± 0x4_0000_0000`, `0x10F9520E0`/`0x10F9521F0`).
3. Neither the `0x10FABD4B0` `master_id` table nor the caller of `0x10F954640` (which enforces the `fw addr is out of 0x%09lx - 0x%09lx` bounds) is in the current dumps.

---

## 3. Slot 11 (`0x1_1774AF10`) Observed `hw_addr` Mapping & Plane Structure

Header observed on Slot 11 (`0x1_1774AF10`): `+0x00 = 0x0504` (width `1284`), `+0x02 = 0x035C` (height `860`), `+0x04 = 0x0A00` (stride `2560`).

### 3.1 Exact Ring-Slot & Plane-Offset Lattice (`proven` algebra)

All five observed `hw_addr` values satisfy `hw_addr = B0 + slot_idx * S_ring + plane_off` with:
- **`B0`:** `0x4_543D2000`
- **`S_ring`:** `0x0120_0080` (`18,874,496 B` = `18 MiB + 128 B`)
- **`plane_off`:** `0x0010_CC00` (`1,100,800 B` = `1280 × 860` = `2560 × 430` = `(stride × height) / 2`)

| Descriptor Field | Observed `hw_addr` | Exact Lattice Decomposition | Plane Role | CPU VA (Cached / Uncached) | Confidence | Source |
| :--- | :--- | :--- | :--- | :--- | :---: | :--- |
| `+0x08` (sample A) | `0x4_543D2000` | `B0 + 0 * 0x0120_0080 + 0x000000` | Ring slot 0, Plane 0 (`likely` Y luma) | `unresolved` *(candidate only if identity PA: `0x1_543D2000` / `0x4_543D2000` — do not dereference)* | `unresolved` | Slot 11 live capture; `s5ii_ttbr0_l2_64k.bin` L2[10]/L2[34]; `s5ii_tk_kernel_128k.dis:0x10F954640` |
| `+0x08` (sample B) | `0x4_555D2080` | `B0 + 1 * 0x0120_0080 + 0x000000` | Ring slot 1, Plane 0 (`likely` Y luma) | `unresolved` | `unresolved` | Same |
| `+0x10` | `0x4_556DEC80` | `B0 + 1 * 0x0120_0080 + 0x10CC00` | Ring slot 1, Plane 1 (`likely` UV chroma, exact `+0x10CC00` from `0x4_555D2080`) | `unresolved` | `unresolved` | Same |
| `+0x90` | `0x4_579D2180` | `B0 + 3 * 0x0120_0080 + 0x000000` | Ring slot 3, Plane 0 (`likely` Y luma) | `unresolved` | `unresolved` | Same |
| `+0x98` | `0x4_58CDEE00` | `B0 + 4 * 0x0120_0080 + 0x10CC00` | Ring slot 4, Plane 1 (`likely` UV chroma) | `unresolved` | `unresolved` | Same |

### 3.2 Plane Format, Rotation & Active LCD Scanout Assessment

- **Y / UV Plane Identification (`likely`):**
  - `+0x08` and `+0x90` sit at `+0x000000` within their ring slots (`Plane 0` / Y luma).
  - `+0x10` and `+0x98` sit at **`+0x0010_CC00`** (`1,100,800 B`) within their ring slots (`Plane 1` / UV chroma).
  - `1,100,800 B` equals `1280 × 860` (8-bit Y at 1280-byte line pitch) and `2560 × 430` (16-bit/interleaved half-height UV at stride `0x0A00 = 2560`). Why `+0x00 = 1284` while `plane_off = 1280 × 860` (or `2560 × 430`)—and whether the format is 8-bit NV12, 10-bit packed, or NoC-compressed YUV—is `unresolved` until Slot 11's `out_format` field is read from container slot 11 (`0x1_1787_1A28`).
- **Why `+0x08` toggled while `+0x10` appeared fixed (`likely`):**
  - `0x4_556DEC80` (`+0x10`) is **exact slot 1 + `0x10CC00`**, pairing directly with `0x4_555D2080` (`+0x08`, slot 1). Two non-exclusive causes fit the observations: (a) `+0x08` and `+0x10` were read in separate USB transfers straddling a frame flip between ring slots 0 and 1, or (b) only `+0x08` was re-read across the 3 consecutive frames while `+0x10` was read on a frame when slot 1 was active. Reading `+0x00..+0xFF` in one 256-byte probe will confirm whether `+0x08/+0x10` and `+0x90/+0x98` are twin sub-descriptors (`0x88`-byte stride) or multiple ring pointers.
- **Is Slot 11 proven to be the active LCD scanout surface? (`unresolved`):**
  - Geometry `1284 × 860` (3:2 aspect) and live frame-to-frame rotation of `+0x08` make Slot 11 a strong live-view candidate, but no dumped code currently connects container slot 11 to the DISP LCD scanout hardware vs. an internal RSZ preview/AF/HDMI stream.
  - **Do not write or dereference any `0x4_5...` address** until the probes in `s5ii_next_probes.md` resolve the `addrconv` handler (`0x10FABD4B0`) and Slot 11's container format/compression flags (`0x1_1787_1A28`).
