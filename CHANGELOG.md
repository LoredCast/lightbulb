# Changelog

## Unreleased

**Lightbulb OS and Studio: processing patches** ([B25](research/RESEARCH_LOG_B25.md))
- Sharpening and color suppression are now also switched off in the pipeline setup code. Before, a mode change could turn them back on. Not tested on a camera.
- New, experimental: **3DNR Weight Max (code)**. One instruction gives every temporal NR weight its maximum at any NR setting. It replaces the removed eep_fix patch and writes only code in RAM. Not tested on a camera.
- Three labels were wrong: "Softening Filters" is skin smoothing and R2Y color NR; "Edge Detail and Curve" is the edge dot-noise filter and color-reference edge adjust; "Post-R2Y Chroma NR" also covers offline chroma NR. The ISP audit uses the new names too.
- The all-off preset now covers 10 patches. Tests check that no patch and no allowed address touches the RAM copies the camera can save (0x1_0F81_0000 to 0x1_0F91_63FF).

**Lightbulb OS: easier to trace**
- Log lines start with the time since boot, e.g. `[   12.345]`. A full log says so instead of stopping silently.
- Each patch change logs how many values were written, already set, blocked or not as expected.
- A patch that could not be applied stays at stock. The menu shows why in red, with the address and the value found. Before, it showed as on.
- A start screen shows while settings and patches load from the card. A saved patch that fails at boot shows on Home.
- Module starts log how long they took.

**Studio: easier to trace**
- The activity log is also written to `logs/studio.log` in the app's data folder, with date and milliseconds. "Copy log" and "Show log file" are above the list; a click on a line copies it.
- Each task logs its start, each new step, and how long it took. A failure names the step it failed in.
- Failures have a Copy button with time, task, last step, duration and full error. Results, camera log and card log can be copied too.
- Long tasks show how long they have been running. If a step takes more than 8 seconds, it says so and whether Cancel is safe.
- The first camera check shows which step it is on.
- `mode_lab.py verify-nr` no longer checks the removed eep_fix patches and checks the new code sites.

## Studio 2.2.0, OS 1.4

**Lightbulb OS 1.4**
- New **Experimental** tab in Camera Patches.
- 28 extra recording modes, All-Intra and ProRes included. They add up and can be saved to the SD card.
- **Removed for safety:** temporal noise reduction weight and blend floor, and the RAW noise filter. They changed a copy of the fixed settings that the camera can save permanently.
- All-off preset now turns 9 processing steps off. New are spatial noise reduction, color suppression, softening filters, edge detail and curve.
- 5.9K/6K time limit can be taken away (experimental).
- The demosaic high-pass patch is gone; the filter is already 0.

**Studio**
- Downloads Lightbulb OS from GitHub by itself.
- Finds its own updates. Release builds can install them.
- 28 extra recording modes, applied like `mode_lab.py`. Picked modes add up.
- All-Intra (Full HD to C4K, 200 to 800 Mbps) and ProRes (Full HD, C4K, 3.3K) as experimental modes.
- Recording modes can be saved to the SD card; Lightbulb OS 1.4 switches them on.
- One button sets all noise reduction and sharpening to off.
- Patches has a Tested and an Experimental page. Demo mode is off at first start.
- Patch data and the camera program are read back in full before they run.
- Backups are read twice and compared with known stock values. Restore keeps a value's backup until it reads back correctly.
- After a USB timeout, the reply queue is emptied and known values are checked.
- The start hook stays on until the battery is out, so a second patch no longer fails.
- Progress for each step. SD cards are found and removed more reliably.
- None of these USB changes has been tested on a camera yet.
- The processing audit reads the right registers and shows 12 stages.

**Recording modes**
- Fixed: 3K CinemaScope and UltraScope used a sensor mode without 120p timing. Not tested again yet.
- Fixed: missing sensor timing for 2K Open Gate 100p, 6K XPan 24p and 3K Open Gate 24p. Not tested yet.
- Removed: 3K Open Gate 100p, which has no sensor timing.
- Changed, not tested: live view shape for Open Gate and XPan, and the crop of the 4:3 48p mode (strip in the middle).

**Tools**
- New: `s5ii_os/dump_tool` copies camera memory to the SD card. Run once on a camera; the file hasn't been compared yet.

## Studio 2.1.1, OS 1.3
- **Studio:** Linux, Windows and Android apps. Android app is 1.9 MB, down from 14 MB; fixed a crash on touch.
- **Lightbulb OS:** 20 patches, module menu, on-camera settings, Doom.
- **Research:** all notes and measurements up to stage B22.
