# S5 II service-mode read-only probe — 2026-11-28

**Camera:** Panasonic DC-S5M2, USB `04DA:2370`  
**USB config:** 1, interface `ff/a0/b0`, bulk OUT `0x01`, bulk IN `0x81`, interrupt IN `0x82`  
**Method:** read-only `op 0x48` (mode 3, 64-bit VA, 32-bit load). No writes, no recording, no sensor/P2M/PWCH writes, no persistent changes.

---

## USB path verified

Known EL1 code read at `0x1_0F92_6000` returned the expected first bytes:

```text
a0 00 38 d5 00 04 40 92 ...
```

This matches the previously verified `mrs x0, MPIDR_EL1` entry and confirms the service-mode read path is alive.

---

## Live snapshots

### P2M channel 0 — `0x1600_6800`

```text
+0x00 00000002   +0x04 00000000   +0x08 00000000   +0x0c 00000000
+0x10 0000ffff   +0x14 00000000   +0x18 000000ce   +0x1c 00000000
+0x50 00000000   +0x54 00000000   +0x58 00000001   +0x5c 00000001
+0x60 00000001   +0x64 00000001   +0x68 00000000   +0x6c 80000000
+0x70 00000000   +0x74 80000000   +0x78 00000000
```

### PWCH channel 0 — `0x1600_7000`

```text
+0x00 00000002   +0x04 00000000   +0x08 00000000   +0x0c 00000203
+0x10 00000101   +0x14 00000000   +0x18 00000000   +0x1c 00000000
+0x20 00000000   +0x40 00000008   +0x44 00000000   +0x80 00000000
+0x84 00000001   +0x88 00000000
```

### PRCH channel 0 — `0x1600_F500`

```text
+0x00 00000002   +0x04 00000003   +0x08 00000000   +0x0c 00000203
```

---

## PWCH channel scan

| Channel | `TRG` | `PAEN` | `PWSAA0` | `PWLSIZE` | `PWDW` |
|---:|---:|---:|---|---:|---:|
| 0 | 2 | 0 | `0x0000000000000008` | 0 | 1 |
| 1 | 2 | 0 | `0x0000000000000010` | 0 | 1 |
| 2 | 2 | 0 | `0x0000000000000000` | 0 | 1 |
| 3 | 2 | 0 | `0x0000000000000008` | 0 | 1 |
| 4 | 2 | 0 | `0x0000000080260200` | 0 | 1 |
| 5 | 2 | 0 | `0x000000011786fb38` | 0 | 1 |
| 6 | 2 | 0 | `0x00000001190ba810` | 0 | 1 |
| 7 | 2 | 0 | `0x0000000000000000` | 0 | 1 |

---

## Interpretation (corrected)

- The raw dump has `+0x80 = 0` (`PWLSIZE`) and `+0x84 = 1` (`PWDW`).
  An earlier version of this document accidentally swapped those two entries.
  The sampler reads `+0x80`, so this was a documentation error, not a code
  offset error.
- All eight PWCH channels show `TRG=2`, `PAEN=0`, `PWLSIZE=0`.
- P2M0 reports `PTRMVW=1`, `PTRMHW=1`.
- In this service-menu/live-view state, no PWCH channel satisfied the
  implemented “active” test.
- No `PWF` transition was observed, but PWF was not independently sampled in
  this first observation.

This is a **negative observation at the sampled instants**, not proof that
stock modes never use PWCH.

## Follow-up: live view, half-press, still

After putting the camera into live view, the same idle state remained: all
PWCH channels `TRG=2`, `PAEN=0`, `PWLSIZE=0`; P2M0 `1x1`.

A 60-second half-press observation (18 reads at 0.5 s intervals) showed no
change.

A faster still-capture observation (50 reads at 0.25 s intervals) was started;
the user pressed the shutter once. The monitor recorded only idle values until
it hit a USB bulk-write timeout at about 38 seconds. The camera remained
enumerated as `04DA:2370`, but the service endpoint stopped responding after
the timeout.

This is **inconclusive**: the high-rate polling may have exhausted the service
dispatcher before or during the capture. It is not evidence that still capture
leaves PWCH idle, and it is not evidence that PWCH activated. No camera
registers were written.

## Follow-up: short movie recording

After a clean power cycle, a single snapshot worked and all PWCH channels were
still idle. A light monitor (42 reads at 1 s intervals) was started, and the
user pressed REC for about two seconds.

The monitor recorded **10 s of idle values**, then the service USB endpoint
timed out on a bulk read. No PWCH channel ever showed `TRG != 2` or a nonzero
`PWLSIZE` before the endpoint stopped responding.

This is **not** proof that PWCH is unused during recording. It is evidence that
the host-side service endpoint did not survive the recording transition long
enough to observe it, or that the stock recorder does not route through the
PWCH registers visible here. The service endpoint was wedged again; no camera
registers were written.

The host-USB observation path is now exhausted for the recording state. The
next step must be **on-camera instrumentation** (a read-only sampler in the
proven OSAL/TSK1155 context) or a different observation path, not more
service-mode polling.

## Stage A — TSK4302 heartbeat: PASS

A volatile hook was installed at the stock TSK4302 input BL site
`0x1_1D0A_BA10` through the op-0x66 cave. The hook increments a RAM counter and
tail-calls the stock handler `0x1_1D0A_ACC0`; no hardware register is written.

Post-install state:

```text
marker  = 0xC0DE5A5A
handler = 0xAA0003E4 (stock)
site    = 0x94B11218 (hook BL)
counter = 0
```

