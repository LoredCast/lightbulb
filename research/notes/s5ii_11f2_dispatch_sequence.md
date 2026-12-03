# S5 II `0x0011F2xx` OSAL Dispatch Sequence

Read-only architectural documentation of the `0x0011F202..0x0011F214` OSAL IPC dispatch path, from the generic queue poster (`0x1_1CB6_5510`) through the Core 2 receiver (`TSK4302`) and the `evm_usbif` receive-side router (`0x1_1D08_60D0`), plus disambiguation of `TSK4267`.

**Source dumps verified:** `s5ii_p1_11cb65510_200.bin` (`0x1_1CB6_5510`), `s5ii_async_dispatch_12k.bin` (`0x1_1D08_6000`), `s5ii_tsk4302_2k.bin` (`0x1_1D0A_B800`), `s5ii_tsk4302_stack.bin`, `s5ii_tsk4267_2k.bin` (`0x1_1D1E_A8D0`), `s5ii_tsk4267_stack.bin`, `s5ii_app_taskids.bin` (`0x1_1E7D_12C0`), `s5ii_app_start_8k.bin` (`0x1_1D16_1060`), `s5ii_osal_tasks.bin` (`0x1_0FAC_8FB8`), and `s5ii_osal_names.bin` (`0x1_0FAB_D7C0`).

---

## 1. End-to-End Dispatch Sequence Diagram

```mermaid
sequenceDiagram
    participant TSK1155 as TSK1155 (Core 0, ID 155)<br/>0x1_1FD0_1A20 / evm_usbif Stage B
    participant POST as 0x1_1CB6_5510<br/>OSAL Event Poster
    participant MPF1 as MPF001 (ID 1)<br/>[0x1_1E7D_188C]
    participant DTQ266 as DTQ266 (ID 266 / 0x10A)<br/>[0x1_1E7D_1578]
    participant TSK4302 as TSK4302 (Core 2, ID 302)<br/>0x1_1D0A_B800
    participant USBIF as 0x1_1D08_60D0<br/>evm_usbif RX Switch
    participant H0 as 0x1_1D08_57D0<br/>event_type=0 Handler
    participant FWD as 0x1_1CCD_3670<br/>Event Forwarder

    Note over TSK1155: 0x1_1FCE_1020(cmd_idx, payload)<br/>-> 0x1_1D08_6120 (jtbl 0x1_1E75_9698)
    TSK1155->>POST: bl 0x1_1CB6_5510 @ 0x1_1D08_6198<br/>(w0=266, w1=151, w2=155, w3=0, w4=0x11F2xx, x5=param, w7=-1)
    POST->>MPF1: 0x1_1CA3_6DDC(mpf=1, &msg_ptr, timeout)
    MPF1-->>POST: msg_ptr (28-byte envelope populated)
    POST->>DTQ266: 0x1_1CA3_650C(dtq=266, msg_ptr, timeout)
    Note over POST,MPF1: On send error: 0x1_1CA3_6764(mpf=1, msg_ptr)
    POST-->>TSK1155: status (0=OK, -1=err, -2=timeout/full)

    TSK4302->>DTQ266: bl 0x1_1CB6_5700(dtq=266, sp+0xa0, timeout)<br/>@ 0x1_1D0A_B9E8 / 0x1_1D0A_BC30
    DTQ266-->>TSK4302: 28-byte msg copied to [sp+0xa0..0xbb]
    Note over TSK4302: Check [sp+0xa8] vs 0x11F003 @ 0x1_1D0A_B9FC<br/>Pre-filter 0x1_1D0A_ACC0 @ 0x1_1D0A_BA10<br/>Switch on w28 = msg+0x04 (155 = TSK1155) @ 0x1_1D0A_BA58
    TSK4302->>USBIF: bl 0x1_1D08_60D0(x0=sp+0xa0) @ 0x1_1D0A_BD1C
    Note over USBIF: Switch on msg+0x18 (event_type)<br/>0 -> b 0x1_1D08_57D0 @ 0x1_1D08_6108<br/>1 -> b 0x1_1D08_5FE0 @ 0x1_1D08_6104
    USBIF->>H0: tail branch b 0x1_1D08_57D0 (all 0x11F2xx)
    H0-->>TSK4302: w0 = mapped event code (0 if consumed)
    opt w3 (returned w0) != 0
        TSK4302->>FWD: bl 0x1_1CCD_3670(w0=w3, x1=msg.param, x2=0)<br/>@ 0x1_1D0A_BB80
    end
```

