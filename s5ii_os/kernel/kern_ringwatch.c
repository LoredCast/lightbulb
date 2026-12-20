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
 * pool unless a movie mode is armed, the slot the resident block used up to nightly 1.9.0.25) and
 * every 16 KiB of the gap after the WAD window. Lightbulb's resident block
 * (0x1_F000_0000..0x1_F200_0000) is never marked. Check them
 * every 20 ms while hidden and once on return. A small record in the zero cave next to
 * the warm boot stub survives the camera's warm restart, so the next session can report
 * what happened before a freeze. Read and write markers through the uncached alias.
 * On return the original words are put back.
 *
 * Top-memory test: while the Memory Survey runs, each hide also plants one marker per
 * MiB in 0x1_E890_0000..0x1_FFFF_FFFF, which both surveys saw blank and unchanged, at
 * +8 KiB inside each block (between survey sample points). These are reported apart from
 * the ring: they decide whether Lightbulb can move there.
 *
 * Exit with Memory Markers: the same markers, plus 0x1_D960_0000..0x1_E7AF_FFFF (the
 * second blank region), placed at the end of an exit, when no Lightbulb code is left
 * to crash. The camera's power switch keeps DRAM, so the next start reports which
 * markers the stock camera overwrote meanwhile (High Resolution mode, bursts, video).
 * Blank words outside the ring are set back to 0xFFFFFFFF after that report. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_mem.h"
#include "lb_ssd.h"

#define RW_MAGIC   0x48435752U /* "RWCH" */
#define RW_STEP    0x40000UL
#define RW_GAP     0x4000UL

#define RW_RING_END  0x1CDBE0000UL
#define RW_TOP2_BASE 0x1D9600000UL
#define RW_TOP2_END  0x1E7B00000UL
#define RW_TOP_BASE  0x1E8900000UL
#define RW_TOP_END   0x200000000UL
#define RW_TOP_STEP  0x100000UL

enum { RW_WAD = 1, RW_DOOM = 2, RW_POOL = 4, RW_SCAN = 8, RW_TOP = 16, RW_TOP2 = 32, RW_EXIT = 64 };
enum { RW_ARMED = 1, RW_ARMING = 2 };

typedef struct { uint32_t ms, rec, value, pad; uint64_t addr; } rw_hit_t;
typedef struct {
    uint32_t magic, armed, flags, nonce;
    uint32_t words, hide_ms, rec_at_hide, outside_not_ff;
    rw_hit_t hit[2];               /* 0: ring, 1: above the ring */
} rw_record_t;

typedef struct { uintptr_t base; uint32_t count; uintptr_t step; uint32_t flag; } rw_region_t;

/* In address order. Not guarded: the old page slot 0x1_C8C0_0000..0x1_C8D5_0000, where
 * Studio stages patch writes. Dataset, sample ring and export are idle while hidden. */
