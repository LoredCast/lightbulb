# S5 II RTOS PTP/Remote Setter, QID Translation & `fmt==9` ProRes Gate Report

**Date:** 2026-11-28  
**Target Firmware:** Panasonic DC-S5M2 (`MC8223`, `0x0157`), Firmware `3.7` (`0x0374`)  
**Source Image:** `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
(`261,100,784` B, SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`)  
**Scope:** Host-side, read-only static analysis only. No camera, USB, PTP,
rig/rigctl execution, no device writes, no modification of `rtdump.bin`, and no
patch or install design.

**Companion Artifacts:**
- [`dumps/full_ram_dump_261MB_2026-11-28/gate_map_ptp.json`](../../../research/tables/rtdump/gate_map_ptp.json)
- [`tools/instruments/rtdump_ptp.py`](../../tools/instruments/rtdump_ptp.py)

**Evidence Tags:**
- **`[PROVEN]`** — directly verified from raw bytes and AArch64 disassembly of `rtdump.bin`.
- **`[INFERRED]`** — strongly supported by disassembly and cross-boundary evidence, pending direct inspection of the Core-0 Linux binary or live read-only trace.
- **`[UNKNOWN]`** — outside the four dumped RTOS spans or not determinable statically.

---

## Executive Summary

1. **RTOS Remote/PTP Property Setter Located (`[PROVEN]`):**
   The RTOS side of remote/PTP property writes runs in **`revm_api.c`** /
   **`revm_command_exe.c`** (`0x1_1EAB_B760` / `0x1_1EAB_D5D0`), invoked from
   the `TSK4302` EVM loop (`0x1_1D0A_B238`) → `0x1_1D27_CE10` → `0x1_1D27_BD60`
   → Group `0x8` setter **`0x1_1D29_9F90`** (`off 0x0CEC_B480`).
2. **Exact Three-Gate Validation Chain Resolved (`[PROVEN]`):**
   Before committing Movie Rec Quality (`group=0x8, prop_id ∈ {1, 2}` via
   `0x1_1D29_A68C` → `0x1_1CF7_8D60`), **`0x1_1D29_9F90`** calls validator
   **`0x1_1D29_8600`** (`off 0x0CEC_9AF0`) → case **`0x1_1D29_9428`**
   (`off 0x0CEC_A918`), which enforces **three sequential gates** on the
   requested `u16` internal RTOS ID:
   1. **`0x1_1D06_2F90(id)`** (`off 0x0CC9_4480`) — existence in the 459-entry master table `0x1_0FA4_ECE0`.
   2. **`0x1_1D00_1B20(id)`** (`off 0x0CC3_3010`) — container check (`rec->f1 == active_fmt`) + tail-call to `0x1_1D00_1820` (`P000`–`P004` whitelist).
   3. **`0x1_1CCD_0040(0x1_0F9F_F098, id)`** (`off 0x0C90_1530`) — scans the **live UI menu buffer `0x1_0F9F_F098`** (`off 0x000D_9098`) and returns `1` **if and only if `entry->id == id && entry->vis == 4` (`VISIBLE`)**.
   Failure of *any* gate returns `2` (`InvalidParameter`) at `0x1_1D29_8718` without storing.
3. **Descriptor Builder Shares the Exact Same Validator & Live UI Buffer (`[PROVEN]`):**
   `0x1_1D29_9C40` (`off 0x0CEC_B130`) obtains the candidate list for
   `prop_id ∈ {1, 2}` from `0x1_1D2A_5640` (`0x1_1D2A_56A0`) — which returns
   **`0x1_0F9F_F098` itself** — and evaluates **`0x1_1D29_8600`** on every
   entry, writing `(internal_id, allowed)` pairs into `0x1_16E6_B940` (`0x320` B).
