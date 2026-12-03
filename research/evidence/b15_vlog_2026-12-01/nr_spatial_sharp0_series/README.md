# NR spatial vs temporal at Sharpness 0 — 2026-12-01

**Fixed:** V-Log, Sharpness 0, Service Mode `04DA:2370`  
**Sweep:** NR 0, 5, 10  
**Host actions:** read-only op `0x48`/`0x75`; no writes.

## Files

- `b18_vlog_nr0_sharp0_sweep_rep1..3.json`
- `b18_vlog_nr5_sharp0_sweep_rep1.json`
- `b18_vlog_nr10_sharp0_final.json`
- `b18_nr0_5_10_sharp0_b2b_diff.json`

## Temporal TDNR0 — confirmed

`TDNR0` `IM_3DNR_Set_Wght` points move only at NR 10:

| NR | Ch0/1/2 points | Multiplier |
|---:|---|---:|
| 0 | `1024, 320, 256, 1280, 1280` | 1.0000× |
| 5 | `1024, 320, 256, 1280, 1280` | 1.0000× |
| 10 | `1328, 415, 332, 1660, 1660` | 1.296875× |

`TDNRFRM` stays `0x22` with frame-enable bit 8 clear.

## Spatial `pq_pro_b2b` — not confirmed

`pq_pro_b2b_live_ctx` at `0x1_10C8_5400` is byte-identical for NR 0, 5, and
10 in this idle Service Mode state:

```text
first 8 bytes 00 01 00 01 00 01 00 01
remaining bytes zero
```

The expected `0.00× -> 0.625× -> 1.25×` spatial-NR response was **not**
observed. Either:

- the live `pq_pro_b2b` output buffer is not populated until recording,
- the scale field is outside the captured 192-byte context,
- or the module is not executed in idle Service Mode.

This is a partial negative, not a refutation of the static `pq_pro_b2b` mapping.
The temporal TDNR0 path is confirmed; the spatial path needs a different live
capture point or an active-recording observation.

## Corrected `+0x100` addresses (2026-12-01)

The B19 offset correction was applied and a fresh NR 0 vs NR 10 pair was
captured at Sharpness 0:

- `pq_pro_b2b_live_ctx` now read from `0x1_10C8_5500`.
- `pq_r2y_bit1_ctx` from `0x1_10C8_9200`.
- `pq_r2y_main_ctx` from `0x1_10C8_9898`.
- `pq_r2y_lut_ctx` from `0x1_10C8_BEB8`.

Result for NR 0 vs NR 10:

```text
pq_pro_b2b +0x34       = 0 at both NR 0 and NR 10
pq_pro_b2b +0x9E..BC   = all zero at both
only +0x4 dynamic counter changed
```

So `pq_pro_b2b` spatial NR is still not visible in idle Service Mode even at
the corrected address. The temporal `TDNR0` path remains fully confirmed.

The Sharpness 0 vs Sharpness 10 `pq_r2y_main/lut` pair could not be completed:
the first Sharpness 10 capture timed out on five regions, the retry wedged the
USB endpoint, and no valid `pq_r2y` comparison was obtained. Reconnect and
re-enter Service Mode before retrying.
