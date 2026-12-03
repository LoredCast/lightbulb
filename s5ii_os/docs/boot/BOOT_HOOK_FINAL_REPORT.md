# Boot Hook Final Report — Panasonic DC-S5 II (`MC8223`, FW 3.7)

**Classification:** host-side static analysis only. No camera, USB, PTP, `rig`,
`rigctl`, or device access. No flash, EEPROM, calibration, boot-chain, or
`rtdump.bin` modification. No write experiment was executed.

**Date:** 2026-11-28  
**Target:** DC-S5 II (`MC8223`), stock firmware 3.7  
**Primary artifacts:** `S5m2_V37.bin`, `S5m2XV27.bin`,
`s5ii_08200000_256k.bin`, `s5ii_08400000_64k.bin`,
`dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin` +
`s5ii_rtdump_full_ranges.json`, the service-mode dumps
(`s5ii_svc_*`, `s5ii_master_dispatch_16k.bin`, `s5ii_opcode_jtbl.bin`), and the
extracted Linux rootfs/daemons. Tools: `rtdump_index.py`, `rtdump_xrefs.py`,
`llvm-objdump`, local Python.

**Confidence tags:** `proven` = directly read from the cited file offset/VA or
directly computed from it; `inferred` = follows from cited evidence but is not
directly observed; `unknown` = no sufficient host-side artifact.

---

## 0. Bottom line

| Question | Verdict | Key evidence |
|---|---|---|
| **Boot chain** | Reconstructed from EL3 `loader1` through the RTOS stage-1 and the Core 3 Linux entry. `loader1` reads a 2 KiB boot header from NAND sector 0, copies a **1.64 MiB RTOS stage-1** to `0x4_0F926000`, and erets to it. It stages the second-stage app manifest/image at `0x4_2D0E_0000`; it does **not** copy the Linux images in its main path. | §2; `0x082020A8`, `0x08202150`, `0x08202210`, `0x0820228C`, `0x0840C990` |
| **Boot-time authentication** | **None found.** `loader1` has no AES/SHA/ECDSA instructions or constants and performs only range validation. The RTOS stage-1 has no SHA-256/AES/CRC tables. The full 261 MB dump contains one SHA-256 K table, one IEEE CRC32 table, and one AES S-box, all in the `.UPD` update module; they are not used by the boot path. | §3; `s5ii_08200000_256k.bin`, full `rtdump.bin` scan |
| **`.UPD` package verification** | **Exists and is strong:** CRC32 over `0x200..EOF`, ECDSA P-256 `(r‖s)` at `+0x220`, AES-CTR-class per-partition encryption with 12-byte nonces at `+0x4C`, SHA-256 plaintext digests at `+0x2C`. This is **package/update-path** verification, not boot-time content verification. | §3.2; `S5m2_V37.bin` header + `lumix-fullframe-reverse/docs/en/03-crypto-analysis.md` |
| **Earliest service vs normal fork** | **Not extractable exactly.** The loader and load table are identical for both modes. The earliest *observed* divergence is the Linux `usbd` gadget-profile selection (`0x404D18` / `0x4022E4`), driven by a 120-byte ICC config message. The producer of that message (the key-combo decision) lies outside every available dump. | §4; `extracted/rfs2/usbd` |
| **SD body-code autoload** | **No execution path found.** SD **data** reads occur in the app-start/lens/GOT and update modules, but no `DFS_Read`→`blr`/`ic iallu` code-loading path was found in the audited RTOS/Linux surfaces. | §5 |
| **Candidate hook sites after the fork** | Three ranked sites: (H1) op `0x66` handler/cave, (H2) `TSK4302` input hook, (H3) `DFS_Open` wrapper. Cave/cache/SD/recovery details in §6. **Warning:** clean `SVCWIN.BIN` has a zero 720 B cave, but `SVCWIN_raw.BIN` has 495/720 nonzero bytes and the archived dispatch dump has code/data there. Full stock-byte backup/restore is mandatory. | §6 |
| **Persistent `fmt=9` / `0x01EF`** | Live fields located (`0x1_1609_1ADA`, `0x1_1609_258E/2594`); the persistent store was subsequently located by the parallel persistence track in **`eep_ow`**, not `eep_fix`/`menu_save`: `eep_ow+0xF0C6` (fmt), `eep_ow+0xFB80` (ProRes quality), mirrors `0x1_0F81_F0C6`/`0x1_0F81_FB80`. See the postscript below and `PERSIST_SETTING_FINAL_REPORT.md`. | §7 |
| **Write-dependent limit** | Whether the RTOS stage-1 reloads the app region on a warm resume and whether a Service-Mode hook survives a normal switch require a live/volatile marker experiment. The persistent-store field itself is code-proven; only the physical EEPROM flush needs a write. | §8–§9 |

> **Postscript (same day):** §7 below was written before the persistence track
> completed. Its “persistent store not extractable” conclusion is superseded by
> [`PERSIST_SETTING_FINAL_REPORT.md`](../codec/PERSIST_SETTING_FINAL_REPORT.md), which
> identifies `eep_ow+0xF0C6` / `eep_ow+0xFB80` and the cold-boot restore
> `0x1D0408A0`. The boot-chain, authentication, SD-autoload, fork, and hook-site
> conclusions in this report are unaffected.

---

## 1. Method and artifact state

### 1.1 What was read

- EL3 `loader1` (`s5ii_08200000_256k.bin`, base `0x0820_0000`) and the boot
  SRAM dump (`s5ii_08400000_64k.bin`, base `0x0840_0000`).
- The 261,100,784-byte RTOS image `rtdump.bin` with its 64-chunk VA map
  (`program` / `bss` / `heap` / `app`), using the read-only `RtdumpIndex`.
- The service-mode dumps and opcode table.
- Extracted Linux binaries (`usbd`, `nwa`, `ua`, `ua_p2`, `nws`, `cam.fcgi`)
  and 49/49 `/etc/init.d/*` scripts recovered from the live rootfs1.
- `.UPD` container headers and the 58-entry partition table of `S5m2_V37.bin`.

### 1.2 Artifact coverage and state (important)

`rtdump.bin` spans:

| Range | VA start | VA end | Bytes | Notes |
|---|---|---|---|---|
| `program` | `0x1_0F92_6000` | `0x1_1464_E280` | `0x4D28280` | RTOS code/data |
| `bss` | `0x1_1464_E280` | `0x1_17D3_4800` | — | RTOS BSS |
| `heap` | `0x1_17D3_4800` | `0x1_1C24_0500` | — | RTOS heap |
| `app` | `0x1_1CA3_9000` | `0x1_1FCD_0000` | `0x2D17000` | Panasonic app/postboot code |

