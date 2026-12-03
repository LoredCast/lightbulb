# S5 II (MC8223, FW 3.7) — 6K XPAN Readout & Internal RAW Feasibility

**Scope:** host-side, read-only static analysis of `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
(261,100,784 B, SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`)
plus `MC8223_allmenu.xml`, `S5m2_V37.bin`, `S9___V21.bin`, and the repository notes.
No camera, USB, PTP, rig/rigctl, sensor, or register access was performed. `rtdump.bin` was not modified.

Evidence tags: **[PROVEN]** = bytes/disassembly/tool output in the repo; **[INFERRED]** = strong
correlation but a field name or runtime condition is not directly confirmed; **[UNKNOWN]** = not
resolvable from the dumped image.

---

## 1. Executive answer

1. **65:24 is a stills-photo aspect ratio only.** `MC8223_allmenu.xml` has exactly two
   `menu_item_id_asprat_65:24` items (`cmd_type="aspectratio"`, `cmd_value="65:24"`), and **zero**
   `videoquality`/`videofilter` entries containing 65:24. The UI strings are at
   `0x1_1F1FC998` (`"65:24"`, UTF-16LE, file off `0x0EE2DE88`) and `0x1_1F2BC450`
   (`"65:24 / L 13M"`, UTF-16LE, file off `0x0EEED940`). There is **no 6K 65:24 movie mode,
   raster, sensor mode, or readout table entry** in the S5 II image. [PROVEN for absence in these inputs]
2. **A ~2200-line vertical window is numerically representable in the Milbeaut post-readout
   trim registers, but not as a faster sensor readout mode.** The P2M block has a 14-bit vertical
   start and 16-bit vertical width (`PTRMV`, `PTRMVW`), so 2200 lines fit numerically. The
   separate `PTRMXVEN` enable field is **not** written by the HAL packer (independent audit
   correction), so the enable path is unproven. P2M/LDIV/PWCH are downstream of the sensor's
   SLVS-EC output; they can crop/drop lines but cannot shorten the sensor's integration +
   readout time. A 48/60 fps XPAN mode needs a **sensor-side partial-height readout mode**, and
   no such mode table exists in `rtdump.bin`. [PROVEN PTRMV/PTRMVW; enable path UNKNOWN;
   INFERRED timing]
3. **The DNG/RAW-development encode path is present; execution is not demonstrated here. Internal ProRes RAW is a gated lead, not “absent.”** The
   still/RAW-development DNG path exists (`raw_compress = 4 (dng)`, `STL_DNG_RAW_ENCODE`,
   `COMPRESSED_DNG`). The four records IDs `0x0157`, `0x0158`, `0x015D`, `0x0160` are now
   corrected to **`*_5_7k_raw_16bit`-named** records (bitrate match to
   `prores_*_5_7k_raw_16bit`; the 16-bit label is a service-name match, not a
   proven encoded bit depth). They are rejected by the normal whitelist through
   `0x1_1D06_3FB0` (returns true; caller `0x1_1D0019AC` then returns 0), and their `w2=0xA`
   makes the ProRes gate `0x1_1D064EA0` return `f2 > 4`, routing them to the USB-host/media
   path, not SD. So a stock **SD-only** S5 II still cannot record them internally. The ProRes RAW
   backend is present (encoder-mode family, codec mapping, MOV `aprn`/`aprh`), but end-to-end
   recorder acceptance is unproven. The hidden `mov_test ... raw` path is a different class-5
   RAW mode (1989 Mbps), not one of these four IDs. **SD throughput is also a no-go:** 1989 Mbps =
   248.6 MB/s, while the S5 II SD path is ~90–110 MB/s and the firmware treats >799 Mbps as
   USB-SSD-only. Stock HDMI RAW output is a separate external path: its firmware/menu path is
   proven, but live capture to an external recorder is untested. [PROVEN records/rejection/SD
   gate/backend/SD ceiling; recorder acceptance and live HDMI capture unproven]
4. **The first write-dependent point is the sensor mode itself.** Static evidence ends at the
   Milbeaut SEN interface. The first experiment that can advance this work must write the
   IMX410-class sensor's Y-window/frame-length registers (or load an equivalent sensor mode
   through the undumped sensor MCU), synchronized with SENTOP/P2M/PWCH. It is **not executed** here.

---

## 2. Image index and code/table spans

`rtdump_index.py verify` maps four non-overlapping spans (4/4 anchors pass):

