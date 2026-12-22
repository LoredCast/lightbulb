#include "ram_dump_core.h"

#define FNV_OFFSET 2166136261U
#define FNV_PRIME  16777619U

uint32_t ram_dump_fnv_update(uint32_t h, const uint8_t *p, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint32_t)p[i];
        h *= FNV_PRIME;
    }
    return h;
}

uint32_t ram_dump_fnv_zeros(uint32_t h, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++) {
        h *= FNV_PRIME;
    }
    return h;
}

#if defined(__GNUC__) || defined(__clang__)
#define RDMP_NOINLINE __attribute__((noinline))
#else
#define RDMP_NOINLINE
#endif

static RDMP_NOINLINE uint32_t fmt_line(char *dst, uint32_t cap, const char *fmt,
                                       const char *s0, const char *s1, const uint64_t *nums)
{
    char *p = dst;
    char *end = dst + cap - 1U;
    int ni = 0;
    while (*fmt && p < end) {
        char c = *fmt++;
        if (c != '%') {
            *p++ = c;
            continue;
        }
        c = *fmt++;
        if (c == 's' || c == 'S') {
            const char *s = (c == 's') ? s0 : s1;
            while (s && *s && p < end) *p++ = *s++;
        } else {
            uint64_t val = nums[ni++];
            int hex = (c == 'x' || c == 'X');
            int min_d = (c == 'X') ? 8 : (c == '2' ? 2 : 1);
            char tmp[20];
            int n = 0;
            do {
                uint32_t d;
                if (hex) {
                    d = (uint32_t)(val & 0xFU);
                    val >>= 4;
                } else {
                    uint64_t q = val / 10ULL;
                    d = (uint32_t)(val - q * 10ULL);
                    val = q;
                }
                tmp[n++] = (char)(d < 10U ? ('0' + d) : ('a' + d - 10U));
            } while ((val > 0 || n < min_d) && n < 16);
            while (n > 0 && p < end) *p++ = tmp[--n];
        }
    }
    *p = '\0';
    return (uint32_t)(p - dst);
}

static uint32_t make_status(uint32_t step, uint32_t rc)
{
    return (step << 16) | (rc & 0xFFFFU);
}

static void zero_status(ram_dump_status_t *st)
{
    uint8_t *p = (uint8_t *)st;
    uint32_t i;
    for (i = 0; i < sizeof(*st); i++) p[i] = 0;
}

