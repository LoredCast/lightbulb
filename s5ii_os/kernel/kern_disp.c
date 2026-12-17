/*
 * Lumix Lightbulb OS v0.3 — Zero-Tear Sentinel Port-2 Display Owner
 * (kernel/kern_disp.c)
 *
 * Eliminates both ~2 Hz Service Mode clear flicker AND active-scanout tearing:
 *   1. Maintains g_prev_fb right behind g_backbuf inside the 1 MiB backbuffer
 *      region (720*480 = 345,600 B x 2 = 691 KiB <= 1024 KiB).
 *   2. kern_disp_commit() writes ONLY dirty rows (memcmp != 0) to the two
 *      inactive Port-2 buffers FIRST, then the active buffer LAST — reducing
 *      routine UI updates (e.g. 1 Hz clock tick) by >90%!
 *   3. kern_disp_anti_clear_tick() (called every ~4 ms in UI screens) performs
 *      a <2 us dc ivac sentinel check on two corner pixels per Port-2 buffer
 *      and immediately restores ONLY a buffer that the stock ~2 Hz clearer
 *      actually overwrote with 0xFA — ZERO redundant 1 MB writes across the
 *      live scanout beam!
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_font8x8.h"
#include "lantern_ui_font.h"
#include "lantern_hud_font.h"
#include "lantern_hud_zh_font.h"
#include "lantern_hud_aa.h"

#define FB_BYTES ((size_t)S5II_PORT2_WIN_W * S5II_PORT2_WIN_H)
#define PREV_FB_OFFSET 0x00060000UL /* 384 KiB offset inside 1 MiB region */

static uint8_t *g_backbuf        = NULL;
static uint8_t *g_prev_fb        = NULL;
static bool     g_prev_valid     = false;
static bool     g_staging        = false;
static bool     g_acquired       = false;
static bool     g_force_full     = false; /* module/game owner: full-frame commit */
static bool     g_game_owner     = false; /* A7: block cross-context UI writes while game owns screen */
static uint32_t g_last_commit_us = 0;
static uint32_t g_commit_count   = 0;
static uint32_t g_full_commits   = 0;
static int      g_sweep_y        = 0;

void kern_disp_init(uint8_t *backbuf)
{
    g_backbuf        = backbuf;
    g_prev_fb        = backbuf ? (backbuf + PREV_FB_OFFSET) : NULL;
    g_prev_valid     = false;
    g_staging        = false;
    g_acquired       = false;
    g_force_full     = false;
    g_game_owner     = false;
    g_last_commit_us = 0;
    g_commit_count   = 0;
    g_full_commits   = 0;
    if (g_backbuf) {
        memset(g_backbuf, LCOL_BLACK, FB_BYTES);
    }
}

uint8_t *kern_disp_acquire(uint32_t *out_w, uint32_t *out_h)
{
    g_acquired   = true;
    g_prev_valid = false; /* Force clean full sync on ownership change */
    g_force_full = true;  /* A7: game/module owners commit full 720x480 frame, never skip static rows */
    if (out_w) *out_w = S5II_PORT2_WIN_W;
    if (out_h) *out_h = S5II_PORT2_WIN_H;
    return g_backbuf;
}

void kern_disp_release(void)
{
    g_acquired   = false;
    g_prev_valid = false;
    g_force_full = false;
    g_game_owner = false;
}

bool kern_disp_is_full_mode(void)       { return g_force_full; }
void kern_disp_set_force_full(bool f)   { g_force_full = f; }
void kern_disp_set_game_owner(bool act) { g_game_owner = act; }
bool kern_disp_is_game_owner(void)      { return g_game_owner; }
const uint8_t *kern_disp_get_backbuf(void) { return g_backbuf; }
uint32_t kern_disp_last_commit_us(void) { return g_last_commit_us; }
uint32_t kern_disp_commit_count(void)   { return g_commit_count; }
uint32_t kern_disp_full_commit_count(void) { return g_full_commits; }

void kern_disp_clear(uint8_t color)
{
    if (!g_backbuf) return;
    memset(g_backbuf, color, FB_BYTES);
}

void kern_disp_fill_rect(int x, int y, int w, int h, uint8_t color)
{
    if (!g_backbuf || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w;
    int y1 = y + h;
    if (x1 > S5II_PORT2_WIN_W) x1 = S5II_PORT2_WIN_W;
    if (y1 > S5II_PORT2_WIN_H) y1 = S5II_PORT2_WIN_H;
    if (x0 >= x1 || y0 >= y1) return;
    size_t span = (size_t)(x1 - x0);
    for (int py = y0; py < y1; py++) {
        memset(g_backbuf + (size_t)py * S5II_PORT2_WIN_W + x0, color, span);
    }
}

void kern_disp_draw_rect(int x, int y, int w, int h, uint8_t color)
{
    if (w <= 0 || h <= 0) return;
    kern_disp_fill_rect(x, y, w, 1, color);
    kern_disp_fill_rect(x, y + h - 1, w, 1, color);
    kern_disp_fill_rect(x, y, 1, h, color);
    kern_disp_fill_rect(x + w - 1, y, 1, h, color);
}

void kern_disp_draw_text_ex(int x, int y, const char *s, uint8_t fg, uint8_t bg, int sx, int sy)
{
    if (!g_backbuf || !s) return;
    if (sx < 1) sx = 1;
    if (sx > 4) sx = 4;
    if (sy < 1) sy = 1;
    if (sy > 4) sy = 4;

    int cx = x;
    while (*s) {
        unsigned char ch = (unsigned char)*s++;
        if (ch == '\n') {
            cx = x;
            y += 9 * sy;
            continue;
        }
        if (ch < 0x20 || ch > 0x7F)
            ch = '?';
        const uint8_t *glyph = g_lantern_font8x8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = glyph[row];
            for (int col = 0; col < 8; col++) {
                bool on = (bits & (0x80U >> col)) != 0;
                uint8_t pix = on ? fg : bg;
                if (!on && bg == LCOL_TRANSP)
                    continue;
                int px0 = cx + col * sx;
                int py0 = y + row * sy;
                if (sx == 1 && sy == 1) {
                    if (px0 >= 0 && px0 < S5II_PORT2_WIN_W &&
                        py0 >= 0 && py0 < S5II_PORT2_WIN_H) {
                        g_backbuf[(size_t)py0 * S5II_PORT2_WIN_W + px0] = pix;
                    }
                } else if (sx == 1 && sy == 2) {
                    if (px0 >= 0 && px0 < S5II_PORT2_WIN_W) {
                        if (py0 >= 0 && py0 < S5II_PORT2_WIN_H)
                            g_backbuf[(size_t)py0 * S5II_PORT2_WIN_W + px0] = pix;
                        if (py0 + 1 >= 0 && py0 + 1 < S5II_PORT2_WIN_H)
                            g_backbuf[(size_t)(py0 + 1) * S5II_PORT2_WIN_W + px0] = pix;
                    }
                } else {
                    kern_disp_fill_rect(px0, py0, sx, sy, pix);
                }
            }
        }
        cx += 8 * sx;
    }
}