| Span | File offset | VA | Length |
| :--- | :--- | :--- | ---: |
| `program` | `0x0000_0000..0x04D2_8280` | `0x1_0F92_6000..0x1_1464_E280` | 80,904,832 |
| `bss` | `0x04D2_8280..0x0840_E7F0` | `0x1_1464_E280..0x1_17D3_47F0` | 57,566,576 |
| `heap` | `0x0840_E7F0..0x0C66_A4F0` | `0x1_17D3_4800..0x1_1BF9_0500` | 69,582,080 |
| `app` | `0x0C66_A4F0..0x0F90_14F0` | `0x1_1CA3_9000..0x1_1FCD_0000` | 53,047,296 |

### 2.1 `ce_sensorctrl.c` inventory [PROVEN]

| Item | VA | File offset |
| :--- | :--- | :--- |
| Source string `../camera_element/sensorctrl/src/ce_sensorctrl.c` | `0x1_1EB84D20` | `0x0E7B6210` |
| Source-module tag `[SensorCtrl]` | `0x1_1EB84D10` | `0x0E7B6200` |
| `ce_sensorctrl.c` code span (filename-pointer xrefs, 77 sites) | `0x1_1D4E7B90..0x1_1D4F67E0` | `0x0D119080..0x0D127CD0` |
| `CE_SensorCtrl_*` name-string block | `0x1_1EB84210..0x1_1EB84D10` | `0x0E7B5700..0x0E7B6200` |
| SENTOP/PHY/P2M/PWCH error-string block | `0x1_1EB7Fxxx..0x1_1EB84xxx` | app |

75 `CE_SensorCtrl_*` symbols and 213 unique `CE_SensorCtrl_*` / `ce_senctrl_*` / `IM_PRO_SEN*`
names are present. Representative functions (entry points resolved from literal-pool name
references; prologue-based, ±a few instructions):

| Function | VA | Role |
| :--- | :--- | :--- |
| `CE_SensorCtrl_Init` | `0x1_1D4E7440` (region) | SEN/PHY init |
| `CE_SensorCtrl_Set_VD` | `0x1_1D4EA680` region | VD timing / 28-byte timing entries (`madd x1, x4, #0x1c, x0`) |
| `CE_SensorCtrl_Set_General_Counter_cycle` | `0x1_1D4EA870` | SG/general counter |
| `CE_SensorCtrl_Set_SG` | `0x1_1D4EA870` region | SG pulse generation |
| `CE_SensorCtrl_Set_VD_Source` / `Set_Frame_Mask` | `0x1_1D4EAF60` region | VD source / frame mask |
| `CE_SensorCtrl_Set_Int_SENTOP` | `0x1_1D4F0F10` region | SENTOP interrupt control |
| `CE_SensorCtrl_Reset_SENTOP` | `0x1_1D4F2420` region | SENTOP reset (large function) |
| `CE_SensorCtrl_Start_CLK_SENTOP` | `0x1_1D4F62E0` | SENTOP clock start |

The actual `IM_PRO_SEN_*` HAL is called through small wrappers and indirect pointers. One verified
wrapper is `IM_PRO_SEN_P2M_Ctrl_Fix` at `0x1_1DAAB9C0` (file off `0x0D6DCEB0`), which computes
`base = 0x16006800 + (ch & 7) * 0x100` and tail-calls the field packer at `0x1_1DAA4CC0`
(file off `0x0D6D61B0`). The packer writes P2M fields exactly as listed in §3.2.

### 2.2 Complete SEN register map from the IO_PRO descriptor table [PROVEN]

A set of 16-byte-stride per-block descriptor tables stores `{u32 mmio_addr, u32 pad, u64 name_ptr}`: P2M at `0x1_1D9269C0` (`0x16006800`), PWCH at `0x1_1D92A980` (`0x16007000`), PRCH at `0x1_1D92EDF0` (`0x1600F500`), and LDIV at `0x1_1D94CB70` (`0x16003000`). `0x1_1D94CB80` is the **LDIV** table, not a global SEN table. Names point into a 6,387-entry `IO_PRO.*` string block at `0x1_1EC00000..0x1_1EC546A0`.

Verified base addresses:

| Block | Base | Channels / stride | Key registers |
| :--- | ---: | :--- | :--- |
| `SENTOP` | `0x1600_0000` | 1 | `SR`, `CLKSTP`, `MACROEN1/2`, `SENTOPCTL1/2`, `IFRAMCTL`, `LDRAMCTL`, `BSCTL`, `VHSET[4][2]`, `VMIVADR[4]`, `VMIHADR[4]`, `SGSET[4]`, `SGVADR`, `GVADR/GHADR`, `CHOUTCTL`, `SENDWCTL`, `MICTL` |
| `LDIV[0..3]` | `0x1600_3000`, `0x3200`, `0x3400`, `0x3600` | 4 ch, `0x200` | `LDIVTRG`, `LDIVPAEN`, `LDIVCTL`, `LDIVIV`, `LDIVIHW`, `LDIVLRMD[8]`, `LDIVPMD[8]`, `LDIVOH[8]`, `LDIVOHW[8]`, `LDIVOVW`, `LDIVINTENB`, `LDIVINTFLG` |
| `P2M[0..7]` | `0x1600_6800` | 8 ch, `0x100` | `P2MTRG`, `P2MPAEN`, `P2MCTL`, `P2MOFS`, `PBSFT`, `PCLPH`, `PKNECTL`, `PTRMV`, `PTRMH`, `PTRMVW`, `PTRMHW`, `PTRMXVCYC`, `PTRMXHCYC`, `PTRMXVEN`, `PTRMXHEN`, `P2MMIR` |
| `PWCH[0..7]` | `0x1600_7000` | 8 ch, `0x100` | `PWCHTRG`, `PWCHPAEN`, `PWS`, `PWAXCTL`, `PWCHCTL`, `PWCHSCCTL`, `PWCHABCTL`, `PWCHINTENB`, `PWCHINTFLG`, `PWSAA[4]`, `PWSAB[4]`, `PWLSIZE`, `PWDW`, `PWBANKMONI` |

This corrects the older note that put all per-channel blocks at `0x1600_4000..0x1600_6700`: that
range is the 40-channel OBD/OBT/SEN front-end table, while the P2M/PWCH actuators are at
`0x1600_6800/0x1600_7000` and LDIV at `0x1600_3000`.

---

## 3. Stock 6K / 5.9K / 4K readout and crop control

### 3.1 Raster inventory (proven strings and master table)

The RCP mode-name block in `app` (`0x1_1DC16C40..0x1_1DC1B5xx`, file off `0x0D848130..`) lists the
stock raster/fps/core combinations. Extracted examples:

| Mode class | Raster | Name / VA | Notes |
| :--- | :--- | :--- | :--- |
| 6K 3:2 open gate | 5952×3968 | `RCP_MODE_5952x3968_HEVC_420_IPPP_200M_24p_2CORE` `0x1_1DC16C90` | 2 encoder cores, 23/24/25/29p variants |
| 6K 17:9 | 5952×3136 | `RCP_MODE_5952x3136_HEVC_420_IPPP_200M_23p_2CORE` `0x1_1DC1AC08` | 23/24/25/29p |
| 6K 16:9 | 5888×3312 | `RCP_MODE_5888x3312_HEVC_420_IPPP_200M_29p_2CORE` `0x1_1DC16D50` | 23/24/25/29p |
| 6K 16:9 59.94p | 5888×3312 | `RCP_MODE_5888x3312_HEVC_420_IPPP_300M_59p_3CORE` `0x1_1DC1B518` | **3 cores**, excluded from whitelist |
| 4K DCI | 4096×2160 | `RCP_MODE_MP4_4096x2160_...` `0x1_1DC0E870` | 24p MP4 etc. |
| 4K UHD | 3840×2160 | `RCP_MODE_MOV_3840x2160_60P_...` `0x1_1DC0FF60` | 50/60p 150M |
| APS-C 3.3K | 3328×2496 | `RCP_MODE_MOV_3328x2496_...` `0x1_1DC100B0` | 23..60p |
| Stills | 6464×4320, 5984×4000, 5888×3312 | still RCP names `0x1_1DC16C40..` | photo sensor modes |

The master movie-quality table at `0x1_0FA4_ECE0` (file off `0x0012_8CE0`, 459 × `0x28` B records,
`0x81FA` sentinel) contains the same classes. Relevant 6K records:

| ID | f1 | w2 raster | fps code | bitrate | whitelist |
| ---: | ---: | ---: | ---: | ---: | :--- |
| `0x0138` | 6 | 10 (6k_5.9k_open_gate) | 3 (29.97) | 200M | `P001` |
| `0x014A` | 6 | 10 | 7 (59.94) | 300M | **excluded** |
| `0x014B` | 6 | 10 | 4 (47.95) | 300M | **excluded** |
| `0x014C` | 6 | 10 | 5 (48.00) | 300M | **excluded** |
| `0x014D` | 6 | 10 | 6 (50.00) | 300M | **excluded** |

So the encoder/quality graph already contains 6K 48/50/59.94p records; what it lacks is a
full-width, short-height **sensor** mode to feed them at that cadence. [PROVEN for records;
INFERRED for the sensor limitation]

### 3.2 Which fields control vertical crop and line count

**P2M vertical trim (proven field layout).** The `IM_PRO_SEN_P2M_Ctrl_Fix` packer at
`0x1_1DAA4CC0` writes:

| P2M offset | Register | Source struct field | Width |
| ---: | :--- | :--- | :--- |
| `+0x08` | `P2MCTL` | `cfg+0x00` | 32 bits |
| `+0x0C` | `P2MOFS` | `cfg+0x04` | 32 bits |
| `+0x10` | `PBSFT` | `cfg+0x08` | 32 bits |
| `+0x14` | `PCLPH` | `cfg+0x0C` | 32 bits |
| `+0x18` | `PKNECTL` | `cfg+0x10` | 32 bits |
| `+0x50` | `PTRMV` | `cfg+0x20` | 14 bits |
| `+0x54` | `PTRMH` | `cfg+0x1C` | 14 bits |
| `+0x58` | `PTRMVW` | `cfg+0x28` | 16 bits |
| `+0x5C` | `PTRMHW` | `cfg+0x24` | 24 bits |
| `+0x78` | `P2MMIR` | `cfg+0x40` | 1 bit |

A 2200-line window is numerically representable: `PTRMV = y0`, `PTRMVW = 2200`.
This is a **downstream trim**, not a sensor readout-height change.

**Correction from the independent sensor audit:** the packer does **not** write
`PTRMXVCYC` (`+0x60`), `PTRMXHCYC` (`+0x64`), `PTRMXVEN` (`+0x68`), or
`PTRMXHEN` (`+0x70`). A targeted scan found no stores to those offsets anywhere
in the HAL cluster. The prior table and the `PTRMXVEN = 1` sentence were wrong.
The 2200-line numbers are still representable, but the enable path is via
`P2MCTL`/other logic and is not proven. The downstream-trim conclusion is
unchanged.

**LDIV (proven field layout, vertical semantics partly unknown).** `LDIV[ch]` at
`0x1600_3000 + ch*0x200` has `LDIVIV` (`+0x0C`), `LDIVIHW` (`+0x10`), eight horizontal run modes
`LDIVLRMD[0..7]` (`+0x20..0x3C`), eight pixel modes `LDIVPMD[0..7]` (`+0x40..0x5C`), eight output
horizontal offsets/widths `LDIVOH[0..7]`/`LDIVOHW[0..7]` (`+0x60..0x9C`), and a single
`LDIVOVW` (`+0xA0`). `LDIVOVW` is named "output vertical width"; whether it is an active vertical
crop or a vertical strip size is **[UNKNOWN]** from static code alone. The eight `OH/OHW` pairs are
the proven horizontal strip mechanism (4 strips supported, `LDIV output count > 4` is an error
string at `0x1_1EB0CB40`). LDIV does **not** reduce sensor readout time.

**SENTOP timing.** `VHSET[4][2]` at `0x1600_0140..0x1600_015C`, `SGSET[4]` at
`0x1600_0170..0x17C`, `SGVADR` at `0x1600_0180/0x184`, `VMIVADR[4]`/`VMIHADR[4]`,
`CHOUTCTL` (`0x1600_0198`), and `SENDWCTL0..3` (`0x1600_01A0..0x1AC`) define VD/HD/SG timing and
channel output width. They can be retimed for a shorter frame, but they do not set the sensor's
internal line count.

