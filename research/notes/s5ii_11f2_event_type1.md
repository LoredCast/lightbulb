# S5 II `event_type=1` Handler (`0x11D085FE0`) vs. `event_type=0` Path (`0x11D0857D0`)

Pure control-flow and OSAL task-routing documentation for the `evm_usbif` receive-side `event_type=1` handler (`0x11D085FE0..0x11D0860C3`) compared against the `event_type=0` handler (`0x11D0857D0..0x11D085F87`). No payload-field interpretation is included.

**Source dumps verified:**
- `s5ii_async_rx_handlers_2304.bin` (base VA `0x11D085700`, span `0x11D085700..0x11D085FFF`)
- `s5ii_async_dispatch_12k.bin` / `s5ii_async_dispatch_12k.dis` (base VA `0x11D086000`, span `0x11D086000..0x11D088FFF`)
- `s5ii_async_cb_jtbl.bin` (Stage B jump table at `0x11E759698`, 52 `int16_t` entries)
- `s5ii_tsk4302_2k.bin` (base VA `0x11D0AB800`, `TSK4302` main dispatcher)

---

## 1. Entry Conditions & Task Routing

Both `0x11D085FE0` and `0x11D0857D0` execute in **`TSK4302`** (`ID 302`, Core 2) via the same receive-side router **`0x11D0860D0`**:

1. **Queue receive (`TSK4302`):** dequeues a 28-byte OSAL message from `DTQ266` (`266` / `0x10A`) into stack buffer `[sp+0xa0..0xbb]` via `0x11CB65700` (`0x11D0AB9E8`, `0x11D0ABC30`).
2. **Pre-filter (`TSK4302`):** calls `0x11D0AACC0(sp+0xa0)` at `0x11D0ABA10`; non-zero return skips sender-task dispatch (`b.ne 0x11D0ABB84`).
3. **Sender-task filter (`TSK4302`):** compares `w28 = *(uint32_t *)(msg + 0x04)` against `*[0x11D0AC188]` (`TSK1155` = `155` / `0x9B`) at `0x11D0ABA58`; on match branches to `0x11D0ABD18` and calls `bl 0x11D0860D0(x0 = sp+0xa0)` (`0x11D0ABD1C`).
4. **Event-type router (`0x11D0860D0`):** reads `w1 = *(uint32_t *)(x0 + 0x18)`:
   - `w1 == 0` (`0x11D0860D4: cbz w1, 0x11D086108`) -> tail branch `b 0x11D0857D0` (`0x11D086108`).
   - `w1 == 1` (`0x11D0860D8: cmp w1, #1; b.eq 0x11D086104`) -> tail branch `b 0x11D085FE0` (`0x11D086104`).
   - `w1 >= 2` -> calls `0x11D3B3A20(0, 0x11E759680, 167)` (`0x11D0860F4`) and returns `w0 = 0`.
5. **Post-return forwarding (`TSK4302`):** saves returned `w0` into `w3` (`0x11D0ABD20`), sets `x4 = 0` (`0x11D0ABD24`), and branches to `0x11D0ABB70`:
   - `w3 == 0` (`0x11D0ABB70: cbz w3, 0x11D0ABB84`) -> skips forwarding, runs post-event tick callees (`0x11CF85BD0`, `0x11CF964C0`, `0x11D066B50`).
   - `w3 != 0` -> calls **`0x11CCD3670(w0=w3, x1=*(uint64_t *)(msg+0x10), x2=0)`** at `0x11D0ABB80`, then falls into `0x11D0ABB84`.

