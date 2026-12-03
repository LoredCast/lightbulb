# S5 II `0x0011F2xx` OSAL Event Payload Schemas

Read-only static reconstruction of the 19 `0x0011F202..0x0011F214` OSAL async event payloads from Core 2 RTOS memory dumps (`s5ii_svc_class_16k_a.bin`, `s5ii_svc_class_16k_b.bin`, `s5ii_svc_class_4k_tail.bin`, `s5ii_svc_cmd_4k.bin`, `s5ii_mode4_rx_3k.bin`, `s5ii_master_dispatch_16k.bin`, `s5ii_38_ops_5k.bin`, `s5ii_m4_cb.bin`, `s5ii_async_cb_1k.bin`, `s5ii_async_cb_jtbl.bin`, `s5ii_async_fwd_jtbl.bin`, `s5ii_p1_11cb65510_200.bin`) and cross-referenced against `s5iiresearch/s5ii_11f2_upstream_map.tsv` and `s5iiresearch/s5ii_async_event_map.tsv`.

---

## 1. Common OSAL Event Transport & Envelope (`0x1_1FCE_1020` -> `0x1_1D08_6120` -> `0x1_1CB6_5510`)

Every `0x0011F2xx` notification passes through the same three-stage dispatch path:

1. **Upstream fan-out (`0x1_1FCE_1020(uint32_t cmd_idx, void *payload)`):** invokes the registered Stage B callback `0x1_1D08_6120(w0=cmd_idx, x1=payload)`.
2. **Stage B switch (`0x1_1D08_6120`):** indexes the 52-entry signed `int16_t` jump table at `0x1_1E75_9698` (`target = 0x1_1D08_6160 + (table[cmd_idx] << 2)`) and tail-calls `0x1_1CB6_5510` at `0x1_1D08_6174` with:
   - `w0`: `dst_mbx = *(uint32_t *)0x1_1E7D_1578`
   - `w1`: `src_id = *(uint32_t *)0x1_1E7D_2084`
   - `w2`: `dst_id = *(uint32_t *)0x1_1E7D_20AC` (`267` / `TSK4267`)
   - `w3`: `event_type = 0` (`uint8_t`, masked `& 0xFF` inside `0x1_1CB6_5510`)
   - `w4`: `event_id = 0x0011F202..0x0011F214` (`uint32_t`)
   - `x5`: `param` (`uint64_t`) — **18 of 19 handlers forward `x1` verbatim (`mov x5, x1`); ONLY `0x0011F203` (`0x1_1D08_647C`) dereferences `x1` to copy a `uint32_t` by value.**
   - `w6 = 0`, `w7 = -1` (`0xFFFFFFFF`, infinite/default timeout)
3. **OSAL mailbox poster (`0x1_1CB6_5510`):** allocates a fixed-size message block from MPF `*(uint32_t *)0x1_1E7D_188C` via `0x1_1CA3_6DDC` and populates the 28-byte envelope below before posting to `dst_mbx`.

### Annotated OSAL Message Envelope (`0x1_1CB6_5510`)

```text
Offset  Size  Type       Signedness  Field         Source / Notes
------  ----  ---------  ----------  ------------  -------------------------------------------------
+0x00   4     uint32_t   unsigned    src_id        w1 <- *(uint32_t *)0x1_1E7D_2084
+0x04   4     uint32_t   unsigned    dst_id        w2 <- *(uint32_t *)0x1_1E7D_20AC (267 / TSK4267)
+0x08   4     uint32_t   unsigned    event_id      w4 <- 0x0011F202 .. 0x0011F214
+0x0C   4     uint32_t   -           _pad          Unwritten / alignment padding for 8-byte param
+0x10   8     uint64_t   unsigned    param         x5 <- raw x1 (18 events) OR zero-ext u32 (0x11F203)
+0x18   4     uint32_t   unsigned    event_type    w3 & 0xFF (= 0 for all 19 0x0011F2xx events)
------  ----
Total written span: 0x1C (28) bytes (MPF-allocated block; freed by mailbox consumer after dequeue)
```

---

## 2. Master Payload Schema Summary (`0x0011F202`..`0x0011F214`)