**Sensor side (not in the dump).** There is **no IMX410/sensor mode table** in `rtdump.bin`.
The only `imx410` string is `ae_iso_gain_imx410_v11.c` at `0x1_1DF0A2A0` (file off `0x0DB3B790`),
an AE ISO-gain table, not a readout table. No `I2C`, `imx`, `sensor_init`, or per-mode register
blob for the sensor exists in any of the four spans. The first sensor-specific table is therefore
not present in the dumped spans; it must reside in the sensor MCU or an encrypted
`raw_kizu`/`hm_*` partition. [PROVEN for absence in rtdump; UNKNOWN for the external table's contents]

For a 6K 65:24 readout of ~2198 lines, the sensor-side fields that would have to change are the
standard IMX410-class Y-window/frame-length set: Y start `0x0346/0x0347`, Y end `0x034A/0x034B`,
output height `0x034E/0x034F`, frame length `0x0340/0x0341`, plus the mode/line-length registers
`0x0100/0x0110/0x0111`. These addresses are **external IMX410 knowledge, not read from
`rtdump.bin`**; they are listed only to identify the write-dependent boundary. [INFERRED]

---

## 4. 6K 65:24 (XPAN) representability

| Question | Answer | Basis |
| :--- | :--- | :--- |
| Is there a 65:24 movie mode/raster? | **No.** Only stills `aspectratio` items; no videoquality entry. | XML + master table + RCP names |
| Is 2200 lines numerically representable in P2M? | **Yes**, via `PTRMV` 14-bit and `PTRMVW` 16-bit. The `PTRMXVEN` enable is **not** written by the HAL packer, so the enable path is unproven. | P2M packer `0x1_1DAA4CC0`; independent sensor audit |
| Is 2200 lines representable in LDIV? | **Maybe** via `LDIVOVW`; semantics unproven. | LDIV map `0x1600_30A0` |
| Does the existing mode table contain a 2200-line sensor mode? | **No.** No 2198/2200/2208 raster entry was found in the mode/readout tables (full-image numeric hits are unrelated data). | Full-image scans |
| Would a downstream crop alone reach 48/60 fps? | **No.** Sensor still reads full height; P2M/LDIV/PWCH cannot shorten integration/readout. | Pipeline position |
| What is missing? | A sensor-side partial-height readout mode + matching SENTOP timing and P2M/PWCH geometry. | Synthesis |

The S9 precedent (~2200-line XPAN at 48 fps on the shared 24 MP L² sensor) is consistent with
this: the S9 change is a sensor readout mode, not a Milbeaut P2M crop. No S9 sensor table is
available in the repo; `S9___V21.bin` (`MC8259`, 172,915,712 B, 55 parts) has the same encrypted
`program` (46,923,776 B) and `compress_pr` (16,777,216 B) partitions as the S5 II.

---

## 5. Internal RAW: tap points, encoder, writer

### 5.1 Raw DMA tap (proven)

The sensor RAW path lands in DRAM through `PWCH[0..7]` at `0x1600_7000 + ch*0x100`:

| Register | Offset | Meaning |
| :--- | ---: | :--- |
| `PWSAA[0..3]` | `+0x40,48,50,58` | four 64-bit primary write addresses (ring A) |
| `PWSAB[0..3]` | `+0x60,68,70,78` | four 64-bit secondary write addresses (ring B) |
| `PWLSIZE` | `+0x80` | line pitch in bytes |
| `PWDW` | `+0x84` | data width / pack mode |
| `PWBANKMONI` | `+0x88` | bank monitor |
| `PWCHINTENB/FLG` | `+0x1C/+0x20` | `PWF` done, `PWEF` error, `PWXF` overflow |

`ce_imgpipe_sen_pwch_process` (body at `0x1_1D4BA270`; the name pointer is at `0x1_1D4BA758`; `0x1_1D4BA790` is a literal-pool/data pointer, not the entry) services
`PWF/PWEF/PWXF`, rotates `PWSAA/PWSAB`, and logs `w_addr={0x%08X, 0x%08X}`. This is the cleanest
RAW tap: the PWCH destination addresses already point at DRAM buffers owned by the SEN/ISP
container. [PROVEN for register layout; INFERRED for exact live ring ownership]

### 5.2 ISP RAW path and DNG compressor (proven presence)

`app` contains a complete ISP RAW data model and a DNG encode use case:

| Item | VA / string | Meaning |
| :--- | :--- | :--- |
| `stream_source...source_raw...raw_compress` | `0x1_1E7319D0` region | RAW source descriptor |
| `stream_destination.raw[%d]...` | `0x1_1EBB0598` region | RAW destination descriptor |
| `raw_compress = %d (0:uncomp, 4:dng)` | `0x1_1EBBB208` full format; `0x1EBBB21F` is the `raw_compress` substring | two RAW formats |
| `STL_DNG_RAW_ENCODE` | `0x1_1EB9DC18` | ISP use case name |
| `STL_DNG_RAW_DECODE` | `0x1_1EB9DC30` | ISP use case name |
| `COMPRESSED_DNG` | `0x1_1E7301B8` | still RAW compression class |
| `Isp_Front_raw_worker_task` | `0x1_1EBBADB8` | RAW→DNG worker (input raw, output dng) |
| `.DNG` extension | `0x1_1F9A9608` | still/RAW-development file naming |
| `.RW2` / `.RAW` extensions | `0x1_1F9A94B0` / `0x1_1F9A94C0` | still RAW / generic raw |
| `rec_cam_rawheader.c` + `VENUS 12bit CCD IMAGE` | `0x1_1EAB2CA8` / `0x1_1EAB2CF8` | still RAW header writer |

This shows an internal RAW **encode path for stills/RAW development is present**, but not a
movie RAW writer. Execution is not demonstrated here. [code/strings PROVEN; execution INFERRED/not demonstrated]

### 5.3 No proven movie RAW writer; ProRes RAW backend descriptors present

Exhaustive string scans find **no** `RAW movie`, `movie_raw`, `RAW encoder`, `RAW writer`, or
movie-RAW muxer/track symbols. The only video-adjacent RAW names are:
- `vRecTest_ProresRaw_*` (`0x1_1EABA1D8..0x1_1EABA220`) — test hooks for ProRes RAW, no writer.
- `sfw_front_module_prores_raw.c` (`0x1_1EAC0C10`) — ProRes RAW module, no movie RAW container.
- `.VRW` in `%c:\%02d_%.5s.VRW` (`0x1_1E7422E8`), used by a 10 MB diagnostic dump routine at
  `0x1_1CF2DEA0` (file off `0x0CB5F390`). It writes numbered debug files (`BRB`, `_1ST_`, `_2ND_`),
  not a MOV/MP4 RAW track. [PROVEN for absence; INFERRED that this is a debug path]

### 5.4 The four ProRes RAW 5.7K records and `0x1D06_3FB0`

**Correction (2026-11-28 live service-window audit):** the earlier revision of this table had the
master VAs shifted by nine records and mislabelled the records as “12-bit 6K HQ.” The
actual master records are:

| ID | Master VA / file off | f1 | w2 | w3 | w5 (Mbps) | w8 | w9 | Whitelist |
| ---: | :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| `0x0157` | `0x1_0FA52110` / `0x0012C110` | 9 | `0xA` | 3 | 2769 | 3 | 2 | none |
| `0x0158` | `0x1_0FA52138` / `0x0012C138` | 9 | `0xA` | 0 | 2215 | 3 | 2 | none |
| `0x015D` | `0x1_0FA52200` / `0x0012C200` | 9 | `0xA` | 2 | 2310 | 3 | 2 | none |
| `0x0160` | `0x1_0FA52278` / `0x0012C278` | 9 | `0xA` | 1 | 2217 | 3 | 2 | none |

The live service window `SVCWIN.BIN` contains the matching quality names:

```text
prores_30p_2769mbps_5_7k_raw_16bit
prores_24p_2215mbps_5_7k_raw_16bit
prores_25p_2310mbps_5_7k_raw_16bit
prores_c24p_2217mbps_5_7k_raw_16bit
```

The bitrate match is exact. These four records are therefore **`*_5_7k_raw_16bit`-named**; the 16-bit label is a service-name match, not a proven encoded bit depth.
not “12-bit 6K HQ.” Their `w2` field is `0xA`; `0x1_1D064EA0` reads `+0x8` (`f2`) and
returns `f2 > 4`, so even if the whitelist were bypassed these records are routed to the
USB-host/media gate, **not** the SD path. A stock SD-only S5 II therefore still cannot
internally record them. The `SVCWIN` service menu template also contains
`prores_60p_c4k_raw_12bit`, `prores_50p_c4k_raw_12bit`, `prores_30p_c4k_raw_12bit`,
`prores_25p_c4k_raw_12bit`, and `prores_24p_c4k_raw_12bit`.

`0x1_1D06_3FB0` (file off `0x0CC954A0`) is a four-ID predicate called by the
normal quality validator; it is not a general codec/RAW whitelist:
`(id - 0x157) <= 9 && ((1 << (id - 0x157)) & 0x243) != 0`, i.e. exactly
`{0x157, 0x158, 0x15D, 0x160}`. The whitelist validator calls it at `0x1_1D0019AC`; if it returns
true, the validator takes the `0x1_1D001920` path and returns 0 (reject). The four IDs are
therefore **not internally selectable through the normal whitelist** on the S5 II.

**What changed:** the earlier “no movie RAW writer / only 12-bit ProRes-class” wording is
no longer adequate. The firmware contains ProRes RAW 5.7K mode records, a coherent
encoder-mode family for the four `*_5_7k_raw_16bit`-named records (`0x3AF`–`0x3B2`), ProRes codec mapping
`0x407 -> ProRes_RAW` / `0x408 -> ProRes_RAWHQ`, and MOV `aprn`/`aprh` knowledge. The
module/test strings (`sfw_front_module_prores_raw.c`, `vRecTest_*ProresRaw*`, and a
`prores raw play` debug command) are logging/test hooks, not a production writer. The
service command table also contains a hidden `mov_test mov rec start raw` path that calls
the real `RecStart` with mode `0x3E5` (tag `CGR`, 1989 Mbps). That is a genuine
recorder-start request, but its mode is a different class-5 RAW mode, not one of the four
`*_5_7k_raw_16bit`-named records; it is a hidden engineering/test CLI, not a stock menu feature, and
acceptance is unverified. The event-4 handler `0x1F84A090` dispatches on mode `+0x90`;
the `raw` branch leaves it at 0, so it takes the default codec path, not the explicit RAW
branch. `mov_test` is also not reachable over 04DA:2370 as-is (FunctionFS vendor ops, not
a text shell). The named REC_FS chain is the `cnm_edt_api.c` metadata/index path, not
the 1989 Mbps payload writer; the media path is `StcConductorRecMov`, with a 10 s reserve
(~2.49 GB) and a ~374–520 MB buffer margin, and it is DFS/SD-oriented. **But 1989 Mbps =
248.6 MB/s, far above the S5 II SD path (~90–110 MB/s); the slow-card policy is backpressure
then `Layer Stop!!!`, with a blocking-write hang risk. This is not a usable SD recording
path.** The safe current statement is:

> **ProRes RAW `5_7k_raw_16bit`-named quality records, the encoder-mode family, codec mapping, and MOV
> `aprn`/`aprh` knowledge exist, but the normal S5 II whitelist rejects the four IDs and the
> recorder acceptance is unproven. Internal ProRes RAW is a gated lead, not proven working
> and not “absent.”**

HDMI/output-side use is independently supported by the stock `hdmi_raw` videoquality
entries; it is no longer the only interpretation of the four records. `[PROVEN records,
rejection, and backend; recorder acceptance unproven]`

---

## 6. S9 / XPAN comparison and stable diff format

### 6.1 S9 facts available in the repo

| Item | S5 II (MC8223) | S9 (MC8259) |
| :--- | ---: | ---: |
| `.UPD` size | 179,207,168 B | 172,915,712 B |
| Partitions | 58 | 55 |
| `program` | 46,923,776 B | 46,923,776 B |
| `compress_pr` | 16,777,216 B | 16,777,216 B |
| `vkizu_data` | 6,291,456 B | 9,437,184 B |
| `lut_data` + `lut2_data` | 2,228,224 + 8,781,824 B | 8,781,824 B (merged) |
| `grid_data` / `music` | present | absent |
| `dsh_adj` | absent | 131,072 B |
| Encryption | `program`/`compress_pr` flags=3 (entropy 8.00) | same |

The S9 `program` partition is the same size as the S5 II's, so a byte-level diff of the encrypted
partition is not meaningful. A later S9 diff must compare **decrypted live dumps** (or extracted
plaintext tables) with the schema below, not the `.UPD` ciphertext.

### 6.2 Stable table schema for a later S9 diff

Use one CSV/JSON row per table entry:

`model, firmware, region, table_name, table_va, table_file_off, entry_index, entry_va,
entry_file_off, key_id, field_name, field_offset, width_bits, value, value_hex, evidence_tag`

Required tables for the diff:
1. `SEN_REG_DESC` — `{mmio_addr, name_ptr}` from the per-block IO_PRO tables (P2M `0x1_1D9269C0`, PWCH `0x1_1D92A980`, PRCH `0x1_1D92EDF0`, LDIV `0x1_1D94CB70`); key = `name` (`IO_PRO.SEN.P2M[0].PTRMV.word`, etc.).
2. `MASTER_QUALITY` — 459 × `0x28` at `0x1_0FA4ECE0`; key = `w[0]`.
3. `RCP_MODE_NAMES` — NUL-terminated names at `0x1_1DC16C40..`; key = name.
4. `SENSOR_MODE_TIMING` — 28-byte `CE_SensorCtrl_Set_VD` entries indexed by channel
   (`madd x1, x4, #0x1c, x0`); key = channel/mode.
5. `P2M_GEOM` — per-channel `PTRMV/PTRMVW` snapshot; key = P2M channel. The direct SEN packer `0x1_1DAA4CC0` does not write `PTRMXVEN/PTRMXHEN`, but the PAS shadow packer `0x1_1DAA4B80` writes equivalent `+0x60/+0x64/+0x68/+0x70` fields; do not generalize the direct-packer statement.
6. `PWCH_RING` — per-channel `PWSAA[4]/PWSAB[4]/PWLSIZE/PWDW`; key = PWCH channel.
7. `RAW_USE_CASES` — `STL_DNG_RAW_ENCODE`, `STL_RCM_RAW_DECODE`, etc.; key = use-case name.

This format is model-neutral and can be populated for S9 once an S9 live/decrypted dump exists.

---

## 7. Proven / inferred / unknown

**Proven**
- 65:24 is stills-only in `MC8223_allmenu.xml`; the UI strings are at `0x1_1F1FC998` and
  `0x1_1F2BC450`; no 65:24 videoquality entry.
- Exact SEN/P2M/PWCH/LDIV register bases and field offsets (§2.2, §3.2).
- P2M vertical trim fields fit 2200 lines.
- Four `*_5_7k_raw_16bit`-named records (`0x0157`/`0x0158`/`0x015D`/`0x0160`; 16-bit label contested) are rejected by
  `0x1D06_3FB0`; their `w2=0xA` routes the ProRes gate to USB-host/media, not SD.
- DNG stills encode exists; ProRes RAW module/test strings (`sfw_front_module_prores_raw.c`,
  `vRecTest_*ProresRaw*`) and service-menu entries exist.
- S9 and S5 II share the same `program`/`compress_pr` partition sizes; both are encrypted.

**Inferred**
- P2M/LDIV/PWCH cannot shorten sensor readout time; a 48/60 fps XPAN mode needs a sensor-side
  partial-height mode.
- The four ProRes RAW records are external/HDMI or USB-host-side, not stock SD-internal.
- `.VRW` is a diagnostic dump extension, not an internal RAW movie format.
- `LDIVOVW` may provide a vertical output crop, but not a faster readout.

**Unknown**
- Contents of the sensor MCU / encrypted `raw_kizu`, `hm_*`, `hr_*` partitions.
- Exact IMX410 mode table and whether a 2198-line partial mode is already supported by the sensor
  but simply not compiled into the S5 II mode graph.
- Whether a 6K 16:9 59.94p `3CORE` mode can be fed at full width without an APS-C crop.
- Whether the recorder/encoder accepts the four ProRes RAW records or the hidden `0x3E5`
  mode end-to-end; the backend and MOV container knowledge are present, but no RAW clip exists.

---

## 8. First write-dependent limit

All host-side static evidence stops at the Milbeaut SEN interface. There is no sensor I2C mode
table in `rtdump.bin`, and the `program` span contains zero sensor-driver strings. Therefore the
first point that requires a live experiment is:

> **Program a sensor-side ~2198-line partial-height readout mode and synchronize the Milbeaut
> SENTOP VD/HD/SG timing and P2M/PWCH geometry to it.**

The write set would be the IMX410-class Y window/frame length (`0x0346/0x0347`, `0x034A/0x034B`,
`0x034E/0x034F`, `0x0340/0x0341`, `0x0100/0x0110/0x0111`) plus, on the Milbeaut side,
`SENTOP.VHSET/SGSET/SGVADR/CHOUTCTL/SENDWCTL`, `P2M.PTRMV/PTRMVW` (enable path unproven), and
`PWCH.PWLSIZE/PWDSA*`. This is a live sensor/register write and was **not executed**. If the
sensor is owned by an undumped MCU, the equivalent first step is a custom sensor-mode load/IPC
command, which is also a device write.

**No claim in this report depends on a write having been performed.**