**Gap A:** `0x1_1C24_0500 .. 0x1_1CA3_9000` (~8.4 MB) is not dumped.  
**Gap B:** above `0x1_1FCD_0000` is not dumped. The 04DA:2370 dispatcher
(`0x1_1FCF_2230`), its opcode table (`0x1_1FD7_6120`), and TSK1155/1156
(`0x1_1FD0_1980/1A20`) sit **immediately above** the dump end.

**The dump is a patched Service-Mode image, not a clean stock reference:**

- `0x1_1D0A_BA10` (TSK4302 site A) reads `0x94B11218` = `bl 0x1_1FCF_0270`,
  not the stock `0x97FFFCAC`. The branch target is the service cave/trampoline.
- In `s5ii_svc_dispatch_8k.bin` (base `0x1_1FCF_0000`), the op `0x66` handler at
  `0x1_1FCF_02D0` contains `0x72003C00`, not the stock `0xAA0003E4`.
  `0xA9BF7BF3` appears at file offset `0xB20`, not at the handler. The stock
  handler `0xAA0003E4` is confirmed in `s5ii_svc_handlers_8k.bin` at `0x2D0`
  and in clean `SVCWIN.BIN` at `0x202D0`. The 720 B “cave” is **all zero** in
  clean `SVCWIN.BIN`, but **495/720 nonzero** in `SVCWIN_raw.BIN` and contains
  code/data in `s5ii_svc_dispatch_8k.bin`.

Consequences:

- Use `rtdump.bin` for layout, code, and the patched example, but **not** as a
  stock-word oracle for the hooked sites.
- The “720 B cave” is **not** a hardware-reserved zero page. The available
  service dump shows non-zero code/data there; whether that is stock service
  code or a previous volatile payload cannot be distinguished without a clean
  stock dump of the same range. Any reuse needs a full 720 B stock-byte
  backup/restore, not just the handler word and trampoline slot.

### 1.3 FNV caveat

The range manifest has 22/64 FNV mismatches (dynamic pages changed between the
pre/post snapshot). Samples matched fresh SD reads; the report treats the image
as a live snapshot, not a strict checksum. This does not affect the static
addresses used here.

---

## 2. Boot chain reconstruction

### 2.1 EL3 `loader1` entry and SRAM block

| Item | Address / offset | Label |
|---|---|---|
| `loader1` image | `0x0820_0000 .. 0x0821_FFFF` (128 KiB) | proven |
| EL3 vector base | `0x0820_C800` (`msr VBAR_EL3`) | proven |
| Reset stub in boot SRAM | `0x0840_0000`: `ldr x0,#8; br x0` → `0x0820_0000` | proven |
| Core 0 loader main | `0x0820_20A8` | proven |
| Cores 1/2 EL1 handoff | `0x0820_0290` → `0x0820_0408` (`eret` to `[0x0840_0200]`) | proven |
| Core 3 cold entry | `0x0820_0248` → `0x0820_B468` → `0x0820_B3D0` → `0x0820_0464/0x0820_03A0` | proven |
| Core 3 resume entry | magic `0x4_0008_0C08 == 0xDEAD_CAFE_BEEF_0001` → `0x0820_B42C` | proven |
| RTOS entry pointer | `0x0840_0200 = 0x4_0F92_6000` | proven |
| Core 3 entry pointers | `0x0840_01F0/0x0840_01F8 = 0x4_0008_0C00` | proven |
| Boot-mode pointer | `0x0840_0230 = 0x0840_C974` (boot-mode struct on loader stack) | proven |
| Post-boot boot-mode value | `0x0840_06CC = 2` (`ddrphy_exit_retention`) | proven |

### 2.2 The 2 KiB boot header and the 8-slot / 7-used load table

`loader1` reads 4 × 512 B from storage device 0, sector 0, into
`0x0840_C990` (`bl 0x0820_5E08` at `0x0820_215C`). The buffer is an
**8 × 0x20-byte table**; slots 0–6 are the seven used load entries and slot 7
is a nonzero reserved entry (`dest=0`, `start=0xE726`, `count=0x250`).
`proven` by direct read of `s5ii_08400000_64k.bin` at file offset `0xC990`:

| Entry | File offset | Dest (PA) | Entry (PA) | Start A | Count A | Start B | Count B | Interpretation |
|---:|---:|---|---|---:|---:|---:|---:|---|
| 0 | `0xC990` | `0x4_0F92_6000` | `0x4_0F92_6000` | `0x0001` | `0x0D29` | `0x05FF` | `0x072B` | RTOS stage-1; B = resume tail |
| 1 | `0xC9B0` | `0x4_0370_0000` | 0 | `0x0D2A` | `0` | same | 0 | Linux RAM reservation placeholder |
| 2 | `0xC9D0` | `0x4_0018_0000` | 0 | `0x0D2A` | `0x025C` | same | `0x025C` | `zboot` (309,248 B) |
| 3 | `0xC9F0` | `0x4_0020_0000` | 0 | `0x0F86` | `0x2AEC` | same | `0x2AEC` | `Image.gz` (5,625,856 B) |
| 4 | `0xCA10` | `0x4_0129_0000` | 0 | `0x3A72` | `0x0034` | same | `0x0034` | DTB (26,624 B) |
| 5 | `0xCA30` | `0x4_012A_0000` | 0 | `0x3AA6` | `0x1B08` | same | `0x1B08` | `rootfs1` (3,543,040 B) |
| 6 | `0xCA50` | `0x4_016A_0000` | 0 | `0x55AE` | `0x9178` | same | `0x9178` | `rootfs2` (19,066,880 B) |
| 7 | `0xCA70` | 0 | 0 | `0xE726` | `0x0250` | same | `0x0250` | unknown/reserved (303,104 B) |

The entries are contiguous by sector: `0xD2A + 0x25C = 0xF86`,
`0xF86 + 0x2AEC = 0x3A72`, etc., ending at sector `0xE726`. The used entries
0–6 cover `0xE726 × 512 = 30,297,088 B` (~28.9 MiB). If reserved slot 7 is
counted, the extent is `0xE976 × 512 = 30,600,192 B`. Sector numbers are
512-byte units: `0x8209B60` does `lsl w23,w1,#9` (`proven`).

**Correction to `S5II_BOOT_AND_SERVICE_STUDY.md`:** the pointer at
`0x0840_0230 = 0x0840_C974` is **not** the flash load table. It points to the
20-byte boot-mode struct on `loader1`'s stack (`sp+0x44`);
`0x0840_C974` is inside that struct. The actual load table is at
`0x0840_C990`.

