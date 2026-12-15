# DC-S5 II Dual-Track Plan — Revision 2 (Reviewed)

**Target:** Panasonic Lumix DC-S5 II (`MC8223`), stock firmware 3.7  
**Basis:** [`s5iiresearch/s5ii_firmware_research.md`](../../../docs/s5ii_firmware_research.md) through Step 30, [`psm_mode_table.tsv`](../../tables/psm_mode_table.tsv), [`psm_mode_send.md`](../ipc/psm_mode_send.md), [`nwa_icc_header.md`](../ipc/nwa_icc_header.md)  
**Status:** Reviewed revision of Kimi's rev2. Planning only; no new camera writes.

## 0. Review Notes

### Adopted from rev2

- The zero-write classification experiment is the correct next step: ask the
  stock control path whether an S5 IIX-only mode is accepted before patching
  anything.
- The settings path is `psm` → `/tmp/unix_sockstream_nwa` → `nwa` → ICSM Pool 1
  → ICC `0x8001` → **Core 2**. This is already established in the dossier.
- `psm` carries a 179-entry mode table: 42 `prores_*` (NetType `0x0ee`), 122
  `mov_*` (NetType `0x0a1`), 13 `mp4_*` (NetType `0x05f`), 2 `mp4lite_*`
  (NetType `0x101`). Table presence does **not** prove an encoder backend.
- Track 1 should not wait for code execution. Track 2 remains gated separately.

### Corrections to rev2

1. **Core 2 is not entirely unmapped.** The dossier already identifies the
   `0x8001` receiver `0x1CB697C0`, RX task `0x1CB69CC0`, router `0x1CB67180`,
   and subscriber table `[0x150CD500]`/`0x142B8DA0`. What is missing is the
   **stock-mode `cmd=2` subscriber registration**; the only in-dump subscriber
   handles `0x2007..0x200C` and `0x13001..0x13004`. Phase E should target that
   missing registration, not re-dump the receiver.
2. **Phase D is the Wi-Fi `cam.cgi` path.** `mode=setsetting&type=videoquality`
   is an HTTP request to `psm`. The current user constraint is **USB PTP only**,
   so rev2's Phase D cannot run as written without lifting that constraint.
   This plan keeps two variants: D1 (Wi-Fi) and D2 (USB PTP,
   current path).
3. **A rejection does not name a validator address.** `psm`/RTOS errors are
   generic tags (`err_reject`, `err_critical`, etc.). The validator must be
   located by static analysis of the Core 2 consumer, not read out of the HTTP
   response.
4. **`psm` does not model-check the name.** The CGI path calls `0x42bfa8`,
   which maps any matching `videoquality` string to `(NetType, NetValue)` and
   sends `cmd=2`; it does not consult `allmenu`. The 800 Mbps name is in the
   179-entry table. Therefore D1 is a real RTOS acceptance test, not a menu
   test.
5. **Do not conflate `allmenu` absence with backend absence.** The S5 II
   `MC8223_allmenu.xml` has no `800mbps` entries, but the shared `psm` table
   still contains them. The menu is a UI/model filter; the encoder backend is a
   separate question.
6. **Track 2 memory writes are not part of this revision.** `op 0x76`
   data patches, cache-safe execution, and Doom are future work and stay behind
   their own gates.

## 1. Goals

Unchanged.

- **Goal 1:** S5 IIX feature parity where the hardware/backend exists. Success
  means valid recorded output and normal operation, not menu exposure.
- **Goal 2:** A Magic-Lantern-style AArch64 runtime with SD-loaded modules and
  Doom as the integration test.

## 2. Evidence Snapshot

### 2.1 Already established

| Area | Evidence | Artifact |
|---|---|---|
| Linux mode table | 179 entries, 42 ProRes, 122 MOV, 13 MP4, 2 MP4 Lite | `psm_mode_table.tsv` |
| NetType map | ProRes `0x0ee`, MOV `0x0a1`, MP4 `0x05f`, MP4 Lite `0x101` | `psm_mode_send.md` |
| Wire packet | 512 B, `cmd=2`, NetType at `+0x10`, NetValue at `+0x14` | `psm_mode_send.md` |
| Out-of-band payload | 512 B copied to ICSM Pool 1 (`PA 0x4_0010_4000`); 40 B ICC descriptor | `nwa_icc_header.md` |
| Core 2 receive | `0x1CB697C0` → DTQ → `0x1CB69CC0` → `0x1CB67180` router | dossier Step 24 |
| Subscriber table | `[0x150CD500]` / `0x142B8DA0` | dossier Step 24 |
| Missing link | stock-mode `cmd=2` subscriber registration | dossier Steps 24–25 |
| USB PTP | `04DA:2382`; `0x9102`/`0x9103` session, `0x9108`/`0x9402` property reads | dossier Step 30 |
| Wi-Fi CGI | `User-Agent: LUMIX Sync` required; `setsetting` maps names to NetType/NetValue | dossier Step 30 |

### 2.2 Exact mode candidates

