# S5 II `evm_usbif` Callee Cluster (`0x11D086530..0x11D088AC8`)

Read-only static control-flow, state-machine, and OSAL routing documentation for all `0x11D0857D0` (`event_type=0`) and `0x11D085FE0` (`event_type=1`) callees located inside `s5ii_async_dispatch_12k.bin` / `s5ii_async_dispatch_12k.dis` (base VA `0x11D086000`). No payload-field interpretation is included.

**Source dumps verified:**
- `s5ii_async_dispatch_12k.bin` / `s5ii_async_dispatch_12k.dis` (`0x11D086000..0x11D088FFF`)
- `s5ii_async_rx_handlers_2304.bin` (`0x11D085700..0x11D085FFF`)
- `s5ii_app_taskids.bin` (base VA `0x11E7D12C0`) & `s5ii_osal_names.bin` (base VA `0x10FABD7C0`)

---

## 1. Unified `evm_usbif` BSS State Block (`0x1160B8844..0x1160B888B`)

All in-module callees operate on a compact contiguous BSS region at `0x1160B8844..0x1160B888B` plus shared app-state offsets off `0x11608CBE0`:

| Global VA | Width | Readers | Writers | Control-Flow Role |
| :--- | :---: | :--- | :--- | :--- |
| `0x1160B8844` | `u8` | `0x11D0857D0` (`0x11F201`) | `0x11D0857D0` (`0x11F201`) | Saved byte state checked against `0x14`/`0x15` |
| `0x1160B8846` | `u8` | — | `0x11D086660` (`=0`), `0x11D086720` (`=0`), `0x11D086A60` (`=1`) | Per-session boolean flag set on `0x11F207`, cleared on start/stop |
| `0x1160B8847` | `u8` | — | `0x11D087E40` (`strb w0`) | Byte setter called conditionally from `0x11F206` |
| `0x1160B8848` | `u8` | — | `0x11D087660` (`strb w0`) | Byte setter called on `0x1030` (`0x309D`/`0x309E` branch) |
| `0x1160B884C` | `u32` | `0x11D086530`, `0x11D086660`, `0x11D086930`, `0x11D086A60`, `0x11D086C00`, `0x11D086D30` | `0x11D086720` (`=w20`), `0x11D086A60` (`=7`) | Active USB mode / sub-state selector (`0`, `4`, `5`, `7`, `9`, `0xB`, ...) |
| `0x1160B8850` | `u32` | `0x11D086720`, `0x11D086930`, `0x11D086A60`, `0x11D086B30`, `0x11D086B60`, `0x11D086BE0`, `0x11D086C00` | `0x11D086720` (`=1`), `0x11D086930` (`=2`), `0x11D086660` (`=3`), `0x11D086C00` (`=0`) | **4-state lifecycle FSM:** `0` -> `1` -> `2` -> `3` -> `0` |
| `0x1160B8854` | `u16` | `0x11D086BB0` | `0x11D086530` (`=0`), `0x11D086720` (`=0`), `0x11D086BB0` (`+=1`) | Counter incremented on `0x11F206`; triggers `0x11D086B60` when `> 1` |
| `0x1160B8888` | `u8` | `0x11D086700` | — | Guard byte for `0x11D086610` |
| `0x1160B8889` | `u8` | — | `0x11D086660` (`=0`) | Cleared on transition to state `3` |
| `0x1160B888A` | `u16` | — | `0x11D086720` (`=0`), `0x11D087E00` (`strh w0`) | 16-bit field cleared on start, set conditionally from `0x11F206` |

### Lifecycle FSM (`*(uint32_t *)0x1160B8850`)

```mermaid
stateDiagram-v2
    [*] --> S0: 0 (idle)
    S0 --> S1: 0x11D086720 (start)<br/>sets [0x1160B884C]=mode, calls 0x11FCE0BA0
    S1 --> S2: 0x11D086930 (type1: 0x1003..0x1005, 0x10AF)<br/>tail-calls 0x11CF961F0
    S2 --> S2: 0x11D086A60 (type0: 0x11F207)<br/>calls 0x11D086530, sets [0x1160B884C]=7
    S2 --> S3: 0x11D086BB0 (type0: 0x11F206, cnt > 1)<br/>-> 0x11D086B60 -> 0x11D086660 -> 0x11FCE0C40
    S3 --> S0: 0x11D086C00 (type1: 0x1000)<br/>calls 0x11D086530, tail-calls 0x11D03EDB0
```

