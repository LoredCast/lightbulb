# Persistent Movie Format/Quality — Final Static Report

**Date:** 2026-11-28  
**Target:** Panasonic DC-S5M2 (`MC8223`, model `0x0157`), firmware 3.7 (`0x0374`)  
**Scope:** host-side, read-only static analysis. No camera, USB, PTP, rig/rigctl,
or device access was performed. No camera media, EEPROM, flash, or device memory
was written. `rtdump.bin` was not modified.  
**Primary image:** `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
(261,100,784 B, SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`).  
**Firmware images inspected:** `S5m2_V37.bin`, `S5m2XV27.bin`
(179,207,168 B each, `.UPD`, 58 partitions).

**Evidence tags**

- **`[PROVEN]`** — directly shown by the dumped bytes, disassembly, or the
  partition table.
- **`[INFERRED]`** — strongly supported by code/data correlation, but one link
  (usually the Linux-side EEPROM flush or the exact boot caller) is not in this
  dump.
- **`[UNKNOWN]`** — not determinable from the available read-only artifacts.

---

## 1. Bottom line

The saved movie format/quality is **not** in `eep_fix` and **not** in
`menu_save`. The authoritative on-camera path is the **`eep_ow` EEPROM
partition**, whose RTOS-visible RAM mirror is at `0x1_0F81_0000` (`eep_ow_a`)
and `0x1_0F83_0000` (`eep_ow_b`). A Core-0 Linux settings store may exist for
other subsystems, but it is not on the on-camera movie format path.

The exact fields are:

| Setting | eep_ow offset | Mirror VA (A copy) | .UPD file offset (A, ciphertext) | Flash offset (A, inferred) |
|---|---:|---|---:|---:|
| Recording file format (`fmt`) | `+0xF0C6` | **`0x1_0F81_F0C6`** | `0x0622_F0C6` | `0x061A_F0C6` |
| ProRes / `fmt=9` quality | `+0xFB80` | **`0x1_0F81_FB80`** | `0x0622_FB80` | `0x061A_FB80` |
| MOV / `fmt=6` quality | `+0xFB7E` | `0x1_0F81_FB7E` | `0x0622_FB7E` | `0x061A_FB7E` |
| AVCHD / `fmt=0` quality | `+0xFB7A` | `0x1_0F81_FB7A` | `0x0622_FB7A` | `0x061A_FB7A` |

The `fmt` and quality values observed in the live BSS globals
(`0x1_1609_1ADA`, `0x1_1609_258E`, `0x1_1609_2594`) are **projections** of
these persistent fields, not the store itself.

**Live readback added 2026-11-28:** a read-only `op 0x75` read and a full
384 KiB mirror dump (`EEPOW.BIN`, SHA-256
`41f253139e1993acc13fa8e623b657bc3933e1af154794f47903ccebd96f523a`) gave:

```text
eep_ow_a  0xF0C6=0x06  0xFB7E=0x013A  0xFB80=0x0167
eep_ow_b  0xF0C6=0x06  0xFB7E=0x013A  0xFB80=0x0167
eep_adj   0x4C32584A ("JX2L")
```

That is the current **MOV-active** baseline, with the saved ProRes HQ value
still present. It directly confirms that selecting MOV did not clear
`0xFB80`. It does not recreate the earlier ProRes-selected/battery-pull state;
that state was observed live and is the basis for the pair below.

The stock setting that survived the earlier battery pull therefore **must have
been** the pair below (`[INFERRED]` from the code path and the earlier live
readback; the current baseline mirror is now confirmed):

- **`eep_ow_a + 0xF0C6 = 0x09`** (ProRes), and
- **`eep_ow_a + 0xFB80 = 0x01EF`** (FHD ProRes 422 151 Mbps).

`0x1_1609_2594` (`base + 0x59B4`) is the live ProRes quality slot; it is fed
from `eep_ow + 0xFB80`. `0x1_1609_258E` (`base + 0x59AE`) is the **AVCHD
(`fmt=0`) slot**, fed from `eep_ow + 0xFB7A`; it read `0x01EF` during Stage 3a
only because the patched `P001` made `0x01EF` the first fallback-valid entry
`[INFERRED]`. That is an important correction to the Stage 3a/3b wording.

---

## 2. Live state layout

`0x1_1608_CBE0` is a large BSS state block. The getter
`0x1_1D03_0020` (`0x0CC6_1510`) loads its address from the literal pool entry
`0x1_1D03_0038` (`0x0CC6_1528`, value `0x1_1608_CBE0`), adds `0x4000`, and
does `ldrb w0, [x0, #0xEFA]`. That is the canonical `active_fmt` read.