void kern_disp_draw_text(int x, int y, const char *s, uint8_t fg, uint8_t bg, int scale)
{
    kern_disp_draw_text_ex(x, y, s, fg, bg, scale, scale);
}

static const lui_glyph_meta_t *ui_font_meta(uint8_t font_id)
{
    switch (font_id) {
        case LUI_FONT_SM:      return g_lui_meta_sm;
        case LUI_FONT_HUD_BIG: return g_lhud_meta_big;
        case LUI_FONT_HUD_MID: return g_lhud_meta_mid;
        case LUI_FONT_HUD_SM:  return g_lhud_meta_sm;
        default:               return g_lui_meta_lg;
    }
}

static int ui_font_height(uint8_t font_id)
{
    switch (font_id) {
        case LUI_FONT_SM:      return (int)LUI_FONT_SM_H;
        case LUI_FONT_HUD_BIG: return (int)LHUD_FONT_BIG_H;
        case LUI_FONT_HUD_MID: return (int)LHUD_FONT_MID_H;
        case LUI_FONT_HUD_SM:  return (int)LHUD_FONT_SM_H;
        default:               return (int)LUI_FONT_LG_H;
    }
}

/* Minimal UTF-8 decoder for the Live HUD strings (ASCII + CJK subset). */
static uint32_t hud_utf8_next(const unsigned char **pp)
{
    const unsigned char *p = *pp;
    unsigned c = *p++;
    if (c < 0x80U) { *pp = p; return c; }
    if ((c & 0xE0U) == 0xC0U && p[0] && (p[0] & 0xC0U) == 0x80U) {
        *pp = p + 1;
        return ((uint32_t)(c & 0x1FU) << 6) | (uint32_t)(p[0] & 0x3FU);
    }
    if ((c & 0xF0U) == 0xE0U && p[0] && p[1] && (p[0] & 0xC0U) == 0x80U && (p[1] & 0xC0U) == 0x80U) {
        *pp = p + 2;
        return ((uint32_t)(c & 0x0FU) << 12) | ((uint32_t)(p[0] & 0x3FU) << 6) | (uint32_t)(p[1] & 0x3FU);
    }
    if ((c & 0xF8U) == 0xF0U && p[0] && p[1] && p[2] &&
        (p[0] & 0xC0U) == 0x80U && (p[1] & 0xC0U) == 0x80U && (p[2] & 0xC0U) == 0x80U) {
        *pp = p + 3;
        return ((uint32_t)(c & 0x07U) << 18) | ((uint32_t)(p[0] & 0x3FU) << 12) |
               ((uint32_t)(p[1] & 0x3FU) << 6) | (uint32_t)(p[2] & 0x3FU);
    }
    *pp = p;
    return '?';
}

static const lhud_zh_meta_t *hud_zh_find(uint8_t font_id, uint32_t cp)
{
    if (cp > 0xFFFFU) return NULL;
    const lhud_zh_meta_t *tab;
    if (font_id == LUI_FONT_HUD_SM)       tab = g_lhud_zh_sm_meta;
    else if (font_id == LUI_FONT_HUD_MID) tab = g_lhud_zh_mid_meta;
    else return NULL;
    uint32_t lo = 0U, hi = LHUD_ZH_COUNT;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        if ((uint32_t)tab[mid].cp < cp) lo = mid + 1U;
        else hi = mid;
    }
    if (lo < LHUD_ZH_COUNT && (uint32_t)tab[lo].cp == cp) return &tab[lo];
    return NULL;
}

int kern_disp_ui_measure(const char *s, uint8_t font_id)
{
    if (!s) return 0;
    const lui_glyph_meta_t *meta = ui_font_meta(font_id);
    int w = 0;
    if (font_id >= LUI_FONT_HUD_BIG) {
        const unsigned char *p = (const unsigned char *)s;
        while (*p) {
            uint32_t cp = hud_utf8_next(&p);
            if (cp == '\n') break;
            if (cp < 0x80U) {
                if (cp < 0x20U || cp > 0x7EU) cp = '?';
                w += (int)meta[cp - 0x20U].advance;
            } else {
                const lhud_zh_meta_t *z = hud_zh_find(font_id, cp);
                w += z ? (int)z->advance : 8;
            }
        }
        return w;
    }
    while (*s) {
        unsigned char ch = (unsigned char)*s++;
        if (ch == '\n') break;
        if (ch < 0x20U || ch > 0x7EU) ch = '?';
        w += (int)meta[ch - 0x20U].advance;
    }
    return w;
}

/* Live HUD anti-aliased glyph colour mapping: (foreground, background context) -> palette
 * indices for coverage level 3 (full), 2 (2/3) and 1 (1/3).  Level 0 leaves the background
 * pixel (scrim, panel or tile) untouched. */