| `event_id` | `cmd_idx` | Stage B VA | `x5` (`msg+0x10`) Category | Verified Caller VA(s) | Target Object / Pool | Field Summary (Width / Signedness) | Lifetime & Ownership |
| :--- | :---: | :--- | :--- | :--- | :--- | :--- | :--- |
| `0x0011F202` | `0x15` (21) | `0x1_1D08_6328` | **552-byte `"USBMNT"` block** (raw ptr) | `0x1_1FCE_3200` (`mode4_rx_3k`), `0x1_1FCF_39B8` (`master_dispatch`) | Pool 18 (`*[0x1_1E7D_2088]`), cached in `*[0x1_2241_F080]` or `*[0x1_2241_F1B8]` | `+0x00 char[7]` `"USBMNT\0"`, `+0x07 u8` class_flag, `+0x08 u8` opcode, `+0x09 u8` pad, `+0x0A u16` payload_len, `+0x0C u8[540]` payload | Dynamic MPF pool 18 (552 B); ownership transfers to `TSK4267`; producer frees stale cached block on `-0x320000` pool-full retry or unsupported op |
| `0x0011F203` | `0x08` (8) | `0x1_1D08_647C` | **By-value `uint32_t`** (copied in Stage B) | `0x1_1FCE_3924`, `0x1_1FCE_39C0`, `0x1_1FCE_3A7C` (`mode4_rx_3k`); `0x1_1FCE_A5E0`, `0x1_1FCE_A89C`, `0x1_1FCE_A950` (`svc_class_b`) | Caller passes ptr to static BSS `u32`: `0x1_2241_B56C`, `0x1_2241_DEC0`, or `0x1_2241_DEC4` | Stage B runs `memcpy(sp+0x1c, x1, 4)` (`0x1_1CA3_7044`) and passes `ldr w5, [sp+0x1c]` (`u32` zero-extended to `u64`): observed values `0x0001_0000` and `0x0002_0000` | **Copy-by-value at Stage B**: caller's static `u32` cell is read synchronously before `0x1_1FCE_1020` returns; OSAL message owns the inline `u32` |
| `0x0011F204` | `0x2f` (47) | `0x1_1D08_61F0` | **NULL** (`0`) | `0x1_1FCE_3378` (`mode4_rx_3k`) | None (`x1 = 0`) | No payload; posted immediately after clearing `*(uint8_t *)0x1_2241_EF2C = 0` (`0x1_1FCF_0EE0`) | Stateless signal; no referenced memory |
| `0x0011F205` | `0x2e` (46) | `0x1_1D08_6208` | **Raw `x1`** (caller not in dumps) | *None in captured dumps* | *Unknown (upstream outside dumps)* | Stage B executes `mov x5, x1` verbatim (`event_type = 0`) | Unknown; Stage B performs no copy or dereference |
| `0x0011F206` | `0x02` (2) | `0x1_1D08_64D0` | **3-byte status struct** (raw ptr) | `0x1_1FCE_24D8` (`svc_cmd_4k`), `0x1_1FCE_3458` (`mode4_rx_3k`), `0x1_1FCE_4658` (`svc_class_a`), `0x1_1FCE_5B50` (`svc_class_a`) | Static BSS singleton `0x1_2241_B580` | `+0x00 u16` mapped code via `0x1_1FCE_9DA0` (`u16[4]` LUT at `0x1_1FD7_5F30`), `+0x02 u8` boolean `0`/`1` (`*(u16*)(x19+4) != 0`) | Static BSS singleton; zeroed by `0x1_1FCE_2060` and overwritten in place on every connect event (never freed) |
| `0x0011F207` | `0x03` (3) | `0x1_1D08_64B8` | **NULL** (`0`) | `0x1_1FCE_2438` (`svc_cmd_4k`), `0x1_1FCE_33E8` (`mode4_rx_3k`), `0x1_1FCE_45E8` (`svc_class_a`), `0x1_1FCE_5AD4` (`svc_class_a`) | None (`x1 = 0`) | No payload; emitted on USB event `0x04` when `*(uint32_t *)(x19 + 0x88) == 0x1000_0004` | Stateless signal; no referenced memory |
| `0x0011F208` | `0x30` (48) | `0x1_1D08_61D8` | **NULL (`0`) + 6-byte side-band struct** | `0x1_1FCE_2794` (`svc_cmd_4k`) | `x1 = 0`; side-band static BSS `0x1_2241_BAC8` populated by `0x1_1FCE_2650` | `0x1_2241_BAC8`: `+0x00 u8` active (`1`), `+0x01 u8` `src[0]`, `+0x02 u16` `src[2..3]`, `+0x04 u16` `src[4..5]` | Static BSS singleton; populated on USB event `0x5A`, cleared on `0x5B` (`0x0011F209`); never freed |
| `0x0011F209` | `0x31` (49) | `0x1_1D08_61BC` | **NULL (`0`) + 6-byte side-band struct** | `0x1_1FCE_2764` (`svc_cmd_4k`) | `x1 = 0`; side-band static BSS `0x1_2241_BAC8` zeroed by `0x1_1FCE_2650` | `0x1_2241_BAC8`: all 6 bytes written to `0` (`0, 0, 0, 0`) | Static BSS singleton; cleared on USB event `0x5B` prior to posting `0x0011F209` |
| `0x0011F20A` | `0x19` (25) | `0x1_1D08_6310` | **Raw pointer** (caller `x0` forwarded) | `0x1_1FCE_612C` inside `0x1_1FCE_6120` (`svc_class_a`) | Caller-supplied `x0` (opaque to wrapper) | No fields dereferenced in `0x1_1FCE_6120` (`mov x1, x0; mov w0, #0x19`) | Caller-owned (upstream caller of `0x1_1FCE_6120` is outside dumped windows; Stage B passes pointer raw) |
| `0x0011F20B` | `0x1a` (26) | `0x1_1D08_62F8` | **Raw pointer** (caller `x0` forwarded) | `0x1_1FCE_61B0` inside `0x1_1FCE_6140` (`svc_class_a`) | Caller-supplied `x0` (PTP prop request struct) | Reads `+0x00 u32` `prop_code` (`{0x5007, 0x500A, 0x500D..0x500F, 0x5013, 0xD001, 0xD002}`); remaining fields opaque to wrapper | Caller-owned (upstream caller of `0x1_1FCE_6140` is outside dumped windows; Stage B passes pointer raw) |
| `0x0011F20C` | `0x1b` (27) | `0x1_1D08_62E0` | **Raw pointer** (caller `x0` forwarded) | `0x1_1FCE_63D0` inside `0x1_1FCE_6360` (`svc_class_a`) | Caller-supplied `x0` (PTP prop request struct) | Reads `+0x00 u32` `prop_code` (same 8-code filter as `0x0011F20B`); remaining fields opaque to wrapper | Caller-owned (upstream caller of `0x1_1FCE_6360` is outside dumped windows; Stage B passes pointer raw) |
| `0x0011F20D` | `0x1c` (28) | `0x1_1D08_62C8` | **Raw pointer** (caller `x0` forwarded) | `0x1_1FCE_64E4` inside `0x1_1FCE_64B0` (`svc_class_a`) | Caller-supplied `x0` | Reads `+0x00 u16` (passed to `0x1_1FD1_3C80(w0)`); remaining fields opaque to wrapper | Caller-owned (upstream caller of `0x1_1FCE_64B0` is outside dumped windows; Stage B passes pointer raw) |
| `0x0011F20E` | `0x1d` (29) | `0x1_1D08_62B0` | **Raw pointer** (caller `x0` forwarded) | `0x1_1FCE_652C` inside `0x1_1FCE_6520` (`svc_class_a`) | Caller-supplied `x0` (opaque to wrapper) | No fields dereferenced in `0x1_1FCE_6520` (`mov x1, x0; mov w0, #0x1d`) | Caller-owned (upstream caller of `0x1_1FCE_6520` is outside dumped windows; Stage B passes pointer raw) |
| `0x0011F20F` | `0x1f` (31) | `0x1_1D08_6298` | **Raw pointer** (caller `x0` forwarded) | `0x1_1FCE_6440` (`0x1_1FCE_6400`), `0x1_1FCE_6468` (`0x1_1FCE_6450`) (`svc_class_a`) | Caller-supplied `x0` (opaque to wrappers) | No fields dereferenced in either wrapper; both set state `2` via `0x1_1FD1_0090(2)` before forwarding `x0` | Caller-owned (upstream callers of `0x1_1FCE_6400`/`6450` are outside dumped windows; Stage B passes pointer raw) |
| `0x0011F210` | `0x22` (34) | `0x1_1D08_6280` | **Raw `x1`** (caller not in dumps) | *None in captured dumps* | *Unknown (upstream outside dumps)* | Stage B executes `mov x5, x1` verbatim (`event_type = 0`) | Unknown; Stage B performs no copy or dereference |
| `0x0011F211` | `0x27` (39) | `0x1_1D08_6268` | **Raw `x1`** (caller not in dumps) | *None in captured dumps* | *Unknown (upstream outside dumps)* | Stage B executes `mov x5, x1` verbatim (`event_type = 0`) | Unknown; Stage B performs no copy or dereference |
| `0x0011F212` | `0x28` (40) | `0x1_1D08_6250` | **Raw `x1`** (caller not in dumps) | *None in captured dumps* | *Unknown (upstream outside dumps)* | Stage B executes `mov x5, x1` verbatim (`event_type = 0`) | Unknown; Stage B performs no copy or dereference |
| `0x0011F213` | `0x2a` (42) | `0x1_1D08_6220` | **Raw `x1`** (caller not in dumps) | *None in captured dumps* | *Unknown (upstream outside dumps)* | Stage B executes `mov x5, x1` verbatim (`event_type = 0`) | Unknown; Stage B performs no copy or dereference |
| `0x0011F214` | `0x29` (41) | `0x1_1D08_6238` | **Raw `x1`** (caller not in dumps) | *None in captured dumps* | *Unknown (upstream outside dumps)* | Stage B executes `mov x5, x1` verbatim (`event_type = 0`) | Unknown; Stage B performs no copy or dereference |

