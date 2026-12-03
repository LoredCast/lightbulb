# Lightbulb

Custom software and open research for the **Panasonic Lumix S5 II** (DC-S5M2, firmware **3.7** only).

![Lightbulb Studio](studio/docs/screenshots/patches.png)

| Part | What it is |
|---|---|
| **[Lightbulb OS](s5ii_os/)** | A small program that runs on the camera: patches, settings, test tools and Doom |
| **[Lightbulb Studio](studio/)** | An app for Linux, Windows and Android that installs, starts and controls it |
| **[Research](research/)** | Everything learned about the camera so far, including what failed |
| **[Tools](tools/)** | Python scripts that talk to the camera over USB |

> [!WARNING]
> Experimental. Made for firmware 3.7: memory addresses differ on every other version and model.
> As of now, all changes are volatile: they clear when the battery is out for 5 seconds. **Switching the camera off isn't enough.**
> Crashes can ruin a recording. See [recovery](s5ii_os/docs/status/RECOVERY.md).

## What works

| Feature | State |
|---|---|
| Run own code on the camera (until the battery is pulled) | ✅ Works |
| Menu, buttons, sound and SD card access; Doom | ✅ Works |
| ProRes 422 and 422 HQ in Full HD, recorded in the camera | ✅ Works |
| 400 Mbps All-Intra recording | ✅ Works (tested in one mode) |
| Change noise reduction and sharpening | ⚠️ Works, but with everything off, color noise roughly doubled and text got slightly softer |
| Higher bitrates, CinemaScope and other sizes, sensor modes | 🧪 [Listed below](#all-20-patches); not every mode is measured |
| RAW video recorded in the camera | ❌ Not achieved. The camera rejects the mode and falls back to ProRes 422 |
| Stay installed after a battery pull | ➖ Not done so far. All changes are volatile |

Details and evidence: [research guide](research/README.md).

## Features

**Lightbulb OS** (on the camera)
- Menu over the live view, with themes, see-through backgrounds and a hotkey to hide it
- Patches and settings saved on the SD card and loaded at start
- Live view of the sensor mode and image processing
- Tools to measure registers, timing and memory
- Speaker sound, full button input and Doom

**Lightbulb Studio** (Linux, Windows, Android)
- Installs and checks Lightbulb on an SD card
- Starts it over USB, then changes patches live
- Gets new Lightbulb OS versions and its own updates from GitHub
- Puts every patch back to stock, and shows logs
- Demo mode without a camera

## All 20 patches

Choose them on the camera or in Studio. "Stock" is always the first choice.

### Noise reduction
| Patch | Choices besides stock |
|---|---|
| Temporal noise reduction, weight | Less (2×, 4×), least (maximum weight), more (0.5×), most (0×) |
| Temporal noise reduction, blend floor | Current frame only |
| Temporal noise reduction, alpha | Current frame only |
| Brightness noise reduction | Off |
| Edge noise reduction | Off |
| Color noise reduction | Off |

### Sharpening
| Patch | Choices besides stock |
|---|---|
| Sharpening (high, medium, low) | All off |
| Demosaic high-pass filter | Forced off (already off in stock V-Log) |

### Recording sizes and modes
| Patch | Choices besides stock |
|---|---|
| 6K CinemaScope, replaces 5.9K | 5952×2512 (2.37:1), or the same with a fast 15 ms readout |
| CinemaScope 4K at 48/60p, full sensor width | 4096×1728, 3840×1600 |
| Open Gate size (3:2) | 5376×3584, 4608×3072, 4224×2816, 2880×1920 |
| Extra MOV menu modes | True 24p, 48p, 3.3K 60p and Full HD 120p; or 4K 120p (experimental) |

### Bitrates
| Patch | Stock | Choices |
|---|---|---|
| 6K Open Gate | 200 Mbps | 300, 150, 100 |
| 3.84K Open Gate | 50 Mbps | 200, 150, 100 |
| 5.9K and 6K CinemaScope | 200 Mbps | 300, 100 |
| 6K 17:9 | 200 Mbps | 300, 100 |
| 4K and C4K, 24–30p | 150 Mbps | 200, 300 |
| 4K and C4K, 48–60p | 200 Mbps | 300 |
| Raise all 300 Mbps modes | 300 Mbps | 400 (needs a V90 card or USB drive) |

### Sensor modes (experimental)
| Patch | Choices besides stock |
|---|---|
| Sensor lab: other readouts instead of full-frame 6K | 2.57:1 6K (15 ms), 4.52:1 6K (8 ms), 3:2 3K (10 ms), 2.63:1 120p (5 ms), 3.18:1 3K (4 ms), 3:2 APS-C 4.1K, 3:1 strip 2020×672 |

## Extra recording modes (Mode Lab)

These run from a computer: `python3 s5ii_os/tools/mode_lab.py list`.
**Proven** means the tool's notes record a clean clip from a camera. The rest are fixed or new recipes without such a note.

| Mode | Size and speed | State |
|---|---|---|
| Full-frame 12-bit 4K | 3840×2160, 48p | ✅ Proven |
| 6K-wide XPan | 3840×1600, 48p | ✅ Proven |
| 6K-wide XPan | 4096×1728, 48p | 🧪 Crop fixed |
| 3K Open Gate | 2880×1920, 48p | ✅ Proven |
| XPan sensor baseline | 4K, 48p | 🧪 Baseline |
| 6K-wide XPan | 3840×1600, 50/60p | 🧪 New |
| 6K XPan | 5952×2304, 24p | 🧪 |
| 6K 12-bit panorama | 3840×864, 48p | 🧪 New |
| 3K Open Gate | 2880×1920, 50/60p | 🧪 New |
| 3K Open Gate | 2880×1920, 24p | 🧪 |
| Full height 4:3 | 2560×1920, 48/50p | 🧪 Seam fixed |
| 3K CinemaScope | 2880×1152, 100/120p | 🧪 Fixed |
| 3K UltraScope | 2880×960, 100/120p | 🧪 Fixed |
| 3K Open Gate | 2400×1600, 100p | 🧪 Fixed |
| 2K Open Gate | 1920×1280, 50/60p | 🧪 New |
| 2K Open Gate | 1920×1280, 100/120p | 🧪 New |

## Try it

**Without a camera:** open Lightbulb Studio. It starts in demo mode with a pretend camera.

**With a camera:**
1. Get Studio from the Releases page.
2. In Studio, leave demo mode. It downloads Lightbulb OS; install it on an SD card.
3. Put the card in the camera and the camera in Service Mode (see the [service study](docs/S5II_BOOT_AND_SERVICE_STUDY.md)). Connect USB and press **Start Lightbulb**.

The Windows app needs the WinUSB driver, and Linux a small rule file: see the [Studio guide](studio/README.md#usb-access-per-os).
Studio's own USB link is tested against a simulated camera, not yet a real one.

## Build

```bash
scripts/get_freedoom.sh        # free game data, for the tests
make -C s5ii_os all            # makes s5ii_os/build/BULB.TXT and runs the safety checks

cd studio && cmake --preset release && cmake --build --preset release
```

GitHub builds and tests all of it on every change. See [CONTRIBUTING.md](CONTRIBUTING.md).

## What's deliberately not here

Panasonic's firmware, full memory dumps, disassembly listings, menu files, and recordings. They're copyrighted, huge or private.
Some older notes mention these files by name, and some research scripts need a dump you make from your own camera.

## License

[GPL-2.0-or-later](LICENSE), because Lightbulb OS includes Doom. Parts by others: [THIRD_PARTY.md](THIRD_PARTY.md).
Not connected to Panasonic.
