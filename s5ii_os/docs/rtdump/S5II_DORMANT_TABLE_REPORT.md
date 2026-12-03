# S5 II Dormant Table / Suspend-to-RAM — Host-Side Static Read-Only Report

**Date:** 2026-11-28  
**Target:** DC-S5 II (`MC8223`), stock firmware 3.7  
**Task input:** [`S5II_DORMANT_TABLE_NEXT.md`](S5II_DORMANT_TABLE_NEXT.md)  
**Scope:** host-side static analysis of existing binaries, disassemblies, dumps,
XML, and firmware images. **No camera, USB, PTP, rig, or `rigctl` execution.
No device, flash, EEPROM, calibration, or boot-chain writes. No patch proposed
or applied.** The live experiment in §7 is a plan only.

Confidence tags used throughout: **proven** (directly read from a cited
file/address), **inferred** (follows from cited evidence but is not a direct
read), **unknown** (no sufficient host-side evidence).

> **Address rule:** every `0x08xxxxxx` / `0x86xxxxxx` / `0x87xxxxxx` address in
> this report is an **S5 Mark I template address only**. None is valid or
> applicable on the S5 II. The S5 II is AArch64 with 64-bit VAs (`0x1_...`,
> `0x4_...`) and uses `op 0x76`, not `op 0x9C`.

---

## 0. Bottom line

1. **The S5-unlocker method is a four-table + validator + recording-limit
   volatile RAM patch, not a boot hook.** It patches the S5 Mark I live
   quality table, an NTSC validator whitelist, a master ROM-in-RAM template,
   an active MOV source template, and the live UI menu buffer, then relies on
   suspend-to-RAM across a normal power switch; battery removal cold-boots
   stock (`s5-unlocker/README.md:38-55`;
   `s5-unlocker/UNLOCKABLE_FEATURES.md:24-31`).

2. **The S5 II equivalents are not mapped.** The closest proven S5 II
   artifacts are the Linux `psm` 179-entry qid/name table at VA `0x475200`,
   the 264-entry `NetType`/`NetValue` master table at `0x47B7D0`, the model
   menu XML (`MC8223_allmenu.xml` / `MC8223X_allmenu.xml`), and the PTP
   `0x06000013` enum. None is proven to be the RTOS live quality/menu table
   used by the camera’s recording path.

3. **All 86 IIX-only mode IDs are present in the S5 II Linux `psm` tables,
   but no decoded table containing them exists in any existing S5 II RTOS
   dump.** Parsing `psm` VA `0x475200` gives 179 records; all 86 CSV
   qids/names match 86/86. In contrast, no existing RTOS dump contains a
   decoded 86-ID table, an S5-style `[qid, 0x8000|qid]` whitelist, a
   `qid + 0x0104` UI pair, or the `0x06000013` / `0x201D` literals. The full
   RTOS `program`/app region is not dumped, so “present in the RTOS” remains
   **unknown**.

4. **A normal S5 II power switch preserves DRAM; battery pull clears it.**
   This was proven live on 2026-11-28 with a read-only A/B test: the status and
   log pages were byte-identical after a normal switch and all `0xFF` after a
   battery pull. The first condition for the S5-unlocker-style persistence
   model is satisfied. Whether the stock boot reloads a patched code/table
   region remains **unknown**.
   [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md).

5. **The model allowlist is separate from the Linux menu/quality tables.**
   The PTP `0x06000013` enum has 30 MOV / 8 MP4 IDs, zero of the 86; an
   in-enum write is accepted and an out-of-enum write returns `0x201D` with
   unchanged readback. A UI/menu-only patch cannot bypass that PTP
   revalidation. Whether the RTOS `cmd=2` path shares the PTP allowlist is
   **unknown** (`RTOS_CODEC_GATE_REPORT.md` §2.6, §3).

6. **No safe S5 II menu/quality slot patch is executable today** because no
   RTOS table address, no anchor set, and no model-allowlist source address
   are proven. §7 gives the minimal Class V plan and explicitly blocks the
   slot-patch phase until a host-side candidate with anchors exists.

---

## 1. S5-unlocker method summary (template only)

### 1.1 Entry and write primitive

| Item | S5 Mark I value | Evidence | Status |
|---|---|---|---|
| Target | DC-S5 (`MC801`), stock FW 2.9 | `s5-unlocker/README.md:3, 11` | proven |
| Entry | Temporary Service Mode `04DA:2370` (`PLAYBACK + AF/AE LOCK` + Power ON) | `s5-unlocker/README.md:21-24`; `UNLOCKABLE_FEATURES.md:1-10` | proven |
| Read | `op 0x9B` 2-byte RAM read | `s5-unlocker/mac-cli/s5_59k_branch.c:90-110` | proven |
| Write | `op 0x9C` 2-byte RAM write | `s5-unlocker/mac-cli/s5_59k_branch.c:112-137` | proven |
| Footprint | 19 volatile RAM halfwords, 13 firmware signature anchors, no flash/EEPROM | `s5-unlocker/README.md:7-8` | proven |
| Persistence | Normal power switch OFF/ON keeps DRAM self-refreshed; battery door/pull cold-boots stock | `s5-unlocker/README.md:7, 54`; `UNLOCKABLE_FEATURES.md:6-10` | proven on S5 Mark I only |

### 1.2 The structures the unlocker patches

The task’s structure list and the unlocker source/README use base addresses and
slot addresses interchangeably. The mapping is:

| Structure (semantic role) | S5 Mark I base (template only) | Slots actually written | Evidence | Status |
|---|---|---|---|---|
| Live movie-quality table | `0x08AA45E0` | table entries | `UNLOCKABLE_FEATURES.md:25, 38`; `README.md:40` | proven |
| NTSC validator whitelist | `0x86F15E30` | `0x86F15E90`–`0x86F15E96`; sentinel `0x86F15E98` | `UNLOCKABLE_FEATURES.md:28`; `s5_59k_branch.c:38-42` | proven |
| Master ROM-in-RAM template | `0x87089524` | `0x87089614`–`0x8708962C` (8-byte stride) | `README.md:45`; `UNLOCKABLE_FEATURES.md:22, 29` | proven |
| Active MOV source template | `0x08A68B6C` | `0x08A68C5C`–`0x08A68C74` | `README.md:46`; task list; `s5_59k_branch.c:47-49` | proven |
| Live UI menu buffer | `0x08A6836C` | `0x08A6845C`–`0x08A68474`; visibility `0x0104` | `README.md:47`; `s5_59k_branch.c:43-46` | proven |
| Recording-limit getter | `0x868261B6` | one halfword (`0x2000` → `0x4628`) | `README.md:48` | proven |
| (Alternative branch path) | `0x866B493C`, `0x866B4954` | branch + qid instruction | `s5_59k_branch.c:4-12, 29-57` | proven |

