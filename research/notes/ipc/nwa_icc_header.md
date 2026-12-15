# `nwa` → Core 2 ICC `0x8001` Header, ICSM Descriptor & Handler Trace

Read-only static analysis of Linux `nwa`, `libiefwcpu.so`, `iefwcpuiccdrv.ko`, `iefwcpuicsmdrv.ko`, and existing Core 2 RTOS dumps (`s5ii_core2_nwa_8k.bin` @ `0x1_1CB6_7000`, `s5ii_core2_icc8001_8k.bin` @ `0x1_1CB6_9000`).

---

## 1. Key Finding: Out-of-Band Payload Delivery

The 512-byte `psm` message (`cmd=2`, `msg_type=0`, `seq_id`, `NetType` @ `+0x10`, `NetValue` @ `+0x14`) is **not carried inline** in the ICC `0x8001` ring message (which is capped at `0x80` = 128 B in `CPU_Icc_Write`). Instead, `nwa` uses a **two-part out-of-band envelope**:

1. **ICSM Pool 1 shared-memory block (`PA 0x4_0010_4000` pool):** holds the raw 512-byte `psm` packet starting at **offset `+0x000` of the allocated block** (`block_pa`).
2. **ICC `0x8001` ring message (40 bytes total = 8-byte ICC header + 32-byte ICSM descriptor):** carries channel ID `0x8001`, payload length `0x20` (32 B), descriptor tag `0x0001` (ICSM `pool_id = 1`), `block_pa`, and `block_size`.

---

## 2. Linux Call Chain (`nwa` → `libiefwcpu.so` → `iefwcpuiccdrv.ko` / `iefwcpuicsmdrv.ko`)

### 2.1 Channel Setup (`nwa` `0x402ed0`)
- `nwa` `0x4024fc` calls trampoline `0x402bd0` → vtable `[0x414218]` → **`0x402ed0`**:
  - `0x402f50..0x402f54`: `CPU_Icc_Open(0xC001)` (`mov w0, #-0x3fff` = Core 3, ch 1).
    - `libiefwcpu.so` `CPU_Icc_Open` (`0x10f0`): validates `0xC001` via `/dev/icc0` (`0x1f18`) `ioctl 0xc0085c03` (`0xf70..0xff8`), extracts `ch = 0xC001 & 0x3FFF = 1` (`0x1134`), and opens **`/dev/icc1`** (`0x115c..0x1194`, `snprintf("%s%d", "/dev/icc", 1)`).
  - `0x402f60..0x402f64`: `CPU_Icsm_Open(icsm_ctx @ 0x414608)`.

### 2.2 Forwarding a 512-Byte `psm` Packet (`nwa` `0x402838` → `0x401c18`)
1. **Allocate ICSM Pool 1 block (`0x401c3c` → `0x402c10` → `0x4030a8`):**
   - `nwa` `0x4030b4..0x4030cc`: calls `CPU_Icsm_GetBlock(icsm_ctx @ 0x414608, &icsm_desc @ [x29+0x20], pool_id = 1)`.
   - `libiefwcpu.so` `CPU_Icsm_GetBlock` (`0x1840`):
     - Sets pool/timeout via `ioctl(icsm_fd, 0x40085d03, {u16 pool_id=1, u32 timeout})` (`0x18c0..0x18f0`).
     - Allocates a block via `ioctl(icsm_fd, 0xc0205d01, &icsm_desc)` (`0x1930..0x1958`).
   - `iefwcpuicsmdrv.ko` `Cpu_Icsm_core_Get_Block` (`0x00c0`, under cross-core spinlock at `PA 0x4_0004_0280`): finds a free bit in Pool 1 (`pool_id = 1`, `PA 0x4_0010_4000`) and populates the 32-byte `struct icsm_block_info` (`0x288..0x2a4`):
     - `+0x00` (`u16`): `pool_id = 0x0001`
     - `+0x08` (`u64`): `block_pa = pool_base_pa + block_idx * block_size`
     - `+0x10` (`u32`): `block_size` (`*(u32 *)(pool_hdr + 0x08)`)
   - `nwa` `0x4030d4..0x4030e8` compacts this into a 16-byte stack handle at `[x29+0x30]` (`+0x00 u8 pool_id=1`, `+0x04 u32 block_size`, `+0x08 u64 block_pa`).
