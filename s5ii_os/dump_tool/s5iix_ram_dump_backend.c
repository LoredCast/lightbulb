/*
 * DC-S5 IIX (MC8223X, FW 2.7) storage & MMU backend for ram_dump_core.
 *
 * Cave layout (0x1_1FC1_6400 .. 0x1_1FC1_6FFF, 3,072 bytes):
 *   0x1_1FC1_6400 .. 0x1_1FC1_6F7F  code + rodata (<= 2,944 B)
 *   0x1_1FC1_6F80 .. 0x1_1FC1_6FBF  ram_dump_params_t (64 B, host-written)
 *   0x1_1FC1_6FC0 .. 0x1_1FC1_6FFF  ram_dump_status_t (64 B, camera-written)
 */

#include "ram_dump_core.h"

#define S5IIX_CAVE_BASE       0x11FC16400ULL
#define S5IIX_PARAMS_UNC_VA   0x41FC16F80ULL
#define S5IIX_STATUS_UNC_VA   0x41FC16FC0ULL

/* Verified DC-S5 IIX FW 2.7 DFS symbols */
#define S5IIX_DFS_OPEN_VA     0x11CF35F90ULL
/* The earlier function at 0x11CF36240 is DFS_Read (command 0x0A).
 * Both start with the same stack allocation. DFS_Write dispatches 0x0C. */
#define S5IIX_DFS_WRITE_VA    0x11CF36400ULL
#define S5IIX_DFS_CLOSE_VA    0x11CF36110ULL
#define S5IIX_DFS_GETVOL_VA   0x11CF38C70ULL
#define S5IIX_VOL_A_TBL_VA    0x115D48B78ULL

typedef uint32_t (*dfs_open_fn)(uint64_t vol, uint64_t *fh_out, const char *path,
                                uint32_t mode, uint32_t flags, void *cb);
typedef uint32_t (*dfs_write_fn)(uint64_t fh, const void *buf, uint32_t len,
                                 uint32_t *written_out, uint32_t flags, void *cb);
typedef uint32_t (*dfs_close_fn)(uint64_t fh, void *cb);
typedef uint32_t (*dfs_getvol_fn)(uint32_t vol_id, uint64_t *vol_out);

typedef struct {
    uint64_t vol_handle;
    uint64_t fh[2];
} s5iix_ctx_t;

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

static int s5iix_page_is_normal_ram(void *vctx, uint64_t page_va)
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

static uint32_t s5iix_init(void *vctx)
{
    s5iix_ctx_t *ctx = (s5iix_ctx_t *)vctx;
    uint64_t vol = *(volatile uint64_t *)S5IIX_VOL_A_TBL_VA;
    if (vol == 0ULL) {
        dfs_getvol_fn getvol = (dfs_getvol_fn)S5IIX_DFS_GETVOL_VA;
        uint32_t rc = getvol(1U, &vol) & 0xFFFFU;
        if (rc != 0U || vol == 0ULL) {
            return rc ? rc : 0xFF01U;
        }
    }
    ctx->vol_handle = vol;
    ctx->fh[0] = 0ULL;
    ctx->fh[1] = 0ULL;
    return 0U;
}

static uint32_t s5iix_file_open(void *vctx, int slot, const char *path)
{
    s5iix_ctx_t *ctx = (s5iix_ctx_t *)vctx;
    dfs_open_fn fn = (dfs_open_fn)S5IIX_DFS_OPEN_VA;
    uint64_t fh = 0ULL;
    uint32_t rc = fn(ctx->vol_handle, &fh, path, 1U, 3U, (void *)0) & 0xFFFFU;
    if (rc != 0U) return rc;
    ctx->fh[slot] = fh;
    return 0U;
}