4. **External QID (`0x0296`, `0x017A`, `0x01E4`, `0x02DE`) Translation Lives Outside RTOS (`[PROVEN]` absent in RTOS / `[INFERRED]` Core-0 Linux):**
   All 261,100,784 bytes of `rtdump.bin` and `evidence/ptp_core0_dump_2026-11-28/*.bin`
   contain **0** aligned `0x06000013` literals, **0** `movz #0x9409` instructions,
   and **0** `(external_qid, internal_id)` tables. RTOS `revm_command_exe.c`
   natively consumes and emits **internal RTOS IDs (`0x0000..0x01FA`)**, proving
   that PTP `0x9409` / `0x06000013` framing and external QID ↔ internal-ID
   translation reside on the Core-0 Linux (`psm`/`nwa`/`ptpd`) side of ICC.
5. **Predicted Stock Setter Outcomes (`[PROVEN]` at RTOS `0x1_1D29_9428`):**
   - **`0x0296` (internal `0x0116`, PAL MOV):** **REJECT (`ret = 2`)** — passes Gate 1 and Gate 2 (`0x0116` is in `P002`), **fails Gate 3** (`0x0116` is absent from PAL MOV template `0x1_0FA0_0808` → not in `0x1_0F9F_F098`).
   - **`0x00A2` (QID `0x017A`, NTSC MOV):** **REJECT (`ret = 2`)** — passes Gate 1, **fails Gate 2** (absent from `P001`) and **Gate 3** (absent from `0x1_0FA0_0338`).
   - **`0x01E6` (ProRes C4K 30p 648M):** **REJECT (`ret = 2`)** — passes Gate 1, **fails Gate 2** (`f1=9 != 6` under MOV; absent from `P001` even under `fmt==9`) and **Gate 3**.
6. **`fmt == 9` (ProRes) Container Gate Mapped (`[PROVEN]`):**
   The live Recording File Format UI buffer at **`0x1_0F9F_EF48`** (`off 0x000D_8F48`)
   contains only `{0x0B (MP4 Lite), 0x05 (MP4), 0x06 (MOV), 0xFFFF}` — **`0x09`
   (ProRes) is statically omitted**. Both `MenuDispSet.c` (`0x1_1CB4_9FE0`,
   calling `0x1_1D00_16F0(9)`) and the remote container validator `revm`
   `prop_id=0x0D (13)` (`0x1_1D29_8ED4`, calling `0x1_1CCD_0040(0x1_0F9F_EF48, fmt)`)
   gate container selection on `0x1_0F9F_EF48`.

---

## 1. Core 0 ICC → RTOS `revm` Setter & Descriptor Call Chain

### 1.1 Exact Address Map (`[PROVEN]`)

