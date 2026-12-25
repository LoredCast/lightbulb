# s5ii_lantern docs — stage reports and analyses

Reports are grouped by topic, not by date. The **current state** is in
[`status/`](status/); the other folders hold the supporting evidence and the
earlier stage work. Handoff packages with verifiers live in
`../../astra_handoffs/`.

For the short version, read the repository `../../README.md`,
[`../../docs/RESEARCH_LOG.md`](../../research/RESEARCH_LOG.md), and
[`../../docs/KEY_ADDRESSES.md`](../../docs/KEY_ADDRESSES.md).

---

## status — current summaries

| File | Purpose |
| :--- | :--- |
| `B12_T1A_LIVE_LOG.md` | Live exposure-only 5.7K RAW attempt, applied words, fallback result |
| `CONSOLIDATED_FINDINGS_2026-11-28.md` | Consolidated findings before the B12 live run |
| `FINAL_VERDICT_2026-11-28.md` | RAW / SSD / boot-hook verdict |
| `PRORES_RAW_PATCH_STATUS.md` | Seven-word patch status, with the B12 correction |
| `RECOVERY.md` | Recovery, and restoration conditions |
| `VOLATILITY.md` | What is volatile as of now, and what a battery pull clears |
| `NEW_LEADS_2026-11-28.md` | Open leads from 2026-11-28 |
| `LONG_RESEARCH_TRACKS.md` | SSD, boot hook, XPAN/RAW, and persistence tracks |
| `LIGHTBULB_V0.4.md` | Lightbulb OS v0.4 engineering spec and verification |
| `LIGHTBULB_TOOLING_NEXT.md` | Bounded Neon/tooling tasks |

## raw — RAW capture, sensor readout, recorder

| File | Purpose |
| :--- | :--- |
| `INTERNAL_RAW_SD_BUILD_PLAN.md` | Independent internal-RAW recorder plan and constraints |
| `REC_START_RAW_ANALYSIS.md` | What `mov_test mov rec start raw` is and is not |
| `XPAN_RAW_FINAL_REPORT.md` | 6K XPAN readout, PWCH/P2M/LDIV map, RAW tap feasibility |
| `S5RAW_FORMAT.md` | S5RAW v1 container and writer contract |
| `MOV_TEST_SAFETY_PLAN.md` | Planning-only safety plan for the RAW record test |
| `READONLY_DUMPS_2026-11-28.md` | Read-only dump results |
| `ROOTFS1_DUMP_RESULT.md` | Rootfs1 live SD dump result |
| `S5II_APP_SCAN_PAYLOAD_PLAN.md` | App-region scanner payload plan |
| `S5II_CODE_SURVIVAL_TEST_PLAN.md` | Code-survival test plan |
| `B15_LIVE_MEASUREMENT_TOOLS.md` | Read-only video NR/sharpness differential and PWCH/P2M/PRCH survey tools |
| `B15_OFFLINE_TRACE.md` | R2Y caller/nested-object trace, CNR skip strings, IPU labels, and remaining unknowns |
| [`B18 live read evidence`](../../research/evidence/b18_live_2026-12-01/README.md) | First read-only TDNR/ISP/pq_3dnr/PWCH capture from the connected camera |

## boot — boot surface and service mode

| File | Purpose |
| :--- | :--- |
| `MEMORY_BOOT_AND_FLASH_WRITE_MAP.md` | Complete RAM/MMIO/NAND partition map, boot/warm-resume/power-off flush logic, USB opcode & Lightbulb write safety audit |
| `FLASH_SAFETY_AND_BOOT_INVARIANTS.md` | NAND CoW FTL architecture (`part[0]` `+0x20000` shift, `part[1]` layout), 5-tier flash safety & recoverability matrix, boot failure modes, and no-SD-card boot invariants |
| `BOOT_HOOK_FINAL_REPORT.md` | Boot-hook final report |
| `BOOT_HOOK_STATUS.md` | One-page boot-hook status |
| `STOCK_BOOT_SURFACE_REPORT.md` | Stock-mode boot surface, host-side static report (T18) |
| `STOCK_BOOT_SURFACE_NEXT.md` | Bounded read-only follow-up task |
| `SERVICE_COMMAND_AUDIT_2026-11-28.md` | Service command audit |
| `S5II_RTOS_DUMP.md` | RTOS code/data dump instrument |
| `GATE0_NORMAL_MODE_AUDIT.md` | Normal-Mode residency audit, `/dev/exmem` candidate, and ranked validation sequence |

