# Live HUD — custom shooting screen on plane 0x15

Lightbulb OS normally hands the LCD back to the stock Panasonic HUD while it is hidden
("Camera Passthrough"). **Live HUD** keeps Lightbulb's private display plane 0x15 on the LCD and
draws a transparent shooting overlay over live view instead. It is on by default when Stable
Display is available.

| Live HUD | Quick Controls (`UP`) |
| :--- | :--- |
| ![Live HUD over live view](../screenshots/live_hud.png) | ![Quick Controls](../screenshots/live_hud_controls.png) |
| **Exposure page** | **Camera Status page** |
| ![Exposure page](../screenshots/live_hud_exposure.png) | ![Camera Status page](../screenshots/live_hud_status.png) |

Chinese localization (`Settings → HUD Language → Chinese`, or automatic when the camera language ID
is Simplified Chinese):

| 实况 HUD | 快捷控制 (`UP`) |
| :--- | :--- |
| ![中文 Live HUD](../screenshots/live_hud_zh.png) | ![中文快捷控制](../screenshots/live_hud_controls_zh.png) |
| **曝光** | **相机状态** |
| ![中文曝光页](../screenshots/live_hud_exposure_zh.png) | ![中文相机状态页](../screenshots/live_hud_status_zh.png) |

## Look

- **Typography:** the HUD uses three anti-aliased bitmap faces cut from Barlow Semi Condensed
  (SIL OFL 1.1) by `tools/gen_hud_font.py` into `include/lantern_hud_font.h`:
  `LUI_FONT_HUD_BIG` (40 px SemiBold) for exposure values and the mode letter,
  `LUI_FONT_HUD_MID` (28 px SemiBold) for page titles, tile values and the EV readout,
  `LUI_FONT_HUD_SM` (20 px Medium) for labels, top strip, footers and status rows. Every glyph
  pixel stores 2-bit coverage (0, 1/3, 2/3, 1); `kern_disp_hud_text()` maps the edge levels to 26
  private palette entries (`include/lantern_hud_aa.h`) installed by `kern_disp_plane.c`
  `pal_load()`, chosen so the blended edge composite is exact over the 50% scrim, 70% panel and
  opaque tiles. The Lightbulb menu keeps Inter and its 1-bit font. No drop shadows; the 50% black
  scrims behind the top and bottom strips carry the contrast.
- **Chinese (简体中文):** all control-centre titles, tiles, values, status rows, footers, `无卡`
  and `ISO 自动` are localized. A 68-glyph subset of Noto Sans SC (SIL OFL 1.1) is cut into
  `include/lantern_hud_zh_font.h` (20 px Medium for `LUI_FONT_HUD_SM`, 28 px Bold for
  `LUI_FONT_HUD_MID`, same 2-bit coverage + palette edges). `HUD Language` is `Auto`, `English`
  or `Chinese` (`hud_lang=0/1/2`, BULBCFG.TXT version 13). `Auto` safely probes the camera
  language ID at `0x1_2117_86F0` (2 = Simplified Chinese, using an `at s1e1r` translation check)
  and falls back to English. Exposure values and camera codes (`M`, `f/2.8`, `1/60`, `ISO`, `AWB`,
  `AF-C`, `STD`) stay in their standard form.
- **Live view untouched:** the frame is cleared to `LCOL_TRANSP` (alpha 0 on plane 0x15). Only the
  top strip, the bottom exposure strip, optional guides and the control centre draw pixels.
- **Bottom exposure strip:** monochrome mode letter (`M`), a 13-tick exposure ruler with an amber
  value tag (`0.0`), then `f/2.8`, `1/60`, `ISO 400`, `AWB` separated by hairline dividers. The
  Auto-ISO tag (`AUTO`) is amber and sits above the ISO value. Recording replaces the top-centre
  style name with a blinking red `REC` and elapsed time.
- **Top strip:** focus mode and remaining stills on the left, photo style in the centre, battery
  and remaining clip time + card icon on the right.
- **Guides:** 3×3 composition grid and four-corner centre AF frame (both toggle in Quick
  Controls). The 50% black scrims behind the top and bottom strips keep white text readable on
  bright scenes without hiding live view.