> **Audit note on `s5iiresearch/s5ii_11f2_upstream_map.tsv`:** The TSV lists 3 callers for `0x0011F203` (`0x1_1FCE_A5E0`, `0x1_1FCE_A89C`, `0x1_1FCE_A950` in `svc_class_b`). Scanning `s5ii_mode4_rx_3k.bin` reveals **3 additional callers** of `cmd_idx = 0x08` -> `0x0011F203`: `0x1_1FCE_3924`, `0x1_1FCE_39C0`, and `0x1_1FCE_3A7C`, bringing the total verified `0x0011F203` call sites in the captured dumps to 6.

---

## 3. Annotated Struct Diagrams & Per-Category Analysis

### 3.1 552-Byte (`0x228`) `"USBMNT"` Block — `0x0011F202` (`cmd_idx = 0x15`)

Two producers construct this block from OSAL memory pool 18 (`pool_id = *(uint32_t *)0x1_1E7D_2088`, block size `0x228` = 552 bytes):

- **Producer 1 (Stage A `0x1_1FCE_EF20` in `s5ii_38_ops_5k.bin`, posted by `0x1_1FCE_3200` in `s5ii_mode4_rx_3k.bin`):**
  - Allocates via `0x1_1FC1_618C(pool_id, &ptr)` (`0x1_1FCE_EF4C`), caches `ptr` at `*(void **)0x1_2241_F080` (`0x1_1FCE_EF84`), zeroes `0x228` bytes via `0x1_1FC1_61DC` (`0x1_1FCE_EF8C`), copies `"USBMNT"` (`0x1_1FD7_6270`) via `0x1_1FC1_627C` (`0x1_1FCE_EF9C`), and dispatches `usb_opcode = tx[3]` (`0x1_1FCE_EFA0`) through the 168-byte signed jump table `0x1_1FD7_6058` (`op` in `0x02..0xA9`, base `0x1_1FCE_EFF8`).
  - `0x1_1FCE_3200` retrieves `x1 = 0x1_1FCE_CFF0()` (`*(void **)0x1_2241_F080`) and calls `0x1_1FCE_1020(0x15, x1)` unless `0x1_1FCE_D010() == 0x11`.
