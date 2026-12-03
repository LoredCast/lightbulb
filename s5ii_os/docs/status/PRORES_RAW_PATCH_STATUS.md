# ProRes RAW table patch — verified status

**Date:** 2026-11-28  
**Body:** DC-S5 II (`MC8223`), FW 3.7 (`0x0374`)  
**Scope:** host-side verification only. No camera, USB, PTP, service command, recording, flash, EEPROM, NAND, or sensor write was performed.

> **B12 correction (2026-11-29):** this document is superseded for the
> raster/bitrate plan. The `0x60`-byte encoder mode table, not the master or
> descriptor bitrate, is authoritative. Quality `0x0158` joins the 5728×3024
> `f3c=9` 2214.9 Mbps row at `0x1_1DC3D1A0`; profile `0x42` is **ProRes RAW**
> (not RAW HQ), `0x43` is 422 HQ, and `0x44` is 422. The seven words below do
> not change the mode row, so they do not create an FHD/250 Mbps mode. See
> `astra_handoffs/camera_b12/camera_b12_encoder_init_2026-11-29.zip` and
> `s5ii_os/patches/prores_raw_expose.S` for the revised exposure-only T1a.

---

## Target

```text
1920×1080, 23.98p, 12-bit ProRes RAW HQ
~250 Mbps / ~31 MB/s
MOV, sample entry aprh
```

`0x0158`/`0x3B1` is the class-4 / profile-`0x42` / tag-`RDG` **RAW HQ** tier.
Standard `aprn` would require the unverified class-3 / profile-`0x43`
family (`0x3B3`–`0x3B6`; `0x015A` is a candidate master). Do not call this a
standard-RAW patch.

---

## Verified bytes (static dump + Stage 3a where applicable)

| # | Target | Full VA | Stock | Patch |
|---:|---|---|---|---|
| 1 | Master `0x0158` w2 (raster class) | `0x1_0FA52140` | `0x0000000A` (5.7K) | `0x00000004` (FHD class) |
| 2 | Master `0x0158` w5 (Mbps) | `0x1_0FA5214C` | `0x000008A7` (2215) | `0x000000FA` (250) |
| 3 | Descriptor `0x3B1` +0x18 | `0x1_1E6CA8F0` | `0x840637C0` (2215 Mbps) | `0x0EE6B280` (250 Mbps) |
| 4 | Four-ID reject predicate | `0x1_1D063FCC` | `0xD2804861` (`mov x1,#0x243`) | `0xD2804821` (`mov x1,#0x241`) |
| 5 | P001 sentinel | `0x1_1E75722C` | `0x0000FFFF` | `0xFFFF0158` (u16 `0x0158`, then `0xFFFF`) |
| 6 | UI hidden alternate | `0x1_0FA016D8` | `0x81EF / vis=1 / pad=1` | `0x0158 / vis=1 / pad=1` |
| 7 | ProRes format buffer | `0x1_0F9F_EF48` | bytes `0b 00 04 00` | bytes `09 00 04 00` |

Seven 32-bit words at six locations. The patch itself writes only RAM and does
not touch flash, EEPROM, calibration, sensor, or boot-chain. The code write
needs an I-cache invalidate; the T1 payload does it. **Selecting/confirming the
quality is a separate stock write to `eep_ow+0xF0C6`/`0xFB80`; Stage 3a proved
it survives a battery pull. Dump those bytes before/after and use stock Reset
to restore.**

### Corrections that matter

- `0x1F9FEF48` is the wrong address (missing `0x0F`). The correct `fmt` buffer is
  `0x1_0F9F_EF48`; static and live both read `0b 00 04 00`.
- `0x1_1D063FCC` is the immediate; `0x1_1D063FD0` is the `tst`. The predicate
  `0x1_1D063FB0` returns true for `{0x157,0x158,0x15D,0x160}`; `0x243→0x241`
  removes only `0x158`.
- P001 is a flat `u16` scan. The parser at `0x1_1D001820` does `ldrh` and stops at
  the first `0xFFFF`; older docs that describe it as a fixed pair array are
  describing the encoding, not the scan. `0xFFFF0158` at `0x1_1E75722C` adds
  `0x0158` and moves the sentinel to `0x22E`; P002 at `0x1_1E757230` is
  untouched. Do not write a full `0x0158/0x8158` pair at the sentinel; that
  would overwrite P002. Alternative if proxy/bit15 support is needed: replace
  the zero-loss duplicate `pair[10]` at `0x1_1E757108` (`0x0038/0x8038`) with
  `0x0158/0x8158`; do not do both.
- The UI slot is the hidden `0x81EF` variant of the visible `0x01EF` entry;
  replacing it preserves FHD 29.97 ProRes.
- The validator range is width **320–7280**, height **240–4288**, 16-aligned
  except height 1080. The earlier “320–6960” read the offset, not the maximum.

