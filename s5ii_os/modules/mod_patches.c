/*
 * Lumix Lightbulb OS v0.8 — Precompiled Extensible Camera Patches Menu
 * (modules/mod_patches.c)
 *
 * 100% driven by the precompiled Kernel Patch Registry (kernel/kern_patches.c):
 *   - Category Filter Tabs (cycled with DISP):
 *       [ALL] | [NR OFF] | [SHARP OFF] | [REC MODES] | [EXPERIMENTAL]
 *   - Live hardware status strip for all 5 active V-Log ISP stages + GUARD check
 *   - Plain-English Master Preset + per-row descriptions explaining exact effect
 *   - Zero external patch files; volatile; auto-restores stock on exit
 */

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_mod.h"
#include "lantern_patch.h"
#include "lantern_modes.h"

#define PATCH_VIS_ROWS   5
#define PATCH_MAX_ROWS   (LANTERN_MAX_PATCHES + 8U)

typedef enum {
    RK_MASTER_PRESET = 0,
    RK_PATCH         = 1,
    RK_EMPTY_HINT    = 2,
    RK_TDNR_SCOPE    = 3,
    RK_KEEP_ON_EXIT  = 4,
    RK_EXIT_TO_REC   = 5,
    RK_SAVE_SD       = 6,
    RK_RESTORE_ALL   = 7,
    RK_TEXT_MAP      = 8,
    RK_BADGE         = 9,
} row_kind_t;

typedef struct {
    uint8_t  kind;
    uint32_t patch_idx;
} patch_row_t;

enum {
    MPRESET_STOCK       = 0, /* Camera default */
    MPRESET_CLEAN_3DNR  = 1, /* Reduces temporal 3DNR only (WGHT=2047) */
    MPRESET_DISABLE_ALL = 2, /* Disables every NR, softening & sharpening stage */
    MPRESET_TEST_SMOOTH = 3, /* Debug test: max temporal blur (WGHT=0, -93% MAD) */
    MPRESET_CUSTOM      = 4,
};

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status = MOD_IDLE;
static uint8_t      g_group  = LPATCH_GRP_ALL;
static patch_row_t  g_rows[PATCH_MAX_ROWS];
static int          g_row_count = 0;
static int          g_sel = 0;
static int          g_scroll = 0;
static bool         g_dirty = true;
/* Choices and settings as last saved (or as found on entry): leaving with changes saves them,
 * so a patch switched off here stays off after a restart. */
static uint8_t            g_saved_choice[LANTERN_MAX_PATCHES];
static lantern_settings_t g_saved_settings;
static void remember_saved_state(void);
static char         g_banner[76] = "L/R/SET changes patch  |  DISP switches category tab";
static uint8_t      g_banner_col = LCOL_CYAN;
static char         g_summary[64] = "STOCK (0 active)";

static uint8_t get_patch_choice_by_id(const char *id)
{
    int idx = kern_patches_find_by_id(id);
    if (idx < 0) return 0U;
    const lantern_patch_t *p = kern_patches_get((uint32_t)idx);
    return p ? p->cur_choice : 0U;
}

static void sync_settings_from_patches(lantern_settings_t *s)
{
    s->tdnr_preset              = LTDNR_STOCK;
    s->patch_tdnr_alpha_bypass  = get_patch_choice_by_id("tdnr_alpha") ? 1U : 0U;
    s->patch_r2y_ynr_off        = get_patch_choice_by_id("r2y_ynr") ? 1U : 0U;
    s->patch_r2y_edge_off       = get_patch_choice_by_id("r2y_edge") ? 1U : 0U;
    s->patch_r2y_edgenr_cnr_off = get_patch_choice_by_id("r2y_edgenr_cnr") ? 1U : 0U;
    s->patch_cnr_otf_c_off      = get_patch_choice_by_id("cnr_otf_c") ? 1U : 0U;
    s->patch_b2r_hpf_off        = 0U;
}

static const char *const k_off_ids[] = { "tdnr_spnr", "r2y_csy", "r2y_lpf", "r2y_edge_detail", "tdnr_wght_max" };
#define N_OFF_IDS (sizeof(k_off_ids) / sizeof(k_off_ids[0]))

