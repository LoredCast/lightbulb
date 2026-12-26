#ifndef LANTERN_MEM_H
#define LANTERN_MEM_H
#include "lb_body.h"

#include <stdint.h>
#include <stddef.h>

/* ============================================================================
 * Lumix Lightbulb OS v0.3 — Proven S5 II (MC8223 FW 3.7) Memory Map & HW Anchors
 *
 * Resident memory (image, stacks, heap, log/status/command/IPC pages, display
 * shadow) lives at 0x1_F000_0000..0x1_F200_0000 (L2[15], RWX; uncached alias
 * L2[39]). Stock High Resolution mode and video use the whole 180 MiB
 * shared_commem video ring [0x1_C27E_0000 .. 0x1_CDBE_0000] (L2[14]) as a work
 * buffer while Lightbulb is hidden (issue 13, RECORDING_VALIDATION.md), and no
 * stock feature tested touched 0x1_E890_0000..0x1_FFFF_FFFF. The ring keeps only
 * memory that is used while Lightbulb is visible and is treated as lost after a
 * hidden period.
 * Write checks: volatile as of now, no op 0x9C, no writes
 * to 0x1FCF0400+ or 0x1FCF2230, zero op 0x48 reads in high ring.
 * ============================================================================ */

#ifdef LB_TARGET_S5IIX
#include "target/fw_s5iix_27.h"
#else
#include "target/fw_s5ii_37.h"
#endif

#define LANTERN_VERSION_STR          "Lightbulb OS v1.9"
#ifndef LANTERN_BUILD_SHA
#ifdef LB_TARGET_S5IIX
#define LANTERN_BUILD_SHA            "mc8223x-fw27-v19"
#else
#define LANTERN_BUILD_SHA            "mc8223-fw37-v13p0"
#endif
#endif
#define LANTERN_CFG_SD_PATH          "\\DATA\\BULBCFG.TXT"
#define LANTERN_CFG_ROOT_PATH        "\\BULBCFG.TXT" /* only on cards without a DATA folder */

/* Proven idle video ring outer bounds */
#define LANTERN_RING_START           0x1C27E0000UL
#define LANTERN_RING_END             0x1CDBE0000UL
#define LANTERN_UNCACHED_DELTA       0x300000000UL

/* Resident block above the ring, in the region stock never wrote (Exit with Memory Markers,
 * Memory Survey). Must match linker.ld and the three loader stubs. */
#define LANTERN_RESIDENT_BASE        0x1F0000000UL
#define LANTERN_RESIDENT_END         0x1F2000000UL

/* --- Partitioned DRAM regions (verified disjoint by _Static_assert + verify_layout.py) --- */
#define LANTERN_WAD_BASE             0x1C27E0000UL  /* 28 MiB: Doom WAD window (optional RAM cache) */
#define LANTERN_WAD_SIZE             0x01C00000UL   /* ends 0x1_C43E_0000 (+128 KiB guard gap) */

/* Free ring slot: image, stacks and heap up to nightly 1.9.0.25. */
#define LANTERN_FREE_SLOT_BASE       0x1C4400000UL
#define LANTERN_FREE_SLOT_END        0x1C5400000UL


#define LANTERN_DATASET_BASE         0x1C5400000UL  /* 16 MiB persistent dataset store (survives Doom!) */
#define LANTERN_DATASET_SIZE         0x01000000UL   /* ends 0x1_C640_0000 */

#define LANTERN_SAMPLE_RING_BASE     0x1C6400000UL  /* 4 MiB active capture job sample ring */
#define LANTERN_SAMPLE_RING_SIZE     0x00400000UL   /* ends 0x1_C680_0000 */

#define LANTERN_EXPORT_BASE          0x1C6800000UL  /* 8 MiB export assembly staging buffer */
#define LANTERN_EXPORT_SIZE          0x00800000UL   /* ends 0x1_C700_0000 */

#define LANTERN_DOOM_ARENA_BASE      0x1C7000000UL  /* 28 MiB Doom arena (reclaimed on exit) */
#define LANTERN_DOOM_ARENA_SIZE      0x01C00000UL   /* ends 0x1_C8C0_0000 */

/* Free ring slot 0x1_C8C0_0000..0x1_C8D5_0000: log, status, command, IPC pages and display
 * shadow up to nightly 1.9.0.25. Studio's patch stage (0x1_C8C0_4000) stays here. */
#define LANTERN_OLD_PAGES_BASE       0x1C8C00000UL
#define LANTERN_OLD_PAGES_END        0x1C8D50000UL

#define LANTERN_FRAME_POOL_BASE      0x1C8D60000UL  /* 71 MiB DMA-safe RAW capture ring + 4 MiB async SD staging */
#define LANTERN_FRAME_POOL_SIZE      0x04700000UL   /* ends 0x1_CD46_0000 */

