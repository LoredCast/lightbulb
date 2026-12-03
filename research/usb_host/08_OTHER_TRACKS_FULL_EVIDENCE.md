# S5 II — XPAN, Internal RAW, Format Gates, Boot Hook, and Persistence

**Full evidence, reasoning, and falsification companion to the SSD dossier**

**Date:** 2026-11-28  
**Target:** Panasonic DC-S5 II, model `MC8223`, firmware 3.7  
**Scope:** static analysis of the available RTOS/firmware/rootfs artifacts plus previously recorded live observations. No new camera, USB, PTP, sensor, flash, EEPROM, or boot-chain write was made for this document.  
**Purpose:** a self-contained packet for Neon or any independent reviewer. No shell, camera, or artifact access is required to read it.

---

## 0. Bottom line

| Track | Finding | Confidence |
|---|---|---|
| **XPAN 65:24 video** | No stock 6K/5.8K 65:24 movie mode, raster, or sensor readout. 65:24 exists only as a stills aspect ratio. A 2200-line downstream trim is representable, but it cannot make the sensor read out faster. | `PROVEN` for absence in the supplied XML/master tables/rtdump; `INFERRED` that a 48/60 fps mode requires a sensor-side partial-height mode; `UNKNOWN` for the encrypted sensor MCU tables |
| **Internal movie RAW** | The DNG/RAW-development encode path is present in code/strings (execution not demonstrated here). The firmware also contains ProRes RAW `5_7k_raw_16bit`-named quality records (16-bit label contested), a coherent encoder-mode family, **a real ProRes RAW encode-init path (profiles 8–11, Bayer 0–3)**, ProRes RAW codec mapping, and MOV `aprn`/`aprh` knowledge; the four IDs are whitelist-rejected and their `f2=10` routes them to the USB-host/media gate, not SD. The hidden `mov_test ... raw` path starts a real `RecStart`, but its mode `0x3E5` is a different class-5 RAW mode (1989 Mbps), not one of the four `*_5_7k_raw_16bit`-named records. **SD throughput is a no-go for 1989 Mbps** (248.6 MB/s vs ~90–110 MB/s camera path; firmware treats >799 Mbps as USB-SSD-only). End-to-end acceptance is unproven; the mode-row profile `0x42`→plugin 8–11 mapping is unknown, `0x3E5` has no master quality record, the event-4 handler reads codec type `+0x90` (left at 0 by the `raw` branch), and `mov_test` is not reachable over 04DA:2370 as-is. A short probe is not a usable recording path. | `PROVEN` records/descriptors/gates/SD ceiling; `UNKNOWN` shell transport/recorder acceptance; external HDMI RAW is stock |
| **400 Mbps All-I** | Produced on SD: C4K 4096×2160 29.97p, H.264 4:2:2 Intra 10-bit, ~400 Mbps. | `PROVEN-LIVE` (clip + stream validation) |
| **600 Mbps All-I** | Not tested; requires a V90 SD card. No USB host/media gate applies. | `PROVEN` gate; `UNKNOWN` production because no V90 card |
| **800 Mbps All-I** | USB-host/media-gated; cannot be enabled on stock SD-only S5 II. | `PROVEN` gate + missing DFS USB sink |
| **FHD ProRes 422 / 422 HQ** | Produced on SD. | `PROVEN-LIVE` (clips + stream validation) |
| **External HDMI RAW** | 12 stock `hdmi_raw` modes in both XMLs (5.9K 200 Mbps, C4K 150/100, A4K); `hdmi_raw` is AVIO output only. | `PROVEN` firmware/menu path; live external-recorder capture untested |
| **C4K / 5.8K ProRes** | USB-host/media-gated; no-go on stock SD-only S5 II. | `PROVEN` gate + missing DFS USB sink |
| **Boot chain** | `loader1` reads a 2 KiB header/8-slot (7 used) table, copies 1.64 MiB RTOS stage-1, and stages the second-stage app manifest/image at `0x4_2D0E_0000`; it does not copy the Linux images in the main path. `.UPD` verification is strong but update-path-only; no boot-time authentication found. | `PROVEN` for the reconstructed path; “no auth” is a not-found negative, not a mathematical proof |
| **SD body-code autoload** | No `DFS_Read` -> `blr`/`br`/`ic iallu` execution path found in the audited loader/RTOS/Linux surfaces. | `PROVEN` negative for audited surfaces; residual tasks/mask ROM/service menu `UNKNOWN` |
| **Warm resume** | `0x0840_C98D != 0` skips the first 785,408 B of RTOS stage-1 only; the second-stage app-manifest read is skipped separately by the same flag. The flag was `0x01` in the post-boot SRAM dump. App-region reload is unknown. | `PROVEN` branch mechanism; `INFERRED` flag meaning |
| **Persistence** | Movie format is `eep_ow+0xF0C6`; ProRes quality is `eep_ow+0xFB80`. Setters `0x1CF78A80`/`0x1CF78D60`; cold restore `0x1D0408A0`; fallback `0x1D001C40`. | `PROVEN` code path; on-media values `INFERRED` until eep_ow readback; Reset clearing `0xFB80` `INFERRED/UNKNOWN` |

---

## 1. XPAN 65:24 — stills-only, no stock 6K video mode

### 1.1 The claim

> The S5 II has **65:24 as a stills-photo aspect ratio only**. There is no stock 6K or 5.8K 65:24 movie mode, no 65:24 movie raster, and no sensor-side 2200-line readout mode in the supplied artifacts.

### 1.2 XML evidence

`MC8223_allmenu.xml` contains exactly two `menu_item_id_asprat_65:24` items:

```text
cmd_type="aspectratio"
cmd_value="65:24"
```

There are **zero** `videoquality` or `videofilter` entries containing `65:24`. The
items are still-photo aspect choices, not movie-quality records. `[PROVEN]`

The corresponding UI strings are:

```text
0x1_1F1FC998   "65:24"          UTF-16LE, file offset 0x0EE2DE88
0x1_1F2BC450   "65:24 / L 13M"  UTF-16LE, file offset 0x0EEED940
```

The `"L 13M"` suffix is a still-photo resolution label, not a movie bitrate.

### 1.3 Master-table and raster absence

The master movie-quality table at `0x1_0FA4_ECE0` (459 × `0x28`-byte records) and
the RCP mode-name block contain the stock 6K rasters:

```text
6K 3:2 open gate   5952×3968
6K 17:9            5952×3136
6K 16:9            5888×3312
5.8K               5728×3024 (where listed)
```

No 65:24 movie raster, no ~2200-line 6K mode, and no 65:24 `videoquality`
entry were found. `[PROVEN for absence in the supplied XML/master table/rtdump]`

### 1.4 A 2200-line trim is numerically representable — but downstream