**How the four menu structures relate (S5 Mark I):** the master template at
`0x87089524` is copied to the active MOV source template at `0x08A68B6C` on
soft wake-up; `0x866930B6` copies the active template into the live UI buffer
at `0x08A6836C`; `0x86693126` validates that buffer; `0x0104` is the visible
flag (`UNLOCKABLE_FEATURES.md:29-31`). The validator whitelist is a separate
`[qid, 0x8000|qid]` list used by `0x864629B2` (`README.md:44`).

**What the unlocker actually swaps:** two low-priority FHD MOV slots
(`0x00D1` / `0x00D2`) are replaced with `0x00F1` / `0x00ED` across the
whitelist, master template, active MOV template, and live UI buffer; the
recording-limit getter is patched separately (`README.md:40-48`).

**Why the master template matters:** it is the structure that survives a soft
power-switch wake-up; patching only the live/active tables would not survive
(`README.md:45`; `UNLOCKABLE_FEATURES.md:8, 22`). This is the exact mechanism
the S5 II would need an equivalent for.

### 1.3 What the unlocker does *not* do

- Volatile as of now; no boot hook
  (`README.md:7-8`; `UNLOCKABLE_FEATURES.md:8-10`).
- No code patch in the main menu path; it changes data/table halfwords and one
  return-value instruction (`README.md:40-48`).
- No model-number change; it relies on the S5 Mark I already containing the
  6K/5.9K encoder and UI assets (`README.md:40`).

---

## 2. Side-by-side mapping to S5 II candidates

**No row in the “S5 Mark I” column is an S5 II address.** “Candidate” means
“the closest host-side artifact found or the structure that would have to be
located”; it does not mean equivalence.

| S5-unlocker structure | S5 Mark I (template only) | S5 II candidate(s) | S5 II status / confidence | Key evidence |
|---|---|---|---|---|
| Live movie-quality table | `0x08AA45E0` | (a) Linux `psm` 179-entry qid/name table VA `0x475200`, 16 B/entry; (b) `psm` 264-entry `NetType`/`NetValue` master VA `0x47B7D0`, 24 B/entry; (c) RTOS live quality table: **no address** | (a)/(b) **proven Linux remote-control tables**; (c) **unknown** | `psm_mode_send.md` §2.1–§2.2; `psm_mode_table.tsv`; §4 below |
| NTSC validator whitelist | `0x86F15E30` (slots `0x86F15E90..96`, sentinel `0x86F15E98`) | PTP `0x06000013` mode-ID allowlist: 30 MOV / 8 MP4, no 86; handler/source **unknown** | **proven gate surface; unknown source address** | `RTOS_CODEC_GATE_REPORT.md` §2.6, §3.3; `evidence/codec_parity_gate_2026-11-28.md` |
| Master ROM-in-RAM template | `0x87089524` (slots `0x87089614..2C`) | No equivalent mapped. Persistence mechanisms only: `loader1` `ddrphy_exit_retention` (`0x0840_06CC = 2`); RTOS warm-resume `0x1CB67FC0`; Linux `mem` suspend `0x500E` / resume `0x500F` | **inferred persistence hardware; no template address** | `s5ii_firmware_research.md:417, 446`; `STOCK_BOOT_SURFACE_REPORT.md` §5.1 |
| Active MOV source template | `0x08A68B6C` (slots `0x08A68C5C..74`) | No RTOS UI template address. Remote menu source: `MC8223_allmenu.xml` selected by `psm` string table `0x46cef0`; `MC8223X` at `0x46cfb0` | **remote XML proven; RTOS UI template unknown** | `psm_menu_strings.txt`; `MC8223_allmenu.xml`; `s5ii_firmware_research.md:419-420` |
| Live UI menu buffer | `0x08A6836C` (slots `0x08A6845C..74`) | No RTOS live UI buffer address. The `0x9421` setup bundle is 8,969,657 B / 1018 opaque records; no plaintext mode names or 86-mode table found | **unknown** | `s5iiresearch/s5ii_firmware_research.md:646-657`; §4.4 below |
| Recording-limit getter | `0x868261B6` | No address. Not found in existing dumps; no S5 Mark I instruction pattern applies (different ISA) | **unknown** | no host-side candidate found; §8 item 5 |
| Write primitive | `op 0x9B` / `op 0x9C` | `op 0x75` 2-byte read at `0x1_1FCE_E320`; `op 0x76` 2-byte write at `0x1_1FCE_E3B0`; `op 0x48` 4-byte read at `0x1_1FCE_E580` | **proven** | `s5ii_firmware_research.md` Step 14/16; `S5II_MEMORY_MAP.md` §4 |
| Volatile execution trigger (not used here) | none | `op 0x66` handler `0x1_1FCF_02D0`; cave `0x1_1FCF_0000..02CF` | **proven, out of scope** | `s5ii_firmware_research.md` Step 22.1 |

**Interpretation:** the S5 II likely has the same *logical* layers (model
allowlist → quality/menu table → encoder config), but only the Linux
remote-control layer and the PTP gate surface are proven. The RTOS data
structures that correspond to the S5 Mark I live table, master template,
active template, and live UI buffer are not present in any existing dump.

---

## 3. Candidate S5 II addresses and structures (with evidence)

### 3.1 The S5 II write/read primitives

| Object | Address | Behavior | Evidence | Status |
|---|---|---|---|---|
| `op 0x76` handler | `0x1_1FCE_E3B0` | Builds `PA = 0x4_0000_0000 + 2*index` from `tx[4:8]` and stores `tx[8:10]` with `strh` | `s5ii_firmware_research.md` Step 16; `S5II_MEMORY_MAP.md` §4 | proven |
| `op 0x75` handler | `0x1_1FCE_E320` | Uncached `ldrh` from `0x4_0000_0000 + u32(index*2)`; accepts cached `0x1_...` VA | `s5ii_firmware_research.md` Step 14; `S5II_MEMORY_MAP.md` §4 | proven |
| `op 0x48` handler | `0x1_1FCE_E580` | 64-bit VA `ldr w3, [x1]`; **bit 31 must be 0** (`sxtw` bug) | `s5ii_firmware_research.md` Step 14; `S5II_MEMORY_MAP.md` §4 | proven |
| `op 0x9C` | present but 32-bit-only legacy | Not used; S5 II uses `op 0x76` | `RECOVERY.md:15-21`; `s5ii_firmware_research.md` Step 14 | proven |