---

## 2. Direct Callees of `0x11D0857D0` (`event_type=0`) and `0x11D085FE0` (`event_type=1`)

| Callee VA | Caller Case(s) | Guard / State Check | State Writes | Nested Callees (execution order) | Return / Exit |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `0x11D086930` | `type1`: `0x1003..0x1005`, `0x10AF` | `*[0x1160B8850] == 1` (else early `ret`) | `*[0x1160B8850] = 2`; `0x11608CBE0+0x16C9 = 3` (if mode `5` or `9`? `((m-5)&~4)==0` i.e. `5` or `9`); `+0xB8 = 0x101`; `+0x1CB0 = 0` or `1` (if mode `0xB`) | If mode in `{5, 9, 0xB}`: `0x11CB90B60`, `0x11CB8F950`, cond. (`0x11D060AF0`, `0x11D026F30(1,0)`), `0x11D01F700`, `0x11CF8EC60`; if mode `0xB`: `0x11CFFD370`; tail `b 0x11CF961F0` | Tail-call `0x11CF961F0` (or `ret` if state `!= 1`) |
| `0x11D086A60` | `type0`: `0x11F207` | `*[0x1160B8850] == 2` (else early `ret`) | If mode `== 5`: clears `0x11608CBE0+0x16C9`, `+0x16CA`; sets `*[0x1160B8846] = 1`; saves old mode, sets `*[0x1160B884C] = 7` | `0x11D086530`; if old mode `!= 7`: `0x11CFCF710(1)`; if old mode `<= 1`: tail `b 0x11D026F30(1, 0)` | `ret` or tail-call `0x11D026F30` |
| `0x11D086BB0` | `type0`: `0x11F206` (1st callee) | Increments `u16 *[0x1160B8854]`; if `<= 1` returns | `*[0x1160B8854] += 1` | If counter `> 1`: tail `b 0x11D086B60` (which checks `*[0x1160B8850] == 2`, calls `0x11D086660`, then if non-zero calls `0x11CFCF710(0)` and `0x11CFCF730`) | `ret` or tail-call `0x11D086B60` |
| `0x11D086C00` | `type1`: `0x1000` | `*[0x1160B8850] == 3` (else early `ret`) | Clears `0x11608CBE0+0x1CB0`, `+0xDCF`; sets `+0x1CAF = 2`; sets `*[0x1160B8850] = 0` | `0x11D086530`, `0x11CFFD420`; mode-conditional: `0x11CF650E0` (`4`/`9`) -> cond. `0x11CDC8C80(4)`, `0x11CB65F60` (`9`) -> cond. `0x11CB65E60(5,3)`, `0x11CF62A30(1)` (`0`/`5`), `0x11CFCF730` (`7`); tail `b 0x11D03EDB0(0)` | Tail-call `0x11D03EDB0` (or `ret` if state `!= 3`) |
| `0x11D086D30` | `type0`: `0x11F206` (2nd callee) | None | None | None | Returns `w0 = *(uint32_t *)0x1160B884C` |
| `0x11D087630` | `type0`: `0x1030` (alt branch) | None | None | `0x11D1EA160(3)`, `0x11D1EA1A0(0x2000, -1)`, tail `b 0x11FCE10C0(w0=0x0F, x1=0)` | Tail-call `0x11FCE10C0` |
| `0x11D087660` | `type0`: `0x1030` (`0x309D`/`0x309E` branch) | None | `*(uint8_t *)0x1160B8848 = w0` | None | `ret` |
| `0x11D0876A0` | `type0`: `0x102F` | None | None | `0x11D1EA160(3)`, `0x11D1EA1A0(0x2000, -1)`, tail `b 0x11FCE10C0(w0=0x0B, x1=0)` | Tail-call `0x11FCE10C0` |
| `0x11D0876D0` | `type0`: `0x1035` | None | None | `0x11D1EA160(3)`, `0x11D1EA1A0(0x2000, -1)`, tail `b 0x11FCE10C0(w0=0x0E, x1=0)` | Tail-call `0x11FCE10C0` |
| `0x11D087700` | `type0`: `0x1033` | None | None | `0x11D1EA160(3)`, `0x11D1EA1A0(0x2000, -1)`, tail `b 0x11FCE10C0(w0=0x0A, x1=0)` | Tail-call `0x11FCE10C0` |
| `0x11D087730` | `type0`: `0x11F201` | None | None | `0x11D1EA160(3)`, `0x11D1EA1A0(0x2000, -1)`, tail `b 0x11FCE10C0(w0=0x15, x1=orig_x0)` | Tail-call `0x11FCE10C0` |
| `0x11D087E00` | `type0`: `0x11F206` (cond.) | None | `*(uint16_t *)0x1160B888A = w0` | None | `ret` |
| `0x11D087E40` | `type0`: `0x11F206` (cond.) | None | `*(uint8_t *)0x1160B8847 = w0` | None | `ret` |
| `0x11D088AB0` | `type0`: `0x1030` (2nd callee) | None | None | Loads `w0 = *(uint32_t *)0x11E7D1584` (`87` = **`MPF087`** in `s5ii_osal_names.bin` @ `0x10FABE448`), moves `x1 = orig_x0`, tail `b 0x11CA36764` (`osal_rel_mpf`) | Tail-call `0x11CA36764` (`osal_rel_mpf`) |

