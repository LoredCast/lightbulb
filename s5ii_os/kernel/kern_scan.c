/*
 * Lumix Lightbulb OS — App-Region Scan Instrument (kernel/kern_scan.c)
 *
 * Read-only scan of the documented S5 II application code region using the
 * host-tested lantern_scan core. Writes only an SD hit log.
 *
 * No camera memory writes. No hooks. No model/quality changes.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_scan.h"
#include "lb_ssd.h"

#define APP_SCAN_START       0x11CA39000ULL
#define APP_SCAN_END         0x11DB19000ULL
#define APP_SCAN_DEFAULT_LEN 0x00100000ULL   /* 1 MiB safety window */
#define APP_SCAN_FULL_LEN    0x010E0000ULL   /* documented region: 17.7 MB */

static const uint16_t g_scan_ids[] = {
    0x02de, 0x01a6, 0x02e0, 0x02e3, 0x01ad, 0x01aa,
    0x02e6, 0x019c, 0x00ed, 0x02e7, 0x00f0, 0x02ea,
    0x01e6, 0x0192, 0x01e9, 0x0194, 0x017d, 0x01ea,
    0x00de, 0x01eb, 0x01f0, 0x0196, 0x01f3, 0x0198,
    0x00e4, 0x01f4, 0x00e6, 0x01f5, 0x01fa, 0x01fb,
    0x00f6, 0x01ff, 0x0201, 0x01a4, 0x00f8, 0x0202,
    0x00fa, 0x0203,
};

static const char *const g_scan_strings[] = {
    "videoquality", "Quality", "PTP", "USB", "prop",
};

static lantern_scan_result_t g_scan_result;
static char g_scan_log[65536];

static const char *scan_pattern_name(uint8_t pattern)
{
    switch (pattern) {
        case LANTERN_SCAN_HIT_CONST_06000013: return "0x06000013";
        case LANTERN_SCAN_HIT_CONST_201D:     return "0x201D";
        case LANTERN_SCAN_HIT_ID_SEQUENCE:    return "id-sequence";
        case LANTERN_SCAN_HIT_ID_RUN3:        return "id-run3";
        case LANTERN_SCAN_HIT_QID_PAIR:       return "qid-pair";
        case LANTERN_SCAN_HIT_ASCII:          return "ascii";
        default:                              return "unknown";
    }
}

/* ------------------------------------------------------------------------- */
/* P0: Streaming, resumable 4 MiB-chunk RTOS code/data dump                  */
/* ------------------------------------------------------------------------- */

#define DUMP_DEFAULT_CHUNK    0x00400000U     /* 4 MiB */
#define DUMP_SEG_MAX_BYTES    0x80000000ULL   /* 2 GiB FAT32-safe stream segment */
#define DUMP_STATE_BLOCK_LEN  256U            /* fixed padded block for seek(0) overwrite */
#define DUMP_MAX_CHUNKS       512U            /* supports up to 2 GiB at 4 MiB/chunk */
#define DUMP_MANIFEST_CAP     32768U
#define DUMP_DEFAULT_MANIFEST "\\DATA\\RTDMP.TXT"
#define DUMP_DEFAULT_STATE    "\\DATA\\DUMP.STATE"

static const lantern_dump_range_t g_dump_ranges[] = {
    { "program", 0x10F926000ULL, 0x04D28280U }, /* 77.16 MiB */
    { "bss",     0x11464E280ULL, 0x036E6570U }, /* 54.90 MiB */
    { "heap",    0x117D34800ULL, 0x0425BD00U }, /* 66.36 MiB */
    { "app",     0x11CA39000ULL, 0x03297000U }, /* 50.59 MiB */
};

typedef struct {
    uint32_t range_idx;
    const char *range_name;
    uint64_t start;
    uint32_t len;
} dump_chunk_plan_t;

typedef struct {
    uint32_t version;
    uint32_t run_id;
    char     build_sha[40];
    uint32_t range_idx;
    uint32_t chunk_idx;
    uint32_t seg_idx;
    char     seg_file[64];
    uint64_t seg_bytes;
    uint64_t bytes_written;
    uint64_t total_bytes;
    uint32_t errors;
    uint32_t complete;
} dump_state_t;

static lantern_dump_progress_t g_dump_progress;
static volatile uint32_t       g_dump_stop_req = 0U;
static dump_chunk_plan_t       g_dump_plan[DUMP_MAX_CHUNKS];
static char                    g_dump_manifest_buf[DUMP_MANIFEST_CAP];
static char                    g_dump_state_io[512];

void kern_dump_get_progress(lantern_dump_progress_t *out)
{
    if (!out) return;
    *out = g_dump_progress;
}

void kern_dump_request_stop(void)
{
    __atomic_store_n(&g_dump_stop_req, 1U, __ATOMIC_RELEASE);
}

void kern_dump_clear_stop(void)
{
    __atomic_store_n(&g_dump_stop_req, 0U, __ATOMIC_RELEASE);
}

static uint32_t dump_fnv1a(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261U;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619U;
    }
    return h;
}