/* Open-gate RCM output arena, directly above the resident block, in the region no
 * surveyed stock mode wrote. Used only while a 6K open-gate RCM take records (the
 * recorder blocks hiding, so the ring guard's hide markers never meet a live frame).
 * Two slots, each holding a worst-case frame, so encoding never waits for the SSD.
 * RAW391 (run 52) encoded and wrote 554 frames here. */
#define LANTERN_RCM_TOP_BASE         0x1F2000000UL
#define LANTERN_RCM_TOP_SIZE         0x05E00000UL   /* 94 MiB, ends 0x1_F7E0_0000 */

/* --- Resident block (0x1_F000_0000, 32 MiB) --- */
#define LANTERN_IMAGE_BASE           0x1F0000000UL  /* 4 MiB slot (Stage-1 loader cap = 3 MiB) */
#define LANTERN_IMAGE_SLOT_SIZE      0x00400000UL   /* ends 0x1_F040_0000 */
#define LANTERN_LOADER_MAX_BYTES     0x00300000UL   /* 3 MiB Stage-1 DFS read cap */

#define LANTERN_STACK_BASE           0x1F0400000UL  /* 4 MiB stacks (kernel + task) */
#define LANTERN_STACK_SIZE           0x00400000UL   /* ends 0x1_F080_0000 */
#define LANTERN_STACK_TOP            0x1F07FFFF0UL

#define LANTERN_KHEAP_BASE           0x1F0800000UL  /* 8 MiB resident kernel heap */
#define LANTERN_KHEAP_SIZE           0x00800000UL   /* ends 0x1_F100_0000 */

/* Uncached telemetry / log / USB command / IPC pages (host reads via op 0x75 ONLY!) */
#define LANTERN_LOG_CACHED           0x1F1000000UL
#define LANTERN_LOG_UNCACHED         0x4F1000000UL  /* 56 KiB ASCII log ring */
#define LANTERN_LOG_SIZE             0x0000E000UL

/* Log save mark: how much of the log ring reached the card. It survives a
 * power-switch restart, so the next start can save what a crashed session lost. */
#define LANTERN_LOGMARK_CACHED       0x1F100E000UL
#define LANTERN_LOGMARK_UNCACHED     0x4F100E000UL
#define LANTERN_LOGMARK_SIZE         0x00000040UL

/* The camera's internal error reports (kern_fwerr.c); survives like the log mark. */
#define LANTERN_FWERR_CACHED         0x1F100E040UL
#define LANTERN_FWERR_UNCACHED       0x4F100E040UL
#define LANTERN_FWERR_SIZE           0x00000FC0UL

#define LANTERN_STATUS_CACHED        0x1F100F000UL
#define LANTERN_STATUS_UNCACHED      0x4F100F000UL  /* 256 B status page */
#define LANTERN_STATUS_SIZE          0x00000100UL

#define LANTERN_CMD_CACHED           0x1F100F100UL
#define LANTERN_CMD_UNCACHED         0x4F100F100UL  /* 3,840 B USB RIG! command page */
#define LANTERN_CMD_SIZE             0x00000F00UL

#define LANTERN_IPC_CACHED           0x1F1010000UL
#define LANTERN_IPC_UNCACHED         0x4F1010000UL  /* 256 KiB cross-context IPC */
#define LANTERN_IPC_SIZE             0x00040000UL   /* ends 0x1_F105_0000 */

#define LANTERN_DISP_BACKBUF_BASE    0x1F1100000UL  /* 1 MiB offscreen CLUT8 shadow + prev_fb */
#define LANTERN_DISP_BACKBUF_SIZE    0x00100000UL   /* ends 0x1_F120_0000 */

/* Private scanout memory after the frame pool (7.5 MiB, to the end of the video ring), which the
 * firmware never knows about. Shared by two display modes that are never on together:
 *   - stable display: three 960x640 ARGB8888 buffers for display plane 0x15 (kern_disp_plane.c)
 *   - own GR0 experiment (Display Probe): one stock-sized Port-2 buffer at the start */
#define LANTERN_DISP_SCAN_BASE       0x1CD460000UL
#define LANTERN_DISP_SCAN_SIZE       0x00780000UL   /* ends 0x1_CDBE_0000 = LANTERN_RING_END */

#define LANTERN_DISP_PLANE_W         960U
#define LANTERN_DISP_PLANE_H         640U
#define LANTERN_DISP_PLANE_PITCH     (LANTERN_DISP_PLANE_W * 4U)                       /* 3840 B */
#define LANTERN_DISP_PLANE_BUF_SIZE  0x00258000UL   /* 960 x 640 x 4 */
#define LANTERN_DISP_PLANE_BUFS      3U
#define LANTERN_DISP_PLANE_BASE      LANTERN_DISP_SCAN_BASE                            /* ends 0x1_CDB6_8000 */

