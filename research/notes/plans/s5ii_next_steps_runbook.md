# S5 II Next-Steps Runbook

**Baseline:** DC-S5 II (`MC8223`), stock firmware 3.7  
**State:** Through Step 15 plus the new `SensorCtrl` dumps  
**Mode:** Strictly read-only until an arbitrary high-DRAM write has been proven

This runbook continues from [`s5ii_firmware_research.md`](../../../docs/s5ii_firmware_research.md) and the dual-track plan in [`s5ii_dual_track_plan.md`](s5ii_dual_track_plan.md).

---

## Step 0 — Prepare the workspace

```bash
cd .
source venv/bin/activate
chmod +x s5ii_disasm.sh
python3 -m py_compile s5ii_usb_check.py
```

Confirm the service-mode camera is present:

```bash
lsusb -d 04da:2370
```

Expected: a line containing `04da:2370`.

Confirm service-mode reads still work:

```bash
sudo python3 s5ii_usb_check.py --peek48 0x10f926000 64
```

Expected first bytes: `a0 00 38 d5 00 04 40 92 ...`.

If the camera is absent or the read fails, power off, pull the battery for about five seconds, then boot holding **PLAYBACK + AF ON**.

---

## Step 1 — Validate `op 0x48` against known data

Dump the known 26,388-byte DTB again with the fast read path:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x101290000 0x6714 /tmp/s5ii_dtb_check.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
```

Compare it with the earlier accepted dump:

```bash
cmp /tmp/s5ii_dtb_check.bin s5ii_dtb.bin
sha256sum /tmp/s5ii_dtb_check.bin s5ii_dtb.bin
```

**Continue only if `cmp` produces no output and both hashes match.**

---

## Step 2 — Complete the current sensor/HAL acquisition

### 2.1 Extended `SensorCtrl` region

The existing 16 KiB dump covers the start of `SensorCtrl`. Capture 64 KiB so complete functions and nearby tables are included:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x11d4f2000 0x10000 s5ii_senctrl_64k.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
```

### 2.2 `ce_imgpipe_sen` configuration and RAW-buffer path

This covers `ce_imgpipe_sen_set_config`, `ce_imgpipe_sen_update_addr`, and the lower `SEN` functions before `SEN_VD`:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x11d4aec00 0x9e70 s5ii_sen_config.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
```

### 2.3 Complete `IM_PRO` sensor/sensor-readout HAL

This covers the `IM_PRO_SEN*`, `PWCH`, `LDIV`, and `SRO` register-helper implementations:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x11daa79c0 0x192f0 s5ii_impro_hal.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
```

If any dump stops, resume from the printed offset with the same command plus:

```bash
--start OFFSET
```

`--start` must remain 4-byte aligned for `--dump48`.

---

## Step 3 — Disassemble the acquired code

Create readable disassembly files:

```bash
./s5ii_disasm.sh s5ii_senctrl_64k.bin 0x11d4f2000
./s5ii_disasm.sh s5ii_sen_config.bin 0x11d4aec00
./s5ii_disasm.sh s5ii_impro_hal.bin  0x11daa79c0

./s5ii_disasm.sh s5ii_mem_ops_4k.bin 0x1fcee0b0
```

The `op 0x48` handler begins at `0x1FCE_E580`; its read/write branches are already visible in `s5ii_mem_ops_4k.dis`.

---

## Step 4 — Analyze the sensor-control path

Find calls from `SensorCtrl` into the sensor/readout HAL:

```bash
grep -nE '\b(bl|b)\s+0x11daa' s5ii_senctrl_64k.dis | head -120
```

Find the callback sites already identified:

```bash
grep -nE '0x11d4f2cc0|0x11d4f2e20|0x11d4f2ed0' \
  s5ii_senctrl_64k.dis s5ii_sen_config.dis
```

Find hardware stores and register-building constants in the HAL:

```bash
grep -nE '\b(str|strh|strb)\b' s5ii_impro_hal.dis | head -160
grep -nE '\b(mov|movz|movk)\b.*#0x' s5ii_impro_hal.dis | head -200
```