uint32_t ram_dump_run(const ram_dump_params_t *params, const ram_dump_ops_t *ops, void *ctx)
{
    ram_dump_status_t st;
    uint32_t chunk_size;
    uint32_t seg_max;
    uint64_t end_va;
    uint32_t rc;
    int seg_open = 0;
    int manifest_open = 0;
    int write_manifest;
    int skip_empty;
    uint32_t seg_idx = 0;
    uint64_t seg_offset = 0;
    uint32_t range_idx = 0;
    int have_prev_chunk = 0;
    uint64_t prev_chunk_end = 0;
    const char *dir_pfx;
    const char *range_base;
    char path[40];
    char short_seg[20];
    char line[192];

    uint32_t fail_step = RDMP_STEP_OK;
    zero_status(&st);
    st.done = RDMP_RUNNING;

    if (!params || !ops || !ops->page_is_normal_ram || !ops->file_open ||
        !ops->file_write_ram || !ops->file_write_zeros || !ops->file_close) {
        rc = 1U;
        fail_step = RDMP_STEP_BAD_PARAMS;
        goto fail;
    }

    /* Validate parameters strictly before touching storage or RAM. */
    end_va = params->start_va + params->total_len;
    chunk_size = params->chunk_size ? params->chunk_size : RDMP_MAX_CHUNK_SIZE;
    seg_max = params->seg_max_bytes ? params->seg_max_bytes : RDMP_DEFAULT_SEG_MAX;

    if (params->magic != RDMP_MAGIC ||
        params->total_len == 0ULL ||
        params->total_len > 0x100000000ULL ||
        ((params->start_va | params->total_len | chunk_size) & (RDMP_PAGE_SIZE - 1U)) != 0ULL ||
        end_va < params->start_va ||
        (params->start_va >> 32) != 1ULL ||
        ((end_va - 1ULL) >> 32) != 1ULL ||
        chunk_size < RDMP_PAGE_SIZE ||
        chunk_size > RDMP_MAX_CHUNK_SIZE ||
        seg_max < chunk_size) {
        rc = 2U;
        fail_step = RDMP_STEP_BAD_PARAMS;
        goto fail;
    }

    dir_pfx = params->dir_prefix;
    range_base = params->range_base[0] ? params->range_base : "ram";

    write_manifest = (params->flags & RDMP_FLAG_WRITE_MANIFEST) != 0U;
    skip_empty = (params->flags & RDMP_FLAG_SKIP_EMPTY_CHUNKS) != 0U;
    st.current_va = params->start_va;
    if (ops->publish_status) ops->publish_status(ctx, &st);

    if (ops->init) {
        rc = ops->init(ctx);
        if (rc != 0U) { fail_step = RDMP_STEP_BACKEND_INIT; goto fail; }
    }

    if (write_manifest) {
        (void)fmt_line(path, sizeof(path), "%sRTDMP.TXT", dir_pfx, (void *)0, (void *)0);
        rc = ops->file_open(ctx, 1, path);
        if (rc != 0U) { fail_step = RDMP_STEP_MANIFEST; goto fail; }
        manifest_open = 1;
    }

    /* Stream chunks across [start_va, end_va). */
    for (uint64_t cur = params->start_va; cur < end_va; ) {
        uint64_t rem = end_va - cur;
        uint32_t clen = (rem > (uint64_t)chunk_size) ? chunk_size : (uint32_t)rem;
        uint32_t valid_pages = 0;
        uint32_t total_pages = clen / RDMP_PAGE_SIZE;
        uint32_t p_idx;

        for (p_idx = 0; p_idx < total_pages; p_idx++) {
            if (ops->page_is_normal_ram(ctx, cur + (uint64_t)p_idx * RDMP_PAGE_SIZE)) {
                valid_pages++;
            }
        }

        if (valid_pages == 0U && skip_empty) {
            st.chunks_skipped++;
            cur += (uint64_t)clen;
            st.current_va = cur;
            if (ops->publish_status) ops->publish_status(ctx, &st);
            continue;
        }

        /* Rotate segment file if needed (max 99 segments: RTDMP00..RTDMP99.BIN). */
        if (seg_open && (seg_offset + (uint64_t)clen > (uint64_t)seg_max)) {
            rc = ops->file_close(ctx, 0);
            seg_open = 0;
            if (rc != 0U) { fail_step = RDMP_STEP_CLOSE; goto fail; }
            seg_idx++;
            seg_offset = 0;
        }

        if (!seg_open) {
            if (seg_idx > 99U) { rc = 0xFFF0U; fail_step = RDMP_STEP_OPEN; goto fail; }
            uint64_t snum = (uint64_t)seg_idx;
            (void)fmt_line(short_seg, sizeof(short_seg), "RTDMP%2.BIN", (void *)0, (void *)0, &snum);
            (void)fmt_line(path, sizeof(path), "%s%S", dir_pfx, short_seg, (void *)0);
            rc = ops->file_open(ctx, 0, path);
            if (rc != 0U) { fail_step = RDMP_STEP_OPEN; goto fail; }
            seg_open = 1;
            seg_offset = 0;
            st.files_created++;
        }

        /* Keep each named range contiguous for Studio import_rt_dump() compatibility. */
        if (have_prev_chunk && cur != prev_chunk_end) {
            range_idx++;
        }

        /* Write chunk in contiguous valid-RAM runs (up to 64 KiB) and zero-filled hole runs. */
        uint32_t fnv = FNV_OFFSET;
        uint32_t chunk_holes = 0;
        p_idx = 0;
        while (p_idx < total_pages) {
            uint64_t pva = cur + (uint64_t)p_idx * RDMP_PAGE_SIZE;
            int valid = ops->page_is_normal_ram(ctx, pva);
            uint32_t run = 1U;
            while (p_idx + run < total_pages && run < 16U) {
                uint64_t nva = cur + (uint64_t)(p_idx + run) * RDMP_PAGE_SIZE;
                if (ops->page_is_normal_ram(ctx, nva) != valid) break;
                run++;
            }
            uint32_t run_bytes = run * RDMP_PAGE_SIZE;
            if (valid) {
                rc = ops->file_write_ram(ctx, 0, pva, run_bytes, &fnv);
            } else {
                chunk_holes += run;
                rc = ops->file_write_zeros(ctx, 0, run_bytes, &fnv);
            }
            if (rc != 0U) { fail_step = RDMP_STEP_WRITE; goto fail; }
            p_idx += run;
        }

        if (write_manifest && ops->file_write_text) {
            uint64_t nums[6] = {
                cur, (uint64_t)clen, (uint64_t)range_idx,
                (uint64_t)fnv, seg_offset, (uint64_t)st.chunks_written
            };
            uint32_t lp = fmt_line(
                line, sizeof(line),
                "file=%s start=0x%x len=0x%x range=%S%u fnv=0x%X offset=0x%x chunk=%u\n",
                short_seg, range_base, nums);
            rc = ops->file_write_text(ctx, 1, line, lp);
            if (rc != 0U) { fail_step = RDMP_STEP_MANIFEST; goto fail; }
            st.manifest_bytes += lp;
        }

        seg_offset += (uint64_t)clen;
        st.bytes_written += (uint64_t)clen;
        st.chunks_written++;
        st.hole_pages += chunk_holes;
        st.last_fnv = fnv;
        have_prev_chunk = 1;
        prev_chunk_end = cur + (uint64_t)clen;
        cur += (uint64_t)clen;
        st.current_va = cur;
        if (ops->publish_status) ops->publish_status(ctx, &st);
        if (ops->yield_chunk) ops->yield_chunk(ctx);
    }

    if (st.chunks_written == 0U) {
        rc = 0U;
        fail_step = RDMP_STEP_NO_PAGES;
        goto fail;
    }

    if (seg_open) {
        rc = ops->file_close(ctx, 0);
        seg_open = 0;
        if (rc != 0U) { fail_step = RDMP_STEP_CLOSE; goto fail; }
    }

    if (manifest_open && ops->file_write_text) {
        uint64_t nums[3] = {
            (uint64_t)st.files_created, (uint64_t)st.chunks_written, st.bytes_written
        };
        uint32_t lp = fmt_line(
            line, sizeof(line),
            "summary files=%u chunks=%u bytes=%u errors=0\n",
            (void *)0, (void *)0, nums);
        rc = ops->file_write_text(ctx, 1, line, lp);
        if (rc != 0U) { fail_step = RDMP_STEP_MANIFEST; goto fail; }
        st.manifest_bytes += lp;
        rc = ops->file_close(ctx, 1);
        manifest_open = 0;
        if (rc != 0U) { fail_step = RDMP_STEP_MANIFEST; goto fail; }
    }

    rc = 0U;
    fail_step = RDMP_STEP_OK;

fail:
    st.status = make_status(fail_step, rc);
    if (seg_open) (void)ops->file_close(ctx, 0);
    if (manifest_open) (void)ops->file_close(ctx, 1);
    st.done = RDMP_DONE;
    if (ops && ops->publish_status) ops->publish_status(ctx, &st);
    return st.status;
}