The Milbeaut P2M block has a 14-bit vertical start and 16-bit vertical width:

| P2M offset | Register | Width | Written by the packer? |
|---:|---|---:|---|
| `+0x50` | `PTRMV` | 14 bits | yes |
| `+0x58` | `PTRMVW` | 16 bits | yes |

A 2200-line window is numerically representable:

```text
PTRMV  = y0
PTRMVW = 2200
```

The **enable path is not proven**: `PTRMXVEN` (`+0x68`) exists in the IO_PRO
register map, but the independent sensor audit found **no stores** to
`+0x60..+0x70` anywhere in the IM90 HAL cluster. The prior claim that the packer
writes `PTRMXVEN = 1` is wrong; the enable is via `P2MCTL`/other logic, not the
four `PTRMX*` fields as previously described. This does not change the main
point: P2M, LDIV, and PWCH are **downstream of the sensor's SLVS-EC output**.
They can crop/drop lines; they cannot shorten the sensor's integration and
readout time. A 48/60 fps XPAN mode needs a **sensor-side partial-height readout
mode** and matching SENTOP/P2M/PWCH timing. `[PROVEN PTRMV/PTRMVW; enable path
UNKNOWN; INFERRED timing]`

### 1.5 No sensor mode table in the dump

`rtdump.bin` contains no IMX410/sensor mode table. The only `imx410` string is:

```text
ae_iso_gain_imx410_v11.c   0x1_1DF0A2A0 / file off 0x0DB3B790
```

That is an AE ISO-gain table, not a readout table. No `I2C`, `imx`, `sensor_init`,
or per-mode sensor register blob exists in the four dumped spans. The first
sensor-specific table must be in the sensor MCU or an encrypted
`raw_kizu`/`hm_*` partition. `[PROVEN absence in rtdump; UNKNOWN external contents]`

### 1.6 S9 comparison

The S9 precedent is consistent with a sensor-side change:

- `S9___V21.bin` is `MC8259`, 172,915,712 B, 55 parts.
- It has the same encrypted `program` (46,923,776 B) and `compress_pr`
  (16,777,216 B) partition sizes as the S5 II.
- The repo does not contain an S9 sensor mode table.

So “the S9 does XPAN at 48 fps” does not prove the S5 II can do it by a
downstream crop; it is consistent with a sensor readout mode that the S5 II
mode graph lacks. `[INFERRED]`

**Local `.UPD` audit (2026-11-28):** the S5 II `raw_kizu_c`/`raw_kizu_d`
partitions are all zero; the S9 `raw_kizu_c/d` are high-entropy encrypted data;
`hm_c_ddr`/`hm_d_ddr` are high-entropy encrypted on both. No plaintext sensor
mode table is present in the local `.UPD` images. The missing table is therefore
in the sensor MCU / encrypted partition / a live sensor read, not recoverable
from the local firmware files alone.

### 1.7 What would falsify this

- A 65:24 `videoquality`/`videofilter` entry in `MC8223_allmenu.xml`.
- A 65:24 movie raster or ~2200-line mode in the master quality table.
- A 2200-line sensor mode table in `rtdump.bin` or an S9/S5 II sensor firmware
  diff that shows the S5 II already has it.
- A live 6K 65:24 movie mode producing a clip.

### 1.8 First write-dependent point

The first step that cannot be decided statically is a **sensor register/mode
write**: IMX410-class Y-window/frame-length (`0x0346/47`, `0x034A/4B`,
`0x034E/4F`, `0x0340/41`, `0x0100/0110/0111`) plus SENTOP
`VHSET`/`SGSET`/`SGVADR`/`CHOUTCTL`/`SENDWCTL` and P2M/PWCH geometry. Not
executed.

---

## 2. Internal RAW — DNG stills plus a gated ProRes RAW lead

### 2.1 The claim

> The S5 II has a stills/RAW-development DNG compressor. The firmware also
> contains ProRes RAW 5.7K quality records, a coherent encoder-mode family,
> ProRes RAW codec mapping, and MOV `aprn`/`aprh` knowledge. The four matching
> IDs are rejected by the normal whitelist. The earlier “no movie RAW writer”
> wording is no longer safe: the backend is present, but end-to-end recorder
> acceptance and valid file output are **not proven**.

### 2.2 RAW DMA tap exists

The sensor RAW path lands in DRAM through `PWCH[0..7]` at
`0x1600_7000 + ch*0x100`:

| Register | Offset | Meaning |
|---|---:|---|
| `PWSAA[0..3]` | `+0x40,48,50,58` | four 64-bit primary write addresses |
| `PWSAB[0..3]` | `+0x60,68,70,78` | four 64-bit secondary write addresses |
| `PWLSIZE` | `+0x80` | line pitch |
| `PWDW` | `+0x84` | data width / pack mode |
| `PWBANKMONI` | `+0x88` | bank monitor |
| `PWCHINTENB/FLG` | `+0x1C/+0x20` | done/error/overflow |

`ce_imgpipe_sen_pwch_process` at `0x1_1D4BA270` services those interrupts and
rotates the address rings. The name pointer is at `0x1_1D4BA758`; `0x1D4BA790`
is a literal-pool/data pointer, not the entry. This is a real RAW tap, but it is
a DMA/ISP tap, not a movie file writer. `[PROVEN register layout; INFERRED live
ring ownership]`

### 2.3 DNG stills encode path is present; ProRes RAW path is a separate lead

`app` contains the RAW→DNG use case (code/strings; execution not demonstrated here):

```text
raw_compress = %d (0:uncomp, 4:dng)   0x1_1EBBB208 (substring at 0x1EBBB21F)
STL_DNG_RAW_ENCODE                    0x1_1EB9DC18
STL_DNG_RAW_DECODE                    0x1_1EB9DC30
COMPRESSED_DNG                        0x1_1E7301B8
Isp_Front_raw_worker_task             0x1_1EBBADB8
.DNG extension                        0x1_1F9A9608
.RW2 / .RAW extensions                0x1_1F9A94B0 / 0x1_1F9A94C0
rec_cam_rawheader.c                   0x1_1EAB2CA8
"VENUS 12bit CCD IMAGE"               0x1_1EAB2CF8
```

That shows an internal still/RAW-development encode path is present. It does not by itself
prove a movie RAW writer. The separate `RCP_MODE_*PRORES_RAW*`/`vRecTest_ProresRaw*`
evidence below is the reason the writer question is now open rather than a flat
negative. `[PROVEN DNG path; ProRes RAW backend present; end-to-end acceptance unproven]`

### 2.4 Writer/muxer status: old “absence” argument is not sufficient

An exhaustive scan found no literal `RAW movie`, `movie_raw`, movie RAW encoder,
movie RAW writer, or movie-RAW muxer/track string. That is **not** proof that no
writer exists: a ProRes RAW muxer/writer may use ProRes-generic function names.
The relevant video-adjacent names are:

```text
vRecTest_ProresRaw_*            0x1_1EABA1D8..0x1_1EABA220   test hooks
sfw_front_module_prores_raw.c  0x1_1EAC0C10                  module name
.VRW                            %c:\%02d_%.5s.VRW            debug dump
```

The `.VRW` writer at `0x1_1CF2DEA0` is a 10 MB diagnostic dump routine that
writes numbered debug files (`BRB`, `_1ST_`, `_2ND_`), not a MOV/MP4 RAW track.
`[PROVEN for .VRW debug-only; separate ProRes RAW backend present; end-to-end acceptance unproven]`

### 2.5 The four ProRes RAW 5.7K records

**Correction:** the earlier table’s master VAs were shifted by nine records and
mislabelled the records as “12-bit 6K HQ.” The actual records are:

| ID | Master VA / file offset | f1 | w2 | w3 | w5 (Mbps) | w8 | w9 | Internal whitelist |
|---:|---|---:|---:|---:|---:|---:|---:|---|
| `0x0157` | `0x1_0FA52110` / `0x0012C110` | 9 | `0xA` | 3 | 2769 | 3 | 2 | none |
| `0x0158` | `0x1_0FA52138` / `0x0012C138` | 9 | `0xA` | 0 | 2215 | 3 | 2 | none |
| `0x015D` | `0x1_0FA52200` / `0x0012C200` | 9 | `0xA` | 2 | 2310 | 3 | 2 | none |
| `0x0160` | `0x1_0FA52278` / `0x0012C278` | 9 | `0xA` | 1 | 2217 | 3 | 2 | none |

`SVCWIN.BIN` contains the exact matching names:

```text
prores_30p_2769mbps_5_7k_raw_16bit
prores_24p_2215mbps_5_7k_raw_16bit
prores_25p_2310mbps_5_7k_raw_16bit
prores_c24p_2217mbps_5_7k_raw_16bit
```

The bitrate match is exact. The service names call these **ProRes RAW 5.7K 16-bit** records, not
“12-bit 6K HQ.” **Bit-depth caveat:** the project's master-table decoder labels the same bytes
`6k_5.9k_open_gate` / `prores_raw_hq_12bit` / `12bit_raw`, so the “16-bit” label is a
service-name/bitrate match, not a proven encoded bit depth. Their `w2` is `0xA`; `0x1_1D064EA0` reads `+0x8` (`f2`) and
returns `f2 > 4`, so the four records route to the **USB-host/media** gate, not
the SD path. Even a whitelist bypass would not by itself make them SD-internal.
The service template also contains `prores_*_c4k_raw_12bit` entries.

`0x1_1D06_3FB0` (file off `0x0CC954A0`) is a four-ID predicate called by the
normal quality validator; it is not a general codec/RAW whitelist:

```text
(id - 0x157) <= 9 && ((1 << (id - 0x157)) & 0x243) != 0
```

which selects exactly `{0x157, 0x158, 0x15D, 0x160}`. The whitelist validator
calls it at `0x1_1D0019AC`; if it returns true, the validator takes the
`0x1_1D001920` path and returns 0 (reject). The four IDs are therefore not
selectable through the **normal whitelist** on the S5 II.

That is a gate, not proof of encoder absence. `rtdump.bin` also contains
`RCP_MODE_*PRORES_RAW*` names, and `SVCWIN.BIN` contains `prores_*_raw_16bit` /
`prores_*_raw_12bit` menu entries plus `sfw_front_module_prores_raw.c`,
`vRecTest_ProresRaw_GetYc*`, and `vRecTest_StartTestProresRaw`. The independent
audit found 52 `RCP_MODE_*PRORES_RAW*` names, a coherent encoder-mode family for
the four 5.7K records (`0x3AF`–`0x3B2`), ProRes codec mapping
`0x407 -> ProRes_RAW` / `0x408 -> ProRes_RAWHQ`, and MOV `aprn`/`aprh` entries.
The backend is present — and the S5 II `app` contains a **real ProRes RAW
encode-init path** (`SetInitParamEncode` accepts profiles 8–11; `proresIf`
accepts Bayer 0–3), not just descriptors. What is missing is proof that the
recorder passes RAW profile to the plugin and writes a valid file. The
mode-row `0x42`→plugin 8–11 mapping is unknown. Estimate: **~50–60%**
recorder/encoder acceptance, **~15–25%** valid SD file.
`[PROVEN encode-init code; mapping/runtime acceptance unproven]`

**Service-mode evidence (new):** the service table contains `mov_test`
(`0x1_1D204210`). Its hidden `mov rec start raw` path calls the real `RecStart`
wrapper `0x1_1CE509F0 -> 0x1_1F83FA10` with mode ID `0x3E5`, mode-table entry
466, tag bytes `RGC\0` (printed `CGR` as a big-endian fourCC), 1989 Mbps,
29.97p, profile `0x42`. This is a genuine recorder-start request, not a
log-only test.

Mode `0x3E5` is **not** one of the four `*_5_7k_raw_16bit`-named records. The four master IDs
map by exact bitrate/frame rate to encoder rows `0x3AF/0x3B0/0x3B1/0x3B2`,
class 4, tags `RDE`–`RDH`. Mode `0x3E5` is a RAW-class row (`+0x14 = 5`),
1989 Mbps at 29.97p. Its raster is **unresolved**: C4K/UHD-class is the better structural match for
the six-member 59.94/50p family and the `prores_*_c4k_raw_12bit` names; 5.7K-class
is the better bitrate match. The exact raster is not encoded in the 60-byte row.
The command bypasses the four-ID whitelist and the `w2 > 4` gate because it
calls `RecStart` directly with a recorder mode, but it still must pass the
recorder's own acceptance, encoder/resource, volume, and muxer checks.

The event-4 message is consumed by `0x1_1CE568D0` type 4 -> `0x1_1F84CBE0` ->
`0x1_1F84A090`, which dispatches on the copied mode struct's codec-type field at
`+0x90`. The `raw` branch leaves `+0x90 = 0`, so the handler takes the **default
path `0x1_1F84AB40`**, not the explicit RAW branch. This is a concrete static
failure point.

The named REC_FS chain (`0x1EE2EA68 -> 0x1F85B7C0 -> 0x1F84D8D0 ->
DFS_Open`) is the **`cnm_edt_api.c` metadata/index path**: 16-byte records,
a 128-record / 2 KiB ring, and a 40-byte header. It is **not** the 1989 Mbps
video-payload writer. The actual media path is `StcConductorRecMov`, which
requires a **10-second media reserve (~2.49 GB)** and a **~374–520 MB
buffer-full margin**, throttles at 50%/80% occupancy, and on a slow card backs
off then performs a controlled `Layer Stop!!!`. A blocking `DFS_Write` or the
100 ms × 10000 open-retry loop can hang. No USB-only path was found.