**Implication:** a volatile halfword patch is technically expressible with
`op 0x76`; the missing pieces are the target table, its anchors, and a proven
power-switch retention path.

### 3.2 Linux `psm` mode tables (remote-control layer; not the RTOS table)

| Object | Address / file offset | Evidence | Status |
|---|---|---|---|
| 179-entry qid/name table | VA `0x475200`, file `0x075200`, 16 B/entry | `psm_mode_send.md` §2.1; `psm_mode_table.tsv` | proven |
| 264-entry master setting table | VA `0x47B7D0`, file `0x07B7D0`, 24 B/entry | `psm_mode_send.md` §2.2 | proven |
| MOV value-string array (`NetType 0x0A1`) | VA `0x4B5738`, 254 strings | `psm_mode_send.md` §2.2 | proven |
| ProRes value-string array (`NetType 0x0EE`) | VA `0x4B51E0`, 59 strings | `psm_mode_send.md` §2.2 | proven |
| JSON videoquality set | `0x427010` → `0x42BFA8` → `0x468E58` | `psm_mode_send.md` §3.1 | proven |
| HTTP CGI videoquality set | `0x40C7F0` / `0x40E100` | `psm_mode_send.md` §3.2; `evidence/codec_parity_gate_2026-11-28.md` §2 | proven |
| Model getter | `0x40A040`; caller `0x4047E8` (not the videoquality set path) | `evidence/codec_parity_gate_2026-11-28.md` §2–§3 | proven |

Parsing the extracted `psm` at VA `0x475200` (file
`/tmp/rfs2-menu/usr/pvc/bin/psm`, 692,064 B) gives 179 records. All
86 CSV `id_hex`/`name` pairs match exactly (86/86 qid and name matches; see
`evidence/codec_parity_modes_2026-11-28.csv`). This proves the 86 IDs are
present in the **S5 II Linux** name/qid table. It does not prove the S5 II
RTOS uses them.

### 3.3 Model/menu XML layer

| Object | Value | Evidence | Status |
|---|---|---|---|
| S5 II menu XML | `MC8223_allmenu.xml`, 394,696 B | `s5ii_firmware_research.md:290-291` | proven |
| S5 IIX menu XML | `MC8223X_allmenu.xml`, 455,470 B | `s5ii_firmware_research.md:290-291` | proven |
| S5 II unique quality tokens | 94 | host-side token count of `MC8223_allmenu.xml` | proven |
| S5 IIX unique quality tokens | 180 | host-side token count of `MC8223X_allmenu.xml` | proven |
| Set difference | exactly +86 in S5 IIX, exactly the 86 CSV modes | host-side set comparison | proven |
| `psm` XML path strings | file `0x6CEF0` (MC8223), `0x6CFB0` (MC8223X); VA `0x46CEF0` / `0x46CFB0` | `psm_menu_strings.txt`; `psm_mode_send.md` §1 | proven |
| `NETUTIL_SetModelConfig` | `libnetutil.so:0x2968` | `s5ii_firmware_research.md:419` | proven |
| Model number | `0x1_0F93_601C` = `0x0157` (MC8223) | `s5ii_firmware_research.md:443-450` | proven |
| 0x5004 model-config builder | `0x1CB67D30`; reads `0x1_0F93_601C` at `0x1CB67D6C` | `s5ii_firmware_research.md:444-447`; `RTOS_CODEC_GATE_REPORT.md` §8.2 | proven |
| Warm-resume state machine | `0x1CB67FC0`; version compare `[0x1CB68348]` vs `PA 0x4_036F_FFFC` | `s5ii_firmware_research.md:446`; `STOCK_BOOT_SURFACE_REPORT.md` §5.1 | proven |

This layer proves the **remote/menu XML is model-selected**, not that the
on-camera RTOS UI uses the same XML. The on-camera UI owner is **inferred**
RTOS/UI-task code, but no live UI buffer or menu table address is in any dump.

### 3.4 PTP gate surface

| Object | Value | Evidence | Status |
|---|---|---|---|
| Property | `0x06000013` `Quality_Mode` | `s5iiresearch/s5ii_firmware_research.md:629, 636-649` | proven |
| Read descriptor | `0x9108`; current `u16` at `+0x58`, count `u32` at `+0x5A`, list `u16[]` at `+0x5E` | `RTOS_CODEC_GATE_REPORT.md` §2.6 | proven |
| Set | `0x9409`; payload `u32 propcode, u32 type=2, u16 value` | `RTOS_CODEC_GATE_REPORT.md` §2.6 | proven |
| MOV list | current `0x01F4`, 30 IDs (4K filter) / 38 expanded; no 86 | `RTOS_CODEC_GATE_REPORT.md` §5.3 | proven |
| MP4 list | current `0x016F`, 8 IDs; no 86 | `RTOS_CODEC_GATE_REPORT.md` §5.3 | proven |
| In-list write | `0x01E6` → `0x2001` | `s5ii_firmware_research.md:643-644` | proven (live evidence) |
| Out-of-list write | `0x01E4`, `0x00E5`, `0x017A` → `0x201D`; readback unchanged | `s5ii_firmware_research.md:648-649`; `evidence/codec_parity_gate_2026-11-28.md:70` | proven (live evidence) |
| Handler / source table | **unknown** | `RTOS_CODEC_GATE_REPORT.md` §3.3 | unknown |

The PTP enum is a **model capability allowlist**: the same property on an S5
IIX contains the 86 IDs (`RTOS_CODEC_GATE_REPORT.md` §0.1; user-reported
external read, not a local artifact).

### 3.5 RTOS transport and Service Mode context

