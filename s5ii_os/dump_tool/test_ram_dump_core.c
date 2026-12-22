#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ram_dump_core.h"

#define MOCK_BASE_VA   0x110000000ULL
#define MOCK_PAGES     128U   /* 512 KiB simulated VA window */
#define MOCK_RAM_BYTES (MOCK_PAGES * RDMP_PAGE_SIZE)
#define MAX_FILES      16U

typedef struct {
    char     path[64];
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    int      open;
    int      closed;
} mock_file_t;

typedef struct {
    uint8_t      ram[MOCK_RAM_BYTES];
    uint8_t      page_valid[MOCK_PAGES];
    uint32_t     touched_invalid;
    mock_file_t  files[MAX_FILES];
    uint32_t     nfiles;
    int          slot_file[2];
    uint32_t     init_rc;
    uint32_t     open_fail_slot;   /* 1-based slot to fail, 0 = none */
    uint32_t     write_fail_at;    /* 1-based write call to fail, 0 = none */
    uint32_t     write_calls;
    uint32_t     close_fail_slot;  /* 1-based slot to fail, 0 = none */
    uint32_t     yields;
    ram_dump_status_t last_status;
    uint32_t     status_updates;
} mock_ctx_t;

static void mock_init_ctx(mock_ctx_t *m)
{
    memset(m, 0, sizeof(*m));
    m->slot_file[0] = -1;
    m->slot_file[1] = -1;
    uint32_t x = 0x12345678U;
    for (uint32_t i = 0; i < MOCK_RAM_BYTES; i++) {
        x = x * 1664525U + 1013904223U;
        m->ram[i] = (uint8_t)(x >> 24);
    }
    for (uint32_t p = 0; p < MOCK_PAGES; p++) m->page_valid[p] = 1U;
}

static void mock_free_ctx(mock_ctx_t *m)
{
    for (uint32_t i = 0; i < m->nfiles; i++) {
        free(m->files[i].data);
        m->files[i].data = NULL;
    }
}

static uint32_t cb_init(void *v)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    return m->init_rc;
}

static int cb_page_valid(void *v, uint64_t va)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    if (va < MOCK_BASE_VA || va >= MOCK_BASE_VA + MOCK_RAM_BYTES) return 0;
    uint32_t idx = (uint32_t)((va - MOCK_BASE_VA) / RDMP_PAGE_SIZE);
    return m->page_valid[idx] != 0U;
}

static uint32_t cb_open(void *v, int slot, const char *path)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    if (m->open_fail_slot == (uint32_t)(slot + 1)) return 0x0021U;
    assert(m->nfiles < MAX_FILES);
    mock_file_t *f = &m->files[m->nfiles];
    memset(f, 0, sizeof(*f));
    strncpy(f->path, path, sizeof(f->path) - 1U);
    f->open = 1;
    m->slot_file[slot] = (int)m->nfiles;
    m->nfiles++;
    return 0U;
}

static void file_append(mock_file_t *f, const uint8_t *buf, uint32_t len)
{
    if (f->len + len > f->cap) {
        uint32_t ncap = f->cap ? f->cap * 2U : 4096U;
        while (ncap < f->len + len) ncap *= 2U;
        f->data = (uint8_t *)realloc(f->data, ncap);
        assert(f->data != NULL);
        f->cap = ncap;
    }
    memcpy(f->data + f->len, buf, len);
    f->len += len;
}

static uint32_t cb_write_ram(void *v, int slot, uint64_t src_va, uint32_t len, uint32_t *fnv_io)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    m->write_calls++;
    if (m->write_fail_at && m->write_calls == m->write_fail_at) return 0x0099U;
    assert(m->slot_file[slot] >= 0);
    assert(src_va >= MOCK_BASE_VA && src_va + len <= MOCK_BASE_VA + MOCK_RAM_BYTES);
    uint32_t off = (uint32_t)(src_va - MOCK_BASE_VA);
    for (uint32_t p = off / RDMP_PAGE_SIZE; p < (off + len) / RDMP_PAGE_SIZE; p++) {
        if (!m->page_valid[p]) m->touched_invalid++;
    }
    *fnv_io = ram_dump_fnv_update(*fnv_io, m->ram + off, len);
    file_append(&m->files[m->slot_file[slot]], m->ram + off, len);
    return 0U;
}

static uint32_t cb_write_zeros(void *v, int slot, uint32_t len, uint32_t *fnv_io)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    m->write_calls++;
    if (m->write_fail_at && m->write_calls == m->write_fail_at) return 0x0088U;
    assert(m->slot_file[slot] >= 0);
    *fnv_io = ram_dump_fnv_zeros(*fnv_io, len);
    uint8_t *z = (uint8_t *)calloc(1, len);
    assert(z != NULL);
    file_append(&m->files[m->slot_file[slot]], z, len);
    free(z);
    return 0U;
}

