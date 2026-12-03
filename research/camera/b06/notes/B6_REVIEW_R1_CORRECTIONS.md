# B6 Review R1 — Corrections and Additional Offline Evidence

**Date:** 2026-11-29  
**Scope:** Response to Astra's B6 offline review. No camera writes, no hook
installation, no persistent firmware change.

This note corrects the four factual issues in the first B6 package and adds
the requested offline evidence for the RAW-write callers, RCM fields, and the
existing seven-word ProRes RAW patch.

---

## 1. Context 4 / MOV pointer chain — corrected

### What was observed

Live read-only `op 0x75` of the context entry:

```
ctx 4 = 0x1_116944A8 + 4*0x1160 = 0x1_11698A28
  +0x8A0 header: 00 01 00 00 ...   (active flag)
  +0x8B0 value : 0x0100000111E5E5C0
```

The value at `+0x8B0` is **not** the MOV buffer address. The high bits
`0x01000001` are flags/metadata; the low portion is `0x1_11E5E5C0`. Masking
the high bits is an **interpretation**, not a proven field decode.

### The actual chain

Read at `0x1_11E5E5C0` (observed in the same session):

| Offset | 64-bit value | Interpretation |
| ---: | :--- | :--- |
| `+0x00` | `0x0000000000000001` | descriptor type/state |
| `+0x08` | `0x0000000480000000` | uncached buffer address `0x4_80000000` |
| `+0x10` | `0x0000000006400000` | size `0x06400000` (100 MiB) |
| `+0x18` | `0x000000011729B480` | second pointer / metadata |
| `+0x20` | `0x0000000000000022` | flags/count |
| `+0x28` | `0x0000000200000080` | packed fields |
| `+0x30` | `0x000000011D332FA8` | code/data pointer |
| `+0x38` | `0x000000011D33257C` | code/data pointer |

Read at the cached alias `0x1_80000000` (the low address from `+0x08`):

```
00 00 00 18 66 74 79 70 71 74 20 20 20 11 07 00
71 74 20 20 70 61 6e 61 ...
```

That is a QuickTime `ftypqt` / `moov` header.

### Corrected statement

> Context 4 `+0x8B0` contains `0x0100000111E5E5C0`. After masking the high
> flag bits, the descriptor at `0x1_11E5E5C0` contains a `0x4_80000000`
> buffer pointer and a `0x06400000` size. The cached alias `0x1_80000000`
> contains a QuickTime file header. The chain is consistent with a movie mux
> buffer, but the high-bit semantics and the descriptor field meanings are
> **not** proven.

The earlier wording "context 4 points to a MOV buffer" was too strong. The
MOV dump address `0x1_80000000` is the **buffer**, not the context pointer.

---

## 2. Context 2 and 3 geometry — corrected

The live log contains different widths. The raw-info entry starts at
`context+0x8C0`; the fields below were read at `+0x8C0`, `+0x8D0`, and
`+0xA18..+0xA2C`.

| Field | Context 2 | Context 3 | Evidence |
| :--- | ---: | ---: | :--- |
| `format.bit_width` | 4 | 4 | `+0x8C0` |
| `format.pack` | 0 | 0 | `+0x8C4` |
| `format.raw_compress` | 0 | 0 | `+0x8C8` |
| `format.color_pattern` | 0 | 0 | `+0x8CC` |
| RAW address | `0x4_8E447400` | `0x4_933DC000` | `+0x8D0` |
| `lineoffset_byte` | `0x3200` (12,800) | `0x3200` (12,800) | `+0xA18` |
| `size_pix.width` | `0x1788` (**6024**) | `0x1778` (**6008**) | `+0xA1C` |
| `size_pix.height` | `0x0FB8` (**4024**) | **not read** | `+0xA20` |
| `surplus` | `12/12/12/12` | **not read** | `+0xA28`, `+0xA2C` |

Context 3's width of **6008** matches the earlier RAW still metadata
(`6008×4008`). That is a useful correlation, but the buffer bytes are still
not verified Bayer.

