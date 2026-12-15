# `/usr/pvc/bin/psm` Video-Mode Table & Outbound IPC Trace

Static, read-only analysis of `/usr/pvc/bin/psm` (extracted copy at `/tmp/rfs2-menu/usr/pvc/bin/psm`, AArch64 ELF64, non-PIE) and companion binaries `nwa`, `nws`, and `libpvc.so`. All virtual addresses (VA) and ELF file offsets below were verified directly against the binary and disassembly.

---

## 1. ELF64 Memory Map of `/usr/pvc/bin/psm`

| Segment / Section | Virtual Address | File Offset | Size | Mapping Rule |
|---|---|---|---|---|
| `LOAD[2]` (`R-X`) | `0x400000`–`0x4a1eac` | `0x000000` | `0x0a1eac` | `file_off = VA - 0x400000` |
| `.text` | `0x4042a0`–`0x46cce4` | `0x0042a0` | `0x068a44` | `file_off = VA - 0x400000` |
| `.rodata` | `0x46ccf8`–`0x4a1ea8` | `0x06ccf8` | `0x0351b0` | `file_off = VA - 0x400000` |
| `LOAD[3]` (`RW-`) | `0x4b2d48`–`0x4e9198` | `0x0a2d48` | `0x005aa0` (file) / `0x036450` (mem) | `file_off = VA - 0x410000` |
| `.data` | `0x4b3638`–`0x4b87e8` | `0x0a3638` | `0x0051b0` | `file_off = VA - 0x410000` |
| `.bss` | `0x4b87e8`–`0x4e9198` | `0x0a87e8` (nobits) | `0x0309b0` | zero-initialized |

---

## 2. Recovered Video-Mode Tables

`psm` maintains **two** video-mode lookup structures:

### 2.1 Primary JSON Mode-ID Table (`.rodata`)

Referenced by `PsmCmd_JsonSetsetting_VideoQuality` (`0x427010`, function name string at `VA 0x475d30` / file `0x075d30`):

- **Table base:** `VA 0x475200` (file offset `0x075200`), formed at `0x427014..0x42701c` (`adrp x3, 0x474000; add x3, x3, #0xc50; add x3, x3, #0x5b0`).
- **Entry count:** `179` (`0xb3`), bounded at `0x427078` (`cmp x0, #0xb3; b.eq 0x427138`).
- **Table span:** `VA 0x475200`–`0x475d2f` (file `0x075200`–`0x075d2f`, `2864` bytes).
- **Record stride:** `0x10` (16 bytes), computed at `0x427074` (`lsl x1, x0, #4`) and `0x427094` (`add x2, x2, x0, lsl #4`).
- **String-pointer encoding:** Raw absolute 64-bit little-endian virtual address pointing to a NUL-terminated ASCII string in `.rodata` (`VA 0x479408` `"mp4lite_30p_50mbps_3_8k_10bit"` through `VA 0x47aa10` `"prores_c24p_121mbps_422_10bit"`).
- **Numeric mode ID range:** `0x0012`–`0x0348` (all 179 IDs are unique; index `0` is preloaded as `0x347` at `0x42703c`).
- **Per-entry flags:** **None.** The 16-byte record holds only `{id, name_ptr}` with no inline bitmask or flags field.

| Offset | Size | Type | Meaning | Verification |
|---|---|---|---|---|
| `+0x00` | 8 B | `uint64_t` (LE) | Numeric JSON `mode_id` | Loaded at `0x427080` (`ldr x1, [x1, x3]`), compared at `0x427084` (`cmp x1, x2`) |
| `+0x08` | 8 B | `const char *` (abs VA) | Mode string pointer into `.rodata` | Loaded at `0x4270a8` (`ldr x2, [x2, #0x5b8]`, where `0x474c50 + 0x5b8 = 0x475208`) |

Full 179-row dump: `psm_mode_table.tsv` (columns: `id_hex`, `name`, `record_offset`, `format`, `resolution`, `fps`, `bitrate`, `flags`).

### 2.2 Master `NetType` / `NetValue` Translation Table (`.rodata` + `.data`)

The JSON `mode_id` from `0x475200` is **never placed directly on the wire**. Instead, `PsmCmd_JsonSetsetting_VideoQuality` formats `"mode=setsetting&type=videoquality&value=%s"` and calls `0x42bfa8`, which translates `(type, value)` into a `(NetType, NetValue)` enum pair using the master setting table:

- **Table base:** `VA 0x47b7d0` (file offset `0x07b7d0`).
- **Entry count:** `264` (`0x108`, indices `0..263`), scanned **backwards** from `w19 = 263` down to `0` at `0x42c070..0x42c0bc` (`x20` starts at `0x47b7d0`, decremented by `0x18` per step, reading `type` at `[x20, #0x18c0]` and `values` at `[x20, #0x18c8]`; note `264 * 0x18 = 0x18c0`, so first iteration reads `0x47b7d0 - 0x18 + 0x18c0 = 0x47d078`, entry `263`).
- **Table span:** `VA 0x47b7d0`–`0x47d08f` (file `0x07b7d0`–`0x07d08f`).
- **Record stride:** `0x18` (24 bytes):
  - `+0x00` (`const char *`, abs VA): CGI `type=` key string.
  - `+0x08` (`const char **`, abs VA into `.data`): NULL-terminated array of `const char *` value strings; linearly scanned by `0x42b9f0` (`strcmp` loop `0x42ba20..0x42ba34`), returning the 0-based index (`NetValue`).
  - `+0x10` (`uint64_t`): slot count (`len(values) + 1`, including the trailing `NULL`).

Ten `NetType` entries carry `type == "videoquality"` (585 value strings total; because `0x42bfa8` scans `263 → 0`, the highest matching `NetType` wins):

| `NetType` (hex / dec) | Table Record VA / File Off | `.data` Array VA / File Off | Strings / Cap | Prefix Family | Used by `0x475200` |
|---|---|---|---|---|---|
| `0x101` (`257`) | `0x47cfe8` / `0x07cfe8` | `0x4b51b8` / `0x0a51b8` | 4 / 5 | `mp4lite_*` | 2 modes |
| `0x0f6` (`246`) | `0x47cee0` / `0x07cee0` | `0x4b56d0` / `0x0a56d0` | 12 / 13 | `hdmi_raw_mov_*` | 0 (CGI only) |
| `0x0ee` (`238`) | `0x47ce20` / `0x07ce20` | `0x4b51e0` / `0x0a51e0` | 59 / 60 | `prores_*` | 42 modes |
| `0x0d3` (`211`) | `0x47cb98` / `0x07cb98` | `0x4b53c0` / `0x0a53c0` | 3 / 4 | `mp4hevc_*` | 0 (CGI only) |
| `0x0a2` (`162`) | `0x47c700` / `0x07c700` | `0x4b53e0` / `0x0a53e0` | 93 / 94 | `mp4ed_*` | 0 (CGI only) |
| `0x0a1` (`161`) | `0x47c6e8` / `0x07c6e8` | `0x4b5738` / `0x0a5738` | 254 / 255 | `mov_*` | 122 modes |
| `0x08c` (`140`) | `0x47c4f0` / `0x07c4f0` | `0x4b6c08` / `0x0a6c08` | 2 / 3 | legacy `mp4_24p*` | 0 (CGI only) |
| `0x05f` (`95`) | `0x47c0b8` / `0x07c0b8` | `0x4b7430` / `0x0a7430` | 61 / 62 | `mp4_*` | 13 modes |
| `0x05e` (`94`) | `0x47c0a0` / `0x07c0a0` | `0x4b7620` / `0x0a7620` | 21 / 22 | `avchd_*` | 0 (CGI only) |
| `0x000` (`0`) | `0x47b7d0` / `0x07b7d0` | `0x4b7ca0` / `0x0a7ca0` | 76 / 77 | legacy `avchd_*`/`mp4_*` | 0 (shadowed/legacy) |

All 179 entries in `0x475200` resolve cleanly via `0x42bfa8` into `NetType` ∈ `{0x05f, 0x0a1, 0x0ee, 0x101}` with `NetValue` ∈ `0x00..0xfd`.

---

## 3. Outbound Function Call Chain (`psm` → `nwa` → Core 2 RTOS)

### 3.1 Entry Path A — JSON Setting API (`PsmCmd_JsonSetsetting_VideoQuality`)