#define LANTERN_DISP_OWN_BASE        LANTERN_DISP_SCAN_BASE
#define LANTERN_DISP_OWN_SIZE        0x00130000UL   /* = S5II_PORT2_BUF_STRIDE */

/* Lightbulb's own cached memory: the ring and the resident block. Its uncached alias is
 * the physical address (PA = VA + LANTERN_UNCACHED_DELTA). */
static inline int lantern_own_cached(uintptr_t va, size_t len)
{
    uintptr_t end = va + len;
    if (end < va) return 0;
    return (va >= LANTERN_RING_START && end <= LANTERN_RING_END) ||
           (va >= LANTERN_RESIDENT_BASE && end <= LANTERN_RESIDENT_END);
}

/* Compile-time layout disjointness and bounds assertions */
_Static_assert(LANTERN_WAD_BASE >= LANTERN_RING_START, "WAD below video ring");
_Static_assert(LANTERN_WAD_BASE + LANTERN_WAD_SIZE <= LANTERN_FREE_SLOT_BASE, "WAD overlaps free slot");
_Static_assert(LANTERN_FREE_SLOT_END <= LANTERN_DATASET_BASE, "free slot overlaps dataset");
_Static_assert(LANTERN_DATASET_BASE + LANTERN_DATASET_SIZE <= LANTERN_SAMPLE_RING_BASE, "dataset overlaps sample ring");
_Static_assert(LANTERN_SAMPLE_RING_BASE + LANTERN_SAMPLE_RING_SIZE <= LANTERN_EXPORT_BASE, "sample ring overlaps export");
_Static_assert(LANTERN_EXPORT_BASE + LANTERN_EXPORT_SIZE <= LANTERN_DOOM_ARENA_BASE, "export overlaps doom arena");
_Static_assert(LANTERN_DOOM_ARENA_BASE + LANTERN_DOOM_ARENA_SIZE <= LANTERN_OLD_PAGES_BASE, "doom arena overlaps old pages");
_Static_assert(LANTERN_OLD_PAGES_END <= LANTERN_FRAME_POOL_BASE, "old pages overlap frame pool");
_Static_assert(LANTERN_RESIDENT_BASE >= 0x1E8900000UL && LANTERN_RESIDENT_END <= 0x200000000UL,
               "resident block outside the region stock never wrote");
_Static_assert(LANTERN_IMAGE_BASE == LANTERN_RESIDENT_BASE, "image starts the resident block");
_Static_assert(LANTERN_IMAGE_BASE + LANTERN_IMAGE_SLOT_SIZE <= LANTERN_STACK_BASE, "Image overlaps stack");
_Static_assert(LANTERN_STACK_BASE + LANTERN_STACK_SIZE <= LANTERN_KHEAP_BASE, "Stack overlaps kheap");
_Static_assert(LANTERN_KHEAP_BASE + LANTERN_KHEAP_SIZE <= LANTERN_LOG_CACHED, "kheap overlaps log");
_Static_assert(LANTERN_LOG_CACHED + LANTERN_LOG_SIZE <= LANTERN_LOGMARK_CACHED, "log overlaps log mark");
_Static_assert(LANTERN_LOGMARK_CACHED + LANTERN_LOGMARK_SIZE <= LANTERN_FWERR_CACHED, "log mark overlaps error page");
_Static_assert(LANTERN_FWERR_CACHED + LANTERN_FWERR_SIZE <= LANTERN_STATUS_CACHED, "error page overlaps status");
_Static_assert(LANTERN_FWERR_UNCACHED == LANTERN_FWERR_CACHED + LANTERN_UNCACHED_DELTA, "error page alias");
_Static_assert(LANTERN_LOGMARK_UNCACHED == LANTERN_LOGMARK_CACHED + LANTERN_UNCACHED_DELTA, "log mark alias");
_Static_assert(LANTERN_STATUS_CACHED + LANTERN_STATUS_SIZE <= LANTERN_CMD_CACHED, "status overlaps cmd");
_Static_assert(LANTERN_CMD_CACHED + LANTERN_CMD_SIZE <= LANTERN_IPC_CACHED, "cmd overlaps ipc");
_Static_assert(LANTERN_IPC_CACHED + LANTERN_IPC_SIZE <= LANTERN_DISP_BACKBUF_BASE, "ipc overlaps disp backbuf");
_Static_assert(LANTERN_DISP_BACKBUF_BASE + LANTERN_DISP_BACKBUF_SIZE <= LANTERN_RESIDENT_END, "backbuf exceeds resident block");
_Static_assert(LANTERN_LOG_UNCACHED == LANTERN_LOG_CACHED + LANTERN_UNCACHED_DELTA &&
               LANTERN_STATUS_UNCACHED == LANTERN_STATUS_CACHED + LANTERN_UNCACHED_DELTA &&
               LANTERN_CMD_UNCACHED == LANTERN_CMD_CACHED + LANTERN_UNCACHED_DELTA &&
               LANTERN_IPC_UNCACHED == LANTERN_IPC_CACHED + LANTERN_UNCACHED_DELTA, "uncached aliases");
