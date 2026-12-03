# S5 II — Complete RTOS DFS Opcode & Wrapper Table (M5 SD I/O)

**Mode:** strictly offline, read-only disassembly analysis of `/tmp/dfs_api_16k.dis` (`0x1_1CF31550..0x1_1CF35550`), `/tmp/dfs_request_builder.dis` (`0x1_1CF30F30`), `s5ii_p2_11cf311f0_800.dis` (`0x1_1CF311F0..0x1_1CF31550`), `/tmp/disp_region_8k.bin` (`0x1_1E743A10` reply jump table), and `/tmp/s5ii_svc_class_16k_b.dis` (stock service-handler callers).

---

## 1. Key Global State & Architecture (`proven`)

| Address (CPU VA) | Layout / Role | Source Citation |
| :--- | :--- | :--- |
| `0x1_0FA4B26C` | `uint8_t` mode flag: `0` = Linux `dfs` IPC proxy (`0x12000` via `0x1_1CF30F30`), non-zero = direct native RTOS FAT fallback (`0x1_1CB3xxxx`). | `dfs_api_16k.dis:0x11CF32604`, `0x11CF32770`, `0x11CF328B8`, `0x11CF32A78` |
| `0x1_15D48A38` | **3-entry × `0x18`-byte volume table:** `[+0x00] = vol_handle_A (u64)`, `[+0x08] = vol_handle_B (u64)`, `[+0x10] = dev_id (u32)` (passed via `x1` to `0x1_1CF30F30`). | `dfs_api_16k.dis:0x11CF32614..0x11CF3269C` |
| `0x1_15D48678` | **60-entry (`0x3C`) × `0x10`-byte open-file handle table:** `[+0x00] = file_handle (u64)`, `[+0x08] = parent_vol_handle (u64)`. Populated by `0x1_1CF30A80` on open, freed by `0x1_1CF30B40` on close. | `dfs_api_16k.dis:0x11CF326FC`, `0x11CF32780..0x11CF327B0`, `0x11CF32858` |
| `0x1_16D4DBF8` | Special internal volume handle in `DFS_Open` (`0x1_1CF325F0`): bypasses proxy and calls native `0x1_1CB35CF0`. | `dfs_api_16k.dis:0x11CF325F0..0x11CF325FC` |
| `0x1_1CF31550` | Buffer DMA/cache helper `int prep_buf(void **buf_ptr, uint8_t mode, uint32_t size)`: if cached (`0x1_1D1E8A40`), cleans/flushes D-cache (`0x1_1D5D9760` or `0x1_1D5D9860`) and translates CPU VA → shared address (`0x1_1D1E8730`). | `dfs_api_16k.dis:0x11CF31550..0x11CF315F8` |
| `0x1_1CF39450` | Activity/busy notifier `(dev_id, state)`: read ops pass `1` before / `0` after; write/mutating ops pass `9` (`0x8\|1`) before / `8` (`0x8\|0`) after. | `dfs_api_16k.dis:0x11CF329DC..0x11CF32A14`, `0x11CF32B9C..0x11CF32BD4`, `0x11CF330C0..0x11CF330E4` |

### Reply Payload Mapping (`proven`)
- `0x1_1CF30F30` sets `req + 0xD0 = req + 0x10` (so `payload = req + 0x10`).
- Therefore `payload + 0x10 = req + 0x20` (`op`), `payload + 0x18 = req + 0x28` (`x0`), `payload + 0x20 = req + 0x30` (`x1`), `payload + 0x28 = req + 0x38` (`x2`), `payload + 0x30 = req + 0x40` (`x3`).
- Reply dispatcher `0x1_1CF311F0` (`s5ii_p2_11cf311f0_800.dis`) writes the status code (`u16`) to `req + 0xC8` (`0` = OK) and copies out-values into the caller's pointers stored in `payload + 0x18/+0x20/+0x28/+0x30/+0x40/+0x48/+0x50/+0x60/+0x70`.

---

## 2. Exact `Open` / `Read` / `Write` / `Seek` / `Close` Wrappers for `HELLO.TXT` (`proven`)

All five wrappers are called **directly by Panasonic's own service-mode handlers** in `/tmp/s5ii_svc_class_16k_b.dis` (`0x1_1FCEAE98..0x1_1FCEB2C4`), proving **service-handler invocation is natively supported and safe**.

