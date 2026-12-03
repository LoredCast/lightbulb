# B10 scripts

All scripts are read-only. `verify_b10.py` and `build_b10_evidence.py` use the
FW 3.7 RTOS dump; `live_ptp_snapshot.py` uses the live camera and sends only
PTP read operations.

## verify_b10.py

Checks:

- one contiguous 98-record descriptor table, IDs `0x3B1`–`0x412`;
- all R* tags and profiles `0x42/0x43/0x44/0x4C/0x4D`;
- 12 `0x4C/0x4D` pairs, both clusters, ~2/3;
- 16 × 1000 Mbps records `0x3BB`–`0x3CA`;
- last record `0x412`; next slot is `PIG`, not a descriptor;
- four 3840×2560 mode records and RCP names;
- live quality `0x0347` = `mp4lite_30p_50mbps_3_8k_10bit`;
- Service Mode stock anchors: model `0x0157`, FW `0x0374`, `active_fmt=0x0B`,
  handler, master, descriptor, gate, P001, UI, and format buffer;
- ProRes format 8–11 and `aprn`/`aprh`;
- no 2976×1984 anywhere.

Run:

```bash
python3 camera_b10_mp4lite_descriptor_r1_2026-11-29/scripts/verify_b10.py \
  > camera_b10_mp4lite_descriptor_r1_2026-11-29/evidence/verifier_output.json
```

Expected: exit 0, `"ok": true`, 50 checks, 0 failures.

## build_b10_evidence.py

Regenerates:

- `descriptor_table_full.txt`
- `descriptor_4c4d_pairs.txt`
- `descriptor_1000m_group.txt`
- `descriptor_end.txt`
- `mode_table_3_8k.txt`
- `rcp_names_3_8k.txt`

## live_ptp_snapshot.py

Read-only PTP snapshot of `04DA:2382`. Sends only GetDeviceInfo, OpenSession,
GetDevicePropDesc, GetDevicePropValue, and CloseSession. It does not send
Set, movie start/stop, or firmware commands.

Outputs:

- `live_ptp_snapshot.txt`
- `live_ptp_snapshot.json`
- `live_ptp_descriptors/*.bin`
