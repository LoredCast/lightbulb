# Research log — B16 to B22

Continues [RESEARCH_LOG.md](RESEARCH_LOG.md). Full reports: [`../s5ii_os/docs/raw/`](../s5ii_os/docs/raw/).

## B16 — offline R2Y transport and normal-mode audit

- R2Y path: op `0x48` (MMIO) and op `0x75` (heap) reads told apart.
- `/dev/exmem` in `ptpip` looked like a way to reach memory in normal mode (closed in B17).

## B17 — sensor modes and image-processing map (offline)

- All 24 IMX410 sensor readout modes decoded (`evidence/b17_offline/`).
- Image-processing blocks mapped: B2B, B2R, LTM, TDNR, R2Y, CNR.
- The B16 lead is closed: `ptpip` is not a remote memory API.

## B18 — sensor mode selector and temporal NR layout (offline)

- 64 of 96 driver slots are filled, using 15 of 25 sensor dispatch IDs.
- 2×2-binned 3K modes at 60p and 120p are already wired in the stock firmware.

## B19 — why NR 0 equals NR 5

- The stock table holds temporal NR at 1.00× from NR 0 to NR 7. Only higher settings change it.

## B20 — pre-flight for live tests

- The temporal NR scale table (`0x1_0F88_3E7E`) is used by one module only.
- Spatial NR struct address corrected to `0x1_10C8_5C68`.

## B21 — live results

- The temporal NR weight was changed live to 0.50× and 0.00×. It survives recording, and resets on a power cycle.
- **The sign is inverted:** weight 0 means *maximum* smoothing (frame difference −93%). The maximum weight gives +6%.
- All processing patches together: about 2× color noise, luma nearly unchanged, 5% softer text edges (4K, ISO 12800).
- Sensor modes confirmed live for 6K30, 4K60, FHD60 and FHD120.

## B22 — full pipeline audit tool

- Read-only tool that lists every NR, sharpening and local-contrast stage still active.
- First V-Log audit: `evidence/b22_live/`.

## Open questions

1. Can RAW pass the quality/profile check that rejects `0x0158`?
2. Is there a normal-mode way to run code that survives the stock boot?
3. Is any temporal blending left at the maximum NR weight?
4. Which of the listed extra recording modes are stable on fast SD cards?
