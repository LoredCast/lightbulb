# Codec Unlock Gap — S5 II vs S5 IIX, XPAN, RAW

**Date:** 2026-11-28  
**Scope:** read-only analysis of `psm_mode_table.tsv`, `MC8223_allmenu.xml`,
`MC8223X_allmenu.xml`, and existing project research. No camera access. No writes.

## Short answer

XPAN and RAW are **not codec-table unlocks**. They are separate pipeline tracks.
The actual codec-table gap is **86 S5 IIX-only modes**:

- **44 All-Intra MOV** modes at 200–800 Mbps
- **42 ProRes 422 / 422 HQ** modes

The S5 II has **zero** `-I` (All-Intra) and **zero** ProRes entries in its menu
XML. Everything else commonly called a “codec” — 6K/5.9K 200 Mbps Long-GOP,
4K/C4K/A4K 200 Mbps Long-GOP, FHD 120p/100p 150 Mbps — is already stock.

The S5 IIX also has no internal RAW and no 65:24 video mode. Those are not S5 II
vs S5 IIX parity items; they require custom sensor/ISP/writer work on either body.

## Feature matrix

| Feature family | Stock S5 II | S5 IIX-only | What is missing |
|---|---|---|---|
| 6K 3:2 / 6K 17:9 Long-GOP 200 Mbps | Yes, 24/25/30p | Same | Produced-clip evidence only |
| 5.9K 16:9 Long-GOP 200 Mbps | Yes, 24/25/30p | Same | Produced-clip evidence only |
| 4K / C4K / A4K Long-GOP 200 Mbps | Yes | Same | Produced-clip evidence only |
| FHD 120p/100p 150 Mbps | Yes | 400 Mbps All-I variant | Acceptance/production evidence; 400 Mbps gate |
| All-Intra MOV 200–800 Mbps | **No — 0 entries** | **44 modes** | RTOS/model gate + menu exposure; encoder-path question |
| ProRes 422 / 422 HQ | **No — 0 entries** | **42 modes** | Same, plus ProRes encoder-path question |
| HDMI RAW 5.9K / C4K / A4K | Output modes in XML | Same | Stock external-recorder output; no codec-table route evidence yet |
| 65:24 XPAN video | **No — stills only** | **No** | Sensor crop/timing, encoder raster, UI/playback |
| 6K 48/60p | **No** | **No** | Sensor vertical-crop readout + encoder |
| Internal RAW | **No** | **No** | Bayer tap, writer/compressor, ~1.1 GB/s design |
| Full-height uncropped 4K/6K 60p | **No** | **No** | Hardware-limited; not a software unlock |

## Mode counts

`psm_mode_table.tsv` has **179** recording modes:

- **93** declared in `MC8223_allmenu.xml` (S5 II)
- **86** declared only in `MC8223X_allmenu.xml` (S5 IIX)
- **2** currently `available-stock` in the evidence inventory
- **177** have no validated produced clip yet

The 86 gated modes break down as:

| Family | Count | Notes |
|---|---:|---|
| All-Intra MOV 400 Mbps | 14 | 4K/C4K/A4K/FHD, 24/25/30/50/60p classes |
| All-Intra MOV 600 Mbps | 11 | 4K/C4K/A4K, 48/50/60p classes |
| All-Intra MOV 800 Mbps | 11 | 4K/C4K/A4K, 48/50/60p classes |
| All-Intra MOV FHD 200 Mbps | 8 | 24/25/30/48/50/60p |
| ProRes 5.8K 17:9 | 8 | 24/25/30p, 422 and 422 HQ |
| ProRes 3.3K | 10 | 24/25/30/50p, 422 and 422 HQ |
| ProRes C4K | 12 | 24/25/30/50/60p, 422 and 422 HQ |
| ProRes FHD | 12 | 24/25/30/50/60p, 422 and 422 HQ |

## What is not in the 179-mode table

### HDMI RAW output

Both menus contain **12 HDMI RAW output modes**:

- 5.9K `5888×3312`: 24/25/30p
- C4K `4128×2176`: 24/25/30/50/60p
- A4K `3536×2656`: 24/25/30/50p

These are **output** modes, not internal recordings, and they are absent from
`psm_mode_table.tsv`. The stock S5 II path is external-recorder output; no
evidence yet shows a codec-table route to enable them. This report does not claim
one exists or does not exist — it records “none found yet.”

