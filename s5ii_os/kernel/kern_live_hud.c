/*
 * Lumix Lightbulb OS — Live HUD shooting overlay (kernel/kern_live_hud.c)
 *
 * Camera Passthrough (Lightbulb hidden) normally hands the LCD back to the stock HUD.  With
 * "Live HUD" enabled, Lightbulb keeps display plane 0x15 and draws its own transparent shooting
 * interface over live view instead:
 *
 *   - The centre of the frame is LCOL_TRANSP (alpha 0), so live view is untouched.  Only the
 *     floating top strip, the reference-style bottom exposure strip, optional guides and the
 *     pull-down control centre draw pixels.
 *   - GR0 (Port-2) and GR1 (OpenVG/stock OSD) stay voted off while the HUD is on, so the stock
 *     bars never show behind the new UI.
 *   - Up opens the control centre.  While it is open, the kernel consumes Up/Down/Left/Right/
 *     SET/Q/DISP from the camera packets (kern_input_set_consume) and handles them here.  All
 *     other buttons (shutter, AF-ON, REC, joystick, ...) still reach the stock camera.
 *
 * Visual direction: dark translucent panels, warm amber accent, white exposure values, thin
 * separators, numbers floating over live view (reference crop: M | ticks 0.0 | f/2.8 | 1/60 |
 * ISO 400 | AWB).
 *
 * Camera readouts: only ISO is currently read from the camera (kern_inst_camera_iso).  The other
 * fields keep a sample layout value until the exposure state readers are mapped; the host test
 * can inject a full state with kern_live_hud_set_state().
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_hud_aa.h"

#define HUD_W        ((int)S5II_PORT2_WIN_W)   /* 720 */
#define HUD_H        ((int)S5II_PORT2_WIN_H)   /* 480 */
#define HUD_MARGIN   22
/* Barlow Semi Condensed metrics (see include/lantern_hud_font.h):
 *   HUD_BIG 40 px -> 44-row box, caps on rows 4..32 (baseline y+32)
 *   HUD_MID 28 px -> 32-row box, caps on rows 3..21
 *   HUD_SM  20 px -> 24-row box, caps on rows 3..17 (baseline y+17) */
#define HUD_BIG_Y      430                     /* caps 434..462, descenders to 470 */
#define HUD_SM_Y       444                     /* baseline 461, aligned with big line */
#define HUD_EV_LABEL_Y 423                     /* amber EV / AUTO tags above the line */
#define HUD_LINE_Y0    430
#define HUD_LINE_Y1    466

#define HUD_PAGE_COUNT 3U

/* Key masks consumed from k19 bank 0 while the HUD owns the key (see kern_input.c). */
#define K0_LEFT   0x00000001U
#define K0_RIGHT  0x00000002U
#define K0_UP     0x00000004U
#define K0_DOWN   0x00000008U
#define K0_SET    0x00000010U
#define K0_DISP   0x00000040U
#define K0_Q      0x00002000U
#define HUD_CONSUME_CLOSED (K0_UP)
#define HUD_CONSUME_OPEN   (K0_LEFT | K0_RIGHT | K0_UP | K0_DOWN | K0_SET | K0_DISP | K0_Q)

static bool     g_active;
static bool     g_open;
static uint8_t  g_page;
static uint8_t  g_sel;
static uint32_t g_last_draw_ms;
static uint32_t g_last_sec_ms;

/* HUD-side toggles (control centre, Quick page) */
static bool     g_grid       = true;
static bool     g_af_frame   = true;
static bool     g_details    = true;

/* Host test / previews can inject a complete state; NULL returns to the camera provider. */
static bool     g_state_override;
static lantern_live_hud_state_t g_override_state;
static int8_t   g_lang_override = -1;   /* -1 auto, 0 English, 1 Chinese (tests) */
static bool     g_lang_zh;