---

## 2. Verified Handle Base Alignment (`s5ii_app_taskids.bin` @ `0x1_1E7D_12C0`)

Cross-referencing the 68 `tk_sta_tsk` (`0x1_1CA3_6FC4`) task-handle literals in `s5ii_app_start_8k.bin` (`0x1_1D16_1060`) against `s5ii_osal_names.bin` (`0x1_0FAB_D7C0`) and `s5ii_app_taskids.bin` establishes the exact base VA of `s5ii_app_taskids.bin` as **`0x1_1E7D_12C0`** (44/44 uniquely matched `TSK` entries with 0 non-`TSK` mismatches).

This alignment also matches the live register state captured in `s5ii_tsk4302_stack.bin` (`w20 = 0x10A = 266 = DTQ266`) and disambiguates **`TSK4302`** from **`TSK4267`**:

| Global VA | Value | OSAL Object (`s5ii_osal_names.bin`) | Role in Dispatch |
| :--- | :---: | :--- | :--- |
| `0x1_1E7D_1578` | `266` (`0x10A`) | `DTQ266` (`0x1_0FAB_E430`) | Stage B send target (`w0` to `0x1_1CB6_5510`) and `TSK4302` receive queue (`w20` on live stack) |
| `0x1_1E7D_157C` | `302` (`0x12E`) | `TSK4302` (`0x1_0FAB_E438`) | Core 2 main event dispatcher task (`0x1_1D0A_B800`, T-Kernel TID `0x0100_01AF`) |
| `0x1_1E7D_188C` | `1` (`0x001`) | `MPF001` | Fixed-size memory pool backing 28-byte envelopes inside `0x1_1CB6_5510` |
| `0x1_1E7D_2084` | `151` (`0x097`) | `DTQ151` (`0x1_0FAC_04A0`) | Stage B `w1` (`msg+0x00` source/reply queue ID, belonging to `TSK1155`) |
| `0x1_1E7D_2088` | `44` (`0x02C`) | `MPF044` (`0x1_0FAC_04B0`) | 552-byte `"USBMNT"` payload pool used by `0x1_1FCE_EF20` and `0x1_1FCF_38A0` |
| `0x1_1E7D_20A4` | `152` (`0x098`) | `DTQ152` (`0x1_0FAC_04E8`) | `TSK1156` input queue |
| `0x1_1E7D_20A8` | `156` (`0x09C`) | `TSK1156` (`0x1_0FAC_04F0`) | Core 0 USB Mode 4 RX task (`0x1_1FD0_1980`, T-Kernel TID `0x0100_011D`) |
| `0x1_1E7D_20AC` | `155` (`0x09B`) | `TSK1155` (`0x1_0FAC_04F8`) | Stage B `w2` (`msg+0x04` sender task ID; Core 0 USB Mode 4 task `0x1_1FD0_1A20`, T-Kernel TID `0x0100_011C`) |
| `0x1_1E7D_172C` | `4` (`0x004`) | `DTQ004` | `TSK4267` queue handle (`w20` at `0x1_1D1E_A8E8`) |
| `0x1_1E7D_1914` | `169` (`0x0A9`) | `FLG169` (`0x1_0FAB_ED40`) | `TSK4267` event flag handle (`w21` at `0x1_1D1E_A904`) |
| `0x1_1E7D_1918` | `168` (`0x0A8`) | `FLG168` (`0x1_0FAB_ED48`) | `TSK4267` event flag handle (`w23` at `0x1_1D1E_A8F8`) |
| `0x1_1E7D_191C` | `267` (`0x10B`) | `TSK4267` (`0x1_0FAB_ED50`) | Core 2 stage-synchronization task (`0x1_1D1E_A8D0`, T-Kernel TID `0x0100_018C`) — **not** on the `DTQ266`/`0x11F2xx` path |

---

## 3. Send Side: `0x1_1D08_6120` -> `0x1_1CB6_5510`

### 3.1 Stage B Event Switch (`0x1_1D08_6120`)

