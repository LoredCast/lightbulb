# Read-Only Dump Results — 2026-11-28

**Camera:** DC-S5 II (`MC8223`, FW 3.7), Service Mode `04DA:2370`  
**Purpose:** close the remaining read-only gaps for persistence, boot/service
window, and XPAN/RAW sensor-table availability.  
**Writes:** volatile only in these runs. The only persistent camera-side output is the two SD dump files below.
The 720 B service cave and stock `op 0x66` handler were restored after each run.

---

## 1. Live `eep_ow` mirror readback

Read with the service-mode `op 0x75` path, before the dumps:

```text
u8  0x1_0F81_F0C6 = 0x06     ; MOV active
u16 0x1_0F81_FB7E = 0x013A   ; MOV quality
u16 0x1_0F81_FB80 = 0x0167   ; saved ProRes HQ
```

This is direct live confirmation that selecting MOV leaves the saved ProRes
field intact. The current camera state is MOV active with a dormant saved
ProRes HQ value. The `eep_ow_b` mirror matches:

```text
u8  0x1_0F83_F0C6 = 0x06
u16 0x1_0F83_FB7E = 0x013A
u16 0x1_0F83_FB80 = 0x0167
```

The `eep_adj` mirror fields read zero. The camera USB link dropped and
re-enumerated during the later check; the stock handler and zero cave were
re-verified after re-enumeration.

Raw 16-byte windows:

```text
0x1_0F81_F0C0: 00 01 01 0c 00 02 06 02 00 00 03 27 13 01 00 01
0x1_0F81_FB78: 13 00 02 00 80 01 3a 01 67 01 01 00 03 30 00 00
```

Other live checks:

```text
0x1_0F81_0000 = 0x00000000
0x1_0F83_0000 = 0x00000000
0x1_0F85_0000 = 0x4C32584A   ; "JX2L" eep_adj marker
0x1_0F86_FFFC = 0x00000000
0x1_1FCD_0000 = 0x52800021   ; service/app code
0x1_1FCE_1000 = 0xA8C17BF3   ; service module code
0x1_1FCF_0000 = 0x00000000   ; live cave zero
```

---

## 2. SD dumps completed

Both payloads are fixed-address read-only copies to SD through `DFS_Open` /
`DFS_Write` / `DFS_Close`. They do not write camera flash or EEPROM.

| File on camera SD | Source VA | Length | DFS `open`/`write`/`close` | Status |
|---|---|---:|---|---|
| `\DATA\EEPOW.BIN` | `0x1_0F81_0000` | `0x60000` = 393,216 B | `0x0`/`0x0`/`0x0` | complete, marker `0x44444444` |
| `\DATA\SVCWIN.BIN` | `0x1_1FCD_0000` | `0xB0000` = 720,896 B | `0x0`/`0x0`/`0x0` | complete, marker `0x44444444` |

Payloads:

```text
eepow_dump.bin
  480 B
  SHA-256 cd5cd0fd036477cc571a277656aa54d3cb9503dd724b91e2b2d53ea231adf033

svcwin_dump.bin
  484 B
  SHA-256 d26a79080a9732be969cac654e4246d36a5818bd1f49f5e53820357697411a78
```

Cave state before/after: all-zero 720 B, restored. Stock handler
`0x1_1FCF_02D0 = 0xAA0003E4`, restored after both runs.

**Known artifact caveat:** `SVCWIN.BIN` includes `0x1_1FCF_0000..0x1FCF_02CF`,
which was occupied by the payload while it ran. That 720 B region in the raw SD
file must be replaced with the pre-run zero backup before treating the dump as
pristine. The rest of the window, including the service module at
`0x1_1FCE_1000`, is unaffected.

---

## 3. Local `.UPD` audit for XPAN/RAW sensor tables

The `.UPD` partitions were checked locally; no camera access was needed.

| Image | Partition | Size | Entropy / state | Result |
|---|---|---:|---|---|
| `S5m2_V37.bin` | `kizu_data` | `0x80000` | all zero | no sensor mode table |
| `S5m2_V37.bin` | `vkizu_data` | `0x600000` | mostly zero; encrypted tail | no plaintext table |
| `S5m2_V37.bin` | `hm_c_ddr` | `0x300000` | entropy ~8.000 | encrypted; no strings |
| `S5m2_V37.bin` | `hm_d_ddr` | `0x100000` | entropy ~8.000 | encrypted; no strings |
| `S5m2_V37.bin` | `hr_d_prog` | `0x80000` | entropy ~3.365 | compressed/opaque; no strings |
| `S5m2_V37.bin` | `raw_kizu_c` | `0x10000` | all zero | no sensor table |
| `S5m2_V37.bin` | `raw_kizu_d` | `0x10000` | all zero | no sensor table |
| `S9___V21.bin` | `raw_kizu_c/d` | `0x10000` each | entropy ~7.997 | encrypted; no plaintext |
| `S9___V21.bin` | `hm_c_ddr` / `hm_d_ddr` | `0x300000` / `0x100000` | entropy ~8.000 | encrypted; no plaintext |

