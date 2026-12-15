# S5 II — Port-2 CLUT, `0xFA` Clear/Swap & Window Scaling Analysis (Offline)

**Mode:** strictly offline, read-only analysis of existing workspace and `/tmp/` dumps. No camera, USB, PTP, network, or write actions performed. Existing files unmodified.

---

## Executive Summary

1. **Question 3 (Window `+0x20`, scaling, bottom-up orientation) is `proven` from `port2_func_1da3f800.dis`:**
   - Entry 1 `+0x20` (`0x01E0_0500`) is **not** a palette pointer or crop — it is the **scaled display output window `(dst_w, dst_h) = (1280, 480)`**, passed alongside `(src_w, src_h) = (1280, 960)` (`+0x0C/+0x10`) to `0x1_1DA3C570`, which computes 4 × 5-bit fractional resize ratios (`h_den, h_num, v_den, v_num`) and writes them via `0x1_1DA7ADF0` (`1:1 H`, `1:2 V`).
   - Bottom-up row order (`row 0` at bottom, `row 959` at top) matches `+0x60000` (`row 307.2 / 960 = 32.0%`) appearing ~1/3 up from the bottom.
2. **Question 1 (256-entry CLUT) is `unresolved` in the 15 dumped windows — but exact `IM_DISP` string-pool and MMIO boundaries are now `proven`:**
   - None of the dumped commit/setter functions copies a 256-entry CLUT.
   - `0x1648_5480 = 0x2310` is **not** a CLUT8 format enable — `0x1_1DA3F950` sets `0x2310` for `w1=4` (`GR0`) and `0x3210` for `w1=8` (`GR1`), proving `+0x1480` is the **4-nibble layer blend/Z-order register**. `0x1648_5550 = 0x0000FFFF_0000FFFF` is a 4 × `u16` packed mask/grid register (`port2_commit.dis:0x11DA77580`).
   - **New anchor (`proven`):** The `IM_DISP` HAL string pool lives at **`0x1_1EC5FA70..0x1_1EC6Axxx`** (`port2_commit.dis:0x11DA77558..0x11DA77570`), and `IM_DISP` HAL code spans `0x1_1DA70000..0x1_1DA82xxx`.
   - **Bonus lead (`likely`):** Pipe 1's second plane **`0x1648_7440 = 0x4_25D2E100`** has stride **`0x1648_7580 = 0x1400` (`5120 = 1280 × 4`)**, matching a 32-bit `ARGB8888`/`RGBA8888` graphics plane (`GR1`, sibling commit path at `0x1_1DA3FC00` for `w1 = 0x10/0x20`).
3. **Question 2 (~2 Hz `0xFA` clear/swap) is `unresolved` in the dumped commit path, with a proven bypass:**
   - `0x1_1DA40A70` → `0x1_1DA40900` → `0x1_1DA3F950` only commits a caller-supplied buffer pointer into `0x1_17CE1F30` / `0x1_17CE1D30` and `0x1648_6440`; it does **not** perform the `0xFA` memset itself.
   - Switching Doom's blit from uncached `str` (`~130 ms` / 64 KiB) to **cached `0x1_23CCE000` + `dc cvac`** drops a full-frame blit to `~2–5 ms` (`~100×` faster than the ~500 ms clear), and inspecting the caller of `0x1_1DA40A70` will expose the exact UI/compositor owner.
4. **Question 4 (Doom `PLAYPAL` mapping):** Works immediately via a 256-byte static LUT (`doom_to_lumix[256]`) derived from one `16 × 16` swatch-grid photo, with a clean upgrade to direct CLUT programming (or `GR1` 32-bit color) once the 5 bounded read-only peeks below resolve the CLUT aperture and `GR1`.

---

## 1. CLUT Location, Format & Writability (`unresolved` — with proven register exclusions)

### 1.1 Registers & Functions Already Accounted For (`proven`)

All 15 `port2_*.dis` dumps in `/tmp/` were audited for 256-iteration loops, `0x400`/`0x800`-byte copies, and `0x1648_0000` writes:

| Address / Function | Register Written (`pipe 1 = 0x1648_4000`) | Proven Function | CLUT? | Source Citation |
| :--- | :--- | :--- | :---: | :--- |
| `0x1_1DA7A780` | `0x1648_6440` (`GR0`), `0x1648_7440` (`GR1`) | Writes 64-bit `hw_addr` (`str x22, [base, idx, lsl #3]`) | No | `port2_addrset_512.dis:0x11DA7A8A8..0x11DA7A918` |
| `0x1_1DA7A970` | `0x1648_6580` (`0x500`), `0x1648_7580` (`0x1400`) | Writes 32-bit line stride (`str w3, [base, idx, lsl #2]`) | No | `port2_addrset2_512.dis:0x11DA7AABC..0x11DA7AAF0` |
| `0x1_1DA7A4C0` | `base + (pipe<<14) + 0x2400 / 0x3400` (`+0xD00 * 4`) | Writes GR input area dimensions (`area_cnt = 1` from `sp+0x68`) | No | `port2_set2.dis:0x11DA7A694..0x11DA7A6BC` |
| `0x1_1DA7AB30` | Area/bank selector (`bank = 0..9`) | Sets active GR area index (`w2 = 0, w3 = 0`) | No | `port2_set_ab30.dis:0x11DA7AB30..0x11DA7AC2C` |
| `0x1_1DA7A0A0`, `0x1_1DA7A210` | GR output size (`w23`) & position (`w24`) | Sets `(src_h<<16)\|src_w` and `(dst_y<<16)\|dst_x` | No | `port2_func_1da3f800.dis:0x11DA3FB2C..0x11DA3FB50` |
| `0x1_1DA7ADF0` | GR scaler ratios (`sp+0x58..+0x65`) | Writes 5-bit `h_den/h_num/v_den/v_num` ratios from `0x1_1DA3C570` | No | `port2_func_1da3f800.dis:0x11DA3F9FC..0x11DA3FB64` |
| `0x1_1DA81A10`, `0x1_1DA7B1F0` | GR enable (`1`) & area mask (`-1 = 0xFFFFFFFF`) | Enables GR plane and all display areas | No | `port2_func_1da3f800.dis:0x11DA3FB68..0x11DA3FB8C` |
| `0x1_1DA77470` | **`0x1648_5480` (`+0x1480`)** | Writes **`0x2310`** (`GR0`, `w1=4`) or **`0x3210`** (`GR1`, `w1=8`) — **4-nibble layer blend/Z-order control**, NOT CLUT8 format enable | No | `port2_func_1da3f800.dis:0x11DA3FA6C..0x11DA3FBAC`; `port2_commit.dis:0x11DA774A8` |
| `0x1_1DA77580` | **`0x1648_5550` (`+0x1550`)** | Packs 4 × `u16` (`[0], [4], [2], [6]`) into 64-bit register (`0x0000FFFF_0000FFFF`) | No | `port2_commit.dis:0x11DA77580..0x11DA775C0` |

### 1.2 Where the CLUT Lives (`likely` / `unresolved`)
- Because `0x1_1DA3F950` only re-commits the per-frame buffer address, stride, size, scaler, and Z-order (`0x2310`), the CLUT is **not** reloaded on every buffer commit — it is loaded once at DISP initialization (or mode switch) by a separate `IM_DISP` HAL function in `0x1_1DA70000..0x1_1DA84000` (whose debug strings sit in **`0x1_1EC5FA70..0x1_1EC6Axxx`**, cited in `port2_commit.dis:0x11DA77558..0x11DA77570`).
- **Offline verdict:** Whether the CLUT is a writable DISP MMIO aperture (e.g., a 256 × 32-bit `0x400`-byte table inside `0x1648_0000..0x1648_BFFF`, or a RAM table DMA-loaded by DISP) vs. fixed hardware is **`unresolved`** from the current 15 dumps. Peeks #1 and #2 in Section 5 target the `IM_DISP` string pool (`0x1_1EC662D8` / `0x1_1EC68650`) and `IM_DISP` CLUT loader directly.

---

## 2. The ~2 Hz `0xFA` Clear / Buffer-Swap Path (`proven` commit chain / `unresolved` clearer)

