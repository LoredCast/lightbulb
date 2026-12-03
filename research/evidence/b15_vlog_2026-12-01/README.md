# V-Log baseline — 2026-12-01

**Body:** DC-S5M2 (`MC8223`), FW 3.7  
**Mode:** Service Mode `04DA:2370`  
**User-confirmed setting:** V-Log, NR 0, Sharpness 0 (Sharpness scale 0–10)  
**Host actions:** read-only op `0x75`/`0x48`; no writes, no op `0x76`, no op `0x66`.

## Files

| File | Content |
| :--- | :--- |
| `b15_vlog_sharp0_rep1..6.json` | Six repeated R2Y captures at fixed Sharpness 0 / NR 0 |
| `b15_vlog_nr0.json` | NR-series baseline at Sharpness 0 / NR 0 |
| `b15_vlog_sharp0_repeat_diff.json` | Diff of the six same-setting captures |
| `b18_vlog_baseline.json` | TDNR/ISP/R2Y/CNR/B2B/pq context at V-Log baseline |
| `b18_vlog_baseline_parsed.json` | Offline decode |

## Key result: R2Y parameter block is stable; control table is dynamic

Across all six captures the 96-byte `r2y_params` block at `0x16302f88` is
byte-for-byte identical:

```text
SHA-256 030241749e3d1ad73a22a8526f3908323861bab03587c6359905f9fa30debfbf
```

The caller bytes at `0x1_17862F60 + 0xb8..0xbb` are always `00 00 00 00`.

The 8-byte control table at `0x1_17D1A518` is **not stable**:

```text
rep1  05 00 11 05 00 00 00 00
rep2  05 00 55 05 00 00 00 00
rep3  05 00 55 05 00 00 00 00
rep4  05 03 11 05 00 00 00 00
rep5  05 00 11 05 00 00 00 00
rep6  05 00 55 05 00 00 00 00
```

It changes while the menu setting is fixed. It must not be treated as a
Sharpness/NR field without a stability filter. The single changed 32-bit word is
`0x05110005`, `0x05550005`, `0x05110005`, etc.; the low byte and high byte are
fixed, the middle bytes vary.

## TDNR/ISP state

V-Log baseline is indistinguishable from the earlier Service Mode idle capture:

```text
TDNRFRM             0x00000022   frame-enable bit 8 = CLEAR
Input IF            0x00001111
bld_alphaval[0..4]  0, 0, 0, 1360, 0
alpha +0x780/+0x784 0 / 0
CNR OFL / OTF Y     false / false
shared tdnr_alpha   0
frame-enable mask   0x00004001
```

The Service Mode TDNR block is not showing an active V-Log recording state, so
this is not yet a V-Log recording differential.

## Next menu points

Sharpness scale is 0–10, so the planned series is **0 / 5 / 10**, not −5/+5.
NR scale still needs confirmation; assume 0/5/10 unless the camera shows a
different range.


## Sharpness 0 -> 5 result

Six repeated Sharpness +5 captures were taken at NR 0. The stable 96-byte R2Y
parameter block remained byte-identical:

```text
SHA-256 030241749e3d1ad73a22a8526f3908323861bab03587c6359905f9fa30debfbf
```

The caller bytes remained `00 00 00 00`. The dynamic control table continued
to toggle between `05 00 11 05` and `05 00 55 05`, including a `05 03 11 05`
sample; it did not respond consistently to Sharpness.

The broader B18 diff found no change in TDNR, LTM, CNR, B2B_ELF, R2Y, or the
shared ISP record. The only `pq_3dnr_live_ctx` change was a dynamic 32-bit word
at offset `+0x4` (`0x266d -> 0x2ffd`), not a curve/threshold/alpha field.


## Sharpness 10 result and series conclusion

Six repeated Sharpness +10 captures were taken at NR 0. The 96-byte R2Y
parameter block remained byte-identical at all three settings:

```text
0 / 5 / 10 -> SHA-256 030241749e3d1ad73a22a8526f3908323861bab03587c6359905f9fa30debfbf
```

Caller bytes remained `00 00 00 00`. The dynamic control table continued its
independent pattern (`0x05110005`, `0x05550005`, and occasional `0x05130305`)
with no monotonic response to Sharpness.

B18 diff for 0/5/10 found no change in TDNR0/1, LTM, CNR, B2B_ELF, R2Y, or the
shared ISP record. The only change was the dynamic `pq_3dnr_live_ctx +0x4`
counter (`0x266d -> 0x2ffd -> 0x34e5`).

**Negative result:** in idle Service Mode, this V-Log Sharpness control is not
exposed through any block captured here. The likely remaining locations are the
IPU edge block (`ipu_in` `ucGainEdge` / `unEdgeNormalizedGain`) or a
recording-time-only path. The R2Y control table must not be used as a Sharpness
signal because it changes while the menu is fixed.


## NR series

The V-Log / Sharpness 10 NR series is archived under
[`nr_series/`](nr_series/README.md), with a zip at
`b15_nr_series_2026-12-01.zip`. NR 0 and NR 5 are identical; NR 10 changes a
coherent packed parameter group in `pq_3dnr_live_ctx`, but TDNR MMIO remains
disabled. The 0/5/10 scale/commit question is documented there and must not be
flattened into a clean monotonic claim.

## Camera sweep package

All three series are bundled in:

```text
b15_vlog_camera_sweeps_2026-12-01.zip
SHA-256 68107437da522d6412620571055d798a06a5d7dfa133c61240e4c60a468c8520
```

- `sharpness_series/` — Sharpness 0/5/10 at NR 0; no stable response.
- `nr_series/` — temporal NR 0/5/10 and NR 5/7/8/10 `tdnr_wght` confirmation.
- `nr_spatial_sharp0_series/` — NR 0/5/10 at Sharpness 0; TDNR0 confirmed,
  `pq_pro_b2b` spatial context unchanged.
