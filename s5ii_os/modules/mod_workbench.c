/*
 * Lumix Lightbulb OS v0.2 — Module 1: Research Workbench (modules/mod_workbench.c)
 *
 * High-contrast, large-font PWCH-BASELINE research workflow.
 * Least-privilege: DISP | INPUT | FILE_WRITE | CAPTURE | DATASET | JOBS.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_mod.h"
#include "lantern_raw.h"
#include "s5raw2_codec.h"

typedef enum {
    WB_TAB_WORKFLOW = 0,
    WB_TAB_DIFF     = 1,
    WB_TAB_DATASETS = 2,
    WB_TAB_RAWLAB   = 3,
} wb_tab_t;

typedef enum {
    WB_FILTER_ALL     = 0,
    WB_FILTER_CHANGED = 1,
    WB_FILTER_MISSING = 2,
} wb_filter_t;

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status       = MOD_IDLE;
static wb_tab_t     g_tab          = WB_TAB_WORKFLOW;
static wb_filter_t  g_filter       = WB_FILTER_ALL;
static int          g_menu_sel     = 0;
static int          g_raw_sel      = 0;
#define WB_RAW_ITEMS 5
static int          g_diff_scroll  = 0;
static uint32_t     g_base_snap_id = 0;
static uint32_t     g_foll_snap_id = 0;
static uint32_t     g_last_exp_job = 0;
static bool         g_have_diff    = false;
static bool         g_have_raw     = false;
static bool         g_have_bench   = false;
static bool         g_have_tap     = false;
static bool         g_have_fmt     = false;
static bool         g_show_sd_card = false; /* User-friendly SD speed verdict overlay */
static uint32_t     g_sd_prog_pass = 0;     /* 0..4 live pass index while running */
static bool         g_sd_running   = false;
static lantern_regdiff_t           g_diff;
static lantern_raw_probe_summary_t g_raw_sum;
static lantern_sd_bench_result_t   g_sd_bench;
static lantern_raw_tap_result_t    g_raw_tap;
static lantern_raw_fmt_result_t    g_raw_fmt;
static char         g_last_export_path[64];
static char         g_msg[96];
static uint8_t      g_msg_col      = LCOL_OFFWHITE;
static char         g_summary[64]  = "PWCH-BASELINE ready";
/* Memory snapshot (ISO probe): the ISO the camera is set to, as an index in s5r2_iso_steps. */
static uint32_t     g_msnap_iso    = 11U;  /* 640 */
static uint32_t     g_msnap_count  = 0U;

#define WB_ITEMS 7

static void wb_render(void);

static void wb_refresh_summary(void)
{
    uint32_t n = (g_svc && g_svc->dataset_count) ? g_svc->dataset_count() : 0;
    if (g_have_diff) {
        snprintf(g_summary, sizeof(g_summary), "Snaps:%u Chg:%u Miss:%u %s",
                 (unsigned)n, (unsigned)g_diff.changed_count, (unsigned)g_diff.missing_count,
                 g_last_export_path[0] ? g_last_export_path : "");
    } else {
        snprintf(g_summary, sizeof(g_summary), "PWCH-BASELINE | Snaps: %u", (unsigned)n);
    }
}