The SD path still cannot sustain 248.6 MB/s: the firmware's normal gate treats
>799 Mbps as USB-SSD-only, the SD speed-class gate tops at V90 (90 MB/s), and
measured S5 II SD throughput is ~90–110 MB/s. A very short buffer-limited start
may occur, but this is a recorder-acceptance probe, not a usable SD recording
path.

`mov_test` itself is an **HJ Shell** command, not a USB PTP property. `04DA:2370`
is a FunctionFS vendor-op bridge, not a text shell; the RTOS shell transport is
unidentified. Gate S is **closed**. See `s5ii_os/REC_START_RAW_ANALYSIS.md`
for the full trace.

### 2.6 What would settle or falsify this

- A recorder call path that can consume the four `*_5_7k_raw_16bit`-named IDs.
  A mode-ID patch to `0x3AF`–`0x3B2` only makes sense with a USB DFS sink
  (absent stock) or an external recorder; those rates are 277–346 MB/s and
  cannot be written to the S5 II SD path.
- A service-menu/whitelist path that selects `0x0157`/`0x0158`/`0x015D`/`0x0160`.
- A produced clip with an internal ProRes RAW movie container.
- A different `0x1D063FB0` behavior on a model/region that permits them.

### 2.7 First testable step

If the ProRes RAW lead survives verification, the first test is **not** writing a
new encoder. It is a read-only trace of the quality/menu/service path, followed
by a controlled service-mode quality/whitelist test. A custom RAW
encoder would only be needed if the existing ProRes RAW module cannot write the
records.

---

## 3. Other formats — All-I and ProRes

### 3.1 400 Mbps All-I — produced

Mode:

```text
mov_30p_400mbps_c4k_10bit
C4K 4096×2160, 29.97p, H.264 High 4:2:2 Intra, 10-bit
399,875,253 bps
```

Clip:

```text
PS528801.MOV
341,948,706 B
SHA-256 0ddc0fcb54c92d9c715e3716e8ac0d542b47fe788ee385da8743ede101a7c186
195/195 I-frames
6.5065 s
clean MOV finalization
```

Patch regions: `P001 pair[0]` (`0x1_1E75_70E0`), NTSC template index 1
(`0x1_0FA0_0348`), live buffer index 1 (`0x1_0F9F_F0A8`). All regions were
restored. **400M persistence across a battery pull was not independently
verified**; only ProRes persistence was directly observed. Do not infer 400M
persistence from that test.

### 3.2 600 Mbps All-I — V90 gate, not tested

Candidate `0x009E`:

```text
0x01E5  mov_60p_600mbps_c4k_422_10bit
C4K 4096×2160, 59.94p, 600 Mbps, APS-C 1.5× crop
f1=6, f2=6, f3=7, w5=600, w6=0, w8=1, w9=1
```

Media gate:

- `0x1_1D06_4EE0` returns 0 for 600M (`mbps > 799` is false).
- `0x1_1CF8_5420` checks 600M and requires SD Video Speed Class > 89 (V90)
  via `[0x1_15D7_1B18]`.
- 600M = 75 MB/s; V90 minimum 90 MB/s.
- No USB host/media gate applies.

Status: not tested; no V90 card. The blocker is card class, not the USB-SSD sink.

### 3.3 800 Mbps All-I — USB-host/media gated

Candidate `0x009A`:

```text
0x01E4  mov_60p_800mbps_c4k_422_10bit
C4K 4096×2160, 59.94p, 800 Mbps, APS-C 1.5× crop
800M = 100 MB/s, above V90 guaranteed 90 MB/s
```

Gate:

- `0x1_1D06_4EE0`: fmt==6 and mbps > 799 → returns 1.
- Five callers check `[0x1_1608_CBE0 + 0x6BF5] == 1` (USB host/power state; not
  a proven SSD-mount flag) and reject/clear SD slots when it is 0.
- Live dump `+0x6BF5` = 0.
- Even with `+0x6BF5=1`, the stock S5 II has no USB DFS volume; the recorder
  still has no place to write the file.

Status: not testable as a stock SD recording; the USB-SSD sink is absent.

### 3.4 FHD ProRes 422 — produced

Two-region patch (format buffer + `P001 pair[10]`) made ProRes selectable:

```text
active_fmt = 9
active quality = 0x01EF
proxy +0x5AD2 = 0 (OFF)
```

Clip:

```text
PS528802.MOV
313,889,936 B
SHA-256 f6baf6b3c735bd3561b8b5da8211f5abd972ed5dc57bf09fed51994568023d5c
ProRes Standard 422
1920×1080, 29.97p, 10-bit 4:2:2
150,935,024 bps
480/480 I-frames
16.016 s
clean MOV
```

### 3.5 FHD ProRes 422 HQ — produced

`0x0167` / QID `0x02AB`:

```text
prores_30p_227mbps_422_hq_10bit
1920×1080, 29.97p, 227 Mbps
f2=4 -> 0x1D064EA0 returns 0 (SD-eligible)
Already in prores_ntsc[28] at 0x1_0FA0_16A8
```

Clip:

```text
PS528803.MOV
204,823,576 B
SHA-256 f4665925968c7e710de4afbb1a0fbeb8248dbc0988f51653a20b2db84486ba4d
1920×1080, 29.97p, 10-bit 4:2:2
226,397,401 bps
210/210 I-frames
7.007 s
clean MOV
```

### 3.6 C4K / 5.8K ProRes — USB-host gated

`0x1_1D06_4EA0`:

```text
if fmt != 9: return 0
return record->f2 > 4
```

- FHD ProRes `f2=4` → 0 → SD-eligible.
- C4K ProRes `f2=6`, 5.8K `f2=11` → 1 → the same five-caller USB host/media
  gate as 800M.
- C4K/5.8K ProRes require `+0x6BF5 == 1`, but that flag is a host/power state,
  not proof of a mounted SSD. The stock S5 II DFS sink is absent, so these are
  **NO-GO on SD-only**.

Candidate table:

| Mode | ID | QID | Raster | Mbps | f2 | Gate |
|---|---|---|---:|---:|---:|---|
| C4K ProRes 422 | `0x01E6` | `0x02A0` | 4096×2160 29.97p | 648 | 6 | USB host |
| 5.8K ProRes 422 | `0x01D0` | `0x0302` | 5776×3056 29.97p | 1293 | 11 | USB host |
| 5.8K ProRes HQ | `0x01CC` | `0x02FE` | 5776×3056 29.97p | 1939 | 11 | USB host |
| FHD ProRes 422 | `0x01EF` | `0x02AC` | 1920×1080 29.97p | 151 | 4 | SD |
| FHD ProRes 422 HQ | `0x0167` | `0x02AB` | 1920×1080 29.97p | 227 | 4 | SD |