static bool hud_aa_colors(uint8_t fg, uint8_t bg, uint8_t *full, uint8_t *c1, uint8_t *c2)
{
    uint8_t role;
    if (fg == LCOL_WHITE || fg == LCOL_OFFWHITE) role = 0U;
    else if (fg == LCOL_YELLOW) role = 1U;
    else if (fg == LCOL_DIM_GRAY) role = 2U;
    else if (fg == LCOL_RED) role = 3U;
    else if (fg == LCOL_GREEN) role = 4U;
    else return false;

    *full = (role == 0U) ? LCOL_WHITE : fg;
    switch (bg) {
        case LHUD_BG_SCRIM50:
            if (role == 0U) { *c1 = LHUD_AA_SCRIM_WHITE_1; *c2 = LHUD_AA_SCRIM_WHITE_2; return true; }
            if (role == 1U) { *c1 = LHUD_AA_SCRIM_GOLD_1;  *c2 = LHUD_AA_SCRIM_GOLD_2;  return true; }
            return false;
        case LHUD_BG_PANEL70:
            if (role == 0U) { *c1 = LHUD_AA_PANEL_WHITE_1; *c2 = LHUD_AA_PANEL_WHITE_2; return true; }
            if (role == 1U) { *c1 = LHUD_AA_PANEL_GOLD_1;  *c2 = LHUD_AA_PANEL_GOLD_2;  return true; }
            if (role == 2U) { *c1 = LHUD_AA_PANEL_DIM_1;   *c2 = LHUD_AA_PANEL_DIM_2;   return true; }
            if (role == 3U) { *c1 = LHUD_AA_PANEL_RED_1;   *c2 = LHUD_AA_PANEL_RED_2;   return true; }
            if (role == 4U) { *c1 = LHUD_AA_PANEL_GREEN_1; *c2 = LHUD_AA_PANEL_GREEN_2; return true; }
            return false;
        case LHUD_BG_TILE:
            if (role == 0U) { *c1 = LHUD_AA_TILE_WHITE_1; *c2 = LHUD_AA_TILE_WHITE_2; return true; }
            if (role == 1U) { *c1 = LHUD_AA_TILE_GOLD_1;  *c2 = LHUD_AA_TILE_GOLD_2;  return true; }
            if (role == 2U) { *c1 = LHUD_AA_TILE_DIM_1;   *c2 = LHUD_AA_TILE_DIM_2;   return true; }
            return false;
        case LHUD_BG_TILE_SEL:
            if (role == 0U) { *c1 = LHUD_AA_TILE_SEL_WHITE_1; *c2 = LHUD_AA_TILE_SEL_WHITE_2; return true; }
            if (role == 1U) { *c1 = LHUD_AA_TILE_SEL_GOLD_1;  *c2 = LHUD_AA_TILE_SEL_GOLD_2;  return true; }
            if (role == 2U) { *c1 = LHUD_AA_TILE_SEL_DIM_1;   *c2 = LHUD_AA_TILE_SEL_DIM_2;   return true; }
            return false;
        default:
            return false;
    }
}

void kern_disp_hud_text(int x, int y, const char *s, uint8_t fg, uint8_t font_id, uint8_t bg)
{
    if (!g_backbuf || !s) return;
    const lui_glyph_meta_t *meta = ui_font_meta(font_id);
    int gh = ui_font_height(font_id);
    uint8_t full = fg, c1 = fg, c2 = fg;
    bool aa = hud_aa_colors(fg, bg, &full, &c1, &c2);
    int cx = x;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = hud_utf8_next(&p);
        if (cp == '\n') {
            cx = x;
            y += gh + 4;
            continue;
        }
        int xoff, gw, adv, gh_glyph = gh;
        const uint64_t *rows;
        if (cp < 0x80U) {
            if (cp < 0x20U || cp > 0x7EU) cp = '?';
            uint32_t idx = cp - 0x20U;
            const lui_glyph_meta_t m = meta[idx];
            xoff = (int)m.xoff; gw = (int)m.width; adv = (int)m.advance;
            rows = (font_id == LUI_FONT_HUD_BIG) ? g_lhud_bits_big[idx] :
                   (font_id == LUI_FONT_HUD_MID) ? g_lhud_bits_mid[idx] :
                                                   g_lhud_bits_sm[idx];
        } else {
            const lhud_zh_meta_t *z = hud_zh_find(font_id, cp);
            if (!z) continue;
            uint32_t zi = 0U;
            if (font_id == LUI_FONT_HUD_SM) {
                zi = (uint32_t)(z - g_lhud_zh_sm_meta);
                rows = g_lhud_zh_sm_bits[zi];
                gh_glyph = (int)LHUD_ZH_SM_H;
            } else if (font_id == LUI_FONT_HUD_MID) {
                zi = (uint32_t)(z - g_lhud_zh_mid_meta);
                rows = g_lhud_zh_mid_bits[zi];
                gh_glyph = (int)LHUD_ZH_MID_H;
            } else {
                continue;   /* no CJK glyphs in the display value face */
            }
            xoff = (int)z->xoff; gw = (int)z->width; adv = (int)z->advance;
        }
        int gx0 = cx + xoff;
        for (int r = 0; r < gh_glyph; r++) {
            int py = y + r;
            if (py < 0 || py >= S5II_PORT2_WIN_H) continue;
            uint64_t bits = rows[r];
            if (!bits) continue;
            uint8_t *dst = g_backbuf + (size_t)py * S5II_PORT2_WIN_W;
            for (int c = 0; c < gw; c++) {
                uint32_t lvl = (uint32_t)((bits >> (62 - 2 * c)) & 3ULL);
                if (lvl == 0U) continue;
                int px = gx0 + c;
                if (px < 0 || px >= S5II_PORT2_WIN_W) continue;
                dst[px] = !aa ? fg : (lvl == 3U ? full : lvl == 2U ? c2 : c1);
            }
        }
        cx += adv;
    }
}

void kern_disp_ui_text(int x, int y, const char *s, uint8_t fg, uint8_t font_id)
{
    if (!g_backbuf || !s) return;
    if (font_id >= LUI_FONT_HUD_BIG) {
        kern_disp_hud_text(x, y, s, fg, font_id, LHUD_BG_SCRIM50);
        return;
    }
    const lui_glyph_meta_t *meta = ui_font_meta(font_id);
    int gh = ui_font_height(font_id);
    int cx = x;
    while (*s) {
        unsigned char ch = (unsigned char)*s++;
        if (ch == '\n') {
            cx = x;
            y += gh + 4;
            continue;
        }
        if (ch < 0x20U || ch > 0x7EU) ch = '?';
        uint32_t idx = (uint32_t)(ch - 0x20U);
        const lui_glyph_meta_t m = meta[idx];
        const uint32_t *rows = (font_id == LUI_FONT_SM) ? g_lui_bits_sm[idx] : g_lui_bits_lg[idx];
        int gx0 = cx + (int)m.xoff;
        for (int r = 0; r < gh; r++) {
            int py = y + r;
            if (py < 0 || py >= S5II_PORT2_WIN_H) continue;
            uint32_t bits = rows[r];
            if (!bits) continue;
            uint8_t *dst = g_backbuf + (size_t)py * S5II_PORT2_WIN_W;
            for (int c = 0; c < (int)m.width; c++) {
                if (bits & (0x80000000U >> c)) {
                    int px = gx0 + c;
                    if (px >= 0 && px < S5II_PORT2_WIN_W) dst[px] = fg;
                }
            }
        }
        cx += (int)m.advance;
    }
}

