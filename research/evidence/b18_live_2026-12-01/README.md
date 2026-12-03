# B18 live read-only capture — 2026-12-01

**Body:** DC-S5M2 (`MC8223`), FW 3.7  
**Mode:** Service Mode `04DA:2370`  
**Scope:** read-only op `0x48` MMIO and op `0x75` DRAM. No writes, no op `0x76`,
no op `0x66`, no camera settings changed by the host.

## Captures

| File | Content |
| :--- | :--- |
| `b18_baseline2.json` | TDNR0/ISP/R2Y/CNR/B2B/pq_3dnr context, pipe 0 |
| `b18_baseline2_parsed.json` | Offline decode of the above |
| `b18_pipe1.json` | TDNR1/ISP context, pipe 1 |
| `b18_pipe1_parsed.json` | Offline decode of the above |
| `low_dram_128k.bin` | `0x1_0F87_0000..0x1_0F88_FFFF`, op `0x75`, 128 KiB |
| `low_dram_128k_parsed.json` | B18 parser output: 30 curve tables, 4 scalar blocks |
| `b15_current_unverified.json` | Current R2Y parameter/control/caller state; menu value not verified |
| `readout_current.json` | SENTOP/ComboPHY/P2M/PWCH[0..7]/PRCH MMIO snapshot |
| `tdnr0_4k.bin`, `tdnr1_4k.bin` | Full 4 KiB TDNR0 / TDNR1 MMIO windows via op `0x48` |
| `SHA256SUMS.txt` | File hashes |

## Current mode anchors

- `active_fmt` at `0x1_16091ADA`: `6` (MOV)
- stored `eep_fmt` at `0x1_0F81F0C6`: `0x0206` (MOV)
- stored `eep_qual` at `0x1_0F81FB80`: `0x0158` (5.7K RAW quality)

The camera is therefore **not** currently in a verified V-Log NR test mode.
The TDNR/R2Y snapshot must not be treated as a V-Log baseline.

## TDNR pipe 0 (current idle Service Mode state)

- `TDNRFRM` = `0x00000022`; frame-enable bit 8 = **clear**
- `Input IF` = `0x00001111`
- `MV detect` = `0x00000000`
- `bld_thr` registers = `0x00000000`, `0x00000000`, `0x000000ff`
- `bld_alphaval[0..4]` = `0, 0, 0, 1360, 0`
- `alpha +0x780/+0x784` = `0/0`
- CNR offline/on-the-fly Y enable = **false/false**
- Shared ISP record: `tdnr_alpha_flag=0`, frame-enable mask `0x00004001`

## TDNR pipe 1

- `TDNRFRM` = `0x00000000`; frame-enable bit 8 = **clear**
- All decoded alpha/threshold fields = `0`
- Shared ISP record: `tdnr_alpha_flag=0`, frame-enable mask `0x00000001`

## Low-DRAM `pq_3dnr` table

- SHA-256: `63d271611026ef99a6c0bb8e7b7ad3cef5132b0564cfe508f6e3387e0ff2d749`
- 30 curve tables parsed: 20 × `bld_mvdet_50B` and 10 × `spnr_58B`
- 4 scalar `bld_thr/bld_y` blocks parsed; all four are currently zero
- Read took 150.5 s at 871 B/s, 65,536 op-`0x75` words, **0 retries**
- The first unpaced 128 KiB attempt dropped the USB endpoint after ~2 minutes;
  the paced 512-byte/5 ms read completed cleanly. The B18 tool now defaults to
  paced chunks.

## PWCH / P2M / PRCH

The Service Mode live-view state is **not** a configured RAW recording ring:

- all PWCH channels: `PWCHTRG=2`, `PWCHPAEN=0`, `PWLSIZE=0`, `PWDW=1`,
  `PWSAB[0..3]=0`, `PWBANKMONI=0`;
- P2M ch0/ch1 contain non-zero control words (`+0x14=0xffff`, `+0x18=0xce`,
  `+0x6c/+0x74=0x80000000`);
- PRCH shows `TRG=2`, `PAEN=3`, control `0x203`.

This confirms there is no active PWCH frame ring to copy in the current
Service Mode state. It does not prove the normal-mode ring layout.

## R2Y current state

- Parameter base: `0x16300000` (MMIO; op `0x48`)
- Control table: `0x1_17D1A518` (heap; op `0x75`)
- Nested caller object: `0x1_17862F60`
- Caller `+0xb8..0xbb`: `00 00 00 00`
- `r2y_params` at `0x16302f88`, 96 bytes, SHA-256
  `030241749e3d1ad73a22a8526f3908323861bab03587c6359905f9fa30debfbf`

The menu Sharpness/NR values were **not** verified. The snapshot's setting value
is explicitly `null`; it is a path/state baseline, not a measurement at
Sharpness 0.

## What is still needed for the NR/Sharpness sweep

Set V-Log with fixed exposure/ISO/WB, then change **one** menu item at a time:

- Sharpness `-5`, `0`, `+5`; capture each with `b15_video_nr_diff.py`.
- NR `-5`, `0`, `+5`; capture each.
- Diff each three-point series and inspect only fields that respond
  consistently.

No patch should be built from the current single baseline.
