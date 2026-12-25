/*
 * Lumix Lightbulb OS — Strictly Read-Only NAND Gap & Service-Mode Latch Probes
 * (kernel/kern_flashprobe.c)
 *
 * SAFETY CONTRACT:
 *   100% READ-ONLY. This file contains ZERO flash-write or flash-erase function
 *   pointers, ZERO MMIO writes, and ZERO DRAM mutations outside its own BSS.
 *   Uses a compact 36 KiB BSS footprint (16 KiB NAND chunk + 4 KiB compare + 16 KiB text)
 *   and streams \DATA\BLK1_RO.BIN via fd writes so it stays well within the 4 MiB slot.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_mem.h"
#include "lb_ssd.h"

/* Read-only NAND HAL entrypoints (FW 3.7 verified; ZERO write/erase symbols). */
#define S5II_NAND_HAL_LOCK_OPEN_VA     0x11DA1C550UL
#define S5II_NAND_HAL_READ_SEC_VA      0x11DA1C610UL
#define S5II_NAND_HAL_UNLOCK_CLOSE_VA  0x11DA1C4E0UL

#define S5II_ANCHOR_LOCK_OPEN          0xA9BE53F3U  /* stp x19, x20, [sp, #-0x20]! */
#define S5II_ANCHOR_READ_SEC           0xA9BC53F3U  /* stp x19, x20, [sp, #-0x40]! */
#define S5II_ANCHOR_UNLOCK_CLOSE       0xA9BF7BF3U  /* stp x19, x30, [sp, #-0x10]! */
#define S5II_STOCK_USERMAIN_BL         0x9400122EU  /* bl 0x10f93cdf0 */

#define FP_BLK_BYTES     0x20000U  /* 128 KiB = 256 sectors */
#define FP_BLK_SECS      256U
#define FP_CHUNK_BYTES   0x4000U   /* 16 KiB = 32 sectors (8 chunks per 128 KiB block) */
#define FP_CHUNK_SECS    32U
#define FP_CHUNKS_PER_BLK 8U

/* Stage-1 cave & hook offsets inside FTL Block 1 (part[0] offset 0..0x1FFFF). */
#define FP_CAVE_OFF      0x11800U  /* VA 0x1_0F93_7600 */
#define FP_CAVE_LEN      2448U     /* 0x1_0F93_7600..0x1_0F93_7F8F */
#define FP_UMAIN_OFF     0x12738U  /* VA 0x1_0F93_8538 */

/* Read-safe GPIO registers (identical to kern_input.c). */
#define FP_GPIO_MAIN_VA  0x0D151000UL
#define FP_GPIO_MAIN_N   26U
#define FP_GPIO_PMC_VA   0x0DFFB000UL
#define FP_GPIO_PMC_N    8U

static uint8_t g_fp_chunk[FP_CHUNK_BYTES] __attribute__((aligned(64)));
static uint8_t g_fp_cmp[4096]             __attribute__((aligned(64)));
static char    g_fp_txt[16384]            __attribute__((aligned(64)));

#ifdef LANTERN_HOST_TEST
static kern_flashprobe_host_read_fn g_host_reader = NULL;

void kern_flashprobe_host_set_reader(kern_flashprobe_host_read_fn fn)
{
    g_host_reader = fn;
}

static bool fp_anchors_ok(void) { return true; }

static int fp_read_secs(uint32_t part_idx, uint32_t sec, uint32_t cnt, uint8_t *dst)
{
    if (!g_host_reader) return -4;
    return g_host_reader(part_idx, sec, cnt, dst);
}
#else
typedef int (*nand_lock_open_fn)(uint32_t wait);
typedef int (*nand_read_sec_fn)(uint32_t sec, uint32_t cnt, void *dst, uint32_t part_idx);
typedef int (*nand_unlock_close_fn)(void);

