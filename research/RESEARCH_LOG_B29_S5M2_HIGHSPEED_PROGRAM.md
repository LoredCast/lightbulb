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
| 5 | Break the 200-frame ceiling: hold fps, keep writing to the card, overflow into RAM, slow only at 80 % RAM | **Possible in principle** `[INFERRED — §6, revised]`: create a second pool with `acre_mpf`, then wire it into the capture ring; high risk, research branch |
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
- `[PROVEN]` **QEMU** — stock words byte-exact at `PA = VA + 0x3_0000_0000` on two independent hosts; patched words written, read back, restored byte-identical, no reboot, no residue; the re-meter branch target is a basic-block head. Re-run **10 consecutive rounds** on 2026-12-08: 10/10 PASS, stock `080b0054` → patched `1f2003d5` → restored `080b0054` every round, zero anomaly keywords in the serial log. This proves write/read-back/restore stability only — it says nothing about fps or timing.
- `[PROVEN]` **Offline regression** — 17/17 for the patch tool (dry-run writes nothing, idempotent, unit bounds rejected, audit read-only).
- `[UNKNOWN]` **Everything physical** — fps, black-frame count, sensor-release lag. The emulator has no flash/lens/shutter model (`still=0` in the log); no amount of re-running produces these.

## 6. Ask 5 — 200 frames, RAM overflow, slow only at 80 % (revised the same day)

The requirement is a behaviour, not an address: park overflow in RAM, keep writing to the card, and only give up speed when RAM hits 80 %.

**Revision note.** An earlier version of this section called the ask "not doable". That was too strong. Re-doing the arithmetic and finding the RTOS memory-pool framework changed the verdict from *impossible* to *possible in principle, expensive and risky in practice*. The revision is recorded here rather than silently edited.

`[PROVEN]` The arithmetic favours a bigger pool more than it first appeared:

- a RAW frame is ~30 MB; 9 fps is ~270 MB/s, while UHS-II sustained writes commonly land at 200–250 MB/s.
- the gap is a **rate deficit of 20–70 MB/s**, not "the card cannot write at all". So an extra 1 GB of pool buys roughly **15–50 s** of uninterrupted burst (`1000 MB ÷ 20…70 MB/s`). Enlarging the pool is a real lever, not a placebo.

`[PROVEN]` The firmware already has the machinery to create a pool at runtime. Strings in the RTOS segment include:

- `MemMngInitialize() ::acre_mpf error.`, `delete() ::rel_mpf error.`, `new() ::pget_mpf error. uiSize = %d`
- i.e. the T-Kernel fixed-size memory-pool API: `acre_mpf` (create), `pget_mpf` (get a block), `rel_mpf` (return), `del_mpf` (delete). `acre_mpf` is callable at runtime.
- plus buffer-bring-up self-test logs that are specific to still frames: `[2-2-1 START]Alloc for RAW`, `AllocCacheBufferDbl Test`, `SMU_AllocMemoryForReserve`.

So "create another buffer pool in RAM" is not an invention — the framework exists for exactly that.

`[INFERRED]` What it still takes, in ascending difficulty:

1. **Create the pool** — call `acre_mpf` on a free region (200–400 MB, block size = one frame). Low difficulty: an existing API.
2. **Wire it in** — this is the real work: the capture path must *get* frames from our pool and *return* them when the card write completes. That means locating the producer call site and the consumer/return site, guaranteeing the ISP/DMA writes into physically contiguous blocks (with the cache-maintenance helpers the image already contains), and swapping the ring management. This is a buffer-ring redesign, not a one-word patch.
3. **Guard rails** — "80 % of RAM" does not exist as a concept in the firmware; a level would have to be defined and a reclamation policy built, and starvation of preview/encode/UI has to be prevented. That is the risk class above "a missed flash is acceptable".

`[UNKNOWN]` Three probes, any one of which moves this forward:

1. the `MemMngInitialize` **pool table** — pool id, block size, block count, area pointer. That answers "how big is the pool today" and sizes the new one.
2. the `pget_mpf` / `rel_mpf` **call sites on the capture path** — who takes a frame, who gives it back. That is the wiring point.
3. hardware numbers until the burst slows: frames × bytes × seconds gives today's pool depth. **Every enlargement design needs this input.**

Suggested staging, so the risk stays bounded:

| Level | What | Risk | Status |
| :--- | :--- | :--- | :--- |
| L0 | one fps step down (6.7 fps) keeps the card fed | none | available |
| L1 | JPEG only, or accept the slowdown | none | available |
| L2 | second pool wired into the pipeline | high (memory contention, cache coherency) | research branch; needs probes 1–2 |
| L3 | "slow only at 80 % RAM" | very high (self-built water level + reclaim) | not recommended in a no-flash-writes project |

`[DECISION]` **Adopted design: dynamic pool, hard cap at 80 % of RAM.** The pool grows at runtime instead of remapping memory at init. Three water levels, all RAM-resident:

1. free ≥ 20 % → grow: take pages from the DRAM manager and add them to the still ring;
2. free < 20 % (pool at 80 %) → stop growing and drop one fps step;
3. free < 10 % → release the extra pages back (`ReleaseArea`) and return to the stock pool.

Note the wording: the pool may grow *up to* 80 %, not "slow down when RAM crosses 80 %". Those are different behaviours and both should be measured separately on hardware.

`[PROVEN — strings]` The allocator already exists, which is what makes this a wiring job rather than a build job:

- DRAM page manager with a free list: `DramCh[PageNum] prev<->FreeList(Adr:Size)<->next`, `Output FreeList [bank_area %d]`, `FreeList first: %lx last: %lx`;
- allocate / release entry points: `AllocArea : YTop= %lx CTop= %lx YSize= %x CSize= %x Bank= %d`, `AllocBuffer[OK]:bank_id= %lx`, `ReleaseArea`, `[2-6]ReleaseCacheBuffer Test2`;
- debug commands that can print the map: `SMUC_FreeList_Print`, `SMUC_Command_FreeListPrint`, `SMUC_Command_PageListPrint`, menu `0: UsedList / 1: FreeList / 2: PageInfo / 3: AllocArea / 4: ReleaseArea`;
- still-frame side: `[2-2-1 START]Alloc for RAW`, `AllocCacheBufferDbl`, `SMU_AllocMemoryForReserve`, `SFW_FrontStillBuf_AllocCapturingRawBuffer`, `…AllocProcessingRawBuffer`, and `SFW_MonitorBuffer_AllocDynamicRawBuffer` — the last named "Dynamic" in the firmware itself.

Hard constraint: pages taken for the extra pool must be released in pairs before exit, or the live free list no longer matches the memory map (a power cycle restores flash, but that run is corrupted).

`[UNKNOWN]` Missing addresses, in priority order: (1) free-list head / DRAM manager base; (2) `AllocArea` and `ReleaseArea` entries; (3) the capture-path take/return sites. Any one of these unblocks the next step.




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

## 9. Adjacent ask, not part of this patch: "HEIF stills with an optional V-Log curve"

Raised separately from the burst/flash work, recorded here so it is not silently dropped. `[PROVEN — strings]` in the same V3.7 image:

- **No HEIF at all**: zero hits for `HEIF / HEIC / ftyp / hvc1 / hev1`; the still encoder is JPEG only (`../camera_element/jpeg/src/ce_jpeg.c`, `CE_JPEG_Encode_Start: IM_JPEG_Start_Enc`, `CE_JPEG_Set_Encode_Param: jpeg_enc_param->format / mode / thinning`). HEVC appears only as video profiles (`hevcf30hi…`). So a HEIF still container does not exist to "switch on" — a RAM-only patch cannot add an encoder.
- **V-Log exists, but as a monitor LUT**: `V-Log / V-LogL / V-Gamut` strings plus `Usage: %s output(0:LCD 1:EVF 2:TV) type(0:OFF 1:V-LOG 2:HLG) id(0-4)` — that command attaches a LUT to LCD/EVF/TV output, not to a still capture curve.

`[INFERRED]` Therefore the workable version of this ask is **"JPEG stills with an optional V-Log curve"**, because a JPEG can carry any gamma and post latitude comes from the curve, not the container. The open questions are: (1) whether the still path uses the same gamma module as video (if so, adding a V-Log id to the photo-style enum is enough); (2) whether `CE_JPEG_Set_Encode_Param` can do 10-bit / 4:2:2, otherwise part of V-Log's latitude is lost to 8-bit quantisation; (3) whether the LCD/EVF LUT follows automatically, so review does not look washed out. Out of scope for PR #1; filed as its own track in the private repo.

`[CORRECTION — user decision]` Target is fixed: **10-bit HEIF in both 4:2:2 and 4:2:0, with an optional V-Log curve**. No 8-bit variant, and it is not framed as a substitute for shooting RAW. The earlier "JPEG + V-Log" reading is withdrawn.

`[KEY FACT]` UPD payload keys are **per-model**, not per-family (confirmed: public catalogue `open-camera-firmware` holds only GM1/GM5 `encMode=3` keys; S5M2's key fails on S1R II `MC8244`). So porting from another body requires that body's key first — the route is blocked at evidence stage, not at code stage.

`[NOTE]` A cross-body port route is also on the table: S1R II firmware v1.2 added HEIF 4:2:0 10-bit (plus HLG stills), and S5M2 already encodes 10-bit 4:2:0 HEVC in video — so the missing pieces are the still-side 10-bit path and the ISOBMFF container, not the codec. Cross-generation SoC/ABI differences are the main risk. Nothing has been extracted or compared yet; recorded here so the idea is not lost.

## 10. Tooling

The patch tool (`--sched`, `--meter-tol`, `--audit` on top of `--burstfix`), the 17/17 offline suite and the handoff sheet live outside this repo. They are kept separate because they carry no firmware, keys or dumps. If a tool is wanted here, say which form (vendored script vs link) and it will be provided in that form.
