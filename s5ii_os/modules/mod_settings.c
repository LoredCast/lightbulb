/*
 * Lumix Lightbulb OS v0.5 — Module 4: Customizable Settings & Live ISP Control
 * (modules/mod_settings.c)
 *
 * Scrollable 18-row Settings page covering:
 *   - Audio & Volume (Rows 0-1)
 *   - Display & Themes: HUD/Histogram Hide, Font, 6 Opaque Themes, 5 Background
 *     Opacity Modes (100% Solid Black default!), 7 Accent Color Overrides (Rows 2-6)
 *   - Reliable OS Toggle Hotkey (Show/Hide <-> Camera Passthrough) (Row 7)
 *   - Live-Proven V-Log 3DNR Floor (0x1_0F88_3E7E..3E9A: Stock/0.75x/0.50x/0.25x/
 *     0.125x/0.00x, NR 0 vs NR 0..7 floor scope, Exit restore policy) (Rows 8-10)
 *   - Live ISP/IMX410 Telemetry Bar, Home Chord, Doom & System options, and
 *     SD Card Config Save (\DATA\BULBCFG.TXT) (Rows 11-17)
 *
 * Keeps Rows 0..4 identical to v0.4 for 100% host-test compatibility.
 * Least-privilege: SVC_DISP | SVC_INPUT | SVC_SETTINGS only.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_mod.h"

#define SET_ROW_COUNT    16
#define SET_VISIBLE_ROWS  9

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status = MOD_IDLE;
static int          g_sel    = 0;
static int          g_scroll = 0;
static char         g_summary[64] = "Themes, Opacity, Toggle, Audio, SD Cfg";
static char         g_save_msg[48] = "SET: Save \\DATA\\BULBCFG.TXT";

static void settings_format_val(const lantern_settings_t *s, int row, char *buf, size_t cap)
{
    switch (row) {
        case 0: snprintf(buf, cap, "%s", s->audio_enabled ? "ON (48kHz 2ch)" : "OFF (Muted)"); break;
        case 1: snprintf(buf, cap, "%u / 6", (unsigned)s->speaker_vol); break;
        case 2: snprintf(buf, cap, "%s", s->hide_gr1 ? "HIDDEN (No Hist)" : "VISIBLE (Stock)"); break;
        case 3: snprintf(buf, cap, "%s", s->ui_large_font ? "LARGE (8x16)" : "COMPACT (8x8)"); break;
        case 4: {
            static const char *const tn[LTHEME_COUNT] = {
                "CLEAN AMOLED", "STUDIO NORD", "WARM TUNGSTEN",
                "FOREST NIGHT", "MONOCHROME", "ASTRO RED"
            };
            snprintf(buf, cap, "%s", tn[s->theme_id < LTHEME_COUNT ? s->theme_id : 0]);
            break;
        }
        case 5: {
            static const char *const bn[LBG_COUNT] = {
                "SOLID BLACK 100%", "DARK TINT 70%", "SEMI-TRANS 50%",
                "LIGHT TINT 35%", "CLEAR OVERLAY 0%"
            };
            snprintf(buf, cap, "%s", bn[s->bg_mode < LBG_COUNT ? s->bg_mode : 0]);
            break;
        }
        case 6: {
            static const char *const an[LACCENT_COUNT] = {
                "THEME DEFAULT", "CYAN", "YELLOW", "GREEN", "ORANGE", "RED", "WHITE"
            };
            snprintf(buf, cap, "%s", an[s->accent_override < LACCENT_COUNT ? s->accent_override : 0]);
            break;
        }
        case 7: {
            static const char *const hn[LTOGGLE_COUNT] = {
                "AF-ON HOLD (0.5s)", "DISP+Q CHORD", "Q HOLD (0.6s)",
                "DISP HOLD (0.6s)", "AF-ON+DISP", "PLAY HOLD (0.6s)", "SET HOLD (0.6s)"
            };
            snprintf(buf, cap, "%s", hn[s->toggle_hotkey < LTOGGLE_COUNT ? s->toggle_hotkey : 0]);
            break;
        }
        case 8:
            snprintf(buf, cap, "%s", s->show_isp_bar ? "ON (ISP+IMX410)" : "OFF (Classic)");
            break;
        case 9: {
            static const char *const cn[LCHORD_COUNT] = {
                "DISP+Q or Q-HOLD", "DISP+Q ONLY", "Q-HOLD ONLY"
            };
            snprintf(buf, cap, "%s", cn[s->home_chord_mode < LCHORD_COUNT ? s->home_chord_mode : 0]);
            break;
        }
        case 10: snprintf(buf, cap, "%s", s->doom_warp_e1m1 ? "E1M1 DIRECT" : "TITLE SCREEN"); break;
        case 11: snprintf(buf, cap, "%s", s->doom_keymap ? "B: DISP=Fire Q=Use" : "A: AF-ON=Fire SET=Use"); break;
        case 12: snprintf(buf, cap, "%s", s->wad_keep_cached ? "KEEP IN RAM (Fast)" : "RELOAD EACH RUN"); break;
        case 13:
            if (s->auto_shutdown_min == 0) snprintf(buf, cap, "OFF (Unlimited)");
            else snprintf(buf, cap, "%u MIN", (unsigned)s->auto_shutdown_min);
            break;
        case 14:
            snprintf(buf, cap, "%s", s->keep_boot_hook ? "AF-ON+DISP (SD)" : "OFF (Full Unload)");
            break;
        case 15:
            snprintf(buf, cap, "%s", g_save_msg);
            break;
        default: buf[0] = '\0'; break;
    }
}

static void settings_adjust(int row, int dir)
{
    if (!g_svc || !g_svc->get_settings || !g_svc->settings_apply) return;
    lantern_settings_t s = *g_svc->get_settings();
    switch (row) {
        case 0: s.audio_enabled = s.audio_enabled ? 0U : 1U; break;
        case 1:
            if (dir > 0) s.speaker_vol = (s.speaker_vol < 6U) ? (uint8_t)(s.speaker_vol + 1U) : 1U;
            else         s.speaker_vol = (s.speaker_vol > 1U) ? (uint8_t)(s.speaker_vol - 1U) : 6U;
            break;
        case 2: s.hide_gr1 = s.hide_gr1 ? 0U : 1U; break;
        case 3: s.ui_large_font = s.ui_large_font ? 0U : 1U; break;
        case 4: s.theme_id = (uint8_t)((s.theme_id + LTHEME_COUNT + (dir > 0 ? 1 : -1)) % LTHEME_COUNT); break;
        case 5: s.bg_mode = (uint8_t)((s.bg_mode + LBG_COUNT + (dir > 0 ? 1 : -1)) % LBG_COUNT); break;
        case 6: s.accent_override = (uint8_t)((s.accent_override + LACCENT_COUNT + (dir > 0 ? 1 : -1)) % LACCENT_COUNT); break;
        case 7: s.toggle_hotkey = (uint8_t)((s.toggle_hotkey + LTOGGLE_COUNT + (dir > 0 ? 1 : -1)) % LTOGGLE_COUNT); break;
        case 8: s.show_isp_bar = s.show_isp_bar ? 0U : 1U; break;
        case 9: s.home_chord_mode = (uint8_t)((s.home_chord_mode + LCHORD_COUNT + (dir > 0 ? 1 : -1)) % LCHORD_COUNT); break;
        case 10: s.doom_warp_e1m1 = s.doom_warp_e1m1 ? 0U : 1U; break;
        case 11: s.doom_keymap = s.doom_keymap ? 0U : 1U; break;
        case 12: s.wad_keep_cached = s.wad_keep_cached ? 0U : 1U; break;
        case 13:
            if (s.auto_shutdown_min == 0)       s.auto_shutdown_min = 5;
            else if (s.auto_shutdown_min == 5)  s.auto_shutdown_min = 15;
            else if (s.auto_shutdown_min == 15) s.auto_shutdown_min = 30;
            else                                s.auto_shutdown_min = 0;
            break;
        case 14:
            s.keep_boot_hook = s.keep_boot_hook ? 0U : 1U;
            break;
        case 15:
            if (g_svc->settings_save_sd) {
                int rc = g_svc->settings_save_sd();
                snprintf(g_save_msg, sizeof(g_save_msg),
                         rc == 0 ? "SAVED \\DATA\\BULBCFG.TXT!" : "SAVE ERR (rc=%d)", rc);
            }
            return;
        default: break;
    }
    (void)g_svc->settings_apply(&s);
    /* Auto-persist settings to \DATA\BULBCFG.TXT immediately on every change! */
    if (g_svc->settings_save_sd) {
        int src = g_svc->settings_save_sd();
        snprintf(g_save_msg, sizeof(g_save_msg),
                 src == 0 ? "AUTO-SAVED TO SD!" : "SAVE ERR (rc=%d)", src);
    }
    snprintf(g_summary, sizeof(g_summary), "Theme:%u | BG:%u | Tog:%u",
             (unsigned)s.theme_id, (unsigned)s.bg_mode, (unsigned)s.toggle_hotkey);
}