- **Entry:** `0x1_1D08_6120(uint32_t cmd_idx, void *payload)` (`evm_usbif.c`, literal `0x1_1E75_9730`).
- **Bounds & jump table:** validates `cmd_idx <= 0x33` (52 entries, `0..51`) at `0x1_1D08_6124`, loads signed `int16_t` offset from `0x1_1E75_9698` (`0x1_1D08_6150`), computes `0x1_1D08_6160 + (off << 2)`, and branches at `0x1_1D08_615C`.
- **Common send tail (`0x1_1D08_6174..0x1_1D08_6198`):**
  - `w0 = *(uint32_t *)0x1_1E7D_1578` -> `266` (`DTQ266`)
  - `w1 = *(uint32_t *)0x1_1E7D_2084` -> `151` (`DTQ151`, sender queue)
  - `w2 = *(uint32_t *)0x1_1E7D_20AC` -> `155` (`TSK1155`, sender task ID)
  - `w3 = 0` (`event_type = 0` for all 19 `0x0011F202..0x0011F214` events; `w3 = 1` for `0x1000`, `0x1003`, `0x10AB`, `0x10AC`)
  - `w4 = event_id` (`0x0011F202..0x0011F214`)
  - `x5 = param` (`x1`, except `0x0011F203` at `0x1_1D08_647C` which copies 4 bytes via `0x1_1CA3_7044` and loads `w5`)
  - `w6 = 0`, `w7 = -1` (`0xFFFFFFFF`, infinite wait)
  - Calls `bl 0x1_1CB6_5510` at `0x1_1D08_6198`.

### 3.2 Generic OSAL Queue Poster (`0x1_1CB6_5510`)

Verified from `s5ii_p1_11cb65510_200.dis` (`0x1_1CB6_5510..0x1_1CB6_5654`):

1. **Save arguments & load pool ID (`0x1_1CB6_5520..0x1_1CB6_5540`):** saves `w0` (`dst_dtq`) -> `w21`, `w1` (`src_dtq`) -> `w26`, `w2` (`src_tsk`) -> `w25`, `w3 & 0xFF` (`event_type`) -> `w24`, `w4` (`event_id`) -> `w23`, `x5` (`param`) -> `x22`; loads `w20 = *(uint32_t *)0x1_1E7D_188C` (`1` = `MPF001`).
2. **Timeout normalization (`0x1_1CB6_5548..0x1_1CB6_5584`, `0x1_1CB6_5608..0x1_1CB6_5610`):**
   - `w7 == 0` -> `timeout = 0` (poll)
   - `w7 == -1` -> `timeout = -1` (wait forever; used by Stage B)
   - Otherwise -> rounds up to 10-unit ticks: `((w7 / 10) + 1) * 10`.
3. **Envelope allocation (`0x1_1CB6_5588..0x1_1CB6_559C`):** calls `0x1_1CA3_6DDC(w0=MPF001, x1=sp+0x58, w2=timeout)` (`osal_tget_mpf`).
   - Returns `-2` if `ret == -0x320000` (`0xFFCE0000`, timeout/pool full, `0x1_1CB6_561C`); `-1` on other non-zero error (`0x1_1CB6_5614`).
4. **Envelope write (`0x1_1CB6_55A8..0x1_1CB6_55C8`):** populates `[msg+0x00] = w26` (`src_dtq`), `[msg+0x04] = w25` (`src_tsk`), `[msg+0x08] = w23` (`event_id`), `[msg+0x10] = x22` (`param`), `[msg+0x18] = w24` (`event_type`).
5. **Queue send (`0x1_1CB6_55CC..0x1_1CB6_55EC`):** calls `0x1_1CA3_650C(w0=dst_dtq, x1=msg_ptr, w2=timeout)` (`osal_tsnd_dtq`).
   - On success (`ret == 0`), returns `0`.
   - On failure (`0x1_1CB6_5624` or `0x1_1CB6_5638`), releases the envelope via `0x1_1CA3_6764(w0=MPF001, x1=msg_ptr)` (`osal_rel_mpf`) and returns `-2` (if `-0x320000`) or `-1`.
