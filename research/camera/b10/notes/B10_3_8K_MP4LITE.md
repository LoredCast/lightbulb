# B10 — Stock 3.8K MP4 Lite

## 1. Official mode

Panasonic DC-S5M2 operating instructions, MP4(Lite):

- 3840 × 2560, 3:2;
- 25p (PAL) or 29.97p (NTSC);
- 50 Mbps, H.265, 10-bit 4:2:0;
- full-frame image area.

Reference:
<https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2/html/DC-S5M2_DVQP2839_eng/0191.html>

## 2. Firmware records

RCP names at `0x1_1DC1B458`–`0x1_1DC1B4E8`:

```
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_29p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_25p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_23p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_24p
```

Mode records at `0x1_1DC37740`, `0x1_1DC377A0`, `0x1_1DC37800`,
`0x1_1DC37860`: 3840×2560, `f3c=4`, `f40=0x3C`, `f44=4`, 48 Mbps.

The four `f34` codes (`0x16`, `0x15`, `0x14`, `0x13`) correspond one-to-one
with the names; exact order not proven.

## 3. Live confirmation

`04DA:2382`, FW 3.7, read-only PTP:

```
Current quality: 0x0347 mp4lite_30p_50mbps_3_8k_10bit
```

The PSM table maps `0x0347` to the 3.8K MP4 Lite 30p 50M 10-bit mode. No
mode change or recording was performed.

## 4. What it proves

- The 3840×2560 3:2 geometry is a stock, selectable mode.
- The mode table and RCP names are consistent with the official mode.
- A future 4K 3:2 RAW attempt has a real, selectable geometry reference.

## 5. What it does not prove

- That the sensor produces 3840×2560 Bayer before debayering.
- That the ProRes RAW encoder accepts 3840×2560.
- That a RAW descriptor can be paired with the MP4 Lite mode.
- That 3840×2560 ProRes RAW is available.
