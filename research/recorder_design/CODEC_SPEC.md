# CODEC_SPEC — RAW codec and container strategy

**Goal:** ship a small, verifiable codec family, not a general video encoder.

---

## 1. Capture vs delivery

| Layer | Format | Role |
|---|---|---|
| Capture | S5RAW uncompressed 12-bit | reference, recovery baseline |
| Capture | compressed RAW (DPCM+Rice / fixed-rate block) | SD-rate extension |
| Delivery | S5RAW → CinemaDNG (host) | standard post workflow |
| Delivery | stock ProRes / HEVC | camera’s existing encoder; not custom |
| Delivery | direct CinemaDNG (on camera) | later, only after CPU/DFS gate |

Do not conflate “container” with “codec”. CinemaDNG is a DNG-frame sequence; the codec inside
is usually lossless JPEG (or uncompressed).

---

## 2. Baseline: uncompressed S5RAW

- 12-bit packed, two pixels in three bytes.
- `payload = width × height × 12 / 8`.
- 1080p24: 74.65 MB/s payload.
- 2K24: 79.63 MB/s.
- 24-frame file: 74,818,304 B (1080p), 79,733,504 B (2K).
- CRC-32/ISO-HDLC; A/B superblocks; per-frame header; index.
- Host tool: `tools/s5raw_container.py`. It is a host prototype; camera-side crash consistency is unproven.

This is the first implementation. It is the oracle for every compressed codec.

---

## 3. Compressed RAW

### 3.1 Recommended first codec: DPCM + Rice

- Predictor: left/above/Paeth-like on Bayer rows; keep it simple and deterministic.
- Residual: zigzag + Rice/Golomb parameter per block.
- Block size: 16 or 32 pixels; reset predictor per row/block.
- Bounded output: if a block exceeds the raw size, store raw and set a flag.
- No floating point, no dynamic allocation, no large tables.
- Decoder must be a separate, host-testable C file.

### 3.2 Alternative: fixed-rate block

- 8×8 or 16×16 blocks; quantize residuals to a fixed bit budget.
- This is **near-lossless**, not lossless; label it correctly.
- Easier to guarantee SD rate; useful for 1440p/3K.
- Must report PSNR/visually-lossless metrics on noisy frames.

### 3.3 Ratio gates

| Output | 12-bit raw | 2:1 | 3:1 | Fit |
|---|---:|---:|---:|---|
| 1080p24 | 74.65 | 37.3 | 24.9 | uncompressed already fits |
| 2K24 | 79.63 | 39.8 | 26.5 | uncompressed already fits |
| 1440p25 | 138.2 | **69.1** | 46.1 | needs ~2:1 |
| 3K 3:2 24p | 212.7 | 106.4 | **70.9** | needs ~3:1 |
| 3K 65:24 24p | 117.7 | **58.9** | 39.2 | needs ~2:1 |

“2.8:1 lossless on noisy 12-bit Bayer” is a stretch. Prove 2:1 first; do not claim lossless
until byte-exact round-trip on a noisy test set.

### 3.4 Codec acceptance

- byte-exact round-trip for lossless;
- max encode time per frame < frame period on the target core;
- max output ≤ configured record budget;
- no dynamic allocation;
- deterministic output for identical input;
- fuzz/truncation handling;
- host decoder produces a valid PGM/DNG.

---

## 4. CinemaDNG

### 4.1 Host conversion first

Capture S5RAW, then convert on the host:

- parse the S5RAW index/frame headers;
- unpack 12-bit;
- write one DNG per frame with:
  - `CFARepeatPatternDim`, `CFAPattern`, `BlackLevel`, `WhiteLevel`;
  - `PhotometricInterpretation = CFA`;
  - `BitsPerSample = 12/16`;
  - `Compression = 1` (uncompressed) or `7` (lossless JPEG);
  - timecode/frame rate metadata.
- use a DNG SDK or a minimal TIFF/DNG writer;
- validate with `dcraw`/`rawpy`/Resolve.

This gives a standard workflow without risking the camera writer.

### 4.2 Direct CinemaDNG on camera

Only after:

- CPU per-frame DNG write fits the frame period;
- DFS metadata/file-count rate is measured at 24 files/s;
- directory and FAT behavior is stable over 10–60 s;
- crash recovery is defined for a partial DNG sequence.

Otherwise, write S5RAW and convert offline. A single append-only container is dramatically
easier to make crash-safe than 24 files/s.

---

## 5. Stock encoder

The S5 II already has a live-proven ProRes 422/HQ encoder and HEVC encoder. Use them for
delivery when possible:

- ProRes 422/HQ: FHD on SD, proven.
- ProRes RAW HQ table patch: parallel stock path, not this custom track.
- HEVC: stock 4K/6K, not a custom codec.

Do not write a custom H.264/HEVC encoder. That is a multi-month project with no SD benefit.

---

## 6. Bit depth and alignment

The PWCH tap is 16-bit containers. The significant bits may be right- or left-aligned. Before
packing:

- capture one real frame;
- inspect the histogram and low/high nibbles;
- compare `value & 0xFFF` vs `value >> 4`;
- document the alignment in the mode registry.

A naive `value & 0xFFF` can destroy a left-aligned 12-bit stream.

---

## 7. Deliverables

1. `s5raw_codec_uncompressed.c` — reference.
2. `s5raw_codec_dpcm_rice.c` + decoder — bounded lossless.
3. `s5raw_codec_fixed_block.c` + decoder — near-lossless, optional.
4. `s5raw_to_cinemadng.py` — host converter.
5. `codec_test_vectors/` — synthetic + noisy frames, expected CRCs/ratios.
6. `CODEC_RESULTS.md` — ratios, times, failures, and mode fit.

## 8. Non-goals

- no 4K/5.7K RAW to SD;
- no “lossless” claim without noisy-frame proof;
- no custom video encoder;
- no direct DNG writer before the CPU/DFS gate.