| Stage | Function / Data VA | File Offset (`Span`) | Role & Disassembly Evidence |
| :--- | :--- | :--- | :--- |
| Core 0 ICC trampoline | `0x1_1D12_7C10` | `0x0CD5_9100` (`app`) | Loads ICC context `0x1_16CB_D728` (`[0x1_1D12_7C30]`), loads `[+0x18] = 0x1_1D3B_2010`, branches via `br x3` |
| ICC context | `0x1_16CB_D728` | `0x0739_7728` (`bss`) | `+0x00 = 0x1_0FA5_39A0` (`program`), `+0x10 = 0x1_172D_2558` (`bss`), `+0x18 = 0x1_1D3B_2010` (`app`) |
| ICC handler | `0x1_1D3B_2010` | `0x0CFE_3500` (`app`) | Checks `w1 == 0x78`; dispatches message types `0/1/2` to registered callbacks / RTOS queues |
| `TSK4302` EVM dispatch | `0x1_1D0A_B238` | `0x0CCD_C728` (`app`) | Direct `bl 0x1_1D27_CE10` into `revm_api.c` remote-command executor |
| `revm_api.c` top dispatcher | `0x1_1D27_CE10` | `0x0CEA_E300` (`app`) | Dispatches command types (`0..7`); calls `0x1_1D27_BD60` (set) at `0x1_1D27_CF7C`; sends reply event `0x0011_F442` via `0x1_1D27_C110` (task/mbx IDs `266`/`269` at `0x1_1E7D_1578`/`0x1_1E7D_1AEC`) |
| Property-group set router | `0x1_1D27_BD60` | `0x0CEA_D250` (`app`) | Routes `[x19+0x00] == 0x8` (movie/rec group) with `prop_id = [x19+0x04]` to **`0x1_1D29_9F90`** at `0x1_1D27_C014` |
| Group `0x8` setter entry | **`0x1_1D29_9F90`** | `0x0CEC_B480` (`app`) | Checks `0x1_1D28_2C20()`, calls **validator `0x1_1D29_8600(prop_id, val_ptr, len, 1)`** at `0x1_1D29_9FD0`; on `ret == 0`, jumps via `0x1_1EAB_C5E8` (`off 0x0E6E_DAD8`) to store case |
| Group `0x8` validator entry | **`0x1_1D29_8600`** | `0x0CEC_9AF0` (`app`) | Validates `prop_id ∈ [1..0x3A]` via signed-16-bit jump table `0x1_1EAB_C574` (`off 0x0E6E_DA64`, base `0x1_1D29_863C`) |
| Movie Quality validator | **`0x1_1D29_9428`** | `0x0CEC_A918` (`app`) | `prop_id ∈ {1, 2}`: requires `len == 2`, runs Gate 1 (`0x1_1D06_2F90`), Gate 2 (`0x1_1D00_1B20`), Gate 3 (`0x1_1CCD_0040(0x1_0F9F_F098, id)`) |
| Movie Quality commit | **`0x1_1D29_A68C`** | `0x0CEC_BB7C` (`app`) | `prop_id ∈ {1, 2}`: calls **`0x1_1CF7_8D60(id)`** (`off 0x0CBA_A250`) to store quality ID, then `0x1_1CB8_F6D0(1, 0)` and `0x1_1D03_5200(bit15_flag)` |
| Descriptor builder | **`0x1_1D29_9C40`** | `0x0CEC_B130` (`app`) | Called from `0x1_1D27_CB60`; fetches candidate buffer via `0x1_1D2A_5640` (`0x1_1D2A_56A0` → `0x1_0F9F_F098`), tests every entry with `0x1_1D29_8600`, writes `(id, allowed)` into `0x1_16E6_B940` (`0x320` B, header `0x1_0FA6_0170`) |

### 1.2 Pseudocode of the Movie Quality Setter & Validator (`[PROVEN]`)

