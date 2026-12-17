# Lightbulb OS and tools

The program that runs on the camera, the USB tools, and the research reports for the Panasonic DC-S5M2 (`MC8223`, firmware 3.7).

Current stage: B25, Lightbulb OS v1.9. It has 27 patches and 31 extra recording modes, and blocks writes to the settings the camera can save permanently. It records RAW video to the SD card or a USB-C SSD: 12-bit lossless S5RAW 2 ([spec](docs/raw/S5RAW2_SPECS.md)), 3K 2.39:1 at 24p on the card, full 3:2 3K Open Gate at 24p on the SSD, and uncompressed 12-bit up to full-width 6K CinemaScope (5952×2496) at 24p on the SSD. *SSD Recording* also sends the camera's own movies to the SSD ([SSD notes](docs/raw/SLOT2_SSD.md)). The menu starts in the Monochrome theme, with the new proportional UI font.

On the camera screen, **Live HUD** replaces the stock status bars with a transparent shooting overlay on plane 0x15 (live view stays visible): a dark/amber exposure strip, top status strip, optional guides and a pull-down control centre (`UP`). It is on by default; hold AF-ON to switch between it and the Lightbulb menu. The HUD is available in English and 简体中文 (`Settings → HUD Language → Auto / English / Chinese`). ISO and V-Log / named My Photo Style are live readouts; the other fields are layout values until their state readers are mapped. See [docs/ui/LIVE_HUD.md](docs/ui/LIVE_HUD.md).

| Live HUD | Quick Controls (`UP`) |
| :--- | :--- |
| ![Live HUD over live view](docs/screenshots/live_hud.png) | ![Live HUD Quick Controls](docs/screenshots/live_hud_controls.png) |
| **中文 Live HUD** | **中文快捷控制** |
| ![中文 Live HUD](docs/screenshots/live_hud_zh.png) | ![中文快捷控制](docs/screenshots/live_hud_controls_zh.png) |

![Lightbulb OS home menu](docs/screenshots/home.png)

For the overall status, start with the [main README](../README.md). The research logs B1 to B24 are listed in [research](../research/README.md).

## Layout

| Path | Contents |
| :--- | :--- |
| `kernel/` | The core of Lightbulb OS: tasks, display, input, Live HUD overlay (`kern_live_hud.c`), scanner, measuring tools, patches (`kern_patches.c`), recording modes (`kern_modes.c`) |
| `modules/` | Modules it can load: RAW video, SSD recording, Doom, inspector, settings, workbench, display probe, scanner |
| `include/` | Headers and the service table |
| `runtime/` | AArch64 start code (`crt0`) and `lantern_libc` |
| `shell/` | Home screen |
| `loader/` | The 512-byte first-stage loader |
| `host_test/` | Tests that run on a computer |
| `patches/` | Source of the ProRes RAW, gate and PWCH test programs |
| `dump_tool/` | Copies camera memory to the SD card |
| `tools/` | Build, USB and PTP tools, checkers and measuring scripts |
| `docs/` | Research reports by topic. List: [`docs/README.md`](docs/README.md) |
| `build/` | Build output |
| `evidence/` | Measurements from the camera, by date |
| `runs/` | Records of Doom runs |
| `Makefile` | Build, tests, safety audit, patches and S5RAW |

Generated files are not in git. Build with:

```bash
make -C s5ii_os            # Lightbulb OS, tests and safety audit
make -C s5ii_os scan-test  # scanner test
make -C s5ii_os s5raw-test # S5RAW writer test
```

Screenshots of the camera menus (as in `docs/screenshots/`) come from the host test:

```bash
LB_FB_DUMP_DIR=/tmp/fb ./s5ii_os/build/lantern_host_test doom/freedoom1.wad   # run from the repo root
python3 s5ii_os/tools/fb2png.py s5ii_os/include/s5ii_clut_opaque.h /tmp/fb/*.raw
python3 s5ii_os/tools/fb2png.py --bg frame.jpg s5ii_os/include/s5ii_clut_opaque.h /tmp/fb/raw_live.raw  # live view picture behind
```

The `tour_*` screens (home, tools, extras, patch tabs, settings, SSD Recording) are only drawn when `LB_FB_DUMP_DIR` is set. `raw_live.jpg` has a frame from a RAW clip behind it (`--bg`).

The Makefile expects Doom in `../doom/s5ii_doom`, `../doom/generic/doomgeneric` and `../doom/freedoom1.wad`.

## Main reports

- [`docs/status/B12_T1A_LIVE_LOG.md`](docs/status/B12_T1A_LIVE_LOG.md): last 5.7K RAW try, and what the camera recorded instead.
- [`docs/status/PRORES_RAW_PATCH_STATUS.md`](docs/status/PRORES_RAW_PATCH_STATUS.md): status of the seven-word patch, corrected in B12.
- [`docs/status/FINAL_VERDICT_2026-11-28.md`](docs/status/FINAL_VERDICT_2026-11-28.md): conclusions on RAW, SSD recording and boot hooks.
- [`docs/raw/INTERNAL_RAW_SD_BUILD_PLAN.md`](docs/raw/INTERNAL_RAW_SD_BUILD_PLAN.md): plan for a separate RAW recorder, and its safety limits.
- [`docs/raw/XPAN_RAW_FINAL_REPORT.md`](docs/raw/XPAN_RAW_FINAL_REPORT.md): map of PWCH, P2M and LDIV, and where RAW data could be taken.
- [`docs/raw/B15_LIVE_MEASUREMENT_TOOLS.md`](docs/raw/B15_LIVE_MEASUREMENT_TOOLS.md): read-only tools for comparing noise reduction and sharpening, and for surveying hardware registers.
- [`docs/raw/B15_OFFLINE_TRACE.md`](docs/raw/B15_OFFLINE_TRACE.md): who calls the R2Y step, and what the evidence on CNR and IPU can't show.
- [`docs/boot/GATE0_NORMAL_MODE_AUDIT.md`](docs/boot/GATE0_NORMAL_MODE_AUDIT.md): what stays loaded in normal mode, and the `/dev/exmem` candidate.
- [`../docs/KEY_ADDRESSES.md`](../docs/KEY_ADDRESSES.md): confirmed addresses.
- [`../research/RESEARCH_LOG.md`](../research/RESEARCH_LOG.md): stages B1 to B15. Recording modes and safety: [B23](../research/RESEARCH_LOG_B23.md) and [B24](../research/RESEARCH_LOG_B24.md).

## Safety

Experiments change only working memory and the code cave. Taking the battery out undoes them.
Never write to `0x1_0F81_0000` to `0x1_0F91_63FF`: the camera can save these copies of its settings permanently. See [research log B24](../research/RESEARCH_LOG_B24.md).
The B13 test card is kept unchanged.
