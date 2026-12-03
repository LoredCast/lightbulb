# s5ii_lantern — core toolkit

Firmware reverse-engineering, live Service Mode tooling, the Lightbulb kernel,
and the stage reports for the Panasonic DC-S5M2 (`MC8223`, FW 3.7).

**Current stage:** B24 — Lightbulb OS v1.4 (22 volatile patches, 28 extra recording modes,
safety hardening). Native internal RAW is **not achieved**; no `aprn`/`aprh` clip exists.

Start with the repository-level [`../README.md`](../README.md) for current status
and [`../research/README.md`](../research/README.md) for the B1–B24 research logs.

---

## Layout

| Path | Contents |
| :--- | :--- |
| `kernel/` | Lightbulb kernel: broker, display, input, scanner, instruments, patches (`kern_patches.c`), recording modes (`kern_modes.c`) |
| `modules/` | Loadable modules: Doom, inspector, settings, workbench, scanner |
| `include/` | Kernel/module headers and service table |
| `runtime/` | AArch64 `crt0` and `lantern_libc` |
| `shell/` | Home UI |
| `loader/` | 512-byte stage-1 loader payload |
| `host_test/` | Host-side kernel and scanner tests |
| `patches/` | Volatile ProRes RAW / gate / PWCH payload sources |
| `tools/` | Build, live USB/PTP, verifier, and instrument scripts |
| `docs/` | 52 stage reports grouped by topic; index in [`docs/README.md`](docs/README.md) |
| `build/` | Compiler output (generated) |
| `evidence/` | Live dump evidence, grouped by date |
| `runs/` | Doom runtime run records |
| `Makefile` | Kernel, host test, audit, patch, and S5RAW targets |

Generated caches and empty run scaffolding are not tracked. Build with:

```bash
make -C s5ii_os            # kernel + host test + audit
make -C s5ii_os scan-test  # scanner host test
make -C s5ii_os s5raw-test # S5RAW writer test
```

The Makefile now reaches the Doom tree at `../doom/s5ii_doom`,
`../doom/generic/doomgeneric`, and `../doom/freedoom1.wad`.

---

## Key documents

- [`docs/status/B12_T1A_LIVE_LOG.md`](docs/status/B12_T1A_LIVE_LOG.md) — last
  live 5.7K RAW attempt and the fallback result.
- [`docs/status/PRORES_RAW_PATCH_STATUS.md`](docs/status/PRORES_RAW_PATCH_STATUS.md)
  — seven-word patch status, corrected by B12.
- [`docs/status/FINAL_VERDICT_2026-11-28.md`](docs/status/FINAL_VERDICT_2026-11-28.md)
  — RAW / SSD / boot-hook verdict.
- [`docs/raw/INTERNAL_RAW_SD_BUILD_PLAN.md`](docs/raw/INTERNAL_RAW_SD_BUILD_PLAN.md)
  — independent RAW recorder plan and safety constraints.
- [`docs/raw/XPAN_RAW_FINAL_REPORT.md`](docs/raw/XPAN_RAW_FINAL_REPORT.md)
  — PWCH/P2M/LDIV map and RAW tap analysis.
- [`docs/raw/B15_LIVE_MEASUREMENT_TOOLS.md`](docs/raw/B15_LIVE_MEASUREMENT_TOOLS.md)
  — read-only NR/sharpness differential and MMIO survey tools.
- [`docs/raw/B15_OFFLINE_TRACE.md`](docs/raw/B15_OFFLINE_TRACE.md)
  — R2Y caller trace and CNR/IPU evidence limits.
- [`docs/boot/GATE0_NORMAL_MODE_AUDIT.md`](docs/boot/GATE0_NORMAL_MODE_AUDIT.md)
  — Normal-Mode residency audit and the `/dev/exmem` candidate.
- [`../docs/KEY_ADDRESSES.md`](../docs/KEY_ADDRESSES.md) — confirmed addresses.
- [`../research/RESEARCH_LOG.md`](../research/RESEARCH_LOG.md) — B1–B15 history (and [`RESEARCH_LOG_B23.md`](../research/RESEARCH_LOG_B23.md), [`RESEARCH_LOG_B24.md`](../research/RESEARCH_LOG_B24.md) for recording modes and safety).

---

## Safety

Live experiments change only DRAM and the code cave. A battery pull is the recovery.
**Never write to `0x1_0F81_0000` to `0x1_0F91_63FF`:** the camera can save these copies
of its settings permanently. See [research log B24](../research/RESEARCH_LOG_B24.md). The B13 card is preserved read-only.