static void hud_provider(lantern_live_hud_state_t *st)
{
    memset(st, 0, sizeof(*st));
    /* Layout defaults: replaced field by field as camera readouts are wired. */
    snprintf(st->mode, sizeof(st->mode), "M");
    snprintf(st->lens, sizeof(st->lens), "f/2.8");
    snprintf(st->shutter, sizeof(st->shutter), "1/60");
    snprintf(st->iso, sizeof(st->iso), "400");
    snprintf(st->wb, sizeof(st->wb), "AWB");
    snprintf(st->focus, sizeof(st->focus), "AF-C");
    snprintf(st->style, sizeof(st->style), "STD");
    snprintf(st->shots, sizeof(st->shots), "3999");
    snprintf(st->remaining, sizeof(st->remaining), "4m43s");
    st->ev_x10      = 0;
    st->iso_auto    = 0U;
    st->battery_pct = 80U;
    st->card_present = 1U;
    st->recording   = 0U;
    st->rec_ms      = 0U;

    /* Real ISO from the camera's RTOS exposure state when available (FW 3.7). */
    uint32_t ci = kern_inst_camera_iso();
    if (ci > 0U) {
        snprintf(st->iso, sizeof(st->iso), "%u", (unsigned)ci);
    }
    /* Real Photo Style name when the UI state has V-Log or a named My Photo Style. */
    char ps[20];
    if (kern_inst_photo_style(ps, sizeof(ps))) {
        snprintf(st->style, sizeof(st->style), "%s", ps);
    }
    st->grid       = g_grid ? 1U : 0U;
    st->safe_frame = g_af_frame ? 1U : 0U;
    st->details    = g_details ? 1U : 0U;
}

void kern_live_hud_get_state(lantern_live_hud_state_t *out)
{
    if (!out) return;
    if (g_state_override) {
        *out = g_override_state;
        out->grid       = g_grid ? 1U : 0U;
        out->safe_frame = g_af_frame ? 1U : 0U;
        out->details    = g_details ? 1U : 0U;
        return;
    }
    hud_provider(out);
}

void kern_live_hud_set_state(const lantern_live_hud_state_t *st)
{
    if (!st) {
        g_state_override = false;
        return;
    }
    g_override_state = *st;
    g_state_override = true;
}

bool     kern_live_hud_active(void)       { return g_active; }
bool     kern_live_hud_control_open(void) { return g_active && g_open; }
uint8_t  kern_live_hud_page(void)         { return g_page; }
uint8_t  kern_live_hud_selection(void)    { return g_sel; }
bool     kern_live_hud_grid_on(void)      { return g_grid; }
bool     kern_live_hud_af_frame_on(void)  { return g_af_frame; }

/* ====================================================================== text helpers */

static const char *L(const char *en, const char *zh)
{
    return g_lang_zh ? zh : en;
}

/* Safe read of the camera UI language ID at 0x1_2117_86F0 (Lumen: 2 = Simplified Chinese). */
static bool hud_camera_is_zh(void)
{
#ifndef LANTERN_HOST_TEST
    const uint64_t va = 0x1211786F0ULL;
    uint64_t par;
    __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    if (par & 1ULL) return false;                      /* translation fault */
    if (((par >> 56) & 0xF0ULL) == 0ULL) return false;  /* device memory */
    return *(const volatile uint32_t *)(uintptr_t)va == 2U;
#else
    return false;
#endif
}

static void hud_refresh_lang(void)
{
    if (g_lang_override >= 0) { g_lang_zh = (g_lang_override == 1); return; }
    const lantern_settings_t *cfg = kern_get_settings();
    if (cfg && cfg->hud_lang == LHUD_LANG_ZH) g_lang_zh = true;
    else if (cfg && cfg->hud_lang == LHUD_LANG_EN) g_lang_zh = false;
    else g_lang_zh = hud_camera_is_zh();
}

void kern_live_hud_set_lang(int lang)
{
    g_lang_override = (lang < 0) ? -1 : (lang ? 1 : 0);
}

/* Current flat background context for anti-aliased HUD glyph coverage (lantern_hud_aa.h). */
static uint8_t g_text_bg = LHUD_BG_SCRIM50;

static void hud_text(int x, int y, const char *s, uint8_t fg, uint8_t font)
{
    kern_disp_hud_text(x, y, s, fg, font, g_text_bg);
}

static void hud_text_shadow(int x, int y, const char *s, uint8_t fg, uint8_t font)
{
    /* Scrims carry the contrast; clean single-pass AA glyphs look sharper than a drop shadow. */
    hud_text(x, y, s, fg, font);
}

static void hud_text_right_shadow(int rx, int y, const char *s, uint8_t fg, uint8_t font)
{
    int w = kern_disp_ui_measure(s, font);
    hud_text_shadow(rx - w, y, s, fg, font);
}

static void hud_text_center(int xc, int y, const char *s, uint8_t fg, uint8_t font)
{
    int w = kern_disp_ui_measure(s, font);
    hud_text(xc - w / 2, y, s, fg, font);
}

