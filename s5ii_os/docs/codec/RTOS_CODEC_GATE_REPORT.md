# RTOS Codec Gate — Host-Side Static Read-Only Report

**Date:** 2026-11-28  
**Target:** DC-S5 II (`MC8223`), stock firmware 3.7  
**Scope:** static analysis of existing host-side binaries, disassemblies, dumps, and
firmware images. No camera access. No USB/PTP/rig/rigctl execution. No device,
flash, EEPROM, calibration, or boot-chain writes. No patch proposed or applied.

**Task input:** [`RTOS_CODEC_GATE_NEXT.md`](RTOS_CODEC_GATE_NEXT.md)  
**Evidence input:** [`evidence/codec_parity_gate_2026-11-28.md`](../../../research/evidence/codec_parity_gate_2026-11-28.md),
[`evidence/codec_parity_modes_2026-11-28.csv`](../../../research/evidence/codec_parity_modes_2026-11-28.csv)

Confidence tags used throughout: **proven** (directly read from a cited file/address),
**inferred** (follows from cited evidence but is not a direct read), **unknown**
(no sufficient host-side evidence).

---

## 0. Bottom line

1. **The `0x201D` rejection is a PTP property `InvalidParameter` response, not a
   proven result from the `nwa` 512-byte `cmd=0x0002` path.** The evidence at hand
   (`0x9108`/`0x9409`, property `0x06000013`) is the USB PTP property path. The
   `cmd=0x0002` path is a separate Linux→RTOS control path whose stock-mode
   subscriber is still unmapped. This distinction was not established in the
   prior gate note and is the most important correction in this report.

2. **The S5 II PTP quality property exposes a model-filtered allowlist:**
   - MOV: current `0x01F4`, **30 mode IDs** in the 4K filter state (38 in the
     expanded state), all 100/150/200 Mbps stock-class modes (no `-I` suffix;
     prior stock evidence identifies 150/200 Mbps as Long-GOP). Both states
     exclude all 86 S5 IIX-only IDs.
   - MP4: current `0x016F`, **8 mode IDs**, MP4-only.
   - **None of the 86 S5 IIX-only All-Intra/ProRes IDs is present in either list.**
   The setter accepts an in-list ID (`0x01E6` → `0x2001`) and returns `0x201D`
   for out-of-list IDs (`0x01E4`, `0x00E5`, `0x017A`). This is consistent with
   a positive **mode-ID allowlist** gate, not an absent property or absent
   command; the mechanism is not traced.

3. **The `nwa` Core 2 task window and its adjacent linked code are fully
   covered across the available dumps** (`0x1CB6_7000..0x1CB6_FFFF`), and that
   range contains **no `cmd=0x0002` subscriber registration**. The only subscribe-veneer caller in that window registers
   the service-mode NwabTaskMain handler `0x1CB69D70`, which handles
   `0x2007..0x200C` and `0x13001..0x13004`, not `cmd=2`. The stock-mode
   subscriber is therefore expected to live in another RTOS module/task,
   outside the `nwa` task image (subject to the indirect-call caveat in §2.5).

4. **The exact validation/comparison address for the PTP allowlist is unknown.**
   The handler is not in any existing dump: no existing RTOS dump contains a
   literal `0x06000013` constant, a literal `0x201D` immediate, or the 30-ID
   source array. (A compiler may build either value from halves; the absence of
   a literal is a negative finding over the covered dumps, not proof of absence
   in the full RTOS.) The Linux binaries `psm`, `ptpip`, and `usbd` contain no
   `0x06000013` constant and no PTP vendor-property parser; `usbd` is a raw
   USB↔ICC bridge. The property handler is therefore **inferred to be RTOS-side**
   (high confidence), but its address is not proven.

5. **“Encoder/config path present but gated” vs “absent”: unresolved.**
   - **Proven:** the *mode-selection/property* layer is gated by an allowlist.
   - **Not proven:** the S5 II RTOS contains the All-Intra/ProRes encoder
     configuration path.
   - **Not proven:** that path is absent.
   No existing dump was found to contain an identified/decoded table of the 86
   IDs, All-Intra/ProRes strings, GOP/rate-control tables, or a video-encoder
   task. Raw 16-bit scans produce sparse coincidental hits (not a decoded mode
   table). The S5 II and S5 IIX
   `program`/`compress_pr` partitions differ but are AES-CTR ciphertext, so a
   static code diff is not possible from the `.UPD` images.

6. **Best current classification:** **gated at the mode-selection/property
   allowlist; encoder/config-path presence unknown.** The evidence supports
   “the S5 II firmware is telling the stock property layer that these mode IDs
   are not valid for this model,” not “the encoder is absent” and not “the
   encoder is present and only a flag is needed.”

### 0.1 External S5 IIX reference (2026-11-28)

A user-reported read-only `0x06000013` probe on an S5 IIX shows that its MOV
quality list **contains the 86 All-Intra/ProRes IDs**. This confirms that the
property descriptor is a **model capability allowlist**, not merely a
format/filter list.

What this proves:

- The 86 IDs are valid PTP quality values on the S5 IIX.
- The S5 II’s 30/38-entry MOV list is model-filtered.
- The S5 II gate is at the model/capability selection layer.

What this does not prove:

- That the S5 II RTOS contains the All-Intra/ProRes encoder configuration path.
- That a model-number swap or allowlist patch would produce valid streams.

Provenance: user-reported external result; the exact descriptor/count is
pending if the full JSON is supplied. Do not treat it as a locally captured
artifact.

---

## 1. Inputs and method

### 1.1 Files read

| File | Use |
|---|---|
| `s5ii_core2_nwa_8k.dis` / `.bin` | Core 2 `NwabTaskMain` 0x1CB67000..0x1CB68FFF; router, 0x5004/0x500C builders |
| `s5ii_core2_icc8001_8k.dis` / `.bin` | Core 2 ICC 0x8001 receive, RX task, service subscriber, 0x1CB69000..0x1CB6AFFF |
| `s5ii_core2_nwa_missing_12k.dis` | Core 2 0x1CB6D000..0x1CB6FFFF (API/tail) |
| `/tmp/core2_nwa_tail.dis` | Core 2 0x1CB6B000..0x1CB6EFFF local artifact; fills the 12k gap |
| `s5ii_svc_handlers_8k.dis` | Service-mode USB dispatcher, for path separation |
| `/tmp/psm.dis`, `/tmp/psm_llvm.dis` | Linux `psm` full disassembly |
| `psm_mode_table.tsv`, `psm_mode_send.md` | 179-mode table, 264-entry master table, wire format |
| `s5ii_ptp_props.py` | Live PTP property framing (`0x9108`, `0x9409`, `0x06000013`) |
| `s5ii_ptp_props_desc_06000013.bin`, `ptp_quality_*_2026-11-28.bin` | PTP quality descriptor and lists |
| `MC8223_allmenu.xml`, `MC8223X_allmenu.xml` | Model menu declarations (UI/model evidence only) |
| `S5m2_V37.bin`, `S5m2XV27.bin` | Encrypted `.UPD` images; partition/size/entropy checks |
| `s5ii_firmware_research.md` | Established memory map, ICC, task, EEPROM, model-header facts |
| `psm_mode_table.tsv`, `codec_parity_modes_2026-11-28.csv` | 179-mode and 86-mode inventories |