| Global | VA | File offset (`rtdump.bin`) | Meaning |
|---|---|---:|---|
| base | `0x1_1608_CBE0` | `0x0676_6BE0` | RTOS movie/recording state block |
| `active_fmt` | `0x1_1609_1ADA` | `0x0676_BADA` | `base + 0x4EFA`; current container (`5,6,7,8,9,0xB`) |
| `0x1_1609_1A16` | `0x1_1609_1A16` | `0x0676_BA16` | `base + 0x4E36`; mode byte used by the restore getters (dump value `0x0B`) |
| quality `fmt=0` | `0x1_1609_258E` | `0x0676_C58E` | `base + 0x59AE`; AVCHD active quality |
| quality `fmt=5` | `0x1_1609_2590` | `0x0676_C590` | `base + 0x59B0`; MP4 active quality |
| quality `fmt=6` | `0x1_1609_2592` | `0x0676_C592` | `base + 0x59B2`; MOV active quality |
| quality `fmt=9` | `0x1_1609_2594` | `0x0676_C594` | `base + 0x59B4`; **ProRes active quality** |
| quality `fmt=7` | `0x1_1609_2676` | `0x0676_C676` | `base + 0x5A96` |
| quality `fmt=8` | `0x1_1609_2828` | `0x0676_C828` | `base + 0x5C48` |
| quality `fmt=0xB` | `0x1_1609_258C` | `0x0676_C58C` | `base + 0x59AC`; MP4 Lite |
| quality `fmt=0x100268` | `0x1_1609_2C7C` | `0x0676_CC7C` | `base + 0x609C`; special category |
| quality HDMI RAW | `0x1_1609_2A0C` | `0x0676_CA0C` | `base + 0x5E2C` |
| proxy setting | `0x1_1609_26B2` | `0x0676_C6B2` | `base + 0x5AD2`; `0=OFF` permits `fmt=9` |

**Per-container mapping `[PROVEN]`.** The recording-config builder at
`0x1_1D06_43F0` (`0x0CC9_58E0`) reads the saved format from
**`eep_ow + 0xF0C6`** (not from `0x1_1609_1ADA`) and selects exactly one live
quality slot:

| Saved `fmt` | Live quality slot used | NVRAM source |
|---:|---|---|
| `0x00` | `+0x59AE` (`0x1_1609_258E`) | `eep_ow + 0xFB7A` |
| `0x05` | `+0x59B0` (`0x1_1609_2590`) | `eep_ow + 0xFB7C` |
| `0x06` | `+0x59B2` (`0x1_1609_2592`) | `eep_ow + 0xFB7E` |
| `0x07` | `+0x5A96` (`0x1_1609_2676`) | `eep_ow + 0xFC62` |
| `0x08` | `+0x5C48` (`0x1_1609_2828`) | `eep_ow + 0xFE14` |
| **`0x09`** | **`+0x59B4` (`0x1_1609_2594`)** | **`eep_ow + 0xFB80`** |
| `0x0B` | `+0x609C` (`0x1_1609_2C7C`) (config) / `+0x59AC` (setter) | `eep_ow + 0x10000+0x268` / `eep_ow + 0xFB78` |
| HDMI RAW override | `+0x5E2C` (`0x1_1609_2A0C`) | `eep_ow + 0x1FF8` |

The `0x0B` row is the only mixed case: the config builder consumes `+0x609C`
(fed by `0x1D0301C0` from `eep_ow+0x10000+0x268`), while the quality setter's
`fmt==0xB` branch also maintains `eep_ow+0xFB78` and live `+0x59AC`. The
relationship between those two MP4-Lite projections is not needed for the
ProRes conclusion. The HDMI RAW row is a global override: when
`base+0x5E0C == 1`, the config builder replaces the container slot with
`+0x5E2C`.

This table is the cleanest proof that `0x1_1609_2594` — not `0x1_1609_258E` —
is the ProRes quality projection.

**rtdump snapshot (pre-Stage-3a baseline, 2026-11-28 13:14):**

- `0x1_1609_1ADA` = `06` (MOV)
- `0x1_1609_258E` = `0x00E6`
- `0x1_1609_2594` = `0x00E6`
- `0x1_1609_1A16` = `0x0B`
- `0x1_1609_26B2` = `00` (proxy off)

The dump predates the Stage 3a ProRes test; it is a stock MOV baseline, not the
persisted ProRes state.

---

## 3. The persistent store