### 2.1 `DFS_Open` — `0x1_1CF325D0` (Opcode `0x08`)
- **Signature (`proven` from `dfs_api_16k.dis:0x11CF325D0..0x11CF32704` & `s5ii_svc_class_16k_b.dis:L2915-L2925, L2947-L2953, L3145-L3152`):**
  ```c
  uint16_t DFS_Open(
      uint64_t    vol_handle,      // x0 -> req+0x28 (must match 0x1_15D48A38[i].+0x00 or +0x08)
      uint64_t   *file_handle_out, // x1 -> req+0x30 (reply 0x11CF31334 stores u64 handle here)
      const char *path,            // x2 -> req+0x38 (translated + D-cache synced via 0x11D1E8A40/730 + 0x11D5D99A0)
      uint16_t    access_mode,     // w3 (& 0xFFFF) -> req+0x40 (stock: 0 = read, 1 = write/rw)
      uint16_t    open_flags,      // w4 (& 0xFFFF) -> req+0x42 (stock: 2 = open existing, 0 = fallback, 3 = create/write)
      void       *opt_ext          // x5 -> req+0x48 (stock passes 0 / NULL)
  );
  ```
- **Observed stock service-handler flags (`s5ii_svc_class_16k_b.dis`):**
  - Read existing: `w3 = 0, w4 = 2` (`L2916-L2917`); on `0xA405`, retries with `w3 = 1, w4 = 0` (`L2948-L2949`).
  - **Create / open for write:** **`w3 = 1, w4 = 3`** (`L3146-L3147`).
- **Return:** `uint16_t` (`0` = OK; `0xA401` = invalid `vol_handle`; `0xA405` = not found / mode error). On `0`, automatically inserts `(*file_handle_out, vol_handle)` into `0x1_15D48678` via `0x1_1CF30A80`.

### 2.2 `DFS_Read` — `0x1_1CF32880` (Opcode `0x0A`, `BUSY=[1, 0]`)
- **Signature (`proven` from `dfs_api_16k.dis:0x11CF32880..0x11CF32A20` & `s5ii_svc_class_16k_b.dis:L2929-L2942`):**
  ```c
  uint16_t DFS_Read(
      uint64_t  file_handle,     // x0 -> req+0x28 (looked up in 0x1_15D48678)
      void     *buf,             // x1 -> req+0x30 (cache-synced & VA-translated via 0x1_1CF31550)
      uint32_t  byte_len,        // w2 -> req+0x38
      uint32_t *bytes_read_out,  // x3 -> req+0x40 (u32* filled by reply 0x11CF31348; NULL allowed — NOT a file offset!)
      uint8_t   flag,            // w4 (& 0xFF) -> req+0x48 (stock passes 0)
      uint8_t  *opt_mode_ptr     // x5 -> if non-NULL, *(u8*)x5 -> req+0x49 & passed to 0x11CF31550 (stock passes NULL)
  );
  ```

### 2.3 `DFS_Write` — `0x1_1CF32A40` (Opcode `0x0C`, `BUSY=[9, 8]`)
- **Signature (`proven` from `dfs_api_16k.dis:0x11CF32A40..0x11CF32BE0` & `s5ii_svc_class_16k_b.dis:L3157-L3170`):**
  ```c
  uint16_t DFS_Write(
      uint64_t    file_handle,       // x0 -> req+0x28 (looked up in 0x1_15D48678)
      const void *buf,               // x1 -> req+0x30 (cache-cleaned & VA-translated via 0x1_1CF31550)
      uint32_t    byte_len,          // w2 -> req+0x38
      uint32_t   *bytes_written_out, // x3 -> req+0x40 (u32* filled by reply 0x11CF31348; NULL allowed — NOT a file offset!)
      uint8_t     flag,              // w4 (& 0xFF) -> req+0x48 (stock passes 0)
      uint8_t    *opt_mode_ptr       // x5 -> if non-NULL, *(u8*)x5 -> req+0x49 & passed to 0x11CF31550 (stock passes NULL)
  );
  ```
- **Critical correction to `s5ii_dfs_api_map.md`:** `x3` in both `DFS_Read` and `DFS_Write` is **`uint32_t *actual_bytes_out`** (confirmed by reply handler `0x1_1CF31348`: `ldr x0, [x2, #0x30]; ldr w1, [x1, #0x8]; str w1, [x0]` and by `s5ii_svc_class_16k_b.dis:L3159, L3169` passing `sp+0x44` and comparing `*(u32*)(sp+0x44)` against `byte_len`). Passing a non-zero integer offset in `x3` would dereference it and crash!

