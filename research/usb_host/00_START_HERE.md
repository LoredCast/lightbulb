# Online Neon Task — S5 II USB Host / Persistence Map

> **2026-11-28 resolution — read this first.** The stock-S5-II SSD question is
> closed. The S5 II Linux `dfs` opens only `/dev/sdd0` and `/dev/sdd1`, and the
> previously missing `sdd.ko` was recovered from the live rootfs1 dump. `modinfo`
> reports **“V11 SD device driver”**; it has no USB/SCSI/UAS imports or strings.
> Therefore the two paths are the SD slots, and the audited stock S5 II DFS path
> has **no USB-SSD recording sink** — `PROVEN` for the `dfs`/`sdd.ko` path. The
> the unrecovered `rootfs2` bytes and remaining un-dumped RTOS task entries are
> **strongly inferred** to contain no alternate sink, not byte-proven. The
> `0x1FCE` service window is now dumped; its USB code is MSC target/gadget and
> message posting, not a host mount. See §0.3 of the full dossier.
>
> **Verification task:** read
> `05_SSD_LIMIT_VERIFICATION.md` for the core
> proof, then [`06_FULL_EVIDENCE_AND_FALSIFICATION.md`](06_FULL_EVIDENCE_AND_FALSIFICATION.md)
> for the complete artifact chain, exact call sites, alternate-route audit, and
> falsification checklist. Both are fully self-contained; Neon needs no shell or
> command access. The former `sdd.ko` falsifier is closed. The remaining
> falsifiers are alternate file-service paths, and §7 of the dossier enumerates
> every one considered, including the non-stock routes.

**Mode:** text-only review. This chat has no Python, shell, or archive tooling.
Do not claim to have run tools or inspected `rtdump.bin` directly. Reason only
from the supplied evidence.

**Scope:** no camera flash, EEPROM, NVRAM, calibration, sensor, or boot-chain
write. The live dump used a 488-byte volatile cave payload and restored the
stock handler/cave; the only persistent camera-side output was the
`\DATA\ROOTFS1.BIN` file on the SD card. No patch or install design.

## What this task is

The previous conclusion — “the S5 II has no USB-SSD backend” — is now
overstated. Static analysis found:

- `+0x6BF5` is not an SSD-mount flag. It is a **USB host / power state flag**.
- The three addresses previously called the “USB-SSD stack” are **battery
  code** (`evm_battery.c`, `bat_main.c`).
- The S5 II RTOS contains USB host control/message code:
  `evm_UsbHost_ctrl.c`, `evm_usb_msg_handler.c`, `evm_usbif.c`,
  `M_SET_USB_HOST`, `ucUSBHost`.
- The flag has RTOS writers at `0x1_1D01_C020` and `0x1_1D01_3E84`.
- End-to-end SSD recording was unresolved at that point; it is now resolved as
  **stock NO**, with `sdd.ko` byte-verified. See `05_SSD_LIMIT_VERIFICATION.md`.

The task is to review that map, identify the likely host-enable/mount sequence,
and produce a bounded next-step plan — not to claim the SSD path works.

## Established live results

- 400 Mbps All-I C4K produced: `PS528801.MOV`, 195/195 I-frames, 399.9 Mbps.
- FHD ProRes 422 produced: `PS528802.MOV`, 480/480 I-frames, 150.9 Mbps.
- FHD ProRes 422 HQ produced: `PS528803.MOV`, 210/210 I-frames, 226.4 Mbps.
- ProRes IP is present/enabled for FHD.
- Selecting ProRes saved `fmt=9`/quality `0x01EF` as a **persistent camera
  setting**. Battery pull did not clear it; the stock menu Reset did.
- Stock S5 II menu with an SSD connected to the camera shows no USB-SSD
  recording option.

## Questions to answer

### A. USB host path

1. Given the supplied strings and writers, is `+0x6BF5` best described as
   “USB host active”, “USB power assist”, or something else?
2. What is the likely sequence to enable USB host mode:
   - UI/state setter,
   - USB message handler command,
   - battery/power state update,
   - or a combination?
3. Do the setter-caller functions at `0x1_1CC2_5B80`, `0x1_1CC2_5C20`,
   `0x1_1CC2_5C90`, `0x1_1CC2_5D30`, `0x1_1CC2_5DA0` (BL site `5E08`),
   `0x1_1CC2_01C0`, and `0x1_1CFC_0F3C` look like stock menu actions, model
   gates, or internal state transitions?
4. What must still be mapped before a camera-attached SSD test is meaningful?
5. Is the missing stock menu best classified as a model/menu gate, a missing
   mount daemon, or an absent hardware path? State confidence.