- **Producer 2 (`0x1_1FCF_38A0` in `s5ii_master_dispatch_16k.bin`, posted directly at `0x1_1FCF_39B8`):**
  - Allocates from the same pool `*(uint32_t *)0x1_1E7D_2088` into `*(void **)0x1_2241_F1B8` (`0x1_1FCF_3900`), zeroes `0x228` bytes (`0x1_1FCF_3934`), copies `"USBMNT"` (`0x1_1FCF_3944`), leaves `+0x07 = 0`, sets `+0x08 = *(uint8_t *)(0x1_2241_F0B0 + 0x16)` (`0x1_1FCF_3950`), sets `+0x0A = 0` (`uint16_t`) and `+0x0C = 0` (`uint8_t`), then calls `0x1_1FCE_1020(0x15, *(void **)0x1_2241_F1B8)`.

```text
552-Byte (0x228) USBMNT Block  [Pool 18: *(uint32_t *)0x1_1E7D_2088]
+-------+------+------------+------------+-------------+-----------------------------------------------+
| Off   | Size | Type       | Signedness | Field       | Value / Producer Semantics                    |
+-------+------+------------+------------+-------------+-----------------------------------------------+
| 0x000 | 7    | char[7]    | -          | magic       | "USBMNT\0" (strcpy from 0x1_1FD7_6270)        |
| 0x007 | 1    | uint8_t    | unsigned   | class_flag  | 0 = op 0x10 (0x1_1FCE_F134) / 0x1_1FCF_38A0   |
|       |      |            |            |             | 1 = group @ 0x1_1FCE_F198 (32 ops)            |
|       |      |            |            |             | 2 = groups @ 0x1_1FCE_F03C / F110 (22 ops)    |
| 0x008 | 1    | uint8_t    | unsigned   | usb_opcode  | tx[3] (Stage A) or [0x1_2241_F0B0+0x16]       |
| 0x009 | 1    | uint8_t    | unsigned   | _pad        | 0x00 (from memset)                            |
| 0x00A | 2    | uint16_t   | unsigned   | payload_len | 0, 1, 2, 4, or 10 (Stage A); 0 (0x1_1FCF_38A0)|
| 0x00C | 540  | uint8_t[]  | unsigned   | payload     | tx[4 .. 4+payload_len-1]; remainder zeroed    |
+-------+------+------------+------------+-------------+-----------------------------------------------+
Total size: 0x228 (552) bytes (little-endian)
```

**Stage A (`0x1_1FCE_EF20`) exact `payload_len` breakdown across all 55 supported opcodes** (decoded directly from `0x1_1FD7_6058` + bitmask checks at `0x1_1FCE_F074..0x1_1FCE_F270`):

| `payload_len` (`+0x0A`) | Count | `usb_opcode` (`+0x08`) values | Bytes copied from `tx` |
| :---: | :---: | :--- | :--- |
| `0` | 8 | `0x08, 0x37, 0x3D, 0x5F, 0x72, 0x77, 0x78, 0x7B` | None (`+0x0C` explicitly zeroed) |
| `1` | 34 | `0x10, 0x1F, 0x2C, 0x2D, 0x30, 0x31, 0x32, 0x33, 0x39, 0x40, 0x41, 0x42, 0x44, 0x4C, 0x4D, 0x54, 0x55, 0x56, 0x57, 0x58, 0x5D, 0x61, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x71, 0x83, 0x95` | `tx[4]` -> `+0x0C` |
| `2` | 9 | `0x02, 0x2A, 0x45, 0x53, 0x62, 0x64, 0xA0, 0xA1, 0xA9` | `tx[4..5]` -> `+0x0C..+0x0D` |
| `4` | 3 | `0x63, 0x65, 0x8B` | `tx[4..7]` -> `+0x0C..+0x0F` |
| `10` | 1 | `0x7F` | `tx[4..13]` -> `+0x0C..+0x15` |