2. **Copy 512-byte `psm` payload into ICSM block (`0x401cb0..0x401ce8`):**
   - `0x401cb4` → `0x402c50` → `0x403198`: calls `CPU_Icsm_MemoryMap(icsm_ctx, &icsm_desc, flags = 0x2000_0000)` (`0x4031e0..0x4031f0`) and `CPU_Icsm_GetVirtualAddress` (`0x403254`, reads `icsm_desc + 0x18` populated by `mmap` in `libiefwcpu.so` `0x1b64..0x1ba0`).
   - **`0x401cbc..0x401cc4`**: `memcpy(mapped_va, psm_msg_512B, 0x200)` — **the 512-byte `psm` packet begins at `block_pa + 0x000`**.
   - `0x401cc8..0x401ce8`: copies handle to `[x29+0x40]` (`+0x00 u16 pool_id`, `+0x04 u32 block_size`, `+0x08 u64 block_pa`) and unmaps via `0x402c40` → `0x4032a0` → `CPU_Icsm_MemoryUnmap`.
3. **Pack 32-byte ICC descriptor & call `CPU_Icc_Write` (`0x401cf4..0x401d08` → `0x402c00` → `0x403058`):**
   - `nwa` `0x403068..0x403094`: repacks `[x29+0x40]` into `desc_32B` at `[x29+0x20..0x3f]` and executes:
     - `0x403080`: `strh w6, [x29, #0x20]` (`pool_id = 0x0001`)
     - `0x403088`: `str x1, [x29, #0x28]` (`block_pa`)
     - `0x403090`: `str w5, [x29, #0x30]` (`block_size`)
     - `0x403084`: `mov w3, #0x20` (`len = 32`)
     - `0x40308c`: `mov w1, #-0x7fff` (`dst_ch = 0x8001`)
     - **`0x403094`: `bl CPU_Icc_Write@plt(fd, 0x8001, desc_32B, 0x20, -1)`**
4. **`libiefwcpu.so` `CPU_Icc_Write` (`0x126c`):**
   - `0x129c..0x12c8`: enforces `0 <= len <= 0x80` (`len + 8 <= 0x88`).
   - `0x12f4..0x12fc` → `0xffc`: extracts `dst_core = (dst_ch >> 14) & 3 = 2` (`0x1014..0x101c`), `mmap`s `PA 0x4_0010_0000` (`0x18` B via `/dev/mem` @ `0x1f28`), and checks `*(uint8_t *)(0x4_0010_0004 + dst_core) == 3` (Core 2 online, `0x10b8..0x10c8`).
   - `0x130c..0x1348`: builds the 40-byte (`8 + 32`) kernel write buffer at `[x29+0x38]`: `dst_ch` (`+0x00`), `len` (`+0x04`), `memcpy(buf+8, desc_32B, 32)` (`+0x08..+0x27`).
   - `0x1378..0x1380`: `ioctl(fd, 0x5c02, &timeout)` (sets TX timeout `-1`).
   - `0x13a8..0x13bc`: `write(fd, buf, 40)` on `/dev/icc1`.
5. **`iefwcpuiccdrv.ko` `Cpu_Icc_core_Write` (`0x009c`):**
   - `0x00d8..0x01c4`: masks `dst_ch & 0xC000 == 0x8000` → `dst_core = 2`, checks `(dst_ch & 0x3FFF) - 1 <= 5` (valid channels `1..6`).
   - `0x014c..0x0160`: reads `MPIDR_EL1 & 3 == 3` (`src_core = 3`) → branches to `0x06d4..0x06e0` → `0x07cc`, selecting the **Core 3 → Core 2 ICC shared-memory ring at `PA 0x4_0010_1618`** (one of 12 directed `0x200`-byte rings starting at `PA 0x4_0010_0018`).
   - `0x0360..0x0370`: rounds `len` up to 8-byte alignment (`0x20` unchanged).
   - `0x03f4..0x08a8`: copies all `8 + 32 = 40` bytes into `ring + 0x08 + write_off` (`ring` header: `+0x00 u32 ring_size`, `+0x04 u16 read_off`, `+0x06 u16 write_off`).
   - `0x0aa4..0x0afc` + `0x0ad8`: commits `write_off` (`strh w19, [x28, #0x6]`) and notifies Core 2 via **`msr ICC_SGI1R_EL1, 0x0F00_0004`** (SGI `#15`, TargetList `0x4` = Core 2).

---

## 3. Exact Byte-Level Layouts

### 3.1 40-Byte ICC `0x8001` Ring Packet (`write()` buffer & `PA 0x4_0010_1618` ring entry)