static void hud_text_center_shadow(int xc, int y, const char *s, uint8_t fg, uint8_t font)
{
    int w = kern_disp_ui_measure(s, font);
    hud_text_shadow(xc - w / 2, y, s, fg, font);
}

static void hud_text_right(int rx, int y, const char *s, uint8_t fg, uint8_t font)
{
    int w = kern_disp_ui_measure(s, font);
    hud_text(rx - w, y, s, fg, font);
}

static void hud_divider_v(int x, int y0, int y1)
{
    kern_disp_fill_rect(x, y0, 1, y1 - y0, LCOL_BORDER_SOFT);
}

static void hud_format_ev(int16_t ev_x10, char *out, size_t cap)
{
    int v = (int)ev_x10;
    const char *sign = (v > 0) ? "+" : (v < 0) ? "-" : "";
    if (v < 0) v = -v;
    snprintf(out, cap, "%s%d.%d", sign, v / 10, v % 10);
}

/* ====================================================================== guides */

static void hud_draw_grid(void)
{
    /* Subtle 3x3 composition grid, like the reference viewfinder. */
    kern_disp_fill_rect(HUD_W / 3,     0, 1, HUD_H, LCOL_SUBTLE);
    kern_disp_fill_rect(HUD_W * 2 / 3, 0, 1, HUD_H, LCOL_SUBTLE);
    kern_disp_fill_rect(0, HUD_H / 3,     HUD_W, 1, LCOL_SUBTLE);
    kern_disp_fill_rect(0, HUD_H * 2 / 3, HUD_W, 1, LCOL_SUBTLE);
}

static void hud_draw_af_frame(void)
{
    /* Small four-corner AF area mark in the centre (thin, like the reference). */
    const int x0 = 338, y0 = 218, x1 = 382, y1 = 262, len = 11;
    uint8_t c = LCOL_DIM_GRAY;
    kern_disp_fill_rect(x0, y0, len, 1, c);
    kern_disp_fill_rect(x0, y0, 1, len, c);
    kern_disp_fill_rect(x1 - len + 1, y0, len, 1, c);
    kern_disp_fill_rect(x1, y0, 1, len, c);
    kern_disp_fill_rect(x0, y1, len, 1, c);
    kern_disp_fill_rect(x0, y1 - len + 1, 1, len, c);
    kern_disp_fill_rect(x1 - len + 1, y1, len, 1, c);
    kern_disp_fill_rect(x1, y1 - len + 1, 1, len, c);
}

/* ====================================================================== bottom exposure strip */

static void hud_draw_ev_meter(int x, int y_bottom, int16_t ev_x10)
{
    /* 13 ticks, 0.5 EV apart across +/-3 EV (reference ruler). */
    enum { TICKS = 13, STEP = 9, TW = 2 };
    int sel = 6;
    int ev = (int)ev_x10;
    if (ev > 30) ev = 30;
    if (ev < -30) ev = -30;
    sel = 6 + (ev * 2 + (ev >= 0 ? 5 : -5)) / 10;   /* 2 ticks per EV, rounded */
    if (sel < 0) sel = 0;
    if (sel > TICKS - 1) sel = TICKS - 1;

    for (int i = 0; i < TICKS; i++) {
        int tx = x + i * STEP;
        int h = 6;
        if (i == 6) h = 11;
        else if (i == 4 || i == 8) h = 8;
        uint8_t col = LCOL_OFFWHITE;
        if (i == sel) {
            col = LCOL_YELLOW;
            h = 16;
        }
        kern_disp_fill_rect(tx + 1, y_bottom - h, TW, h + 1, LCOL_BLACK);
        kern_disp_fill_rect(tx, y_bottom - h, TW, h, col);
    }

    char ev_s[8];
    hud_format_ev(ev_x10, ev_s, sizeof(ev_s));
    int lx = x + sel * STEP + TW / 2;
    int lw = kern_disp_ui_measure(ev_s, LUI_FONT_HUD_SM);
    if (lx - lw / 2 < x - 8) lx = x - 8 + lw / 2;
    if (lx + lw / 2 > x + (TICKS - 1) * STEP + 12) lx = x + (TICKS - 1) * STEP + 12 - lw / 2;
    hud_text_shadow(lx - lw / 2, HUD_EV_LABEL_Y, ev_s, LCOL_YELLOW, LUI_FONT_HUD_SM);
}