---

## 3. Shared Internal Helpers (`0x11D086530`, `0x11D086660`, `0x11D086B60`, `0x11D086720`)

- **`0x11D086530` (session teardown helper, called by `0x11D086A60` and `0x11D086C00`):**
  - If `*[0x1160B884C]` is in `{5, 9, 0xB}`: clears `0x11608CBE0+0xB8`, calls `0x11D0704E0`, `0x11CF95F10(0)`, `0x11D01F700`; if mode in `{5, 0xB}` conditionally checks `0x11D027770` / `0x11CFC82F0` -> `0x11CC707E0`; then calls `0x11D009890(0)`, `0x11CF5CA20`, and clears `0x11608CBE0+0x4E4`.
  - Unconditionally checks `0x11608CBE0+0xDAC` (if non-zero clears it and calls `0x11CF961F0`), clears `u16` at `0x11608CBE0+0x2542`, and resets `u16 *[0x1160B8854] = 0`.
- **`0x11D086660` (stop / transition `2 -> 3`, called by `0x11D086B60` and `0x11D086B30`):**
  - Calls `0x11D1EA160(3)` and `0x11D1EA1A0(0x2000, -1)` (same Core 2 -> Core 0 sync sequence used by the `0x11D087630..0x11D087730` wrappers).
  - Sets `*[0x1160B8850] = 3`, clears `*[0x1160B8846]` and `*[0x1160B8889]`, clears `0x11608CBE0+0x16C9/+0x16CA` if mode `== 5`, calls **`0x11FCE0C40`**, and returns `1`.
- **`0x11D086720` (start / transition `0 -> 1`):**
  - Requires `*[0x1160B8850] == 0` and `0x11D1EA2C0(0x2000) == 0`. Looks up `w21` in table `0x11E759700` for `w20 in 1..11`, sets `*[0x1160B884C] = w20`, `*[0x1160B8850] = 1`, clears `*[0x1160B8846]` and `*[0x1160B8854]`, initializes a `0x50`-byte stack struct (`0x11CA36844` memset + `0x11CF846D0` + `0x11CF83A50`), and calls **`0x11FCE0BA0(&sp+0x20)`**.
- **Core 2 -> Core 0 command-dispatch pattern:** All five `0x11D087630..0x11D087730` wrappers (plus `0x11D086660`) synchronize via `0x11D1EA160(3)` + `0x11D1EA1A0(0x2000, -1)` before calling into the `0x11FCE0xxx..0x11FCE1xxx` Core 0 USB service layer (`0x11FCE10C0`, `0x11FCE0C40`, `0x11FCE0BA0`). None of the `0x11D086930..0x11D088AB0` callees issue nested `0x11CB65510` (`DTQ`) posts.
