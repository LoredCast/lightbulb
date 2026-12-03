# Stage B5 offline analysis — PWCH completion handler uses the container table

**Date:** 2026-11-29  
**Scope:** offline disassembly of `ce_imgpipe_sen_pwch_process`  
**Result:** the handler directly loads the container-table base `0x1_1786FB38`, indexes it with a `0x2D0` stride, follows signed 16-bit links at `+0x5E/+0x62/+0x64`, and calls `0x1D3FE840`. This connects PWCH completion to the same container table previously identified as a display/pipeline surface.

---

## 1. The decisive literal

At `0x1_1D4BA374` the handler loads a literal from `0x1_1D4BA788`:

```text
11d4ba370: 90000002  adrp  x2, 0x11d4ba000
11d4ba374: f943c443  ldr   x3, [x2, #0x788]
```

The literal is:

```text
0x1_1786FB38
```

That is the pipeline container-table base identified earlier.

## 2. Table traversal

The handler uses a `0x2D0` stride:

```text
11d4ba37c: d2805a04  mov   x4, #0x2D0
11d4ba380: 9b040c20  madd  x0, x1, x4, x3
11d4ba384: 7980bc00  ldrsh x0, [x0, #0x5e]
11d4ba388: 3100041f  cmn   w0, #0x1
...
11d4ba3b0: 7980c400  ldrsh x0, [x0, #0x62]
...
11d4ba3dc: 7980c820  ldrsh x0, [x1, #0x64]
```

So each container entry has signed 16-bit link indices at:

```text
+0x5E
+0x62
+0x64
```

The handler follows those links, checks `w0 == 1` at the linked entry, and eventually calls:

```text
11d4ba408: 97fd110e  bl 0x11d3fe840
```

with `w0 = w21`, `w1 = 0`, `w2 = w22`.

## 3. Container entry fields observed

From the table and the 256-byte dump:

```text
+0x00  state word (1 at slot 0)
+0x28  data pointer (0x1_17862EA8 for slot 0)
+0x38  dimension A (2008)
+0x3C  dimension B (1376)
+0x40  callback pointer (0x1_1D78BD40 for slot 0)
+0x5E  signed link index
+0x62  signed link index
+0x64  signed link index
```

This is a linked container/record structure used by the PWCH completion path. It is not just a display table, and it is not a flat pixel array.

## 4. What this changes

The important question is now narrower:

> What do the linked container entries represent, and which of their fields point at completed image data?

The `+0x28` data pointer is a candidate image surface, but the sampled contents were zero/metadata. The callback at `+0x40` is a code pointer. The links at `+0x5E/+0x62/+0x64` are traversal state.

## 5. Proposed Stage B5 instrumentation

Hook the first instruction of `ce_imgpipe_sen_pwch_process` at `0x1_1D4BA270`:

```text
stock: a9b553f3  stp x19, x20, [sp, #-0xb0]!
```

Trampoline records, in a small seqlock snapshot:

- event count (32-bit)
- `w0` channel/ID
- `w1` event
- `w2` flags (PWF/PWEF/PWXF)
- `x3` (possible container/argument pointer)
- `x30` (caller address)
- timestamp if safe

Then executes the original `stp` and branches to `0x1_1D4BA274`.

Test sequence:

1. idle live view, 10 s
2. one RAW still (positive control)
3. normal 4K video, 10 s
4. HDMI RAW output, 10 s if available
5. stop and read

No USB inside the handler. No sensor/PWCH/P2M writes.

## 6. Verification

`verify_b5_handler.py` checks:

- the site instruction is `0xa9b553f3`;
- `0x1D4BA374` loads from the literal page;
- the literal at `0x1D4BA788` is `0x1_1786FB38`;
- the stride is `0x2D0`;
- the `+0x5E/+0x62/+0x64` links are present;
- the call target is `0x1D3FE840`.

## 7. Files

```
README_B5_OFFLINE_ANALYSIS.md
verify_b5_handler.py
disasm/handler_excerpt.txt
evidence/s5ii_sen_core_16k.bin
MANIFEST.json
SHA256SUMS
```