static void hud_draw_bottom_strip(const lantern_live_hud_state_t *st)
{
    const char *mode    = st->mode[0] ? st->mode : "P";
    const char *lens    = st->lens[0] ? st->lens : "--";
    const char *shutter = st->shutter[0] ? st->shutter : "--";
    const char *iso     = st->iso[0] ? st->iso : "---";
    const char *wb      = st->wb[0] ? st->wb : "AWB";

    const char *iso_lbl = st->iso_auto ? L("ISO AUTO", "ISO 自动") : "ISO";
    const int METER_W = 12 * 9 + 2;
    const int ISO_LBL_GAP = 7;
    int w_mode  = kern_disp_ui_measure(mode, LUI_FONT_HUD_BIG);
    int w_lens  = kern_disp_ui_measure(lens, LUI_FONT_HUD_BIG);
    int w_shut  = kern_disp_ui_measure(shutter, LUI_FONT_HUD_BIG);
    int w_iso_l = kern_disp_ui_measure(iso_lbl, LUI_FONT_HUD_SM);
    int w_iso_v = kern_disp_ui_measure(iso, LUI_FONT_HUD_BIG);
    int w_iso   = w_iso_l + ISO_LBL_GAP + w_iso_v;
    int w_wb    = kern_disp_ui_measure(wb, LUI_FONT_HUD_BIG);

    int body = w_mode + 14 + METER_W + w_lens + w_shut + w_iso + w_wb;
    int gaps = (HUD_W - 2 * HUD_MARGIN - body) / 4;
    if (gaps < 16) gaps = 16;
    if (gaps > 64) gaps = 64;
    int total = body + 4 * gaps;
    int x0 = (HUD_W - total) / 2;
    if (x0 < 12) x0 = 12;

    int x = x0;
    /* Mode */
    hud_text_shadow(x, HUD_BIG_Y, mode, LCOL_WHITE, LUI_FONT_HUD_BIG);
    x += w_mode + 14;
    /* EV ruler */
    hud_draw_ev_meter(x, 463, st->ev_x10);
    x += METER_W;
    int div[4];
    /* Aperture */
    x += gaps;
    div[0] = x - gaps / 2;
    hud_text_shadow(x, HUD_BIG_Y, lens, LCOL_WHITE, LUI_FONT_HUD_BIG);
    x += w_lens;
    /* Shutter */
    x += gaps;
    div[1] = x - gaps / 2;
    hud_text_shadow(x, HUD_BIG_Y, shutter, LCOL_WHITE, LUI_FONT_HUD_BIG);
    x += w_shut;
    /* ISO: small label ("ISO" or amber "ISO AUTO" / "ISO 自动"), big value */
    x += gaps;
    div[2] = x - gaps / 2;
    hud_text_shadow(x, HUD_SM_Y, iso_lbl,
                    st->iso_auto ? LCOL_YELLOW : LCOL_OFFWHITE, LUI_FONT_HUD_SM);
    hud_text_shadow(x + w_iso_l + ISO_LBL_GAP, HUD_BIG_Y, iso, LCOL_WHITE, LUI_FONT_HUD_BIG);
    x += w_iso;
    /* White balance */
    x += gaps;
    div[3] = x - gaps / 2;
    hud_text_shadow(x, HUD_BIG_Y, wb, LCOL_WHITE, LUI_FONT_HUD_BIG);

    for (int i = 0; i < 4; i++) hud_divider_v(div[i], HUD_LINE_Y0, HUD_LINE_Y1);
}

/* ====================================================================== top strip */

static void hud_draw_battery(int x, int y, uint8_t pct)
{
    /* 24x13 outline + fill + 3px nub, all simple rects (no icon font needed). */
    uint8_t c = LCOL_OFFWHITE;
    kern_disp_fill_rect(x + 1, y + 1, 26, 14, LCOL_BLACK);          /* shadow */
    kern_disp_draw_rect(x, y, 24, 13, c);
    kern_disp_fill_rect(x + 23, y + 4, 3, 5, c);
    int p = (pct > 100U) ? 100 : (int)pct;
    int fill = (18 * p) / 100;
    if (fill > 0) {
        uint8_t fc = (p <= 15) ? LCOL_RED : (p <= 30) ? LCOL_YELLOW : LCOL_GREEN;
        kern_disp_fill_rect(x + 3, y + 3, fill, 7, fc);
    }
}

