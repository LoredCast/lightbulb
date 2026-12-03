# Key addresses and maps — FW 3.7

All addresses are the FW 3.7 `rtdump.bin` VAs. `0x1_...` is the image alias;
live DRAM uses the same convention.

## Quality selection

| Item | Address |
| :--- | ---: |
| Selector function | `0x1_1CF7DD90` |
| Selection table | `0x1_1E7480EC` |
| Case base | `0x1_1CF7DDD8` |
| Descriptor table (R-group) | `0x1_1E6CA8D8`, `0x3C` stride |
| Master quality table | `0x1_1FA4ECE0`, `0x28` stride, 459 records |

Confirmed: `0x0158` → `0x3B1`; `0x0159` → `0x3B3`; `0x015B` → `0x3B7`;
`0x0167` → `0x409`; `0x01EF` → `0x40F`; `0x01E4` → `0x3DD`.

## Descriptor profiles

| Profile | Meaning |
| ---: | :--- |
| `0x42` | ProRes RAW |
| `0x43` | ProRes 422 HQ |
| `0x44` | ProRes 422 |
| `0x4C` | ProRes 422 HQ (4K/FHD) |
| `0x4D` | ProRes 422 (4K/FHD) |

## Encoder mode table

`0x60`-byte records around `0x1_1DC30000`/`0x1_1DC3D000`. `+0x3C` = `f3c`:
`7` = ProRes 422, `8` = 422 HQ, `9` = ProRes RAW, `10` = RAW HQ.

`0x0158` → mode row `0x1_1DC3D1A0`: 5728×3024, `f3c=9`, 2214.9 Mbps.
`0x01EF` → `0x1_1DC28BC0`: 1920×1080, `f3c=7`, 151.2 Mbps.
`0x0167` → `0x1_1DC28C20`: 1920×1080, `f3c=8`, 226.9 Mbps.

## Encoder init

| Item | Address |
| :--- | ---: |
| `Prores::SetInitParamEncode` | `0x1_1F579350` |
| Format copy | `[init+0x4]` → `Prores+0x1D0` |
| Config method | `0x1_1F500450` |
| Format → config | `Prores+0x1D0` → `config+0x0` |
| CFA → config | `Prores+0x1D8` → `config+0x18` |
| Plane array | `init+0x20` |
| MOV fourcc switch | `0x1_1F78B8E0` (`0x408` → `aprh`, `0x407` → `aprn`) |

## Live gates

| Gate | Address |
| :--- | ---: |
| `>799` USB-SSD check | `0x1_1D064EE0`; callers require `[0x1_1F68CBE0+0x6BF5] == 1` |
| 600 Mbps speed-class branch | `0x1_1CF8546C`; requires V90 `>89` |
| Card speed struct | `0x1_1D7_1B18` (runtime), first u16 = VSC |
| Active format | `0x1_1609_1ADA` |
| `eep_fmt` / `eep_qual` | `0x1_0F81_F0C6` / `0x1_0F81_FB80` |

## Video NR / edge

| Item | Address |
| :--- | ---: |
| R2Y edge-NR control | `0x1_1DABF0D0` |
| R2Y caller | `0x1_1D494328` |
| Caller parameter bytes | `[x26+0xb8..0xbb]` |
| R2Y parameter block | `[0x1_1DABF590] + (pipe << 19) + 0x2f88..0x2fe4` |
| Control byte | `[x4+0x2]` (four 2-bit fields) |
| R2Y edge-cmn string | `0x1_1EC75530` |

IPU edge/sharpness strings:

| Field | Address |
| :--- | ---: |
| `ipu_in->ucGainEdge` | `0x1_1EAC37E0` |
| `ipu_in->unEdgeNormalizedGain` | `0x1_1EAC38C0` |
| `ipu_in->unEdgeNormalizedCore` | `0x1_1EAC38E8` |
| `ipu_in->unRBedge_gain` | `0x1_1EAC3D90` |

SDK CNR skip strings: `D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL`,
`..._CNR_INT`, `..._CNR_OTF_CTRL`.

## RAW stills (not video)

| Item | Address |
| :--- | ---: |
| RAW MakeYC builder | `0x1_1EE8A350` |
| RAW MakeYC caller | `0x1_1EE8AFD0` |
| `M_FILMMODE_ADJ_COLOR_NOISE` | color-noise index in `ucFilmMode_Set[]` |
| `M_RAW_DEVELOPMENT_EFFECT_NR/SHARP` | RAW stills only |

`MakeYC` is `AVS_AVP_Dev_RAW_Make_YC` (`RAW2YC`); do not use it as the video
NR/sharpness control.
