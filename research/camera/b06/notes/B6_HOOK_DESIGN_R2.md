# B6 Hook Design R2 — Request + Acceptance Lifecycle

**Status: WITHDRAWN — do not install.** The payload is retained only as a
record of the attempt. Review found CPU 0 slot/header overlap, acceptance
updates that bypass the seqlock, incomplete record initialization,
same-core reentrancy risk, and conflicting address-normalization
instructions. B7 supersedes this hook.

Assembled offline, not installed, not run on the camera. Payload: 720 bytes,
exactly the cave size. Files: `stage_b6/stage_b6_raw_hook_r2.S`,
`.bin`, `.disasm.txt`.

This replaces the withdrawn 176-byte trampoline plan. It addresses the review's
high-severity issues: cave space, concurrent writers, missing timestamp, lost
event history, alias normalization, and the request-vs-submission distinction.

---

## 1. Cave Layout

Cave: `0x1_1FCF0000..0x1_1FCF02CF` (720 B). The op 0x66 handler at
`0x1_1FCF02D0` is untouched.

| Offset | VA (cached) | Size | Use |
| ---: | :--- | ---: | :--- |
| `0x000` | `0x1_1FCF0000` | `0x140` | Installer: restore handler, patch two sites, cache maintenance, marker |
| `0x140` | `0x1_1FCF0140` | `0x110` | Entry trampoline (request record) |
| `0x250` | `0x1_1FCF0250` | `0x80` | Acceptance trampoline |
| `0x2CC` | `0x1_1FCF02CC` | 4 | `b 0x1_1D773FD4` return |

The installer no longer verifies the stock sites; the host preflight must do
that before writing. This keeps the installer under `0x140`.

---

## 2. Hook Sites and Branch Words

| Site | Stock word | Meaning | Hook target | Branch word |
| :--- | :--- | :--- | :--- | :--- |
| `0x1_1D2ED850` | `0xAA0103E0` | `mov x0,x1` (RAW wrapper entry) | `0x1_1FCF0140` | `0x14A80A3C` |
| `0x1_1D773FD0` | `0xD2806002` | `mov x2,#0x300` (dispatcher accepted/copy) | `0x1_1FCF0250` | `0x1495F0A0` |

Branch-distance checks:

- `0x1_1FCF0140 - 0x1_1D2ED850 = 0x2A028F0` (~42.0 MiB)
- `0x1_1FCF0250 - 0x1_1D773FD0 = 0x257C280` (~37.5 MiB)

Both are inside the AArch64 `B` range (±128 MiB).

The entry trampoline executes the original `mov x0,x1` and returns to
`0x1_1D2ED854`. The acceptance trampoline executes the original
`mov x2,#0x300` and returns to `0x1_1D773FD4` with a direct branch at
`0x1_1FCF02CC` (word `0x176A0F42`).

---

## 3. Ring Layout

Base: `0x1_C8C1_0000` (cached) / `0x4_C8C1_0000` (uncached).  
This is the unallocated high-ring headroom; 12 KiB is used.

```
+0x0000  header
           +0x00  magic/version (host-written)
           +0x04  installer marker 0xC0DEB602 / 0xDEADB602
+0x1000  CPU 0 slot
+0x2000  CPU 1 slot
+0x3000  CPU 2 slot
+0x4000  CPU 3 slot
```

Each slot (`+cpu*0x1000`):

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u32 | write index (mod 32) |
| `+0x04` | u32 | reserved |
| `+0x08` | u64 | last record pointer (entry trampoline) |
| `+0x40` | 32×0x60 | record ring |

Record (0x60 bytes):

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u32 | seqlock (`odd` while writing, `even` stable) |
| `+0x04` | u32 | event type: 1 = request, 2 = accepted |
| `+0x08` | u64 | request timestamp (`CNTVCT_EL0`) |
| `+0x10` | u64 | `write_raw_in*` param |
| `+0x18` | u64 | caller `x30` |
| `+0x20` | u32 | `request_id` |
| `+0x24` | u32 | `process_id` |
| `+0x28` | u32 | `entry0.bit_width` |
| `+0x2C` | u32 | `entry0.pack` |
| `+0x30` | u32 | `entry0.raw_compress` |
| `+0x34` | u32 | `entry0.color_pattern` |
| `+0x38` | u64 | `entry0.raw_addr` |
| `+0x40` | u32 | `entry0.lineoffset` |
| `+0x44` | u32 | `entry0.width` |
| `+0x48` | u32 | `entry0.height` |
| `+0x4C` | u32 | acceptance status: 0 = not accepted, 1 = accepted |
| `+0x50` | u64 | acceptance timestamp (written by acceptance hook) |
| `+0x58` | u64 | result/state pointer (`x21`) |