### 3.7 What would falsify this

- A stock 800M or C4K/5.8K ProRes clip produced on SD.
- A V90 card producing 600M (this would only close the 600M question).
- A different `0x1_1D06_4EE0`/`0x1_1D06_4EA0` gate or a recorder path that
  bypasses it.
- A stock USB DFS volume (which would also change the SSD conclusion).

### 3.8 External RAW is stock: HDMI RAW output modes exist

Both stock menu XMLs contain 12 `hdmi_raw` videoquality items:

```text
MC8223_allmenu.xml
MC8223X_allmenu.xml
```

S5 II examples:

```text
hdmi_raw_mov_30p_200mbps_5_9k_10bit   5888x3312,29.97p
hdmi_raw_mov_25p_200mbps_5_9k_10bit   5888x3312,25.00p
hdmi_raw_mov_24p_200mbps_5_9k_10bit   5888x3312,23.98p
hdmi_raw_mov_60p_150mbps_c4k          4128x2176,59.94p
hdmi_raw_mov_50p_150mbps_c4k          4128x2176,50.00p
hdmi_raw_mov_30p_100mbps_c4k          4128x2176,29.97p
hdmi_raw_mov_50p_150mbps_a4k          3536x2656,50.00p
hdmi_raw_mov_30p_100mbps_a4k          3536x2656,29.97p
```

Titles are literally `HDMI RAW 5888x3312,29.97p`, etc. The service handler
`hdmi_raw` confirms the output-side implementation: its usage is

```text
raw(0:OFF, 1:FULL, 2:S35, 3:S35Anamo, 4:mFTS, 5:mFTSAnamo,
    6:5.7K, 7:5.8K, 8:4.4K)
rate(4:30p, 6:60p, 10:120p)
```

It overrides AVIO VFmt `+0x24`/`+0x28` and calls `AVIO_ChangeVFmt`; it does not
call RecStart, DFS, or any file writer. This is a **stock external-output path**,
not an internal file writer. It makes an external HDMI RAW recorder a realistic
route without a boot hook or firmware patch. The camera still has no
demonstrated internal RAW file sink.

### 3.9 Service-mode command surface (new)

`SVCWIN.BIN` contains a 170-entry service command table at
`0x1_1FD21298` (`{name, handler, help}`, 24 bytes/entry). Relevant entries:

| Command | Handler | Help |
|---|---|---|
| `sethosttrue` / `sethostfalse` | `0x1_1FC21FE0` / `0x1_1FC21FC0` | **sub-micon diagnostic flag**, not USB host |
| `hdmi_raw` | `0x1_1CE3E570` | external AVIO HDMI RAW output |
| `rec_test` | `0x1_1D276090` | diagnostic test dispatcher |
| `rec_mode_ctrl` | `0x1_1CF30830` | debug rec-mode parameter setter |
| `mov_test` | `0x1_1D204210` | movie test CLI; hidden `mov rec start raw` |
| `sfwmode` | `0x1_1FC23090` | sleep/wake FileWrite test |
| `set_capture_param` | `0x1_1CF82A70` | directory/file prefix only |
| `rd` / `wr` | `0x1_1FC21AF0` / `0x1_1FC21BA0` | DFS file <-> memory helpers |
| `dfs` | `0x1_1CF3AE60` | disabled stub (`DFS_TEST_ENABLE=0`) |

`sfwmode` is a sleep/wake FileWrite test; `smu`/`smu64` are shared-memory
allocators, not sensor management. `rec_test` queues diagnostic test IDs;
`rec_mode_ctrl` only stores debug rec-mode parameters. `rd`/`wr` use DFS volumes
that are already mounted; they do not start USB host or mount anything. The DFS
code contains USB mass-storage stream hooks, but no service command starts the
host or mounts a volume. `dfs` is a disabled stub (`DFS_TEST_ENABLE=0`). `sethosttrue/false` writes a sub-micon bool/log record and does
**not** call `USB_StartHost`.

The only real recorder path in the table is `mov_test mov rec start raw`:
handler `0x1_1D204210`, tail branch `0x1_1D2008C0`, mode ID `0x3E5`, mode table
entry 466, tag bytes `RGC\0` (printed `CGR`), 1989 Mbps, 29.97p. It calls the
real `RecStart` wrapper `0x1_1CE509F0 -> 0x1_1F83FA10` with a RAW-coded mode
struct. Mode `0x3E5` is class 5, **not** one of the four `*_5_7k_raw_16bit`-named records; it
its raster is C4K/UHD-class or 5.7K-class, unresolved. This is an HJ Shell
engineering/test command, not a stock menu feature; static analysis cannot
confirm that the S5 II recorder accepts it. The recorder's REC_FS layer writes
through DFS and logs “Output buffer data to SD”; no USB-only path was found.
The event-4 handler `0x1_1F84A090` dispatches on mode `+0x90`, which the `raw`
branch leaves at 0, and the shell is not reachable over 04DA:2370 as-is. It is
the strongest hidden recorder-test case, but **not a viable internal-RAW path**
and not a `5_7k_raw_16bit` shortcut.

---

## 4. Boot hook — boot chain, authentication, warm resume, autoload

### 4.1 Boot chain

`loader1` is the EL3 first-stage at `0x0820_0000..0x0821_FFFF` (128 KiB). It
reads a 2 KiB boot header from NAND sector 0 into `0x0840_C990`, an
8 × `0x20` table; slots 0–6 are the seven used load entries and slot 7 is a
reserved entry (`dest=0`, `start=0xE726`, `count=0x250`). Its main path
(`0x0820_20A8`) copies **only entry 0**:

```text
RTOS stage-1: 1,724,928 B (1.64 MiB) -> 0x4_0F92_6000
```

It stages the second-stage app manifest/image at `0x4_2D0E_0000`; it does not
copy the Linux images in its main path. `program` is staged at `0x4_2D0E_0000` via the second-stage app
manifest at NAND sector `0x16600`. `[PROVEN]`

### 4.2 Authentication

`loader1` has no AES/SHA/ECDSA/CRC instructions or tables; its copy API performs
only range validation:

```text
device index <= 3
offset < device_size
offset + count <= device_size
```

The 1.64 MiB RTOS stage-1 contains no SHA-256 K table, AES S-box, or CRC32
table. The full 261 MB dump contains one SHA-256 K table, one IEEE CRC32 table,
and one AES S-box, all in the `.UPD` update module at `0x1_1E84_0380`,
`0x1_1E84_24E0`, and `0x1_1E84_28E0`; they are not used by the boot path. No
boot-path function that hashes/verifies `program`, `postboot`, the app region,
or the Linux images was located. `[PROVEN for the audited windows; “not found”,
not a mathematical proof of absence]`