static uint32_t cb_write_text(void *v, int slot, const char *text, uint32_t len)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    assert(m->slot_file[slot] >= 0);
    file_append(&m->files[m->slot_file[slot]], (const uint8_t *)text, len);
    return 0U;
}

static uint32_t cb_close(void *v, int slot)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    assert(m->slot_file[slot] >= 0);
    mock_file_t *f = &m->files[m->slot_file[slot]];
    f->open = 0;
    f->closed++;
    m->slot_file[slot] = -1;
    if (m->close_fail_slot == (uint32_t)(slot + 1)) return 0x0005U;
    return 0U;
}

static void cb_yield(void *v)
{
    ((mock_ctx_t *)v)->yields++;
}

static void cb_status(void *v, const ram_dump_status_t *st)
{
    mock_ctx_t *m = (mock_ctx_t *)v;
    m->last_status = *st;
    m->status_updates++;
}

static const ram_dump_ops_t k_mock_ops = {
    cb_init, cb_page_valid, cb_open, cb_write_ram, cb_write_zeros,
    cb_write_text, cb_close, cb_yield, cb_status,
};

static mock_file_t *find_file(mock_ctx_t *m, const char *path)
{
    for (uint32_t i = 0; i < m->nfiles; i++) {
        if (strcmp(m->files[i].path, path) == 0) return &m->files[i];
    }
    return NULL;
}

static void test_clean_and_rotation_and_holes(const char *export_dir)
{
    mock_ctx_t m;
    mock_init_ctx(&m);

    /* Chunk size = 64 KiB (16 pages), total = 512 KiB (8 chunks):
     *   chunk 0: valid (16 pages)
     *   chunk 1: mixed (page 3 & page 10 are holes -> 2 zero-filled pages)
     *   chunk 2: completely unmapped -> skipped, triggers range ram0 -> ram1
     *   chunk 3: valid (16 pages)
     *   chunk 4: valid (16 pages) -> rotates to RTDMP01.BIN (seg_max = 192 KiB)
     *   chunk 5..7: valid (16 pages each)
     */
    m.page_valid[16 + 3] = 0U;
    m.page_valid[16 + 10] = 0U;
    for (uint32_t p = 32; p < 48; p++) m.page_valid[p] = 0U;

    ram_dump_params_t p;
    memset(&p, 0, sizeof(p));
    p.magic = RDMP_MAGIC;
    p.flags = RDMP_FLAG_SKIP_EMPTY_CHUNKS | RDMP_FLAG_WRITE_MANIFEST;
    p.start_va = MOCK_BASE_VA;
    p.total_len = MOCK_RAM_BYTES;
    p.chunk_size = 64U * 1024U;
    p.seg_max_bytes = 192U * 1024U; /* 3 chunks per segment -> 7 written chunks across 3 files */
    strcpy(p.dir_prefix, "\\");
    strcpy(p.range_base, "ram");

    uint32_t rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert(rc == 0U);
    assert(m.touched_invalid == 0U);
    assert(m.last_status.done == RDMP_DONE);
    assert(m.last_status.status == 0U);
    assert(m.last_status.chunks_written == 7U);
    assert(m.last_status.chunks_skipped == 1U);
    assert(m.last_status.hole_pages == 2U);
    assert(m.last_status.files_created == 3U);
    assert(m.last_status.bytes_written == 7ULL * 64ULL * 1024ULL);
    assert(m.yields == 7U);

    mock_file_t *man = find_file(&m, "\\RTDMP.TXT");
    mock_file_t *s0 = find_file(&m, "\\RTDMP00.BIN");
    mock_file_t *s1 = find_file(&m, "\\RTDMP01.BIN");
    mock_file_t *s2 = find_file(&m, "\\RTDMP02.BIN");
    assert(man && s0 && s1 && s2);
    assert(s0->len == 3U * 64U * 1024U && s0->closed == 1);
    assert(s1->len == 3U * 64U * 1024U && s1->closed == 1);
    assert(s2->len == 1U * 64U * 1024U && s2->closed == 1);
    assert(man->closed == 1);

    /* Verify hole pages inside chunk 1 (offset 64 KiB in s0) are zero-filled. */
    for (uint32_t i = 0; i < RDMP_PAGE_SIZE; i++) {
        assert(s0->data[64U * 1024U + 3U * RDMP_PAGE_SIZE + i] == 0U);
        assert(s0->data[64U * 1024U + 10U * RDMP_PAGE_SIZE + i] == 0U);
    }
    /* Verify valid pages in chunk 0 match RAM byte-for-byte. */
    assert(memcmp(s0->data, m.ram, 64U * 1024U) == 0);

    /* Check manifest contains both range=ram0 and range=ram1 and summary. */
    char *mstr = (char *)calloc(1, man->len + 1U);
    assert(mstr != NULL);
    memcpy(mstr, man->data, man->len);
    assert(strstr(mstr, "range=ram0 ") != NULL);
    assert(strstr(mstr, "range=ram1 ") != NULL);
    assert(strstr(mstr, "summary files=3 chunks=7 bytes=458752 errors=0\n") != NULL);
    free(mstr);

    /* Optionally write files to disk so rtdump_assemble.py can verify them end-to-end. */
    if (export_dir) {
        const char *names[4] = {"RTDMP.TXT", "RTDMP00.BIN", "RTDMP01.BIN", "RTDMP02.BIN"};
        mock_file_t *fps[4] = {man, s0, s1, s2};
        for (int i = 0; i < 4; i++) {
            char outp[256];
            snprintf(outp, sizeof(outp), "%s/%s", export_dir, names[i]);
            FILE *fp = fopen(outp, "wb");
            assert(fp != NULL);
            assert(fwrite(fps[i]->data, 1, fps[i]->len, fp) == fps[i]->len);
            fclose(fp);
        }
    }

    mock_free_ctx(&m);
    printf("ok: clean dump, hole zero-fill, empty-chunk skip, range split, segment rotation\n");
}

