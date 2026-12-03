# Gate 0 audit — Normal-Mode control and residency

**Scope:** offline rootfs, kernel-module, and RTOS-dump evidence only. No camera,
USB, PTP, NAND, EEPROM, sensor, or firmware writes were performed.

## Verdict

The failed warm-switch RTOS hook is **not** a usable Normal-Mode path. A more
promising stock candidate exists on Core 3: the `ptpip` `/dev/exmem` mapping
path. It can open `/dev/exmem` with `O_RDWR` and map a physical address and
length supplied by a request. This is **candidate evidence, not Gate 0 proof**.
The exact request opcode, validation, address permissions, and a safe
Normal-Mode read-only probe are still required.

## Current blockers

- The only proven code-execution entry is the Service Mode `op 0x66` cave at
  `0x1_1FCF_0000`.
- The warm-switch `TSK4302` hook did not survive the normal switch: sites A/B
  returned to stock and the marker/log state was cleared.
- No Normal-Mode RAM-only hook, kernel-module load path, or user-space RTOS
  memory-write mechanism has been demonstrated.
- ISP/SEN MMIO access is separate from RTOS DRAM access. Mapping RTOS DRAM does
  not prove that Linux can safely access `0x1600_xxxx` / `0x1680_xxxx`.

## Candidate A — Core 3 `/dev/exmem` + `pvc_mmap`

### Direct binary evidence

From `archive/extracted/rfs2/ptpip`:

- At `0x4013c4`, one branch loads `w0 = 2` and calls
  `pvc_mem_open_no_sync`. `2` is `O_RDWR` on Linux.
- At `0x405e28..0x405e38`, the request handler calls
  `pvc_mmap(x0 = x28, x1 = x27, x2 = 3, x3 = 1, x4 = fd)`.
- The request fields are:
  - `+0x10`: request opcode (unnamed in the stripped binary);
  - `+0x18`: physical address (`x28`);
  - `+0x24`: mapping length (`x27`).
- At `0x405b34..0x405b44`, the handler calls
  `pvc_exmem_cache_flush_dcache(fd, buffer, size)`.

From `archive/extracted/rfs1/libpvc.so`:

- `pvc_mem_open_no_sync` (`0x10c0`) opens `/dev/exmem` with caller-supplied
  flags; the string is at `.rodata+0xd8`.
- `pvc_mmap` (`0x1058`) masks the physical address to a page boundary and uses
  the page-aligned PA as the mmap offset. The unaligned suffix is added back to
  the returned pointer.
- `pvc_exmem_cache_flush_dcache` (`0x1488`) issues
  `ioctl(fd, 0x7003, {address, size})`.
- `pvc_convaddr_be2nw` and `pvc_convaddr_nw2be` (`0x1048`, `0x1050`) are no-ops;
  the RTOS PA values are used directly, not translated.

The handler has special cases at request opcodes `0x0c`, `0x0d`, and `0x16`.
Those are **candidate memory-operation cases**, not named operations yet. Do not
infer a public arbitrary-write API without the opcode and validation rules.

### What this proves and does not prove

**Proven by the binaries:** a stock user-space mechanism exists for opening
`/dev/exmem` read/write and mapping a request-supplied PA/length.

**Still unknown:**

- the exact request opcode and whether it is reachable through normal PTP/HTTP;
- whether the address is range-checked and whether RTOS regions are permitted;
- whether the returned mapping is writable in the current mode;
- cache-coherence and ownership for ISP/PWCH buffers;
- whether a remote client can use this safely without additional session or
  privilege checks.

This is the highest-value Gate 0 lead because it avoids both NAND writes and a
new RTOS hook.

## Candidate B — documented Linux control plane (`psm` / `nwa`)

The documented settings path is:

```text
psm → 512-byte cmd=0x0002 {NetType, NetValue}
    → /tmp/unix_sockstream_nwa
    → nwa (Linux ICC 0xC001)
    → Core 2 RTOS ICC 0x8001
```

