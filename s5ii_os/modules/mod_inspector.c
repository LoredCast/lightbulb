/*
 * Lumix Lightbulb OS v0.2 — Module 2: Timing & Capture Inspector
 * (modules/mod_inspector.c)
 *
 * Added purely via the module contract & registry with ZERO changes to Doom
 * and ZERO rewrites of Home Shell!
 *
 * Least-privilege services:
 *   SVC_DISP | SVC_INPUT | SVC_CAPTURE | SVC_DATASET | SVC_JOBS
 *   (NO audio, NO file_write, NO raw MMIO!)
 *
 * Features:
 *   Tab 1 — 24 MHz Timing & Jitter Profiler:
 *     Measures live tk_slp_tsk(5ms) sleep jitter (min/avg/max us) via 24 MHz
 *     CNTVCT_EL0, Port-2 commit latency (us), and live IM_PRO PWCH0 DMA ring
 *     pointer/flag cadence, plotted as a live CLUT8 bar graph.
 *   Tab 2 — Persistent Capture Browser & Arbitrary A<->B Diff:
 *     Browse every snapshot in the 16 MiB persistent store (survives Doom!),
 *     select any pair A & B to compute exact delta-t (ms at 24 MHz) + regdiff.
 *   Tab 3 — Kernel Job & Health Monitor:
 *     Inspect all kernel jobs (DONE/FAILED/CANCELLED) and live system health.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_mod.h"

typedef enum {
    INSP_TAB_TIMING  = 0,
    INSP_TAB_CAPTURE = 1,
    INSP_TAB_JOBS    = 2,
} insp_tab_t;

#define TIMING_HIST_LEN 28

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status     = MOD_IDLE;
static insp_tab_t   g_tab        = INSP_TAB_TIMING;
static uint32_t     g_last_upd_ms = 0;

/* Tab 1: live timing jitter state */
static uint32_t g_hist_us[TIMING_HIST_LEN];
static uint32_t g_hist_pos       = 0;
static uint32_t g_hist_count     = 0;
static uint32_t g_jitter_min_us  = 0;
static uint32_t g_jitter_max_us  = 0;
static uint32_t g_jitter_avg_us  = 0;
static uint32_t g_pwch_changes   = 0;
static uint32_t g_prev_pwsa0     = 0;
static lantern_timing_sample_t g_last_ts;

/* Tab 2: capture browser state */
static int      g_cap_sel        = 0;
static uint32_t g_pick_a_id      = 0;
static uint32_t g_pick_b_id      = 0;
static bool     g_have_ab_diff   = false;
static lantern_regdiff_t g_ab_diff;

static char g_summary[64] = "24MHz timing & capture browser";