static uint64_t parse_u64_str(const char *s)
{
    if (!s) return 0ULL;
    while (*s == ' ' || *s == '\t') s++;
    uint64_t base = 10ULL;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16ULL;
        s += 2;
    }
    uint64_t v = 0ULL;
    while (*s) {
        uint64_t d;
        if (*s >= '0' && *s <= '9') d = (uint64_t)(*s - '0');
        else if (base == 16ULL && *s >= 'a' && *s <= 'f') d = (uint64_t)(*s - 'a' + 10);
        else if (base == 16ULL && *s >= 'A' && *s <= 'F') d = (uint64_t)(*s - 'A' + 10);
        else break;
        v = v * base + d;
        s++;
    }
    return v;
}

static bool extract_kv_token(const char *line, const char *key, char *out, size_t cap)
{
    size_t klen = strlen(key);
    const char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            size_t i = 0;
            while (val[i] && val[i] != ' ' && val[i] != '\t' &&
                   val[i] != '\r' && val[i] != '\n') {
                if (i + 1 < cap) out[i] = val[i];
                i++;
            }
            out[(i < cap) ? i : (cap - 1)] = '\0';
            return true;
        }
        while (*p && *p != ' ' && *p != '\t') p++;
    }
    return false;
}

static bool parse_dump_state(const char *text, dump_state_t *st)
{
    if (!text || !st) return false;
    memset(st, 0, sizeof(*st));
    const char *p = text;
    while (*p) {
        char line[128];
        size_t li = 0;
        while (*p && *p != '\n' && *p != '\r') {
            if (li + 1 < sizeof(line)) line[li++] = *p;
            p++;
        }
        line[li] = '\0';
        while (*p == '\n' || *p == '\r') p++;

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        const char *v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;

        if (strcmp(k, "version") == 0)            st->version       = (uint32_t)parse_u64_str(v);
        else if (strcmp(k, "run_id") == 0)        st->run_id        = (uint32_t)parse_u64_str(v);
        else if (strcmp(k, "build_sha") == 0)     { strncpy(st->build_sha, v, sizeof(st->build_sha) - 1); }
        else if (strcmp(k, "range_idx") == 0)     st->range_idx     = (uint32_t)parse_u64_str(v);
        else if (strcmp(k, "chunk_idx") == 0)     st->chunk_idx     = (uint32_t)parse_u64_str(v);
        else if (strcmp(k, "seg_idx") == 0)       st->seg_idx       = (uint32_t)parse_u64_str(v);
        else if (strcmp(k, "seg_file") == 0)      { strncpy(st->seg_file, v, sizeof(st->seg_file) - 1); }
        else if (strcmp(k, "seg_bytes") == 0)     st->seg_bytes     = parse_u64_str(v);
        else if (strcmp(k, "bytes_written") == 0) st->bytes_written = parse_u64_str(v);
        else if (strcmp(k, "total_bytes") == 0)   st->total_bytes   = parse_u64_str(v);
        else if (strcmp(k, "errors") == 0)        st->errors        = (uint32_t)parse_u64_str(v);
        else if (strcmp(k, "complete") == 0)      st->complete      = (uint32_t)parse_u64_str(v);
    }
    return st->version == 1U;
}

static int write_dump_state_fd(int state_fd, const dump_state_t *st)
{
    if (state_fd < 1 || !st) return -9;
    char blk[DUMP_STATE_BLOCK_LEN];
    int n = snprintf(blk, sizeof(blk),
        "version=1\n"
        "run_id=%u\n"
        "build_sha=%s\n"
        "range_idx=%u\n"
        "chunk_idx=%u\n"
        "seg_idx=%u\n"
        "seg_file=%s\n"
        "seg_bytes=%lu\n"
        "bytes_written=%lu\n"
        "total_bytes=%lu\n"
        "errors=%u\n"
        "complete=%u\n",
        (unsigned)st->run_id,
        st->build_sha[0] ? st->build_sha : LANTERN_BUILD_SHA,
        (unsigned)st->range_idx,
        (unsigned)st->chunk_idx,
        (unsigned)st->seg_idx,
        st->seg_file,
        (unsigned long)st->seg_bytes,
        (unsigned long)st->bytes_written,
        (unsigned long)st->total_bytes,
        (unsigned)st->errors,
        (unsigned)st->complete);
    if (n < 0) n = 0;
    size_t pos = (size_t)n;
    if (pos >= sizeof(blk)) pos = sizeof(blk) - 1U;
    while (pos + 1U < sizeof(blk)) blk[pos++] = ' ';
    blk[sizeof(blk) - 1U] = '\n';

    int rc = kern_broker_file_seek(state_fd, 0ULL);
    if (rc != 0) return rc;
    size_t wrote = 0;
    rc = kern_broker_file_write_fd(state_fd, blk, sizeof(blk), &wrote);
    if (rc != 0 || wrote != sizeof(blk)) return rc ? rc : -6;
    return kern_broker_file_sync(state_fd);
}

static bool dump_check_stop_requested(void)
{
    if (__atomic_load_n(&g_dump_stop_req, __ATOMIC_ACQUIRE) != 0U)
        return true;
    if (kern_shutdown_requested())
        return true;
    kern_input_poll_hw();
    if (kern_input_home_chord_triggered()) {
        kern_input_clear_home_chord();
        return true;
    }
    if (kern_poll_dump_stop_cmd())
        return true;
    return false;
}

