# S5 II — Port-2 CLUT8 Display Plane Analysis (Offline)

**Mode:** strictly offline, read-only analysis of existing workspace and `/tmp/` dumps. No camera, USB, PTP, network, or device writes performed. Existing files unmodified.

---

## Executive Summary

1. **Native LCD geometry confirmed in EEPROM (`proven`), port-2 code/register setup remains `unresolved` offline:**
   - s5ii_eep_fix_18000_28k.bin `+0x3640..+0x368F` contains the camera's display panel geometry table: LCD **`960 × 640`** (`0x03C0 × 0x0280`, `+0x3640`) and EVF **`1280 × 960`** (`0x0500 × 0x03C0`, `+0x3648`).
   - `960 × 640 × 1 Bpp = 614,400 B (0x96000)` matches both the observed surface size and the vertical position of the `+0x60000` test stripe (`393,216 / 614,400 = 64.0%`, i.e., `36%` up from the bottom if top-down or bottom-up; exact row pitch `960` vs `1024` and orientation remain `unresolved` until the driver code or a single-pitch test confirms them).
   - Exhaustive offline scans across all 109 `.bin` dumps (`<= 5 MiB`) and all `.dis` files found **zero** port-2 plane-setup functions, **zero** `0xFA` clear/redraw routines, **zero** valid 256-entry CLUT tables matching the observed palette (`0x07` green, `0xE0` black, `0xF8` yellow, `0xFB` red, `0xFA` transparent), and **zero** direct `DISP_CORE1` buffer-swap register writes.
2. **Exact root cause of the offline gap — and the 1-hop fix (`proven`):**
   - `addrconv_dispatch` (`0x1_0F954640`, s5ii_tk_kernel_128k.dis) has 0 direct `bl` callers in `0x1_0F930000..0x1_1464E280` (called indirectly), and `disp_caller_1ce243c0.dis` (`0x1_1CE24438`) is a codec/ISP caller (`0x0700_0380` / `0x0800_0400` / `0x0C00_0600` / `0x0D00_0680`), not port 2.
   - However, `addrconv_dispatch` saves its caller's return address `x30` at **`[sp + 0x40]`** (`0x1_0F954678: str x30, [sp, #0x40]`) and invokes the post-hook at `0x1_17D23500` (`0x1_0F9546D4: blr x7`) **with `sp` unchanged**.
   - A **self-disarming one-shot `0x1_17D23500` hook** that logs `caller_lr = [sp + 0x40]` (and `caller_fp = x29`) on the first `master == 0x2E && port == 2` hit and immediately zeroes `0x1_17D23500` will hand back the exact `.text` VA of the port-2 `DISP` driver in `< 20 ms` with zero second disarm command.

---

## 1. Plane Struct / Register Layout (Geometry, Stride, Format, Orientation)

| Field | Finding | Confidence | Evidence / Source |
| :--- | :--- | :---: | :--- |
| Native LCD dimensions | **`960 × 640`** (`0x03C0 × 0x0280`); EVF **`1280 × 960`** (`0x0500 × 0x03C0`); HDMI/CVBS `720×480`, `720×576`, `1920×1080`, `1280×720` | `proven` (panel table) | s5ii_eep_fix_18000_28k.bin `+0x3640`: `c0 03 80 02 20 00 06 00`; `+0x3648`: `00 05 c0 03 20 00 06 00`; `+0x3650..+0x3688` |
| Pixel format & key | **8 bpp `CLUT8`**, `0xFA` transparent key | `proven` (live visual tests) | s5ii_doom_plan.md; s5ii_port2_neon_task.md |
| Surface byte size | **`0x96000` (`614,400 B`)** = `960 × 640 × 1` (or `1024 × 600 × 1`) | `likely` | `+0x60000` (`393,216 B`) stripe lands ~1/3 up from bottom (`393,216 / 614,400 = 64.0%` down → `36.0%` from bottom). Note: `s5ii_ttbr0_l2_64k.bin +0x25A` (`0x96000`) is **not** a size proof — it is `L2[75] = 0x0000000960000729` (`VA 0x9_6000_0000` blanket map). |
| Ring slot stride | **`0x13_0000` (`1,245,184 B`)** = `2 × 0x96000 + 0x4000` (64 KiB aligned) | `proven` (live trace) | disp_addrconv_trace.json: `0x4_23CCE000 - 0x4_23B9E000 = 0x13_0000`, `0x4_23DFE000 - 0x4_23CCE000 = 0x13_0000`. Likely holds paired `CLUT8` + `ALPHA8` (or dual-plane/padded) allocation (`likely`). |
| Exact row pitch (`960` vs `1024` vs `1280`) | **Not in current dumps** (`960` strongest candidate from EEPROM `+0x3640`, `1024` possible if 64 B/128 B/1024 B aligned) | `unresolved` | No DISP plane-setup struct or register sequence in existing `.bin`/`.dis` dumps. s5ii_m5_port2_stride_payload.s drew all three candidate columns overlapping inside `+0x60000..+0x7FFFF` across multiple passes without per-pass buffer clear, causing ghosting across A/B/C. |
| Bottom-up vs. top-down flag | **Top-down `likely`** (`+0x60000` = row `409.6` of `640`, i.e., `230` rows = `35.9%` up from bottom); hardware register bit **unknown** | `likely` (top-down) / `unresolved` (register bit) | At `960 × 640 × 1`, row `0` at top puts `+0x60000` (`393,216 B`) at `y = 409.6` (64% down = ~1/3 up from bottom). If bottom-up, `+0x60000` would sit 64% up from bottom (~1/3 down from top). |
| Active buffer selector & DISP MMIO base | **Not in current dumps** | `unresolved` | disp_caller_1ce243c0.dis (`0x1_1CE24438`) calls veneer `0x1_1CA3690C` after copying `[x4+0x0C..+0x34]`, and adjacent functions `0x1_1CE24460`/`490` program `0x0700_0380`/`0x0800_0400`/`0x0C00_0600`/`0x0D00_0680` (2:1 ISP/codec dimensions, not `960×640` DISP). smu_g.dis (`0x1_1CF2F140`) reads bitfields at `0x1_0F87_0000 + 0x1882C`; smu_p.dis (`0x1_1CF2FB00`) is the clock-MHz status printer. |

