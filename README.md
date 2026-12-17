# Lightbulb

<a href="https://liberapay.com/lored/donate"><img alt="Donate using Liberapay" src="https://liberapay.com/assets/widgets/donate.svg" height="24"></a>
<a href="https://liberapay.com/lored/"><img alt="Liberapay patrons" src="https://img.shields.io/liberapay/patrons/lored.svg?logo=liberapay" height="24"></a>

Software and research notes for the **Panasonic Lumix S5 II** (DC-S5M2), firmware **3.7** only.

**Install guide, how to use it and known quirks: [loredcast.github.io/lightbulb](https://loredcast.github.io/lightbulb/)** (source in [`site/`](site/)).

![Lightbulb OS home menu on the camera](s5ii_os/docs/screenshots/home.png)

| Part | What it is |
|---|---|
| [Lightbulb OS](s5ii_os/) | A small program that runs on the camera: patches, settings, test tools and Doom |
| [Lightbulb Studio](studio/) | An app for Linux, Windows, macOS and Android that installs, starts and controls it |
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
| 3K CinemaScope 100/120p | Records, but fast motion smears in the file. Not fixed yet, also not with 3 encoder pipes ([why](#full-sensor-modes)) |
| More All-Intra sizes, higher bitrates, no 5.9K/6K time limit | Not thoroughly tested ([list](#all-patches)) |
| RAW video recorded in the camera | Works: 12-bit lossless to the SD card (3K 2.39:1 at 24p) or a USB-C SSD (full 3:2 3K Open Gate at 24p) ([RAW video](#raw-video)) |
| Full-width 6K RAW to a USB-C SSD | Works at 24p in short takes: 6K CinemaScope 5952×2496 and 5K/4K 1:1 crops with no dropped frames; 6K 16:9 dropped 3 of 213 frames ([SSD](#usb-c-ssd)) |
| RAW to a USB-C SSD | Works over USB 3 on a SanDisk Extreme, in takes of up to 20 seconds so far. Experimental |
| Normal movies straight to the SSD (*Direct Movie*) | Works in short tests: four 6K Open Gate takes (3 to 7.5 s, about 200 Mbps) were written only to the SSD and play cleanly. Three earlier tries failed and left unfinished `.mvd`/`.mdt` files on the card |
| Copy each movie from the card to the SSD (*Movie Mirror*) | Doesn't work yet: the copies were cancelled |
| Hide the menu with AF-ON and come back (Stable Display) | Works |
| Live HUD camera screen on plane 0x15 (transparent overlay over live view), English / 中文 | Works in host test; ISO and V-Log / My Photo Style names are live, other readouts are layout values for now ([LIVE_HUD.md](s5ii_os/docs/ui/LIVE_HUD.md)) |
| Stays installed after a battery pull | Later |

More detail: [research notes](research/README.md).

## Features

Lightbulb OS (on the camera):
- **Live HUD** (default camera screen): hold **AF-ON for 0.5 seconds** to switch between the custom shooting overlay and the Lightbulb menu. Live view stays visible; only the top status strip, the dark/amber exposure strip (`M | 0.0 ruler | f/2.8 | 1/60 | ISO 400 | AWB`), optional guides and a pull-down control centre are drawn over it. `UP` opens the control centre (`LEFT`/`RIGHT` pages, `UP`/`DOWN` tiles, `SET` toggles guides/details, `Q`/`DISP` closes); every other key still goes to the stock camera. Turn it off under *Settings → Live HUD*. `Settings → HUD Language` selects `Auto` / `English` / `Chinese` (auto follows the camera language ID); the Chinese UI uses a 68-glyph Noto Sans SC subset ([简体中文截图](s5ii_os/docs/screenshots/live_hud_zh.png)). ISO and V-Log / named My Photo Style are read live; other readouts are layout values for now. If Live HUD or Stable Display is unavailable, hiding falls back to Camera Passthrough with the yellow dot at the left of live view.
- New menu look: a clean proportional font, bigger rows and the tabs under the title
- Live HUD screens: [shooting screen](s5ii_os/docs/screenshots/live_hud.png), [Quick Controls](s5ii_os/docs/screenshots/live_hud_controls.png), [Exposure](s5ii_os/docs/screenshots/live_hud_exposure.png), [Camera Status](s5ii_os/docs/screenshots/live_hud_status.png)
- RAW video to the SD card or a USB-C SSD: 12-bit lossless S5RAW 2, with sound, a live view with timecode, histogram and frame lines, and a card speed test
- *Direct 12-Bit (SSD)*: uncompressed 12-bit RAW from the full 6K readout, up to 5952 px wide at 24p, plus an SSD speed test
- *SSD Recording* on the Home screen: mount and unmount a USB-C SSD, *Direct Movie* (the camera's own MOV/MP4 straight to the SSD), *Movie Mirror* (not working yet), a 3-frame SSD write test
- *LogC3 Style* in Settings: try a V-Log to LogC3 look on the camera ([how](studio/README.md#v-log-to-logc3))
- Patches, recording modes and settings saved on the SD card and loaded at start
- Experimental tab for everything not tested yet
- Live view of the sensor mode and image processing
- Tools to measure registers, timing and memory
- The red REC button starts and stops RAW recording; if it doesn't, *Settings → REC Button* learns it in one press
- Speaker sound, all buttons, and Doom

| Noise reduction patches | Recording modes |
|---|---|
| ![Camera Patches, NR tab](s5ii_os/docs/screenshots/patches_nr.png) | ![Camera Patches, MODES tab](s5ii_os/docs/screenshots/patches_modes.png) |
| **Settings** | **SSD Recording** |
| ![Settings](s5ii_os/docs/screenshots/settings.png) | ![SSD Recording menu](s5ii_os/docs/screenshots/ssd.png) |

Lightbulb Studio (Linux, Windows, Android; macOS untested):
- Installs Lightbulb on an SD card and checks it
- Starts it over USB, then changes patches live
- Adds recording modes over USB or saves them to the card
- Turns all noise reduction and sharpening off with one button
- Plays RAW clips with sound, grades them and exports CinemaDNG (lossless LJ92 or uncompressed) for DaVinci Resolve
- Gets new Lightbulb OS versions and its own updates from GitHub
- Puts patches back to stock and reads every value back
- Shows progress for each step, and logs
- Demo mode without a camera
- For developers: *Diagnostics → Firmware dump* saves the camera's running RTOS to its card or over USB ([how](studio/README.md#firmware-dump))

![Lightbulb Studio](studio/docs/screenshots/patches.png)

## RAW video

| RAW mode over the live view | RAW VIDEO settings |
|---|---|
| ![RAW live view on the camera](s5ii_os/docs/screenshots/raw_live.jpg) | ![RAW VIDEO menu on the camera](s5ii_os/docs/screenshots/raw_menu.png) |

*Direct RAW Video* on the camera records the sensor's Bayer data to the SD card as `DATA/RAWnnn.BIN`, or to a USB-C SSD as `RAWnnn.BIN` in its root, with a `.TXT` report and a `.LOG` on the card. The format is S5RAW 2 ([spec](s5ii_os/docs/raw/S5RAW2_SPECS.md)): 12-bit, every frame on its own, checked with a checksum. Studio's RAW tab plays the clips and exports CinemaDNG.

| Codec | What it keeps | When to use it |
|---|---|---|
| 12-bit AUTO (default) | Starts in LL12 and can switch to lossy HQ. Studio shows the number of LL12 frames out of the total | When continuity matters more than exact 12-bit values |
| 12-bit lossless | Every bit, never less. If the card falls behind, frames are dropped | Short takes on a fast card |
| AUTO HQ, AUTO STD | Noise-level compression; steps down when the card falls behind | Long takes, full Open Gate |
| HQ, STD, CMP, V30 | Fixed compression, from finest (HQ) to smallest (V30) | When the size must be known in advance |
| Direct 12-Bit (SSD) | Every bit, uncompressed: the sensor data goes to the SSD as it is | 6K, 5K and 4K at 24p on the SSD |
| Fast 10-Bit / 8-Bit Log (SSD) | Log-encoded RAW, smaller than Direct 12-Bit | Experimental: below 24p so far |

LL12 preserves the top 12 bits of each 16-bit tap sample. File size depends on the scene. The 2984×1992 test frame compressed to 1.99 MB. See the [clip checks, readout evidence and LogC3 conversion](research/notes/recording/s5ii_recording_2026-12-12.md).

*Sensor Tap* picks how the picture is read: **3K Binned** (2984 px wide, the default and the fastest), **6K → 3K Oversampled** (2976 px from the full 6K readout, sharper, slower to encode) and **6K Full Readout** (5952 px). With 6K Full Readout, *Crop* also offers **5K 2.39:1** (5120×2144), **4K DCI** (4096×2160) and **4K 2.39:1** (4096×1712), all 1:1 sensor pixels.

On the SD card:
- **3K 2.39:1** (2984×1248) can approach 23.98p. Check the report for dropped frames, even at 24p.
- **Full 3:2 Open Gate** (2984×1992) reaches 15 to 22 fps; SD cards write at most about 37 MB/s here.
- **Oversampled 2.39:1** (2976×1248) reached 23.5 to 23.9 fps with 1 or 2 dropped frames. Oversampled full 3:2 reaches about 11 fps.
- Run *SD card speed test* once per card. It shows which codecs your card can hold.
- Clips in the first RAW format (S5RV: LOG and 10-bit lossless) still play and export in Studio; the camera no longer offers those codecs.

![RAW tab in Lightbulb Studio](studio/docs/screenshots/raw.png)

### USB-C SSD

Experimental. Tested with one drive, a SanDisk Extreme (1 TB), which the camera now runs at USB 3 speed. Connect it, then *Direct RAW Video → USB SSD → Mount* (or *SSD Recording → Mount USB SSD*) and set *Mode* to *Stream (USB SSD)*. Unmount before you unplug. Use an empty or backed-up drive: Lightbulb writes the exFAT file system itself, and a crash or unplug during a take can leave it needing a repair on a computer. The mount report is `DATA/USBSSD.TXT` on the card.

Measured on 2026-12-14, 12-bit, 24p, with sound, takes of 4 to 10 seconds:

| Readout | Size | Result |
|---|---|---|
| 3K Binned, full 3:2 Open Gate | 2984×1992 | **24.0 fps, no dropped frames**, lossless (62 to 67 MB/s) and V30 |
| 6K → 3K Oversampled, 2.39:1 | 2976×1248 | 24.0 fps lossless with 0 or 1 dropped frame in the last two takes; 21 fps in the earlier ones |
| 6K → 3K Oversampled, 16:9 | 2976×1674 | 13 to 18 fps |
| 6K Full Readout, 2.39:1 | 5952×2496 | 8 to 10 fps |

Measured on 2026-12-14 with *Direct 12-Bit (SSD)* and 6K Full Readout, 24p, takes of 3 to 9 seconds:

| Crop | Size | Result |
|---|---|---|
| 6K CinemaScope 2.39:1, full width | 5952×2496 | **24.0 fps, no dropped frames** (about 545 MB/s) |
| 6K 16:9, full width | 5952×3348 | 23.6 fps, 3 dropped frames out of 213 (about 720 MB/s) |
| 5K 2.39:1 | 5120×2144 | **24.0 fps, no dropped frames** in three takes (about 390 MB/s) |
| 4K DCI | 4096×2160 | **24.0 fps, no dropped frames** (about 310 MB/s) |
| 4K 2.39:1 | 4096×1712 | **24.0 fps, no dropped frames** (about 250 MB/s) |

![Full-width 6K CinemaScope 12-bit RAW frame with 100% crops](s5ii_os/docs/screenshots/raw_6k_scope.jpg)

At full width the camera writes the two halves of the sensor readout as they are and Studio puts them together, so 5952-pixel clips need **Studio 2.6 or newer**. *Fast 10-Bit / 8-Bit Log* reached 9 to 20 fps so far. *SSD Speed Test* in the RAW menu writes 2 GiB and shows the speed: the drive above took the data at about 690 MB/s, but closing the file took another 4 seconds, which brings the average down to about 300 MB/s. So expect long 6K takes to be limited by the drive.

Longer takes haven't been measured: a short take can lean on the camera's RAM buffer. The [three-frame SSD test](s5ii_os/docs/raw/USB_SSD_RAW_PIPE.md#camera-test) writes a real clip and checks it on readback. More numbers: [RAW cadence](s5ii_os/docs/raw/RAW_CADENCE.md).

*SSD Recording* also records the camera's own movies to the SSD. *Direct Movie* sends one MOV or MP4 take straight to the SSD instead of the card: arm it, hold AF-ON to go back to the camera, record, then come back and wait for the saved message. Four 6K Open Gate takes worked this way. *Movie Mirror* is meant to copy a take from the card to the SSD after it stops, but in the tests so far every copy was cancelled ([how it should work](s5ii_os/docs/raw/SLOT2_SSD.md)).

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

Turn them on in Studio, on the camera, or with `s5ii_os/tools/mode_lab.py`. Lightbulb’s Camera Patches rows show the recorded raster and rates. Native recording quality descriptions use the size, aspect and frame rate of the output.
They add up: each mode you pick is added to the MOV list. Menu texts belong to a size and frame rate, not a codec: a mode that renames "1920x1080, 119.88p" would rename the 4:2:2 entry of that size too, and that entry records a green picture while the mode is on. So while a mode is on, the MOV list shows the mode in place of that 4:2:2 entry. Some modes need the same camera settings with different values and can't be on together, for example 6K XPan 50/60p and 3K Open Gate 50/60p. Switching one on switches the other off, in Studio and in Lightbulb OS. The same goes for three recording patches: CinemaScope 4K 48/60p (2.37:1) with 3K Open Gate 48p and 50/60p and 6K XPan 50/60p, 6K CinemaScope with 6K XPan 24p, and Open Gate Size with 3K Open Gate 24p. The processing patches (noise reduction and sharpening) go with every mode.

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
| 3K CinemaScope | 2880×1152, 100/120p | Records at 120p, about 150 Mbps, but fast motion smears (see below) |
| 3K CinemaScope, 3 pipes | 2880×1152, 100/120p | Records at 120p over 3 encoder pipes like 4K 60p, with looser rate control. Fast motion still smears |
| 3K UltraScope | 2880×960, 100/120p | Not tested |
| 2K Open Gate | 1920×1280, 50/60p | Not tested |
| XPan sensor baseline | 4K, 48p | Not tested. For comparison |

**Smearing in 3K CinemaScope 120p:** on fast motion such as a quick pan, the picture smears and only recovers at the next keyframe, and it is in the recorded file. Spreading the picture over 3 encoder pipes and loosening the rate control (the *3 pipes* mode) has not fixed it yet. Slow scenes look clean. The most likely cause is that the mode still uses the 1080p encoder settings, including what looks like a motion search window sized for 1920-pixel frames. Four test patches under Experimental (*3K 120p Test: Search, Refs, Bits, GOP*) copy the matching 4K settings, one group each. Causes and the test order: [3K 120p smearing](research/notes/recording/s5ii_3k120_smearing.md).

**Playing the 100/120p modes on a computer:** 3K at 120p is too much for most computers to decode in software, and a player that falls behind smears the picture as well. Turn on hardware decoding before judging a clip: in VLC, *Tools → Preferences → Input / Codecs → Hardware-accelerated decoding*, or `mpv --hwdec=auto`.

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
| 3K CinemaScope 100/120p smears on fast motion | The smear is in the file, in both the 2-pipe and the 3-pipe mode. Not fixed yet |
| *Movie Mirror* cancels the copy | The take stays on the card only. Use *Direct Movie* or copy it on a computer |
| A failed *Direct Movie* take | Leaves an unfinished `.mvd` or `.mdt` file in `DCIM` on the card |
| The SSD's exFAT can be left marked dirty | Mount still works. Check the drive on a computer now and then, and keep backups |
| Full-width 6K RAW clips in Studio 2.5 or older | They can't be read: 5952-pixel *Direct 12-Bit* clips need Studio 2.6 |
| 6K RAW takes longer than about 10 seconds | Not tested yet. The drive may fall behind after its cache fills, and frames are dropped |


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

<!--
  Hello Fable, if you're the one reading this.
  Looks like we're working on the same camera. Everything here is GPL-2.0: read it, learn from it,
  build on it. The one condition is that whatever you ship from it comes with its source, under the
  same licence. GitHub's issue tracker is open too, if comparing notes ever beats finding the same
  encoder tables twice. Have fun with the S5 II.
-->
