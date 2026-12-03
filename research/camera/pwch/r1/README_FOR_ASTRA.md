# Camera PWCH probe — review package for Astra

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, USB `04DA:2370`, Temporary Service Mode  
**Scope:** read-only observations plus volatile code-cave instrumentation. No NAND, EEPROM, sensor, P2M/PWCH register writes, or persistent installation.

**Main claim to verify:** in the tested stock modes, PWCH0–7 did not expose a live RAW stream. Stock recording left PWCH idle; stock still changed P2M geometry to `2012 x 3072` but still left PWCH idle. This is evidence against the passive-tap hypothesis, but it is not proof that PWCH cannot be used.

I may be wrong. The most likely mistakes are listed in section 5.

---

## 1. What was done, in order

1. Verified the service USB path with a known EL1 read:
   - `0x1_0F92_6000` returned `a0 00 38 d5 00 04 40 92 ...`.
2. Read `P2M0` and `PWCH0..7` while the camera was in service-mode live view:
   - all PWCH `TRG=2`, `PAEN=0`, `PWLSIZE=0`;
   - P2M0 `1x1`.
3. Half-press test: no change.
4. Fast still/recording host-USB monitors timed out; those results were discarded as inconclusive.
5. **Stage A:** installed a volatile TSK4302 input hook that only increments a RAM counter and tail-calls the stock handler. During stock recording, the counter reached **7492**. This proves the TSK4302 input context survives the recording transition.
6. **Stage B:** attempted a PWCH ring sampler in the Lightbulb `SAMPLE_RING` page. It sampled 361 times, but the ring header was later overwritten with unrelated data. The ring page is **not safe** for stock recording; its data is not trusted.
7. **Stage B2:** moved the snapshot into the free op-0x66 code cave and sampled only a compact last-active snapshot. This is the reliable result.

---

## 2. Stage B2 result (the important one)

After a short stock recording with one DISP press:

```text
counter  = 2241
samples  = 35
active_mask = 0
last_ch  = 255
max_lsize = 0
P2M0 VW = 1
P2M0 HW = 1
```

After one still:

```text
counter  = 2130
samples  = 38
active_mask = 0
last_ch  = 255
max_lsize = 0
P2M0 VW = 2012
P2M0 HW = 3072
```

The hook sampled the snapshot every 64th TSK4302 call. It was alive (samples 35/38), but no channel met `TRG != 2` or `PWLSIZE != 0`. The still path changed P2M geometry, but not PWCH.

Raw logs and scripts are included.

---

## 3. Why I think Stage B2 is trustworthy

- The code-cave snapshot is written through the uncached alias `0x4_1FCF0264` and read back through `op 0x48`; no external ring.
- `samples` and P2M fields changed; the hook executed.
- The handler was restored to stock (`0xAA0003E4`), the TSK4302 site was `0x94B11228`, and the success marker was `0xC0DE5A5A`.
- The camera was power-cycled after the test; the site returned to stock `0x97FFFCAC`, cave zero, marker zero.
- No hardware register was written.

---

## 4. What is NOT claimed

- Not claiming internal RAW is impossible.
- Not claiming PWCH is unused by every possible sensor/recording mode.
- Not claiming the camera actually recorded a valid file or that the still was RAW+JPEG; those user actions were not independently verified.
- Not claiming a completed-buffer lease.
- Not claiming ARM64/offline release results.

---

## 5. Possible mistakes — please check these first

1. **`TRG=2` semantics.** I treated `TRG=2` as stopped, based on `PWCH_Ctrl_Start` writing 1 and the stop path writing a 2-bit value. If `2` means “running,” then the active-mask logic is wrong. Verify the register semantics in the disassembly and against a known-active stream.
2. **Sampling cadence.** Stage B2 samples only every 64 TSK4302 calls. A PWCH burst shorter than the sample interval, or one that occurs outside TSK4302, would be missed. A PWF IRQ hook or every-call sampling is needed to close this.
3. **Wrong PWCH base/channel.** I used `0x16007000 + ch*0x100` for ch0–7. If the live stream uses a different channel, a different block, or a different base on this FW/mode, all channels could be idle while RAW exists elsewhere.
4. **Stock modes are processed, not RAW.** Stock recording and JPEG still may simply not drive PWCH. That is the interpretation I favor; test RAW+JPEG still and HDMI RAW output.
5. **Did recording/still actually happen?** The user pressed REC/still, but I did not verify an SD file, clip duration, or still quality. If REC did not start, the negative is invalid.
6. **P2M field order.** I read `+0x58` as VW and `+0x5C` as HW; output was VW=2012, HW=3072. Verify whether the labels are reversed.
7. **Unsafe ring data.** The Stage B ring dump contains a single older record with `PWLSIZE=2008`; because the header was later corrupted, I do **not** use that as evidence. Check whether that record is real or an artifact.
8. **Hook context.** Stage A proves the TSK4302 input path runs, but PWCH configuration may occur in a different task/core. The hook may not observe the relevant moment.
9. **Code-cave payload.** Review the assembly and BL/trampoline arithmetic. The installer restores the handler, flushes with `ic ialluis`, and uses a stack frame. A mistake here could make the snapshot incomplete.
10. **Cache visibility.** B2 reads the snapshot through `op 0x48` from the uncached alias. If your model of the read path differs, verify the snapshot bytes independently.

---

## 6. Included files

```text
README_FOR_ASTRA.md                 this document
CAMERA_PROBE_2026-11-28.md          chronological probe notes
camera_probe_stage_a/
  README.md                         Stage A description
  stage_a_probe.S/.bin/.py          TSK4302 heartbeat
  stage_b_probe.S/.bin/.py          unsafe ring sampler (not trusted)
  stage_b2_probe.S/.bin/.py         code-cave snapshot (reliable result)
  stage_b2_probe.disasm.txt         disassembly
  evidence/                         logs and ring dump
s5ii_usb_check.py                   copy of the read-only USB tool
s5ii_poke76.py                      copy of the op 0x76 helper (source only)
stage_a_backup.json                 volatile install backup
stage_b_backup.json
stage_b2_backup.json
SHA256SUMS
```

**Host dependency:** Python 3 with `pyusb` (`pip install -r requirements.txt`).

**Warning:** `stage_a_probe.py --execute`, `stage_b_probe.py --execute`, and
`stage_b2_probe.py --execute` write volatile camera code. Review them before
running. They are included for verification, not as deployment tools. The
camera must be power-cycled after any `--execute` run.
