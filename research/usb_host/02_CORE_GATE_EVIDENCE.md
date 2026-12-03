# Core Gate Evidence — S5 II RTOS Dump

**Image:** `rtdump.bin`, 261,100,784 B  
**SHA-256:** `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`  
**Firmware:** `MC8223`, FW 3.7 (`0x0374`)  
**Mode:** host-side static evidence; no live access.

## 1. Image and ranges

| Range | VA start | VA end | File range |
|---|---|---|---|
| `program` | `0x1_0F92_6000` | `0x1_1464_E280` | `0x0..0x4D2_8280` |
| `bss` | `0x1_1464_E280` | `0x1_17D3_47F0` | `0x4D2_8280..0x840_E7F0` |
| `heap` | `0x1_17D3_4800` | `0x1_1BF9_0500` | `0x840_E7F0..0xC66_A4F0` |
| `app` | `0x1_1CA3_9000` | `0x1_1FCD_0000` | `0xC66_A4F0..0xF90_14F0` |

Known anchors:

- model header `0x1_0F93_601C` = `0x0157`
- firmware version `0x1_0F93_6008` = `0x0374`
- `0x1_1E75_7050` maps to app file offset `0xE38_8540`
- the first packed pair table starts at `0x1_1E75_7060` (`off 0xE38_8550`)

## 2. Master movie-quality table

- **VA:** `0x1_0FA4_ECE0..0x1_0FA5_3498`
- **File:** `0x0012_8CE0..0x0012_D498`
- **Format:** 459 records × 40 bytes (`10 × u32`), sentinel `w[0] == 0x81FA`
- **Lookup:** `0x1_1D06_1880` masks bit 15 and scans the table.

Record fields:

| Offset | Meaning |
|---|---|
| `+0x00` | internal RTOS quality ID (0x0000..0x01FA) |
| `+0x04` | container class `f1`: 0 AVCHD, 1 special, 5 MP4, 6 MOV, 9 ProRes, 11 MP4 Lite |
| `+0x08` | raster `f2` (4 FHD, 5 4K, 6 C4K, 8 A4K/3.3K, 10 6K, 11 5.8K) |
| `+0x0C` | fps `f3` |
| `+0x10` | scan `f4` |
| `+0x14` | target Mbps |
| `+0x18` | GOP: 0 All-I, 1 LongGOP/ProRes, 2 alt |
| `+0x1C` | codec/container sub-class |
| `+0x20` | chroma / ProRes profile |
| `+0x24` | bit depth |

Coverage:

- 459 total; 147 whitelisted; 312 excluded.
- 86 S5 IIX-only modes map 1:1 to internal IDs.
- 85/86 excluded from the active whitelist.
- The one exception is `0x0296` → internal `0x0116` (PAL FHD 25p 200M All-I),
  present in `P002` but absent from every UI template.
- 0/44 All-I modes and 42/42 ProRes modes have UI-template entries.
- 85/86 have exact bitrate rows; 86/86 have `RCP_MODE_*` strings.

## 3. Whitelist tables

Five packed `(u16 v, u16 v|0x8000)` groups at `0x1_1E75_7060`:

| Group | Contents |
|---|---|
| `P000` | Cinema 24 Hz |
| `P001` | NTSC 59.94 Hz |
| `P002` | PAL 50 Hz |
| `P003` | NTSC HDMI RAW |
| `P004` | PAL HDMI RAW |

Each is terminated by `0xFFFF` and scanned up to `0x1FE` bytes. The tables are
packed; the sentinel is immediately followed by other tables, so there is no
free append slot.

Important duplicate slots:

- `P001 pair[10]` at `0x1_1E75_7108`, bytes `38 00 38 80`, is an exact
  duplicate of `P001 pair[1]` (`0x1_1E75_70E4`).
- `P002 pair[11]` at `0x1_1E75_725C`, bytes `38 00 38 80`, is an exact
  duplicate of `P002 pair[1]` (`0x1_1E75_7234`).
- Replacing a duplicate removes zero unique stock modes.

## 4. UI templates and live buffer

- Live MOV quality buffer: `0x1_0F9F_F098`, 16-byte entries.
- Live entries hold `u16 id`, `u8 vis`, `u8 pad`, 12 zero bytes.
- `vis == 4` means visible; `vis == 2` hidden; `vis == 1` alternate/disabled.
- NTSC MOV template: `0x1_0FA0_0338` (76 entries + sentinel).
- PAL MOV template: `0x1_0FA0_0808` (42 entries + sentinel).
- Cinema 24 template: `0x1_0FA0_00D8`.
- ProRes NTSC template: `0x1_0FA0_14E8` (36 entries).
- ProRes PAL template: `0x1_0FA0_1738`.
- ProRes Cinema template: `0x1_0FA0_13F8`.
- Each MOV template index 1 is a hidden bit-15 alternate:
  - NTSC `0x8138`
  - PAL `0x8139`
  - Cinema `0x813A`
- Replacing index 1 preserves the base entry at index 0 and the sentinel.

## 5. Three-gate movie-quality setter

RTOS remote/PTP setter chain:

```
0x1_1D12_7C10  ICC trampoline
  -> 0x1_1D3B_2010  ICC handler
  -> 0x1_1D0A_B238  TSK4302 EVM loop
  -> 0x1_1D27_CE10  revm_api dispatch
  -> 0x1_1D27_BD60  group router (group 8)
  -> 0x1_1D29_9F90  revm_command_exe setter
  -> 0x1_1D29_8600  validator
  -> 0x1_1D29_9428  movie quality case
```