static const lantern_dump_range_t gui_range = { "gui", 0x11FCD0000ULL, 0x01130000U };

static int dump_seg_index(const char *path, const char *prefix)
{
    const char *p = strrchr(path, '\\');
    p = p ? p + 1 : path;
    size_t n = strlen(prefix);
    if (strncmp(p, prefix, n)) return -1;
    p += n;
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' ||
        strcmp(p + 2, ".BIN")) return -1;
    return (p[0] - '0') * 10 + p[1] - '0';
}

static bool dump_pause_pressed(void)
{
    lantern_input_ev_t ev;
    bool pause = false;
    while (kern_input_pop(&ev))
        if (ev.pressed && ev.btn == LBTN_Q) pause = true;
    return pause;
}

static int dump_stream(const lantern_dump_range_t *ranges, size_t range_count,
                       const char *manifest_path, const char *state_path,
                       uint32_t chunk_size, uint32_t stop_after_chunks,
                       char *detail, size_t detail_cap, const char *prefix,
                       lantern_progress_cb_t cb, void *ctx)
{
    bool gui = ranges == &gui_range;
    uint32_t holes = 0;
    if (!ranges || range_count == 0 || !detail || detail_cap == 0) return -1;
    detail[0] = '\0';

    if (chunk_size == 0U) chunk_size = DUMP_DEFAULT_CHUNK;
    const char *mpath = (manifest_path && manifest_path[0]) ? manifest_path : DUMP_DEFAULT_MANIFEST;
    const char *spath = (state_path && state_path[0]) ? state_path : DUMP_DEFAULT_STATE;

    /* 1. Build deterministic flat chunk plan across all configured ranges */
    uint32_t total_chunks = 0;
    uint64_t total_bytes  = 0ULL;
    for (size_t ri = 0; ri < range_count; ri++) {
        const lantern_dump_range_t *r = &ranges[ri];
        for (uint32_t off = 0; off < r->len; off += chunk_size) {
            if (total_chunks >= DUMP_MAX_CHUNKS) {
                snprintf(detail, detail_cap, "chunk plan exceeds cap (%u)", (unsigned)DUMP_MAX_CHUNKS);
                return -22;
            }
            uint32_t clen = r->len - off;
            if (clen > chunk_size) clen = chunk_size;
            g_dump_plan[total_chunks].range_idx  = (uint32_t)ri;
            g_dump_plan[total_chunks].range_name = r->name ? r->name : "range";
            g_dump_plan[total_chunks].start      = r->start + (uint64_t)off;
            g_dump_plan[total_chunks].len        = clen;
            total_bytes += (uint64_t)clen;
            total_chunks++;
        }
    }
    if (total_chunks == 0U) {
        snprintf(detail, detail_cap, "empty dump range plan");
        return -22;
    }

    /* 2. Inspect DUMP.STATE + existing manifest for safe resume */
    dump_state_t prev_st;
    memset(&prev_st, 0, sizeof(prev_st));
    size_t st_got = 0;
    bool has_prev_state = false;
    if (kern_broker_file_read(spath, g_dump_state_io, sizeof(g_dump_state_io) - 1U, &st_got) == 0 &&
        st_got > 0U) {
        g_dump_state_io[st_got] = '\0';
        has_prev_state = parse_dump_state(g_dump_state_io, &prev_st);
    }

    uint32_t run_id         = has_prev_state ? (prev_st.run_id + 1U) : 1U;
    uint32_t resume_chunks  = 0U;
    uint64_t bytes_done     = 0ULL;
    uint32_t errors         = 0U;
    uint32_t seg_idx        = 0U;
    uint64_t seg_bytes      = 0ULL;
    bool     resumed        = false;
    bool     trim_manifest  = false;
    size_t   verified_m_end = 0U;

    if (has_prev_state &&
        prev_st.complete == 0U &&
        prev_st.chunk_idx > 0U &&
        prev_st.total_bytes == total_bytes &&
        strcmp(prev_st.build_sha, LANTERN_BUILD_SHA) == 0) {
        size_t m_got = 0;
        if (kern_broker_file_read(mpath, g_dump_manifest_buf, sizeof(g_dump_manifest_buf) - 1U, &m_got) == 0 &&
            m_got > 0U) {
            g_dump_manifest_buf[m_got] = '\0';
            uint32_t target = prev_st.chunk_idx;
            if (target > total_chunks) target = total_chunks;
            uint32_t max_seg_seen = prev_st.seg_idx;
            uint32_t parsed_lines = 0U;
            size_t pos = 0U;

            while (pos < m_got) {
                size_t line_start = pos;
                while (pos < m_got && g_dump_manifest_buf[pos] != '\n') pos++;
                size_t line_end = pos;
                if (pos < m_got && g_dump_manifest_buf[pos] == '\n') pos++;

                char line[256];
                size_t ll = line_end - line_start;
                if (ll >= sizeof(line)) ll = sizeof(line) - 1U;
                memcpy(line, g_dump_manifest_buf + line_start, ll);
                line[ll] = '\0';
                if (strncmp(line, "file=", 5) != 0) continue;

                parsed_lines++;
                if (resume_chunks >= target) {
                    trim_manifest = true;
                    continue;
                }

                char f_tok[64], s_tok[32], l_tok[32], r_tok[32], o_tok[32];
                if (!extract_kv_token(line, "file", f_tok, sizeof(f_tok)) ||
                    !extract_kv_token(line, "start", s_tok, sizeof(s_tok)) ||
                    !extract_kv_token(line, "len", l_tok, sizeof(l_tok)) ||
                    !extract_kv_token(line, "range", r_tok, sizeof(r_tok))) {
                    trim_manifest = true;
                    break;
                }
                uint64_t m_start = parse_u64_str(s_tok);
                uint32_t m_len   = (uint32_t)parse_u64_str(l_tok);
                uint64_t m_off   = extract_kv_token(line, "offset", o_tok, sizeof(o_tok))
                                 ? parse_u64_str(o_tok) : 0ULL;

                const dump_chunk_plan_t *cp = &g_dump_plan[resume_chunks];
                if (m_start != cp->start || m_len != cp->len ||
                    strcmp(r_tok, cp->range_name) != 0) {
                    trim_manifest = true;
                    break;
                }

                int sidx = dump_seg_index(f_tok, prefix);
                char h_tok[16];
                if (sidx < 0 || (gui && !extract_kv_token(line, "holes", h_tok, sizeof(h_tok)))) {
                    trim_manifest = true;
                    break;
                }
                bool size_ok = false;
                if (kern_broker_file_has_size(f_tok, m_off + (uint64_t)m_len, &size_ok) != 0 ||
                    !size_ok) {
                    trim_manifest = true;
                    break;
                }

                if (gui) holes += (uint32_t)parse_u64_str(h_tok);
                if ((uint32_t)sidx > max_seg_seen) max_seg_seen = (uint32_t)sidx;
                bytes_done += (uint64_t)m_len;
                resume_chunks++;
                verified_m_end = pos;
            }

            if (resume_chunks > 0U) {
                resumed = true;
                run_id  = prev_st.run_id;
                /* Keep verified data in the old segments and count only errors
                 * in the new attempt. Segment names reserve exactly two digits. */
                if (max_seg_seen >= 99U) {
                    snprintf(detail, detail_cap, "No free continuation segment");
                    return -28;
                }
                seg_idx = max_seg_seen + (resume_chunks < total_chunks ? 1U : 0U);
                seg_bytes = 0ULL;
                if (parsed_lines > resume_chunks) trim_manifest = true;
            }
        }
    }

    /* 3. Open streaming handles ONCE: data segment, incremental manifest, state */
    int data_fd     = -1;
    int manifest_fd = -1;
    int state_fd    = -1;
    char seg_path[48];
    char seg_actual[64];
    char manifest_actual[64];
    seg_actual[0]      = '\0';
    manifest_actual[0] = '\0';

    if (gui) {
        /* Never truncate another capture, including old guidump recipes that
         * used RTDMP segments. The caller tries the next numbered set. */
        bool exists = false;
        if (!resumed) {
            if (has_prev_state) return -17;
            if (kern_broker_file_has_size(mpath, 0, &exists)) return -5;
            if (exists) return -17;
            if (kern_broker_file_has_size(spath, 0, &exists)) return -5;
            if (exists) return -17;
        }
        if (resume_chunks < total_chunks) {
            snprintf(seg_path, sizeof(seg_path), "\\DATA\\%s%02u.BIN", prefix, (unsigned)seg_idx);
            if (kern_broker_file_has_size(seg_path, 0, &exists)) return -5;
            if (exists) return -17;
        }
    }

    if (resumed && trim_manifest) {
        /* Rewrite manifest to exact verified chunk prefix before appending */
        int mfd = kern_broker_file_open(mpath, LANTERN_FMODE_WRITE,
                                        manifest_actual, sizeof(manifest_actual));
        if (mfd < 1) {
            snprintf(detail, detail_cap, "open manifest failed rc=%d", mfd);
            return -3;
        }
        manifest_fd = mfd;
        if (verified_m_end > 0U) {
            size_t mw = 0;
            int wrc = kern_broker_file_write_fd(manifest_fd, g_dump_manifest_buf,
                                                verified_m_end, &mw);
            if (wrc != 0 || mw != verified_m_end) {
                (void)kern_broker_file_close(manifest_fd);
                snprintf(detail, detail_cap, "rewrite manifest prefix failed rc=%d", wrc);
                return -3;
            }
            (void)kern_broker_file_sync(manifest_fd);
        }
    } else {
        manifest_fd = kern_broker_file_open(mpath,
                                            resumed ? LANTERN_FMODE_APPEND : LANTERN_FMODE_WRITE,
                                            manifest_actual, sizeof(manifest_actual));
        if (manifest_fd < 1) {
            snprintf(detail, detail_cap, "open manifest failed rc=%d", manifest_fd);
            return -3;
        }
    }

    state_fd = kern_broker_file_open(spath, LANTERN_FMODE_WRITE, NULL, 0);
    if (state_fd < 1) {
        (void)kern_broker_file_close(manifest_fd);
        snprintf(detail, detail_cap, "open state failed rc=%d", state_fd);
        return -3;
    }

    if (resume_chunks < total_chunks) {
        snprintf(seg_path, sizeof(seg_path), "\\DATA\\%s%02u.BIN", prefix, (unsigned)seg_idx);
        data_fd = kern_broker_file_open(seg_path, LANTERN_FMODE_WRITE,
                                        seg_actual, sizeof(seg_actual));
        if (data_fd < 1) {
            (void)kern_broker_file_close(state_fd);
            (void)kern_broker_file_close(manifest_fd);
            snprintf(detail, detail_cap, "open data '%s' failed rc=%d", seg_path, data_fd);
            return -2;
        }
    } else {
        snprintf(seg_actual, sizeof(seg_actual), "%s", prev_st.seg_file);
    }

    /* 4. Initialize live status-page progress and safe-stop tracking */
    kern_dump_clear_stop();
    uint64_t t_start     = lantern_cntvct();
    uint64_t start_bytes = bytes_done;
    uint32_t chunks_done = resume_chunks;
    uint32_t written_now = 0U;
    bool     stopped     = false;

    g_dump_progress.active = 1U;
    g_dump_progress.chunks = chunks_done;
    g_dump_progress.bytes  = bytes_done;
    g_dump_progress.total  = total_bytes;
    g_dump_progress.errors = errors;
    g_dump_progress.eta_ms = 0U;
    kern_status_refresh();

    dump_state_t cur_st;
    memset(&cur_st, 0, sizeof(cur_st));
    cur_st.version       = 1U;
    cur_st.run_id        = run_id;
    strncpy(cur_st.build_sha, LANTERN_BUILD_SHA, sizeof(cur_st.build_sha) - 1U);
    cur_st.range_idx     = (chunks_done < total_chunks) ? g_dump_plan[chunks_done].range_idx
                                                        : (uint32_t)(range_count - 1U);
    cur_st.chunk_idx     = chunks_done;
    cur_st.seg_idx       = seg_idx;
    strncpy(cur_st.seg_file, seg_actual[0] ? seg_actual : seg_path, sizeof(cur_st.seg_file) - 1U);
    cur_st.seg_bytes     = seg_bytes;
    cur_st.bytes_written = bytes_done;
    cur_st.total_bytes   = total_bytes;
    cur_st.errors        = errors;
    cur_st.complete      = 0U;
    if (write_dump_state_fd(state_fd, &cur_st)) errors++;
    if (cb) cb(bytes_done, total_bytes, ctx);

    /* 5. Stream each remaining 4 MiB chunk with per-chunk manifest/state/progress */
    for (uint32_t c = resume_chunks; !errors && c < total_chunks; c++) {
        const dump_chunk_plan_t *cp = &g_dump_plan[c];

        /* Rotate segment only if exceeding 2 GiB FAT32-safe cap */
        if (seg_bytes + (uint64_t)cp->len > DUMP_SEG_MAX_BYTES) {
            (void)kern_broker_file_sync(data_fd);
            (void)kern_broker_file_close(data_fd);
            seg_idx++;
            seg_bytes = 0ULL;
            seg_actual[0] = '\0';
            snprintf(seg_path, sizeof(seg_path), "\\DATA\\%s%02u.BIN", prefix, (unsigned)seg_idx);
            data_fd = kern_broker_file_open(seg_path, LANTERN_FMODE_WRITE,
                                            seg_actual, sizeof(seg_actual));
            if (data_fd < 1) {
                errors++;
                g_dump_progress.errors = errors;
                break;
            }
        }

        const void *src_ptr = (const void *)(uintptr_t)cp->start;
        uint64_t chunk_off  = seg_bytes;
        size_t wrote = 0;
#ifndef LANTERN_HOST_TEST
        /* Freeze the bytes before both hashing and writing. BSS and heap
         * can change while the card transaction is in progress. */
        if (ranges == g_dump_ranges && cp->len <= LANTERN_EXPORT_SIZE) {
            memcpy((void *)LANTERN_EXPORT_BASE,src_ptr,cp->len);
            src_ptr=(const void *)LANTERN_EXPORT_BASE;
        }
#endif
        uint32_t missing = 0;
        if (gui) {
#ifdef LANTERN_HOST_TEST
            static uint8_t staging[DUMP_DEFAULT_CHUNK];
#else
            _Static_assert(DUMP_DEFAULT_CHUNK <= LANTERN_EXPORT_SIZE, "GUI staging buffer");
            uint8_t *staging = (uint8_t *)LANTERN_EXPORT_BASE;
#endif
            missing = kern_inst_copy_mapped(staging, cp->start, cp->len);
            holes += missing;
            src_ptr = staging;
        }
        uint32_t fnv = dump_fnv1a(src_ptr, cp->len);
        int wrc = kern_broker_file_write_fd(data_fd, src_ptr, cp->len, &wrote);
        if (wrc == 0) wrc = wrote == cp->len ? kern_broker_file_sync(data_fd) : -6;
        if (wrc != 0) {
            errors++;
            char err_line[160];
            size_t el = (size_t)snprintf(err_line, sizeof(err_line),
                "error file=%s start=0x%lx len=0x%x range=%s offset=0x%lx chunk=%u rc=%d\n",
                seg_actual[0] ? seg_actual : seg_path,
                (unsigned long)cp->start, (unsigned)cp->len, cp->range_name,
                (unsigned long)chunk_off, (unsigned)c, wrc);
            size_t mw = 0;
            (void)kern_broker_file_write_fd(manifest_fd, err_line, el, &mw);
            (void)kern_broker_file_sync(manifest_fd);
            cur_st.errors = errors;
            (void)write_dump_state_fd(state_fd, &cur_st);
            g_dump_progress.errors = errors;
            kern_status_refresh();
            break;
        }

        seg_bytes   += (uint64_t)cp->len;
        bytes_done  += (uint64_t)cp->len;
        chunks_done  = c + 1U;
        written_now++;

        /* Append one line per completed chunk to incremental manifest + sync */
        char mline[200], extra[32] = "";
        if (gui) snprintf(extra, sizeof(extra), " holes=%u", (unsigned)missing);
        size_t ml = (size_t)snprintf(mline, sizeof(mline),
            "file=%s start=0x%lx len=0x%x range=%s fnv=0x%08x offset=0x%lx chunk=%u%s\n",
            seg_actual[0] ? seg_actual : seg_path,
            (unsigned long)cp->start, (unsigned)cp->len, cp->range_name,
            (unsigned)fnv, (unsigned long)chunk_off, (unsigned)c, extra);
        size_t mw = 0;
        int mrc = kern_broker_file_write_fd(manifest_fd, mline, ml, &mw);
        if (mrc != 0 || mw != ml || kern_broker_file_sync(manifest_fd)) {
            errors++;
            g_dump_progress.errors = errors;
            break;
        }

        /* Update DUMP.STATE after every completed chunk */
        cur_st.range_idx     = cp->range_idx;
        cur_st.chunk_idx     = chunks_done;
        cur_st.seg_idx       = seg_idx;
        strncpy(cur_st.seg_file, seg_actual[0] ? seg_actual : seg_path, sizeof(cur_st.seg_file) - 1U);
        cur_st.seg_bytes     = seg_bytes;
        cur_st.bytes_written = bytes_done;
        cur_st.errors        = errors;
        cur_st.complete      = 0U;
        if (write_dump_state_fd(state_fd, &cur_st)) {
            errors++;
            break;
        }

        /* Update live status-page progress + integer ETA (no FP/NEON) */
        uint64_t elapsed_ms    = (lantern_cntvct() - t_start) / S5II_TICKS_PER_MS;
        uint64_t session_bytes = bytes_done - start_bytes;
        uint64_t rem_bytes     = (total_bytes > bytes_done) ? (total_bytes - bytes_done) : 0ULL;
        uint32_t eta_ms        = 0U;
        if (rem_bytes > 0ULL && session_bytes > 0ULL && elapsed_ms > 0ULL) {
            uint64_t est = (rem_bytes / 1024ULL) * elapsed_ms / (session_bytes / 1024ULL + 1ULL);
            eta_ms = (est > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)est;
        }
        g_dump_progress.active = 1U;
        g_dump_progress.chunks = chunks_done;
        g_dump_progress.bytes  = bytes_done;
        g_dump_progress.total  = total_bytes;
        g_dump_progress.errors = errors;
        g_dump_progress.eta_ms = eta_ms;
        kern_status_refresh();

        if (cb) cb(bytes_done, total_bytes, ctx);
        /* Safe stop check AFTER completing current chunk */
        if (chunks_done < total_chunks &&
            ((stop_after_chunks > 0U && written_now >= stop_after_chunks) ||
             dump_check_stop_requested() || (cb && dump_pause_pressed()))) {
            stopped = true;
            lantern_log_printf("DUMP: safe stop after chunk %u/%u (%lu/%lu B)\n",
                               (unsigned)chunks_done, (unsigned)total_chunks,
                               (unsigned long)bytes_done, (unsigned long)total_bytes);
            break;
        }
    }

    /* 6. Finalize: summary on full completion, flush & close all handles cleanly */
    bool completed = (errors == 0U && !stopped && chunks_done == total_chunks);
    if (completed) {
        char sum_line[128];
        size_t sl = (size_t)snprintf(sum_line, sizeof(sum_line),
            "summary files=%u chunks=%u bytes=%lu errors=%u\n",
            (unsigned)(seg_idx + 1U), (unsigned)chunks_done,
            (unsigned long)bytes_done, (unsigned)errors);
        size_t mw = 0;
        if (kern_broker_file_write_fd(manifest_fd,sum_line,sl,&mw) || mw!=sl ||
            kern_broker_file_sync(manifest_fd)) ++errors;
        cur_st.complete = errors ? 0U : 1U;
        if (write_dump_state_fd(state_fd,&cur_st)) ++errors;
    } else {
        cur_st.complete = 0U;
        cur_st.errors   = errors;
        (void)write_dump_state_fd(state_fd, &cur_st);
    }

    if (data_fd >= 1) {
        (void)kern_broker_file_sync(data_fd);
        (void)kern_broker_file_close(data_fd);
    }
    if (manifest_fd >= 1) {
        (void)kern_broker_file_sync(manifest_fd);
        (void)kern_broker_file_close(manifest_fd);
    }
    if (state_fd >= 1) {
        (void)kern_broker_file_sync(state_fd);
        (void)kern_broker_file_close(state_fd);
    }

    g_dump_progress.active = 0U;
    g_dump_progress.chunks = chunks_done;
    g_dump_progress.bytes  = bytes_done;
    g_dump_progress.total  = total_bytes;
    g_dump_progress.errors = errors;
    g_dump_progress.eta_ms = 0U;
    kern_status_refresh();

    if (gui) {
        const char *name = manifest_actual[0] ? manifest_actual : mpath;
        if (errors)
            snprintf(detail, detail_cap, "GUI dump failed. Check SD card.");
        else if (stopped)
            snprintf(detail, detail_cap, "Paused at %u/%u. SET resumes.", chunks_done, total_chunks);
        else if (holes == total_bytes / 4096U)
            snprintf(detail, detail_cap, "GUI region unreadable. No menu data.");
        else if (holes)
            snprintf(detail, detail_cap, "Saved %s. Unreadable pages: %u", name, holes);
        else
            snprintf(detail, detail_cap, "Saved %s (17.2 MiB)", name);
        if (errors || holes == total_bytes / 4096U) return -2;
        return (holes || stopped) ? 1 : 0;
    }

    snprintf(detail, detail_cap,
             "run=%u chunks=%u/%u resumed=%u stopped=%u bytes=%lu errors=%u manifest=%s",
             (unsigned)run_id, (unsigned)chunks_done, (unsigned)total_chunks,
             resumed ? 1U : 0U, stopped ? 1U : 0U,
             (unsigned long)bytes_done, (unsigned)errors,
             manifest_actual[0] ? manifest_actual : mpath);
    return errors ? -2 : 0;
}