### 2.3 What `loader1` actually copies

`loader1` main (`0x0820_20A8`) copies **only entry 0**:

- `0x0820_21E8`: reads the resume flag from `0x0840_C98D` (`sp+0x5D`).
- If flag == 0: `w0 = header+0x10` (`1`), `w1 = header+0x14` (`0xD29`),
  `x2 = header+0x00` (`0x4_0F92_6000`), then `bl 0x0820_5E08` at
  `0x0820_2210`. This is **1,724,928 B** (`0xD29 × 512`).
- If flag != 0: uses `header+0x18/0x1C` (`0x5FF/0x72B`), adjusts the
  destination by `(0x5FF − 1) × 512 = 0xBF_C00`, and copies only the tail
  (`0x72B × 512 = 939,520 B`) to `0x4_0F9E_1C00`. This skips the first
  **785,408 B** (`1,724,928 − 939,520`) of the RTOS stage-1.
- `0x0820_2230`: if the resume flag is nonzero, branches directly to
  `0x0820_228C`, **skipping the second-stage app manifest read**. This is a
  separate skip from the stage-1 tail copy: the 785,408 B figure is only the
  first part of RTOS stage-1. Whether the `0x1CA39000+` app region is retained
  or reloaded is **unknown**.
- `0x0820_2230` also stores the resume byte to `0x4_0008_0108`
  (`strb w0,[x20,#8]`), in addition to the header words at
  `0x4_0008_0100/0104`.

There is **no loop over entries 1–6** and no second copy of the Linux images in
`loader1`'s main path (`proven` by call-site enumeration: the main path uses
`0x0820_5E08` once for the header at `0x0820_215C`, once for entry 0 at
`0x0820_2210`, and twice for the second manifest at `0x0820_2250/0x0820_2280`;
the other three call sites in the image are generic read helpers reached from
other functions, not a partition loop).

**Inferred:** entries 2–6 are consumed by the RTOS stage-1 (which starts Core 3)
or by the `zboot` stub. The exact consumer function is not in the available
artifacts.

### 2.4 Second-stage app manifest at sector `0x16600`

At `0x0820_2234..0x0820_2284`, if the resume flag is 0:

- reads 4 sectors from **NAND sector `0x16600`** to PA `0x4_2D0E_0000`;
- copies `header[0]` and `header[4]` to `0x4_0008_0100/0104`;
- reads `(header[4] + 0x1FF) >> 9` sectors from sector `0x16604` to
  `0x4_2D0E_0000`.

`0x16600 × 512 = 0x2CC_0000 = 46,923,776`, exactly the `program` partition size
in `S5m2_V37.bin`. **Inferred:** this is the `program`/app-image manifest. The
loader read itself is proven; the mapping to the `program` partition is an
inference. The `.UPD` package offset for `program` is `0x80000`, not
`0x2CC0000`, so the package offset cannot confirm the flash offset. The
image is staged at PA `0x4_2D0E_0000` (VA `0x1_2D0E_0000`, outside
`rtdump.bin`) and later decompressed/copied to the app region
(`0x1_1CA3_9000+`). The decompressor is **unknown** from the available
artifacts.

This also explains why `loader1` does not load the app region: on a cold boot it
stages the app image and lets the RTOS finish; on a warm resume it skips the
stage entirely.

### 2.5 Entry handoff

- `0x0820_228C`: `ldr x0,[sp,#0x68]` = `header+0x08` = `0x4_0F92_6000`.
- `0x0820_2290`: `bl 0x0820_1DF4`.
- `0x0820_1DF4`: stores `x0` at `0x0840_0200`, then calls `0x0820_0408`.
- `0x0820_0408`: `SCR_EL3 = 0x400`, `SPSR_EL3 = 0x3C5` (EL1h),
  `ELR_EL3 = [0x0840_0200]`, `HCR_EL2 = 0x8000_0000`,
  `CNTHCTL_EL2 |= 3`, `CNTVOFF_EL2 = 0`, `eret`.

### 2.6 RTOS / Linux entry points

| Item | Address | Label |
|---|---|---|
| RTOS EL1 entry | `0x1_0F92_6000` (`mrs x0, MPIDR_EL1`) | proven |
| `VBAR_EL1` | `0x1_0F93_6800` | proven |
| RTOS C entry | `0x1_0F93_8020` → `b 0x1_0F98_8B90` | proven |
| `usermain()` | `0x1_0F93_8430` | proven |
| T-Kernel init task | `0x1_0F9D_6EF0` | proven |
| Panasonic app start | `0x1_1D16_1060` (literal at `0x1_0F93_8570`) | proven |
| Core 3 `zboot` | `0x4_0018_0000` / `0x1_0018_0000` | proven |
| `Image.gz` | `0x4_0020_0000` / `0x1_0020_0000` | proven |
| DTB | `0x4_0129_0000` / `0x1_0129_0000` | proven |
| `rootfs1` | `0x4_012A_0000` / `0x1_012A_0000` | proven |
| `rootfs2` | `0x4_016A_0000` / `0x1_016A_0000` | proven |

`usermain()` saves the first 16 bytes of boot SRAM (`0x0840_0000/0x0840_0008`)
and later starts the app task at `0x1_1D16_1060` (`0x1_0F93_852C` calls
`0x1_0F94_3760` with the literal at `0x1_0F93_8570`). No service-mode branch is
present in `usermain()` itself.

### 2.7 Warm-resume branch (the important one)

The loader's resume decision is:

- `0x0820_4518`: `ldr w20,[0x0840_06CC]` (DDR mode: 0 quickboot, 1 full
  training, 2 exit retention).
- `0x0820_4524`: `cmp w20,#1` → `0x0820_4714` (`ddrphy_fulltraining`).
- `0x0820_4530`: `cmp w20,#2` → `0x0820_4B70` (`ddrphy_exit_retention`).
- else `0x0820_453C` (`ddrphy_quickboot`).

Separately, the **resume flag** is the byte returned by `0x0820_1550`
(`0x0820_0550` reads PMIC/board status) and stored at `0x0840_C98D`
(`sp+0x5D`). In the post-boot SRAM dump, `0x0840_C98D = 0x01` (`proven` value).
**Inferred:** that stack slot is preserved after the EL3 handoff and records
that the last boot took the **resume path**; combined with the live A/B
retention evidence, this is the best explanation. The 0x01 value is not by
itself proof that the PMIC reported resume, because the loader stack slot could
in principle have been reused; the branch at `0x0820_2230` is nevertheless the
exact mechanism that skips the first 785,408 B (767 KiB) and the app-image stage when the
flag is nonzero.

