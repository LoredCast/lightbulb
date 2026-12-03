# NR series — V-Log, Sharpness 10, 2026-12-01

**Body:** DC-S5M2 (`MC8223`), FW 3.7  
**Mode:** Service Mode `04DA:2370`  
**Fixed:** V-Log, Sharpness 10  
**Sweep:** NR 0, 5, 10, plus an NR 5 retest  
**Host actions:** read-only only; no writes, no op `0x76`, no op `0x66`.

## Files

- `b15_vlog_nr{0,5,10}_sharp10_rep1..6.json` — six repeats per NR value.
- `b15_vlog_nr5_retest_rep1..6.json` — second NR 5 set after NR 10.
- `b18_vlog_nr{0,5,10}_sharp10.json` — TDNR/ISP/R2Y context.
- `b18_vlog_nr5_retest.json` — second NR 5 context.
- `b15_nr_0_5_10_diff.json` — all B15 repeats.
- `b18_nr_0_5_retest_10_diff.json` — B18 sequence 0, 5, 5-retest, 10.

## B15 result

The 96-byte R2Y parameter block is identical at NR 0, 5, and 10:

```text
SHA-256 030241749e3d1ad73a22a8526f3908323861bab03587c6359905f9fa30debfbf
```

Caller bytes remain `00 00 00 00`. The R2Y control table remains dynamic in all
series and is not a usable NR field.

## B18 result

NR 0 and both NR 5 captures are identical in the `pq_3dnr_live_ctx` parameter
block. NR 10 changes a coherent group of packed NR fields:

```text
+0x50  0x00000000 -> 0x00030000
+0x5c  0x040000ff -> 0x053000ff
+0x60  0x01000140 -> 0x014c019f
+0x64  0x05000500 -> 0x067c067c
+0x68  0x01400400 -> 0x019f0530
+0x6c  0x05000100 -> 0x067c014c
+0x70  0x04000500 -> 0x0530067c
+0x74  0x01000140 -> 0x014c019f
+0x78  0x05000500 -> 0x067c067c
+0x7c  0xffb1f155 -> 0xff9af000
+0x80  0x00000800 -> 0x00000a60
+0x84  0xf1550000 -> 0xf0000000
+0x88  0x0800ffb1 -> 0x0a60ff9a
```

TDNR0 MMIO itself remains unchanged:

```text
TDNRFRM=0x22, frame-enable bit 8 clear
bld_alphaval=[0,0,0,1360,0]
```

`pq_3dnr_live_ctx +0x4` is a free-running/dynamic counter and is excluded from
the NR interpretation. `+0xa8` is also unstable (`0x380000f0` vs `0` on one
retest) and excluded.

## Interpretation

This is **not yet a clean 0/5/10 response**. NR 10 changes the packed parameter
block, but NR 5 is indistinguishable from NR 0 even on a second set. Possible
causes:

1. the camera maps the menu 0–5 to the base curve and only >5 to the next
   curve step;
2. NR 5 was not committed/applied by the menu despite the asterisk;
3. the active block is only updated when a threshold or recording state is
   crossed.

Do not claim a linear NR control or a safe bypass from this data. The NR 10
field group is a real candidate for Neon's offline `pq_3dnr` mapping, but the
commit/scale question needs one of:

- a camera menu check of the exact NR scale and whether the asterisk means
  “modified” or “not applied”;
- an NR 10 -> NR 0 reversal capture;
- an active-recording capture where the TDNR block is enabled.

## `IM_3DNR_Set_Wght` live confirmation (updated B18 tool)

After the B19 floor analysis, the updated B18 tool captured the previously
missing `TDNR0 + 0x490..+0x51C` window. The result confirms the factory scale
table and the hardware mirror exactly:

| NR | TDNR0 `+0x4B0/+0x4C0/+0x4D0` points | Multiplier |
|---:|---|---:|
| 5 | `1024, 320, 256, 1280, 1280` | 1.0000× |
| 7 | `1024, 320, 256, 1280, 1280` | 1.0000× |
| 8 | `1120, 350, 280, 1400, 1400` | 1.09375× |
| 10 | `1328, 415, 332, 1660, 1660` | 1.296875× |

All three channels (`Ch0/Ch1/Ch2`) match, and the `pq_3dnr_live_ctx` mirror at
`+0x5E..+0x7A` matches the MMIO. `TDNRFRM` remains `0x22` with frame-enable bit 8
clear in idle Service Mode.

NR 10 was repeated four times. One first-read `pq_3dnr` context word returned
`0` where MMIO was `415`; all three repeats returned `415`, so this was a
transient read, not a real divergence. The MMIO mirror is authoritative.

**Conclusion:** the NR 0==5 < 10 result is the factory 1.0000× floor through
NR 7, followed by the expected `1.047×`/`1.094×`/.../`1.297×` ramp at NR
7.5/8/.../10.