static void hud_draw_card_icon(int x, int y, uint8_t col)
{
    /* Simple SD card outline with a notch. */
    kern_disp_fill_rect(x + 1, y + 1, 16, 15, LCOL_BLACK);
    kern_disp_draw_rect(x, y, 15, 14, col);
    kern_disp_fill_rect(x + 3, y + 1, 9, 4, col);   /* contact block */
    kern_disp_fill_rect(x + 3, y + 3, 2, 2, LCOL_BLACK);
    kern_disp_fill_rect(x + 7, y + 3, 2, 2, LCOL_BLACK);
}

static void hud_draw_top_strip(const lantern_live_hud_state_t *st)
{
    char buf[48];

    /* Left: focus mode and remaining stills. */
    const char *focus = st->focus[0] ? st->focus : "AF-C";
    hud_text_shadow(20, 6, focus, LCOL_WHITE, LUI_FONT_HUD_SM);
    snprintf(buf, sizeof(buf), "[F] %s", st->shots[0] ? st->shots : "----");
    hud_text_shadow(20, 26, buf, LCOL_OFFWHITE, LUI_FONT_HUD_SM);

    /* Centre: style name, or REC + elapsed time while recording. */
    if (st->recording) {
        uint32_t sec = st->rec_ms / 1000U;
        bool blink = ((st->rec_ms / 500U) & 1U) == 0U;
        snprintf(buf, sizeof(buf), "REC %02u:%02u", (unsigned)((sec / 60U) % 100U), (unsigned)(sec % 60U));
        int tw = kern_disp_ui_measure(buf, LUI_FONT_HUD_SM);
        int tx = HUD_W / 2 - (tw + 14) / 2;
        kern_disp_fill_rect(tx + 1, 11, 8, 8, LCOL_BLACK);
        kern_disp_fill_rect(tx, 10, 8, 8, blink ? LCOL_RED : LCOL_WINE);
        hud_text_shadow(tx + 14, 6, buf, blink ? LCOL_WHITE : LCOL_OFFWHITE, LUI_FONT_HUD_SM);
    } else {
        hud_text_center_shadow(HUD_W / 2, 6, st->style[0] ? st->style : "STD", LCOL_YELLOW, LUI_FONT_HUD_SM);
    }

    /* Right: battery, then remaining time and card state. */
    if (st->battery_pct <= 100U) {
        snprintf(buf, sizeof(buf), "%u%%", (unsigned)st->battery_pct);
        hud_text_right_shadow(674, 6, buf, LCOL_WHITE, LUI_FONT_HUD_SM);
        hud_draw_battery(684, 9, st->battery_pct);
    }
    if (st->card_present) {
        hud_text_right_shadow(674, 26, st->remaining[0] ? st->remaining : "--", LCOL_OFFWHITE, LUI_FONT_HUD_SM);
        hud_draw_card_icon(686, 29, LCOL_OFFWHITE);
    } else {
        hud_text_right_shadow(706, 26, L("NO CARD", "无卡"), LCOL_RED, LUI_FONT_HUD_SM);
    }
}

/* ====================================================================== control centre */

static void hud_draw_page_dots(int y)
{
    int cx = HUD_W / 2;
    for (uint8_t i = 0; i < HUD_PAGE_COUNT; i++) {
        int x = cx + ((int)i - 1) * 18;
        if (i == g_page) {
            kern_disp_fill_rect(x - 8, y, 16, 4, LCOL_YELLOW);
        } else {
            kern_disp_fill_rect(x - 2, y, 4, 4, LCOL_BORDER_SOFT);
        }
    }
}

static void hud_cc_footer(const char *hint)
{
    uint8_t c = LCOL_DIM_GRAY;
    hud_text(24, 330, hint, c, LUI_FONT_HUD_SM);
}

static void hud_cc_tile(int x, int y, int w, int h, const char *label, const char *value,
                        bool selected, bool on)
{
    uint8_t vcol = on ? LCOL_YELLOW : LCOL_WHITE;
    kern_disp_fill_rect(x, y, w, h, selected ? LCOL_DKGRAY : LCOL_PANEL);
    if (selected) {
        kern_disp_draw_rect(x, y, w, h, LCOL_YELLOW);
        kern_disp_draw_rect(x + 1, y + 1, w - 2, h - 2, LCOL_YELLOW);
    } else {
        kern_disp_draw_rect(x, y, w, h, LCOL_SUBTLE);
    }
    g_text_bg = selected ? LHUD_BG_TILE_SEL : LHUD_BG_TILE;
    hud_text(x + 16, y + 8, label, selected ? LCOL_WHITE : LCOL_DIM_GRAY, LUI_FONT_HUD_SM);
    hud_text(x + 16, y + 33, value, vcol, LUI_FONT_HUD_MID);
    g_text_bg = LHUD_BG_PANEL70;
}