### 1.2 Restrictions honored

- No camera, USB, PTP, rig, or `rigctl` script was executed.
- No device writes. The only persistent repository change is this report;
  temporary host-side disassembly files were written under `/tmp/opencode`.
- No firmware decryption was attempted.
- No patch design or implementation.

### 1.3 Static checks used

- Address/xref inspection with `llvm-objdump` and the existing `.dis` files.
- Exact little-endian 16-bit sequence search for the 30-ID and 86-ID sets
  across `psm`, `ptpip`, `usbd`, `nwa`, and the existing `.bin` dumps.
- Set intersection of the PTP descriptor lists with the 179-mode and 86-mode
  inventories.
- Partition-size and first-64-KiB entropy checks on `S5m2_V37.bin` and
  `S5m2XV27.bin` (both `program` and `compress_pr` are high-entropy ciphertext).
- Manual review of the nwa task window coverage and subscribe-veneer callers.

---

## 2. Gate map

### 2.1 Linux `psm` → `nwa` (the `cmd=0x0002` path)

This is the “videoquality set” path already established in
[`psm_mode_send.md`](../../../research/notes/ipc/psm_mode_send.md) and
[`evidence/codec_parity_gate_2026-11-28.md`](../../../research/evidence/codec_parity_gate_2026-11-28.md).

| Stage | Address / object | Evidence | Confidence |
|---|---|---|---|
| 179-entry psm mode table | VA `0x475200`, 16 B/entry, IDs `0x0012..0x0348` | `psm_mode_table.tsv`; `psm_mode_send.md` §2.1 | proven |
| 264-entry master setting table | VA `0x47B7D0`, 24 B/entry; `videoquality` groups `0x0A1` MOV (122), `0x0EE` ProRes (42), `0x05F` MP4 (13), `0x101` MP4 Lite (2) | `psm_mode_send.md` §2.2; `psm.dis` scan at `0x42BFA8` | proven |
| JSON set handler | `0x427010` (`PsmCmd_JsonSetsetting_VideoQuality`) | `psm_mode_send.md` §3.1 | proven |
| HTTP CGI set handler | `0x40C7F0` / `0x40E100` | `psm_mode_send.md` §3.2; `evidence/codec_parity_gate_2026-11-28.md` §2 | proven |
| Name → `(NetType, NetValue)` | `0x42BFA8` | `psm_mode_send.md` §3.1; `psm.dis` | proven |
| 512-byte send | `0x468E58` (`PsmReq_EvtSend`) → `/tmp/unix_sockstream_nwa` | `psm_mode_send.md` §3.3/§3.4 | proven |
| Wire layout | `+0x00 cmd=2`, `+0x04 msg_type=0`, `+0x08 seq`, `+0x0C status=0`, `+0x10 NetType`, `+0x14 NetValue` | `psm_mode_send.md` §4.3 | proven |
| Linux consumer | `nwa` opens ICC `0xC001`, sends to Core 2 ICC `0x8001`; 512 B payload in ICSM Pool 1 at `PA 0x4_0010_4000` | `psm_mode_send.md` §3.5; `nwa_icc_header.md` | proven |
| No model check in this set path | The `0x40C7F0..0x40E300` path does not call `NETUTIL_GetConfigModelNumber` (`0x4038B0` / wrapper `0x40A040`) | `psm.dis` inspection; `evidence/codec_parity_gate_2026-11-28.md` §2 | proven |

**Important nuance (new):** `NETUTIL_GetConfigModelNumber` *is* called elsewhere in
`psm`, in model-specific response/XML-generation paths:

- `0x4047E8` → wrapper `0x40A040` → PLT call at `0x40A07C`.
- Direct PLT calls at `0x461D64` and `0x46267C`.

Those calls are not in the `videoquality` set path. They are consistent with
`psm` selecting model-specific menu/capability text. They do not prove a model
check on the set path.

### 2.2 Core 2 ICC 0x8001 receive and fan-out

The receive path is established by `s5ii_core2_icc8001_8k.dis` and
`s5ii_core2_nwa_8k.dis`.

| Stage | Address | Evidence | Confidence |
|---|---|---|---|
| ICC 0x8001 callback | `0x1CB697C0` | `s5ii_core2_icc8001_8k.dis` lines 265–324; checks `ldrh [desc] == 1`, copies 0x30-byte node, enqueues | proven |
| RX task | `0x1CB69CC0` | `s5ii_core2_icc8001_8k.dis` lines 582–618; dequeues, maps/copies 512 B, frees block | proven |
| Router / fan-out | `0x1CB67180` | `s5ii_core2_nwa_8k.dis` lines 101–164; loops over subscriber list at `[x20]` and calls each entry | proven |
| Inline commands | `0x5000`, `0x5003`, `0x500D`, `0x500F` | `0x1CB671AC..0x1CB67274`; these are handled before fan-out | proven |
| Subscriber list head | `[[0x1_150C_D500]] = 0x1_142B_8D70`; array at `0x1_142B_8DA0` | `s5ii_p1_1150cd500_20.bin`; live snapshot in `s5ii_firmware_research.md` Step 24 | proven |
| Subscribe veneer | `0x1CB66F00` → implementation `0x1CB67390`; unsubscribe `0x1CB66F30` → `0x1CB67410` | `s5ii_p1_11cb66f00_100.dis` | proven |

The RX task invokes the payload callback through a runtime pointer loaded from
`[0x1CB69D68]` (`s5ii_core2_icc8001_8k.dis` lines 606–611). The prior dossier
identifies that runtime pointer as the router wrapper `0x1CB67290`; the static
dump only proves the indirect call, not the pointer value. Treat the
`0x1CB67290` assignment as **inferred** from the live dossier, not as a direct
static read.

### 2.3 Service-mode subscriber list (live snapshot)

`0x1_142B_8DA0` (`s5ii_p1_1142b8da0_100.bin`):

```
+0x00  u32 count = 3
+0x04  u32 capacity = 0x0E
+0x08  u64 subscriber[0] = 0x1_1CB6_9D70   (NwabTaskMain.c)
+0x10  u64 subscriber[1] = 0x1_1CF3_11F0   (dfs_api_ex.c)
+0x18  u64 subscriber[2] = 0x1_1D1F_2850   (linuxutil_openssl.c)
```

Proven from the 0x100-byte snapshot and `s5ii_firmware_research.md` Step 24.
This is the **Service Mode** list. A pattern scan for count 3–5, capacity
`0x0E`, and app/RTOS-range pointers across all `.bin` dumps finds only this
snapshot; no stock-mode variant is present in the existing dumps.

