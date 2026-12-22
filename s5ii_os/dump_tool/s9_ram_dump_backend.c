/*
 * DC-S9 (MC8259, FW 2.1) storage & MMU backend for ram_dump_core.
 *
 * Memory layout in verified unused scratch RAM (0x1_1E5A_A400 .. 0x1_1E5B_3FFF):
 *   0x1_1E5A_A400 .. 0x1_1E5A_B5FF  code + rodata (<= 4,608 B)
 *   0x1_1E5A_B600 .. 0x1_1E5A_B63F  ram_dump_params_t (64 B, host-written)
 *   0x1_1E5A_B640 .. 0x1_1E5A_B67F  ram_dump_status_t (64 B, camera-written)
 *   0x1_1E5A_B800 .. 0x1_1E5A_B9FF  512 B manifest sector staging buffer
 *   0x1_1E5A_C000 .. 0x1_1E5B_3FFF  32 KiB DMA staging buffer (page-aligned)
 */

#include "ram_dump_core.h"

#define S9_PARAMS_VA         0x11E5AB600ULL
#define S9_STATUS_VA         0x11E5AB640ULL
#define S9_TEXT_BUF_VA       0x11E5AB800ULL
#define S9_TEXT_SECTOR       512U
#define S9_STAGE_VA          0x11E5AC000ULL
#define S9_STAGE_MAX_BYTES   (32U * 1024U)

/* Verified DC-S9 FW 2.1 runtime symbols */
#define S9_FILE_OPEN_VA      0x11CB23F70ULL
#define S9_FILE_WRITE_VA     0x11CB23C50ULL
#define S9_FILE_CLOSE_VA     0x11CB23F30ULL
#define S9_VA_TO_PA_VA       0x10F93CCD0ULL
#define S9_TASK_SLEEP_VA     0x10F959F40ULL

typedef int32_t  (*s9_file_open_fn)(void *handle_buf, const char *path, uint32_t mode, uint32_t flags);
typedef int32_t  (*s9_file_write_fn)(void *handle_buf, uint64_t pa, uint32_t len);
typedef int32_t  (*s9_file_close_fn)(void *handle_buf);
typedef int32_t  (*s9_va_to_pa_fn)(uint64_t va, uint64_t *pa_out);
typedef int32_t  (*s9_task_sleep_fn)(uint32_t ms);

typedef struct {
    uint8_t  handle[2][64];
    uint64_t stage_pa;
    uint32_t stage_cap;
    uint64_t text_pa;
    uint32_t text_pos;
} s9_ctx_t;