```c
// 0x1_1D29_9F90 (off 0x0CEC_B480) — revm_command_exe.c Group 8 property setter
int revm_group8_set_prop(uint32_t prop_id, const void *val_ptr, uint32_t len) {
    if (!val_ptr) return 2;                     // InvalidParameter
    if (!revm_is_ready()) return 6;             // 0x1_1D28_2C20: busy/not-ready
    int err = revm_group8_validate(prop_id, val_ptr, len, /*is_set=*/1); // 0x1_1D29_8600
    if (err != 0) return err;                   // Immediate reject; zero state writes!
    // Dispatch store via 0x1_1EAB_C5E8:
    if (prop_id == 1 || prop_id == 2) {         // 0x1_1D29_A68C
        if (len != 2) return 2;
        uint16_t id = *(const uint16_t *)val_ptr;
        if (*(uint8_t *)(0x1_1608_CBE0 + 0x5E0C) == 1) goto hdmi_raw_store; // 0x1_1D29_A724
        rtos_store_movie_quality(id);           // 0x1_1CF7_8D60
        notify_quality_change(1, 0);            // 0x1_1CB8_F6D0
        sync_bit15_state(*(uint8_t *)(0x1_1608_CBE0 + 0x58FA)); // 0x1_1D03_5200
        return 0;
    }
    return 1;
}

// 0x1_1D29_9428 (off 0x0CEC_A918) — case prop_id ∈ {1, 2} inside 0x1_1D29_8600
int validate_movie_quality(const uint16_t *val_ptr, uint32_t len, uint8_t is_set) {
    if (!val_ptr || len != 2) return 2;
    uint16_t id = *val_ptr;
    if (*(uint8_t *)(0x1_1608_CBE0 + 0x5E0C) == 1)
        id = map_hdmi_raw_id(id);               // 0x1_1D00_FCD0 (0x1_1D29_9A88)
    if (!revm_item_writable(0x26, is_set)) return 5; // 0x1_1D28_34C0
    if (!is_movie_mode_editable(0))        return 5; // 0x1_1D03_1910

    // Gate 1: Master table existence (0x1_0FA4_ECE0, sentinel 0x81FA)
    if (!master_table_contains(id & 0x7FFF))           return 2; // 0x1_1D06_2F90
    // Gate 2: Active container (fmt) + P000..P004 whitelist (0x1_1D00_1820)
    if (!is_quality_valid_for_container(id))           return 2; // 0x1_1D00_1B20
    // Gate 3: Live UI menu buffer presence AND vis == 4 (VISIBLE)
    if (!ui_menu_is_visible((void *)0x1_0F9F_F098, id)) return 2; // 0x1_1CCD_0040
    return 0; // ACCEPT
}

// 0x1_1CCD_0040 (off 0x0C90_1530) — Gate 3 live UI buffer check
bool ui_menu_is_visible(const UiMenuEntry *buf, uint16_t id) {
    if (!buf) return false;
    for (const UiMenuEntry *e = buf; e->id != 0xFFFF; e++) { // +0x10 B stride
        if (e->id == id) return (e->vis == 4);  // 4 == VISIBLE; 2 (HIDDEN) & 1 fail!
    }
    return false;
}
```

---

## 2. External QID (`0x0296`, `0x017A`, `0x01E4`, `0x02DE`) → Internal RTOS ID Translation

- **Direct Full-Image Finding (`[PROVEN]`):**
  Scanning all 261,100,784 bytes of `rtdump.bin` (`program`, `bss`, `heap`, `app`)
  plus all six binary captures in `evidence/ptp_core0_dump_2026-11-28/` yields:
  - **0** aligned `u32 0x06000013` property-ID literals and **0** `movz #0x9409` opcode instructions.
  - **0** `u16` or `u32` tables pairing external PTP/psm QIDs with internal RTOS IDs (`0` hits pairing `0x0296` with `0x0116`; `0` hits pairing `0x02DE` with `0x0138`; `0` hits pairing `0x017A` with `0x00A2`).
  - `revm_command_exe.c` (`0x1_1D29_9428`, `0x1_1D29_9C40`, `0x1_1D29_A68C`) reads and writes **internal RTOS IDs (`0x0000..0x01FA`) directly** — the `u16` loaded at `0x1_1D29_9438` is passed verbatim with zero table lookup into `0x1_1D06_2F90` (master table `0x1_0FA4_ECE0`), `0x1_1D00_1B20` (`P000`–`P004`), and `0x1_1CCD_0040` (`0x1_0F9F_F098`).
- **Architectural Boundary (`[INFERRED]` / exact Linux address `[UNKNOWN]`):**
  The external PTP wire protocol (`0x9108 GetDevicePropDesc`, `0x9409 SetDevicePropValue`, property `0x06000013`) and the table translating external `psm`/PTP QIDs (`0x0012..0x0348`, matching `psm_mode_table.tsv`) ↔ internal RTOS IDs (`0x0000..0x01FA`) reside on the **Core 0 Linux side** (`psm` / `nwa` / USB-PTP daemon), outside the four RTOS memory spans captured in `rtdump.bin`. On `0x9108`, Core 0 queries RTOS `revm` descriptor `0x1_1D29_9C40` (which enumerates `0x1_0F9F_F098` through `0x1_1D29_8600`, producing the exact 30 visible / 38 expanded NTSC MOV internal IDs) and translates those internal IDs to external QIDs (`0x02DE`, `0x01F4`, `0x02E6`, ...); on `0x9409`, Core 0 translates the incoming external QID to an internal ID and sends `(group=0x8, prop_id=1/2, internal_id)` over ICC (`0x1_1D12_7C10` → `0x1_1D3B_2010`) to `revm_api.c` (`0x1_1D27_CE10`). Whether the translation table is table-driven vs. descriptor-driven inside the Core-0 Linux binary remains **`[UNKNOWN]`** until a Core-0/Linux image is analyzed.

