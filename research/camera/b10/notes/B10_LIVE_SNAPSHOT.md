# B10 — Live Read-Only PTP Snapshot

## 1. State

- Camera: `04DA:2382`, `DC-S5M2`, FW 3.7.
- USB: `04DA:2382`, interface class 6 / subclass 1 / protocol 1, PTP Still
  Image Capture. This is **not** the Service Mode interface `04DA:2370`.
- No firmware patch, no internal memory read, no mode change, no recording.

## 2. Operations sent

- `0x1001` GetDeviceInfo
- `0x1002` OpenSession
- `0x9108` GetDevicePropDesc
- `0x9402` GetDevicePropValue
- `0x1003` CloseSession

No `0x9409` Set, no `0x9408` movie command, no start/stop.

## 3. Result

```
GetDeviceInfo: 0x2001, strings "ddP0Panasonic3.7"
OpenSession: 0x2001 via standard 0x1002
Current quality: 0x0347 mp4lite_30p_50mbps_3_8k_10bit
```

Other current properties:

- `0x06000011` C_Movie_Mode: current 3
- `0x06000012` HDMI_Mode: current 2
- `0x06000013` Quality_Mode: current `0x0347`
- `0x06000014` Rec_Mode: current 7
- `0x020000A2` ImageFormat: current 4

The quality descriptor is `96` bytes; current at `+0x58` is `0x0347`.

## 4. Why it matters

This is live confirmation that the camera is currently in the exact 3.8K
MP4 Lite mode that the review identified. It is the stock geometry reference
for the future 4K 3:2 RAW attempt.

It does not expose the internal Bayer buffer, CFA pattern, or encoder input.
Those require Service Mode or a internal trace.