| Object | Address | Evidence | Status |
|---|---|---|---|
| Core 2 ICC 0x8001 callback | `0x1CB697C0` | `RTOS_CODEC_GATE_REPORT.md` §2.2 | proven |
| RX task | `0x1CB69CC0` | `RTOS_CODEC_GATE_REPORT.md` §2.2 | proven |
| Command router / fan-out | `0x1CB67180` | `RTOS_CODEC_GATE_REPORT.md` §2.2 | proven |
| Service-mode subscriber | `0x1CB69D70` (handles `0x2007..0x200C`, `0x13001..0x13004`) | `RTOS_CODEC_GATE_REPORT.md` §2.4 | proven |
| Service-mode subscriber array | `0x1_142B_8DA0` (count 3, capacity 0x0E) | `RTOS_CODEC_GATE_REPORT.md` §2.3 | proven |
| Stock-mode `cmd=2` subscriber | **not in any dump** | `RTOS_CODEC_GATE_REPORT.md` §2.5 | unknown |
| Core 0 USB/PTP chain | `0x1_1D12_7C10` → `0x1_1D3B_2010` → `TSK1156` (`0x1_1FD0_1980`) | `RTOS_CODEC_GATE_REPORT.md` §6.3 | proven chain; handler unknown |

**Important naming caveat:** `s5ii_core0_ptp_64k.bin` / `.dis` is based at
`0x1_1D08_0000` (the `evm_usbif` window), not a PTP property handler. It
contains no `0x06000013` or `0x201D` literal (host-side scan). It should not be
cited as a PTP handler dump.

### 3.6 The `0x9421` setup bundle

| Object | Value | Evidence | Status |
|---|---|---|---|
| Size | 8,969,657 B (`0x88DDB9`); outer TLV tag `0x080000A2`, len `0x88DDB1` | `s5iiresearch/s5ii_firmware_research.md:646` | proven |
| Structure | 1018-record stream, `u16 id, u16 len, u16 flags`, 4-byte alignment | `s5iiresearch/s5ii_firmware_research.md:646` | proven |
| Contents | No plaintext mode names and no 65 KB S5 `VQ_OFF` field (dossier); no 86-mode sequence found by host scan | `s5iiresearch/s5ii_firmware_research.md:657`; host-side scan | proven for names/VQ_OFF; host-negative for the 86 table |
| Record `0xA1` observation | At file offset `0xD80`: header `A1 00 14 00 01 00`; 20-byte payload `01 00` + 18×`01` | host-side parse of `s5ii_config_0x9421.bin` | inferred (ID `0xA1` is the `psm` `videoquality` setting ID; payload semantics unknown) |

The bundle is therefore **not usable as, and is not shown to be, the
quality/menu table**, and it is not a substitute for a live RTOS dump. Its
record `0xA1` is a candidate for a `videoquality` settings record, but the
20-byte payload is an opaque flag block, not a mode-ID array. Do not treat it
as the allowlist.

---

## 4. Are the 86 IIX mode IDs present in S5 II RTOS tables?

### 4.1 What is proven present

1. **Linux `psm` qid/name table.** VA `0x475200` has 179 records, 16 B/entry;
   all 86 CSV qids and names match 86/86 (`psm_mode_send.md` §2.1;
   `psm_mode_table.tsv`; host-side parse of `psm`).
2. **Linux `psm` `NetType`/`NetValue` mapping.** The 264-entry master table
   at `0x47B7D0` maps every `psm` name to `(NetType, NetValue)`; the MOV
   `0x0A1` array is at `0x4B5738` and the ProRes `0x0EE` array at `0x4B51E0`
   (`psm_mode_send.md` §2.2). The 86 CSV rows carry `net_type`/`net_value`
   values from this layer.
3. **S5 IIX menu XML only.** `MC8223X_allmenu.xml` contains exactly the 86
   additional quality tokens; `MC8223_allmenu.xml` contains zero of them
   (host-side set comparison; sizes in `s5ii_firmware_research.md:290-291`).

### 4.2 What is proven absent (covered dumps)

Host-side scans of every existing S5 II dump/disassembly found:

- **No exact contiguous 16-bit array** of the 86 qids, in CSV order or sorted
  order, in any file. The checked RTOS dumps also have no 32-bit qid run
  longer than one.
- **No S5-style whitelist pair** `[qid, 0x8000|qid]` for the 86 set (only
  sparse, coincidental hits in the 64 KiB page table and unrelated data).
- **No `qid + 0x0104` UI-visible pair** for the 86 set.
- **No adjacent 16-bit run** of the 86 qids in the RTOS code dumps; the
  longest adjacent run in `s5ii_core2_nwa_8k`, `s5ii_core2_icc8001_8k`,
  `s5ii_core2_nwa_missing_12k`, `s5ii_core0_ptp_64k`, `s5ii_master_dispatch_16k`,
  `s5ii_svc_class_16k_a/b`, `s5ii_app_start_8k`, `s5ii_rtos_vbar_16k`, and
  `s5ii_tk_kernel_128k` is **1**.
- **No `0x06000013` constant, no `0x201D` immediate, and no 30/8-ID source
  array** in the existing RTOS dumps (`RTOS_CODEC_GATE_REPORT.md` §3.4,
  §4.1). The only `0x06000013` hits in the repository are the PTP descriptor/
  evidence artifacts and two unaligned byte hits in
  `s5ii_config_0x9421.bin` (not a field-aligned property constant).
- **No 86-mode table in `s5ii_config_0x9421.bin`.** The only long adjacent
  run is a repeated single value (`0x0200` ×14 at `0x9E2`), not a mode list;
  the documented bundle is opaque and has no plaintext mode names
  (`s5iiresearch/s5ii_firmware_research.md:646-657`).

### 4.3 What remains unknown

- The full RTOS `program` (`0x1_0F92_6000..0x1_1464_E280`) and the secondary
  app region (`0x1_1CA3_9000..0x1_1FCD_FFFF`) are **not dumped**. A table
  there would not appear in any scan above.
- The stock-mode `cmd=0x0002` subscriber is not in any dump; its validation
  table and any encoder-config table are unknown
  (`RTOS_CODEC_GATE_REPORT.md` §2.5, §6.1–§6.2).
- The PTP `0x06000013` handler and the 30/8-ID source table are unknown
  (`RTOS_CODEC_GATE_REPORT.md` §3.3).
- `eep_fix` differences are opaque; the S5 IIX `eep_fix` plaintext is not
  available, and the S5 II live dump contains no 86-ID list
  (`s5iiresearch/s5ii_firmware_research.md:658-660`).
- The `.UPD` `program`/`compress_pr` partitions are AES-CTR ciphertext, so a
  static S5 II/IIX code diff is impossible from the images
  (`RTOS_CODEC_GATE_REPORT.md` §4.3).

