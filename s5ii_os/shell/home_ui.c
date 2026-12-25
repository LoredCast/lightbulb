/*
 * Lumix Lightbulb OS v0.6 — Two-Tab High-Contrast Home Shell UI (shell/home_ui.c)
 *
 * Cleanly separates everyday camera controls from developer/research tools:
 *   - Tab 0 [CAMERA]    (default): Camera Patches, Settings, Doom (100% data-driven)
 *   - Tab 1 [DEV TOOLS]          : Research Workbench, Timing Inspector
 *
 * Left/Right switches tabs; Up/Down moves selection; SET opens selected module.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lb_ssd.h"

#define HOME_TAB_HOME   0U
#define HOME_TAB_TOOLS  1U
#define HOME_TAB_EXTRAS 2U
#define HOME_TAB_COUNT  3U
#define HOME_MAX_TAB_MODS 8U

static uint32_t g_tab             = HOME_TAB_HOME;
static uint32_t g_selected        = 0;
static uint32_t g_last_sec_drawn  = 0xFFFFFFFFU;
static uint32_t g_hb_phase        = 0;
static uint32_t g_last_input_ms   = 0;
static char     g_banner[96];
static uint8_t  g_banner_color    = LCOL_CYAN;
static uint32_t g_banner_until_ms = 0;

static const char *status_name(mod_status_t st)
{
    switch (st) {
        case MOD_IDLE:         return "READY";
        case MOD_STARTING:     return "STARTING";
        case MOD_RUNNING:      return "RUNNING";
        case MOD_STOPPING:     return "STOPPING";
        case MOD_SETTLED:      return "SETTLED";
        case MOD_RECLAIMABLE:  return "RECLAIM";
        case MOD_DEGRADED:     return "DEGRADED";
        case MOD_RESULT_READY: return "RESULT";
        case MOD_FAILED:       return "FAILED";
        default:               return "UNKNOWN";
    }
}

static uint8_t status_color(const lantern_theme_t *th, mod_status_t st)
{
    switch (st) {
        case MOD_RUNNING:      return th->accent;
        case MOD_RESULT_READY: return th->ok;
        case MOD_FAILED:
        case MOD_DEGRADED:     return th->err;
        default:               return th->fg_dim;
    }
}

static const char *cat_label(uint8_t cat)
{
    if (cat == LANTERN_MOD_CAT_CAMERA)   return "CAMERA";
    if (cat == LANTERN_MOD_CAT_RAW)      return "RAW VIDEO";
    if (cat == LANTERN_MOD_CAT_RESEARCH) return "DEV TOOL";
    if (cat == LANTERN_MOD_CAT_GAME)     return "GAME";
    if (cat == LANTERN_MOD_CAT_SYSTEM)   return "SYSTEM";
    return "MODULE";
}

/* Collect registry indices belonging to the active tab:
 *   Tab 0 [HOME]   : Direct RAW Video, Camera Patches, SSD Recording, Settings
 *   Tab 1 [TOOLS]  : Research Workbench, Timing Inspector
 *   Tab 2 [EXTRAS] : Doom */
static uint32_t collect_tab_modules(uint32_t tab, uint32_t *out_idxs, uint32_t cap)
{
    uint32_t nmods = kern_module_count();
    uint32_t cnt   = 0;
    if (tab == HOME_TAB_HOME) {
        static const uint8_t k_order[4] = {
            LANTERN_MOD_CAT_RAW,
            LANTERN_MOD_CAT_CAMERA,
            LANTERN_MOD_CAT_STORAGE,
            LANTERN_MOD_CAT_SYSTEM,
        };
        for (uint32_t p = 0; p < 4U; p++) {
            for (uint32_t i = 0; i < nmods && cnt < cap; i++) {
                const lantern_module_t *m = kern_module_get(i);
                if (m && m->category == k_order[p])
                    out_idxs[cnt++] = i;
            }
        }
    } else if (tab == HOME_TAB_TOOLS) {
        for (uint32_t i = 0; i < nmods && cnt < cap; i++) {
            const lantern_module_t *m = kern_module_get(i);
            if (m && m->category == LANTERN_MOD_CAT_RESEARCH)
                out_idxs[cnt++] = i;
        }
    } else {
        for (uint32_t i = 0; i < nmods && cnt < cap; i++) {
            const lantern_module_t *m = kern_module_get(i);
            if (m && m->category == LANTERN_MOD_CAT_GAME)
                out_idxs[cnt++] = i;
        }
    }
    return cnt;
}