_Static_assert(LANTERN_FRAME_POOL_BASE + LANTERN_FRAME_POOL_SIZE <= LANTERN_RING_END, "frame pool exceeds video ring");
_Static_assert(LANTERN_RCM_TOP_BASE >= LANTERN_RESIDENT_END &&
               LANTERN_RCM_TOP_BASE + LANTERN_RCM_TOP_SIZE <= 0x200000000UL,
               "RCM arena outside the top region above the resident block");
_Static_assert(LANTERN_FRAME_POOL_BASE + LANTERN_FRAME_POOL_SIZE <= LANTERN_DISP_SCAN_BASE, "frame pool overlaps scanout memory");
_Static_assert(LANTERN_DISP_SCAN_BASE + LANTERN_DISP_SCAN_SIZE <= LANTERN_RING_END, "scanout memory exceeds video ring");
_Static_assert(LANTERN_DISP_PLANE_BUF_SIZE == (unsigned long)LANTERN_DISP_PLANE_PITCH * LANTERN_DISP_PLANE_H, "plane buffer size");
_Static_assert(LANTERN_DISP_PLANE_BASE + LANTERN_DISP_PLANE_BUFS * LANTERN_DISP_PLANE_BUF_SIZE <= LANTERN_DISP_SCAN_BASE + LANTERN_DISP_SCAN_SIZE, "plane buffers exceed scanout memory");
_Static_assert(LANTERN_DISP_OWN_BASE + LANTERN_DISP_OWN_SIZE <= LANTERN_DISP_SCAN_BASE + LANTERN_DISP_SCAN_SIZE, "own GR0 buffer exceeds scanout memory");
_Static_assert((LANTERN_DISP_PLANE_BASE & 0xFFFUL) == 0UL, "plane buffers must be page aligned");

/* ============================================================================
 * Proven Hardware Addresses (MC8223 FW 3.7 — strictly verified)
 * ============================================================================ */

/* Timing: CNTVCT_EL0 is proven 24.0 MHz (T8 live-verified) */
#define S5II_CNTVCT_HZ               24000000UL
#define S5II_TICKS_PER_MS            24000UL
#define S5II_TICKS_PER_US            24UL

/* Port-2 CLUT8 Display Hardware Buffers (A/B/C triple buffer) */
#define S5II_PORT2_BASE_A            0x123B9E000UL
#define S5II_PORT2_BUF_STRIDE        0x00130000UL
#define S5II_PORT2_NUM_BUFS          3
#define S5II_PORT2_PITCH             1280
#define S5II_PORT2_WIN_W             720
#define S5II_PORT2_WIN_H             480
#define S5II_PORT2_TRANSPARENT       0xFA

/* OSAL DISP Pipe-0/1 GR1+GR2 masks (addresses in target/fw_*.h) */
#define S5II_DISP_MASK_GR1           0x00000010U
#define S5II_DISP_MASK_GR2           0x00000020U
#define S5II_DISP_MASK_HUD_OVERLAY   (S5II_DISP_MASK_GR1 | S5II_DISP_MASK_GR2)

/* Per-display layer vote table & Display plane 0x15 (GR2) shared constants/signatures */
#define S5II_DISP_LAYER_VOTE_SIG0    0xA9BD53F3U   /* stp x19, x20, [sp, #-0x30]! */
#define S5II_DISP_LAYER_VOTE_SIG3    0x12001C55U   /* and w21, w2, #0xff */
#define S5II_DISP_LAYER_DISPLAYS     4U
#define S5II_DISP_LAYER_SLOTS        20U
#define S5II_DISP_LAYER_VOTE_SLOT    19U
#define S5II_DISP_VOTE_ALLOW_ALL     0xFFU
#define S5II_DISP_VOTE_HIDE_GR1_GR2  0xF3U