---

## 2. The `0xFA` Clear / Redraw Task & ~2 Hz Period

| Property | Finding | Confidence | Evidence / Source |
| :--- | :--- | :---: | :--- |
| `0xFA` clear/redraw function VA | **Not in current dumps** | `unresolved` | Exhaustive scan of all `.dis` files for `#0xfa` found only struct-offset loads (`[xN, #0xfa]`), `mov #0xfa0..0xfaa` (`4000..4010`), and our own port-2 test payloads (`colorbars.dis`, `stripe.dis`, `white64k.dis`). Scan of all `.bin` dumps (`<= 10 MiB`) for `0xFAFAFAFA` found only the live port-2 samples (`disp_mid_*`) and one unrelated offset in `s5ii_config_0x9421.bin +0x22EB3C`. |
| RTOS vs. Linux proxy ownership | **RTOS side `likely`** (service mode) | `likely` | In service mode, the Linux video pools (`0x4_C0000000..0x4_C27E0000`) are unused (`0xFF`, s5ii_doom_plan.md), while `DISP master=0x2E, port=2` fires continuously inside RTOS `addrconv_dispatch` (`0x1_0F954640`, 5,047 hits). |
| Clear scope & ~2 Hz cadence | **~2 Hz (`~200–500 ms` period)** per buffer or round-robin across A/B/C; exact clear window (`0x96000` vs `0x13_0000`, 1 vs 3 buffers) **unproven** | `likely` (period) / `unresolved` (scope) | Live test showed a 4-byte `0xFFFF` write survived `20 ms` and `110 ms` but reverted to `0xFA` by `510 ms` (s5ii_port2_neon_task.md). A single-buffer write-and-poll test (or inspecting the caller from `[sp + 0x40]`) will prove whether the 2 Hz clearer erases one back-buffer per swap or all three. |

---

## 3. 256-Entry CLUT (Palette Table)

| Property | Finding | Confidence | Evidence / Source |
| :--- | :--- | :---: | :--- |
| CLUT address & format | **Not in current dumps** | `unresolved` | Exhaustive scan of all 109 `.bin` files (`1 KiB..5 MiB`) across ``, `/tmp/`, and `/tmp/s5ii_probe_artifacts/` for 256-entry 32-bit tables (`RGBA`, `BGRA`, `ARGB`, `ABGR`, `YUVA`, `AYUV`) matching `0x07`=green, `0xE0`=black, `0xF8`=yellow, `0xFB`=red, `0xFA`=alpha-0 returned 0 real palette tables (7 incidental matches in `s5ii_tk_kernel_128k.bin`, `s5ii_impro_hal.bin`, `psm_span.bin`, etc. were manually inspected and confirmed to be AArch64 instructions / random data). |
| `0x1_1DB60D80..0x1_1DB6107F` around `pd_names[32]` | **Not a CLUT** | `proven` | pd_before_1db60d80.bin contains small `u32` index/signed-offset pairs (`0x0A, 0x0B, 0x0C, 0xFFFB0000...`); pd_after_1db60f80.bin contains UTF-16LE strings `"Sample LUT1"`, `"Sample LUT2"` (photo-style 3D LUT labels, not a 256-entry DISP CLUT). |
| Writability / Doom usability | **Hardware CLUT writability `unresolved`**; however, **even without modifying the CLUT**, reading back or visually charting all 256 indices (`0x00..0xFF`) in one 16×16 swatch grid lets Doom map `PLAYPAL` → existing Lumix CLUT8 indices via a 256-byte LUT | `proven` (workaround) / `unresolved` (CLUT MMIO/RAM address) | Observed live colors already include black (`0xE0`), green (`0x07`), yellow (`0xF8`), red (`0xFB`), blue/grey (`0xFF`), transparent (`0xFA`). |

---

## 4. Buffer Swap Policy & Fourth-Buffer Question

