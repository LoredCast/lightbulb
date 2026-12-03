# Lightbulb Studio 2

Native rewrite of Lightbulb Studio, the desktop companion for **Lumix S5 II (MC8223 FW 3.7)** running **Lightbulb OS v1.4**.

C++20 with **Dear ImGui** on **SDL3 + OpenGL**. It is built for Linux/Wayland first. The code is split so that Windows 11, macOS (Apple Silicon) and Android only need their own platform file.

![SD card tab](docs/screenshots/sd.png)

## What it does

There are four tabs:

| Tab | What you do there |
|---|---|
| **SD card** | Pick the card. Install or update `BULB.TXT` (with verification), see whether the card is up to date, eject it safely. You can also rebuild `BULB.TXT` from source. |
| **Camera** | Camera status, **Start Lightbulb** (with warm start and a dry-run check), open modules on the camera (Patches, Workbench, Settings, Doom), go back to REC and keep patches, stop a module, quit. |
| **Diagnostics** | The RAM log, the SD card logs, the ISP audit, low-level details and the support-bundle export. |
| **Patches** | All 22 Lightbulb OS patches and 28 extra recording modes, in a *Tested* and an *Experimental* page. One button sets all noise reduction and sharpening to off. You can apply them to the camera now (live, until the battery is out) or save them to the SD card (`DATA/BULBCFG.TXT`). The camera's live state is shown next to your choice. There is also a dry-run preview of every memory write, *Match camera*, *Load from card*, and *Restore camera to stock*. |

**Settings** apply right away. The accent color slider goes from warm orange (1800 K) through white (6500 K) to light blue (10000 K). Python, USB helper and BULB.TXT options are under *Developer*. Shortcuts: Ctrl+Q closes the app, Ctrl+1 to Ctrl+4 for tabs, Ctrl+comma for Settings, Esc to close a dialog.

**Demo mode** (Settings, off at first start) simulates the camera and an SD card, so you can try the whole app without touching hardware. Turn it off in Settings and point the app at your `lightbulb` checkout.

### Everything from the old backend is carried over

| Old Tauri command | Where it is now |
|---|---|
| `get_catalog` | embedded `assets/catalog/patches.json` (generated 1:1 from the old bridge) |
| `usb_status` | Camera tab hero + facts, live patch state in the Patches tab |
| `apply_patches` (+ dry run) | Patches → Apply / Preview |
| `restore_all_stock` | Patches → Restore camera to stock |
| `boot_lightbulb` (dry run, warm) | Start → Start Lightbulb / Check without starting / Warm start |
| `send_rig_cmd` (unload-rec, quit, audit, launch ×4, stop) | Camera tab buttons; audit is under Diagnostics → Details |
| `read_ram_logs` | Diagnostics → Camera log |
| `list_sd_cards` (+ extra path) | SD card tab (auto-detect + *Choose folder*) |
| `deploy_bulb_to_sd` | SD card → Install / Update |
| `read_sd_config` / `write_sd_config` | SD card → *Settings stored on this card*; Patches → Save to / Load from SD card |
| `list_sd_logs` / `read_sd_log` | Diagnostics → Card logs |
| `export_support_bundle` | Diagnostics → Export support bundle |
| `rebuild_firmware` | SD card → Rebuild from source |

**Parity is tested.** `tests/data/golden_apply.json` was recorded from the original Python bridge. For every one of the 41 patch choices, plus all patches at once (42 cases), the native code must issue *exactly* the same sequence of USB writes (address and value). Guardrail windows, stock checks for CODE32 and the restore order are all ported.

## Reliability changes