1. **JSON setting dispatcher (`0x42870c`–`0x4288b8`):**
   - `0x42870c..0x428724`: compares incoming JSON key (`x21`) against `"videoquality"` (`VA 0x46e698`, file `0x06e698`) via `strcmp@plt` (`0x403ee0`). On match, branches to `0x4288a8`.
   - `0x4288a8..0x4288b4`: loads `mode_id` into `x2` (`[x29, #0x70]`), `client_fd` into `w1` (`w27`), `req_ctx` into `x0` (`x22`), and calls `0x427010`.
2. **Mode-ID lookup & CGI query formatting (`0x427010`–`0x42710c`):**
   - `0x427014..0x427088`: linear scan of `0x475200[0..178]` (`stride 0x10`) comparing `entry.id` against `x2` (`mode_id`).
   - `0x42709c..0x4270ac`: calls `sprintf@plt` (`0x404110`) with format string `"mode=setsetting&type=videoquality&value=%s"` (`VA 0x478218`, file `0x078218`) and `entry.name` (`[x2, #0x5b8]`) into stack buffer `[x29 + 0x40]`.
   - `0x427100..0x42710c`: calls `0x42bfa8(query=[x29+0x40], out_NetType=&[x29+0x38], out_NetValue=&[x29+0x3c])`.
3. **`(type, value)` → `(NetType, NetValue)` translation (`0x42bfa8`–`0x42c1ec`):**
   - `0x42bfc8..0x42bfd8`: calls `0x4352c0(query, "type" @ 0x47ddc8, buf=[x29+0x30], 31)`.
   - `0x42c050..0x42c064`: calls `0x4352c0(query, "value" @ 0x47d1b8, buf=[x29+0x50], 128)`.
   - `0x42c070..0x42c0bc`: scans `0x47b7d0` backwards (`w19 = 263..0`), matching `strcmp(entry.type, "videoquality") == 0` (`0x42c09c`) and calling `0x42b9f0(entry.values, value_str)` (`0x42c0b4`).
   - `0x42c1d8..0x42c1e4`: stores `w19` (`NetType`) into `[x22]` (`[x29+0x38]`) and `w0` (`NetValue`) into `[x21]` (`[x29+0x3c]`), returning `0`.
4. **`evtpack` initialization & payload population (`0x427174`–`0x4271dc`):**
   - `0x427174..0x427190`: calls `0x469188(evtpack=[x29+0xc0], cmd=2, req_ctx=x19, client_fd=w20, cb=0x426280, user_arg=0)`.
   - `0x4691c0..0x4691f0`: zeroes `0x420` (1056) bytes at `evtpack`, copies `0x200` B `req_ctx` to `evtpack+0x000`, writes `cmd = 2` at `evtpack+0x200`, `msg_type = 0` at `evtpack+0x204`, `cb = 0x426280` at `evtpack+0x400`, `user_arg = 0` at `evtpack+0x408`, and `client_fd` at `evtpack+0x410`.
   - `0x4271c0..0x4271c8`: loads `(NetType, NetValue)` from `[x29+0x38..0x3c]` and writes:
     - `NetType` (`u32`) → `[x29 + 0x2d0]` = **`evtpack + 0x210`** = **`wire + 0x10`**
     - `NetValue` (`u32`) → `[x29 + 0x2d4]` = **`evtpack + 0x214`** = **`wire + 0x14`**
   - `0x4271d0..0x4271d4`: calls `0x4583d0(0)` to fetch socket fd for slot `0` (`/tmp/unix_sockstream_nwa`).
   - `0x4271d8..0x4271dc`: calls `0x468e58(fd, evtpack=[x29+0xc0])` (`PsmReq_EvtSend`).

### 3.2 Entry Path B — HTTP CGI (`cam.cgi?mode=setsetting&type=videoquality&value=<name>`)

Converges onto the exact same wire message and socket:

- `0x435c78..0x435c84` and `0x436540..0x43654c`: call `0x42bfa8(query, &[x29+0x48], &[x29+0x4c])`.
- `0x43658c..0x4365a8`: calls `0x40e100(req_ctx, client_fd, NetType, NetValue, value2=NULL)`.
- `0x40e120`: masks `w20 = NetValue & 0xFF` (safe for all current video modes since max `NetValue` is `0xfd`).
- `0x40e12c..0x40e144`: calls `0x469188(evtpack=[x29+0x110], cmd=2, req_ctx, client_fd, cb=0x40c050, user_arg=0)`.
- `0x40e188..0x40e18c`: writes `NetType` at `[x29+0x320]` (`evtpack + 0x210` = `wire + 0x10`) and `NetValue & 0xFF` at `[x29+0x324]` (`evtpack + 0x214` = `wire + 0x14`). When `value2 == NULL`, `0x40e208` clears `[x29+0x358]` (`evtpack + 0x248` = `wire + 0x48`); if `value2 != NULL`, `0x40e1a0` parses sub-parameters via `NETUTIL_DivideValue@plt`.
- `0x40e218..0x40e224`: calls `0x4583d0(0)` then `0x468e58(fd, evtpack=[x29+0x110])`.

