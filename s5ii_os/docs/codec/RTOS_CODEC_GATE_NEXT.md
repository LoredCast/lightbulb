# RTOS Codec Gate — Bounded Read-Only Task

**Status:** prepared 2026-11-28, not started  
**Scope:** host-side static analysis only. No camera writes.

## Goal

Locate the S5 II RTOS check that rejects S5 IIX-only video-quality modes
(All-Intra / ProRes) with `0x201D`, and determine whether the encoder/config
path exists but is gated, or is absent.

## Proven context

- The Linux `psm` binary has a **264-entry** mode-name lookup and **260** unique
  mode-like strings; `psm_mode_table.tsv` contains 179.
- The `videoquality` set path (`0x40c7f0`) parses the mode name, maps it to
  `(net_type, net_value)` via `0x42bfa8`, and sends it through `0x468e58`.
  It does **not** call the model-number getter.
- Stock-mode PTP `0x9409` / property `0x06000013` returned **`0x201D`** for
  `0x01E4`, `0x00E5`, and `0x017A`.
- Read-only PTP quality lists contain **zero** All-Intra/ProRes modes
  (38 expanded MOV + 8 MP4 accepted stock modes).
- 86 S5 IIX-only modes: **44 All-Intra MOV + 42 ProRes**. Matrix:
  `research/evidence/codec_parity_modes_2026-11-28.csv`.
- RTOS `nwa` Core 2 task: `0x1_1CB6_7000..0x1_1CB6_AFFF`; ICC `0x8001`.
  Incoming 512-byte messages fan out to subscribers at
  `[[0x1_150C_D500]] = 0x1_142B_8DA0`.
- The stock-mode `psm` RTOS subscriber is not present in the service-mode dumps.

## Questions to answer

1. Where does the 512-byte videoquality command (`0x0002`) enter the RTOS, and
   which subscriber handles it?
2. Where is the model/feature check that produces the rejection? Identify the
   table, flag, or comparison address.
3. Does the S5 II RTOS contain the All-Intra/ProRes encoder and configuration
   path? Separate evidence for “present but gated” from “absent.”
4. What additional **read-only** dump or trace would answer the remaining
   question?

## Inputs

- `s5ii_core2_nwa_8k.dis`
- `s5ii_core2_nwa_missing_12k.dis`
- `s5ii_core2_icc8001_8k.dis`
- `s5ii_svc_handlers_8k.dis`
- `/tmp/psm.dis` (Linux `psm`)
- `s5ii_firmware_research.md` (ICC/subscriber/model-gate context)
- `research/evidence/codec_parity_gate_2026-11-28.md`
- `research/evidence/codec_parity_modes_2026-11-28.csv`
- `psm_mode_table.tsv`, `MC8223_allmenu.xml`, `MC8223X_allmenu.xml`

## Constraints

- Host-side static analysis only.
- No camera writes in this task.
- No `op 0x9C`, no high-ring `op 0x48`, no raw DISP MMIO.
- Do not claim a feature is absent from XML presence/absence alone.
- Do not propose or implement a patch; only map the gate and evidence gaps.
- Mark every claim as **proven**, **inferred**, or **unknown**.

## Deliverable

`RTOS_CODEC_GATE_REPORT.md` containing:

- Exact files and addresses for each finding.
- A gate map from Linux `psm` → `nwa`/ICC → RTOS subscriber → validation →
  encoder.
- A table of the 86 gated modes by family and likely gate class.
- The missing dumps/traces and a read-only plan to obtain them.
- Confidence levels and explicit unknowns.

## Acceptance

- Every claim cites a file/address or is marked unknown.
- No writes and no live camera access.
- The report answers “table/model gate” vs “encoder path absent,” or states
  exactly what evidence is missing.
- Docs-only change; `make -C s5ii_os audit test hil` remains green.