### 4.4 Answer

> **The 86 IDs are proven present in the S5 II Linux `psm` name/qid and
> `NetType`/`NetValue` tables. No decoded table containing them was found in
> any existing S5 II RTOS dump or in the `0x9421` setup bundle. Whether they
> exist in the undumped S5 II RTOS `program`/app tables is unknown.**

This is not a claim that the S5 II RTOS lacks them; it is a statement about
coverage. The absence of a decoded table in the existing dumps is a negative
finding, not proof of absence.

---

## 5. Power-switch persistence

### 5.1 Proven facts

1. **Battery removal clears the volatile state.** A battery pull resets the
   DFS mode flag `0x1_0FA4B26C`, DRAM, and the handler/cave
   (`s5ii_doom_plan.md:22`; `RECOVERY.md:40`). The cold protocol is power OFF
   + battery disconnect for at least 5 s to drain standby rails (`PWRCNT`
   cold latch reset) (`RECOVERY.md:61-66`).
2. **A host USB reset preserves DRAM and hooks.** After an endpoint wedge,
   `dev.reset()` + re-enumeration recovered the link without a reboot; the
   handler, cave payload, and the first 9 MiB of DRAM survived
   (`s5ii_doom_plan.md:302`; `STOCK_BOOT_SURFACE_REPORT.md` §5.1).
3. **The loader has a retained-DRAM mode.** `loader1` reads `0x0840_06CC` and
   selects `ddrphy_quickboot` (0), `ddrphy_fulltraining` (1), or
   `ddrphy_exit_retention` (2) (`s5ii_08200000_256k.bin`;
   `STOCK_BOOT_SURFACE_REPORT.md` §5.1). The live 64 KiB SRAM dump has
   `0x0840_06CC = 2` (host-side read of `s5ii_08400000_64k.bin`), consistent
   with the retention-exit path having been selected on that boot.
4. **The RTOS has a warm-resume state machine.** `0x1CB67FC0` compares a live
   version word with a cached word at `PA 0x4_036F_FFFC` and rebuilds the
   `0x5004` model-config packet (`s5ii_firmware_research.md:446`;
   `STOCK_BOOT_SURFACE_REPORT.md` §5.1). This proves a warm-resume concept,
   not the normal power-switch behavior.
5. **The Linux side has a suspend/resume path.** `nwa` handles
   `0x500E` (`NET_EVT_LINUX_SUSPEND` → `mem` suspend) and `0x500F` (resume
   ACK) (`s5ii_firmware_research.md:417`). This is the Linux `mem` suspend
   path, not proof that the whole camera’s power switch uses it.

### 5.2 Inferred but not proven

- **Medium confidence:** a normal power switch may leave the standby rails
  powered and DRAM in self-refresh, because the documented cold reset requires
  battery disconnection to drain standby rails (`RECOVERY.md:61-66`). The
  loader retention mode and RTOS warm-resume machine are consistent with this.
- **Medium confidence:** a normal switch may run the retention/quickboot path
  rather than a full `loader1` reload; whether the stock boot still copies
  `program`/`postboot` over a patched table is **unknown**
  (`STOCK_BOOT_SURFACE_REPORT.md` §5.2).
- **Low/medium confidence:** the operational instruction “battery-pull
  required before normal use” after a hook run implies the team did not trust
  a normal switch to clear volatile state (`s5ii_doom_plan.md:22`); it is not a
  controlled A/B measurement.

### 5.3 Unknown / contradictory evidence

- `NEON_DUMPS_NOTES.md:203` says the camera was “power-cycled” after a Doom
  run and the previous run’s audio/telemetry pages read `0xFF`. If that was a
  normal power switch, it is evidence against DRAM retention; if it was a
  battery pull (the documented recovery), it is evidence for nothing. The note
  does not distinguish the two.
- `s5ii_firmware_research.md:97` describes the **S5 Mark I** unlocker’s
  suspend-to-RAM persistence; it is an analogous platform (old 32-bit ARM),
  not proof for the S5 II.
- `s5ii_allintra_test_plan.md:185-186` warns that a research flag may persist
  after a “normal power-cycle” and require battery removal. This is weak
  evidence that some state survives a normal switch, but the flag may live in
  EEPROM or another non-DRAM store.

### 5.4 Answer

> **Normal S5 II power-switch retention is proven by the live addendum below
> (2026-11-28).** Battery pull is proven to clear volatile state; host USB
> reset is proven to preserve it. The remaining unknown is whether stock boot
> reloads the `program`/`postboot` code and overwrites a patched table.

### 5.4b Live addendum — normal switch vs battery pull (2026-11-28)

Read-only Service Mode test, `op 0x75`:

- Pages: `0x1_C8C0_F000` (96 B status) and `0x1_C8C0_0000` (256 B log).
- Baseline, normal power switch, and battery pull.
- Normal switch: **0 / 0 bytes differed**; both pages were byte-identical.
- Battery pull (≥5 s): status 92/96 bytes and log 256/256 bytes differed; both
  read all `0xFF`.

Conclusion: **normal-switch DRAM retention is proven for these pages; battery
pull clears them.** This satisfies the first condition for the S5-unlocker-style
persistence model. It does not prove that a Service Mode hook or code patch
survives the stock boot’s code reload.

Evidence: [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md).

### 5.5 Benign read-only test plan (do not execute in this task)

This is a plan only. It uses reads only.

1. **Baseline.** Boot Service Mode (`04DA:2370`). Read:
   - `PWRCNT` at `0x1_0F82_F000` (u32, live boot counter; safe read via
     `op 0x48` because bit 31 = 0);
   - retention selector `0x0840_06CC` (u32, via two `op 0x9B` halfword reads,
     or an `op 0x5C` 1 KiB block, because it is below 4 GiB);
   - one or more volatile pages that are written by normal use and not
     deterministically rebuilt at boot. Candidate classes are the RTOS
     audio/display/DMA state pages (`0x1_0FAB_CF8C`, `0x1_178B_2338`,
     `0x1_0FA6_F808`) and, only if a prior payload ran, `0x1_C8C0_F000`.
     **No single page is proven safe/unique**, so this step must first verify
     that the chosen page changes between two normal Service Mode sessions.
2. **Normal switch.** Power OFF normally (no battery removal), wait, power ON
   into Service Mode. Re-read the same values.