### 3.3 Queueing, Epoll Dispatch, and Unix Socket Transmission

1. **`PsmReq_EvtSend` (`0x468e58`–`0x468e98`):**
   - `0x468e70..0x468e78`: calls `0x41cff0()` which atomically increments `*(uint32_t *)0x4ba7c8` (`0x41cff0..0x41cffc`) and writes `seq_id` to `evtpack + 0x208` (`wire + 0x08`).
   - `0x468e74..0x468e80`: calls `0x422230(fd, evtpack + 0x200)` to enqueue the 512-byte wire payload.
   - `0x468e84..0x468e88`: calls `0x468d78(evtpack)` (`PsmReq_EvtListAdd`), which allocates `0x420` B via `0x41d008`, `memcpy`s `evtpack`, sets `node+0x418 = NULL`, and appends it to the pending-reply list headed at **`0x4e90e8`** (`0x468dac..0x468ddc`). When RTOS replies, the reply dispatcher matches `(seq_id, cmd)` and invokes `evtpack+0x400` (`0x426280` for JSON, `0x40c050` for CGI).
2. **TX Queue Enqueue (`0x422230`–`0x4222c4`):**
   - `0x42224c..0x422264`: allocates and zeroes a `0x210`-byte (528 B) TX node via `0x41d008`.
   - `0x422268..0x42227c`: stores `fd` at `node+0x00`, `memcpy`s the `0x200`-byte wire message (`evtpack+0x200`) to `node+0x08`, and sets `node+0x208 = NULL`.
   - `0x422280..0x4222b0`: appends `node` to the singly linked TX list headed at **`0x4d0118`**.
3. **Epoll Main Loop (`0x4044a0`–`0x40459c`) → `EPOLLOUT` TX Flush (`0x456e90`–`0x456f50` / `0x4572c0`–`0x457350`) → `send()` (`0x458070`–`0x458098`):**
   - Before `epoll_wait`, the main loop (`0x4044cc..0x4044d8`) calls each socket descriptor's `+0x38` hook (`0x4574c8` for `nwa`). `0x4574c8` calls `0x422330(fd)` (`0x45751c`) to check if a TX node is queued for `fd` and arms `EPOLLOUT`.
   - On `EPOLLOUT` (`events & 0x4`, checked by `tbz w1, #0x2` at `0x456eec`), the main loop invokes the descriptor's `+0x50` handler (`0x456e90`, stored at `0x4b8540` for `nwa`):
     - `0x456ef4`: `node = 0x422330(fd)` (find head TX node for `fd`).
     - `0x456f00..0x456f08`: calls `0x458070(fd, node + 0x08)`.
     - `0x45808c..0x458094`: executes **`send(fd, msg, 0x200, 0)`** via `send@plt` (`0x403dd0`).
     - `0x456f40..0x456f44`: on success (`0x45809c: cmp w0, #0x200`), unlinks and frees `node` via `0x422368(node)`.

### 3.4 Target Socket Identification (Why `nwa`, Not `nws`)

`psm` resolves the destination fd with `0x4583d0(0)` (`0x4271d4` and `0x40e21c`), which reads `((int32_t *)0x4e9000)[slot]` (`0x4583d8..0x4583e0`).

| Slot | `.data` Descriptor VA / File Off | State Struct VA | Slot Init in `main()` | Unix Socket Path (`.rodata` VA / File Off) | Role |
|---|---|---|---|---|---|
| **`0`** | `0x4b84f0` / `0x0a84f0` | `0x4e8f90` | `0x404370` (`x11 = 0x4e8ee8 + 0xa8`), `0x404410` (`*(u32*)0x4e8f94 = 0`) | `"/tmp/unix_sockstream_nwa"` (`0x491368` / `0x091368`) | **Camera setting/control IPC (`cmd=2` goes here)** |
| `1` | `0x4b8548` / `0x0a8548` | `0x4e8fa0` | `0x404320` (`x10 = 0x4e8ee8 + 0xb8`), `0x4043ec..0x4043f0` (`*(u32*)0x4e8fa4 = 1`) | `"/tmp/unix_sockstream_nws_psm"` (`0x491388` / `0x091388`) | Supervisor/service control (`nws`) only; not used by `SET_SETTING` |

