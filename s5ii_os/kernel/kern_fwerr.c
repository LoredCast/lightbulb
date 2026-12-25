/*
 * Lumix Lightbulb OS — firmware error recorder (kernel/kern_fwerr.c)
 *
 * FW 3.7 reports internal errors from about 7,200 places through 0x11D3B3A20(level, source file,
 * line). In the retail firmware that function is a single `ret` with 12 zero bytes behind it: just
 * enough for a jump. While a recording mode is on, the jump comes here and the reports are counted
 * per call site in uncached memory, which survives a shutdown and a power-switch restart. The next
 * start writes them to the session log, so a crash names the code that complained last.
 *
 * The hook runs in any firmware context: no locks, no calls, no floating point.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_modes.h"

#define FWERR_MAGIC   0x31455746U   /* "FWE1" */
#define FWERR_SITES   100U
#define FWERR_LIVE    40U           /* lines per session while running; the rest only after a crash */

typedef struct {
    uint32_t lr, file, line, level;
    uint32_t count, first_ms, last_ms, pad;
} fwerr_site_t;

typedef struct {
    uint32_t     magic, replaced, pad[14];
    fwerr_site_t site[FWERR_SITES];
} fwerr_page_t;

_Static_assert(sizeof(fwerr_page_t) <= LANTERN_FWERR_SIZE, "firmware error page too big");

#ifndef LANTERN_HOST_TEST
#define PAGE ((volatile fwerr_page_t *)LANTERN_FWERR_UNCACHED)
#else
static fwerr_page_t g_host_page;
static char         g_host_file[32];
#define PAGE ((volatile fwerr_page_t *)&g_host_page)
#endif

#define FWERR_HASH_CAP 256U /* power of 2, > 2 * FWERR_SITES */

static fwerr_site_t     g_last[FWERR_SITES];   /* what the crashed session left */
static uint32_t         g_last_n;
static fwerr_site_t     g_cache[FWERR_SITES];  /* cached mirror: avoids uncached linear scans */
static uint16_t         g_ht_idx[FWERR_HASH_CAP]; /* 1-based index into g_cache, 0 = empty */
static uint32_t         g_used;                /* sites claimed, cached: atomics need cached memory */
static uint32_t         g_shown;
static bool             g_hooked, g_failed, g_healed;
static volatile int32_t g_in_hook;

static inline uint32_t fwerr_hash(uint32_t lr, uint32_t line)
{
    uint32_t h = lr ^ (line * 0x9E3779B1U);
    h ^= h >> 16;
    return h & (FWERR_HASH_CAP - 1U);
}