#define S5II_DISP_LAYER_GET_SIG0     0xA9BE53F3U   /* stp x19, x20, [sp, #-0x20]! */
#define S5II_DISP_LAYER_GET_SIG1     0x2A0103F4U   /* mov w20, w1 */
#define S5II_DISP_LAYER_AND_SLOT     0x15U
#define S5II_DISP_HL_SET_DESC_SIG0   0xD10103FFU   /* sub sp, sp, #0x40 */
#define S5II_DISP_HL_SET_DESC_SIG2   0xAA0003F3U   /* mov x19, x0 */
#define S5II_DISP_HL_SET_ADDR_SIG0   0xA9B953F3U   /* stp x19, x20, [sp, #-0x70]! */
#define S5II_DISP_HL_SET_ADDR_SIG1   0xA9015BF5U   /* stp x21, x22, [sp, #0x10] */
#define S5II_DISP_OUTPUT_IS1_SIG0    0xF81B0FFEU   /* str x30, [sp, #-0x50]! */
#define S5II_DISP_PLANE_GR2          0x15U
#define S5II_DISP_PLANE_VOTE_BIT     0x04U         /* vote bit for plane 0x15 */
#define S5II_DISP_PLANE_SLOT_STOCK   9U            /* the stock GR2 owner's slot */
#define S5II_DISP_PLANE_HIDE_FN_W0   0xA9BE7BF3U   /* stp x19, x30, [sp, #-0x20]! */
#define S5II_DISP_PLANE_HIDE_STOCK   0x2A1303E2U   /* mov w2, w19 */
#define S5II_DISP_PLANE_HIDE_PATCH   0x321E0262U   /* orr w2, w19, #4 */
#define S5II_DISP_PLANE_SITE_NEXT    0x52800121U   /* mov w1, #9: the word after both patch sites */
#define S5II_DISP_GR_MODE_SET_SIG0   0xA9B953F3U   /* stp x19, x20, [sp, #-0x70]! */
#define S5II_DISP_GR_MODE_SET_SIG2   0x2A0103F4U   /* mov w20, w1 */

/* Volatile pq_3dnr / BLDOF shared stock constants (addresses in target/fw_*.h) */
#define S5II_TDNR_MOVIE_FLOOR_SLOTS  15U         /* idx 0..14 (NR 0..7) stock 0x8080 */
#define S5II_TDNR_MOVIE_NR10_STOCK   0xA680U
#define S5II_TDNR_BLDOF_SLOTS        8U

/* Silicon-verified 6-stage ISP processing/NR/sharpening MMIO registers (rtdump.bin) */
#define S5II_B2R_HPF_CTL_MMIO        0x16220970UL /* IM_B2R_Fb2r_Ctrl_HighPassFilter */
#define S5II_LTM_HF_STR_MMIO         0x16240A3CUL /* LTM HF strength */
#define S5II_TDNR0_WGHT0_MMIO        0x162C04B0UL /* TDNR0 Ch0 Wght[0..1] */
#define S5II_TDNR0_SPNR0_EN_MMIO     0x162C0680UL /* TDNR0 SPNR0EN */
#define S5II_TDNR0_SPNR1_EN_MMIO     0x162C0700UL /* TDNR0 SPNR1EN */
#define S5II_TDNR0_ALPHASEL_MMIO     0x162C0780UL /* IM_3DNR_Set_Alpha: 0=auto, 1=manual */
#define S5II_TDNR0_ALPHAVAL_MMIO     0x162C0784UL /* IM_3DNR_Set_Alpha: 0x00FFFFFF=100% curr */
#define S5II_R2Y_YNR_CTL_MMIO        0x16302F00UL /* IM_R2Y_Ctrl_Ynr (Pipe 0, +0x80000 Pipe 1) */
#define S5II_R2Y_EDGENR_CTL_MMIO     0x16302F40UL /* IM_R2Y_Ctrl_Edge_NoiseReduction */
#define S5II_R2Y_HIGH_EDGE_MMIO      0x16302F80UL /* IM_R2Y_Ctrl_HighEdge (bit 0 = en) */
#define S5II_R2Y_MED_EDGE_MMIO       0x16303000UL /* IM_R2Y_Ctrl_MediumEdge (bit 0 = en) */
#define S5II_R2Y_LOW_EDGE_MMIO       0x16303080UL /* IM_R2Y_Ctrl_LowEdge (bit 0 = en) */
#define S5II_R2Y_COLOR_NR_MMIO       0x16303400UL /* IM_R2Y_Ctrl_Color_NR (bit 0 = en) */
#define S5II_R2Y_CHROMA_SUP_MMIO     0x163034B8UL /* IM_R2Y_Ctrl_Chroma_Suppress (bit 0 = en) */
#define S5II_R2Y_PIPE1_STRIDE        0x00080000UL
#define S5II_CNR_OTF_C_EN_MMIO       0x16405000UL /* IM_CNR_OTF_Ctrl_C master en (bit 0) */
#define S5II_CNR_OTF_Y_EN_MMIO       0x16405D00UL /* IM_CNR_OTF_Ctrl_Y master en (bit 0) */

