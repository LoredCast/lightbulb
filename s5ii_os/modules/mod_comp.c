/*
 * Lumix Lightbulb OS — Computational Photography (modules/mod_comp.c)
 *
 * Implements on-camera Focus Stacking and HDR Exposure Merging over live
 * 16-bit Bayer RAW frames captured directly from the S5 II SRO0 sensor tap:
 *   - Captures 2..5 RAW frames into the shared DRAM frame pool (user adjusts
 *     focus ring between shots for Focus Stack, or shutter/ISO for HDR).
 *   - Displays per-frame integer Laplacian focus score + highlight clip %.
 *   - Pure-integer ARM64 (-mgeneral-regs-only, 0 FP/NEON) on-camera merge:
 *       * Focus Stack: 8x8 Bayer-tile Laplacian energy selection with
 *         soft per-tile weighting -> single all-in-focus 16-bit Bayer frame.
 *       * HDR Merge: non-clipped midtone exposure-ratio estimation + smooth
 *         highlight-recovery / shadow-lift fusion -> 16-bit linear HDR RAW.
 *   - Saves S5RV .BIN (merged result as Frame 0, plus optional full source
 *     stack frames 1..N for advanced Studio Focus Stack / Mertens HDR!).
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_raw.h"
#include "lb_raw_monitor.h"
#include "lb_ssd.h"

#define COMP_MAX_FRAMES  5U

enum {
    COMP_VIEW_LIVE = 0,
    COMP_VIEW_MENU = 1,
};

enum {
    COMP_MODE_FOCUS_STACK = 0,
    COMP_MODE_HDR_MERGE   = 1,
    COMP_MODE_COUNT       = 2,
};

enum {
    COMP_ROW_MODE = 0,
    COMP_ROW_SAVE_STACK,
    COMP_ROW_DEST,
    COMP_ROW_CAPTURE,
    COMP_ROW_MERGE,
    COMP_ROW_CLEAR,
    COMP_ROW_COUNT,
};

typedef struct {
    uint8_t *buf;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint16_t black;
    uint32_t focus_score;
    uint32_t mean_luma;
    uint16_t clip_pct_x10;
} comp_slot_t;

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t               g_status = MOD_IDLE;

static uint8_t     g_view = COMP_VIEW_LIVE;
static uint8_t     g_mode = COMP_MODE_FOCUS_STACK;
static uint8_t     g_save_source_stack = 1U;
static uint8_t     g_save_to_ssd = 0U;
static uint32_t    g_row = COMP_ROW_CAPTURE;
static uint32_t    g_count = 0U;
static comp_slot_t g_slots[COMP_MAX_FRAMES];
static uint32_t    g_clip_seq = 1U;
static uint32_t    g_last_ss = 0U;
static uint32_t    g_last_av = 0U;
static uint32_t    g_last_iso = 0U;
static char        g_msg[96] = {0};
static uint8_t     g_msg_col = LCOL_OFFWHITE;

/* Pure-integer Bayer frame stats: green-channel Laplacian focus score + mean luma + clip % */
static void analyze_bayer_slot(comp_slot_t *s)
{
    uint64_t lap_sum = 0ULL;
    uint64_t lum_sum = 0ULL;
    uint32_t clipped = 0U;
    uint32_t samples = 0U;
    uint32_t w = s->width, h = s->height, st = s->stride;
    if (w < 8U || h < 8U) return;

    for (uint32_t y = 2U; y + 2U < h; y += 4U) {
        const uint16_t *r0 = (const uint16_t *)(s->buf + (size_t)(y - 2U) * st);
        const uint16_t *r1 = (const uint16_t *)(s->buf + (size_t)y * st);
        const uint16_t *r2 = (const uint16_t *)(s->buf + (size_t)(y + 2U) * st);
        for (uint32_t x = 3U; x + 2U < w; x += 4U) {
            int32_t c = (int32_t)r1[x];
            int32_t lap = 4 * c - (int32_t)r1[x - 2U] - (int32_t)r1[x + 2U]
                                - (int32_t)r0[x] - (int32_t)r2[x];
            if (lap < 0) lap = -lap;
            lap_sum += (uint64_t)(uint32_t)lap;
            int32_t lin = c - (int32_t)s->black;
            if (lin < 0) lin = 0;
            lum_sum += (uint64_t)(uint32_t)lin;
            if (c >= 63700) clipped++;
            samples++;
        }
    }
    if (samples == 0U) samples = 1U;
    s->focus_score  = (uint32_t)(lap_sum / samples);
    s->mean_luma    = (uint32_t)(lum_sum / samples);
    s->clip_pct_x10 = (uint16_t)((clipped * 1000U) / samples);
}