**Conclusion:** the local `.UPD` route cannot provide an XPAN sensor mode table
or a movie-RAW writer. The S5 II `raw_kizu_*` partitions are zero, and the S9
`raw_kizu_*`/`hm_*` data is encrypted with model-dependent keys. This does not
change the XPAN/RAW conclusions; it confirms the remaining evidence is in the
sensor MCU, encrypted partitions, or a live sensor read.

---

## 4. Pending analysis

The two SD files need to be copied to the host for:

1. Full `eep_ow` field map (format, quality, eep_adj, eep_ow_b).
2. Service-window string/code search for:
   - service-mode key-combo producer;
   - menu/settings call graph;
   - any XPAN/RAW mode names or sensor table pointers.
3. Patch the `SVCWIN.BIN` cave range with the zero backup before analysis.

Physical step: remove the SD card from the camera and insert it into the host
card reader. The camera remains in Service Mode; no further camera action is
required for this copy.

---

## 5. Host copy and analysis (completed 2026-11-28)

The SD card was mounted read-only from the host reader; both files were copied
and verified:

```text
EEPOW.BIN
  393,216 B
  SHA-256 41f253139e1993acc13fa8e623b657bc3933e1af154794f47903ccebd96f523a

SVCWIN_raw.BIN
  720,896 B
  SHA-256 e4ae2367f8b9f4ae89c4891e4a74b96b0194be09ffac18bff285dbec804186ef

SVCWIN.BIN (cave region patched with the pre-run zero backup)
  720,896 B
  SHA-256 4545c38203330bb7b8632cc1cdc595c346dcd80bc2fe3f06bd592d4553429ab0
```

Patched range: `0x1_1FCF_0000..0x1FCF_02CF` (720 B) replaced with zeros; handler
at `0x1_1FCF_02D0` remained stock `0xAA0003E4`.

### 5.1 Persistence confirmation

`EEPOW.BIN` confirms the live values directly:

```text
eep_ow_a: 0xF0C6=0x06, 0xFB7E=0x013A, 0xFB80=0x0167
eep_ow_b: 0xF0C6=0x06, 0xFB7E=0x013A, 0xFB80=0x0167
eep_adj:  0x4C32584A ("JX2L")
```

`eep_ow_a` and `eep_ow_b` differ in 54 bytes of counters/status, not in the
movie format/quality fields. This is direct confirmation that MOV selection
does not clear the saved ProRes quality.

### 5.2 Service command table

`SVCWIN.BIN` contains 170 24-byte service command entries at
`0x1_1FD21298` (`{name, handler, help}`). Key entries:

```text
sethosttrue   0x1_1FC21FE0  sub-micon diagnostic flag, not USB host
sethostfalse  0x1_1FC21FC0  sub-micon diagnostic flag, not USB host
hdmi_raw      0x1_1CE3E570  "hdmi raw change"
rec_test      0x1_1D276090
rec_mode_ctrl 0x1_1CF30830  "[mode] [arg1] [arg2]"
mov_test      0x1_1D204210
sfwmode       0x1_1FC23090  sleep/wake FileWrite test
rd / wr       0x1_1FC21AF0 / 0x1_1FC21BA0  file <-> memory helpers
dfs           0x1_1CF3AE60
```

`sfwmode` is not a ProRes RAW selector; `smu`/`smu64` are shared-memory
allocators, not a sensor-management unit.

### 5.3 External RAW is stock

Both `MC8223_allmenu.xml` and `MC8223X_allmenu.xml` contain 12 `hdmi_raw`
videoquality entries (5.9K 200 Mbps, C4K 150/100 Mbps, A4K), titled
`HDMI RAW ...`. This is a stock external-output path; it is not an internal
file writer. It makes an external HDMI RAW recorder a realistic route.

### 5.4 New internal ProRes RAW lead

`rtdump.bin` contains `RCP_MODE_*PRORES_RAW*` names, and `SVCWIN.BIN` contains
`prores_*_5_7k_raw_16bit` / `prores_*_c4k_raw_12bit` service-menu entries. The
four rejected IDs now map exactly to the 5.7K ProRes RAW names:

```text
0x0157  0x1_0FA52110 / 0x12C110   f1=9  w2=0xA  w3=3  w5=2769  w8=3  w9=2
0x0158  0x1_0FA52138 / 0x12C138   f1=9  w2=0xA  w3=0  w5=2215  w8=3  w9=2
0x015D  0x1_0FA52200 / 0x12C200   f1=9  w2=0xA  w3=2  w5=2310  w8=3  w9=2
0x0160  0x1_0FA52278 / 0x12C278   f1=9  w2=0xA  w3=1  w5=2217  w8=3  w9=2
```

The earlier XPAN table's VAs were shifted by nine records; the bitrate/ID
mapping was correct. The four IDs are still rejected by `0x1_1D063FB0`. The
ProRes RAW backend is present (encoder-mode family `0x3AF`–`0x3B2`, codec
mapping `0x407/0x408`, MOV `aprn`/`aprh`), but recorder acceptance is unproven.
The hidden `mov_test ... raw` mode is a different class-5 RAW mode, not one of
these four IDs.

### 5.5 Sensor path

`CE_SensorCtrl` calls `IM_PRO_SEN_*` and Milbeaut utility functions; a BL scan
found no direct calls into the I2C/SPI code ranges. `smu` is shared memory, not
sensor management. The sensor mode table is still not in `rtdump`; S5
`raw_kizu_*` is all zero and S9 `raw_kizu_*`/`hm_*` are encrypted. A boot hook
alone does not supply the missing sensor table or protocol.

No camera or service command was executed during this analysis.

---

## 6. Service-command audit correction (independent subagent)

The 170-entry table was independently re-parsed and its handlers verified. Two
important corrections:

1. **`sethosttrue`/`sethostfalse` are not USB host.** They call
   `0x1D3571C0`, which writes a sub-micon diagnostic bool at
   `0x1172B4DEF` and a log record; the string is from
   `sub_micon_ctrl_util.c`. The real USB host path is
   `0x1D087FE0` (`evm_usbif.c USB_StartHost`) -> `0x1FCE12F0`, called only by
   the `evm_UsbHost_ctrl.c` state machine `0x1CF63D00`. No service handler
   reaches it.
2. **`mov_test mov rec start raw` is a real recorder-start path.** Handler
   `0x1D204210` tail-branches to `0x1D2008C0`; the hidden `raw` token selects
   mode `0x3E5`, tag `CGR`, 1989 Mbps, 29.97p (mode-table entry 466), and calls
   `0x1CE509F0 -> 0x1F83FA10` (`RecStart`) with a 0xE8-byte mode struct. The
   named REC_FS chain is the `cnm_edt_api.c` metadata/index path, not the 1989
   Mbps payload writer; the media path is `StcConductorRecMov`, with a 10 s
   reserve (~2.49 GB) and a ~374–520 MB buffer margin. But **1989 Mbps is
   248.6 MB/s, far above the S5 II SD path (~90–110 MB/s)**; the normal firmware
   gate treats >799 Mbps as USB-SSD-only, and the SD speed-class gate tops at V90
   (90 MB/s). The slow-card policy is backpressure then `Layer Stop!!!`, with a
   blocking-write hang risk. A short buffer-limited start may occur, but it is
   not a usable SD recording path.
   This is an HJ Shell engineering/test command, not a stock menu feature;
   recorder acceptance is unverified, and the shell is not reachable over
   04DA:2370 as-is (FunctionFS vendor ops, not text). The event-4 handler
   `0x1F84A090` dispatches on mode `+0x90`; the `raw` branch leaves it at 0, so
   it takes the default codec path, not the explicit RAW branch. Mode `0x3E5`
   is **not** one of the four `*_5_7k_raw_16bit`-named records; it is a class-5
   RAW mode; C4K/UHD-class or 5.7K-class, exact raster unresolved.

Other corrections:

- `hdmi_raw` is an AVIO external HDMI RAW output control
  (`raw 0..8`, `rate 4/6/10`); no RecStart/DFS.
- `rec_test` is a diagnostic test dispatcher; `rec_mode_ctrl` only stores debug
  rec-mode parameters.
- `rd`/`wr` are DFS file/memory helpers; they do not start host or mount a
  volume. `dfs` is a disabled stub (`DFS_TEST_ENABLE = 0`).
- `sfwmode` is a sleep/wake FileWrite test; `smu` is shared memory.

The hidden `mov_test ... raw` path is the strongest internal-RAW lead and the
first candidate for an recording test.

No camera or service command was executed for this audit.
