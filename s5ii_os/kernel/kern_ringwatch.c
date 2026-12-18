/* Issue 13: guard words in the shared video ring while Lightbulb is hidden.
 *
 * All of Lightbulb's DRAM (image, stacks, heap, frame pool) sits in the 180 MiB
 * RTOS<->Linux shared video ring, proven idle in service mode and during our own use.
 * One camera freezes within seconds of a stock REC while Lightbulb is hidden, even with
 * every patch on stock, and works after a factory reset. If a stock feature streams
 * video through this ring, the camera would overwrite Lightbulb.
 *
 * When Lightbulb hides, write one marker word every 256 KiB of ring memory that it is
 * not using then (WAD window unless a WAD is cached, Doom arena unless Doom ran, frame
 * pool unless a movie mode is armed) and every 16 KiB of the two guard gaps. Check them
 * every 20 ms while hidden and once on return. A small record in the zero cave next to
 * the warm boot stub survives the camera's warm restart, so the next session can report
 * what happened before a freeze. Read and write markers through the uncached alias.
 * On return the original words are put back. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_mem.h"
#include "lb_ssd.h"

#define RW_MAGIC   0x48435752U /* "RWCH" */
#define RW_STEP    0x40000UL
#define RW_GAP     0x4000UL

enum { RW_WAD = 1, RW_DOOM = 2, RW_POOL = 4, RW_SCAN = 8 };

typedef struct {
    uint32_t magic, armed, flags, nonce;
    uint32_t words, hide_ms, rec_at_hide, hit_ms;
    uint32_t rec_at_hit, hit_value;
    uint64_t hit_addr;
} rw_record_t;

typedef struct { uintptr_t base; uint32_t count; uintptr_t step; uint32_t flag; } rw_region_t;

/* In address order. Not guarded: image, stacks and heap (0x1_C440_0000..0x1_C540_0000)
 * and the log, status, command, IPC and back buffer pages (0x1_C8C0_0000..0x1_C8D5_0000),
 * all live while hidden. Dataset, sample ring and export are idle while hidden. */