6. **Adjacent raw-pointer send helper (`0x1_1CB6_5660..0x1_1CB6_56FC`):** checks ISR context via `0x1_1CA3_71B4`; uses `0x1_1CA3_650C` (`tsnd_dtq`) in task context or `0x1_1CA3_6A8C` (`isnd_dtq`) in ISR context.
7. **Adjacent receive entry (`0x1_1CB6_5700`):** starts immediately after `0x1_1CB6_56FC` (only its first 4 instructions `0x1_1CB6_5700..0x1_1CB6_570C` are inside the 512-byte `0x1_1CB6_5510` dump; `s5ii_tsk4302_stack.bin` shows active frame PC `0x1_1CB6_5750` while blocked receiving).

---

## 4. Receive Side: `TSK4302` (`0x1_1D0A_B800`) & `TSK4267` (`0x1_1D1E_A8D0`)

### 4.1 `TSK4302` Main Event Loop (`0x1_1D0A_B800`, Core 2)

1. **Queue handle load (`0x1_1D0A_B9C0..0x1_1D0A_B9D8`):** loads `w20 = *(*(uint32_t **)0x1_1D0A_C160)` (`0x10A = 266 = DTQ266`, verified from `s5ii_tsk4302_stack.bin` offsets `+0x1F8`, `+0x248`, `+0x2A8`, `+0x2B8`).
2. **Blocking receive (`0x1_1D0A_B9E8` initial, `0x1_1D0A_BC30` loop):** calls `0x1_1CB6_5700(w0=DTQ266, x1=sp+0xa0, w2=timeout)`.
   - On timeout/error (`w0 >= -2` unsigned, `cmn w0, #2; b.hs 0x1_1D0A_BC3C`), synthesizes a timeout message at `[sp+0xa0..0xbb]` with `event_id = 0x0011F004` (`w25`).
3. **Trace hook & pre-filter (`0x1_1D0A_B9F8..0x1_1D0A_BA18`):**
   - If `msg.event_id != 0x0011F003` (`w21`), logs/traces via `0x1_1D0A_BC54..0x1_1D0A_BC8C` (`bl 0x1_1D11_B870`) before continuing at `0x1_1D0A_BA04`.
   - Loads `w28 = [sp+0xa4]` (`src_tsk`) and `x19 = [sp+0xb0]` (`param`).
   - Calls pre-filter `0x1_1D0A_ACC0(x0 = sp+0xa0)` (`0x1_1D0A_BA10`); if non-zero, skips sender dispatch (`b.ne 0x1_1D0A_BB84`).
4. **Sender-task (`w28`) switch chain (`0x1_1D0A_BA1C..0x1_1D0A_BB14`):** compares `w28` sequentially against 12 literal-pool task ID pointers (`0x1_1D0A_C170..0x1_1D0A_C1C8`) and 2 immediate constants (`0x3006`, `0x3007`):