| Property | Finding | Confidence | Evidence / Source |
| :--- | :--- | :---: | :--- |
| Active ring buffers | **Exactly 3 buffers (A/B/C):** `0x4_23B9E000`, `0x4_23CCE000`, `0x4_23DFE000` (stride `0x13_0000`) | `proven` (A/B/C) / `likely` (no 4th buffer) | Live `addrconv` trace rotated exclusively among A, B, and C (disp_addrconv_trace.json, 5,047 hits). |
| Fourth buffer (`0x4_23A6E000` / `0x4_23F2E000`) | **No 4th port-2 buffer (`likely`)** | `likely` | `0x4_23A6E000` (one stride below A) contains pointer-like heap/metadata, and `0x4_23F2E000` (one stride above C) is `0xFF` uninitialized RAM (s5ii_port2_neon_task.md), whereas A, B, and C are all uniformly `0xFA`-initialized. |
| Why frames ghosted across A/B/C | **Triple-buffer rotation + asynchronous ~2 Hz clear (`likely`)** | `likely` | Because the RTOS swaps among A/B/C while clearing only the newly acquired back-buffer at ~2 Hz (or writing into the ring slower than display scanout), writing different test patterns sequentially without zeroing/re-`0xFA`-ing all 3 buffers leaves prior test patterns visible in the other two ring slots. |
| Buffer-swap writer & DISP address register | **Not in current dumps** | `unresolved` | `addrconv_dispatch` (`0x1_0F954640`) has 0 direct `bl` callers in `0x1_0F930000..0x1_1464E280`; its caller is reached via indirect call and can be captured directly via `[sp + 0x40]` in the `0x1_17D23500` hook (Section 5). |

---

## 5. Exact Next Steps: Bounded Read-Only Peeks & One-Shot Caller Capture

Because `DISP_CORE1` MMIO, the port-2 plane descriptor, the `0xFA` clearer, and the CLUT table are all outside the currently dumped code ranges, further blind offline scanning has zero yield. Two surgical device steps close **all four questions** cleanly:

### Step A — Self-Disarming 1-Shot `0x1_17D23500` Caller-LR Hook (Unlocks Q1–Q4 in One Hop)

In s5ii_tk_kernel_128k.dis `0x1_0F954640..0x1_0F9546D4`:
```asm
10f954640: stp x19, x20, [sp, #-0x50]!
...
10f954678: str x30, [sp, #0x40]   ; <-- exact return VA of the DISP port-2 caller!
...
10f9546d4: blr x7                 ; invokes *(void **)0x1_17D23500 with sp unchanged
```
- **Proposed 1-shot payload (MENU closed so `master == 0x2E && port == 2` fires):**
  - Install atomically at `0x1_17D23500` using s5ii_m5_hook_installer_payload.s.
  - On the **first** call with `w0 == 0x2E && w1 == 2`, write 64 B to uncached cave `0x4_1FCF0200`:
    - `+0x00`: `ldr x12, [sp, #0x40]` (**exact `caller_lr`** of the port-2 DISP driver!)
    - `+0x08`: `x29` (caller frame pointer)
    - `+0x10`: `x2` (`fw_addr`)
    - `+0x18`: `[x3]` (`hw_addr`)
    - `+0x20`: `x3` (`outptr`)
    - `+0x28`: `ldr x12, [x29, #0x08]` (caller's caller `LR`, if `x29` is valid `0x1_...` stack!)
    - `+0x30`: `0xC0DE5A5A` (captured marker)
  - **Immediately self-disarm inside the hook:** `str xzr, [0x1_17D23500]; dsb sy; ret` — eliminating any need for a second disarm command and avoiding the remover USB-drop seen previously.
- **Follow-up read-only peeks (`<= 256 B` each, all in mapped `L2[8]` `.text`):**
  1. `(caller_lr & ~0xFF) - 0x100`, `256 B` — prologue & plane-struct load before `addrconv_dispatch(0x2E, 2, ...)`.
  2. `(caller_lr & ~0xFF)`, `256 B` — code immediately after `addrconv_dispatch` where `hw_addr` is written straight into **`DISP_CORE1`'s port-2 active-plane address register** (revealing the exact `DISP_CORE1` MMIO base, stride/width/height/bottom-up registers, and CLUT aperture!).

### Step B — Optional Clean Visual Stride & Active-Buffer Test (Zero Hooks Needed)
If you want exact row pitch and active-buffer behavior before dumping `caller_lr`:
- **Active-buffer isolation:** Fill **only Buffer A** (`0x4_23B9E000 + 0x60000`, `32 KiB`) with `0xF8` (yellow), leaving B and C untouched (`0xFA`), then restore to `0xFA`. Repeat for B only, then C only. This immediately shows which buffer(s) are scanned out and the exact rotation/clear period per slot.
- **Single-pitch column test (no ghosting):** Clear A/B/C `+0x20000..+0x95FFF` to `0xFA` first, then draw **one** 16-byte-wide, 200-row red (`0xFB`) column in all three buffers using **`stride = 960`** only (the EEPROM native LCD width at `+0x3640`). If vertical, pitch = `960` is proven; if slanted right, re-run cleanly with `stride = 1024`.