### 2.4 The service subscriber `0x1CB69D70`

`s5ii_core2_icc8001_8k.dis` lines 626–675:

- `0x1CB69D78`: compares command against `0x200C`.
- `0x1CB69D8C`: `0x200A` boundary.
- `0x1CB69D98`: `0x2008`.
- `0x1CB69DA8`: `0x2007`.
- `0x1CB69E18`: `cmd - 0x13000 - 1 <= 3`, accepting `0x13001..0x13004`.

It does **not** compare against `0x0002` and does not index a videoquality
table. Because `0x0002` is not one of the router's inline commands
(`0x5000`/`0x5003`/`0x500D`/`0x500F`), it necessarily reaches the subscriber
loop; the service-mode list simply has no handler for it. The only in-dump
caller of the subscribe veneer is `0x1CB69E5C` (`bl 0x1CB66F00`), which
registers `0x1CB69D70`. See `s5ii_core2_icc8001_8k.dis` line 685 and
`s5ii_p1_11cb66f00_100.dis`.

### 2.5 Coverage of the `nwa` task window

The Core 2 `nwa` task window plus adjacent linked code
(`0x1CB6_7000..0x1CB6_FFFF`) is covered by:

| Range | Artifact |
|---|---|
| `0x1CB67000..0x1CB68FFF` | `s5ii_core2_nwa_8k.dis` |
| `0x1CB69000..0x1CB6AFFF` | `s5ii_core2_icc8001_8k.dis` |
| `0x1CB6B000..0x1CB6EFFF` | `/tmp/core2_nwa_tail.dis` (local artifact) |
| `0x1CB6D000..0x1CB6FFFF` | `s5ii_core2_nwa_missing_12k.dis` (overlaps the tail) |

Across this full window, the only references to the subscribe/implementation
veneer are:

- `0x1CB69E5C` → `0x1CB66F00` (registers `0x1CB69D70`).
- No reference to `0x1CB67390`, `0x1CB67410`, or `0x1CB66F00` elsewhere in the
  covered ranges.

**Conclusion (proven across the covered window, with one caveat):** no direct
`bl 0x1CB66F00` caller other than `0x1CB69E5C` appears in the covered window.
An indirect call through a function pointer cannot be excluded by this scan.
Subject to that caveat, the stock-mode `cmd=0x0002` subscriber is not registered
by the `nwa` task module; it is registered by a separate RTOS module/task,
outside this window.

### 2.6 USB PTP path (the path that produced `0x201D`)

The live `0x201D` evidence comes from the USB PTP property path, not the
`nwa` path:

| Stage | Address / object | Evidence | Confidence |
|---|---|---|---|
| USB PTP transport | `04DA:2382`, `usbd` opens Core 3 ICC `0xC002` (`-0x3FFE`) and proxies raw USB transfers to Core 0 ICC channel `0x0001` | `extracted/rfs2/usbd` strings and disassembly `0x402630..0x402760`; `s5ii_firmware_research.md` Step 13 | proven |
| PTP property read | `0x9108` with property `0x06000013` | `s5ii_ptp_props.py` lines 258–307; `s5ii_allintra_test_plan.md` | proven (live evidence) |
| PTP property write | `0x9409`, payload `u32 propcode=0x06000013, u32 type=2, u16 value` | `s5ii_ptp_props.py` lines 258–307 | proven (live evidence) |
| PTP descriptor | current `u16` at `+0x58`, count `u32` at `+0x5A`, list `u16[]` at `+0x5E` | `s5ii_ptp_props.py`; descriptor bins | proven |
| MOV list | current `0x01F4`, 30 IDs (100/150/200 Mbps Long-GOP) | `ptp_quality_mov_2026-11-28.bin` | proven |
| MP4 list | current `0x016F`, 8 IDs (MP4 Long-GOP) | `ptp_quality_mp4_2026-11-28.bin` | proven |
| In-list write accepted | `0x01E6` → `0x2001` | `s5ii_allintra_test_plan.md` lines 277–283 | proven (live evidence) |
| Out-of-list write rejected | `0x01E4`, `0x00E5`, `0x017A` → `0x201D`; readback unchanged | `s5ii_allintra_test_plan.md` lines 282–288; `evidence/codec_parity_gate_2026-11-28.md` line 70 | proven (live evidence) |

**Response-code semantics:** PTP `0x201D` is `InvalidParameter`; the adjacent
`0x201B`/`0x201C` names are `InvalidDevicePropFormat`/`InvalidDevicePropValue`
(the names appear in the `psm` response string table at file offsets
`537624`/`537648`). The camera returned `0x201D`, not a property-format or
property-value error. That is consistent with rejecting a **parameter value**
against an enum/list, rather than rejecting the property itself.

**Handler location:** unknown. `psm`, `ptpip`, `usbd`, `nwa`, `libpvc.so`, and
`libnetutil.so` contain no 32-bit `0x06000013` constant and no PTP vendor
property table. `usbd` is a raw ICC bridge. The property parser is therefore
**inferred to be in the RTOS Core 0 USB/PTP stack** (high confidence). The
exact function, comparison instruction, and source table address are not in
any existing dump.

**`0xD406` note:** the prior evidence labels the probe “PTP `0xD406`,” but
`0xD406` does not appear in `psm`, `ptpip`, `usbd`, `nwa`, `libpvc.so`, or
`libnetutil.so`. The verified setter in the test plan is `0x9409` /
`0x06000013`. Treat `0xD406` as an unverified evidence label, not as a proven
opcode. This does not change the live `0x201D` observation, but it means the
exact request encoding should be re-checked before further use.

### 2.7 Gate map summary

```
Linux psm / cam.cgi
  mode name
    -> 0x42BFA8: (NetType, NetValue)
    -> 0x468E58: 512-byte cmd=0x0002
    -> /tmp/unix_sockstream_nwa
    -> nwa: ICC 0xC001 -> 0x8001, ICSM Pool 1
    -> Core 2 ICC 0x8001 (0x1CB697C0)
    -> RX task 0x1CB69CC0
    -> router 0x1CB67180
    -> subscriber list [[0x1_150C_D500]] / 0x1_142B_8DA0
         service mode: 3 entries, none handles cmd=2
         stock mode:  cmd=2 subscriber = UNKNOWN (not in any dump)
    -> validation table / mode table = UNKNOWN
    -> encoder configuration / video path = UNKNOWN

USB PTP path (the one with live 0x201D evidence)
  04DA:2382 -> usbd -> Core 0 ICC 0x0001 -> RTOS USB/PTP stack
    -> property 0x06000013
    -> MOV allowlist: 30 mode IDs; MP4 allowlist: 8 mode IDs
    -> out-of-list ID -> 0x201D InvalidParameter
    -> handler address / comparison = UNKNOWN
```

The two paths must not be conflated. The `0x201D` result is evidence about the
**PTP property allowlist**, not about the `nwa` `cmd=0x0002` subscriber.

---

