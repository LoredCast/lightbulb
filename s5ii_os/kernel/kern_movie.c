/*
 * Lumix Lightbulb OS — Movie Mirror & Direct Movie SSD Recording
 * (kernel/kern_movie.c)
 *
 * Two complementary standard-movie (MOV / MP4) SSD recording modes:
 *  1. Movie Mirror (SD + SSD): read-only broker mirrors the stock SD movie to
 *     the RTOS exFAT USB SSD with CRC32 reconciliation and ISO BMFF verification.
 *  2. Direct Movie (SSD only): temporary, 100% RAM-only, reversible RTOS DFS
 *     hook redirects a single stock MOV/MP4 take directly to the RTOS exFAT USB
 *     SSD via a dedicated async writer task, with post-record readback for the
 *     camera's thumbnail/index pass. All hooks are removed on disarm or exit.
 */
#include "lantern_internal.h"
#include "lantern_mem.h"
#include "lb_ssd.h"
#include "lantern_raw.h"
#include <stdio.h>
#include <string.h>

#define BLOCK (1024U*1024U)
#define MAX_BLOCKS 65536U

/* ======================== 1. Movie Mirror (SD + SSD) ======================== */

enum phase { IDLE, WAIT_AUTO, FOLLOW, FINISH };
static struct {
    enum phase state;
    bool opened, saw_temp, auto_mode, rename_hooked;
    char path[40], temp[40], status[80];
    volatile uint32_t auto_ready;
    char auto_path[40], auto_ssd[16];
    uint8_t *buf;
    uint32_t *hash;
    uint64_t staged, pos, size;
    uint32_t next, started, retries, stable;
} mv;

/* ======================== 2. Direct Movie (SSD Only) ======================== */

#define DIRECT_FH_AV 0x4C424D5600000001ULL
#define DIRECT_FH_WR 0x4C424D5600000002ULL
#define DIRECT_FH_RD 0x4C424D5600000003ULL
#define DMOV_Q_CAP   16U

typedef void (*dmov_av_cb_fn)(void *res);

typedef struct {
    const uint8_t *buf;
    uintptr_t      ring_start;
    uintptr_t      ring_end;
    uint32_t       size;
    dmov_av_cb_fn  cb;
    void          *stream_ctx;
} dmov_req_t;

typedef struct {
    void    *stream_ctx;
    uint16_t dfs_err;
    uint16_t pad;
    uint32_t written;
} dmov_av_res_t;

enum dm_state { DM_OFF, DM_ARMED, DM_STREAMING, DM_AV_CLOSED, DM_FINALIZING, DM_SAVED, DM_ERROR };

static struct {
    volatile bool armed;
    bool          hooks_installed;
    enum dm_state state;
    bool          opened;
    bool          committed;
    uint64_t      vol;
    uint64_t      av_pos;
    uint64_t      wr_pos;
    uint64_t      rd_pos;
    uint64_t      written_bytes;
    char          path_open[64];
    char          path_final[64];
    char          ssd_name[16];
    char          status[96];
    volatile uint32_t io_lock;
    /* Async write queue drained by LBMOV worker task (or host pump) */
    dmov_req_t        q[DMOV_Q_CAP];
    volatile uint32_t q_head;
    volatile uint32_t q_tail;
    volatile uint32_t worker_stop;
    volatile uint32_t worker_alive;
    int32_t           worker_tid;
    uint32_t          av_calls, wr_calls, rd_calls;
    uint32_t          takes_saved;
} dm;

static void dm_lock(void)
{
    uint32_t spins = 0U;
    while (__atomic_exchange_n(&dm.io_lock, 1U, __ATOMIC_ACQUIRE) != 0U) {
#ifndef LANTERN_HOST_TEST
        if (++spins < 64U) {
            __asm__ volatile("yield" ::: "memory");
        } else {
            /* Yield CPU time so a higher-priority DFS caller never starves LBMOV (pri 118)
             * while LBMOV is waiting on xHCI bulk I/O. */
            kern_sleep_ms(1);
        }
#else
        (void)spins;
#endif
    }
}

static void dm_unlock(void)
{
    __atomic_store_n(&dm.io_lock, 0U, __ATOMIC_RELEASE);
}

