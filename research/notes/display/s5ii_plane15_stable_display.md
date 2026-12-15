# S5 II — Stable Display on Plane 0x15 (FW 3.7)

Offline analysis, 2026-12-12. Sources:
- `dumps/disasm_full_2026-12-06/app_dense.dis`: the app image, base VA `0x1_1CA3_9000`.
- `dumps/disasm_full_2026-12-06/rtdump.elf`: a RAM dump taken while Lightbulb OS was showing its UI.

The code is in `s5ii_os/kernel/kern_disp_plane.c`.

## The problem

Lightbulb draws its 720x480 CLUT8 picture into the three stock Port-2 GR0 buffers (`0x1_23B9_E000`, stride `0x130000`). The firmware writes the same buffers: a ~2 Hz clear to `0xFA`, AF boxes and other OSD. Lightbulb then repairs what was overwritten, in `kern_disp_anti_clear_*`.

So two writers take turns on the scanned-out buffer, and every repair happens after the damage has been on screen. Repairing faster makes the flashes shorter but cannot remove them. The flicker stops only when there is one writer.

## What is on screen (RAM dump)

| What | Value | Meaning |
| :--- | :--- | :--- |
| Pipe 0 GR0 committed (`0x1_17CE_1D30`) | addr `0x4_23DF_E000`, pitch `0x500`, src 720x480, dst 960x640 | Port-2 buffer C, by its physical address (VA + `0x3_0000_0000`). GR0 is scaled 4:3 to the LCD. |
| Pipes 1..3 committed | all zero | The LCD is display/pipe 0. |
| Requested layer mask, pipe 0 (`0x1_17CE_18C0`) | `0x07` | Video 0, video 1 and GR0 are on. |
| Plane descriptor table (`0x1_15CF_28E0`), disp 0 entry 0 | plane 6, `0x4_2587_E100`, pitch `0x1400`, 960x640 | The table holds physical addresses. |
| Same table, disp 0 entry 1 | zero | Plane 0x15 was never set since boot. |
| Layer votes (`0x1_15CF_2870`), disp 0 | `bf bd ff bf ff ff ff ff ff fb ff ff ff ff ff ff fb ff fb ff` | Slots 9, 16 and 18 keep the GR2 bit off. |
| Port-2 CLUT (`0x1_1E8A_0640`) | `[1] = 0xFF010101`, `[2] = 0xFFFFFFFF`, `[3] = 0xFFCE2D25`, `[0xFA] = 0` | Each entry is already a little-endian `0xAARRGGBB` word. |

## The layer vote table

`0x11CE2F6C0(disp, slot, vote, cb)` sets one vote byte (4 displays x 20 slots) and ANDs the 20 slots. When the result changes, `0x11CE2F270` turns it into a layer mask and calls `set_mask` (`0x11DA3ED30`). The bit mapping, from the `tst/csel` chain at `0x11CE2F2B4..0x11CE2F300`:

| Vote bit | Mask bit | Layer |
| :---: | :---: | :--- |
| 0 | `0x04` | GR0 (Port-2 OSD) |
| 1 | `0x08` | plane-6 layer; dropped when bit 0 is also set |
| 2 | `0x20` | GR2 = plane 0x15 |
| 3 | `0x10` | GR1 |
| 4 | `0x01` | video |
| 5 | `0x02` | video |

`0x11CE2F710(disp, slot, u8 *out)` reads one vote. For slot `0x15` it returns the AND of all 20 slots; any other slot above `0x13` returns rc 2.