### 2.4 `DFS_Seek` — `0x1_1CF32C10` (Opcode `0x0E`)
- **Signature (`proven` from `dfs_api_16k.dis:0x11CF32C10..0x11CF32D40` & `s5ii_svc_class_16k_b.dis:L3183-L3187`):**
  ```c
  uint16_t DFS_Seek(
      uint64_t file_handle, // x0 -> req+0x28
      int64_t  offset,      // x1 -> req+0x30
      uint16_t whence,      // w2 (& 0xFFFF) -> req+0x38 (0 = SEEK_SET)
      uint16_t flag,        // w3 (& 0xFFFF) -> req+0x3A (stock passes 0)
      void    *opt_ext      // x4 -> req+0x40 (stock passes NULL)
  );
  ```

### 2.5 `DFS_Close` — `0x1_1CF32750` (Opcode `0x09`)
- **Signature (`proven` from `dfs_api_16k.dis:0x11CF32750..0x11CF32860` & `s5ii_svc_class_16k_b.dis:L2943-L2945, L3171-L3175`):**
  ```c
  uint16_t DFS_Close(
      uint64_t file_handle, // x0 -> req+0x28
      void    *opt_ext      // x1 -> req+0x30 (stock passes NULL)
  );
  ```
- **Return:** `uint16_t` (`0` = OK). On `0`, removes `file_handle` from `0x1_15D48678` via `0x1_1CF30B40`.

---

## 3. Complete 42-Wrapper Opcode Table (`0x1_1CF31600..0x1_1CF3543C`)