## 3. Where is the model/feature check?

### 3.1 What is proven

1. **The PTP property has a positive mode-ID allowlist.** The descriptor is not
   an empty or “property unsupported” response; it enumerates 30 MOV / 8 MP4
   values. An in-list value is accepted; an out-of-list value returns
   `0x201D`. This is consistent with a membership check against the exposed
   enum; a generic parameter/state check cannot be excluded from these three
   samples alone. (Proven from the live descriptor/response pair.)
2. **The allowlist excludes all 86 S5 IIX-only IDs.** There is no All-Intra or
   ProRes ID in the S5 II MOV or MP4 descriptor. (Proven by set intersection;
   see §5.)
3. **The allowlist is not the 179-entry `psm` table.** The 30 MOV IDs are a
   strict subset of the 179 table; the table contains the 44 All-I MOV and 42
   ProRes IDs, but the descriptor does not. (Proven by mapping all 30 IDs into
   `psm_mode_table.tsv`.)
4. **No exact contiguous 16-bit encoding of the 30-ID list was found in
   `psm`.** An exact little-endian search for the 30-ID sequence (and every
   8-ID subsequence) in `psm` returns no hit. The same search in `ptpip`,
   `usbd`, and `nwa` returns no hit. (Proven negative for a 16-bit contiguous
   encoding in those binaries; a 32-bit, padded, reordered, or runtime-generated
   encoding is not excluded.)
5. **The service-mode `nwa` subscriber does not handle `cmd=2`.** `0x1CB69D70`
   handles only `0x2007..0x200C` and `0x13001..0x13004`. (Proven from the
   disassembly.)
6. **The stock-mode `cmd=2` registration is outside the `nwa` task image.**
   The dumped Core 2 window `0x1CB67000..0x1CB6FFFF` (the `nwa` task main
   window plus adjacent linked code) has no other direct `bl` caller of the
   subscribe veneer. (Proven for direct calls across the covered window; an
   indirect function-pointer call is not excluded.)

### 3.2 What is inferred

1. **The PTP handler is RTOS-side.** `usbd` is a raw USB↔ICC bridge; the Linux
   binaries contain no `0x06000013` constant or vendor-property parser. The
   RTOS Core 0 USB/PTP stack is the only remaining layer in the documented
   architecture. (High confidence, not a traced call.)
2. **The allowlist is a model/feature table, not a format-only filter.** The
   descriptor was captured in MOV; it still excludes 400/800 Mbps All-I and all
   ProRes. Therefore “MOV vs MP4” alone is not the gate. The list is consistent
   with the 93-mode S5 II menu and the 86-mode IIX menu difference. (Medium-high
   confidence.)
3. **The root cause is a model capability table in `program`.** The S5 II menu
   XML and the PTP enum are two model-filtered views of a shared capability
   set; the PTP enum applies an additional format/quality filter (30 MOV + 8
   MP4 vs 93 menu modes). The table is not in the Linux binaries, so it is
   likely compiled into `program` (encrypted) or derived from `eep_fix` at
   boot. (Medium confidence; address unknown.)

### 3.3 What is unknown

- The exact RTOS function that builds the `0x06000013` descriptor.
- The exact comparison instruction that returns `0x201D` (membership test,
  bitmask test, or a call into a mode table).
- The address and format of the source allowlist (30 MOV / 8 MP4).
- Whether the gate reads the compiled model number at `0x1_0F93_601C`
  (`0x0157` vs `0x0160`), a `ModelInfo` byte (`0x41`), an `eep_fix` field, or a
  separate feature bit.
- Whether the `cmd=0x0002` path uses the same allowlist, a different table, or
  no table at all.

### 3.4 Candidate tables/flags and why they are not yet proven

| Candidate | Evidence for | Evidence against / gap | Status |
|---|---|---|---|
| PTP 30/8-ID enum | Live descriptor and `0x201D` behavior; none of 86 present | Source array/handler not dumped; only the serialized response is known | **proven gate surface, unknown source** |
| Compiled model number `0x1_0F93_601C` (`0x0157`/`0x0160`) | Proven model identity; `nwa` 0x5004 builder reads it; menu selection differs by model | Only proven reader in dumps is the 0x5004 exporter at `0x1CB67D54/0x1CB67D6C`; no dumped gate compares it | **candidate, unproven** |
| `ModelInfo` byte `0x41` at `0x5004 +0x10` | `psm` `PsmUtil_ModelInfo_IsEnable_*` bit tests exist; S5 II value is `0x41` | ModelInfo describes model/year/PF, not a codec feature mask; no All-I/ProRes mapping | **candidate, weak** |
| `eep_fix` configuration block | `eep_fix` differs between S5 II/IIX; product strings and `0x1C404` selector exist | No isolated add-on flag; S5 IIX `eep_fix` plaintext is not available; block is opaque | **candidate, unproven** |
| `program` quality table | `program` differs between models; model menu and PTP enum both look model-filtered | `program` is AES-CTR ciphertext; no plaintext code/table | **candidate, inaccessible statically** |
| `compress_pr` | Differs between models; compressed program segment | Encrypted/compressed; no plaintext | **candidate, inaccessible statically** |

**Literal-reference check:** an 8-byte little-endian scan for the model-number
address `0x1_0F93_601C` across every `.bin` dump finds exactly one hit:
`s5ii_core2_nwa_8k.bin +0xE18`, the literal loaded by the `0x5004` builder at
`0x1CB67D6C`. No other dumped code contains a literal reference to the model
header. This does not exclude an `adrp`/`add`-computed reference, but it is a
useful negative finding: the gate is not visible as a direct model-header read
in the current dumps.

---

## 4. Does the RTOS contain the All-Intra/ProRes encoder and config path?

### 4.1 What the existing dumps contain

The dumped RTOS modules cover:

- Core 2 `nwa` transport and NwabTaskMain API (`0x1CB67000..0x1CB6FFFF`).
- Core 0 service-mode USB dispatcher (`0x1FCE...`), `evm_usbif.c` event router,
  ICC ISR, async handler tables.
- ISP/SEN/SRO/B2B/B2R/R2Y/CNOFL/IPU/RSZ/HDR/LTM/TDNR pipeline tasks.
- Audio, display/OSD, DFS, EEPROM, key/input, T-Kernel core, OSAL tables.
- 127 static T-Kernel tasks and 308 OSAL task IDs.

No existing dump was found to contain:

- A video encoder task (H.264/HEVC/ProRes) or a rate-control/GOP table.
- An identified/decoded table or list of the 86 S5 IIX mode IDs. (A raw 16-bit
  scan finds sparse hits in the 8.9 MB config bundle and DFS blocks, but no
  structure matching the 86-mode set; these are not decoded as a mode table.)
- The strings `ProRes`, `All-Intra`, `ALL-I`, `apcn`, `apch`, `AVCI`, or
  equivalent codec-profile identifiers.
- A literal `0x06000013` property constant, a literal `0x201D` immediate, or
  the 30-ID source array.