Slots that matter for GR2:
- **Slots 16 and 18** start at `0xFB` (`0x11CE2F360`: `w4 = -5`), which means GR2 is off.
- **Slot 16** is written only by the graphics-layer mode switch `0x11CE30C80` (see below). It sets `0xBA | 4` in mode 1 (GR2 on, GR0 off) and `0xBA | 1` in mode 0.
- **Slot 18** is raised to `0xFF` by the set-descriptor apply step (`0x11CE306D8`) whenever plane 0x15 is set.
- **Slot 9** is the stock GR2 owner. It has many writers: the show and hide routines below, and constants such as `0x8B`, `0x80`, `0x30`, `0x00` and `0xB0` from the UI code in `0x11EE8xxxx` and `0x11F050xxx`.
- **Slots 10 and 19** have no FW 3.7 caller. Lightbulb's hide-GR1 vote already lives in slot 19.

## The plane 0x15 interface

**Set descriptor: `0x11CE30720(desc*, cb)`**
- Descriptor (0x28 bytes): `+0` disp, `+4` plane, `+8` address (physical form), `+0x10` pitch, `+0x14/+0x18` x/y, `+0x1C/+0x20` w/h, `+0x24` flag.
- It copies the descriptor into the table at `0x1_15CF_28E0`. Entry `[disp][0]` is for plane 6 and `[disp][1]` for any other plane.
- It then applies the descriptor (`0x11CE303E0` → low level `0x11DA40CF0`, plane `0x15` → `0x20`).
- With `cb = 0` it runs synchronously and returns 0.
- On disp 0 the source size equals the descriptor size, so there is no scaling.

**Set address (flip): `0x11CE309D0(disp, plane, addr, pitch, cb)`**
- With `cb = 0` it is synchronous.
- It calls low-level `0x11DA411A0` and updates the table entry's address and pitch.

**Stock "show image on plane 0x15": `0x11F053C90`**
- If `0x11F053C70()` (output == 1) is true, it uses disp 1 at 1280x960. Otherwise it uses disp 0 at 960x640.
- The address comes through `0x11D1E89A0`, and the descriptor is `{disp, 0x15, addr, pitch, 0, 0, w, h, flag}`.
- It then sets slot 9 `|= 4` and calls `0x11CE30720(desc, 0)`.

**Stock "hide plane 0x15": `0x11F051140`**
- It gets slot 9 and clears bit 2. At `0x11F051174` it does `mov w2, w19` (`0x2A1303E2`), then sets slot 9.

**Format**
- The stock screenshot code reads the plane 0x15 image at 4 bytes per pixel (row bytes = width << 2 at `0x11EE5E0A8`), bytes B,G,R,A.
- So the plane is 32 bits per pixel. On the camera (2026-12-12), CLUT words written as they are showed red and blue swapped. So in mode 1 the layer reads each word as `0xAABBGGRR`, and Lightbulb swaps R and B when it converts the palette.
- Alpha: CLUT alpha as it is is correct (`0xFF` = opaque). Opaque menus over live view showed correctly, and inverted alpha made them transparent.

**The stock display-state routine**
- The routine around `0x11EF38680` runs several times a second while Lightbulb is up.
- It reads slot 9 of disp 0 or 1 (`0x11EF3867C`) and works out the value it wants: `0xFB` at `0x11EF387EC` and at `0x11EF38A14`, or `0xCB` at `0x11EF387B8`. Both values have the plane 0x15 bit clear.
- When slot 9 differs from that value, it writes the value at `0x11EF386F8`, after `mov w2, w19` at `0x11EF386EC`.
- First camera test, 2026-12-12 (log LBLOG8/9):
  - The plane came up and flipped 4..7 frames.
  - Then slot 9 went back to `0xFB` every 50..200 ms.
  - After more than 6 repairs in a second, Lightbulb let go on purpose (reason 8). No other slot ever blocked the plane, and the descriptor check never tripped.

**One graphics layer per pipe: the mode switch**
- Second camera test, 2026-12-12 (LBLOG0..3):
  - The plane stayed on with no vote fights, and mask `0x23` was accepted.
  - Nothing of it showed. Live view showed through, or black with the video layers voted off, whether or not alpha was inverted.