---

## 3. Verification and enforcement

### 3.1 `loader1`: no authentication identified in inspected code (bounded finding)

Scans of the full 128 KiB `loader1`:

- zero `aese`/`aesd`/`aesmc`/`sha1`/`sha256`/`sha512`/`pmull`/`crc32`
  instructions;
- no SHA-256 K table, no AES S-box, no CRC32 table, no P-256 constants;
- no “verify/signature/hash/auth/crc” strings;
- the only strings are `ddrphy_quickboot start`, `ddrphy_fulltraining start`,
  `ddrphy_exit_retention start`, `ddrphy NG`, `ddrphy OK`, `MILBEAUT`.

The only validation observed in the copy API (`0x0820_5E08`) is **range
validation**: device index ≤ 3, `offset < device_size`,
`offset+count ≤ device_size` (`0x0820_5E84..0x0820_5EA0`). No digest,
signature, or rollback check is performed on the copied bytes in the audited
loader path.

### 3.2 `.UPD` package verification (exists; update path only)

`S5m2_V37.bin` (179,207,168 B):

| Offset | Field | Value / meaning |
|---:|---|---|
| `+0x00` | magic | `"UPD\0"` |
| `+0x0C` | model | `"MC8223"` |
| `+0x1C` | version | `0x0374_0374` |
| `+0x24` | build date | `0x0210_2018` (02/10 20:18) |
| `+0x3C` | image size | `0x0AAE_7A00` = 179,207,168 |
| `+0x40` | CRC32 | over `0x200..EOF` |
| `+0x200` | marker | `"panasonic"` |
| `+0x220` | ECDSA P-256 | 64-byte `(r‖s)` |
| `+0x2DC` | partition table | 58 × 92-byte entries |

Each partition entry:

| Offset | Field |
|---:|---|
| `+0x10..0x1C` | 13-byte name |
| `+0x1D..0x1F` | 3-byte flash-area tag (`0x16xxxx` system, `0x7Axxxx` data) |
| `+0x20` | size |
| `+0x24` | package offset |
| `+0x28` | flags |
| `+0x2C..0x4B` | SHA-256 of **plaintext** |
| `+0x4C..0x57` | 12-byte AES-CTR nonce |

The verifier/decryptor lives in the RTOS `app` region, in the update module:

- `0x1_1E84_3140`: `"panasonic"`;
- `0x1_1E84_3150`: `"ecdsa-p256"`;
- `0x1_1E84_3090 .. 0x1_1E84_32D0`: crypto algorithm/key descriptor table
  (contains `"panasonic"`/`"ecdsa-p256"` pointers and 64-byte key blobs);
- `0x1_1E84_331E`: `"lgn_updupdate_nand.c"`;
- `0x1_1E84_3338`: `"OSD_DATA data addr mismatch."`;
- `0x1_1E84_33A8`: partition-name table (`"loader1"`, `"program"`,
  `"eep_ow_a"`, …);
- `0x1_1E84_0380`: AES S-box (the **only** AES S-box in the 261 MB dump; the older `0x1_1E84_4380` address was off by `0x4000`);
- `0x1_1D1E_5D30`: DFS-based update-file reader; `DFS_Read` at
  `0x1_1D1E_5DE4` and `DFS_Close` at `0x1_1D1E_5E04` (the open path enters
  through `0x1_1D0AD400`).

This is the **`.UPD` package** verifier. It is not called by `loader1`, not in
the load table, and not in the first-stage RTOS region.

### 3.3 Boot-time content authentication: not found

- The 1.64 MiB RTOS stage-1 (`0x1_0F92_6000..0x1_0FAC_B200`, i.e.
  `0x1A5200` bytes) contains no SHA-256 K table, AES S-box, or CRC32 table.
  Two `sha1c`-looking words at `0x1_0FA3_2900` and `0x1_0FA3_AFCC` sit in
  data/unknown runs, not a valid SHA routine; they do not change the finding.
- The full 261 MB dump contains one standard SHA-256 K table, one standard
  IEEE CRC32 table, and one standard AES S-box, all in the update module
  (`0x1_1E84_0380`/`0x1_1E84_24E0`/`0x1_1E84_28E0`). They are not in `loader1`
  or stage-1 and are not part of the boot-path call graph. A table-free SHA-256/CRC implementation built from
  `MOVZ`/`MOVK` immediates cannot be excluded by a table scan; the negative
  below therefore rests on the boot-path call graph, not on the table scan
  alone.
- No boot-path function that hashes or verifies `program`, `postboot`, the app
  region, or the Linux images was located in the audited `loader1` and
  stage-1 windows. The stage-1 is not fully symbolized, so this is a
  “not found,” not a mathematical proof of absence.
- The only version-like enforcement found is the RTOS warm-resume check at
  `0x1_1CB_67FC0`: it compares a live version word (`[0x1CB68348]`) with cached
  words at `PA 0x4_0128_FFFC`, `0x4_0169_FFFC`, `0x4_036F_FFFC` and logs line
  1164. That is a consistency/version check, not a signature.
- The RTOS app start also compares the first 16 bytes of boot SRAM with saved
  values at `0x1_1D1E_19B0` (cold/warm detection), not authentication.

**Conclusion (bounded to the inspected code):** boot-time authentication of flashed program/postboot content is
**not present** in the available artifacts. The cryptographic enforcement is
confined to the `.UPD` update package path. A non-cryptographic checksum in an
un-dumped loader stage cannot be ruled out, but no SHA/AES/CRC table exists in
the dumped code to implement one.

### 3.4 What is enforced at boot

| Enforcement | Status |
|---|---|
| `.UPD` CRC32 | proven (package header `+0x40`) |
| `.UPD` ECDSA P-256 | proven (package header `+0x220`; prior crypto study) |
| `.UPD` AES-CTR + SHA-256 | proven (package table `+0x2C/+0x4C`; prior study) |
| Boot-time hash/signature of `program` | **not found** |
| Boot-time hash/signature of `postboot`/app | **not found** |
| Boot-time version/rollback check | only the RTOS warm-resume version compare (`0x1_1CB_67FC0`); not cryptographic |
| Load-table range validation | proven (`0x0820_5E08`) |

---

## 4. Service-mode vs normal-boot fork

### 4.1 What is proven

- The EL3 load table, RTOS stage-1, `zboot`, kernel, DTB, and rootfs are
  **identical** for Service Mode and normal boot. The key combo does not change
  the loader path or the boot images.
