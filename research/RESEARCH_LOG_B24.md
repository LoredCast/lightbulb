# Research log — B24: what is safe to write

Continues [RESEARCH_LOG_B23.md](RESEARCH_LOG_B23.md). Date: 2026-12-03.
Source: the full memory dump, the source code, live reads, and one dump to the SD card.

**How sure is it?** `[PROVEN]` read in the code · `[INFERRED]` follows from it · `[UNKNOWN]` open.

## Main finding

Three patches write into the memory copy of `eep_fix`, the camera's fixed settings. The camera has code that saves this whole copy to permanent memory. `[PROVEN]`

| Patch | Address |
|---|---|
| `tdnr_bldof` | `0x1_0F88_1BD8`, 8 values |
| `raw_elf` | `0x1_0F88_3E56`, 20 values |
| `tdnr_wght` | `0x1_0F88_3E7E`, 15 values |

**These three patches are removed** from Studio, Lightbulb OS and `mode_lab.py`, and new writes there are blocked. `[PROVEN]` in the code.
So "all changes are volatile" did not hold for them. Whether a save ever happened with patched values is `[UNKNOWN]`. B21 saw a patched value return to stock after a power cycle.

## Memory copies that can be saved permanently

Load: `0x1_1CF4_3E50`. Save: `0x1_1CF4_3B40` (option in `w0`). `[PROVEN]`

| Memory | Size | Flash | Save option |
|---|---|---|---|
| `0x1_0F81_0000` (ow) | `0x20000` | `0x61A0000`, `0x61C0000` | 0, 1 |
| `0x1_0F85_0000` (adj) | `0x20000` | `0x61E0000` | 2 |
| `0x1_0F87_0000` (fix) | `0x20000` | `0x6200000` | 3 |
| `0x1_0F89_0000` | `0x200` | `0x6220000`, `0x6240000` | 4, 5 |
| `0x1_0F89_0400` | `0x3000` | `0x6260000`, `0x6280000` | 6, 7 |
| `0x1_0F89_6400` | `0x30000` | `0x62A0000` | 8 |
| `0x1_0F8C_6400` | `0x50000` | `0x62E0000` | 9 |

`0x1_0F83_0000` (ow_b) is a second copy that startup can copy over ow.
Treat `0x1_0F81_0000` to `0x1_0F91_63FF` as never-write.

## What saves eep_fix

- `0x1_1CF4_4630` saves adj and fix. `0x1_1CF4_46E0` saves fix only. `[PROVEN]`
- The everyday save `0x1_1CF4_4790` does not include fix. `[PROVEN]`
- `0x1_1CFA_BEB0` saves fix for operations 1 to 7, 16 and 18. Requests come from `sys_service2.c`, `revm_command_exe.c`, `evm_mente.c` and others. `[PROVEN]`
- `0x1_1D02_3C10` saves fix if byte `0x1_15D9_B12C` is set, or mode `0x1_15D9_B114` is 1. That it is the power-off path is `[INFERRED]`.
- `bat_main.c` (`0x1_1CE7_4E30`) saves fix. `[PROVEN]`
- Does entering Service Mode alone save fix? `[UNKNOWN]`

## Startup check

`0x1_1CF4_4030` checks markers in ow_b, ow, and the `0x1_0F89_xxxx` copies. It does not check fix. Other checks on fix are `[UNKNOWN]`.

## Studio and Lightbulb OS

Fixed on 2026-12-03, read in the code, not tested on a camera:

- New writes to `0x1_0F87_0000` to `0x1_0F8A_FFFF` are blocked.
- Patch data and the camera program are read back in full before they run.
- Backups are read twice and compared with known stock values.
- Restore reads every value back and keeps the backup until it matches.
- 704 patch values and all 829 recording-mode values match the memory dump. `[PROVEN]`

Still open:

- Studio carries on after three failed checks of known values.
- Old backups are not checked again. Restore may write their values into `0x1_0F87_0000` to `0x1_0F8A_FFFF`.
- Restore while Lightbulb OS runs does not refresh the cache, but deletes the backup of those cells.
- `b20_tdnr_floor_probe.py` still writes `0x1_0F88_3E7E`. `b19_tdnr_scale_test.py` says it does.
- The camera program accepts about 60 MB of addresses, including the code that saves settings, and stops halfway at a bad one.
- Restore skips blocked cells without saying so.
- Studio allows live variables no patch uses: `0x1_172B_0000` to `0x1_1788_0000`, `0x1_10C8_3000` to `0x1_10CA_0000`.

## RAW

- `0x1_1D06_3FB0` matches exactly `0x157`, `0x158`, `0x15D` and `0x160`.

## Not in the main dump

- The USB handlers (`0x1_1FCD_0000`, `0xB0000` bytes) are in `SVCWIN.BIN`, and ow, ow_b and adj are in `EEPOW.BIN`. An earlier version of this log wrongly called them missing. The handlers were not analysed here.
- `eep_fix` was only partly saved: `0x1_0F88_8000` to `0x1_0F88_EFFF`. It has now been read in full (below).

## Live read, 2026-12-03 21:19 (Service Mode, read command `0x75` only)

- The first command that failed was a timeout, 1280 bytes into `eep_fix`. The read stopped there. Cause `[UNKNOWN]`.
- The three patched areas hold the same values as Studio's backup. `[PROVEN]`
- Factory flags `0x1_0F86_8800` (8 words) are `0xFFFF`. Save switch `0x1_16CF_AA82`, mode `0x1_15D9_B114` and flag `0x1_15D9_B12C` are 0. `[PROVEN]`
- USB handler `0x1_1FCF_02D0` is stock. `[PROVEN]`

## Slow live read, 2026-12-03 21:24 to 21:46

- 8 ms per read, 1.5 s timeout. After each timeout: empty the queue, check known values in random order, read the whole 128-byte block again.
- All of `eep_fix` (128 KiB) and `0x1_0F89_0000` to `0x1_0F89_63FF` were read. 114 timeouts, all recovered: about 1 per 700 reads. `[PROVEN]`
- A 2 ms read without retries had stopped after 1280 bytes. `[PROVEN]` Replies carry no address, so a late reply can be taken for the next one. `[INFERRED]`
- The key values were the same as at 21:19. `[PROVEN]`
- The modes area `0x1_028C_F000` (12 KiB) was read too, 18 timeouts recovered. `[PROVEN]`

## Dump to the SD card, 2026-12-03 21:49

- Tool: `s5ii_os/dump_tool`. A 608-byte program in the cave copies one memory range to one file. It asks the processor first whether every page is normal memory.
- `0x1_0F81_0000`, `0x10_6400` bytes, took about 1 second. FNV-1a `85322092`. The cave and handler were stock afterwards. `[PROVEN]`
- Whether the file on the card is correct is `[UNKNOWN]`: not compared yet.
- One file per battery pull: the processor may keep the old handler instruction in its cache and ignore the next start. `[INFERRED]`

## The beeping camera, 2026-12-03

- Fast beeps and no start. It works normally again. Cause `[UNKNOWN]`.
- All 43 patched values in Studio's backup were original afterwards. A value set back to stock in Studio would look the same. `[PROVEN]`