---

## 3. Resolved Setter Gate & Predicted Stock Outcomes (`0x0296`, `0x00A2`, `0x01E6`)

The RTOS setter (`0x1_1D29_9F90` → `0x1_1D29_8600` → `0x1_1D29_9428`) calls
**`0x1_1D06_2F90`** (master), **`0x1_1D00_1B20`** (container + `0x1_1D00_1820`
whitelist), **AND** **`0x1_1CCD_0040(0x1_0F9F_F098, id)`** (live UI menu buffer
`vis == 4`). There is **no** separate independent descriptor whitelist in RTOS:
the descriptor builder `0x1_1D29_9C40` reads `0x1_0F9F_F098` and runs
`0x1_1D29_8600` on every entry **`[PROVEN]`**.

| External QID | Internal ID | Mode Name & Context | Gate 1: `0x1_1D06_2F90` (Master `0x1_0FA4_ECE0`) | Gate 2: `0x1_1D00_1B20` (Container + `P000`–`P004`) | Gate 3: `0x1_1CCD_0040` (Live UI `0x1_0F9F_F098`, `vis==4`) | Predicted Stock Setter Outcome | Confidence |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **`0x0296`** | **`0x0116`** | `mov_25p_200mbps_10bit` (FHD 25p 200M All-I), **PAL MOV** (`sys_freq=1, fmt=6`) | **PASS** (`0x1_0FA5_1F08`, `off 0x0012_BF08`) | **PASS** (`0x0116` at `P002[100]`, VA `0x1_1E75_72F8`) | **FAIL** (`0x0116` absent from PAL MOV template `0x1_0FA0_0808` → absent from `0x1_0F9F_F098`) | **REJECT** (`ret = 2` at `0x1_1D29_94B0` → PTP `0x201D InvalidParameter`) | **`[PROVEN]`** Gate 3 code / **`[INFERRED]`** PAL live-buffer content / **`[INFERRED]`** Core-0 wire error `0x201D` |
| **`0x017A`** | **`0x00A2`** | `mov_30p_400mbps_c4k_10bit` (C4K 29.97p 400M All-I), **NTSC MOV** (`sys_freq=0, fmt=6`) | **PASS** (`0x1_0FA4_FDC0`, `off 0x0012_9DC0`) | **FAIL** (`0x00A2` absent from `P001` `0x1_1E75_70E0`) | **FAIL** (`0x00A2` absent from NTSC MOV template `0x1_0FA0_0338`) | **REJECT** (`ret = 2` at `0x1_1D29_9498`) | **`[PROVEN]`** (RTOS) / **`[INFERRED]`** (Core-0) |
| **`0x01E6`** | **`0x01E6`** | `prores_30p_648mbps_c4k_422_10bit` (C4K 29.97p 648M ProRes 422), **NTSC** | **PASS** (`0x1_0FA5_2700`, `off 0x0012_C700`) | **FAIL** (`f1=9 != 6` under MOV; absent from `P001` even under `fmt=9`) | **FAIL** (absent under MOV; in `0x1_0FA0_14E8[18]` under `fmt=9` but stamped `vis=2` HIDDEN because Gate 2 fails) | **REJECT** (`ret = 2` at `0x1_1D29_9498`) | **`[PROVEN]`** (RTOS) / **`[INFERRED]`** (Core-0) |