static int detect_master_preset(void)
{
    uint8_t alpha = get_patch_choice_by_id("tdnr_alpha");
    uint8_t ynr   = get_patch_choice_by_id("r2y_ynr");
    uint8_t edge  = get_patch_choice_by_id("r2y_edge");
    uint8_t enr   = get_patch_choice_by_id("r2y_edgenr_cnr");
    uint8_t cnr   = get_patch_choice_by_id("cnr_otf_c");

    int  off    = 0; /* the stages without their own setting */
    for (uint32_t i = 0; i < N_OFF_IDS; i++) off += get_patch_choice_by_id(k_off_ids[i]) != 0U;
    bool no_other  = !ynr && !edge && !enr && !cnr && off == 0;
    bool all_other =  ynr &&  edge &&  enr &&  cnr && off == (int)N_OFF_IDS;

    if (!alpha && no_other)  return MPRESET_STOCK;
    if ( alpha && no_other)  return MPRESET_CLEAN_3DNR;
    if ( alpha && all_other) return MPRESET_DISABLE_ALL;
    return MPRESET_CUSTOM;
}

static void apply_master_preset(int preset)
{
    lantern_settings_t s = *kern_get_settings();
    sync_settings_from_patches(&s);
    uint8_t want_extra = 0U;
    switch (preset) {
        case MPRESET_STOCK:
            s.tdnr_preset              = LTDNR_STOCK;
            s.patch_tdnr_alpha_bypass  = 0;
            s.patch_r2y_ynr_off        = 0;
            s.patch_r2y_edge_off       = 0;
            s.patch_r2y_edgenr_cnr_off = 0;
            s.patch_cnr_otf_c_off      = 0;
            s.patch_b2r_hpf_off        = 0;
            want_extra                 = 0;
            break;
        case MPRESET_CLEAN_3DNR:
            /* Pure volatile Code32 3DNR bypass (IM_3DNR_Set_Alpha -> 100% live, 0 EEPROM writes) */
            s.tdnr_preset              = LTDNR_STOCK;
            s.patch_tdnr_alpha_bypass  = 1;
            s.patch_r2y_ynr_off        = 0;
            s.patch_r2y_edge_off       = 0;
            s.patch_r2y_edgenr_cnr_off = 0;
            s.patch_cnr_otf_c_off      = 0;
            s.patch_b2r_hpf_off        = 0;
            want_extra                 = 0;
            break;
        case MPRESET_DISABLE_ALL:
            /* Pure volatile Code32 bypasses (ZERO MMIO writes, ZERO EEPROM-mirror writes!) */
            s.tdnr_preset              = LTDNR_STOCK;
            s.patch_tdnr_alpha_bypass  = 1;
            s.patch_r2y_ynr_off        = 1;
            s.patch_r2y_edge_off       = 1;
            s.patch_r2y_edgenr_cnr_off = 1;
            s.patch_cnr_otf_c_off      = 1;
            s.patch_b2r_hpf_off        = 0;
            want_extra                 = 1;
            break;
        default:
            break;
    }
    for (uint32_t i = 0; i < N_OFF_IDS; i++)
        (void)kern_patches_set_by_id(k_off_ids[i], want_extra);
    kern_apply_settings(&s);
}

static void rebuild_rows(void)
{
    const lantern_settings_t *s = kern_get_settings();
    bool allow_exp = (s && s->show_experimental != 0U);
    if (!allow_exp && g_group == LPATCH_GRP_EXPERIMENTAL) {
        g_group = LPATCH_GRP_ALL;
    }

    g_row_count = 0;
    if (g_group == LPATCH_GRP_ALL || g_group == LPATCH_GRP_ISP_NR) {
        g_rows[g_row_count++] = (patch_row_t){ RK_MASTER_PRESET, 0U };
    }

    uint32_t np = kern_patches_count();
    int matched = 0;
    for (uint32_t i = 0; i < np && g_row_count < (int)PATCH_MAX_ROWS - 7; i++) {
        const lantern_patch_t *p = kern_patches_get(i);
        if (!p) continue;
        if (!allow_exp && p->group == LPATCH_GRP_EXPERIMENTAL) continue;
        if (g_group == LPATCH_GRP_ALL || p->group == g_group) {
            g_rows[g_row_count++] = (patch_row_t){ RK_PATCH, i };
            matched++;
        }
    }

    if (matched == 0 && (g_group == LPATCH_GRP_REC_MODE || g_group == LPATCH_GRP_EXPERIMENTAL)) {
        g_rows[g_row_count++] = (patch_row_t){ RK_EMPTY_HINT, 0U };
    }

    if (g_group == LPATCH_GRP_ALL || g_group == LPATCH_GRP_ISP_NR) {
        g_rows[g_row_count++] = (patch_row_t){ RK_TDNR_SCOPE, 0U };
    }
    if (g_group == LPATCH_GRP_ALL) {
        g_rows[g_row_count++] = (patch_row_t){ RK_KEEP_ON_EXIT, 0U };
    }
    if (g_group == LPATCH_GRP_ALL || g_group == LPATCH_GRP_REC_MODE) {
        g_rows[g_row_count++] = (patch_row_t){ RK_TEXT_MAP, 0U };
        g_rows[g_row_count++] = (patch_row_t){ RK_BADGE, 0U };
    }
    g_rows[g_row_count++] = (patch_row_t){ RK_EXIT_TO_REC, 0U };
    g_rows[g_row_count++] = (patch_row_t){ RK_SAVE_SD, 0U };
    g_rows[g_row_count++] = (patch_row_t){ RK_RESTORE_ALL, 0U };

    if (g_sel >= g_row_count) g_sel = (g_row_count > 0) ? (g_row_count - 1) : 0;
    if (g_sel < 0) g_sel = 0;
    if (g_scroll > g_sel) g_scroll = g_sel;
    if (g_sel >= g_scroll + PATCH_VIS_ROWS) g_scroll = g_sel - PATCH_VIS_ROWS + 1;
    if (g_scroll < 0) g_scroll = 0;
}

