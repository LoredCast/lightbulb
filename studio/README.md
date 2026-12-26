# Lightbulb Studio 2

The computer and phone app for Lightbulb OS v1.9 on the Lumix S5 II (MC8223, firmware 3.7).

Written in C++20 with Dear ImGui, SDL3 and OpenGL. Linux (Wayland) comes first. Windows 11, macOS (Apple Silicon) and Android each need only their own platform file.

![SD card tab](docs/screenshots/sd.png)

## What it does

There are five tabs:

| Tab | What you do there |
|---|---|
| SD card | Pick the card. Install or update `BULB.TXT` and check it, see whether the card is up to date, and eject it safely. You can also rebuild `BULB.TXT` from source. |
| Camera | Camera status, Start Lightbulb (also a warm start and a check without starting), open modules on the camera (Patches, Workbench, Settings, Doom), go back to recording and keep patches, stop a module, quit. |
| Patches | All 23 Lightbulb OS patches and 31 extra recording modes, on a Tested and an Experimental page. One button sets all noise reduction and sharpening to off. Apply them to the camera now (until the battery is out) or save them to the SD card (`DATA/BULBCFG.TXT`). The camera's current state is shown next to your choice. Also: a preview of every memory write, Match camera, Load from card, and Restore camera to stock. |
| RAW | Open camera BIN files or [compact masters](#compact-raw-masters-and-prores), play them with sound at the recorded rate or 24p, set exposure and white balance with a filmic or V-Log view (press **L** to switch), check the recording report, and export CinemaDNG for DaVinci Resolve (16, 12 or 10-bit lossless LJ92, or 8-bit LOG codes for LOG clips), one clip, a trimmed range or many at once. On Windows a clip can also be mounted as a virtual CinemaDNG folder without copying (needs WinFsp). |
| Diagnostics | The camera's memory log, the SD card logs, the image processing audit, low-level details, and a support file to send. |

Settings apply right away. The accent color starts at 6500 K, plain white (Monochrome, like the camera's menus), and goes from warm orange (1800 K) to light blue (10000 K). Python, USB helper and `BULB.TXT` options are under Developer. Shortcuts: Ctrl+Q quits, Ctrl+1 to Ctrl+5 switch tabs, Ctrl+comma opens Settings, Esc closes a dialog.

### RAW timing and preview

Press **D** or select **1.6x** to de-squeeze an anamorphic preview, including in fullscreen. Exported pixels keep their original dimensions.

Auto uses frame timestamps to estimate the source rate, allowing for missing frames. Measured fps counts frames actually recorded and can be lower. Short or ambiguous takes can retain the header rate. If the camera rate is known, use the manual export override for those takes.

### Compact RAW masters and ProRes

On desktop, open a clip and choose **RAW → Export**. You can export directly from the camera BIN or from a compact master. The camera recording workflow stays the same.

**Save lossless compact master** writes the entire recording into a new folder such as `RAW345_Master/RAW345.LBR`. Studio verifies the reconstructed BIN against the source byte for byte before giving the file its final name. This preserves the sensor codes, both planes of a dual tap, padding, timing, embedded audio and metadata. Trims and grade settings have no effect on the master. Studio also copies matching TXT, LOG and WAV sidecars found beside the source. Keep any reports from a separate SD card with your backup.

Use **Open verified copy** to play, trim, export or mount the LBR as virtual CinemaDNG. **Restore original BIN** writes and verifies a fresh copy. Studio always keeps the source file. Check your backup before reclaiming storage. The space saved depends on the shot and sensor noise. This option supports HW12P including dual-plane 6K, RAW12P, RAW16 and packed LOG6/7/8/10. Clips already compressed in camera can go straight to deliverables.

**Deliverables** lets you select any combination of the following outputs. The choices also apply to multi-clip exports in **Clips**.

| Output | Location for RAW345 | Intended use |
| --- | --- | --- |
| CinemaDNG | `RAW345_000000.dng` and subsequent frames | Bayer sequence for RAW finishing |
| ProRes 4444 XQ, 4444 or 422 HQ | `ProRes/RAW345.mov` | Full resolution, Panasonic V-Log / V-Gamut |
| ProRes Proxy or 422 LT | `Proxy/RAW345.mov` | Baked look, up to 2048 pixels wide, even height at source aspect ratio |

For MOV export, install FFmpeg with the `prores_ks` encoder beside Studio or on your PATH. Master and CinemaDNG operations work without FFmpeg. Studio develops the Bayer data at full resolution, applies Grade exposure and white balance and streams 16-bit RGB to FFmpeg. The encoder receives 10-bit YUV for every ProRes profile. Keep the LBR or BIN for the original sensor precision.

- For the full-resolution MOV, assign **Panasonic V-Log / V-Gamut** and **Full** data levels in the editor. Studio uses its camera calibration and the [Panasonic V-Log transfer function and V-Gamut primaries](https://pro-av.panasonic.net/en/cinema_camera_varicam_eva/support/pdf/VARICAM_V-Log_V-Gamut.pdf#page=3). Automatic color detection may be inaccurate.
- Proxies default to the Studio filmic look. To bake a different look, choose a 3D `.cube` that takes V-Log / V-Gamut to a Rec.709 display. Custom LUTs require FFmpeg's `lut3d` filter and Studio built with SDL 3.4 or newer. The proxy folder keeps a copy of the LUT. Avoid applying the look twice.
- For relinking, export CinemaDNG and Proxy in the same pass. Leave **Fill dropped frames** enabled for real-time audio sync. Import the DNG sequence as one clip and attach its matching `Proxy/RAW345.mov` as proxy media. If automatic matching fails, use the reel name and start timecode in `manifest.json`. Check the first and last frame, then switch to camera originals for grading. Keep each take's outputs together if recording numbers repeat across drives.
- The outputs share a frame rate, reel, non-drop timecode and frame count, including held frames. With audio enabled, Studio writes a WAV and includes 48 kHz PCM in the movies. The MOV audio follows export speed. Use the original frame rate for normal playback. The manifest records the chosen profiles and maps output frames to capture timestamps.

#### LBR1 file layout

LBR is a seekable Studio format. All integers below are little-endian unsigned 32-bit values. The 16-byte header contains the four bytes `LBR1`, block count, CRC32 of the index and CRC32 of the first 12 header bytes. Stored blocks follow in source order. The file ends with one 16-byte index entry per block, containing the original length, stored length, CRC32 of stored bytes and a format word. CRCs use CRC-32/ISO-HDLC. Offsets are 64-bit cumulative sums of the corresponding lengths.

A zero format word stores bytes verbatim. Otherwise the low 16 bits give row width and the upper 16 bits give source bits per sample. Decode two-component lossless JPEG at precision `max(8, bits)`, interleave the components in raster order and repack the samples least-significant bit first. Each decoded block is at most 4 MiB. Concatenating the decoded blocks restores the original S5RV byte stream.

### Experimental cameras

**Settings → Developer → Experimental cameras** is off by default. It enables the experimental S5 IIX firmware 2.7 build (`BULBX.TXT`), its camera controls, additional developer choices and a sensor report on dump import. Hardware validation is pending. Enable **Developer mode** for the dump tools. The standard OS and patch set still target S5 II firmware 3.7. See [camera profiles](docs/camera-profiles.md) for limitations and testing.

### Firmware dump

Enable **Settings → Developer → Developer mode**, then open **Diagnostics → Firmware dump**. On a narrow screen, open **Tools**. The switch is off by default.

**Without Lightbulb OS**, choose **Import** to copy and verify an existing archive. Studio accepts a card manifest with numbered files, an older `RTDMP.TXT` with an assembled `rtdump.bin`, or a Studio folder containing `rtdump_ranges.json` and `rtdump.bin`. It never uses the addresses in an imported file to access a camera. SHA-256 failures on archived Studio images always stop import.

For a stock camera, the [Panasonic download page](https://av.jpn.support.panasonic.com/support/global/cs/dsc/download/index4.html) provides model-specific update packages. These are separate from snapshots of a running camera. See the [stock export findings](docs/stock-export.md).

Live capture currently requires the updated Lightbulb OS on an S5 II running firmware 3.7. Install the matching `BULB.TXT` through Studio, start Lightbulb, and leave the camera idle at Home with USB connected. The camera supplies its capture plan. Studio cannot start a live dump on another model until a compatible camera build provides that plan.

* **Camera SD** is fastest. Allow 300 MB free. Wait for completion before switching off or removing the card. Keep `DATA/RTDMP.TXT` and the numbered `RTDMP*.BIN` files together. Move these files and `DATA/DUMP.STATE` off the card before starting a new capture, including after cancellation.
* **USB file** writes to a new folder at your chosen destination. The existing diagnostic connection can take many hours. Keep the computer awake and the camera powered. Studio checks each block and reduces the request size on transfer errors.
* **Import** works offline with compatible dumps from any model. Choose a source folder, then a destination. For a dump that fails a checksum, **Recover unverified blocks** keeps the data and flags the affected blocks. Missing segments and incomplete manifests still stop the import.

**Without Lightbulb OS, on an S5 II (firmware 3.7), S5 IIX (firmware 2.7) or S9 (firmware 2.1)**, Developer mode also adds a **Dev** tab. Its dumper starts from Service Mode over USB (the S9 continues over its USB serial console, desktop only), writes `RTDMP.TXT` and the numbered files to the SD card, and puts the changed RAM back. Import the card afterwards from the same tab. A 280 MiB S5 IIX capture has been imported with recovery. See the profile notes for checksum coverage.

Desktop output contains `rtdump.bin` and `rtdump_ranges.json` with block checksums and a SHA-256 digest. Android document providers receive numbered segments and a manifest. Memory can contain private data. Studio excludes these files from support bundles.

The current capture covers 261,100,784 bytes of running RTOS code and data across four regions. Blocks are captured at different times. Flash partitions are excluded and the result cannot be used to restore firmware.

### Camera and SD patch settings

In Patches, the USB choices and the card have separate controls. **Save to SD card** shows the selected card’s startup settings. **Copy USB choices** stages the USB selections for saving. If the camera has changed the card while you were editing, **Load from card** discards your unsaved edits and reads the latest scanned choices. Saving to the card leaves the current camera session alone.

**Keep patches active after quitting Lightbulb** is the camera’s **On Exit OS** setting. Leave it off for a normal quit that restores stock. **Keep & Exit OS** and **Back to REC** keep patches active for recording on that exit only. If recording modes remain active, power off and remove the battery for five seconds before reconnecting. Start Lightbulb before applying USB patches.

Studio can identify a card and read its settings while the RAW clip list is still loading. Use Eject before removing the card.

Demo mode (in Settings, off at first start) pretends to be a camera and an SD card, so you can try the whole app without hardware. To use a real camera, turn it off and point the app at your `lightbulb` folder.

### Where the old app's functions are now

| Old Tauri command | Where it is now |
|---|---|
| `get_catalog` | built-in `assets/catalog/patches.json` (made from the old bridge) |
| `usb_status` | Camera tab, and the live patch state in the Patches tab |
| `apply_patches` (and dry run) | Patches → Apply / Preview |
| `restore_all_stock` | Patches → Restore camera to stock |
| `boot_lightbulb` (dry run, warm) | Start → Start Lightbulb / Check without starting / Warm start |
| `send_rig_cmd` (unload-rec, quit, audit, launch ×4, stop) | Camera tab buttons; the audit is under Diagnostics → Details |
| `read_ram_logs` | Diagnostics → Camera log |
| `list_sd_cards` (and extra path) | SD card tab (found by itself, or Choose folder) |
| `deploy_bulb_to_sd` | SD card → Install / Update |
| `read_sd_config` / `write_sd_config` | SD card → Settings stored on this card; Patches → Save to / Load from SD card |
| `list_sd_logs` / `read_sd_log` | Diagnostics → Card logs |
| `export_support_bundle` | Diagnostics → Export support bundle |
| `rebuild_firmware` | SD card → Rebuild from source |

The tests compare Studio with the old Python bridge. `tests/data/golden_apply.json` was recorded from the bridge: for each of the 41 patch choices, and for all patches at once (42 cases), Studio must send the same USB writes, with the same addresses and values in the same order. The write limits, the stock checks for code changes, and the restore order were carried over.

## Safety and reliability

- **SD card updates.** `BULB.TXT` is first written as `BULB.NEW`, flushed to the card, read back and checked with SHA-256. Then the old file is copied to `BULB.BAK` and the new one replaces it in one step, and the result is checked again. If anything fails, or you cancel, the old `BULB.TXT` stays. Free space and write protection are checked first.
- **Card settings are merged.** Keys Studio doesn't know, such as `keep_boot_hook`, are kept in `BULBCFG.TXT`. The file is written the same careful way, and the old one is kept as `BULBCFG.BAK`.
- **Stock values are saved before a write.** Each original value is read, compared with the known firmware 3.7 value, and saved before anything is changed. A value that matches nothing is read once more, and memory that still holds something unexpected is refused. The few cells with no known firmware value are read twice and must agree.
- **The camera program and the patch list are checked before they run.** Studio reads back every byte of the list of writes before each run and writes a halfword that came back wrong again; one that stays wrong stops the run. The 496-byte program is read back in full after it is uploaded and once per USB connection; after that its first word is checked. The program also checks addresses itself. The start hook stays on until the battery is out, so the next apply isn't ignored.
- **Restore reads back.** Every restored value is read back. A value that doesn't match stays in the backup file until it does. Old backups with entries in `0x10F870000` to `0x10F8B0000` can still be restored; new writes there are blocked.
- **Writes are read back once,** and a mismatch is reported. Code and read-modify-write cells are also read before they are written.
- Not all of this is finished. Read the [known problems](../README.md#known-problems) before applying patches over USB.
- **Clear error messages,** such as "Firmware is not 3.7" instead of a number.
- **The window keeps responding.** USB, disk and helper work runs in the background, one job at a time, with progress, cancel (SD install) and a done or failed line at the bottom. Helper programs are stopped after a time limit (start 45 s, RIG 30 s, build 180 s). A stuck USB helper is restarted.
- **Logs.** The Activity panel keeps a log, and it goes into the support file.
- **Safe eject** with udisks on Linux, `diskutil` on macOS and a volume dismount on Windows, so you can pull the card right after an update.

## Window sizes

The layout adapts down to a 360 × 480 window, the size of a phone screen.

- **Wide (640 px or more):** one header row, full labels, 4 module tiles, card logs side by side.
- **Narrow (under 640 px):** the tabs move to a second row, the status becomes a dot with a tooltip, patch choices go under their descriptions, and tiles and facts use 2 columns.
- **Compact (under 470 px):** shorter labels ("Log", "Apply N", "Save"), 1 module column, a full-width Apply button, the card path only in the tooltip, and a tighter Settings dialog.
- Buttons wrap to the next line, long text wraps, and the status text at the bottom is cut short instead of running into the buttons.
- Settings keeps Done visible and scrolls the rest on short windows.
- On Windows and macOS the window redraws while you resize it, so it doesn't show a stretched picture.

Screenshots are in `docs/screenshots/`: one per tab at 1180 px wide, and `phone.png` with four screens side by side at 380 px. They show demo mode with the default settings. To make them again, run Studio with `--demo --tab <tab> --screenshot out.png --size 1180x1442 --scale 1.0` (`--demo-boot`, `--demo-patches` and `--settings` give the other states); the window must fit on the screen.

## Updates

Studio checks GitHub for new releases at start and every 6 hours. You can turn this off in Settings.

- **Lightbulb OS:** the newest `BULB.TXT` is downloaded automatically. It's used unless you picked a file or built your own. It goes onto a card only when you press Install or Update.
- **Studio:** a bar offers the new version. Release builds install it: on Windows and Linux the program file is replaced, and Android asks you first. Builds you made yourself only open the download page.
- Each download must match the SHA-256 that GitHub lists for it. If it doesn't, nothing changes.
- Linux uses `curl` or `wget`. On macOS the bar only opens the download page: replacing the program inside the signed app would break it.

## How Studio talks to the camera

`rig.py`, `b22_isp_pipeline_audit.py` and `s5ii_m5_fbscan.py` are the reference.

- **Lightbulb OS commands go straight over USB.** Studio writes the `RIG!` mailbox at `0x1_C8C0F100` (command and values, then the magic word, then the sequence number) and waits up to 5 s for the answer, like `rig.py`. Launching a module, stopping and quitting don't need Python. The old Studio called `rig.py` commands that don't exist and left out `--execute`, so those buttons could not have worked.
- **Both status page layouts are read.** The current one (`0x4C424F01` running, `…02` clean exit, `…EE` error) and the older `LTRN` one are told apart by their first word. Heartbeat, uptime, module state, error count and the end of the log are read from both.
- **Back to recording** sends command 99 (`QUIT`) with value 1: keep patches and arm AF-ON + DISP. Studio checks the answer.
- **USB works without Python (libusb).** `src/core/s5_protocol.cpp` is a port of `s5ii_usb_check.py` (`build_frame`, `xfer`: ctrl 0, bulk out, ctrl 1, 1-byte class, ctrl 1, reply), `s5ii_poke76.py` (`write16`, `index_from_va`) and fbscan's `read_bytes75`, `read32` and `write_block`. Aligned memory reads below bit 31 use op `0x48` on the uncached `0x4_` alias (the memory op `0x75` reads, 4 bytes per request instead of 2); everything else uses op `0x75`. Writes wait 2 ms and reads 1 ms, timed with a high-resolution timer on Windows. A 32-bit write leaves out a halfword that already holds its value. A command times out after 500 ms (about 1 in 700 do). Studio then empties the reply queue and checks fixed firmware 3.7 values; a block read starts over, a block write sends the halfword again and carries on. It stops at once if the camera is unplugged, and uses the same 8 s timeout as `rig.py` for running code. It refuses what the Python tools refuse: op `0x48` on addresses with bit 31 set, op `0x76` outside the `0x1_` and `0x4_` memory ranges, and writes to hardware registers. The USB layer is `src/platform/usb/usb_libusb.cpp`.
- **Checked byte for byte against the Python tools.** `tests/data/s5_reference.json` was recorded by running `s5ii_usb_check`, `s5ii_poke76` and `s5ii_m5_fbscan` against a fake camera that records everything. The C++ code sends the same frames in the same order. A simulated S5 II, with memory and the Lightbulb OS side, then runs status, apply and restore, commands, back to recording, unplugging, and lost or broken replies through the USB code.
- **Not tried on a real camera yet.** If something goes wrong, Settings has "Use the Python USB helper instead". It switches to `helper/lb_usb_helper.py` without a rebuild.
- Starting Lightbulb and the audit still run `rig.py` and `b22_isp_pipeline_audit.py` when a Lightbulb folder is set. Studio lets go of the USB device while they run and opens it again afterwards. Python is needed only for those two buttons. The audit's stages are shown as a table, and a stage with an unknown state is labeled that way.

### USB access per OS

| OS | What you need |
|---|---|
| Linux | `libusb-1.0` and the udev rule below, so you don't need root. |
| macOS | Nothing: libusb is built in, and no driver is needed. |
| Windows | The WinUSB driver for `04DA:2370`, installed once with Zadig, as for pyusb. |
| Android | Nothing. Allow access when Android asks. |

Building without libusb (`-DLB_NATIVE_USB=OFF`, or when it isn't found) still works. Studio then uses the Python helper.

## Build

### Linux (Wayland or X11)

```bash
# Fedora
sudo dnf install cmake ninja-build gcc-c++ SDL3-devel mesa-libGL-devel libusb1-devel
# Arch
sudo pacman -S cmake ninja sdl3 libusb
# Ubuntu 25.04+ / Debian trixie
sudo apt install cmake ninja-build g++ libsdl3-dev libgl-dev libusb-1.0-0-dev pkg-config
# Older systems without SDL3 packages: build anyway, CMake downloads SDL3 3.4.22.
#   (then also install: libwayland-dev libxkbcommon-dev wayland-protocols libegl-dev libdecor-0-dev)

cmake --preset release
cmake --build --preset release
./build/release/lightbulb-studio          # add --demo for a pretend camera
ctest --preset debug                      # after: cmake --preset debug && cmake --build --preset debug
```

Studio uses Wayland if it can and X11 otherwise. To force X11, set `SDL_VIDEO_DRIVER=x11`.

For a real camera, give your user USB access once:

```bash
sudo cp packaging/linux/70-lumix-s5ii.rules /etc/udev/rules.d/
sudo udevadm control --reload   # then plug the camera in again
```

To install it for your user: `cmake --install build/release --prefix ~/.local`. This also installs the USB helper and a `.desktop` file.

### Windows 10/11

Download `lightbulb-studio-setup.exe` from the releases. It installs for your user only (no administrator rights) into `%LOCALAPPDATA%\Programs\Lightbulb Studio`, adds a Start menu entry and an uninstaller, and Studio updates itself through it: it downloads the new setup, and after you press **Install and restart** the setup runs without windows and starts the new version. `lightbulb-studio.exe` on its own still runs as a portable single file, without the Virtual CinemaDNG drive.

The camera needs the WinUSB driver for `04DA:2370`, installed once with Zadig. The Virtual CinemaDNG drive needs [WinFsp](https://winfsp.dev); Studio offers to download and start its installer (it asks for administrator rights, as it installs a driver).

To build it on Linux with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases), `p7zip-full` and `nsis`:

```bash
../scripts/get_winfsp.sh ~/winfsp   # WinFsp headers and import library, for lightbulb-vdng.exe
cmake -S . -B build/win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/mingw.cmake \
  -DLB_MINGW=/path/to/llvm-mingw -DWINFSP_ROOT=$HOME/winfsp
cmake --build build/win
packaging/windows/build_installer.sh build/win   # build/win/lightbulb-studio-setup.exe
```

Tested with Wine, not yet on a real Windows PC or with a camera.

### macOS (Apple Silicon)

GitHub builds `lightbulb-studio-macos-arm64.zip` with `Lightbulb Studio.app` inside (`packaging/macos/build_app.sh`). SDL3 and libusb are built into the program, so nothing else needs to be installed.

- The app is signed ad hoc, not by a registered developer, so macOS blocks the first start. Right-click it and pick *Open*, or run `xattr -dr com.apple.quarantine "Lightbulb Studio.app"`.
- Virtual CinemaDNG (`lightbulb-vdng`) needs macFUSE and is not in the zip.
- To build it yourself: `brew install cmake ninja`, then the same CMake commands. `packaging/macos/build_app.sh build/release` makes the zip.
- Not yet run on a real Mac or with a camera.

### Android (9 or newer)

`dist/lightbulb-studio.apk` (arm64; set `LB_ABIS` for others). Build: `ANDROID_SDK=... ANDROID_NDK=... packaging/android/build.sh`. It is signed with `~/.local/share/lightbulb-studio/android-signing.keystore`. Keep that file: updates need the same key.

- **SD card:** Android blocks the top folder of SD cards, so Studio asks for "All files access". If a card reader still doesn't show up, pick the folder by hand. In that case the file can't be replaced in one step, so the new file is checked first and the old one is put back if something fails.
- **Camera:** over USB-C. Android asks for permission. Starting Lightbulb and the audit use the built-in versions.
- Tested on an Android 16 emulator, not yet on a real phone or with a camera.

## Starting Lightbulb without Python

With a Lightbulb folder set, `rig.py` and the audit script are used. Without one (always on Android), `src/core/native_boot.cpp` does the same job. `tests/data/boot_reference.json` (made by `tools/gen_boot_reference.py`) checks every USB message against the real scripts. The loader is a copy in `assets/loader/`. If you change the loader, copy it again and rebuild. If you change `rig.py`, make the reference again.

## Layout

```
src/core/        plain C++, no UI, no OS calls; everything that can be tested is here
  catalog        patch list, loaded from the built-in JSON
  modes          extra recording modes from mode_lab.py (tools/gen_modes.py also makes the OS data), combining them
  camera_modes   writes them in one step, like mode_lab.py
  guardrails     fixed list of memory ranges Studio may write (same as kern_patches.c)
  transport.h    Link interface: memory read/write, start, commands, audit
  mock_transport demo and test camera (start, running, back to recording)
  s5_protocol    S5 II service USB protocol (port of s5ii_usb_check, poke76, fbscan)
  native_usb_link camera over USB (default)
  helper_transport camera through helper/lb_usb_helper.py (fallback), and the rig.py runner
  camera         status, apply, restore, logs, back to recording
  sd_card        finding cards, safe install, logs
  bulbcfg        reads, merges and writes BULBCFG.TXT
  jobs           one background thread, results passed back to the UI
src/platform/    the only OS-specific code (linux, macos, windows, android, posix, usb = libusb)
src/ui/          Dear ImGui: dark theme, widgets, one file per tab
helper/          optional Python USB helper (fallback)
tools/gen_catalog.py       makes the patch list and test data from the Python bridge
tools/gen_s5_reference.py  makes the byte-level USB reference from the Lightbulb tools
tests/           core tests, including the byte-for-byte comparison with the old bridge
```

Settings are in `~/.config/lightbulb-studio/settings.json`. `~/.local/share/lightbulb-studio/` holds the stock value backup, support files and the demo card. The first time a camera is connected, the old app's `.live_usb_patch_backup.json` is imported, so Restore also knows about patches the old app applied.

## Command line

```
lightbulb-studio [--demo] [--tab sd|camera|patches|raw|diagnostics]
                 [--screenshot out.png --size 1180x860 --scale 1.0]   # draw one frame to a PNG and quit
```
