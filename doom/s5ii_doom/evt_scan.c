/*
 * Lumix S5 II (MC8223 FW 3.7) TSK4302 / TSK1019 Key & Dial Mapper (EVTSCAN v3).
 *
 * Improvements over v2:
 *   - Visual LCD status bar on port-2 A/B/C:
 *       * Rows 0..13:  bright green (0x07) countdown bar shrinking 720 -> 0 px
 *       * Rows 16..25: bright yellow (0xF8) 200 ms flash on every captured event
 *       * Restored to 0xFA (transparent) on clean exit
 *   - Clean 0x58-byte slot diff (22 u32 words: p+0x00..+0x54) against the
 *     active slot itself (no cross-slot +58..+ac=ffffffff spam).
 *   - Also logs TSK4283/TSK2265 0x000EE000 only when payload word[2] changes.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "s5ii_runtime.h"

#define TSK4302_SITE_IN_VA      0x11D0ABA10UL
#define TSK4302_SITE_IN_STOCK   0x97FFFCACU   /* bl 0x1_1D0A_ACC0 */
#define TSK4302_SITE_OUT_VA     0x11D0ABB80UL
#define TSK4302_SITE_OUT_STOCK  0x97F09EBCU   /* bl 0x1_1CCD_3670 */

#define CAVE_TRAMP_IN_VA        0x11FCF0270UL /* 16 B */
#define CAVE_TRAMP_OUT_VA       0x11FCF0280UL /* 16 B */

#define SNAP_WORDS              22            /* 0x58 bytes = exact TSK1019 slot size */
#define MAX_RING                128
#define MAX_STATS               64

#define CLUT_GREEN              0x07
#define CLUT_YELLOW             0xF8
#define CLUT_TRANSPARENT        S5II_PORT2_TRANSPARENT

extern void s5ii_hook_tsk4302_in_asm(void);
extern void s5ii_hook_tsk4302_out_asm(void);

typedef int32_t (*tk_cre_tsk_fn)(const s5ii_T_CTSK *pk_ctsk);
typedef int32_t (*tk_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*tk_exd_tsk_fn)(void);
typedef int32_t (*tk_slp_tsk_fn)(int32_t tmout_ms);

typedef struct {
    uint32_t ms;
    uint32_t tag;      /* 1 = IN (BA10), 2 = OUT (BB80) */
    uint32_t a;        /* IN: src_tsk;  OUT: ui_evt */
    uint32_t b;        /* IN: event_id; OUT: 0 */
    uint64_t param;
    uint64_t extra;
    uint32_t pay[SNAP_WORDS];
    uint32_t pay_ok;
} evt_rec_t;

typedef struct {
    uint32_t tag;
    uint32_t a;
    uint32_t b;
    uint32_t count;
    uint64_t last_param;
} evt_stat_t;

static volatile s5ii_telemetry_t *g_telem   = (volatile s5ii_telemetry_t *)S5II_TELEMETRY_UNCACHED;
static volatile s5ii_keyring_t   *g_keyring = (volatile s5ii_keyring_t *)S5II_KEYRING_UNCACHED;

static volatile uint32_t g_active       = 0;
static volatile uint32_t g_in_hits      = 0;
static volatile uint32_t g_out_hits     = 0;
static volatile uint32_t g_tsk1019_hits = 0;
static volatile uint32_t g_ring_wr      = 0;
static volatile uint32_t g_ring_rd      = 0;
static volatile uint32_t g_last_ee[4]   = { 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU };
static uint64_t          g_t0           = 0;
static uint64_t          g_bg_param0    = 0;

static evt_rec_t  g_ring[MAX_RING];
static evt_stat_t g_stats[MAX_STATS];
static uint32_t   g_num_stats    = 0;
static uint32_t   g_prev_k19[SNAP_WORDS];
static bool       g_have_k19     = false;
static uint32_t   g_logged_lines = 0;
static uint32_t   g_flash_until  = 0;

static inline bool is_safe_ram_ptr(uint64_t p)
{
    return (p >= 0x100000000UL && p < 0x1E0000000UL && (p & 3UL) == 0);
}

static inline uint32_t now_ms(void)
{
    return (uint32_t)((s5ii_cntvct() - g_t0) / S5II_TICKS_PER_MS);
}

static void push_ring(const evt_rec_t *r)
{
    uint32_t wr = g_ring_wr;
    if ((wr - g_ring_rd) >= MAX_RING)
        return;
    g_ring[wr & (MAX_RING - 1)] = *r;
    __asm__ volatile("dmb ishst" ::: "memory");
    g_ring_wr = wr + 1;
}