**Correction:** do not say both contexts have identical geometry. Context 3
height and surplus were not read and must not be inferred from context 2.

---

## 3. ProRes configuration vs frame-data descriptor — corrected

The first field map merged two different objects. The validation code reads
different structures at different levels.

### 3.1 Message / payload envelope

The task receives a message at `x24` (from `[sp+0x48]`). The payload pointer is
`[x24+0x10]`. The payload is a **typed union**: the target at `+0x10` depends
on the command type.

- In the StartEnc/config path, `x4 = [x24+0x10]` points to an **encoder
  configuration object**.
- In the frame-submit path, `x0 = [x25+0x10]` points to a **frame-data
  descriptor**. `x25` is the message payload in that path.

Do not merge these structures.

### 3.2 Encoder configuration object (`x4`, StartEnc path)

Validated at `0x11F527B4C`:

| Offset | Type | Check / meaning |
| ---: | ---: | :--- |
| `+0x00` | u32 | format enum |
| `+0x04` | u16 | width |
| `+0x06` | u16 | height |
| `+0x08` | u32 | `<= 3` |
| `+0x0C` | u32 | `<= 8` |
| `+0x10` | u32 | **`<= 1`** — an enum/Boolean, not a pointer |
| `+0x14` | u8 | bit depth / pack |
| `+0x18` | u32 | `<= 3`; CFA index for RAW formats 8–11 |
| `+0x20` | u32 | size check for RAW formats |
| `+0x60` | u32 | `<= 0x16`, not in `0x0D..0x15` |
| `+0x64` | u32 | `<= 0x12` |
| `+0x68` | u32 | `<= 0x0E` |

The `+0x10` and `+0x14` fields do **not** overlap. The old table's
"`+0x10` pointer / `+0x14` bit depth" was a merge of the config object with the
frame-data descriptor.

### 3.3 Frame-data descriptor (`x0`, frame-submit path)

Validated at `0x11F527958`:

| Offset | Type | Field |
| ---: | ---: | :--- |
| `+0x00` | u64 | `videoY` |
| `+0x08` | u64 | `videoC` |
| `+0x10` | u64 | `videoY_F2` |
| `+0x18` | u64 | `videoC_F2` |
| `+0x20` | u64 | `videoCr` |
| `+0x28` | u64 | `videoCr_F2` |
| `+0x30` | u32 | `lineOffset` |

The plane-presence flags are read from the message/payload envelope
(`[x24+0x18]`), not from the frame-data descriptor itself.

**Consequence:** do not submit RAW frames using the old merged map. The
config object selects the format/CFA; the frame-data descriptor supplies the
plane pointers. The exact command type that binds the two is still being
traced.

---

## 4. All five `ISP_WriteRawData` callers — module mapping

Nearby string/literal-pool evidence identifies the module around each caller:

| Caller VA | Nearby module / function strings | Likely role |
| :--- | :--- | :--- |
| `0x1_1D2C0D18` | `sfw_front_capture_seq_monitor.c`, `sfw_FrontStill_CaptureRaw`, `sfw_FrontStill_CaptureExposedRaw` | still capture sequence monitor |
| `0x1_1D2CFC3C` | `sfw_front_module_prores_raw.c`, `sfw_front_module_raw_development.c`, `sfw_front_module_still.c` | **ProRes RAW / raw-development still path** |
| `0x1_1D2D6FBC` | `sfw_front_module_still_isp_capturing.c`, `sfw_FrontStillIsp_SetConfigureIspSettingForReadbackCorrection`, `sfw_FrontStillIsp_WriteMapDataCallback` | still ISP capturing / readback correction |
| `0x1_1D2D90C4` | `sfw_front_module_still_isp_readback_correction.c`, `sfw_FrontStillIsp_ShrinkRcmBufferSize`, `sfw_front_module_tracking.c` | still readback correction / tracking |
| `0x1_1D2D9EBC` | same still readback/tracking region | still readback correction / tracking |