static void wb_do_baseline(void)
{
    if (!g_svc || !g_svc->capture_regsnap) return;
    const lantern_theme_t *th = g_svc->get_theme();
    uint32_t jid = 0, sid = 0;
    int rc = g_svc->capture_regsnap("PWCH-BASE", &jid, &sid);
    if (rc == 0) {
        g_base_snap_id = sid;
        g_foll_snap_id = 0;
        g_have_diff    = false;
        const lantern_regsnap_t *s = g_svc->dataset_find_by_id ? g_svc->dataset_find_by_id(sid) : NULL;
        snprintf(g_msg, sizeof(g_msg), "Baseline #%u OK (%s, miss=%u). Next: Follow-up.",
                 (unsigned)sid,
                 (s && s->quality == LANTERN_CAP_COMPLETE) ? "COMPLETE" : "PARTIAL",
                 s ? (unsigned)s->missing_count : 0U);
        g_msg_col = (s && s->quality == LANTERN_CAP_COMPLETE) ? th->ok : th->warn;
        g_menu_sel = 1;
    } else {
        snprintf(g_msg, sizeof(g_msg), "Baseline capture FAILED rc=%d", rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_do_followup(void)
{
    if (!g_svc || !g_svc->capture_regsnap || !g_svc->capture_regdiff) return;
    const lantern_theme_t *th = g_svc->get_theme();
    if (g_base_snap_id == 0) {
        snprintf(g_msg, sizeof(g_msg), "Capture Baseline first before Follow-up");
        g_msg_col = th->warn;
        return;
    }
    uint32_t jid = 0, sid = 0;
    int rc = g_svc->capture_regsnap("PWCH-FOLLOW", &jid, &sid);
    if (rc != 0) {
        snprintf(g_msg, sizeof(g_msg), "Follow-up capture FAILED rc=%d", rc);
        g_msg_col = th->err;
        return;
    }
    g_foll_snap_id = sid;
    rc = g_svc->capture_regdiff(g_base_snap_id, g_foll_snap_id, &g_diff);
    if (rc == 0) {
        g_have_diff   = true;
        g_diff_scroll = 0;
        const char *q = (g_diff.quality == LANTERN_CAP_COMPLETE) ? "COMPLETE" :
                        (g_diff.quality == LANTERN_CAP_PARTIAL ? "PARTIAL" : "INVALID");
        snprintf(g_msg, sizeof(g_msg), "Diff #%u->#%u: %s | CHG=%u MISS=%u",
                 (unsigned)g_base_snap_id, (unsigned)g_foll_snap_id,
                 q, (unsigned)g_diff.changed_count, (unsigned)g_diff.missing_count);
        g_msg_col = (g_diff.quality == LANTERN_CAP_COMPLETE) ? th->ok :
                    (g_diff.quality == LANTERN_CAP_PARTIAL ? th->warn : th->err);
        g_menu_sel = 2;
    } else {
        g_have_diff = false;
        snprintf(g_msg, sizeof(g_msg), "Diff FAILED rc=%d", rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_do_export(void)
{
    if (!g_svc || !g_svc->dataset_export_diff) return;
    const lantern_theme_t *th = g_svc->get_theme();
    if (!g_have_diff) {
        snprintf(g_msg, sizeof(g_msg), "Capture Baseline + Follow-up before export");
        g_msg_col = th->warn;
        return;
    }
    uint32_t jid = 0;
    char path[64];
    path[0] = '\0';
    int rc = g_svc->dataset_export_diff(g_base_snap_id, g_foll_snap_id, &jid, path, sizeof(path));
    g_last_exp_job = jid;
    if (rc == 0) {
        strncpy(g_last_export_path, path, sizeof(g_last_export_path) - 1);
        g_last_export_path[sizeof(g_last_export_path) - 1] = '\0';
        snprintf(g_msg, sizeof(g_msg), "EXPORT OK (job #%u): %s", (unsigned)jid, g_last_export_path);
        g_msg_col = th->ok;
    } else {
        snprintf(g_msg, sizeof(g_msg), "EXPORT FAILED (job #%u) rc=%d", (unsigned)jid, rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_memsnap_progress_cb(size_t done, size_t total, void *ctx)
{
    uint32_t *last = (uint32_t *)ctx;
    uint32_t pct = total ? (uint32_t)(((uint64_t)done * 100U) / total) : 0U;
    if (!g_svc || (last && *last == pct)) return;
    if (last) *last = pct;
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_fill_rect(20, 96, 680, 28, th->panel_bg);
    g_svc->disp_draw_rect(20, 96, 680, 28, th->border);
    g_svc->disp_fill_rect(22, 98, (int)((pct * 676U) / 100U), 24, th->sel_bg);
    char line[64];
    if (g_menu_sel == 5)
        snprintf(line, sizeof(line), "Saving GUI resources to SD   %u%%   Q: Pause", (unsigned)pct);
    else
        snprintf(line, sizeof(line), "Memory Snapshot ISO %u: %u%% (keep still)",
                 (unsigned)s5r2_iso_steps[g_msnap_iso], (unsigned)pct);
    g_svc->disp_ui_text(30, 100, line, LCOL_WHITE, LUI_FONT_SM);
    g_svc->disp_commit();
}

/* RTOS memory to \DATA\MEMSNnn.BIN, labelled with the ISO the camera is set to. Change the
 * ISO on the camera between snapshots (640, 800, 4000, 5000, 640 again): a host diff finds the
 * words that follow it (tools/memsnap_diff.py). */
static void wb_do_memsnap(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    if (g_svc->abi_minor < 8U || !g_svc->capture_memsnap) {
        snprintf(g_msg, sizeof(g_msg), "Memory snapshot needs a newer kernel");
        g_msg_col = th->err;
        return;
    }
    uint32_t last_pct = 0xFFFFFFFFU;
    lantern_memsnap_result_t r;
    memset(&r, 0, sizeof(r));
    wb_memsnap_progress_cb(0, 1, &last_pct);
    int rc = g_svc->capture_memsnap(s5r2_iso_steps[g_msnap_iso], &r, wb_memsnap_progress_cb, &last_pct);
    snprintf(g_msg, sizeof(g_msg), "%s", r.detail[0] ? r.detail : "MEM SNAP FAILED");
    g_msg_col = (rc == 0) ? th->ok : th->err;
    if (rc == 0) g_msnap_count++;
}

static void wb_do_gui_dump(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    if (g_svc->abi_minor < 15U || !g_svc->capture_gui_dump) {
        snprintf(g_msg, sizeof(g_msg), "GUI dump needs a newer kernel");
        g_msg_col = th->err;
        return;
    }
    uint32_t last_pct = 0xFFFFFFFFU;
    wb_memsnap_progress_cb(0, 1, &last_pct);
    int rc = g_svc->capture_gui_dump(g_msg, sizeof(g_msg), wb_memsnap_progress_cb, &last_pct);
    g_msg_col = rc < 0 ? th->err : (rc ? th->warn : th->ok);
}

static void wb_flash_progress_cb(size_t done, size_t total, void *ctx)
{
    uint32_t *last = (uint32_t *)ctx;
    uint32_t pct = total ? (uint32_t)(((uint64_t)done * 100U) / total) : 0U;
    if (!g_svc || (last && *last == pct)) return;
    if (last) *last = pct;
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_fill_rect(20, 96, 680, 28, th->panel_bg);
    g_svc->disp_draw_rect(20, 96, 680, 28, th->border);
    g_svc->disp_fill_rect(22, 98, (int)((pct * 676U) / 100U), 24, th->sel_bg);
    char line[64];
    snprintf(line, sizeof(line), "Scanning NAND gaps (read-only)   %u%% (%u/%u blks)",
             (unsigned)pct, (unsigned)done, (unsigned)total);
    g_svc->disp_ui_text(30, 100, line, LCOL_WHITE, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void wb_do_flash_gap_probe(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    if (!g_svc || g_svc->abi_minor < 16U || !g_svc->capture_flash_gap_probe) {
        snprintf(g_msg, sizeof(g_msg), "Flash probe needs ABI 0.16 kernel");
        g_msg_col = th->err;
        return;
    }
    uint32_t last_pct = 0xFFFFFFFFU;
    wb_flash_progress_cb(0, 1, &last_pct);
    int rc = g_svc->capture_flash_gap_probe(g_msg, sizeof(g_msg), wb_flash_progress_cb, &last_pct);
    g_msg_col = (rc == 0) ? th->ok : th->err;
    wb_refresh_summary();
}

static void wb_do_svc_latch_probe(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    if (!g_svc || g_svc->abi_minor < 16U || !g_svc->capture_svc_latch_probe) {
        snprintf(g_msg, sizeof(g_msg), "Service probe needs ABI 0.16 kernel");
        g_msg_col = th->err;
        return;
    }
    int rc = g_svc->capture_svc_latch_probe(g_msg, sizeof(g_msg));
    g_msg_col = (rc == 0) ? th->ok : th->err;
    wb_refresh_summary();
}

static void wb_do_raw_probe(void)
{
    if (!g_svc || !g_svc->capture_raw_probe_export) return;
    const lantern_theme_t *th = g_svc->get_theme();
    snprintf(g_msg, sizeof(g_msg), "Scanning SEN/SRO/B2B/B2R (read-only)...");
    g_msg_col = th->accent;
    wb_render();

    int rc = g_svc->capture_raw_probe_export(&g_raw_sum);
    if (rc == 0) {
        g_have_raw = true;
        snprintf(g_msg, sizeof(g_msg), "RAWPROBE OK: %s", g_raw_sum.detail);
        g_msg_col = th->ok;
    } else {
        snprintf(g_msg, sizeof(g_msg), "RAWPROBE FAILED rc=%d", rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_sd_bench_prog_cb(uint32_t pass_idx, uint32_t pass_total,
                                const char *chunk_label, uint32_t mbps_x10,
                                bool finished_pass, void *ctx)
{
    (void)ctx;
    if (!g_svc) return;
    const lantern_theme_t *th = g_svc->get_theme();
    if (pass_idx < 4U) {
        if (finished_pass) g_sd_bench.sweep_mbps_x10[pass_idx] = mbps_x10;
        g_sd_prog_pass = finished_pass ? (pass_idx + 1U) : pass_idx;
    }
    if (finished_pass) {
        snprintf(g_msg, sizeof(g_msg), "SD Test [%u/%u] %s done: %u.%u MB/s",
                 (unsigned)(pass_idx + 1U), (unsigned)pass_total, chunk_label,
                 (unsigned)(mbps_x10 / 10U), (unsigned)(mbps_x10 % 10U));
        g_msg_col = (mbps_x10 >= 320U) ? th->ok : th->accent;
    } else {
        snprintf(g_msg, sizeof(g_msg), "SD Test [%u/%u] Testing %s write speed...",
                 (unsigned)(pass_idx + 1U), (unsigned)pass_total, chunk_label);
        g_msg_col = th->warn;
    }
    wb_render();
}

static void wb_do_sd_bench(void)
{
    if (!g_svc || (!g_svc->capture_sd_bench_prog && !g_svc->capture_sd_bench)) return;
    const lantern_theme_t *th = g_svc->get_theme();
    memset(&g_sd_bench, 0, sizeof(g_sd_bench));
    g_sd_running   = true;
    g_show_sd_card = true;
    g_sd_prog_pass = 0U;
    snprintf(g_msg, sizeof(g_msg), "Testing SD card write speed (4 passes, ~3 sec)...");
    g_msg_col = th->warn;
    wb_render();

    int rc = g_svc->capture_sd_bench_prog
                 ? g_svc->capture_sd_bench_prog(16U, &g_sd_bench, wb_sd_bench_prog_cb, NULL)
                 : g_svc->capture_sd_bench(16U, &g_sd_bench);
    g_sd_running = false;
    if (rc == 0) {
        g_have_bench   = true;
        g_sd_prog_pass = 4U;
        uint32_t m10 = g_sd_bench.mbps_x10;
        const char *verdict = (m10 >= 1050U) ? "EXCELLENT (V90+)" :
                              (m10 >= 500U)  ? "GREAT (V60+)" :
                              (m10 >= 320U)  ? "GOOD (V30 OK)" :
                              (m10 >= 200U)  ? "FAIR (2K Scope/Burst)" : "SLOW (Burst only)";
        snprintf(g_msg, sizeof(g_msg), "SD CARD %s: %u.%u MB/s (max stall %ums) [SET=Back]",
                 verdict, (unsigned)(m10 / 10U), (unsigned)(m10 % 10U),
                 (unsigned)g_sd_bench.max_chunk_ms);
        g_msg_col = (m10 >= 320U) ? th->ok : ((m10 >= 200U) ? th->warn : th->err);
    } else {
        g_show_sd_card = false;
        snprintf(g_msg, sizeof(g_msg), "SD Speed Test FAILED rc=%d (check card lock/free space)", rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_do_raw_tap(void)
{
    if (!g_svc || !g_svc->capture_raw_tap_1frame) return;
    const lantern_theme_t *th = g_svc->get_theme();
    snprintf(g_msg, sizeof(g_msg), "Arming 1-frame parallel Bayer tap (SRO0/SEN)...");
    g_msg_col = th->warn;
    wb_render();

    int rc = g_svc->capture_raw_tap_1frame(&g_raw_tap);
    if (rc == 0) {
        g_have_tap = true;
        snprintf(g_msg, sizeof(g_msg), "RAWTAP: %s", g_raw_tap.detail);
        g_msg_col = g_raw_tap.captured ? th->ok : th->warn;
    } else {
        snprintf(g_msg, sizeof(g_msg), "RAWTAP FAILED rc=%d", rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_do_raw_fmt_probe(void)
{
    if (!g_svc || !g_svc->capture_raw_fmt_probe) return;
    const lantern_theme_t *th = g_svc->get_theme();
    snprintf(g_msg, sizeof(g_msg), "Probing SRO0 P2M 16b/12p/8b packing (1 sec)...");
    g_msg_col = th->warn;
    wb_render();

    int rc = g_svc->capture_raw_fmt_probe(&g_raw_fmt);
    if (rc == 0) {
        g_have_fmt = true;
        snprintf(g_msg, sizeof(g_msg), "RAWFMT: %s", g_raw_fmt.detail);
        g_msg_col = (g_raw_fmt.pass_mask & 0x06U) ? th->ok : th->accent;
    } else {
        snprintf(g_msg, sizeof(g_msg), "RAWFMT FAILED rc=%d", rc);
        g_msg_col = th->err;
    }
    wb_refresh_summary();
}

static void wb_do_frame_probe(void)
{
    if (!g_svc || !g_svc->capture_frame_probe) return;
    const lantern_theme_t *th = g_svc->get_theme();
    lantern_frame_probe_t fp;
    int rc = g_svc->capture_frame_probe(&fp);
    snprintf(g_msg, sizeof(g_msg), "FRAME: %s", fp.detail);
    g_msg_col = (rc == 0) ? th->ok : ((rc == 1) ? th->warn : th->err);
    wb_refresh_summary();
}

static void wb_render(void)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t    *th  = g_svc->get_theme();
    const lantern_settings_t *cfg = g_svc->get_settings();
    int sy_row = cfg->ui_large_font ? 2 : 1;

    g_svc->disp_clear(th->bg);

    /* Minimal Pitch-Black Header (y=0..48) */
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, "WORKBENCH", LCOL_WHITE, LUI_FONT_LG);
    {
        char ds[32];
        snprintf(ds, sizeof(ds), "Snaps: %u",
                 g_svc->dataset_count ? (unsigned)g_svc->dataset_count() : 0U);
        g_svc->disp_ui_text_right(696, 15, ds, th->fg_dim, LUI_FONT_SM);
    }

    /* Monochrome Underlined Tabs (y=49..90) */
    g_svc->disp_fill_rect(0, 90, 720, 1, th->border);
    {
        static const char *const tabs[4] = { "FLOW", "DIFF", "DATASETS", "RAW LAB" };
        int tx = 24;
        for (int i = 0; i < 4; i++) {
            bool act = ((int)g_tab == i);
            int tw = g_svc->disp_ui_measure(tabs[i], LUI_FONT_SM);
            g_svc->disp_ui_text(tx, 60, tabs[i], act ? LCOL_WHITE : th->fg_dim, LUI_FONT_SM);
            if (act) g_svc->disp_fill_rect(tx, 87, tw, 3, th->accent);
            tx += tw + 34;
        }
    }

    /* Clean Single-Line Status Notice (y=98..120) */
    if (g_msg[0]) {
        g_svc->disp_ui_text(24, 98, g_msg, g_msg_col, LUI_FONT_SM);
    } else {
        g_svc->disp_ui_text(24, 98, "Select an action below", th->fg_dim, LUI_FONT_SM);
    }

    if (g_tab == WB_TAB_WORKFLOW) {
        char msnap_val[24];
        snprintf(msnap_val, sizeof(msnap_val), "ISO %u", (unsigned)s5r2_iso_steps[g_msnap_iso]);
        static const char *const items[WB_ITEMS] = {
            "Baseline Register Snapshot",
            "Follow-Up Register Snapshot",
            "Inspect Register Diff",
            "Export Diff to SD",
            "Memory Snapshot",
            "GUI Resource Dump",
            "Home Menu",
        };
        for (int i = 0; i < WB_ITEMS; i++) {
            bool sel = (g_menu_sel == i);
            int y = 128 + i * 38;
            int row_h = 35;
            if (sel) {
                g_svc->disp_fill_rect(20, y, 680, row_h, th->sel_bg);
                g_svc->disp_draw_rect(20, y, 680, row_h, th->sel_border);
                g_svc->disp_ui_icon(32, y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
            }
            uint8_t lcol = sel ? th->sel_fg : th->fg;
            g_svc->disp_ui_text(52, y + (row_h - 24) / 2, items[i], lcol, LUI_FONT_LG);
            if (i == 0 && g_base_snap_id) {
                char b[16];
                snprintf(b, sizeof(b), "#%u", (unsigned)g_base_snap_id);
                g_svc->disp_ui_text_right(684, y + (row_h - 19) / 2, b, th->ok, LUI_FONT_SM);
            } else if (i == 1 && g_foll_snap_id) {
                char b[16];
                snprintf(b, sizeof(b), "#%u", (unsigned)g_foll_snap_id);
                g_svc->disp_ui_text_right(684, y + (row_h - 19) / 2, b, th->ok, LUI_FONT_SM);
            } else if (i == 2 && g_have_diff) {
                char b[24];
                snprintf(b, sizeof(b), "%u changed", (unsigned)g_diff.changed_count);
                g_svc->disp_ui_text_right(684, y + (row_h - 19) / 2, b, th->ok, LUI_FONT_SM);
            } else if (i == 4) {
                g_svc->disp_ui_text_right(684, y + (row_h - 19) / 2, msnap_val, lcol, LUI_FONT_SM);
            } else if (i == 5) {
                g_svc->disp_ui_text_right(684, y + (row_h - 19) / 2, "17.2 MiB", lcol, LUI_FONT_SM);
            }
        }

        char s1[68];
        if (g_menu_sel == 4)
            snprintf(s1, sizeof(s1), "Left/Right: ISO label   SET: Save snapshot (%u saved)", (unsigned)g_msnap_count);
        else if (g_menu_sel == 5)
            snprintf(s1, sizeof(s1), "SET: Save or resume menu images and text on SD");
        else
            snprintf(s1, sizeof(s1), "Baseline: #%u   Follow-up: #%u   Datasets: %u",
                     (unsigned)g_base_snap_id, (unsigned)g_foll_snap_id,
                     g_svc->dataset_count ? (unsigned)g_svc->dataset_count() : 0U);
        g_svc->disp_ui_text(24, 402, s1, th->fg_dim, LUI_FONT_SM);

    } else if (g_tab == WB_TAB_DIFF) {
        size_t nregs = 0;
        const lantern_reg_desc_t *tbl = g_svc->capture_reg_table ? g_svc->capture_reg_table(&nregs) : NULL;
        if (!g_have_diff || !tbl) {
            g_svc->disp_ui_text(24, 146, "No diff yet. Capture Baseline and Follow-up first.",
                                th->fg_dim, LUI_FONT_SM);
        } else {
            const char *fnames[3] = { "All", "Changed", "Missing" };
            char hdr[96];
            snprintf(hdr, sizeof(hdr), "%s   Changed: %u   Missing: %u   Filter (PLAY): %s",
                     g_diff.quality == LANTERN_CAP_COMPLETE ? "COMPLETE" :
                     (g_diff.quality == LANTERN_CAP_PARTIAL ? "PARTIAL" : "INVALID"),
                     (unsigned)g_diff.changed_count, (unsigned)g_diff.missing_count,
                     fnames[g_filter]);
            uint8_t hcol = g_diff.quality == LANTERN_CAP_COMPLETE ? th->ok :
                           (g_diff.quality == LANTERN_CAP_PARTIAL ? th->warn : th->err);
            g_svc->disp_ui_text(24, 126, hdr, hcol, LUI_FONT_SM);
            g_svc->disp_draw_text_ex(24, 152, "GRP    NAME           BASE        FOLLOW      STATE",
                                     LCOL_WHITE, LCOL_TRANSP, 1, 2);

            int row_h   = (sy_row == 2) ? 20 : 14;
            int max_vis = (sy_row == 2) ? 12 : 17;
            int shown = 0, skipped = 0;
            for (uint8_t i = 0; i < g_diff.reg_count && i < nregs; i++) {
                uint8_t k = g_diff.kind[i];
                if (g_filter == WB_FILTER_CHANGED && k != LANTERN_DIFF_CHANGED) continue;
                if (g_filter == WB_FILTER_MISSING &&
                    k != LANTERN_DIFF_MISSING_BASE &&
                    k != LANTERN_DIFF_MISSING_FOLLOW &&
                    k != LANTERN_DIFF_MISSING_BOTH) continue;

                if (skipped < g_diff_scroll) { skipped++; continue; }
                if (shown >= max_vis) break;

                char bstr[16], fstr[16], line[96];
                const char *st = "SAME";
                uint8_t col = th->fg_dim;
                snprintf(bstr, sizeof(bstr), "0x%08x", (unsigned)g_diff.base_val[i]);
                snprintf(fstr, sizeof(fstr), "0x%08x", (unsigned)g_diff.follow_val[i]);

                if (k == LANTERN_DIFF_CHANGED) {
                    st = "CHANGED"; col = th->warn;
                } else if (k == LANTERN_DIFF_MISSING_BASE) {
                    strcpy(bstr, "MISSING"); st = "MISS_BASE"; col = th->err;
                } else if (k == LANTERN_DIFF_MISSING_FOLLOW) {
                    strcpy(fstr, "MISSING"); st = "MISS_FOLL"; col = th->err;
                } else if (k == LANTERN_DIFF_MISSING_BOTH) {
                    strcpy(bstr, "MISSING"); strcpy(fstr, "MISSING");
                    st = "MISS_BOTH"; col = th->err;
                }

                snprintf(line, sizeof(line), "%-6s %-14s %-10s  %-10s  %s",
                         tbl[i].group, tbl[i].name, bstr, fstr, st);
                g_svc->disp_draw_text_ex(24, 176 + shown * row_h, line, col, LCOL_TRANSP, 1, sy_row);
                shown++;
            }
        }
    } else if (g_tab == WB_TAB_DATASETS) {
        uint32_t n = g_svc->dataset_count ? g_svc->dataset_count() : 0;
        g_svc->disp_draw_text_ex(24, 132, "ID  JOB  LABEL         UPTIME_MS  QUALITY   MISS",
                                 LCOL_WHITE, LCOL_TRANSP, 1, 2);
        int row_h   = (sy_row == 2) ? 22 : 16;
        int max_vis = (sy_row == 2) ? 11 : 16;
        for (uint32_t i = 0; i < n && (int)i < max_vis; i++) {
            const lantern_regsnap_t *s = g_svc->dataset_get ? g_svc->dataset_get(i) : NULL;
            if (!s) continue;
            char line[96];
            const char *q = s->quality == LANTERN_CAP_COMPLETE ? "COMPLETE" :
                            (s->quality == LANTERN_CAP_PARTIAL ? "PARTIAL" : "INVALID");
            snprintf(line, sizeof(line), "#%-2u #%-3u %-13s %-10u %-9s %u",
                     (unsigned)s->id, (unsigned)s->job_id, s->label,
                     (unsigned)s->uptime_ms, q, (unsigned)s->missing_count);
            uint8_t col = (s->quality == LANTERN_CAP_COMPLETE) ? th->ok : th->warn;
            g_svc->disp_draw_text_ex(24, 160 + (int)i * row_h, line, col, LCOL_TRANSP, 1, sy_row);
        }
    } else if (g_show_sd_card) {
        /* Clean Monochrome SD Card Speed Test Progress & Verdict */
        uint32_t best = g_sd_bench.mbps_x10;
        const char *grade_title = g_sd_running ? "Measuring SD Card Speed..." :
                                  (best >= 1050U) ? "Excellent (V90+)" :
                                  (best >= 500U)  ? "Great (V60+)" :
                                  (best >= 320U)  ? "Good (V30 Ready)" :
                                  (best >= 200U)  ? "Fair (Basic Speed)" :
                                                    "Too Slow for Streaming";
        uint8_t gcol = g_sd_running ? th->warn :
                       (best >= 320U ? th->ok : (best >= 200U ? th->warn : th->err));

        g_svc->disp_ui_text(24, 126, grade_title, gcol, LUI_FONT_LG);
        if (!g_sd_running) {
            char sp[24];
            snprintf(sp, sizeof(sp), "%u.%u MB/s", (unsigned)(best / 10U), (unsigned)(best % 10U));
            g_svc->disp_ui_text_right(696, 126, sp, LCOL_WHITE, LUI_FONT_LG);
        }

        static const char *const k_lbls[4] = { "64 KB", "256 KB", "1 MB", "4 MB" };
        for (uint32_t i = 0; i < 4U; i++) {
            int y = 164 + (int)i * 32;
            uint32_t m10 = g_sd_bench.sweep_mbps_x10[i];
            int bar_w = (int)((m10 * 380U) / 1000U);
            if (bar_w > 380) bar_w = 380;
            if (m10 > 0U && bar_w < 6) bar_w = 6;
            uint8_t bcol = (m10 >= 320U) ? th->ok : ((m10 >= 200U) ? th->warn : LCOL_WHITE);

            g_svc->disp_ui_text(24, y, k_lbls[i], th->fg, LUI_FONT_SM);
            g_svc->disp_fill_rect(112, y + 4, 380, 12, th->panel_bg);
            g_svc->disp_draw_rect(112, y + 4, 380, 12, th->border);
            if (bar_w > 0) g_svc->disp_fill_rect(113, y + 5, bar_w > 2 ? bar_w - 2 : 1, 10, bcol);

            char vtxt[24];
            if (g_sd_running && i == g_sd_prog_pass) snprintf(vtxt, sizeof(vtxt), "Testing...");
            else if (m10 > 0U) snprintf(vtxt, sizeof(vtxt), "%u.%u MB/s", (unsigned)(m10 / 10U), (unsigned)(m10 % 10U));
            else snprintf(vtxt, sizeof(vtxt), "--.- MB/s");
            g_svc->disp_ui_text_right(696, y, vtxt, m10 > 0U ? bcol : th->fg_dim, LUI_FONT_SM);
        }

        g_svc->disp_fill_rect(24, 300, 672, 1, th->border);
        const char *m_names[4] = {
            "3K 2.39:1 S5R2 (~28 MB/s)",
            "3K 2.39:1 Lossless (~33 MB/s)",
            "3K Open Gate S5R2 (~42 MB/s)",
            "3K Open Gate Lossless (~53 MB/s)",
        };
        const uint32_t m_need[4] = { 280U, 330U, 420U, 530U };
        for (int i = 0; i < 4; i++) {
            int y = 310 + i * 28;
            bool ok = (!g_sd_running && best >= m_need[i]);
            g_svc->disp_ui_text(24, y, m_names[i], ok ? th->fg : th->fg_dim, LUI_FONT_SM);
            g_svc->disp_ui_text_right(696, y, g_sd_running ? "..." : (ok ? "READY" : "BURST"),
                                      g_sd_running ? th->fg_dim : (ok ? th->ok : th->warn), LUI_FONT_SM);
        }
    } else {
        /* Tab 3: RAW & Hardware research probes (read-only probes at rows 1..2; keep rows 3..4 at bottom for wrap stability) */
        static const char *const ritems[WB_RAW_ITEMS] = {
            "12-Bit Packing Probe",
            "Flash & Gap Probe (RO)",
            "Service & GPIO Probe (RO)",
            "1-Frame Parallel Tap",
            "SD Write Benchmark",
        };
        static const char *const rvals[WB_RAW_ITEMS] = {
            "RAWFMT.TXT",
            "FLASHPRB + BLK1_RO",
            "SVCPRBnn.TXT",
            "RAWTEST.BIN",
            "SET Bench / PLAY Probe",
        };
        for (int i = 0; i < WB_RAW_ITEMS; i++) {
            bool sel = (g_raw_sel == i);
            int y = 128 + i * 38;
            int row_h = 35;
            if (sel) {
                g_svc->disp_fill_rect(20, y, 680, row_h, th->sel_bg);
                g_svc->disp_draw_rect(20, y, 680, row_h, th->sel_border);
                g_svc->disp_ui_icon(32, y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
            }
            uint8_t lcol = sel ? th->sel_fg : th->fg;
            g_svc->disp_ui_text(52, y + (row_h - 24) / 2, ritems[i], lcol, LUI_FONT_LG);
            g_svc->disp_ui_text_right(684, y + (row_h - 19) / 2, rvals[i], sel ? th->fg : th->fg_dim, LUI_FONT_SM);
        }

        g_svc->disp_fill_rect(24, 322, 672, 1, th->border);

        char l1[96], l2[96], l3[96];
        snprintf(l1, sizeof(l1), "Flash/Service probes are 100%% read-only -> \\DATA\\ on SD");
        if (g_have_fmt) {
            snprintf(l2, sizeof(l2), "Pack Probe: %s", g_raw_fmt.detail);
        } else if (g_have_bench) {
            snprintf(l2, sizeof(l2), "SD Bench: %u.%u MB/s @ %uK (64K:%u.%u 1M:%u.%u 4M:%u.%u)",
                     (unsigned)(g_sd_bench.mbps_x10 / 10U), (unsigned)(g_sd_bench.mbps_x10 % 10U),
                     (unsigned)g_sd_bench.best_chunk_kib,
                     (unsigned)(g_sd_bench.sweep_mbps_x10[0] / 10U), (unsigned)(g_sd_bench.sweep_mbps_x10[0] % 10U),
                     (unsigned)(g_sd_bench.sweep_mbps_x10[2] / 10U), (unsigned)(g_sd_bench.sweep_mbps_x10[2] % 10U),
                     (unsigned)(g_sd_bench.sweep_mbps_x10[3] / 10U), (unsigned)(g_sd_bench.sweep_mbps_x10[3] % 10U));
        } else {
            snprintf(l2, sizeof(l2), "Run Service Probe once in Service Mode & once in Normal boot");
        }
        if (g_have_tap) {
            snprintf(l3, sizeof(l3), "1-Frame Tap: %s", g_raw_tap.detail);
        } else if (g_have_raw) {
            snprintf(l3, sizeof(l3), "HW Probe: SEN=%u  SRO=%u  B2B=%u  first=%s",
                     (unsigned)g_raw_sum.sen_active_cnt, (unsigned)g_raw_sum.sro_active_cnt,
                     (unsigned)g_raw_sum.b2b_active_cnt,
                     g_raw_sum.first_active_name[0] ? g_raw_sum.first_active_name : "INLINE");
        } else {
            snprintf(l3, sizeof(l3), "Flash Probe verifies Block 1, part[1] tail & all 5 gaps");
        }
        g_svc->disp_ui_text(24, 334, l1, LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 364, l2, g_have_fmt ? th->ok : th->fg_dim, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 394, l3, (g_have_tap && g_raw_tap.captured) ? th->ok : th->fg_dim, LUI_FONT_SM);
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
        g_svc->disp_ui_text(x, ty, "Run", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Run", LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Home", th->fg_dim, LUI_FONT_SM);
    }

    g_svc->disp_commit();
}

static int wb_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    if (!g_svc || !g_svc->disp_acquire || !g_svc->capture_regsnap) {
        g_status = MOD_FAILED;
        return -1;
    }
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    if (g_base_snap_id && (!g_svc->dataset_find_by_id || !g_svc->dataset_find_by_id(g_base_snap_id)))
        g_base_snap_id = 0;
    if (g_foll_snap_id && (!g_svc->dataset_find_by_id || !g_svc->dataset_find_by_id(g_foll_snap_id)))
        g_foll_snap_id = 0;
    if (g_base_snap_id && g_foll_snap_id && g_svc->capture_regdiff) {
        g_have_diff = (g_svc->capture_regdiff(g_base_snap_id, g_foll_snap_id, &g_diff) == 0);
    }
    wb_refresh_summary();
    wb_render();
    return 0;
}

static bool wb_tick(void)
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
                g_show_sd_card = false;
                if (g_tab == WB_TAB_WORKFLOW && g_menu_sel == 4)
                    g_msnap_iso = (g_msnap_iso + S5R2_ISO_STEPS - 1U) % S5R2_ISO_STEPS;
                else
                    g_tab = (wb_tab_t)(((int)g_tab + 3) % 4);
                break;
            case LBTN_RIGHT:
                g_show_sd_card = false;
                if (g_tab == WB_TAB_WORKFLOW && g_menu_sel == 4)
                    g_msnap_iso = (g_msnap_iso + 1U) % S5R2_ISO_STEPS;
                else
                    g_tab = (wb_tab_t)(((int)g_tab + 1) % 4);
                break;
            case LBTN_UP:
                g_show_sd_card = false;
                if (g_tab == WB_TAB_WORKFLOW) g_menu_sel = (g_menu_sel + WB_ITEMS - 1) % WB_ITEMS;
                else if (g_tab == WB_TAB_RAWLAB) g_raw_sel = (g_raw_sel + WB_RAW_ITEMS - 1) % WB_RAW_ITEMS;
                else if (g_tab == WB_TAB_DIFF && g_diff_scroll > 0) g_diff_scroll--;
                break;
            case LBTN_DOWN:
                g_show_sd_card = false;
                if (g_tab == WB_TAB_WORKFLOW) g_menu_sel = (g_menu_sel + 1) % WB_ITEMS;
                else if (g_tab == WB_TAB_RAWLAB) g_raw_sel = (g_raw_sel + 1) % WB_RAW_ITEMS;
                else if (g_tab == WB_TAB_DIFF) g_diff_scroll++;
                break;
            case LBTN_PLAY:
                if (g_show_sd_card) {
                    g_show_sd_card = false;
                } else if (g_tab == WB_TAB_DIFF) {
                    g_filter = (wb_filter_t)(((int)g_filter + 1) % 3);
                    g_diff_scroll = 0;
                } else if (g_tab == WB_TAB_RAWLAB) {
                    if (g_raw_sel == 4) wb_do_raw_probe();
                }
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_show_sd_card) {
                    g_show_sd_card = false;
                } else if (g_tab == WB_TAB_WORKFLOW) {
                    if (g_menu_sel == 0) wb_do_baseline();
                    else if (g_menu_sel == 1) wb_do_followup();
                    else if (g_menu_sel == 2) g_tab = WB_TAB_DIFF;
                    else if (g_menu_sel == 3) wb_do_export();
                    else if (g_menu_sel == 4) wb_do_memsnap();
                    else if (g_menu_sel == 5) wb_do_gui_dump();
                    else if (g_menu_sel == 6) {
                        g_status = g_have_diff ? MOD_RESULT_READY : MOD_IDLE;
                        return false;
                    }
                } else if (g_tab == WB_TAB_RAWLAB) {
                    if (g_raw_sel == 0) wb_do_raw_fmt_probe();
                    else if (g_raw_sel == 1) wb_do_flash_gap_probe();
                    else if (g_raw_sel == 2) wb_do_svc_latch_probe();
                    else if (g_raw_sel == 3) wb_do_raw_tap();
                    else if (g_raw_sel == 4) wb_do_sd_bench();
                }
                break;
            case LBTN_Q:
                g_status = g_have_diff ? MOD_RESULT_READY : MOD_IDLE;
                return false;
            default:
                break;
        }
    }

    if (dirty) wb_render();
    return g_status == MOD_RUNNING;
}

static int wb_request_stop(void)
{
    g_status = g_have_diff ? MOD_RESULT_READY : MOD_IDLE;
    return 0;
}

static mod_status_t wb_get_status(void)  { return g_status; }
static const char  *wb_get_summary(void) { return g_summary; }

static void wb_release(void)
{
    if (g_svc && g_svc->disp_release) g_svc->disp_release();
    g_svc = NULL;
    if (g_status == MOD_RUNNING || g_status == MOD_STOPPING)
        g_status = g_have_diff ? MOD_RESULT_READY : MOD_IDLE;
}

uint32_t mod_workbench_base_id(void)   { return g_base_snap_id; }
uint32_t mod_workbench_follow_id(void) { return g_foll_snap_id; }
const lantern_regdiff_t *mod_workbench_last_diff(void) { return g_have_diff ? &g_diff : NULL; }
const char *mod_workbench_last_export_path(void) { return g_last_export_path; }
uint32_t mod_workbench_last_export_job(void) { return g_last_exp_job; }
const lantern_raw_probe_summary_t *mod_workbench_last_raw_probe(void) { return g_have_raw ? &g_raw_sum : NULL; }
const lantern_sd_bench_result_t *mod_workbench_last_sd_bench(void) { return g_have_bench ? &g_sd_bench : NULL; }
const lantern_raw_tap_result_t *mod_workbench_last_raw_tap(void) { return g_have_tap ? &g_raw_tap : NULL; }

const lantern_module_t g_mod_workbench = {
    .id            = 0,
    .name          = "Workbench",
    .category      = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0,
    .min_abi_minor = 2,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_FILE_WRITE |
                     LANTERN_SVC_CAPTURE | LANTERN_SVC_DATASET | LANTERN_SVC_JOBS,
    .start         = wb_start,
    .tick          = wb_tick,
    .request_stop  = wb_request_stop,
    .get_status    = wb_get_status,
    .get_summary   = wb_get_summary,
    .release       = wb_release,
};