/* ARM64 ISP driver software-bypass stock opcodes (addresses in target/fw_*.h) */
#define S5II_SW_TDNR_ALPHA_SEL_STOCK 0x39400023U
#define S5II_SW_TDNR_ALPHA_LO_STOCK  0x39400C21U
#define S5II_SW_TDNR_ALPHA_HI_STOCK  0x33101C22U
#define S5II_SW_R2Y_YNR_STOCK        0x33000443U
#define S5II_SW_R2Y_EDGENR_STOCK     0x33000062U
#define S5II_SW_R2Y_HIGHEDGE_STOCK   0x330000C2U
#define S5II_SW_R2Y_MEDEDGE_STOCK    0x330000C2U
#define S5II_SW_R2Y_LOWEDGE_STOCK    0x330000A2U
#define S5II_SW_R2Y_HIGHEDGE_CFG_STOCK  0x33000222U
#define S5II_SW_R2Y_MEDEDGE_CFG_STOCK   0x33000222U
#define S5II_SW_R2Y_LOWEDGE_CFG_STOCK   0x33000122U
#define S5II_SW_R2Y_CSY_STOCK           0x33000062U
#define S5II_SW_R2Y_CSY_CFG_STOCK       0x33000047U
#define S5II_SW_TDNR_WGHT_STOCK         0x12001C00U
#define S5II_SW_CNR_OTFC_0_STOCK     0x33000002U
#define S5II_SW_CNR_OTFC_1_STOCK     0x33000062U
#define S5II_SW_CNR_OTFC_2_STOCK     0x33000062U
#define S5II_SW_CNR_OTFC_P0_STOCK    0x33000003U
#define S5II_SW_CNR_OTFC_P1_STOCK    0x33000062U
#define S5II_SW_CNR_OTFC_P2_STOCK    0x33000062U

#define S5II_CAVE_BTN_MAGIC_VAL      0x424F4F54U

/* IMX410 sensor table dimensions (addresses in target/fw_*.h & lb_body.h) */
#define S5II_IMX410_MODE_STRIDE      0xC0UL
#define S5II_IMX410_MODE_COUNT       24U

/* DISP Pipe-1 MMIO (read-only) */
#define S5II_DISP_PIPE1_BLEND        0x16485480UL
#define S5II_DISP_PIPE1_GR0_ADDR     0x16486440UL
#define S5II_DISP_PIPE1_GR1_ADDR     0x16487440UL

/* Shared opcode signatures for display commit & error report (addresses in target/fw_*.h) */
#define S5II_ERR_REPORT_W0           0xD65F03C0U   /* ret */
#define S5II_DISP_SET_DESC_W0        0xF100005FU   /* cmp x2, #0 */
#define S5II_DISP_SET_ADDR_W0        0x71000C1FU   /* cmp w0, #3 */
#define S5II_DISP_GR0_ADDR_REG(p)    (0x16482440UL + (uintptr_t)(p) * 0x4000UL)

/* DMOV DFS hook restore table & legacy vote probe cave layout */
#define S5II_DMOV_HOOK_COUNT         20U
#define S5II_DMOV_DESC_VA            (S5II_DMOV_CAVE_VA + S5II_DMOV_HOOK_COUNT * 16UL)
#define S5II_DMOV_DESC_MAGIC         0x564F4D44U   /* "DMOV": warm-stub DFS hook restore table */
#define S5II_DMOV_WIPE_BYTES         512U
_Static_assert(S5II_DMOV_CAVE_VA + S5II_DMOV_WIPE_BYTES <= S5II_VOTE_PROBE_CAVE_VA &&
               S5II_DMOV_DESC_VA + 8UL + S5II_DMOV_HOOK_COUNT * 8UL <= S5II_DMOV_CAVE_VA + S5II_DMOV_WIPE_BYTES &&
               S5II_VOTE_PROBE_CAVE_VA + 16UL <= 0x11CB2B300UL, "dmov/vote cave overlaps");

/* RTC & Fan entry opcode signatures (addresses in target/fw_*.h) */
#define S5II_RTC_GET_DATETIME_W0     0xA9BE7BF3U  /* stp x19, x30, [sp, #-0x20]! */
#define S5II_FAN_SET_SPEED_W0        0xF81F0FFEU  /* str x30, [sp, #-0x10]! */

/* Milbeaut M20V GPIO & IM_PRO SEN/P2M/PWCH/SRO MMIO (read-only 32-bit ldr + dsb ld) */
#define S5II_GPIO_MAIN_PDR           0x0D151000UL
#define S5II_GPIO_MAIN_PORTS         26
#define S5II_GPIO_PMC_PDR            0x0DFFB000UL
#define S5II_GPIO_PMC_PORTS          8