`.UPD` package verification is separate and strong:

```text
magic "UPD\0"; model "MC8223"; version 0x0374_0374
CRC32 over 0x200..EOF
ECDSA P-256 (r||s) at +0x220
AES-CTR-class per-partition encryption, 12-byte nonce at +0x4C
SHA-256 plaintext digest at +0x2C
58 partition entries at +0x2DC, 0x5C bytes each
```

It is update-path verification, not boot-time content verification. `[PROVEN]`

### 4.3 Warm resume

The loader's resume decision:

```text
0x0820_4518  ldr w20, [0x0840_06CC]   ; DDR mode
0x0820_4524  cmp w20, #1              ; full training
0x0820_4530  cmp w20, #2              ; exit retention
else                                  ; quickboot
```

Separately, the resume flag is the byte from `0x0820_1550`, stored at
`0x0840_C98D` (`sp+0x5D`). In the post-boot SRAM dump, `0x0840_C98D = 0x01`.
When nonzero, the branch at `0x0820_2230` skips the first **785,408 B** of RTOS
stage-1 only; it separately skips the second-stage app-manifest read. Whether
the `0x1CA39000+` app region is retained or reloaded is **unknown**. The loader
also stores the resume byte to `0x4_0008_0108`. `[PROVEN branch mechanism;
INFERRED flag meaning; UNKNOWN app-region reload]`

### 4.4 Service vs normal fork

The loader and load table are identical for both modes. The earliest observed
divergence is the Linux `usbd` gadget-profile selection:

```text
0x404D18  profile selection
0x4022E4 / 0x40231C  VID/PID
```

It is driven by a 120-byte ICC config message. The producer of that message (the
key-combo decision) is outside every available dump. `[PROVEN for usbd; UNKNOWN
for the producer]`

### 4.5 SD body-code autoload

No `DFS_Read` -> `blr`/`br`/`ic iallu` body-code execution path was found in:

- `loader1`, the 8-slot/7-used load table, RTOS stage-1, `usermain()`;
- app-start/lens/GOT/update/media DFS paths;
- 49/49 Linux init scripts, `usbd`, `dfs`, `nwa`, `nws`, `psm`, `ua`, `ua_p2`,
  `cam.fcgi`;
- the 212 USB service opcode handlers.

A full BL scan over `program` + `app` found `DFS_Open` 65 call sites,
`DFS_Close` 128, `DFS_Read` 49, `DFS_Write` 48, `DFS_Seek` 26. The examples are
data reads (GOT, update files, media), not code loading. `ic iallu` appears only
at boot/cache-init sites; no `DFS_Read` is followed by a branch to the read
buffer or an I-cache invalidate. `[PROVEN for audited surfaces]`

Residual gaps: 304 of 308 RTOS task entries are not individually dumped; the
on-camera service menu UI, firmware-updater boot probe, mask ROM, and the
un-disassembled rootfs2 daemons are not fully covered. The 49/49 init scripts
and `/etc/fstab` are covered; the four previously missing scripts contain no SD
path, and fstab has no SD/USB entry. The negative is therefore “not found in the
audited surfaces,” not “zero SD autoload everywhere.”

### 4.6 Candidate hook sites

| Site | Address | Stock value / role | Risk |
|---|---|---|---|
| **H1** op `0x66` handler + service cave | `0x1_1FCF_02D0`; cave `0x1_1FCF_0000..02CF` | Stock `0xAA0003E4`; service-mode-only; 720 B cave; full backup/restore required | Medium-high; crash kills service dispatcher |
| **H2** `TSK4302` input hook | `0x1_1D0A_BA10` site A; `0x1_1D0A_BB80` site B | Stock `0x97FFFCAC` / `0x97F09EBC`; only candidate that could affect stock mode if it survives | Medium; UI/input impact |
| **H3** `DFS_Open` wrapper | `0x1_1CF_325D0` | 65 call sites; highest blast radius; recursion risk | High; not recommended first |

The “720 B zero cave” is not guaranteed zero. Clean `SVCWIN.BIN` is zero, but
`SVCWIN_raw.BIN` has 495/720 nonzero bytes and the archived dispatch dump has
code/data there; the live 2026-11-28 session found it zero and restored it.
Full 720 B stock-byte backup/restore is mandatory. **“Volatile” means
battery-pull-cleared, not normal-switch-cleared:** a normal switch may preserve
DRAM, and H2/H3 survival into stock mode is unproven. `[PROVEN cave state;
INFERRED survival]`

### 4.7 What would falsify this

- A boot-path hash/signature/CRC call covering `program`/`postboot`/app/Linux.
- An SD body-code autoload path (`DFS_Read` followed by branch/I-cache invalidate).
- A warm-resume app-region reload proof (read-only marker or disassembly of the
  missing stage-1 decompressor).
- A service-mode hook that survives a normal switch and is reached in stock mode.

### 4.8 First write-dependent points

The first write-dependent questions are:

1. Does the RTOS stage-1 reload the app region (`0x1_1CA3_9000+`) on a warm resume?
2. Does a Service-Mode hook survive a normal switch into stock mode and get reached?
3. Is the service-mode mode/PID decision a single writable flag?

The minimal marker experiment is a benign 4-byte value in unused app padding,
a normal power switch, read back; then the existing site-A survival test. Not
executed. No boot-chain/flash/EEPROM write is proposed.

---

## 5. Persistence — `eep_ow`, not `eep_fix`/`menu_save`

### 5.1 Store

| Setting | eep_ow offset | Mirror VA | Notes |
|---|---:|---|---|
| Recording format (`fmt`) | `+0xF0C6` | `0x1_0F81_F0C6` | authoritative |
| ProRes / `fmt=9` quality | `+0xFB80` | `0x1_0F81_FB80` | authoritative |
| MOV / `fmt=6` quality | `+0xFB7E` | `0x1_0F81_FB7E` | separate |
| AVCHD / `fmt=0` quality | `+0xFB7A` | `0x1_0F81_FB7A` | separate |

`eep_ow_a`/`eep_ow_b` are the 128 KiB EEPROM partitions (tags
`0x161C06`/`0x161E06`), mirrored at `0x1_0F81_0000`/`0x1_0F83_0000`. They are
outside the `rtdump.bin` start (`0x1_0F92_6000`) and are encrypted in the `.UPD`.
`[PROVEN mirror fields; INFERRED flash mapping]`

`eep_fix` and `menu_save` are not the movie format/quality store. `menu_save` is
all `0xFF` at the factory; `eep_fix` is a different span. `[PROVEN code path;
INFERRED Linux-side menu_save]`

### 5.2 Setters and restore

