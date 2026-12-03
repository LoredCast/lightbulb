# PWCH base and `+0x80`/`+0x84` mapping proof

**Date:** 2026-11-29  
**Purpose:** resolve Astra's objection that `+0x80`/`+0x84` were only inferred from a possibly swapped table  
**Result:** firmware and the raw dump agree: `PWCH0 = 0x16007000 + ch*0x100`, `+0x80` is the 32-bit line size (`PWLSIZE`), `+0x84` is the 2-bit mode (`PWDW`).

---

## 1. Firmware base computation

Wrapper at `0x1_1DAA_BBA0`:

```text
11daabba0: b4000141     cbz     x1, error
11daabba4: 71001c1f     cmp     w0, #0x7
11daabba8: 540001a8     b.hi    error
11daabbac: d3787c00     ubfiz   x0, x0, #8, #32      ; ch * 0x100
11daabbb0: 91401c00     add     x0, x0, #0x7, lsl #12 ; + 0x7000
11daabbb4: 90000002     adrp    x2, 0x11daab000
11daabbb8: f9461442     ldr     x2, [x2, #0xc28]
11daabbbc: ab020000     adds    x0, x0, x2
11daabbc0: 540000e0     b.eq    error
11daabbc4: 17ffe4db     b       0x11daa4f30
```

The literal at `0x11DAABC28` is:

```text
00000016 00000000   -> 0x0000000016000000
```

Therefore the wrapper computes:

```text
x0 = 0x16000000 + 0x7000 + ch*0x100
   = 0x16007000 + ch*0x100        (ch = 0..7)
```

This is the PWCH channel base. `0x16005800` is a different block (OBT0); it is not PWCH.

## 2. Firmware `+0x80`/`+0x84` writes

Setter at `0x1_1DAA_4F30`, called by the wrapper above:

```text
11daa4f5c: b9400c23     ldr     w3, [x1, #0xc]
11daa4f60: 33000462     bfxil   w2, w3, #0, #2
11daa4f64: b9008402     str     w2, [x0, #0x84]   ; 2-bit field  -> +0x84
...
11daa4f78: b9401421     ldr     w1, [x1, #0x14]
11daa4f7c: b9008001     str     w1, [x0, #0x80]   ; full 32-bit -> +0x80
```

The writes are not ambiguous:

- `+0x84` receives a **2-bit** value extracted from config `+0x0C`. This is `PWDW` (data width / pack mode).
- `+0x80` receives a **full 32-bit** value from config `+0x14`. This is `PWLSIZE` (line pitch).

## 3. Raw dump

`pwch0_231926.txt`, line at `0x16007080`:

```text
16007080  00 00 00 00 01 00 00 00 00 00 00 00 00 00 00 00
```

Therefore:

```text
+0x80 = 0x00000000
+0x84 = 0x00000001
```

The earlier document table accidentally printed those two columns in the opposite order. The raw dump and the firmware setter both support the current sampler reading `+0x80` as `PWLSIZE`.

## 4. What this proves and does not prove

Proven:

- PWCH channel base is `0x16007000 + ch*0x100`.
- `+0x80` is a 32-bit line-size field.
- `+0x84` is a 2-bit mode field.
- The current sampler's `+0x80` read is the correct `PWLSIZE` offset.

Not proven:

- That the live `+0x80` value is nonzero during a capture. This requires a known-positive PWCH observation.
- `PWINTFLG` semantics or clear-on-read behavior.
- That the stock recorder uses PWCH at all.

## 5. Reproducibility

Sources:

- `s5ii_impro_p2m_pwch_reg_2k.bin` / `.dis`
- `s5ii_impro_pwch_ldiv_8k.bin` / `.dis`
- `astra_handoffs/camera_pwch/source_r2/camera_probe_stage_a/evidence/pwch0_231926.txt`

The relevant instruction words are also in `stage_b3c_clean_record_2026-11-29.zip` under `disasm/`.