static bool fp_anchors_ok(void)
{
    uint32_t w0 = 0, w1 = 0, w2 = 0;
    if (kern_inst_copy_mapped((uint8_t *)&w0, S5II_NAND_HAL_LOCK_OPEN_VA, 4) != 0) return false;
    if (kern_inst_copy_mapped((uint8_t *)&w1, S5II_NAND_HAL_READ_SEC_VA, 4) != 0) return false;
    if (kern_inst_copy_mapped((uint8_t *)&w2, S5II_NAND_HAL_UNLOCK_CLOSE_VA, 4) != 0) return false;
    return (w0 == S5II_ANCHOR_LOCK_OPEN &&
            w1 == S5II_ANCHOR_READ_SEC &&
            w2 == S5II_ANCHOR_UNLOCK_CLOSE);
}

static int fp_read_secs(uint32_t part_idx, uint32_t sec, uint32_t cnt, uint8_t *dst)
{
    nand_lock_open_fn    lock_open    = (nand_lock_open_fn)S5II_NAND_HAL_LOCK_OPEN_VA;
    nand_read_sec_fn     read_sec     = (nand_read_sec_fn)S5II_NAND_HAL_READ_SEC_VA;
    nand_unlock_close_fn unlock_close = (nand_unlock_close_fn)S5II_NAND_HAL_UNLOCK_CLOSE_VA;

    int lrc = lock_open(1U);
    if (lrc != 0) return -1000 - lrc;

    int rrc = read_sec(sec, cnt, dst, part_idx);
    (void)unlock_close();
    return rrc;
}
#endif

static uint32_t fp_crc32_upd(uint32_t c, const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        c ^= (uint32_t)buf[i];
        for (int b = 0; b < 8; b++)
            c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
    }
    return c;
}

static uint32_t fp_crc32(const uint8_t *buf, size_t len)
{
    return ~fp_crc32_upd(0xFFFFFFFFU, buf, len);
}

static uint32_t fp_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t fp_hex16(char *out, size_t cap, const uint8_t *p)
{
    return (size_t)snprintf(out, cap,
        "%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
        p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
        p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]);
}

typedef struct {
    const char *name;
    uint32_t    part_idx;
    uint32_t    start_sec;
    uint32_t    block_count;
    uint32_t    ftl_base;
} fp_gap_desc_t;

static const fp_gap_desc_t k_gaps[] = {
    { "part1_tail_blk1_79", 1U, 0x00100U,  79U, 0x0F020000U },
    { "part0_gapA_post_s7", 0U, 0x0EA00U, 124U, 0x01D60000U },
    { "part0_gapB_post_ep", 0U, 0x31A00U,  27U, 0x06360000U },
    { "part0_gapC_post_vk", 0U, 0x47800U,  33U, 0x08F20000U },
    { "part0_gapD_post_gr", 0U, 0x50D00U,  11U, 0x0A1C0000U },
    { "part0_gapE_tail",    0U, 0x77C00U,   3U, 0x0EFA0000U },
};

/* Scan one 128 KiB block across 8 x 16 KiB chunks. Returns 0 if mapped, else first HAL rc. */
static int fp_scan_128k_block(uint32_t part_idx, uint32_t blk_sec,
                              uint32_t *out_non_ff, uint32_t *out_non_zero,
                              uint32_t *out_crc, uint8_t first16[16])
{
    uint32_t nff = 0U, nz = 0U, crc = 0xFFFFFFFFU;
    for (uint32_t c = 0; c < FP_CHUNKS_PER_BLK; c++) {
        int rc = fp_read_secs(part_idx, blk_sec + c * FP_CHUNK_SECS, FP_CHUNK_SECS, g_fp_chunk);
        if (rc != 0) return rc;
        if (c == 0U && first16) memcpy(first16, g_fp_chunk, 16U);
        crc = fp_crc32_upd(crc, g_fp_chunk, FP_CHUNK_BYTES);
        for (size_t i = 0; i < FP_CHUNK_BYTES; i++) {
            if (g_fp_chunk[i] != 0xFFU) nff++;
            if (g_fp_chunk[i] != 0x00U) nz++;
        }
    }
    if (out_non_ff)   *out_non_ff   = nff;
    if (out_non_zero) *out_non_zero = nz;
    if (out_crc)      *out_crc      = ~crc;
    return 0;
}

