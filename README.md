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
> Changes are meant to be temporary: they clear when the battery is out for 5 seconds. **Switching the camera off isn't enough.**
> Crashes can ruin a recording. See [recovery](s5ii_os/docs/status/RECOVERY.md).

> [!CAUTION]
> **Don't use these three patches from older versions:** temporal noise reduction *weight* and *blend floor*, and the *RAW noise filter*.
> They change a memory copy of the camera's fixed settings, and the camera has code that can save that copy permanently. They are removed here. [Why](research/RESEARCH_LOG_B24.md)

## What works

| Feature | State |
|---|---|
| Run own code on the camera (until the battery is pulled) | ✅ Works |
| Menu, buttons, sound and SD card access; Doom | ✅ Works |
| ProRes 422 and 422 HQ in Full HD, recorded in the camera | ✅ Works |
| 400 Mbps All-Intra recording | ✅ Works (tested in one mode, C4K 29.97p) |
| Change noise reduction and sharpening | ⚠️ Works. An earlier set of 7 steps roughly doubled color noise and made text slightly softer. 2 of those are removed now, and the 4 newest steps aren't measured |
| Recording from the full sensor: 6K XPan 60p, 3K Open Gate 60p, 2K Open Gate 120p and more | ✅ Works, [listed below](#extra-recording-modes). The live view was stretched; a fix is in, not tested |
| More All-Intra and ProRes sizes, higher bitrates, no 5.9K/6K time limit | 🧪 [Listed below](#all-patches), not tested |
| RAW video recorded in the camera | ❌ Not achieved. The camera rejects the mode and falls back to ProRes 422 |
| Stay installed after a battery pull | ➖ Not done so far |

Details and evidence: [research guide](research/README.md).

## Features

**Lightbulb OS** (on the camera)
- Menu over the live view, with themes, see-through backgrounds and a hotkey to hide it
- Patches, recording modes and settings saved on the SD card and loaded at start
- Experimental tab for everything not tested yet
- Live view of the sensor mode and image processing
- Tools to measure registers, timing and memory
- Speaker sound, full button input and Doom

**Lightbulb Studio** (Linux, Windows, Android)
- Installs and checks Lightbulb on an SD card
- Starts it over USB, then changes patches live
- Adds recording modes over USB or saves them to the card
- Turns all noise reduction and sharpening off with one button
- Gets new Lightbulb OS versions and its own updates from GitHub
- Puts patches back to stock and reads every value back
- Shows progress for each step, and logs
- Demo mode without a camera

## All patches

Choose them on the camera or in Studio. "Stock" is always the first choice.
**Tested** means the patch had a camera test. The rest are in the **Experimental** tab (camera) or page (Studio).
The new way of writing patches over USB has not been tested on a camera yet: see [known problems](#known-problems).

### Noise reduction and sharpening
One button (Studio) or the *Master Preset* (camera) turns all of it off.

| Patch | Choices besides stock | State |
|---|---|---|
| Temporal noise reduction, alpha | Current frame only | ✅ Tested |
| Brightness noise reduction | Off | ✅ Tested |
| Edge smoothing ("EdgeNR") | Off | ✅ Tested |
| Color noise reduction | Off | ✅ Tested |
| Sharpening (high, medium, low) | All off | ✅ Tested |
| Spatial noise reduction | Off | 🧪 |
| Color suppression in shadows and highlights | Off | 🧪 |
| Softening filters (brightness, color) | Off | 🧪 |
| Edge detail and curve | Off | 🧪 |

### Sizes, bitrates, time limit (experimental)
| Patch | Stock | Choices |
|---|---|---|
| 6K CinemaScope, replaces 5.9K | 5888×3312 | 5952×2512 (2.37:1), or the same with a fast readout |
| CinemaScope 4K at 48/60p, full sensor width | APS-C 4K | 4096×1728, 3840×1600 |
| Open Gate size (3:2) | 5952×3968 | 5376×3584, 4608×3072, 4224×2816, 2880×1920 |
| Extra MOV menu modes | – | True 24p, 48p, 3.3K 60p and Full HD 120p; or 4K 120p |
| 6K Open Gate bitrate | 200 Mbps | 300, 150, 100 |
| 3.84K Open Gate bitrate | 50 Mbps | 200, 150, 100 |
| 5.9K and 6K CinemaScope bitrate | 200 Mbps | 300, 100 |
| 6K 17:9 bitrate | 200 Mbps | 300, 100 |
| 4K and C4K bitrate, 24–30p | 150 Mbps | 200, 300 |
| 4K and C4K bitrate, 48–60p | 200 Mbps | 300 |
| All 300 Mbps modes | 300 Mbps | 400 (needs a V90 card or USB drive) |
| 5.9K and 6K time limit, 25/30p | 30 minutes | No limit. Not tested: the camera can get hot |
| Sensor lab: other readouts instead of full-frame 6K | 6064×4040 | 2.57:1 6K, 4.52:1 6K, 3:2 3K, 2.63:1 120p, 3.18:1 3K, 3:2 APS-C 4.1K, 3:1 strip |

## Extra recording modes

Switch them on in Studio, on the camera, or with `s5ii_os/tools/mode_lab.py`.
They add up: each mode you pick joins the MOV or ProRes list. Some need the same camera settings; Studio then says which one wins.

### Full-sensor modes
10-bit H.265 4:2:0. The live view was stretched in these modes; the recordings weren't. A fix for the live view is in, not tested.

| Mode | Size and speed | State |
|---|---|---|
| Full height 4:3 | 2560×1920, 48/50p | 🧪 Recorded at 48p, with a strip in the middle. Changed to fix it, not tested again |
| 6K XPan | 3840×1600, 50/60p | ✅ Tested at 60p |
| 3K Open Gate | 2880×1920, 50/60p | ✅ Tested at 60p |
| 3K Open Gate | 2880×1920, 48p | ✅ Tested |
| Full-frame 12-bit 4K | 3840×2160, 48p | ✅ Tested |
| 2K Open Gate | 1920×1280, 100/120p | ✅ Tested at 120p |
| 6K XPan | 3840×1600 and 4096×1728, 48p | 🧪 |
| 6K XPan | 5952×2304, 24p | 🧪 |
| 3K Open Gate | 2880×1920, 24p | 🧪 |
| 3K CinemaScope | 2880×1152, 100/120p | 🧪 Failed once, fixed since, not tested again |
| 3K UltraScope | 2880×960, 100/120p | 🧪 |
| 2K Open Gate | 1920×1280, 50/60p | 🧪 |
| XPan sensor baseline | 4K, 48p | 🧪 For comparing |

### All-Intra (experimental)
10-bit H.264 4:2:2, every frame stored whole.

| Size | Speeds | Mbps |
|---|---|---|
| Full HD | 23.98 to 59.94p | 200 |
| Full HD | 100, 119.88p | 400 |
| 4K, C4K, 3.3K 4:3 | 23.98 to 29.97p | 400 |
| 4K, C4K | 47.95 to 59.94p | 600 or 800 |
| 3.3K 4:3 | 47.95 to 50p | 600 or 800 |

### ProRes (experimental)
Takes the place of MP4 Lite in *Rec File Format*. 10-bit 4:2:2.

| Size | Type | Speeds | Mbps |
|---|---|---|---|
| Full HD | 422 and 422 HQ | 23.98 to 59.94p | 121 to 454 |
| C4K | 422 | 23.98 to 29.97p | 519 to 648 |
| 3.3K 4:3 | 422 | 23.98 to 29.97p | 487 to 609 |
| C4K, 3.3K 4:3 | 422 HQ | 23.98, 24p | 730 to 779 |
| C4K, 3.3K 4:3 | 422 HQ | 25, 29.97p | 811 to 972 |

**Card speed:** 600 Mbps and up needs a V90 card. Above 720 Mbps is more than V90 guarantees.
**Details:** [research log B23](research/RESEARCH_LOG_B23.md).

## Known problems

Found by reading the code on 2026-12-03. Don't apply patches over USB until the first three are fixed.

| Problem | What can happen |
|---|---|
| After a USB timeout, Studio checks known values, but carries on if that check fails | Wrong values could be read |
| Old backups aren't checked again before Restore uses them | A wrong old value could be written into the fixed settings |
| Restore while Lightbulb OS is running doesn't refresh the processor's cache | The old code may keep running, but its backup is deleted |
| `b19_tdnr_scale_test.py` and `b20_tdnr_floor_probe.py` still target the fixed settings | Don't run them with `--execute` |
| The camera program accepts a wide range of addresses and stops halfway at a bad one | Some changes may be made, others not |
| USB pauses are 1 to 2 ms. Reading was reliable at 8 ms, with retries | More timeouts |
| Restore skips blocked values without saying so | Something may stay changed |

After applying patches over USB, take the battery out for 5 seconds before starting Lightbulb OS.

## Try it

**Without a camera:** open Lightbulb Studio and switch on demo mode in Settings. It uses a pretend camera.

**With a camera:**
1. Get Studio from the Releases page.
2. Studio downloads Lightbulb OS; install it on an SD card.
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