- `usermain()` starts the same app task (`0x1_1D16_1060`) unconditionally.
- The observable difference is the USB gadget profile: Service Mode exposes
  `04DA:2370` (`ff/a0/b0`); normal PTP exposes `04DA:2382` (`06/01/01`).

### 4.2 Earliest observed divergence: Linux `usbd` gadget-profile selection

`usbd` receives 120-byte messages over its ICC/USB bridge and stores them in a
runtime context at `0x41A650`. The relevant branches (`proven` from
`extracted/rfs2/usbd`):

| Address | Code | Meaning |
|---|---|---|
| `0x404D18` | `ldr w0,[x26]` (x26 = ctx+0x1D0); `cmp w0,#1`; `b.ne 0x404E60` | selects the gadget-start path only when mode index == 1 |
| `0x404D2C` | `add x2,x22,#0x498` | string/config block |
| `0x404D30` | `add x1,x22,#0x480` | VID/PID block |
| `0x404D38` | `bl 0x402180` | build/start the gadget |
| `0x4022E4` | `ldrh w5,[x0,#0xF8]`; `cmp w5,#0x4DA`; `b.ne 0x402548` | requires VID `0x04DA` |
| `0x40231C` | `ldrh w6,[x0,#0xFC]` | reads the runtime `idProduct` |
| `0x403E7C..0x403EF8` | copies 120-byte message fields to `ctx+0x800` | incoming bridge message |

The runtime config field offsets are: `+0x480` `idVendor`, `+0x484`
`idProduct`, `+0x488` `bcdUSB`, `+0x48C` `bcdDevice`, `+0x498` `lang`,
`+0x49C` `ProductName`, `+0x4D4` `SerialNumber`, `+0x4E8` `Manufacture`,
`+0x1D0` mode index.

`/etc/init.d/usbgadget` (rootfs1 file range `106874..113186` in
`rootfs1_frag7_dec.bin`) defaults to `idVendor=0x04DA`, `idProduct=0x2372`, and
sources the config file `$2`; the only audited writer is `usbd`, which passes
`/tmp/usbgadget.conf` (`usbd` strings at `0x9290`, `0x930D`, `0x931C`,
`0x93A2`).

### 4.3 The decision itself is not extractable

The 120-byte message producer (the code that converts the power-on key combo
into a mode index/PID) is **not in any available dump**:

- `rtdump.bin` ends at `0x1_1FCD_0000`, immediately before the 04DA:2370
  dispatcher at `0x1_1FCF_2230`.
- The RTOS app/`program` dump contains no `0x04DA`/`0x2370`/`0x2382` USB
  descriptor or PID constant. The `0x2370` hits found by a const32 scan are
  stack-frame offsets or menu IDs, not USB PIDs.
- The eep_ow boot/mode flags (`0x1_0F82_5C1A`, `0x1_0F82_5C26`,
  `0x1_0F82_261E`) are below the dump start `0x1_0F92_6000` and are not in any
  recovered artifact.

**Earliest service-only RTOS code that is proven:** the 04DA:2370 dispatcher at
`0x1_1FCF_2230` (checks opcode ≤ `0xD3`, indexes the 212-entry table at
`0x1_1FD7_6120`) and its op `0x66` handler at `0x1_1FCF_02D0`.

**Exact missing artifact:** a read-only dump of
`0x1_1FCD_0000..0x1_1FD8_0000` (service dispatch, opcode table, TSK1155/1156)
and/or the eep_ow mirror `0x1_0F81_0000..0x1_0F86_FFFF`. With those, the
mode/PID producer and the key-combo flag can be located.

---

## 5. SD body-code autoload audit

### 5.1 `loader1` / pre-Linux

**Proven negative:**

- `loader1` contains no `0x1983_0000` SDHCI references. Its only storage MMIO
  is the Cadence NAND controller at `0x1980_0000` (12 `adrp` sites,
  `0x0820_6D2C..0x0820_74C4`).
- No FAT/MBR/path strings; the only strings are the DDR/`MILBEAUT` messages.
- The boot source is the fixed 2 KiB header and 8-slot/7-used load table at
  `0x0840_C990`; there is no filesystem parse.

**Inferred:** pre-Linux SD body-code autoload is very unlikely. Mask ROM is not
dumped and remains unknown.

### 5.2 Linux init and daemons

- 49/49 `/etc/init.d/*` scripts audited from the live rootfs1: no `/mnt/sd*`, `/dev/mmc*`,
  `/dev/sd*` scan, no `for` over SD, no execution from SD.
- `usbgadget` does `. $2`, but the only audited caller (`usbd`) passes
  `/tmp/usbgadget.conf`; the config is written by `usbd` from ICC data.
- `dfs`: one fixed `system()` (`modprobe sdd …`), no `popen`/`exec*`/`fork`
  (prior audit).
- `usbd`: fixed `/etc/init.d/usb*` and `/tmp` paths.
- `nwa`/`nws`/`psm`/`ua`/`ua_p2`/`cam.fcgi`: fixed init scripts, network tools,
  cert scripts, `/sbin/reboot`, or HTTP endpoints; no SD path execution (prior
  audit).
- `/etc/fstab` was not recovered; `mount -a` could mount an SD volume, but
  mounting is not execution.

### 5.3 RTOS DFS call sites (new, broader scan)

A full BL scan over `program` + `app` found:

| Wrapper | Address | Call sites |
|---|---|---:|
| `DFS_Open` | `0x1_1CF_325D0` | 65 |
| `DFS_Close` | `0x1_1CF_32750` | 128 |
| `DFS_Read` | `0x1_1CF_32880` | 49 |
| `DFS_Write` | `0x1_1CF_32A40` | 48 |
| `DFS_Seek` | `0x1_1CF_32C10` | 26 |

Examples of **data** paths (not code):

- app-start/lens/GOT module: `0x1_1D16_3830` `DFS_Open`, `0x1_1D16_3870`
  `DFS_Read`, `0x1_1D16_3890` `DFS_Close`; paths at
  `0x1_1E7D_03A0` (`\PRIVATE\PANA_GRP\PAVC\LUMIX\PROC_MNG\GOT00`),
  `0x1_1E7D_03D0` (`%s%03d.DAT`),
  `0x1_1E7D_0460` (`\PRIVATE\...\GOT_RSLT.DAT`).
- update module: `0x1_1D1E_5D30` reads update files.
- service USB handlers: `0x1_1FCE_AE98..0x1FCEB2C4` (explicit
  `\USBTEST0.tmp` read/write test).