/* Called on Core 2 inside TSK4302 at 0x1_1D0A_BA10 */
void s5ii_evt_record_in(const uint32_t *msg)
{
    if (!g_active || !msg)
        return;
    __atomic_fetch_add(&g_in_hits, 1, __ATOMIC_RELAXED);

    uint32_t src_dtq  = msg[0];
    uint32_t src_tsk  = msg[1];
    uint32_t event_id = msg[2];
    uint64_t param    = *(const uint64_t *)(msg + 4);
    uint32_t ev_type  = msg[6];

    if (event_id == 0x0011F004U) return;
    if (src_tsk == 0x0029U && (event_id == 0x0011F003U || event_id == 0x0011F10BU)) return;
    if (src_tsk == 0x0000U && event_id == 0x00000001U) return;

    /* For TSK4283/TSK2265 0x000EE000: log whenever payload words [0..3] change */
    if ((src_tsk == 0x011BU || src_tsk == 0x0109U) && event_id == 0x000EE000U) {
        if (!is_safe_ram_ptr(param))
            return;
        const volatile uint32_t *ep = (const volatile uint32_t *)(uintptr_t)param;
        bool diff = false;
        for (int i = 0; i < 4; i++) {
            if (ep[i] != g_last_ee[i]) {
                g_last_ee[i] = ep[i];
                diff = true;
            }
        }
        if (!diff)
            return;
    }

    if (src_tsk == 0x0013U)
        __atomic_fetch_add(&g_tsk1019_hits, 1, __ATOMIC_RELAXED);

    evt_rec_t r;
    r.ms     = now_ms();
    r.tag    = 1;
    r.a      = src_tsk;
    r.b      = event_id;
    r.param  = param;
    r.extra  = ((uint64_t)src_dtq << 32) | ev_type;
    r.pay_ok = 0;
    if (is_safe_ram_ptr(param)) {
        const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)param;
        uint32_t n = (src_tsk == 0x0013U) ? SNAP_WORDS : 8;
        for (uint32_t i = 0; i < n; i++)
            r.pay[i] = p[i];
        r.pay_ok = n;
    }
    push_ring(&r);
}

/* Called on Core 2 inside TSK4302 at 0x1_1D0A_BB80 */
void s5ii_evt_record_out(uint32_t ui_evt, uint64_t arg1, uint64_t arg2)
{
    if (!g_active)
        return;
    __atomic_fetch_add(&g_out_hits, 1, __ATOMIC_RELAXED);

    evt_rec_t r;
    r.ms     = now_ms();
    r.tag    = 2;
    r.a      = ui_evt;
    r.b      = 0;
    r.param  = arg1;
    r.extra  = arg2;
    r.pay_ok = 0;
    if (is_safe_ram_ptr(arg1)) {
        const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)arg1;
        for (uint32_t i = 0; i < 6; i++)
            r.pay[i] = p[i];
        r.pay_ok = 6;
    }
    push_ring(&r);
}

static void flush_code_smp(uintptr_t addr, size_t len)
{
    uintptr_t p = addr & ~(uintptr_t)63;
    uintptr_t end = addr + len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64;
    }
    __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
}

static uint32_t encode_bl(uintptr_t from_va, uintptr_t to_va)
{
    int64_t delta = (int64_t)to_va - (int64_t)from_va;
    return 0x94000000U | (((uint32_t)(delta >> 2)) & 0x03FFFFFFU);
}

static void write_trampoline(uintptr_t slot_va, uintptr_t target_va)
{
    volatile uint32_t *p32 = (volatile uint32_t *)slot_va;
    volatile uint64_t *p64 = (volatile uint64_t *)(slot_va + 8);
    p32[0] = 0x58000050U;
    p32[1] = 0xD61F0200U;
    p64[0] = (uint64_t)target_va;
    flush_code_smp(slot_va, 16);
}