- Cause: the hardware has one graphics layer per pipe. The mask apply step (`0x11DA3F10C`) gives it a source by a per-pipe mode (`0x11DA3BEF0`, table `0x117CE0CB8`):
  - Mode 0: the graphics layer is on when layer `0x04` or `0x08` is; layer `0x20` is ignored.
  - Mode 1: the graphics layer is on when layer `0x20` is.
- The low-level switch (`0x11DA3BDF0`, display task cmd 6) also sets the layer format through `0x11DA35C20`: 7 in mode 0 (CLUT8), 0 in mode 1 (ARGB8888). It then re-applies the stored descriptors of layers `0x10` and `0x20`.
- The LCD runs in mode 0 (RAM dump: `0x117CE0CB8` = 0 for every pipe), so hiding GR0 switched the graphics layer off.
- The stock switch is `0x11CE30C80(disp, mode)`, the function noted above as the "output switch". Stock calls it for the LCD with `(0, 1)` at `0x11F052710` and `(0, 0)` at `0x11F051B80`. It:
  1. votes slots 16/17/18 to `0xBA/0xBE/0xBB`;
  2. queues the switch with a completion callback and waits on an event flag (3 s timeout; `0x11D3B3A40` asserts are no-ops);
  3. sets slot 16 to `0xBE` (mode 1) or `0xBB` (mode 0).
- Slot 17 stays `0xBE` (GR0 off) until a GR0 descriptor apply (`0x11CE30248`) raises it.

## Design (implemented, off by default)

**1. Memory**
- The frame pool shrinks from 76 to 71 MiB, so it now ends at `0x1_CD46_0000`.
- `0x1_CD46_0000 .. 0x1_CDBE_0000` (7.5 MiB) holds three 960x640x4 buffers (`0x258000` each).
- The own-GR0 experiment uses the start of the same region. The two modes refuse to run together.
- The region is in the linear video ring, so the physical address is VA + `0x3_0000_0000`, and that is the form given to the firmware.

**2. Start (OSAL context)**
1. Check every function signature, and the descriptor, vote and mode table literals, against FW 3.7.
2. Refuse when the output is 1 (EVF/HDMI path, 1280x960).
3. Save slots 9, 16, 17, 18 and 19. Refuse when the LCD's graphics layer is not in mode 0.
4. Patch both stock slot 9 writes that clear the plane bit: `mov w2, w19` → `orr w2, w19, #4` (`0x321E0262`) at `0x11F051174` (the hide routine) and at `0x11EF386EC` (the display-state routine). Before patching, check that each site still holds the stock word and is followed by `mov w1, #9`.
5. Switch the LCD's graphics layer to mode 1 with `0x11CE30C80(0, 1)` and check the mode table. This blocks for a frame or two, so it runs in OSAL context, which may sleep.
6. Set the descriptor `{0, 0x15, buf0, 3840, 0, 0, 960, 640, 0}`, and check that the table entry now holds it. Its apply step raises slot 18 from the switch's `0xBB`.
7. Set bit 2 in slots 9, 16 and 18 where it is missing.
8. Last, set slot 19 to `(0xF3 or 0xFF) & ~3 | 4`: `0xF4` with the camera HUD hidden, `0xFC` with it shown. The video bits are left alone, so alpha-0 pixels can still show live view.
9. Read the AND back. Bits 0..2 must be `100`. If they are not, log the slot that blocks GR2, undo, and refuse.

**3. Frames (shell task)**
- The changed source rows are converted through the live CLUT and scaled 4:3. A fixed-phase linear filter samples at 0, 0.75, 1.5 and 2.25, in both directions, with integer per-lane arithmetic.
- The result goes into a buffer that is neither on screen nor in flight and has been off screen for at least 40 ms (more than 2 frames at 60 Hz). That buffer is cleaned to memory and posted.
- The OSAL side claims the posted index (compare-and-swap to an in-flight marker) and calls set-address. It then records which buffer left the screen and when.
- A posted buffer that has not been shown yet can be taken back and redrawn.
- Each buffer keeps its own list of rows it still lacks.
- While the plane is on, GR0 is not written and the anti-clear repair does nothing.

