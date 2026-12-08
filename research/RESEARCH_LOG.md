# Research log — B1 to B15

Chronological summary. Detailed evidence and verifiers are in the matching
`astra_handoffs/camera_bNN/` package.

## Foundations

- FW 3.7 dump indexed (`261 MB`, `app`/`program`/`bss`/`heap`), USB PTP and
  Service Mode (`04DA:2370`) transports, op-0x66 cave and op-0x76 writes.
- Lightbulb/Doom kernel and handoff workflow established; normal power switch
  preserves DRAM, battery pull clears it.

## B1–B5 — tables, ProRes menu, modes

- Master quality table `0x1FA4ECE0`, 459 records, `0x28` stride.
- ProRes enable patch and FHD ProRes 422 recording proven (`apcn`).
- 4K/3:2 and 3.8K MP4 Lite mode-table records located.
- PWCH/P2M/LDIV register layouts extracted; sensor readout table absent from
  the dump.

## B6–B8 — ProRes backend and RAW descriptors

- ProRes plug-in/config methods and `SetInitParamEncode` traced.
- RAW descriptor family `0x3B1`–`0x3BA` and ProRes `0x4C/0x4D` identified.
- 4K 3:2 stock geometry confirmed; no 2976×1984 mode.
- RCM `raw_compress` enum mapped; fixed-rate/lossy behavior unproven.

## B9 — native ProRes RAW format and mux

- Plug-in format enum: `8=RAWHQ`, `9=RAW`, `10=RAWHQ1pass`,
  `11=RAW1pass`; CFA strings `/RGrGbB`, `/GrRBGb`, `/GbBRGr`, `/BGbGrR`.
- MOV fourccs `apcn`/`apch`/`aprn`/`aprh` proven.
- 60-byte encoder mode table located; RAW rows present.

## B10 — 3.8K MP4 Lite and descriptor correction

- Stock 3840×2560 MP4 Lite confirmed live (`0x0347`), 50 Mbps HEVC.
- Descriptor table corrected to one contiguous 98-record group
  `0x3B1`–`0x412`, not 65 + 34.

## B11 — quality → descriptor map

- Selector `0x1CF7DD90`, table `0x1E7480EC`, base `0x1CF7DDD8`.
- `0x01EF` → `0x40F` (FHD ProRes 422, 151M), `0x0167` → `0x409`
  (FHD ProRes 422 HQ, 227M), `0x0158` → `0x3B1` (RAW family).
- B11's “ten RAW descriptors” claim later retracted.

## B12 — encoder init and mode-row join

- Encoder format path `VCL_INIT_PARAM+0x4` → `Prores+0x1D0` → config `+0x0`;
  CFA at `config+0x18`; plane array at `+0x20`.
- Mode-row join: profile `0x42` = **ProRes RAW**, `0x43` = 422 HQ,
  `0x44` = 422; `0x4C` = 422 HQ, `0x4D` = 422.
- `0x0158` joins mode row `0x1DC3D1A0`: 5728×3024, `f3c=9`, 2214.9 Mbps.
- T1a exposure-only patch built and applied; 5.7K RAW selected live.

## B12 live — fallback and crash

- Stock 2215 Mbps blocked by the `>799` USB-SSD gate (`+0x6BF5 == 0`).
- 600 Mbps target passed the gate; V30 speed-class gate blocked it.
- V30 gate bypass and FHD/f2 patches applied; the recorder still fell back.
- Crash take `PS528845.MOV`: `apcn` 1920×1080, 30 frames, 1.001 s,
  `mdat` size 1. **No RAW frame.**

## B13 — RAW fallback post-mortem

- Confirmed the recorder rejected `0x0158` and used FHD ProRes 422 `0x01EF`.
- The failure is at quality/profile validation, not encoder rate or raster.
- Full crash take and live state packaged; 29-check verifier.

## B14 — NR/sharpness first pass

- Found `MakeYCParam`, `M_FILMMODE_ADJ_COLOR_NOISE`, `M_RAW_DEVELOPMENT_EFFECT_NR/SHARP`,
  IPU edge parameters (`ucGainEdge`, `unEdgeNormalizedGain`), and CNR/DGE
  skip strings.
- Treated the color-noise field as video; later corrected.

## B15 — correction and video path

- `MakeYC` / `AVS_AVP_Dev_RAW_Make_YC` is **RAW stills development**
  (`RAW2YC`), not continuous video.
- Video path is the R2Y edge-NR control `0x1DABF0D0`; caller `0x1D494328`
  passes `[x26+0xb8..0xbb]` and reads `[0x1DABF590]+0x2f88..0x2fe4`.
- IPU edge gains remain the sharpness candidate.
- Differential V-Log measurement plan packaged; not yet run.

## Key negative results

- No native RAW clip; no `aprn`/`aprh`.
- 5.7K RAW selection falls back to FHD ProRes 422 and can crash finalization.
- A normal power switch reverts the patched app region and clears the ring
  scratch page; the warm-switch hook did not survive.
- Service Mode live view does not configure the PWCH Bayer channel.
- `MakeYC` is stills RAW development, not video.

### HEIF still images (muxer only, encoder not yet wired)

- Sony ships two still HEIF flavours, `HEIF(4:2:0)` and `HEIF(4:2:2)`, **both
  10-bit**, container `MPEG-A MIAF`. The two differ only in
  `hvcC.general_profile_idc` (2 = Main 10, 4 = Main 4:2:2 10). [PROVEN, vendor spec]
- The S5M2X firmware has **no HEIF writer at all**: no `.HIF`/`.HEIC`/`heic`/
  `heif` string, no MIME, no muxer, and `HEVC_420_STILL` in the RCP table is a
  dead entry. So "expose the 4:2:0/4:2:2 encoder modes" alone yields a bare
  elementary stream that nothing can read. [PROVEN, string + table scan]
- What was missing is therefore only the last stage. `modules/heif_mux.c`
  implements it: encoder NAL in, complete `.HIF` out, no allocator, no libc,
  `memcpy` the only external symbol (text 3084 B, data 0, bss 0).
- Verified byte-identical against an independent Python implementation on
  x86, on aarch64 under qemu-user, and on **aarch64 bare metal**
  (qemu-system virt, `-ffreestanding -nostdlib`). Host test: `make heif-test`.
- Size at 24 MP, CRF 18: 2.64-2.75 MB, about **51 % of JPEG q92**. The 4:2:2
  penalty tracks chroma high-frequency energy, not a fixed ratio
  (+0.2 % on flat sky, +4 % on a colourful gradient). [PROVEN, x265 encode]
- Still open: the encoder's output buffer address (needed to feed the muxer),
  and whether the existing encoder core will do 24 MP 4:2:2 stills - 4:2:2 is
  only exercised up to C4K so far. [UNKNOWN]

## Open questions

1. Video NR: which `[x26+0xb8..0xbb]` bytes respond to the NR menu?
2. Video sharpness: which IPU edge field responds to the sharpness menu?
3. CNR/DGE explicit skip control and safe volatile patch.
4. Is there any normal-mode execution route that survives the stock boot?
5. Is a persistent boot hook worth it?