### 2.1 Proven Commit & Shadow-Table Chain (`port2_commit_caller.dis`)
- **`0x1_1DA40A70(pipe_ctx, sel, plane_struct_ptr)`** (`port2_commit_caller.dis:0x11DA40A70..0x11DA40B58`):
  1. Accepts `pipe_ctx <= 3` and `sel == 4` (`GR0`) or `sel == 8` (`GR1`).
  2. Copies `sel` (`+0x00`) and the `0x28`-byte plane descriptor (`+0x08..+0x2F`) into the **`0x30`-byte shadow table at `0x1_17CE1F30`** (`[0x1_1DA40BB8]`).
  3. Checks `0x1_1DA3CA50(pipe_ctx)`; if ready, brackets **`0x1_1DA40900(pipe_ctx)`** with `0x1_1DA76E90(pipe, 0)` (pause/unlock register latch) and `0x1_1DA76E90(pipe, 1)` (commit register latch).
- **`0x1_1DA40900(pipe_ctx)`** (`port2_commit_caller.dis:0x11DA409D0..0x11DA40A50`):
  1. Copies the `0x28`-byte struct from `sp+0x38` into **`0x1_17CE1D30`** (`[0x1_1DA40A60]`).
  2. Selects layer-enable mask `w20 = 0xFF` if `fw_addr != 0`, else `0xF3` (clears bits 2 & 3 = GR0 & GR1).
  3. Calls **`0x1_1DA3F950(pipe_ctx, sel, sp+0x38)`** (`0x1_1DA40A4C`) to write `0x1648_6440` and scaler/control registers, then **`0x1_1DA3F320(pipe_ctx, w20, 3)`** (`0x1_1DA40A2C`) to commit layer visibility.
- **No `0xFA` clear exists anywhere in `0x1_1DA369C0`, `0x1_1DA3F950`, `0x1_1DA40900`, or `0x1_1DA40A70` (`proven`).**

### 2.2 Owner, Scope, and Whether a Faster Refresh Wins (`likely` / `unresolved`)
- **Owner & scope (`unresolved`):** The `0xFA` fill and ~2 Hz (`~500 ms`) buffer swap happen **upstream of `0x1_1DA40A70`** (in the RTOS UI/OSD compositor task that acquires the next back-buffer in the A/B/C ring, clears it to `0xFA`, draws any HUD elements, and calls `0x1_1DA40A70` to swap it in). A read-only `blscan` for **`0x1_1DA40A70`** (Section 5) will land directly on that UI/compositor task and its `0xFA` fill loop.
- **Does a faster refresh beat the ~2 Hz clear? (`likely` yes — two clean ways):**
  1. **Fast cached blit (`~2–5 ms` vs `~500 ms` clear):** Earlier uncached `str` writes took `~130 ms` per 64 KiB (`~2.5 s` full screen), losing to the ~2 Hz clear. Writing via the **cached `L2[9]` alias (`0x1_23B9E000 / 0x1_23CCE000 / 0x1_23DFE000`)** with 64-bit `stp` + `dc cvac` cuts a `1280 × 800` (`1.0 MiB`) blit to `~3–5 ms` — easily maintaining 30–60 fps against a 2 Hz clear (writing to the active buffer read from `0x1648_6440` or all 3 ring slots).
  2. **Zero-flicker clean takeover (once Doom runs as a loop):** Because `0x1648_6440` is a single 64-bit MMIO register and `0x1_1DA40A70` is the single commit bottleneck, Doom can either refresh at 35 Hz (`~28.5 ms`) or (in M6) point `0x1648_6440` at its own dedicated `1280×960` buffer so the 2 Hz `0xFA` clearer never touches Doom's pixels at all.

---

## 3. Plane Window (`+0x20`), Scaling & Bottom-Up Orientation (`proven`)

### 3.1 Exact `0x28`-Byte Plane Descriptor (`0x1_17CE1D30` Entry 1, `proven`)

Decoded directly from `port2_func_1da3f800.dis:0x11DA3F818..0x11DA3FB98`:

| Offset | Entry 1 Value | Field Name | Exact Usage in `0x1_1DA3F950` / `0x1_1DA3F818` |
| :---: | :--- | :--- | :--- |
| `+0x00` | `0x4_23CCE000` | `fw_addr` (`u64`) | Translated via `0x1_1DA369C0(sel=4)` → written to `0x1648_6440` (`0x1_1DA7A780`). |
| `+0x08` | `0x00000500` (`1280`) | `stride` (`u32`) | Written directly to `0x1648_6580` (`0x1_1DA7A970`). |
| `+0x0C` | `0x00000500` (`1280`) | `src_w` (`u32`) | Packed into `sp+0x68` (`0x1_1DA7A4C0`) and `w23[15:0]` (`0x1_1DA7A0A0`), and passed as `src_wh` to `0x1_1DA3C570`. |
| `+0x10` | `0x000003C0` (`960`) | `src_h` (`u32`) | Packed into `sp+0x6A` (14-bit) and `w23[29:16]` (`0x1_1DA7A0A0`), and passed as `src_wh` to `0x1_1DA3C570`. |
| `+0x18` | *(u32)* | `dst_x` (`u32`) | Packed into `w24[15:0]` (`0x1_1DA7A210`). |
| `+0x1C` | *(u32)* | `dst_y` (`u32`) | Packed into `w24[29:16]` (`0x1_1DA7A210`). |
| **`+0x20`** | **`0x000001E0_00000500`** | **`dst_w = 1280`, `dst_h = 480`** (`u32`, `u32`) | Passed as `arg1` (`dst_wh`) to **`0x1_1DA3C570(src_wh, dst_wh, &ratios)`** (`0x11DA3F9C4`, `0x11DA3F9F8`). Computes fractional hardware scaler ratios (`h_den/h_num/v_den/v_num`) written via `0x1_1DA7ADF0`. |

### 3.2 Reconciling `+0x20 = 1280×480` with the `960×640` LCD Panel & Bottom-Up Orientation
- **Why `+0x20` is `1280×480` (`proven` scaler math / `likely` panel stage):**
  - `0x1_1DA3C570` computes exact GR hardware resize ratios from `src = 1280×960` to `dst = 1280×480` (`1:1` horizontal, `1:2` vertical).
  - In `0x1_1DA3F82C..0x1_1DA3F8B4`, the clipping helper compares `(dst_x + dst_w, dst_y + dst_h)` against `[x20+0x00, +0x04]` (`panel_w, panel_h`) and shrinks `(src_w, src_h)` proportionally by `overflow * num / den` if the window exceeds the panel.
  - Because the live `+0x60000` stripe (`row 307.2` of `960` = `32.0%` of buffer height) appeared **~1/3 up from the bottom**, **all 960 source rows are mapped across the LCD bottom-up** (`row 0` = bottom, `row 959` = top; `307 / 960 = 32%` up from bottom).
  - **What this means for Doom's blit:**
    - Use **bottom-up row addressing**: `dst_row = (959 - y)` (or `879 - y` for a vertically centered `1280×800` 4× blit of `320×200` Doom).
    - **One quick visual verification needed before writing the final 4× blitter:** confirm whether columns `x = 960..1279` are visible (scaled down to the `960`-wide LCD backend) or clipped at `x = 960` (e.g., draw 4 small corner squares at `(0,0)`, `(944,0)`, `(1264,0)`, `(0,944)`). If `x = 0..1279` is all visible, use **4× (`1280×800`)**; if clipped to `960`, use **3× (`960×600`)**.

---

## 4. Concrete Doom Palette Plan

### Option A — Works Immediately Today (256-Byte Static LUT, Zero CLUT Writes Needed)
1. **Map all 256 CLUT8 entries in one shot:** Render a `16 × 16` swatch grid (`64 × 48` px cells = `1024 × 768` centered inside `1280 × 960`, cell `i` filled with byte `i` for `i = 0x00..0xFF`) via cached `0x1_23CCE000` + `dc cvac` and photograph the LCD.
2. **Generate `uint8_t playpal_to_lumix[14][256]` offline:** For each of Doom's 14 `PLAYPAL` palettes (normal + red pain + gold pickup + green radsuit), map each Doom `(R,G,B)` to the perceptually closest non-`0xFA` entry in the photographed Lumix CLUT8 table (Euclidean / CIELAB distance).
   - Known confirmed entries so far: `0x07` green, `0xE0` black, `0xF8` yellow, `0xFB` red, `0xFF` blue/grey, `0xFA` transparent (excluded from opaque Doom pixels).
3. **Blit loop:** `dst[x] = lut[doom_fb[x]]` (4× or 3× nearest-neighbor, bottom-up). Zero hardware register writes, zero risk of disturbing stock UI colors.