int kern_flash_gap_probe(char *detail, size_t cap, lantern_progress_cb_t cb, void *ctx)
{
    if (!detail || cap == 0U) return -1;
    detail[0] = '\0';

    if (kern_movie_active()) {
        snprintf(detail, cap, "Stop SSD movie recording first");
        return -16;
    }
    if (!fp_anchors_ok()) {
        snprintf(detail, cap, "NAND HAL anchors mismatch (not FW 3.7)");
        return -14;
    }

    uint32_t total_blocks = 2U;
    for (size_t g = 0; g < sizeof(k_gaps) / sizeof(k_gaps[0]); g++)
        total_blocks += k_gaps[g].block_count;
    uint32_t done_blocks = 0U;

    size_t pos = 0U;
    const size_t tcap = sizeof(g_fp_txt);
    pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
        "SCHEMA=flashprobe-v1\n"
        "MODE=READ_ONLY\n"
        "HAL_ANCHORS=OK (lock=0x%lx read=0x%lx unlock=0x%lx)\n"
        "NOTE=part[0] adds +0x20000 FTL shift; rc!=0 on unmapped FTL LBNs (L2P==0xFFFF)\n\n",
        (unsigned long)S5II_NAND_HAL_LOCK_OPEN_VA,
        (unsigned long)S5II_NAND_HAL_READ_SEC_VA,
        (unsigned long)S5II_NAND_HAL_UNLOCK_CLOSE_VA);

    /* 1. FTL Block 1 (part[0] sec 0..255 = Boot Header + Stage-1 head), streamed in 8 x 16 KiB chunks */
    if (cb) cb(done_blocks, total_blocks, ctx);
    int blk1_rc = 0, blk1_save_rc = -1;
    uint32_t blk1_crc = 0xFFFFFFFFU, cave_nz = 0U, umain_word = 0U;
    uint32_t ram_diffs = 0U, ram_holes = 0U, sram_diffs = 0U, sram_holes = 0U;
    uint8_t blk1_first16[16];
    memset(blk1_first16, 0, sizeof(blk1_first16));

    char bpath[64];
    int bfd = kern_broker_file_open("\\DATA\\BLK1_RO.BIN", LANTERN_FMODE_WRITE, bpath, sizeof(bpath));
    if (bfd >= 1) blk1_save_rc = 0;

    for (uint32_t c = 0; c < FP_CHUNKS_PER_BLK; c++) {
        uint32_t chunk_off = c * FP_CHUNK_BYTES;
        int rc = fp_read_secs(0U, c * FP_CHUNK_SECS, FP_CHUNK_SECS, g_fp_chunk);
        if (rc != 0) { blk1_rc = rc; break; }
        if (c == 0U) memcpy(blk1_first16, g_fp_chunk, 16U);
        blk1_crc = fp_crc32_upd(blk1_crc, g_fp_chunk, FP_CHUNK_BYTES);

        if (bfd >= 1 && blk1_save_rc == 0) {
            size_t wrote = 0U;
            int wrc = kern_broker_file_write_fd(bfd, g_fp_chunk, FP_CHUNK_BYTES, &wrote);
            if (wrc != 0 || wrote != FP_CHUNK_BYTES) blk1_save_rc = wrc ? wrc : -6;
        }

        /* Check cave (0x11800..0x1218F) & usermain word (0x12738) */
        for (uint32_t i = 0; i < FP_CHUNK_BYTES; i++) {
            uint32_t off = chunk_off + i;
            if (off >= FP_CAVE_OFF && off < FP_CAVE_OFF + FP_CAVE_LEN) {
                if (g_fp_chunk[i] != 0U) cave_nz++;
            }
        }
        if (FP_UMAIN_OFF >= chunk_off && FP_UMAIN_OFF + 4U <= chunk_off + FP_CHUNK_BYTES)
            umain_word = fp_u32le(g_fp_chunk + (FP_UMAIN_OFF - chunk_off));

        /* Compare bytes 0..0xFF against Boot SRAM 0x0840_C990 */
        if (c == 0U) {
            sram_holes = kern_inst_copy_mapped(g_fp_cmp, 0x0840C990ULL, 256U);
            if (sram_holes == 0U) {
                for (uint32_t i = 0; i < 256U; i++) {
                    if (g_fp_chunk[i] != g_fp_cmp[i]) sram_diffs++;
                }
            }
        }

        /* Compare bytes 0x200..0x1FFFF against live Stage-1 RAM 0x1_0F92_6000 */
        for (uint32_t sub = 0; sub < FP_CHUNK_BYTES; sub += sizeof(g_fp_cmp)) {
            uint32_t off = chunk_off + sub;
            uint32_t skip = (off == 0U) ? 0x200U : 0U;
            uint32_t n = (uint32_t)sizeof(g_fp_cmp) - skip;
            uint64_t ram_va = 0x10F926000ULL + (uint64_t)(off + skip - 0x200U);
            uint32_t h = kern_inst_copy_mapped(g_fp_cmp, ram_va, n);
            ram_holes += h;
            if (h == 0U) {
                for (uint32_t i = 0; i < n; i++) {
                    if (g_fp_chunk[sub + skip + i] != g_fp_cmp[i]) ram_diffs++;
                }
            }
        }
    }
    if (bfd >= 1) {
        int crc = kern_broker_file_close(bfd);
        if (blk1_save_rc == 0 && crc != 0) blk1_save_rc = crc;
    }
    blk1_crc = ~blk1_crc;
    done_blocks++;
    if (cb) cb(done_blocks, total_blocks, ctx);

    if (blk1_rc == 0) {
        char h16[64];
        fp_hex16(h16, sizeof(h16), blk1_first16);
        pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
            "[FTL_BLOCK_1] part[0]+0x00000000 (FTL 0x00020000..0x0003FFFF, 128 KiB)\n"
            "  read_rc=0 crc32=0x%08x backup_rc=%d (\\DATA\\BLK1_RO.BIN)\n"
            "  first16=%s\n"
            "  stage1_cave_0x11800_2448B_nonzero=%u (%s)\n"
            "  usermain_0x12738_word=0x%08x (stock=0x%08x -> %s)\n"
            "  vs_live_ram_0x10F926000_diffs=%u (ram_holes=%u; warm stub adds diffs if active)\n"
            "  vs_boot_sram_0x0840C990_256B_diffs=%u (sram_holes=%u)\n\n",
            (unsigned)blk1_crc, blk1_save_rc, h16,
            (unsigned)cave_nz, (cave_nz == 0U) ? "CLEAN_ZERO" : "NON_ZERO!",
            (unsigned)umain_word, (unsigned)S5II_STOCK_USERMAIN_BL,
            (umain_word == S5II_STOCK_USERMAIN_BL) ? "STOCK_MATCH" : "DIFFERS!",
            (unsigned)ram_diffs, (unsigned)ram_holes,
            (unsigned)sram_diffs, (unsigned)sram_holes);
    } else {
        pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
            "[FTL_BLOCK_1] READ FAILED rc=%d\n\n", blk1_rc);
    }

    /* 2. part[1] Block 0 (loader1 LPDDR4 quickboot training cache) */
    uint32_t p1_nff = 0U, p1_nz = 0U, p1_crc = 0U;
    uint8_t p1_f16[16];
    memset(p1_f16, 0, sizeof(p1_f16));
    int p1b0_rc = fp_scan_128k_block(1U, 0U, &p1_nff, &p1_nz, &p1_crc, p1_f16);
    done_blocks++;
    if (cb) cb(done_blocks, total_blocks, ctx);
    if (p1b0_rc == 0) {
        char h16[64];
        fp_hex16(h16, sizeof(h16), p1_f16);
        pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
            "[PART1_BLK0_DDR_TRAIN] part[1]+0x00000000 (FTL 0x0F000000..0x0F01FFFF)\n"
            "  read_rc=0 non_ff=%u non_zero=%u crc32=0x%08x first16=%s\n\n",
            (unsigned)p1_nff, (unsigned)p1_nz, (unsigned)p1_crc, h16);
    } else {
        pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
            "[PART1_BLK0_DDR_TRAIN] read_rc=%d (unmapped or error)\n\n", p1b0_rc);
    }

    /* 3. Scan part[1] tail (blocks 1..79) + all 5 unreferenced part[0] gaps */
    uint32_t p1_tail_free = 0U, total_data_blocks = 0U;

    for (size_t g = 0; g < sizeof(k_gaps) / sizeof(k_gaps[0]); g++) {
        const fp_gap_desc_t *gd = &k_gaps[g];
        uint32_t c_unmap = 0U, c_ff = 0U, c_zero = 0U, c_data = 0U;
        int first_err_rc = 0;
        uint32_t data_logged = 0U;

        if (pos + 220U < tcap) {
            pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
                "[GAP %s] part[%u] sec=0x%x blocks=%u ftl=0x%08x..0x%08x\n",
                gd->name, (unsigned)gd->part_idx, (unsigned)gd->start_sec,
                (unsigned)gd->block_count, (unsigned)gd->ftl_base,
                (unsigned)(gd->ftl_base + gd->block_count * FP_BLK_BYTES - 1U));
        }

        for (uint32_t b = 0; b < gd->block_count; b++) {
            uint32_t nff = 0U, nz = 0U, bcrc = 0U;
            uint8_t f16[16];
            int rc = fp_scan_128k_block(gd->part_idx, gd->start_sec + b * FP_BLK_SECS,
                                        &nff, &nz, &bcrc, f16);
            if (rc != 0) {
                c_unmap++;
                if (first_err_rc == 0) first_err_rc = rc;
            } else if (nff == 0U) {
                c_ff++;
            } else if (nz == 0U) {
                c_zero++;
            } else {
                c_data++;
                if (data_logged < 8U && pos + 160U < tcap) {
                    char h16[64];
                    fp_hex16(h16, sizeof(h16), f16);
                    pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
                        "  DATA blk+%u ftl=0x%08x non_ff=%u crc=0x%08x first16=%s\n",
                        (unsigned)b, (unsigned)(gd->ftl_base + b * FP_BLK_BYTES),
                        (unsigned)nff, (unsigned)bcrc, h16);
                    data_logged++;
                }
            }
            done_blocks++;
            if (cb && ((b & 3U) == 3U || b + 1U == gd->block_count))
                cb(done_blocks, total_blocks, ctx);