static void hud_draw_cc_quick(const lantern_live_hud_state_t *st)
{
    const char *labels[6] = {
        L("OVERLAY GRID", "构图网格"), L("AF FRAME", "对焦框"), L("HUD DETAILS", "HUD 信息"),
        L("PHOTO STYLE", "照片格调"), L("FOCUS MODE", "对焦模式"), L("WHITE BALANCE", "白平衡")
    };
    char vals[6][24];
    bool on[6];
    snprintf(vals[0], sizeof(vals[0]), "%s", g_grid ? L("ON", "开") : L("OFF", "关"));      on[0] = g_grid;
    snprintf(vals[1], sizeof(vals[1]), "%s", g_af_frame ? L("ON", "开") : L("OFF", "关"));  on[1] = g_af_frame;
    snprintf(vals[2], sizeof(vals[2]), "%s", g_details ? L("FULL", "完整") : L("MINIMAL", "精简")); on[2] = g_details;
    snprintf(vals[3], sizeof(vals[3]), "%.12s", st->style[0] ? st->style : "-"); on[3] = false;
    snprintf(vals[4], sizeof(vals[4]), "%.12s", st->focus[0] ? st->focus : "-"); on[4] = false;
    snprintf(vals[5], sizeof(vals[5]), "%.12s", st->wb[0] ? st->wb : "-");       on[5] = false;

    const int x0 = 24, y0 = 86, tw = 330, th = 72, gx = 12, gy = 8;
    for (int i = 0; i < 6; i++) {
        int col = i & 1, row = i >> 1;
        hud_cc_tile(x0 + col * (tw + gx), y0 + row * (th + gy), tw, th,
                    labels[i], vals[i], g_sel == (uint8_t)i, on[i]);
    }
    hud_cc_footer(L("L/R Page    U/D Select    SET Toggle    Q Close",
                    "L/R 翻页   U/D 选择   SET 开关   Q 关闭"));
}

static void hud_draw_cc_exposure(const lantern_live_hud_state_t *st)
{
    const int cx[3] = { 140, 360, 580 };
    const char *lbs[3] = { L("SHUTTER", "快门"), L("APERTURE", "光圈"), "ISO" };
    const char *vals[3] = {
        st->shutter[0] ? st->shutter : "--",
        st->lens[0] ? st->lens : "--",
        st->iso[0] ? st->iso : "---",
    };
    for (int i = 0; i < 3; i++) {
        hud_text_center(cx[i], 92, lbs[i], LCOL_YELLOW, LUI_FONT_HUD_SM);
        hud_text_center(cx[i], 116, vals[i], LCOL_WHITE, LUI_FONT_HUD_BIG);
    }
    hud_divider_v(240, 90, 160);
    hud_divider_v(480, 90, 160);

    /* EV gauge across the panel. */
    char ev_s[16], ev_line[32];
    int16_t ev10 = st->ev_x10;
    hud_format_ev(ev10, ev_s, sizeof(ev_s));
    snprintf(ev_line, sizeof(ev_line), "%s EV", ev_s);
    hud_text(24, 174, L("EXPOSURE COMPENSATION", "曝光补偿"), LCOL_DIM_GRAY, LUI_FONT_HUD_SM);
    hud_text(24, 198, ev_line, LCOL_YELLOW, LUI_FONT_HUD_BIG);

    enum { TICKS = 13, STEP = 22, TW = 3 };
    int gx0 = 420 - (12 * STEP + TW) / 2;
    int base = 274;
    int ev = (int)ev10;
    if (ev > 30) ev = 30;
    if (ev < -30) ev = -30;
    int sel = 6 + (ev * 2 + (ev >= 0 ? 5 : -5)) / 10;
    if (sel < 0) sel = 0;
    if (sel > 12) sel = 12;
    for (int i = 0; i < TICKS; i++) {
        int h = (i == 6) ? 30 : ((i % 2) == 0 ? 20 : 13);
        uint8_t col = (i == sel) ? LCOL_YELLOW : ((i == 6) ? LCOL_WHITE : LCOL_BORDER_SOFT);
        if (i == sel) h = 38;
        kern_disp_fill_rect(gx0 + i * STEP, base - h, TW, h, col);
    }
    int mark_x = gx0 + sel * STEP + TW / 2;
    kern_disp_fill_rect(mark_x - 1, base - 46, 5, 5, LCOL_YELLOW);
    hud_text_center(mark_x, base + 8, ev_s, LCOL_YELLOW, LUI_FONT_HUD_SM);

    hud_text(24, 298, L("WHITE BALANCE", "白平衡"), LCOL_DIM_GRAY, LUI_FONT_HUD_SM);
    hud_text(176, 298, st->wb[0] ? st->wb : "---", LCOL_WHITE, LUI_FONT_HUD_SM);
    hud_cc_footer(L("L/R Page    Q Close    (camera exposure keys pass through)",
                    "L/R 翻页   Q 关闭   (曝光调节仍用相机按键)"));
}