static void update_banner_for_selection(void)
{
    if (!kern_patches_preconditions_ok()) {
        uint16_t m = 0, f = 0, n = 0;
        kern_patches_get_precond_diag(&m, &f, &n);
        snprintf(g_banner, sizeof(g_banner),
                 "GUARD FAIL: M=%04X(0157) F=%04X(0374) N=%04X(A680)",
                 (unsigned)m, (unsigned)f, (unsigned)n);
        g_banner_col = LCOL_RED;
        return;
    }
    if (g_sel < 0 || g_sel >= g_row_count) return;
    const patch_row_t *r = &g_rows[g_sel];
    switch (r->kind) {
        case RK_MASTER_PRESET:
            snprintf(g_banner, sizeof(g_banner),
                     "ALL NR+SHARP OFF turns every stage off (closest to RAW)");
            g_banner_col = LCOL_CYAN;
            break;
        case RK_PATCH: {
            const lantern_patch_t *p = kern_patches_get(r->patch_idx);
            if (p && p->desc[0]) {
                snprintf(g_banner, sizeof(g_banner), "%s", p->desc);
                g_banner_col = LCOL_CYAN;
            }
            break;
        }
        case RK_EMPTY_HINT:
            snprintf(g_banner, sizeof(g_banner),
                     "Nothing in this tab yet");
            g_banner_col = LCOL_YELLOW;
            break;
        case RK_TDNR_SCOPE:
            snprintf(g_banner, sizeof(g_banner),
                     "NR 0..7 covers menu NR -5..+2; NR 0 covers menu NR -5 only");
            g_banner_col = LCOL_CYAN;
            break;
        case RK_KEEP_ON_EXIT:
            snprintf(g_banner, sizeof(g_banner),
                     "KEEP ACTIVE keeps patches running after unloading Lightbulb OS");
            g_banner_col = LCOL_CYAN;
            break;
        case RK_BADGE:
            snprintf(g_banner, sizeof(g_banner), "3K OG 48p only. Stock APS-C text may remain.");
            g_banner_col = LCOL_YELLOW;
            break;
        case RK_TEXT_MAP:
            snprintf(g_banner, sizeof(g_banner),
                     "Test: camera labels show #tags. Photograph menus, then turn off");
            g_banner_col = LCOL_YELLOW;
            break;
        case RK_EXIT_TO_REC:
            snprintf(g_banner, sizeof(g_banner),
                     "Keep patches for this exit only. Saves choices to SD.");
            g_banner_col = LCOL_GREEN;
            break;
        case RK_SAVE_SD:
            snprintf(g_banner, sizeof(g_banner),
                     "Save current patch choices to %s (auto-applied on boot)",
                     LANTERN_CFG_SD_PATH);
            g_banner_col = LCOL_GREEN;
            break;
        case RK_RESTORE_ALL:
            snprintf(g_banner, sizeof(g_banner),
                     "Undo every active patch back to Panasonic stock values");
            g_banner_col = LCOL_YELLOW;
            break;
        default:
            break;
    }
}

static void refresh_summary(void)
{
    int mp = detect_master_preset();
    uint8_t cnt = kern_active_patch_count();
    if (cnt == 0U)                        snprintf(g_summary, sizeof(g_summary), "STOCK (0 patches)");
    else if (mp == MPRESET_CLEAN_3DNR)    snprintf(g_summary, sizeof(g_summary), "3DNR OFF (100%% LIVE ALPHA)");
    else if (mp == MPRESET_DISABLE_ALL)   snprintf(g_summary, sizeof(g_summary), "ALL NR + SHARP DISABLED (%u)", (unsigned)cnt);
    else                                  snprintf(g_summary, sizeof(g_summary), "CUSTOM (%u patches ON)", (unsigned)cnt);
}