- media/gallery/photo: `0x1_1F8xx_xxxx` call sites.

**No code-loading pattern found:**

- `ic iallu` occurs only at boot/cache init in `program` (`0x1_0F92_6068`,
  `0x1_0F92_6110`, `0x1_0F98_62D0`) and app-region init (`0x1_1CA3_9188`,
  `0x1_1CA3_91C4`, `0x1_1CA3_91EC`).
- `dc civac` occurs only at the same boot/cache-init sites.
- No `DFS_Read` call site is followed by a `blr`/`br` to the read buffer or by
  an `ic iallu`; the reads target stack, heap, or media buffers.

### 5.4 Negative result and residual gaps

**No SD body-code autoload was found in:** `loader1`, the 8-slot/7-used load table,
the RTOS stage-1, `usermain()`, the app-start/lens/GOT/update/media DFS paths,
49/49 Linux init scripts, `usbd`, `dfs`, `nwa`, `nws`, `psm`, `ua`, `ua_p2`,
`cam.fcgi`, or the 212 USB service opcode handlers.

**Residual unknowns:** 304 of 308 RTOS task entries are not individually dumped;
the on-camera service menu UI; the firmware-updater boot probe; the mask ROM;
and the un-disassembled rootfs2 daemons. These do not change the loader/boot-path
negative but do prevent a claim of “zero SD autoload everywhere.”

---

## 6. Candidate hook sites strictly after the service-mode fork

The fork is the Service-Mode decision (whatever selects 04DA:2370). The sites
below are only reached **after** that decision, in Service Mode. They are
listed for characterization only; no install recipe is given.

### H1 — op `0x66` one-shot handler + service cave

| Property | Value | Label |
|---|---|---|
| Handler | `0x1_1FCF_02D0` | proven |
| Stock word | `0xAA0003E4` | prior live evidence |
| Patched word in `s5ii_svc_dispatch_8k.bin` | `0x72003C00` at `0x1FCF_02D0`; `0xA9BF7BF3` is at file offset `0xB20`, not the handler | proven |
| Cave | `0x1_1FCF_0000..0x1FCF_02CF` (720 B) | prior work |
| Trampoline slot | `0x1FCF_0270..0x1FCF_027F` (16 B) | prior work |
| Cave content in available dump | AArch64 code at `0x1FCF0000` and `0x1FCF0030` | proven |
| Cache state | RTOS cached VA (`0x1_...`) mapped Normal WB, Attr0; writes via `op 0x76` hit the uncached PA `0x4_...`; payload must `dc ivac`/`ic iallu` before executing | proven (prior T9) |
| SD/DFS at entry | Service Mode `dfs`/`nwa`/`usbd` are up; `DFS_Open/Read/Close` callable; proven by the Doom loader reading `\DOOM.TXT` | proven (prior live) |
| Trigger | Host USB `op 0x66`; no on-camera chord | proven |
| Readability | `op 0x75`/`op 0x48` can read `0x1_1FCF_xxxx` (bit 31 = 0) | proven |
| Recovery | Handler self-restores on entry; trampoline must be zeroed; battery pull clears DRAM. **The available dump shows non-zero code/data across the 720 B range — a full 720 B stock-byte backup/restore is required, not just the handler/trampoline.** | inferred from dump + prior work |
| Risk | Medium-high: a crash before self-restore kills the service dispatcher; USB recovery may fail; battery pull required. Stock mode is unaffected because the handler is Service-Mode-only. | inferred |

### H2 — `TSK4302` input hook

| Property | Value | Label |
|---|---|---|
| Site A | `0x1_1D0A_BA10` | proven |
| Stock word | `0x97FFFCAC` (`bl` within the TSK4302 key path) | prior live evidence |
| Current dump word | `0x94B11218` = `bl 0x1_1FCF_0270` (patched) | proven |
| Site B | `0x1_1D0A_BB80`; stock `0x97F09EBC` | prior live evidence |
| Stock key dispatcher | `0x1_1D0A_ACC0` | proven |
| Cave/trampoline | 4-byte BL can reach the service cave `0x1FCF_0270` (within ±128 MB); 16-byte trampoline slot | inferred |
| Cache state | app region cached Normal WB; code patch needs `dc ivac` + `ic iallu` | proven (T9) |
| SD/DFS at entry | `TSK4302` runs at 60 Hz after app start; Service Mode DFS is up; the task is an OSAL task, so OSAL-safe DFS calls are allowed | proven/inferred |
| Skip-chord | The hook sees K19 banks before the stock handler; a chord such as `DISP+Q` can bypass the payload. The Doom port already uses this for exit. | proven (prior live) |
| Readability | `op 0x48`/`op 0x75` can read `0x1_1D0A_xxxx` | proven |
| Recovery | Restore site A + site B + trampoline. A hang kills the input task (camera UI unresponsive); battery pull. Because `TSK4302` also runs in stock mode, a surviving bad hook affects stock mode. | inferred |
| Risk | Medium: better trigger ergonomics than H1 (button chord, no USB), but higher stock-mode impact if it survives a normal switch. | inferred |

### H3 — `DFS_Open` wrapper

| Property | Value | Label |
|---|---|---|
| Wrapper | `0x1_1CF_325D0` | proven |
| Call sites | 65 across program/app | proven |
| Cave | 4-byte BL can reach `0x1_1FCF_0000+` (within ±128 MB); 16-byte trampoline needed | inferred |
| Cache state | program region cached Normal WB; patch needs clean/invalidate | proven (T9) |
| SD/DFS at entry | By definition DFS is available; **recursion risk** if the hook calls `DFS_Open` to load a payload. Use the original wrapper with a re-entrancy guard or the native FAT path. | inferred |
| Trigger | A magic filename on SD; no button/USB needed once DFS is up | inferred |
| Readability | `op 0x48`/`op 0x75` can read `0x1_1CF_xxxx` | proven |
| Recovery | A bug breaks all file I/O: media, menu, update, service `\USBTEST0.tmp`, and the hook's own loader. Highest blast radius. Battery pull. | inferred |
| Risk | High: not recommended as a first hook. | inferred |

### Cave warning (applies to all)

The 720 B region `0x1_1FCF_0000..0x1FCF_02CF` is **not** a guaranteed reserved
zero page. Clean `SVCWIN.BIN` is 720/720 zero; `SVCWIN_raw.BIN` has 495/720
nonzero bytes, and `s5ii_svc_dispatch_8k.bin` contains code/data at
`0x1FCF0000`/`0x1FCF0030`. The Doom work's description of it as an “approved
zero cave” should be read as “a volatile scratch region whose stock bytes must
be saved and restored,” not “free space.” A recovery procedure that restores
only `0x1FCF_02D0` and `0x1FCF_0270..0x27F` leaves the rest of the cave
overwritten.