**Lifetime & reclamation:**
- Allocated dynamically from MPF pool 18 (`0x1_1FC1_618C`).
- On unsupported opcode in Stage A (`0x1_1FCE_EFB4`), the producer immediately releases the block via `0x1_1FC1_62EC(pool_id, ptr)`.
- On pool exhaustion (`ret == -0x320000` / `0xFFCE0000` at `0x1_1FCE_EF54` and `0x1_1FCF_3908`), the producer frees the previously cached pointer (`*[0x1_2241_F080]` at `0x1_1FCE_F1BC` or `*[0x1_2241_F1B8]` at `0x1_1FCF_39E8`) via `0x1_1FC1_62EC` and retries allocation once.
- On normal completion, pointer ownership passes asynchronously via `msg+0x10` to `TSK4267`.

---

### 3.2 By-Value `uint32_t` Payload — `0x0011F203` (`cmd_idx = 0x08`)

`0x0011F203` is the **only** `0x0011F2xx` event whose Stage B handler (`0x1_1D08_647C`) dereferences `x1` instead of forwarding the pointer:

```text
0x1_1D08_647C: mov x2, #4
0x1_1D08_6480: add x0, sp, #0x1c
0x1_1D08_6484: bl  0x1_1CA3_7044      ; memcpy(sp + 0x1c, x1, 4)
0x1_1D08_6494: ldr w5, [sp, #0x1c]    ; zero-extends uint32_t into x5 (msg+0x10)
```

```text
Caller Staging Cell (4 bytes, static BSS)        OSAL Message Envelope (msg+0x10, 8 bytes)
+-------+------+----------+------------+         +-------+------+----------+------------+
| Off   | Size | Type     | Signedness |  copy   | Off   | Size | Type     | Signedness |
+-------+------+----------+------------+ ------> +-------+------+----------+------------+
| 0x00  | 4    | uint32_t | unsigned   | (4 B)   | +0x10 | 4    | uint32_t | unsigned   |
+-------+------+----------+------------+         | +0x14 | 4    | uint32_t | 0x00000000 |
                                                 +-------+------+----------+------------+
```

**All 6 verified call sites and values written before calling `0x1_1FCE_1020(0x08, x1)`:**

| Caller VA | Source Dump | Static Cell (`x1`) | Value Stored (`uint32_t`) | Surrounding Context |
| :--- | :--- | :--- | :---: | :--- |
| `0x1_1FCE_3924` | `s5ii_mode4_rx_3k.bin` | `0x1_2241_B56C` | `0x0002_0000` | Writes `*(u16*)...`, stores `0x20000` to `[0x1_2241_B56C]` (`0x1_1FCE_3918`) |
| `0x1_1FCE_39C0` | `s5ii_mode4_rx_3k.bin` | `0x1_2241_B56C` | `0x0001_0000` | Clears `u16` flag, stores `0x10000` to `[0x1_2241_B56C]` (`0x1_1FCE_39B4`) |
| `0x1_1FCE_3A7C` | `s5ii_mode4_rx_3k.bin` | `0x1_2241_B56C` | `0x0001_0000` | Clears `u16` flag, stores `0x10000` to `[0x1_2241_B56C]` (`0x1_1FCE_3A70`) |
| `0x1_1FCE_A5E0` | `s5ii_svc_class_16k_b.bin` | `0x1_2241_DEC0` | `0x0001_0000` | Clears `*(u16*)0x1_2241_B576`, stores `0x10000` to `[0x1_2241_DEC0]` (`0x1_1FCE_A5D4`) |
| `0x1_1FCE_A89C` | `s5ii_svc_class_16k_b.bin` | `0x1_2241_DEC4` | `0x0001_0000` | Clears `*(u16*)0x1_2241_B576`, stores `0x10000` to `[0x1_2241_DEC4]` (`0x1_1FCE_A88C`) |
| `0x1_1FCE_A950` | `s5ii_svc_class_16k_b.bin` | `0x1_2241_DEC4` | `0x0001_0000` | Branch when `0x1_1FD0_FB40() & 0xFF == 1`; stores `0x10000` to `[0x1_2241_DEC4]` (`0x1_1FCE_A940`) |

**Lifetime:** Because Stage B copies the 4-byte word synchronously onto its stack and places the zero-extended `uint32_t` directly into `msg+0x10`, the caller's static BSS cell (`0x1_2241_B56C` / `0x1_2241_DEC0` / `0x1_2241_DEC4`) is safe to overwrite immediately upon return from `0x1_1FCE_1020`.