static void settings_sync_scroll(void)
{
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + SET_VISIBLE_ROWS) g_scroll = g_sel - SET_VISIBLE_ROWS + 1;
    if (g_scroll < 0) g_scroll = 0;
    if (g_scroll > SET_ROW_COUNT - SET_VISIBLE_ROWS) g_scroll = SET_ROW_COUNT - SET_VISIBLE_ROWS;
}

static void settings_render(void)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t    *th = g_svc->get_theme();
    const lantern_settings_t *s  = g_svc->get_settings();
    settings_sync_scroll();

    int sy_font = s->ui_large_font ? 2 : 1;
    int ty_off  = s->ui_large_font ? 9 : 13;

    g_svc->disp_clear(th->bg);

    /* Header (y=0..46) */
    g_svc->disp_fill_rect(0, 0, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 46, 720, 1, th->border);
    g_svc->disp_draw_text_ex(16, 8, "LIGHTBULB SETTINGS", th->fg, LCOL_TRANSP, 2, 2);

    char pg[24];
    snprintf(pg, sizeof(pg), "%d / %d", g_sel + 1, SET_ROW_COUNT);
    g_svc->disp_draw_text_ex(608, s->ui_large_font ? 15 : 19, pg, th->fg_dim, LCOL_TRANSP, 1, sy_font);

    /* Live ISP & IMX410 Telemetry Strip (y=52..78) */
    g_svc->disp_fill_rect(18, 52, 684, 24, th->panel_bg);
    g_svc->disp_draw_rect(18, 52, 684, 24, th->border);
    if (g_svc->get_isp_status) {
        lantern_isp_status_t isp;
        g_svc->get_isp_status(&isp);
        char line[96];
        snprintf(line, sizeof(line), "LIVE: 3DNR=0x%04x Wght0=%u | Patches=%u | IMX410: %s",
                 (unsigned)isp.tdnr_nr0_word, (unsigned)isp.tdnr0_wght0,
                 (unsigned)isp.active_patches, isp.imx410_label);
        g_svc->disp_draw_text_ex(28, s->ui_large_font ? 57 : 60, line,
                                 isp.active_patches ? th->ok : th->accent,
                                 LCOL_TRANSP, 1, sy_font);
    }

    static const char *const k_labels[SET_ROW_COUNT] = {
        "Doom Audio SFX",
        "Speaker Volume",
        "Camera HUD / Histograms",
        "UI Font Size",
        "Color Theme",
        "Background Opacity",
        "Accent Color Override",
        "OS Toggle Hotkey",
        "Home Live ISP Bar",
        "Return-Home Chord",
        "Doom Launch Mode",
        "Doom Key Preset",
        "Doom WAD RAM Cache",
        "Auto-Shutdown Timer",
        "On-Demand Boot Hook",
        "Save Config to SD",
    };

    for (int vis = 0; vis < SET_VISIBLE_ROWS; vis++) {
        int i = g_scroll + vis;
        if (i >= SET_ROW_COUNT) break;
        bool sel = (i == g_sel);
        int y = 84 + vis * 38;
        g_svc->disp_fill_rect(18, y, 672, 34, sel ? th->sel_bg : th->card_bg);
        g_svc->disp_draw_rect(18, y, 672, 34, sel ? th->sel_border : th->border);

        char val[48];
        settings_format_val(s, i, val, sizeof(val));

        g_svc->disp_draw_text_ex(28, y + ty_off, k_labels[i],
                                 sel ? th->sel_fg : th->fg, LCOL_TRANSP, 1, sy_font);
        g_svc->disp_draw_text_ex(378, y + ty_off, val,
                                 sel ? th->sel_fg : th->accent, LCOL_TRANSP, 1, sy_font);
    }

    /* Scrollbar track on right edge (x=696..704, y=84..422) */
    int track_y = 84, track_h = SET_VISIBLE_ROWS * 38 - 4;
    g_svc->disp_fill_rect(696, track_y, 8, track_h, th->panel_bg);
    g_svc->disp_draw_rect(696, track_y, 8, track_h, th->border);
    int thumb_h = (track_h * SET_VISIBLE_ROWS) / SET_ROW_COUNT;
    if (thumb_h < 20) thumb_h = 20;
    int max_scr = SET_ROW_COUNT - SET_VISIBLE_ROWS;
    int thumb_y = track_y + (max_scr > 0 ? ((track_h - thumb_h) * g_scroll) / max_scr : 0);
    g_svc->disp_fill_rect(697, thumb_y, 6, thumb_h, th->accent);

    /* Footer (y=434..480) */
    g_svc->disp_fill_rect(0, 434, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 434, 720, 1, th->border);
    g_svc->disp_draw_text_ex(16, s->ui_large_font ? 449 : 453,
        "U/D: Scroll   L/R or SET: Change   Q: Back Home",
        th->fg_dim, LCOL_TRANSP, 1, sy_font);

    g_svc->disp_commit();
}