```mermaid
flowchart TD
    S["Stage B 0x11D086120 (TSK1155, Core 0)<br/>posts to DTQ266 via 0x11CB65510"]
    Q["DTQ266 -> TSK4302 (0x11D0AB800, Core 2)<br/>msg+0x04 == TSK1155 @ 0x11D0ABA58"]
    R["0x11D0860D0<br/>switch on msg+0x18 (event_type)"]
    H0["0x11D0857D0 (event_type == 0)<br/>default return: 0 (suppress)"]
    H1["0x11D085FE0 (event_type == 1)<br/>default return: w19 (pass-through)"]
    ERR["0x11D0860E0 (event_type >= 2)<br/>bl 0x11D3B3A20; return 0"]
    RET["TSK4302 @ 0x11D0ABB70<br/>cbz w3, 0x11D0ABB84"]
    FWD["0x11CCD3670(w3, msg+0x10, 0)<br/>@ 0x11D0ABB80"]
    TICK["0x11D0ABB84 post-event ticks"]
    REP["DTQ151 (TSK1155 queue, Core 0)<br/>event_type=1 reply posts from 0x11D0857D0"]

    S --> Q --> R
    R -->|"w1 == 0 @ 0x11D086108"| H0
    R -->|"w1 == 1 @ 0x11D086104"| H1
    R -->|"else"| ERR
    H0 -->|"w0 = 0 or 0x0F010000..B"| RET
    H1 -->|"w0 = 0x0F010001..2 or w19"| RET
    ERR -->|"w0 = 0"| RET
    RET -->|"w3 != 0"| FWD --> TICK
    RET -->|"w3 == 0"| TICK
    H0 -.->|"cases 0x100F, 0x101D, 0x101E<br/>bl 0x11CB65510 (w3=1, w2=TSK4302)"| REP
```

### Upstream `event_type=1` Producers Observed in `s5ii_async_dispatch_12k.bin`

In Stage B (`0x11D086120`, running in `TSK1155`), only **4 event IDs** are posted to `DTQ266` with `w3 = 1` (`event_type = 1`); all other Stage B entries (`0x101F..0x1035` and all 19 `0x11F202..0x11F214` events) set `w3 = 0`:

| Stage B `cmd_idx` | Case Block VA | `w4` (`event_id`) | `w3` (`event_type`) | Destination Queue |
| :--- | :--- | :--- | :---: | :--- |
| `4`, `7` | `0x11D0864A0` | `0x1000` | `1` | `DTQ266` (`0x11E7D1578`) |
| `1` | `0x11D0864E8` | `0x1003` | `1` | `DTQ266` (`0x11E7D1578`) |
| `50` (`0x32`) | `0x11D0861A4` | `0x10AB` | `1` | `DTQ266` (`0x11E7D1578`) |
| `51` (`0x33`) | `0x11D086160` | `0x10AC` | `1` | `DTQ266` (`0x11E7D1578`) |

