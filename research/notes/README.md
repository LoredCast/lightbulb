# research/notes

Firmware-analysis notes, plans, and probe runbooks. The binary extracts and
disassembly they refer to are in `../firmware/`.

| File | Title |
| :--- | :--- |
| `s5ii_11f2_dispatch_sequence.md` | S5 II `0x0011F2xx` OSAL Dispatch Sequence |
| `s5ii_11f2_event_type1.md` | S5 II `event_type=1` Handler (`0x11D085FE0`) vs. `event_type=0` Path (`0x11D0857D0`) |
| `s5ii_11f2_payloads.md` | S5 II `0x0011F2xx` OSAL Event Payload Schemas |
| [Recording checks](s5ii_recording_2026-12-12.md) | Bayer geometry, clip quality, menu resources and LogC3 conversion |
| `s5ii_afon_passthrough.md` | AF-ON hold, camera passthrough and LCD recovery |
| [3K 120p smearing](s5ii_3k120_smearing.md) | Why 3K CinemaScope 100/120p smears on fast motion: rate-control table families, keyframe interval, next tests |
| `s5ii_allintra_test_plan.md` | S5 II stock-mode All-Intra acceptance test plan |
| `s5ii_dfs_api_map.md` | S5 II — RTOS DFS API Map (M5 SD I/O) |
| `s5ii_dfs_opcode_table.md` | S5 II — Complete RTOS DFS Opcode & Wrapper Table (M5 SD I/O) |
| `s5ii_disp_port5_analysis.md` | S5 II — DISP Port 5 Trace Analysis (offline) |
| `s5ii_display_translation.md` | S5 II Display Address Translation & Slot 11 Buffer Analysis |
| `s5ii_dual_track_plan.md` | DC-S5 II Dual-Track Development Plan |
| `s5ii_dual_track_plan_rev2.md` | DC-S5 II Dual-Track Plan — Revision 2 (Reviewed) |
| `s5ii_key_dumps_audit.md` | S5 II Key-Dump Module Boundary & Input-Path Audit |
| `s5ii_lantern_os_design.md` | Lumix Lantern OS — Mini-OS Design Specification |
| `s5ii_lantern_osplan.md` | Part II — Research Program (the whole plan) |
| `s5ii_neon_offline_task.md` | NEON Offline Task — Display `hw_addr` Translation |
| `s5ii_neon_osd_task.md` | NEON Offline Task — OSD/Overlay Buffer |
| `s5ii_next_probes.md` | S5 II Bounded Read-Only Next Probes (Display Translation & Slot 11) |
| `s5ii_next_steps_runbook.md` | S5 II Next-Steps Runbook |
| `s5ii_osal_and_addrconv_analysis.md` | S5 II Offline OSAL Task Map, `TSK4302` Sender Correction & `addrconv` Audit |
| `s5ii_osd_next_probes.md` | S5 II OSD / `IM_RSZ_Osd_Ctrl` Bounded Read-Only Next Probes |
| `s5ii_osd_overlay_map.md` | S5 II `IM_RSZ_Osd_Ctrl` & OSD/Overlay Buffer Analysis |
| `s5ii_port2_clut_clear_analysis.md` | S5 II — Port-2 CLUT, `0xFA` Clear/Swap & Window Scaling Analysis (Offline) |
| `s5ii_port2_clut_clear_neon_task.md` | NEON Addendum — Port-2 CLUT and 0xFA Clear/Swap |
| `s5ii_port2_geometry.md` | S5 II — Port-2 CLUT8 Geometry Solved (Live Capture) |
| `s5ii_port2_neon_task.md` | NEON Task — Port-2 CLUT8 Display Geometry / CLUT / Refresh |
| `s5ii_port2_plane_analysis.md` | S5 II — Port-2 CLUT8 Display Plane Analysis (Offline) |
| `s5ii_plane15_stable_display.md` | S5 II — Stable Display on Plane 0x15 (layer votes, plane API, design) |