/* Draw visual status bar on port-2 A/B/C top rows 0..27 */
static void draw_status_bar(uint32_t elapsed_ms, uint32_t dur_ms, bool flash_yellow)
{
    static uint8_t row_bar[S5II_PORT2_WIN_W];
    static uint8_t row_flash[S5II_PORT2_WIN_W];
    uint32_t rem = (elapsed_ms < dur_ms) ? (dur_ms - elapsed_ms) : 0;
    uint32_t fill = (dur_ms > 0) ? (uint32_t)(((uint64_t)rem * S5II_PORT2_WIN_W) / dur_ms) : 0;
    if (fill > S5II_PORT2_WIN_W) fill = S5II_PORT2_WIN_W;

    memset(row_bar, CLUT_GREEN, fill);
    if (fill < S5II_PORT2_WIN_W)
        memset(row_bar + fill, CLUT_TRANSPARENT, S5II_PORT2_WIN_W - fill);

    memset(row_flash, flash_yellow ? CLUT_YELLOW : CLUT_TRANSPARENT, S5II_PORT2_WIN_W);

    for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
        uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
        for (int y = 0; y < 14; y++) {
            uint8_t *dst = base + (size_t)y * S5II_PORT2_PITCH;
            memcpy(dst, row_bar, S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)dst, S5II_PORT2_WIN_W);
        }
        for (int y = 16; y < 26; y++) {
            uint8_t *dst = base + (size_t)y * S5II_PORT2_PITCH;
            memcpy(dst, row_flash, S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)dst, S5II_PORT2_WIN_W);
        }
    }
}

static void clear_status_bar(void)
{
    static uint8_t row_clr[S5II_PORT2_WIN_W];
    memset(row_clr, CLUT_TRANSPARENT, S5II_PORT2_WIN_W);
    for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
        uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
        for (int y = 0; y < 28; y++) {
            uint8_t *dst = base + (size_t)y * S5II_PORT2_PITCH;
            memcpy(dst, row_clr, S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)dst, S5II_PORT2_WIN_W);
        }
    }
}

static void record_stat(uint32_t tag, uint32_t a, uint32_t b, uint64_t param)
{
    for (uint32_t i = 0; i < g_num_stats; i++) {
        if (g_stats[i].tag == tag && g_stats[i].a == a && g_stats[i].b == b) {
            g_stats[i].count++;
            g_stats[i].last_param = param;
            return;
        }
    }
    if (g_num_stats < MAX_STATS) {
        evt_stat_t *st = &g_stats[g_num_stats++];
        st->tag = tag;
        st->a = a;
        st->b = b;
        st->count = 1;
        st->last_param = param;
    }
}

static void drain_ring(void)
{
    while (g_ring_rd != g_ring_wr) {
        __asm__ volatile("dmb ishld" ::: "memory");
        evt_rec_t r = g_ring[g_ring_rd & (MAX_RING - 1)];
        g_ring_rd++;

        record_stat(r.tag, r.a, r.b, r.param);
        g_flash_until = now_ms() + 200U;

        if (g_logged_lines >= 300)
            continue;

        if (r.tag == 1 && r.a == 0x0013U && r.pay_ok == SNAP_WORDS) {
            printf("%5ums K19 p=0x%x", (unsigned)r.ms, (unsigned)(r.param & 0xFFFFFFFFU));
            int printed = 0;
            /* Always show non-zero words in the 3 button banks (+00..+2C) */
            for (uint32_t i = 0; i < 12; i++) {
                if (r.pay[i] != 0) {
                    printf(" +%02x=%x", (unsigned)(i * 4), (unsigned)r.pay[i]);
                    printed++;
                }
            }
            /* For metadata/dial tail (+30..+54), show only words that changed vs prev K19 */
            for (uint32_t i = 12; i < SNAP_WORDS; i++) {
                if (!g_have_k19 ? (r.pay[i] != 0) : (r.pay[i] != g_prev_k19[i])) {
                    printf(" +%02x=%x", (unsigned)(i * 4), (unsigned)r.pay[i]);
                    printed++;
                }
            }
            if (printed == 0)
                printf(" (all-zero)");
            printf("\n");
            memcpy(g_prev_k19, r.pay, sizeof(g_prev_k19));
            g_have_k19 = true;
            g_logged_lines++;
        } else if (r.tag == 1) {
            printf("%5ums IN  src=0x%04x evt=0x%08x t=%u p=0x%x",
                   (unsigned)r.ms, (unsigned)r.a, (unsigned)r.b,
                   (unsigned)(r.extra & 0xFFFFFFFFU),
                   (unsigned)(r.param & 0xFFFFFFFFU));
            if (r.pay_ok) {
                printf(" [");
                for (uint32_t i = 0; i < r.pay_ok; i++)
                    printf("%s%08x", i ? " " : "", (unsigned)r.pay[i]);
                printf("]");
            }
            printf("\n");
            g_logged_lines++;
        } else {
            printf("%5ums OUT ui=0x%08x a1=0x%x a2=0x%x\n",
                   (unsigned)r.ms, (unsigned)r.a,
                   (unsigned)(r.param & 0xFFFFFFFFU),
                   (unsigned)(r.extra & 0xFFFFFFFFU));
            g_logged_lines++;
        }
    }
}