#ifndef LANTERN_HOST_TEST
            if ((b & 7U) == 7U) kern_disp_anti_clear_tick();
#endif
        }

        if (g == 0U) p1_tail_free = c_unmap + c_ff;
        total_data_blocks += c_data + c_zero;

        if (pos + 160U < tcap) {
            pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
                "  SUMMARY unmapped=%u (rc=%d) all_ff=%u all_zero=%u data=%u\n\n",
                (unsigned)c_unmap, first_err_rc, (unsigned)c_ff,
                (unsigned)c_zero, (unsigned)c_data);
        }
    }

    char out_path[64];
    int wrc = kern_broker_file_write("\\DATA\\FLASHPRB.TXT", g_fp_txt, pos,
                                     out_path, sizeof(out_path));
    if (wrc != 0) {
        snprintf(detail, cap, "FLASHPRB write failed (%d)", wrc);
        return wrc;
    }

    snprintf(detail, cap, "BLK1:%s cave:%u p1tail:%u/79free data:%u -> FLASHPRB.TXT",
             (blk1_rc == 0 && umain_word == S5II_STOCK_USERMAIN_BL) ? "OK" : "CHK",
             (unsigned)cave_nz, (unsigned)p1_tail_free, (unsigned)total_data_blocks);
    return (blk1_rc == 0) ? 0 : -5;
}

