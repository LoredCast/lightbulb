# PWCH completion-flag semantics — firmware notes

**Purpose:** explain why the B4b `PWINTFLG` bit-0 monitor can read zero even when a still activates PWCH.

---

## 1. IRQ handler receives flags, it does not sample `PWINTFLG`

`ce_imgpipe_sen_pwch_process` at `0x1_1D4BA270` receives the flag word in `w2` and tests bits directly:

```text
11d4ba304: 12180056  and w22, w2, #0x100   ; PWXF
11d4ba308: 12000058  and w24, w2, #0x1     ; PWF
11d4ba30c: 121c0054  and w20, w2, #0x10    ; PWEF
```

The handler processes `PWF`/`PWEF`/`PWXF` from the interrupt controller. It does not read `PWINTFLG` (`+0x20`) as a sticky status register.

## 2. `IM_PRO_PWCH_Interrupt_Ctrl` writes `+0x20`

The HAL function at `0x1_1DAA_5060` writes the flag register and the enable register:

```text
11daa5064: b9401c02  ldr  w2, [x0, #0x1c]   ; PWINTENB
11daa5068: b9400024  ldr  w4, [x1]          ; set/enable mask
...
11daa50b8: b9002003  str  w3, [x0, #0x20]   ; PWINTFLG
11daa50bc: b9001c02  str  w2, [x0, #0x1c]   ; PWINTENB
```

The write to `+0x20` is consistent with a **write-to-clear / write-to-update** flag register, not a read-only sticky status. The stock handler can clear the flag before the next TSK4302 sample.

## 3. Consequence for B4b

B4b reads `+0x20` every 8th TSK4302 call and records bit 0 in `pwf_mask`. A zero result means:

- bit 0 was not set at the sampled instants; or
- the stock IRQ handler cleared it before the sample.

It does **not** prove that PWF never asserted. To establish completion semantics, hook the PWCH IRQ path or the HAL interrupt-clear function, not the TSK4302 sampling path.

## 4. What to instrument next

1. Hook `ce_imgpipe_sen_pwch_process` entry and log the incoming `w2` flag word.
2. Or hook `0x1_1DAA_5060` and record the `w3` value written to `+0x20`.
3. Correlate those events with the still capture and the per-channel `PWLSIZE` table.

No hardware register is written by these probes.