/* Pure-integer tile Laplacian energy for one 8x8 Bayer block */
static uint32_t tile_focus_energy(const comp_slot_t *s, uint32_t x0, uint32_t y0)
{
    uint32_t sum = 0U;
    uint32_t w = s->width, h = s->height, st = s->stride;
    for (uint32_t dy = 0U; dy < 8U; dy += 2U) {
        uint32_t y = y0 + dy;
        if (y < 2U || y + 2U >= h) continue;
        const uint16_t *rm = (const uint16_t *)(s->buf + (size_t)(y - 2U) * st);
        const uint16_t *rc = (const uint16_t *)(s->buf + (size_t)y * st);
        const uint16_t *rp = (const uint16_t *)(s->buf + (size_t)(y + 2U) * st);
        for (uint32_t dx = 1U; dx < 8U; dx += 2U) {
            uint32_t x = x0 + dx;
            if (x < 2U || x + 2U >= w) continue;
            int32_t lap = 4 * (int32_t)rc[x] - (int32_t)rc[x - 2U] - (int32_t)rc[x + 2U]
                                             - (int32_t)rm[x] - (int32_t)rp[x];
            if (lap < 0) lap = -lap;
            sum += (uint32_t)lap;
        }
    }
    return sum;
}

/* In-camera Focus Stack merge into dst_buf (tightly packed width * height u16) */
static void merge_focus_stack_bayer(uint16_t *dst_u16, uint32_t w, uint32_t h)
{
    for (uint32_t ty = 0U; ty < h; ty += 8U) {
        uint32_t bh = (ty + 8U <= h) ? 8U : (h - ty);
        for (uint32_t tx = 0U; tx < w; tx += 8U) {
            uint32_t bw = (tx + 8U <= w) ? 8U : (w - tx);
            uint32_t e[COMP_MAX_FRAMES];
            uint32_t best = 0U, best_e = 0U;
            for (uint32_t i = 0; i < g_count; i++) {
                e[i] = tile_focus_energy(&g_slots[i], tx, ty);
                if (e[i] > best_e) { best_e = e[i]; best = i; }
            }
            /* Compute soft weights around the sharpest frame to suppress tile seams */
            uint32_t w_sum = 0U;
            uint32_t wt[COMP_MAX_FRAMES];
            uint32_t thresh = (best_e * 3U) / 4U;
            for (uint32_t i = 0; i < g_count; i++) {
                if (best_e == 0U) {
                    wt[i] = (i == 0U) ? 1U : 0U;
                } else if (e[i] >= thresh) {
                    uint32_t d = (e[i] - thresh) + 1U;
                    wt[i] = d;
                } else {
                    wt[i] = 0U;
                }
                w_sum += wt[i];
            }
            if (w_sum == 0U) { wt[best] = 1U; w_sum = 1U; }

            for (uint32_t dy = 0U; dy < bh; dy++) {
                uint16_t *out_row = dst_u16 + (size_t)(ty + dy) * w + tx;
                for (uint32_t dx = 0U; dx < bw; dx++) {
                    uint64_t acc = 0ULL;
                    for (uint32_t i = 0; i < g_count; i++) {
                        if (wt[i] == 0U) continue;
                        const uint16_t *sr = (const uint16_t *)(g_slots[i].buf + (size_t)(ty + dy) * g_slots[i].stride);
                        acc += (uint64_t)sr[tx + dx] * wt[i];
                    }
                    out_row[dx] = (uint16_t)(acc / w_sum);
                }
            }
        }
    }
}