**Negative result:** none of the five callers is a continuous video recorder
path. `ISP_WriteRawData` is a **still / RAW-development API**, not the video
frame producer. A positive still count validates the hook; a zero video count
would be expected and would not by itself disprove video RAW.

The `sfw_front_module_prores_raw.c` caller is the most promising for native
ProRes RAW, but it is in the still/RAW-development module, not the movie
recorder. The continuous video producer must be traced separately
(SRO/B2B/RCM or the ProRes encoder input).

---

## 5. RCM fields — partial decode

The `output_raw_info` record has a special path when
**`format.raw_compress == 3`** (`0x1_1D2EE1C0`). The builder stores
`[x20+0x14]` at entry `+0x08` (`raw_compress`) and then compares the same
field to 3; it is not `pack` (`+0x04`). This corrects the earlier claim.

- It zeroes 8 entries at `entry+0x18` (address array), `entry+0x98` (size
  array), and `entry+0x118` (bit-size array).
- It stores the caller's address-array pointer at `entry+0x18`.
- The result dump prints:
  - `raw.rcm.div_num_h`, `div_num_v`
  - `raw.rcm.address_lsi[y][x]`
  - `raw.rcm.size_pix[y][x].width/height`
  - `raw.rcm.size_bit[y][x]`

This confirms an 8-block RCM descriptor, but the `raw_compress` enum values
and the exact block geometry are **not** decoded. Do not claim `raw_compress=0`
means uncompressed.

---

## 6. Existing seven-word ProRes RAW patch — evidence

The host-side verifier
(`s5ii_os/tools/verify_prores_raw_patch.py`) was run against the exact
FW 3.7 dump:

- 26 checks, **0 failures**.
- Dump SHA-256 matches
  `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`.
- Stock master `0x0158`: `[0x0158, 9, 0xA, 0, 1, 0x8A7, 1, 2, 3, 2]`.
- Descriptor `0x3B1`: ID `0x3B1`, bitrate `0x840637C0` (2215 Mbps).
- Gate: `0xD2804861` (`mov x1,#0x243`) → `0xD2804821` (`mov x1,#0x241`);
  stock predicate set `{0x157,0x158,0x15D,0x160}`, patched `{0x157,0x15D,0x160}`.
- P001 sentinel `0x0000FFFF` → `0xFFFF0158`; P002 untouched.
- UI hidden alternate `0x81EF/1/1` → `0x0158/1/1`.
- Format buffer `0b 00 04 00` → `09 00 04 00`.

Full JSON: `evidence/verify_prores_raw_patch_2026-11-29.json`.

**Still unproven:** the patch does not demonstrate a working RAW encoder or a
1080p Bayer producer. It is a byte-verified hypothesis, not a recording
result. The review's "unverified" assessment is correct.

---

## 7. Hook status

The old 176-byte trampoline plan is **withdrawn**. It did not address:

- concurrent writers / event history,
- a timestamp,
- request vs accepted vs completion,
- alias normalization,
- a complete assembled payload and synchronization proof.

A revised design is in `B6_HOOK_DESIGN_R2.md`. It uses:

- a **720-byte** assembled payload (`stage_b6/`), installer at `0x000..0x13F`,
  entry trampoline at `0x140..0x24F`, acceptance trampoline at
  `0x250..0x2CF`;
- a 12 KiB per-CPU event ring in the safe video-ring scratch
  `0x1_C8C1_0000` (uncached alias `0x4_C8C1_0000`);
- a second hook at the dispatcher acceptance point;
- `CNTVCT_EL0` timestamps and `MPIDR_EL1` CPU slots;
- host-side pixel validation as the final milestone.

The payload is assembled and host-verified (`stage_b6/verify_b6_raw_hook_r2.py`)
but **not installed**. The camera is currently not enumerating on USB; the last
read-only preflight could not run. No write was made.