During startup (`0x404478..0x404484`), `psm` invokes `+0x28` (`0x4575a0`) on `0x4b84f0`:
- `0x4575ec`: connects to `/tmp/unix_sockstream_nwa` via `0x457cd8`.
- `0x457600..0x457604`: stores `fd` into `0x4e9000[0]` via `0x458370(slot=0, fd)`.
- `0x45762c..0x457650`: because `slot == 0`, calls `PVC_NetEvt_sendFilter@plt(fd, 1)` (`0x403e30`), subscribing `psm` to `nwa` event group `0` (covering `cmd = 0x0002`, where `cmd >> 12 == 0`).

### 3.5 Downstream `nwa` → Core 2 RTOS Handoff

In `extracted/rfs1/nwa` (`/tmp/nwa.dis`):
- Upon receiving the 512-byte packet over `/tmp/unix_sockstream_nwa`, `nwa` allocates a 512-byte shared-memory block from ICSM Pool 1 (`PA 0x4_0010_4000`) via `CPU_Icsm_GetBlock@plt` (`0x4030cc` → `0x401610`), copies the 512-byte message verbatim, and sends a 32-byte ICC descriptor to Core 2 RTOS channel `0x8001` via `CPU_Icc_Write@plt` (`0x403094` → `0x401840`).

---

## 4. Byte-Level Message & Buffer Layouts

### 4.1 Internal `evtpack` Structure (`0x420` = 1056 bytes)

Allocated on stack (`[x29+0xc0]` in `0x427010`, `[x29+0x110]` in `0x40e100`) and cloned onto the pending-reply list `0x4e90e8` by `0x468d78`:

| `evtpack` Offset | Size | Type | Field | Populated By |
|---|---|---|---|---|
| `+0x000`–`+0x1ff` | 512 B | `uint8_t[512]` | Saved incoming client `req_ctx` | `0x4691cc..0x4691d8` (`memcpy`) |
| `+0x200`–`+0x3ff` | 512 B | `uint8_t[512]` | **Outbound wire message (`wire[0x000..0x1ff]`)** | `0x4691dc`, `0x4691f0`, `0x4271c4..c8` / `0x40e188..8c`, `0x468e78` |
| `+0x400` | 8 B | `void (*)(...)` | Reply callback (`0x426280` JSON / `0x40c050` CGI) | `0x4691e4` |
| `+0x408` | 8 B | `void *` | `user_arg` (`0`) | `0x4691e8` |
| `+0x410` | 4 B | `int32_t` | `client_fd` (HTTP/JSON client socket) | `0x4691ec` |
| `+0x414` | 4 B | `uint32_t` | Zero padding | `0x4691c8` (`memset`) |
| `+0x418` | 8 B | `struct evtpack *` | Singly linked list `next` pointer (`0x4e90e8` list) | `0x468da8` / `0x468ddc` |

### 4.2 TX Queue Node (`0x210` = 528 bytes)

Allocated by `0x422230` (`0x42224c..0x42227c`) and linked onto `0x4d0118`:

| Node Offset | Size | Type | Field |
|---|---|---|---|
| `+0x000` | 4 B | `int32_t` | Destination socket `fd` (`0x4e9000[0]` = `/tmp/unix_sockstream_nwa`) |
| `+0x004` | 4 B | `uint32_t` | Zero padding (`str w21, [x0], #8` at `0x422274`) |
| `+0x008`–`+0x207` | 512 B | `uint8_t[512]` | Copy of `evtpack + 0x200` (passed to `send()` at `0x456f00..0x456f08`) |
| `+0x208` | 8 B | `struct tx_node *` | Singly linked list `next` pointer (`0x42227c`, `0x4222a0`) |

### 4.3 On-the-Wire 512-Byte Packet (`send(fd, msg, 0x200, 0)` on `/tmp/unix_sockstream_nwa`)

Little-endian, fixed `0x200` (512) bytes (`evtpack + 0x200` / `tx_node + 0x008`):

