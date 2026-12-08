# B29 — S5 II high-speed flash burst: the six asks, the five sites, and the one we could not meet

**Date:** 2026-12-08　**Body:** DC-S5M2 (MC8223), firmware V3.7　**Method:** runtime RAM only — no flash writes, battery pull restores stock.

This log closes the loop on B26/B27/B28: those found the gate and proved the addresses; this one states **what was actually asked for**, which of those asks are now movable, and which one is not — with the reasoning, so it can be argued with.

## 1. The asks (all six, stated as requirements)

| # | Requirement | Status |
| :--- | :--- | :--- |
| 1 | Raise TTL metering efficiency and speed without changing metering semantics | **Movable** `[PROVEN]` — one data field; needs one hardware read to calibrate |
| 2 | Restore flash-attached burst speed to the no-flash ~9 fps | **Movable** `[PROVEN]` — two words; not measured on hardware |
| 3 | Cut shutter release lag | **Partly** `[PROVEN]` — only the firmware-scheduled portion is patchable |
| 4 | MF / AF-S / AF-C all at ~9 fps with flash | **Frame interval unified** `[PROVEN]`; AF-C gate unidentified `[UNKNOWN]` |
| 5 | Break the 200-frame ceiling: hold fps, keep writing to the card, overflow into RAM, slow only at 80 % RAM | **Not movable under "no flash writes"** `[INFERRED, argued in §6]` |
| 6 | Keep the shoe protocol alive, HSS usable, camera never waits for recycle | **No patch needed** `[PROVEN]` — HSS is two integer compares; recycle waiting sits in the step timeouts |

## 2. The mechanism in one page

Every burst frame re-enters the flash handler (`0x1_1CE6_C010` … `0x1_1CE6_C200`). Inside the handler:

```
0x1_1CE6_C384  ldrh w0,[x25,#0xe]     ; base frame interval, units = 0.1 ms
0x1_1CE6_C394  mov  w5,#0x9c4         ; 2500 units = 250 ms hard floor
...
0x1_1CE6_D204  ldrb w0,[x25,#0xcc]    ; Mode EX
0x1_1CE6_D210  b.ne  <skip c1 check>  ; mode 5/6 (FP-MANUAL / WIRELESS) bypass the lock
0x1_1CE6_D234  ldrh w2,[x2,#0x840]    ; metering tolerance threshold (16 bit)
0x1_1CE6_D244  |new - last| > w2 ? re-meter : reuse previous frame
```

The frame sender `0x11D34EA50` is **non-blocking**: it hands the frame to the transport, sets a state byte and returns. The only stall point is the single-channel busy flag. So the per-frame cost lives in the **wait for the reply** (step timeouts), not in the send.

## 3. Patch sites

| Site | Stock | Patch | Effect |
| :--- | :--- | :--- | :--- |
| `0x1_1CE6_C384` | `0x79401F20` `ldrh w0,[x25,#0xe]` | `mov w0,#units` | interval base; `units = 10000/fps`, 1111 ≈ 9 fps |
| `0x1_1CE6_C394` | `0x52813885` `mov w5,#0x9c4` | `0x2A0003E5` | 250 ms floor disabled |
| `0x1_1CE6_D210` | `0x54000081` `b.ne` | `0xD503201F` `nop` | modes 5/6 also take the lock branch |
| `0x1_1D34_8620`, `_8800`, `_910C`, `_9188`, `_9560` | `0x52800A01` `mov w1,#0x50` | `mov w1,#ms` | five 80 ms step waits → 1 tick |
| `[[0x1_1CE6_D430]+0x840]` | 16-bit threshold | scale or absolute | metering hysteresis — data, not code |

No patch is needed for HSS: `0x1_1D33_CDB4` compares the flash-side shutter denominator `[flash+0xc4]` against the current one `[+0x20afc]` and branches; nothing computes a pulse width camera-side. The only requirement is not to corrupt those two fields.