---

## Ready-to-run artifacts

| Artifact | Purpose |
|---|---|
| [`patches/prores_raw_patch.S`](../../patches/prores_raw_patch.S) | T1 op-0x66 payload: seven stores, D-cache clean, I-cache invalidate, marker `0x50524150`, return via `0x1_1FCF02D4`. |
| `build/prores_raw_patch.bin` | 392 B assembled payload (720 B cave limit). |
| [`tools/verify_prores_raw_patch.py`](../../tools/verify_prores_raw_patch.py) | Re-reads the FW 3.7 dump and checks every stock/patch byte; emits JSON. |
| [`tools/verify_patch_payload.py`](../../tools/verify_patch_payload.py) | Disassembles the payload and enforces the exact store sequence, all 8 D-cache cleans, two `ic iallu`, no calls, and the return branch. If Capstone is unavailable it checks size/SHA and reports semantic checks skipped. |
| [`tools/preflight_prores_raw_patch.py`](../../tools/preflight_prores_raw_patch.py) | Read-only live preflight over 04DA:2370: model, FW, format, proxy, handler, cave, and all stock anchors. Refuses on mismatch. |
| [`tools/s5raw_container.py`](../../tools/s5raw_container.py) | Host S5RAW generator/validator/extractor/recoverer/repairer. |
| [`S5RAW_FORMAT.md`](../raw/S5RAW_FORMAT.md) | Container and writer contract. |

Commands:

```bash
make prores-patch verify-patch s5raw-test
python3 tools/preflight_prores_raw_patch.py    # camera present only; read-only
```

---

## What is proven

- The stock bytes at all six locations in the FW 3.7 dump, and the `fmt` bytes
  live in Stage 3a.
- The gate predicate semantics and the `0x243→0x241` encoding.
- P001 is a flat `u16` sentinel scan; the sentinel insertion does not touch P002.
- The UI entry is the `0x81EF` alternate; the `0x0158` replacement preserves
  the visible `0x01EF`.
- The assembler payload is 392 B, restores the handler, performs 8 `dc cvac`
  cleans and two `ic iallu` operations, writes the gate word last, and returns
  to `0x1_1FCF02D4`.
- The S5RAW host container is CRC-valid for 1080p12 and 2K12, detects payload
  corruption, and recovers/repairs a crash-truncated file.
- FHD ProRes 422 and 422 HQ are live-proven on the same encoder/muxer (Stage
  3b/3c), at 151 and 226 Mbps.

---

## What is not proven

1. **Stage 0 / 1080p RAW front-end.** Master `f2=4` selects FHD mode codes
   downstream (`0x1_1D038000`, `0x1_0FA6F930`), but ProRes width/height come
   from a separate message/format block (candidate `0x171500B0/B4`). A read-only
   live comparison of a stock FHD ProRes mode vs a 5.7K RAW-class mode is
   required. Passing the validator does not prove the raster.
2. **RAW profile acceptance.** The pair is HQ/profile `0x42`; the recorder must
   accept a 250 Mbps HQ row at 1080p and mux `aprh`.
3. **`doBootActivate` hang.** A failed RAW codec boot can wait forever; battery
   pull is the recovery.
4. **User selection.** The payload exposes ProRes and `0x0158`; it does not
   commit `active_fmt=9`. Select ProRes + the new quality in the menu and
   confirm `active_fmt=9`, active quality `0x0158`, Proxy OFF.
5. **Live SMU/IRQ/recorder behavior.** No camera test has run; the body is
   absent (`04DA:2370` not found).

---

## Next safe sequence

1. Run `make verify-patch s5raw-test` (host; no camera).
2. On the camera, run `tools/preflight_prores_raw_patch.py` read-only. It must
   report PASS with the stock handler and all stock anchors.
3. Load `build/prores_raw_patch.bin` through the proven H1 cave loader, trigger
   op 0x66, verify marker `0x50524150`, and read back the seven words.
4. Select ProRes + `0x0158`; verify `active_fmt=9`, quality `0x0158`, Proxy OFF. This may write `eep_ow`; diff `0x1_0F81_F0C6`/`0x1_0F81_FB80` and keep the stock Reset path ready.
5. Close Stage 0 with the `0x171500B0/B4` read; if it does not report 1920×1080,
   do not record. Fall back to the custom S5RAW recorder.
6. Only then record a 3–5 s clip on a measured V90 card; validate `aprh`,
   1920×1080, 23.98p, ~250 Mbps, clean `moov`.

**T1 is lower-risk, not risk-free:** the stock menu can write `eep_ow`, and a runtime hang is possible. The persistent
path is not install-proven: use `B` not `BL` at `usermain`, the zero run is
`0x2064D..0x30200`, and the loader1 NAND API's EL1 callability/erase semantics
are unknown.
