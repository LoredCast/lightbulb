# TAP_SPEC — PWCH/PRCH passive RAW tap

**Scope:** S5 II FW 3.7, Service Mode, read-only first.  
**Goal:** a bounded, passive copy of a completed Bayer frame without breaking the stock ISP/recorder.

---

## 1. Pipeline

```text
SEN → SENTOP/LDIV → P2M crop → PWCH[ch] (write to DRAM)
  → PRCH[ch] (read for ISP) → B2B/RSZ/IPU/TDNR → encoder/recorder
```

The clean tap is **PWCH write → DRAM → PRCH read**. Copy after PWF, before the buffer is recycled.

| Block | Base | Channels | Stride |
|---|---:|---:|---:|
| PWCH | `0x16007000` | 0..7 | `0x100` |
| PRCH | `0x1600F500` | 0..8 | `0x100` |
| P2M | `0x16006800` | 0..7 | `0x100` |
| LDIV | `0x16003000` | 0..3 | `0x200` |

`0x16005800` is **OBT0**, not PWCH. `0x16004000` is not P2M.

---

## 2. PWCH registers

At `0x16007000 + ch*0x100`:

| Offset | Register | Width | Notes |
|---:|---|---:|---|
| `+0x00` | `PWCHTRG` | 32 | 1 start, 2 stop (inferred; confirm) |
| `+0x04` | `PWCHPAEN` | 32 | PA enable |
| `+0x08` | `PWS` | 1 | stock 0 |
| `+0x0C` | `PWAXCTL` | 32 | AXI attrs |
| `+0x10` | `PWCHCTL` | 32 | stock `0x101` |
| `+0x14` | `PWCHSCCTL` | 32 | strip/circular control |
| `+0x18` | `PWCHABCTL` | 32 | A/B bank control |
| `+0x1C` | `PWCHINTENB` | 32 | bit 0 PWF, 4 PWEF, 8 PWXF |
| `+0x20` | `PWCHINTFLG` | 32 | same bits, write-1-to-clear likely |
| `+0x24` | `PWCHBRESP` | 32 | AXI response |
| `+0x40..58` | `PWSAA[0..3]` | 64 each | bank A addresses |
| `+0x60..78` | `PWSAB[0..3]` | 64 each | bank B addresses |
| `+0x80` | `PWLSIZE` | 32 | line pitch in bytes |
| `+0x84` | `PWDW` | 2 | stock 1 |
| `+0x88` | `PWBANKMONI` | 32 | active bank readback |

## 3. PRCH registers

At `0x1600F500 + ch*0x100`:

| Offset | Register | Width | Notes |
|---:|---|---:|---|
| `+0x00` | `PRCHTRG` | 32 | trigger |
| `+0x04` | `PRCHCTL` | 32 | control |
| `+0x10` | `PRCHINTENB` | 32 | interrupt enable |
| `+0x14` | `PRCHINTFLG` | 32 | flags |
| `+0x40..58` | `PRSAA[0..3]` | 64 each | read addresses |
| `+0x60..78` | `PRSAB[0..3]` | 64 each | read B |
| `+0x80` | `PRLSIZE` | 32 | line pitch, likely bytes |
| `+0x84` | `PRVSIZE` | 14-bit | vertical size, likely lines |
| `+0x88` | `PRHSIZE` | 24-bit | horizontal size, likely pixels |
| `+0x8C` | `PRCHPAEN` | 1 | PA enable |

Use PRCH for geometry metadata; PWCH has only the line pitch.

---

## 4. Stock behavior

- `ce_imgpipe_sen_set_config` writes `PWLSIZE = 2 × width`.
- `set_config_fix` writes `PWDW=1`, `PWS=0`, `PWCHCTL=0x101`.
- The stock SEN path uses one active address per channel (`PWSAA[0]`), not the 4-bank ring.
- Runtime updates call `PWCH_Ctrl_Bank`, which writes only `PWSAA[0]`.
- Live snapshot: 2008×1376 output/ROI, a 2008×1344 field, stride `0xFB0 = 2 × 2008`.
- **The tap is 16-bit containers**, not packed 12-bit. Pack to 12-bit after the copy.

## 5. Key functions