```text
format setter:        0x1CF78A80
quality setter:       0x1CF78D60
cold-boot restore:    0x1D0408A0
sanitizer:            0x1D034D10
getter:               0x1D035420
validator fallback:   0x1D001C40
config builder:       0x1D0643F0
```

**Live readback (2026-11-28, read-only `op 0x75`):**

```text
u8  0x1_0F81_F0C6 = 0x06     ; MOV active
u16 0x1_0F81_FB7E = 0x013A   ; MOV quality
u16 0x1_0F81_FB80 = 0x0167   ; saved ProRes HQ
```

This directly confirms that MOV selection leaves the saved ProRes field intact.
The `eep_ow_b` mirror matches: `0x1_0F83_F0C6 = 0x06`,
`0x1_0F83_FB7E = 0x013A`, `0x1_0F83_FB80 = 0x0167`. The `eep_adj` mirror
fields read zero.

The format setter writes `eep_ow+0xF0C6` and live `+0x4EFA`. The quality setter
for `fmt=9` writes `eep_ow+0xFB80` and live `+0x59B4`. The restore reads
`eep_ow+0xF0C6` and populates the live fmt/quality slots. The validator failure
returns the saved ProRes quality via `0x1D001C40`, which is why `0x01EF` survived
a battery pull even with stock `P001`. `[PROVEN]`

### 5.3 MOV selection

Selecting MOV:

```text
writes eep_ow+0xF0C6 = 6
writes MOV quality eep_ow+0xFB7E
does NOT write eep_ow+0xFB80 (ProRes quality)
```

So MOV selection is sufficient for the next cold boot to restore MOV, but it
does **not** erase the saved ProRes quality. Stock Reset is the only observed
clean path that clears `0xFB80`; whether Reset always overwrites it is
`INFERRED/UNKNOWN`. `[PROVEN for setter behavior; INFERRED/UNKNOWN for Reset]`

### 5.4 What would falsify this

- A read-only eep_ow dump showing a different field pair.
- A code path where MOV selection writes `0xFB80`.
- A restore path that ignores `0xFB80`.
- A stock Reset that provably leaves `0xFB80` unchanged.

### 5.5 Read-only next step

Dump `eep_ow` mirror `0x1_0F81_0000..0x1_0F86_FFFF` via `op 0x75`/`op 0x48`;
optionally dump `menu_save` and `eep_ow_a/b` partitions before/after selecting
ProRes. No write is required to read these areas.

---

## 6. Cross-track adversarial audit

| # | Route | Evidence | Status |
|---:|---|---|---|
| 1 | 65:24 is a hidden movie mode not in XML | XML has two stills aspect items, zero videoquality entries; master table/rtdump have no 65:24 raster | **Excluded for supplied artifacts** |
| 2 | 2200-line P2M trim alone gives 48/60 fps XPAN | P2M is downstream; cannot shorten sensor readout | **Excluded** |
| 3 | Sensor MCU already has a 2200-line mode | No sensor table in rtdump; encrypted sensor MCU `UNKNOWN` | **Open, non-static** |
| 4 | Internal RAW writer is hidden in a debug path | `.VRW` is a 10 MB diagnostic dump, not a movie container; no RAW muxer/track | **Excluded** |
| 5 | Four ProRes RAW IDs are selectable with a patch | `0x1D063FB0` rejects; `f2=10` routes to USB-host/media | **Excluded for stock SD** |
| 6 | Four ProRes RAW IDs are internal SD RAW | They are `*_5_7k_raw_16bit`-named (16-bit label contested); `f2=10`; no USB DFS sink | **External/USB-side, not stock SD** |
| 7 | `mov_test mov rec start raw` is a stock internal RAW menu path | Real RecStart with `0x3E5`/`CGR`; hidden engineering CLI; no stock XML item | **Hidden test path; acceptance unverified** |
| 7 | 600M is blocked by USB-SSD | 600M gate is V90 card class, not USB | **False; V90-only** |
| 8 | 800M can be enabled by `+0x6BF5` alone | Five callers gate on host state, but no USB DFS sink | **Excluded** |
| 9 | C4K/5.8K ProRes can record on SD | `f2>4` gate routes to USB host; no DFS USB volume | **Excluded** |
| 10 | FHD ProRes is only a menu patch | Produced clips exist with hashes/stream validation | **Proven produced** |
| 11 | Boot loader verifies program content | No AES/SHA/ECDSA/CRC in loader; `.UPD` verification is update-only | **Not found; strong negative** |
| 12 | SD card can autoload body code | No `DFS_Read` -> branch/I-cache path in audited surfaces | **Not found; residual tasks/mask ROM** |
| 13 | Warm resume reloads the app region | Branch skips stage-1/app manifest; actual reload not statically decidable | **UNKNOWN; write-dependent** |
| 14 | Service hook survives into stock mode | Not statically decidable; marker experiment not run | **UNKNOWN; write-dependent** |
| 15 | Persistence is in `eep_fix`/`menu_save` | Code path points to `eep_ow`; menu_save all `0xFF`; eep_fix different span | **Excluded** |
| 16 | MOV selection clears ProRes quality | MOV writes `0xF0C6=6`/`0xFB7E`; does not write `0xFB80` | **Excluded** |
| 17 | Battery pull clears ProRes | Live observation: it survived; Reset cleared it | **Excluded** |

---

## 7. Claim ledger

| # | Claim | Status | Evidence |
|---:|---|---|---|
| 1 | 65:24 is stills-only; no stock 6K 65:24 movie mode | `PROVEN` for supplied XML/master/rtdump | §1 |
| 2 | 2200-line P2M trim is representable but cannot speed sensor readout | `PROVEN` fields; `INFERRED` timing | §1.4 |
| 3 | A 48/60 fps XPAN mode needs a sensor-side partial-height mode | `INFERRED` | §1.5 |
| 4 | DNG stills path; ProRes RAW 5.7K records, encoder-mode family, codec mapping, and `aprn`/`aprh` knowledge exist | `PROVEN` backend; end-to-end acceptance unproven | §2 |
| 5 | The four ProRes RAW 5.7K IDs are whitelist-rejected and route to USB-host/media | `PROVEN` | §2.5 |
| 6 | `mov_test mov rec start raw` makes a real RecStart with mode `0x3E5`/`CGR` | `PROVEN` call path; acceptance unverified | §2.6 |
| 6 | 400M All-I C4K 29.97 produced on SD | `PROVEN-LIVE` | §3.1 |
| 7 | 600M is V90-gated, not USB-gated | `PROVEN` gate; production `UNKNOWN` | §3.2 |
| 8 | 800M is USB-host/media-gated and has no stock sink | `PROVEN` | §3.3 |
| 9 | FHD ProRes 422 / 422 HQ produced on SD | `PROVEN-LIVE` | §3.4–3.5 |
| 10 | C4K/5.8K ProRes are USB-host-gated; no-go on SD-only | `PROVEN` | §3.6 |
| 11 | Boot chain: loader copies RTOS stage-1 and stages the app manifest/image | `PROVEN` read/stage; `INFERRED` program mapping | §4.1 |
| 12 | No boot-time authentication found | `PROVEN` for audited windows; not mathematical | §4.2 |
| 13 | Warm resume skips 785,408 B of stage-1; app manifest skipped separately | `PROVEN` branch; `INFERRED` flag meaning; app-region reload UNKNOWN | §4.3 |
| 14 | No SD body-code autoload found | `PROVEN` for audited surfaces; residual tasks/mask ROM | §4.5 |
| 15 | H1/H2/H3 hook sites and cave warning | `PROVEN`/`INFERRED` as tabulated | §4.6 |
| 16 | Persistence in `eep_ow+0xF0C6`/`0xFB80` | `PROVEN` code path; on-media values `INFERRED` | §5 |
| 17 | MOV selection does not clear `0xFB80` | `PROVEN` | §5.3 |
| 18 | Stock Reset clearing `0xFB80` | `INFERRED/UNKNOWN` | §5.3 |