The 127 static task names include `AUD_*`, `SEN_*`, `SRO*`, `B2B*`, `B2R*`,
`R2Y*`, `CNOFL*`, `CNOTF*`, `IPU*`, `RSZ*`, `HDR*`, `LTM*`, `TDNR*`, `JPEG`,
`IPCUS*`, `IPCUR*`, `KEY`, and `IDLE*`. There is **no** `ENC`, `CODEC`,
`MOVIE`, `REC`, or `PROres` task in the static set. The video encoder is
plausibly one of the 308 dynamic OSAL tasks, but those task names are opaque
`TSKxxxx` IDs and their entries are not in the static task table.

**Confidence:** proven negative for the covered dumps; not proof of absence in
the full RTOS.

### 4.2 Evidence consistent with a common encoder/hardware base

- S5 II and S5 IIX share the same SoC, sensor, and 48/58 firmware partitions,
  including all `dsp_kizu_c/d`, `raw_kizu_c/d`, `hm_*`, and `hr_*` modules.
  Only 10 partitions differ: `program`, `compress_pr`, `postboot1_r` (×2),
  `postboot3_r` (×2), `postboot5_r` (×2), `eep_fix`, and `osdover`.
  (`s5ii_firmware_research.md` §3.)
- `osddata` (18.6 MB) is identical between the two models and contains the
  S5 IIX UI assets. This proves the UI side is shared; it does not prove the
  encoder backend. (`s5ii_firmware_research.md` §3.)
- The S5 IIX is a firmware feature tier of the same hardware (inferred); All-Intra
  and ProRes are encoder configuration modes, not new sensor hardware. This is
  circumstantial, not a binary proof.
- The PTP rejection is `InvalidParameter` (value not allowed), not
  `OperationNotSupported` or `DevicePropNotSupported`. The property and its
  framing are recognized; the specific value is rejected. This is consistent
  with a value allowlist in front of a potentially present encoder.

### 4.3 Evidence against “the encoder path is present”

- No existing dump was found to contain an encoder task, codec profile string,
  GOP/rate-control table, or an identified All-Intra/ProRes mode ID table.
- The `program` and `compress_pr` partitions differ between S5 II and S5 IIX.
  They are AES-CTR ciphertext (entropy ≈ 7.997 bits/byte for the first 64 KiB),
  so the difference cannot be attributed to a single flag or table from the
  `.UPD` images.
- The S5 II `program` is the same allocated size as the IIX `program`
  (46,923,776 B), but partition size is not code size; this is not evidence
  that the X-only code is present.

### 4.4 Evidence against “the encoder path is absent”

- The hardware/SoC and the DSP/ISP partitions are shared.
- The Linux `psm` 179-mode table and the 260 unique mode strings include the 86
  X-only names; the strings are not model-gated in the Linux binary.
- The PTP response is a value rejection, not an unsupported-operation response.
- The 86 modes are present in the S5 IIX menu XML and absent from the S5 II
  menu XML; this is a model/UI difference, not proof of a hardware difference.

### 4.5 Verdict

**The S5 II firmware is proven to expose a model-filtered mode/property selection
layer that rejects the 86 IDs before the encoder is reached (for the PTP path);
the handler is inferred to be RTOS-side.** The external S5 IIX read confirms
that the 86 IDs are valid property values on the IIX, so the allowlist is
model-specific. **It is still not proven that the S5 II contains the
All-Intra/ProRes encoder configuration path, and it is not proven to lack it.**
The honest classification is:

> **Gated at the mode-selection/property allowlist; encoder/config path
> unresolved.**

A “present but gated” claim is justified for the **mode-selection layer**. A
“present but gated” claim for the **encoder** is not yet justified. An “encoder
absent” claim is also not justified.

---

## 5. The 86 gated modes

### 5.1 Family summary and likely gate class

Counts and IDs are from
[`evidence/codec_parity_modes_2026-11-28.csv`](../../../research/evidence/codec_parity_modes_2026-11-28.csv).
Gate classes:

- **G1 — PTP property allowlist / model mode filter.** The mode ID is absent
  from the S5 II `0x06000013` enum; out-of-enum writes return `0x201D`.
  (Descriptor absence proven for all 86; live `0x201D` proven for the three
  All-Intra candidates listed below.)
- **G2 — Encoder profile/GOP config.** All-Intra needs GOP=1 and a different
  rate-control profile; ProRes needs a ProRes encoder profile. (Unresolved;
  not observed in any dump.)
- **G3 — Rate/thermal/storage budget.** 600/800 Mbps and 5.8K/3.3K ProRes are
  high-sustained-write modes. (Secondary; not the immediate rejection because
  400/200 Mbps All-I is also rejected.)
- **G4 — Raster/scaler config.** 5.8K/3.3K/A4K may need different scaler/encoder
  rasters. (Secondary; 4K/C4K/FHD All-I is also rejected.)
- **G5 — Model/feature root cause.** Compiled model `0x0157` vs `0x0160`,
  `eep_fix`, or a `program` capability table. (Candidate; address unknown.)

| Family | Count | NetType | NetValue range | Direct PTP test | Likely gate class |
|---|---:|---|---|---|---|
| All-Intra MOV 200 Mbps (FHD) | 8 | `0x0A1` | `0x28..0x4B`, `0xC9`, `0xDE` | none directly; enum absent | **G1** primary; G2 secondary; G5 candidate |
| All-Intra MOV 400 Mbps (4K/C4K/A4K/FHD) | 14 | `0x0A1` | `0x2E..0x61`, `0xC7`, `0xD2` | `0x017A`, `0x00E5` → `0x201D` | **G1** primary; G2 secondary; G5 candidate |
| All-Intra MOV 600 Mbps (4K/C4K/A4K) | 11 | `0x0A1` | `0x9C..0xBF`, `0xF9..0xFD` | none directly; enum absent | **G1**; G2; G3; G5 |
| All-Intra MOV 800 Mbps (4K/C4K/A4K) | 11 | `0x0A1` | `0x9A..0xBE`, `0xF8..0xFC` | `0x01E4` → `0x201D` | **G1**; G2; G3; G5 |
| ProRes 5.8K 17:9 (422/422 HQ) | 8 | `0x0EE` | `0x29..0x30` | none directly; enum absent | **G1**; G2 (ProRes); G3/G4; G5 |
| ProRes 3.3K (422/422 HQ) | 10 | `0x0EE` | `0x31..0x3A` | none directly; enum absent | **G1**; G2; G4; G5 |
| ProRes C4K (422/422 HQ) | 12 | `0x0EE` | `0x11..0x1C` | none directly; enum absent | **G1**; G2; G5 |
| ProRes FHD (422/422 HQ) | 12 | `0x0EE` | `0x1D..0x28` | none directly; enum absent | **G1**; G2; G5 |

**Notes:**

- The PTP tests cover only three All-Intra candidates. The other 83 are
  “enum-absent,” not directly write-tested. Do not describe all 86 as
  individually rejected by a live write.