static void run_timing_probe(void)
{
    if (!g_svc || !g_svc->cntvct || !g_svc->sleep_ms) return;
    uint64_t t0 = g_svc->cntvct();
    g_svc->sleep_ms(5U);
    uint64_t t1 = g_svc->cntvct();
    uint32_t us = (uint32_t)((t1 - t0) / 24UL);

    g_hist_us[g_hist_pos] = us;
    g_hist_pos = (g_hist_pos + 1U) % TIMING_HIST_LEN;
    if (g_hist_count < TIMING_HIST_LEN) g_hist_count++;

    uint32_t mn = 0xFFFFFFFFU, mx = 0, sum = 0;
    for (uint32_t i = 0; i < g_hist_count; i++) {
        uint32_t v = g_hist_us[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
    }
    g_jitter_min_us = mn;
    g_jitter_max_us = mx;
    g_jitter_avg_us = g_hist_count ? (sum / g_hist_count) : 0;

    if (g_svc->capture_timing_sample) {
        g_svc->capture_timing_sample(&g_last_ts);
        if (g_prev_pwsa0 != 0 && g_last_ts.pwch0_pwsa0_l != g_prev_pwsa0)
            g_pwch_changes++;
        g_prev_pwsa0 = g_last_ts.pwch0_pwsa0_l;
    }

    snprintf(g_summary, sizeof(g_summary), "5ms:%uus Blit:%uus DS:%u",
             (unsigned)g_jitter_avg_us, (unsigned)g_last_ts.disp_commit_us,
             g_svc->dataset_count ? (unsigned)g_svc->dataset_count() : 0U);
}

static void insp_render(void)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);

    /* Minimal Pitch-Black Header (y=0..48) */
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, "INSPECTOR", LCOL_WHITE, LUI_FONT_LG);
    {
        char rt[32];
        snprintf(rt, sizeof(rt), "5ms avg: %u us", (unsigned)g_jitter_avg_us);
        g_svc->disp_ui_text_right(696, 15, rt, th->fg_dim, LUI_FONT_SM);
    }

    /* Monochrome Underlined Tabs (y=49..90) */
    g_svc->disp_fill_rect(0, 90, 720, 1, th->border);
    {
        static const char *const tabs[3] = { "TIMING", "CAPTURES", "HEALTH" };
        int tx = 24;
        for (int i = 0; i < 3; i++) {
            bool act = ((int)g_tab == i);
            int tw = g_svc->disp_ui_measure(tabs[i], LUI_FONT_SM);
            g_svc->disp_ui_text(tx, 60, tabs[i], act ? LCOL_WHITE : th->fg_dim, LUI_FONT_SM);
            if (act) g_svc->disp_fill_rect(tx, 87, tw, 3, th->accent);
            tx += tw + 34;
        }
    }

    if (g_tab == INSP_TAB_TIMING) {
        char l1[96], l2[96], l3[96];
        snprintf(l1, sizeof(l1), "5ms Sleep Jitter:  min %u us   avg %u us   max %u us",
                 (unsigned)g_jitter_min_us, (unsigned)g_jitter_avg_us, (unsigned)g_jitter_max_us);
        snprintf(l2, sizeof(l2), "Display Blit:  %u us (%u commits)   GR0: 0x%08x",
                 (unsigned)g_last_ts.disp_commit_us, (unsigned)g_last_ts.disp_commits,
                 (unsigned)g_last_ts.disp_gr0_addr);
        snprintf(l3, sizeof(l3), "PWCH0:  TRG=%u  FLG=0x%x  PWSA0=0x%08x  (chg %u)",
                 (unsigned)g_last_ts.pwch0_trg, (unsigned)g_last_ts.pwch0_intflg,
                 (unsigned)g_last_ts.pwch0_pwsa0_l, (unsigned)g_pwch_changes);

        g_svc->disp_ui_text(24, 102, l1, th->ok, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 130, l2, LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 158, l3, th->fg_dim, LUI_FONT_SM);

        /* Visual Bar Graph of last 28 5ms sleep samples (scale 0..10000 us) */
        int gx = 24, gy = 194, gw = 672, gh = 222;
        g_svc->disp_fill_rect(gx, gy, gw, gh, th->panel_bg);
        g_svc->disp_draw_rect(gx, gy, gw, gh, th->border);
        g_svc->disp_ui_text(gx + 12, gy + 10, "5ms Sleep Jitter History (0..10ms, green = 5ms target)",
                            th->fg_dim, LUI_FONT_SM);

        /* 5000 us target reference line */
        int ref_y = gy + gh - 18 - (int)((5000UL * (gh - 56)) / 10000UL);
        g_svc->disp_fill_rect(gx + 8, ref_y, gw - 16, 1, th->ok);

        for (uint32_t i = 0; i < g_hist_count; i++) {
            uint32_t idx = (g_hist_pos + TIMING_HIST_LEN - g_hist_count + i) % TIMING_HIST_LEN;
            uint32_t v = g_hist_us[idx];
            if (v > 10000U) v = 10000U;
            int bh = (int)((v * (uint32_t)(gh - 56)) / 10000U);
            if (bh < 2) bh = 2;
            int bx = gx + 14 + (int)i * 23;
            int by = gy + gh - 18 - bh;
            uint8_t bc = (v > 7500U) ? th->err : ((v > 6000U) ? th->warn : LCOL_LTGRAY);
            g_svc->disp_fill_rect(bx, by, 17, bh, bc);
        }

    } else if (g_tab == INSP_TAB_CAPTURE) {
        uint32_t n = g_svc->dataset_count ? g_svc->dataset_count() : 0;
        if (n == 0) {
            g_svc->disp_ui_text(24, 128, "No stored datasets yet. Capture in Workbench first.",
                                th->fg_dim, LUI_FONT_SM);
        } else {
            if (g_cap_sel >= (int)n) g_cap_sel = (int)n - 1;
            if (g_cap_sel < 0) g_cap_sel = 0;

            g_svc->disp_ui_text(24, 100, "SET: Pick A/B to compare   PLAY: Clear A/B",
                                th->fg_dim, LUI_FONT_SM);
            for (uint32_t i = 0; i < n && i < 6U; i++) {
                const lantern_regsnap_t *s = g_svc->dataset_get(i);
                if (!s) continue;
                bool sel = ((int)i == g_cap_sel);
                int y = 130 + (int)i * 34;
                if (sel) {
                    g_svc->disp_fill_rect(20, y, 680, 30, th->sel_bg);
                    g_svc->disp_draw_rect(20, y, 680, 30, th->sel_border);
                    g_svc->disp_ui_icon(30, y + 10, LUI_ICON_PTR, LCOL_WHITE);
                }
                const char *tag = (s->id == g_pick_a_id) ? "[A] " :
                                  ((s->id == g_pick_b_id) ? "[B] " : "");
                char line[72], right[36];
                snprintf(line, sizeof(line), "%s#%u  %s", tag, (unsigned)s->id, s->label);
                snprintf(right, sizeof(right), "%u ms   %s",
                         (unsigned)s->uptime_ms,
                         s->quality == LANTERN_CAP_COMPLETE ? "OK" : "PARTIAL");
                g_svc->disp_ui_text(48, y + 5, line, sel ? th->sel_fg : th->fg, LUI_FONT_SM);
                g_svc->disp_ui_text_right(684, y + 5, right,
                                          s->quality == LANTERN_CAP_COMPLETE ? th->ok : th->warn, LUI_FONT_SM);
            }

            /* A <-> B comparison summary box */
            g_svc->disp_fill_rect(20, 344, 680, 74, th->panel_bg);
            g_svc->disp_draw_rect(20, 344, 680, 74, th->border);
            if (g_have_ab_diff) {
                const lantern_regsnap_t *sa = g_svc->dataset_find_by_id(g_pick_a_id);
                const lantern_regsnap_t *sb = g_svc->dataset_find_by_id(g_pick_b_id);
                int64_t dt_ms = (sa && sb) ? ((int64_t)sb->cntvct_ticks - (int64_t)sa->cntvct_ticks) / 24000LL : 0;
                char d1[96], d2[96];
                snprintf(d1, sizeof(d1), "Compare A=#%u -> B=#%u   dt=%ld ms   %s",
                         (unsigned)g_pick_a_id, (unsigned)g_pick_b_id, (long)dt_ms,
                         g_ab_diff.quality == LANTERN_CAP_COMPLETE ? "COMPLETE" : "PARTIAL");
                snprintf(d2, sizeof(d2), "Changed: %u / %u registers   Missing: %u",
                         (unsigned)g_ab_diff.changed_count, (unsigned)g_ab_diff.reg_count,
                         (unsigned)g_ab_diff.missing_count);
                g_svc->disp_ui_text(32, 356, d1, th->ok, LUI_FONT_SM);
                g_svc->disp_ui_text(32, 386, d2, th->fg, LUI_FONT_SM);
            } else {
                char hint[96];
                snprintf(hint, sizeof(hint), "Picked A=#%u   B=#%u   (press SET on two captures to diff)",
                         (unsigned)g_pick_a_id, (unsigned)g_pick_b_id);
                g_svc->disp_ui_text(32, 370, hint, th->fg_dim, LUI_FONT_SM);
            }
        }

    } else { /* INSP_TAB_JOBS */
        lantern_health_t h;
        g_svc->get_health(&h);
        char hl[96];
        snprintf(hl, sizeof(hl), "KHeap %u/%uK   DoomPeak %uK   Anchor %s   GR1 %s   Audio %s",
                 (unsigned)(h.kheap_used / 1024U), (unsigned)(h.kheap_total / 1024U),
                 (unsigned)(h.doom_arena_peak / 1024U),
                 h.anchor_ok ? "OK" : "WARN",
                 h.gr1_hidden ? "OFF" : "ON",
                 h.audio_active ? "ON" : "OFF");
        g_svc->disp_ui_text(24, 102, hl, LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_fill_rect(24, 128, 672, 1, th->border);

        uint32_t nj = g_svc->job_count ? g_svc->job_count() : 0;
        uint32_t start = nj > 10 ? (nj - 10) : 0;
        g_svc->disp_draw_text_ex(24, 138, "JOB  STATE    RC   DETAIL", th->fg_dim, LCOL_TRANSP, 1, 2);
        for (uint32_t i = start; i < nj; i++) {
            lantern_job_t j;
            if (!g_svc->job_get(i, &j)) continue;
            const char *st = (j.state == LANTERN_JOB_DONE) ? "DONE" :
                             (j.state == LANTERN_JOB_FAILED ? "FAILED" :
                              (j.state == LANTERN_JOB_RUNNING ? "RUN" : "CANCEL"));
            uint8_t col = (j.state == LANTERN_JOB_DONE) ? th->ok :
                          (j.state == LANTERN_JOB_FAILED ? th->err : th->warn);
            char line[96];
            snprintf(line, sizeof(line), "#%-3u %-8s %-4d %.46s",
                     (unsigned)j.id, st, (int)j.result_code, j.detail);
            g_svc->disp_draw_text_ex(24, 164 + (int)(i - start) * 24, line, col, LCOL_TRANSP, 1, 2);
        }
    }

    /* Minimal Monochrome Footer (y=432..480) */
    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_LEFT, th->fg); x += 8;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_RIGHT, th->fg); x += 12;
        g_svc->disp_ui_text(x, ty, "Tab", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Tab", LUI_FONT_SM) + 20;

        g_svc->disp_ui_icon(x, ty + 6, LUI_ICON_UP, th->fg); x += 11;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 6, LUI_ICON_DOWN, th->fg); x += 15;
        g_svc->disp_ui_text(x, ty, "Select", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Select", LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Action", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Action", LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Home", th->fg_dim, LUI_FONT_SM);
    }

    g_svc->disp_commit();
}