| Ring Entry Offset | `desc_32B` Offset | Size | Type | Value (`psm` → Core 2) | Field & Meaning | Source Address |
|---|---|---|---|---|---|---|
| **`+0x00`** | — | 2 B | `uint16_t` | **`0x8001`** | **Channel ID:** bits `[15:14]=2` (Core 2), bits `[13:0]=1` (ch 1) | `nwa` `0x40308c`, `libiefwcpu.so` `0x131c` |
| `+0x02` | — | 2 B | `uint16_t` | pad | Alignment padding (unwritten) | `libiefwcpu.so` `0x131c..0x1328` |
| **`+0x04`** | — | 4 B | `uint32_t` | **`0x0000_0020`** | **ICC Payload Length** (`32` B; 8-B aligned in `iefwcpuiccdrv.ko` `0x360`) | `nwa` `0x403084`, `libiefwcpu.so` `0x1328` |
| **`+0x08`** | **`+0x00`** | 2 B | `uint16_t` | **`0x0001`** | **Command / Pool Tag:** ICSM `pool_id = 1` (checked by Core 2 `0x1_1CB6_97DC`) | `nwa` `0x403080`, `iefwcpuicsmdrv.ko` `0x288` |
| `+0x0a` | `+0x02` | 6 B | `uint8_t[6]` | pad | Struct alignment padding before 64-bit PA | `nwa` `0x403080..0x403088` |
| **`+0x10`** | **`+0x08`** | 8 B | `uint64_t` | `0x4_0010_4000 + off` | **ICSM Block PA** — points directly to byte `0` of the 512-byte `psm` payload | `nwa` `0x403088`, `iefwcpuicsmdrv.ko` `0x29c` |
| **`+0x18`** | **`+0x10`** | 4 B | `uint32_t` | `block_size` (`0x200`) | **ICSM Block Length** (passed as `w1` to `0x1_1CB6_7290`) | `nwa` `0x403090`, `iefwcpuicsmdrv.ko` `0x2a4` |
| `+0x1c` | `+0x14` | 12 B | `uint8_t[12]` | unused / pad | Reserved tail of 32-byte `struct icsm_block_info` (`map_flags` @ `+0x14`, Linux `mapped_va` @ `+0x18` are not copied into `desc_32B` by `nwa` `0x403068..0x403090`) | `nwa` `0x403068..0x403090` |

*(No explicit flags field exists in the 8-byte ICC header or 32-byte ICC descriptor. `CPU_Icsm_MemoryMap` uses `flags = 0x2000_0000` only locally inside Linux `nwa` at `0x4031e0`.)*

### 3.2 Out-of-Band 512-Byte `psm` Payload (at `block_pa + 0x000` in ICSM Pool 1)

| Block Offset | Size | Type | Field |
|---|---|---|---|
| `+0x000` | 4 B | `uint32_t` | `cmd` (`0x0000_0002` = `SET_SETTING`) |
| `+0x004` | 4 B | `uint32_t` | `msg_type` (`0` = Request) |
| `+0x008` | 4 B | `uint32_t` | `seq_id` |
| `+0x00c` | 4 B | `uint32_t` | `status` (`0` in request) |
| `+0x010` | 4 B | `uint32_t` | `NetType` (`0x05f` MP4, `0x0a1` MOV, `0x0ee` ProRes, `0x101` MP4 Lite) |
| `+0x014` | 4 B | `uint32_t` | `NetValue` (0-based mode index) |
| `+0x018`–`+0x1ff` | 488 B | `uint8_t[488]` | Zero-padded (or optional `value2` data from `+0x048`) |

---

## 4. Core 2 RTOS Handlers in Existing Dumps (`0x1_1CB6_7000` & `0x1_1CB6_9000`)

Searching `s5ii_core2_icc8001_8k.bin` (`0x1_1CB6_9000`–`0x1_1CB6_AFFF`) and `s5ii_core2_nwa_8k.bin` (`0x1_1CB6_7000`–`0x1_1CB6_8FFF`) recovers the exact Core 2 receive pipeline for channel `0x8001` and tag `0x0001`:

1. **Channel `0x8001` registration (`0x1_1CB6_9520`):**
   - `0x1_1CB6_9528..0x1_1CB6_9534`: calls `0x1_1D5D_9A90(ch = 0x8001 (-0x7fff), cb = 0x1_1CB6_97C0)` (literal `0x1_1CB6_9560`).
   - `0x1_1CB6_9544`: stores upper-layer callback `0x1_1CB6_98C0` at `[0x1_150C_D710]` (literal `0x1_1CB6_9568`).