static void test_error_paths(void)
{
    mock_ctx_t m;
    ram_dump_params_t p;

    /* Bad magic */
    mock_init_ctx(&m);
    memset(&p, 0, sizeof(p));
    p.magic = 0x11111111U;
    p.start_va = MOCK_BASE_VA;
    p.total_len = 64U * 1024U;
    uint32_t rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert((rc >> 16) == RDMP_STEP_BAD_PARAMS && m.nfiles == 0U);
    mock_free_ctx(&m);

    /* Address outside 0x1_xxxx_xxxx */
    mock_init_ctx(&m);
    p.magic = RDMP_MAGIC;
    p.start_va = 0x200000000ULL;
    p.total_len = 64U * 1024U;
    rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert((rc >> 16) == RDMP_STEP_BAD_PARAMS && m.nfiles == 0U);
    mock_free_ctx(&m);

    /* Unaligned start */
    mock_init_ctx(&m);
    p.start_va = MOCK_BASE_VA + 16ULL;
    p.total_len = 64U * 1024U;
    rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert((rc >> 16) == RDMP_STEP_BAD_PARAMS && m.nfiles == 0U);
    mock_free_ctx(&m);

    /* Init error */
    mock_init_ctx(&m);
    m.init_rc = 0x0042U;
    p.start_va = MOCK_BASE_VA;
    p.total_len = 64U * 1024U;
    p.chunk_size = 64U * 1024U;
    p.flags = RDMP_FLAG_WRITE_MANIFEST;
    rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert(rc == ((RDMP_STEP_BACKEND_INIT << 16) | 0x0042U));
    mock_free_ctx(&m);

    /* Open failure on segment closes manifest cleanly */
    mock_init_ctx(&m);
    m.open_fail_slot = 1U;
    rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert(rc == ((RDMP_STEP_OPEN << 16) | 0x0021U));
    assert(m.files[0].closed == 1);
    mock_free_ctx(&m);

    /* Write failure closes both segment and manifest */
    mock_init_ctx(&m);
    m.write_fail_at = 1U;
    rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert(rc == ((RDMP_STEP_WRITE << 16) | 0x0099U));
    assert(m.files[0].closed == 1 && m.files[1].closed == 1);
    mock_free_ctx(&m);

    /* No normal pages at all -> RDMP_STEP_NO_PAGES */
    mock_init_ctx(&m);
    memset(m.page_valid, 0, sizeof(m.page_valid));
    p.flags = RDMP_FLAG_SKIP_EMPTY_CHUNKS | RDMP_FLAG_WRITE_MANIFEST;
    rc = ram_dump_run(&p, &k_mock_ops, &m);
    assert((rc >> 16) == RDMP_STEP_NO_PAGES);
    assert(m.touched_invalid == 0U);
    mock_free_ctx(&m);

    printf("ok: all error paths, parameter validation, and cleanup checks passed\n");
}

int main(int argc, char **argv)
{
    const char *export_dir = (argc > 1) ? argv[1] : NULL;
    test_clean_and_rotation_and_holes(export_dir);
    test_error_paths();
    printf("ALL ram_dump_core HOST TESTS PASSED\n");
    return 0;
}
