# B15 read-only video NR/sharpness and readout tools

These tools prepare the **Service Mode** differential measurement. They do not
provide a Normal-Mode execution path and do not prove a bypass.

## NR / sharpness capture

Tool: `s5ii_os/tools/b15_video_nr_diff.py`

Camera captures use **op `0x75`** for DRAM and **op `0x48`** for R2Y MMIO.
No op `0x76`, no op `0x66`, no filesystem or firmware writes. The body and
firmware are checked first (`model=0x0157`, `fw_low16=0x0374`).

### Setup

- V-Log, fixed exposure, ISO, white balance, focus, and lighting.
- Stable movie mode. Change only one menu setting at a time.
- Use Sharpness −5/0/+5, then independently NR −5/0/+5.

### R2Y block captured automatically

- Pointer at `0x1_1DABF590`: parameter base. In the FW 3.7 dump this is
  `0x16300000`, i.e. MMIO, so the parameter block uses op `0x48`.
- Pointer at `0x1_1DABF598`: control-table base. In the dump this is a heap VA,
  so this table uses op `0x75`.
- Parameter block: `base + (pipe << 19) + 0x2f88`, length `0x60` bytes
  (through `0x2fe4`).
- Eight control-table bytes. The current control byte is
  `control_base + pipe*4 + 2`.

The caller structure is resolved automatically from the mode-record array at
`[0x1_1D496B28] + pipe*0x2d0`; the nested config pointer is read at
`record + 0x28`. Supply `--caller-struct` only to override that with a different
verified runtime pointer:

```bash
python3 s5ii_os/tools/b15_video_nr_diff.py capture \
  --setting-name sharpness --setting-value=-5 \
  --caller-struct 0x1_1D000000 \
  --out /tmp/sharp_m5.json
```

IPU and CNR fields are optional and explicit:

```bash
  --ipu-field ucGainEdge=0x1_1D000000 \
  --cnr-field skip_candidate=0x1_1D000100
```

The B15 string VAs such as `0x1_1EAC37E0` are **labels**, not runtime field
addresses. Do not pass them as field VAs. No fields are read speculatively.

### Three-point sweep

```bash
python3 s5ii_os/tools/b15_video_nr_diff.py capture \
  --setting-name sharpness --setting-value=-5 --out /tmp/sharp_m5.json
python3 s5ii_os/tools/b15_video_nr_diff.py capture \
  --setting-name sharpness --setting-value 0 --out /tmp/sharp_0.json
python3 s5ii_os/tools/b15_video_nr_diff.py capture \
  --setting-name sharpness --setting-value=5 --out /tmp/sharp_p5.json

python3 s5ii_os/tools/b15_video_nr_diff.py diff \
  /tmp/sharp_m5.json /tmp/sharp_0.json \
  /tmp/sharp_p5.json --out /tmp/sharp_diff.json
```

Repeat with `--setting-name nr`. The diff reports changed bytes and little-endian
32-bit words, with monotonicity when numeric setting values are available.

A moving base VA invalidates the comparison; it is reported as an error rather
than compared as if it were the same object. Missing regions are not treated as
zero.

## PWCH / P2M / PRCH readout snapshot

Tool: `s5ii_os/tools/b15_readout_snapshot.py`

This is a separate **op `0x48`** MMIO path. It reads:

- `0x1600_0000` SENTOP/ComboPHY window;
- `0x1600_6800` P2M channel 0 and `0x1600_6900` channel 1 (stride is a survey
  hypothesis);
- `0x1600_7000 + ch*0x100` PWCH channels 0–7;
- `0x1600_F500` PRCH.

```bash
python3 s5ii_os/tools/b15_readout_snapshot.py \
  --mode-name stock-fhd-prores-422 --out /tmp/readout_fhd.json
```

The JSON uses the same snapshot schema and can be compared with
`b15_video_nr_diff.py diff`. These are register reads only; no sensor, P2M,
PWCH, or PRCH writes are performed.

## Interpretation

- A changed field is only a **responsive field**, not proof that it controls the
  selected menu item or that changing it is safe.
- Zero gain/strength is not proof of disabled processing. Prefer explicit
  skip/bypass controls.
- Do not use the stills `MakeYC` / `AVS_AVP_Dev_RAW_Make_YC` path.
- Do not apply a volatile patch until the parameter response is mapped and the
  Gate 0 / recording-mode execution question is answered.
- Controlled validation requires fine texture, motion, uniform shadows, and
  high-contrast edges with a stock baseline.

## Host-only validation

```bash
python3 s5ii_os/tools/test_b15_video_nr_diff.py
```

Twelve tests cover mock labeling, independent sharpness/NR responses, monotonic
ordering, unchanged data, missing regions, changed base VAs, mixed settings,
CLI behavior, MMIO survey addresses, and caller-pointer resolution. Mock output
is explicitly marked `mock: true` and is not camera evidence.