static char up_ascii(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

/* Lock-free fast filter so unrelated SD paths (\DATA\LBLOGn.TXT, \PRIVATE\..., etc.)
 * tail-call stock DFS immediately without taking dm_lock() or draining the USB queue. */
static bool path_might_be_dcim(const char *path)
{
    if (!path) return false;
    const char *p = path;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') p += 2;
    if (*p != '\\' && *p != '/') return false;
    ++p;
    return up_ascii(p[0]) == 'D' && up_ascii(p[1]) == 'C' &&
           up_ascii(p[2]) == 'I' && up_ascii(p[3]) == 'M' &&
           (p[4] == '\\' || p[4] == '/');
}

static bool path_eq_ci(const char *a, const char *b)
{
    if (!a || !b || !a[0] || !b[0]) return false;
    if (((a[0] >= 'A' && a[0] <= 'Z') || (a[0] >= 'a' && a[0] <= 'z')) && a[1] == ':') a += 2;
    if (((b[0] >= 'A' && b[0] <= 'Z') || (b[0] >= 'a' && b[0] <= 'z')) && b[1] == ':') b += 2;
    while (*a && *b) {
        char ca = (*a == '/') ? '\\' : up_ascii(*a);
        char cb = (*b == '/') ? '\\' : up_ascii(*b);
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

/* Match \DCIM\NNN_XXXX\XXXXXXXX.{mdt,MOV,MP4} (optional drive prefix "A:").
 * Writes normalized 12-char SSD filename (mapping .mdt -> .MOV initially) into ssd_out. */
static bool parse_dcim_movie_path(const char *path, char ssd_out[16], bool *is_mdt_out)
{
    if (!path) return false;
    const char *p = path;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') p += 2;
    if (*p != '\\' && *p != '/') return false;
    ++p;
    if (up_ascii(p[0]) != 'D' || up_ascii(p[1]) != 'C' || up_ascii(p[2]) != 'I' || up_ascii(p[3]) != 'M')
        return false;
    p += 4;
    if (*p != '\\' && *p != '/') return false;
    ++p;
    /* Folder: 8 chars (3 digits + 5 alnum/_) */
    for (unsigned i = 0U; i < 8U; ++i) {
        char c = up_ascii(p[i]);
        if (i < 3U) { if (c < '0' || c > '9') return false; }
        else { if (c != '_' && !(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z')) return false; }
    }
    p += 8;
    if (*p != '\\' && *p != '/') return false;
    ++p;
    if (strlen(p) != 12U || p[8] != '.') return false;
    char fn[13];
    for (unsigned i = 0U; i < 8U; ++i) {
        char c = up_ascii(p[i]);
        if (c != '_' && !(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z')) return false;
        fn[i] = c;
    }
    char e0 = up_ascii(p[9]), e1 = up_ascii(p[10]), e2 = up_ascii(p[11]);
    bool mdt = (e0 == 'M' && e1 == 'D' && e2 == 'T');
    bool mov = (e0 == 'M' && e1 == 'O' && e2 == 'V');
    bool mp4 = (e0 == 'M' && e1 == 'P' && e2 == '4');
    if (!mdt && !mov && !mp4) return false;
    fn[8]  = '.';
    fn[9]  = mdt ? 'M' : e0;
    fn[10] = mdt ? 'O' : e1;
    fn[11] = mdt ? 'V' : e2;
    fn[12] = 0;
    if (ssd_out) memcpy(ssd_out, fn, 13U);
    if (is_mdt_out) *is_mdt_out = mdt;
    return true;
}

static uint8_t *g_pool_base;
static size_t   g_pool_bytes;

void kern_movie_init(void *base, size_t bytes)
{
    memset(&mv, 0, sizeof(mv));
    memset(&dm, 0, sizeof(dm));
    g_pool_base  = (uint8_t *)base;
    g_pool_bytes = bytes;
    if (base && bytes >= BLOCK + 64 + 4*MAX_BLOCKS && !((uintptr_t)base & 63U)) {
        mv.buf = base;
        mv.hash = (uint32_t *)(mv.buf + BLOCK + 64);
    }
}

bool kern_movie_active(void) { return mv.state != IDLE || dm.armed; }
bool kern_movie_mirror_active(void) { return mv.state != IDLE; }
const char *kern_movie_status(void) { return mv.status; }
bool kern_movie_direct_active(void) { return dm.armed; }
bool kern_movie_direct_recording(void)
{
    return dm.armed && (dm.state == DM_STREAMING || dm.state == DM_AV_CLOSED || dm.state == DM_FINALIZING);
}
uint32_t kern_movie_direct_takes_saved(void) { return dm.takes_saved; }
const char *kern_movie_direct_status(void) { return dm.status; }

static bool valid_name(const char *s)
{
    /* DCF directory and stem only. No volume, relative path or wildcard. */
    if (!s || strlen(s)!=21 || s[8]!='/' ||
        (strcmp(s+17, ".MOV") && strcmp(s+17, ".MP4"))) return false;
    for (unsigned i=0; i<17; ++i) {
        char c=s[i];
        if (i==8 || (c>='0' && c<='9')) continue;
        if (i<3 || i>=13 || (c!='_' && (c<'A'||c>'Z'))) return false;
    }
    return true;
}

bool kern_movie_hint(char dcim[22])
{
    static char text[64] __attribute__((aligned(64)));
    size_t n = 0;
    if (!kern_broker_read_at("\\DATA\\MOVNEXT.TXT", 0, text, sizeof(text), &n) &&
        n >= 21 && n < sizeof(text)) {
        text[21] = 0;
        if (valid_name(text)) {
            memcpy(dcim,text,22);
            return true;
        }
    }
    return false;
}

static bool dcf_inc(char dcim[22])
{
    unsigned j = 17U;
    while (j > 13U && dcim[j - 1U] == '9') --j;
    if (j == 13U) return false;
    ++dcim[j - 1U];
    while (j < 17U) dcim[j++] = '0';
    return true;
}

static bool sd_stem_used(const char dcim[22])
{
    static const char *const exts[4] = { ".MOV", ".MP4", ".mdt", ".mvd" };
    char path[40];
    for (unsigned e = 0U; e < 4U; ++e) {
        snprintf(path, sizeof(path), "\\DCIM\\%.8s\\%.8s%s", dcim, dcim + 9, exts[e]);
        bool exists = false;
        if (kern_broker_file_has_size(path, 0U, &exists) == 0 && exists) return true;
    }
    return false;
}

/* The Studio hint can be several takes behind, and Direct SSD or aborted takes can
 * leave small gaps or leftover .mvd/.mdt files. Scan ahead up to 64 numbers (stopping
 * after 8 consecutive unused numbers) and advance to 1 past the highest used number. */
void kern_movie_skip_existing(char dcim[22])
{
    if (!valid_name(dcim) || mv.state != IDLE) return;
    char probe[22], best[22];
    memcpy(probe, dcim, 22U);
    memcpy(best, dcim, 22U);
    unsigned empty_run = 0U;
    for (unsigned i = 0U; i < 64U; ++i) {
        if (sd_stem_used(probe)) {
            empty_run = 0U;
            if (!dcf_inc(probe)) return;
            memcpy(best, probe, 22U);
        } else {
            if (++empty_run >= 8U) break;
            if (!dcf_inc(probe)) break;
        }
    }
    memcpy(dcim, best, 22U);
}

static int  mv_install_rename_hook(void);
static void mv_remove_rename_hook(void);

static void finish(const char *reason, int rc)
{
    mv_remove_rename_hook();
    if (mv.opened) kern_exfat_abort_movie();
    mv.opened = false;
    mv.auto_mode = false;
    __atomic_store_n(&mv.auto_ready, 0U, __ATOMIC_RELEASE);
    mv.state = IDLE;
    const char *label = mv.path[15] ? (mv.path + 15) : "auto";
    snprintf(mv.status,sizeof(mv.status),"%s  %.12s  %u MiB", reason, label,
             (unsigned)((mv.pos ? mv.pos : mv.staged)/BLOCK));
    lantern_log_printf("MOVSSD: %s rc=%d live=%llu final=%llu size=%llu temp=%u\n",
                       mv.status, rc, (unsigned long long)mv.staged, (unsigned long long)mv.pos,
                       (unsigned long long)mv.size, (unsigned)mv.saw_temp);
}

void kern_movie_mirror_cancel(void)
{
    if (mv.state != IDLE) finish("Mirror cancelled", -1);
}

void kern_movie_cancel(void)
{
    if (mv.state != IDLE) finish("Mirror cancelled", -1);
    if (dm.armed || dm.hooks_installed) kern_movie_direct_disarm();
}

int kern_movie_arm_auto(void)
{
    if (mv.state != IDLE || dm.armed || kern_rcm_trace_active()) return -16;
    if (!mv.buf) return -22;
    if (!kern_ssd_rtos_mounted()) return -19;
    mv.path[0] = 0;
    mv.temp[0] = 0;
    mv.auto_path[0] = 0;
    mv.auto_ssd[0] = 0;
    __atomic_store_n(&mv.auto_ready, 0U, __ATOMIC_RELEASE);
    mv.opened = false;
    mv.staged = mv.pos = mv.size = 0;
    mv.retries = mv.stable = 0;
    mv.saw_temp = false;
    mv.auto_mode = true;
    mv.started = mv.next = kern_time_ms();
    int hrc = mv_install_rename_hook();
    if (hrc != 0) {
        mv.auto_mode = false;
        snprintf(mv.status, sizeof(mv.status), "Auto-detect hook unavailable (%d)", hrc);
        return hrc;
    }
    mv.state = WAIT_AUTO;
    snprintf(mv.status, sizeof(mv.status), "Auto-Mirror armed. Record any MOV/MP4 on SD.");
    lantern_log_printf("MOVSSD: armed auto-detect\n");
    return 0;
}

int kern_movie_arm(const char *dcim)
{
    if (mv.state != IDLE || dm.armed || kern_rcm_trace_active()) return -16;
    if (!mv.buf || !valid_name(dcim)) return -22;
    if (!kern_ssd_rtos_mounted()) return -19;
    snprintf(mv.path,sizeof(mv.path),"\\DCIM\\%.8s\\%s",dcim,dcim+9);
    snprintf(mv.temp,sizeof(mv.temp),"\\DCIM\\%.8s\\%.8s.mdt",dcim,dcim+9);
    bool exists = false;
    if (kern_broker_file_has_size(mv.path,0,&exists) || exists ||
        kern_broker_file_has_size(mv.temp,0,&exists) || exists) return -17;
    int rc = kern_exfat_open_movie(dcim+9);
    if (rc) return rc;
    mv.opened = true;
    mv.staged = mv.pos = mv.size = 0;
    mv.retries = mv.stable = 0;
    mv.saw_temp = false;
    mv.started = mv.next = kern_time_ms();
    mv.state = FOLLOW;
    snprintf(mv.status,sizeof(mv.status),"Waiting for %s",dcim+9);
    lantern_log_printf("MOVSSD: armed %s\n",mv.path);
    return 0;
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}

/* Only accept a finalized ISO BMFF movie with a movie index and
 * media data. A short read, an open-ended mdat or a temporary file
 * never completes a take. Check the last byte and EOF together. */
static int read_box(bool ssd, uint64_t off, void *dst, size_t cap, size_t *got)
{
    return ssd ? kern_exfat_movie_read_at(off,dst,cap,got)
               : kern_broker_read_at(mv.path,off,dst,cap,got);
}

static uint64_t final_length(bool ssd)
{
    /* The direct output reader has no SD or frame-pool dependency. */
    uint8_t local[16];
    uint8_t *header=ssd ? local : mv.buf;
    uint64_t off = 0;
    bool moov = false, mdat = false;
    for (unsigned i=0; i<32; ++i) {
        size_t n = 0;
        int rc = read_box(ssd,off,header,16,&n);
        if (rc || n<8) {
            if ((ssd && rc) || !moov || !mdat || n || !off) return 0;
            return !read_box(ssd,off-1,header,2,&n) && n==1 ? off : 0;
        }
        const uint8_t *type = header+4;
        if (!i && memcmp(type,"ftyp",4)) return 0;
        uint64_t len = be32(header);
        if (len == 1) {
            if (n<16) return 0;
            len = ((uint64_t)be32(header+8)<<32) | be32(header+12);
            if (len<16) return 0;
        }
        if (len<8 || len > (uint64_t)MAX_BLOCKS*BLOCK-off) return 0;
        if (!memcmp(type,"moov",4) && len>8) moov = true;
        if (!memcmp(type,"mdat",4) && len>8) mdat = true;
        off += len;
    }
    return 0;
}

/* Shared by the mirror and direct movie writer. Require a complete,
 * independently readable SSD index before making a movie visible. */
int kern_movie_commit(uint64_t expected_bytes)
{
    if (!expected_bytes || final_length(true)!=expected_bytes) {
        kern_exfat_abort_movie();
        return -5;
    }
    return kern_exfat_close_clip();
}

void kern_movie_tick(void)
{
    if (mv.state == IDLE) return;
    uint32_t now = kern_time_ms();
    if ((int32_t)(now-mv.next)<0) return;
    if (!kern_ssd_rtos_mounted()) { finish("SSD disconnected",-19); return; }
    size_t got = 0;
    int rc;
    if (mv.state == WAIT_AUTO) {
        if (__atomic_load_n(&mv.auto_ready, __ATOMIC_ACQUIRE)) {
            int orc = kern_exfat_open_movie(mv.auto_ssd);
            if (orc) { finish("SSD open failed", orc); return; }
            snprintf(mv.path, sizeof(mv.path), "%s", mv.auto_path);
            mv.opened = true;
            mv.staged = mv.pos = mv.size = 0;
            mv.retries = mv.stable = 0;
            mv.state = FOLLOW;
            mv.next = now + 200U;
            snprintf(mv.status, sizeof(mv.status), "Detected %.12s...", mv.auto_ssd);
            lantern_log_printf("MOVSSD: auto-detected %s -> SSD %s\n", mv.path, mv.auto_ssd);
            return;
        }
        mv.next = now + 250U;
        if (now - mv.started > 3600000U) finish("Mirror timed out", -110);
        return;
    }
    if (mv.state == FOLLOW) {
        /* Never open mv.temp (.mdt) while the camera's DFS_AvOpen streaming handle
         * owns it — concurrent DFS_Open on an active .mdt crashes stock DFS.
         * Poll mv.path (.MOV/.MP4) cleanly until the camera finishes and renames it. */
        bool exists = false;
        rc = kern_broker_file_has_size(mv.path, 0U, &exists);
        if (rc == -110 || rc == -19) { finish("SD unavailable", rc); return; }
        if (!rc && exists) {
            uint64_t bytes = final_length(false);
            if (bytes) {
                if (bytes == mv.size) ++mv.stable;
                else mv.stable = 0;
                mv.size = bytes;
                if (mv.stable >= 2U) {
                    mv.state = FINISH;
                    return;
                }
                mv.next = now + 250U;
                return;
            }
        }
        mv.next = now + 500U;
        mv.stable = 0;
        if (now-mv.started > 3600000U) finish("Mirror timed out",-110);
        return;
    }

    /* The camera can rewrite the front index or any other block at close.
     * Copy in 256 KiB slices when no 1 MiB staging CRC table is active so UI
     * button presses stay responsive (~10 ms/tick instead of ~50 ms/tick). */
    const size_t step = (mv.pos < mv.staged) ? BLOCK : (256U * 1024U);
    size_t want = mv.size-mv.pos > step ? step : (size_t)(mv.size-mv.pos);
    rc = kern_broker_read_at(mv.path,mv.pos,mv.buf,want,&got);
    if (rc || got!=want) {
        if (++mv.retries>5) finish("SD read failed",rc);
        mv.next = now+250;
        return;
    }
    mv.retries = 0;
    if (mv.pos >= mv.staged || s5rv_crc32(mv.buf,want)!=mv.hash[mv.pos/BLOCK])
        rc = kern_exfat_movie_write_at(mv.pos,mv.buf,want);
    if (rc) { finish("SSD finalize failed",rc); return; }
    mv.pos += want;
    snprintf(mv.status,sizeof(mv.status),"Checking %.12s  %u%%",mv.path+15,
             (unsigned)(100*mv.pos/mv.size));
    if (mv.pos != mv.size) return;
    if (final_length(false)!=mv.size) { finish("Movie changed",-5); return; }
    rc = kern_movie_commit(mv.size);
    mv.opened = false;
    finish(rc ? "SSD close failed" : "SSD saved",rc);
}

/* ==================== Direct Movie SSD Hook Engine ==================== */

#ifndef LANTERN_HOST_TEST
extern uint16_t orig_dfs_open(uint64_t vol, uint64_t *fh_out, const char *path, uint16_t mode, uint16_t flag, void *opt);
extern uint16_t orig_dfs_close(uint64_t fh, void *opt);
extern uint16_t orig_dfs_read(uint64_t fh, void *buf, uint32_t len, uint32_t *got_out, uint8_t flag, void *opt);
extern uint16_t orig_dfs_write(uint64_t fh, const void *buf, uint32_t len, uint32_t *wrote_out, uint8_t flag, void *opt);
extern uint16_t orig_dfs_seek(uint64_t fh, int64_t offset, uint16_t whence, uint16_t flag, void *opt);
extern uint16_t orig_dfs_getpos(uint64_t fh, uint64_t *pos_out, void *opt);
extern uint16_t orig_dfs_rename(uint64_t vol, const char *old_path, const char *new_path, void *opt);
extern uint16_t orig_dfs_delete(uint64_t vol, const char *path, uint8_t f0, uint8_t f1, void *opt);
extern uint16_t orig_dfs_trunc(uint64_t vol, const char *path, uint64_t new_size, void *opt);
extern uint16_t orig_dfs_combine(uint64_t vol, const char *path1, const char *path2, uint16_t mode, void *opt);
extern uint16_t orig_dfs_getattr(uint64_t vol, const char *path, uint32_t *attr_out, void *opt);
extern uint16_t orig_dfs_setattr(uint64_t vol, const char *path, uint32_t attr, void *opt);
extern uint16_t orig_dfs_getfilesize(uint64_t fh, uint64_t *size_out);
extern uint16_t orig_dfs_avwrite_async7(uint64_t vol, uint64_t fh, void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint32_t size, uint64_t flags);
extern uint16_t orig_dfs_avwrite_async(uint64_t vol, uint64_t fh, void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint64_t off, uint32_t size, uint8_t flags);
extern uint16_t orig_dfs_avseek(uint64_t fh, int64_t offset, uint16_t whence, uint16_t flag, void *opt);
extern uint16_t orig_dfs_avopen(uint64_t vol, uint64_t *fh_out, const char *path, uint16_t mode, uint16_t flag, void *opt);
extern uint16_t orig_dfs_avstart(uint64_t fh, void *ring_info, uint32_t swap);
extern uint16_t orig_dfs_avclose(uint64_t fh, void *opt);
extern uint16_t orig_dfs_avinfo(uint64_t fh, void *info_out);
#else
static const uint8_t *g_host_mvd_data;
static size_t         g_host_mvd_len;
static size_t         g_host_mvd_pos;
void kern_movie_direct_host_set_mvd(const uint8_t *data, size_t len)
{ g_host_mvd_data = data; g_host_mvd_len = len; g_host_mvd_pos = 0U; }

static uint16_t orig_dfs_open(uint64_t vol, uint64_t *fh_out, const char *path, uint16_t mode, uint16_t flag, void *opt)
{ (void)vol; (void)path; (void)mode; (void)flag; (void)opt; g_host_mvd_pos = 0U; if (fh_out) *fh_out = 0x100ULL; return 0; }
static uint16_t orig_dfs_close(uint64_t fh, void *opt) { (void)fh; (void)opt; return 0; }
static uint16_t orig_dfs_read(uint64_t fh, void *buf, uint32_t len, uint32_t *got_out, uint8_t flag, void *opt)
{
    (void)fh; (void)flag; (void)opt;
    size_t got = 0U;
    if (g_host_mvd_data && g_host_mvd_pos < g_host_mvd_len && buf && len) {
        got = g_host_mvd_len - g_host_mvd_pos;
        if (got > len) got = len;
        memcpy(buf, g_host_mvd_data + g_host_mvd_pos, got);
        g_host_mvd_pos += got;
    }
    if (got_out) *got_out = (uint32_t)got;
    return 0;
}
static uint16_t orig_dfs_write(uint64_t fh, const void *buf, uint32_t len, uint32_t *wrote_out, uint8_t flag, void *opt)
{ (void)fh; (void)buf; (void)flag; (void)opt; if (wrote_out) *wrote_out = len; return 0; }
static uint16_t orig_dfs_seek(uint64_t fh, int64_t offset, uint16_t whence, uint16_t flag, void *opt)
{ (void)fh; (void)offset; (void)whence; (void)flag; (void)opt; return 0; }
static uint16_t orig_dfs_getpos(uint64_t fh, uint64_t *pos_out, void *opt)
{ (void)fh; (void)opt; if (pos_out) *pos_out = 0; return 0; }
static uint16_t orig_dfs_rename(uint64_t vol, const char *old_path, const char *new_path, void *opt)
{ (void)vol; (void)old_path; (void)new_path; (void)opt; return 0; }
static uint16_t orig_dfs_delete(uint64_t vol, const char *path, uint8_t f0, uint8_t f1, void *opt)
{ (void)vol; (void)path; (void)f0; (void)f1; (void)opt; return 0; }
static uint16_t orig_dfs_trunc(uint64_t vol, const char *path, uint64_t new_size, void *opt)
{ (void)vol; (void)path; (void)new_size; (void)opt; return 0; }
static uint16_t orig_dfs_combine(uint64_t vol, const char *path1, const char *path2, uint16_t mode, void *opt)
{ (void)vol; (void)path1; (void)path2; (void)mode; (void)opt; return 0; }
static uint16_t orig_dfs_getattr(uint64_t vol, const char *path, uint32_t *attr_out, void *opt)
{ (void)vol; (void)path; (void)opt; if (attr_out) *attr_out = 0x20U; return 0; }
static uint16_t orig_dfs_setattr(uint64_t vol, const char *path, uint32_t attr, void *opt)
{ (void)vol; (void)path; (void)attr; (void)opt; return 0; }
static uint16_t orig_dfs_getfilesize(uint64_t fh, uint64_t *size_out)
{ (void)fh; if (size_out) *size_out = g_host_mvd_data ? g_host_mvd_len : 0ULL; return 0; }
static uint16_t orig_dfs_avwrite_async7(uint64_t vol, uint64_t fh, void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint32_t size, uint64_t flags)
{ (void)vol; (void)fh; (void)cb; (void)stream_ctx; (void)cur_buf; (void)size; (void)flags; return 0; }
static uint16_t orig_dfs_avwrite_async(uint64_t vol, uint64_t fh, void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint64_t off, uint32_t size, uint8_t flags)
{ (void)vol; (void)fh; (void)cb; (void)stream_ctx; (void)cur_buf; (void)off; (void)size; (void)flags; return 0; }
static uint16_t orig_dfs_avseek(uint64_t fh, int64_t offset, uint16_t whence, uint16_t flag, void *opt)
{ (void)fh; (void)offset; (void)whence; (void)flag; (void)opt; return 0; }
static uint16_t orig_dfs_avopen(uint64_t vol, uint64_t *fh_out, const char *path, uint16_t mode, uint16_t flag, void *opt)
{ (void)vol; (void)path; (void)mode; (void)flag; (void)opt; if (fh_out) *fh_out = 0x101ULL; return 0; }
static uint16_t orig_dfs_avstart(uint64_t fh, void *ring_info, uint32_t swap)
{ (void)fh; (void)ring_info; (void)swap; return 0; }
static uint16_t orig_dfs_avclose(uint64_t fh, void *opt) { (void)fh; (void)opt; return 0; }
static uint16_t orig_dfs_avinfo(uint64_t fh, void *info_out)
{ (void)fh; (void)info_out; return 0xA401U; /* stock rejects non-table handles! */ }
#endif

/* Stage foreign (non-pool) buffers through g_pool_base in 2 MiB DMA-safe chunks
 * so xHCI uses full 2 MiB transfers instead of 64 KiB bounce fragmentation (32x
 * fewer USB TDs/doorbells on All-I 400/800 Mbps and 4K 48p streams).
 * Caller MUST hold dm_lock(). */
#define DMOV_STAGE_CHUNK (2U * 1024U * 1024U)
static int dm_write_staged(uint64_t off, const void *buf, size_t len)
{
    if (!len) return 0;
#ifndef LANTERN_HOST_TEST
    if (!lantern_own_cached((uintptr_t)buf, len) && g_pool_base && g_pool_bytes >= DMOV_STAGE_CHUNK) {
        const uint8_t *p = (const uint8_t *)buf;
        size_t done = 0U;
        while (done < len) {
            size_t chunk = len - done;
            if (chunk > DMOV_STAGE_CHUNK) chunk = DMOV_STAGE_CHUNK;
            memcpy(g_pool_base, p + done, chunk);
            int rc = kern_exfat_movie_write_at(off + done, g_pool_base, chunk);
            if (rc) return rc;
            done += chunk;
        }
        return 0;
    }
#endif
    return kern_exfat_movie_write_at(off, buf, len);
}

static void dm_process_one(const dmov_req_t *req, uint32_t tail)
{
    int rc = 0;
    dm_lock();
    bool first = dm.av_pos == 0;
    if (!dm.opened || !kern_ssd_rtos_mounted()) {
        rc = -19;
    } else if (dm.state == DM_ERROR) {
        rc = -5;
    } else if (req->size > 0U) {
        uintptr_t cur = (uintptr_t)req->buf;
        if (req->ring_start && req->ring_end > req->ring_start && cur >= req->ring_start && cur < req->ring_end &&
            req->size > req->ring_end - cur) {
            size_t n1 = (size_t)(req->ring_end - cur);
            size_t n2 = req->size - n1;
            if (g_pool_base && g_pool_bytes >= DMOV_STAGE_CHUNK && n1 + n2 <= DMOV_STAGE_CHUNK) {
                /* Coalesce wrapped ring tail + head into a single contiguous DMA write */
                memcpy(g_pool_base, (const void *)cur, n1);
                memcpy(g_pool_base + n1, (const void *)req->ring_start, n2);
                rc = kern_exfat_movie_write_at(dm.av_pos, g_pool_base, n1 + n2);
                if (!rc) dm.av_pos += n1 + n2;
            } else {
                rc = dm_write_staged(dm.av_pos, (const void *)cur, n1);
                if (!rc) dm.av_pos += n1;
                if (!rc && n2) {
                    rc = dm_write_staged(dm.av_pos, (const void *)req->ring_start, n2);
                    if (!rc) dm.av_pos += n2;
                }
            }
        } else {
            rc = dm_write_staged(dm.av_pos, req->buf, req->size);
            if (!rc) dm.av_pos += req->size;
        }
        if (!rc) {
            if (dm.av_pos > dm.written_bytes) dm.written_bytes = dm.av_pos;
            snprintf(dm.status, sizeof(dm.status), "Direct %.12s  %u MiB",
                     dm.ssd_name, (unsigned)(dm.written_bytes / BLOCK));
        } else {
            dm.state = DM_ERROR;
            snprintf(dm.status, sizeof(dm.status), "Direct SSD write failed (%d)", rc);
        }
    }
    /* A seek or close waiting on q_tail must never overtake the actual
     * media write. Retire before calling back so callbacks may re-enter. */
    __atomic_store_n(&dm.q_tail, tail + 1U, __ATOMIC_RELEASE);
    dm_unlock();
    if (rc || first)
        lantern_log_printf("DMOV: AvWrite done slot=%u size=%u rc=%d\n",
                           (unsigned)tail, (unsigned)req->size, rc);
    if (req->cb) {
        dmov_av_res_t res;
        res.stream_ctx = req->stream_ctx;
        res.dfs_err    = rc ? 0xA401U : 0U;
        res.pad        = 0U;
        res.written    = rc ? 0U : req->size;
        req->cb(&res);
    }
}

static bool dm_drain_queue(void)
{
    for (uint32_t spins = 0U; spins < 30000U; ++spins) {
        uint32_t h = __atomic_load_n(&dm.q_head, __ATOMIC_ACQUIRE);
        uint32_t t = __atomic_load_n(&dm.q_tail, __ATOMIC_ACQUIRE);
        if (h == t) return true;
#ifdef LANTERN_HOST_TEST
        dmov_req_t req = dm.q[t % DMOV_Q_CAP];
        dm_process_one(&req, t);
#else
        kern_sleep_ms(1);
#endif
    }
    lantern_log_printf("DMOV: drain timeout head=%u tail=%u\n",
                       (unsigned)__atomic_load_n(&dm.q_head, __ATOMIC_ACQUIRE),
                       (unsigned)__atomic_load_n(&dm.q_tail, __ATOMIC_ACQUIRE));
    return false;
}

#ifdef LANTERN_HOST_TEST
void kern_movie_direct_host_pump(void)
{
    dm_drain_queue();
}
#else
typedef int32_t (*dmov_cre_tsk_fn)(const void *pk_ctsk);
typedef int32_t (*dmov_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*dmov_exd_tsk_fn)(void);
typedef int32_t (*dmov_slp_tsk_fn)(int32_t tmout);
typedef int32_t (*dmov_wup_tsk_fn)(int32_t tskid);
#define DMOV_TK_WUP_TSK_VA S5II_TK_WUP_TSK_VA

typedef struct {
    void     *exinf;
    uint32_t  tskatr;
    uint32_t  _pad0;
    void    (*task)(int32_t stacd, void *exinf);
    int32_t   itskpri;
    int32_t   stksz;
    int32_t   sstksz;
    int32_t   _pad1;
    void     *stkptr;
    void     *uatb;
    int32_t   lsid;
    int32_t   resid;
    char      dsname[8];
    void     *bufptr;
} dmov_T_CTSK;

static void dm_worker_entry(int32_t stacd, void *exinf)
{
    (void)stacd; (void)exinf;
    dmov_slp_tsk_fn slp = (dmov_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    __atomic_store_n(&dm.worker_alive, 1U, __ATOMIC_RELEASE);
    for (;;) {
        uint32_t h = __atomic_load_n(&dm.q_head, __ATOMIC_ACQUIRE);
        uint32_t t = __atomic_load_n(&dm.q_tail, __ATOMIC_ACQUIRE);
        if (t != h) {
            dmov_req_t req = dm.q[t % DMOV_Q_CAP];
            dm_process_one(&req, t);
            continue;
        }
        if (__atomic_load_n(&dm.worker_stop, __ATOMIC_ACQUIRE)) break;
        (void)slp(5);
    }
    __atomic_store_n(&dm.worker_alive, 0U, __ATOMIC_RELEASE);
    ((dmov_exd_tsk_fn)S5II_TK_EXD_TSK_VA)();
    for (;;) {}
}

static int dm_worker_start(void)
{
    if (__atomic_load_n(&dm.worker_alive, __ATOMIC_ACQUIRE)) return 0;
    __atomic_store_n(&dm.worker_stop, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&dm.q_head, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&dm.q_tail, 0U, __ATOMIC_RELEASE);
    dmov_T_CTSK c;
    memset(&c, 0, sizeof(c));
    c.tskatr  = 0x00000043U; /* TA_HLNG | TA_SSTKSZ | TA_DSNAME, general regs only */
    c.task    = dm_worker_entry;
    c.itskpri = 118;
    c.sstksz  = 0x8000; /* 32 KiB stack */
    memcpy(c.dsname, "LBMOV\0\0\0", 8);
    int32_t tid = ((dmov_cre_tsk_fn)S5II_TK_CRE_TSK_VA)(&c);
    if (tid <= 0) return -12;
    if (((dmov_sta_tsk_fn)S5II_TK_STA_TSK_VA)(tid, 0) != 0) return -12;
    for (uint32_t ms = 0U; ms < 200U; ++ms) {
        if (__atomic_load_n(&dm.worker_alive, __ATOMIC_ACQUIRE)) {
            dm.worker_tid = tid;
            return 0;
        }
        kern_sleep_ms(1);
    }
    __atomic_store_n(&dm.worker_stop, 1U, __ATOMIC_RELEASE);
    return -110;
}

static void dm_worker_stop(void)
{
    if (!__atomic_load_n(&dm.worker_alive, __ATOMIC_ACQUIRE)) {
        dm.worker_tid = 0;
        return;
    }
    __atomic_store_n(&dm.worker_stop, 1U, __ATOMIC_RELEASE);
    if (dm.worker_tid > 0) (void)((dmov_wup_tsk_fn)DMOV_TK_WUP_TSK_VA)(dm.worker_tid);
    for (uint32_t ms = 0U; ms < 500U; ++ms) {
        if (!__atomic_load_n(&dm.worker_alive, __ATOMIC_ACQUIRE)) break;
        if ((ms % 10U) == 0U && dm.worker_tid > 0)
            (void)((dmov_wup_tsk_fn)DMOV_TK_WUP_TSK_VA)(dm.worker_tid);
        kern_sleep_ms(1);
    }
    dm.worker_tid = 0;
}
#endif

static int dm_begin_take(uint64_t vol, const char *path, const char ssd_name[16])
{
    int rc = kern_exfat_open_movie(ssd_name);
    if (rc) return rc;
    dm.vol           = vol;
    dm.opened        = true;
    dm.committed     = false;
    dm.av_pos        = 0ULL;
    dm.wr_pos        = 0ULL;
    dm.rd_pos        = 0ULL;
    dm.written_bytes = 0ULL;
    dm.av_calls = dm.wr_calls = dm.rd_calls = 0U;
    snprintf(dm.path_open, sizeof(dm.path_open), "%s", path);
    snprintf(dm.path_final, sizeof(dm.path_final), "%s", path);
    memcpy(dm.ssd_name, ssd_name, 13U);
    snprintf(dm.status, sizeof(dm.status), "Direct %.12s  0 MiB", dm.ssd_name);
    lantern_log_printf("DMOV: opened %s -> SSD %s\n", dm.path_open, dm.ssd_name);
    return 0;
}

static int dm_try_commit_locked(void)
{
    if (!dm.opened || dm.committed) return 0;
    uint64_t sz = kern_exfat_movie_size();
    if (!sz || final_length(true) != sz) return -11; /* not finalized yet */
    int rc = kern_movie_commit(sz);
    dm.opened = false;
    if (!rc) {
        dm.committed = true;
        dm.state = DM_SAVED;
        dm.written_bytes = sz;
        dm.takes_saved++;
        snprintf(dm.status, sizeof(dm.status), "Saved %.12s  %u MiB (%u)",
                 dm.ssd_name, (unsigned)(sz / BLOCK), (unsigned)dm.takes_saved);
        lantern_log_printf("DMOV: saved %s (%llu B, av=%u wr=%u rd=%u, takes=%u)\n",
                           dm.ssd_name, (unsigned long long)sz,
                           (unsigned)dm.av_calls, (unsigned)dm.wr_calls, (unsigned)dm.rd_calls,
                           (unsigned)dm.takes_saved);
    } else {
        dm.state = DM_ERROR;
        snprintf(dm.status, sizeof(dm.status), "Direct SSD close failed (%d)", rc);
    }
    return rc;
}

uint16_t kern_movie_hook_dfs_avopen(uint64_t vol, uint64_t *fh_out, const char *path,
                                    uint16_t mode, uint16_t flag, void *opt)
{
    char ssd_name[16];
    bool is_mdt = false;
    if (dm.armed && mode == 1U && path && parse_dcim_movie_path(path, ssd_name, &is_mdt)) {
        dm_lock();
        if ((dm.state == DM_ARMED || dm.state == DM_SAVED || dm.state == DM_ERROR) &&
            kern_ssd_rtos_mounted()) {
            if (dm.opened && !dm.committed) {
                kern_exfat_abort_movie();
                dm.opened = false;
            }
            int rc = dm_begin_take(vol, path, ssd_name);
            if (!rc) {
                dm.state = DM_STREAMING;
                if (fh_out) *fh_out = DIRECT_FH_AV;
                dm_unlock();
                return 0U;
            }
            lantern_log_printf("DMOV: AvOpen SSD err=%d for %s\n", rc, path);
        }
        dm_unlock();
    }
    return orig_dfs_avopen(vol, fh_out, path, mode, flag, opt);
}

uint16_t kern_movie_hook_dfs_avstart(uint64_t fh, void *ring_info, uint32_t swap)
{
    if (fh == DIRECT_FH_AV) {
        lantern_log_printf("DMOV: AvStart ok (swap=%u)\n", (unsigned)swap);
        return 0U;
    }
    return orig_dfs_avstart(fh, ring_info, swap);
}

static uint16_t dm_enqueue_avwrite(void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint32_t size)
{
    if (size && !cur_buf) return 0xA401U;
    /* Wait if the 16-slot async ring is momentarily full. */
    for (uint32_t wait = 0U; wait < 5000U; ++wait) {
        uint32_t h = __atomic_load_n(&dm.q_head, __ATOMIC_ACQUIRE);
        uint32_t t = __atomic_load_n(&dm.q_tail, __ATOMIC_ACQUIRE);
        if ((h - t) < DMOV_Q_CAP) {
            dmov_req_t *slot = &dm.q[h % DMOV_Q_CAP];
            slot->buf        = (const uint8_t *)cur_buf;
            slot->ring_start = stream_ctx ? *(const uint64_t *)((const uint8_t *)stream_ctx + 0x18U) : 0ULL;
            slot->ring_end   = stream_ctx ? *(const uint64_t *)((const uint8_t *)stream_ctx + 0x20U) : 0ULL;
            /* A single callback owns at most one revolution. Refuse an
             * impossible extent before touching memory past the second span. */
            uintptr_t cur = (uintptr_t)cur_buf;
            if (slot->ring_start && cur >= slot->ring_start && cur < slot->ring_end &&
                size > slot->ring_end - slot->ring_start) {
                lantern_log_printf("DMOV: invalid AvWrite size=%u ring=%lu\n",
                    (unsigned)size, (unsigned long)(slot->ring_end - slot->ring_start));
                return 0xA401U;
            }
            slot->size       = size;
            slot->cb         = cb;
            slot->stream_ctx = stream_ctx;
            uint32_t n = ++dm.av_calls;
            if (n == 1U) {
                lantern_log_printf("DMOV: first AvWrite size=%u buf=0x%lx ring=0x%lx..0x%lx\n",
                                   (unsigned)size, (unsigned long)(uintptr_t)cur_buf,
                                   (unsigned long)slot->ring_start, (unsigned long)slot->ring_end);
            }
            __atomic_store_n(&dm.q_head, h + 1U, __ATOMIC_RELEASE);
#ifndef LANTERN_HOST_TEST
            if (dm.worker_tid > 0) (void)((dmov_wup_tsk_fn)DMOV_TK_WUP_TSK_VA)(dm.worker_tid);
#endif
            return 0U;
        }
#ifdef LANTERN_HOST_TEST
        dm_drain_queue();
#else
        kern_sleep_ms(1);
#endif
    }
    lantern_log_printf("DMOV: AvWrite queue timeout\n");
    return 0xA401U;
}

/* CFS_WriteStream (0x11cb32fb0/33148/33170) steady-state 7-arg async write (0x11CF343A0). */
uint16_t kern_movie_hook_dfs_avwrite_async7(uint64_t vol, uint64_t fh, void (*cb)(void *),
                                            void *stream_ctx, const void *cur_buf,
                                            uint32_t size, uint64_t flags)
{
    if (fh != DIRECT_FH_AV)
        return orig_dfs_avwrite_async7(vol, fh, cb, stream_ctx, cur_buf, size, flags);
    return dm_enqueue_avwrite(cb, stream_ctx, cur_buf, size);
}

/* CFS_WriteStream tail/flush 8-arg async write (0x11CF34510). */
uint16_t kern_movie_hook_dfs_avwrite_async(uint64_t vol, uint64_t fh, void (*cb)(void *),
                                           void *stream_ctx, const void *cur_buf,
                                           uint64_t off, uint32_t size, uint8_t flags)
{
    if (fh != DIRECT_FH_AV)
        return orig_dfs_avwrite_async(vol, fh, cb, stream_ctx, cur_buf, off, size, flags);
    (void)off; (void)flags;
    return dm_enqueue_avwrite(cb, stream_ctx, cur_buf, size);
}

uint16_t kern_movie_hook_dfs_seek(uint64_t fh, int64_t offset, uint16_t whence,
                                  uint16_t flag, void *opt);

/* CFS_WriteStream AV seek (0x11CF34E60). */
uint16_t kern_movie_hook_dfs_avseek(uint64_t fh, int64_t offset, uint16_t whence,
                                    uint16_t flag, void *opt)
{
    if (fh != DIRECT_FH_AV && fh != DIRECT_FH_WR && fh != DIRECT_FH_RD)
        return orig_dfs_avseek(fh, offset, whence, flag, opt);
    if (!dm_drain_queue()) return 0xA401U;
    return kern_movie_hook_dfs_seek(fh, offset, whence, flag, opt);
}

uint16_t kern_movie_hook_dfs_avclose(uint64_t fh, void *opt)
{
    if (fh != DIRECT_FH_AV) return orig_dfs_avclose(fh, opt);
    if (!dm_drain_queue()) return 0xA401U;
    dm_lock();
    bool failed = dm.state == DM_ERROR;
    if (dm.state == DM_STREAMING) dm.state = DM_AV_CLOSED;
    lantern_log_printf("DMOV: AvClose (av_calls=%u bytes=%llu)\n",
                       (unsigned)dm.av_calls, (unsigned long long)dm.written_bytes);
    dm_unlock();
    return failed ? 0xA401U : 0U;
}

uint16_t kern_movie_hook_dfs_avinfo(uint64_t fh, void *info_out)
{
    if (fh == DIRECT_FH_AV || fh == DIRECT_FH_WR || fh == DIRECT_FH_RD) {
        if (!info_out) return 0xA401U;
        /* Exact 20-byte layout filled by stock 0x11CF38A10:
         *  [0] cluster/block bytes, [1] AU bytes, [2] stream chunk bytes (clamped >= 4 MiB),
         *  [3] speed-class mode (0), [4] flags (0). */
        uint32_t *u = (uint32_t *)info_out;
        u[0] = 1024U * 1024U;
        u[1] = 4U * 1024U * 1024U;
        u[2] = 4U * 1024U * 1024U;
        u[3] = 0U;
        u[4] = 0U;
        return 0U;
    }
    return orig_dfs_avinfo(fh, info_out);
}

uint16_t kern_movie_hook_dfs_open(uint64_t vol, uint64_t *fh_out, const char *path,
                                  uint16_t mode, uint16_t flag, void *opt)
{
    if (dm.armed && path_might_be_dcim(path)) {
        char ssd_name[16];
        bool is_mdt = false;
        dm_lock();
        /* 1. Post-stream finalize open on the active movie path */
        if ((dm.state == DM_AV_CLOSED || dm.state == DM_FINALIZING) && dm.opened &&
            (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
            dm.wr_pos = 0ULL;
            dm.state  = DM_FINALIZING;
            if (fh_out) *fh_out = DIRECT_FH_WR;
            dm_unlock();
            return 0U;
        }
        /* 2. Post-commit read-only open (camera thumbnailer / DB indexing) */
        if (dm.state == DM_SAVED && mode == 0U &&
            (path_eq_ci(path, dm.path_final) || path_eq_ci(path, dm.path_open))) {
            dm.rd_pos = 0ULL;
            if (fh_out) *fh_out = DIRECT_FH_RD;
            dm_unlock();
            return 0U;
        }
        /* 3. Non-AV write open for a brand-new DCIM .MOV/.MP4 take (leave .mdt exclusively to DFS_AvOpen,
         * and never clobber an already-saved take on a post-save metadata/re-open pass!). */
        if ((dm.state == DM_ARMED || dm.state == DM_SAVED || dm.state == DM_ERROR) && mode != 0U &&
            kern_ssd_rtos_mounted() &&
            !path_eq_ci(path, dm.path_final) && !path_eq_ci(path, dm.path_open) &&
            parse_dcim_movie_path(path, ssd_name, &is_mdt) && !is_mdt) {
            if (dm.opened && !dm.committed) {
                kern_exfat_abort_movie();
                dm.opened = false;
            }
            int rc = dm_begin_take(vol, path, ssd_name);
            if (!rc) {
                dm.state = DM_FINALIZING;
                if (fh_out) *fh_out = DIRECT_FH_WR;
                dm_unlock();
                return 0U;
            }
        }
        dm_unlock();
    }
    return orig_dfs_open(vol, fh_out, path, mode, flag, opt);
}

uint16_t kern_movie_hook_dfs_close(uint64_t fh, void *opt)
{
    if (fh == DIRECT_FH_RD) return 0U;
    if (fh == DIRECT_FH_WR) {
        if (!dm_drain_queue()) return 0xA401U;
        dm_lock();
        int rc = dm_try_commit_locked();
        if (rc == -11) {
            /* Not a complete ISO BMFF yet; stay open for a follow-up finalize pass or rename. */
            dm.state = DM_AV_CLOSED;
            rc = 0;
        }
        dm_unlock();
        return rc ? 0xA401U : 0U;
    }
    if (fh == DIRECT_FH_AV) return kern_movie_hook_dfs_avclose(fh, opt);
    return orig_dfs_close(fh, opt);
}

uint16_t kern_movie_hook_dfs_read(uint64_t fh, void *buf, uint32_t len, uint32_t *got_out,
                                  uint8_t flag, void *opt)
{
    if (fh != DIRECT_FH_WR && fh != DIRECT_FH_RD)
        return orig_dfs_read(fh, buf, len, got_out, flag, opt);
    size_t got = 0U;
    int rc;
    dm_lock();
    if (fh == DIRECT_FH_WR) {
        rc = kern_exfat_movie_read_at(dm.wr_pos, buf, len, &got);
        if (!rc) dm.wr_pos += got;
    } else {
        rc = kern_exfat_last_movie_read_at(dm.rd_pos, buf, len, &got);
        if (!rc) dm.rd_pos += got;
    }
    dm.rd_calls++;
    dm_unlock();
    if (got_out) *got_out = (uint32_t)got;
    return rc ? 0xA401U : 0U;
}

uint16_t kern_movie_hook_dfs_write(uint64_t fh, const void *buf, uint32_t len, uint32_t *wrote_out,
                                   uint8_t flag, void *opt)
{
    if (fh != DIRECT_FH_WR && fh != DIRECT_FH_AV)
        return orig_dfs_write(fh, buf, len, wrote_out, flag, opt);
    dm_lock();
    uint64_t *pos = (fh == DIRECT_FH_AV) ? &dm.av_pos : &dm.wr_pos;
    int rc = len ? dm_write_staged(*pos, buf, len) : 0;
    if (!rc) {
        *pos += len;
        uint64_t sz = kern_exfat_movie_size();
        if (sz > dm.written_bytes) dm.written_bytes = sz;
        dm.wr_calls++;
        snprintf(dm.status, sizeof(dm.status), "Direct %.12s  %u MiB",
                 dm.ssd_name, (unsigned)(dm.written_bytes / BLOCK));
    } else {
        dm.state = DM_ERROR;
        snprintf(dm.status, sizeof(dm.status), "Direct SSD write failed (%d)", rc);
    }
    dm_unlock();
    if (wrote_out) *wrote_out = rc ? 0U : len;
    return rc ? 0xA401U : 0U;
}

uint16_t kern_movie_hook_dfs_seek(uint64_t fh, int64_t offset, uint16_t whence,
                                  uint16_t flag, void *opt)
{
    if (fh != DIRECT_FH_WR && fh != DIRECT_FH_RD && fh != DIRECT_FH_AV)
        return orig_dfs_seek(fh, offset, whence, flag, opt);
    dm_lock();
    uint64_t *pos = (fh == DIRECT_FH_RD) ? &dm.rd_pos : (fh == DIRECT_FH_AV ? &dm.av_pos : &dm.wr_pos);
    uint64_t sz   = kern_exfat_movie_size();
    int64_t base  = (whence == 0U) ? 0LL : (whence == 1U ? (int64_t)*pos : (int64_t)sz);
    int64_t next  = base + offset;
    if (next < 0LL) next = 0LL;
    if ((uint64_t)next > sz) next = (int64_t)sz;
    *pos = (uint64_t)next;
    dm_unlock();
    return 0U;
}

uint16_t kern_movie_hook_dfs_getpos(uint64_t fh, uint64_t *pos_out, void *opt)
{
    if (fh != DIRECT_FH_WR && fh != DIRECT_FH_RD && fh != DIRECT_FH_AV)
        return orig_dfs_getpos(fh, pos_out, opt);
    dm_lock();
    if (pos_out) *pos_out = (fh == DIRECT_FH_RD) ? dm.rd_pos : (fh == DIRECT_FH_AV ? dm.av_pos : dm.wr_pos);
    dm_unlock();
    return 0U;
}

uint16_t kern_movie_hook_dfs_getfilesize(uint64_t fh, uint64_t *size_out)
{
    if (fh != DIRECT_FH_WR && fh != DIRECT_FH_RD && fh != DIRECT_FH_AV)
        return orig_dfs_getfilesize(fh, size_out);
    dm_lock();
    if (size_out) *size_out = kern_exfat_movie_size();
    dm_unlock();
    return 0U;
}

uint16_t kern_movie_hook_dfs_rename(uint64_t vol, const char *old_path, const char *new_path, void *opt)
{
    if (dm.armed && path_might_be_dcim(old_path) && new_path &&
        (path_eq_ci(old_path, dm.path_open) || path_eq_ci(old_path, dm.path_final))) {
        if (!dm_drain_queue()) return 0xA401U;
        dm_lock();
        if (dm.state != DM_OFF && dm.state != DM_ARMED &&
            (path_eq_ci(old_path, dm.path_open) || path_eq_ci(old_path, dm.path_final))) {
            char new_ssd[16];
            bool is_mdt = false;
            int rc = 0;
            if (parse_dcim_movie_path(new_path, new_ssd, &is_mdt) && !is_mdt) {
                rc = kern_exfat_set_movie_name(new_ssd);
                if (!rc) memcpy(dm.ssd_name, new_ssd, 13U);
            }
            snprintf(dm.path_final, sizeof(dm.path_final), "%s", new_path);
            if (!rc && dm.opened && !dm.committed) {
                uint64_t sz = kern_exfat_movie_size();
                rc = kern_movie_commit(sz);
                dm.opened = false;
                if (!rc) {
                    dm.committed = true;
                    dm.state = DM_SAVED;
                    dm.written_bytes = sz;
                    dm.takes_saved++;
                    snprintf(dm.status, sizeof(dm.status), "Saved %.12s  %u MiB (%u)",
                             dm.ssd_name, (unsigned)(sz / BLOCK), (unsigned)dm.takes_saved);
                } else {
                    dm.state = DM_ERROR;
                    snprintf(dm.status, sizeof(dm.status), "Direct SSD finalize failed (%d)", rc);
                }
            } else if (!rc && dm.committed) {
                snprintf(dm.status, sizeof(dm.status), "Saved %.12s  %u MiB (%u)",
                         dm.ssd_name, (unsigned)(dm.written_bytes / BLOCK), (unsigned)dm.takes_saved);
            }
            lantern_log_printf("DMOV: rename %s -> %s rc=%d\n", old_path, new_path, rc);
            dm_unlock();
            return rc ? 0xA401U : 0U;
        }
        dm_unlock();
    }
    uint16_t ret = orig_dfs_rename(vol, old_path, new_path, opt);
    /* Read-only passive observer for Auto-Detect Movie Mirror (does not alter SD rename) */
    if (ret == 0U && mv.state == WAIT_AUTO && !__atomic_load_n(&mv.auto_ready, __ATOMIC_ACQUIRE) &&
        new_path && path_might_be_dcim(new_path)) {
        char ssd_name[16];
        bool is_mdt = false;
        if (parse_dcim_movie_path(new_path, ssd_name, &is_mdt) && !is_mdt) {
            const char *p = new_path;
            if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') p += 2;
            size_t i = 0U;
            for (; p[i] && i + 1U < sizeof(mv.auto_path); ++i)
                mv.auto_path[i] = (p[i] == '/') ? '\\' : up_ascii(p[i]);
            mv.auto_path[i] = 0;
            memcpy(mv.auto_ssd, ssd_name, 13U);
            __atomic_store_n(&mv.auto_ready, 1U, __ATOMIC_RELEASE);
        }
    }
    return ret;
}

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint64_t rd_be64(const uint8_t *p)
{
    return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}

static void wr_be64(uint8_t *p, uint64_t v)
{
    wr_be32(p, (uint32_t)(v >> 32));
    wr_be32(p + 4, (uint32_t)v);
}

static int dm_shift_chunk_offsets(uint8_t *buf, size_t start, size_t end, uint64_t pad, unsigned depth)
{
    if (depth > 8U) return 0;
    size_t off = start;
    while (off + 8U <= end) {
        uint64_t sz = be32(buf + off);
        size_t hdr = 8U;
        if (sz == 1ULL) {
            if (off + 16U > end) break;
            sz = rd_be64(buf + off + 8U);
            hdr = 16U;
        } else if (sz == 0ULL) {
            sz = (uint64_t)(end - off);
        }
        if (sz < hdr || sz > (uint64_t)(end - off)) break;
        const uint8_t *tag = buf + off + 4U;
        if (memcmp(tag, "co64", 4) == 0 && sz >= hdr + 8U) {
            uint32_t cnt = be32(buf + off + hdr + 4U);
            size_t tbl = off + hdr + 8U;
            if ((uint64_t)cnt * 8ULL <= sz - hdr - 8U) {
                for (uint32_t i = 0U; i < cnt; ++i) {
                    uint64_t v = rd_be64(buf + tbl + (size_t)i * 8U);
                    wr_be64(buf + tbl + (size_t)i * 8U, v + pad);
                }
            }
        } else if (memcmp(tag, "stco", 4) == 0 && sz >= hdr + 8U) {
            uint32_t cnt = be32(buf + off + hdr + 4U);
            size_t tbl = off + hdr + 8U;
            if ((uint64_t)cnt * 4ULL <= sz - hdr - 8U) {
                for (uint32_t i = 0U; i < cnt; ++i) {
                    uint64_t v = (uint64_t)be32(buf + tbl + (size_t)i * 4U) + pad;
                    if (v > 0xFFFFFFFFULL) return -75;
                    wr_be32(buf + tbl + (size_t)i * 4U, (uint32_t)v);
                }
            }
        } else if (memcmp(tag, "moov", 4) == 0 || memcmp(tag, "trak", 4) == 0 ||
                   memcmp(tag, "mdia", 4) == 0 || memcmp(tag, "minf", 4) == 0 ||
                   memcmp(tag, "stbl", 4) == 0) {
            int rc = dm_shift_chunk_offsets(buf, off + hdr, off + (size_t)sz, pad, depth + 1U);
            if (rc) return rc;
        }
        off += (size_t)sz;
    }
    return 0;
}

/* Pad an ISO BMFF .mvd header buffer to an exact multiple of the SSD exFAT
 * cluster size so .mdt clusters can be linked behind it in O(1) without copy. */
static int dm_pad_mvd_to_cluster(uint8_t *buf, size_t mvd_sz, size_t buf_cap,
                                 uint32_t cl_sz, size_t *hdr_bytes_out, size_t *padded_bytes_out)
{
    uint64_t rem = mvd_sz % cl_sz;
    uint64_t pad = rem ? ((uint64_t)cl_sz - rem) : 0ULL;
    if (pad == 0ULL) {
        *hdr_bytes_out    = mvd_sz;
        *padded_bytes_out = mvd_sz;
        return 0;
    }
    /* Find last top-level box to see if we can grow a trailing free/skip box in-place. */
    size_t off = 0U, last_off = 0U, last_hdr = 0U;
    uint64_t last_sz = 0ULL;
    bool has_last = false;
    while (off + 8U <= mvd_sz) {
        uint64_t sz = be32(buf + off);
        size_t hdr = 8U;
        if (sz == 1ULL) {
            if (off + 16U > mvd_sz) break;
            sz = rd_be64(buf + off + 8U);
            hdr = 16U;
        }
        if (sz < hdr || sz > (uint64_t)(mvd_sz - off)) break;
        last_off = off; last_sz = sz; last_hdr = hdr; has_last = true;
        off += (size_t)sz;
    }
    bool grow_free = has_last && off == mvd_sz && last_hdr == 8U &&
                     (memcmp(buf + last_off + 4U, "free", 4) == 0 ||
                      memcmp(buf + last_off + 4U, "skip", 4) == 0) &&
                     last_sz + pad <= 0xFFFFFFFFULL;
    if (!grow_free) {
        if (pad < 8ULL) pad += (uint64_t)cl_sz;
        if (mvd_sz + 8U > buf_cap) return -12;
    }
    int rc = dm_shift_chunk_offsets(buf, 0U, mvd_sz, pad, 0U);
    if (rc) return rc;
    if (grow_free) {
        wr_be32(buf + last_off, (uint32_t)(last_sz + pad));
        *hdr_bytes_out = mvd_sz;
    } else {
        wr_be32(buf + mvd_sz, (uint32_t)pad);
        memcpy(buf + mvd_sz + 4U, "free", 4);
        *hdr_bytes_out = mvd_sz + 8U;
    }
    *padded_bytes_out = mvd_sz + (size_t)pad;
    return 0;
}

/* DFS cmd 0x15 (0x11CF334B0): Panasonic finalizes every MOV/MP4 by joining
 * the small SD .mvd (ftyp+moov+free) in front of the large .mdt (mdat).
 * Read .mvd from SD, align to SSD cluster size by patching co64/stco + free,
 * prepend its clusters in front of our SSD .mdt chain in O(1) (zero mdat copy),
 * delete the SD .mvd, and hand the surviving path over to DFS_Rename! */
uint16_t kern_movie_hook_dfs_combine(uint64_t vol, const char *path1, const char *path2,
                                     uint16_t mode, void *opt)
{
    if (dm.armed && dm.opened && path1 && path2 &&
        (path_eq_ci(path1, dm.path_open) || path_eq_ci(path1, dm.path_final) ||
         path_eq_ci(path2, dm.path_open) || path_eq_ci(path2, dm.path_final))) {
        if (!dm_drain_queue()) return 0xA401U;
        dm_lock();
        bool m1 = dm.opened && (path_eq_ci(path1, dm.path_open) || path_eq_ci(path1, dm.path_final));
        bool m2 = dm.opened && (path_eq_ci(path2, dm.path_open) || path_eq_ci(path2, dm.path_final));
        dm_unlock();
        if (m1 || m2) {
            const char *mvd_path = m2 ? path1 : path2;
            lantern_log_printf("DMOV: Combine p1=%s p2=%s mode=%u\n", path1, path2, (unsigned)mode);
            uint64_t sd_fh = 0ULL, mvd_sz = 0ULL;
            uint16_t orc = orig_dfs_open(vol, &sd_fh, mvd_path, 0U, 2U, NULL);
            if (orc != 0U) {
                lantern_log_printf("DMOV: Combine open %s err=0x%x\n", mvd_path, (unsigned)orc);
                return orc;
            }
            orc = orig_dfs_getfilesize(sd_fh, &mvd_sz);
            uint32_t cl_sz = kern_exfat_cluster_bytes();
            size_t cap = g_pool_bytes;
            if (cap > 16U * 1048576U) cap = 16U * 1048576U;
            if (orc != 0U || mvd_sz < 16ULL || !cl_sz || !g_pool_base || mvd_sz + 8ULL > cap) {
                orig_dfs_close(sd_fh, NULL);
                lantern_log_printf("DMOV: Combine bad mvd_sz=%llu cap=%u cl=%u rc=0x%x\n",
                                   (unsigned long long)mvd_sz, (unsigned)cap, (unsigned)cl_sz, (unsigned)orc);
                return 0xA401U;
            }
            uint8_t *buf = g_pool_base;
            size_t got_total = 0U;
            while (got_total < (size_t)mvd_sz) {
                uint32_t want = (uint32_t)((size_t)mvd_sz - got_total);
                if (want > 1048576U) want = 1048576U;
                uint32_t rd = 0U;
                orc = orig_dfs_read(sd_fh, buf + got_total, want, &rd, 0U, NULL);
                if (orc != 0U || rd == 0U) break;
                got_total += rd;
            }
            orig_dfs_close(sd_fh, NULL);
            if (orc != 0U || got_total != (size_t)mvd_sz) {
                lantern_log_printf("DMOV: Combine read err=0x%x got=%u/%llu\n",
                                   (unsigned)orc, (unsigned)got_total, (unsigned long long)mvd_sz);
                return 0xA401U;
            }
            size_t hdr_bytes = 0U, padded_bytes = 0U;
            int prc = dm_pad_mvd_to_cluster(buf, (size_t)mvd_sz, cap, cl_sz, &hdr_bytes, &padded_bytes);
            if (prc != 0) {
                lantern_log_printf("DMOV: Combine pad err=%d\n", prc);
                return 0xA401U;
            }
            dm_lock();
            int xrc = kern_exfat_movie_prepend_clusters(buf, hdr_bytes, padded_bytes);
            if (!xrc) {
                /* Surviving combined path is path1 (usually .mvd), which DFS_Rename
                 * immediately renames to .MOV/.MP4. Keep both paths matched. */
                snprintf(dm.path_open, sizeof(dm.path_open), "%s", path1);
                snprintf(dm.path_final, sizeof(dm.path_final), "%s", path2);
                dm.written_bytes = kern_exfat_movie_size();
                dm.state = DM_FINALIZING;
                lantern_log_printf("DMOV: Combine ok mvd=%llu pad=%u total=%llu\n",
                                   (unsigned long long)mvd_sz,
                                   (unsigned)(padded_bytes - (size_t)mvd_sz),
                                   (unsigned long long)dm.written_bytes);
            } else {
                dm.state = DM_ERROR;
                snprintf(dm.status, sizeof(dm.status), "Direct SSD combine failed (%d)", xrc);
                lantern_log_printf("DMOV: Combine prepend err=%d\n", xrc);
            }
            dm_unlock();
            if (!xrc) {
                (void)orig_dfs_delete(vol, mvd_path, 0U, 1U, NULL);
                return 0U;
            }
            return 0xA401U;
        }
    }
    return orig_dfs_combine(vol, path1, path2, mode, opt);
}

uint16_t kern_movie_hook_dfs_delete(uint64_t vol, const char *path, uint8_t f0, uint8_t f1, void *opt)
{
    if (dm.armed && dm.opened && path_might_be_dcim(path) &&
        (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
        if (!dm_drain_queue()) return 0xA401U;
        dm_lock();
        if (dm.opened && (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
            lantern_log_printf("DMOV: Delete active %s\n", path);
            kern_exfat_abort_movie();
            dm.opened = false;
            dm.state  = DM_ARMED;
            dm_unlock();
            return 0U;
        }
        dm_unlock();
    }
    return orig_dfs_delete(vol, path, f0, f1, opt);
}

uint16_t kern_movie_hook_dfs_trunc(uint64_t vol, const char *path, uint64_t new_size, void *opt)
{
    if (dm.armed && path_might_be_dcim(path) &&
        (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
        if (!dm_drain_queue()) return 0xA401U;
        dm_lock();
        if (dm.state != DM_OFF && dm.state != DM_ARMED &&
            (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
            lantern_log_printf("DMOV: Truncate %s -> %llu (cur=%llu)\n",
                               path, (unsigned long long)new_size, (unsigned long long)dm.written_bytes);
            dm_unlock();
            return 0U;
        }
        dm_unlock();
    }
    return orig_dfs_trunc(vol, path, new_size, opt);
}

uint16_t kern_movie_hook_dfs_getattr(uint64_t vol, const char *path, uint32_t *attr_out, void *opt)
{
    if (dm.armed && path_might_be_dcim(path) &&
        (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
        dm_lock();
        if (dm.state != DM_OFF && dm.state != DM_ARMED &&
            (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
            if (attr_out) *attr_out = 0x20U; /* Archive */
            dm_unlock();
            return 0U;
        }
        dm_unlock();
    }
    return orig_dfs_getattr(vol, path, attr_out, opt);
}

uint16_t kern_movie_hook_dfs_setattr(uint64_t vol, const char *path, uint32_t attr, void *opt)
{
    if (dm.armed && path_might_be_dcim(path) &&
        (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
        dm_lock();
        if (dm.state != DM_OFF && dm.state != DM_ARMED &&
            (path_eq_ci(path, dm.path_open) || path_eq_ci(path, dm.path_final))) {
            dm_unlock();
            return 0U;
        }
        dm_unlock();
    }
    return orig_dfs_setattr(vol, path, attr, opt);
}

#ifndef LANTERN_HOST_TEST
typedef struct {
    uintptr_t target_va;
    uint32_t  stock_insn;
    uintptr_t hook_va;
} dmov_hook_desc_t;

static const dmov_hook_desc_t k_dmov_hooks[S5II_DMOV_HOOK_COUNT] = {
    { S5II_DFS_OPEN_VA,           0xD10943FFU, (uintptr_t)kern_movie_hook_dfs_open           },
    { S5II_DFS_CLOSE_VA,          0xD108C3FFU, (uintptr_t)kern_movie_hook_dfs_close          },
    { S5II_DFS_READ_VA,           0xD10983FFU, (uintptr_t)kern_movie_hook_dfs_read           },
    { S5II_DFS_WRITE_VA,          0xD10983FFU, (uintptr_t)kern_movie_hook_dfs_write          },
    { S5II_DFS_SEEK_VA,           0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_seek           },
    { S5II_DFS_GETPOS_VA,         0xD10883FFU, (uintptr_t)kern_movie_hook_dfs_getpos         },
    { S5II_DFS_RENAME_VA,         0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_rename         },
    { S5II_DFS_DELETE_VA,         0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_delete         },
    { S5II_DFS_TRUNC_VA,          0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_trunc          },
    { S5II_DFS_COMBINE_VA,        0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_combine        },
    { S5II_DFS_GETATTR_VA,        0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_getattr        },
    { S5II_DFS_SETATTR_VA,        0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_setattr        },
    { S5II_DFS_GETFILESIZE_VA,    0xD108C3FFU, (uintptr_t)kern_movie_hook_dfs_getfilesize    },
    { S5II_DFS_AVWRITE_ASYNC7_VA, 0xD10983FFU, (uintptr_t)kern_movie_hook_dfs_avwrite_async7 },
    { S5II_DFS_AVWRITE_ASYNC_VA,  0xD10983FFU, (uintptr_t)kern_movie_hook_dfs_avwrite_async  },
    { S5II_DFS_AVSEEK_VA,         0xD10883FFU, (uintptr_t)kern_movie_hook_dfs_avseek         },
    { S5II_DFS_AVOPEN_VA,         0xD10983FFU, (uintptr_t)kern_movie_hook_dfs_avopen         },
    { S5II_DFS_AVSTART_VA,        0xD10883FFU, (uintptr_t)kern_movie_hook_dfs_avstart        },
    { S5II_DFS_AVCLOSE_VA,        0xD10883FFU, (uintptr_t)kern_movie_hook_dfs_avclose        },
    { S5II_DFS_AVINFO_VA,         0xD10903FFU, (uintptr_t)kern_movie_hook_dfs_avinfo         },
};

/* Write the warm-stub restore descriptor at S5II_DMOV_DESC_VA BEFORE patching
 * any DFS entry point, so a warm resume after power-off or crash restores
 * every hooked DFS function cleanly before .app or \BULB.TXT touches SD. */
static void dmov_desc_write(uint32_t count, const dmov_hook_desc_t *first, bool single)
{
    volatile uint32_t *d = (volatile uint32_t *)S5II_DMOV_DESC_VA;
    d[0] = 0U;
    d[1] = count;
    for (unsigned i = 0U; i < count; ++i) {
        const dmov_hook_desc_t *h = single ? first : &first[i];
        d[2U + i * 2U]      = (uint32_t)(h->target_va & 0xFFFFFFFFUL);
        d[2U + i * 2U + 1U] = h->stock_insn;
    }
    lantern_dc_cvac_range(S5II_DMOV_DESC_VA, 8U + count * 8U);
    __asm__ volatile("dsb ish" ::: "memory");
    d[0] = S5II_DMOV_DESC_MAGIC;
    lantern_dc_cvac_range(S5II_DMOV_DESC_VA, 8U);
    __asm__ volatile("dsb ish" ::: "memory");
}

static void dmov_desc_clear(void)
{
    volatile uint32_t *d = (volatile uint32_t *)S5II_DMOV_DESC_VA;
    uint32_t words = (S5II_DMOV_WIPE_BYTES - S5II_DMOV_HOOK_COUNT * 16U) / 4U;
    for (uint32_t i = 0U; i < words; ++i) d[i] = 0U;
    lantern_dc_cvac_range(S5II_DMOV_DESC_VA, words * 4U);
    __asm__ volatile("dsb ish" ::: "memory");
}

bool kern_movie_heal_hooks(void)
{
    unsigned healed = 0U;
    for (unsigned i = 0U; i < S5II_DMOV_HOOK_COUNT; ++i) {
        uintptr_t tramp = S5II_DMOV_CAVE_VA + (uintptr_t)i * 16UL;
        int64_t delta   = (int64_t)tramp - (int64_t)k_dmov_hooks[i].target_va;
        uint32_t b_insn = 0x14000000U | ((uint32_t)(delta >> 2) & 0x03FFFFFFU);
        volatile uint32_t *site = (volatile uint32_t *)k_dmov_hooks[i].target_va;
        if (*site == b_insn) {
            *site = k_dmov_hooks[i].stock_insn;
            lantern_flush_code_smp(k_dmov_hooks[i].target_va, 4U);
            healed++;
        }
    }
    bool dirty_cave = false;
    const volatile uint32_t *c = (const volatile uint32_t *)S5II_DMOV_CAVE_VA;
    for (uint32_t i = 0U; i < S5II_DMOV_WIPE_BYTES / 4U; ++i) {
        if (c[i] != 0U) { dirty_cave = true; break; }
    }
    if (healed || dirty_cave) {
        if (healed) {
            uint64_t end = lantern_cntvct() + 20UL * S5II_TICKS_PER_MS;
            while (lantern_cntvct() < end) {}
        }
        volatile uint32_t *cw = (volatile uint32_t *)S5II_DMOV_CAVE_VA;
        for (uint32_t i = 0U; i < S5II_DMOV_WIPE_BYTES / 4U; ++i) cw[i] = 0U;
        lantern_flush_code_smp(S5II_DMOV_CAVE_VA, S5II_DMOV_WIPE_BYTES);
        lantern_log_printf("DMOV: healed %u retained DFS hooks from prior session\n", healed);
        return true;
    }
    return false;
}

static int dm_install_hooks(void)
{
    if (dm.hooks_installed) return 0;
    /* 1. Verify every stock DFS prologue word and verify the cave is all-zero. */
    for (unsigned i = 0U; i < S5II_DMOV_HOOK_COUNT; ++i) {
        if (*(volatile uint32_t *)k_dmov_hooks[i].target_va != k_dmov_hooks[i].stock_insn) {
            lantern_log_printf("DMOV: prologue mismatch at slot %u (0x%08x)\n",
                               i, *(volatile uint32_t *)k_dmov_hooks[i].target_va);
            return -22;
        }
        uintptr_t tramp = S5II_DMOV_CAVE_VA + (uintptr_t)i * 16UL;
        const volatile uint32_t *tw = (const volatile uint32_t *)tramp;
        if (tw[0] || tw[1] || tw[2] || tw[3]) {
            lantern_log_printf("DMOV: cave slot %u non-zero\n", i);
            return -16;
        }
    }
    /* 2. Publish warm-stub restore descriptor + populate all 20 trampolines. */
    dmov_desc_write(S5II_DMOV_HOOK_COUNT, k_dmov_hooks, false);
    for (unsigned i = 0U; i < S5II_DMOV_HOOK_COUNT; ++i) {
        uintptr_t tramp = S5II_DMOV_CAVE_VA + (uintptr_t)i * 16UL;
        volatile uint32_t *t32 = (volatile uint32_t *)tramp;
        volatile uint64_t *t64 = (volatile uint64_t *)(tramp + 8UL);
        t32[0] = 0x58000050U; /* ldr x16, #8 */
        t32[1] = 0xD61F0200U; /* br  x16     */
        *t64   = (uint64_t)k_dmov_hooks[i].hook_va;
    }
    lantern_flush_code_smp(S5II_DMOV_CAVE_VA, S5II_DMOV_HOOK_COUNT * 16U);

    /* 3. Patch each single-instruction B at the DFS entry points. */
    for (unsigned i = 0U; i < S5II_DMOV_HOOK_COUNT; ++i) {
        uintptr_t tramp = S5II_DMOV_CAVE_VA + (uintptr_t)i * 16UL;
        int64_t delta   = (int64_t)tramp - (int64_t)k_dmov_hooks[i].target_va;
        uint32_t b_insn = 0x14000000U | ((uint32_t)(delta >> 2) & 0x03FFFFFFU);
        *(volatile uint32_t *)k_dmov_hooks[i].target_va = b_insn;
        lantern_flush_code_smp(k_dmov_hooks[i].target_va, 4U);
    }
    dm.hooks_installed = true;
    lantern_log_printf("DMOV: installed %u RTOS DFS hooks\n", (unsigned)S5II_DMOV_HOOK_COUNT);
    return 0;
}

static void dm_remove_hooks(void)
{
    if (!dm.hooks_installed) return;
    for (unsigned i = 0U; i < S5II_DMOV_HOOK_COUNT; ++i) {
        *(volatile uint32_t *)k_dmov_hooks[i].target_va = k_dmov_hooks[i].stock_insn;
        lantern_flush_code_smp(k_dmov_hooks[i].target_va, 4U);
    }
    kern_sleep_ms(10);
    for (unsigned i = 0U; i < S5II_DMOV_HOOK_COUNT * 4U; ++i)
        ((volatile uint32_t *)S5II_DMOV_CAVE_VA)[i] = 0U;
    lantern_flush_code_smp(S5II_DMOV_CAVE_VA, S5II_DMOV_HOOK_COUNT * 16U);
    dmov_desc_clear();
    dm.hooks_installed = false;
    lantern_log_printf("DMOV: removed RTOS DFS hooks cleanly\n");
}

/* Single read-only DFS_Rename trampoline (slot 6) for Auto-Detect Movie Mirror. */
#define MV_RENAME_SLOT 6U
static int mv_install_rename_hook(void)
{
    if (mv.rename_hooked) return 0;
    if (dm.hooks_installed) return -16;
    const dmov_hook_desc_t *h = &k_dmov_hooks[MV_RENAME_SLOT];
    if (*(volatile uint32_t *)h->target_va != h->stock_insn) return -22;
    uintptr_t tramp = S5II_DMOV_CAVE_VA + (uintptr_t)MV_RENAME_SLOT * 16UL;
    const volatile uint32_t *tw = (const volatile uint32_t *)tramp;
    if (tw[0] || tw[1] || tw[2] || tw[3]) return -16;
    dmov_desc_write(1U, h, true);
    volatile uint32_t *t32 = (volatile uint32_t *)tramp;
    volatile uint64_t *t64 = (volatile uint64_t *)(tramp + 8UL);
    t32[0] = 0x58000050U;
    t32[1] = 0xD61F0200U;
    *t64   = (uint64_t)h->hook_va;
    lantern_flush_code_smp(tramp, 16U);
    int64_t delta   = (int64_t)tramp - (int64_t)h->target_va;
    uint32_t b_insn = 0x14000000U | ((uint32_t)(delta >> 2) & 0x03FFFFFFU);
    *(volatile uint32_t *)h->target_va = b_insn;
    lantern_flush_code_smp(h->target_va, 4U);
    mv.rename_hooked = true;
    return 0;
}

static void mv_remove_rename_hook(void)
{
    if (!mv.rename_hooked) return;
    const dmov_hook_desc_t *h = &k_dmov_hooks[MV_RENAME_SLOT];
    *(volatile uint32_t *)h->target_va = h->stock_insn;
    lantern_flush_code_smp(h->target_va, 4U);
    kern_sleep_ms(5);
    uintptr_t tramp = S5II_DMOV_CAVE_VA + (uintptr_t)MV_RENAME_SLOT * 16UL;
    for (unsigned i = 0U; i < 4U; ++i) ((volatile uint32_t *)tramp)[i] = 0U;
    lantern_flush_code_smp(tramp, 16U);
    dmov_desc_clear();
    mv.rename_hooked = false;
}
#else
bool kern_movie_heal_hooks(void) { return false; }
static int mv_install_rename_hook(void) { mv.rename_hooked = true; return 0; }
static void mv_remove_rename_hook(void) { mv.rename_hooked = false; }
#endif

int kern_movie_direct_arm(void)
{
    if (mv.state != IDLE || dm.armed || kern_rcm_trace_active()) return -16;
    if (!kern_ssd_rtos_mounted()) return -19;
    memset(&dm, 0, sizeof(dm));
#ifndef LANTERN_HOST_TEST
    int wrc = dm_worker_start();
    if (wrc != 0) {
        snprintf(dm.status, sizeof(dm.status), "Direct worker failed (%d)", wrc);
        return wrc;
    }
    int hrc = dm_install_hooks();
    if (hrc != 0) {
        dm_worker_stop();
        snprintf(dm.status, sizeof(dm.status), "Direct hook anchor failed (%d)", hrc);
        return hrc;
    }
#endif
    dm.state = DM_ARMED;
    dm.armed = true;
    snprintf(dm.status, sizeof(dm.status), "Direct SSD armed. Return to camera & press REC.");
    lantern_log_printf("DMOV: armed (SSD only)\n");
    return 0;
}

void kern_movie_direct_disarm(void)
{
    /* Stop accepting new takes first, then drain all in-flight AvWrite callbacks
     * BEFORE unhooking DFS and stopping the worker task! */
    dm.armed = false;
    dm_drain_queue();
#ifndef LANTERN_HOST_TEST
    dm_remove_hooks();
    dm_worker_stop();
#endif
    dm_lock();
    if (dm.opened && !dm.committed) {
        kern_exfat_abort_movie();
        dm.opened = false;
    }
    dm.state = DM_OFF;
    dm_unlock();
    lantern_log_printf("DMOV: disarmed\n");
}