static void hud_draw_cc_status(const lantern_live_hud_state_t *st)
{
    struct { const char *k; char v[32]; uint8_t col; } rows[7];
    snprintf(rows[0].v, sizeof(rows[0].v), "%s", st->style[0] ? st->style : "-");
    snprintf(rows[1].v, sizeof(rows[1].v), "%s", st->focus[0] ? st->focus : "-");
    snprintf(rows[2].v, sizeof(rows[2].v), "%s", st->wb[0] ? st->wb : "-");
    snprintf(rows[3].v, sizeof(rows[3].v), "%s", st->remaining[0] ? st->remaining : "--");
    snprintf(rows[4].v, sizeof(rows[4].v), "%s",
             st->card_present ? L("CARD READY", "已就绪") : L("NO CARD", "无卡"));
    if (st->battery_pct <= 100U) snprintf(rows[5].v, sizeof(rows[5].v), "%u%%", (unsigned)st->battery_pct);
    else snprintf(rows[5].v, sizeof(rows[5].v), "--");
    snprintf(rows[6].v, sizeof(rows[6].v), "%s", L("AF-ON hold: Menu", "长按 AF-ON 回菜单"));
    rows[0].k = L("PHOTO STYLE", "照片格调");   rows[0].col = LCOL_WHITE;
    rows[1].k = L("FOCUS MODE", "对焦模式");     rows[1].col = LCOL_WHITE;
    rows[2].k = L("WHITE BALANCE", "白平衡");    rows[2].col = LCOL_WHITE;
    rows[3].k = L("REMAINING", "剩余时间");      rows[3].col = LCOL_WHITE;
    rows[4].k = L("STORAGE", "存储卡");          rows[4].col = st->card_present ? LCOL_GREEN : LCOL_RED;
    rows[5].k = L("BATTERY", "电池");            rows[5].col = (st->battery_pct <= 15U) ? LCOL_RED : LCOL_WHITE;
    rows[6].k = "LIGHTBULB";                    rows[6].col = LCOL_YELLOW;

    int y = 96;
    for (int i = 0; i < 7; i++) {
        hud_text(24, y, rows[i].k, LCOL_DIM_GRAY, LUI_FONT_HUD_SM);
        hud_text_right(696, y, rows[i].v, rows[i].col, LUI_FONT_HUD_SM);
        if (i < 6) kern_disp_fill_rect(24, y + 26, 672, 1, LCOL_SUBTLE);
        y += 31;
    }
    hud_cc_footer(L("L/R Page    Q Close", "L/R 翻页   Q 关闭"));
}

static void hud_draw_control_centre(const lantern_live_hud_state_t *st)
{
    /* Pull-down sheet: translucent charcoal, gold hairline accents, page dots. */
    const int panel_h = 360;
    g_text_bg = LHUD_BG_PANEL70;
    kern_disp_fill_rect(0, 0, HUD_W, panel_h, LCOL_SHADE70);
    kern_disp_fill_rect(0, panel_h, HUD_W, 1, LCOL_BORDER_SOFT);

    hud_text(24, 8, L("LIVE CONTROLS", "实况控制"), LCOL_YELLOW, LUI_FONT_HUD_SM);
    hud_draw_page_dots(19);
    char pg[8];
    snprintf(pg, sizeof(pg), "%u/%u", (unsigned)(g_page + 1U), (unsigned)HUD_PAGE_COUNT);
    hud_text_right(696, 8, pg, LCOL_DIM_GRAY, LUI_FONT_HUD_SM);

    const char *title = g_page == 0 ? L("QUICK CONTROLS", "快捷控制") :
                        g_page == 1 ? L("EXPOSURE", "曝光") :
                                      L("CAMERA STATUS", "相机状态");
    hud_text(24, 34, title, LCOL_WHITE, LUI_FONT_HUD_MID);
    kern_disp_fill_rect(24, 73, 672, 1, LCOL_SUBTLE);

    if (g_page == 0)      hud_draw_cc_quick(st);
    else if (g_page == 1) hud_draw_cc_exposure(st);
    else                  hud_draw_cc_status(st);
}

