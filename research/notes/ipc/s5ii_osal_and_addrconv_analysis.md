# S5 II Offline OSAL Task Map, `TSK4302` Sender Correction & `addrconv` Audit

Purely offline, read-only reconciliation of `s5ii_osal_tasks.bin`, `s5ii_osal_names.bin`, `s5ii_app_taskids.bin`, `s5ii_app_start_8k.bin`, `s5ii_addr_helpers_8k.dis`, `s5ii_sys_addr_16k.dis`, and the raw probe dumps in `/tmp/s5ii_probe_artifacts/`.

**Deliverables:**
- s5ii_osal_task_map.tsv — complete 308-task OSAL master index (`156` Core 0 `TSK1xxx`, `95` Core 1 `TSK2xxx`, `57` Core 2 `TSK4xxx`), with all 67 `s5ii_app_start_8k.bin` `tk_sta_tsk` boot calls and all 13 `TSK4302` literal-pool entries resolved.
- This report documenting the `TSK4302` sender correction and `addr_helpers_8k` / `sys_addr_16k` module identities.

---

## 1. Correction of `/tmp/s5ii_probe_artifacts/input_event_task_map.tsv`

Reconciling `input_sender_pool_1d0ac168.bin` (`0x11D0AC168..0x11D0AC1D0`) against `s5ii_app_taskids.bin` (base `0x11E7D12C0`) and `s5ii_osal_tasks.bin` (24-byte records: `{uint32_t osal_id, uint32_t tk_tid, uint64_t name_ptr, uint64_t rsv}`) reveals **two bugs** in the automated `input_event_task_map.tsv` script:

1. **Single-`uint32_t` globals, not 8-entry event tables:** Each pointer at `0x11D0AC168..0x11D0AC1C8` points to a single `uint32_t` OSAL Task ID inside the flat global handle array `s5ii_app_taskids.bin`. Reading 8 words from each pointer spilled into adjacent `MTX`/`MPF`/`DTQ`/`FLG` handles (e.g., `0x11E7D157C = TSK4302 (302)`, followed by `+4 = MTX147 (147)`, `+8 = MPF087 (87)`, `+12 = DTQ268 (268)`).
2. **`osal_id` looked up as `tk_tid` (`-0x81` shift):** The probe script treated the `uint32_t` OSAL ID (`1..308`) as a T-Kernel TID (`0x01000082 + osal_id - 1`), shifting every resolved task name by `-129` (e.g., `0x012E = 302 = TSK4302` became `TSK1173`, `0x009B = 155 = TSK1155` became `TSK1026`) and mislabeling all valid tasks with `osal_id < 0x82` (`8`, `11`, `13`, `19`, `40`, `41`, `45`, `52`) as `"static/event"`.

### Corrected `TSK4302` Literal Pool & 12-Sender Dispatch Table

All 13 pointers in `0x11D0AC168..0x11D0AC1C8` resolve cleanly to real `TSKxxxx` entries (`0` mismatches):

| Literal VA | Global Pointer (`s5ii_app_taskids.bin`) | `osal_id` | `tk_tid` | Exact OSAL Task | Core | Started in `app_start_8k` | `TSK4302` Handler VA | Post-Return Path (`TSK4302`) |
| :--- | :--- | :---: | :--- | :--- | :---: | :--- | :--- | :--- |
| `0x11D0AC168` | `0x11E7D157C` | `302` (`0x12E`) | `0x010001AF` | **`TSK4302`** | Core 2 | `0x11D161A90` | `0x11D0AB800` *(self)* | Main event loop |
| `0x11D0AC170` | `0x11E7D1320` | `8` (`0x008`) | `0x01000089` | **`TSK4008`** | Core 2 | `0x11D161BF4` | `0x11CF797E0` | `0x11D0ABB84` (ticks) |
| `0x11D0AC178` | `0x11E7D19A4` | `283` (`0x11B`) | `0x0100019C` | **`TSK4283`** | Core 2 | — | `0x11D029F50` | `0x11D0ABB84` (ticks) |
| `0x11D0AC180` | `0x11E7D198C` | `265` (`0x109`) | `0x0100018A` | **`TSK2265`** | Core 1 | — | `0x11D029C60` | `0x11D0ABB84` (ticks) |
| `0x11D0AC188` | `0x11E7D20AC` | `155` (`0x09B`) | `0x0100011C` | **`TSK1155`** | Core 0 | — | `0x11D0860D0` (`evm_usbif`) | `0x11D0ABB70` -> `0x11CCD3670` |
| `0x11D0AC190` | `0x11E7D15F8` | `40` (`0x028`) | `0x010000A9` | **`TSK1040`** | Core 0 | `0x11D161AA0` | `0x11CFB2A30` | `0x11D0ABB70` -> `0x11CCD3670` |
| `0x11D0AC198` | `0x11E7D1ACC` | `41` (`0x029`) | `0x010000AA` | **`TSK1041`** | Core 0 | `0x11D161AE0` | `0x11D069D60` *(shared)* | `0x11D0ABB70` -> `0x11CCD3670` |
| `0x11D0AC1A0` | `0x11E7D19F0` | `52` (`0x034`) | `0x010000B5` | **`TSK1052`** | Core 0 | `0x11D161B20` | `0x11D069D60` *(shared)* | `0x11D0ABB70` -> `0x11CCD3670` |
| `0x11D0AC1A8` | `0x11E7D1AC8` | `45` (`0x02D`) | `0x010000AE` | **`TSK1045`** | Core 0 | `0x11D161B80` | `0x11D069D60` *(shared)* | `0x11D0ABB70` -> `0x11CCD3670` |
| `0x11D0AC1B0` | `0x11E7D166C` | `11` (`0x00B`) | `0x0100008C` | **`TSK4011`** | Core 2 | `0x11D161AD0` | `0x11CFB4EA0` | `0x11D0ABB84` (ticks) |
| `0x11D0AC1B8` | `0x11E7D1350` | `13` (`0x00D`) | `0x0100008E` | **`TSK4013`** | Core 2 | — | `0x11D0898C0` | `0x11D0ABB84` (ticks) |
| `0x11D0AC1C0` | `0x11E7D16BC` | `19` (`0x013`) | `0x01000094` | **`TSK1019`** | Core 0 | `0x11D161E04` | `0x11CFE2E80` | `0x11D0ABB70` -> `0x11CCD3670` |
| `0x11D0AC1C8` | `0x11E7D15A0` | `303` (`0x12F`) | `0x010001B0` | **`TSK4303`** | Core 2 | `0x11D161AB0` | `0x11D0996C0` | `0x11D0ABB70` -> `0x11CCD3670` |