## 4. Why schedule-only

Metering math, frame-rate semantics and mode dispatch stay untouched, so:

- the failure mode is bounded to "slightly off exposure" (visible on a grey card), not "camera misbehaves";
- every change is one aligned word, comparable against the stock value before writing, verified by read-back afterwards;
- rollback is a battery pull, and a read-only audit pass can state exactly which sites differ.

## 5. Verification status

- `[PROVEN]` **Addresses** — disassembled in B26/B27; `units = 10000 / fps` confirmed in live code by B28.
- `[PROVEN]` **QEMU** — stock words byte-exact at `PA = VA + 0x3_0000_0000` on two independent hosts; patched words written, read back, restored byte-identical, no reboot, no residue; the re-meter branch target is a basic-block head.
- `[PROVEN]` **Offline regression** — 17/17 for the patch tool (dry-run writes nothing, idempotent, unit bounds rejected, audit read-only).
- `[UNKNOWN]` **Everything physical** — fps, black-frame count, sensor-release lag. The emulator has no flash/lens/shutter model (`still=0` in the log); no amount of re-running produces these.

## 6. The ask we could not meet — 200 frames, RAM overflow, slow only at 80 %

The requirement is a behaviour, not an address: park overflow in RAM, keep writing to the card, and only give up speed when RAM hits 80 %.

`[INFERRED]` Why this does not follow from a RAM patch:

1. The ceiling comes from a **still-frame buffer pool sized at init**, not from a counter compared against 200. "Park overflow in RAM" is already what the pool does; when it empties, the pipeline must slow down to card throughput.
2. The arithmetic explains why: a RAW frame is ~30 MB, 9 fps is ~270 MB/s sustained. UHS-II sustained writes commonly land at 200–250 MB/s, so the pool is mandatory and will eventually empty.
3. Enlarging the pool to "80 % of RAM" changes the **memory map**, i.e. an init-time configuration change — a flash write under this project's rules. Re-partitioning live memory between subsystems at runtime is not in the "a missed flash is acceptable" risk class; it is a corruption class.
4. Therefore the honest options are: drop one fps step (6.7 fps keeps the card fed), shoot JPEG (one third the bytes), or accept the slowdown — which is the design's intended behaviour.

**What would overturn this** `[UNKNOWN]`:

- the address where the still-frame pool is **sized** (an init constant or memory-map table), if it exists as a single tunable constant;
- evidence from another vendor generation that the pool grows dynamically, which would make the above inference wrong.

Either one would reopen ask 5. That is the single most useful hint we could receive.

## 7. Acceptance matrix (hardware, ~30 minutes)

| # | Step | Pass condition |
| :--- | :--- | :--- |
| A1 | read-only audit, stock camera | 10 sites report `stock`, difference count 0 |
| A2 | apply profile, audit again | 8–10 sites differ; decode shows 1111 / `nop` / `mov imm` |
| A3 | MF 3 s burst | ≥ 25 frames, no black frames |
| A4 | AF-S 3 s burst | ≥ 25 frames |
| A5 | AF-C 3 s burst | ≥ 20 frames (below ⇒ a separate gate exists, ask 4) |
| A6 | TTL grey card, 5 frames | even exposure; record multiplier 2.0 vs 4.0 |
| A7 | HSS 1/2000, 1/4000, 1/8000 | no black band |
| A8 | battery pull, power on, audit | back to all `stock` |

## 8. Rollback

All patches are RAM-resident and never persisted: power cycle restores stock. Per-site: the five step timeouts can be skipped individually, and the threshold is a single 16-bit field that reverts with the same write.

## 9. Tooling

The patch tool (`--sched`, `--meter-tol`, `--audit` on top of `--burstfix`), the 17/17 offline suite and the handoff sheet live outside this repo. They are kept separate because they carry no firmware, keys or dumps. If a tool is wanted here, say which form (vendored script vs link) and it will be provided in that form.
