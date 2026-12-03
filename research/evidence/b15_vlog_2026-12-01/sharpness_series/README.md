# Sharpness series with new B18 regions — V-Log, NR 0, 2026-12-01

**Fixed:** V-Log, NR 0, Service Mode `04DA:2370`  
**Sweep:** Sharpness 0, 5, 10 (three repeats each)  
**Host actions:** read-only op `0x48`/`0x75`; no writes.

## Files

- `b18_vlog_nr0_sharp{0,5,10}_sweep_rep1..3.json`
- `b18_sharp0_5_10_newregions_diff.json`

## Result

Across 0/5/10, the stable fields in the new regions do not change:

- `r2y_ynr` stable.
- `r2y_edge_blend` stable.
- `pq_r2y_live_ctx` stable except one transient word (`0x000000f8` vs `0`).
- `pq_pro_b2b_live_ctx` stable except one transient all-zero sample.
- `r2y_med_edge` / `r2y_low_edge` first word toggles with the same dynamic
  pattern seen earlier (`0x08110305` / `0x08550005` / `0x08110005`), not with
  Sharpness.

**Negative result:** idle Service Mode does not expose this V-Log Sharpness
control in R2Y edge registers, `pq_r2y`, or `pq_pro_b2b`. A recording-time commit
or an IPU edge path remains possible; the present data does not identify it.