2. **ICC `0x8001` RX Callback & Tag `0x0001` Handler (`0x1_1CB6_97C0`):**
   - **`0x1_1CB6_97D8..0x1_1CB6_97E0`**:
     ```asm
     11cb697d8: ldrh w1, [x0]     ; read desc_32B + 0x00 (pool_id / tag)
     11cb697dc: cmp  w1, #0x1     ; must equal 0x0001 (ICSM Pool 1 from Linux nwa)
     11cb697e0: b.eq 0x11cb697f0  ; any other value returns immediately at 0x11cb697e4
     ```
   - `0x1_1CB6_9810..0x1_1CB6_9834`: pops a free 48-byte node from `[0x1_150C_D518]` (initialized as a 10-node list at `0x1_1CB6_9480`, mirroring `nwa` `0x402ed0`) and copies `desc_32B` (`+0x00` u16, `+0x08` u64 `block_pa`, `+0x10` u64 `block_size`/pad, `+0x18` u64).
   - `0x1_1CB6_9864..0x1_1CB6_9880`: tail-calls `[0x1_150C_D710]` = **`0x1_1CB6_98C0(node, 0x20)`**, which pushes `node` onto OSAL DTQ `*[0x1_1E7D_1964]` via `0x1_1CB3_4FE0`.
3. **Core 2 RX Task & ICSM Unwrap (`0x1_1CB6_9CC0` → `0x1_1CB6_9460` → `0x1_1CB6_9610`):**
   - `0x1_1CB6_9CF0..0x1_1CB6_9CFC`: dequeues `node` from DTQ `*[0x1_1E7D_1964]`.
   - `0x1_1CB6_9D10..0x1_1CB6_9D1C`: calls `0x1_1CB6_9460(node, 0x200, &rx_info @ sp+0x38)` → ops vtable `[0x1_0FA1_5A90 + 0x38]` → **`0x1_1CB6_9610`**:
     - `0x1_1CB6_961C..0x1_1CB6_9620`: copies `pool_id = *(u16 *)(node + 0x00)` → `rx_info + 0x00` (`[sp+0x38]`).
     - `0x1_1CB6_9628..0x1_1CB6_9630`: calls `0x1_1D5D_9B50(node)` (RTOS `CPU_Icsm_GetVirtualAddress`) to map `block_pa` (`node + 0x08`) → Core 2 VA and stores it at **`rx_info + 0x08`** (`[sp+0x40]`).
     - `0x1_1CB6_9634..0x1_1CB6_9638`: copies `block_size = *(u32 *)(node + 0x10)` → **`rx_info + 0x10`** (`[sp+0x48]`).
   - `0x1_1CB6_9D20..0x1_1CB6_9D34`: invokes `[0x1_150C_D718]` = **`0x1_1CB6_7290(payload_va = [sp+0x40], block_size = [sp+0x48])`**.
   - `0x1_1CB6_9D38..0x1_1CB6_9D3C`: frees the Pool 1 block via `0x1_1CB6_9440` → ops vtable `[0x1_0FA1_5A90 + 0x30]` → **`0x1_1CB6_9670`** (unlinks from `[0x1_150C_D518]` and calls `0x1_1D5D_9B40`, RTOS `CPU_Icsm_FreeBlock`).
4. **Command Router (`0x1_1CB6_7290` → `0x1_1CB6_7180` in `s5ii_core2_nwa_8k.bin`):**
   - `0x1_1CB6_71B0`: loads `cmd = *(uint32_t *)(payload_va + 0x000)`.
   - Handles only `0x5003` (`0x1_1CB6_71AC`), `0x500D` (`0x1_1CB6_71BC`), `0x5000` (`0x1_1CB6_71C8`), and `0x500F` (`0x1_1CB6_71D0`) inline.
   - All other commands — **including `cmd = 0x0002`** — fall through to `0x1_1CB6_71DC..0x1_1CB6_7204`, which invokes `cb(payload_va)` for every subscriber registered via `0x1_1CB6_6F00` (`0x1_1CB6_7390`) in the list at `*[0x1_150C_D500]` (`0x1_142B_8DA0`).
   - The only in-dump subscriber (`0x1_1CB6_9D70`, registered at `0x1_1CB6_9E5C`) handles only `0x2007..0x200C` and `0x13001..0x13004`; no `cmd = 2` handler is present inside `s5ii_core2_nwa_8k.bin` or `s5ii_core2_icc8001_8k.bin` (that subscriber is registered externally in stock mode via `0x1_1CB6_6F00`).

*(Symmetric Core 2 → Linux TX path in `0x1_1CB6_9570` / `0x1_1CB6_95B0`: allocates from **Pool 0** (`pool_id = 0x0000`, `PA 0x4_0010_3000`), builds the identical 32-byte descriptor with `+0x00 = 0x0000`, `+0x08 = block_pa`, `+0x10 = block_size`, and sends it to Linux channel `0xC001` (`-0x3fff`) via `0x1_1D5D_9AD0`.)*
