# Research

Everything learned about the S5 II (firmware 3.7) so far.

1. [RESEARCH_LOG.md](RESEARCH_LOG.md): what was tried in stages B1 to B15
2. [RESEARCH_LOG_B16_B22.md](RESEARCH_LOG_B16_B22.md): stages B16 to B22
3. [RESEARCH_LOG_B23.md](RESEARCH_LOG_B23.md): sensor timing, processing, All-Intra, ProRes, recording time
4. [RESEARCH_LOG_B24.md](RESEARCH_LOG_B24.md): what is safe to write, USB reading speed
5. [RESEARCH_LOG_B25.md](RESEARCH_LOG_B25.md): noise reduction and sharpening checked against the dump, setup-path and 3DNR weight patches
6. [RESEARCH_LOG_B26_FLASH_BURST.md](RESEARCH_LOG_B26_FLASH_BURST.md): flash-coupled burst interval and release lag, external report, QEMU-verified, not measured here
7. [RESEARCH_LOG_B27_FLASH_DISPATCH.md](RESEARCH_LOG_B27_FLASH_DISPATCH.md): who dispatches into that handler, a prior-generation frame-count model, QEMU-verified
8. [RESEARCH_LOG_B28_EMU_RECIPE.md](RESEARCH_LOG_B28_EMU_RECIPE.md): minimum emulator boot recipe, four flash sites re-verified on a second host, live write and restore
9. [RESEARCH_LOG_B29_S5M2_HIGHSPEED_PROGRAM.md](RESEARCH_LOG_B29_S5M2_HIGHSPEED_PROGRAM.md): the six asks behind the flash-burst work, the five patch sites, and the one ask (200-frame ceiling / RAM overflow) argued to be out of reach without flash writes (latest)

| Folder | What's inside |
|---|---|
| [`../docs/`](../docs/) | Main studies: memory map, key addresses, boot, timing, camera control |
| [`../s5ii_os/docs/`](../s5ii_os/docs/README.md) | Reports by topic: RAW, codecs, boot, live recording tests |
| `notes/` | Early analysis: display, files, tasks, plans |
| `camera/` | RAW and image-processing experiments, stages A to B16, with scripts |
| `evidence/` | Measurements taken from the camera |
| `tables/` | Decoded lists of video modes and addresses |
| `payloads/` | Source of small test programs run on the camera |
| `audio/` | How sound output works |
| `usb_host/` | Recording to a USB drive |
| `raw_encoder/` | RAW encoder prototype, tested on a PC only |
| `recorder_design/` | Design for a RAW recorder |

**How sure is it?** `[PROVEN]` measured · `[INFERRED]` follows from evidence · `[UNKNOWN]` open.

**Names:** *Lantern* is Lightbulb's old name. *Astra* and *Neon* are reviewers named in older notes.

**Missing files:** notes may name firmware extracts, `rtdump.bin`, clips or handoff packages. These are [not published](../README.md#not-in-this-repo).
Paths and statuses in old notes can be out of date. Some scripts in `camera/` and `raw_encoder/` expect their original folder layout.