int kern_dump_run_ranges(const lantern_dump_range_t *ranges, size_t range_count,
                         const char *manifest_path, const char *state_path,
                         uint32_t chunk_size, uint32_t stop_after_chunks,
                         char *detail, size_t detail_cap)
{
    return dump_stream(ranges, range_count, manifest_path, state_path, chunk_size,
                       stop_after_chunks, detail, detail_cap, "RTDMP", NULL, NULL);
}

int kern_dump_gui(char *detail, size_t cap, lantern_progress_cb_t cb, void *ctx)
{
    if (!detail || !cap) return -1;
    if (kern_movie_active() || g_dump_progress.active) {
        snprintf(detail, cap, "Stop SSD recording or the active dump first");
        return -16;
    }
    /* The address range comes from firmware pointers, not a guarantee that
     * those resources are resident. Avoid saving an entirely empty capture. */
    uint8_t sample;
    uint32_t off = 0;
    while (off < gui_range.len && kern_inst_copy_mapped(&sample, gui_range.start + off, 1))
        off += 4096U;
    if (off == gui_range.len) {
        snprintf(detail, cap, "GUI region unreadable. No menu data.");
        return -14;
    }
    for (unsigned i = 0; i < 100; ++i) {
        char manifest[32] = "\\DATA\\GUIDMP.TXT", state[32] = "\\DATA\\GUIDUMP.STATE";
        char prefix[8] = "GUIDMP";
        if (i) {
            snprintf(manifest, sizeof(manifest), "\\DATA\\GUI%02u.TXT", i);
            snprintf(state, sizeof(state), "\\DATA\\GUI%02u.STATE", i);
            snprintf(prefix, sizeof(prefix), "GUI%02u_", i);
        }
        int rc = dump_stream(&gui_range, 1, manifest, state, DUMP_DEFAULT_CHUNK, 0,
                             detail, cap, prefix, cb, ctx);
        if (rc == -17) continue;
        if (rc && !detail[0]) snprintf(detail, cap, "Cannot check SD card");
        return rc;
    }
    snprintf(detail, cap, "All GUI dump slots used");
    return -17;
}