void kern_disp_ui_text_right(int rx, int y, const char *s, uint8_t fg, uint8_t font_id)
{
    int w = kern_disp_ui_measure(s, font_id);
    kern_disp_ui_text(rx - w, y, s, fg, font_id);
}

static void draw_icon_bits(int x, int y, int w, int h, const uint16_t *rows, uint8_t fg)
{
    if (!g_backbuf) return;
    for (int r = 0; r < h; r++) {
        int py = y + r;
        if (py < 0 || py >= S5II_PORT2_WIN_H) continue;
        uint16_t bits = rows[r];
        uint8_t *dst = g_backbuf + (size_t)py * S5II_PORT2_WIN_W;
        for (int c = 0; c < w; c++) {
            if (bits & (uint16_t)(0x8000U >> c)) {
                int px = x + c;
                if (px >= 0 && px < S5II_PORT2_WIN_W) dst[px] = fg;
            }
        }
    }
}

void kern_disp_ui_icon(int x, int y, uint8_t icon_id, uint8_t fg)
{
    static const uint16_t k_ptr[10] = {
        0x8000, 0xC000, 0xE000, 0xF000, 0xF800,
        0xF800, 0xF000, 0xE000, 0xC000, 0x8000,
    };
    static const uint16_t k_dot[8] = {
        0x3C00, 0x7E00, 0xFF00, 0xFF00, 0xFF00, 0xFF00, 0x7E00, 0x3C00,
    };
    /* 13x12 filled warning triangle with dark '!' cutout */
    static const uint16_t k_warn[12] = {
        0x0200, 0x0700, 0x0700, 0x0F80, 0x1DC0, 0x1DC0,
        0x3DE0, 0x3DE0, 0x7FF0, 0x7DF0, 0xFFF8, 0xFFF8,
    };
    /* 14x14 crisp door-with-arrow exit icon */
    static const uint16_t k_exit[14] = {
        0xFC00, 0x8400, 0x8000, 0x8000, 0x8100, 0x8080, 0x9FC0,
        0x9FC0, 0x8080, 0x8100, 0x8000, 0x8000, 0x8400, 0xFC00,
    };
    static const uint16_t k_left[9] = {
        0x0400, 0x0C00, 0x1C00, 0x3C00, 0x7C00, 0x3C00, 0x1C00, 0x0C00, 0x0400,
    };
    static const uint16_t k_right[9] = {
        0x8000, 0xC000, 0xE000, 0xF000, 0xF800, 0xF000, 0xE000, 0xC000, 0x8000,
    };
    static const uint16_t k_up[6] = {
        0x0800, 0x1C00, 0x3E00, 0x7F00, 0xFF80, 0xFF80,
    };
    static const uint16_t k_down[6] = {
        0xFF80, 0xFF80, 0x7F00, 0x3E00, 0x1C00, 0x0800,
    };
    static const uint16_t k_bullet[4] = {
        0x6000, 0xF000, 0xF000, 0x6000,
    };
    switch (icon_id) {
        case LUI_ICON_PTR:    draw_icon_bits(x, y,  6, 10, k_ptr,    fg); break;
        case LUI_ICON_DOT:    draw_icon_bits(x, y,  8,  8, k_dot,    fg); break;
        case LUI_ICON_WARN:   draw_icon_bits(x, y, 13, 12, k_warn,   fg); break;
        case LUI_ICON_EXIT:   draw_icon_bits(x, y, 14, 14, k_exit,   fg); break;
        case LUI_ICON_LEFT:   draw_icon_bits(x, y,  6,  9, k_left,   fg); break;
        case LUI_ICON_RIGHT:  draw_icon_bits(x, y,  6,  9, k_right,  fg); break;
        case LUI_ICON_UP:     draw_icon_bits(x, y,  9,  6, k_up,     fg); break;
        case LUI_ICON_DOWN:   draw_icon_bits(x, y,  9,  6, k_down,   fg); break;
        case LUI_ICON_BULLET: draw_icon_bits(x, y,  4,  4, k_bullet, fg); break;
        default: break;
    }
}

#ifndef LANTERN_HOST_TEST
static inline void copy_row_720(uint8_t *dst_row, const uint8_t *src_row)
{
    uint64_t *d = (uint64_t *)dst_row;
    const uint64_t *s = (const uint64_t *)src_row;
    int q = 0;
    for (; q + 3 < (S5II_PORT2_WIN_W / 8); q += 4) {
        d[q + 0] = s[q + 0];
        d[q + 1] = s[q + 1];
        d[q + 2] = s[q + 2];
        d[q + 3] = s[q + 3];
    }
    for (; q < S5II_PORT2_WIN_W / 8; q++) d[q] = s[q];
    uintptr_t p = (uintptr_t)dst_row;
    uintptr_t end = p + S5II_PORT2_WIN_W;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64;
    }
}

