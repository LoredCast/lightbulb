# Stage A — TSK4302 heartbeat probe

**Purpose:** prove that a tiny read-only sampler can run in the periodic
TSK4302 input context while the stock camera starts and stops a recording.

This does **not** touch sensor, P2M, PWCH, NAND, EEPROM, or persistent storage.
It writes only a volatile code cave and a RAM counter. A battery pull restores
stock.

---

## Instrument

| Item | Value |
|---|---|
| Opcode entry | `0x1_1FCF02D0` (`mov x4,x0`) |
| Payload cave | `0x1_1FCF0000` (708 bytes) |
| Hook site | `0x1_1D0A_BA10` (stock `BL 0x1_1D0A_ACC0` = `0x97FFFCAC`) |
| Hook trampoline | `0x1_1FCF0270` (16 bytes) |
| Counter | cached alias `0x1_1FCF0200`, read via uncached `0x4_1FCF0200` |
| Success marker | `0x4_1FCF02C0` = `0xC0DE5A5A` |
| Handler stock word | `0xAA0003E4` |

The hook increments the uncached counter and tail-branches to the original
`0x1_1D0A_ACC0`, so TSK4302 input handling continues normally. It does not save
or restore a stack frame; it uses only caller-saved registers.

Payload SHA-256:
`2c78937e69fd110f47eac3fa7ebc593f233bba7d8cd35deb786232683bfa001f`

---

## Run

From `.`:

```sh
python3 camera_probe_stage_a/stage_a_probe.py --execute
```

The script refuses if the op-0x66 handler, TSK4302 site, or cave is not in the
expected stock/zero state. It writes a backup to `stage_a_backup.json`.

Expected success:

```text
marker = 0xC0DE5A5A
handler = 0xAA0003E4
site = 0x94B11218
counter = 0
```

Then:

1. Start a short stock recording.
2. While recording, press **DISP** once (a harmless input event).
3. Stop recording.
4. Read the counter:

```sh
python3 camera_probe_stage_a/stage_a_probe.py --check
```

Pass: counter is **at least 3** (REC, DISP, stop), proving the hook ran after
recording started. If the counter is only 1 or 2, the hook did not survive the
recording transition.

After the test, **power-cycle the camera**. There is no in-place uninstall.

## Stop conditions

- Any refusal about stock handler/site/cave: do not force; power-cycle.
- USB timeout during install: do not retry blindly; power-cycle and inspect.
- Camera input stops working: battery pull.
- Any unexpected camera state: battery pull and report; do not run again.

No camera recording mode is promoted by this test.