---

## 7. Persistent format/quality storage (`fmt=9` / `0x01EF`)

### 7.1 What is proven

- Live container/format byte: `0x1_1609_1ADA` (`0x1_1608_CBE0 + 0x4EFA`).
- Live quality slots: `0x1_1609_258E` and `0x1_1609_2594`
  (`0x1_1608_CBE0 + 0x59AE/+0x59B4`).
- In `rtdump.bin`:
  `0x1_1609_1ADA = 0x06` (MOV), `0x1_1609_258E = 0x2594 = 0x00E6` (230).
  The dump's live config block is therefore in the stock MOV state, not the
  transient ProRes state. (The exact dump chronology relative to the Stage 3
  tests is not proven; the values are what matters.)
- The `fmt=9`/`0x01EF` values observed live in Stage 3a/3b were written into
  this same live block.
- Factory `menu_save` (partition 30, 0x40000 B, flash tag `0x7A7E08`) has a
  logical content of all `0xFF`: its `.UPD` digest is `SHA-256(0xFF…)`.
  Therefore it is **erased at factory** and is not the source of the default
  MOV format; it is only a candidate runtime store.
- `eep_ow_a`/`eep_ow_b` (partitions 15/16, 0x20000 B each, tags
  `0x161C06`/`0x161E06`) have identical plaintext SHA-256 in `S5m2_V37.bin`
  and `S5m2XV27.bin`; they are the most likely user-setting store.
- The EEPROM mirror region is `0x1_0F81_0000..0x1_0F86_FFFF` (`eep_ow` at
  `0x1_0F81_0000`, `eep_ow_b` at `0x1_0F83_0000`, `eep_adj` at `0x1_0F85_0000`),
  **below** the `rtdump.bin` start `0x1_0F92_6000`; it is not in the dump.
- `loader1`'s 8-slot/7-used load table does **not** include `eep_ow`, `eep_fix`,
  `menu_save`, or any settings partition. The boot reload must happen later, in
  the RTOS app.

### 7.2 What is not extractable

- The exact flash partition and byte offset that hold the saved `fmt`/quality.
- The save function that copies `0x1_1608_CBE0` fields to flash.
- The boot reload function that reads the saved values back into
  `0x1_1609_1ADA`/`0x1_1609_258E/2594`.
- Whether the stock Reset writes the compiled-in MOV default to the same
  partition or a separate `menu_save` blob.

The menu/config module is in the `0x1_1CB2_xxxx..0x1_1CB4_xxxx` app region and
references both `0x1_0F81_0000` and `0x1_1608_CBE0`, but the specific
save/reload call graph is not resolved.

### 7.3 Exact artifact needed

1. **Read-only** dump of the eep_ow mirror
   `0x1_0F81_0000..0x1_0F86_FFFF` via `op 0x75`/`op 0x48` in Service Mode.
2. **Read-only** dump of the `menu_save` partition (tag `0x7A7E08`, 0x40000 B)
   before and after selecting ProRes; and the `eep_ow_a/b` partitions (tags
   `0x161C06`/`0x161E06`, 0x20000 B each). These are SD/DFS or native-NAND
   reads, not writes.
3. A full disassembly of the `0x1_1CB2_0000..0x1_1CB4_FFFF` menu/settings
   module and the `0x1_1D16_xxxx` app-start module, with the NAND/EEPROM write
   call sites annotated.
4. Alternatively, a decrypted `program` image with symbols (not feasible
   offline because the `.UPD` AES key is not available).

Without (1) or (2), the persistent store cannot be located from host-side
artifacts alone. A controlled write experiment is not required to *read* these
areas; it is required only to prove the write path.

---

## 8. What cannot be resolved without a live/volatile write experiment

| # | Question | Why static analysis stops here | Minimal experiment (not executed) |
|---:|---|---|---|
| 1 | Does the RTOS stage-1 reload the **app region** (`0x1_1CA3_9000+`) on a warm resume? | The stage-1 loader/decompressor is not in the available dumps; the app manifest staging is skipped by `loader1` when the resume flag is 1. | Place a benign 4-byte marker in an unused app-region padding slot; normal power switch; read it back. If it persists, the app region is retained; if restored, the stage-1 reloads it. |
| 2 | Does a Service-Mode hook survive a normal power switch into **stock mode** and get reached? | The code-reload behavior and stock-mode reachability are not statically decidable. | The existing `S5II_CODE_SURVIVAL_TEST_PLAN.md` Stage 2: install site-A marker, normal switch to stock, press mapped button, switch back to Service Mode, read marker + site words. |
| 3 | Is the service-mode mode/PID decision a single writable flag? | The producer is outside every dump. | First do the read-only dump of `0x1_1FCD_0000..0x1_1FD8_0000`; only if the flag is found, a volatile write to flip it and observe the USB PID would settle it. |
| 4 | Is there a non-cryptographic checksum over the first-stage/app image? | A bitwise CRC/checksum implementation need not use a table; it could be in un-dumped code. | Patch one unused byte in the first-stage padding, cold boot, and see if the camera rejects/restores it. |
| 5 | Where is `fmt`/quality persistently stored and how is it reloaded? | The eep_ow/menu_save areas are outside the dump. | Read-only dumps in §7.3; only if the field is found, a controlled write to the candidate field (with stock restore) would prove it. |

### 8.1 Stop conditions for any future volatile experiment

- Any stock anchor mismatch: `0x1_1FCF_02D0 != 0xAA0003E4`,
  `0x1_1D0A_BA10 != 0x97FFFCAC`, `0x1_1D0A_BB80 != 0x97F09EBC`.
- USB wedge/timeout that does not recover on re-enumeration.
- Display/OSD corruption, unexpected reboot, thermal warning.
- Any write to flash/EEPROM/calibration or any `op 0x9C`.
- The marker page `0x1_C8C0_F100` not idle before the run, or not restored
  after the run.
- Any deviation from the listed address/payload list.

### 8.2 What the minimal survival experiment would prove

The smallest useful experiment is **not** a boot-chain patch. It is:

1. Read-only: confirm the three stock anchors and the idle marker page.
2. Volatile: install the existing site-A trampoline to a benign marker payload
   that writes a unique 64-bit value to `0x1_C8C0_F100` and returns.