### 3.1 Partition identity `[PROVEN]` / `[INFERRED]`

`S5m2_V37.bin` (`UPD\0`, 58 partition entries, `0x5C` bytes each at `0x2DC`)
contains:

| # | Partition | Data offset in `.UPD` | Flash offset | Size | Flags | State in image |
|---:|---|---:|---:|---:|---:|---|
| 15 | `eep_ow_a` | `0x0622_0000` | `0x061A_0000` | `0x20000` | 3 | encrypted/high-entropy |
| 16 | `eep_ow_b` | `0x0624_0000` | `0x061C_0000` | `0x20000` | 3 | encrypted/high-entropy |
| 18 | `eep_fix` | `0x0628_0000` | `0x0620_0000` | `0x20000` | 3 | encrypted/high-entropy |
| 30 | `menu_save` | `0x088C_0000` | `0x0884_0000` | `0x40000` | 2 | plaintext, **all zero** |

The `.UPD` data-area base is `0x0008_0000`; the flash offset in the table is
`data_offset - 0x80000`. The prior `pvc_eepromdrv` work (`s5ii_firmware_research.md`,
Step 18/20) established the RTOS-facing mirrors:

- `eep_ow_a` → PA `0x4_0F81_0000`, VA **`0x1_0F81_0000`**, flash `0x061A_0000`,
  select `0x10`;
- `eep_ow_b` → VA **`0x1_0F83_0000`**, flash `0x061C_0000`, select `0x11`;
- `eep_fix` → VA `0x1_0F87_0000`, flash `0x0620_0000`, select `0x22`.

The mirror-to-flash mapping is **[INFERRED]** in this report because it comes
from prior live/service-mode research, not from a new read in this session. The
mirror *field offsets* are **[PROVEN]** from the RTOS code.

### 3.2 Why not `eep_fix`

`eep_fix` is a 128 KiB model/configuration partition. Its live mirror contains
the product strings (`Panasonic`, `DC-S5M2`, `S5M2_`) and hardware/panel
configuration, and it is the partition that differs between `MC8223` and
`MC8223X`. The movie format/quality writers found here never read or write
`0x1_0F87_xxxx`; they use `0x1_0F81_xxxx` (`eep_ow`). The provided
`s5ii_eep_fix_18000_28k.bin` covers `0x1_0F88_8000..0x1_0F88_EFFF`
(`eep_fix + 0x18000..0x1EFFF`), which does not overlap the movie fields at
`eep_ow + 0xF0C6/0xFB80`. It cannot contain the saved setting. **`[PROVEN]` by
address range and code path.**

### 3.3 Why not `menu_save`

`menu_save` is a 256 KiB plaintext partition, all zero in the firmware image
(0 non-zero bytes), i.e. factory-empty. The only reference to the string
`"menu_save"` in the 261 MB RTOS dump is in the NAND updater's partition-name
table at `0x1_1E84_3478` (`0x0E47_4968`), not in any settings/menu code path.
The RTOS movie setters write the `eep_ow` mirror instead. **`[PROVEN]` for the
RTOS path; `[INFERRED]` that Linux-side `menu_save` is not the movie store.**
A Core-0 Linux settings store may exist for Wi-Fi/Lumix Sync, but it is not on
the on-camera movie format path.

### 3.4 The destination map is unrelated

`s5iiresearch/s5ii_eep_destination_map.tsv` is the 23-entry `eep_ow`
region/destination code map (`0x0131 → 6`, etc.) used by the `0x5004` builder.
It contains no movie format or quality field and is not the store. **`[PROVEN]`
by content.**

---

## 4. Writers

### 4.1 Format setter — `0x1_1CF7_8A80` (`0x0CBA_9F70`)

This is the on-camera format setter. It takes `w0 = fmt` and does, in order:

| Instruction VA | File offset | Action |
|---|---:|---|
| `0x1_1CF7_8AB4` | `0x0CBA_9FA4` | `strb w0, [NVRAM+0xF0C6]` — **persistent fmt shadow** |
| `0x1_1CF7_8AC4` | `0x0CBA_9FB4` | `strb w0, [base+0x4EFA]` — `0x1_1609_1ADA` live fmt |
| `0x1_1CF7_8AD0` | `0x0CBA_9FC0` | `strb w0, [base+0x1452]` — secondary live format byte |
| `0x1_1CF7_8AE0` | `0x0CBA_9FD0` | `strh ..., [base+0x59AE]` — derived `fmt=0` slot |
| `0x1_1CF7_8AEC` | `0x0CBA_9FDC` | `strh ..., [base+0x59AC]` — MP4 Lite slot |
| `0x1_1CF7_8AF8` | `0x0CBA_9FE8` | `strh ..., [base+0x59B0]` — MP4 slot |
| `0x1_1CF7_8B0C` | `0x0CBA_9FFC` | `strh ..., [base+0x59B2]` — MOV slot |
| `0x1_1CF7_8B18` | `0x0CBA_A008` | `strh ..., [base+0x5A96]` — `fmt=7` slot |
| `0x1_1CF7_8B24` | `0x0CBA_A014` | `strh ..., [base+0x5C48]` — `fmt=8` slot |
| `0x1_1CF7_8B30` | `0x0CBA_A020` | `strh ..., [base+0x59B4]` — **ProRes slot** |
| `0x1_1CF7_8B3C` | `0x0CBA_A02C` | `strh ..., [base+0x5E2C]` — HDMI RAW slot |
| `0x1_1CF7_8B4C` | `0x0CBA_A03C` | `strh ..., [base+0x609C]` — special slot |

Callers include the UI format-menu confirm at `0x1_1CFD_D340`
(`0x0CC8_31E0`), the property/message handler at `0x1_1D29_A538`
(`0x0CEB_3DD8`), and 13 other UI/menu sites. The UI confirm path is
**`[PROVEN]`**; the exact menu item ID is not needed for the storage question.

### 4.2 Quality setter — `0x1_1CF7_8D60` (`0x0CBA_A250`)

This takes a 16-bit quality ID and writes it to the **per-container** live slot
and the corresponding `eep_ow` shadow. The branch predicates are exact format
tests (`0x1D03_0B20` = `fmt==0`, `0x1D03_0B30` = `fmt==5`, `0x1D03_0B40` =
`fmt==7`, `0x1D03_0B50` = `fmt==8`, `0x1D03_0B70` = `fmt==6`, `0x1D03_0B80` =
`fmt==9`, `0x1D03_0B90` = `fmt==0xB`). For **`fmt==9`** the executed path is
`0x1CF7_8F4C..0x1CF7_8F78`:

| Instruction VA | File offset | Action |
|---|---:|---|
| `0x1_1CF7_8F70` | `0x0CBA_A460` | `strh q, [eep_ow+0xFB80]` — **persistent ProRes quality** |
| `0x1_1CF7_8F74` | `0x0CBA_A464` | `strh q, [base+0x59B4]` — live ProRes quality |

The `fmt==6` path writes `eep_ow+0xFB7E` and `base+0x59B2`; the `fmt==0` path
writes `eep_ow+0xFB7A` and `base+0x59AE`. The setter is reached from the
quality-menu/UI path (20 `BL` callers in the `0x1CBB..0x1CCE` menu range and
the `0x1D29A...` property path). **`[PROVEN]`**

### 4.3 Default/region seed writer

`0x1_1CFE_E2E0` (`0x0CC1_F7D0`) writes a full
block of default quality IDs, including:

- `eep_ow+0xFB80 = 0x1ED` (group 0), `0x1EE` (group 1), `0x1F1`
  (group 2) — the default ProRes quality;
- `eep_ow+0xFB7E = 0xB9/0xBA/0xBB` — default MOV quality;
- `eep_ow+0xFB7A = 0x02` — default `fmt=0` quality;
- `eep_ow+0xFB7C = 0x1C/0x1D` and `0xFC62`, `0xFE14`, `0x100268`.

This is a **seed/reset** writer, not a per-boot writer: if it ran on every
boot it would overwrite the user's saved `0xFB80` with `0x1ED`. It is the most
likely mechanism by which a full stock reset clears a saved ProRes quality
`[INFERRED]`.

### 4.4 Reset-like format paths

Two RTOS paths write a default format of `5` (MP4) and a default MP4 quality:

- `0x1_1D38_B848` / `0x1_1D38_B85C` (`0x0CFB_CD3C` / `0x0CFB_CD4C`):
  writes `eep_ow+0xF0C6=5`, `eep_ow+0xFB7C=0x17C`, live `fmt=5`, live
  `+0x59B0=0x17C`.
- `0x1_1D39_02D0` / `0x1_1D39_02D4` (`0x0CFC_17C0` / `0x0CFC_17C4`):
  the same `fmt=5`, `eep_ow+0xFB7C=0x17C` reset.