---

## 8. Artifacts and hashes

```text
rtdump.bin
  261,100,784 B
  SHA-256 b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2
  spans program / bss / heap / app

S5m2_V37.bin
  179,207,168 B
  SHA-256 99180a1738d74d0d0062e146dd0f239f65cb5bca6b49a8d2a1a94a8018d93ffa

S5m2XV27.bin
  179,207,168 B
  SHA-256 58603257c06c35da637af82f4a433faeaf82aaefc58021658d23ceb81721474a

S9___V21.bin
  172,915,712 B
  MC8259; 55 parts; no sensor table in repo

MC8223_allmenu.xml
  section/XML evidence for 65:24 stills items
```

RTOS span table:

| Span | File offset | VA | Length |
|---|---:|---|---:|
| `program` | `0x0000_0000..0x04D2_8280` | `0x1_0F92_6000..0x1_1464_E280` | 80,904,832 |
| `bss` | `0x04D2_8280..0x0840_E7F0` | `0x1_1464_E280..0x1_17D3_47F0` | 57,566,576 |
| `heap` | `0x0840_E7F0..0x0C66_A4F0` | `0x1_17D3_4800..0x1_1BF9_0500` | 69,582,080 |
| `app` | `0x0C66_A4F0..0x0F90_14F0` | `0x1_1CA3_9000..0x1_1FCD_0000` | 53,047,296 |

---

## 9. What is still genuinely unknown

| Unknown | Why it matters | How to close it read-only |
|---|---|---|
| Encrypted sensor MCU / `raw_kizu`/`hm_*`/`hr_*` contents | Could contain a 2200-line XPAN mode or a movie RAW path | Obtain a sensor/MCU dump or an S9/S5 II sensor-firmware diff |
| Exact IMX410 mode table | Determines whether a partial-height mode exists | Sensor firmware dump or live sensor register read |
| Whether the existing ProRes writer can mux the four ProRes RAW records | Distinguishes a gated writer from a missing muxer | Trace the ProRes RAW module/test path and compare with an IIX writer |
| Whether `mov_test mov rec start raw` (mode `0x3E5`/`CGR`) is accepted and writes a file | Tests the hidden real-RecStart path | service/recording test |
| Exact HDMI RAW bit depth/recorder compatibility | Confirms external-recorder workflow | Read-only HDMI/recorder test or IIX documentation |
| RTOS stage-1 app-region decompressor/reloader | Decides warm-resume code survival | Dump the missing stage-1 code; then marker experiment |
| Service-mode decision producer | Decides whether H2 survives into stock mode | Dump the missing service-menu/key-combo code |
| Exact `eep_ow` on-media bytes | Confirms the inferred saved values | Read-only eep_ow mirror dump |
| Stock Reset behavior on `0xFB80` | Confirms clean-reset semantics | Read-only eep_ow dump before/after Reset |
| Full S5 IIX `dfs`/rootfs | Could explain the IIX USB-SSD feature | IIX rootfs dump/diff |

---

## 10. Final one-page answer

- **XPAN:** 65:24 is stills-only; no stock 6K 65:24 movie mode/readout. A 2200-line
  P2M trim is representable, but a 48/60 fps mode needs a sensor-side partial-height
  readout that is not in the supplied artifacts.
- **Internal RAW:** the stills/DNG compressor is real. The four IDs are now
  corrected to `*_5_7k_raw_16bit`-named records (16-bit label contested); they are whitelist-rejected and
  their `f2=10` routes them to USB-host/media, not SD. The ProRes RAW backend is
  present (encoder-mode family `0x3AF`–`0x3B2`, codec mapping `0x407/0x408`,
  MOV `aprn`/`aprh`), but recorder acceptance is unproven. The service table also
  has a hidden `mov_test mov rec start raw` path that calls real `RecStart` with
  mode `0x3E5`/`CGR`/1989 Mbps; that mode is a different class-5 RAW mode, not
  one of the four `*_5_7k_raw_16bit`-named records; its raster is C4K/UHD-class or 5.7K-class, unresolved. The
  recorder's REC_FS layer is DFS/SD-oriented, but **1989 Mbps is not sustainable
  on the S5 II SD path** (248.6 MB/s vs ~90–110 MB/s; firmware treats >799 Mbps
  as USB-SSD-only). A short probe is not a usable recording path. Stock HDMI RAW
  output is a separate external path; its firmware/menu path is proven, but live capture to an external recorder is untested.
- **Formats:** 400M All-I and FHD ProRes 422/422 HQ were produced on SD. 600M is
  V90-card-gated. 800M and C4K/5.8K ProRes are USB-host/media-gated and cannot be
  recorded on the stock SD-only S5 II because the USB DFS sink is absent.
- **Boot:** loader/load table reconstructed; no boot-time authentication found;
  `.UPD` verification is update-only. Warm resume skips 785,408 B of stage-1;
  the app manifest is skipped separately; app-region reload is unknown. No SD
  body-code autoload found in 49/49 init scripts, fstab, loader, or DFS data
  paths. H1/H2/H3 hook sites mapped; clean `SVCWIN.BIN` has a zero cave, but the
  raw/archived captures do not, so full backup/restore is mandatory.
- **Persistence:** format `eep_ow+0xF0C6`, ProRes quality `eep_ow+0xFB80`;
  setters/restore mapped. MOV selection writes `0xF0C6=6`/`0xFB7E` but does not
  clear `0xFB80`. On-media values and Reset behavior remain the read-only
  confirmation targets.

No new camera write was made for this document. The unresolved items are
read-only dumps/diffs or explicitly write-dependent experiments; none is
presented as already executed.
