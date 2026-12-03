# B15 offline trace — R2Y caller, CNR skip strings, and IPU edge labels

**Scope:** host-only analysis of `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`.
No camera access or writes. This is an evidence update, not a patch and not a
claim that NR or sharpening is disabled.

## 1. R2Y transport correction

The disassembly of `IM_R2Y_Ctrl_Edge_NoiseReduction` at `0x1_1DABF0D0` shows:

```text
x2  = [0x1_1DABF590]       # R2Y parameter base
x12 = [0x1_1DABF598]       # control-table base
x2 += pipe << 19
```

The dump values are:

| Pointer | Dump value | Meaning / required transport |
| :--- | :--- | :--- |
| `[0x1_1DABF590]` | `0x16300000` | R2Y MMIO base; read with op `0x48`, not op `0x75` |
| `[0x1_1DABF598]` | `0x1_17D1A518` | heap control-table base; read with op `0x75` |

The parameter window is `base + (pipe << 19) + 0x2f88` through `0x2fe4`
(`0x60` bytes). The current control byte is `control_base + pipe*4 + 2`.

**This corrects the earlier assumption that both blocks were DRAM reads.**

## 2. Caller and nested configuration object

The caller starts at `0x1_1D493D70`. It computes:

```text
x19 = [0x1_1D496B28] + pipe * 0x2d0
x26 = [x19 + 0x28]
```

For pipe 0 in the dump:

```text
[0x1_1D496B28]          = 0x1_1786FB38   # mode-record array
record + 0x28           = 0x1_17862EA8   # nested configuration object
x26 + 0xb8..0xbb        = 00 00 00 00    # dump-time value
```

The record-initialization path at `0x1D4DF000` selects the nested object from a
per-mode table rooted at `[0x1D4DF440] = 0x1_1786F4B8`, using a `0xd0`-byte
mode stride and mode-dependent slot offsets. Therefore:

- `x26` is a **per-mode nested configuration object**, not a known global menu
  field.
- The current object address can be resolved automatically as
  `[[0x1_1D496B28] + pipe*0x2d0 + 0x28]`.
- A direct Sharpness/NR setter for `x26+0xb8..0xbb` has **not** been identified.
  No direct `strb [x26,#0xb8]` writer was found in the dumped `program`/`app`
  spans, and the record setup does not establish which menu field owns these
  bytes.

This is why the differential tool reads the nested object rather than assuming
a global address.

### What the four bytes actually do

At `0x1DABF24C..0x278`, the control packs each input byte into a separate
**2-bit field** of the control-table byte at `[x4+2]`. The caller zeroes
`[sp+0xc8]`, so the optional extended parameter block at `x1+8` is null and only
those four bytes are consumed by this path. At `0x1DABF488..0x518`, the control
writes the assembled parameter block back to the R2Y MMIO range.

Therefore these are **2-bit control fields**, not 8-bit gains or strength values.
A value of zero must not be interpreted as “NR off.”

## 3. CNR / DGE skip strings

The strings exist in the image:

| VA | Meaning |
| :--- | :--- |
| `0x1_1EAFB65F` | `D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL is not skipped` |
| `0x1_1EAFBA6F` | `D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL is skipped` |
| `0x1_1EAFBB17` | `D_CE_IMGPIPE_SKIPC_CNR_INT is skipped` |
| `0x1_1EAFC34F` | `D_CE_IMGPIPE_SKIPC_CNR_OTF_CTRL is not skipped` |

They establish that CNR-offline, CNR-interrupt, and CNR-on-the-fly skip concepts
exist. However:

- no 64-bit pointer to these strings was found in the dumped `program`/`app`
  spans;
- no ADRP+ADD xref to these strings was found in the dumped spans;
- no safe skip-register address or value can be named from this evidence alone.

The corresponding code may be outside the dumped spans or referenced through a
mechanism not present in this image. Treat CNR/DGE bypass as **unmapped**.

## 4. IPU edge labels

`ipu_in->ucGainEdge`, `unEdgeNormalizedGain`, `unEdgeNormalizedCore`, and the
other edge labels are debug/parameter strings. The same direct-xref search did
not locate a writer for `ucGainEdge` or `unEdgeNormalizedGain` in the dumped
spans.

`IPUM0..3` / `IPUI0..3` at `0x1_1D45CD00` / `0x1_1D45C6B0` are pipeline
configuration and interrupt paths, not proof of the sharpness setter. IPU is
also a buffer compression/decompression block, not a Bayer processor.

**Do not use the string VAs as runtime field addresses.**

## 5. Differential and readout tools

Two read-only tools are now available:

- `s5ii_os/tools/b15_video_nr_diff.py`
  - resolves the nested caller object automatically;
  - uses op `0x48` for the R2Y MMIO parameter block;
  - uses op `0x75` for the heap control table and caller bytes;
  - supports optional explicit IPU/CNR fields;
  - compares two or more snapshots and reports responsive bytes/words.
- `s5ii_os/tools/b15_readout_snapshot.py`
  - uses op `0x48` for SENTOP, ComboPHY, P2M, PWCH[0..7], and PRCH snapshots.

Host-only tests: **12/12 pass**, including transport selection and caller-pointer
resolution. Mock output is explicitly marked `mock: true`.

## 6. Remaining unknowns before any patch

1. Which writer owns `x26+0xb8..0xbb`, if it is menu-responsive at all.
2. Which IPU edge field, if any, follows Sharpness in Normal Mode.
3. The actual CNR/DGE skip register and its safe values.
4. Whether a Normal-Mode control/data path exists for these accesses (Gate 0).

No volatile NR/sharpness patch should be built until the live differential
measurement identifies a consistent parameter response.