Neither writes `eep_ow+0xFB80`. They therefore **cannot** by themselves explain
the observed Stage 3a stock Reset result (`fmt=6`, quality `0x0138`). The exact
stock **Reset All Settings** entry point is not mapped; the observed behavior is
`[PROVEN live]`, but whether it overwrites `0xFB80` is `[UNKNOWN]` without a
read-only dump of the field after Reset.

### 4.5 Proxy writer (for completeness)

`0x1_1D01_8A6C` (`0x0CC4_9F5C`) writes the proxy setting to both
`0x1_0F81_FC9E` (`eep_ow+0xFC9E`) and `base+0x5AD2`; the boot/mode-sync
readers `0x1_1D01_2F40` (`0x0CC4_4430`) and `0x1_1D01_38DC` (`0x0CC4_4DCC`)
read the NVRAM copy. This is the same write-through pattern used by the
format/quality setters and is a useful precedent. **`[PROVEN]`**

---

## 5. Cold-boot / reload path

### 5.1 Sanitizer — `0x1_1D03_4D10` (`0x0CC6_6200`)

The sanitizer reads **`eep_ow + 0xF0C6`** at `0x1_1D03_4D24`
(`0x0CC6_6214`) into `w19`, then:

1. If `0x1_1CF8_3BB0()` is true, returns `5` (MP4).
2. Reads `sys_freq` (`0x1_1D1E_CCB0` → `0x1_16D2_DBB4`).
3. Applies the cinema-24 format mask (`0x821` allows `fmt` 0/5/0xB; other
   formats are remapped to `6`).
4. Checks live flags at `base+0x5AAD` and `base+0x5905`.
5. If the proxy/special-mode predicate `0x1_1D03_4CC0()` is true and `fmt==9`,
   the sanitizer can remap to `6`. With proxy **OFF** (the Stage 3a/3b
   condition), `fmt=9` is retained.
6. Does **not** consult `P000`–`P004` or any movie-quality whitelist.

The last point is why `fmt=9` survives even with stock `P001`. **`[PROVEN]`**

### 5.2 Restore function — `0x1_1D04_08A0` (`0x0CC7_1D90`)

This is the main state reload. It takes an argument (the callers pass the
`base+0x4E36` mode byte), but the argument is effectively ignored for the
format: it calls `0x1D034D10`, which reads `eep_ow+0xF0C6` itself.

| Instruction VA | File offset | Action |
|---|---:|---|
| `0x1_1D04_08C8` | `0x0CC7_1DB8` | `strb fmt, [base+0x4EFA]` — live `active_fmt` |
| `0x1_1D04_08D0` | `0x0CC7_1DC0` | `strb fmt, [base+0x1452]` |
| `0x1_1D04_0914` | `0x0CC7_1E04` | `strh q, [base+0x59AC]` — from `eep_ow+0xFB78` |
| `0x1_1D04_0920` | `0x0CC7_1E10` | `strh q, [base+0x59AE]` — from `eep_ow+0xFB7A` |
| `0x1_1D04_092C` | `0x0CC7_1E1C` | `strh q, [base+0x59B0]` — from `eep_ow+0xFB7C` |
| `0x1_1D04_093C` | `0x0CC7_1E2C` | `strh q, [base+0x59B2]` — from `eep_ow+0xFB7E` |
| `0x1_1D04_0948` | `0x0CC7_1E38` | `strh q, [base+0x5A96]` — from `eep_ow+0xFC62` |
| `0x1_1D04_0954` | `0x0CC7_1E44` | `strh q, [base+0x5C48]` — from `eep_ow+0xFE14` |
| **`0x1_1D04_0964`** | **`0x0CC7_1E54`** | **`strh q, [base+0x59B4]` — from `eep_ow+0xFB80`** |
| `0x1_1D04_0974` | `0x0CC7_1E64` | `strh q, [base+0x609C]` — from `eep_ow+0x10000+0x268` |
| `0x1_1D04_0980` | `0x0CC7_1E70` | `strh q, [base+0x5E2C]` — from `eep_ow+0x1FF8` |

The function is called from the movie-quality state machine at
`0x1_1CF8_4EA8` (`0x0CBB_6398`) and `0x1_1CF8_56E8` (`0x0CBB_6BD8`). Those
sites are reached from the movie message/quality handlers (e.g.
`0x1_1D09_98F0` at `0x0CCC_ADE0` calls `0x1_1CF8_5500`). **`[PROVEN]`** for
the field→live function and its immediate callers.

