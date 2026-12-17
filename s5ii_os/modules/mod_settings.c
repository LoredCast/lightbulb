/*
 * Lumix Lightbulb OS v0.5 — Module 4: Customizable Settings & Live ISP Control
 * (modules/mod_settings.c)
 *
 * Scrollable 19-row Settings page covering:
 *   - Audio & Volume (Rows 0-1)
 *   - Display & Themes: HUD/Histogram Hide, Font, 6 Opaque Themes, 5 Background
 *     Opacity Modes (100% Solid Black default!), 7 Accent Color Overrides (Rows 2-6)
 *   - Reliable OS Toggle Hotkey (Show/Hide <-> Camera Passthrough) (Row 7)
 *   - Live-Proven V-Log 3DNR Floor (0x1_0F88_3E7E..3E9A: Stock/0.75x/0.50x/0.25x/
 *     0.125x/0.00x, NR 0 vs NR 0..7 floor scope, Exit restore policy) (Rows 8-10)
 *   - Live ISP/IMX410 Telemetry Bar, Home Chord, Doom & System options, and
 *     SD Card Config Save (\DATA\BULBCFG.TXT) (Rows 11-17)
 *   - REC Button: learns which button-bank bit the camera's REC button is (SET opens it)
 *   - Stable Display: Lightbulb's picture on display plane 0x15 in its own buffers, so the
 *     firmware's writes to the shared GR0 buffers never reach the screen (kern_disp_plane.c)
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

#define SET_ID_COUNT     22  /* setting ids (switch cases below) */
#define SET_ROW_COUNT    22
#define SET_ID_REC       17
#define SET_ID_STABLE    18
#define SET_ID_LOGC      19
#define SET_ID_LIVEHUD   20
#define SET_ID_HUDLANG   21
#define SET_VISIBLE_ROWS  6

/* Display order: camera behaviour, then looks, then Doom, then system/config. */
static const int k_order[SET_ROW_COUNT] = { 2, 7, 17, 9, 13, 3, 4, 5, 6, 8, 15, 0, 1, 10, 11, 12, 14, SET_ID_HUDLANG, SET_ID_LIVEHUD, SET_ID_LOGC, 18, 16 };

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status = MOD_IDLE;
static int          g_sel    = 0;
static int          g_scroll = 0;
static char         g_summary[64] = "Themes, Opacity, Toggle, Audio, SD Cfg";
static char         g_save_msg[48] = "SET: Save \\DATA\\BULBCFG.TXT";

/* REC button learning page */
static bool         g_learning      = false;
static uint32_t     g_learn_drawn   = 0;
static uint32_t     g_learn_banks[3];
static int          g_learn_found   = 0;      /* kern state: 1 waiting, 2 found */
static uint8_t      g_learn_bank    = 0;
static uint32_t     g_learn_mask    = 0;

/* Only RIGHT requests an explicit session change to the stock menu. */
static bool g_style_open, g_style_valid;
static uint32_t g_style_time;
static lantern_logc_menu_t g_style;
static bool g_style_failed;

static void style_kv(int y, const char *label, const char *val, uint8_t vcol, const lantern_theme_t *th)
{
    g_svc->disp_ui_text(24, y, label, th->fg_dim, LUI_FONT_SM);
    g_svc->disp_ui_text_right(696, y, val, vcol, LUI_FONT_SM);
}

static void style_slots(int y, const char *label, unsigned mask, uint8_t colour, const lantern_theme_t *th)
{
    char val[32];
    size_t n = 0;
    val[0] = '\0';
    if (!mask) {
        snprintf(val, sizeof(val), "None");
    } else {
        for (unsigned i = 0; i < 10; ++i)
            if (mask & (1U << i))
                n += (size_t)snprintf(val + n, sizeof(val) - n, "%s%u", n ? " " : "", i + 1);
    }
    style_kv(y, label, val, colour, th);
}