3. Normal power switch OFF/ON into stock mode; press the mapped button.
4. Normal power switch OFF/ON into Service Mode; read site A, site B, the
   handler, and the marker.
5. Battery-pull control; re-read.

Interpretation:

| Site after stock→Service | Marker | Meaning |
|---|---|---|
| patched | present | app-region code survived and was reached in stock mode |
| patched | absent | code survived but the path was not reached |
| stock | absent | the stock boot reloaded/overwrote the app region; this route is closed |
| stock | present | stale marker or sequencing error; invalidate and repeat |

This is the same design as `S5II_CODE_SURVIVAL_TEST_PLAN.md`; it is restated
here only to define the boundary of the static analysis.

---

## 9. Write-dependent limit

Everything in this report is host-side static analysis of existing artifacts.
The analysis reaches a hard boundary at the first **volatile write**:

- The boot chain and load table are reconstructed, but the RTOS stage-1's
  app-region decompressor/reloader is outside the available dumps, so whether a
  normal power switch preserves or reloads the app region cannot be decided
  statically.
- The service-mode decision flag/producer is above `0x1_1FCD_0000` or in the
  eep_ow mirror, neither of which is dumped, so the exact fork cannot be named.
- The persistent `fmt`/quality store and its boot reload path are in
  `eep_ow`/`menu_save`, outside the dumped RAM ranges, so the exact field and
  save/reload functions cannot be named.
- The “720 B cave” contains non-zero code/data in the available dump, so its
  safe reuse cannot be certified without a full stock-byte comparison and a
  restore test.

These are not gaps that more static reading of the same artifacts can close.
They require, at minimum, a read-only dump of the missing ranges; the
code-survival and reload questions additionally require a volatile marker experiment under `RECOVERY.md` and
`S5II_CODE_SURVIVAL_TEST_PLAN.md`. **No such experiment was executed for this
report.** No camera, USB, PTP, `rig`, or `rigctl` access was used, and no
device, flash, EEPROM, calibration, boot-chain, or `rtdump.bin` write was
performed.

---

## Appendix A — Key addresses and file offsets

| Item | Address / offset | Artifact |
|---|---|---|
| `loader1` base | `0x0820_0000` | `s5ii_08200000_256k.bin` |
| `loader1` main | `0x0820_20A8` | same |
| Boot header read | `0x0820_2150..0x0820_2160` | same |
| Boot header buffer | `0x0840_C990` | `s5ii_08400000_64k.bin` offset `0xC990` |
| Load table entries | `0x0840_C990 + 0x20·n` | same |
| DDR mode word | `0x0840_06CC` | same offset `0x6CC` |
| Resume flag | `0x0840_C98D` | same offset `0xC98D` (value `0x01`) |
| RTOS entry pointer | `0x0840_0200` = `0x4_0F92_6000` | same offset `0x200` |
| Core 3 entry | `0x0840_01F0/01F8` = `0x4_0008_0C00` | same |
| Boot-mode struct pointer | `0x0840_0230` = `0x0840_C974` | same offset `0x230` |
| Storage device table | `0x0840_3EB4` | same offset `0x3EB4` |
| NAND controller | `0x1980_0000` | `loader1` code |
| RTOS stage-1 | `0x1_0F92_6000`, 1,724,928 B | `rtdump.bin` offset 0 |
| `VBAR_EL1` | `0x1_0F93_6800` | `rtdump.bin` |
| `usermain()` | `0x1_0F93_8430` | `rtdump.bin` |
| App start | `0x1_1D16_1060` | `rtdump.bin` |
| TSK4302 site A | `0x1_1D0A_BA10` (stock `0x97FFFCAC`; dump `0x94B11218`) | `rtdump.bin` |
| TSK4302 site B | `0x1_1D0A_BB80` (`0x97F09EBC`) | `rtdump.bin` |
| Service dispatcher | `0x1_1FCF_2230` | `s5ii_master_dispatch_16k.bin` |
| Opcode table | `0x1_1FD7_6120` (212 entries) | `s5ii_opcode_jtbl.bin` |
| op `0x66` handler | `0x1_1FCF_02D0` (stock `0xAA0003E4`) | service dump |
| Service cave | `0x1_1FCF_0000..0x1FCF_02CF` (720 B) | `s5ii_svc_dispatch_8k.bin` |
| DFS wrappers | `0x1_1CF_325D0/32750/32880/32A40/32C10` | `rtdump.bin` |
| Update module strings | `0x1_1E84_3140` `"panasonic"`, `0x1_1E84_3150` `"ecdsa-p256"`, `0x1_1E84_33A8` names | `rtdump.bin` |
| AES S-box | `0x1_1E84_0380` | `rtdump.bin` |
| Live format byte | `0x1_1609_1ADA` | `rtdump.bin` |
| Live quality slots | `0x1_1609_258E/2594` | `rtdump.bin` |
| `eep_ow` mirror | `0x1_0F81_0000..0x1_0F86_FFFF` | **not dumped** |
| `menu_save` | 0x40000 B, tag `0x7A7E08` | `.UPD` table |
| `eep_ow_a/b` | 0x20000 B, tags `0x161C06`/`0x161E06` | `.UPD` table |
| `.UPD` ECDSA sig | `+0x220` | `S5m2_V37.bin` |
| `.UPD` partition table | `+0x2DC`, 58 × 0x5C | `S5m2_V37.bin` |

## Appendix B — Read-only commands used (examples)

```text
python3 s5ii_os/tools/instruments/rtdump_index.py verify
python3 s5ii_os/tools/instruments/rtdump_index.py disasm 0x11d0aba10 64
python3 s5ii_os/tools/instruments/rtdump_xrefs.py xref 0x11e843150
llvm-objdump -d --adjust-vma=0x11fcf0000 <service-dump.o>
```

No command in this report writes to the camera, its media, or `rtdump.bin`.

## Appendix C — stage-1 block-1 correction (post-audit)

A later verification found that a stage-1 block-1 patch must **not** use a `BL` at
`usermain` (`0x1_0F93_8430`): the first instruction is
`stp x19,x30,[sp,#-0x40]!`, so `BL` clobbers `x30` before the prologue saves it.
Use a `B` to the stub, replicate the prologue, and branch to `usermain+4`; or
replace the `usermain` pointer at NAND `0x322C8`. The zero run is
`0x2064D..0x30200` (usable `0x20650..0x301FF`) and is proven zero only in the DRAM
dump. The loader1 NAND API's EL1 callability, erase semantics, and partial-page
behavior are unverified; block 1 has no A/B. Do not write it without a donor and a
verified hardware restore.