void kern_fwerr_record(uint32_t level, uint32_t file, uint32_t line, uint32_t lr)
{
    /* FW 3.7 calls 0x11D3B3A20 with level=1 thousands of times/sec for routine
     * AF/AE/AWB/UART/I2C trace. Recording only level==0 (real errors) prevents
     * CPU starvation and bus contention while keeping crash diagnostics intact. */
    if (level != 0U) return;

    volatile fwerr_page_t *p = PAGE;
    uint32_t now = kern_time_ms();

    /* Fast O(1) lookup in cached RAM (zero uncached reads on hot path). */
    uint32_t slot = fwerr_hash(lr, line);
    for (uint32_t step = 0; step < 16U; step++) {
        uint16_t idx1 = __atomic_load_n(&g_ht_idx[(slot + step) & (FWERR_HASH_CAP - 1U)], __ATOMIC_ACQUIRE);
        if (idx1 == 0U) break;
        uint32_t idx = (uint32_t)idx1 - 1U;
        if (idx < FWERR_SITES && g_cache[idx].lr == lr && g_cache[idx].line == line) {
            g_cache[idx].last_ms = now;
            uint32_t cnt = ++g_cache[idx].count;
            p->site[idx].last_ms = now;
            p->site[idx].count   = cnt;
            return;
        }
    }

    uint32_t n = __atomic_load_n(&g_used, __ATOMIC_ACQUIRE), oldest = 0U, age = 0U;
    if (n > FWERR_SITES) n = FWERR_SITES;
    for (uint32_t i = 0; i < n; i++) {
        if (g_cache[i].lr == lr && g_cache[i].line == line) {
            g_cache[i].last_ms = now;
            uint32_t cnt = ++g_cache[i].count;
            p->site[i].last_ms = now;
            p->site[i].count   = cnt;
            return;
        }
        if (now - g_cache[i].last_ms >= age) { age = now - g_cache[i].last_ms; oldest = i; }
    }
    uint32_t i = n;
    if (n < FWERR_SITES) i = __atomic_fetch_add(&g_used, 1U, __ATOMIC_ACQ_REL);
    if (i >= FWERR_SITES) {
        i = oldest;
        p->replaced++;
        /* Evict stale hash slot for the replaced entry if present. */
        uint32_t old_slot = fwerr_hash(g_cache[i].lr, g_cache[i].line);
        for (uint32_t step = 0; step < 16U; step++) {
            uint32_t hs = (old_slot + step) & (FWERR_HASH_CAP - 1U);
            if (__atomic_load_n(&g_ht_idx[hs], __ATOMIC_RELAXED) == (uint16_t)(i + 1U)) {
                __atomic_store_n(&g_ht_idx[hs], 0U, __ATOMIC_RELEASE);
                break;
            }
        }
    }
    g_cache[i].lr = lr; g_cache[i].file = file; g_cache[i].line = line; g_cache[i].level = level;
    g_cache[i].first_ms = now; g_cache[i].last_ms = now; g_cache[i].count = 1U;

    volatile fwerr_site_t *s = &p->site[i];
    s->count = 0U;
    s->lr = lr; s->file = file; s->line = line; s->level = level;
    s->first_ms = now; s->last_ms = now;
    s->count = 1U;

    for (uint32_t step = 0; step < 16U; step++) {
        uint32_t hs = (slot + step) & (FWERR_HASH_CAP - 1U);
        uint16_t exp = 0U;
        if (__atomic_compare_exchange_n(&g_ht_idx[hs], &exp, (uint16_t)(i + 1U), false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            break;
    }
}

#ifndef LANTERN_HOST_TEST
static void fwerr_hook(uint32_t level, const char *file, uint32_t line)
{
    if (level != 0U) return;
    __atomic_fetch_add(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    kern_fwerr_record(level, (uint32_t)(uintptr_t)file, line,
                      (uint32_t)(uintptr_t)__builtin_return_address(0));
    __atomic_fetch_sub(&g_in_hook, 1, __ATOMIC_ACQ_REL);
}
#endif

/* Source file names are constants of the firmware image. */
static void file_name(uint32_t lo, char out[32])
{
    uint32_t n = 0U;
#ifndef LANTERN_HOST_TEST
    const volatile char *s = (lo >= 0x1CA00000U && lo < 0x20000000U)
                           ? (const volatile char *)(uintptr_t)(0x100000000ULL + lo) : NULL;
#else
    const volatile char *s = lo ? g_host_file : NULL;
#endif
    while (s && n < 31U && s[n] >= 0x20 && s[n] < 0x7F) { out[n] = s[n]; n++; }
    if (n == 0U) out[n++] = '?';
    out[n] = '\0';
}

static void print_site(const char *when, const fwerr_site_t *s)
{
    char f[32];
    file_name(s->file, f);
    lantern_log_printf("FWERR%s: %s:%u from 0x1%08x level %u, %u times, %u.%03u to %u.%03u s\n", when, f,
                       (unsigned)s->line, (unsigned)s->lr, (unsigned)s->level, (unsigned)s->count,
                       (unsigned)(s->first_ms / 1000U), (unsigned)(s->first_ms % 1000U),
                       (unsigned)(s->last_ms / 1000U), (unsigned)(s->last_ms % 1000U));
}

void kern_fwerr_boot_capture(void)
{
    volatile fwerr_page_t *p = PAGE;
    g_last_n = 0U;
    if (p->magic == FWERR_MAGIC) {
        for (uint32_t i = 0; i < FWERR_SITES; i++) {
            const volatile fwerr_site_t *s = &p->site[i];
            if (s->count == 0U) continue;
            fwerr_site_t c = { s->lr, s->file, s->line, s->level, s->count, s->first_ms, s->last_ms, 0U };
            uint32_t k = g_last_n++;      /* in order of the last report */
            while (k > 0U && g_last[k - 1U].last_ms > c.last_ms) { g_last[k] = g_last[k - 1U]; k--; }
            g_last[k] = c;
        }
    }
    p->magic = 0U;
    p->replaced = 0U;
    for (uint32_t i = 0; i < FWERR_SITES; i++) p->site[i].count = 0U;
    memset(g_cache, 0, sizeof(g_cache));
    memset(g_ht_idx, 0, sizeof(g_ht_idx));
    __atomic_store_n(&g_used, 0U, __ATOMIC_RELEASE);
    g_shown = 0U;
    g_healed = false;
#ifndef LANTERN_HOST_TEST
    /* Heal a retained FWERR hook left by a prior session that ended without
     * Exit (e.g. cold/manual USB boot or older warm stub). */
    volatile uint32_t *w = (volatile uint32_t *)S5II_ERR_REPORT_VA;
    if (w[0] == 0x58000050U && w[1] == 0xD61F0200U) {
        w[0] = S5II_ERR_REPORT_W0;
        lantern_flush_code_smp(S5II_ERR_REPORT_VA, 4);
        uint64_t end = lantern_cntvct() + 20UL * S5II_TICKS_PER_MS;
        while (lantern_cntvct() < end) {}
        w[1] = 0U; w[2] = 0U; w[3] = 0U;
        lantern_flush_code_smp(S5II_ERR_REPORT_VA, 16);
        g_healed = true;
    }
#endif
}

void kern_fwerr_report(void)
{
    if (g_healed) {
        g_healed = false;
        lantern_log_printf("FWERR: healed retained error-report hook from prior session\n");
    }
    if (g_last_n == 0U) return;
    lantern_log_printf("FWERR: %u places reported errors before the last session ended, oldest first\n",
                       (unsigned)g_last_n);
    for (uint32_t i = 0; i < g_last_n; i++) print_site(" (last session)", &g_last[i]);
    g_last_n = 0U;
}

static int hook_install(void)
{
#ifndef LANTERN_HOST_TEST
    volatile uint32_t *w = (volatile uint32_t *)S5II_ERR_REPORT_VA;
    if (w[0] != S5II_ERR_REPORT_W0 || w[1] != 0U || w[2] != 0U || w[3] != 0U) return -3;
    uint64_t to = (uint64_t)(uintptr_t)&fwerr_hook;
    w[2] = (uint32_t)to;
    w[3] = (uint32_t)(to >> 32);
    w[1] = 0xD61F0200U;                 /* br  x16 */
    lantern_flush_code_smp(S5II_ERR_REPORT_VA, 16);
    w[0] = 0x58000050U;                 /* ldr x16, #8: last, the function returns until then */
    lantern_flush_code_smp(S5II_ERR_REPORT_VA, 4);
#endif
    return 0;
}

/* Shell loop. The hook goes in with the first recording mode and stays until Exit. */
void kern_fwerr_tick(void)
{
    if (!g_hooked) {
        if (g_failed || kern_modes_mask() == 0U) return;
        PAGE->magic = FWERR_MAGIC;
        int rc = hook_install();
        if (rc != 0) {
            g_failed = true;
            lantern_log_printf("FWERR: not hooked rc=%d\n", rc);
            return;
        }
        g_hooked = true;
        lantern_log_printf("FWERR: recording the camera's internal error reports\n");
    }
    uint32_t n = __atomic_load_n(&g_used, __ATOMIC_ACQUIRE);
    if (n > FWERR_SITES) n = FWERR_SITES;
    while (g_shown < n && g_shown < FWERR_LIVE) {
        const volatile fwerr_site_t *s = &PAGE->site[g_shown];
        if (s->count == 0U) break;          /* being written */
        fwerr_site_t c = { s->lr, s->file, s->line, s->level, s->count, s->first_ms, s->last_ms, 0U };
        print_site("", &c);
        g_shown++;
    }
}

void kern_fwerr_shutdown(void)
{
    if (!g_hooked) return;
#ifndef LANTERN_HOST_TEST
    volatile uint32_t *w = (volatile uint32_t *)S5II_ERR_REPORT_VA;
    w[0] = S5II_ERR_REPORT_W0;
    lantern_flush_code_smp(S5II_ERR_REPORT_VA, 4);
    uint64_t end = lantern_cntvct() + 20UL * S5II_TICKS_PER_MS;   /* calls between the jump and the counter */
    while (lantern_cntvct() < end) {}
    uint64_t deadline = lantern_cntvct() + 500UL * S5II_TICKS_PER_MS;
    while (g_in_hook > 0 && lantern_cntvct() < deadline) {}
    w[1] = 0U; w[2] = 0U; w[3] = 0U;
    lantern_flush_code_smp(S5II_ERR_REPORT_VA, 16);
#endif
    g_hooked = false;
    PAGE->magic = 0U;                       /* a clean exit leaves nothing to report */
}

#ifdef LANTERN_HOST_TEST
void kern_fwerr_host_file(const char *name)
{
    strncpy(g_host_file, name, sizeof(g_host_file) - 1U);
}
#endif
