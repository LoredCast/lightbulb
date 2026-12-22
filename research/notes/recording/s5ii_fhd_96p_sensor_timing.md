# Full HD 95.90p and full-width 96/100p: sensor records, slots and timing

Status 2026-12-21: built from the FW 3.7 RAM dump and checked by `test_full_hd_hfr_sensor_lookup` in
`s5ii_os/tools/test_mode_lab.py`.

**Open:** live view runs, but the camera shuts off when a 95.90p recording starts.

## Why 95.90p didn't work

The camera has encoder settings, rate control and menu text for Full HD 95.90p 4:2:0 10-bit (quality `0x00FC`,
descriptor `0x11DC2CD88`, table `0x11DCA6ADC`), but the sensor side leaves it out:

1. `0x11D259A40` turns size, frame rate and image area into a key. Full HD 95.90p gives `0x00E` (full frame),
   `0x10D` (APS-C) or `0x20C` (pixel:pixel).
2. `0x11D25AE70` searches the mode records of the system frequency for that key (59.94 Hz: `0x11EAB5E90`,
   113 records of 24 bytes: key, class, slot, frame rate, settings pointer). None has it.
3. The record's slot selects the sensor mode (`0x11EAB4C30`), a control code (`0x11EAB4DB0`) and the frame rate
   (×100 at `0x11EAB8470`, rounded at `0x11EAB8550`). Slots 52 and 56 are meant for 95.90p and are blank.
4. `0x11D3A99B0` looks up the timing by sensor mode and frame rate (`0x11EADAC00`). A missing row falls back
   to 59.94p.

The table used follows the frame rate, not the menu: 95.90p always uses the 59.94 Hz records and 100p the 50 Hz ones.

## What the modes write

- The three 1280x720 23.98p records (`0x11EAB67C0`, `0x11EAB6838`, `0x11EAB68B0`) become the 95.90p ones. No menu has
  a 720p 23.98p quality.
- Slots 52 and 56 get the sensor mode, control code `0x40000014` (as 119.88p and 120.00p) and 95.90.
- Timing goes into the four blocks of sensor mode `0x03`, which no slot uses.

## Timing

The clock is 96 MHz: frame rate = 96,000,000 / (clocks per line × (lines − 1) + clocks of the last line). The readout
fits when lines − start line ≥ lines of the sensor mode (2068 for `0x08`, 1218 for `0x16`).

| Sensor mode | Rate | Clocks per line / last | Lines | Start | Spare lines |
|---|---|---|---:|---:|---:|
| `0x08` 3032x2012 2x2 | 95.904p | 455 / 455 | 2200 | 62 | 70 |
| `0x08` 3032x2012 2x2 | 100p | 449 / 487 | 2138 | 58 | 12 |
| `0x16` 3032x1186 2x2 | 95.904p | 455 / 455 | 2200 | 280 | 702 |

119.88p doesn't fit full height: at 448 clocks per line, the shortest line this mode uses, 2068 lines take 9.65 ms and a
frame lasts 8.34 ms. While 3K Open Gate 96/100p is on, the menu shows 95.90p instead of 119.88p, and the 119.88p sensor
slots run at 95.90p, so a stored 119.88p choice can't cut the readout off. Such a take is still labelled 119.88p and plays
25% too fast (PS529408, PS529409), so pick 95.90p in the menu after turning the mode on.

## Slices over 3 pipes

Stock 4K 59.94p splits 68 CTU rows as 11 12 | 11 12 | 11 11 (`0x11DD13410`), slices of 736/736/688 lines. The modes used
to give the first pipe up to 2 CTU rows more. They now follow the stock rule. This also changes 6K XPan 50/60p
(1600 lines: 576/512/512 before, 544/544/512 now; 1440 lines: 512/480/448 before, 480 each now).

## Open: the camera shuts off at 95.90p

Camera tests on 2026-12-21, two builds: every 95.90p take (3K XPan, CinemaScope, UltraScope and Open Gate) shut the camera
off right after REC and left a 0-byte `.mdt` file.

- The sensor timing isn't the cause. With a stored 119.88p choice, 3K Open Gate runs the sensor at the same 95.90p timing
  and records normally (PS529408, PS529409, PS529419: 11.5 s).
- The encoder buffers aren't either: they are stock since the second build.
- The encoder descriptors of 119.88p (`0x11DC260C8`) and 95.90p (`0x11DC2CD88`) differ in the rate code at +0x0C (9 / 12)
  and the keyframe interval at +0x20 (60 / 48). 100p uses 48 too, which leaves the rate code. No jump table found so far
  rejects 12.

Next: `kern_fwerr.c` records the firmware's internal error reports. About 7,200 places call `0x11D3B3A20` with a level,
source file and line; in the retail firmware it is a bare `ret`. The reports survive the shutdown, and the next start
writes them to the session log as `FWERR (last session)`.

## Camera tests

Turn E-Stabilization off. Use NTSC (59.94 Hz) for 95.90p and 119.88p, PAL (50 Hz) for 100p. For each take, note whether
live view starts, whether REC stops normally, and the frame rate and frame count of the file.

1. 3K CinemaScope 96/100/120p: 95.90p, 10 s, with a quick pan.
2. 3K Open Gate 96/100p: 95.90p, 10 s. Then 100p.
3. 3K XPan and 3K UltraScope: 119.88p, then 95.90p.
4. After each: mode off, stock Full HD 119.88p, 5 s.