static const rw_region_t k_regions[] = {
    { LANTERN_WAD_BASE + 0x8000UL, (uint32_t)(LANTERN_WAD_SIZE / RW_STEP), RW_STEP, RW_WAD },
    { LANTERN_WAD_BASE + LANTERN_WAD_SIZE, 8U, RW_GAP, 0 },
    { LANTERN_FREE_SLOT_BASE, (uint32_t)((LANTERN_FREE_SLOT_END - LANTERN_FREE_SLOT_BASE) / RW_STEP), RW_STEP, 0 },
    { LANTERN_DATASET_BASE, (uint32_t)(LANTERN_DATASET_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_SAMPLE_RING_BASE, (uint32_t)(LANTERN_SAMPLE_RING_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_EXPORT_BASE, (uint32_t)(LANTERN_EXPORT_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_DOOM_ARENA_BASE, (uint32_t)(LANTERN_DOOM_ARENA_SIZE / RW_STEP), RW_STEP, RW_DOOM },
    { LANTERN_FRAME_POOL_BASE, (uint32_t)(LANTERN_FRAME_POOL_SIZE / RW_STEP), RW_STEP, RW_POOL },
    { LANTERN_DISP_SCAN_BASE, (uint32_t)(LANTERN_DISP_SCAN_SIZE / RW_STEP), RW_STEP, RW_SCAN },
    { RW_TOP2_BASE + 0x2000UL, (uint32_t)((RW_TOP2_END - RW_TOP2_BASE) / RW_TOP_STEP), RW_TOP_STEP, RW_TOP2 },
    { RW_TOP_BASE + 0x2000UL, (uint32_t)((LANTERN_RESIDENT_BASE - RW_TOP_BASE) / RW_TOP_STEP), RW_TOP_STEP, RW_TOP },
    { LANTERN_RESIDENT_END + 0x2000UL, (uint32_t)((RW_TOP_END - LANTERN_RESIDENT_END) / RW_TOP_STEP), RW_TOP_STEP, RW_TOP },
};
#define RW_REGIONS (sizeof(k_regions) / sizeof(k_regions[0]))
#define RW_MAX 1400U

_Static_assert(LANTERN_WAD_BASE + LANTERN_WAD_SIZE + 8U*RW_GAP <= LANTERN_FREE_SLOT_BASE, "WAD gap guard");
_Static_assert(RW_TOP_BASE < LANTERN_RESIDENT_BASE && LANTERN_RESIDENT_END < RW_TOP_END,
               "top markers must skip the resident block");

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
static uintptr_t g_host_wad_span;
static size_t    g_host_wad_len;
static uintptr_t wad_base(void) { return g_host_wad_span; }
static size_t    wad_len(void) { return g_host_wad_len; }
static uint32_t care_rd(uintptr_t a) { return *(volatile uint32_t *)a; }
static void care_wr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static void release_ring_cache(void) {}
#else
/* Zero cave 0x1_0F93_7450..0x7F8F: the warm stub uses 0x7600..0x7BFF. */
#define RW_RECORD_VA 0x10F937F00UL
_Static_assert(RW_RECORD_VA >= S5II_WARM_STUB_VA + S5II_WARM_STUB_CAP &&
               RW_RECORD_VA + sizeof(rw_record_t) <= 0x10F937F70UL,
               "ring record outside the zero cave or over the survey record");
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
static uintptr_t wad_base(void) { return LANTERN_WAD_BASE; }
static size_t    wad_len(void) { return LANTERN_WAD_SIZE; }
static uint32_t care_rd(uintptr_t a) { return *(volatile uint32_t *)(a + LANTERN_UNCACHED_DELTA); }
static void care_wr(uintptr_t a, uint32_t v)
{
    *(volatile uint32_t *)(a + LANTERN_UNCACHED_DELTA) = v;
    lantern_dc_ivac_range(a & ~63UL, 64U);
}
/* Write back and drop every cache line of ours in the ring, so no dirty line can be
 * evicted onto the camera's data later and no stale line hides what the camera wrote. */
static void release_ring_cache(void)
{
    lantern_dc_civac_range(LANTERN_RING_START, LANTERN_RING_END - LANTERN_RING_START);
}
static bool wad_cached(void)
{
    uint32_t id = *(volatile uint32_t *)LANTERN_WAD_BASE; /* cached: what Doom wrote */
    return id == 0x44415749U || id == 0x44415750U; /* IWAD, PWAD */
}
#endif

static bool is_top(uintptr_t a) { return a >= RW_RING_END; }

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

static unsigned top_words_of(uint32_t flags)
{
    unsigned n = 0;
    for (unsigned r = 0; r < RW_REGIONS; ++r)
        if ((k_regions[r].flag & (RW_TOP | RW_TOP2)) && (flags & k_regions[r].flag)) n += k_regions[r].count;
    return n;
}

typedef struct {
    uint32_t changed, ff, zero, first_val;
    uintptr_t first, last, run_start, run_last, gap;
    char runs[240];
    size_t len;
    unsigned nruns;
} rw_part_t;
typedef struct { uint32_t nonce; rw_part_t p[2]; } rw_scan_t;

/* Changed markers as address ranges of marker words: a run continues while markers
 * are changed and at most one marker step apart. */
static void close_run(rw_part_t *s)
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
    rw_scan_t *sc = ctx;
    rw_part_t *s = &sc->p[is_top(a)];
    uint32_t v = rd(i, a);
    if (v == marker(sc->nonce, i)) { close_run(s); return true; }
    if (!s->changed++) { s->first = a; s->first_val = v; }
    if (s->run_start && a - s->run_last > s->gap) close_run(s);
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
    s.p[0].gap = RW_STEP;
    s.p[1].gap = RW_TOP_STEP;
    (void)visit(r->flags, scan_one, &s);
    close_run(&s.p[0]);
    close_run(&s.p[1]);
    return s;
}

/* The words a marker replaced; put back on return so the guard leaves no trace. */
static uint32_t g_orig[RW_MAX];

static uint32_t g_outside_not_ff;

static bool arm_one(unsigned i, uintptr_t a, void *ctx)
{
    prep(a);
    g_orig[i] = rd(i, a);
    if (is_top(a) && g_orig[i] != 0xFFFFFFFFU) ++g_outside_not_ff;
    wr(i, a, marker(*(uint32_t *)ctx, i));
    return true;
}

/* After a restart the saved words are gone: blank memory outside the ring goes back
 * to 0xFFFFFFFF, but only if every word there was 0xFFFFFFFF when the markers went in. */
static bool blank_one(unsigned i, uintptr_t a, void *ctx)
{
    if (is_top(a) && rd(i, a) == marker(*(uint32_t *)ctx, i)) wr(i, a, 0xFFFFFFFFU);
    return true;
}

static bool restore_one(unsigned i, uintptr_t a, void *ctx)
{
    if (rd(i, a) == marker(*(uint32_t *)ctx, i)) wr(i, a, g_orig[i]);
    return true;
}

static uint32_t g_last_check;
static unsigned g_hit_logged;

/* Ring care. The cached WAD and the dataset store stay in the ring while Lightbulb is
 * hidden. Fingerprint them on hide (one word every 2 KiB, read uncached) and drop
 * them on return if the camera wrote there. */
enum { CARE_WAD, CARE_DATASETS, CARE_N };
static struct { uintptr_t base; size_t len; uint32_t hash; bool on; } g_care[CARE_N];
static uint32_t g_release_ms;
static bool     g_release_logged;

static uint32_t care_hash(uintptr_t base, size_t len)
{
    uint32_t h = 2166136261U;
    for (size_t off = 0; off + 4U <= len; off += 2048U) h = (h ^ care_rd(base + off)) * 16777619U;
    return h;
}

void kern_ring_release_cache(void)
{
    uint32_t t0 = kern_time_ms();
    release_ring_cache();
    g_release_ms = kern_time_ms() - t0;
}

static void care_seal(void)
{
    kern_ring_release_cache();
    if (!g_release_logged) {
        g_release_logged = true;
        lantern_log_printf("RING: released the ring's cache lines in %u ms\n", (unsigned)g_release_ms);
    }
    memset(g_care, 0, sizeof(g_care));
    if (wad_cached() && wad_len()) {
        g_care[CARE_WAD].base = wad_base();
        g_care[CARE_WAD].len = wad_len();
        g_care[CARE_WAD].on = true;
    }
    kern_inst_dataset_span(&g_care[CARE_DATASETS].base, &g_care[CARE_DATASETS].len);
    g_care[CARE_DATASETS].on = g_care[CARE_DATASETS].len != 0U;
    for (unsigned i = 0; i < CARE_N; ++i)
        if (g_care[i].on) g_care[i].hash = care_hash(g_care[i].base, g_care[i].len);
}

static void care_check(void)
{
    if (g_care[CARE_WAD].on && care_hash(g_care[CARE_WAD].base, g_care[CARE_WAD].len) != g_care[CARE_WAD].hash) {
        for (unsigned k = 0; k < 16U; ++k) care_wr(g_care[CARE_WAD].base + 4U * k, 0U); /* IWAD header */
        lantern_log_printf("RING: cached WAD changed while hidden; Doom loads it from the card again\n");
    }
    if (g_care[CARE_DATASETS].on &&
        care_hash(g_care[CARE_DATASETS].base, g_care[CARE_DATASETS].len) != g_care[CARE_DATASETS].hash) {
        kern_inst_datasets_reset();
        lantern_log_printf("RING: datasets changed while hidden and were cleared\n");
    }
    memset(g_care, 0, sizeof(g_care));
}

static void arm_flags(uint32_t flags);

void kern_ringwatch_arm(void)
{
    care_seal();
    if (!kern_memsurvey_active()) {
        rw_record_t *r = rec();
        if (r->magic == RW_MAGIC) {
            memset(r, 0, sizeof(*r));
            rec_flush();
        }
        return;
    }
    uint32_t flags = 0;
    if (!wad_cached()) flags |= RW_WAD;
    if (lantern_doom_arena_peak() == 0U) flags |= RW_DOOM;
    if (!kern_movie_active()) flags |= RW_POOL;
    if (!kern_disp_plane_active() && !kern_disp_own_requested()) flags |= RW_SCAN;
    flags |= RW_TOP;
    arm_flags(flags);
}

/* End of an exit: the WAD window, Doom arena, pools and scan buffer are all released. */
void kern_ringwatch_arm_exit(void)
{
    arm_flags(RW_WAD | RW_DOOM | RW_POOL | RW_SCAN | RW_TOP | RW_TOP2 | RW_EXIT);
    rw_record_t *r = rec();
    lantern_log_printf("RING: %u markers placed for the next start (%u outside the ring)\n",
                       (unsigned)r->words, top_words_of(r->flags));
}

static void arm_flags(uint32_t flags)
{
    rw_record_t *r = rec();
    uint32_t now = kern_time_ms();
    rw_record_t n = { RW_MAGIC, RW_ARMING, flags, now * 2654435761U ^ (r->nonce + 1U), 0, now,
                      kern_input_camera_rec_count(), 0, {{0}} };
    /* Mark the record first: a write that faults is then reported at the next boot. */
    *r = n;
    rec_flush();
    g_outside_not_ff = 0;
    n.words = visit(flags, arm_one, &n.nonce);
    n.outside_not_ff = g_outside_not_ff;
    n.armed = RW_ARMED;
    *r = n;
    rec_flush();
    g_last_check = now;
    g_hit_logged = 0;
}

typedef struct { uint32_t nonce; bool want[2], found[2]; uint32_t val[2]; uintptr_t at[2]; } rw_first_t;

static bool first_change(unsigned i, uintptr_t a, void *ctx)
{
    rw_first_t *f = ctx;
    unsigned t = is_top(a);
    if (!f->want[t] || f->found[t]) return true;
    uint32_t v = rd(i, a);
    if (v == marker(f->nonce, i)) return true;
    f->found[t] = true; f->at[t] = a; f->val[t] = v;
    return !(f->found[0] || !f->want[0]) || !(f->found[1] || !f->want[1]);
}

/* Shell context while hidden. Cheap: about 1000 uncached reads every 20 ms. */
void kern_ringwatch_tick(void)
{
    static const char *const k_what[2] = { "guarded", "top" };
    rw_record_t *r = rec();
    if (r->magic != RW_MAGIC || r->armed != RW_ARMED) return;
    rw_first_t f = { r->nonce, { !r->hit[0].ms, (r->flags & RW_TOP) && !r->hit[1].ms }, {false, false},
                     {0, 0}, {0, 0} };
    if (!f.want[0] && !f.want[1]) return;
    uint32_t now = kern_time_ms();
    if (now - g_last_check < 20U) return;
    g_last_check = now;
    (void)visit(r->flags, first_change, &f);
    for (unsigned t = 0; t < 2U; ++t) {
        if (!f.found[t]) continue;
        rw_hit_t *h = &r->hit[t];
        h->ms = (now - r->hide_ms) | 1U;
        h->rec = kern_input_camera_rec_count();
        h->addr = f.at[t];
        h->value = f.val[t];
        rec_flush();
        if (!(g_hit_logged & (1U << t))) {
            g_hit_logged |= 1U << t;
            lantern_log_printf("RING: camera wrote %s memory 0x%lx (=0x%08x) %u ms after hide, REC presses %u\n",
                               k_what[t], (unsigned long)f.at[t], (unsigned)f.val[t],
                               (unsigned)(now - r->hide_ms), (unsigned)(h->rec - r->rec_at_hide));
        }
    }
}

static unsigned top_words(const rw_record_t *r) { return top_words_of(r->flags); }

static void report_part(const rw_record_t *r, const rw_part_t *s, const rw_hit_t *h,
                        const char *tag, const char *when, unsigned words)
{
    if (!s->changed) {
        lantern_log_printf("RING: %s%s: %u guard words intact\n", tag, when, words);
        return;
    }
    lantern_log_printf("RING: %s%s: %u of %u guard words changed, 0x%lx..0x%lx, first=0x%08x, "
                       "all-FF %u, zero %u\n", tag, when, (unsigned)s->changed, words,
                       (unsigned long)s->first, (unsigned long)s->last, (unsigned)s->first_val,
                       (unsigned)s->ff, (unsigned)s->zero);
    lantern_log_printf("RING: %schanged (%u runs): %s\n", tag, s->nruns, s->runs);
    if (h->ms)
        lantern_log_printf("RING: %sfirst change seen %u ms after hide at 0x%lx, REC presses %u\n",
                           tag, (unsigned)(h->ms & ~1U), (unsigned long)h->addr,
                           (unsigned)(h->rec - r->rec_at_hide));
}

static void report_scan(const rw_record_t *r, const rw_scan_t *s, const char *when)
{
    unsigned top = top_words(r);
    report_part(r, &s->p[0], &r->hit[0], "", when, r->words - top);
    if (top) report_part(r, &s->p[1], &r->hit[1], "top ", when, top);
}

static void report(const rw_record_t *r, const char *when)
{
    rw_scan_t s = scan(r);
    report_scan(r, &s, when);
}

static void disarm_markers(void);

void kern_ringwatch_disarm(void)
{
    disarm_markers();   /* first: markers inside the datasets go back before the check */
    care_check();
}

static void disarm_markers(void)
{
    rw_record_t *r = rec();
    if (r->magic != RW_MAGIC || r->armed != RW_ARMED) return;
    uint32_t recs = kern_input_camera_rec_count() - r->rec_at_hide;
    /* Stay quiet after a plain menu trip; report every hidden period with REC presses
     * and every top-memory test. */
    if (r->hit[0].ms || r->hit[1].ms || recs || (r->flags & RW_TOP)) {
        char when[64];
        snprintf(when, sizeof(when), "%u s hidden, %u REC presses",
                 (unsigned)((kern_time_ms() - r->hide_ms) / 1000U), (unsigned)recs);
        report(r, when);
    }
    (void)visit(r->flags, restore_one, &r->nonce);
    r->armed = 0;
    rec_flush();
}

/* Boot, first step, before anything initialises the pools: read the markers while
 * nothing has touched them. A record still armed means the last session ended while
 * hidden (freeze, battery pull or power switch), or that it ended with Exit with
 * Memory Markers. kern_ringwatch_boot() logs the result once the log is open. */
static rw_record_t g_boot_rec;
static rw_scan_t   g_boot_scan;

void kern_ringwatch_boot_capture(void)
{
    rw_record_t *r = rec();
    memset(&g_boot_rec, 0, sizeof(g_boot_rec));
    if (r->magic != RW_MAGIC) return;
    g_boot_rec = *r;
    if (r->armed == RW_ARMED && r->words && r->words <= RW_MAX) {
        g_boot_scan = scan(r);
        if ((r->flags & RW_EXIT) && !r->outside_not_ff) (void)visit(r->flags, blank_one, &r->nonce);
    }
    memset(r, 0, sizeof(*r));
    rec_flush();
}

void kern_ringwatch_boot(void)
{
    const rw_record_t *r = &g_boot_rec;
    if (r->magic == RW_MAGIC && r->armed == RW_ARMING)
        lantern_log_printf("RING: last session ended while placing guard words (flags 0x%x)\n",
                           (unsigned)r->flags);
    if (r->magic == RW_MAGIC && r->armed == RW_ARMED && r->words && r->words <= RW_MAX) {
        if (r->flags & RW_EXIT) {
            lantern_log_printf("RING: checking markers placed at the last Exit with Memory Markers\n");
            report_scan(r, &g_boot_scan, "since exit");
        } else {
            lantern_log_printf("RING: last session ended while hidden (REC presses before hide %u)\n",
                               (unsigned)r->rec_at_hide);
            report_scan(r, &g_boot_scan, "after restart");
        }
    }
    memset(&g_boot_rec, 0, sizeof(g_boot_rec));
}

#ifdef LANTERN_HOST_TEST
void kern_ringwatch_host_poke(unsigned i, uint32_t v) { if (i < RW_MAX) g_host_words[i] = v; }
void kern_ringwatch_host_wad(bool cached) { g_host_wad_cached = cached; }
void kern_ringwatch_host_spans(void *wad, size_t wad_len)
{
    g_host_wad_span = (uintptr_t)wad;
    g_host_wad_len = wad_len;
}
unsigned kern_ringwatch_host_words(void) { return g_host_record.words; }
uint32_t kern_ringwatch_host_peek(unsigned i) { return i < RW_MAX ? g_host_words[i] : 0U; }
#endif