---

### 3.3 3-Byte Static USB Status Struct — `0x0011F206` (`cmd_idx = 0x02`)

All 4 callers (`0x1_1FCE_24D8`, `0x1_1FCE_3458`, `0x1_1FCE_4658`, `0x1_1FCE_5B50`) share the exact same construction sequence targeting static BSS singleton **`0x1_2241_B580`**:

1. Map incoming `*(uint16_t *)(x19 + 0x06)` via `0x1_1FCE_9DA0(w0)`:
   - Subtracts `1` (`uint16_t`); if `<= 3` (i.e. input in `{1, 2, 3, 4}`), returns `((const uint16_t *)0x1_1FD7_5F30)[input - 1]`; otherwise returns `0`.
   - Mirrors the mapped `uint16_t` into the local class context (`[ctx + 0x50]` or `[ctx + 0x38]`).
2. Zero all 3 bytes of `0x1_2241_B580` via helper `0x1_1FCE_2060` (`strh wzr, [x0]; strb wzr, [x0, #2]`).
3. Write `+0x00` (`uint16_t`) and `+0x02` (`uint8_t`), then invoke `0x1_1FCE_1020(0x02, 0x1_2241_B580)`. Stage B (`0x1_1D08_64D0`) forwards the raw pointer `0x1_2241_B580` into `msg+0x10`.

```text
3-Byte Static Status Struct @ 0x1_2241_B580  (passed as raw pointer in msg+0x10)
+-------+------+----------+------------+------------+--------------------------------------------------+
| Off   | Size | Type     | Signedness | Field      | Source / Semantics                               |
+-------+------+----------+------------+------------+--------------------------------------------------+
| 0x00  | 2    | uint16_t | unsigned   | status_id  | 0x1_1FCE_9DA0(*(uint16_t *)(x19 + 0x06)) via LUT |
|       |      |          |            |            | at 0x1_1FD7_5F30 (inputs 1..4; 0 otherwise)      |
| 0x02  | 1    | uint8_t  | unsigned   | flag       | (*(uint16_t *)(x19 + 0x04) != 0) ? 1 : 0         |
+-------+------+----------+------------+------------+--------------------------------------------------+
Total size: 3 bytes (explicitly zeroed as 2+1 bytes by 0x1_1FCE_2060; no 4th byte written)
```

**Lifetime:** Static BSS singleton at `0x1_2241_B580`, shared across all 4 USB class handlers. Never freed; overwritten in place on the next USB status transition. Because `msg+0x10` carries a raw pointer to this singleton, the consumer observes the latest value if another connect event overwrites `0x1_2241_B580` before dequeue.

---

### 3.4 6-Byte Side-Band Static Struct — `0x0011F208` (`cmd_idx = 0x30`) & `0x0011F209` (`cmd_idx = 0x31`)

In `s5ii_svc_cmd_4k.bin` (`0x1_1FCE_2720`), incoming USB events `0x5A` and `0x5B` update the 6-byte static BSS struct at **`0x1_2241_BAC8`** via setter `0x1_1FCE_2650(w0, w1, w2, w3)` and then post `0x0011F208` or `0x0011F209` with **`x1 = NULL (0)`**:

- **Event `0x5A` -> `0x0011F208` (`0x1_1FCE_2774..0x1_1FCE_2794`):**
  - Loads `src = *(void **)(event_param + 0x08)` where `event_param = *(void **)(msg + 0x10)`.
  - Calls `0x1_1FCE_2650(w0=1, w1=*(uint8_t *)(src+0x00), w2=*(uint16_t *)(src+0x02), w3=*(uint16_t *)(src+0x04))`.
  - Calls `0x1_1FCE_1020(0x30, NULL)`.
- **Event `0x5B` -> `0x0011F209` (`0x1_1FCE_2748..0x1_1FCE_2764`):**
  - Calls `0x1_1FCE_2650(0, 0, 0, 0)` (zeroes all 6 bytes of `0x1_2241_BAC8`).
  - Calls `0x1_1FCE_1020(0x31, NULL)`.

```text
OSAL msg+0x10:  0x0000_0000_0000_0000 (NULL)

Side-Band Static Struct @ 0x1_2241_BAC8  (written by 0x1_1FCE_2650 before posting 0x11F208 / 0x11F209)
+-------+------+----------+------------+------------+--------------------------------------------------+
| Off   | Size | Type     | Signedness | Field      | 0x0011F208 (ev 0x5A)     | 0x0011F209 (ev 0x5B)  |
+-------+------+----------+------------+------------+--------------------------+-----------------------+
| 0x00  | 1    | uint8_t  | unsigned   | active     | 1                        | 0                     |
| 0x01  | 1    | uint8_t  | unsigned   | field_01   | *(uint8_t *)(src + 0x00) | 0                     |
| 0x02  | 2    | uint16_t | unsigned   | field_02   | *(uint16_t *)(src + 0x02)| 0                     |
| 0x04  | 2    | uint16_t | unsigned   | field_04   | *(uint16_t *)(src + 0x04)| 0                     |
+-------+------+----------+------------+------------+--------------------------+-----------------------+
Total size: 6 bytes (no padding between +0x01 and +0x02; +0x02 and +0x04 are 2-byte aligned)
Note: Source struct at `src` has a 1-byte gap at `src+0x01` (reads +0x00 u8, +0x02 u16, +0x04 u16).
```

