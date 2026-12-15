# S5 II OSD / `IM_RSZ_Osd_Ctrl` Bounded Read-Only Next Probes

**Scope:** Strictly read-only, bounded memory inspection requests (`<= 256 B` each, max 5 probes) for the live agent to run separately. No device writes, no `0x4_...` dereferences, no unmapped/MMIO reads.

All five target addresses lie inside **proven EL1 `TTBR0_EL1` `L2[8]` (`0x1_0000_0000..0x1_1FFF_FFFF` → `PA 0x4_0000_0000..0x4_1FFF_FFFF`, Normal Cacheable RTOS RAM, `desc = 0x0000000400000721` in `s5ii_ttbr0_l2_64k.bin`)** and within `.text`/`.bss` regions already safely read on live firmware 3.7.

---

## Probe Table (Max 5 Probes, All `<= 256 B`)

| # | Start Address (CPU VA) | Length | Region / Object | Purpose | Why Safe |
| :---: | :--- | :---: | :--- | :--- | :--- |
| **1** | `0x1_1D4AD0E0` | `256 B` (`0x100`) | `RSZMAIN` (`ce_imgpipe_rsz_task_main`, `0x11D4AD0E0..0x11D4AD1DF`) | Locate the direct `bl` call from `RSZMAIN` into `ce_imgpipe_rsz_main_process` / `ce_imgpipe_rsz_set_config` (which owns `0x1_1EB0ACE8` / `IM_RSZ_Osd_Ctrl`) so the exact 256 B window of `IM_RSZ_Osd_Ctrl` can be targeted without blind multi-KB dumping of `0x1_1D49CE00..0x1_1D4AD0DF`. | Proven T-Kernel task entry in `s5ii_tasks.bin +0x14D0` inside mapped RTOS `.text` (`L2[8]`); its literal pool at `0x1_1D4AD240` (96 B past the end of this read) was already safely read live. |
| **2** | `0x1_1D4AEA60` | `256 B` (`0x100`) | `RSZBLE` (`ce_imgpipe_rsz_task_int_blend`, `0x11D4AEA60..0x11D4AEB5F`) | Immediately precedes the already-dumped `RSZBLE` tail (`0x1_1D4AEC00..0x1_1D4AECEF` in `s5ii_sen_config.dis`). Reveals how `RSZBLE` indexes `0x1_17370148` and `0x1_178AB2DC`, what struct pointer `x2` (`[x2+0x8]`, `[x2+0x9]`) is at `0x1_1D4AEC08`, and which `IM_RSZ_*` HAL `.text` addresses it calls (pinpointing the `IM_RSZ` driver cluster containing `IM_RSZ_Osd_Ctrl`). | Proven T-Kernel task entry in `s5ii_tasks.bin +0x1670`, in the exact same mapped 64 KiB `.text` page as `s5ii_sen_config.bin` (`0x1_1D4AEC00`). |
| **3** | `0x1_17370148` | `256 B` (`0x100`) | RSZ blend/OSD per-channel BSS state table (`0x117370148..0x117370247`) | Extracted from `RSZBLE` literal pool (`s5ii_sen_config.bin +0xB8`, `0x1_1D4AECB8`). Shows immediately whether any RSZ blend/OSD channel or `ContainerId` is active during liveview, and whether it stores a live pointer to a `bimg[]` descriptor or OSD buffer. | Proven RTOS `.bss` symbol referenced by live `RSZBLE` code (`s5ii_sen_config.bin +0xB8`), inside mapped Normal Cacheable RTOS DRAM (`L2[8]`), same BSS cluster as `ce_imgpipe_sen.c` (`0x1_17370460..0x1_17370D50`). |
| **4** | `0x1_17871A28` | `256 B` (`0x100`) | Slot 11 container header (`0x1_1786FB38 + 11 * 0x2D0`, offsets `+0x00..+0xFF`) | Inspect Slot 11's component/module ID (`+0x00..+0x08`), callback (`+0x40`), linked upstream/downstream containers (`+0x5E`, `+0x60`), and skip/mode flags. Proves whether Slot 11 (`1284x860`, descriptor `0x1_1774AF10`) is an RSZ container and whether `D_CE_IMGPIPE_SKIPC_RSZ_OSD` / blend is enabled on it. | Proven live entry of the `0x1_1786FB38` container table (`stride 0x2D0`, `L2[8]`), already safely enumerated live across Slots 0–11. |
| **5** | `0x1_17871B28` | `256 B` (`0x100`) | Slot 11 container middle block (`0x1_1786FB38 + 11 * 0x2D0 + 0x100`, offsets `+0x100..+0x1FF`) | Captures Slot 11's extended context/config pointer at `+0x148` (loaded into `x5` by `0x1_1D3FE840` at `s5ii_sen_init_helper_4k.dis:0x11D3FE874`) plus adjacent RSZ configuration/buffer pointers (`bimg[]` / `0x1_1774AF10` link) without truncating past `+0xFF`. | Contiguous second 256 B slice of the exact same live 720-byte (`0x2D0`) Slot 11 container record (`0x1_17871A28..0x1_17871CF7`) inside mapped RTOS DRAM (`L2[8]`). |

---

## Decision Tree After These 5 Probes

1. **If Probe 3 (`0x1_17370148`) or Probes 4–5 (Slot 11) show active RSZ blend/OSD state or a `bimg[]` pointer:**
   - Follow the `bimg[]` CPU VA (only if in mapped `0x1_0...`–`0x1_5...` RAM; apply `CPU VA = hw_addr - 0x3_00000000` only for proven `0x4_40000000..0x4_5FFFFFFF` after confirming uncompressed format), and use Probe 1 (`RSZMAIN`) + Probe 2 (`RSZBLE`) call targets to read the exact 256 B slice of `ce_imgpipe_rsz_set_config` and `IM_RSZ_Osd_Ctrl` to decode pixel format, stride, and size.
2. **If Probe 3 (`0x1_17370148`) is all-zero/inactive and Slot 11 has RSZ OSD skipped:**
   - That proves liveview does **not** use `IM_RSZ_Osd_Ctrl` for the LCD HUD, and the next offline/probe pass should target the dedicated `DISP` controller OSD plane (outside `ce_imgpipe_rsz.c`) rather than `IM_RSZ_Osd_Ctrl`.