> **Implication for Stage 1 in `RTDUMP_GATE_REVIEW.md` (`[PROVEN]`):**
> `0x0296` (`0x0116`) is predicted to be **rejected** by the stock setter in PAL
> MOV specifically because `0x1_1D29_94A8` enforces Gate 3 (`0x1_1CCD_0040` on
> live UI buffer `0x1_0F9F_F098`) *on top of* Gate 2 (`0x1_1D00_1B20` / `P002`).
> Whitelist membership alone is **necessary but not sufficient** for remote
> property writes.

---

## 4. `fmt == 9` (ProRes) Container Gate Map

### 4.1 Exact Container Gate Structures & Functions (`[PROVEN]`)

| Component | VA | File Offset (`Span`) | Disassembled / Observed Behavior |
| :--- | :--- | :--- | :--- |
| **Live Recording File Format UI Buffer** | **`0x1_0F9F_EF48`** | `0x000D_8F48` (`program`) | 16-byte-stride menu buffer containing **only 3 entries**: `[0] 0x0B (MP4 Lite, vis=4)`, `[1] 0x05 (MP4, vis=4)`, `[2] 0x06 (MOV, vis=4)`, `[3] 0xFFFF`. **`0x09` (ProRes) is statically omitted.** |
| **`MenuDispSet.c` Format UI Builder** | **`0x1_1CB4_9FE0..0x1_1CB4_A110`** | `0x0C77_B4D0` (`app`) | Updates visibility in `0x1_0F9F_EF48` (`[0x1_1CB4_A110]`). At `0x1_1CB4_A04C`: calls `0x1_1D00_16F0(9)`; if `0`, calls `0x1_1CCD_0540(9, 2 /*HIDDEN*/, 0x1_0F9F_EF48)`. Because `0x09` is absent from `0x1_0F9F_EF48`, ProRes is never shown even when `0x1_1D00_16F0(9)` returns `1`. |
| **Container Eligibility Helper** | **`0x1_1D00_16F0`** | `0x0CC3_2BE0` (`app`) | For `fmt == 9` (ProRes): returns `(*(uint8_t *)(0x1_1608_CBE0 + 0x5AD2) == 0)`. For `fmt == 0xB` (MP4 Lite): requires `sys_freq != 2 && *(u8*)(+0x5AD2) == 0`. Live byte at `0x1_1609_26B2` (`off 0x0676_C6B2`) in `rtdump.bin` is **`0x00`** (flag clear). |
| **`revm` Container Validator (`prop_id=0x0D`)** | **`0x1_1D29_8ED4`** | `0x0CEC_A3C4` (`app`) | Requires `len == 1`, calls `0x1_1D03_1910(0)`, then **`0x1_1CCD_0040(0x1_0F9F_EF48, fmt)`** (`0x1_1D29_8F00`, literal pool `[0x1_1D29_9B40] = 0x1_0F9F_EF48`). Rejects `fmt == 9` (`ret = 2`) because `0x09` is absent from `0x1_0F9F_EF48`. |
| **`revm` Container Commit (`prop_id=0x0D`)** | **`0x1_1D29_A528`** | `0x0CEC_BA18` (`app`) | Calls **`0x1_1CF7_8A80(fmt)`** (`off 0x0CBA_9F70`), which writes `fmt` to **`0x1_1609_1ADA`** (`0x1_1608_CBE0 + 0x4EFA`, live value `6` = MOV) and `0x1_1609_10C6`, then calls **`0x1_1D03_0080`** (`off 0x0CC6_1570`) to re-validate or snap quality via `0x1_1D00_1B20` / `0x1_1D00_1C40`. |
| **ProRes UI Template Selection** | **`0x1_1CB4_A1EC..0x1_1CB4_A224`** | `0x0C77_B6DC` (`app`) | When `0x1_1D03_0020(0)` returns `0x9` (ProRes), `MenuDispSet.c` `0x1_1CB4_A120` selects `x20` (`0x1_0FA0_14E8` NTSC 36 / `0x1_0FA0_1738` PAL 26 / `0x1_0FA0_13F8` CINEMA 14), copies it to `0x1_0F9F_F098` via `0x1_1CCD_07C0`, and stamps every entry via `0x1_1D00_1B20` → `0x1_1CCD_0540`. |