| Compare VA | Sender ID Source | Branch VA | Handler Entry Point | Post-Return Path |
| :--- | :--- | :--- | :--- | :--- |
| `0x1_1D0A_BA24` | `*[0x1_1D0A_C170]` | `0x1_1D0A_BCF4` | `0x1_1CF7_97E0(msg)` | `0x1_1D0A_BB84` (tick loop) |
| `0x1_1D0A_BA34` | `*[0x1_1D0A_C178]` | `0x1_1D0A_BD00` | `0x1_1D02_9F50(msg)` | `0x1_1D0A_BB84` (tick loop) |
| `0x1_1D0A_BA44` | `*[0x1_1D0A_C180]` | `0x1_1D0A_BD0C` | `0x1_1D02_9C60(msg)` | `0x1_1D0A_BB84` (tick loop) |
| **`0x1_1D0A_BA58`** | **`*[0x1_1D0A_C188]` (`TSK1155` = 155)** | **`0x1_1D0A_BD18`** | **`0x1_1D08_60D0(msg)` (`evm_usbif`)** | **`0x1_1D0A_BB70` -> `0x1_1CCD_3670(w3, x19, 0)`** |
| `0x1_1D0A_BA6C` | `*[0x1_1D0A_C190]` | `0x1_1D0A_BD2C` | `0x1_1CFB_2A30(msg)` | `0x1_1D0A_BB70` -> `0x1_1CCD_3670(w3, x19, 0)` |
| `0x1_1D0A_BA80`/`94`/`A8` | `*[0x1_1D0A_C198..C1A8]` (3 IDs) | `0x1_1D0A_BCE0` | `0x1_1D06_9D60(msg)` | `0x1_1D0A_BB70` -> `0x1_1CCD_3670(w3, x19, 0)` |
| `0x1_1D0A_BABC` | `*[0x1_1D0A_C1B0]` | `0x1_1D0A_BD40` | `0x1_1CFB_4EA0(msg)` | `0x1_1D0A_BB84` (tick loop) |
| `0x1_1D0A_BAD0` | `*[0x1_1D0A_C1B8]` | `0x1_1D0A_BD4C` | `0x1_1D08_98C0(msg)` | `0x1_1D0A_BB84` (tick loop) |
| `0x1_1D0A_BAE4` | `*[0x1_1D0A_C1C0]` | `0x1_1D0A_BD58` | `0x1_1CFE_2E80(msg)` | `0x1_1D0A_BB70` -> `0x1_1CCD_3670(w3, x19, 0)` |
| `0x1_1D0A_BAF8` | `*[0x1_1D0A_C1C8]` | `0x1_1D0A_BD6C` | `0x1_1D09_96C0(msg)` | `0x1_1D0A_BB70` -> `0x1_1CCD_3670(w3, x19, 0)` |
| `0x1_1D0A_BB04` | `#0x3006` | `0x1_1D0A_BD80` | Inline (`0x1_1D08_8AB0`, `0x1_1CDC_90C0`, ...) | `0x1_1D0A_BB84` or `0x1_1D0A_BB70` |
| `0x1_1D0A_BB10` | `#0x3007` | `0x1_1D0A_BDCC` | Inline (`0x1_1D08_8AB0`, ...) | `0x1_1D0A_BB74` -> `0x1_1CCD_3670` |
| Fallthrough | Unmatched `w28` | `0x1_1D0A_BB18` | `0x11F421..0x11F42E` -> `0x1_1CF8_BE50`; `0x11F42F` -> `0x1_1CFB_90E0`; `0x11F443` -> `0x1_1CFD_3910` | `0x1_1D0A_BB70` -> `0x1_1CCD_3670` |

### 4.2 `evm_usbif` Receive-Side Event-Type Switch (`0x1_1D08_60D0`)

Verified from `s5ii_async_dispatch_12k.dis` (`0x1_1D08_60D0..0x1_1D08_6114`):

- **`0x1_1D08_60D0`:** reads `w1 = *(uint32_t *)(msg + 0x18)` (`event_type`):
  - **`event_type == 0`** (`cbz w1, 0x1_1D08_6108`): tail-branches to **`0x1_1D08_57D0`** — the handler entry point for **all 19 `0x0011F202..0x0011F214` events** (as well as the `0x101F..0x1035` `event_type == 0` events from Stage B).
    - *Dump boundary note:* `0x1_1D08_57D0` lies `0x830` bytes below `s5ii_async_dispatch_12k.bin`'s base address (`0x1_1D08_6000`), so individual per-`0x11F2xx` case targets inside `0x1_1D08_57D0` are outside the currently dumped windows.
  - **`event_type == 1`** (`cmp w1, #1; b.eq 0x1_1D08_6104`): tail-branches to **`0x1_1D08_5FE0`** (whose tail at `0x1_1D08_6000..0x1_1D08_60C0` handles `0x1000`, `0x1003..0x1005`, `0x10AB`, `0x10AF` and returns mapped codes `0x0F01_0001` / `0x0F01_0002` or the event ID).
  - **Other `event_type`:** logs error via `0x1_1D3B_3A20(0, file=0x1_1E75_9680, line=167)` and returns `0`.
- **Return handling in `TSK4302` (`0x1_1D0A_BD20..0x1_1D0A_BD28`, `0x1_1D0A_BB70..0x1_1D0A_BB80`):** if `0x1_1D08_60D0` returns a non-zero `w0` (`w3`), `TSK4302` dispatches `0x1_1CCD_3670(w0=w3, x1=msg.param, x2=0)` before running its post-event tick sequence (`0x1_1D0A_BB84..0x1_1D0A_BC20`) and returning to `0x1_1CB6_5700(DTQ266, ...)` at `0x1_1D0A_BC30`.

### 4.3 `TSK4267` (`0x1_1D1E_A8D0`, Core 2 — Disambiguation)

Verified from `s5ii_tsk4267_2k.bin` (`0x1_1D1E_A8D0`) and `s5ii_tsk4267_stack.bin` (live PC `0x1_1D1E_A91C`):