3. **Battery-pull control.** Power OFF, disconnect the battery for ≥5 s,
   reinsert, boot Service Mode, re-read.
4. **Interpretation.**
   - `PWRCNT` increments on both normal switch and battery pull → both are
     boots; no retention conclusion from `PWRCNT` alone.
   - `PWRCNT` unchanged after normal switch but increments after battery pull
     → normal switch did not run the boot counter; consistent with warm
     resume (not proof of DRAM retention).
   - A volatile page keeps a value that cannot be regenerated identically
     after normal switch but is lost after battery pull → retention proven
     for that page.
   - Any ambiguity → **inconclusive**; do not proceed to a write experiment
     without a stronger marker.
5. **No writes.** Use `op 0x75`/`op 0x48` reads only; no `op 0x76`, no
   `op 0x9C`, no high-ring `op 0x48`.

**Why this is not sufficient by itself:** a read-only test cannot place a
unique marker in DRAM. The definitive persistence test needs a scratch halfword
write (Class V plan, §7). The read-only test can only establish whether a
naturally changing page survives; if no such page is found, the scratch test
is required.

---

## 6. Gate interaction: menu/table patch vs model allowlist

### 6.1 The layers that are proven separate

| Layer | What it contains | Model-filtered? | Evidence | Status |
|---|---|---|---|---|
| Linux `psm` qid/name table | 179 qids + names, including all 86 IIX names | **No** (shared table; set path has no model check) | `psm_mode_send.md` §2.1; `evidence/codec_parity_gate_2026-11-28.md` §2 | proven |
| Linux `psm` `NetType`/`NetValue` table | 264 setting records; MOV/ProRes value arrays | **No** in the set path | `psm_mode_send.md` §2.2; `evidence/codec_parity_gate_2026-11-28.md:46-56` | proven |
| Menu XML | `MC8223` 94 quality tokens; `MC8223X` 180 (+86) | **Yes**, selected by model number | `psm` strings `0x46CEF0/0x46CFB0`; `s5ii_firmware_research.md:419-420` | proven |
| PTP `0x06000013` enum | 30 MOV / 8 MP4; zero 86 | **Yes**, model capability allowlist | `RTOS_CODEC_GATE_REPORT.md` §2.6, §5.3 | proven behavior |
| RTOS `cmd=2` subscriber | stock-mode handler | **Unknown** (not dumped) | `RTOS_CODEC_GATE_REPORT.md` §2.5 | unknown |

The Linux `psm` table and the PTP enum are **not the same object**: the former
has 179 records including all 86; the latter has 30/8 and none of the 86. The
menu XML is a third object, selected by model number. This is the strongest
host-side evidence that the S5 II gate is a model/feature table in front of a
shared mode vocabulary.

### 6.2 What a menu/table patch would and would not do

- **A UI/menu-only patch** (change the XML or the RTOS UI list) would make a
  mode visible, but it would **not** change the PTP `0x06000013` enum. The
  `0x9409` setter revalidates against the enum: out-of-enum writes return
  `0x201D` and readback stays unchanged (proven live). The mode would remain
  unselectable through PTP.
- **A quality-table patch** (change the RTOS table that maps `NetValue` to
  encoder config) could affect the `cmd=2` path **if** that table is the
  validator source. It would still not change the PTP enum unless the enum
  source is the same object. The PTP setter’s revalidation is proven; the
  `cmd=2` validator is unknown.
- **The S5-unlocker analogy:** on the S5 Mark I the whitelist and the menu
  tables were separate; the unlocker patched both the whitelist and the four
  menu structures. A working S5 II equivalent would likely need both the
  PTP/allowlist source and the RTOS quality/menu table, not just one. This is
  **inferred** from the S5 Mark I method plus the proven S5 II layering; it is
  not a claim that a two-table patch would succeed.
- **RTOS revalidation:** the PTP path revalidates at set time (proven). The
  `cmd=2` path likely revalidates too (inferred: `psm` sends unfiltered names
  and the RTOS must decide; the service-mode subscriber has no `cmd=2`
  handler), but the handler is not dumped. Do not assume a menu patch alone
  bypasses either path.

### 6.3 Is the model allowlist separate from the quality/menu table?

> **Proven separate at the Linux/PTP layer: the 179-entry `psm` table, the
> model-selected XML, and the 30/8 PTP enum are three distinct artifacts.
> Whether the RTOS `cmd=2` quality table is the same object as the PTP enum
> source is unknown.**

A table/menu patch would bypass the PTP allowlist only if it changes the PTP
enum source or the comparison itself. A menu-only patch would not. The PTP path
revalidates at set time (proven behavior; the handler is inferred RTOS-side);
the `cmd=2` path’s revalidation is unknown.

---

## 7. Minimal safe Class V experiment plan (plan only)

> **Write-class note:** the task calls this “Class V.” Under
> `RECOVERY.md`’s ladder, a live table halfword is **rung 4**
> (`live-structure-volatile-writes`), not rung 5 (`sensor-control-writes`).
> This plan is rung 4. It has no rung 5 sensor writes.

### 7.1 Preconditions / stop conditions

- No execution in this task.
- Service Mode `04DA:2370`; no `op 0x9C`; no high-ring `op 0x48`; volatile as of now (`RECOVERY.md`).
- Use `op 0x76` for the halfword write; use `op 0x75` for reads of
  `0x1_C...` addresses; use `op 0x48` only for bit-31-clear addresses.
- **Do not execute Phase 3 unless Phase 1 proves normal-switch retention and
  Phase 0 finds a host-side candidate table with at least three stock
  anchors.** No such candidate exists today.

### 7.2 Phase 0 — Host-side candidate/anchor audit (no camera)

1. Identify a candidate RTOS quality/menu table from a future dump; require:
   - a writable data region (not `program` code, not EEPROM, not
     `0x1_1FCF_0400+`, not the video ring);
   - a table base and slot offset;
   - at least three adjacent stock anchor halfwords/words that are stable and
     unique;
   - a known mapping from the slot to a mode ID/visibility flag.
2. Record the stock bytes, table bounds, and a restore image.
3. If any requirement is missing, **stop**; do not write.

### 7.3 Phase 1 — Scratch-word persistence test (Class V)

**Update 2026-11-28:** a read-only A/B test already proved normal-switch
retention using the existing `0x1_C8C0_F000` and `0x1_C8C0_0000` pages
(byte-identical after a normal switch; all `0xFF` after battery pull). This
scratch-word step is therefore **not required for the retention question**. It
remains a plan only for proving a specific marker/page if needed later.

