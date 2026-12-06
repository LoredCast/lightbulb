# Lightbulb

<a href="https://liberapay.com/lored/donate"><img alt="Donate using Liberapay" src="https://liberapay.com/assets/widgets/donate.svg" height="24"></a>
<a href="https://liberapay.com/lored/"><img alt="Liberapay patrons" src="https://img.shields.io/liberapay/patrons/lored.svg?logo=liberapay" height="24"></a>

Software and research notes for the **Panasonic Lumix S5 II** (DC-S5M2), firmware **3.7** only.

**Install guide, how to use it and known quirks: [loredcast.github.io/lightbulb](https://loredcast.github.io/lightbulb/)** (source in [`site/`](site/)).

![Lightbulb Studio](studio/docs/screenshots/patches.png)

| Part | What it is |
|---|---|
| [Lightbulb OS](s5ii_os/) | A small program that runs on the camera: patches, settings, test tools and Doom |
| [Lightbulb Studio](studio/) | An app for Linux, Windows and Android that installs, starts and controls it |
| [Research](research/) | What has been found out about the camera, including tests that failed |
| [Tools](tools/) | Python scripts that talk to the camera over USB |

> [!WARNING]
> Experimental. Only for firmware 3.7: memory addresses are different on every other version and model.
> Changes are meant to clear when the battery is out for 5 seconds. Switching the camera off isn't enough.
> A crash can ruin a recording. See [recovery](s5ii_os/docs/status/RECOVERY.md).

> [!CAUTION]
> These work on RAM so should never do anything that can't be undone with a battery pull, I can't however be absolutely certain that no device will ever take any damge at all forever, so if you are uncomfortable with that, don't understand what that means or are relying on your camera with your life, wait for more testing or stay away from tinkering with your expensive camera!

## What works

| Feature | State |
|---|---|
| Run own code on the camera, until the battery is pulled | Works |
| Menu, buttons, sound and SD card access; Doom | Works |
| 400+ Mbps All-Intra recording | tested C4K 29.97p |
| Turn noise reduction and sharpening off | Mostly, though you have to record in high bitrates to really see a difference |
| Record from the full sensor: 3K Open Gate 60p, 2K Open Gate 120p and more | Works ([list](#extra-recording-modes)), with corrected live view and true-proportion files |
| More All-Intra sizes, higher bitrates, no 5.9K/6K time limit | Not thoroughly tested ([list](#all-patches)) |
| RAW video recorded in the camera | Soon |
| Stays installed after a battery pull | Later |

More detail: [research notes](research/README.md).

## Features

Lightbulb OS (on the camera):
- Menu over the live view, with themes, see-through backgrounds and a button to hide it
- Patches, recording modes and settings saved on the SD card and loaded at start
- Experimental tab for everything not tested yet
- Live view of the sensor mode and image processing
- Tools to measure registers, timing and memory
- Speaker sound, all buttons, and Doom

Lightbulb Studio (Linux, Windows, Android):
- Installs Lightbulb on an SD card and checks it
- Starts it over USB, then changes patches live
- Adds recording modes over USB or saves them to the card
- Turns all noise reduction and sharpening off with one button
- Gets new Lightbulb OS versions and its own updates from GitHub
- Puts patches back to stock and reads every value back
- Shows progress for each step, and logs
- Demo mode without a camera

## All patches

Choose them on the camera or in Studio. The first choice is always stock.
Tested means the patch was tried on a camera. The rest are under Experimental, on the camera and in Studio.

### Noise reduction and sharpening
One button in Studio, or *Master Preset* on the camera, turns all of these off.

| Patch | Choices besides stock | State |
|---|---|---|
| Temporal noise reduction, alpha | Current frame only | Tested |
| Brightness noise reduction | Off | Tested |
| Edge smoothing ("EdgeNR") | Off | Tested |
| Chroma noise reduction, live and offline | Off | Tested |
| Sharpening (high, medium, low) | All off | Tested. The setup-path part (B25) is not tested |
| Spatial noise reduction | Off | Not tested |
| Color suppression in shadows and highlights | Off | Not tested |
| Skin smoothing and R2Y color noise reduction | Off | Not tested |
| Edge dot-noise filter and color-reference edge adjust | Off | Not tested |
| Temporal noise reduction weight, set in code | Maximum at every NR setting | Not tested |

All of these change instructions in the camera's program in RAM. None writes the
settings copies the camera can save to flash ([B24](research/RESEARCH_LOG_B24.md), [B25](research/RESEARCH_LOG_B25.md)).

### Sizes, bitrates, time limit (not fully tested)
| Patch | Stock | Choices |
|---|---|---|
| 6K CinemaScope, replaces 5.9K | 5888×3312 | 5952×2512 (2.37:1), or the same with a fast readout |
| CinemaScope 4K at 48/60p, full sensor width | APS-C 4K | 4096×1728, 3840×1600 |
| Open Gate size (3:2) | 5952×3968 | 5376×3584, 4608×3072, 4224×2816, 2880×1920 |
| Extra MOV menu modes | None | True 24p, 48p, 3.3K 60p and Full HD 120p; or 4K 120p |
| 6K Open Gate bitrate | 200 Mbps | 300, 150, 100 |
| 3.84K Open Gate bitrate | 50 Mbps | 200, 150, 100 |
| 5.9K and 6K CinemaScope bitrate | 200 Mbps | 300, 100 |
| 6K 17:9 bitrate | 200 Mbps | 300, 100 |
| 4K and C4K bitrate, 24 to 30p | 150 Mbps | 200, 300 |
| 4K and C4K bitrate, 48 to 60p | 200 Mbps | 300 |
| All 300 Mbps modes | 300 Mbps | 400 (needs a V90 card or USB drive) |
| 5.9K and 6K time limit, 25/30p | 30 minutes | No limit. The camera can get hot |
| Sensor lab: other readouts instead of full-frame 6K | 6064×4040 | 2.57:1 6K, 4.52:1 6K, 3:2 3K, 2.63:1 120p, 3.18:1 3K, 3:2 APS-C 4.1K, 3:1 strip |

## Extra recording modes

Turn them on in Studio, on the camera, or with `s5ii_os/tools/mode_lab.py`.
They add up: each mode you pick is added to the MOV list. Some modes need the same camera settings with different values and can't be on together, for example 6K XPan 50/60p and 3K Open Gate 50/60p. Switching one on switches the other off, in Studio and in Lightbulb OS. The same goes for three recording patches: CinemaScope 4K 48/60p (2.37:1) with 3K Open Gate 48p and 50/60p and 6K XPan 50/60p, 6K CinemaScope with 6K XPan 24p, and Open Gate Size with 3K Open Gate 24p. The processing patches (noise reduction and sharpening) go with every mode.

### Full-sensor modes
10-bit H.265 4:2:0. Live view aspect ratio and recorded proportions are both corrected for non-16:9 modes.

| Mode | Size and speed | State |
|---|---|---|
| 6K XPan 2.40:1 crop | 3840×1600 and 4096×1728, 48p | Tested (~93% sensor width, true proportions) |
| 6K XPan full width 8:3 | 3840×1440 and 4096×1536, 48p | Tested (full sensor width, true proportions) |
| 3K Open Gate | 2880×1920, 50/60p | Tested at 60p |
| 3K Open Gate | 2880×1920, 48p | Tested |
| Full-frame 12-bit 4K | 3840×2160, 48p | Tested |
| 2K Open Gate | 1920×1280, 100/120p | Tested at 120p |
| Full height 4:3 | 2560×1920, 48/50p | Records at 48p, but with an 8-pixel strip in the middle |
| 6K XPan 2.40:1 crop | 3840×1600, 50/60p | Not tested. 59.94p pixel rate may stop after seconds; try 50p |
| 6K XPan full width 8:3 | 3840×1440, 50/60p | Not tested. 59.94p pixel rate may stop after seconds; try 50p |
| 6K XPan | 5952×2304, 24p | Not tested |
| 3K Open Gate | 2880×1920, 24p | Not tested |
| 3K CinemaScope | 2880×1152, 100/120p | Not tested. Failed once, changed since |
| 3K UltraScope | 2880×960, 100/120p | Not tested |
| 2K Open Gate | 1920×1280, 50/60p | Not tested |
| XPan sensor baseline | 4K, 48p | Not tested. For comparison |

### All-Intra (not fully tested)
10-bit H.264 4:2:2. Every frame is stored whole.

| Size | Speeds | Mbps |
|---|---|---|
| Full HD | 23.98 to 59.94p | 200 |
| Full HD | 100, 119.88p | 400 |
| 4K, C4K, 3.3K 4:3 | 23.98 to 29.97p | 400 |
| 4K, C4K | 47.95 to 59.94p | 600 or 800 |
| 3.3K 4:3 | 47.95 to 50p | 600 or 800 |

600 Mbps and up needs a V90 card. Above 720 Mbps is faster than V90 cards promise.
More detail: [research log B23](research/RESEARCH_LOG_B23.md).

## Known problems


| Problem | What can happen |
|---|---|
| Patch application slow or freezing| USB connection times out easily, patches are still slow to apply, on camera works faster than studio |
| Old backups aren't checked again before Restore uses them | A wrong old value could be written into the fixed settings |
| Restore while Lightbulb OS is running doesn't refresh the processor's cache | The old code may keep running, but its backup is deleted |
| `b19_tdnr_scale_test.py` and `b20_tdnr_floor_probe.py` still write to the fixed settings | Don't run them with `--execute` |
| The camera program accepts a wide range of addresses and stops halfway at a bad one | Some changes may be made, others not |
| USB pauses are 1 to 2 ms. Reading was reliable at 8 ms, with retries | More timeouts |
| Restore skips blocked values without saying so | A value may stay changed |


Reconnecting an connecting the camera again solves many timeout quirks.


## Try it

Without a camera: open Lightbulb Studio and turn on demo mode in Settings. It uses a pretend camera.

With a camera:
1. Get Studio from the Releases page.
2. Studio downloads Lightbulb OS. Install it on an SD card.
3. Put the card in the camera and start the camera in Service Mode (Press playback + AF on during startup, wait until on camera message disapears) (see the [service study](docs/S5II_BOOT_AND_SERVICE_STUDY.md)). Connect USB and press **Start Lightbulb**.

On Windows, Studio needs the WinUSB driver. On Linux it needs a small rule file. See the [Studio guide](studio/README.md#usb-access-per-os).



## Build

```bash
scripts/get_freedoom.sh        # free game data, for the tests
make -C s5ii_os all            # makes s5ii_os/build/BULB.TXT and runs the safety checks

cd studio && cmake --preset release && cmake --build --preset release
```

GitHub builds and tests everything for each change to `main` and each pull request. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Not in this repo

Panasonic's firmware, full memory dumps, disassembly listings, menu files and recordings. They are copyrighted, very large or private.
Some older notes name these files, and some research scripts need a dump made from your own camera.

## Support

Lightbulb is free. If it's useful to you, you can support it on [Liberapay](https://liberapay.com/lored/donate).

## License

[GPL-2.0-or-later](LICENSE), because Lightbulb OS includes Doom. Parts by others: [THIRD_PARTY.md](THIRD_PARTY.md).
Not connected to Panasonic. Research purposes only.