static int insp_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    if (!g_svc || !g_svc->disp_acquire) {
        g_status = MOD_FAILED;
        return -1;
    }
    g_svc->disp_acquire(NULL, NULL);
    g_status      = MOD_RUNNING;
    g_last_upd_ms = 0;
    run_timing_probe();
    insp_render();
    return 0;
}

static bool insp_tick(void)
{
    if (!g_svc || g_status != MOD_RUNNING)
        return false;

    bool dirty = false;
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        dirty = true;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_LEFT:
                g_tab = (insp_tab_t)(((int)g_tab + 2) % 3);
                break;
            case LBTN_RIGHT:
                g_tab = (insp_tab_t)(((int)g_tab + 1) % 3);
                break;
            case LBTN_UP:
                if (g_tab == INSP_TAB_CAPTURE && g_cap_sel > 0) g_cap_sel--;
                break;
            case LBTN_DOWN:
                if (g_tab == INSP_TAB_CAPTURE) g_cap_sel++;
                break;
            case LBTN_PLAY:
                if (g_tab == INSP_TAB_CAPTURE) {
                    g_pick_a_id = 0;
                    g_pick_b_id = 0;
                    g_have_ab_diff = false;
                }
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_tab == INSP_TAB_TIMING) {
                    run_timing_probe();
                } else if (g_tab == INSP_TAB_CAPTURE && g_svc->dataset_get) {
                    const lantern_regsnap_t *s = g_svc->dataset_get((uint32_t)g_cap_sel);
                    if (s) {
                        if (g_pick_a_id == 0 || g_pick_b_id != 0) {
                            g_pick_a_id    = s->id;
                            g_pick_b_id    = 0;
                            g_have_ab_diff = false;
                        } else {
                            g_pick_b_id = s->id;
                            if (g_svc->capture_regdiff) {
                                g_have_ab_diff = (g_svc->capture_regdiff(g_pick_a_id, g_pick_b_id, &g_ab_diff) == 0);
                            }
                        }
                    }
                }
                break;
            case LBTN_Q:
                g_status = g_have_ab_diff ? MOD_RESULT_READY : MOD_IDLE;
                return false;
            default:
                break;
        }
    }

    uint32_t now = g_svc->time_ms();
    if (g_tab == INSP_TAB_TIMING && (now - g_last_upd_ms) >= 400U) {
        run_timing_probe();
        g_last_upd_ms = now;
        dirty = true;
    }

    if (dirty) insp_render();
    return g_status == MOD_RUNNING;
}

static int insp_request_stop(void)
{
    g_status = g_have_ab_diff ? MOD_RESULT_READY : MOD_IDLE;
    return 0;
}

static mod_status_t insp_get_status(void)  { return g_status; }
static const char  *insp_get_summary(void) { return g_summary; }

static void insp_release(void)
{
    if (g_svc && g_svc->disp_release) g_svc->disp_release();
    g_svc = NULL;
    if (g_status == MOD_RUNNING || g_status == MOD_STOPPING)
        g_status = g_have_ab_diff ? MOD_RESULT_READY : MOD_IDLE;
}

/* Host-test helper */
uint32_t mod_inspector_samples(void) { return g_hist_count; }
bool     mod_inspector_has_diff(void) { return g_have_ab_diff; }

const lantern_module_t g_mod_inspector = {
    .id            = 1,
    .name          = "Inspector",
    .category      = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0,
    .min_abi_minor = 2,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT |
                     LANTERN_SVC_CAPTURE | LANTERN_SVC_DATASET | LANTERN_SVC_JOBS,
    .start         = insp_start,
    .tick          = insp_tick,
    .request_stop  = insp_request_stop,
    .get_status    = insp_get_status,
    .get_summary   = insp_get_summary,
    .release       = insp_release,
};