This is useful for stock settings and recording control, but it is **not** an
arbitrary RTOS-memory or ISP-register write path. It should remain the preferred
route for operations that already have stock setters.

## Other audited mechanisms

| Mechanism | Evidence | Gate 0 implication |
| :--- | :--- | :--- |
| `iefwcpuiccdrv.ko` | ICC channel read/write and `ioremap`/`ioremap_cache` | Transport for ICC, not a general RTOS-state write API |
| `iefwcpuicsmdrv.ko` | Shared-memory block allocation and mapping | Useful for shared buffers, not proof of arbitrary RTOS access |
| `usb_mem.ko` | Physically contiguous DMA allocation used by `usbd` | DMA-buffer allocator, not a memory-control API |
| `pvc_dfs_lock.ko` | Only `pvc_dfs_lock` / `pvc_dfs_unlock` mutex wrappers | Filesystem coordination only; no RTOS memory access |
| `picm` | Uses `pvc_mem_open` + `pvc_mmap` | Additional PA-mapping consumer; exact permissions still unknown |
| `ptpip` | Uses `pvc_mem_open_no_sync` with `O_RDWR` and `pvc_mmap` | Strongest current candidate |
| `psm` / `nwa` | 512-byte settings command path | Stock control only, not arbitrary writes |
| `cam.fcgi` | FastCGI bridge to `psm` and `/dev/exmem` | Possible stock HTTP route, not yet a proven memory API |

## Kernel-module and signing evidence

All extracted proprietary modules report:

```text
vermagic 4.19.124 SMP mod_unload modversions aarch64
```

`archive/extracted/rfs1/modules.dep` also lists `iefw_cpu_gctestdrv.ko`, but that
module was not extracted and is unassessed. No kernel `config`,
`CONFIG_MODULE_SIG_FORCE`, `modsign`, `lockdown`, or vermagic-policy evidence was
found. Therefore:

- do **not** assume a kernel module can be loaded;
- do **not** assume module signing is required or absent;
- prefer the existing `ptpip` user-space mechanism before writing a module.

## Warm-switch and boot reload evidence

The static boot evidence is limited:

- `loader1` skips app-manifest staging on the warm-resume branch.
- Whether the RTOS app region is reloaded on that branch is **unknown** in the
  available dumps; the reloader/decompressor is outside the dumped ranges.
- DRAM survives a normal power switch, but a battery pull clears it.
- The live warm-switch probe returned both `TSK4302` sites to stock and cleared
  the marker/log state.

Consequently, the warm hook cannot be used as a Gate 0 route. The evidence does
not justify a NAND or boot-chain change.

## Ranked validation sequence

1. **Finish the `ptpip` opcode map.** Identify which request opcode reaches the
   PA+length mapping branch and what session/range validation precedes it.
2. **Normal-Mode read-only probe.** Through the documented stock interface, map
   a small known read-only page such as the RTOS model header at PA
   `0x4_0F93_6000` and compare it with the dump. This proves address semantics
   without any write.
3. **Prove permissions and cache behavior.** Confirm whether the mapping is
   writable, and verify the `0x7003` flush contract on a benign scratch PA.
4. **Only then consider a volatile scratch write.** It must be explicitly
   restorable, and outside ISP/PWCH/sensor regions.
5. **If the `ptpip` route fails,** retain `psm`/`nwa` for stock settings and
   investigate the undocumented `iefw_cpu_gctestdrv.ko` module and rootfs
   configuration rather than escalating to NAND or a new RTOS hook.

## Safety

- No writes were performed in this audit.
- `O_RDWR` does not make every PA safe to write. The exact mapping and ownership
  contract must be demonstrated before any volatile modification.
- Do not write `SEN`, `SRO`, `P2M`, `PWCH`, `TDNR`, `R2Y`, or other ISP registers
  from Linux without a separate, verified MMIO and VD-boundary contract.
- Do not write a Linux-mounted filesystem concurrently with `/usr/pvc/bin/dfs`;
  use DFS or proper unmount/lock coordination.