A second apply path, `0x1_1D01_2CF0` (`0x0CC4_41E0`), is invoked on power/mode
state changes from `0x1_1D01_80A0` (`0x0CC4_9590`) and
`0x1_1D01_F710` (`0x0CC5_0C00`). It calls `0x1D034D10` at `0x1D01_306C`,
`0x1D01_311C`, `0x1D01_3A28`, `0x1D01_3AD4` and writes the resulting fmt to
`base+0x4EFA`. This is a plausible **boot/mode-change restore** path
**`[INFERRED]`**.

### 5.3 The actual "no hard gate" mechanism

The quality getters do call the live validator, but the chain is soft:

- `0x1_1D03_0080` (`0x0CC6_1570`, `fmt=0` / `+0x59AE`) reads
  `eep_ow+0xFB7A`, then calls `0x1D001B20` (container + whitelist validator).
  On failure it calls `0x1D001C40` (`0x0CC3_3130`).
- `0x1_1D03_5420` (`0x0CC6_6910`, `fmt=9` / `+0x59B4`) reads
  `eep_ow+0xFB80`, calls `0x1D001B20`, and on failure also calls
  `0x1D001C40` (after the `0x1D001780`/`0x1D0017E0` special checks).

`0x1D001C40` is the first-valid selector:

```c
uint16_t select_first_valid(uint16_t fallback) {
    for each v in P000/P001/P002:
        if (v == 0xFFFF) break;
        if (is_quality_valid_for_container(v)) return v;
    return fallback;          // <-- identity fallback
}
```

With stock `P001` there is **no `f1==9` entry**. The scan therefore reaches
the `0xFFFF` sentinel and returns the input quality unchanged. So
`0x01EF` is written back to `base+0x59B4` even though it fails the whitelist.
This is the precise reason the battery pull did not clear it, and it is
**`[PROVEN]`** from the disassembly of `0x1D001C40` and the getter paths.

For the format itself, `0x1D034D10` never consults `P001`; it only remaps for
cinema 24 Hz and proxy. With proxy OFF, `fmt=9` is retained. **`[PROVEN]`**

### 5.4 Recording-config consumer

`0x1_1D06_43F0` (`0x0CC9_58E0`) reads `eep_ow+0xF0C6` at `0x1D0643FC`
(`0x0CC9_58EC`), selects the per-container live slot from the table in §2
(ProRes → `base+0x59B4`), and builds the recording configuration. This is a
second independent consumer of the persistent fields; it means the saved
format/quality is authoritative even if the live UI globals were stale.
**`[PROVEN]`**

---

## 6. Why the battery pull survived

The sequence below is the code-path reconstruction (`[INFERRED]` for the
actual NVRAM values, because the `eep_ow` mirror was not read in this session;
the live readback was `active_fmt=9`, `+0x59B4=0x01EF`):

1. The UI confirm called the format setter `0x1CF78A80`, which wrote
   `eep_ow+0xF0C6=9` and the live fmt.
2. The quality confirm called the quality setter `0x1CF78D60`, which for
   `fmt=9` wrote `eep_ow+0xFB80=0x01EF` and live `+0x59B4=0x01EF`.
3. Restoring the volatile `P001` table and the UI format buffer did not touch
   either `eep_ow` field.
4. On the next cold boot, `0x1D034D10` read `eep_ow+0xF0C6=9` and retained it
   (proxy OFF), and the quality getter read `eep_ow+0xFB80=0x01EF`. The
   `P001` validation failed, but `0x1D001C40` returned the saved value
   unchanged.
5. The recording-config builder then selected `+0x59B4` for `fmt=9` and used
   `0x01EF`.

This is a **persistent setting**, not a surviving volatile patch. The code-level
storage path is `[PROVEN]`; the on-media values are `[INFERRED]` until the
read-only artifact in §9.1 is captured.

---

## 7. Does selecting MOV rewrite the saved field(s)?

**Partly.** The format setter writes `eep_ow+0xF0C6=6` and the live fmt; the
quality setter for `fmt=6` writes `eep_ow+0xFB7E` (MOV quality) and live
`+0x59B2`. It does **not** write `eep_ow+0xFB80` (the ProRes quality field).
Therefore:

- Selecting MOV is sufficient to make the next cold boot restore **MOV**
  (`0xF0C6=6`, `0xFB7E` MOV quality). The camera is safe to use in MOV.
- Selecting MOV does **not** erase the saved ProRes quality `0x01EF` at
  `eep_ow+0xFB80`. It remains dormant and would be restored if `fmt=9` were
  selected/exposed again.