static void style_refresh(bool force)
{
    uint32_t now = g_svc->time_ms();
    if (!force && now - g_style_time < 1000U) return;
    g_style_time = now;
    lantern_logc_menu_t menu = {0};
    bool valid = g_svc->logc_menu && g_svc->logc_menu(&menu);
    lantern_logc_style_t s = menu.saved;
    if (!force && valid == g_style_valid && !memcmp(&menu, &g_style, sizeof(menu))) return;
    g_style = menu;
    g_style_valid = valid;
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, "LOGC3 LUT  /  PHOTO STYLE", LCOL_WHITE, LUI_FONT_LG);
    g_svc->disp_ui_text_right(696, 15, menu.internal_on ? "ACTIVE" : "READY",
                              menu.internal_on ? th->ok : th->fg_dim, LUI_FONT_SM);
    if (valid) {
        char val[44];
        style_kv(64, "Session LUT", menu.internal_on ? "Sample LUT3 replaced" : "Off",
                 menu.internal_on ? th->ok : th->fg_dim, th);
        if (menu.loaded)
            snprintf(val, sizeof(val), "Slot %u  VLOGC3 100%%", (unsigned)s.selected);
        else if (s.selected)
            snprintf(val, sizeof(val), "My Photo Style %u", (unsigned)s.selected);
        else
            snprintf(val, sizeof(val), "%s", menu.vlog_active ? "V-Log" : "Other");
        style_kv(100, menu.loaded ? "Loaded" : (s.selected ? "Selected" : "Camera Style"),
                 val, menu.loaded ? th->ok : th->fg, th);
        if (menu.internal_on) {
            style_kv(136, "ISP Cache", menu.isp_loaded ? "LogC3 LUT at 100%" : "No match yet",
                     menu.isp_loaded ? th->ok : th->warn, th);
            style_kv(172, "MOV Tags", "Camera defaults", th->fg, th);
            style_kv(208, "Bayer RAW", "Unchanged", th->fg_dim, th);
        } else {
            snprintf(val, sizeof(val), "%u entries", (unsigned)s.imported);
            style_kv(136, "LUT Library", val, s.imported ? th->fg : th->fg_dim, th);
            style_slots(172, "V-Log + LUT Slots", s.matching, s.matching ? th->ok : th->fg_dim, th);
            style_slots(208, "Needs V-Log Base", s.needs_base, s.needs_base ? th->warn : th->fg_dim, th);
        }
    } else {
        g_svc->disp_ui_text(24, 72, "Camera settings unavailable", th->fg, LUI_FONT_LG);
        g_svc->disp_ui_text(24, 110, "Use the camera menu to check the Photo Style slot.", th->fg_dim, LUI_FONT_SM);
    }
    g_svc->disp_fill_rect(24, 248, 672, 1, th->border);
    if (menu.internal_on) {
        g_svc->disp_ui_text(24, 266, "Photo Style > Real Time LUT", LCOL_WHITE, LUI_FONT_LG);
        g_svc->disp_ui_text(24, 304, "V-Log + LogC3 LUT (Sample LUT3) at 100%", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 334, "Deselect the LUT before pressing DISP or exiting.", th->fg_dim, LUI_FONT_SM);
    } else if (!valid || !s.imported) {
        g_svc->disp_ui_text(24, 266, "DISP replaces Sample LUT3 for this session.", LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 298, "For a saved style, import VLOGC3.cube", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 328, "and assign it in My Photo Style with V-Log.", th->fg_dim, LUI_FONT_SM);
    } else if (!s.matching) {
        g_svc->disp_ui_text(24, 266, "In Photo Style, use a spare slot.", LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 298, "Base V-Log, one LUT at 100% strength.", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 328, "Save with the default slot name.", th->fg_dim, LUI_FONT_SM);
    } else if (menu.patched) {
        char label[44];
        snprintf(label, sizeof(label), "Slot %u   LogC3 LUT  (session)", (unsigned)menu.patched);
        g_svc->disp_ui_text(24, 266, label, th->ok, LUI_FONT_LG);
        g_svc->disp_ui_text(24, 304, "Select it in the Photo Style menu.", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 334, "Reopen this page to verify Loaded status.", th->fg_dim, LUI_FONT_SM);
    } else if (!menu.full) {
        g_svc->disp_ui_text(24, 266, "Check LUT strength and import.", th->warn, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 298, "Use one LogC3 LUT with the VLOG tag.", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 328, "Save the slot at 100% strength.", th->fg_dim, LUI_FONT_SM);
    } else if (!menu.eligible || (menu.eligible & (menu.eligible-1))) {
        style_slots(266, "100% Strength Slots", menu.full, th->ok, th);
        g_svc->disp_ui_text(24, 304, "Select a saved slot in Photo Style.", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 334, "Patch requires one default slot name.", th->fg_dim, LUI_FONT_SM);
    } else {
        style_slots(266, "Ready to Label Slot", menu.eligible, th->ok, th);
        g_svc->disp_ui_text(24, 304, "RIGHT shows LogC3 LUT in Photo Style for this session.", th->fg, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 334, "Q returns without changing the slot.", th->fg_dim, LUI_FONT_SM);
    }
    g_svc->disp_ui_text(24, 392, g_style_failed ? "Patch refused (anchor/state). Press SET to recheck." :
                        "Transform: V-Log / V-Gamut -> LogC3 EI800 / AWG3",
                        g_style_failed ? th->warn : th->fg_dim, LUI_FONT_SM);
    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        const char *k1 = menu.patched ? "RIGHT" : "DISP";
        const char *d1 = menu.patched ? "Undo Slot" : "Session LUT";
        g_svc->disp_ui_text(x, ty, k1, th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure(k1, LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, d1, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(d1, LUI_FONT_SM) + 22;
        g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Refresh", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Refresh", LUI_FONT_SM) + 22;
        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Back", th->fg_dim, LUI_FONT_SM);
    }
    g_svc->disp_commit();
}