| Purpose | Name | ID | Record | NetType | NetValue |
|---|---|---|---|---|---|
| S5 II control | `mov_60p_200mbps_c4k_422_10bit` | `0x01e6` | `0x075570` | `0x0a1` | `0x9e` |
| X-only ALL-I, low-stress | `mov_30p_400mbps_c4k_10bit` | `0x017a` | `0x075630` | `0x0a1` | `0x60` |
| X-only ALL-I, target | `mov_60p_800mbps_c4k_422_10bit` | `0x01e4` | `0x075530` | `0x0a1` | `0x9a` |
| ProRes, low-stress | `prores_30p_151mbps_422_10bit` | `0x02ac` | `0x075cc0` | `0x0ee` | `0x21` |
| ProRes, C4K | `prores_60p_1296mbps_c4k_422_10bit` | `0x029c` | `0x075bc0` | `0x0ee` | `0x14` |

Use the low-stress entries for the first classification pass; the 800 Mbps and
C4K ProRes entries are follow-ups, not the first write.

## 3. Track 1 — Feature Parity

### Phase C — Mode inventory (complete)

The table and XML diffs are done. Remaining work is the feature/backend matrix,
not more enumeration.

Build a matrix with one row per candidate mode and columns:

- `psm` table presence
- S5 II `allmenu` presence
- S5 IIX `allmenu` presence
- NetType / NetValue
- USB PTP `Quality_Mode` descriptor presence (new)
- D1/D2 acceptance result
- recorded-output verification
- classification: A (dormant/reconfigurable), B (config delta), C (backend absent)

### Phase D — Zero-write classification

The goal is to distinguish:

- **Class A:** Linux/RTOS accepts the mode and the encoder produces valid output.
- **Class B:** the mode is accepted only after a config/table patch.
- **Class C:** the mode is rejected or the backend is absent.

#### D1 — Wi-Fi `cam.cgi` (requires lifting USB-only constraint)

This is Kimi's Phase D and the fastest path. It uses the stock HTTP API, no
memory writes.

Preconditions:

- Camera in a normal recording mode, not playback/menu.
- `videoformat=mov`.
- `getstate` returns `ok` with `User-Agent: LUMIX Sync`.
- Record the original `videoquality` and restore it afterward.

Read-only preflight:

```bash
curl -sS -A "LUMIX Sync" "http://192.168.0.191/cam.cgi?mode=getstate"
curl -sS -A "LUMIX Sync" "http://192.168.0.191/cam.cgi?mode=getsetting&type=videoformat"
curl -sS -A "LUMIX Sync" "http://192.168.0.191/cam.cgi?mode=getsetting&type=videoquality"
```

Classification sequence:

1. Set the S5 II control `mov_60p_200mbps_c4k_422_10bit`; verify readback.
2. Set one X-only ALL-I candidate:
   - first `mov_30p_400mbps_c4k_10bit`
   - then `mov_60p_800mbps_c4k_422_10bit` only if the first is accepted.
3. Set one ProRes candidate: `prores_30p_151mbps_422_10bit`.
4. After each set, read back `videoquality` and `videoformat`.
5. Record a short clip only after an accepted set; verify codec, resolution,
   frame rate, bitrate, container, playback, and camera responsiveness.
6. Restore the original quality and verify.

The prepared tool is:

```bash
python3 s5ii_stock_allintra_test.py --host 192.168.0.191
python3 s5ii_stock_allintra_test.py --host 192.168.0.191 --apply
```

The tool treats `getsetting` readback as the only success criterion and
restores the original mode. It does not record; recording is a manual step.

#### D2 — USB PTP (current path)

USB PTP exposes the same underlying RTOS state through Panasonic vendor
properties, without HTTP.

Read-only step:

```bash
python3 s5ii_ptp_props.py --quality
```

This opens the standard PTP session (`0x1002`), reads the `0x06000013`
descriptor via `0x9108`, and maps its values to `psm` mode names. The setter is:

```text
0x9409, data = u32 propcode(0x06000013), u32 type(2), u16 value
```

Live result:

- `0x06000013` is the quality property; its values are `psm` mode IDs, not
  `NetValue`.
- In MP4 the enum is MP4-only; current `0x016F`.
- In MOV the current value is `0x01E6` (`mov_60p_200mbps_c4k_422_10bit`) and
  the enum has 31 entries, all 100/150/200 Mbps.
- `0x00E5` (`mov_30p_400mbps_4k_10bit`), `0x017A`
  (`mov_30p_400mbps_c4k_10bit`), and `0x01E4`
  (`mov_60p_800mbps_c4k_422_10bit`) all return `0x201D InvalidParameter`.
- The stock 150/200 Mbps MOV set is **Long GOP**, not All-Intra. All-Intra on
  the standard S5 II is a model-gated S5 IIX feature.
- The 200 Mbps 60p mode is APS-C. The 800 Mbps target is also 60p C4K, so it
  would not produce full-frame All-Intra. The feature map puts the S5 IIX All-I
  rows at 200 Mbps ≤30p full-frame and 400 Mbps 50–60p APS-C; 400 Mbps 60p is
  the relevant model-gated target, not 800 Mbps 60p.