- **`0x11D0AC1D0` (`0x116B997A8`)** is a non-task global pointer following the 12 sender-task slots.
- **Note on `app_desc_ptr_table_1d162180.bin` (`0x11D162180..0x11D1621FF`):** This is the literal pool inside `s5ii_app_start_8k.bin` (`0x11D161060..0x11D16305F`), holding task-ID pointers for `tk_sta_tsk` (`TSK1021`, `TSK1022`, `TSK1005`, `TSK1060`, `TSK1061`, `TSK4302`, `TSK1040`, `TSK4303`, `TSK4304`, `TSK4011`) interleaved with app globals (`0x10F810000`, `0x10F850000`, `0x115D5A1B0`, `0x1172C1D44`, `0x116CFAA81/2`).

---

## 2. Offline Audit of `s5ii_addr_helpers_8k.dis` and `s5ii_sys_addr_16k.dis`

### 2.1 `s5ii_sys_addr_16k.dis` (`0x11DB18000..0x11DB1BFF4`) — SD/FAT MBR & Storage Layer
- **Not** display/NoC address conversion: `0x11DB18050` reads sector 0 via `0x11DB16F80`, verifies the MBR boot signature `0x55 0xAA` at `+0x1FE/+0x1FF` (`0x11DB18094..0x11DB180E8`, or `+0x22E/+0x22F`), and parses 16-byte MBR partition entries starting at `+0x1BE` (`+0x1C2` partition type, `+0x1C6` LBA start, `+0x1CA` sector count). `0x11DB181D0` formats a 1024-byte MBR/partition buffer from `0x117D23048`.

### 2.2 `s5ii_addr_helpers_8k.dis` (`0x11D40D000..0x11D40EFFF`) — `iefw` Container / `addrconv` Helper
- **`0x11D40D430(int16_t master_id, uint8_t slot)` & `0x11D40D4B0(uint16_t idx)`:** Look up entries in a **32-entry × `0x62`-byte (`98 B`) table at `0x1172D9988`** (`int16_t id` at `+0x00`, three 32-byte fields at `+0x02`, `+0x22`, `+0x42`).
- **`0x11D40D4E0(uint32_t comp_id)`:** Classifies `comp_id & 0xF000`:
  - `0x0000` -> `0`
  - `0x1000` -> `1` (or `9` if `comp_id & 0xF0000`)
  - `0x2000` -> `2` (or `10` if `comp_id & 0xF0000`)
  - `0x3000` -> `3`
  - `0x4000` -> `4`
- **`0x11D40D5B0` & `0x11D40DA44..0x11D40EFFC`:** Operate on the **`0x2D0`-byte (`720 B`) per-slot pipeline container descriptor table at `0x11786FB38`** (and companion table at `0x10FA6F6B8`), reading/updating dual-side region blocks (`+0x50`/`+0x190`, `+0x13C..+0x144` / `+0x27C..+0x284`) and sub-descriptor pointers at `+0x28` (offsets `+0x20`, `+0x530..+0x544`).
- **Display/OSD strings verified offline:**
  - `s5ii_task_names.bin +0x838/+0x870`: `iefw:[addrconv]Disp LchID specification is wrong` and `iefw:[addrconv]Disp can't access specified Comp category %d master_id %d LchID %d`.
  - `s5ii_iefw_strings.bin +0xB1E0/+0x146E8`: `gInFrame[%d][type[%d]] : hw_addr=0x%llx (CID=%d)` and `IM_RSZ_Osd_Ctrl(%d) (ContainerId=%d)`.

---

## 3. Concrete Next Read-Only Targets

- **Input (real button/dial events in `TSK4302`):** Inspect the **6 non-USB forwarding handlers** in the corrected table above (`TSK1040 -> 0x11CFB2A30`, `TSK1041/1052/1045 -> 0x11D069D60`, `TSK1019 -> 0x11CFE2E80`, `TSK4303 -> 0x11D0996C0`) plus `TSK4302`'s already-dumped inline `#0x3006`/`#0x3007` handlers at `0x11D0ABD80`/`0x11D0ABDCC` in `s5ii_tsk4302_2k.bin`.
- **Display / Framebuffer:** Because `dispcontrol.c` (`0x11CF3B030`, `0x115D59FB0..0x115D5A070`) holds only mode/clock enums, look instead at the **pipeline container descriptor table at `0x11786FB38` (`stride 0x2D0`)** (or `RSZMAIN`/`RSZOUT`/`RSZBLE` at `0x11D4AD0E0`/`0x11D4ADC40`/`0x11D4AEA60`) and/or Milbeaut DISP hardware scanout MMIO registers, using ≤256-byte read peeks.