### 65:24 XPAN

`65:24` exists only as a **stills aspect ratio**
(`menu_item_id_asprat_65:24`) in both XMLs. There is no 65:24 video quality entry
in either menu or in the 179-mode table.

What is missing for XPAN video:

1. A recorded raster near 65:24 at a stock cadence — first target, downstream
   crop in the processed pipeline.
2. Sensor vertical-window/timing work only if 48/60p is pursued.
3. Encoder raster configuration.
4. UI/playback integration.
5. Thermal, storage, and timing validation.
6. Clean rollback and stock-return verification.

A UI overlay or a framing guide is not a pass.

### Internal RAW

Neither S5 II nor S5 IIX has an internal RAW video mode or encoder entry in the
stock XML. External HDMI RAW is a different pipeline.

What is missing for internal RAW:

1. A Bayer tap point in the SEN/SRO/ISP path.
2. Buffer geometry, row stride, bit packing, and Bayer pattern.
3. A writer/compressor and storage path.
4. Sustained throughput: full-sensor 12-bit 30p is roughly 1.1 GB/s before
   overhead.
5. Thermal and storage-headroom validation.
6. First milestone is one validated frame, not a recording.

## Codec-table parity: the real open question

The S5 II Linux `psm` binary contains the 179-entry recording-mode enum table,
including the All-Intra and ProRes names. The S5 II menu XML exposes only 93 of
them. So the Linux side can format the S5 IIX mode names; the question is what
the RTOS does with them.

Existing evidence:

- Stock-mode PTP `0x9409` / property `0x06000013` returned **`0x201D`
  (InvalidParameter)** for `0x01E4`, `0x00E5`, and `0x017A` on the S5 II.
  That is a model/feature gate, not proof that the encoder hardware is absent.
- An external read-only S5 IIX `0x06000013` probe confirms the IIX MOV list
  contains the 86 All-Intra/ProRes IDs. This proves the descriptor is a
  **model capability allowlist**; the S5 II’s 30/38-entry list is
  model-filtered. It still does not prove the S5 II encoder path is present.
- The S5 II and S5 IIX share 48/58 firmware partitions, including DSP/ISP
  modules. Only 10 partitions differ: `program`, `compress_pr`, six
  `postboot*_r`, `eep_fix`, and `osdover`.
- The model number that selects the menu XML is the compiled-in `program`
  header at `0x1_0F93_601C` (`0x0157` = MC8223, `0x0160` = MC8223X).

The unresolved question is whether the S5 II `program`/`compress_pr` contains
the All-Intra/ProRes encoder and configuration path but gates it, or whether that
code is absent. Until that is answered read-only, no volatile patch is justified.

A static read-only check of the Linux `psm` binary found a **264-entry
mode-name lookup** (`0x42be70`) and **260 unique mode-like strings**, versus the
179 entries in `psm_mode_table.tsv`. The videoquality set path does not call the
model-number getter. The Linux side can format and send the S5 IIX-only names;
the gate appears to be RTOS-side. Details:
[`codec_parity_gate_2026-11-28.md`](codec_parity_gate_2026-11-28.md).

## Evidence and tooling gaps

1. **177 of 179 modes have no produced clip.** The inventory is still mostly
   declared/accepted evidence.
2. **46 stock modes now have PTP acceptance** (38 expanded MOV + 8 MP4); only 2
   have produced clips. The expanded MOV list includes 6K/5.9K and FHD
   120p/100p; PAL 25p/50p/100p modes are still outside the captured states.
3. **86 gated modes have no acceptance evidence.** The PTP rejection covers only
   a few All-Intra candidates.
4. **HDMI RAW is not in the inventory.** It needs a separate output-mode section
   and, for real validation, an HDMI capture/recorder path.
5. **XPAN and internal RAW have no rows.** They should be represented as
   pipeline features, not silently omitted from a “codec” matrix.
6. **No XPAN raster validator.** A 65:24 clip would need the same stream
   validator plus ratio/raster checks.
7. **No internal RAW capture/decoder.** The first artifact would be a raw frame,
   not a standard clip.

## Recommended next questions

### If the goal is codec parity (All-Intra / ProRes)

1. Capture the stock-mode accepted quality list via the read-only PTP probe, for
   MOV and MP4 separately (the list is format-specific).
2. Trace one S5 IIX-only mode attempt in stock mode, read-only up to the gate,
   to locate where `0x201D` is produced.
