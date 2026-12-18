# S5 II RTOS Code/Data Dump — Instrument

**Status:** built, host-tested; no live dump yet  
**Date:** 2026-11-28  
**Scope:** read-only dump of the documented RTOS code/data ranges to SD.
No camera memory writes.

## Ranges

| Range | Start | End | Size |
|---|---|---|---:|
| `program` | `0x1_0F92_6000` | `0x1_1464_E280` | 77.16 MiB |
| `bss` | `0x1_1464_E280` | `0x1_17D3_47F0` | 54.90 MiB |
| `heap` | `0x1_17D3_4800` | `0x1_1BF9_0500` | 66.36 MiB |
| `app` | `0x1_1CA3_9000` | `0x1_1FCD_0000` | 50.59 MiB |
| **Total** | | | **249.01 MiB** |

These are the mapped RTOS code/data/BSS/heap/app ranges from
[`S5II_MEMORY_MAP.md`](../../../docs/S5II_MEMORY_MAP.md). The 4–8 GiB media ring is
deliberately excluded.

## GUI resources on the camera

For the S5 II on FW 3.7, open **Tools → Workbench → Flow → GUI Resource Dump** and press **SET**. Leave at least 18 MiB free on the card. Do this while idle with SSD recording disarmed. The menu action needs no recipe or USB connection. If automating a capture, use the single recipe line `guidump` instead.

The separate GUI dump starts at the end of `app` and covers `0x11FCD0000` up to but excluding `0x120E00000`. It reads 18,022,400 bytes in five chunks. The first capture produces these files in `DATA` (or the card root if the camera cannot open that directory).

- `GUIDMP00.BIN` contains the data. A continuous run uses one file.
- `GUIDMP.TXT` lists the address, length, segment, offset, FNV-1a checksum and unreadable page count for each chunk.
- `GUIDUMP.STATE` tracks progress. A finished run has `complete=1`.

Press **Q** during capture to pause after the current chunk. Press **SET** again on the same row to resume. Keep all segments together, including `GUIDMP01.BIN` and any later continuations. A new capture after completion uses the next free set, starting with `GUI01.TXT`, `GUI01.STATE` and `GUI01_00.BIN`. The regular RTOS files and checkpoint stay in place.

Each 4 KiB page is checked before copying. Unmapped or device pages are filled with zeros to preserve offsets. A warning shows the number skipped. An entirely unreadable range is rejected before opening files. A clean capture should have `holes=0` on all five lines.

Run the verifier from the project root, choosing the manifest shown on the camera.

```bash
python3 s5ii_os/tools/instruments/rtdump_assemble.py /media/card/LUMIX/DATA /tmp/gui --manifest GUIDMP.TXT
```

The verifier checks continuity, the completion summary and checksums. In `/tmp/gui.bin`, file offset zero is `0x11FCD0000`. Subtract this base from a resource pointer to locate its bytes. The JSON map reports skipped pages by chunk. See [Recording menu research](../status/MODE_MENU_DISPLAY.md) for the pointer table.

## On-camera format

- The writer streams 4 MiB chunks into `\DATA\RTDMP00.BIN` and creates further numbered segments on resume.
- Manifest: `\DATA\RTDMP.TXT`
- Each manifest line:
  `file=... start=0x... len=0x... range=... fnv=0x...`
- The kernel computes FNV-1a over every chunk.
- No camera memory writes; only SD files.

## Host reassembly

[`tools/instruments/rtdump_assemble.py`](../../tools/instruments/rtdump_assemble.py)
verifies every chunk length and FNV-1a, concatenates the image, and writes a
range map:

```bash
python3 s5ii_os/tools/instruments/rtdump_assemble.py \
    /media/card/LUMIX/DATA /tmp/s5ii_rtdump
```

Outputs:

- `s5ii_rtdump.bin` — 249.01 MiB raw image
- `s5ii_rtdump_ranges.json` — chunk → range/start/len map

## Instrument

- `kernel/kern_scan.c`: `kern_dump_run` / `kern_dump_run_limited`
- Recipe verb: `rtdump` / `rtdump smoke` / `rtdump <chunks>`
- Host aliases: `rigctl run rt-dump`, `rigctl run rt-dump-smoke`
- `rtdump smoke` stops after 4 chunks (16 MiB) for a live streaming test
- No Home module changes; v0.4 module registry/HIL stays intact.

## Verification

- `BULB.TXT`: **420,448 B**, SHA-256
  `4a377b4e45e2fb30fa4a662df953fba420ba4aca64547a4b0b0008600306896a`
  (includes `rtdump smoke` / 4-chunk limit)
- Layout audit: 0 undefined symbols, 0 FP/NEON, 0 LSE
- `make -C s5ii_os audit test hil`: **13/13 HIL gates pass**
- `rigctl run rt-dump --mock`: passes
- Host reassembly test with synthetic chunks: pass
- Standalone `DOOM.TXT`: unchanged

## Safety and caveats

- Read-only camera memory; SD-only writes.
- The heap/BSS dump may contain sensitive runtime data (keys, serials,
  telemetry). Treat the image as sensitive.
- 249 MB write time depends on DFS/SD speed; allow a long recipe timeout.
- A crash mid-dump leaves partial chunk files and no final manifest. The chunk
  order and the known range table allow manual reconstruction if needed.
- The camera may thermal or the USB link may wedge; battery pull is the
  recovery.

## Live-run prerequisites

- Copy the new `BULB.TXT` to SD.
- Boot Service Mode (`04DA:2370`).
- Run `rigctl run rt-dump --execute --timeout 600`.
- Pull the SD and reassemble.

## Live attempt (2026-11-28) — no dump

The dump build was copied to SD (`411,792 B`,
`224d1abe…2dc2`). `rig.py boot --execute` armed the handler (25.8 s) and
triggered it; the trigger RX timed out and the USB link wedged. `rig.py status`
timed out before and after a host `dev.reset()`; no recipe was sent and **no
RTDMP chunks were written**. The camera was power-cycled; the card was checked
and restored to the live-verified v0.4 build (`407,520 B`,
`54b09833…f349`).

The dump instrument remains built and host-tested; the live run needs a more
stable boot/recipe sequence.

## Full dump result (2026-11-28)

The retry succeeded with the pre-write FNV build:

- Build `420,496 B`, SHA `c6a7988a…b271`.
- 64 chunks, **261,100,784 B**, `dump_errors=0`, clean `CLEAN_EXIT`.
- Image `rtdump.bin`, SHA
  `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`.
- 22/64 chunks had dynamic FNV mismatches; `rtdump_assemble.py
  --allow-mismatch` annotates them. Fresh 4 KiB samples matched the SD data.
- Search found a **179-pair `NetValue / 0x8000|NetValue` whitelist cluster** at
  VA `0x1_1E757050`; 45/86 S5 IIX NetValues and 18/38 MOV NetValues are present.
  The gate is not a simple absent table; offline xref/disassembly is next.
- No `0x06000013` aligned literal; the raw hits are unaligned false positives.
- Evidence: [`evidence/rtdump_full_2026-11-28.md`](../../../research/evidence/rtdump_full_2026-11-28.md).