static void render_patches(void)
{
    const lantern_theme_t *th   = kern_get_theme();
    const lantern_settings_t *s = kern_get_settings();
    lantern_isp_status_t isp;
    kern_get_isp_status(&isp);

    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + PATCH_VIS_ROWS) g_scroll = g_sel - PATCH_VIS_ROWS + 1;
    if (g_scroll < 0) g_scroll = 0;

    uint8_t row_font = s->ui_large_font ? LUI_FONT_LG : LUI_FONT_SM;
    int     row_fh   = s->ui_large_font ? 24 : 19;

    kern_disp_clear(th->bg);

    /* Minimal Pitch-Black Header (y=0..48) */
    kern_disp_fill_rect(0, 0, 720, 48, th->header_bg);
    kern_disp_fill_rect(0, 48, 720, 1, th->border);
    kern_disp_ui_text(24, 12, "CAMERA PATCHES", LCOL_WHITE, LUI_FONT_LG);

    if (!isp.preconditions_ok) {
        kern_disp_ui_text_right(696, 16, "Guard Error", th->err, LUI_FONT_SM);
    } else {
        const char *st_word = isp.active_patches ? "ON" : "OFF";
        uint8_t st_col = isp.active_patches ? th->ok : th->fg_dim;
        int sw = kern_disp_ui_measure(st_word, LUI_FONT_SM);
        kern_disp_ui_text_right(696, 16, st_word, st_col, LUI_FONT_SM);
        char cnt_s[24];
        snprintf(cnt_s, sizeof(cnt_s), "%u / %u",
                 (unsigned)isp.active_patches, (unsigned)kern_patches_count());
        kern_disp_ui_text_right(696 - sw - 10, 16, cnt_s, th->fg, LUI_FONT_SM);
    }

    /* Strictly Monochrome Underlined Category Tabs (y=49..92) */
    static const char *const k_grp_short[LPATCH_GRP_COUNT] = { "ALL", "NR", "SHARP", "MODES", "EXP" };
    uint8_t vis_grps = s->show_experimental ? LPATCH_GRP_COUNT : (LPATCH_GRP_COUNT - 1U);
    kern_disp_fill_rect(0, 92, 720, 1, th->border);
    int tx = 24;
    for (uint8_t g = 0; g < vis_grps; g++) {
        bool act = (g == g_group);
        int tw = kern_disp_ui_measure(k_grp_short[g], LUI_FONT_SM);
        kern_disp_ui_text(tx, 63, k_grp_short[g], act ? LCOL_WHITE : th->fg_dim, LUI_FONT_SM);
        if (act) {
            kern_disp_fill_rect(tx - 4, 89, tw + 8, 3, LCOL_WHITE);
        }
        tx += tw + 30;
    }

    static const char *const k_mp_names[5] = {
        "Stock",
        "3DNR Off",
        "All Off",
        "Max Smooth",
        "Custom",
    };

    /* Spacious Scrollable Patch List (5 rows, y=104..384, 56px pitch, zero box clutter) */
    for (int v = 0; v < PATCH_VIS_ROWS; v++) {
        int i = g_scroll + v;
        if (i >= g_row_count) break;
        const patch_row_t *r = &g_rows[i];
        int y = 104 + v * 56;
        int row_h = 48;
        bool sel = (i == g_sel);
        uint8_t rfg = sel ? th->sel_fg : th->fg;
        uint8_t vfg = sel ? th->sel_fg : th->fg;

        const kmode_t *mode = NULL;
        char label[40];
        char val[28];
        bool val_is_active = false;
        label[0] = '\0';
        val[0] = '\0';

        switch (r->kind) {
            case RK_MASTER_PRESET: {
                int mp = detect_master_preset();
                snprintf(label, sizeof(label), "Master Preset");
                snprintf(val, sizeof(val), "%s", k_mp_names[mp]);
                vfg = (mp == MPRESET_STOCK) ? th->fg_dim : (sel ? LCOL_WHITE : th->fg);
                break;
            }
            case RK_PATCH: {
                const lantern_patch_t *p = kern_patches_get(r->patch_idx);
                if (p) {
                    if (p->flags & LPATCH_FLAG_MODE) {
                        for (uint32_t j = 0; j < kern_modes_count(); ++j) {
                            const kmode_t *m = kern_modes_get(j);
                            if (!strcmp(p->id, m->id)) { mode = m; break; }
                        }
                    }
                    snprintf(label, sizeof(label), "%.34s", p->name);
                    snprintf(val, sizeof(val), "%.22s", p->choices[p->cur_choice].label);
                    val_is_active = (p->cur_choice != 0U);
                    if (val_is_active) {
                        vfg = th->ok;
                    } else {
                        vfg = sel ? th->fg : th->fg_dim;
                    }
                }
                break;
            }
            case RK_EMPTY_HINT:
                snprintf(label, sizeof(label), "Nothing here yet");
                snprintf(val, sizeof(val), "-");
                vfg = th->fg_dim;
                break;
            case RK_TDNR_SCOPE:
                snprintf(label, sizeof(label), "3DNR Scope");
                snprintf(val, sizeof(val), "%s", s->tdnr_all_floor ? "NR -5..+2" : "NR -5 Only");
                break;
            case RK_BADGE:
                snprintf(label, sizeof(label), "3K 48p Row Badge (test)");
                snprintf(val, sizeof(val), "%s", kern_badge_on() ? "3K" : "Off");
                if (kern_badge_on()) vfg = th->warn;
                break;
            case RK_TEXT_MAP:
                snprintf(label, sizeof(label), "Menu Text Map (test)");
                snprintf(val, sizeof(val), "%s", kern_textmap_on() ? "Tags shown" : "Off");
                if (kern_textmap_on()) vfg = th->warn;
                break;
            case RK_KEEP_ON_EXIT:
                snprintf(label, sizeof(label), "On Exit OS");
                snprintf(val, sizeof(val), "%s", s->tdnr_keep_on_exit ? "Keep Active" : "Restore Stock");
                if (s->tdnr_keep_on_exit) vfg = th->ok;
                break;
            case RK_EXIT_TO_REC:
                snprintf(label, sizeof(label), "Keep & Exit to Stock OS");
                snprintf(val, sizeof(val), "SET");
                vfg = th->ok;
                break;
            case RK_SAVE_SD:
                snprintf(label, sizeof(label), "Save Patches to SD");
                snprintf(val, sizeof(val), "SET");
                vfg = th->ok;
                break;
            case RK_RESTORE_ALL:
                snprintf(label, sizeof(label), "Restore All Stock");
                snprintf(val, sizeof(val), "SET");
                vfg = th->fg_dim;
                break;
            default:
                break;
        }

        if (sel) {
            kern_disp_fill_rect(20, y, 676, row_h, th->sel_bg);
            kern_disp_draw_rect(20, y, 676, row_h, th->sel_border);
            kern_disp_ui_icon(32, y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
        }

        int ty = y + (row_h - row_fh) / 2;
        int vy = y + (row_h - 19) / 2;
        kern_disp_ui_text(52, ty, label, rfg, row_font);

        if (mode) {
            /* Clean monochrome metadata + status (no colored pill badges!) */
            char meta_s[32];
            snprintf(meta_s, sizeof(meta_s), "%s  %s", mode->raster, mode->fps);
            int vw = kern_disp_ui_measure(val, LUI_FONT_SM);
            kern_disp_ui_text_right(680, vy, val, vfg, LUI_FONT_SM);
            kern_disp_ui_text_right(680 - vw - 16, vy, meta_s, th->fg_dim, LUI_FONT_SM);
        } else {
            kern_disp_ui_text_right(680, vy, val, vfg, LUI_FONT_SM);
        }
    }

    /* Subtle 2px Monochrome Scrollbar */
    if (g_row_count > PATCH_VIS_ROWS) {
        int sb_y = 104, sb_h = PATCH_VIS_ROWS * 56 - 8;
        kern_disp_fill_rect(706, sb_y, 2, sb_h, th->border);
        int th_h = (sb_h * PATCH_VIS_ROWS) / g_row_count;
        if (th_h < 22) th_h = 22;
        int max_scr = g_row_count - PATCH_VIS_ROWS;
        int th_y = sb_y + (max_scr > 0 ? ((sb_h - th_h) * g_scroll) / max_scr : 0);
        kern_disp_fill_rect(705, th_y, 4, th_h, LCOL_LTGRAY);
    }

    /* Subtle Sub-Bar (y=396..424) */
    {
        uint8_t bcol = (g_banner_col == LCOL_RED) ? th->err : th->fg_dim;
        if (g_banner[0]) {
            kern_disp_ui_text(24, 404, g_banner, bcol, LUI_FONT_SM);
        } else {
            char sub[48];
            snprintf(sub, sizeof(sub), "Tab: %s (%d items)", k_grp_short[g_group], g_row_count);
            kern_disp_ui_text(24, 404, sub, th->fg_dim, LUI_FONT_SM);
        }
    }

    /* Minimal Monochrome Footer (y=432..480) */
    kern_disp_fill_rect(0, 432, 720, 48, th->header_bg);
    kern_disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 448;
        kern_disp_ui_icon(x, ty + 5, LUI_ICON_UP, th->fg); x += 11;
        kern_disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("/", LUI_FONT_SM) + 2;
        kern_disp_ui_icon(x, ty + 5, LUI_ICON_DOWN, th->fg); x += 15;
        kern_disp_ui_text(x, ty, "Select", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("Select", LUI_FONT_SM) + 22;

        kern_disp_ui_icon(x, ty + 3, LUI_ICON_LEFT, th->fg); x += 8;
        kern_disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("/", LUI_FONT_SM) + 2;
        kern_disp_ui_icon(x, ty + 3, LUI_ICON_RIGHT, th->fg); x += 12;
        kern_disp_ui_text(x, ty, "Change", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("Change", LUI_FONT_SM) + 22;

        kern_disp_ui_text(x, ty, "DISP", th->fg, LUI_FONT_SM); x += kern_disp_ui_measure("DISP", LUI_FONT_SM) + 7;
        kern_disp_ui_text(x, ty, "Tab", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("Tab", LUI_FONT_SM) + 22;

        kern_disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += kern_disp_ui_measure("Q", LUI_FONT_SM) + 7;
        kern_disp_ui_text(x, ty, "Home", th->fg_dim, LUI_FONT_SM);
    }
    kern_disp_commit();
}

static void adjust_selected_row(int dir)
{
    if (g_sel < 0 || g_sel >= g_row_count) return;
    const patch_row_t *r = &g_rows[g_sel];

    switch (r->kind) {
        case RK_MASTER_PRESET: {
            if (!kern_patches_preconditions_ok()) {
                update_banner_for_selection();
                break;
            }
            int cur = detect_master_preset();
            if (cur == MPRESET_CUSTOM) cur = 0;
            int nxt = (cur + dir + 3) % 3;
            uint32_t problems0 = kern_patches_problem_count();
            apply_master_preset(nxt);
            uint32_t problems = kern_patches_problem_count() - problems0;
            if (problems != 0U) {
                /* Say which one failed instead of showing a preset that is only half on. */
                snprintf(g_banner, sizeof(g_banner), "%u failed. Last: %s", (unsigned)problems,
                         kern_patches_last_note());
                g_banner_col = LCOL_RED;
                break;
            }
            snprintf(g_banner, sizeof(g_banner),
                     nxt == MPRESET_DISABLE_ALL ? "ALL OFF: every volatile NR, softening and sharpening stage"
                   : nxt == MPRESET_CLEAN_3DNR  ? "3DNR OFF: 100%% live frame via IM_3DNR_Set_Alpha (0 EEPROM)"
                                                : "STOCK: All camera patches restored to Panasonic stock");
            g_banner_col = (nxt == MPRESET_STOCK) ? LCOL_GREEN : LCOL_YELLOW;
            break;
        }
        case RK_PATCH: {
            const lantern_patch_t *p = kern_patches_get(r->patch_idx);
            if (!p || p->choice_count < 2U) break;
            uint8_t nxt = (uint8_t)(((int)p->cur_choice + dir + (int)p->choice_count) % (int)p->choice_count);
            uint32_t problems0 = kern_patches_problem_count();
            static uint8_t was[LANTERN_MAX_PATCHES];
            for (uint32_t i = 0; i < kern_patches_count() && i < LANTERN_MAX_PATCHES; i++) was[i] = kern_patches_get(i)->cur_choice;
            int rc = kern_patches_set_choice(r->patch_idx, nxt);
            const lantern_patch_t *off = NULL;  /* a mode or patch this one switched off */
            for (uint32_t i = 0; i < kern_patches_count() && i < LANTERN_MAX_PATCHES && !off; i++)
                if (i != r->patch_idx && was[i] != 0U && kern_patches_get(i)->cur_choice == 0U) off = kern_patches_get(i);
            if (rc == 0 && kern_patches_problem_count() != problems0) {
                /* Partly applied: show which address and that the log has the rest. */
                lantern_settings_t s = *kern_get_settings();
                sync_settings_from_patches(&s);
                kern_apply_settings(&s);
                snprintf(g_banner, sizeof(g_banner), "%s", kern_patches_last_note());
                g_banner_col = LCOL_RED;
            } else if (rc == 0) {
                lantern_settings_t s = *kern_get_settings();
                sync_settings_from_patches(&s);
                kern_apply_settings(&s);
                if (off)
                    snprintf(g_banner, sizeof(g_banner), "%s ON, %s OFF: can't be on together", p->name, off->name);
                else if (p->flags & LPATCH_FLAG_MODE)
                    snprintf(g_banner, sizeof(g_banner), "%s %s: switch Rec File Format once to see it",
                             p->name, p->choices[nxt].label);
                else
                    snprintf(g_banner, sizeof(g_banner), "%s -> %s", p->name, p->choices[nxt].label);
                g_banner_col = (nxt == 0U) ? LCOL_GREEN : LCOL_YELLOW;
            } else {
                /* rc -2: camera check failed, -3: stock words not found, modes: tables differ */
                snprintf(g_banner, sizeof(g_banner), "%s", kern_patches_last_note());
                g_banner_col = LCOL_RED;
            }
            break;
        }
        case RK_EMPTY_HINT:
            snprintf(g_banner, sizeof(g_banner), "Nothing in this tab yet");
            g_banner_col = LCOL_YELLOW;
            break;
        case RK_TDNR_SCOPE: {
            lantern_settings_t s = *kern_get_settings();
            sync_settings_from_patches(&s);
            s.tdnr_all_floor ^= 1U;
            kern_apply_settings(&s);
            snprintf(g_banner, sizeof(g_banner), "3DNR scope -> %s",
                     s.tdnr_all_floor ? "NR -5..+2 (all floor slots)" : "NR -5 only (slot 0)");
            g_banner_col = LCOL_CYAN;
            break;
        }
        case RK_BADGE: {
            bool on = !kern_badge_on();
            int rc = kern_badge_set(on);
            snprintf(g_banner, sizeof(g_banner), "%s",
                     rc == -1 ? "Enable 3K Open Gate 48p first" :
                     rc == -2 ? "Check FW and open Rec Quality first" :
                     rc ? "Badge differs from FW 3.7. Left untouched" :
                     on ? "3K badge test on. Reopen Rec Quality" : "Stock badge restored");
            g_banner_col = rc ? LCOL_RED : LCOL_GREEN;
            g_dirty = true;
            break;
        }
        case RK_TEXT_MAP: {
            bool on = !kern_textmap_on();
            uint32_t n = kern_textmap_set(on);
            snprintf(g_banner, sizeof(g_banner), on ? "%u camera labels tagged: open the camera view"
                                                    : "%u camera labels given back", (unsigned)n);
            g_banner_col = on ? LCOL_YELLOW : LCOL_GREEN;
            g_dirty = true;
            break;
        }
        case RK_KEEP_ON_EXIT: {
            lantern_settings_t s = *kern_get_settings();
            sync_settings_from_patches(&s);
            s.tdnr_keep_on_exit ^= 1U;
            kern_apply_settings(&s);
            snprintf(g_banner, sizeof(g_banner), "When exiting OS -> %s",
                     s.tdnr_keep_on_exit ? "KEEP PATCHES ACTIVE" : "RESTORE STOCK");
            g_banner_col = LCOL_CYAN;
            break;
        }
        case RK_EXIT_TO_REC: {
            /* Keep SW/DRAM patches active, save config, and cleanly unload Lightbulb OS
             * with ALL hooks removed (zero boot-hook persistence) for safe video recording! */
            lantern_settings_t s = *kern_get_settings();
            sync_settings_from_patches(&s);
            kern_apply_settings(&s);
            int rc = kern_settings_save_sd();
            if (rc != 0) {
                snprintf(g_banner, sizeof(g_banner), "Save failed (rc=%d), still in Lightbulb", rc);
                g_banner_col = LCOL_RED;
                break;
            }
            kern_request_rec_exit();
            g_status = MOD_IDLE;
            return;
        }
        case RK_SAVE_SD: {
            int rc = kern_settings_save_sd();
            if (rc == 0) {
                remember_saved_state();
                snprintf(g_banner, sizeof(g_banner), "Saved all %u patches to %s",
                         (unsigned)kern_patches_count(), LANTERN_CFG_SD_PATH);
                g_banner_col = LCOL_GREEN;
            } else {
                snprintf(g_banner, sizeof(g_banner), "Save failed (rc=%d)", rc);
                g_banner_col = LCOL_RED;
            }
            break;
        }
        case RK_RESTORE_ALL: {
            kern_isp_restore_all_stock();
            if (kern_textmap_on()) (void)kern_textmap_set(false);
            snprintf(g_banner, sizeof(g_banner), "All camera patches restored to Panasonic stock");
            g_banner_col = LCOL_GREEN;
            break;
        }
        default:
            break;
    }

    refresh_summary();
    g_dirty = true;
}

static void remember_saved_state(void)
{
    for (uint32_t i = 0; i < kern_patches_count() && i < LANTERN_MAX_PATCHES; i++)
        g_saved_choice[i] = kern_patches_get(i)->cur_choice;
    g_saved_settings = *kern_get_settings();
    sync_settings_from_patches(&g_saved_settings);
}

static bool changed_since_saved(void)
{
    for (uint32_t i = 0; i < kern_patches_count() && i < LANTERN_MAX_PATCHES; i++)
        if (g_saved_choice[i] != kern_patches_get(i)->cur_choice) return true;
    lantern_settings_t now = *kern_get_settings();
    sync_settings_from_patches(&now);
    return memcmp(&now, &g_saved_settings, sizeof(now)) != 0;
}

static bool save_if_changed(void)
{
    if (!changed_since_saved()) return true;
    lantern_settings_t s = *kern_get_settings();
    sync_settings_from_patches(&s);
    kern_apply_settings(&s);
    int rc = kern_settings_save_sd();
    lantern_log_printf("PATCHES: save changed choices on exit (rc=%d)\n", rc);
    if (rc == 0) remember_saved_state();
    else {
        snprintf(g_banner, sizeof(g_banner), "Save failed (rc=%d). Press Q to retry.", rc);
        g_banner_col = LCOL_RED;
        g_dirty = true;
    }
    return rc == 0;
}

static int patches_start(const lantern_svc_table_t *svc)
{
    g_svc    = svc;
    g_status = MOD_RUNNING;
    g_group  = LPATCH_GRP_ALL;
    g_sel    = 0;
    g_scroll = 0;
    rebuild_rows();
    remember_saved_state();
    update_banner_for_selection();
    refresh_summary();
    render_patches();
    g_dirty  = false;
    return 0;
}

static bool patches_tick(void)
{
    lantern_input_ev_t ev;
    while (kern_input_pop(&ev)) {
        if (!ev.pressed) continue;
        switch (ev.btn) {
            case LBTN_UP:
                if (g_row_count > 0)
                    g_sel = (g_sel + g_row_count - 1) % g_row_count;
                update_banner_for_selection();
                g_dirty = true;
                break;
            case LBTN_DOWN:
                if (g_row_count > 0)
                    g_sel = (g_sel + 1) % g_row_count;
                update_banner_for_selection();
                g_dirty = true;
                break;
            case LBTN_LEFT:
                adjust_selected_row(-1);
                break;
            case LBTN_RIGHT:
            case LBTN_SET:
                adjust_selected_row(+1);
                break;
            case LBTN_DISP: {
                const lantern_settings_t *s = kern_get_settings();
                uint8_t max_g = (s && s->show_experimental) ? LPATCH_GRP_COUNT : (LPATCH_GRP_COUNT - 1U);
                g_group = (uint8_t)((g_group + 1U) % max_g);
                g_sel = 0;
                g_scroll = 0;
                rebuild_rows();
                snprintf(g_banner, sizeof(g_banner), "Tab: %s (%d items)",
                         kern_patches_group_label(g_group), g_row_count);
                g_banner_col = LCOL_CYAN;
                g_dirty = true;
                break;
            }
            case LBTN_Q:
                if (!save_if_changed()) break;
                g_status = MOD_IDLE;
                return false;
            default:
                break;
        }
    }
    if (g_dirty) {
        render_patches();
        g_dirty = false;
    }
    return true;
}

static int patches_request_stop(void)
{
    /* AF-ON and the Home chord bypass the Q handler. */
    if (g_status == MOD_RUNNING && !save_if_changed())
        home_ui_set_banner("Camera Patches save failed", LCOL_RED);
    g_status = MOD_IDLE;
    return 0;
}

static mod_status_t patches_get_status(void) { return g_status; }

static const char *patches_get_summary(void)
{
    refresh_summary();
    return g_summary;
}

static void patches_release(void) { g_svc = NULL; g_status = MOD_IDLE; }

const lantern_module_t g_mod_patches = {
    .id            = 5U,
    .name          = "Camera Patches",
    .category      = LANTERN_MOD_CAT_CAMERA,
    .min_abi_major = 0U,
    .min_abi_minor = 6U,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_SETTINGS,
    .start         = patches_start,
    .tick          = patches_tick,
    .request_stop  = patches_request_stop,
    .get_status    = patches_get_status,
    .get_summary   = patches_get_summary,
    .release       = patches_release,
};
