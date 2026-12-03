# B9 — The Stock 3840×2560 HEVC Mode

## 1. Names

At `0x1_1DC1B458`–`0x1_1DC1B4E8`:

```
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_29p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_25p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_23p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_24p
```

There is no 3840×2560 ProRes RAW name.

## 2. Mode-table records

The 0x60-byte mode table around `0x1_1DC30000` contains:

| VA | Width | Height | `f34` | `f3c` | `f40` | `f44` | `f48` | Bitrate |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `0x11DC37740` | 3840 | 2560 | `0x16` | 4 | `0x3C` | 4 | `0x0C` | 48 Mbps |
| `0x11DC377A0` | 3840 | 2560 | `0x15` | 4 | `0x3C` | 4 | `0x0C` | 48 Mbps |
| `0x11DC37800` | 3840 | 2560 | `0x14` | 4 | `0x3C` | 4 | `0x0C` | 48 Mbps |
| `0x11DC37860` | 3840 | 2560 | `0x13` | 4 | `0x3C` | 4 | `0x0F` | 48 Mbps |

The four `f34` values correspond one-to-one with the four RCP names; the exact
name-to-code order is not yet proven.

## 3. Field inference

- `f3c=4` is also used by the 5952×3968 and 5376×3584 HEVC records at
  192 Mbps. It is strongly associated with HEVC in this table.
- `f40=0x3C` is shared by the 6K/5.4K/4K 3:2 records.
- `f44=4` distinguishes the 3840×2560 record from the 6K/5.4K records
  (`f44=1`). Its exact meaning is not decoded.
- `f48=0x0C`/`0x0F` is likely a GOP/bit-depth field, not proven.
- `f54` is a bitrate target in bits/s; `0x02DC6C00` = 48,000,000.

## 4. What it proves

- The 3840×2560 raster is used by a stock video mode.
- The 4K 3:2 geometry exists in the recording mode table.
- A future 4K 3:2 RAW attempt has a real geometry/readout reference.

## 5. What it does not prove

- That the mode is available on the S5 II menu (it is in the firmware table;
  the model gating is not resolved).
- That the encoder accepts a 3840×2560 Bayer frame.
- That a RAW descriptor can be paired with this mode.
- That 3840×2560 RAW is a stock or latent RAW mode.