#define S5II_IMPRO_SENTOP_BASE       0x16000000UL
#define S5II_IMPRO_P2M0_BASE         0x16006800UL  /* FW 3.7 SEN.P2M[0..7], stride 0x100 */
#define S5II_IMPRO_PWCH0_BASE        0x16007000UL  /* FW 3.7 SEN.PWCH[0..7], stride 0x100 */
#define S5II_IMPRO_PWCH1_BASE        0x16007100UL  /* SEN.PWCH[1] = PWCH0 + 0x100 */
#define S5II_IMPRO_SROTOP_BASE       0x16100000UL  /* FW 3.7 SRO[0..2].SROTOP (verified dump_SRO_SROTOP) */
#define S5II_IMPRO_SRO_STRIDE        0x00008000UL
#define S5II_IMPRO_SRO0_P2M0_BASE    0x16103C00UL  /* FW 3.7 SRO[u].P2M[0..1], +u*0x8000 +ch*0x100 */
#define S5II_IMPRO_SRO0_PWCH0_BASE   0x16103E00UL  /* FW 3.7 SRO[u].PWCH[0..1], +u*0x8000 +ch*0x100 */
#define S5II_IMPRO_B2BTOP_BASE       0x16200000UL  /* FW 3.7 B2B[0..2].B2BTOP, +u*0x8000 */
#define S5II_IMPRO_B2B_STRIDE        0x00008000UL
#define S5II_IMPRO_B2B0_P2M0_BASE    0x16202500UL  /* FW 3.7 B2B[u].P2M[0..1], +u*0x8000 +ch*0x100 */
#define S5II_IMPRO_B2B0_PWCH0_BASE   0x16202A00UL  /* FW 3.7 B2B[u].PWCH[0..1], +u*0x8000 +ch*0x100 */
#define S5II_B2R_PIPE0_MMIO          0x16220A90UL  /* 64-bit B2R Pipe-0 DDR input addr */
#define S5II_B2R_PIPE1_MMIO          0x16221A90UL  /* 64-bit B2R Pipe-1 DDR input addr */

/* ============================================================================
 * param0 Boot Control Bits (passed via cave 0x4_1FCF_0200)
 * ============================================================================ */
#define LANTERN_PARAM_DUR_MASK       0x0000FFFFUL  /* 0 = unlimited */
#define LANTERN_PARAM_DOOM_WARP      (1UL << 16)
#define LANTERN_PARAM_BG_MODE        (1UL << 18)   /* return to op 0x66 immediately (USB-live mode) */
#define LANTERN_PARAM_NO_SUPPRESS    (1UL << 19)
#define LANTERN_PARAM_NO_NATIVE_KEY  (1UL << 20)
#define LANTERN_PARAM_HIDE_GR1       (1UL << 21)
#define LANTERN_PARAM_AUDIO_ENABLE   (1UL << 22)
#define LANTERN_PARAM_AUTOLAUNCH_WB  (1UL << 24)
#define LANTERN_PARAM_AUTOLAUNCH_DM  (1UL << 25)
#define LANTERN_PARAM_AUTORECIPE     (1UL << 26)   /* run \DATA\RECIPE.TXT on boot */
#define LANTERN_PARAM_START_HIDDEN   (1UL << 27)   /* warm auto-start: boot straight to ready-dot */

/* Warm-resume stage-1 retention constants (addresses in target/fw_*.h) */
#define S5II_WARM_STUB_CAP           1536U
#define S5II_WARM_STATUS_VA          (S5II_WARM_STUB_VA + 0x5F0UL)
#define S5II_WARM_HEALTHY            1U
#define S5II_WARM_WAIT_SHELL         7U

/* ============================================================================
 * USB RIG! Status Page (0x4_C8C0_F000) & Command Page (0x4_C8C0_F100)
 * ============================================================================ */
#define LANTERN_STATUS_MAGIC_RUN     0x4C424F01U   /* "LBO\x01" running */
#define LANTERN_STATUS_MAGIC_EXIT    0x4C424F02U   /* "LBO\x02" clean exit */
#define LANTERN_STATUS_MAGIC_ERR     0x4C424FEEU   /* "LBO\xEE" error */

#define LANTERN_CMD_MAGIC            0x52494721U   /* "RIG!" */

typedef enum {
    RIG_CMD_NONE               = 0,
    RIG_CMD_MOD_LIST           = 1,
    RIG_CMD_MOD_LAUNCH         = 2,   /* arg0 = module index */
    RIG_CMD_MOD_STOP           = 3,   /* stop active module -> return to Home */
    RIG_CMD_JOB_LIST           = 4,
    RIG_CMD_JOB_RESULT         = 5,   /* arg0 = job_id */
    RIG_CMD_KEY_EVENT          = 6,   /* arg0 = button_id, arg1 = pressed(1/0) */
    RIG_CMD_INJECT_EXPORT_FAIL = 7,   /* arg0 = 1/0 */
    RIG_CMD_INJECT_MISSING_REG = 8,   /* arg0 = reg_idx (0xFFFF = clear) */
    RIG_CMD_RECIPE_RUN_SD      = 9,   /* run \DATA\RECIPE.TXT */
    RIG_CMD_RECIPE_RUN_BUF     = 10,  /* run ASCII recipe stored in cmd->payload[] */
    RIG_CMD_FRAME_PROBE        = 11,  /* passive read-only PWCH0 frame probe + vdtime */
    RIG_CMD_RECOVERY_AUDIT     = 12,  /* read-only anchor/GR1/audio/Port2 health JSON */
    RIG_CMD_DUMP_STOP          = 13,  /* request safe stop after current dump chunk */
    RIG_CMD_RT_EXPORT          = 14,  /* fixed OS diagnostics, SD or one USB block */
    RIG_CMD_QUIT               = 99,  /* ordered full shutdown */
} lantern_rig_cmd_t;