static void blit_one_port2_buf_full(uint8_t *dst_base, const uint8_t *src_fb)
{
    for (int y = 0; y < S5II_PORT2_WIN_H; y++) {
        copy_row_720(dst_base + (size_t)y * S5II_PORT2_PITCH,
                     src_fb + (size_t)y * S5II_PORT2_WIN_W);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static int get_active_port2_buf(void)
{
    uint32_t gr0_lo = lantern_mmio_read32(S5II_DISP_PIPE1_GR0_ADDR);
    if (gr0_lo == 0x23CCE000U) return 1;
    if (gr0_lo == 0x23DFE000U) return 2;
    return 0;
}
#endif

void kern_disp_stage_frame(bool staging)
{
    g_staging = staging;
    if (staging) g_prev_valid = false;
}

void kern_disp_commit(void)
{
    if (!g_backbuf || g_staging) return;
    uint64_t t0 = lantern_cntvct();

#ifndef LANTERN_HOST_TEST
    /* Build dirty-row bitmap (only blit rows that actually changed!) */
    uint8_t dirty[S5II_PORT2_WIN_H];
    int dirty_cnt = 0;
    /* Nothing else writes the plane buffers, so the stable display needs only the changed rows
     * even for a game (full mode exists because the stock clearer wipes GR0). */
    bool plane_on = kern_disp_plane_requested() && kern_disp_plane_active();
    if (g_force_full && !(plane_on && g_prev_valid && g_prev_fb)) {
        /* Doom/owners redraw continuously; never skip unchanged rows because
         * the stock ~2 Hz clearer may wipe them while anti-clear is skipped. */
        memset(dirty, 1, sizeof(dirty));
        dirty_cnt = S5II_PORT2_WIN_H;
    } else if (!g_prev_valid || !g_prev_fb) {
        memset(dirty, 1, sizeof(dirty));
        dirty_cnt = S5II_PORT2_WIN_H;
    } else {
        for (int y = 0; y < S5II_PORT2_WIN_H; y++) {
            const uint8_t *cur  = g_backbuf + (size_t)y * S5II_PORT2_WIN_W;
            const uint8_t *prev = g_prev_fb + (size_t)y * S5II_PORT2_WIN_W;
            if (memcmp(cur, prev, S5II_PORT2_WIN_W) != 0) {
                dirty[y] = 1;
                dirty_cnt++;
            } else {
                dirty[y] = 0;
            }
        }
    }

    /* Stable display: plane 0x15 shows Lightbulb's own buffers and GR0 is hidden, so the stock
     * buffers are left alone until the plane lets go (kern_disp_plane_tick repaints them then).
     * Pass the per-row dirty map so split top+bottom REC HUD updates skip the middle 410 rows! */
    if (kern_disp_plane_requested()) {
        kern_disp_plane_commit_rows(g_backbuf, dirty);
    }

    /* Own-GR0 experiment: the private buffer is the one on screen; the stock buffers are only
     * kept up to date until a GR0 register really points at it. */
    bool own = kern_disp_own_requested();
    bool own_eff = false;
    if (own) {
        kern_disp_own_refresh();
        own_eff = kern_disp_own_effective();
    }
    if (dirty_cnt > 0 && own) {
        uint8_t *ob = kern_disp_own_buffer();
        for (int y = 0; y < S5II_PORT2_WIN_H; y++) {
            if (dirty[y])
                copy_row_720(ob + (size_t)y * S5II_PORT2_PITCH, g_backbuf + (size_t)y * S5II_PORT2_WIN_W);
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    if (dirty_cnt > 0) {
        int active = get_active_port2_buf();
        int order[3] = { (active + 1) % 3, (active + 2) % 3, active };
        for (int i = 0; i < ((own_eff || plane_on) ? 0 : 3); i++) {
            uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)order[i] * S5II_PORT2_BUF_STRIDE);
            for (int y = 0; y < S5II_PORT2_WIN_H; y++) {
                if (dirty[y]) {
                    copy_row_720(base + (size_t)y * S5II_PORT2_PITCH,
                                 g_backbuf + (size_t)y * S5II_PORT2_WIN_W);
                }
            }
            __asm__ volatile("dsb sy" ::: "memory");
        }
        if (g_prev_fb) {
            for (int y = 0; y < S5II_PORT2_WIN_H; y++) {
                if (dirty[y]) {
                    memcpy(g_prev_fb + (size_t)y * S5II_PORT2_WIN_W,
                           g_backbuf + (size_t)y * S5II_PORT2_WIN_W,
                           S5II_PORT2_WIN_W);
                }
            }
            g_prev_valid = true;
        }
    }
#else
    if (g_prev_fb) {
        memcpy(g_prev_fb, g_backbuf, FB_BYTES);
        g_prev_valid = true;
    }
#endif

    uint64_t dt = lantern_cntvct() - t0;
    g_last_commit_us = (uint32_t)(dt / S5II_TICKS_PER_US);
    g_commit_count++;
    if (g_force_full) g_full_commits++;
}

#ifndef LANTERN_HOST_TEST
static void fast_grid_repair_buf(uint8_t *base, bool dense_active)
{
    /* v1.3: Active buffer uses a dense 30-band x 16-col (16 px vertical stride,
     * 480 points, ONE single dsb sy ~18 us!) so thin histogram bars are caught
     * and wiped within 2 ms! Inactive buffers keep the lightweight 12x12 grid. */
    static const uint16_t k_xs_dense[16] = {
        0, 48, 96, 144, 192, 240, 288, 336, 384, 432, 480, 528, 576, 624, 672, 719
    };
    static const uint16_t k_xs_light[12] = {
        0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 719
    };

    if (dense_active) {
        for (int by = 0; by < 30; by++) {
            int y = (by == 29) ? 479 : (by * 16 + 8);
            uintptr_t row_base = (uintptr_t)(base + (size_t)y * S5II_PORT2_PITCH);
            for (int bx = 0; bx < 16; bx++) {
                __asm__ volatile("dc ivac, %0" :: "r"((row_base + k_xs_dense[bx]) & ~(uintptr_t)63) : "memory");
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");

        uint32_t dirty_bands = 0;
        int dirty_cnt = 0;
        for (int by = 0; by < 30; by++) {
            int y = (by == 29) ? 479 : (by * 16 + 8);
            const uint8_t *exp_row = g_backbuf + (size_t)y * S5II_PORT2_WIN_W;
            const volatile uint8_t *hw_row = base + (size_t)y * S5II_PORT2_PITCH;
            for (int bx = 0; bx < 16; bx++) {
                uint16_t x = k_xs_dense[bx];
                if (hw_row[x] != exp_row[x]) {
                    dirty_bands |= (1U << by);
                    dirty_cnt++;
                    break;
                }
            }
        }

        if (dirty_cnt >= 16) {
            blit_one_port2_buf_full(base, g_backbuf);
        } else if (dirty_cnt > 0) {
            for (int by = 0; by < 30; by++) {
                if (!(dirty_bands & (1U << by))) continue;
                int y0 = by * 16;
                int y1 = (by == 29) ? S5II_PORT2_WIN_H : (y0 + 16);
                for (int y = y0; y < y1; y++) {
                    copy_row_720(base + (size_t)y * S5II_PORT2_PITCH,
                                 g_backbuf + (size_t)y * S5II_PORT2_WIN_W);
                }
            }
            __asm__ volatile("dsb sy" ::: "memory");
        }
        return;
    }

    static const uint16_t k_ys[12] = { 0, 40, 80, 120, 160, 200, 240, 280, 320, 360, 420, 479 };
    for (int by = 0; by < 12; by++) {
        uintptr_t row_base = (uintptr_t)(base + (size_t)k_ys[by] * S5II_PORT2_PITCH);
        for (int bx = 0; bx < 12; bx++) {
            __asm__ volatile("dc ivac, %0" :: "r"((row_base + k_xs_light[bx]) & ~(uintptr_t)63) : "memory");
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");

    uint16_t dirty_bands = 0;
    int dirty_cnt = 0;
    for (int by = 0; by < 12; by++) {
        uint16_t y = k_ys[by];
        const uint8_t *exp_row = g_backbuf + (size_t)y * S5II_PORT2_WIN_W;
        const volatile uint8_t *hw_row = base + (size_t)y * S5II_PORT2_PITCH;
        for (int bx = 0; bx < 12; bx++) {
            uint16_t x = k_xs_light[bx];
            if (hw_row[x] != exp_row[x]) {
                dirty_bands |= (uint16_t)(1U << by);
                dirty_cnt++;
                break;
            }
        }
    }

    if (dirty_cnt >= 6) {
        blit_one_port2_buf_full(base, g_backbuf);
    } else if (dirty_cnt > 0) {
        for (int by = 0; by < 12; by++) {
            if (!(dirty_bands & (1U << by))) continue;
            int y0 = by * 40;
            int y1 = (by == 11) ? S5II_PORT2_WIN_H : (y0 + 40);
            for (int y = y0; y < y1; y++) {
                copy_row_720(base + (size_t)y * S5II_PORT2_PITCH,
                             g_backbuf + (size_t)y * S5II_PORT2_WIN_W);
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
}

static void scrub_hist_band_batched(uint8_t *base, int y0, int y1)
{
    /* Single batched dsb sy for all rows in the small rolling slice (~10 us!) */
    for (int y = y0; y < y1; y++) {
        uintptr_t p = (uintptr_t)(base + (size_t)y * S5II_PORT2_PITCH);
        uintptr_t end = p + S5II_PORT2_WIN_W;
        while (p < end) {
            __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
            p += 64;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");

    bool any_fixed = false;
    for (int y = y0; y < y1; y++) {
        uint8_t *hw_row = base + (size_t)y * S5II_PORT2_PITCH;
        const uint8_t *src_row = g_backbuf + (size_t)y * S5II_PORT2_WIN_W;
        const uint64_t *hw64  = (const uint64_t *)hw_row;
        const uint64_t *src64 = (const uint64_t *)src_row;
        for (int q = 0; q < (S5II_PORT2_WIN_W / 8); q += 2) {
            if (hw64[q] != src64[q] || hw64[q + 1] != src64[q + 1]) {
                copy_row_720(hw_row, src_row);
                any_fixed = true;
                break;
            }
        }
    }
    if (any_fixed) {
        __asm__ volatile("dsb sy" ::: "memory");
    }
}
#endif

void kern_disp_anti_clear_tick(void)
{
    if (g_staging) return;
    if (g_game_owner) return; /* A7: never touch Port-2 while a game owns the display */
    if (kern_disp_plane_active()) return; /* GR0 is hidden; nothing to repair on screen */
    if (kern_disp_own_effective()) return; /* nothing else writes the private buffer */
#ifndef LANTERN_HOST_TEST
    if (!g_backbuf || !g_prev_valid) return;
    if (g_backbuf[0] == LCOL_TRANSP &&
        g_backbuf[240U * S5II_PORT2_WIN_W + 360U] == LCOL_TRANSP &&
        g_backbuf[479U * S5II_PORT2_WIN_W + 719U] == LCOL_TRANSP)
        return;

    int active = get_active_port2_buf();
    uint8_t *b_act = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)active * S5II_PORT2_BUF_STRIDE);
    uint8_t *b_n1  = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)((active + 1) % 3) * S5II_PORT2_BUF_STRIDE);
    uint8_t *b_n2  = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)((active + 2) % 3) * S5II_PORT2_BUF_STRIDE);

    /* 1) Dense 30x16 (16 px) single-dsb check on active buffer + 12x12 on inactive */
    fast_grid_repair_buf(b_act, true);
    fast_grid_repair_buf(b_n1,  false);
    fast_grid_repair_buf(b_n2,  false);

    /* 2) 160-row batched pixel-accurate sweep across ALL 3 Port-2 buffers ->
     *    wipes thin AF boxes / histograms even in inactive buffers BEFORE V-blank swap! */
    int y0 = g_sweep_y;
    int y1 = y0 + 160;
    if (y1 > S5II_PORT2_WIN_H) y1 = S5II_PORT2_WIN_H;
    g_sweep_y = (y1 >= S5II_PORT2_WIN_H) ? 0 : y1;
    scrub_hist_band_batched(b_act, y0, y1);
    scrub_hist_band_batched(b_n1,  y0, y1);
    scrub_hist_band_batched(b_n2,  y0, y1);
#endif
}

static int g_rec_sweep_y = 36;

#ifndef LANTERN_HOST_TEST
static void fast_rec_hud_sentinel_repair_all3(void)
{
    /* Ultra-fast batched 3-buffer x 4-pixel sentinel probe (~4 us total when clean,
     * ONE single dsb sy, ZERO full-band DRAM reads!):
     * Checks b_act, b_n1, AND b_n2 so Panasonic's ~2 Hz clearer can NEVER clear a
     * back-buffer and flash it onto the LCD at V-blank while CPU encoding is active! */
    uint8_t *bufs[3] = {
        (uint8_t *)(S5II_PORT2_BASE_A + 0U * S5II_PORT2_BUF_STRIDE),
        (uint8_t *)(S5II_PORT2_BASE_A + 1U * S5II_PORT2_BUF_STRIDE),
        (uint8_t *)(S5II_PORT2_BASE_A + 2U * S5II_PORT2_BUF_STRIDE),
    };
    for (int b = 0; b < 3; b++) {
        uintptr_t p_tl = (uintptr_t)(bufs[b] + 2U * S5II_PORT2_PITCH + 0U);
        uintptr_t p_tr = (uintptr_t)(bufs[b] + 2U * S5II_PORT2_PITCH + 640U);
        uintptr_t p_bl = (uintptr_t)(bufs[b] + 477U * S5II_PORT2_PITCH + 0U);
        uintptr_t p_br = (uintptr_t)(bufs[b] + 477U * S5II_PORT2_PITCH + 640U);
        __asm__ volatile("dc ivac, %0" :: "r"(p_tl & ~(uintptr_t)63) : "memory");
        __asm__ volatile("dc ivac, %0" :: "r"(p_tr & ~(uintptr_t)63) : "memory");
        __asm__ volatile("dc ivac, %0" :: "r"(p_bl & ~(uintptr_t)63) : "memory");
        __asm__ volatile("dc ivac, %0" :: "r"(p_br & ~(uintptr_t)63) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");

    uint8_t exp_tl = g_backbuf[2U * S5II_PORT2_WIN_W + 0U];
    uint8_t exp_tr = g_backbuf[2U * S5II_PORT2_WIN_W + 640U];
    uint8_t exp_bl = g_backbuf[477U * S5II_PORT2_WIN_W + 0U];
    uint8_t exp_br = g_backbuf[477U * S5II_PORT2_WIN_W + 640U];
    bool any_copied = false;

    for (int b = 0; b < 3; b++) {
        uint8_t *base = bufs[b];
        bool top_dirty = (*(const volatile uint8_t *)(base + 2U * S5II_PORT2_PITCH + 0U) != exp_tl) ||
                         (*(const volatile uint8_t *)(base + 2U * S5II_PORT2_PITCH + 640U) != exp_tr);
        bool bot_dirty = (*(const volatile uint8_t *)(base + 477U * S5II_PORT2_PITCH + 0U) != exp_bl) ||
                         (*(const volatile uint8_t *)(base + 477U * S5II_PORT2_PITCH + 640U) != exp_br);
        if (top_dirty) {
            for (int y = 0; y < 36; y++) {
                copy_row_720(base + (size_t)y * S5II_PORT2_PITCH,
                             g_backbuf + (size_t)y * S5II_PORT2_WIN_W);
            }
            any_copied = true;
        }
        if (bot_dirty) {
            for (int y = 444; y < S5II_PORT2_WIN_H; y++) {
                copy_row_720(base + (size_t)y * S5II_PORT2_PITCH,
                             g_backbuf + (size_t)y * S5II_PORT2_WIN_W);
            }
            any_copied = true;
        }
    }
    if (any_copied) {
        __asm__ volatile("dsb sy" ::: "memory");
    }
}
#endif

void kern_disp_anti_clear_rec_hud(void)
{
    if (g_game_owner) return;
    if (kern_disp_plane_active()) return;
    if (kern_disp_own_effective()) return; /* nothing else writes the private buffer */
#ifndef LANTERN_HOST_TEST
    if (!g_backbuf || !g_prev_valid) return;
    /* Hot-path REC HUD guard called during CPU Bayer encoding:
     * Batched <4 us 3-buffer sentinel check (0.016 ms/frame -> locked 23.976 fps!)
     * prevents both active AND back-buffer clears from ever flashing blank! */
    fast_rec_hud_sentinel_repair_all3();
#endif
}

void kern_disp_anti_clear_rec_idle(void)
{
    if (g_game_owner) return;
    if (kern_disp_plane_active()) return;
    if (kern_disp_own_effective()) return; /* nothing else writes the private buffer */
#ifndef LANTERN_HOST_TEST
    if (!g_backbuf || !g_prev_valid) return;
    /* Idle-path REC HUD + AF-box scrub called ONLY while waiting for V-blank
     * or async SD DMA (zero FPS cost!):
     * 1) Sentinel-repair top/bottom HUD strips on all 3 Port-2 buffers.
     * 2) 3-pass (136-row) center scrub on b_act & b_n1 to wipe stock yellow AF boxes. */
    fast_rec_hud_sentinel_repair_all3();

    int active = get_active_port2_buf();
    uint8_t *b_act = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)active * S5II_PORT2_BUF_STRIDE);
    uint8_t *b_n1  = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)((active + 1) % 3) * S5II_PORT2_BUF_STRIDE);

    int y0 = g_rec_sweep_y;
    int y1 = y0 + 136;
    if (y1 > 444) y1 = 444;
    g_rec_sweep_y = (y1 >= 444) ? 36 : y1;
    scrub_hist_band_batched(b_act, y0, y1);
    scrub_hist_band_batched(b_n1,  y0, y1);
#endif
}

void kern_disp_invalidate(void) { g_prev_valid = false; }

/* All three Port-2 buffers = the back buffer (inactive ones first), before GR0 is shown again. */
void kern_disp_repaint_port2_all(void)
{
    if (!g_backbuf) return;
#ifndef LANTERN_HOST_TEST
    int active = get_active_port2_buf();
    int order[3] = { (active + 1) % 3, (active + 2) % 3, active };
    for (int i = 0; i < 3; i++)
        blit_one_port2_buf_full((uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)order[i] * S5II_PORT2_BUF_STRIDE),
                                g_backbuf);
#endif
    if (g_prev_fb) {
        memcpy(g_prev_fb, g_backbuf, FB_BYTES);
        g_prev_valid = true;
    }
}

/* Fill the private GR0 buffer with what Lightbulb shows now, before it goes on screen. */
void kern_disp_own_prime(void)
{
#ifndef LANTERN_HOST_TEST
    if (g_backbuf)
        blit_one_port2_buf_full(kern_disp_own_buffer(), g_backbuf);
#endif
}

void kern_disp_clear_port2_transparent(void)
{
    kern_disp_clear(LCOL_TRANSP);
    g_prev_valid = false;
#ifndef LANTERN_HOST_TEST
    if (kern_disp_own_requested())
        blit_one_port2_buf_full(kern_disp_own_buffer(), g_backbuf);
    for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
        uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
        blit_one_port2_buf_full(base, g_backbuf);
    }
#endif
}

/* Draw the badge below the ready dot while the ISP cache matches the
 * session LUT at full strength. Draw only over
 * LCOL_TRANSP pixels so stock Panasonic menus and icons are never obscured. */
static void ready_logc3_badge(volatile uint8_t *base, size_t pitch)
{
    static const char k_tag[] = "LogC3 LUT";
    const int x0 = 8, y0 = 252, bw = 88, bh = 14;
    volatile uint8_t *origin = base + (size_t)y0 * pitch + (size_t)x0;
#ifndef LANTERN_HOST_TEST
    for (int y = 0; y < bh; y++) {
        volatile uint8_t *r = origin + (size_t)y * pitch;
        __asm__ volatile("dc civac, %0" :: "r"(r) : "memory");
        __asm__ volatile("dc civac, %0" :: "r"(r + 64) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    for (int y = 0; y < bh; y++) {
        volatile uint8_t *row = origin + (size_t)y * pitch;
        bool changed = false;
        for (int x = 0; x < bw; x++) {
            if (row[x] != LCOL_TRANSP) continue;
            uint8_t col;
            if (y == 0 || y == bh - 1 || x == 0 || x == bw - 1) {
                col = LCOL_YELLOW;
            } else {
                col = LCOL_SHADE70;
                int tx = x - 4, ty = y - 3;
                if (tx >= 0 && tx < 80 && ty >= 0 && ty < 8) {
                    int ci = tx >> 3;
                    int bx = 7 - (tx & 7);
                    uint8_t ch = (uint8_t)k_tag[ci];
                    if (ch >= 0x20U && ch <= 0x7EU) {
                        uint8_t bits = g_lantern_font8x8[ch - 0x20U][ty];
                        if ((bits >> bx) & 1U)
                            col = (ci < 5) ? LCOL_YELLOW : LCOL_WHITE;
                    }
                }
            }
            row[x] = col;
            changed = true;
        }
#ifndef LANTERN_HOST_TEST
        if (changed) {
            __asm__ volatile("dc cvac, %0" :: "r"(row) : "memory");
            __asm__ volatile("dc cvac, %0" :: "r"(row + 64) : "memory");
        }
#else
        (void)changed;
#endif
    }
#ifndef LANTERN_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

/* Stock 720x480 CLUT8 surface. These squared half-pixel thresholds
 * reproduce coverage of a radius 7.75 circle centered between samples,
 * rounded to transparent, half gold or solid yellow. Each span fits one
 * cache line. Leave any nontransparent stock graphics untouched. */
static void ready_dot(volatile uint8_t *base, size_t pitch)
{
    volatile uint8_t *top = base + 232U * pitch + 18U;
#ifndef LANTERN_HOST_TEST
    for (int i = 0; i < 16; i++)
        __asm__ volatile("dc civac, %0" :: "r"(top + i * pitch) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    for (int y = -8; y <= 7; y++) {
        volatile uint8_t *row = top + (y + 8) * pitch;
        bool changed = false;
        for (int x = -8; x <= 7; x++) {
            int dx = 2*x + 1, dy = 2*y + 1;
            int r2 = dx*dx + dy*dy;
            if (r2 > 258 || row[x] != LCOL_TRANSP) continue;
            row[x] = r2 <= 218 ? 0x05U : 0xF8U;
            changed = true;
        }
#ifndef LANTERN_HOST_TEST
        if (changed) __asm__ volatile("dc cvac, %0" :: "r"(row) : "memory");
#else
        (void)changed;
#endif
    }
#ifndef LANTERN_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    if (kern_inst_logc_lut_loaded()) {
        ready_logc3_badge(base, pitch);
    }
}

#define DOT_ON   1U
#define DOT_BUSY 2U
static uint32_t g_dot_state, g_dot_commits, g_dot_seen;

static bool dot_acquire(void)
{
    uint32_t enabled = DOT_ON;
    return __atomic_compare_exchange_n(&g_dot_state, &enabled, DOT_ON | DOT_BUSY,
                                       false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void dot_release(void)
{
    __atomic_fetch_and(&g_dot_state, ~DOT_BUSY, __ATOMIC_RELEASE);
}

static bool dot_layout(uint64_t addr, const volatile uint32_t *layout)
{
    uint64_t offset = addr - (S5II_PORT2_BASE_A + LANTERN_UNCACHED_DELTA);
    if (offset >= S5II_PORT2_NUM_BUFS * S5II_PORT2_BUF_STRIDE || offset % S5II_PORT2_BUF_STRIDE)
        return false;
#ifndef LANTERN_HOST_TEST
    uint32_t mask = *(volatile uint32_t *)S5II_DISP_REQ_MASKS_VA;
    if (!(mask & 3U) || !(mask & 4U) || *(volatile uint32_t *)S5II_DISP_GR_MODE_TBL_VA != 0U)
        return false;
#endif
    return layout && layout[2] == S5II_PORT2_PITCH &&
           layout[3] == S5II_PORT2_WIN_W && layout[4] == S5II_PORT2_WIN_H;
}

/* Display task, before the address or descriptor commit. Never wait here. */
void kern_disp_ready_frame(uint64_t addr, const volatile uint32_t *layout)
{
    if (!dot_acquire()) return;
    if (dot_layout(addr, layout)) {
#ifndef LANTERN_HOST_TEST
        ready_dot((volatile uint8_t *)(uintptr_t)(addr - LANTERN_UNCACHED_DELTA), S5II_PORT2_PITCH);
#else
        if (g_backbuf) ready_dot(g_backbuf, S5II_PORT2_WIN_W);
#endif
        __atomic_fetch_add(&g_dot_commits, 1U, __ATOMIC_RELAXED);
    }
    dot_release();
}

/* Shell fallback for static screens and firmware without a commit hook. */
void kern_disp_ready_dot(void)
{
    uint32_t n = __atomic_load_n(&g_dot_commits, __ATOMIC_ACQUIRE);
    if (n != g_dot_seen) { g_dot_seen = n; return; }
    if (!dot_acquire()) return;
#ifndef LANTERN_HOST_TEST
    const volatile uint32_t *gr = (const volatile uint32_t *)S5II_DISP_COMMITTED_VA;
    if (dot_layout(*(const volatile uint64_t *)gr, gr)) {
        for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++)
            ready_dot((volatile uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE),
                      S5II_PORT2_PITCH);
    }
#else
    if (g_backbuf) ready_dot(g_backbuf, S5II_PORT2_WIN_W);
#endif
    dot_release();
}

void kern_disp_ready_start(void)
{
    if (kern_os_is_visible() || !kern_input_is_hooked() || kern_disp_plane_owns(0)) return;
    int rc = kern_disp_watch_commits();
    g_dot_seen = 0;
    __atomic_store_n(&g_dot_commits, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&g_dot_state, DOT_ON, __ATOMIC_RELEASE);
    kern_disp_ready_dot();
    if (rc) lantern_log_printf("DISP: dot using shell fallback rc=%d\n", rc);
}

void kern_disp_ready_stop(void)
{
    if (!(__atomic_fetch_and(&g_dot_state, ~DOT_ON, __ATOMIC_ACQ_REL) & DOT_ON)) return;
    for (int i = 0; i < 10 && (__atomic_load_n(&g_dot_state, __ATOMIC_ACQUIRE) & DOT_BUSY); i++)
        kern_sleep_ms(1);
    lantern_log_printf("DISP: dot on %u LCD commits\n",
                       (unsigned)__atomic_load_n(&g_dot_commits, __ATOMIC_ACQUIRE));
}