| Wrapper Entry | Builder Call Site | Opcode | Handle Table | Native Fallback | Reply Copy (`0x1_1CF311F0`) | Helpers / Busy | Role (`proven` / `likely`) |
| :--- | :--- | :---: | :---: | :--- | :--- | :--- | :--- |
| `0x1_1CF31600` | `0x1_1CF3169C` | `0x2B` | `vol3` | — | status only | mutexes | `DFS_Unmount` / volume close (`likely`) |
| `0x1_1CF31DD0` | `0x1_1CF31F14`, `0x1_1CF31FD8` | `0x02` | `vol3` | `0x1_1CB35590` / `ADB0` | `memcpy 0xB0` (`[ctx+0x20]`) | `BUSY=[1,0]`, caches `0xB4` | `DFS_FindFirst` / `DFS_GetVolInfo` (`likely`) |
| `0x1_1CF320A0` | `0x1_1CF321D4` | `0x03` | `vol3` | `0x1_1CB35980` / `ADC0` | `memcpy 0xB0` (`[ctx+0x20]`) | caches `0xB4` | `DFS_FindNext` / `DFS_GetVolInfo2` (`likely`) |
| `0x1_1CF322B0` | `0x1_1CF323B8`, `0x1_1CF3244C` | `0x04` | `vol3` | `0x1_1CB38DC0` / `AE00` | `memcpy 0xB0` (`[ctx+0x20]`) | `BUSY=[1,0]` | `DFS_FindNextEx` / entry query (`likely`) |
| `0x1_1CF324F0` | `0x1_1CF32598` | `0x05` | `vol3` | `0x1_1CB35C70` | status only | — | `DFS_FindClose` / volume sync (`likely`) |
| **`0x1_1CF325D0`** | **`0x1_1CF326E8`** | **`0x08`** | **`vol3`→`file60`** | **`0x1_1CB35CF0`** | **`out u64` (`[ctx+0x20]` = `x1`)** | **`ALLOC_FH`, `PATHx1`** | **`DFS_Open` (`proven`)** |
| **`0x1_1CF32750`** | **`0x1_1CF32848`** | **`0x09`** | **`file60`** | **`0x1_1CB35FE0`** | **status only** | **`FREE_FH`** | **`DFS_Close` (`proven`)** |
| **`0x1_1CF32880`** | **`0x1_1CF32A08`** | **`0x0A`** | **`file60`** | **`0x1_1CB361F0`** | **`out u32` (`[ctx+0x30]` = `x3`)** | **`BUF_DMA`, `BUSY=[1,0]`** | **`DFS_Read` (`proven`)** |
| **`0x1_1CF32A40`** | **`0x1_1CF32BC8`** | **`0x0C`** | **`file60`** | **`0x1_1CB36460`** | **`out u32` (`[ctx+0x30]` = `x3`)** | **`BUF_DMA`, `BUSY=[9,8]`** | **`DFS_Write` (`proven`)** |
| **`0x1_1CF32C10`** | **`0x1_1CF32D38`** | **`0x0E`** | **`file60`** | **`0x1_1CB366B0`** | **status only** | — | **`DFS_Seek` (`proven`)** |
| `0x1_1CF32D60` | `0x1_1CF32E48` | `0x0F` | `file60` | `0x1_1CB36790` | `out u64` (`[ctx+0x20]` = `x1`) | — | `DFS_Tell` / `DFS_GetPos` (`likely`) |
| `0x1_1CF32E80` | `0x1_1CF32F68` | `0x10` | `vol3` | `0x1_1CB36800` | status only | `PATHx2` | `DFS_Rename` / `DFS_Move` (`likely`) |
| `0x1_1CF32FE0` | `0x1_1CF330DC` | `0x11` | `vol3` | `0x1_1CB36A40` | status only | `PATHx1`, `BUSY=[9,8]` | `DFS_Remove` / `DFS_Unlink` (`likely`) |
| `0x1_1CF33140` | `0x1_1CF331F0` | `0x12` | `vol3` | `0x1_1CB36D10` | status only | `BUSY=[1,0]` | Volume/cache read control (`unresolved`) |
| `0x1_1CF33220` | `0x1_1CF332FC` | `0x13` | `vol3` | `0x1_1CB36F90` | status only | `PATHx1` | `DFS_Mkdir` / path op (`likely`) |
| `0x1_1CF33350` | `0x1_1CF3343C` | `0x14` | `vol3` | `0x1_1CB371B0` | status only | `PATHx2` | Two-path op (e.g. copy/move dir) (`unresolved`) |
| `0x1_1CF334B0` | `0x1_1CF335A4` | `0x15` | `vol3` | `0x1_1CB37460` | status only | `PATHx2` | Two-path op (`unresolved`) |
| `0x1_1CF33620` | `0x1_1CF336EC` | `0x16` | `vol3` | `0x1_1CB37720` | status only | `PATHx1` | `DFS_Rmdir` / `DFS_Chdir` (`likely`) |
| `0x1_1CF33740` | `0x1_1CF33824` | `0x17` | `vol3` | `0x1_1CB37890` | status only | `PATHx1` | `DFS_SetAttr` / path op (`likely`) |
| `0x1_1CF33880` | `0x1_1CF33958` | `0x18` | `vol3` | `0x1_1CB37A50` | `out u32` (`[ctx+0x28]`) | `PATHx1` | `DFS_GetAttr` (`likely`) |
| `0x1_1CF339B0` | `0x1_1CF33A90` | `0x19` | `vol3` | `0x1_1CB37BB0` | status only | `PATHx1` | Path-based attr/time setter (`unresolved`) |
| `0x1_1CF33AE0` | `0x1_1CF33CCC` | `0x1A` | `vol3` | `0x1_1CB37DC0` | `out u64+u32+u64` (`+0x50/+0x60/+0x70`) | `PATHx1` | `DFS_Stat` / extended info (`likely`) |
| `0x1_1CF33E10` | `0x1_1CF33E58` | `0x1C` | `none` | `0x1_1CB39980` | status only | — | Global DFS control (`unresolved`) |
| `0x1_1CF33E90` | `0x1_1CF33F88` | `0x1E` | `file60` | `0x1_1CB38040` | `out u64` (`[ctx+0x20]` = `x1`) | — | `DFS_GetFileSize` (`likely`) |
| `0x1_1CF33FB0` | `0x1_1CF340FC`, `0x1_1CF34154` | `0x1F` | `vol3` | `0x1_1CB380B0` | `out u64` (`[ctx+0x30]`) | `PATHx1`, `BUSY=[9,8]` | `DFS_GetFreeSpace` / alloc (`likely`) |
| `0x1_1CF341F0` | `0x1_1CF34260` | `0x20` | `vol3` | `0x1_1CB384E0` | `out u32` (`[ctx+0x20]`) | — | Volume status/flags getter (`likely`) |
| `0x1_1CF342C0` | `0x1_1CF3430C` | `0x21` | `none` | `0x1_1CB38520` | `out u64` (`[ctx+0x20]`) | — | Global handle/version getter (`unresolved`) |
| `0x1_1CF34330` | `0x1_1CF34380` | `0x26` | `none` | `0x1_1CB38560` | `memcpy 0x74` (`[ctx+0x20]`) | — | Card/DFS info struct (`0x74` B) (`likely`) |
| `0x1_1CF343A0` | `0x1_1CF344E8` | `0x27` | `vol3` | `0x1_1CB385E0` | `out u32` (`[ctx+0x48]`) | `BUF_DMA` | Raw sector/dir read (`likely`) |
| `0x1_1CF34510` | `0x1_1CF34670` | `0x28` | `vol3` | `0x1_1CB38780` | `out u32` (`[ctx+0x40]`) | `BUF_DMA` | Raw sector/dir write (`likely`) |
| `0x1_1CF346A0` | `0x1_1CF34744`, `0x1_1CF34768` | `0x5E`, `0x29` | `none` | `0x1_1CB3AC80` | `out u64` (`[ctx+0x18]`) | init + mount | `DFS_Mount` / `DFS_OpenVolume` (`likely`) |
| `0x1_1CF34930` | `0x1_1CF349D8` | `0x2A` | `vol3` | `0x1_1CB39470` | status only | — | Volume sync/flush (`likely`) |
| `0x1_1CF34A30` | `0x1_1CF34B08` | `0x2C` | `vol3` | `0x1_1CB395A0` | status only | `BUSY=[9]`, label string | `DFS_Format` / `DFS_SetVolumeLabel` (`likely`) |
| `0x1_1CF34B90` | `0x1_1CF34C30` | `0x2F` | `vol3` | `0x1_1CB396A0` | status only | — | Volume control (`unresolved`) |
| `0x1_1CF34C60` | `0x1_1CF34C9C` | `0x30` | `none` | `0x1_1CB39770` | status only | — | Global DFS control (`unresolved`) |
| `0x1_1CF34CC0` | `0x1_1CF34D68` | `0x36` | `vol3` | `0x1_1CB39A10` | `out u8` (`[ctx+0x20]`) | — | Volume write-protect/ready flag (`likely`) |
| `0x1_1CF34D90` | `0x1_1CF34E30` | `0x37` | `vol3` | `0x1_1CB39AB0` | status only | — | Volume control (`unresolved`) |
| `0x1_1CF34E60` | `0x1_1CF34F58` | `0x38` | `file60` | `0x1_1CB39B90` | status only | — | `DFS_Truncate` / `DFS_Flush` (`likely`) |
| `0x1_1CF34F90` | `0x1_1CF350A4` | `0x3A` | `vol3`→`file60` | `0x1_1CB39E40` | `out u64` (`[ctx+0x20]`) | `ALLOC_FH`, `PATHx1` | `DFS_OpenEx` (7 args, extra `u32` at `+0x50`) (`proven` structure) |
| `0x1_1CF35130` | `0x1_1CF35218` | `0x3B` | `file60` | `0x1_1CB3A060` | status only | — | Extended file handle op (`unresolved`) |
| `0x1_1CF35250` | `0x1_1CF35330` | `0x3C` | `file60` | `0x1_1CB3A0E0` | status only | `FREE_FH` | `DFS_CloseEx` (`proven` structure) |
| `0x1_1CF353B0` | `0x1_1CF3543C` | `0x3D` | `none` | `0x1_1CB3A180` | status only | — | Global DFS control (`unresolved`) |

---

## 4. Two Tiny Pre-Flight Read-Only Peeks Before `HELLO.TXT`

Before running the first `HELLO.TXT` write payload from the service handler, take two tiny read-only peeks (both in mapped `L2[8]` RAM):
1. **`0x1_15D48A38` (`72 B`)** — live 3-entry volume table (`[+0x00]` / `[+0x08]` gives the mounted SD card's exact `vol_handle` to pass as `x0` to `DFS_Open`, plus `0x1_0FA4B26C` `1 B` to confirm proxy vs. native mode).
2. **`0x1_1FD75F38` (`64 B`)** — the exact path string literal passed by Panasonic's own service handler to `DFS_Open` (`s5ii_svc_class_16k_b.dis:L3149`), confirming exact path syntax (e.g., `"/HELLO.TXT"` vs `"\\HELLO.TXT"` vs `"A:\\HELLO.TXT"`).