Movie quality validation (`prop_id ∈ {1,2}`):

1. **Gate 1:** `0x1_1D06_2F90(id)` — ID exists in master table.
2. **Gate 2:** `0x1_1D00_1B20(id)` — container `f1` matches active format and
   tail-calls `0x1_1D00_1820(id)` for P00x whitelist membership.
3. **Gate 3:** `0x1_1CCD_0040(0x1_0F9F_F098, id)` — scans live UI buffer and
   returns true only when `entry->id == id && entry->vis == 4`.

Gate 3 disassembly (`0x1_1CCD_0040`):

```asm
ldrh w0, [x19]          ; entry->id
cmp  w0, #0xffff        ; sentinel?
b.eq reject
cmp  w20, w0
b.ne next_entry
ldrb w0, [x19, #0x2]    ; entry->vis
cmp  w0, #0x4
cset w0, eq
ret
```

Failure returns `2` at `0x1_1D298718` without storing. The external PTP wire
error is expected to be `0x201D InvalidParameter`, but the final mapping is on
the Core-0 Linux side and is **INFERRED**, not proven here.

## 6. External QID translation

- No aligned `0x06000013` literal, `0x9409` MOVZ, or external-QID → internal-ID
  table exists in the 261 MB RTOS dump or the six Core-0 captures.
- `revm_command_exe.c` consumes internal IDs (`0x0000..0x01FA`) directly.
- PTP wire framing and external QID translation live on the Core-0 Linux side
  (`psm` / `nwa` / `ptpd`) and are **UNKNOWN** in this bundle.

## 7. Recording File Format buffer

- Live buffer: `0x1_0F9F_EF48`, 16-byte entries.
- Stock entries: `{0x0B MP4 Lite, 0x05 MP4, 0x06 MOV, 0xFFFF}`.
- No ROM template copy; the buffer is modified in place.
- `0x1_1D00_16F0(9)` checks `+0x5AD2 == 0` and returns 1 (permitted) when
  Proxy Video Recording is OFF.
- `+0x5AD2` (`0x1_1609_26B2`) is Proxy Video Recording:
  - `0` OFF
  - `1` Low / +20 Mbps
  - `2` High / +40 Mbps
  - table `0x1_1E75_9090 = {0, 20, 40}`
- Live dump value is `0`.

## 8. Persistent format/quality side effect

Live observations:

- After selecting ProRes and confirming, `active_fmt` (`0x1_1609_1ADA`) = `9`
  and active quality (`0x1_1609_258E` / `0x1_1609_2594`) = `0x01EF`.
- Both gate regions were restored to stock, but a **battery pull did not clear
  the ProRes setting**. The camera booted back into ProRes.
- The stock menu **Reset / Reset All Settings** cleared it:
  - `active_fmt = 6` (MOV)
  - active quality = `0x0138`
  - format buffer stock
  - `P001 pair[10]` stock
  - anchors stock.

This is a persistent camera setting, not the volatile gate patch. The final
static report resolves the store and restore path:

```text
format field:        eep_ow + 0xF0C6   (mirror 0x1_0F81_F0C6)
ProRes quality:      eep_ow + 0xFB80   (mirror 0x1_0F81_FB80)
format setter:       0x1CF78A80
quality setter:      0x1CF78D60
cold-boot restore:   0x1D0408A0
validator fallback:  0x1D001C40
```

Selecting MOV writes `eep_ow+0xF0C6 = 6` and MOV quality `eep_ow+0xFB7E`; it
does **not** clear the saved ProRes quality at `eep_ow+0xFB80`. The exact boot
caller chain is `[INFERRED]`; whether stock Reset clears `0xFB80` is
`[INFERRED/UNKNOWN]`. See `PERSIST_SETTING_FINAL_REPORT.md`.

**Do not infer the store from the 28 KiB eepfix window.** The workspace file
`s5ii_eep_fix_18000_28k.bin` is a 28,672 B eepfix window, not the user-settings
store. The observed field span `+0x4EFA..+0x6BF5` is about 7.4 KiB, not 28 KiB;
the size match is coincidental. The authoritative store is the `eep_ow` fields
listed above.

## 9. Stock anchors

After restoration, all were verified:

- handler `0x1_1FCF_02D0` = `0xAA0003E4`
- TSK4302 site A `0x1_1D0A_BA10` = `0x97FFFCAC`
- TSK4302 site B `0x1_1D0A_BB80` = `0x97F09EBC`

## 10. Key unknowns and resolved items

Resolved:

- Persisted format/quality: `eep_ow+0xF0C6` and `eep_ow+0xFB80`; setters
  `0x1CF78A80`/`0x1CF78D60`; cold-boot restore `0x1D0408A0`; validator fallback
  `0x1D001C40`. MOV selection does not clear `0xFB80`.
- USB-SSD backend: the Core-0 Linux `dfs` is SD-only; there is no stock USB
  file-service sink. The generic host stack is present for tethering/service.

Still open:

- Exact boot caller chain from `0x1D16_1060` to `0x1D0408A0` `[INFERRED]`.
- Whether stock Reset All Settings overwrites `eep_ow+0xFB80`
  `[INFERRED/UNKNOWN]`.
- C4K/5.8K ProRes behavior. FHD ProRes 422 HQ is proven in `PS528803.MOV`.
- External PTP QID translation on Core-0 Linux.
- The `0x1FCE` message-consumer chain (the window is now dumped; USB code is MSC
  target/gadget) and the unread `uhadev.ko` body (neither is needed for the stock
  `dfs` sink conclusion).