/* In-camera HDR exposure merge into dst_buf (tightly packed width * height u16) */
static void merge_hdr_bayer(uint16_t *dst_u16, uint32_t w, uint32_t h)
{
    /* Select the median exposure independent of capture order. */
    unsigned order[COMP_MAX_FRAMES];
    for (unsigned i = 0; i < g_count; ++i) {
        unsigned j = i;
        while (j && g_slots[order[j-1]].mean_luma > g_slots[i].mean_luma) {
            order[j] = order[j-1];
            --j;
        }
        order[j] = i;
    }
    unsigned ref_idx = order[g_count/2];
    uint32_t ref_lum = g_slots[ref_idx].mean_luma;
    if (ref_lum < 16U) ref_lum = 16U;

    /* Compute Q12 scale factor mapping each frame into the reference exposure domain */
    uint32_t scale_q12[COMP_MAX_FRAMES];
    for (uint32_t i = 0; i < g_count; i++) {
        uint32_t ml = g_slots[i].mean_luma;
        if (ml < 16U) ml = 16U;
        uint64_t sc = ((uint64_t)ref_lum << 12) / ml;
        if (sc < 256ULL) sc = 256ULL;
        if (sc > 65536ULL) sc = 65536ULL;
        scale_q12[i] = (uint32_t)sc;
    }

    uint16_t ref_black = g_slots[0].black;
    for (uint32_t y = 0U; y < h; y++) {
        uint16_t *out_row = dst_u16 + (size_t)y * w;
        for (uint32_t x = 0U; x < w; x++) {
            uint64_t acc = 0ULL;
            uint64_t wsum = 0ULL;
            for (uint32_t i = 0; i < g_count; i++) {
                const uint16_t *sr = (const uint16_t *)(g_slots[i].buf + (size_t)y * g_slots[i].stride);
                int32_t raw = (int32_t)sr[x];
                int32_t lin = raw - (int32_t)g_slots[i].black;
                if (lin < 0) lin = 0;
                /* Tent weight in 16-bit sensor domain: suppresses clipped highlights (>=61000)
                 * and noisy deep shadows while favoring cleanly exposed midtones */
                uint32_t wt;
                if (raw >= 63000) wt = 0U;
                else if (raw >= 56000) wt = (uint32_t)(63000 - raw) >> 4;
                else if (lin < 2048) wt = (uint32_t)(lin >> 4) + 8U;
                else wt = 440U;

                if (wt > 0U) {
                    uint64_t norm_val = ((uint64_t)(uint32_t)lin * scale_q12[i]) >> 12;
                    acc  += norm_val * wt;
                    wsum += wt;
                }
            }
            uint64_t merged_lin;
            if (wsum > 0ULL) {
                merged_lin = acc / wsum;
            } else {
                const uint16_t *sr0 = (const uint16_t *)(g_slots[ref_idx].buf + (size_t)y * g_slots[ref_idx].stride);
                int32_t lin = (int32_t)sr0[x] - (int32_t)ref_black;
                merged_lin = (uint64_t)(lin > 0 ? lin : 0);
            }
            /* Gentle highlight roll-off above 52000 into 65535 so HDR highlights stay visible */
            uint64_t out_v = merged_lin + ref_black;
            if (out_v > 52000ULL) {
                uint64_t over = out_v - 52000ULL;
                out_v = 52000ULL + (over * 13535ULL) / (over + 13535ULL);
            }
            if (out_v > 65535ULL) out_v = 65535ULL;
            out_row[x] = (uint16_t)out_v;
        }
    }
}

static void comp_fmt_shutter(char *o, size_t cap, uint32_t v)
{
    if (!v) snprintf(o, cap, "1/--");
    else if (v >= 13U) snprintf(o, cap, "1/%u", (unsigned)((v + 5U) / 10U));
    else snprintf(o, cap, "%u\"", (unsigned)((10U + v / 2U) / v));
}

static void comp_fmt_aperture(char *o, size_t cap, uint32_t av)
{
    static const uint16_t f10[] = { 10, 11, 12, 14, 16, 18, 20, 22, 25, 28, 32, 35, 40, 45, 50, 56,
                                    63, 71, 80, 90, 100, 110, 130, 140, 160, 180, 200, 220, 250,
                                    290, 320, 360, 400, 450 };
    if (!av) { snprintf(o, cap, "f/--"); return; }
    unsigned i = (av * 3U + 128U) / 256U;
    if (i >= sizeof(f10) / sizeof(f10[0])) i = sizeof(f10) / sizeof(f10[0]) - 1U;
    unsigned f = f10[i];
    if (f < 100U) snprintf(o, cap, "f%u.%u", f / 10U, f % 10U);
    else snprintf(o, cap, "f%u", f / 10U);
}