void home_ui_init(void)
{
    g_tab             = HOME_TAB_HOME;
    g_selected        = 0;
    g_last_sec_drawn  = 0xFFFFFFFFU;
    g_hb_phase        = 0;
    g_last_input_ms   = kern_time_ms();
    g_banner[0]       = '\0';
    g_banner_until_ms = 0;
}

bool home_ui_is_idle(void)
{
    uint32_t now = kern_time_ms();
    return (now >= g_last_input_ms) && ((now - g_last_input_ms) >= 3000U);
}

void home_ui_set_banner(const char *msg, uint8_t color)
{
    if (!msg) return;
    strncpy(g_banner, msg, sizeof(g_banner) - 1);
    g_banner[sizeof(g_banner) - 1] = '\0';
    g_banner_color    = color;
    g_banner_until_ms = kern_time_ms() + 8000U;
}

static void draw_home_footer(const lantern_theme_t *th, const lantern_settings_t *cfg)
{
    int fy = 432;
    kern_disp_fill_rect(0, fy, 720, 48, th->header_bg);
    kern_disp_fill_rect(0, fy, 720, 1, th->border);

    int x = 24;
    int ty = 448;
    kern_disp_ui_icon(x, ty + 3, LUI_ICON_LEFT, th->fg); x += 8;
    kern_disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("/", LUI_FONT_SM) + 2;
    kern_disp_ui_icon(x, ty + 3, LUI_ICON_RIGHT, th->fg); x += 12;
    kern_disp_ui_text(x, ty, "Tab", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("Tab", LUI_FONT_SM) + 24;

    kern_disp_ui_icon(x, ty + 5, LUI_ICON_UP, th->fg); x += 11;
    kern_disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("/", LUI_FONT_SM) + 2;
    kern_disp_ui_icon(x, ty + 5, LUI_ICON_DOWN, th->fg); x += 15;
    kern_disp_ui_text(x, ty, "Select", th->fg_dim, LUI_FONT_SM); x += kern_disp_ui_measure("Select", LUI_FONT_SM) + 24;

    kern_disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += kern_disp_ui_measure("SET", LUI_FONT_SM) + 7;
    kern_disp_ui_text(x, ty, "Go", th->fg_dim, LUI_FONT_SM);

    char hide_s[32];
    snprintf(hide_s, sizeof(hide_s), "%s Hide", kern_toggle_hotkey_short_label(cfg->toggle_hotkey));
    kern_disp_ui_text_right(696, ty, hide_s, th->fg_dim, LUI_FONT_SM);
}

void home_ui_render(void)
{
    const lantern_theme_t    *th  = kern_get_theme();
    const lantern_settings_t *cfg = kern_get_settings();
    lantern_health_t h;
    kern_get_health(&h);

    uint32_t tab_mods[HOME_MAX_TAB_MODS];
    uint32_t ntab        = collect_tab_modules(g_tab, tab_mods, HOME_MAX_TAB_MODS);
    uint32_t total_items = ntab + 1U; /* tab modules + Exit to Stock OS */
    if (g_selected >= total_items) g_selected = 0;

    uint8_t row_font = cfg->ui_large_font ? LUI_FONT_LG : LUI_FONT_SM;
    int     row_fh   = cfg->ui_large_font ? 24 : 19;

    kern_disp_clear(th->bg);

    /* --- Minimal Pitch-Black Header (y=0..50) --- */
    kern_disp_fill_rect(0, 0, 720, 50, th->header_bg);
    kern_disp_fill_rect(0, 50, 720, 1, th->border);
    kern_disp_ui_text(24, 13, LANTERN_VERSION_STR, LCOL_WHITE, LUI_FONT_LG);

    uint32_t sec = h.uptime_ms / 1000U;
    uint32_t mm  = (sec / 60U) % 100U;
    uint32_t ss  = sec % 60U;
    uint32_t act_patches = kern_active_patch_count();
    char top_right[32];
    snprintf(top_right, sizeof(top_right), "%02u:%02u   P:%u",
             (unsigned)mm, (unsigned)ss, (unsigned)act_patches);
    kern_disp_ui_text_right(696, 15, top_right, th->fg_dim, LUI_FONT_SM);

    /* --- Strictly Monochrome Underlined Tabs (y=51..96): HOME | TOOLS | EXTRAS --- */
    static const char *const k_tab_lbls[HOME_TAB_COUNT] = {
        "HOME", "TOOLS", "EXTRAS"
    };
    kern_disp_fill_rect(0, 96, 720, 1, th->border);
    int tx = 24;
    for (uint32_t t = 0; t < HOME_TAB_COUNT; t++) {
        bool act = (g_tab == t);
        int tw = kern_disp_ui_measure(k_tab_lbls[t], LUI_FONT_SM);
        kern_disp_ui_text(tx, 64, k_tab_lbls[t], act ? LCOL_WHITE : th->fg_dim, LUI_FONT_SM);
        if (act) {
            kern_disp_fill_rect(tx - 4, 93, tw + 8, 3, th->accent);
        }
        tx += tw + 34;
    }

    /* --- Clean Spacious Menu Rows (y=104..384): zero borders on unselected items --- */
    int row_x = 20;
    int row_w = 680;
    int row_h = ntab >= 5 ? 40 : (ntab >= 4 ? 48 : 54);
    int pitch = ntab >= 5 ? 44 : (ntab >= 4 ? 54 : 62);
    int cur_y = ntab >= 5 ? 104 : 116;

    for (uint32_t v = 0; v < ntab; v++) {
        uint32_t reg_idx = tab_mods[v];
        const lantern_module_t *m = kern_module_get(reg_idx);
        mod_status_t st = kern_module_status(reg_idx);
        bool sel = (g_selected == v);

        if (sel) {
            kern_disp_fill_rect(row_x, cur_y, row_w, row_h, th->sel_bg);
            kern_disp_draw_rect(row_x, cur_y, row_w, row_h, th->sel_border);
            kern_disp_ui_icon(row_x + 14, cur_y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
        }

        int text_y = cur_y + (row_h - row_fh) / 2;
        uint8_t fg = sel ? th->sel_fg : th->fg;
        kern_disp_ui_text(row_x + 34, text_y, m->name, fg, row_font);

        /* Right-aligned concise status (Studio-aligned, tasteful green only for positive states) */
        char st_buf[24];
        uint8_t st_c = th->fg_dim;
        if (st == MOD_FAILED || st == MOD_DEGRADED) {
            snprintf(st_buf, sizeof(st_buf), "%s", status_name(st));
            st_c = th->err;
        } else if (m->category == LANTERN_MOD_CAT_CAMERA) {
            if (act_patches > 0U) {
                snprintf(st_buf, sizeof(st_buf), "%u Active", (unsigned)act_patches);
                st_c = th->ok;
            } else {
                snprintf(st_buf, sizeof(st_buf), "Stock");
                st_c = th->fg_dim;
            }
        } else if (m->category == LANTERN_MOD_CAT_STORAGE) {
            if (m->id == 8U) {
                snprintf(st_buf, sizeof(st_buf), "%s", kern_ssd_rtos_mounted() ? "SSD Ready" : "SD -> SSD");
                st_c = kern_ssd_rtos_mounted() ? th->ok : th->fg_dim;
            } else if (kern_movie_direct_recording()) {
                snprintf(st_buf, sizeof(st_buf), "SSD REC");
                st_c = th->err;
            } else if (kern_movie_direct_active()) {
                snprintf(st_buf, sizeof(st_buf), "DIRECT ARMED");
                st_c = th->ok;
            } else if (kern_movie_mirror_active()) {
                snprintf(st_buf, sizeof(st_buf), "MIRROR ARMED");
                st_c = th->accent;
            } else {
                snprintf(st_buf, sizeof(st_buf), "%s", kern_ssd_rtos_mounted() ? "Mounted" : "USB-C");
                st_c = kern_ssd_rtos_mounted() ? th->ok : th->fg_dim;
            }
        } else if (m->category == LANTERN_MOD_CAT_SYSTEM) {
            snprintf(st_buf, sizeof(st_buf), "22 Items");
            st_c = th->fg_dim;
        } else if (st == MOD_RUNNING) {
            snprintf(st_buf, sizeof(st_buf), "ACTIVE");
            st_c = th->ok;
        } else {
            snprintf(st_buf, sizeof(st_buf), "%s", status_name(st));
            st_c = (st == MOD_IDLE || st == MOD_RESULT_READY) ? th->ok : th->fg_dim;
        }
        kern_disp_ui_text_right(row_x + row_w - 18, cur_y + (row_h - 19) / 2, st_buf, st_c, LUI_FONT_SM);
        cur_y += pitch;
    }

    /* --- Exit to Stock OS (critical action in tasteful red, flat monochrome outline when selected) --- */
    bool shut_sel = (g_selected == ntab);
    int exit_y = cur_y + 6;
    if (exit_y > 356) exit_y = 356;
    if (shut_sel) {
        kern_disp_fill_rect(row_x, exit_y, row_w, row_h, th->sel_bg);
        kern_disp_draw_rect(row_x, exit_y, row_w, row_h, th->sel_border);
    }
    kern_disp_ui_icon(row_x + 34, exit_y + (row_h - 14) / 2, LUI_ICON_EXIT, th->err);
    kern_disp_ui_text(row_x + 56, exit_y + (row_h - row_fh) / 2, "Exit to Stock OS", th->err, row_font);

    /* --- Subtle Sub-Bar (y=402..426): alert banner only if active, else concise ISP status if enabled --- */
    if (g_banner[0] && kern_time_ms() < g_banner_until_ms) {
        kern_disp_ui_text(24, 404, g_banner, g_banner_color, LUI_FONT_SM);
    } else if (cfg->show_isp_bar && g_tab == HOME_TAB_HOME) {
        lantern_isp_status_t isp;
        kern_get_isp_status(&isp);
        if (isp.active_patches > 0U) {
            char info[64];
            snprintf(info, sizeof(info), "ISP: %u active   3DNR: %s",
                     (unsigned)isp.active_patches,
                     (isp.tdnr_alphasel & 1U) ? "Off" : "Stock");
            kern_disp_ui_text(24, 404, info, th->fg_dim, LUI_FONT_SM);
        }
    }

    draw_home_footer(th, cfg);
    kern_disp_commit();
    g_last_sec_drawn = sec;
}

void home_ui_tick(void)
{
    uint32_t tab_mods[HOME_MAX_TAB_MODS];
    uint32_t ntab        = collect_tab_modules(g_tab, tab_mods, HOME_MAX_TAB_MODS);
    uint32_t total_items = ntab + 1U;
    bool dirty = false;

    lantern_input_ev_t ev;
    while (kern_input_pop(&ev)) {
        g_last_input_ms = kern_time_ms();
        if (!ev.pressed) continue;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_LEFT:
                g_tab      = (g_tab + HOME_TAB_COUNT - 1U) % HOME_TAB_COUNT;
                g_selected = 0;
                dirty      = true;
                break;
            case LBTN_RIGHT:
                g_tab      = (g_tab + 1U) % HOME_TAB_COUNT;
                g_selected = 0;
                dirty      = true;
                break;
            case LBTN_UP:
                g_selected = (g_selected + total_items - 1U) % total_items;
                dirty = true;
                break;
            case LBTN_DOWN:
                g_selected = (g_selected + 1U) % total_items;
                dirty = true;
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_selected < ntab) {
                    (void)kern_launch_module(tab_mods[g_selected]);
                    return;
                } else {
                    kern_request_shutdown();
                    return;
                }
            default:
                break;
        }
    }

    uint32_t sec = kern_time_ms() / 1000U;
    if (dirty || sec != g_last_sec_drawn) {
        g_hb_phase++;
        home_ui_render();
    }
}
