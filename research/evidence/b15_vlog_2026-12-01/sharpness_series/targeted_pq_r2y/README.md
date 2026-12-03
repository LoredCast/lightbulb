# Targeted `pq_r2y` Sharpness check — V-Log, NR 0, 2026-12-01

**Fixed:** V-Log, NR 0, Service Mode `04DA:2370`  
**Compared:** Sharpness 0 (5 reads) vs Sharpness 10 (3 reads)  
**Read only:** `pq_r2y_bit1_ctx` (`0x1_10C8_9200`), `pq_r2y_main_ctx`
(`0x1_10C8_9898`), `pq_r2y_lut_ctx` (`0x1_10C8_BEB8`). No writes.

## Result

No 32-bit field in any of the three contexts is stable within each setting and
different between Sharpness 0 and 10.

The apparent differences at `pq_r2y_main_ctx +0xBC..+0xD4` are dynamic: the
`0x0FA5AA90` pointer group appeared in **4 of 5** Sharpness 0 reads and **2 of
3** Sharpness 10 reads. It is an activation/state field, not a Sharpness value.

`pq_r2y_lut_ctx` was byte-identical in the sampled reads.

**Conclusion:** idle Service Mode still does not expose the V-Log Sharpness
commit in `pq_r2y`. A recording-time commit or Normal-Mode path remains the next
target.