| Wire Offset | `evtpack` Offset | Size | Type | Value (Request) | Field & Meaning | Exact Instruction(s) |
|---|---|---|---|---|---|---|
| **`+0x000`** | `+0x200` | 4 B | `uint32_t` | `0x0000_0002` | **Command ID** (`SET_SETTING`; group `cmd >> 12 = 0`) | `0x427188` / `0x40e130` (`mov w1, #2`), stored at `0x4691dc` |
| **`+0x004`** | `+0x204` | 4 B | `uint32_t` | `0x0000_0000` | **Subcommand / Msg Type** (`0` = Request, `1` = Reply, `2` = Event) | `0x4691f0` (`str wzr, [x19, #0x204]`) |
| **`+0x008`** | `+0x208` | 4 B | `uint32_t` | `++[0x4ba7c8]` | **Sequence ID** (monotonic counter matching replies) | `0x41cff0..0x41cffc`, stored at `0x468e78` |
| **`+0x00c`** | `+0x20c` | 4 B | `uint32_t` | `0x0000_0000` | **Status / Result** (`0` in request; RTOS status code in reply, read at `0x426294` / `0x40c08c`) | Zeroed at `0x4691c8` |
| **`+0x010`** | `+0x210` | 4 B | `uint32_t` | `NetType` | **Setting Group Enum** from `0x47b7d0` (`0x05f` MP4, `0x0a1` MOV, `0x0ee` ProRes, `0x101` MP4 Lite) | `0x4271c4` (JSON) / `0x40e188` (CGI) |
| **`+0x014`** | `+0x214` | 4 B | `uint32_t` | `NetValue` | **Selected Mode Index** (0-based index into `NetType`'s `.data` `char*[]` array; `& 0xFF` in CGI `0x40e120`, full `u32` in JSON `0x4271c8`) | `0x4271c8` (JSON) / `0x40e18c` (CGI) |
| `+0x018`–`+0x047` | `+0x218`–`+0x247` | 48 B | `uint8_t[48]` | `0x00` | Zero-filled (unused for `videoquality`) | Zeroed at `0x4691c8` |
| `+0x048`–`+0x1ff` | `+0x248`–`+0x3ff` | 440 B | `uint8_t[440]` | `0x00` | Zero-filled for `videoquality` (optional `value2` fields in `0x40e194..0x40e208` when `value2 != NULL`) | Zeroed at `0x4691c8` (`strb wzr, [x29, #0x358]` at `0x40e208`) |

**Concrete example — selecting `id_hex = 0x029b` (`prores_60p_1944mbps_c4k_422_hq_10bit`, record `0x075bb0`):**
- `0x427010` matches `0x475bb0` → `"prores_60p_1944mbps_c4k_422_hq_10bit"`.
- `0x42bfa8` resolves `NetType = 0x0000_00ee` (`0x47ce20`, array `0x4b51e0`) and `NetValue = 0x0000_0011` (index 17).
- First 24 bytes sent over `/tmp/unix_sockstream_nwa` (little-endian):
  ```text
  +0x00: 02 00 00 00  00 00 00 00  <seq_id le32>  00 00 00 00
  +0x10: ee 00 00 00  11 00 00 00  00 00 00 00    00 00 00 00  ... (padded with 0x00 to 0x200 bytes)
  ```

---

## 5. `0x11F2xx` Event IDs Check

A full binary scan for all 256 32-bit little-endian values `0x0011F200`–`0x0011F2FF` across the Linux PVC/network binaries returned **zero matches**:

| Binary | Path | `0x11F200`–`0x11F2FF` Matches (LE32) |
|---|---|---|
| `psm` | `/tmp/rfs2-menu/usr/pvc/bin/psm` | `0` |
| `nws` | `extracted/rfs2/nws` | `0` |
| `nwa` | `extracted/rfs1/nwa` | `0` |
| `libpvc.so` | `extracted/rfs1/libpvc.so` | `0` |

**Conclusion:** `0x11F2xx` event IDs do **not** appear anywhere on the `psm` → `nwa` / `nws` / `libpvc` path. On this platform, `0x11F202`–`0x11F214` belong exclusively to the RTOS USB service-mode (`04DA:2370`) callback path (`evm_usbif.c`), not the Linux `psm` setting protocol (`cmd = 0x0002`, `NetType` @ `+0x10`, `NetValue` @ `+0x14`).