static const rw_region_t k_regions[] = {
    { LANTERN_WAD_BASE + 0x8000UL, (uint32_t)(LANTERN_WAD_SIZE / RW_STEP), RW_STEP, RW_WAD },
    { LANTERN_WAD_BASE + LANTERN_WAD_SIZE, 8U, RW_GAP, 0 },
    { LANTERN_DATASET_BASE, (uint32_t)(LANTERN_DATASET_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_SAMPLE_RING_BASE, (uint32_t)(LANTERN_SAMPLE_RING_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_EXPORT_BASE, (uint32_t)(LANTERN_EXPORT_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_DOOM_ARENA_BASE, (uint32_t)(LANTERN_DOOM_ARENA_SIZE / RW_STEP), RW_STEP, RW_DOOM },
    { LANTERN_DISP_BACKBUF_BASE + LANTERN_DISP_BACKBUF_SIZE, 4U, RW_GAP, 0 },
    { LANTERN_FRAME_POOL_BASE, (uint32_t)(LANTERN_FRAME_POOL_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_DISP_SCAN_BASE, (uint32_t)(LANTERN_DISP_SCAN_SIZE / RW_STEP), RW_STEP, RW_SCAN },
};
#define RW_REGIONS (sizeof(k_regions) / sizeof(k_regions[0]))
#define RW_MAX 700U

_Static_assert(LANTERN_WAD_BASE + LANTERN_WAD_SIZE + 8U*RW_GAP <= LANTERN_IMAGE_BASE, "WAD gap guard");
_Static_assert(LANTERN_DISP_BACKBUF_BASE + LANTERN_DISP_BACKBUF_SIZE + 4U*RW_GAP <= LANTERN_FRAME_POOL_BASE,
               "backbuf gap guard");

#ifdef LANTERN_HOST_TEST
static uint32_t    g_host_words[RW_MAX];
static rw_record_t g_host_record;
static bool        g_host_wad_cached;
static rw_record_t *rec(void) { return &g_host_record; }
static void rec_flush(void) {}
static uint32_t rd(unsigned i, uintptr_t a) { (void)a; return g_host_words[i]; }
static void prep(uintptr_t a) { (void)a; }
static void wr(unsigned i, uintptr_t a, uint32_t v) { (void)a; g_host_words[i] = v; }
static bool wad_cached(void) { return g_host_wad_cached; }
#else
/* Zero cave 0x1_0F93_7450..0x7F8F: the warm stub uses 0x7600..0x7BFF. */
#define RW_RECORD_VA 0x10F937F00UL
_Static_assert(RW_RECORD_VA >= S5II_WARM_STUB_VA + S5II_WARM_STUB_CAP &&
               RW_RECORD_VA + sizeof(rw_record_t) <= 0x10F937F90UL, "ring record outside the zero cave");
static rw_record_t *rec(void) { return (rw_record_t *)RW_RECORD_VA; }
static void rec_flush(void)
{
    lantern_dc_cvac_range(RW_RECORD_VA, sizeof(rw_record_t));
    __asm__ volatile("dsb sy" ::: "memory");
}
static uint32_t rd(unsigned i, uintptr_t a)
{
    (void)i;
    return *(volatile uint32_t *)(a + LANTERN_UNCACHED_DELTA);
}
/* Push any dirty cached copy to DRAM and drop it, so the uncached read sees the
 * current word and no later eviction overwrites the marker. */
static void prep(uintptr_t a)
{
    lantern_dc_cvac_range(a & ~63UL, 64U);
    lantern_dc_ivac_range(a & ~63UL, 64U);
    __asm__ volatile("dsb sy" ::: "memory");
}
static void wr(unsigned i, uintptr_t a, uint32_t v)
{
    (void)i;
    *(volatile uint32_t *)(a + LANTERN_UNCACHED_DELTA) = v;
}
static bool wad_cached(void)
{
    uint32_t id = *(volatile uint32_t *)LANTERN_WAD_BASE; /* cached: what Doom wrote */
    return id == 0x44415749U || id == 0x44415750U; /* IWAD, PWAD */
}
#endif

static uint32_t marker(uint32_t nonce, unsigned i) { return 0x5247A000U ^ (i * 0x9E3779B1U) ^ nonce; }

/* Visit each armed word in a fixed order. Returns the word count. */
typedef bool (*rw_visit_t)(unsigned i, uintptr_t addr, void *ctx);
static unsigned visit(uint32_t flags, rw_visit_t fn, void *ctx)
{
    unsigned n = 0;
    for (unsigned r = 0; r < RW_REGIONS; ++r) {
        const rw_region_t *g = &k_regions[r];
        if (g->flag && !(flags & g->flag)) continue;
        for (uint32_t k = 0; k < g->count && n < RW_MAX; ++k, ++n)
            if (fn && !fn(n, g->base + k * g->step, ctx)) return n + 1U;
    }
    return n;
}

typedef struct {
    uint32_t nonce, changed, ff, zero, first_val;
    uintptr_t first, last, run_start, run_last;
    char runs[240];
    size_t len;
    unsigned nruns;
} rw_scan_t;

/* Changed markers as address ranges of marker words: a run continues while markers
 * are changed and at most 256 KiB apart. */
static void close_run(rw_scan_t *s)
{
    if (!s->run_start) return;
    if (s->len + 32U < sizeof(s->runs))
        s->len += (size_t)snprintf(s->runs + s->len, sizeof(s->runs) - s->len, "%s%lx-%lx",
                                   s->nruns ? "," : "", (unsigned long)s->run_start,
                                   (unsigned long)s->run_last);
    else if (s->len + 4U < sizeof(s->runs) && s->runs[s->len - 1] != '.')
        s->len += (size_t)snprintf(s->runs + s->len, sizeof(s->runs) - s->len, ",...");
    ++s->nruns;
    s->run_start = 0;
}

static bool scan_one(unsigned i, uintptr_t a, void *ctx)
{
    rw_scan_t *s = ctx;
    uint32_t v = rd(i, a);
    if (v == marker(s->nonce, i)) { close_run(s); return true; }
    if (!s->changed++) { s->first = a; s->first_val = v; }
    if (s->run_start && a - s->run_last > RW_STEP) close_run(s);
    if (!s->run_start) s->run_start = a;
    s->run_last = a;
    s->last = a;
    s->ff += v == 0xFFFFFFFFU;
    s->zero += v == 0U;
    return true;
}

static rw_scan_t scan(const rw_record_t *r)
{
    rw_scan_t s = {0};
    s.nonce = r->nonce;
    (void)visit(r->flags, scan_one, &s);
    close_run(&s);
    return s;
}

/* The words a marker replaced; put back on return so the guard leaves no trace. */
static uint32_t g_orig[RW_MAX];

static bool arm_one(unsigned i, uintptr_t a, void *ctx)
{
    prep(a);
    g_orig[i] = rd(i, a);
    wr(i, a, marker(*(uint32_t *)ctx, i));
    return true;
}

static bool restore_one(unsigned i, uintptr_t a, void *ctx)
{
    if (rd(i, a) == marker(*(uint32_t *)ctx, i)) wr(i, a, g_orig[i]);
    return true;
}

static uint32_t g_last_check;
static bool     g_hit_logged;

void kern_ringwatch_arm(void)
{
    rw_record_t *r = rec();
    uint32_t flags = 0;
    if (!wad_cached()) flags |= RW_WAD;
    if (lantern_doom_arena_peak() == 0U) flags |= RW_DOOM;
    if (!kern_movie_active()) flags |= RW_POOL;
    if (!kern_disp_plane_active() && !kern_disp_own_requested()) flags |= RW_SCAN;
    uint32_t now = kern_time_ms();
    rw_record_t n = { RW_MAGIC, 0, flags, now * 2654435761U ^ (r->nonce + 1U), 0, now,
                      kern_input_camera_rec_count(), 0, 0, 0, 0 };
    n.words = visit(flags, arm_one, &n.nonce);
    n.armed = 1;
    *r = n;
    rec_flush();
    g_last_check = now;
    g_hit_logged = false;
}

static bool first_change(unsigned i, uintptr_t a, void *ctx)
{
    rw_scan_t *s = ctx;
    uint32_t v = rd(i, a);
    if (v == marker(s->nonce, i)) return true;
    s->changed = 1; s->first = a; s->first_val = v;
    return false;
}

/* Shell context while hidden. Cheap: about 600 uncached reads every 20 ms. */
void kern_ringwatch_tick(void)
{
    rw_record_t *r = rec();
    if (r->magic != RW_MAGIC || !r->armed || r->hit_ms) return;
    uint32_t now = kern_time_ms();
    if (now - g_last_check < 20U) return;
    g_last_check = now;
    rw_scan_t s = {0};
    s.nonce = r->nonce;
    (void)visit(r->flags, first_change, &s);
    if (!s.changed) return;
    r->hit_ms = (now - r->hide_ms) | 1U;
    r->rec_at_hit = kern_input_camera_rec_count();
    r->hit_addr = s.first;
    r->hit_value = s.first_val;
    rec_flush();
    if (!g_hit_logged) {
        g_hit_logged = true;
        lantern_log_printf("RING: camera wrote guarded memory 0x%lx (=0x%08x) %u ms after hide, REC presses %u\n",
                           (unsigned long)s.first, (unsigned)s.first_val, (unsigned)(now - r->hide_ms),
                           (unsigned)(r->rec_at_hit - r->rec_at_hide));
    }
}

static void report(const rw_record_t *r, const char *when)
{
    rw_scan_t s = scan(r);
    if (!s.changed) {
        lantern_log_printf("RING: %s: %u guard words intact\n", when, (unsigned)r->words);
        return;
    }
    lantern_log_printf("RING: %s: %u of %u guard words changed, 0x%lx..0x%lx, first=0x%08x, "
                       "all-FF %u, zero %u\n", when, (unsigned)s.changed, (unsigned)r->words,
                       (unsigned long)s.first, (unsigned long)s.last, (unsigned)s.first_val,
                       (unsigned)s.ff, (unsigned)s.zero);
    lantern_log_printf("RING: changed (%u runs): %s\n", s.nruns, s.runs);
    if (r->hit_ms)
        lantern_log_printf("RING: first change seen %u ms after hide at 0x%lx, REC presses %u\n",
                           (unsigned)(r->hit_ms & ~1U), (unsigned long)r->hit_addr,
                           (unsigned)(r->rec_at_hit - r->rec_at_hide));
}

void kern_ringwatch_disarm(void)
{
    rw_record_t *r = rec();
    if (r->magic != RW_MAGIC || !r->armed) return;
    uint32_t recs = kern_input_camera_rec_count() - r->rec_at_hide;
    /* Stay quiet after a plain menu trip; report every hidden period with REC presses. */
    if (r->hit_ms || recs) {
        char when[64];
        snprintf(when, sizeof(when), "%u s hidden, %u REC presses",
                 (unsigned)((kern_time_ms() - r->hide_ms) / 1000U), (unsigned)recs);
        report(r, when);
    }
    (void)visit(r->flags, restore_one, &r->nonce);
    r->armed = 0;
    rec_flush();
}

/* Boot: a record still armed means the last session ended while hidden (freeze,
 * battery pull or power switch). Report before anything reuses the guarded memory. */
void kern_ringwatch_boot(void)
{
    rw_record_t *r = rec();
    if (r->magic == RW_MAGIC && r->armed && r->words && r->words <= RW_MAX) {
        lantern_log_printf("RING: last session ended while hidden (REC presses before hide %u)\n",
                           (unsigned)r->rec_at_hide);
        report(r, "after restart");
    }
    memset(r, 0, sizeof(*r));
    rec_flush();
}

#ifdef LANTERN_HOST_TEST
void kern_ringwatch_host_poke(unsigned i, uint32_t v) { if (i < RW_MAX) g_host_words[i] = v; }
void kern_ringwatch_host_wad(bool cached) { g_host_wad_cached = cached; }
unsigned kern_ringwatch_host_words(void) { return g_host_record.words; }
uint32_t kern_ringwatch_host_peek(unsigned i) { return i < RW_MAX ? g_host_words[i] : 0U; }
#endif
