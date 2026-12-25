# Whole-RAM-to-SD Dumpers (DC-S5 II FW 3.7, DC-S5 IIX FW 2.7 & DC-S9 FW 2.1)

Standalone RAM-to-SD snapshot tools. They gather RTOS memory images of the
**Panasonic LUMIX DC-S5 II (FW 3.7)**, **DC-S5 IIX (FW 2.7)** and **DC-S9 (FW 2.1)**
for research and for porting Lightbulb. Lightbulb Studio runs all three from its
Dev tab. The command line tool `ram_dump.py` covers the S5 IIX and the S9.

These dumpers have only been tested against simulated cameras so far.

## Safety guarantees

- **Zero flash / EEPROM writes.** Every change is strictly volatile in RAM and
  restored automatically when the dump finishes (or cleared completely by a
  battery pull).
- **Hardware MMU page gating.** Before touching any 4 KiB page, the on-camera
  payload executes `AT S1E1R` and inspects `PAR_EL1`. Unmapped pages and
  device/MMIO pages are never read; completely unmapped 4 MiB chunks are skipped
  automatically and individual mixed hole pages are zero-filled.
- **Strict model, firmware, and anchor checks.** The host tool verifies camera
  identity, firmware version, and stock instruction anchors before writing a
  single byte, and enforces a hard address write whitelist.
- **Dry-run by default.** Nothing is written to the camera unless `--execute`
  is explicitly passed.
- **Compatible output.** Writes `RTDMP00.BIN` (rotating at 1 GiB for FAT32
  compatibility) plus `RTDMP.TXT` with per-chunk FNV-1a checksums, ready for
  `s5ii_os/tools/instruments/rtdump_assemble.py` and Lightbulb Studio's RTOS
  dump importer.

## Build and test

```bash
make -C s5ii_os dump-payloads   # builds & audits AArch64 payloads (0 FP/NEON, 0 LSE)
make -C s5ii_os dump-test       # runs C core tests, rtdump_assemble check, and mock camera tests
```

## Profiles

| Profile | VA Range | Scan Size | Notes |
|---|---|---:|---|
| `smoke` | `0x10F926000 .. 0x10FD26000` | 4 MiB | Fast 1-chunk test before a full dump |
| `rtos` *(default)* | `0x10F800000 .. 0x121000000` | 280 MiB | Full RTOS, settings mirror, BSS/heap, camera app, postboot, and GUI window |
| `full` | `0x100000000 .. 0x140000000` | 1 GiB | Full lower DRAM scan (auto-skips empty 4 MiB holes) |
| `full-4g` | `0x100000000 .. 0x200000000` | 4 GiB | Entire `0x1_` VA window scan (auto-skips empty 4 MiB holes, 1 GiB segment split) |
| `custom` | `--start 0x... --size 0x...` | custom | Any 4 KiB-aligned window in `0x1_0000_0000..0x1_FFFF_FFFF` |

## Usage — DC-S5 IIX (Firmware 2.7)

Studio 2.6.0.32 could stop at the first SD write with `0xa407` and zero
completed bytes. The affected build called the file reader on the empty
output. Increasing USB delays cannot resolve this error. Update Studio or
rebuild the command-line tool’s binary before retrying. Move old dump files
off the card, run Smoke and verify the 4 MiB output and manifest before
starting RTOS. Keep the card connected until the camera finishes writing.

1. Insert a formatted SD card in Slot 1 with at least 512 MiB free (or more for
   `full` / `full-4g`).
2. Boot the S5 IIX into Temporary Service Mode (`04DA:2370`) and connect USB.
3. Run a dry run first, then execute:

```bash
python3 s5ii_os/dump_tool/ram_dump.py s5iix --profile smoke --execute
python3 s5ii_os/dump_tool/ram_dump.py s5iix --profile rtos --execute
```

4. Reassemble and verify checksums from the SD card root:

```bash
python3 s5ii_os/dump_tool/ram_dump.py verify /run/media/me/LUMIX /tmp/s5iix_rtdump --allow-mismatch
```

*(Note: live heap/BSS pages can change between FNV calculation and DMA on S5 IIX;
`--allow-mismatch` annotates dynamic chunks while keeping all code/RODATA verified.)*

## Usage — DC-S9 (Firmware 2.1)

1. Insert a formatted SD card with at least 512 MiB free.
2. Boot the S9 into Temporary Service Mode (`04DA:2370`) and connect USB.
3. Enable the volatile RAM-only serial console selector (word `0x9340 = 1`;
   both saved EEPROM banks are verified untouched):

```bash
python3 s5ii_os/dump_tool/ram_dump.py s9 enable-console --execute
```

4. Keep the camera powered **ON**, unplug and reconnect the USB cable. The
   camera will enumerate as a USB CDC serial port (`/dev/ttyACM*` on Linux,
   `/dev/cu.usbmodem*` on macOS, or `COMx` on Windows).
5. Run the dump (`ram_dump.py` immediately restores RAM word `0x9340 = 0`,
   verifies stock FW 2.1 anchors, backs up touched scratch RAM, runs the dump,
   and restores scratch RAM + callback pointer afterwards):

```bash
python3 s5ii_os/dump_tool/ram_dump.py s9 dump --profile smoke --execute
python3 s5ii_os/dump_tool/ram_dump.py s9 dump --profile rtos --execute
```

6. Reassemble and verify checksums from the SD card root:

```bash
python3 s5ii_os/dump_tool/ram_dump.py verify /run/media/me/LUMIX /tmp/s9_rtdump
```

*(On DC-S9, every block is staged into a dedicated DMA copy buffer before FNV-1a
hashing and SD write, so every chunk's FNV-1a matches the saved bytes exactly.)*

## Files

- `ram_dump_core.{h,c}` — shared freestanding whole-RAM dumper core (`AT S1E1R`
  gating, FNV-1a, segment rotation, `RTDMP.TXT` manifest writer)
- `s5ii_ram_dump_entry.S`, `s5ii_ram_dump_backend.c` — DC-S5 II FW 3.7 payload
  (`0x1_1FC1_6400`, DFS backend), used by Studio
- `s5iix_ram_dump_entry.S`, `s5iix_ram_dump_backend.c`, `s5iix_ram_dump.ld` —
  DC-S5 IIX FW 2.7 payload (`0x1_1FC1_6400`, DFS backend)
- `s9_ram_dump_entry.S`, `s9_ram_dump_backend.c`, `s9_ram_dump.ld` —
  DC-S9 FW 2.1 payload (`0x1_1E5A_A400`, staged DMA file backend)
- `ram_dump.py` — unified host CLI for S5 IIX and S9
- `audit_dump_payloads.py` — static AArch64 binary audit (`0 FP/NEON`, `0 LSE`,
  `0 undef`, size & entry checks)
- `gen_studio_payloads.py` — writes all payloads into
  `studio/src/core/ram_dump_payloads.h`
- `test_ram_dump_core.c`, `test_ram_dump.py` — host unit and mock-camera tests
