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
| Higher bitrates, CinemaScope and other sizes, sensor modes | 🧪 In the patch list; not every mode is measured |
| RAW video recorded in the camera | ❌ Not achieved. The camera rejects the mode and falls back to ProRes 422 |
| Stay installed after a battery pull | ➖ Not done so far. All changes are volatile |

Details and evidence: [research guide](research/README.md).

## Try it

**Without a camera:** open Lightbulb Studio. It starts in demo mode with a pretend camera.

**With a camera:**
1. Get `BULB.TXT` and Studio from the Releases page.
2. In Studio, leave demo mode and install `BULB.TXT` on an SD card.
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
