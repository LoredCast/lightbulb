# Nested `pq_pro_b2b` ELF context — NR 0 vs NR 10, 2026-12-01

**Fixed:** V-Log, Sharpness 0, Service Mode `04DA:2370`  
**Region:** `0x1_10C8_5E00`, `0xD0` bytes (`pq_pro_b2b + 0x900`)  
**Host actions:** read-only op `0x75`; no writes.

## Measured bytes

| Setting | `+0x34` | `+0x9E..+0xBC` |
|---|---|---|
| NR 0, 3 reads | `00 00 00 00` | all `00` |
| NR 10, 3 reads | `00 00 00 00` | all `00` |

No difference was observed at the documented ELF zero-flag or the six scaled
gain offsets in this idle Service Mode state.

This is an observation for this region, settings, and idle state. It does not
establish behavior during recording.