The user started a short stock recording, pressed DISP once during recording,
and stopped. The counter read back:

```text
counter = 7492
```

So the TSK4302 input context **does** continue running during the stock
recording transition. This validates the context for a read-only PWCH sampler.
The hook remains volatile; power-cycle removes it.

## Stage B — ring sampler: INVALID / unsafe ring

Stage B installed and sampled. The first run reported 361 samples; the ring
was dumped and one older slot showed `PWLSIZE=2008` for all channels but
`TRG=2` (stopped), with no `PWF`. P2M0 remained `1x1`. That is a transient
configuration observation, not an active RAW frame.

On a second run, the ring header was overwritten with non-header data
(`magic` no longer `0x53544742`). The chosen `SAMPLE_RING` page at
`0x1C6400000` is therefore **not safe scratch during stock recording**; it is
either stock-used or incoherent. Do not use it again.

First-run evidence (possibly stale/partial, retained for audit only):

- `camera_probe_stage_a/evidence/stage_b_ring_first.bin`
- SHA-256 `a84f56ae0d6be3b8e9445fad0c3edc52da91c66e6b66c47b822df5269ccba640`

## Stage B2 — code-cave snapshot: inconclusive

The second sampler kept only a compact snapshot in the op-0x66 code cave:
sample count, active mask, last active channel, TRG/LSIZE/PWSAA0/flags,
latest max LSIZE, and P2M0 geometry. No external RAM page was used.

After a short stock **recording** with a DISP press:

```text
samples = 35
active_mask = 0
last_ch = 255
max LSIZE = 0
P2M0 = 1 x 1
```

After a single **still**:

```text
samples = 38
active_mask = 0
last_ch = 255
max LSIZE = 0
P2M0 VW = 2012, HW = 3072
```

The still path changed P2M0 geometry to `3072 x 2012`, but PWCH0–7 did not
satisfy the implemented `TRG != 2 || PWLSIZE != 0` test at any **sampled**
instant.

This is **not** a definitive negative. The sampler ran only every 64th
TSK4302 call (35/38 samples), `active_mask`/`max LSIZE` describe only the most
recent scan, the counter and snapshot were read non-atomically, and `PWF` was
only read for channels already classified as active. The still/recording
quality and whether the camera actually produced files were not independently
verified.

Astra correctly identified these limits. The passive RAW-tap hypothesis
remains unresolved.

## Astra review corrections

Astra's static audit found real instrumentation weaknesses. Accepted:

1. **`+0x80`/`+0x84` table error** — the raw log is `+0x80=0`,
   `+0x84=1`; the document had swapped them. The sampler offset was correct.
2. **Sparse sampling** — every 64th TSK4302 call is not a time base and can
   miss a short PWCH burst.
3. **Non-cumulative fields** — `active_mask` and `max_lsize` describe only the
   latest scan. `last_ch=255` is cumulative at sampled instants, but that is
   weaker than “no activity during the whole recording.”
4. **Non-atomic readback** — the script reads the call counter and snapshot in
   separate USB transactions; the hook can advance between them. The 38 vs 33
   sample mismatch is expected, not corruption.
5. **PWF not independent** — `PWINTFLG`/`PWBANKMONI` were read only after the
   active test, so “no PWF” is unsupported.
6. **Success-condition bug** — `last_trg != 2` with an initial zero makes the
   `--check` process exit 0 even with no activity. The JSON was used for
   interpretation, but the exit code is defective.
7. **Capture state unverified** — no independent check that REC produced a
   file, or that the still was RAW+JPEG.
8. **Slot 26 `LSIZE=2008`** — preserved as an investigative lead, not proof;
   the ring header was later corrupted.

Astra’s branch arithmetic checks (stock BL, hook BL, op-0x66 branch,
trampoline) and all 32 manifest hashes were independently confirmed.

## B3 protocol (not executed)

Before another camera run:

1. Verify `PWLSIZE` is `+0x80`, `PWDW` is `+0x84`, and `TRG=2` is stop against
   `s5ii_impro_p2m_pwch_reg_2k.dis`; document the instruction addresses.
2. Sample every TSK4302 call or every 8 calls, with a fixed `CNTVCT` timestamp
   (or a documented call rate) so the sample interval is known.
3. Always read `PWINTFLG`/`PWBANKMONI` for all channels, independent of the
   active test; set cumulative `pwf_seen` and `active_seen`.
4. Make the snapshot seqlock-style (odd/even sequence around the update) or
   publish two copies and require equality; read the call counter in the same
   snapshot.
5. Preserve the first active channel and full PWSAA0, not only the last.
6. Confirm the camera actually wrote a clip/still; test RAW+JPEG still and
   HDMI RAW output; record still quality.
7. Only then decide whether a PWF IRQ hook or an explicit PWCH enable/route is
   justified. Do not modify sensor/P2M/PWCH registers yet.

## Next options

1. Test **RAW+JPEG still** (if service-mode settings permit) to see whether RAW
   still activates PWCH.
2. Test **HDMI RAW output** mode, if the camera can enter it without a
   handshake recorder; that path may use the RAW pipeline.
3. If neither activates PWCH, investigate a different tap point (PRCH/SRO)
   before any sensor write.
4. Explicit sensor/P2M/PWCH enable remains a high-risk experiment with its own
   stop/restore design; it was not run.


## Recovery

Power-cycle the camera (battery pull ~5 s), boot Temporary Service Mode again
(`PLAYBACK + AF ON`), and reconnect USB. Do not run more sampler tests until
the Stage B2 hook is removed by that power cycle.