- **Control centre:** dark translucent sheet pulled down with `UP`. Amber accents, page dots, flat
  tiles. Pages: `QUICK CONTROLS`, `EXPOSURE`, `CAMERA STATUS`.

## Controls

| State | Button | Action |
| :--- | :--- | :--- |
| HUD closed | `UP` | Open the control centre (consumed; does not reach the camera) |
| HUD closed | anything else | Passes straight to the stock camera (shutter, AF-ON, REC, joystick, Q, DISP, ...) |
| Control centre open | `LEFT` / `RIGHT` | Previous / next page (wraps) |
| Control centre open | `UP` / `DOWN` | Move tile selection on Quick Controls |
| Control centre open | `SET` / joystick press | Toggle the selected Quick Controls tile (Overlay Grid, AF Frame, HUD Details) |
| Control centre open | `Q` / `DISP` | Close the control centre; HUD stays on live view |
| Any time | hold `AF-ON` (toggle key) | Switch between Live HUD and Lightbulb OS menu |

While the control centre is open, those navigation bits are masked out of the camera's k19 button
packet; all other buttons still pass through. In the closed HUD only `UP` is consumed.

## Settings and fallback

- `Settings → Live HUD` toggles the feature (`live_hud=1` by default on the camera; `BULBCFG.TXT`
  version 12). Turning it off restores the old stock Camera Passthrough.
- On boot with `Live HUD` and `Stable Display` both on, Lightbulb starts straight in the Live HUD;
  hold `AF-ON` for the menu. Auto-recipe / auto-launch parameters still start in the menu.
- If the plane cannot start (display output moved to HDMI, plane lost, Stable Display disabled),
  Lightbulb falls back to the old Camera Passthrough and the yellow ready dot. While falling back
  or with Live HUD off, the yellow dot at the left of live view still means Lightbulb is running.

## Camera readouts

Live today:
- **ISO** from `kern_inst_camera_iso()` (RTOS exposure state at `0x1_15CA_5EAC`).
- **Photo Style**: `VLOG` for style ID 10 and the UTF-16LE name of a My Photo Style slot
  (`0x24..0x2D`, `UI + 0x51D0 + 46*slot`) via `kern_inst_photo_style()`. Built-in styles other
  than V-Log still fall back to the sample label until the style ID table is mapped.

Still layout values (sample data, `[UNKNOWN]` read paths): mode, shutter, aperture, EV, white
balance, focus mode, remaining stills/time, battery and card state. Not a claim that the camera
is in `M f/2.8 1/60`. The safe way to map them is on-camera differential snapshots (the method
that found the ISO addresses): change one setting at a time and compare RTOS memory around
`0x1_15CA_5EAC`, UI state `UI + 0xE0C` and CRUS/page registers, then add a validated reader to
`hud_provider()` only after all repeated values agree (same pattern as the ISO/Photo Style
readers). The control-centre toggles that change something real are the three Lightbulb overlay
options; switching exposure values still uses the camera's own buttons.
`kern_live_hud_set_state()` lets tests and future readout providers fill the complete state.

## Performance

The pull-down does not animate; opening, closing or switching a page draws one 720x480 indexed
frame and `kern_disp_commit()` only forwards the rows that actually changed to plane 0x15's 4:3
scaler. `kern_disp_hud_text()` is 2-bit coverage into byte stores; no floating point.

Host x86_64 measurements (gcc -O2, `hud_bench`-style loop; the A53 on the camera is slower, so
treat these as relative costs, and read `render_us` in Display Probe on the camera for the real
conversion time):

| Operation | Changed source rows | Host x86_64 |
| :--- | ---: | ---: |
| HUD draw, closed | — | ~23 us |
| HUD draw, control centre open (6 AA tiles + header/footer) | — | ~63 us |
| Open control centre (closed → Quick Controls) | 361 of 480 | plane scaling: ~0.9 ms for 360 rows |
| Switch Quick Controls → Exposure | 283 of 480 | plane scaling proportional to rows |
| Full-frame conversion worst case (480 rows) | 480 of 480 | ~1.25 ms |