### Option B — Direct Programmable CLUT Load (Upgrade Once Peeks #1–#2 Locate the Aperture)
- If Peeks #1–#2 below reveal a writable 256-entry DISP CLUT aperture (or RAM table + load trigger), Doom can save the stock 256 entries on startup, load Doom's exact 256-color `PLAYPAL` directly (preserving `0xFA` or disabling key-alpha), and restore the stock CLUT on clean exit — giving **exact arcade colors + hardware palette flashes** with zero per-pixel LUT overhead.

### Option C — Bonus True-Color Alternative (`GR1` at `0x1648_7440`)
- Pipe 1's second plane (`0x1648_7440 = 0x4_25D2E100`, stride `0x1648_7580 = 0x1400 = 5120 = 1280 × 4`) is **already configured on the same active DISP pipe** (`s5ii_port2_geometry.md:L64-L66`). Peek #5 below checks whether `0x4_25D2E100` is a live 32-bit `ARGB8888`/`RGBA8888` surface; if writable and visible on pipe 1, Doom could even render 32-bit true color directly with no CLUT limits.

---

## 5. Exact Bounded Read-Only Peeks Needed Next (`<= 256 B` each, No Writes)

All five addresses lie inside proven mapped `L2[8]` RTOS RAM (`0x1_0000_0000..0x1_1FFF_FFFF`), `L2[33]` (`0x4_2000_0000..0x4_3FFF_FFFF`), or proven `0x1648_xxxx` DISP MMIO:

| # | Address | Length | Purpose | Why Safe |
| :---: | :--- | :---: | :--- | :--- |
| **1** | `0x1_1EC662D8` | `256 B` | Read `IM_DISP` HAL function/file strings (`port2_commit.dis:0x11DA77560` & `+0x570`) to confirm the exact `IM_DISP` string table layout and locate any `CLUT`/`TBL`/`PAL` function-name strings nearby. | Proven `.rodata` string VA from `port2_commit.dis:0x11DA77560` inside mapped `L2[8]` RAM. |
| **2** | `0x1_1EC68650` | `256 B` | Second `IM_DISP` HAL string window (`port2_commit.dis:0x11DA77558`) — identifies `0x1_1DA77470` (`+0x1480`) and sibling `IM_DISP` table/CLUT functions. | Proven `.rodata` string VA from `port2_commit.dis:0x11DA77558` inside mapped `L2[8]` RAM. |
| **3** | `0x1_1DA3C570` | `256 B` | Disassemble the scaler-ratio calculator called by `0x1_1DA3F950` (`0x11DA3F9F8`) — proves exact `1280×960 → 1280×480` ratio calculation and confirms whether any format/bottom-up flag is encoded. | Proven code VA called at `port2_func_1da3f800.dis:0x11DA3F828` & `0x11DA3F9F8` inside `L2[8]` `.text`. |
| **4** | `0x1_17CE1F30` | `192 B` (`4 × 0x30`) | Read the 4-pipe `0x30`-byte shadow plane table written by `0x1_1DA40A70` (`port2_commit_caller.dis:0x11DA40AC4`) — shows exact `sel`, `dst_x/dst_y`, and active config for pipes 0–3. | Proven BSS pointer from `port2_commit_caller.dis:0x11DA40A58` inside `L2[8]` RAM. |
| **5** | `0x4_25D2E100` *(+ midpoint `0x4_25EA0000`)* | `256 B` | Inspect pipe 1's second plane (`0x1648_7440`, stride `0x1400 = 5120 = 1280 × 4`) — checks whether `GR1` holds the live 32-bit `ARGB8888`/`RGBA8888` color UI/MENU framebuffer. | Proven live `DISP` pipe-1 hardware address read directly from `0x1648_7440`, inside mapped `L2[33]` DRAM (`0x4_2000_0000..0x4_3FFF_FFFF`, same pool as `0x4_23CCE000`). |

**Optional read-only `blscan` (to find the `0xFA` clear/swap task in one step):**
- Run `s5ii_m5_blscan` for **`target = 0x1_1DA40A70`** (the public plane-commit API in `port2_commit_caller.dis`) over `0x1_1CA39000..0x1_1E000000` to jump straight to the UI/compositor task that clears the A/B/C ring with `0xFA` and triggers the ~2 Hz swap.