- `TSK4267` (`ID 267`, T-Kernel TID `0x0100_018C`) does **not** read `DTQ266` and does **not** dispatch `0x0011F2xx` events.
- Its main loop reads `DTQ004` (`*[0x1_1E7D_172C] = 4`) via `0x1_1CA3_70A4` / `0x1_1CA3_7364`, checks stage counter `*[0x1_16D2_BDF8]` (`0..4`), and synchronizes via `FLG168` (`*[0x1_1E7D_1918] = 168`, `0x1_1CA3_6B6C`) and `FLG169` (`*[0x1_1E7D_1914] = 169`, `0x1_1D1E_A310`), invoking `0x1_1D1E_5950(stage)` and `0x1_1CA3_7424`.

---

## 5. Task, Queue, Pool, and Switch Summary Table

| Component | OSAL Name / ID | T-Kernel TID | Core | Entry / Switch VA | Associated OSAL Objects | Role in `0x0011F2xx` Path |
| :--- | :--- | :---: | :---: | :--- | :--- | :--- |
| USB RX Task | `TSK1156` (`156` / `0x9C`) | `0x0100_011D` | Core 0 | `0x1_1FD0_1980` | `DTQ152` (`152`) | Receives USB ICC frames and forwards to `DTQ151` |
| USB Mode 4 Task | `TSK1155` (`155` / `0x9B`) | `0x0100_011C` | Core 0 | `0x1_1FD0_1A20` | `DTQ151` (`151`), `MPF044` (`44`) | Runs `0x1_1FCE_1020` -> Stage B `0x1_1D08_6120`; encoded as `msg+0x04` (`src_tsk`) |
| Stage B Switch | — (`evm_usbif.c`) | — | Core 0 | `0x1_1D08_6120` (jtbl `0x1_1E75_9698`) | `DTQ266`, `DTQ151`, `TSK1155` | Maps `cmd_idx` `0..51` -> `event_id` (`0x0011F202..0x0011F214`) and calls `0x1_1CB6_5510` |
| OSAL Event Poster | — | — | Caller | `0x1_1CB6_5510` | `MPF001` (`1`), `DTQ266` (`266`) | Allocates 28-byte envelope (`0x1_1CA3_6DDC`) and enqueues pointer (`0x1_1CA3_650C`) |
| OSAL Event Queue | `DTQ266` (`266` / `0x10A`) | — | Shared | — | `MPF001` (`1`) | Cross-core data queue carrying `0x1_1CB6_5510` message pointers from `TSK1155` to `TSK4302` |
| OSAL Event Receiver | — | — | Core 2 | `0x1_1CB6_5700` (active PC `0x1_1CB6_5750`) | `DTQ266` (`266`), `MPF001` (`1`) | Dequeues message into caller stack buffer `[sp+0xa0..0xbb]` |
| Main App Dispatcher | `TSK4302` (`302` / `0x12E`) | `0x0100_01AF` | Core 2 | `0x1_1D0A_B800` (switch `0x1_1D0A_BA1C..BB14`) | `DTQ266` (`266`) | Receives from `DTQ266`, dispatches `msg+0x04 == 155` to `0x1_1D08_60D0`, forwards non-zero return to `0x1_1CCD_3670` |
| `evm_usbif` RX Router | — (`evm_usbif`) | — | Core 2 | `0x1_1D08_60D0` | — | Switches on `msg+0x18` (`event_type`): `0` -> **`0x1_1D08_57D0`** (all `0x0011F2xx`), `1` -> `0x1_1D08_5FE0` |
| `event_type=0` Handler | — (`evm_usbif`) | — | Core 2 | **`0x1_1D08_57D0`** *(below `0x1_1D08_6000` dump)* | — | Entry point handling `0x0011F202..0x0011F214` (returns `0` or mapped code for `0x1_1CCD_3670`) |
| Stage-Sync Task *(non-`0x11F2xx`)* | `TSK4267` (`267` / `0x10B`) | `0x0100_018C` | Core 2 | `0x1_1D1E_A8D0` | `DTQ004` (`4`), `FLG168` (`168`), `FLG169` (`169`) | Separate Core 2 synchronization task; does not consume `DTQ266` or `0x0011F2xx` |