static void dcache_clean_range(uint64_t start, uint32_t len)
{
    uint64_t p = start & ~63ULL;
    uint64_t end = start + (uint64_t)len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64ULL;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static int s9_page_is_normal_ram(void *vctx, uint64_t page_va)
{
    uint64_t par;
    (void)vctx;
    __asm__ volatile(
        "at s1e1r, %1\n"
        "isb\n"
        "mrs %0, par_el1\n"
        : "=r"(par)
        : "r"(page_va)
        : "memory"
    );
    if ((par & 1ULL) != 0ULL) return 0;
    if (((par >> 56) & 0xF0ULL) == 0ULL) return 0;
    return 1;
}

static uint32_t s9_init(void *vctx)
{
    s9_ctx_t *ctx = (s9_ctx_t *)vctx;
    s9_va_to_pa_fn v2p = (s9_va_to_pa_fn)S9_VA_TO_PA_VA;
    uint64_t pa0 = 0ULL;
    uint64_t tpa = 0ULL;
    uint32_t i;

    for (i = 0U; i < 64U; i++) {
        ctx->handle[0][i] = 0U;
        ctx->handle[1][i] = 0U;
    }
    ctx->text_pos = 0U;

    /* Verify staging buffer VA->PA translation and 512-byte alignment. */
    if (v2p(S9_STAGE_VA, &pa0) != 0 || pa0 == 0ULL || (pa0 & 511ULL) != 0ULL) {
        return 0xFF10U;
    }
    /* Determine maximal physically contiguous staging window (up to 32 KiB). */
    uint32_t cap = RDMP_PAGE_SIZE;
    while (cap < S9_STAGE_MAX_BYTES) {
        uint64_t p = 0ULL;
        if (v2p(S9_STAGE_VA + (uint64_t)cap, &p) != 0 || p != pa0 + (uint64_t)cap) {
            break;
        }
        cap += RDMP_PAGE_SIZE;
    }
    ctx->stage_pa = pa0;
    ctx->stage_cap = cap;

    if (v2p(S9_TEXT_BUF_VA, &tpa) != 0 || tpa == 0ULL || (tpa & 511ULL) != 0ULL) {
        return 0xFF11U;
    }
    ctx->text_pa = tpa;
    return 0U;
}

static uint32_t s9_file_open(void *vctx, int slot, const char *path)
{
    s9_ctx_t *ctx = (s9_ctx_t *)vctx;
    s9_file_open_fn fn = (s9_file_open_fn)S9_FILE_OPEN_VA;
    for (uint32_t i = 0U; i < 64U; i++) ctx->handle[slot][i] = 0U;
    int32_t rc = fn(ctx->handle[slot], path, 1U, 1U);
    if (rc != 0) return (uint32_t)(rc & 0xFFFF);
    if (ctx->handle[slot][8] == 0U) return 0xFF20U;
    if (slot == 1) ctx->text_pos = 0U;
    return 0U;
}

static uint32_t s9_flush_stage(s9_ctx_t *ctx, int slot, uint32_t len)
{
    s9_file_write_fn fn = (s9_file_write_fn)S9_FILE_WRITE_VA;
    dcache_clean_range(S9_STAGE_VA, len);
    int32_t wrote = fn(ctx->handle[slot], ctx->stage_pa, len);
    if (wrote != (int32_t)len) {
        return (wrote < 0) ? (uint32_t)((-wrote) & 0xFFFF) : 0xFFFFU;
    }
    return 0U;
}

static uint32_t s9_file_write_ram(void *vctx, int slot, uint64_t src_va,
                                  uint32_t len, uint32_t *fnv_io)
{
    s9_ctx_t *ctx = (s9_ctx_t *)vctx;
    uint32_t off = 0U;
    while (off < len) {
        uint32_t piece = len - off;
        if (piece > ctx->stage_cap) piece = ctx->stage_cap;
        const uint64_t *src = (const uint64_t *)(src_va + (uint64_t)off);
        uint64_t *dst = (uint64_t *)S9_STAGE_VA;
        uint32_t words = piece / 8U;
        for (uint32_t i = 0U; i < words; i++) {
            dst[i] = src[i];
        }
        /* Compute FNV-1a over the staged snapshot so disk bytes always match FNV. */
        *fnv_io = ram_dump_fnv_update(*fnv_io, (const uint8_t *)S9_STAGE_VA, piece);
        uint32_t rc = s9_flush_stage(ctx, slot, piece);
        if (rc != 0U) return rc;
        off += piece;
    }
    return 0U;
}

static uint32_t s9_file_write_zeros(void *vctx, int slot, uint32_t len, uint32_t *fnv_io)
{
    s9_ctx_t *ctx = (s9_ctx_t *)vctx;
    uint32_t off = 0U;
    *fnv_io = ram_dump_fnv_zeros(*fnv_io, len);
    while (off < len) {
        uint32_t piece = len - off;
        if (piece > ctx->stage_cap) piece = ctx->stage_cap;
        uint64_t *dst = (uint64_t *)S9_STAGE_VA;
        uint32_t words = piece / 8U;
        for (uint32_t i = 0U; i < words; i++) dst[i] = 0ULL;
        uint32_t rc = s9_flush_stage(ctx, slot, piece);
        if (rc != 0U) return rc;
        off += piece;
    }
    return 0U;
}

static uint32_t s9_flush_text_sector(s9_ctx_t *ctx)
{
    s9_file_write_fn fn = (s9_file_write_fn)S9_FILE_WRITE_VA;
    dcache_clean_range(S9_TEXT_BUF_VA, S9_TEXT_SECTOR);
    int32_t wrote = fn(ctx->handle[1], ctx->text_pa, S9_TEXT_SECTOR);
    ctx->text_pos = 0U;
    if (wrote != (int32_t)S9_TEXT_SECTOR) {
        return (wrote < 0) ? (uint32_t)((-wrote) & 0xFFFF) : 0xFFFFU;
    }
    return 0U;
}

static uint32_t s9_file_write_text(void *vctx, int slot, const char *text, uint32_t len)
{
    s9_ctx_t *ctx = (s9_ctx_t *)vctx;
    uint8_t *buf = (uint8_t *)S9_TEXT_BUF_VA;
    (void)slot;
    for (uint32_t i = 0U; i < len; i++) {
        buf[ctx->text_pos++] = (uint8_t)text[i];
        if (ctx->text_pos == S9_TEXT_SECTOR) {
            uint32_t rc = s9_flush_text_sector(ctx);
            if (rc != 0U) return rc;
        }
    }
    return 0U;
}

static uint32_t s9_file_close(void *vctx, int slot)
{
    s9_ctx_t *ctx = (s9_ctx_t *)vctx;
    s9_file_close_fn fn = (s9_file_close_fn)S9_FILE_CLOSE_VA;
    uint32_t flush_rc = 0U;
    if (slot == 1 && ctx->text_pos > 0U) {
        /* Pad final manifest sector to 512 B with blank LF lines. */
        uint8_t *buf = (uint8_t *)S9_TEXT_BUF_VA;
        while (ctx->text_pos < S9_TEXT_SECTOR) {
            buf[ctx->text_pos++] = (uint8_t)'\n';
        }
        flush_rc = s9_flush_text_sector(ctx);
    }
    int32_t rc = fn(ctx->handle[slot]);
    ctx->handle[slot][8] = 0U;
    if (flush_rc != 0U) return flush_rc;
    return (rc != 0) ? (uint32_t)((rc < 0 ? -rc : rc) & 0xFFFF) : 0U;
}

static void s9_yield_chunk(void *vctx)
{
    s9_task_sleep_fn fn = (s9_task_sleep_fn)S9_TASK_SLEEP_VA;
    (void)vctx;
    (void)fn(1U);
}

static void s9_publish_status(void *vctx, const ram_dump_status_t *st)
{
    const uint32_t *src = (const uint32_t *)st;
    volatile uint32_t *dst = (volatile uint32_t *)S9_STATUS_VA;
    (void)vctx;
    for (uint32_t i = 1U; i < sizeof(ram_dump_status_t) / 4U; i++) {
        dst[i] = src[i];
    }
    __asm__ volatile("dsb sy" ::: "memory");
    dst[0] = src[0];
    dcache_clean_range(S9_STATUS_VA, (uint32_t)sizeof(*st));
}

static const ram_dump_ops_t k_s9_ops = {
    s9_init,
    s9_page_is_normal_ram,
    s9_file_open,
    s9_file_write_ram,
    s9_file_write_zeros,
    s9_file_write_text,
    s9_file_close,
    s9_yield_chunk,
    s9_publish_status,
};

int32_t s9_ram_dump_main(void)
{
    const ram_dump_params_t *params = (const ram_dump_params_t *)S9_PARAMS_VA;
    s9_ctx_t ctx;
    uint32_t st = ram_dump_run(params, &k_s9_ops, &ctx);
    return (st == 0U) ? 0 : -(int32_t)(st & 0x7FFFFFFFU);
}