While idle, the 1 Hz HUD tick redraws the same pixels in standby, so the dirty-row compare finds
zero changed rows and no plane buffer is submitted; only REC blinking or changed readouts/keys
cause a hardware update. With the control centre open, only the rows that differ between pages
are scaled and flipped. On the camera the conversion is done in the shell task (integer `mix4`
per pixel) and is the dominant cost of opening the menu; the UI drawing itself is negligible.
Use Display Probe to confirm `render_us` on FW 3.7 hardware.

## Implementation

| File | Role |
| :--- | :--- |
| `kernel/kern_live_hud.c` | State, pixel layout, control-centre pages and input state machine |
| `kernel/kern_disp.c` | Font dispatch and `kern_disp_hud_text()` coverage-to-palette renderer |
| `kernel/kern_disp_plane.c` | Installs the Live HUD AA palette entries in its private CLUT copy |
| `kernel/kern_main.c` | `live_hud` default/persistence, start in HUD, enter/leave on visibility toggle, hidden tick |
| `kernel/kern_input.c` | Per-bank keep masks (`kern_input_set_consume`) and HUD event delivery while hidden |
| `include/lantern_svc.h` | `live_hud` setting, HUD font ids and `lantern_live_hud_state_t` |
| `include/lantern_hud_font.h`, `tools/gen_hud_font.py` | Generated Barlow Semi Condensed 2-bit coverage faces and generator |
| `include/lantern_hud_zh_font.h` | Generated 68-glyph Noto Sans SC Chinese subset (point `LHUD_ZH_SM_FONT` / `LHUD_ZH_MID_FONT` at local Noto OTF files to regenerate; OTF not stored) |
| `include/lantern_hud_aa.h` | 26 anti-alias palette entries (indices `0x90..0xAA`, skipping `0x98`) and background contexts |
| `kernel/kern_instruments.c` | `kern_inst_photo_style()` safe UI-state reader for V-Log / My Photo Style names |
| `modules/mod_settings.c` | `Live HUD` and `HUD Language` rows |
| `host_test/lantern_host_test.c` | STEP 1C2 checks (including Chinese UTF-8 rendering) and `tour_hud_*` / `tour_hud_zh_*` frame dumps |
| `Makefile` | Builds `kernel/kern_live_hud.c` for AArch64 and the host test |

No new firmware hooks are installed: the feature uses the existing plane 0x15 owner
(`kern_disp_plane.c`), the existing GR1 vote (`kern_broker_disp_hide_gr1()` while hidden) and the
existing TSK4302 input hook. Everything stays in RAM and clears on a battery pull.

## Tests

```bash
make -C s5ii_os build/lantern_host_test
./s5ii_os/build/lantern_host_test ../doom/freedoom1.wad
```

`STEP 1C2: Live HUD` checks: entering the camera screen keeps plane 0x15 active, the centre pixel
stays transparent, only the HUD strips draw, shutter keys still pass while `UP` and the open
control-centre keys are consumed, pages switch and wrap, `SET` toggles the grid, and `Q` closes
the sheet while the HUD stays active, and that switching `HUD Language` to Chinese changes the
open control-centre frame through the UTF-8 font. With `LB_FB_DUMP_DIR` set the tour dumps
`tour_hud_main`, `tour_hud_cc1`, `tour_hud_cc2`, `tour_hud_cc3` and the Chinese
`tour_hud_zh_main`, `tour_hud_zh_cc1`, `tour_hud_zh_cc2`, `tour_hud_zh_cc3`; convert them with
`tools/fb2png.py --smooth --bg frame.jpg …` (the `--smooth` composite matches how plane 0x15
scales 720x480 up on the camera; the anti-alias palette from `lantern_hud_aa.h` is picked up
automatically).

## Not done yet

- Exposure state readers for mode/shutter/aperture/EV/WB/focus/remaining stills and time/card/
  battery (currently sample values; ISO and V-Log / named My Photo Style are live; built-in
  style ID table still needs mapping).
- Changing camera exposure settings from the control centre (needs safe firmware setters).
- Touch gestures; navigation is button-driven like the rest of Lightbulb OS.
- On-camera validation of the HUD layouts on FW 3.7 (host test and plane 0x15 owner are the
  evidence so far).