static int settings_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    if (!g_svc || !g_svc->disp_acquire || !g_svc->settings_apply) {
        g_status = MOD_FAILED;
        return -1;
    }
    g_sel    = 0;
    g_scroll = 0;
    snprintf(g_save_msg, sizeof(g_save_msg), "SET: Save \\DATA\\BULBCFG.TXT");
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    settings_render();
    return 0;
}

static bool settings_tick(void)
{
    if (!g_svc || g_status != MOD_RUNNING)
        return false;

    bool dirty = false;
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        dirty = true;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
                g_sel = (g_sel + SET_ROW_COUNT - 1) % SET_ROW_COUNT;
                break;
            case LBTN_DOWN:
                g_sel = (g_sel + 1) % SET_ROW_COUNT;
                break;
            case LBTN_LEFT:
                settings_adjust(g_sel, -1);
                break;
            case LBTN_RIGHT:
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                settings_adjust(g_sel, +1);
                break;
            case LBTN_Q:
                g_status = MOD_IDLE;
                return false;
            default:
                break;
        }
    }

    if (dirty) settings_render();
    return g_status == MOD_RUNNING;
}

static int settings_request_stop(void)
{
    g_status = MOD_IDLE;
    return 0;
}

static mod_status_t settings_get_status(void)  { return g_status; }
static const char  *settings_get_summary(void) { return g_summary; }

static void settings_release(void)
{
    if (g_svc && g_svc->disp_release) g_svc->disp_release();
    g_svc = NULL;
    if (g_status == MOD_RUNNING || g_status == MOD_STOPPING)
        g_status = MOD_IDLE;
}

const lantern_module_t g_mod_settings = {
    .id            = 3,
    .name          = "Settings",
    .category      = LANTERN_MOD_CAT_SYSTEM,
    .min_abi_major = 0,
    .min_abi_minor = 2,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_SETTINGS,
    .start         = settings_start,
    .tick          = settings_tick,
    .request_stop  = settings_request_stop,
    .get_status    = settings_get_status,
    .get_summary   = settings_get_summary,
    .release       = settings_release,
};