- No ProRes mode has been write-tested. Its rejection is inferred from the
  descriptor set (zero ProRes IDs in the S5 II MOV enum), not from a live
  `0x9409` write.
- XML presence/absence is **UI/model evidence only**. It is not used here to
  prove backend presence or absence.

### 5.2 Full per-mode inventory

The complete 86-row inventory with `id_hex`, name, family, format, resolution,
fps, bitrate, `net_type`, `net_value`, XML title, and declared model flags is
the existing CSV:
[`evidence/codec_parity_modes_2026-11-28.csv`](../../../research/evidence/codec_parity_modes_2026-11-28.csv).
It is not duplicated here; the family counts above sum to 86 (8+14+11+11 +
8+10+12+12).

The stock MOV allowlist in the 4K filter state, for contrast, is exactly 30
IDs; the expanded state has 38 and adds 6K/5.9K/120p, still with zero gated IDs.

```
100 Mbps: 0x00F6 0x01FF 0x0201 0x01A4 0x00F8 0x0202 0x00FA 0x0203
150 Mbps: 0x00ED 0x02E7 0x00F0 0x02EA 0x017D 0x01EA 0x00DE 0x01EB
          0x00E4 0x01F4 0x00E6 0x01F5
200 Mbps: 0x02E6 0x019C 0x01E6 0x0192 0x01E9 0x0194 0x01F0 0x0196
          0x01F3 0x0198
```

Every one of these maps to a MOV mode in `psm_mode_table.tsv` whose 179-table
name has no `-I` suffix; prior stock evidence identifies the 150/200 Mbps set as
Long-GOP. None is All-Intra or ProRes. The stock MP4 allowlist is 8 IDs:
`0x01AE 0x016E 0x00B1 0x016F 0x00B3 0x0012 0x0014 0x00B4`.

### 5.3 PTP descriptor evidence

| Descriptor | Size | Current | Count | List character |
|---|---:|---|---:|---|
| `ptp_quality_mov_2026-11-28.bin` | 154 B | `0x01F4` | 30 | MOV Long-GOP 100/150/200 |
| `ptp_quality_mov_any_2026-11-28.bin` | 170 B | `0x02DE` | 38 | expanded MOV; adds 6K/5.9K and 120p |
| `ptp_quality_mp4_2026-11-28.bin` | 110 B | `0x016F` | 8 | MP4 Long-GOP |

Layout: current `u16` at `+0x58`, count `u32` at `+0x5A`, list `u16[]` at
`+0x5E` (`s5ii_ptp_props.py`; descriptor parser). The expanded MOV list also
contains **zero** gated IDs; it adds stock 6K/5.9K and 120p modes only.

---

## 6. Missing dumps and read-only capture plan

No execution is proposed here. The following are read-only capture targets for a
separate session. They are ordered by information per byte.

| # | Missing artifact | Address / range | Size | Question it answers |
|---|---|---|---:|---|
| 1 | Stock-mode `nwa` subscriber array | `0x1_142B_8DA0` | `0x40` B | Which callback handles `cmd=2`? |
| 2 | `cmd=2` callback + callees | callback pointer from #1 | 4–16 KiB | Does `cmd=2` have an allowlist/encoder path? |
| 3 | RTOS PTP property handler | Core 0 chain `0x1_1D12_7C10` / `0x1_1D3B_2010` / `TSK1156` | 12 KiB + data | Where is `0x201D` produced? |
| 4 | S5 IIX / alternate-configuration S5 II reference | PTP descriptor + `0x9421` | 170 B + 8.9 MB | Is the gate model/config or encoder? |
| 5 | Targeted `program`/app window | callback/task-dependent | 1–2 MB | Does the 30/86-ID table exist in code? |

### 6.1 Missing artifact 1 — stock-mode subscriber list (highest value)

**What is missing:** the stock-mode contents of the Core 2 `nwa` subscriber
list at `0x1_142B_8DA0`, after Linux `psm` has connected and registered its
`cmd=0x0002` handler.

**Why it answers the question:** the service-mode list has 3 entries; stock mode
should have a 4th (or a replaced) entry. The new callback pointer is the
`cmd=2` subscriber. Its code contains the path from the 512-byte command to the
mode/quality validation and, if present, the encoder setup.

**Capture plan (read-only):**

1. Boot stock mode (not Service Mode), connect `psm` as usual (Wi-Fi/HTTP or
   the normal PC tether path), and leave it idle.
2. Read the pointer at `0x1_150C_D500` (8 B) and the array at
   `0x1_142B_8DA0` (`0x40` B: count, capacity, up to 4–6 pointers).
3. If count > 3, record the new pointer(s). If count is still 3, issue one
   read-only `getsetting&type=videoquality` (no set) to force subscriber
   registration, then re-read.
4. Dump `0x1000` bytes at each new callback pointer, plus `0x400` bytes before
   and after for the literal pool/veneer.
5. Dump `0x1_150C_D710` (8 B router/task pointers) for context.

**Safe read methods:** `op 0x48` 4-byte reads for 64-bit VAs with bit 31 clear
(the usual `0x1_...` app/RTOS addresses), or `op 0x75` 2-byte reads as fallback.
Do not use `op 0x48` on bit-31-set addresses or the video ring.

**Feasibility caveat:** the stock-mode subscriber list exists only while stock
mode is running, but `op 0x48`/`op 0x75` reads are exposed by the **Service Mode**
gadget (`04DA:2370`), not the stock PTP gadget (`04DA:2382`). The two states are
not simultaneously available. This capture is therefore **not executable as
written** without either (a) a volatile stock-mode payload that reads the list
and logs it (Class V, not read-only), or (b) a static scan of the app region in
Service Mode for the subscriber code. Treat §6.1 as a design sketch, not a
ready read-only procedure.

**What it proves:** the exact `cmd=2` subscriber address and its registration
path. **What it does not prove:** whether the encoder exists; that requires
following the callback into the mode/encoder code.

### 6.2 Missing artifact 2 — the callback's validation/encoder callees

Once artifact 1 gives a callback address:

1. Dump the callback and its first-level callees (typically 4–16 KiB total).
2. Search the dump for:
   - a `cmp`/`tbz`/`tbnz` against a mode ID or a `NetValue`;
   - a table of 16-bit mode IDs or `(NetType, NetValue)` pairs;
   - a call into a video/encoder task or a `program`/`compress_pr` region;
   - reads of `0x1_0F93_601C` (model number), `0x1_0F87_xxxx` (`eep_fix`), or
     `0x1_0F82_xxxx` (`eep_ow`).
3. If the callback is a thin dispatcher, follow the branch target for
   `NetType 0x0A1` and `0x0EE`.

**What it proves:** whether the `cmd=2` path has its own allowlist and whether
it reaches an encoder configuration function. This is the cleanest way to
separate “present but gated” from “absent” on the path the task originally
asked about.

### 6.3 Missing artifact 3 — the PTP property handler