int kern_dump_run_limited(const char *manifest_path, uint32_t stop_after_chunks,
                          char *detail, size_t detail_cap)
{
    return kern_dump_run_ranges(g_dump_ranges,
                                sizeof(g_dump_ranges) / sizeof(g_dump_ranges[0]),
                                manifest_path ? manifest_path : DUMP_DEFAULT_MANIFEST,
                                DUMP_DEFAULT_STATE,
                                DUMP_DEFAULT_CHUNK,
                                stop_after_chunks,
                                detail, detail_cap);
}

int kern_dump_run(const char *manifest_path, char *detail, size_t detail_cap)
{
    return kern_dump_run_limited(manifest_path, 0U, detail, detail_cap);
}

int kern_scan_run(uint64_t start, uint64_t len, const char *out_path,
                  char *detail, size_t detail_cap)
{
    lantern_scan_config_t cfg;
    size_t pos;
    uint32_t i;
    char actual[64];
    int rc;

    if (!detail || detail_cap == 0) return -1;
    detail[0] = '\0';

    if (len == 0) len = APP_SCAN_DEFAULT_LEN;
    if (start < APP_SCAN_START || start >= APP_SCAN_END) {
        snprintf(detail, detail_cap, "start outside app region");
        return -2;
    }
    if (len > APP_SCAN_END - start) {
        snprintf(detail, detail_cap, "len exceeds app region");
        return -2;
    }

    memset(&cfg, 0, sizeof(cfg));
    cfg.start = start;
    cfg.end = start + len;
    cfg.ids = g_scan_ids;
    cfg.id_count = sizeof(g_scan_ids) / sizeof(g_scan_ids[0]);
    cfg.strings = g_scan_strings;
    cfg.string_count = sizeof(g_scan_strings) / sizeof(g_scan_strings[0]);
    cfg.max_hits = LANTERN_SCAN_MAX_HITS;

    rc = lantern_scan_buffer((const uint8_t *)(uintptr_t)start, (size_t)len,
                             start, &cfg, &g_scan_result);
    if (rc != 0) {
        snprintf(detail, detail_cap, "scan error %d", rc);
        return -3;
    }

    pos = (size_t)snprintf(g_scan_log, sizeof(g_scan_log),
        "APPSCAN v1\n"
        "start=0x%lx len=0x%lx bytes=%lu hits=%u truncated=%u\n",
        (unsigned long)start, (unsigned long)len,
        (unsigned long)g_scan_result.bytes_scanned,
        (unsigned)g_scan_result.hit_count,
        (unsigned)g_scan_result.truncated);

    for (i = 0; i < g_scan_result.hit_count && pos + 320 < sizeof(g_scan_log); i++) {
        const lantern_scan_hit_t *h = &g_scan_result.hits[i];
        uint32_t b;
        pos += (size_t)snprintf(g_scan_log + pos, sizeof(g_scan_log) - pos,
            "hit[%u] addr=0x%lx pattern=%s idx=%u window=",
            (unsigned)i, (unsigned long)h->address,
            scan_pattern_name(h->pattern), (unsigned)h->pattern_index);
        for (b = 0; b < h->window_len && pos + 3 < sizeof(g_scan_log); b++) {
            pos += (size_t)snprintf(g_scan_log + pos, sizeof(g_scan_log) - pos,
                                    "%02x", (unsigned)h->window[b]);
        }
        if (pos + 2 < sizeof(g_scan_log)) {
            g_scan_log[pos++] = '\n';
            g_scan_log[pos] = '\0';
        }
    }

    if (pos + 64 >= sizeof(g_scan_log)) {
        g_scan_result.truncated = 1;
    }

    rc = kern_broker_file_write(out_path ? out_path : "\\DATA\\APPSCAN.TXT",
                                g_scan_log, pos, actual, sizeof(actual));
    if (rc < 0) {
        rc = kern_broker_file_write("APPSCAN.TXT", g_scan_log, pos,
                                    actual, sizeof(actual));
    }

    snprintf(detail, detail_cap,
             "hits=%u trunc=%u bytes=%lu path=%s rc=%d",
             (unsigned)g_scan_result.hit_count,
             (unsigned)g_scan_result.truncated,
             (unsigned long)g_scan_result.bytes_scanned,
             actual[0] ? actual : "(none)", rc);
    return rc < 0 ? -4 : 0;
}

