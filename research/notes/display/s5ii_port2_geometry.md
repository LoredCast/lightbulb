# S5 II — Port-2 CLUT8 Geometry Solved (Live Capture)

**Mode:** live read-only capture + one self-disarming hook. No persistent changes.
Camera left clean: handler `0xAA0003E4`, cave zero, hook slot zero.

## 1. One-shot caller capture

Self-disarming hook at `0x1_17D23500` (nullable function pointer; dispatcher
`0x10F9546B0: cbz x1` skips when zero). Captured on the first
`master == 0x2E && port == 2` addrconv call:

| Field | Value |
|---|---|
| `caller_lr` | `0x1_1DA36A4C` |
| `fw_addr` | `0x4_23CCE000` (buffer B) |
| `hw_addr` | `0x4_23CCE000` (identity for this call) |
| `outptr` | `0x1_18FB95A8` |
| `master/port` | `0x2E / 0x2` |
| marker | `0xC0DE5A5A` |

`0x1_1DA369C0` is a generic plane wrapper. It looks up a per-plane table,
calls addrconv with `master=0x2E` and the table’s port, and writes
`hw_addr` to `*out`.

## 2. Plane commit path

- BL scan callers of `0x1_1DA369C0`: `0x1_1DA3FAB4` (selector 4) and
  `0x1_1DA3FD8C` (variable).
- Selector **4** is the port-2 path: `0x1_1DA3F950` is the plane commit
  function; it calls the wrapper with `w1=4`, and the wrapper table maps it
  to addrconv **port 2**.
- Caller of the commit: `0x1_1DA40A4C`, with the plane struct at `sp+0x38`.
- The struct is copied into the global plane table at **`0x1_17CE1D30`**,
  0x28-byte entries.

## 3. Plane table entry (live buffer B)

Entry 1 (`0x1_17CE1D30 + 0x28`):

| Offset | Value | Meaning |
|---|---|---|
| `+0x00` | `0x4_23CCE000` | buffer address (B) |
| `+0x08` low | `0x00000500` | stride/width **1280** |
| `+0x0c` | `0x0500` | width **1280** |
| `+0x10` | `0x03C0` | height **960** |
| `+0x20` | `0x000001E0_00000500` | 1280×480 window field |

Entry 0 (`+0x00`, buffer C `0x4_23DFE000`): 720×480 with a 960×640 window,
consistent with the live-view plane.

**Conclusion:** port 2 is a **1280×960, 8bpp CLUT8 plane, stride 1280,
bottom-up**. `1280×960 = 1,228,800 B`; the `0x13_0000` ring slot is
1,228,800 + 16 KiB. This matches the green stride-1280 column result and the
`+0x60000` band ~1/3 up from the bottom (32% of 960 rows, bottom-up).

## 4. DISP MMIO (pipe 1)

Base: **`0x1648_0000`**, pipe stride `0x4000` (pipe index `<<14`).
Pipe 1 = `0x1648_4000`.

| Register | Address | Value |
|---|---|---|
| plane address 0 | `0x16486440` | `0x4_23CCE000` (B) |
| plane address 1 | `0x16487440` | `0x4_25D2E100` |
| stride/format | `0x16486580` | `0x00000500` (1280) |
| second stride/format | `0x16487580` | `0x00001400` (5120 = 4×1280) |
| final control | `0x16485480` | `0x00002310` |
| descriptor | `0x16485550` | `0x0000FFFF_0000FFFF` (default) |

Address setter `0x1_1DA7A780` writes the 64-bit `hw_addr` to
`base + (pipe<<14) + 0x2440/0x3440`; final commit `0x1_1DA77470` writes
control to `+0x1480`; `0x1_1DA77580` writes a 64-bit descriptor to `+0x1550`.
Pipe 1 is the only pipe with a nonzero plane address; pipe 0 is idle.

## 5. Remaining display questions

1. **256-entry CLUT table/aperture:** not in the dumps. It is either a DISP
   register aperture in the pipe-1 window or a RAM table loaded by the format
   path. A 16×16 swatch grid (16×16-pixel cells, indices `0x00..0xFF`) at
   `+0x60000` is the clean visual map; a photo resolves the palette.
2. **~2 Hz `0xFA` clear/swap:** the plane is cleared/redrawn about every
   0.5 s. For a persistent Doom frame we need to refresh faster than the
   clear or find the compositor’s clear task.
3. **Blit orientation/speed:** bottom-up rows; `stride 1280`; a 320×200 frame
   scaled 4× is 1280×800. 32-bit stores to the uncached alias are ~0.13 s per
   64 KiB; wider stores or the cached alias + `dc cvac` are the next speed
   experiment.

## 6. Doom implication

- Native resolution: **1280×960 CLUT8**, stride 1280, bottom-up.
- Doom `320×200` frame → 4× nearest-neighbor `1280×800`, centered vertically
  (80 rows top/bottom), or 3× `960×600` for the 960×640 LCD panel.
- One byte per pixel; map Doom’s `PLAYPAL` to the camera’s CLUT8 indices with a
  256-byte LUT once the palette is mapped.
- No YComp/NoC compression on this plane (`comp=NULL`).
