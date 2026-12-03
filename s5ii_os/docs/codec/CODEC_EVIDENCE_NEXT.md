# Codec Evidence — Bounded Neon Tasks

**Status 2026-11-28:** C1.1, C1.2, and C9.1 are implemented and covered by
`make -C s5ii_os audit test hil` (`failures=0`). The first stock clips are
validated in `evidence/codec_evidence_2026-11-28.md`. C9.2 (USB PTP read-only
adapter) is the only remaining task in this set.

Scope: read-only / host-side only. No camera writes, no sensor/P2M/PWCH writes,
and volatile as of now.

## C1.1 — Correct the codec evidence taxonomy

### Problem

`tools/instruments/codec_inventory.py` currently treats:

- presence in `MC8223_allmenu.xml` as `available-stock`
- presence in `psm_mode_table.tsv` + `MC8223X_allmenu.xml` as
  `backend-present-but-gated`

Menu XML and the mode table are **declared** evidence. They do not prove the
camera accepts the mode or produces that stream.

Current offline result:

- 179 modes total
- 93 `available-stock`
- 78 `backend-present-but-gated`
- 8 `gate-only`
- 0 `backend-absent`, 0 `hardware-limited`

The 93/78 labels are over-claims until accepted/produced evidence is attached.

### Required schema

Add explicit per-mode evidence fields:

- `declared_s5ii` (bool)
- `declared_s5iix` (bool)
- `psm_present` (bool)
- `accepted` (bool or null)
- `accepted_source` (PTP/cam.cgi/stock menu/control run)
- `produced` (bool or null)
- `produced_source` (clip path + stream validator result)
- `control_run_id`
- `mode_tag` (`stock` / `service`)
- `evidence_state`
- `classification`
- `reason`

`codecs.json` and `codecs.csv` must carry these fields.

### Classification rules

Use only evidence-backed labels:

- `available-stock`: accepted **and** produced on stock S5 II.
- `accepted-not-produced`: accepted by a stock control path, no validated clip yet.
- `declared-stock`: present in S5 II XML/table only.
- `declared-gated`: present only in S5 IIX XML/table.
- `backend-candidate`: backend evidence exists, but acceptance/production is not proven.
- `backend-absent`: evidence shows no backend.
- `hardware-limited`: only with measured/authoritative evidence.
- `indeterminate`: missing or contradictory evidence.

Rules:

- XML-only must never be `available-stock`.
- PTP acceptance only sets `accepted=true`; not `produced`.
- `produced=true` requires a validated clip with actual codec/profile/raster/
  bit depth/chroma/frame type/bitrate.
- Contradictory sources yield `indeterminate`, not a guessed class.
- Unknown counts are not zero; preserve `null`/`unknown`.

### Tests

Add host/HIL cases:

1. XML-only mode → `declared-stock`, not `available-stock`.
2. PTP accepted, no clip → `accepted-not-produced`.
3. PTP accepted + matching validated clip → `available-stock`.
4. Clip exists but codec/profile/raster mismatches → `indeterminate`.
5. Contradictory accepted/produced evidence → `indeterminate`.
6. Missing XML/table entries → `indeterminate`, not zero.
7. CSV and JSON carry the same evidence fields.

### Acceptance

- Inventory counts change only when evidence justifies it.
- `codecs.json`/`codecs.csv` include the evidence triad and sources.
- HIL proves XML-only is not labelled available.
- No camera access required for the unit tests.
- `make -C s5ii_os audit test hil` passes.

## C1.2 — Attach reference-clip validation to inventory

- Accept `stream_validator.py` output as `produced` evidence.
- Match clip to mode by explicit mode id or declared label; no fuzzy guessing.
- Record actual codec/profile/raster/bit depth/chroma/frame type/bitrate.
- Preserve the original clip SHA-256 and validator version.
- A clip from a different body/firmware is `reference`, not S5 II `produced`.
- No camera writes; host-side only.

## C9.1 — Stock-mode read-only baseline

- Implement/verify a read-only PTP/`cam.cgi` baseline tool.
- Record the session-precondition outcome explicitly.
- Tag all results `mode_tag="stock"`, `write_class=1`.
- No setting writes, no media writes.
- If the session precondition fails, emit `indeterminate`, not a codec conclusion.
- HIL mock tests for accepted/rejected/indeterminate outcomes.

## Definition of done for this task set

- `C1.1` and `C1.2` pass host tests.
- `C9.1` is read-only and mock-tested.
- Inventory never upgrades declared evidence to produced evidence without a clip.
- `make -C s5ii_os audit test hil` passes.

## C9.2 — USB PTP read-only baseline adapter

### Why

The current live `stock_baseline.py` path uses `cam.cgi` over Wi-Fi HTTP.
This task used **local USB**. The stock-mode transport
is USB PTP on `04DA:2382` (normal PC/Tether mode).

### Required

- Add a read-only USB PTP adapter for `04DA:2382`.
- Reuse the PTP container code in `s5ii_usb_check.py` (`--ptp-list`).
- Allowed operations only:
  - `GetDeviceInfo` (0x1001)
  - `OpenSession` (0x1002) / `CloseSession` (0x1003)
  - `GetDevicePropDesc` / `GetDevicePropValue` for read-only properties
- No `SetDevicePropValue`, no `SendObject`, no media writes, no host writes.
- Read the current video-quality property and, where available, its supported
  value list. Emit `accepted_source="usb-ptp-ro"`.
- Tag every result `mode_tag="stock"`, `write_class=1`,
  `transport="usb-ptp-ro"`.
- If the session precondition fails, property is unsupported, or no active
  stock session exists, emit `result_vocab="indeterminate"` and
  `codec_conclusion=None`.
- Keep cam.cgi mock-only or remove
  the live branch.

### Acceptance

- `rigctl run stock-baseline --ptp --execute` works with the camera in normal
  PC/Tether mode.
- No network access, no setting writes, no media writes.
- Mock tests cover accepted / rejected / precondition-failed / unsupported
  property.
- Output is consumable by `codec_inventory.py` as **accepted** evidence only;
  never `produced`.
- `make -C s5ii_os audit test hil` passes.