typedef struct {
    volatile uint32_t magic;           /* +0x00: LANTERN_STATUS_MAGIC_* */
    volatile uint32_t heartbeat;       /* +0x04 */
    volatile uint32_t uptime_ms;       /* +0x08: 24 MHz CNTVCT ms */
    volatile uint32_t active_mod_id;   /* +0x0C: 0xFFFFFFFF = Home */
    volatile uint32_t active_mod_state;/* +0x10 */
    volatile uint32_t active_jobs;     /* +0x14 */
    volatile uint32_t total_jobs;      /* +0x18 */
    volatile uint32_t dataset_count;   /* +0x1C */
    volatile uint32_t log_len;         /* +0x20 */
    volatile uint32_t loaded_size;     /* +0x24 */
    volatile uint32_t param0;          /* +0x28 */
    volatile uint32_t shell_tskid;     /* +0x2C */
    volatile uint32_t kheap_used;      /* +0x30 */
    volatile uint32_t doom_arena_peak; /* +0x34 */
    volatile uint32_t gr1_hidden;      /* +0x38 */
    volatile uint32_t tsk4302_hooked;  /* +0x3C */
    volatile uint32_t audio_active;    /* +0x40 */
    volatile uint32_t last_cmd_seq;    /* +0x44 */
    volatile int32_t  last_cmd_rc;     /* +0x48 */
    volatile uint32_t exit_code;       /* +0x4C */
    volatile uint32_t anchor_audit_ok; /* +0x50 */
    volatile uint32_t doom_launches;   /* +0x54 */
    volatile uint32_t wb_exports;      /* +0x58 */
    volatile uint32_t err_count;       /* +0x5C */
    volatile uint32_t recipe_runs;     /* +0x60 */
    volatile uint32_t last_frame_status;/* +0x64 */
    volatile uint32_t home_active_ms;  /* +0x68: Home active-mode ms (A9 budget) */
    volatile uint32_t home_idle_ms;    /* +0x6C: Home low-power idle ms (A9 budget) */
    volatile uint32_t audio_cb_hits;   /* +0x70: Audio DMA callback count */
    volatile uint32_t runtime_degraded;/* +0x74: 1 if settle deadline missed (A2) */
    volatile uint32_t dump_active;     /* +0x78: P0 dump active (1=running, 0=idle) */
    volatile uint32_t dump_chunks;     /* +0x7C: P0 completed dump chunks */
    volatile uint64_t dump_bytes;      /* +0x80: P0 bytes written/verified so far */
    volatile uint64_t dump_total;      /* +0x88: P0 total planned dump bytes */
    volatile uint32_t dump_errors;     /* +0x90: P0 dump error count */
    volatile uint32_t dump_eta_ms;     /* +0x94: P0 estimated remaining ms */
    /* Append-only extension. Legacy clients read the original 152 bytes. */
    volatile uint32_t rt_export_version; /* +0x98: LBD1 */
    volatile uint32_t rt_export_bytes;   /* +0x9C */
} lantern_status_page_t;

typedef struct {
    volatile uint32_t magic;            /* +0x00: LANTERN_CMD_MAGIC ("RIG!") */
    volatile uint32_t seq;              /* +0x04: host increments after writing cmd/args/payload */
    volatile uint32_t ack_seq;          /* +0x08: kernel sets = seq when handled */
    volatile uint32_t cmd;              /* +0x0C: lantern_rig_cmd_t */
    volatile uint32_t arg0;             /* +0x10 */
    volatile uint32_t arg1;             /* +0x14 */
    volatile int32_t  result_rc;        /* +0x18: 0 = OK, <0 = error */
    volatile uint32_t result_len;       /* +0x1C: ASCII bytes in result_buf */
    volatile char     result_buf[1024]; /* +0x20: JSON / ASCII response */
    volatile uint32_t payload_len;      /* +0x420: optional recipe payload bytes */
    volatile char     payload[2048];    /* +0x424: host->camera recipe text */
} lantern_cmd_page_t;

_Static_assert(sizeof(lantern_status_page_t) == 160, "status page layout mismatch (update rig.py/rigd.py)");
_Static_assert(sizeof(lantern_status_page_t) <= LANTERN_STATUS_SIZE, "status page > 256B");
_Static_assert(sizeof(lantern_cmd_page_t) <= LANTERN_CMD_SIZE, "cmd page > 3840B");

#endif /* LANTERN_MEM_H */
