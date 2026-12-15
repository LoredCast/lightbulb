# S5 II — DISP Port 5 Trace Analysis (offline)

Source: `disp_ports_trace.json`, one 1.5 s MENU-open sample after the atomic
addrconv hook install.

## Record

| Field | Value |
|---|---|
| master_id | `0x2E` (DISP) |
| port | `5` |
| calls in 1.5 s | `246` |
| comp pointer | `0x1_18FB9228` (non-NULL) |
| fw_addr | `0x4_51CA3700` |
| hw_addr | `0xDA3DF6E00` |
| total hook calls | `4694` |
| total DISP calls | `260` |
| other ports 0–4, 6–7 | `0` calls |

## Interpretation

- Port 5 is the only active `master=0x2E` port in this window.
- `comp != NULL` means this is the compression/NoC path, not a simple linear
  framebuffer.
- `fw_addr = 0x4_51CA3700` is inside the `0x4_5...` media pool already scanned
  in the UI-diff work.
- `hw_addr = 0xDA3DF6E00` is outside the normal `0x4_...` physical range. It is
  consistent with a NoC compression-bridge remap, not a CPU-readable address.
- The earlier port 2 records were `comp = NULL` and pointed at `0xFA`-filled
  `0x13_0000`-stride buffers; those are blank/disabled layers.
- No uncompressed DISP port with UI-colored data appeared in this sample. The
  visible color menu is therefore not routed through an uncompressed
  `master=0x2E` port in service mode, or it uses a different master/graphics
  path.

## Compression-context peek (read-only)

`0x1_18FB9228` (64 B):

- `+0x00` `0x1_0F969B94` (kernel code pointer)
- `+0x08` `0x1_0000DA`
- `+0x10` `0x1_0F9699DC` (kernel code pointer)
- `+0x18` `0x1_18FB9250` (self/list pointer)
- `+0x20` `0x1`
- `+0x28` `0x00000000802A0100`
- `+0x30` `0x1_0F95A788` (kernel code pointer)
- **`+0xC` mode = `0`, not `5`**

So the addrconv compression-bridge bypass (`mode == 5`) is **not** active.
Port 5 is a compressed/NoC-remapped layer. The context itself is a generic
kernel object/list with code pointers, not a simple plane config, so the exact
NoC formula still requires the bridge MMIO state.

## What remains unproven

- The exact `hw_addr` NoC formula (bridge MMIO state at `0x1664_0000` not read).
- Whether port 5 is the live-view video layer, an OSD plane, or a recording
  path.
- Whether the visible UI color plane exists on another master/port.

## Recommendation

Do not resume hook writes. If the port-5 mapping needs closure, a single 64-byte
read-only peek at `0x1_18FB9228` (no hook) would expose the compression mode and
NoC fields. Otherwise, pivot to the USB framebuffer mirror / M5 SD I/O path; the
native LCD color plane is not proven.
