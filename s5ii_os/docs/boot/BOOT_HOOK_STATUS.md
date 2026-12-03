# Boot-hook status — one page

**Date:** 2026-11-28  
**Scope:** read-only host-side audit. No camera, USB, PTP, service command, flash, EEPROM, or boot-chain write.

---

## Short answer

**The boot-hook track is not empty — but there is no working boot hook.**

It has:

- a reconstructed boot chain;
- a strong “no boot-time authentication found” negative for `loader1`/stage-1;
- a strong “no stock SD body-code autoload found” negative for the audited surfaces;
- three mapped **runtime** hook sites (H1/H2/H3);
- a live-proven **volatile** code-execution path in Service Mode (the Doom work), **not** a boot hook.

It does **not** have:

- a persistent boot-chain hook;
- a stock SD autoload;
- proof that any hook survives into stock mode;
- proof that a normal power switch reloads or retains the app region.

---

## Status table

| Question | Answer | Confidence |
|---|---|---|
| Boot chain reconstructed? | Yes: `loader1` → 1,724,928 B RTOS stage-1 → second-stage app manifest/image → EL1 handoff. Load table is **8 slots × 0x20 B; slots 0–6 used, slot 7 reserved**. | **proven**, with corrections |
| Boot-time authentication? | No authentication identified in the inspected `loader1`/stage-1 code. `loader1` has no AES/SHA/ECDSA instructions or constants; stage-1 has no SHA-256/AES/CRC tables. Mask ROM/undumped stages unknown. `.UPD` auth is separate and strong. | **not found** in inspected code; **unknown** mask ROM |
| Stock SD body-code autoload? | No positive path in `loader1`, 49/49 init scripts, `/etc/fstab`, daemons, DFS data paths, or service commands. 304/308 RTOS tasks, mask ROM, service menu, firmware-updater probe remain unknown. | **proven** audited surfaces; **unknown** globally |
| H1 op `0x66` + cave | Service-mode-only volatile hook; live-proven ACE via the Doom loader. Handler stock word `0xAA0003E4`; clean `SVCWIN.BIN` has a zero 720 B cave, raw capture has 495/720 nonzero. | **proven** site/trigger; volatile |
| H2 `TSK4302` input | Only candidate that could affect stock mode if the patch survives; stock words `0x97FFFCAC`/`0x97F09EBC`. Survival into stock mode unproven. | **proven** site; **unknown** survival |
| H3 `DFS_Open` | 65 call sites; highest blast radius; not a first hook. | **proven** wrapper; trigger inferred |
| Persistent boot-chain hook? | None; not attempted; would require a NAND/boot-chain write. `.UPD` is signed; no documented NAND recovery. | none/unknown |
| Boot hook = shortcut to sensor/RAW/SSD? | **No.** It gives code execution only. It does not supply the sensor mode table, ISP RAW tap ownership, RAW writer/muxer, or USB DFS sink. | **inferred/qualitative** |
| Warm-resume code survival? | The 785,408 B skip is **stage-1 only**; the app-manifest read is skipped separately. App-region (`0x1CA39000+`) reload is unknown. A normal switch can preserve DRAM; battery pull clears it. | **unknown**; write-dependent |
| Safest next step? | Read-only dumps/analysis of missing ranges and stage-1 app reload. A possible write experiment is the H2 benign-marker survival test. | recommended |

---

## Corrections applied in this audit

1. **Load table:** 8 × 0x20 B, slots 0–6 used, slot 7 reserved. “7-entry” was numerically wrong.
2. **Boot-area arithmetic:** used entries end at sector `0xE726`; byte extent `0xE726 × 512 = 30,297,088`, not `0xE725 × 512 = 30,296,576`.
3. **H1 patched word:** `s5ii_svc_dispatch_8k.bin` at `0x2D0` contains `0x72003C00`, not `0xA9BF7BF3`; `0xA9BF7BF3` is at file offset `0xB20`. Stock `0xAA0003E4` is confirmed in `s5ii_svc_handlers_8k.bin` and clean `SVCWIN.BIN`.
4. **Cave:** clean `SVCWIN.BIN` is 720/720 zero; `SVCWIN_raw.BIN` has 495/720 nonzero. Zero is not a stock oracle; full 720 B backup/restore is mandatory.
5. **Init scripts:** 49/49 recovered from live rootfs1; the four previously missing scripts contain no SD execution. `/etc/fstab` has no SD/USB entry.
6. **Warm resume:** 785,408 B is stage-1 only; app-manifest skip is separate; app-region reload unknown.
7. **`program` mapping:** the loader read at NAND sector `0x16600` is proven; mapping to the `program` partition is inferred. `.UPD` package offset for `program` is `0x80000`, not `0x2CC0000`.
8. **Loader also writes** the resume byte to `0x4_0008_0108`, in addition to the header words at `0x0100/0104`.
9. **Stage-1 `sha1c` words** at `0x1_0FA3_2900`/`0x1_0FA3_AFCC` are data/unknown, not a valid SHA routine.
10. **Load-table address:** the table is at `0x0840_C990`; `0x0840_C974` is the boot-mode struct pointer, not the table.
11. **Stage-1 block-1 T3 is not install-proven:** use a `B` at `usermain` (a `BL` clobbers `x30`), or replace the `usermain` pointer at `0x322C8`; the zero run is `0x2064D..0x30200` (usable `0x20650..0x301FF`), proven zero only in DRAM.
12. **NAND write primitive is unproven:** the loader1 API exists, but EL1 callability, EL3/TZASC ownership, controller ownership, erase semantics, and partial-page writes are unknown. Block 1 has no A/B and no documented software recovery.

---

## Safety

- **H1/H2/H3:** no NAND/flash write; the real risk is a hang/crash. H1 can kill the service USB dispatcher; H2 can hang input/UI; H3 can break all file I/O. Battery pull is the fallback.
- **Persistent boot hook:** high risk. No documented NAND recovery; mask ROM behavior unknown; a failed loader/program write can leave a non-booting body.
- **“Volatile” means battery-pull-cleared, not normal-switch-cleared.** A normal switch can preserve DRAM; H2/H3 survival into stock mode is unproven.
- **As of now, everything is volatile; no boot-chain write has been made.**

---

## Bottom line

A boot hook would give **persistent code execution**, but it is a platform project, not a shortcut to internal RAW, XPAN, or SSD. The sensor mode table, ISP RAW tap, RAW writer, and USB DFS sink remain missing. The existing **volatile Service Mode** path is the pragmatic code-execution route; the H2 marker survival test is the smallest write-dependent question and is still unexecuted.

Evidence: [`BOOT_HOOK_FINAL_REPORT.md`](BOOT_HOOK_FINAL_REPORT.md), [`08_OTHER_TRACKS_FULL_EVIDENCE.md`](../../../research/usb_host/08_OTHER_TRACKS_FULL_EVIDENCE.md), [`RECOVERY.md`](../status/RECOVERY.md).