static void learn_start(void);

static void settings_format_val(const lantern_settings_t *s, int row, char *buf, size_t cap)
{
    switch (row) {
        case 0: snprintf(buf, cap, "%s", s->audio_enabled ? "ON (48kHz)" : "Off"); break;
        case 1: snprintf(buf, cap, "%u / 6", (unsigned)s->speaker_vol); break;
        case 2: snprintf(buf, cap, "%s", s->hide_gr1 ? "Hidden" : "Shown"); break;
        case 3: snprintf(buf, cap, "%s", s->ui_large_font ? "Large" : "Compact"); break;
        case 4: {
            static const char *const tn[LTHEME_COUNT] = {
                "AMOLED", "Nord", "Tungsten",
                "Forest", "Monochrome", "Astro Red"
            };
            snprintf(buf, cap, "%s", tn[s->theme_id < LTHEME_COUNT ? s->theme_id : 0]);
            break;
        }
        case 5: {
            static const char *const bn[LBG_COUNT] = {
                "Solid 100%", "Dark 70%", "Trans 50%",
                "Light 35%", "Clear 0%"
            };
            snprintf(buf, cap, "%s", bn[s->bg_mode < LBG_COUNT ? s->bg_mode : 0]);
            break;
        }
        case 6: {
            static const char *const an[LACCENT_COUNT] = {
                "White (Default)", "Cyan", "Yellow", "Green", "Orange", "Red", "White"
            };
            snprintf(buf, cap, "%s", an[s->accent_override < LACCENT_COUNT ? s->accent_override : 0]);
            break;
        }
        case 7: {
            static const char *const hn[LTOGGLE_COUNT] = {
                "AF-ON Hold", "DISP + Q", "Q Hold",
                "DISP Hold", "AF-ON + DISP", "PLAY Hold", "SET Hold"
            };
            snprintf(buf, cap, "%s", hn[s->toggle_hotkey < LTOGGLE_COUNT ? s->toggle_hotkey : 0]);
            break;
        }
        case 8:
            snprintf(buf, cap, "%s", s->show_isp_bar ? "ON" : "Off");
            break;
        case 9: {
            static const char *const cn[LCHORD_COUNT] = {
                "DISP + Q / Q", "DISP + Q Only", "Q Hold Only"
            };
            snprintf(buf, cap, "%s", cn[s->home_chord_mode < LCHORD_COUNT ? s->home_chord_mode : 0]);
            break;
        }
        case 10: snprintf(buf, cap, "%s", s->doom_warp_e1m1 ? "E1M1 Direct" : "Title"); break;
        case 11: snprintf(buf, cap, "%s", s->doom_keymap ? "B: DISP Fire" : "A: AF-ON Fire"); break;
        case 12: snprintf(buf, cap, "%s", s->wad_keep_cached ? "RAM Cache" : "Reload"); break;
        case 13:
            if (s->auto_shutdown_min == 0) snprintf(buf, cap, "Off");
            else snprintf(buf, cap, "%u min", (unsigned)s->auto_shutdown_min);
            break;
        case 14:
            snprintf(buf, cap, "%s", s->keep_boot_hook ? "ON (RAM)" : "Off");
            break;
        case 15:
            snprintf(buf, cap, "%s", s->show_experimental ? "ON (Unlocked)" : "Off (Hidden)");
            break;
        case 16:
            snprintf(buf, cap, "%s", g_save_msg);
            break;
        case SET_ID_LOGC: {
            lantern_logc_menu_t lm = {0};
            if (g_svc->logc_menu && g_svc->logc_menu(&lm) && lm.internal_on)
                snprintf(buf, cap, "ON (Internal)");
            else
                snprintf(buf, cap, "Check (SET)");
            break;
        }
        case SET_ID_STABLE: {
            lantern_disp_plane_status_t ps;
            memset(&ps, 0, sizeof(ps));
            if (g_svc->disp_plane_status) g_svc->disp_plane_status(&ps);
            if (!s->stable_display && ps.state == LPLANE_ON) snprintf(buf, cap, "ON (Session)");
            else if (!s->stable_display)         snprintf(buf, cap, "Off");
            else if (ps.state == LPLANE_ON)      snprintf(buf, cap, "ON (Plane)");
            else if (ps.state == LPLANE_LOST)    snprintf(buf, cap, "Fallback (%u)", (unsigned)ps.stop_reason);
            else if (ps.state == LPLANE_FAILED)  snprintf(buf, cap, "Failed (%u)", (unsigned)ps.stop_reason);
            else                                 snprintf(buf, cap, "ON");
            break;
        }
        case SET_ID_REC:
            if (s->rec_bank == 0U && s->rec_mask == 0x800U) snprintf(buf, cap, "Learn (SET)");
            else snprintf(buf, cap, "B%u %08X", (unsigned)s->rec_bank, (unsigned)s->rec_mask);
            break;
        case SET_ID_LIVEHUD:
            snprintf(buf, cap, "%s", s->live_hud ? "ON" : "Off");
            break;
        case SET_ID_HUDLANG: {
            static const char *const ln[LHUD_LANG_COUNT] = { "Auto", "English", "Chinese" };
            snprintf(buf, cap, "%s", ln[s->hud_lang < LHUD_LANG_COUNT ? s->hud_lang : 0]);
            break;
        }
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
            s.show_experimental = s.show_experimental ? 0U : 1U;
            break;
        case SET_ID_STABLE: {
            if (!s.stable_display && g_svc->disp_plane_status && g_svc->disp_plane_set) {
                lantern_disp_plane_status_t ps;
                g_svc->disp_plane_status(&ps);
                if (ps.state == LPLANE_ON) {
                    (void)g_svc->disp_plane_set(false);
                    return;
                }
            }
            s.stable_display = s.stable_display ? 0U : 1U;
            break;
        }
        case SET_ID_REC:
            learn_start();
            return;
        case SET_ID_LIVEHUD:
            s.live_hud = s.live_hud ? 0U : 1U;
            break;
        case SET_ID_HUDLANG:
            s.hud_lang = (uint8_t)((s.hud_lang + LHUD_LANG_COUNT + (dir > 0 ? 1 : -1)) % LHUD_LANG_COUNT);
            break;
        case 16:
            if (g_svc->settings_save_sd) {
                int rc = g_svc->settings_save_sd();
                snprintf(g_save_msg, sizeof(g_save_msg),
                         rc == 0 ? "SAVED TO SD!" : "ERR (%d)", rc);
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

static void learn_render(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, "REC BUTTON", LCOL_WHITE, LUI_FONT_LG);
    g_svc->disp_ui_text_right(696, 15, g_learn_found == 2 ? "DETECTED" : "WAITING",
                              g_learn_found == 2 ? th->ok : th->fg_dim, LUI_FONT_SM);

    char line[96];
    if (g_learn_found == 2) {
        g_svc->disp_ui_text(24, 68, "REC Button Detected", th->ok, LUI_FONT_LG);
        snprintf(line, sizeof(line), "Bank %u   Bit 0x%08X", (unsigned)g_learn_bank, (unsigned)g_learn_mask);
        g_svc->disp_ui_text(24, 106, line, LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text(24, 136, "Press SET to save, or LEFT to try again.", th->fg_dim, LUI_FONT_SM);
    } else {
        g_svc->disp_ui_text(24, 68, "Press and release the red REC button", LCOL_WHITE, LUI_FONT_LG);
        g_svc->disp_ui_text(24, 106, "Arrows, SET, PLAY, DISP, Q, joystick and AF-ON are ignored.", th->fg_dim, LUI_FONT_SM);
    }

    g_svc->disp_fill_rect(24, 174, 672, 1, th->border);
    g_svc->disp_ui_text(24, 190, "Live Button Banks", th->fg_dim, LUI_FONT_SM);
    snprintf(line, sizeof(line), "B0 %08X   B1 %08X   B2 %08X",
             (unsigned)g_learn_banks[0], (unsigned)g_learn_banks[1], (unsigned)g_learn_banks[2]);
    g_svc->disp_ui_text(24, 218, line, LCOL_WHITE, LUI_FONT_SM);

    /* Other button-task messages: if REC never shows up in a bank it may arrive as one of these. */
    if (g_svc->input_census) {
        lantern_input_census_t c[6];
        uint32_t n = g_svc->input_census(c, 6U);
        g_svc->disp_ui_text(24, 266, "Other Input Messages (Source / Event / Count)", th->fg_dim, LUI_FONT_SM);
        for (uint32_t i = 0; i < n && i < 6U; i++) {
            snprintf(line, sizeof(line), "%04X  %08X  (%u)",
                     (unsigned)c[i].src, (unsigned)c[i].event_id, (unsigned)c[i].count);
            g_svc->disp_ui_text(24 + (int)(i % 2U) * 340, 296 + (int)(i / 2U) * 28, line,
                                th->fg, LUI_FONT_SM);
        }
    }

    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        if (g_learn_found == 2) {
            g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
            g_svc->disp_ui_text(x, ty, "Use", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Use", LUI_FONT_SM) + 22;
            g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_LEFT, th->fg); x += 12;
            g_svc->disp_ui_text(x, ty, "Retry", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Retry", LUI_FONT_SM) + 22;
        }
        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Cancel", th->fg_dim, LUI_FONT_SM);
    }
    g_svc->disp_commit();
    g_learn_drawn = g_svc->time_ms();
}

static void learn_start(void)
{
    if (!g_svc->input_rec_learn_start) return;
    g_svc->input_rec_learn_start();
    g_learning    = true;
    g_learn_found = 1;
    if (g_svc->input_raw_banks) g_svc->input_raw_banks(g_learn_banks);
    learn_render();
}

static void learn_end(bool use)
{
    if (g_svc->input_rec_learn_stop) g_svc->input_rec_learn_stop();
    if (g_svc->log_msg && g_svc->input_census) {
        lantern_input_census_t c[16];
        uint32_t n = g_svc->input_census(c, 16U);
        g_svc->log_msg("RECLEARN: %s bank=%u mask=%08x, %u other message kinds\n",
                       use ? "saved" : "cancelled", (unsigned)g_learn_bank, (unsigned)g_learn_mask, (unsigned)n);
        for (uint32_t i = 0; i < n && i < 16U; i++)
            g_svc->log_msg("RECLEARN:   src=%04x ev=%08x n=%u\n",
                           (unsigned)c[i].src, (unsigned)c[i].event_id, (unsigned)c[i].count);
    }
    if (use) {
        lantern_settings_t s = *g_svc->get_settings();
        s.rec_bank = g_learn_bank;
        s.rec_mask = g_learn_mask;
        (void)g_svc->settings_apply(&s);
        if (g_svc->settings_save_sd) {
            int rc = g_svc->settings_save_sd();
            snprintf(g_save_msg, sizeof(g_save_msg), rc == 0 ? "AUTO-SAVED TO SD!" : "SAVE ERR (rc=%d)", rc);
        }
    }
    g_learning = false;
}

/* Called every tick while learning; true when the page needs drawing. */
static bool learn_tick(void)
{
    bool dirty = false;
    uint32_t b[3] = { 0, 0, 0 };
    if (g_svc->input_raw_banks) g_svc->input_raw_banks(b);
    if (memcmp(b, g_learn_banks, sizeof(b)) != 0) { memcpy(g_learn_banks, b, sizeof(b)); dirty = true; }
    if (g_learn_found != 2 && g_svc->input_rec_learn_state &&
        g_svc->input_rec_learn_state(&g_learn_bank, &g_learn_mask) == 2) {
        g_learn_found = 2;
        dirty = true;
    }
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        if (ev.btn == LBTN_Q) { learn_end(false); return true; }
        if (g_learn_found == 2 && (ev.btn == LBTN_SET || ev.btn == LBTN_JOY_PRESS)) { learn_end(true); return true; }
        if (g_learn_found == 2 && ev.btn == LBTN_LEFT) { learn_start(); return false; }
    }
    if (g_svc->time_ms() - g_learn_drawn >= 1000U) dirty = true;   /* message counts */
    if (dirty) learn_render();
    return false;
}

static void settings_render(void)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t    *th = g_svc->get_theme();
    const lantern_settings_t *s  = g_svc->get_settings();
    settings_sync_scroll();

    uint8_t row_font = s->ui_large_font ? LUI_FONT_LG : LUI_FONT_SM;
    int     row_fh   = s->ui_large_font ? 24 : 19;

    g_svc->disp_clear(th->bg);

    /* Minimal Pitch-Black Header (y=0..50) */
    g_svc->disp_fill_rect(0, 0, 720, 50, th->header_bg);
    g_svc->disp_fill_rect(0, 50, 720, 1, th->border);
    g_svc->disp_ui_text(24, 13, "SETTINGS", LCOL_WHITE, LUI_FONT_LG);

    char pg[24];
    snprintf(pg, sizeof(pg), "%d / %d", g_sel + 1, SET_ROW_COUNT);
    g_svc->disp_ui_text_right(696, 15, pg, th->fg_dim, LUI_FONT_SM);

    static const char *const k_labels[SET_ID_COUNT] = {
        "Doom Sound",
        "Doom Volume",
        "Camera Overlay",
        "UI Font Size",
        "Color Theme",
        "BG Opacity",
        "Accent Color",
        "Toggle Key",
        "Home ISP Bar",
        "Home Chord",
        "Doom Start",
        "Doom Keys",
        "Doom WAD",
        "Auto Off",
        "Warm Auto-Start",
        "Experimental",
        "Config File",
        "REC Button",
        "Stable Display",
        "LogC3 Style",
        "Live HUD",
        "HUD Language",
    };

    /* 6 Spacious Rows (y=66..414, 58px pitch, zero borders on unselected items) */
    for (int vis = 0; vis < SET_VISIBLE_ROWS; vis++) {
        int i = g_scroll + vis;
        if (i >= SET_ROW_COUNT) break;
        int id = k_order[i];
        bool sel = (i == g_sel);
        int y = 66 + vis * 58;
        int row_h = 50;

        if (sel) {
            g_svc->disp_fill_rect(20, y, 676, row_h, th->sel_bg);
            g_svc->disp_draw_rect(20, y, 676, row_h, th->sel_border);
            g_svc->disp_ui_icon(32, y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
        }

        char val[32];
        settings_format_val(s, id, val, sizeof(val));

        uint8_t lcol = sel ? th->sel_fg : th->fg;
        uint8_t vcol = sel ? th->sel_fg : th->fg;
        if (strncmp(val, "ON", 2) == 0) vcol = th->ok;
        else if (strcmp(val, "Off") == 0 || strcmp(val, "Off (Hidden)") == 0 || strcmp(val, "Off (Safe)") == 0)
            vcol = sel ? th->fg : th->fg_dim;

        g_svc->disp_ui_text(52, y + (row_h - row_fh) / 2, k_labels[id], lcol, row_font);
        g_svc->disp_ui_text_right(680, y + (row_h - 19) / 2, val, vcol, LUI_FONT_SM);
    }

    /* Subtle 2px Monochrome Scrollbar (x=706) */
    int track_y = 66, track_h = SET_VISIBLE_ROWS * 58 - 8;
    g_svc->disp_fill_rect(706, track_y, 2, track_h, th->border);
    int thumb_h = (track_h * SET_VISIBLE_ROWS) / SET_ROW_COUNT;
    if (thumb_h < 24) thumb_h = 24;
    int max_scr = SET_ROW_COUNT - SET_VISIBLE_ROWS;
    int thumb_y = track_y + (max_scr > 0 ? ((track_h - thumb_h) * g_scroll) / max_scr : 0);
    g_svc->disp_fill_rect(705, thumb_y, 4, thumb_h, LCOL_LTGRAY);

    /* Minimal Monochrome Footer (y=432..480) */
    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        g_svc->disp_ui_icon(x, ty + 6, LUI_ICON_UP, th->fg); x += 11;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 6, LUI_ICON_DOWN, th->fg); x += 15;
        g_svc->disp_ui_text(x, ty, "Select", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Select", LUI_FONT_SM) + 20;

        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_LEFT, th->fg); x += 8;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_RIGHT, th->fg); x += 12;
        g_svc->disp_ui_text(x, ty, "Change", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Change", LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Go", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Go", LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Home", th->fg_dim, LUI_FONT_SM);
    }

    g_svc->disp_commit();
}