/* ============================================================================
 * Probe 2: Strictly Read-Only Service Mode & Hardware Boot-Latch / GPIO Probe
 * ============================================================================ */

static size_t fp_dump_u32_window(char *dst, size_t cap, const char *label,
                                 uint64_t va, uint32_t words)
{
    uint32_t buf[24];
    if (words > 24U) words = 24U;
    uint32_t holes = kern_inst_copy_mapped((uint8_t *)buf, va, (size_t)words * 4U);
    size_t n = (size_t)snprintf(dst, cap, "[%s] va=0x%llx holes=%u\n",
                                label, (unsigned long long)va, (unsigned)holes);
    for (uint32_t i = 0; i < words && n + 64U < cap; i += 4U) {
        n += (size_t)snprintf(dst + n, cap - n, "  +0x%02x: %08x %08x %08x %08x\n",
                              (unsigned)(i * 4U),
                              (unsigned)(i + 0U < words ? buf[i + 0U] : 0U),
                              (unsigned)(i + 1U < words ? buf[i + 1U] : 0U),
                              (unsigned)(i + 2U < words ? buf[i + 2U] : 0U),
                              (unsigned)(i + 3U < words ? buf[i + 3U] : 0U));
    }
    return n;
}

static size_t fp_hash_bss_window(char *dst, size_t cap, const char *label,
                                 uint64_t base_va, uint32_t pages_256b)
{
    uint8_t pg[256];
    size_t n = (size_t)snprintf(dst, cap, "[BSS_CRC256 %s] base=0x%llx pages=%u\n",
                                label, (unsigned long long)base_va, (unsigned)pages_256b);
    for (uint32_t p = 0; p < pages_256b && n + 64U < cap; p++) {
        uint64_t va = base_va + (uint64_t)p * 256ULL;
        uint32_t holes = kern_inst_copy_mapped(pg, va, sizeof(pg));
        uint32_t nz = 0U;
        for (size_t i = 0; i < sizeof(pg); i++) {
            if (pg[i] != 0U) nz++;
        }
        if (nz == 0U && holes == 0U) continue;
        n += (size_t)snprintf(dst + n, cap - n, "  0x%llx nz=%u h=%u crc=%08x\n",
                              (unsigned long long)va, (unsigned)nz, (unsigned)holes,
                              (unsigned)fp_crc32(pg, sizeof(pg)));
    }
    return n;
}