## codec — encoder, ProRes, SSD, throughput

| File | Purpose |
| :--- | :--- |
| `CODEC_EVIDENCE_NEXT.md` | Bounded codec evidence tasks |
| `RTOS_CODEC_GATE_NEXT.md` | Bounded read-only codec-gate task |
| `RTOS_CODEC_GATE_REPORT.md` | Host-side static codec-gate report |
| `SD_THROUGHPUT_VERDICT.md` | SD throughput verdict for 1989 Mbps mode `0x3E5` |
| `SSD_RECORDING_FINAL_REPORT.md` | USB-C SSD recording final static report |
| `USBSSD_MAP_REPORT.md` | USB host and `+0x6BF5` static map |
| `USB_HOST_LINUX_STACK_REPORT.md` | Linux USB-host / USB-SSD stack evidence |
| `NEON_PERSIST_USBSSD_FILES.md` | Persistence and USB-SSD input manifest |
| `PERSIST_SETTING_FINAL_REPORT.md` | Persistent movie format/quality static report |
| `RTDUMP_PERSIST_USBSSD_NEXT.md` | Persistence and USB-SSD next-gate map |

## rtdump — RTOS, PTP, gates, dormant tables

| File | Purpose |
| :--- | :--- |
| `RTDUMP_ANALYSIS_REPORT.md` | Full RTOS dump architecture and evidence |
| `RTDUMP_ANALYSIS_NEXT.md` | Neon analysis follow-up |
| `RTDUMP_GATE_REPORT.md` | RTOS whitelist/UI gate and codec backend |
| `RTDUMP_GATE_NEXT.md` | Gate follow-up analysis |
| `RTDUMP_GATE_REVIEW.md` | RTOS gate and PTP staged-path review |
| `RTDUMP_NEXT_GATE_REPORT.md` | 600/800 Mbps All-I and ProRes characterization |
| `RTDUMP_NEXT_GATES.md` | 600/800 Mbps All-I and ProRes next-gate map |
| `RTDUMP_PTP_REPORT.md` | PTP/remote setter, QID translation, `fmt==9` ProRes gate |
| `RTDUMP_PTP_NEXT.md` | PTP setter/QID follow-up |
| `S5II_DORMANT_TABLE_ANALYSIS.md` | DC-S5 vs DC-S5 II dormant RAM-table method |
| `S5II_DORMANT_TABLE_REPORT.md` | Dormant-table / suspend-to-RAM static report |
| `S5II_DORMANT_TABLE_NEXT.md` | Dormant-table bounded read-only task |

## stages — live recording results

| File | Purpose |
| :--- | :--- |
| `STAGE2B_RESULT.md` | NTSC MOV 400 Mbps All-I live result |
| `STAGE3A_RESULT.md` | ProRes format/quality menu test |
| `STAGE3B_RESULT.md` | FHD ProRes 422 recording |
| `STAGE3C_RESULT.md` | FHD ProRes 422 HQ recording |
| `W3_SETTINGS_G0.md` | W3 settings field, G0/G1 read-only assessment |

---

## Where the latest work lives

B12–B15 are handoff packages, not loose reports:

- [`../../astra_handoffs/camera_b15/`](../../research/camera/b15) — video
  NR/sharpness correction (latest).
- [`../../astra_handoffs/camera_b14/`](../../research/camera/b14) — first
  NR/sharpness pass; superseded attribution.
- [`../../astra_handoffs/camera_b13/`](../../research/camera/b13) — RAW
  fallback post-mortem.
- [`../../astra_handoffs/camera_b12/`](../../research/camera/b12) —
  encoder init and mode-row join.