3. Inspect the S5 II `program`/`compress_pr` for the All-Intra/ProRes encoder
   tables and model checks. Read-only.
4. Only then decide whether a volatile gate experiment is justified.

### If the goal is XPAN

Start with **65:24 at a stock cadence via downstream crop**. Do not start with
6K 48/60p; that is a separate sensor-readout claim.

### If the goal is RAW

Start with **one validated frame** from the SEN/SRO path. Do not start with
sustained recording.

## Post-All-Intra/ProRes sequence

The 86-mode parity track is not the end of the codec work. Once it is either
successful or closed, the order should be:

### 1. Qualify the parity modes

A menu entry is not a pass. For each unlocked family:

- Record reference clips and validate codec/profile/raster/bit depth/chroma/
  frame type/bitrate, timestamps, and clean stop.
- Check in-camera playback, audio sync, autofocus, UI, long takes, thermals, and
  card/SSD throughput.
- Classify failures as model-gated, encoder-absent, or hardware-limited; do not
  retry indefinitely.

If the All-Intra/ProRes gate turns out to be unpatchable, close Track B as
model-gated and move directly to XPAN Track C.

### 2. XPAN Track C — 65:24 at a stock cadence

This is the first non-parity shooting feature and the most useful deliverable.

- Downstream crop in the processed pipeline/encoder raster; no new sensor timing.
- Start at 24/25/30p, not 48/60p.
- Record the actual raster and ratio; report whether capture is sensor-windowed,
  downstream-cropped, or full-frame with guide/metadata only.
- Pass requires a recorded 65:24 raster within tolerance, intact timestamps, and
  clean stock return. A UI overlay is not a pass.

### 3. XPAN Track D — 6K XPAN 48/60p

Only after Track C works.

- Vertical-crop sensor readout (~2200 lines) to cut readout time; S9 precedent.
- Requires `ce_sensorctrl` timing tables, VD margins, encoder configuration,
  UI/playback, thermal and storage validation.
- Gate: offline timing budget fits, `vdtime` margins measured live, then a
  sensor re-timing experiment with health monitoring.
- If the frame budget does not fit, document it as hardware-bound and stop.

### 4. Internal RAW Track E

The hardest track; start with one frame, not a recording.

- Bayer tap via the SEN/PWCH path.
- Buffer geometry, row stride, bit packing, Bayer pattern.
- Writer/compressor and storage path; full-sensor 12-bit 30p is roughly
  1.1 GB/s before overhead.
- Milestones: one validated frame → short ordered sequence → sustained capture
  with measured bytes/s versus storage headroom.
- SSD output may be the design constraint.

### 5. HDMI RAW (side path)

- The 12 HDMI RAW output modes are external output, not internal recording.
- The stock path is external-recorder output; no codec-table route has been found.
- Validate with an HDMI recorder only if external RAW is a goal. It is not a
  prerequisite for XPAN or internal RAW.

### 6. Hardware-limited closures

- Full-height uncropped 4K/6K 60p: sensor readout ceiling; not a software unlock.
- 4K 120p: absent from both menus; not a planned target.
- Record these as blocked/missing under the full-parity assessment rather than
  leaving them ambiguous.

### 7. Optional bitrate/encoder tuning

After parity and XPAN, if the goal is quality rather than new modes:

- Custom bitrate bumps or encoder tuning.
- Higher risk to thermals, storage, and stability.
- Must pass the same stream validation and long-take tests.
- Lower priority than XPAN and RAW.

### Orthogonal: SD loader / persistence

No SD boot hook has been found yet. The volatile USB trigger remains the safe
path. A boot hook would change deployment, not codec capability, and is not a
dependency for the sequence above.

## Boundaries

- Volatile as of now.
- No add-on bypass claims.
- No claim that XML presence proves a backend.
- No claim that the S5 II RTOS lacks the encoder path; that is the open question.
- All camera work remains volatile and battery-pull recoverable.

## Sources

- `psm_mode_table.tsv` (179 modes)
- `MC8223_allmenu.xml`, `MC8223X_allmenu.xml`
- `s5ii_firmware_research.md` (partition diff, PTP gate, `psm` table, model header)
- `s5ii_lantern_osplan.md` (Tracks B–E)
- `research/evidence/codec_evidence_2026-11-28.md` (first produced clips)