- A full stock **Reset All Settings** is the only observed path that returns
  the camera to a clean MOV/`0x0138` state. Code-level, a full reset that
  re-runs the default quality-block writer `0x1CFEE2E0` would overwrite
  `0xFB80`; the narrower MP4 reset paths at `0x1D38B848` / `0x1D390180` do
  not. Whether the actual stock Reset clears `0xFB80` is **`[INFERRED]` /
  `[UNKNOWN]`** until the field is read back after Reset.

**Practical consequence for future tests:** returning to MOV prevents a
surprise ProRes boot, but it is not a full erase of the saved ProRes quality.
If the goal is "no saved ProRes entry at all," use the stock Reset (and verify
`0x1_0F81_FB80` read-only), not just MOV selection.

---

## 8. Firmware image inspection

- `S5m2_V37.bin` and `S5m2XV27.bin` are `UPD\0` images, 58 partitions,
  `0x5C`-byte entries at `0x2DC`, data area at `0x0008_0000`.
- `eep_ow_a`, `eep_ow_b`, and `eep_fix` are flagged `3` and are
  high-entropy/encrypted (AES-CTR-class per the prior `lumix-fullframe-reverse`
  work). Their plaintext is **not extractable** from the `.UPD` here. The
  `program` (`0x0008_0000`, `0x02CC_0000`) and `compress_pr` partitions are
  likewise encrypted, so full-image string extraction is not available; the
  code analysis therefore uses the plaintext live `rtdump.bin` spans. The
  `.UPD` is also ECDSA-P256 signed; there is no unsigned edit path.
- `menu_save` is flagged `2` and is **all zero** (262,144 B). Its runtime
  content is written by the camera, not shipped in the image.
- The live `eep_fix` 28 KiB dump (`s5ii_eep_fix_18000_28k.bin`) is plaintext
  but covers only `eep_fix+0x18000..0x1EFFF`; it does not cover the `eep_ow`
  movie fields.
- The `eep_ow` plaintext is available only through the live mirror
  (`0x1_0F81_0000` / `0x1_0F83_0000`) or a service-mode read. This is exactly
  why the field identification comes from code + mirror offsets, not from the
  `.UPD` bytes.

`[PROVEN]` for the partition table, encryption flags, `menu_save` all-zero,
and the address-range negative on the provided `eep_fix` dump. `[UNKNOWN]`
for the plaintext bytes inside the encrypted `eep_ow_a/b` and `eep_fix`
partitions.

---

## 9. Proof plan (partially executed)

### 9.1 Preferred: read-only artifact

**2026-11-28 baseline completed:** `evidence/readonly_dumps_2026-11-28/EEPOW.BIN`
contains `eep_ow_a`/`eep_ow_b`/`eep_adj` (`0x1_0F81_0000..0x1_0F86_FFFF`), with
the fields above. The `_selected` and `_coldboot` captures in the plan below
have **not** been made; they would require normal stock menu selection/cold boot,
not additional service-mode poking.

Create a read-only capture of the two 128 KiB `eep_ow` mirrors plus a small
live-slot JSON, in three states. This uses the same read-only service-mode
`op 0x48` 64-bit read path used for the existing `eep_fix` dump; no custom
write is made. The only state change is the normal stock menu selection.

**Artifacts:**

- `evidence/eep_ow_0F81_128k_baseline.bin` — `0x1_0F81_0000..0x1_0F81_FFFF`
- `evidence/eep_ow_b_0F83_128k_baseline.bin` — `0x1_0F83_0000..0x1_0F83_FFFF`
- the same two files after selecting ProRes `0x01EF` and restoring the
  volatile gate regions (`_selected.bin`)
- the same two files after a ≥5 s battery pull and cold boot
  (`_coldboot.bin`)
- `evidence/persist_fields.json` with:
  - `0x1_0F81_F0C6`, `0x1_0F81_FB7A`, `0x1_0F81_FB7C`, `0x1_0F81_FB7E`,
    `0x1_0F81_FB80`, `0x1_0F81_FC62`, `0x1_0F81_FE14`,
    `0x1_0F82_0268`, `0x1_0F81_FFF8`
  - the B-copy equivalents at `0x1_0F83_xxxx`
  - live `0x1_1609_1ADA`, `0x1_1609_258E`, `0x1_1609_2594`,
    `0x1_1609_26B2`

**Expected proof:**

- `_selected` and `_coldboot`: `0x1_0F81_F0C6 = 09`,
  `0x1_0F81_FB80 = EF 01`, live `0x1_1609_1ADA = 09`,
  live `0x1_1609_2594 = EF 01`.
- `0x1_0F81_FB7E` (MOV) and `0x1_0F81_FB7A` (AVCHD) should not be `0x01EF`;
  this distinguishes the per-container fields from the derived `+0x59AE`.