**D2 verdict: the stock USB property path exposes only the Long GOP
100/150/200 Mbps MOV set. 400/800 Mbps All-I is model-gated/filtered.**
Further work on those modes belongs in Phase E/F or a separate add-on
track, not in the stock setter.

The setter restores the actual `before` value on exit and stops on the first
non-OK response. It does not change the container.

### Phase E — Core 2 consumer map

Target the missing stock-mode `cmd=2` subscriber, not the receiver.

Already mapped:

- `0x1CB697C0` — ICC `0x8001` receive
- `0x1CB69CC0` — RX task
- `0x1CB67180` — command router
- `[0x150CD500]` / `0x142B8DA0` — subscriber table
- `0x1CB66F00` / `0x1CB67390` — subscribe veneer/implementation

Open items:

1. Find the stock-mode caller of `0x1CB66F00` that registers a `cmd=2`
   handler.
2. Follow the handler to the quality table, model check, validator, and encoder
   setup.
3. Compare the S5 II and S5 IIX `program` partitions around the handler.
4. Check whether the handler references the 400/600/800 and ProRes IDs or
   filters them by model.

Only after this map exists should Phase F consider a patch.

### Phase F — Classification and action

- **Class A:** smallest volatile `op 0x76` data patch, multi-anchor verify,
  saved bytes, readback, restore, long-take/thermal/restart regression.
- **Class B:** port the S5 IIX config delta, not the identity string.
- **Class C:** defer to Track 2 modules.

No global `MC8223X` model swap, no allmenu replacement; volatile as of now.

## 4. Track 2 — Lantern / Doom

See [`s5ii_doom_plan.md`](../../../doom/s5ii_doom_plan.md) for the gated execution plan.

Unchanged and gated.

- **Phase G:** cache-safe execution audit. Decide whether `op 0x76` writes are
  visible to the instruction cache or require an explicit flush. If no flush is
  reachable, choose data-only patching or a self-flushing payload.
- **Phases H–K:** one-shot payload → runtime → Doom → SD loader, in that order.
- **Phase L:** codec/bitrate table patches, XPAN/high-fps, internal RAW.

Track 2 does not start until Track 1's control path is classified and the
cache-safety gate is recorded.

## 5. Immediate Queue

**Priority 0 — current USB-only path**

1. Connect the camera in PC(Tether) (`04DA:2382`).
2. Run `python3 s5ii_ptp_props.py`.
3. Record whether `0x06000013` exists and what values it enumerates.

**Priority 0 — static, no camera**

4. Find the stock-mode `cmd=2` subscriber registration for `0x1CB66F00`.
5. Map the handler to the quality validator/encoder setup.

**Priority 1 — only if USB property exposes quality**

6. Add the gated `0x9409` setter.
7. Test control `0x9e` → X-only `0x60` → target `0x9a`.
8. Record and verify output.

**Priority 1 — if USB property is absent and the constraint is lifted**

9. Run D1 with `s5ii_stock_allintra_test.py`.
10. Test the same three candidates over HTTP.

**Priority 2**

11. Obtain S5 IIX reference clips for codec/bitrate metadata.
12. Trace `USBMNT` (`0x11F202`) and storage-target selection for USB-SSD.
13. Populate the feature/backend matrix.

## 6. Safety

- Volatile as of now.
- No model spoofing.
- No `op 0x76` writes until Phase F.
- D1/D2 only use stock-reachable settings; record the prior value first and
  restore it.
- Treat a lockup like a mod test: battery pull, wait, reboot, verify stock
  behavior.
- Keep the exact request/response log; the error tag is the result.

## 7. Milestones

| Milestone | Status | Note |
|---|---|---|
| M0–M3 | Complete | Reads, dispatcher, `op 0x48`, `op 0x76` data-only |
| M1b Linux control path | Complete | psm tables, NetTypes, nwa→ICSM→ICC `0x8001` |
| M1c Core 2 quality consumer | Partial | receiver/router mapped; stock-mode subscriber missing |
| M3b Injection/classification | **D2 complete** | stock enum max 200 Mbps; 400/800 rejected `0x201D`; 800 is APS-C, 400 30p is the full-frame target |
| M4a Cache-safe execution | **Complete** | cold-page payload + `ic iallu`; no `ic ivau` exists |
| M4 One-shot execution | **Complete** | marker `0xC0DE5A5A`, handler restored |
| M5–M6 | Pending | runtime → Doom |
| M7 First parity feature | Pending | Valid clip + regression pass |
| M8–M10 | Pending | Loader → advanced modules → full assessment |

## 8. Open Decisions

1. **USB-only vs Wi-Fi Phase D.** D2 is the current path. D1 is faster and
   already mapped, but requires lifting the USB-only constraint.
2. **Which X-only mode is the first acceptance target.** Recommended:
   `mov_30p_400mbps_c4k_10bit` first, then
   `mov_60p_800mbps_c4k_422_10bit`.
3. **Which ProRes mode is the first acceptance target.** Recommended:
   `prores_30p_151mbps_422_10bit` first, then C4K.
4. **Whether a patch is acceptable at all** if the mode is Class B. That is a
   separate decision after the classification result.