| Function | VA | Use |
|---|---:|---|
| `ce_imgpipe_sen_update_addr` | `0x1_1D4AF420` | per-frame buffer address update; `PWSAA[0]` |
| `ce_imgpipe_sen_pwch_process` | `0x1_1D4BA270` | PWF/PWEF/PWXF event handler |
| `ce_imgpipe_sen_task_main` | `0x1_1D4BE450` | task dispatch |
| `ce_imgpipe_sen_cb_top_int` | `0x1_1D4B3780` | top-half status |
| `ce_imgpipe_sen_cb_vd_int` | `0x1_1D4BA990` | VD callback |
| Dispatcher | `0x1_1D3FE840` | 8 × `0x2D0` unit table |
| PWCH name literal | `0x1_1D4BA758` | points to `ce_imgpipe_sen_pwch_process` |
| P2M packer | `0x1_1DAA4CC0` | direct SEN crop |
| PWCH control packer | `0x1_1DAA4F30` | PWCHCTL/PWDW/PWS/PWLSIZE |
| PWCH bank packer | `0x1_1DAA5050` | single `PWSAA[0]` |
| PRCH geometry packer | `0x1_1DAA5290` | PRLSIZE/PRVSIZE/PRHSIZE |

`0x1_1D4BA790` is a literal-pool/data pointer, not the function entry.

---

## 6. Safe probe ladder

### Step 0 — read-only snapshot

For ch0..7 and PRCH ch0..8:

- `PWCHTRG`, `PWCHPAEN`, `PWS`, `PWCHCTL`, `PWCHSCCTL`, `PWCHABCTL`,
  `PWCHINTENB/FLG`, `PWCHBRESP`, `PWSAA[0..3]`, `PWSAB[0..3]`,
  `PWLSIZE`, `PWDW`, `PWBANKMONI`;
- `PRLSIZE`, `PRVSIZE`, `PRHSIZE`, `PRSAA[0]`.

Record the live geometry and which channels are active. Do not write.

### Step 1 — passive one-frame copy

- Pick a channel with a PWF.
- Read its current `PWSAA[0]`.
- Invalidate D-cache by VA.
- Copy `PRLSIZE × PRVSIZE` into a normal scratch buffer.
- Verify stride, geometry, Bayer pattern, bit alignment.
- This is the first real proof; it must not change any register.

### Step 2 — register-only writability

- Same-value write to `PWCHINTENB` on an enabled channel; read back.
- Then, on a **confirmed idle** channel (`PWCHTRG=0`), write `PWSAA[0]`, read back,
  restore. Do not start DMA.

### Step 3 — one-frame takeover

Only if Step 1–2 pass:

- Use the smallest active stream; do not assume ch7 is idle or 251×168.
- Allocate ≥8 MiB DMA-safe scratch, 64-byte aligned.
- Save all PWCH/PRCH registers.
- Stop the channel; wait for idle with timeout.
- Clear PWF; write `PWSAA[0]`; start.
- Poll PWF with a 200 ms timeout; stop; invalidate; copy.
- Restore all registers; restart; verify stock preview/recorder recovers.

### Step 4 — sustained passive tap

- Hook the PWF path to enqueue completed buffers to the recorder.
- Do **not** repoint the stock DMA for sustained capture.
- Hold/reference the buffer until the copy completes.
- Monitor PWEF/PWXF and drop counters.

---

## 7. Acceptance criteria

| Gate | Pass |
|---|---|
| T0 | all registers/geometry snapshot; no write |
| T1 | passive one-frame copy: geometry, stride, Bayer, no ISP error |
| T2 | 24-frame passive copy: no gaps, no stock preview failure |
| T3 | 10 s passive tap: no drops, stock recorder unaffected |
| T4 | one-frame takeover on idle channel: restore cleanly |
| T5 | sustained takeover; optional |

## 8. Open questions

- Exact buffer lifetime/double-buffer depth.
- Whether `PRVSIZE` is 1344 or 1376 for the stream being tapped.
- Channel-to-stream map (ch7 251×168 is a hypothesis).
- Cache alias and DMA visibility rules.
- Whether the 4-bank ring can be enabled without breaking the stock driver.
- Exact `PWCHTRG` and `PWCHINTFLG` semantics.

## 9. Evidence in this package

- `evidence/rtdump_full_2026-11-28/rtdump.bin` and range JSON. **The binary is omitted from the 32 MiB transfer zip**; request the full bundle to re-run xrefs.
- `docs/XPAN_RAW_FINAL_REPORT.md` — register map, sensor context.
- `docs/RTDUMP_ANALYSIS_REPORT.md` — function/data evidence.
- `docs/RTDUMP_NEXT_GATE_REPORT.md` — gate/table context.
- `tools/instruments/rtdump_index.py`, `rtdump_xrefs.py` — host-side inspection.
- `src/s5ii_os/include/lantern_mem.h` and `kernel/kern_instruments.c` — corrected constants.