static void sleep_ms(uint32_t ms, bool is_bg)
{
    if (is_bg) {
        tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
        (void)slp((int32_t)(ms ? ms : 1));
    } else {
        uint64_t end = s5ii_cntvct() + (uint64_t)ms * S5II_TICKS_PER_MS;
        while (s5ii_cntvct() < end) {}
    }
}

static uint32_t run_evtscan(uint64_t param0, bool is_bg)
{
    uint32_t dur_sec = (uint32_t)(param0 & S5II_PARAM_DUR_MASK);
    if (dur_sec == 0) dur_sec = 30;
    if (dur_sec > 180) dur_sec = 180;

    volatile uint32_t *site_in  = (volatile uint32_t *)TSK4302_SITE_IN_VA;
    volatile uint32_t *site_out = (volatile uint32_t *)TSK4302_SITE_OUT_VA;
    if (*site_in != TSK4302_SITE_IN_STOCK || *site_out != TSK4302_SITE_OUT_STOCK) {
        printf("EVTSCAN3 ERROR: words IN=0x%08x OUT=0x%08x\n",
               (unsigned)*site_in, (unsigned)*site_out);
        g_telem->magic     = 0xE700EEEEU;
        g_telem->exit_code = 0xE101U;
        g_telem->log_len   = s5ii_log_length();
        return 0xE101U;
    }

    volatile uint32_t *cave = (volatile uint32_t *)CAVE_TRAMP_IN_VA;
    for (int i = 0; i < 8; i++) {
        if (cave[i] != 0) {
            printf("EVTSCAN3 ERROR: cave+0x%x=0x%08x non-zero\n", i * 4, (unsigned)cave[i]);
            g_telem->magic     = 0xE700EEEEU;
            g_telem->exit_code = 0xE102U;
            g_telem->log_len   = s5ii_log_length();
            return 0xE102U;
        }
    }

    g_t0           = s5ii_cntvct();
    g_in_hits      = 0;
    g_out_hits     = 0;
    g_tsk1019_hits = 0;
    g_ring_wr      = 0;
    g_ring_rd      = 0;
    g_num_stats    = 0;
    g_logged_lines = 0;
    g_have_k19     = false;
    g_flash_until  = 0;
    for (int i = 0; i < 4; i++)
        g_last_ee[i] = 0xFFFFFFFFU;

    write_trampoline(CAVE_TRAMP_IN_VA,  (uintptr_t)s5ii_hook_tsk4302_in_asm);
    write_trampoline(CAVE_TRAMP_OUT_VA, (uintptr_t)s5ii_hook_tsk4302_out_asm);

    uint32_t bl_in  = encode_bl(TSK4302_SITE_IN_VA,  CAVE_TRAMP_IN_VA);
    uint32_t bl_out = encode_bl(TSK4302_SITE_OUT_VA, CAVE_TRAMP_OUT_VA);

    g_active = 1;
    __asm__ volatile("dmb ish" ::: "memory");

    *site_in  = bl_in;
    flush_code_smp(TSK4302_SITE_IN_VA, 4);
    *site_out = bl_out;
    flush_code_smp(TSK4302_SITE_OUT_VA, 4);

    printf("EVTSCAN v3: bg=%d dur=%us ACTIVE (green bar on LCD, yellow flash on K19)\n",
           is_bg ? 1 : 0, (unsigned)dur_sec);
    g_telem->stage   = 6;
    g_telem->log_len = s5ii_log_length();

    uint32_t dur_ms = dur_sec * 1000U;
    uint32_t last_bar_ms = 0;
    while (now_ms() < dur_ms) {
        if (g_keyring->magic == 0x4B455953U && (g_keyring->flags & 1U))
            break;
        drain_ring();
        uint32_t ms = now_ms();
        if (ms - last_bar_ms >= 50U) {
            draw_status_bar(ms, dur_ms, ms < g_flash_until);
            last_bar_ms = ms;
        }
        g_telem->frames     = g_in_hits;
        g_telem->tics       = g_tsk1019_hits;
        g_telem->num_lumps  = g_logged_lines;
        g_telem->elapsed_ms = ms;
        g_telem->log_len    = s5ii_log_length();
        sleep_ms(10, is_bg);
    }

    g_active = 0;
    __asm__ volatile("dmb ish" ::: "memory");

    *site_in  = TSK4302_SITE_IN_STOCK;
    flush_code_smp(TSK4302_SITE_IN_VA, 4);
    *site_out = TSK4302_SITE_OUT_STOCK;
    flush_code_smp(TSK4302_SITE_OUT_VA, 4);

    sleep_ms(150, is_bg);

    for (int i = 0; i < 8; i++)
        cave[i] = 0;
    flush_code_smp(CAVE_TRAMP_IN_VA, 32);

    clear_status_bar();
    drain_ring();

    printf("=== SUMMARY (in=%u k19=%u out=%u logged=%u unique=%u) ===\n",
           (unsigned)g_in_hits, (unsigned)g_tsk1019_hits, (unsigned)g_out_hits,
           (unsigned)g_logged_lines, (unsigned)g_num_stats);
    for (uint32_t i = 0; i < g_num_stats; i++) {
        const evt_stat_t *st = &g_stats[i];
        printf("  %s a=0x%04x b=0x%08x cnt=%u last_p=0x%x\n",
               st->tag == 1 ? "IN " : "OUT",
               (unsigned)st->a, (unsigned)st->b, (unsigned)st->count,
               (unsigned)(st->last_param & 0xFFFFFFFFU));
    }
    printf("EVTSCAN3 DONE: hooks & LCD restored cleanly.\n");

    g_telem->magic      = 0xE7000002U;
    g_telem->stage      = 7;
    g_telem->frames     = g_in_hits;
    g_telem->tics       = g_tsk1019_hits;
    g_telem->num_lumps  = g_logged_lines;
    g_telem->elapsed_ms = now_ms();
    g_telem->log_len    = s5ii_log_length();
    return g_tsk1019_hits;
}