/* Studio receives only the existing dump plan. An ordinal selects a
 * bounded block, never an address, pointer or byte count from USB. */
#define RT_BLOCK 65536U
#define RT_RANGES (sizeof(g_dump_ranges)/sizeof(g_dump_ranges[0]))
uint32_t kern_rt_export_size(void)
{
    uint32_t total=0;
    for (unsigned i=0; i<RT_RANGES; ++i) total+=g_dump_ranges[i].len;
    return total;
}

int kern_rt_export(uint32_t destination, uint32_t index, char *out, size_t cap)
{
    if (destination==0 && !index) {
        const char *files[]={DUMP_DEFAULT_MANIFEST,DUMP_DEFAULT_STATE,"\\DATA\\RTDMP00.BIN"};
        for (unsigned i=0; i<3; ++i) {
            bool exists=false;
            if (kern_broker_file_has_size(files[i],0,&exists)) return -19;
            if (exists) {
                snprintf(out,cap,"Move the previous RTDMP files and DUMP.STATE off the card first.");
                return -17;
            }
        }
#ifdef LANTERN_HOST_TEST
        return -19;
#else
        return kern_dump_run(NULL,out,cap);
#endif
    }
    if (destination!=1) return -22;
    for (unsigned i=0; i<RT_RANGES; ++i) {
        const lantern_dump_range_t *r=&g_dump_ranges[i];
        uint32_t count=(r->len+RT_BLOCK-1)/RT_BLOCK;
        if (index>=count) { index-=count; continue; }
        uint32_t off=index*RT_BLOCK, n=r->len-off;
        if (n>RT_BLOCK) n=RT_BLOCK;
#ifdef LANTERN_HOST_TEST
        static unsigned char buf[RT_BLOCK];
        memset(buf,(unsigned char)i,n);
#else
        unsigned char *buf=(unsigned char *)LANTERN_EXPORT_BASE;
        memcpy(buf,(const void *)(uintptr_t)(r->start+off),n);
        lantern_dc_cvac_range((uintptr_t)buf,n);
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        snprintf(out,cap,"LBD1 %s %lx %u %08x",r->name,(unsigned long)(r->start+off),
                 (unsigned)n,(unsigned)dump_fnv1a(buf,n));
        return 0;
    }
    return -22;
}
