# Lightbulb

<a href="https://liberapay.com/lored/donate"><img alt="Donate using Liberapay" src="https://liberapay.com/assets/widgets/donate.svg" height="24"></a>
<a href="https://liberapay.com/lored/"><img alt="Liberapay patrons" src="https://img.shields.io/liberapay/patrons/lored.svg?logo=liberapay" height="24"></a>

Custom RAM-only software and research for the **Panasonic Lumix S5 II** (DC-S5M2), firmware **3.7** only.

**Guides and quirks: [loredcast.github.io/lightbulb](https://loredcast.github.io/lightbulb/)** (source in [`site/`](site/)).

![Lightbulb OS home menu on the camera](s5ii_os/docs/screenshots/home.png)

| Part | What it is |
|---|---|
| [Lightbulb OS](s5ii_os/) | Runs on the camera: RAW video, SSD recording, patches, tools and Doom |
| [Lightbulb Studio](studio/) | Desktop/Android app (Linux, Windows, macOS, Android) to install, launch, patch and export RAW |
| [Research](research/) | Findings and failed experiments |
| [Tools](tools/) | Python USB utilities |

> [!WARNING]
> Experimental. Firmware 3.7 only — addresses differ on every other version and model. Changes live in RAM and clear after pulling the battery for 5 seconds (power-switch off is not enough). A crash can ruin a take; see [recovery](s5ii_os/docs/status/RECOVERY.md).

> [!CAUTION]
> These tools modify RAM only, so a battery pull should undo everything, but no absolute guarantee can be given. Do not use this on critical work if you are uncomfortable with that risk.

## What works

| Feature | State |
|---|---|
| Run custom code in RAM, hide/return via **AF-ON hold (0.5 s)** (Stable Display) | **Works** |
| **6K Hardware-Compressed 12-bit Lossless RAW (`HW_RCM12`, 0% CPU)** to USB 3 SSD | **Works** — 6K Open Gate (5952×3968) & all 6K/5K/4K 1:1 crops at 24p (~100–305 MB/s; 0 drops on crops) |
| **Live Hardware-Compressed RAW (`HW_RCM12` / `HW_RCM14`)** | **Works** — 4K 48p & 3K 24p (B2B0 live pipe) |
| **Uncompressed 12-bit Direct RAW (`HW12P`)** to USB 3 SSD | **Works** — 6K 2.39:1, 5K 2.39:1, 4K DCI, 4K 2.39:1 at 24p |
| **SD-card RAW (`S5RAW 2`)** | **Works** — 3K 2.39:1 at 24p on fast SD cards; 3K Open Gate 24p on SSD |
| **Direct Movie** (stock MOV/MP4 straight to USB-C SSD) | **Works** in tested 4K / 4K 48p / 6K takes |
| **All-Intra 4K / C4K** (400 / 600 / 800 Mbps) | **Works** — tested at 25p, 50p and 59.94p (needs V90 for 600+) |
| **Full-sensor custom H.265 modes** | **Works** — 6K XPan 2.40:1 & 8:3 (48p), 3K OG (48p), FF 12-bit 4K (48p), 2K OG (120p) |
| **NR & Sharpening bypasses** | **Works** (most visible at high bitrates) |
| **Studio RAW player & export** (CinemaDNG, V-Log ProRes, LBR masters) | **Works** — includes 1:1 zoom (`Z`), 1.6× de-squeeze (`D`), folder scan progress |
| **3K Open Gate 50/60p** (`3k_og_60p`) | **Avoid 50p** — shutdown reported; shares 4K size code; use 48p instead |
| **3K CinemaScope / XPan 119.88p** | **Works** — smearing on motion is fixed ([why](research/notes/recording/s5ii_3k120_smearing.md)); UltraScope and 100p not retested yet |
| **3K Open Gate 96/100p, 3K XPan / CinemaScope / UltraScope 96p** | **Avoid 95.90p** — the camera shuts off when recording starts ([details](research/notes/recording/s5ii_fhd_96p_sensor_timing.md)); 100p not tested yet |
| **Full HD All-Intra 25p/50p** | **Broken** — green noise (23.98p / 29.97p / 59.94p are clean) |
| **Movie Mirror** (copy card → SSD after recording) | **Not working yet** — copies cancel |
| **Persistent install across battery pull** | **Not yet** |

## Screenshots

| Noise reduction patches | Recording modes |
|---|---|
| ![Camera Patches, NR tab](s5ii_os/docs/screenshots/patches_nr.png) | ![Camera Patches, MODES tab](s5ii_os/docs/screenshots/patches_modes.png) |
| **Settings** | **SSD Recording** |
| ![Settings](s5ii_os/docs/screenshots/settings.png) | ![SSD Recording menu](s5ii_os/docs/screenshots/ssd.png) |

![Lightbulb Studio](studio/docs/screenshots/patches.png)

## RAW video

| RAW mode over live view | RAW VIDEO menu |
|---|---|
| ![RAW live view on the camera](s5ii_os/docs/screenshots/raw_live.jpg) | ![RAW VIDEO menu on the camera](s5ii_os/docs/screenshots/raw_menu.png) |

*Direct RAW Video* writes `DATA/RAWnnn.BIN` (SD) or `RAWnnn.BIN` (USB-C SSD root) with a `.TXT` report and `.LOG`. Specs: [S5RAW 2](s5ii_os/docs/raw/S5RAW2_SPECS.md) and [HW RCM](s5ii_os/docs/raw/HW_RAW_COMPRESSION.md). The menu filters codecs and crops to match the selected *Sensor Tap*.

| Sensor Tap | Available Codecs | Typical Use |
|---|---|---|
| **6K Full Readout** (5952 px) | `HW RCM 12-Bit` (default, 0% CPU lossless), `Direct 12-Bit`, exp. `LOG10`/`LOG8` | 6K Open Gate & 6K/5K/4K 1:1 crops to USB 3 SSD |
| **6K → 3K Oversampled** (2976 px) | `S5RAW 2` (12-bit lossless / Auto / HQ / STD / CMP / V30) | Sharper 3K 2.39:1 (24p on SSD) |
| **Live (3K / 4K)** (`SRO0_BIN`) | `HW RCM 12/14-Bit`, `S5RAW 2`, `Direct 12-Bit`, exp. `LOG10`/`LOG8` | Live 4K 48p / 3K 24p & SD card recording |

- **HUD controls:** `REC` starts/stops (learnable in *Settings → REC Button*); half-shutter dismisses MF Assist zoom both in standby and during a take; `LEFT`/`RIGHT` toggle waveform / false color; optional Red REC Frame (`Off / Full 3:2 / Crop`).
- **6K selected but RAW says M12 or WAIT?** Set MOV 6K 3:2 FULL in Creative Video M, enable **Video → Focus → [Continuous AF](https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2/html/DC-S5M2_DVQP2839_eng/0079.html) → MODE2**, and check *Sensor Tap* for **6K live** (see [#18 steps](s5ii_os/docs/status/RECORDING_VALIDATION.md#18--6k-selection-with-3k-live-view)).

![RAW tab in Lightbulb Studio](studio/docs/screenshots/raw.png)

### USB-C SSD

Tested with a SanDisk Extreme 1 TB at **USB 3 speed**. Mount from *Direct RAW Video → USB SSD* or *SSD Recording → Mount USB SSD*, record with *Stream (USB SSD)*, and **unmount before unplugging**. Use a backed-up drive (`DATA/USBSSD.TXT` holds the mount log).

| Mode (USB 3 SSD) | Size | Measured |
|---|---|---|
| **HW RCM 12-bit lossless** | 6K Open Gate 5952×3968 | **~24 fps** (~304 MB/s, 0% CPU) |
| **HW RCM 12-bit lossless** | 6K 2.39:1 / 5K 2.39:1 / 4K DCI / 4K 2.39:1 | **24.0 fps, 0 drops** (~101–220 MB/s) |
| **Direct 12-Bit (`HW12P`)** | 6K 2.39:1 / 5K 2.39:1 / 4K DCI / 4K 2.39:1 | **24.0 fps, 0 drops** (~250–545 MB/s) |
| **S5RAW 2 Lossless** | 3K Binned OG / 6K→3K 2.39:1 | **24.0 fps** (~62–67 MB/s) |

![Full-width 6K CinemaScope 12-bit RAW frame with 100% crops](s5ii_os/docs/screenshots/raw_6k_scope.jpg)

Studio plays RAW clips with sound, exports CinemaDNG (lossless LJ92 or uncompressed), saves verified lossless `.LBR` masters, and exports V-Log ProRes / 2K proxies ([details](studio/README.md#compact-raw-masters-and-prores)).

## Patches & extra recording modes

Every patch defaults to Stock and lives in RAM (volatile). Experimental/untested items stay hidden until unlocked in *Settings*.

- **NR & Sharpening:** Turn off 3DNR alpha, luma NR, edge NR, chroma NR (live/offline), and H/M/L sharpening in one click (*Master Preset* on camera or in Studio). Additional untested filters (spatial NR, CSY, LPF, edge dot-noise, TDN weight) are under Experimental.
- **Sizes, bitrates & limits (mostly untested):** 6K CinemaScope (5952×2512), CinemaScope 4K 48/60p, Open Gate sizes, 300/400 Mbps bitrates, and removing the 30-min 5.9K/6K limit.
- **Full-sensor H.265 modes:** 6K XPan 2.40:1 & 8:3 (48p), 3K Open Gate (48p), Full-Frame 12-bit 4K (48p), and 2K Open Gate (120p) are tested; *3K CinemaScope 120p* still smears on fast motion ([details](research/notes/recording/s5ii_3k120_smearing.md) — use hardware decoding like `mpv --hwdec=auto` when reviewing). Conflicting modes auto-disable each other.
- **All-Intra (10-bit H.264 4:2:2):** 4K/C4K 400, 600 and 800 Mbps are tested (25p/50p/59.94p); 600+ Mbps needs a V90 card. Full HD 25p/50p All-I produces green noise.

## Known problems

- **3K CinemaScope 100/120p** smears in-file on fast pans (both 2-pipe and 3-pipe modes).
- **Movie Mirror** cancels copies; use *Direct Movie* or copy on a computer. Failed *Direct Movie* takes can leave `.mvd`/`.mdt` stubs on the card.
- **USB-C SSD exFAT** can be marked dirty after a crash/unplug; back up important files and check the drive occasionally.
- **USB patching** can time out on slow links; on-camera patching is faster, and reconnecting USB clears most glitches.
- **Old backups / legacy scripts:** `b19_tdnr_scale_test.py` and `b20_tdnr_floor_probe.py` still target fixed settings — do not run with `--execute`.
- **Long 6K RAW takes** depend on the SSD's post-SLC write speed.

## Try it

Without a camera: open Studio and enable **Demo mode** in Settings.

With a camera:
1. Download Studio from the Releases page and let it install Lightbulb OS onto your SD card.
2. Boot the camera in Service Mode (hold **PLAY + AF-ON** at power-on until the message clears; see the [service study](docs/S5II_BOOT_AND_SERVICE_STUDY.md)).
3. Connect USB and click **Start Lightbulb** (WinUSB on Windows / udev rule on Linux: [Studio guide](studio/README.md#usb-access-per-os)).

## Build

```bash
scripts/get_freedoom.sh        # free game data for tests
make -C s5ii_os all            # builds s5ii_os/build/BULB.TXT and runs safety checks
cd studio && cmake --preset release && cmake --build --preset release
```

CI builds and tests every push and PR. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Not in this repo & license

No Panasonic firmware, full memory dumps, disassembly listings, or recordings are included.
[GPL-2.0-or-later](LICENSE) (includes Doom). Third-party components: [THIRD_PARTY.md](THIRD_PARTY.md).
Support: [Liberapay](https://liberapay.com/lored/donate). Not affiliated with Panasonic — research purposes only.

<!--
  Hello Fable, if you're the one reading this.
  Looks like we're working on the same camera. Everything here is GPL-2.0: read it, learn from it,
  build on it. The one condition is that whatever you ship from it comes with its source, under the
  same licence. GitHub's issue tracker is open too, if comparing notes ever beats finding the same
  encoder tables twice. Have fun with the S5 II.
-->