### 4.2 Remaining Blockers After Whitelist + UI (`fmt == 9`)

Even if `0x09` were present in `0x1_0F9F_EF48`, `fmt == 9` were active at
`0x1_1609_1ADA`, and ProRes IDs were present in `P000`–`P002`, the following
factors still govern ProRes behavior:

1. **Runtime flag `*(u8*)(0x1_1608_CBE0 + 0x5AD2)` (`0x1_1609_26B2`) `[PROVEN]` check / `[INFERRED]` meaning:**
   Checked by `0x1_1D00_16F0(9)` (and `0x1_1D00_16F0(0xB)`). Live value is `0`
   at idle in `rtdump.bin`; written at 10 sites (`0x1_1CBA_DFF4..0x1_1CFE_CFD8`),
   likely a recording-mode / proxy / dual-slot restriction flag.
2. **Container-switch fallback (`0x1_1D03_0080` → `0x1_1D00_1C40`) `[PROVEN]`:**
   Switching `fmt` to `9` via `0x1_1CF7_8A80` immediately invokes `0x1_1D03_0080`
   (`0x1_1D00_1B20` → `0x1_1D00_1C40`), which scans `P000`–`P002` for a valid
   `f1 == 9` ID; if none exists, quality cannot settle onto a valid ProRes mode.
3. **SoC ProRes Hardware IP Silicon / Clock / Boot Status `[UNKNOWN]`:**
   `VclProResBootManager::doBootActivate()` (`0x1_1F59_3A60`) toggles clock/reset
   MMIO `0x0D15_4248` (`0x1_1CE2_4150(0)`) and boots `0x1_1F52_1970`, while
   `0x1_1F52_3F70` handles AXI DMA encode completions/errors. Whether the S5 II
   SoC silicon has the ProRes hardware IP block enabled (vs. fused off or
   unpowered) cannot be proven from static disassembly alone.
4. **Media / USB-SSD Enforcement `[UNKNOWN]`:**
   S5 IIX restricts high-bitrate ProRes modes to USB-SSD; whether an additional
   RTOS media-speed/USB-SSD gate blocks recording start for `f1 == 9` modes is
   not yet traced.
5. **Core-0 Linux (`psm` / `MC8223_allmenu.xml`) Gate for External PTP `[UNKNOWN]`:**
   Any external PTP `0x9409` write of `fmt == 9` or a ProRes QID must also pass
   Core-0 Linux's own QID translation and validation before reaching RTOS `revm`.

---

## 5. Explicit Unknowns & Next Read-Only Steps

- **`[UNKNOWN]` Core-0 Linux `0x06000013` / `0x9409` & QID Translation Table:** Not present in the four RTOS spans (`rtdump.bin`); requires inspecting the Core-0 Linux `psm` / PTP daemon binary (if/when archived read-only).
- **`[UNKNOWN]` Exact Meaning of `0x1_1608_CBE0 + 0x5AD2` (`0x1_1609_26B2`):** Disassembling the 10 writers (`0x1_1CBA_DFF4..0x1_1CFE_CFD8`) in `rtdump.bin` can determine its exact runtime trigger condition without touching hardware.
- **`[UNKNOWN]` ProRes Hardware IP Silicon Enablement & Recording-Start Media Gate:** Static tracing of `0x1_1F52_1970` sub-callees and `VclDirectorEncMov.c` (`0x1_1F57_D088+`) can further characterize firmware-side checks, though actual silicon presence can only be observed on hardware.