The live `0x201D` evidence is on the USB PTP path, so this is the most direct
way to the rejection address.

**What is missing:** the RTOS Core 0 function that parses PTP property
`0x06000013`, builds the 30/8-ID descriptor, and validates `0x9409` writes.

**Capture plan (read-only):**

1. The USB PTP transport uses Core 0 ICC channel `0x0001`; the documented
   service-mode callback chain is `0x1_1D12_7C10` → `0x1_1D3B_2010` →
   `TSK1156` (`0x1_1FD0_1980`) → service dispatcher. In stock mode the PTP
   branch may be a different message type on the same channel.
2. Dump `0x1_1D12_7C10`, `0x1_1D3B_2010`, and `0x1_1FD0_1980` (4 KiB each),
   plus the ICC context at `0x1_178B_2338` (0x200 B).
3. Dump the Core 0 task's data/rodata window once the PTP branch is identified;
   search for the 30-ID array, `0x06000013`, and `0x201D`.
4. If the handler is not in those windows, use a read-only PTP `0x9108` request
   and snapshot the active Core 0 task/DTQ state to identify the PTP task.

**What it proves:** the exact validation address and whether it is a list
membership test, a bitmask, or a call to a model table. **What it does not
prove:** encoder presence; the PTP handler likely stops before the encoder.

**Live read-only update (2026-11-28):** the first targeted dumps were taken:
1 KiB at `0x1_1D12_7C10`, `0x1_1D3B_2010`, `0x1_1FD0_1980`, and
`0x1_178B_2338`, plus 16 KiB at `0x1_1D3B_0000` and `0x1_1FD0_0000`. None
contains `0x06000013`, `0x201D`, the 30-ID MOV sequence, any three consecutive
MOV IDs, or a `qid, 0x8000|qid` pair. The handler is **not in the immediate
Core 0 service-mode chain**; it is likely in a stock-mode PTP branch or a
different module. Evidence:
[`evidence/ptp_core0_dump_2026-11-28.md`](../../../research/evidence/ptp_core0_dump_2026-11-28.md).

### 6.4 Missing artifact 4 — an S5 IIX or alternate-configuration S5 II reference

The cleanest way to distinguish “model table” from “encoder absent” is a
reference state:

1. **S5 IIX body (read-only):** read the `0x06000013` MOV descriptor and the
   stock-mode `nwa` subscriber list. If the IIX descriptor contains the 86 IDs,
   the gate is model/property, not encoder absence. If it still excludes them,
   the gate is deeper.
2. **S5 II in an alternate stock configuration (read-only):** dump `0x9421`
   before and after the stock change; diff the 8.9 MB setup bundle to isolate
   the configuration record. This matches the reference request in
   `s5iiresearch/s5ii_firmware_research.md` Step 32.
3. **S5 IIX `program` plaintext** is not available; do not attempt decryption
   or patch.

### 6.5 Missing artifact 5 — targeted `program`/app dump (fallback)

If the above cannot identify the table, a targeted live dump of the RTOS
application region can be searched for the 30/86 ID table:

- Cached VAs: `0x1_1CA3_9000..0x1_1DB1_9000` (17.7 MB app region) and the
  `program` text `0x1_0F92_6000..0x1_1464_E280`.
- A full 17.7 MB dump at ~1.5 KiB/s is impractical (hours). Prefer 1–2 MB
  windows around the callback/task identified in artifacts 1–3.
- Search the dump for the exact 30-ID sequence, the 86 IDs, `ProRes`/`All-I`
  strings, and `0x06000013`.
- Do not use `op 0x48` on the video ring (`0x1_C27E_0000+`) or bit-31-set
  addresses.

### 6.6 Decision criteria (what would change the verdict)

| Observation from the read-only artifacts | Verdict it supports |
|---|---|
| Stock-mode `cmd=2` callback contains a 30/8-ID allowlist and no 86 IDs | `cmd=2` path is gated by the same model allowlist; encoder path still unknown |
| Stock-mode `cmd=2` callback contains the 86 IDs but filters by model/flag | Mode table is present but gated; encoder path may be reachable |
| Stock-mode `cmd=2` callback reaches an encoder-config function | At least part of the encoder/config path is present on the `cmd=2` path |
| PTP handler builds the enum from a table that contains the 86 IDs but filters them | PTP gate is a model filter in front of a present mode table |
| PTP handler has no 86-ID entries anywhere in its table/rodata | Mode table absent at the PTP layer; encoder still not decided |
| Encoder task dump contains ProRes/All-I profile setup and rate-control code | Encoder path present; the remaining issue is mode selection |
| Encoder task dump has no such code, while the mode table is present | Encoder path absent or implemented elsewhere; need a wider search |

These criteria are intentionally about **what the artifact would show**, not
about a patch. No artifact above is claimed to exist today.

### 6.7 Note

- XML absence alone does not show that an encoder is absent.

---

## 7. Confidence and explicit unknowns

| Claim | Status | Evidence |
|---|---|---|
| Linux `psm` maps mode name → `(NetType, NetValue)` and sends 512 B `cmd=2` | **proven** | `psm_mode_send.md`; `psm.dis` 0x42BFA8/0x468E58 |
| Linux set path does not model-check the name | **proven** | `psm.dis` 0x40C7F0/0x40E100; prior gate note §2 |
| `nwa` sends 512 B to Core 2 ICC 0x8001 via ICSM Pool 1 | **proven** | `psm_mode_send.md` §3.5; `nwa_icc_header.md` |
| Core 2 receive is `0x1CB697C0` → RX `0x1CB69CC0` → router `0x1CB67180` | **proven** | `s5ii_core2_icc8001_8k.dis`; `s5ii_core2_nwa_8k.dis` |
| Service-mode subscriber list has 3 entries, none handles `cmd=2` | **proven** | `s5ii_p1_1142b8da0_100.bin`; `0x1CB69D70` disasm |
| The full `nwa` task window has no other subscribe caller | **proven for covered window** | `nwa_8k`, `icc8001_8k`, `nwa_missing_12k`, `core2_nwa_tail` |
| The stock-mode `cmd=2` subscriber is outside the `nwa` task | **inferred** | absence in covered window; stock-mode behavior implies a subscriber exists |
| `usbd` is a raw USB↔ICC bridge; PTP property parser is RTOS-side | **inferred (high)** | `usbd` imports/strings/disasm; no property constant in Linux binaries |
| PTP `0x06000013` MOV enum has 30 IDs (4K filter) / 38 (expanded), MP4 has 8 | **proven** | descriptor bins; `s5ii_ptp_props.py` |
| None of the 86 gated IDs is in the S5 II PTP enum | **proven** | set intersection of descriptor lists and CSV |
| In-list write accepted, out-of-list write returns `0x201D` | **proven (live evidence)** | `s5ii_allintra_test_plan.md` |
| The PTP gate is a positive mode-ID allowlist | **inferred (high)**; descriptor and accept/reject behavior are proven | descriptor + accepted/rejected pair; mechanism not traced |
| The allowlist source table/address is unknown | **unknown** | no dump contains the 30-ID array or handler |
| The gate reads model `0x0157`/`0x0160` | **unknown** | only proven reader is the 0x5004 exporter |
| The gate reads `eep_fix` | **unknown** | no isolated add-on flag; IIX plaintext unavailable |
| The RTOS contains an All-Intra/ProRes encoder path | **unknown** | no encoder task/table/string in dumps |
| The RTOS lacks an All-Intra/ProRes encoder path | **unknown / not proven** | shared hardware and IIX mode tier are counter-evidence |
| The 86 modes are “present but gated” at the mode-selection layer | **proven for PTP; inferred for `cmd=2`** | PTP allowlist; `cmd=2` subscriber unmapped |
| A patch would enable the 86 modes | **unknown / not claimed** | no gate address; no encoder evidence |
| S5 IIX `0x06000013` MOV list contains the 86 gated IDs | **external report** | user-reported external read-only probe; exact JSON pending |