static int settings_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    if (!g_svc || !g_svc->disp_acquire || !g_svc->settings_apply) {
        g_status = MOD_FAILED;
        return -1;
    }
    g_style_open = false;
    g_sel    = 0;
    g_scroll = 0;
    g_learning = false;
    snprintf(g_save_msg, sizeof(g_save_msg), "SAVED ON EVERY CHANGE");
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    settings_render();
    return 0;
}

static bool settings_tick(void)
{
    if (!g_svc || g_status != MOD_RUNNING)
        return false;

    if (g_style_open) {
        lantern_input_ev_t key;
        bool force = false;
        while (g_svc->input_poll && g_svc->input_poll(&key)) {
            if (!key.pressed) continue;
            if (key.btn == LBTN_Q || key.btn == LBTN_LEFT) {
                g_style_open = false;
                settings_render();
                return true;
            }
            if (key.btn == LBTN_SET || key.btn == LBTN_JOY_PRESS) {
                g_style_failed = false;
                force = true;
            }
            if (key.btn == LBTN_DISP && !g_style.patched && g_svc->logc_internal && !force) {
                g_style_failed = !g_svc->logc_internal(!g_style.internal_on);
                force = true;
            }
            if (key.btn == LBTN_RIGHT && !g_style.internal_on && g_style_valid && g_svc->logc_patch && !force) {
                unsigned mask = g_style.eligible;
                if (g_style.patched || (mask && !(mask & (mask-1)))) {
                    unsigned slot = 0;
                    if (!g_style.patched) while (mask) { ++slot; mask >>= 1; }
                    g_style_failed = !g_svc->logc_patch(slot);
                    force = true;
                }
            }
        }
        style_refresh(force);
        return true;
    }

    if (g_learning) {
        if (learn_tick() && !g_learning) settings_render();
        return g_status == MOD_RUNNING;
    }

    bool dirty = false;
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        if (g_learning) break;   /* the REC page was opened by this press */
        dirty = true;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
                g_sel = (g_sel + SET_ROW_COUNT - 1) % SET_ROW_COUNT;
                break;
            case LBTN_DOWN:
                g_sel = (g_sel + 1) % SET_ROW_COUNT;
                break;
            case LBTN_LEFT:
                if (k_order[g_sel] != SET_ID_REC && k_order[g_sel] != SET_ID_LOGC) settings_adjust(k_order[g_sel], -1);
                break;
            case LBTN_RIGHT:
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (k_order[g_sel] == SET_ID_LOGC) {
                    g_style_failed = false;
                    g_style_open = true;
                    style_refresh(true);
                    return true;
                }
                settings_adjust(k_order[g_sel], +1);
                break;
            case LBTN_Q:
                g_status = MOD_IDLE;
                return false;
            default:
                break;
        }
    }

    if (dirty && !g_learning) settings_render();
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
    if (g_learning && g_svc && g_svc->input_rec_learn_stop) g_svc->input_rec_learn_stop();
    g_learning = false;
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
    .min_abi_minor = 14,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_SETTINGS,
    .start         = settings_start,
    .tick          = settings_tick,
    .request_stop  = settings_request_stop,
    .get_status    = settings_get_status,
    .get_summary   = settings_get_summary,
    .release       = settings_release,
};