int kern_svc_latch_probe(char *detail, size_t cap)
{
    if (!detail || cap == 0U) return -1;
    detail[0] = '\0';

    size_t pos = 0U;
    const size_t tcap = sizeof(g_fp_txt);
    uint32_t k19[3] = {0, 0, 0};
    kern_input_raw_banks(k19);

    pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos,
        "SCHEMA=svcprobe-v1\n"
        "MODE=READ_ONLY\n"
        "UPTIME_MS=%u\n"
        "K19_BANKS=0x%08x 0x%08x 0x%08x\n"
        "# Run once after Service Mode (PLAYBACK+AF-ON) boot and once after Normal boot,\n"
        "# then diff SVCPRB00.TXT vs SVCPRB01.TXT to locate the pre-USB Service Mode latch.\n\n",
        (unsigned)kern_time_ms(),
        (unsigned)k19[0], (unsigned)k19[1], (unsigned)k19[2]);

    /* 1. All 34 proven read-safe GPIO data registers */
    pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos, "[GPIO_MAIN 0x0D151000..1064]\n");
    for (uint32_t i = 0; i < FP_GPIO_MAIN_N && pos + 48U < tcap; i++) {
        uint32_t v = lantern_mmio_read32(FP_GPIO_MAIN_VA + 4UL * i);
        pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos, "  0x%08x = 0x%08x\n",
                                (unsigned)(FP_GPIO_MAIN_VA + 4UL * i), (unsigned)v);
    }
    pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos, "[GPIO_PMC 0x0DFFB000..B01C]\n");
    for (uint32_t i = 0; i < FP_GPIO_PMC_N && pos + 48U < tcap; i++) {
        uint32_t v = lantern_mmio_read32(FP_GPIO_PMC_VA + 4UL * i);
        pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos, "  0x%08x = 0x%08x\n",
                                (unsigned)(FP_GPIO_PMC_VA + 4UL * i), (unsigned)v);
    }
    pos += (size_t)snprintf(g_fp_txt + pos, tcap - pos, "\n");

    /* 2. Key USB, Boot SRAM, Stage-1, SVCWIN, and RTOS mode state windows */
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "BOOT_SRAM_DDR",   0x084006C0ULL,  8U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "BOOT_SRAM_C980",  0x0840C980ULL,  8U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "STAGE1_WARM_ST",  0x10F937BE0ULL, 8U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "STAGE1_UMAIN",    0x10F938520ULL, 8U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "DFS_TRANSPORT",   0x10FA4B260ULL, 8U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "DFS_VOL_TBL",     0x115D48A30ULL, 8U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "EEP_SAVE_FLAGS",  0x115D9B110ULL, 12U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "EVM_USBIF",       0x1160B8840ULL, 24U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "APP_BOOTMODE",    0x116D2BD90ULL, 12U);
    pos += fp_dump_u32_window(g_fp_txt + pos, tcap - pos, "SVCWIN_OP66",     0x11FCF02C0ULL, 8U);

    /* 3. Compact 256 B page-hash map of high-value RTOS USB/mode BSS windows */
    pos += fp_hash_bss_window(g_fp_txt + pos, tcap - pos, "EVM_USB_AREA",   0x1160B8000ULL, 64U);
    pos += fp_hash_bss_window(g_fp_txt + pos, tcap - pos, "BOOTMODE_AREA",  0x116D2A000ULL, 64U);
    pos += fp_hash_bss_window(g_fp_txt + pos, tcap - pos, "SVC_STATE_AREA", 0x115D9A000ULL, 64U);

    /* Write to next free slot \DATA\SVCPRB00.TXT .. SVCPRB99.TXT */
    char path[32], actual[64];
    int slot = -1;
    for (int i = 0; i < 100; i++) {
        bool exists = false;
        snprintf(path, sizeof(path), "\\DATA\\SVCPRB%02d.TXT", i);
        if (kern_broker_file_has_size(path, 0ULL, &exists) == 0 && !exists) {
            slot = i;
            break;
        }
    }
    if (slot < 0) snprintf(path, sizeof(path), "\\DATA\\SVCPRB99.TXT");

    int wrc = kern_broker_file_write(path, g_fp_txt, pos, actual, sizeof(actual));
    if (wrc != 0) {
        snprintf(detail, cap, "SVCPROBE write failed (%d)", wrc);
        return wrc;
    }

    uint32_t usb_sess = 0U;
    (void)kern_inst_copy_mapped((uint8_t *)&usb_sess, 0x1160B8850ULL, 4U);
    snprintf(detail, cap, "Saved %s (%u B, usb=%u, k19=%x)",
             path + 6, (unsigned)pos, (unsigned)usb_sess, (unsigned)k19[0]);
    return 0;
}