For the first RAW/XPAN worksheet, record:

- Sensor input type and bit-width selection
- VD/HD timing values
- `LDIV` strip count, width, offset, and vertical pixel count
- `PWCH` destination address construction
- `BS` packed bit-depth format
- Which `IM_PRO` helper writes each hardware register
- Whether vertical crop is applied by `SEN`, `SRO`, or both

**Do not modify registers at this stage.** The output is an annotated readout/crop model.

---

## Step 5 — Finish the shared write-capable opcode audit

Dump the master dispatcher around `0x1FCF2230`:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x11fcf2000 0x4000 s5ii_master_dispatch_16k.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
```

Dump the asynchronous command dispatcher around `0x1D086120`:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x11d086000 0x3000 s5ii_async_dispatch_12k.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
```

Disassemble both:

```bash
./s5ii_disasm.sh s5ii_master_dispatch_16k.bin 0x11fcf2000
./s5ii_disasm.sh s5ii_async_dispatch_12k.bin 0x11d086000
```

Audit every handler for stores whose destination or source derives from request operands:

```bash
grep -nE '\b(str|strh|strb)\b' \
  s5ii_mem_ops_4k.dis \
  s5ii_master_dispatch_16k.dis \
  s5ii_async_dispatch_12k.dis
```

For each candidate, record:

```text
opcode
handler address
address width (32/64-bit)
write size (8/16/32/64-bit)
value source operands
address source operands
write-enable/global guard
reply opcode
```

### Known `op 0x48` result

`op 0x48` supports writes, but in 64-bit modes the write value overlaps the upper address bytes. It is therefore not a general arbitrary high-DRAM writer. Do not perform a camera write experiment based on it.

### Confirmed `op 0x76` high-DRAM write

The opcode table maps **`op 0x76`** to handler **`0x1FCE_E3B0`**. The handler builds a 32-bit index from `tx[4:8]`, a 16-bit value from `tx[8:10]`, and executes:

```text
PA = 0x4_0000_0000 + 2 * index
strh value, [PA]
```

This is the write companion to `op 0x75` and can reach the same LPDDR4 as the RTOS. It does not perform instruction-cache maintenance, so it is currently suitable only for data/table experiments, not executing newly written code.

Use the separately gated probe:

```bash
python3 s5ii_poke76.py --read-index 0x07c93000

# Optional read-only dry run only; this does not issue op 0x76.
sudo python3 s5ii_poke76.py \
  --same-value-va 0x101290000
```

**Safety warning:** every `--execute` invocation is an experimental hardware write. A same-value write is lower risk than an arbitrary write, but it is not guaranteed safe. Do not treat it as a required or zero-risk test. A verified disposable scratch region is preferable to writing active DTB data. Do not run arbitrary-value writes until the scratch mapping, read-back, and restoration plan have been documented and accepted.

### Decision gate

- **`op 0x76` same-value test passes:** proceed to a scratch write/read-back/restore test.
- **Same-value test fails or disconnects:** stop and audit the reply/state assumptions before any further write.

---

## Step 6 — Controlled scratch-write experiment

Requirements before executing this step:

1. A verified unused/scratch destination.
2. Current bytes saved.
3. Repeated read-back through a different read path.
4. A known restoration value.
5. Camera on external power or a full battery.
6. Explicit acceptance that the first write is experimental and may hang the camera, requiring battery removal.

This test uses volatile memory, away from model identity and live recording structures.

For the candidate `rootfs2` tail at VA `0x1_028CF000` / index `0x01467800`, live reads returned uniform `0xFFFF`. This is consistent with erased flash padding, but it is not proof that the page is unused. Verify the SquashFS end transition and a larger padding area first. If proceeding, restore **`0xFFFF`**, never zero.

After a write/read-back/restore cycle succeeds repeatedly, proceed to a one-shot AArch64 payload. Remember that `op 0x76` writes only 16 bits and does not invalidate the instruction cache. Stop before any persistent boot modification.

---

## Step 7 — S5 IIX backend trace

### 7.1 Locate the sparse rootfs image