**Purpose:** prove whether a normal power switch preserves a halfword in
DRAM, independent of any menu/quality table.

**Target:** `0x1_C8C0_F100` (the 256-byte keyring page in the 180 MiB shared
video ring). This page is explicitly host-writable via `op 0x76`
(`S5II_MEMORY_MAP.md` §3; `0x1_C8C0_F100` keyring). It is not a menu/quality
table; it is a scratch test only.

**Procedure:**

1. Read the original halfword at `0x1_C8C0_F100` via `op 0x75`. Require
   `0x0000` or `0xFFFF` (idle ring); if not, abort — a prior payload may be
   using it.
2. Write `0xA55A` with `op 0x76`; read back via `op 0x75`; require `0xA55A`.
3. Auto-restore the original value; read back; require the original.
4. Write `0xA55A` again (leave it); read back; require `0xA55A`.
5. Record `PWRCNT` at `0x1_0F82_F000` and `0x0840_06CC`.
6. Normal power switch OFF; wait; power ON into Service Mode (hold
   `PLAYBACK + AF ON`).
7. Re-read `0x1_C8C0_F100` via `op 0x75`, and `PWRCNT`/`0x0840_06CC`.
8. If `0xA55A` persists → normal-switch DRAM retention is proven for this
   page across a switch into Service Mode. If it reads `0xFFFF`/original →
   retention is not proven; **stop** before Phase 3.
9. Battery-pull control: power OFF, disconnect battery ≥5 s, reinsert, boot
   Service Mode; read `0x1_C8C0_F100`; expect loss. If it still reads
   `0xA55A`, the test is invalid (wrong page or non-volatile store).
10. Restore the original halfword at `0x1_C8C0_F100`; read back.

**Caveat:** this proves retention across a normal switch *into Service Mode*.
It does not prove that a normal switch into **stock mode** preserves the same
page, because the only arbitrary-memory read path is the Service Mode gadget
(`04DA:2370`). A positive Phase 1 result is necessary but not sufficient for
the stock-mode use case; Phase 3 must observe the stock UI (or another
stock-mode read path) for that claim.

**Auto-restore:** the host keeps the original value; on any read-back mismatch
or timeout, rewrite the original immediately. If the link is lost, battery
pull is the recovery.

### 7.4 Phase 2 — Read-only gate check (no writes)

After a successful Phase 1 (or even before), read the PTP `0x06000013`
descriptor and current value via `0x9108` (`0x9108` is read-only). Record:
- current `u16`, count, full `u16[]` list;
- the 30/38 MOV and 8 MP4 lists;
- confirm no 86 ID is present.

This establishes the baseline the candidate patch would have to change. It does
not execute any write.

### 7.5 Phase 3 — One menu/quality slot patch (conditional; not executable today)

**This phase is blocked until Phase 0 finds a candidate table and Phase 1
proves normal-switch retention.** The following is the safety envelope, not a
patch recipe.

**Cache-coherence caveat:** `op 0x76` writes uncached physical memory; the
core that owns the table may hold a stale cache line. The only host-side cache
probe is supporting evidence, not proof of coherence
(`s5ii_firmware_research.md:377`). If the table is cached and cannot be made
visible without a target-core `dc ivac`/`ic ialluis` (no generic API was found
in the dumped kernel), the slot patch is **not** a minimal safe experiment and
must stop. A read-back through the uncached `0x4_...` alias is necessary but
not sufficient to prove the menu task sees the new value.

1. **Anchors:** read the candidate table base and at least three anchor words;
   require exact stock values. If any anchor mismatches, abort.
2. **Save:** record every halfword in the target slot and its immediate
   neighbours; compute a restore image.
3. **One write:** change exactly one halfword (one menu/quality slot). Do not
   patch code, the PTP handler, the model number, EEPROM, or the recording
   path.
4. **Read-back:** read the slot and all anchors; require the new value and
   unchanged anchors. If mismatch/timeout, auto-restore immediately.
5. **Observe (read-only):**
   - on-camera menu/Rec Quality list (manual observation);
   - PTP `0x9108` descriptor/current value (read-only);
   - do not write `0x9409` in this minimal experiment; a PTP write would be a
     second live-structure write and is out of scope for the first slot test.
6. **Normal switch:** power OFF/ON normally into stock mode and observe the
   on-camera menu/Rec Quality list (manual). Do not attempt an RTOS read in
   stock mode — the service gadget is not available there. To confirm the slot
   value, power OFF/ON into Service Mode and re-read; treat that as a second
   boot and do not attribute its result to the stock boot alone. If the stock
   UI shows the change and the later Service Mode read is consistent, record
   it; if not, stop and restore.
7. **Battery pull:** power OFF, battery out ≥5 s, boot stock, verify the slot
   is stock and the camera is normal. This is the recovery path.
8. **Restore:** write the saved original halfword; read back; verify anchors.
9. **Log:** use the negative-result template in `RECOVERY.md` §6, including
   declared/accepted/produced, result vocabulary, and verified restoration.

### 7.6 What this experiment does not do

- It does not patch the PTP allowlist; it only observes the descriptor.
- It does not patch code or install a hook.
- It does not write EEPROM/flash/calibration or the boot chain.
- It does not use `op 0x9C` or high-ring `op 0x48`.
- It does not claim that a visible menu entry produces a valid clip; stream
  validation is a separate step.

### 7.7 Recovery

- **Auto-restore:** host rewrites the saved original on any mismatch,
  timeout, or USB drop.
- **Link lost:** battery pull ≥5 s; boot stock; verify normal operation and
  the three stock anchors in `RECOVERY.md` §2.
- **If a write wedges the camera:** do not retry blindly; battery pull, then
  re-enter Service Mode and verify `0x1_1FCF_02D0 == 0xAA0003E4` and the
  TSK4302 hook sites are stock (`RECOVERY.md:25-37`).
- **Persistent media:** SD artifacts are persistent by design; use a
  disposable card (`RECOVERY.md:39-41`).

---

## 8. Explicit unknowns

1. **S5 II RTOS live movie-quality table:** address, entry width, slot layout,
   and whether it contains the 86 IDs. Not in any existing dump.
2. **S5 II NTSC/quality validator whitelist equivalent:** the PTP
   `0x06000013` gate is proven, but its handler, comparison instruction, and
   source allowlist address are unknown.
