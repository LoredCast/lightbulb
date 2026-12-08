# Research log — B27: where the flash path is dispatched, and a prior-generation precedent

External report. **Not measured on our camera.** Independent RE on the same 3.7
dump (`app`, base `0x1_1CA3_6000`) plus a QEMU `-M s5m2` emulator run.

B26 located the interval clamp and the re-meter decision. This one answers the
question B26 left open: *who calls into that code, and under what condition.*

## The dispatch site [PROVEN]

`0x1_1CE7_0920` is a four-way switch on a 32-bit field at `[x23+0x470]`:

| `[x23+0x470]` | Target | Note |
|---|---|---|
| `0` | `0x1_1CE6_BA80` | |
| `2` | `0x1_1CE6_C010` | **TTL / burst handler — the B26 function's own entry head** |
| `5` | `0x1_1CE7_0450` | |
| `6` | inline, branches off a byte at `[x21+0xf4d]` | |
| other | log id `0x305` | |

Stock bytes at the switch:

| Address | Bytes | Meaning |
|---|---|---|
| `0x1_1CE7_0920` | `3F080071` | `cmp w1,#2` |
| `0x1_1CE7_0924` | `20050054` | `b.eq` → `0x1_1CE7_09C8` (case 2) |
| `0x1_1CE7_0928` | `C9030054` | `b.ls` → case 0/1 path |
| `0x1_1CE7_092C` | `3F140071` | `cmp w1,#5` |

**`0x1_1CE7_0920` is not a function.** No `bl` in the whole image targets it —
scanned every `bl` word in the 36 MB image, zero hits. It is an inline switch
label inside a larger function whose prologue sits further up. This matters for
patching: a hook placed at the switch runs for **every** flash mode, not just
TTL.

## The handler entry [PROVEN]

`0x1_1CE6_C010` is the real entry of the TTL/burst handler:

- prologue `D11E83FF` `sub sp,sp,#0x7a0` — 1952-byte frame, it is not a leaf
- `x23` = second argument, `x26` = first
- `x25 = [x26,#8]`, and **`[x25+0xe]` is the same field B26 patches at `0x1_1CE6_C384`**

So the interval B26 clamps is read inside this handler, from a sub-structure of
its context. The clamp and the dispatch are two halves of one path, not two
unrelated findings.

## QEMU check [PROVEN]

`PA = VA + 0x3_0000_0000`, read with QMP `human-monitor-command` → `xp/4wx`:

| PA | Words returned | Matches static |
|---|---|---|
| `0x41CE7_0920` | `7100083F 54000520 540003C9 7100143F` | yes, all four |
| `0x41CE6_C010` | `D11E83FF A90053F3 A9015BF5 A90263F7` | yes |
| `0x41CE6_C384` | `79401F20 3948FB26` | stock, untouched |
| `0x41CE6_C394` | `52813885 6B05001F` | stock, untouched |

Three independent sources agree: static disassembly, runtime memory, and the
`PA = VA + 0x3_0000_0000` mapping. The last two rows also confirm a previous
write-and-restore drill left no residue.

Emulator toolchain note for anyone repeating this: this build named `libturbojpeg`
and `libfdt1` as hard dependencies; on Ubuntu 22.04 the package is
`libturbojpeg` (not `libturbojpeg0`), and the default `archive.ubuntu.com`
mirror was slow enough to time out — a local mirror was needed.

## Prior-generation precedent [PROVEN, external]

The original S5 (MC801, 2.9) has a public fix for the same symptom —
`huaimin233/DC-S5-Flash-Delay-Fix`. Its model is worth stating because it is a
different shape from ours:

> Release lag is **frame count × frame period**, not a timeout. 60 fps = 16.67 ms
> per frame, 120 fps = 8.33 ms.

Four layers, each costing a whole number of VD frames: double pre-flash (−4),
forced −2EV gain-drop wait (−3), state-machine yield plus 120 fps frame split
(−2), and LCD/AF-C pre-shutter pinned to 60 fps (doubles the unit). Measured
165–185 ms → 19–35 ms.

The part that matters here: their second-tier mode changes **only the frame
rate** — no metering change at all — and still lands at 80–95 ms. If our body
can run its sensor at 120 fps behind the flash, that is the cheapest win
available, and it does not touch the TTL state machine.

They also report that a body with a flash fitted forces AF-C burst down to
single shot (`compute_capture_mode()`, `0x8681901A` on their build) *before* any
interval logic runs. We have not found the equivalent on 3.7 yet. If it exists,
B26's interval patch never executes in AF-C, which would explain a
mode-dependent result without any of the interval code being wrong.

## Why this changes the patch plan [INFERRED]

1. Patch inside `0x1_1CE6_C010`'s callees, not at the switch at `0x1_1CE7_0920`.
   The switch is shared by all flash modes.
2. Before trusting a single-fps number, check whether AF-C reaches the interval
   code at all. That is now the higher-priority question.
3. `[x23+0x470] = 2` is **not** equivalent to the older body's `BURST_LV_MODE`.
   Only "2 = TTL handler" is established; the other values' semantics are unknown.

## [UNKNOWN]

- Where `[x23+0x470]` is written, and whether AF mode feeds into it.
- Whether 3.7 has an AF-C-downgrade gate at all.
- Whether the sensor can be driven at 120 fps in live view on this body; the
  frame-rate table layout used on the older body does not exist here — a full
  scan for it returned nothing.
- No fps, no black-frame count, no release-lag number has been measured on
  hardware. Everything above is located and address-verified only.