static void evtscan_bg_entry(int32_t stacd, void *exinf)
{
    (void)stacd;
    (void)exinf;
    run_evtscan(g_bg_param0, true);
    tk_exd_tsk_fn exd = (tk_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    exd();
    while (1) {}
}

uint32_t s5ii_main(uint64_t loaded_bytes, uint64_t param0)
{
    s5ii_libc_init(S5II_HEAP_BASE, S5II_HEAP_SIZE, S5II_LOG_UNCACHED, S5II_LOG_SIZE);

    g_telem->magic       = 0xE7000001U;
    g_telem->stage       = 1;
    g_telem->frames      = 0;
    g_telem->tics        = 0;
    g_telem->elapsed_ms  = 0;
    g_telem->exit_code   = 0;
    g_telem->wad_size    = 0;
    g_telem->num_lumps   = 0;
    g_telem->heap_used   = 0;
    g_telem->log_len     = 0;
    g_telem->loaded_size = (uint32_t)loaded_bytes;
    g_telem->param0      = (uint32_t)param0;
    g_telem->bg_tskid    = 0;
    g_telem->wad_dfs_rc  = 0;

    if (g_keyring->magic == 0x4B455953U)
        g_keyring->flags = 0;

    if (param0 & S5II_PARAM_BG_TASK) {
        g_bg_param0 = param0;
        s5ii_T_CTSK ctsk;
        memset(&ctsk, 0, sizeof(ctsk));
        ctsk.exinf   = (void *)param0;
        ctsk.tskatr  = 0x00000043U;
        ctsk.task    = evtscan_bg_entry;
        ctsk.itskpri = 120;
        ctsk.stksz   = 0;
        ctsk.sstksz  = 0x00008000;
        memcpy(ctsk.dsname, "EVTS\0\0\0\0", 8);

        tk_cre_tsk_fn cre = (tk_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
        tk_sta_tsk_fn sta = (tk_sta_tsk_fn)S5II_TK_STA_TSK_VA;
        int32_t tid = cre(&ctsk);
        if (tid <= 0) {
            g_telem->magic     = 0xE700EEEEU;
            g_telem->exit_code = (uint32_t)tid;
            return (uint32_t)tid;
        }
        g_telem->bg_tskid = (uint32_t)tid;
        g_telem->stage    = 4;
        __asm__ volatile("dsb sy" ::: "memory");
        int32_t rc = sta(tid, 0);
        if (rc != 0) {
            g_telem->magic     = 0xE700EEEEU;
            g_telem->exit_code = (uint32_t)rc;
            return (uint32_t)rc;
        }
        return (uint32_t)tid;
    }

    return run_evtscan(param0, false);
}