3. **Master ROM-in-RAM template equivalent:** no S5 II template address. The
   loader retention mode and RTOS warm-resume machine exist, but no
   quality/menu template copy is mapped.
4. **Active MOV source template / live UI menu buffer:** no RTOS UI buffer
   address. The Linux `MC8223_allmenu.xml` is a remote menu declaration, not
   the on-camera live buffer.
5. **Recording-limit getter:** no S5 II address or instruction pattern found.
6. **Normal power-switch retention:** **proven** by the 2026-11-28 live
   addendum (byte-identical pages after a normal switch; all `0xFF` after a
   battery pull). The remaining unknown is code-region survival across the
   stock boot reload.
7. **Stock boot reload behavior:** unknown whether the retention/quickboot
   path skips the `program`/`postboot` reload that would overwrite a table
   patch.
8. **`cmd=0x0002` subscriber and validator:** not in any dump; whether it
   shares the PTP allowlist is unknown.
9. **Model allowlist source:** whether it is the compiled model number
   (`0x0157` vs `0x0160`), `ModelInfo` (`0x41`), `eep_fix`, a `program` table,
   or a combination. No dumped gate compares them.
10. **86 IDs in the full RTOS:** unknown. Existing dumps are silent; the
    `0x9421` bundle is not the table.
11. **Encoder/config path presence:** unknown (from
    `RTOS_CODEC_GATE_REPORT.md` §4.5). The mode-selection layer is gated;
    the All-Intra/ProRes encoder path is neither proven present nor proven
    absent.
12. **`0x9421` record `0xA1` semantics:** inferred to be a `videoquality`
    settings record, but the 20-byte payload is undecoded and is not a mode
    list.

---

## 9. Most useful next read-only artifact

**Single highest-value artifact:** a targeted live read-only dump of the
**Core 0 RTOS PTP `0x06000013` handler and its 30/8-ID source table**,
starting from the documented chain `0x1_1D12_7C10` → `0x1_1D3B_2010` →
`TSK1156` (`0x1_1FD0_1980`) and following the property dispatch. This would
answer the decisive question: is the model allowlist a separate table in front
of a shared quality table, or is it derived from the quality table itself?

If that chain does not reach the handler, the second artifact is the
**stock-mode `cmd=0x0002` subscriber array at `0x1_142B_8DA0` plus the new
callback and its callees**. That would map the RTOS quality/validator table
used by `psm` and show whether it contains the 86 `NetValue`s. Both are
read-only plans; neither is executable from Service Mode alone without a
separate stock-mode path (the Service Mode/stock-mode split is the
feasibility caveat in `RTOS_CODEC_GATE_REPORT.md` §6.1).

An S5 IIX or alternate-configuration S5 II `0x9421` + `0x06000013` reference is the cleanest
external control, but it is secondary to dumping the S5 II handler.

---

## 10. Safety and scope statement

This report is host-side static analysis only. No camera was accessed; no USB,
PTP, rig, or `rigctl` command was run; no device, flash, EEPROM, calibration, or
boot-chain write was performed. No patch was implemented. The live experiment
in §7 is a plan only.

**SD-autoload is out of scope here.** The boot-surface SD audit and the
normal-power-switch evidence are in
[`STOCK_BOOT_SURFACE_REPORT.md`](../boot/STOCK_BOOT_SURFACE_REPORT.md); this report
references that work rather than duplicating it.

**S5 Mark I address warning repeated:** `0x08AA45E0`, `0x86F15E30`,
`0x87089524`, `0x08A68B6C`, `0x08A6836C`, and `0x868261B6` are S5 Mark I
templates. They are not valid S5 II addresses and must never be written to the
S5 II.

---

## 11. Static scan method and coverage (reproducibility)

All checks were host-side reads of existing files; no camera/USB/PTP/rig
execution was performed.

1. **`psm` table parse.** Read the extracted ELF
   `/tmp/rfs2-menu/usr/pvc/bin/psm` (692,064 B) at VA `0x475200`
   (file `0x075200`), 179 × 16 B records, and resolved each name pointer
   through the `.rodata` mapping `file = VA - 0x400000`. Compared all 179
   records against `psm_mode_table.tsv`; matched all 86 CSV qids/names 86/86.
2. **XML token comparison.** Extracted every
   `mov_/mp4_/mp4lite_/prores_/avchd_` token from
   `MC8223_allmenu.xml` and `MC8223X_allmenu.xml`; computed the set
   difference and compared it to
   `evidence/codec_parity_modes_2026-11-28.csv`.
3. **Exact-sequence scan.** Searched every `.bin`/`.dis`/`.elf` file > 1 KiB
   for the exact little-endian 16-bit sequences of the 86 qids in CSV order
   and sorted order, and for the 30/38 stock lists. No exact hit.
4. **Structural pattern scan.** Searched for S5-style
   `[qid, 0x8000|qid]` pairs and `[qid, 0x0104]` UI-visible pairs; only
   sparse/coincidental hits.
5. **Run-length scan.** For the named RTOS dumps in §4.2, computed the longest
   adjacent 16-bit run whose values are in the 86-qid set; the longest was 1.
   For `s5ii_config_0x9421.bin`, the longest run was a repeated single value
   (`0x0200` ×14 at `0x9E2`), not a mode list.
6. **Constant scan.** Searched all `.bin`/`.dis`/`.elf` files for the
   little-endian `0x06000013` constant and `0x201D` immediate. The only
   `0x06000013` hits were the PTP descriptor/evidence artifacts and two
   unaligned byte hits in `s5ii_config_0x9421.bin`; no RTOS code dump
   contained either constant.
7. **`0x9421` bundle.** Parsed the documented 1018-record structure from
   `s5iiresearch/s5ii_firmware_research.md:646`; inspected record `0xA1` at
   `0xD80` and searched for 86-qid runs. No mode list.
8. **Power-switch evidence.** Read `0x0840_06CC` from
   `s5ii_08400000_64k.bin` (value 2) and synthesized `RECOVERY.md`,
   `STOCK_BOOT_SURFACE_REPORT.md`, and the Doom/UART notes; no live test.

**Coverage limits:** the full RTOS `program`/app region, the stock-mode PTP
handler, the stock-mode `cmd=2` subscriber, and the S5 IIX `eep_fix` plaintext
are not available. The negative scan results above apply only to the covered
files, not to the full firmware.