static uint32_t s5iix_dfs_write_exact(uint64_t fh, uint64_t buf_va, uint32_t len)
{
    dfs_write_fn fn = (dfs_write_fn)S5IIX_DFS_WRITE_VA;
    uint32_t written = 0U;
    dcache_clean_range(buf_va, len);
    uint32_t rc = fn(fh, (const void *)buf_va, len, &written, 0U, (void *)0) & 0xFFFFU;
    if (rc != 0U) return rc;
    if (written != len) return 0xFFFFU;
    return 0U;
}

static uint32_t s5iix_file_write_ram(void *vctx, int slot, uint64_t src_va,
                                     uint32_t len, uint32_t *fnv_io)
{
    s5iix_ctx_t *ctx = (s5iix_ctx_t *)vctx;
    *fnv_io = ram_dump_fnv_update(*fnv_io, (const uint8_t *)src_va, len);
    return s5iix_dfs_write_exact(ctx->fh[slot], src_va, len);
}

static uint32_t s5iix_file_write_zeros(void *vctx, int slot, uint32_t len, uint32_t *fnv_io)
{
    s5iix_ctx_t *ctx = (s5iix_ctx_t *)vctx;
    uint64_t zbuf[8] __attribute__((aligned(64)));
    for (uint32_t i = 0U; i < 8U; i++) zbuf[i] = 0ULL;
    uint32_t rem = len;
    *fnv_io = ram_dump_fnv_zeros(*fnv_io, len);
    while (rem > 0U) {
        uint32_t piece = (rem > 64U) ? 64U : rem;
        uint32_t rc = s5iix_dfs_write_exact(ctx->fh[slot], (uint64_t)zbuf, piece);
        if (rc != 0U) return rc;
        rem -= piece;
    }
    return 0U;
}

static uint32_t s5iix_file_write_text(void *vctx, int slot, const char *text, uint32_t len)
{
    s5iix_ctx_t *ctx = (s5iix_ctx_t *)vctx;
    return s5iix_dfs_write_exact(ctx->fh[slot], (uint64_t)text, len);
}

static uint32_t s5iix_file_close(void *vctx, int slot)
{
    s5iix_ctx_t *ctx = (s5iix_ctx_t *)vctx;
    dfs_close_fn fn = (dfs_close_fn)S5IIX_DFS_CLOSE_VA;
    uint32_t rc = fn(ctx->fh[slot], (void *)0) & 0xFFFFU;
    ctx->fh[slot] = 0ULL;
    return rc;
}

static void s5iix_publish_status(void *vctx, const ram_dump_status_t *st)
{
    /* Single 32-bit stores only on uncached 0x4_ view (never stp). */
    const uint32_t *src = (const uint32_t *)st;
    volatile uint32_t *dst = (volatile uint32_t *)S5IIX_STATUS_UNC_VA;
    (void)vctx;
    /* Write fields 1..15 first, then field 0 (done marker) last. */
    for (uint32_t i = 1U; i < sizeof(ram_dump_status_t) / 4U; i++) {
        dst[i] = src[i];
    }
    __asm__ volatile("dsb sy" ::: "memory");
    dst[0] = src[0];
    __asm__ volatile("dsb sy" ::: "memory");
}

static const ram_dump_ops_t k_s5iix_ops = {
    s5iix_init,
    s5iix_page_is_normal_ram,
    s5iix_file_open,
    s5iix_file_write_ram,
    s5iix_file_write_zeros,
    s5iix_file_write_text,
    s5iix_file_close,
    (void *)0,
    s5iix_publish_status,
};

void s5iix_ram_dump_main(void)
{
    union {
        ram_dump_params_t p;
        uint32_t w[sizeof(ram_dump_params_t) / 4U];
    } u;
    volatile uint32_t *src = (volatile uint32_t *)S5IIX_PARAMS_UNC_VA;
    for (uint32_t i = 0U; i < sizeof(ram_dump_params_t) / 4U; i++) {
        u.w[i] = src[i];
    }
    u.p.dir_prefix[15] = '\0';
    u.p.range_base[7] = '\0';

    s5iix_ctx_t ctx;
    (void)ram_dump_run(&u.p, &k_s5iix_ops, &ctx);
}