### B. Persistence

1. Where is the saved ProRes format/quality most likely stored, given that it
   survives battery pull after the volatile gate tables are restored?
2. Which boot path reloads it into `0x1_1609_1ADA` / the quality slots?
3. Is stock MOV reselection sufficient to overwrite it, or is stock Reset
   required?
4. What is the safest post-test reset procedure?

### C. Next target ranking

Assuming a working USB host/mount path, rank:

- 800 Mbps All-I `0x009A`
- C4K ProRes `0x01E6`
- 5.8K ProRes `0x01D0` / `0x01CC`

Include exact required state, risks, and stop conditions. Also note the
SD-only alternatives:

- 600 Mbps All-I `0x009E` (V90 card required)
- FHD ProRes 422 HQ `0x0167` (already proven)

## Files in this bundle

- `00_START_HERE.md` — this task
- `01_USB_HOST_MAP.md` — writers, callers, source strings, corrected model
- `02_CORE_GATE_EVIDENCE.md` — image map, master table, three-gate setter, PTP, persistence
- `03_ALLI_PRORES_EVIDENCE.md` — 400M/600M/800M, ProRes, USB host evidence, live results
- `04_DATA_TABLES.md` — 48 candidate rows and 86 IIX-mode map, as Markdown
- `05_SSD_LIMIT_VERIFICATION.md` — self-contained core verification handout for
  the stock-S5-II SSD negative: **`PROVEN` for the audited `dfs`/`sdd.ko` path**,
  strongly inferred for the un-dumped alternate windows; includes the live
  `sdd.ko` recovery, hashes, and the closed F1 falsifier
- `06_FULL_EVIDENCE_AND_FALSIFICATION.md` — **the full dossier:** live artifact
  chain, all `dfs` call sites, `/dev` node types, `sdd.ko` symbols, kernel USB
  stack, gadget-direction analysis, 28-route adversarial audit, and Neon’s
  falsification checklist, plus the §0.3 confidence boundary  
  SHA-256 (Markdown): `e72c572ad9da8dbe922c60941c8d7807a066c6da0d71179c38099280405059fc`  
  SHA-256 (plain text): `227f01deecde8510035b52537d0ec75d542dbedfc20cee7425b1978afe26cf30`
- `07_AUDIT_RESPONSE.md` — response to the external audit: accepted corrections
  (open flags, cave capture, built-in modules, footer, stale `UNKNOWN`s,
  over-strong `PROVEN`), reproduced AArch64/ioctl checks, and the current
  confidence boundary
- `08_OTHER_TRACKS_FULL_EVIDENCE.md` — full companion dossier for the non-SSD
  tracks: XPAN 65:24, internal RAW, 400/600/800M All-I, ProRes, boot chain,
  warm resume, SD autoload, hook sites, persistence, and per-track falsifiers  
  SHA-256 (Markdown): `5e9e53c7b2c99d9c55dc223f7290264a915afa8626ed482e071aca93ee1ce805`  
  SHA-256 (plain text): `f8dc63cdc6feaaf2da942b9a8a39ea66c2d3cd6b117e342ebe3f314142461cdb`
- `MANIFEST.sha256` — SHA-256 for every file in this bundle

## Deliverable

### New verification deliverable

For the SSD verification, check these:

1. `sdd.ko` is the V11 SD device driver — `PROVEN` from the live rootfs1 dump.
2. `/dev/sdd0`/`/dev/sdd1` are the two SD slots — `PROVEN`.
3. `uhadev.ko` is a char/ICC path, and `dfs` does not use it — no evidence of a
   block-file recorder path.
4. `s5ii_dfs.elf` is the S5 II rootfs `dfs` — size/build ID/string match plus
   the live rootfs1 extraction.
5. No other rootfs file service mounts a USB block device — no evidence in the
   audited rootfs.
6. Verdict: the audited stock S5 II DFS path has no USB-SSD recording sink —
   `PROVEN`; an alternate sink in the unrecovered `rootfs2` bytes or remaining
   un-dumped RTOS tasks is strongly inferred absent, not byte-proven. The
   `0x1FCE` service window is now dumped and is not a host mount.

Use the exact checks and expected outputs in
`05_SSD_LIMIT_VERIFICATION.md`.

### Older deliverable (historical)

A concise report with:

- corrected USB host interpretation,
- likely host-enable/mount sequence,
- persistence/reset map,
- ranked next targets with exact addresses and risks,
- explicit **proven / inferred / unknown** labels.

If
the evidence is insufficient, say exactly which binary region or function must
be disassembled next.