/* ====================================================================== frame render */

static void hud_draw_frame(void)
{
    lantern_live_hud_state_t st;
    hud_refresh_lang();
    kern_live_hud_get_state(&st);

    kern_disp_clear(LCOL_TRANSP);
    /* Soft translucent scrims keep white readouts legible on bright live view without hiding it. */
    if (g_details) kern_disp_fill_rect(0, 0, HUD_W, 54, LCOL_SHADE50);
    kern_disp_fill_rect(0, 406, HUD_W, HUD_H - 406, LCOL_SHADE50);
    if (g_grid)     hud_draw_grid();
    if (g_af_frame) hud_draw_af_frame();

    g_text_bg = LHUD_BG_SCRIM50;
    if (g_details)  hud_draw_top_strip(&st);
    hud_draw_bottom_strip(&st);

    if (g_open) hud_draw_control_centre(&st);
}

void kern_live_hud_render(void)
{
    if (!g_active) return;
    hud_draw_frame();
}

static void hud_apply_consume(void)
{
    kern_input_set_consume(g_open ? HUD_CONSUME_OPEN : HUD_CONSUME_CLOSED, 0U, 0U);
}

static void hud_present(bool first)
{
    if (first) kern_disp_set_force_full(true);
    hud_draw_frame();
    kern_disp_commit();
    if (first) kern_disp_set_force_full(false);
}

void kern_live_hud_enter(void)
{
    g_active  = true;
    g_open    = false;
    g_page    = 0U;
    g_sel     = 0U;
    g_last_sec_ms = kern_time_ms();
    g_last_draw_ms = g_last_sec_ms;
    hud_apply_consume();
    hud_present(true);
}

void kern_live_hud_exit(void)
{
    if (!g_active) return;
    g_active = false;
    g_open   = false;
    kern_input_set_consume(0U, 0U, 0U);
}

/* ====================================================================== input / tick */

void kern_live_hud_tick(void)
{
    if (!g_active) return;

    bool dirty = false;
    lantern_input_ev_t ev;
    while (kern_input_pop(&ev)) {
        if (!ev.pressed) continue;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
                if (!g_open) {
                    g_open = true;
                    g_page = 0U;
                    g_sel  = 0U;
                    dirty  = true;
                } else if (g_page == 0U) {
                    g_sel  = (uint8_t)((g_sel + 5U) % 6U);
                    dirty  = true;
                }
                break;
            case LBTN_DOWN:
                if (g_open && g_page == 0U) {
                    g_sel = (uint8_t)((g_sel + 1U) % 6U);
                    dirty = true;
                }
                break;
            case LBTN_LEFT:
                if (g_open) {
                    g_page = (uint8_t)((g_page + HUD_PAGE_COUNT - 1U) % HUD_PAGE_COUNT);
                    g_sel  = 0U;
                    dirty  = true;
                }
                break;
            case LBTN_RIGHT:
                if (g_open) {
                    g_page = (uint8_t)((g_page + 1U) % HUD_PAGE_COUNT);
                    g_sel  = 0U;
                    dirty  = true;
                }
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_open && g_page == 0U) {
                    if (g_sel == 0U)      g_grid     = !g_grid;
                    else if (g_sel == 1U) g_af_frame = !g_af_frame;
                    else if (g_sel == 2U) g_details  = !g_details;
                    dirty = true;
                }
                break;
            case LBTN_Q:
            case LBTN_DISP:
                if (g_open) {
                    g_open = false;
                    g_sel  = 0U;
                    dirty  = true;
                }
                break;
            case LBTN_HOME_CHORD:
                /* AF-ON hold is the kernel's job; ignore the Q-chord while in the HUD. */
                break;
            default:
                break;
        }
    }
    hud_apply_consume();

    uint32_t now = kern_time_ms();
    lantern_live_hud_state_t st;
    kern_live_hud_get_state(&st);
    bool blink_due = st.recording && ((now - g_last_sec_ms) >= 500U);
    bool sec_due   = (now - g_last_draw_ms) >= 1000U;
    if (dirty || sec_due || blink_due) {
        if (dirty || sec_due) g_last_sec_ms = now;
        hud_present(dirty || sec_due);
        g_last_draw_ms = now;
    }
}