### 7.1 Explicit unknowns

1. Address and code of the stock-mode `cmd=0x0002` subscriber.
2. Address and code of the RTOS PTP property `0x06000013` handler.
3. Address, format, and owner of the 30/8-ID allowlist.
4. Whether the allowlist is keyed by compiled model, `ModelInfo`, `eep_fix`, a
   `program` table, or a combination.
5. Whether the `cmd=0x0002` path shares the PTP allowlist.
6. Whether the S5 II RTOS contains a usable All-Intra encoder configuration
   (GOP=1, rate control) and a ProRes encoder/profile.
7. Whether the encoder is a dedicated block, a DSP task, or an ARM task; no
   encoder task has been identified in the 127 static tasks or the 308 OSAL IDs.
8. The meaning of the `0xD406` label in the prior evidence; it is not present
   in the extracted Linux binaries.

---

## 8. Appendix — key address index

### 8.1 Linux `psm`

| Address | Meaning |
|---|---|
| `0x427010` | JSON `PsmCmd_JsonSetsetting_VideoQuality` |
| `0x40C7F0` / `0x40E100` | HTTP CGI videoquality set path |
| `0x42BFA8` | mode name → `(NetType, NetValue)` |
| `0x42BE70` | 264-entry mode-name lookup (prior evidence) |
| `0x475200` | 179-entry mode table (16 B/entry) |
| `0x47B7D0` | 264-entry master setting table (24 B/entry) |
| `0x468E58` | `PsmReq_EvtSend` (512 B to `nwa`) |
| `0x40A040` / `0x40A07C` | `NETUTIL_GetConfigModelNumber` wrapper/PLT |
| `0x4047E8`, `0x461D64`, `0x46267C` | model-getter call sites (not the videoquality set path) |

### 8.2 Core 2 RTOS

| Address | Meaning |
|---|---|
| `0x1CB697C0` | ICC 0x8001 receive callback |
| `0x1CB69CC0` | RX task |
| `0x1CB67180` | command router / subscriber fan-out |
| `0x1CB66F00` / `0x1CB67390` | subscribe veneer / implementation |
| `0x1CB66F30` / `0x1CB67410` | unsubscribe veneer / implementation |
| `0x1CB67500` | send 512 B event |
| `0x1CB69D70` | service-mode NwabTaskMain subscriber |
| `0x1CB69E5C` | only in-dump `bl 0x1CB66F00` caller |
| `0x1CB67D30` | 0x5004 model-config packet builder |
| `0x1CB67D54` / `0x1CB67D6C` | loads version `0x1_0F93_6008` / model `0x1_0F93_601C` |
| `0x1_150C_D500` | subscriber-list head pointer |
| `0x1_142B_8DA0` | subscriber array (count, capacity, pointers) |

### 8.3 PTP / USB

| Address / object | Meaning |
|---|---|
| `0x1_1D12_7C10` | Core 0 ICC channel 1 callback (service-mode chain) |
| `0x1_1D3B_2010` | service-mode downstream |
| `0x1_1FD0_1980` | `TSK1156` service-mode task |
| `0x1_178B_2338` | live Core 0 ICC context |
| `0x06000013` | PTP movie quality property |
| `0x9108` | PTP get property descriptor |
| `0x9409` | PTP movie-config sub-property set |
| `0x201D` | PTP `InvalidParameter` |

### 8.4 Model-header / firmware

| Address / object | Meaning |
|---|---|
| `0x1_0F93_6000` | `program + 0x10000` header |
| `0x1_0F93_6008` | version `0x0374` |
| `0x1_0F93_601C` | model number `0x0157` (MC8223) / `0x0160` (MC8223X) |
| `0x1_0F87_0000` | `eep_fix` mirror (128 KiB) |
| `0x1_0F82_5C26` / `0x1_0F82_5C28` | `eep_ow` destination fields |
| `S5m2_V37.bin` `program` | 46,923,776 B, AES-CTR ciphertext |
| `S5m2_V37.bin` `compress_pr` | 16,777,216 B, AES-CTR ciphertext |

---

## 9. One-sentence answer per task question

1. **Where does the 512-byte `0x0002` command enter, and which subscriber
   handles it?** It enters Core 2 through ICC `0x8001` at `0x1CB697C0`, is
   dequeued by `0x1CB69CC0`, and is fanned out by `0x1CB67180`; the stock-mode
   `cmd=2` subscriber is **not in any existing dump** and is not registered by
   the `nwa` task module.

2. **Where is the model/feature check that produces `0x201D`?** The observed
   behavior is consistent with the PTP `0x06000013` **30-entry MOV / 8-entry
   MP4 mode-ID allowlist**; out-of-list values return `0x201D`. The exact RTOS
   comparison address and source table are **unknown** because the PTP handler
   is not dumped. The `cmd=2` path's check, if any, is a separate unknown.

3. **Does the S5 II RTOS contain the All-Intra/ProRes encoder/config path?**
   **Unknown.** The mode-selection/property layer is proven gated; the encoder
   path is not demonstrated in any dump and is not proven absent. The evidence
   is consistent with “present but gated at the model table,” but does not
   prove it.

4. **What additional read-only dump would answer the remaining question?**
   First, the stock-mode subscriber array at `0x1_142B_8DA0` (count + callback
   pointers); then 4 KiB of the new `cmd=2` callback and its callees. For the
   `0x201D` path specifically, the Core 0 PTP property handler for
   `0x06000013` (starting from the `0x1_1D12_7C10`/`0x1_1D3B_2010`/`TSK1156`
   chain). An S5 IIX or alternate-configuration S5 II `0x9421`/descriptor reference is the
   cleanest external control.

---

## 10. Safety and scope statement

This report is host-side static analysis only. No camera was accessed; no USB,
PTP, rig, or `rigctl` command was run; no device, flash, EEPROM, calibration, or
boot-chain write was performed. No patch is proposed. The read-only capture plan
in §6 is a plan only.