**4. Check (every 16 ms, OSAL context)**
- The table entry must still name plane 0x15 and the buffer on screen.
  - If the firmware has put its own image there, Lightbulb lets go and does not fight.
- The vote AND and slot 19 must still match.
  - Changed votes are put back up to 6 times per second.
  - After that, Lightbulb lets go.

**5. Let go / stop**
1. Before GR0 is shown again, the shell repaints all three Port-2 buffers from the back buffer.
2. Then the OSAL side sets slot 19 back to the hide-GR1 value. This shows GR0 and hides GR2 in one update.
3. It restores the GR2 bit of slot 9, puts both patched words back, switches the graphics layer back with `0x11CE30C80(0, 0)`, and restores slots 16/17/18 to their values from before the start (otherwise slot 17 = `0xBE` would keep GR0 hidden).

Exit and switching the setting off release the plane. For camera passthrough, Lightbulb hands GR0 a transparent frame before releasing the plane and restores the camera HUD.

**6. AF-ON return (pending camera verification)**

In LBLOG5 on 2026-12-12, the LCD ran for about 120 s (1,359 flips and zero vote repairs). After the first hide, the mask returned to 0x7. All six subsequent returns stayed on shared GR0 because the toggle discarded the plane request. The user saw changed parts of the menu briefly over live view.

In the later 706032-byte session in LBLOG8, all six returns used shared GR0. The LCD mask was 0x03 at the last return. The first ordinary return now starts variant 0 for the session even when the boot screen used GR0. The shell holds commits while drawing the full Home or tool frame, then starts the plane. A failed restart repaints all three GR0 buffers. Explicit opt-outs, lost planes and experimental variants stay off on return. See [AF-ON passthrough](../input/s5ii_afon_passthrough.md).

On the LCD, enable variant 0 with DISP in Display Probe and press Q. Hold AF-ON to hide, release, then hold again. Check the stock HUD while hidden and the complete menu immediately on return, then leave it idle for several seconds. Repeat with a tool open. Each successful return should log `PLANE: ON` before `OS: VISIBLE`.

## On-camera checks still needed

1. Turn it on, from Display Probe (DISP key, not saved) or Settings > Stable Display (saved). Check:
   - that the picture appears with no flash;
   - that the PLAY log shows `PLANE: ON` with `AND=..` bits 0..2 = `100` and a layer mask with `0x20` set and `0x04` clear.
2. Alpha over live view, in the RAW HUD and the background-opacity modes:
   - transparent `0xFA` pixels should show video;
   - the 35..70% shades should darken it.
   If they do not, the plane's blend mode or layer order needs a look.
3. Tearing. No v-sync counter for the LCD has been found yet. The 40 ms reuse guard assumes a display rate of 50 Hz or more.
4. Whether any FW path touches plane 0x15 or slots 9/16/18 while Lightbulb is up. Each case should show in the log as `PLANE: ... repairs=` or `giving the screen back (reason 7/8)`.
5. Cost: Display Probe shows the conversion time in µs (`render_us`). A full frame is the worst case. In Doom only the changed rows are converted.
6. The hide-site patch rewrites one non-branch instruction while another core might be running it. This is only safe as long as that function is not mid-execution. It runs rarely and only from stock UI code, but watch for it.

## Open questions

- The LCD's v-sync or frame counter, to replace the fixed 40 ms guard.
- The GR2 (layer `0x20`) scan-address register, to confirm when a flip has latched.
- Support for the EVF/HDMI output (disp 1, 1280x960, `flag = 1`). Lightbulb refuses it today.
- What the 5 MiB smaller frame pool costs in the largest RAW modes: at most one or two 4 MiB SD staging slots, or DMA banks in BURST.