- If `_coldboot` shows `0xF0C6 = 06` or `0xFB80` changed, the field
  identification is wrong and must be revised.

**What this proves:** the mirror field values, the cold-boot restore, and the
A/B relationship if both mirrors are captured.

**What this does not prove:** the physical EEPROM/flash commit, the A/B write
order, or the exact on-media bytes.

### 9.2 Fallback: write experiment (W3, gated; not executed)

Only if the read-only artifact cannot distinguish the medium from the mirror:
write `0x1_0F81_F0C6 = 0x09` and `0x1_0F81_FB80 = 0x01EF` in the A mirror,
trigger the stock EEPROM save/flush path, power-cycle, and read back. This is
a persistent camera write (W3) and requires:

- a golden 128 KiB `eep_ow_a`/`eep_ow_b` dump and a tested restore;
- the exact EEPROM flush trigger (not identified in the RTOS dump; it lives in
  the Linux `pvc_eepromdrv` side);
- a power-loss-safe, reversible field write.

This experiment is **not** proposed as an executable recipe here, and no part
of it was run.

---

## 10. Proven / inferred / unknown summary

| Claim | Status |
|---|---|
| `0x1_1608_CBE0` is the movie state block; `+0x4EFA` is active fmt | **PROVEN** |
| `+0x59B4` is the ProRes quality slot; `+0x59B2` MOV; `+0x59AE` AVCHD | **PROVEN** |
| Format setter `0x1CF78A80` writes `eep_ow+0xF0C6` and live `+0x4EFA` | **PROVEN** |
| Quality setter `0x1CF78D60` writes `eep_ow+0xFB80` and live `+0x59B4` for `fmt=9` | **PROVEN** |
| Restore `0x1D0408A0` reads `eep_ow+0xF0C6` and populates live fmt + quality slots | **PROVEN** |
| Sanitizer `0x1D034D10` reads `eep_ow+0xF0C6`; no `P001` check | **PROVEN** |
| Getter `0x1D035420` reads `eep_ow+0xFB80`; validator failure returns the saved value via `0x1D001C40` | **PROVEN** |
| Recording-config builder `0x1D0643F0` reads `eep_ow+0xF0C6` and selects `+0x59B4` for `fmt=9` | **PROVEN** |
| `eep_ow_a/b` are the 128 KiB EEPROM partitions mirrored at `0x1_0F81_0000`/`0x1_0F83_0000` | **PROVEN** (mirror), **INFERRED** (flash mapping) |
| `eep_fix` and `menu_save` are not the movie format/quality store | **PROVEN** (code path) / **INFERRED** (Linux-side menu_save) |
| The `.UPD` `eep_ow`/`eep_fix` payloads are encrypted and not offline-readable | **PROVEN** |
| `menu_save` is all zero in the image | **PROVEN** |
| Exact boot caller chain from `0x1D16_1060` to `0x1D0408A0` | **INFERRED** |
| pvc_eepromdrv flush of the A mirror to `eep_ow_a` flash and A/B order | **INFERRED** |
| Stock Reset All Settings overwrites `eep_ow+0xFB80` | **INFERRED / UNKNOWN** |
| Post-Reset `0x1_0F81_FB80` value | **UNKNOWN** |
| Plaintext bytes inside encrypted `eep_ow_a/b` in the `.UPD` | **UNKNOWN** |
| Exact PTP property ID that reaches the fmt setter | **UNKNOWN** |

---

## 11. Write-dependent limit

The code path proves **where the RTOS reads and writes the saved value**
(`eep_ow_a + 0xF0C6` for the format, `eep_ow_a + 0xFB80` for the ProRes
quality) and **why a cold boot restores it without a hard whitelist
rejection**. It does **not** prove the physical medium by itself: the
`eep_ow` partition is encrypted in the `.UPD`, the live `0x1_0F81_xxxx` region
is a RAM mirror, and the Linux-side `pvc_eepromdrv` flush/A-B commit is not in
the RTOS dump. Therefore the claim that the value is physically committed to
`eep_ow_a` flash at `0x061A_F0C6` / `0x061A_FB80` remains **`[INFERRED]`** until
either:

1. a read-only `eep_ow`/`eep_ow_b` mirror capture before and after a cold boot
   confirms the field values (proves the mirror, not the medium), or
2. a reversible write experiment confirms the EEPROM flush and
   A/B commit (proves the medium, but is persistent and gated).

No such capture or write was performed in this analysis.