**Lifetime:** Static BSS singleton at `0x1_2241_BAC8`, valid from `0x0011F208` until cleared by `0x0011F209` (or overwritten by a subsequent `0x5A` event). The OSAL message itself carries `NULL` in `msg+0x10`; consumers read `0x1_2241_BAC8` out-of-band.

---

### 3.5 Raw Caller-Owned Pointers (PTP/MTP Callback Wrappers) — `0x0011F20A`..`0x0011F20F`

Located consecutively in `s5ii_svc_class_16k_a.bin` (`0x1_1FCE_6120..0x1_1FCE_6538`), these 7 wrapper functions receive a caller-owned pointer in `x0`, optionally inspect a header field at `+0x00`, and forward `x0` verbatim as `x1` to `0x1_1FCE_1020`. Stage B (`0x1_1D08_6298..0x1_1D08_6310`) forwards `x1` raw into `msg+0x10` without copying.

No direct code references or literal-pool pointers to `0x1_1FCE_6120..0x1_1FCE_6520` appear inside `s5ii_svc_class_16k_a/b/4k_tail`; they are registered via an external callback table outside the dumped windows, so only the fields dereferenced inside the wrappers are directly observable here:

#### A. Filtered `uint32_t` Property-Code Objects — `0x0011F20B` (`0x1_1FCE_6140`) & `0x0011F20C` (`0x1_1FCE_6360`)

Both wrappers load `w2 = *(uint32_t *)(x0 + 0x00)` and forward `x0` as `x1` (`cmd_idx = 0x1A` / `0x1B`) **only** if `w2` is one of 8 PTP `DevicePropCode` values:

`{ 0x5007, 0x500A, 0x500D, 0x500E, 0x500F, 0x5013, 0xD001, 0xD002 }`

All other property codes are routed synchronously to `0x1_1FD1_37B0(x0)` (from `0x1_1FCE_6178`) or `0x1_1FD1_4380(x0)` (from `0x1_1FCE_6398`) instead of posting a `0x0011F2xx` event.

```text
Caller Object Passed via x0 -> msg+0x10 (0x0011F20B & 0x0011F20C)
+-------+------+----------+------------+---------------+-----------------------------------------------+
| Off   | Size | Type     | Signedness | Field         | Observed Access                               |
+-------+------+----------+------------+---------------+-----------------------------------------------+
| 0x00  | 4    | uint32_t | unsigned   | prop_code     | ldr w2, [x0] at 0x1_1FCE_6148 / 0x1_1FCE_6368 |
|       |      |          |            |               | Unsigned comparisons (b.hi/b.hs/b.lo)         |
| 0x04+ | ?    | opaque   | -          | (payload ...) | Not read in wrapper; forwarded raw via x1     |
+-------+------+----------+------------+---------------+-----------------------------------------------+
```

*(Adjacent helper functions `0x1_1FCE_61C0` and `0x1_1FCE_6260` in the same translation unit copy a `0x2C0`-byte (704-byte) property descriptor structure to static BSS `0x1_2241_C1C0` when calling `0x1_1FD1_37B0` / `0x1_1FD1_4380`, confirming `0x1_1FCE_6140` and `0x1_1FCE_6360` belong to the PTP property-description / property-value callback family; however, the exact allocation site and total size of the `x0` buffer passed into `0x1_1FCE_6140`/`0x1_1FCE_6360` are outside the dumped windows.)*

#### B. `uint16_t`-Header Object — `0x0011F20D` (`0x1_1FCE_64B0`, `cmd_idx = 0x1C`)

Loads `w0 = *(uint16_t *)(x0 + 0x00)` (`0x1_1FCE_64B8`), calls `0x1_1FD1_3C80(w0)` (logging an error at line 466 of file string `0x1_1FD7_5F10` via `0x1_1D3B_3A20` if `(ret & 0xFFFF) == 0`), and unconditionally forwards the original `x0` (`x19`) as `x1` at `0x1_1FCE_64E4`.

```text
Caller Object Passed via x0 -> msg+0x10 (0x0011F20D)
+-------+------+----------+------------+---------------+-----------------------------------------------+
| Off   | Size | Type     | Signedness | Field         | Observed Access                               |
+-------+------+----------+------------+---------------+-----------------------------------------------+
| 0x00  | 2    | uint16_t | unsigned   | header_u16    | ldrh w0, [x0] at 0x1_1FCE_64B8 -> 0x1_1FD1_3C80|
| 0x02+ | ?    | opaque   | -          | (payload ...) | Not read in wrapper; forwarded raw via x1     |
+-------+------+----------+------------+---------------+-----------------------------------------------+
```