- **SD writes can't brick the card.** `BULB.TXT` is written to `BULB.NEW`, flushed (`fsync`, or `F_FULLFSYNC` on macOS), dropped from the page cache on Linux, then read back from the card and SHA-256 checked. After that the old file is copied to `BULB.BAK`, the new one is swapped in atomically, the directory is synced, and the final file is verified again. If anything fails or you cancel, the previous `BULB.TXT` stays in place and the temp file is removed. Free space and read-only cards are checked before writing.
- **BULBCFG.TXT is merged, not clobbered.** Keys the app doesn't know (for example `keep_boot_hook`) are kept. It is written with the same verified, atomic procedure and the old file is kept as `BULBCFG.BAK`.
- **Stock values are read twice and verified before they are overwritten.** Each original cell is read twice (`r1 == r2`), checked against known FW 3.7 stock values (so already-patched or unexpected memory is never mistaken for stock), and saved atomically before the first write.
- **Commit program and staged writes are verified in full.** Before triggering `op 0x66`, every byte of the 496-byte V8 commit stub in the code cave and every byte of the staged address/value list are read back. The commit stub also checks address bounds on-camera, and the `op 0x66` hook stays armed until a battery pull to avoid I-cache staleness on follow-up applies.
- **Restore verifies every cell.** Restore reads back every restored cell and keeps any unverified cell in the backup file until it reads back matching stock. Legacy backups with older `0x10F870000..0x10F8B0000` entries can still be restored, while new writes to that EEPROM-mirror region are blocked.
- **Every live write is read back.** A mismatch is reported, and the first USB failure stops the operation with a clear message instead of carrying on. See also [known problems](../README.md#known-problems) in the main README before applying patches over USB.
- **Preconditions are explained.** "Firmware is not 3.7" instead of a hex dump.
- **The UI never freezes.** All USB, disk and child-process work runs on one worker thread, one job at a time, with progress, cancel (SD install) and a clear done/failed line in the footer. Child processes have hard timeouts (boot 45 s, RIG 30 s, build 180 s), and a hung USB helper is killed and restarted.
- **Everything is logged.** The Activity drawer keeps a log, and it goes into the support bundle.
- **Safe eject** (udisks on Linux, `diskutil` on macOS, a volume dismount on Windows) so the card can be pulled right after an update.

## Responsive layout

The UI reflows instead of clipping, down to a 360 x 480 window (phone sized), so it is ready for Android later.

- **Wide (column 640 px or more):** one header row, full labels, 4 module tiles, side by side card logs.
- **Narrow (under 640 px):** the tabs move to a second header row, the status pill becomes a dot with a tooltip, the patch choices drop under their descriptions, the module tiles go to 2 columns and the facts table to 2 columns.
- **Compact (under 470 px):** shorter labels ("Log", "Apply N", "Save"), 1 module column, a full width Apply button, the card path is hidden (it is in the tooltip), and the Settings dialog uses tighter padding.
- Buttons flow onto the next line when they don't fit, long text wraps, and the footer measures its buttons first so the status text is clipped instead of overlapping.
- Settings keeps Done pinned and scrolls the form on short windows.
- On Windows and macOS the window keeps redrawing during a live resize drag (an SDL event watch on `WINDOW_EXPOSED`), so it never shows a stretched frame.

Screenshots at 380, 560, 900 and 1600 px wide are in `docs/screenshots/` (`phone.png` puts the four screens side by side at 380 px).

## Updates

Studio asks GitHub for new releases at start and every 6 hours. You can turn this off in Settings.

- **Lightbulb OS:** the newest `BULB.TXT` is downloaded by itself. It's used unless you chose a file or have your own build. It goes onto a card only when you press Install or Update.
- **Studio:** a bar offers the new version. Release builds install it: Windows and Linux swap the program file, and Android asks you first. Builds you made yourself only open the download page.
- Each download must match the SHA-256 that GitHub lists for it. Otherwise, nothing changes.
- Linux uses `curl` or `wget`. macOS has no update builds yet.

## How the camera link works (important)

The uploaded `rig.py`, `b22_isp_pipeline_audit.py` and `s5ii_m5_fbscan.py` are now the reference:

- **RIG commands go straight over USB.** The app writes the `RIG!` mailbox at `0x1_C8C0F100` itself (cid and args, magic, then seq) and waits up to 5 s for the ACK, exactly like `rig.py`. Launch module, stop and quit no longer spawn Python. The old Studio called `rig.py` subcommands that this `rig.py` doesn't have (and left out `--execute`), so those buttons could not have worked against it.
- **Both status page layouts are read.** The current one (`0x4C424F01` running, `…02` clean exit, `…EE` error) and the older `LTRN` one are told apart by their magic, so heartbeat, uptime, module state, error count and the log tail are correct on both.
- **Back to REC uses command 99 (`QUIT`) with arg 1** (keep patches and arm `AF-ON + DISP`), and checks the ACK return code.
- **USB is native now (libusb), so no Python is needed for the camera link.** `src/core/s5_protocol.cpp` is a straight port of `s5ii_usb_check.py` (`build_frame`, `xfer`: ctrl 0, bulk out, ctrl 1, 1-byte class, ctrl 1, reply), `s5ii_poke76.py` (`write16`, `index_from_va`) and fbscan's `read_bytes75` / `read32` / `write_block`, with 2 ms write pacing, 1 ms read pacing, full reply-queue drain + immutable FW 3.7 anchor checks + whole-block redo on timeout, immediate abort if the camera disappears, and the same 8 s timeout `rig.py` uses. It keeps the device's active configuration and refuses what the Python tools refuse: op `0x48` on addresses with bit 31 set, op `0x76` outside the `0x1_`/`0x4_` DRAM alias, and MMIO writes. The device layer is `src/platform/usb/usb_libusb.cpp`.
- **Checked byte for byte against your Python.** `tests/data/s5_reference.json` was recorded by running the uploaded `s5ii_usb_check`, `s5ii_poke76` and `s5ii_m5_fbscan` code against a recording fake camera. The C++ produces the identical frames and the identical ctrl/out sequence. A full emulated S5 II (memory plus the RIG! firmware side) then runs status, patch apply and restore, RIG commands, back to REC, an unplug and dropped or corrupt replies through the native link.
- **Not yet run on a real camera.** I had no hardware here, so the first live session is the real test. If anything misbehaves, Settings has "Use the Python USB helper instead", which switches back to `helper/lb_usb_helper.py` (now on the current fbscan API) without a rebuild.
- Boot and the ISP audit still run `rig.py` and `b22_isp_pipeline_audit.py`, because the boot sequence lives there. The app releases the USB device before starting them and reopens it afterwards. Python is only needed for those two buttons (the audit's `decoded.stages` JSON is shown as a table, and a stage with an unknown state is labelled that way).

### USB access per OS

| OS | What you need |
|---|---|
| Linux | `libusb-1.0` (runtime) and the udev rule below, so no root is needed. |
| macOS | `brew install libusb`. No driver needed for the vendor interface. |
| Windows | The **WinUSB** driver bound to `04DA:2370` with Zadig, exactly as pyusb needed. |
| Android | Nothing; allow access when Android asks. |

Building without libusb (`-DLB_NATIVE_USB=OFF`, or it simply isn't found) still works; the app then uses the Python helper.

## Build

### Linux (Wayland or X11)

```bash
# Fedora
sudo dnf install cmake ninja-build gcc-c++ SDL3-devel mesa-libGL-devel libusb1-devel
# Arch
sudo pacman -S cmake ninja sdl3 libusb
# Ubuntu 25.04+ / Debian trixie
sudo apt install cmake ninja-build g++ libsdl3-dev libgl-dev libusb-1.0-0-dev pkg-config
# Older distros without SDL3 packages: just build; CMake downloads SDL3 3.4.22 automatically.
#   (then also install: libwayland-dev libxkbcommon-dev wayland-protocols libegl-dev libdecor-0-dev)

cmake --preset release
cmake --build --preset release
./build/release/lightbulb-studio          # add --demo for a pretend camera
ctest --preset debug                      # after: cmake --preset debug && cmake --build --preset debug
```

The app prefers Wayland and falls back to X11. Override with `SDL_VIDEO_DRIVER=x11`.

For the real camera, give your user USB access once:

```bash
sudo cp packaging/linux/70-lumix-s5ii.rules /etc/udev/rules.d/
sudo udevadm control --reload   # then replug the camera
```

Install system-wide with `cmake --install build/release --prefix ~/.local`. This also installs the USB helper and a `.desktop` file.

### Windows 10/11

`dist/lightbulb-studio.exe` is one self-contained file. The camera needs the **WinUSB** driver for `04DA:2370` (install it once with Zadig). To build it on Linux with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases):

```bash
cmake -S . -B build/win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/mingw.cmake -DLB_MINGW=/path/to/llvm-mingw
cmake --build build/win
```

Tested under Wine, not yet on a real Windows PC or with a camera.

### macOS (Apple Silicon)

`brew install cmake ninja sdl3 libusb pkg-config`, then the same CMake commands. The platform file (`src/platform/macos`) is written but **not built or tested yet**.

### Android (9 or newer)

`dist/lightbulb-studio.apk` (arm64; set LB_ABIS for others). Build: `ANDROID_SDK=... ANDROID_NDK=... packaging/android/build.sh`. It signs with `~/.local/share/lightbulb-studio/android-signing.keystore`; keep that file, updates need the same key.

- **SD card:** Android blocks the top folder of SD cards, so the app asks for "All files access". For card readers that still don't show up, pick the folder by hand (document API; there the swap is not atomic, so the new file is checked first and the old content is put back on failure).
- **Camera:** over USB-C; Android asks for permission. Starting Lightbulb and the ISP audit use the built-in versions.
- Tested on an Android 16 emulator, not yet on a real phone or with a camera.

## Starting Lightbulb without Python

With an Lightbulb folder set, `rig.py` and the audit script are used as before. Without one (always on Android), `src/core/native_boot.cpp` does the same. `tests/data/boot_reference.json` (made by `tools/gen_boot_reference.py`) checks every USB message against the real scripts. The loader is a copy in `assets/loader/`: **copy it again and rebuild if you change the loader**, and regenerate the reference if you change `rig.py`.

## Layout

```
src/core/        pure C++, no UI, no OS calls; everything testable lives here
  catalog        patch table, loaded from the embedded JSON
  modes          extra recording modes from mode_lab.py (tools/gen_modes.py, also makes the OS data), merging
  camera_modes   writes them in one step, like mode_lab.py
  guardrails     hard-coded volatile-RAM write windows (mirrors kern_patches.c)
  transport.h    Link interface: memory read/write + boot/RIG/audit
  mock_transport demo/test camera (stateful: boot, running, back to REC)
  s5_protocol    S5 II service USB protocol (port of s5ii_usb_check / poke76 / fbscan)
  native_usb_link live camera over native USB (default)
  helper_transport live camera through helper/lb_usb_helper.py (fallback) + rig.py tool runner
  camera         status, apply, restore, logs, unload-to-REC
  sd_card        detection, verified atomic deploy, logs
  bulbcfg        BULBCFG.TXT parse/merge/write
  jobs           single worker thread + UI-thread callbacks
src/platform/    the only OS-specific code (linux, macos, windows, android, posix, usb = libusb)
src/ui/          Dear ImGui: AMOLED theme, widgets, one file per tab
helper/          optional Python USB helper (fallback, wraps the Lightbulb transport)
tools/gen_catalog.py  regenerate the catalog + golden test data from the Python bridge
tools/gen_s5_reference.py  regenerate the USB byte-level reference from the Lightbulb tools
tests/           core tests incl. byte-for-byte parity with the old bridge
```

Data lives in `~/.config/lightbulb-studio/settings.json` and `~/.local/share/lightbulb-studio/`, which holds the stock-value backup, support-bundle exports and the demo card. On first live connect, the old app's `.live_usb_patch_backup.json` is imported automatically, so *Restore stock* still knows about patches the old app applied.

## Command line

```
lightbulb-studio [--demo] [--tab sd|camera|patches|diagnostics]
                 [--screenshot out.png --size 1180x860 --scale 1.0]   # render one frame to PNG and exit
```