The host reads a record, checks `seq` is even and unchanged before/after, and
discards torn records. The write index is per-CPU; there is no cross-core
read-modify-write.

---

## 4. Synchronization Analysis

- **Per-CPU slots.** The record address is selected by `MPIDR_EL1 & 0xFF`;
  cores never write the same slot. The main concurrency risk is removed.
- **Seqlock.** A same-core re-entry can still overwrite a record; the host
  discards it if `seq` changes or is odd. No lock or IRQ disable is used.
- **Ordering.** The trampoline does `dmb ish` before releasing the sequence.
  The host reads through the uncached alias, so it sees the stores in order.
- **No USB/DFS/MMIO in the trampoline.** Only DRAM ring stores, `MPIDR_EL1`,
  `CNTVCT_EL0`, and `NZCV`.
- **Acceptance correlation.** The acceptance hook reads the slot's
  `last record pointer`, checks that the record's `param` equals `x19`, and
  only then sets `status=1`, `accept_ts`, and `result`. If the acceptance runs
  on a different core or another request intervened, it skips; the host sees a
  request record with `status=0` and must not treat it as accepted.

---

## 5. Milestones

| Milestone | How measured | Status |
| ---: | :--- | :--- |
| **M1 — RAW requested** | Entry record (event 1) exists | Instrumented |
| **M2 — request accepted** | Same record `status=1` with later `accept_ts` | Instrumented at dispatcher copy |
| **M3 — transfer complete** | Not yet instrumented; needs the per-container worker/completion signal | **Open** |
| **M4 — valid Bayer pixels** | Host reads `raw_addr` and checks bit depth/entropy/CFA | Host-side |
| **M5 — successive frames** | Multiple entry records with distinct timestamps/addrs | Host-side |

M3 is deliberately not claimed. The dispatcher has multiple rejection paths;
reaching `0x1_1D773FD0` proves the request passed the checks and was copied
into the per-container state, not that the hardware transfer completed. A
completion hook will be added after the worker is identified.

---

## 6. Address Normalization

The ring stores the address exactly as reported. The host normalizes:

| Reported range | Meaning | Host access |
| :--- | :--- | :--- |
| `0x1_0000_0000..0x1_FFFF_FFFF` | cached DRAM | `op 0x75` expects a cached `0x1_...` VA and reads the `0x4_...` alias internally. To derive the uncached/PA alias, **add** `0x3_0000_0000`. |
| `0x4_0000_0000..0x4_FFFF_FFFF` | uncached/PA | To pass it to `op 0x75`, **subtract** `0x3_0000_0000` to recover the cached `0x1_...` VA. |
| `0x1_0F81_0000..0x1_0F88_FFFF` | EEPROM mirrors | **reject** |
| `0x1_1FCF_0400..0x1_1FD7_FFFF` | live service handlers | **reject** |

The hook does not normalize; it records the raw value. This avoids aliasing
mistakes in the trampoline.

---

## 7. Installation Preconditions

Before writing the payload:

1. `04DA:2370` enumerates and the service dispatcher responds to a small
   `op 0x75` peek.
2. `preflight_prores_raw_patch.py` reports PASS with the stock op 0x66 handler,
   stock site words, and zero cave. The host must also zero the ring header
   and slot headers.
3. The host checks `0x1_1D2ED850 == 0xAA0103E0` and
   `0x1_1D773FD0 == 0xD2806002`.
4. The payload is written with the proven op 0x76 16-bit path, then op 0x66
   triggers the installer. The installer patches both sites and sets the ring
   marker.

**Restore:** write the stock words back, `dc cvac`, `ic ialluis`, `dsb sy`,
`isb`, zero the ring, and verify the sites. The payload is volatile; a battery
pull restores stock.

---

## 8. Known Limitations

- The acceptance hook assumes the same core as the entry hook. A cross-core
  acceptance is skipped; a follow-up version will use a separate per-CPU
  acceptance record.
- M3 (completion) is not instrumented.
- The payload has not been run; the branch words and cave layout are verified
  by size/disassembly only.
- The ring scratch `0x1_C8C1_0000` is in the unallocated high-ring headroom;
  confirm it is unused before the run.