> **Routing note:** `0x11D085FE0` also handles `0x1004`, `0x1005`, `0x1010`, and `0x10AF`, which are not emitted by `0x11D086120` (they must originate from other `TSK1155` callers posting `w3 = 1` to `DTQ266`). Conversely, the three `bl 0x11CB65510` calls with `w3 = 1` inside `0x11D0857D0` (`0x11D085A78`, `0x11D085C90`, `0x11D085D38`) target **`DTQ151`** (`0x11E7D2084`, `TSK1155`'s queue) with `src_tsk = TSK4302`, so they route Core 2 -> Core 0 and do **not** enter `0x11D085FE0`.

---

## 2. `0x11D085FE0` (`event_type=1`) Control-Flow Breakdown

- **Span:** `0x11D085FE0..0x11D0860C3` (57 instructions; literal pool at `0x11D0860C8` holds `0x11608CBE0`).
- **Frame:** `stp x19, x30, [sp, #-0x10]!` (`0x11D085FE0`); loads `w19 = *(uint32_t *)(x0 + 0x08)` (`0x11D085FE8`).
- **Root pivot (`0x11D085FEC`):** `cmp w19, #0x1010`:
  - `== 0x1010` (`b.eq 0x11D0860B0`)
  - `< 0x1010` (`b.ls 0x11D08602C`)
  - `> 0x1010` (falls through to `0x11D085FF8`)

### Case-by-Case Control-Flow Table (`0x11D085FE0`)

| Event ID / Range | Compare Addr(s) | Branch / Entry Target | Callees (in execution order) | Return `w0` | `TSK4302` -> `0x11CCD3670` |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `< 0x1000` | `0x11D08602C` (`cmp #0x1000`), `0x11D086084` (`b.lo`) | `0x11D086020` (epilogue) | `none` | `w19` (unmodified) | Forwarded iff `w19 != 0` |
| `0x1000` | `0x11D08602C` (`cmp #0x1000`, `b.ne` fallthrough) | `0x11D086034` | `0x11D086C00` (`0x11D086034`), `0x11D024ED0(w0=8)` (`0x11D08603C`) | `0x0F010002` | Forwarded (`w0=0x0F010002`) |
| `0x1001..0x1002` | `0x11D086090` (`cmp w19-0x1003, #2`, `b.hi`) | `0x11D086020` (epilogue) | `none` | `w19` (unmodified) | Forwarded (`w0=w19`) |
| `0x1003..0x1005` | `0x11D086088..0x11D086090` (`w19-0x1003 <= 2` unsigned) | `0x11D086098` (fallthrough) | `0x11D086930` (`0x11D086098`) | `0x0F010001` | Forwarded (`w0=0x0F010001`) |
| `0x1006..0x100F` | `0x11D086090` (`cmp w19-0x1003, #2`, `b.hi`) | `0x11D086020` (epilogue) | `none` | `w19` (unmodified) | Forwarded (`w0=w19`) |
| `0x1010` | `0x11D085FEC` (`cmp #0x1010`, `b.eq`) | `0x11D0860B0` | Conditional on `*(uint64_t *)(x0+0x10) == 5` (`0x11D0860B4`): `0x11CF3E760` (`0x11D0860BC`) | `0x1010` (`w19`) | Forwarded (`w0=0x1010`) |
| `0x10AB` | `0x11D086014` (`cmp #0x10AB`, `b.ne` fallthrough) | `0x11D08601C` | `0x11CF645C0` (`0x11D08601C`) | `0x10AB` (`w19`) | Forwarded (`w0=0x10AB`) |
| `0x10AC` | `0x11D085FFC` (`cmp #0x10AC`, `b.eq`) | `0x11D086054` | `0x11CF64600` (`0x11D086054`), `0x11CF625B0(0, 0)` (`0x11D086060`), `0x11D029CA0` (`0x11D086074`) *(also writes `0` byte at `*[0x11D0860C8]+0x16C9`)* | `0x10AC` (`w19`) | Forwarded (`w0=0x10AC`) |
| `0x10AF` | `0x11D086008` (`cmp #0x10AF`, `b.eq`) | `0x11D086098` *(shared with `0x1003..0x1005`)* | `0x11D086930` (`0x11D086098`) | `0x0F010001` | Forwarded (`w0=0x0F010001`) |
| All other `> 0x1010` (incl. `0x11F2xx`) | `0x11D086014` (`cmp #0x10AB`, `b.ne`) | `0x11D086020` (epilogue) | `none` | `w19` (unmodified) | Forwarded (`w0=w19`) |

---

## 3. Comparison: `0x11D085FE0` (`event_type=1`) vs. `0x11D0857D0` (`event_type=0`)

### 3.1 Structural & Control-Flow Summary

| Dimension | `0x11D085FE0` (`event_type=1`) | `0x11D0857D0` (`event_type=0`) |
| :--- | :--- | :--- |
| **Router entry** | `0x11D0860D8..0x11D0860DC` -> `b 0x11D085FE0` (`0x11D086104`) | `0x11D0860D4` -> `b 0x11D0857D0` (`0x11D086108`) |
| **Code span / stack frame** | `0x11D085FE0..0x11D0860C3` (228 B), `sp -= 0x10` | `0x11D0857D0..0x11D085F87` (1976 B), `sp -= 0x40` |
| **Root switch pivot** | `cmp w19, #0x1010` (`0x11D085FEC`) | `cmp w19, #0x1033` (`0x11D0857E8`) |
| **Matched event IDs** | 8 IDs in 2 low-range clusters: `0x1000`, `0x1003..0x1005`, `0x1010`, `0x10AB`, `0x10AC`, `0x10AF` | 22 IDs across 2 bands: `0x100F..0x1035` (13 IDs) and `0x11F201..0x11F20F` (9 IDs) |
| **Range-check optimization** | Uses unsigned range check `(w19 - 0x1003) <= 2` (`0x11D086088..0x11D086094`) | All 22 cases are individual equality compares (`cmp` or `sub`+`subs` for `0x11F203`) |
| **`0x11F2xx` coverage** | None explicitly matched (any `0x11F2xx` with `event_type=1` would pass through unmodified as `w0 = w19`) | 9 explicit cases (`0x11F201..0x11F204`, `0x11F206..0x11F209`, `0x11F20F`); 11 Stage B IDs (`0x11F205`, `0x11F20A..0x11F20E`, `0x11F210..0x11F214`) hit default |
| **Default (unmatched) return** | **`w0 = w19`** (`0x11D086020`) — **pass-through** to `0x11CCD3670` | **`w0 = 0`** (`0x11D085990`, `0x11D085E40`) — **suppresses** `0x11CCD3670` |
| **Matched return behavior** | Never returns `0`; either remaps (`0x0F010001..2`) or passes through (`w19`) | Either suppresses (`w0 = 0`, 12 cases) or remaps (`0x0F010000`, `0x0F010003..0x0F01000B`, 10 cases); never passes `w19` through |
| **Cross-task OSAL queue sends** | None (0 calls to `0x11CB65510`) | 3 cases (`0x100F`, `0x101D`, `0x101E`) call `0x11CB65510` posting `event_type=1` back to `DTQ151` (`TSK1155`) |
| **Shared callee across both paths** | `0x11D029CA0` (`0x10AC` @ `0x11D086074`) | `0x11D029CA0` (`0x1033` @ `0x11D085D98`; `0x101E` conditional @ `0x11D085E64`) |

### 3.2 Complete `0x11D0857D0` (`event_type=0`) Event Ranges, Callees & Return Values

| Event ID | Compare Addr | Branch Target | Callees | Return `w0` |
| :--- | :--- | :--- | :--- | :--- |
| `0x100F` | `0x11D085C18` | `0x11D085C20` | `0x11D11B870`, `0x11CB65510` (`DTQ151`, `w3=1`, `w4=0x100F`), `0x11D026F30` | `0` |
| `0x101D` | `0x11D0858E0` | `0x11D085CC8` | `0x11D11B870`, `0x11CB65510` (`DTQ151`, `w3=1`, `w4=0x101D`), `0x11CFDCD70` | `0` |
| `0x101E` | `0x11D0858F0` | `0x11D085A08` | `0x11D11B870`, `0x11CB65510` (`DTQ151`, `w3=1`, `w4=0x101D`), cond. (`0x11CF8EC60`, `0x11CF8EB00`, `0x11D029CA0`), `0x11CFDCD70` | `0` |
| `0x101F` | `0x11D0858FC` | `0x11D085904` | `0x11CA37044` | `0x0F010003` |
| `0x102B` | `0x11D085848` | `0x11D085DA0` | `none` | `0x0F010007` |
| `0x102C` | `0x11D085868` | `0x11D085B50` | `none` | `0x0F010009` |
| `0x102D` | `0x11D085874` | `0x11D08587C` | `none` | `0x0F010006` |
| `0x102F` | `0x11D085858` | `0x11D085B5C` | `0x11D0876A0` | `0x0F010004` |
| `0x1030` | `0x11D08593C` | `0x11D0859C0` | `0x11CA37044`, `0x11D088AB0`, `0x11CB8F930` (1–2x), then either (`0x11D046540`, `0x11D087660`) or `0x11D087630` | `0x0F01000A` |
| `0x1031` | `0x11D085948` | `0x11D085950` | `none` | `0x0F010008` |
| `0x1033` | `0x11D0857E8` | `0x11D085D54` | `0x11D087700`, `0x11D029CA0` | `0x0F010005` |
| `0x1034` | `0x11D085820` | `0x11D085B7C` | `0x11CA37044` | `0` |
| `0x1035` | `0x11D08582C` | `0x11D085834` | `0x11D0876D0` | `0x0F01000B` |
| `0x11F201` | `0x11D085810` | `0x11D085B98` | cond. `0x11CF83930`, `0x11D087730`, then either `0x11D026F30` or (`0x11D024D70` + `0x11CCD4050` / `0x11CCD3EF0`) | `0` |
| `0x11F202` | `0x11D085974` | `0x11D085B40` | `0x11CFE3960` | `0` |
| `0x11F203` | `0x11D085984` | `0x11D085924` | `none` | `0x0F010000` |
| `0x11F204` | `0x11D0857FC` | `0x11D085AAC` | `0x11D027270` | `0` |
| `0x11F206` | `0x11D0858B8` | `0x11D085ACC` | `0x11D086BB0`, cond. (`0x11CB8FEB0`, `0x11D087E00`, `0x11CFC82A0`, `0x11CF81EB0`, `0x11D087E40`, `0x11CB963B0`, `0x11CC9CC90`), `0x11D086D30`, cond. `0x11D3923B0` | `0` |
| `0x11F207` | `0x11D0858C4` | `0x11D0858CC` | `0x11D086A60` | `0` |
| `0x11F208` | `0x11D0858A4` | `0x11D085B6C` | `0x11CF64560` | `0` |
| `0x11F209` | `0x11D0859A0` | `0x11D085ABC` | `0x11CF64560` | `0` |
| `0x11F20F` | `0x11D0859AC` | `0x11D0859B4` | `0x11D2A1600` | `0` |
| Default (unmatched) | terminal `b.ne` | `0x11D085990` / `0x11D085E40` | `none` | `0` |

### 3.3 Disjoint `0x0F010000..0x0F01000B` Return-Code Partition

Across both handlers, the 12 contiguous remapped codes forwarded to `0x11CCD3670` partition with zero overlap:

| Return Code (`w0`) | Handler (`event_type`) | Source `event_id`(s) |
| :--- | :--- | :--- |
| `0x0F010000` | `0x11D0857D0` (`event_type=0`) | `0x11F203` |
| `0x0F010001` | `0x11D085FE0` (`event_type=1`) | `0x1003`, `0x1004`, `0x1005`, `0x10AF` |
| `0x0F010002` | `0x11D085FE0` (`event_type=1`) | `0x1000` |
| `0x0F010003` | `0x11D0857D0` (`event_type=0`) | `0x101F` |
| `0x0F010004` | `0x11D0857D0` (`event_type=0`) | `0x102F` |
| `0x0F010005` | `0x11D0857D0` (`event_type=0`) | `0x1033` |
| `0x0F010006` | `0x11D0857D0` (`event_type=0`) | `0x102D` |
| `0x0F010007` | `0x11D0857D0` (`event_type=0`) | `0x102B` |
| `0x0F010008` | `0x11D0857D0` (`event_type=0`) | `0x1031` |
| `0x0F010009` | `0x11D0857D0` (`event_type=0`) | `0x102C` |
| `0x0F01000A` | `0x11D0857D0` (`event_type=0`) | `0x1030` |
| `0x0F01000B` | `0x11D0857D0` (`event_type=0`) | `0x1035` |