First check whether the previously reconstructed sparse image is still available:

```bash
find "$HOME" /tmp /shared -type f -name 'rootfs2*.sqsh' -print 2>/dev/null
```

Confirm the target files and sizes:

```bash
grep -E '/(psm|picm)$' s5ii_rootfs2_files.txt
```

If the sparse image exists, set its path and extract only the two binaries:

```bash
ROOTFS2=/path/to/rootfs2.sqsh
rm -rf /tmp/rfs2-menu
unsquashfs -d /tmp/rfs2-menu "$ROOTFS2" \
  usr/pvc/bin/psm usr/pvc/bin/picm

file /tmp/rfs2-menu/usr/pvc/bin/psm
file /tmp/rfs2-menu/usr/pvc/bin/picm
```

If it no longer exists, rebuild the sparse image using the existing SquashFS metadata workflow. Do not sequentially dump the entire 18 MiB rootfs.

### 7.2 Search the menu/backend path

```bash
strings -a -t x /tmp/rfs2-menu/usr/pvc/bin/psm \
  | grep -Ei 'MC8223|allmenu|menuxml|videoquality|videoformat|prores|all.?i|bitrate' \
  > /tmp/psm_menu_strings.txt

strings -a -t x /tmp/rfs2-menu/usr/pvc/bin/picm \
  | grep -Ei 'MC8223|allmenu|menuxml|videoquality|videoformat|prores|all.?i|bitrate' \
  > /tmp/picm_menu_strings.txt

sed -n '1,160p' /tmp/psm_menu_strings.txt
sed -n '1,160p' /tmp/picm_menu_strings.txt
```

### 7.3 Produce the X-only menu list

```bash
python3 - <<'PY'
import xml.etree.ElementTree as ET
from pathlib import Path

def items(path):
    root = ET.parse(path).getroot()
    return {
        (e.get("cmd_type", ""), e.get("cmd_value", ""), e.get("id", ""))
        for e in root.iter("item")
    }

x = items("MC8223X_allmenu.xml")
m = items("MC8223_allmenu.xml")
extra = sorted(x - m)

with Path("s5ii_x_only_menu_items.tsv").open("w") as f:
    f.write("cmd_type\tcmd_value\tid\n")
    for row in extra:
        f.write("\t".join(row) + "\n")

print(f"X-only item variants: {len(extra)}")
PY

grep -Ei 'prores|all.?i|bitrate|mbps|videoquality|videoformat' \
  s5ii_x_only_menu_items.tsv | sed -n '1,200p'
```

Use this list to choose the two initial traces:

1. One X-only ALL-I mode.
2. One ProRes 422 mode.

The next evidence required is the matching RTOS quality ID, validator, and encoder setup—not merely an XML entry.

---

## Step 8 — Runtime/Lantern preparation

Dump the key-input task neighborhood:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x11d529000 0x4000 s5ii_key_16k.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8

./s5ii_disasm.sh s5ii_key_16k.bin 0x11d529000
```

Use calls from `s5ii_app_start_8k.bin` and the 308 OSAL task records to identify:

- Key event queue and press/release records
- Display/OSD task ownership
- SD/DFS read and write entry points
- Task creation and cache-maintenance helpers

Hooks are volatile as of now. The Lantern path remains blocked on the Step 5 write gate.

---

## Step 9 — Record the results

Append a new research step with:

- Commands and completion status
- Dump sizes, rates, hashes, and retry counts
- New function/table names and addresses
- RAW/XPAN register model
- Write-opcode audit table
- S5 IIX quality/backend findings
- Explicit negative results

Update milestone status in [`s5ii_dual_track_plan.md`](s5ii_dual_track_plan.md).

---

## Stop Conditions

Stop immediately if:

- The known-DTB comparison fails.
- A dump crosses into an unexpected unmapped region.
- The camera disconnects or stops answering.
- A proposed write target is not independently verified as safe scratch memory.
- A feature trace reaches only XML/UI code with no encoder backend.

Recovery: power off, remove the card if one was involved, pull the battery for about five seconds, and boot stock before retrying.

Current work remains read-only.