#### C. Opaque Raw-Pointer Forwarders — `0x0011F20A` (`0x1_1FCE_6120`), `0x0011F20E` (`0x1_1FCE_6520`), `0x0011F20F` (`0x1_1FCE_6400` & `0x1_1FCE_6450`)

None of these wrappers dereference `x0`:
- **`0x0011F20A` (`0x1_1FCE_6120`, `cmd_idx = 0x19`):** `mov x1, x0; mov w0, #0x19; bl 0x1_1FCE_1020`.
- **`0x0011F20E` (`0x1_1FCE_6520`, `cmd_idx = 0x1D`):** `mov x1, x0; mov w0, #0x1d; bl 0x1_1FCE_1020`.
- **`0x0011F20F` (`cmd_idx = 0x1F`):**
  - `0x1_1FCE_6400`: checks `0x1_1FCE_4980()`; if result is `2` or `4`, calls `0x1_1FD1_0090(2)` and posts `(0x1F, x0)` at `0x1_1FCE_6440`; otherwise calls `0x1_1FD1_0090(1)` and returns without posting.
  - `0x1_1FCE_6450`: unconditionally calls `0x1_1FD1_0090(2)` and posts `(0x1F, x0)` at `0x1_1FCE_6468`.

```text
Caller Object Passed via x0 -> msg+0x10 (0x0011F20A, 0x0011F20E, 0x0011F20F)
+-------+------+----------+------------+---------------+-----------------------------------------------+
| Off   | Size | Type     | Signedness | Field         | Observed Access                               |
+-------+------+----------+------------+---------------+-----------------------------------------------+
| 0x00+ | ?    | opaque   | -          | caller_ptr    | Forwarded verbatim as x1 -> msg+0x10          |
+-------+------+----------+------------+---------------+-----------------------------------------------+
```

**Lifetime (`0x0011F20A`..`0x0011F20F`):** Because neither the wrappers nor Stage B allocate, copy, or free `x0`, the pointed-to object must remain valid across the asynchronous handoff to `TSK4267` (either static/session-scoped or freed by the consumer/completion path outside the dumped windows).

---

### 3.6 Pure `NULL`-Payload Events — `0x0011F204` & `0x0011F207`

- **`0x0011F204` (`cmd_idx = 0x2F`, caller `0x1_1FCE_3378` in `s5ii_mode4_rx_3k.bin`):** When `0x1_1FCF_0F00()` returns non-zero (`*(uint8_t *)0x1_2241_EF2C != 0`), clears `*(uint8_t *)0x1_2241_EF2C = 0` via `0x1_1FCF_0EE0()` and calls `0x1_1FCE_1020(0x2F, NULL)`.
- **`0x0011F207` (`cmd_idx = 0x03`, callers `0x1_1FCE_2438`, `0x1_1FCE_33E8`, `0x1_1FCE_45E8`, `0x1_1FCE_5AD4`):** Emitted on USB event `0x04` when `*(uint32_t *)(x19 + 0x88) == 0x1000_0004`, with `x1 = NULL`.
- In both cases `msg+0x10 == 0` and no auxiliary side-band struct is written.

---

### 3.7 Events with No Upstream Caller in Captured Dumps — `0x0011F205` & `0x0011F210`..`0x0011F214`

| `event_id` | `cmd_idx` | Stage B Handler VA | Stage B Behavior |
| :--- | :---: | :--- | :--- |
| `0x0011F205` | `0x2e` (46) | `0x1_1D08_6208` | `x5 = x1` (raw 64-bit passthrough), `w3 = 0` |
| `0x0011F210` | `0x22` (34) | `0x1_1D08_6280` | `x5 = x1` (raw 64-bit passthrough), `w3 = 0` |
| `0x0011F211` | `0x27` (39) | `0x1_1D08_6268` | `x5 = x1` (raw 64-bit passthrough), `w3 = 0` |
| `0x0011F212` | `0x28` (40) | `0x1_1D08_6250` | `x5 = x1` (raw 64-bit passthrough), `w3 = 0` |
| `0x0011F213` | `0x2a` (42) | `0x1_1D08_6220` | `x5 = x1` (raw 64-bit passthrough), `w3 = 0` |
| `0x0011F214` | `0x29` (41) | `0x1_1D08_6238` | `x5 = x1` (raw 64-bit passthrough), `w3 = 0` |

None of these six `cmd_idx` values appear as direct or indirect `0x1_1FCE_1020` calls in `s5ii_svc_class_16k_a.bin`, `s5ii_svc_class_16k_b.bin`, `s5ii_svc_class_4k_tail.bin`, `s5ii_svc_cmd_4k.bin`, `s5ii_mode4_rx_3k.bin`, `s5ii_38_ops_5k.bin`, or `s5ii_master_dispatch_16k.bin`. At Stage B they are confirmed to be raw `x1` passthroughs (not by-value copies like `0x0011F203`), so their payload layout and lifetime depend on callers outside the current dump set.