static void draw_live_hud(const char *busy)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(LCOL_TRANSP);

    /* Top HUD strip (semi-transparent over live camera view) */
    g_svc->disp_fill_rect(0, 0, 720, 36, LCOL_SHADE70);
    g_svc->disp_fill_rect(0, 36, 720, 1, th->border);

    char top_l[64];
    snprintf(top_l, sizeof(top_l), "%s  %u/%u  %s",
             g_mode == COMP_MODE_FOCUS_STACK ? "FOCUS STACK" : "HDR MERGE",
             (unsigned)g_count, (unsigned)COMP_MAX_FRAMES,
             g_save_to_ssd ? "[SSD]" : "[SD]");
    g_svc->disp_ui_text(16, 8, top_l, g_count >= 2U ? th->ok : LCOL_WHITE, LUI_FONT_SM);

    /* Top-right: live exposure readout for HDR bracketing / focus pulling */
    char top_r[48];
    if (g_last_ss || g_last_av || g_last_iso) {
        char ss_s[16], av_s[16];
        comp_fmt_shutter(ss_s, sizeof(ss_s), g_last_ss);
        comp_fmt_aperture(av_s, sizeof(av_s), g_last_av);
        if (g_last_iso)
            snprintf(top_r, sizeof(top_r), "%s  %s  ISO %u", ss_s, av_s, (unsigned)g_last_iso);
        else
            snprintf(top_r, sizeof(top_r), "%s  %s", ss_s, av_s);
    } else {
        snprintf(top_r, sizeof(top_r), "LIVE VIEW");
    }
    g_svc->disp_ui_text_right(704, 8, top_r, LCOL_OFFWHITE, LUI_FONT_SM);

    /* Subtle non-intrusive center framing brackets for manual focus / alignment */
    const int bx0 = 240, bx1 = 480, by0 = 150, by1 = 330, blen = 16;
    g_svc->disp_fill_rect(bx0, by0, blen, 2, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx0, by0, 2, blen, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx1 - blen, by0, blen, 2, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx1 - 2, by0, 2, blen, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx0, by1 - 2, blen, 2, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx0, by1 - blen, 2, blen, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx1 - blen, by1 - 2, blen, 2, LCOL_OFFWHITE);
    g_svc->disp_fill_rect(bx1 - 2, by1 - blen, 2, blen, LCOL_OFFWHITE);

    /* Bottom HUD strip: live status / telemetry + compact key hints */
    g_svc->disp_fill_rect(0, 412, 720, 68, LCOL_SHADE70);
    g_svc->disp_fill_rect(0, 412, 720, 1, th->border);

    const char *status_line = busy;
    uint8_t status_col = th->warn;
    if (!status_line) {
        if (g_msg[0]) {
            status_line = g_msg;
            status_col = g_msg_col;
        } else if (g_mode == COMP_MODE_FOCUS_STACK) {
            status_line = "Pull focus between shots, press SET to grab frame (2-5 shots)";
            status_col = LCOL_OFFWHITE;
        } else {
            status_line = "Use shutter/ISO dials for brackets, press SET to grab (2-5 shots)";
            status_col = LCOL_OFFWHITE;
        }
    }
    g_svc->disp_ui_text(16, 421, status_line, status_col, LUI_FONT_SM);
    g_svc->disp_ui_text(16, 450, "SET Grab   PLAY Merge   L/R Mode   UP Clear   DISP Menu   Q Home",
                        th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void draw_menu_ui(const char *busy)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(22, 12, "COMPUTATIONAL PHOTO", LCOL_WHITE, LUI_FONT_LG);

    char hdr_r[32];
    snprintf(hdr_r, sizeof(hdr_r), "%u / %u Frames", (unsigned)g_count, (unsigned)COMP_MAX_FRAMES);
    g_svc->disp_ui_text_right(696, 15, hdr_r, g_count >= 2U ? th->ok : th->fg_dim, LUI_FONT_SM);

    static const char *const k_lbl[COMP_ROW_COUNT] = {
        "Mode",
        "Save Source Stack",
        "Save Destination",
        "Capture RAW Frame",
        "Merge & Save .BIN",
        "Clear Stack",
    };

    int y = 58;
    for (uint32_t r = 0; r < COMP_ROW_COUNT; r++) {
        bool sel = (r == g_row);
        if (sel) {
            g_svc->disp_fill_rect(18, y, 684, 36, th->sel_bg);
            g_svc->disp_draw_rect(18, y, 684, 36, th->sel_border);
            g_svc->disp_ui_icon(30, y + 13, LUI_ICON_PTR, LCOL_WHITE);
        }
        uint8_t fg = sel ? th->sel_fg : th->fg;
        if (r == COMP_ROW_MERGE && g_count >= 2U) fg = th->ok;
        g_svc->disp_ui_text(48, y + 7, k_lbl[r], fg, LUI_FONT_SM);

        char val[40] = {0};
        uint8_t vc = th->fg_dim;
        switch (r) {
            case COMP_ROW_MODE:
                snprintf(val, sizeof(val), "%s",
                         g_mode == COMP_MODE_FOCUS_STACK ? "Focus Stacking" : "HDR Exposure Merge");
                vc = th->accent;
                break;
            case COMP_ROW_SAVE_STACK:
                snprintf(val, sizeof(val), "%s", g_save_source_stack ? "Merged + Stack (Studio)" : "Merged Only");
                vc = g_save_source_stack ? th->ok : th->fg_dim;
                break;
            case COMP_ROW_DEST:
                snprintf(val, sizeof(val), "%s", g_save_to_ssd ? "USB SSD (\\)" : "SD Card (\\DATA)");
                vc = g_save_to_ssd ? th->accent : th->fg;
                break;
            case COMP_ROW_CAPTURE:
                snprintf(val, sizeof(val), "SET (Grab #%u)", (unsigned)(g_count + 1U));
                vc = (g_count < COMP_MAX_FRAMES) ? th->ok : th->warn;
                break;
            case COMP_ROW_MERGE:
                snprintf(val, sizeof(val), g_count >= 2U ? "SET (Merge %u)" : "Need >= 2 frames",
                         (unsigned)g_count);
                vc = (g_count >= 2U) ? th->ok : th->fg_dim;
                break;
            case COMP_ROW_CLEAR:
                snprintf(val, sizeof(val), "Reset Buffer");
                vc = th->fg_dim;
                break;
        }
        g_svc->disp_ui_text_right(684, y + 7, val, vc, LUI_FONT_SM);
        y += 40;
    }

    /* Captured frame summary strip */
    g_svc->disp_fill_rect(0, 302, 720, 1, th->border);
    if (g_count == 0U) {
        const char *tip = (g_mode == COMP_MODE_FOCUS_STACK)
            ? "Focus Stack: Grab frame, turn focus ring slightly, grab next (2-5 shots)."
            : "HDR Merge: Grab normal, underexposed (-2EV), and overexposed (+2EV) shots.";
        g_svc->disp_ui_text(22, 316, tip, th->fg_dim, LUI_FONT_SM);
    } else {
        char strip[96];
        size_t pos = 0;
        for (uint32_t i = 0; i < g_count && pos + 20 < sizeof(strip); i++) {
            pos += (size_t)snprintf(strip + pos, sizeof(strip) - pos,
                                    "F%u:%s=%u  ",
                                    (unsigned)(i + 1U),
                                    g_mode == COMP_MODE_FOCUS_STACK ? "Sharp" : "Lum",
                                    (unsigned)(g_mode == COMP_MODE_FOCUS_STACK
                                               ? g_slots[i].focus_score
                                               : g_slots[i].mean_luma));
        }
        g_svc->disp_ui_text(22, 316, strip, th->fg, LUI_FONT_SM);
    }

    g_svc->disp_fill_rect(0, 368, 720, 1, th->border);
    g_svc->disp_ui_text(22, 384, busy ? busy : g_msg, busy ? th->warn : g_msg_col, LUI_FONT_SM);

    g_svc->disp_fill_rect(0, 424, 720, 56, th->header_bg);
    g_svc->disp_fill_rect(0, 424, 720, 1, th->border);
    g_svc->disp_ui_text(22, 444, "UP/DOWN Select   L/R Change   SET Run   DISP Live   Q Home",
                        th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void draw_ui(const char *busy)
{
    if (g_view == COMP_VIEW_LIVE) draw_live_hud(busy);
    else                          draw_menu_ui(busy);
}

static void capture_one_frame(void)
{
    if (g_count >= COMP_MAX_FRAMES) {
        snprintf(g_msg, sizeof(g_msg), "Stack full (%u frames) - Merge & Save or Clear.", (unsigned)COMP_MAX_FRAMES);
        g_msg_col = LCOL_SAND;
        return;
    }
    uint8_t *pool = NULL;
    size_t   pool_cap = 0U;
    kern_raw_pool_info(&pool, &pool_cap);
    if (!pool || pool_cap < 1024U * 1024U) {
        snprintf(g_msg, sizeof(g_msg), "RAW DRAM pool unavailable.");
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    /* Partition pool into 6 equal slices: slots 0..4 + slot 5 for merged output */
    size_t slot_cap = (pool_cap / (COMP_MAX_FRAMES + 1U)) & ~(size_t)4095U;
    uint8_t *dst = pool + g_count * slot_cap;

    draw_ui("Capturing 16-bit Bayer RAW frame from sensor...");
    comp_slot_t *s = &g_slots[g_count];
    memset(s, 0, sizeof(*s));
    s->buf = dst;

    int rc = kern_raw_capture_single_bayer(dst, slot_cap, &s->width, &s->height, &s->stride, &s->black);
    if (rc != 0) {
        snprintf(g_msg, sizeof(g_msg), "RAW grab failed (rc=%d) - ensure Live View active.", rc);
        g_msg_col = LCOL_CRIMSON;
        lantern_log_printf("COMP: grab failed rc=%d\n", rc);
        return;
    }
    if (g_count > 0U && (s->width != g_slots[0].width || s->height != g_slots[0].height)) {
        snprintf(g_msg, sizeof(g_msg), "Resolution changed (%ux%u vs %ux%u) - skipped.",
                 (unsigned)s->width, (unsigned)s->height,
                 (unsigned)g_slots[0].width, (unsigned)g_slots[0].height);
        g_msg_col = LCOL_CRIMSON;
        return;
    }
    analyze_bayer_slot(s);
    g_count++;
    snprintf(g_msg, sizeof(g_msg), "Grabbed #%u (%ux%u): Sharp=%u Lum=%u Clip=%u.%u%%",
             (unsigned)g_count, (unsigned)s->width, (unsigned)s->height,
             (unsigned)s->focus_score, (unsigned)s->mean_luma,
             (unsigned)(s->clip_pct_x10 / 10U), (unsigned)(s->clip_pct_x10 % 10U));
    g_msg_col = LCOL_MINT;
}

static int write_out_bytes(bool to_ssd, int sd_fd, const void *data, size_t len)
{
    if (to_ssd) return kern_exfat_write(data, len);
    size_t w = 0U;
    int rc = kern_broker_file_write_fd(sd_fd, data, len, &w);
    return (rc == 0 && w == len) ? 0 : (rc ? rc : -5);
}

static void merge_and_save(void)
{
    if (g_count < 2U) {
        snprintf(g_msg, sizeof(g_msg), "Capture at least 2 frames before merging.");
        g_msg_col = LCOL_SAND;
        return;
    }
    bool to_ssd = (g_save_to_ssd != 0U);
    if (to_ssd && !kern_ssd_rtos_mounted()) {
        snprintf(g_msg, sizeof(g_msg), "USB SSD not mounted - switch destination or mount SSD.");
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    uint8_t *pool = NULL;
    size_t   pool_cap = 0U;
    kern_raw_pool_info(&pool, &pool_cap);
    size_t slot_cap = (pool_cap / (COMP_MAX_FRAMES + 1U)) & ~(size_t)4095U;
    if (!pool || !slot_cap || kern_movie_active() || kern_ssd_busy()) {
        snprintf(g_msg, sizeof(g_msg), "Capture buffers busy.");
        g_msg_col = LCOL_CRIMSON;
        return;
    }
    uint16_t *merged = (uint16_t *)(pool + COMP_MAX_FRAMES * slot_cap);

    uint32_t w = g_slots[0].width;
    uint32_t h = g_slots[0].height;
    size_t frame_bytes = (size_t)w * h * 2U;
    if (frame_bytes > slot_cap) {
        snprintf(g_msg, sizeof(g_msg), "Frame too large for merge scratch buffer.");
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    draw_ui(g_mode == COMP_MODE_FOCUS_STACK
            ? "Merging Focus Stack (Laplacian sharpest-tile fusion)..."
            : "Merging HDR Exposure Stack (linear highlight/shadow fusion)...");

    if (g_mode == COMP_MODE_FOCUS_STACK) merge_focus_stack_bayer(merged, w, h);
    else                                 merge_hdr_bayer(merged, w, h);

    char fname[32], sd_path[64];
    int sd_fd = -1, open_rc = -17;
    for (unsigned tries = 0; tries < 999U; ++tries) {
        if (g_clip_seq > 999U) g_clip_seq = 1U;
        snprintf(fname, sizeof(fname), "%s%03u.BIN",
                 g_mode == COMP_MODE_FOCUS_STACK ? "COMPFS" : "COMPHD", g_clip_seq++);
        if (to_ssd) {
            open_rc = kern_exfat_open_file(fname);
        } else {
            snprintf(sd_path, sizeof(sd_path), "\\DATA\\%s", fname);
            bool exists = false;
            open_rc = kern_broker_file_has_size(sd_path, 0, &exists);
            if (open_rc) break;
            if (exists) { open_rc = -17; continue; }
            sd_fd = kern_broker_file_open(sd_path, LANTERN_FMODE_WRITE, NULL, 0);
            open_rc = sd_fd > 0 ? 0 : -5;
        }
        if (open_rc != -17) break;
    }
    if (open_rc) {
        snprintf(g_msg, sizeof(g_msg), "Cannot create %s (rc=%d).", fname, open_rc);
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    draw_ui("Writing S5RV RAW output (.BIN)...");
    s5rv_file_hdr_t fhdr;
    memset(&fhdr, 0, sizeof(fhdr));
    fhdr.magic        = S5RV_FILE_MAGIC;
    fhdr.version      = S5RV_VERSION;
    fhdr.header_bytes = sizeof(fhdr);
    fhdr.width        = w;
    fhdr.height       = h;
    fhdr.bits_in      = 16U;
    fhdr.black_level  = g_slots[0].black ? g_slots[0].black : 512U;
    fhdr.cfa_phase    = 0U;
    fhdr.codec_id     = (uint8_t)S5RV_CODEC_RAW16;
    fhdr.rec_mode     = (uint8_t)S5RV_REC_BURST;
    fhdr.crop_id      = (uint8_t)S5RV_CROP_FULL;
    fhdr.cntvct_hz    = 24000000U;
    fhdr.p2m_ctl      = 0x300U;
    fhdr.p2m_ofs      = fhdr.black_level;
    fhdr.flags        = S5RV_FLAG_TAP_SRO0_BIN;
    fhdr.start_ticks  = lantern_cntvct();
    fhdr.fps_num      = 24000U;
    fhdr.fps_den      = 1001U;
    fhdr.header_crc32 = s5rv_crc32(&fhdr, sizeof(fhdr) - 4U);

    uint64_t total_written = 0ULL;
    uint32_t frames_out = 0U;
    int rc = write_out_bytes(to_ssd, sd_fd, &fhdr, sizeof(fhdr));
    if (rc == 0) total_written += sizeof(fhdr);

    /* Frame 0: In-camera merged result */
    if (rc == 0) {
        s5rv_frame_hdr_t fr;
        memset(&fr, 0, sizeof(fr));
        fr.magic         = S5RV_FRAME_MAGIC;
        fr.seq           = frames_out++;
        fr.ticks         = lantern_cntvct();
        fr.payload_bytes = (uint32_t)frame_bytes;
        fr.header_crc32  = s5rv_crc32(&fr, sizeof(fr) - 4U);
        rc = write_out_bytes(to_ssd, sd_fd, &fr, sizeof(fr));
        if (rc == 0) rc = write_out_bytes(to_ssd, sd_fd, merged, frame_bytes);
        if (rc == 0) total_written += sizeof(fr) + frame_bytes;
    }

    /* Optional Frames 1..N: original captured stack frames for Studio multi-scale merge */
    if (rc == 0 && g_save_source_stack) {
        for (uint32_t i = 0; i < g_count && rc == 0; i++) {
            s5rv_frame_hdr_t fr;
            memset(&fr, 0, sizeof(fr));
            fr.magic         = S5RV_FRAME_MAGIC;
            fr.seq           = frames_out++;
            fr.ticks         = lantern_cntvct();
            fr.payload_bytes = (uint32_t)frame_bytes;
            fr.header_crc32  = s5rv_crc32(&fr, sizeof(fr) - 4U);
            rc = write_out_bytes(to_ssd, sd_fd, &fr, sizeof(fr));
            if (rc == 0) {
                if (g_slots[i].stride == w * 2U) {
                    rc = write_out_bytes(to_ssd, sd_fd, g_slots[i].buf, frame_bytes);
                } else {
                    for (uint32_t row = 0; row < h && rc == 0; row++) {
                        rc = write_out_bytes(to_ssd, sd_fd,
                                             g_slots[i].buf + (size_t)row * g_slots[i].stride,
                                             (size_t)w * 2U);
                    }
                }
            }
            if (rc == 0) total_written += sizeof(fr) + frame_bytes;
        }
    }

    if (rc == 0) {
        s5rv_end_hdr_t end;
        memset(&end, 0, sizeof(end));
        end.magic        = S5RV_END_MAGIC;
        end.frame_count  = frames_out;
        end.total_bytes  = total_written;
        end.end_ticks    = lantern_cntvct();
        end.footer_crc32 = s5rv_crc32(&end, sizeof(end) - 4U);
        rc = write_out_bytes(to_ssd, sd_fd, &end, sizeof(end));
    }

    if (to_ssd) {
        if (rc) kern_exfat_fail_raw(rc);
        int crc = kern_exfat_close_clip();
        if (rc == 0) rc = crc;
    } else {
        if (!rc) rc = kern_broker_file_sync(sd_fd);
        int close_rc = kern_broker_file_close(sd_fd);
        if (!rc) rc = close_rc;
    }

    if (rc != 0) {
        snprintf(g_msg, sizeof(g_msg), "Save failed (rc=%d).", rc);
        g_msg_col = LCOL_CRIMSON;
    } else {
        snprintf(g_msg, sizeof(g_msg), "Saved %s (%u frame%s, %s)!",
                 fname, (unsigned)frames_out, frames_out == 1U ? "" : "s",
                 to_ssd ? "SSD" : "SD");
        g_msg_col = LCOL_MINT;
    }
    lantern_log_printf("COMP: %s\n", g_msg);
}

static void comp_poll_exposure(bool *changed)
{
    uint32_t ss = 0U, av = 0U;
    (void)kern_inst_camera_exposure(&ss, &av);
    uint32_t iso = kern_inst_camera_iso();
    if (ss != g_last_ss || av != g_last_av || (iso != 0U && iso != g_last_iso)) {
        g_last_ss = ss;
        g_last_av = av;
        if (iso != 0U) g_last_iso = iso;
        if (changed) *changed = true;
    }
}

static int comp_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    g_svc->disp_acquire(NULL, NULL);
    /* Other modules reuse the capture pool between launches. */
    g_count = 0;
    memset(g_slots, 0, sizeof(g_slots));
    g_status = MOD_RUNNING;
    g_view = COMP_VIEW_LIVE;
    g_save_to_ssd = kern_ssd_rtos_mounted() ? 1U : 0U;
    g_msg[0] = '\0';
    g_last_ss = 0U; g_last_av = 0U; g_last_iso = 0U;
    comp_poll_exposure(NULL);
    kern_input_raw_exposure(LB_EXPO_ISO);
    draw_ui(NULL);
    return 0;
}

static bool comp_tick(void)
{
    lantern_input_ev_t ev;
    bool dirty = false;
    while (g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        unsigned btn = ev.btn;
        dirty = true;

        if (btn == LBTN_Q) {
            kern_input_raw_exposure(LB_EXPO_OFF);
            g_status = MOD_IDLE;
            return false;
        }
        if (btn == LBTN_DISP) {
            g_view = (g_view == COMP_VIEW_LIVE) ? COMP_VIEW_MENU : COMP_VIEW_LIVE;
            kern_input_raw_exposure(g_view == COMP_VIEW_LIVE ? LB_EXPO_ISO : LB_EXPO_OFF);
            continue;
        }

        if (g_view == COMP_VIEW_LIVE) {
            if (btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
                capture_one_frame();
            } else if (btn == LBTN_PLAY) {
                merge_and_save();
            } else if (btn == LBTN_LEFT || btn == LBTN_RIGHT) {
                g_mode = (uint8_t)((g_mode + 1U) % COMP_MODE_COUNT);
                snprintf(g_msg, sizeof(g_msg), "Mode: %s",
                         g_mode == COMP_MODE_FOCUS_STACK ? "Focus Stacking" : "HDR Exposure Merge");
                g_msg_col = LCOL_OFFWHITE;
            } else if (btn == LBTN_UP) {
                g_count = 0U;
                snprintf(g_msg, sizeof(g_msg), "Cleared frame stack.");
                g_msg_col = LCOL_OFFWHITE;
            }
            continue;
        }

        if (btn == LBTN_UP) {
            g_row = (g_row == 0U) ? (COMP_ROW_COUNT - 1U) : (g_row - 1U);
        } else if (btn == LBTN_DOWN) {
            g_row = (g_row + 1U) % COMP_ROW_COUNT;
        } else if (btn == LBTN_LEFT || btn == LBTN_RIGHT) {
            if (g_row == COMP_ROW_MODE)            g_mode = (uint8_t)((g_mode + 1U) % COMP_MODE_COUNT);
            else if (g_row == COMP_ROW_SAVE_STACK) g_save_source_stack ^= 1U;
            else if (g_row == COMP_ROW_DEST)       g_save_to_ssd ^= 1U;
        } else if (btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
            switch (g_row) {
                case COMP_ROW_MODE:       g_mode = (uint8_t)((g_mode + 1U) % COMP_MODE_COUNT); break;
                case COMP_ROW_SAVE_STACK: g_save_source_stack ^= 1U; break;
                case COMP_ROW_DEST:       g_save_to_ssd ^= 1U; break;
                case COMP_ROW_CAPTURE:    capture_one_frame(); break;
                case COMP_ROW_MERGE:      merge_and_save(); break;
                case COMP_ROW_CLEAR:
                    g_count = 0U;
                    snprintf(g_msg, sizeof(g_msg), "Cleared frame stack.");
                    g_msg_col = LCOL_OFFWHITE;
                    break;
            }
        }
    }

    if (g_view == COMP_VIEW_LIVE) comp_poll_exposure(&dirty);
    if (dirty) draw_ui(NULL);
    return true;
}

static int comp_request_stop(void)
{
    kern_input_raw_exposure(LB_EXPO_OFF);
    g_status = MOD_IDLE;
    return 0;
}

static mod_status_t comp_get_status(void) { return g_status; }
static const char  *comp_get_summary(void) { return "Focus Stack & HDR"; }

static void comp_release(void)
{
    kern_input_raw_exposure(LB_EXPO_OFF);
    if (g_svc) g_svc->disp_release();
    g_status = MOD_IDLE;
}

const lantern_module_t g_mod_comp = {
    .id            = 10U,
    .name          = "Comp. Photo",
    .category      = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0U,
    .min_abi_minor = 1U,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT |
                     LANTERN_SVC_FILE_READ | LANTERN_SVC_FILE_WRITE | LANTERN_SVC_SETTINGS,
    .start         = comp_start,
    .tick          = comp_tick,
    .request_stop  = comp_request_stop,
    .get_status    = comp_get_status,
    .get_summary   = comp_get_summary,
    .release       = comp_release,
};
