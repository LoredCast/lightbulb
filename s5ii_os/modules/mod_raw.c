/*
 * Lumix Lightbulb OS — Dedicated Direct RAW Video Module (modules/mod_raw.c)
 *
 * Lives on its own top-level [ RAW VIDEO ] Home Screen tab so filmmakers have
 * 1-click access to all Direct Internal Bayer RAW tools:
 *   - Direct RAW Recording (STREAM / BURST) with Flicker-Free Transparent
 *     Live-View Cinema REC HUD (top/bottom bars only; unobstructed center!)
 *   - High-Compression Lossy RAW (LOG7 5:1 HQ, LOG6 6:1 Compact), LOG8_DPCM,
 *     LOG8_RAW, Hardware 12-bit Packed (HW12P), LOSSLESS12, LOG9, RAW12P/16
 *   - Hardware Aspect Crop on SRO0_P2M (1080P / 2.39:1 / 16:9 / FULL)
 *   - Live 5-Pass SD Card Speed & 64 MiB Sustained Endurance Test with
 *     plain-English Card Verdict & Mode Readiness Checklist
 *   - RAW Diagnostics (1-Frame Tap, HW 12-Bit Packing Probe, Sensor Probe)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_mod.h"
#include "lantern_raw.h"
extern void kern_disp_set_force_full(bool full);

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status = MOD_IDLE;
static char g_summary[96] = "Direct Bayer RAW: 5:1/6:1 Lossy, HW12P, Live HUD & 64M SD Test";

static int     g_sel         = 0; /* 0=REC, 1=MODE, 2=CODEC, 3=CROP, 4=AUDIO, 5=SD_BENCH, 6=DIAG */
static uint8_t g_rec_mode    = S5RV_REC_STREAM;
static uint8_t g_rec_codec   = S5RV_CODEC_LOG7_DPCM; /* Default: 5:1 Lossy HQ (fast + V30!) */
static uint8_t g_rec_crop    = S5RV_CROP_1080P;      /* Default: 1080P (guaranteed 24p on V30!) */
static uint8_t g_rec_audio   = 1U;                   /* Default: ON (synced 48 kHz 16-bit WAV) */
static uint8_t g_diag_sel    = 0; /* 0=1-Frame Tap, 1=HW Packing Probe, 2=Sensor, 3=Audio-In */

static bool g_show_sd_card   = false;
static bool g_have_bench     = false;
static bool g_have_rec       = false;
static bool g_have_diag      = false;
static uint8_t g_last_status_kind = 0; /* 0=tip, 1=rec, 2=diag, 3=bench */
static lantern_sd_bench_result_t g_bench;
static lantern_raw_rec_result_t  g_rec;
static char g_diag_msg[96];

/* Order codecs in user-friendly filmmaker progression */
static const uint8_t k_codec_order[S5RV_CODEC_COUNT] = {
    S5RV_CODEC_LOG7_DPCM,   /* 5:1 Lossy HQ (recommended V30 24p) */
    S5RV_CODEC_LOG6_DPCM,   /* 6:1 Compact Lossy (smallest files) */
    S5RV_CODEC_LOG8_DPCM,   /* 4:1 Log-RAW HQ (70 dB) */
    S5RV_CODEC_LOG8_RAW,    /* Ultra-fast 8-bit Log (no DPCM) */
    S5RV_CODEC_HW12P,       /* Hardware 12-bit packed (0 ms CPU!) */
    S5RV_CODEC_LOSSLESS12,  /* Bit-exact 12-bit DPCM */
    S5RV_CODEC_LOG9_DPCM,   /* 9-bit 1:1 shadows */
    S5RV_CODEC_RAW12P,      /* Uncompressed 12-bit packed */
    S5RV_CODEC_RAW16,       /* Uncompressed 16-bit */
};

static uint32_t codec_order_idx(uint8_t c)
{
    for (uint32_t i = 0; i < S5RV_CODEC_COUNT; i++) {
        if (k_codec_order[i] == c) return i;
    }
    return 0U;
}

static const char *codec_friendly_label(uint8_t c)
{
    switch ((s5rv_codec_t)c) {
        case S5RV_CODEC_LOG7_DPCM:  return "LOG7 5:1 HQ (V30)";
        case S5RV_CODEC_LOG6_DPCM:  return "LOG6 6:1 COMPACT";
        case S5RV_CODEC_LOG8_DPCM:  return "LOG8 4:1 HQ";
        case S5RV_CODEC_LOG8_RAW:   return "LOG8 FAST";
        case S5RV_CODEC_HW12P:      return "HW12P 12-BIT";
        case S5RV_CODEC_LOSSLESS12: return "LOSSLESS 12-BIT";
        case S5RV_CODEC_LOG9_DPCM:  return "LOG9 1:1 SHADOWS";
        case S5RV_CODEC_RAW12P:     return "RAW12P UNCOMP";
        case S5RV_CODEC_RAW16:      return "RAW16 UNCOMP";
        default:                    return "UNKNOWN";
    }
}

static const char *crop_friendly_label(uint8_t crop)
{
    switch ((s5rv_crop_t)crop) {
        case S5RV_CROP_1080P: return "1080P (24p V30)";
        case S5RV_CROP_239:   return "2.39:1 SCOPE";
        case S5RV_CROP_16_9:  return "16:9 WIDE";
        case S5RV_CROP_FULL:  return "FULL 3:2 OG";
        default:              return "FULL 3:2 OG";
    }
}

/* Rough 24p bitrate estimate in MB/s for live on-screen guidance */
static uint32_t est_mbps_24p(uint8_t codec, uint8_t crop)
{
    /* Approximate megapixels on 3K live-view sensor */
    uint32_t mp_x10 = 59U; /* FULL 2984x1992 = 5.9 MP */
    if (crop == S5RV_CROP_1080P)      mp_x10 = 21U; /* 1920x1080 = 2.07 MP */
    else if (crop == S5RV_CROP_239)   mp_x10 = 37U; /* 2984x1248 = 3.72 MP */
    else if (crop == S5RV_CROP_16_9)  mp_x10 = 50U; /* 2984x1678 = 5.01 MP */

    /* Approximate bits/pixel * 10 */
    uint32_t bpp_x10 = 41U;
    switch ((s5rv_codec_t)codec) {
        case S5RV_CODEC_LOG6_DPCM:  bpp_x10 = 27U; break;
        case S5RV_CODEC_LOG7_DPCM:  bpp_x10 = 33U; break;
        case S5RV_CODEC_LOG8_DPCM:  bpp_x10 = 41U; break;
        case S5RV_CODEC_LOG9_DPCM:  bpp_x10 = 50U; break;
        case S5RV_CODEC_LOSSLESS12: bpp_x10 = 60U; break;
        case S5RV_CODEC_LOG8_RAW:   bpp_x10 = 80U; break;
        case S5RV_CODEC_RAW12P:
        case S5RV_CODEC_HW12P:      bpp_x10 = 120U; break;
        case S5RV_CODEC_RAW16:      bpp_x10 = 160U; break;
        default: break;
    }
    /* MB/s = (mp_x10 / 10) * (bpp_x10 / 80) * 24 = (mp_x10 * bpp_x10 * 3) / 100 */
    return (mp_x10 * bpp_x10 * 3U) / 100U;
}

static void raw_refresh_summary(void)
{
    if (g_have_rec) {
        snprintf(g_summary, sizeof(g_summary), "Last: %u f @ %u.%u fps (%s) -> %s",
                 (unsigned)g_rec.frames_recorded,
                 (unsigned)(g_rec.fps_x10 / 10U), (unsigned)(g_rec.fps_x10 % 10U),
                 s5rv_codec_name((s5rv_codec_t)g_rec.codec_id),
                 g_rec.clip_path[0] ? g_rec.clip_path : "RAW.BIN");
    } else if (g_have_bench) {
        snprintf(g_summary, sizeof(g_summary), "SD Sustained: %u.%u MB/s (64M:%u.%u) | %s %s",
                 (unsigned)(g_bench.mbps_x10 / 10U), (unsigned)(g_bench.mbps_x10 % 10U),
                 (unsigned)(g_bench.sustained_64m_mbps_x10 / 10U), (unsigned)(g_bench.sustained_64m_mbps_x10 % 10U),
                 s5rv_codec_name((s5rv_codec_t)g_rec_codec),
                 s5rv_crop_name((s5rv_crop_t)g_rec_crop));
    } else {
        snprintf(g_summary, sizeof(g_summary), "Ready: %s | %s | %s (est ~%u MB/s)",
                 s5rv_rec_mode_name((s5rv_rec_mode_t)g_rec_mode),
                 s5rv_codec_name((s5rv_codec_t)g_rec_codec),
                 s5rv_crop_name((s5rv_crop_t)g_rec_crop),
                 (unsigned)est_mbps_24p(g_rec_codec, g_rec_crop));
    }
}

/* ============================================================================
 * Flicker-Free Transparent Live-View Cinema REC HUD
 * Center (y=44..436) is LCOL_TRANSP (0xFA) so camera live view is 100% clear!
 * ============================================================================ */
static void raw_draw_rec_hud(const lantern_raw_rec_progress_t *prog, bool init_clear)
{
    if (!g_svc) return;
    if (init_clear) {
        /* Make the entire live-view window transparent ONCE!
         * Open Gate (FULL) has NO black bars — full 3:2 live view visible edge-to-edge! */
        kern_disp_set_force_full(true);
        g_svc->disp_clear(LCOL_TRANSP);
        if (g_rec_crop == S5RV_CROP_239) {
            g_svc->disp_fill_rect(0, 90, 720, 1, LCOL_DIM_GRAY);
            g_svc->disp_fill_rect(0, 390, 720, 1, LCOL_DIM_GRAY);
        } else if (g_rec_crop == S5RV_CROP_16_9) {
            g_svc->disp_fill_rect(0, 38, 720, 1, LCOL_DIM_GRAY);
            g_svc->disp_fill_rect(0, 442, 720, 1, LCOL_DIM_GRAY);
        }
    }

    uint32_t frames  = prog ? prog->frames : 0U;
    /* Frames lost either way: no frame in time (dropped) or a frame skipped while encoding (overrun). */
    uint32_t dropped = prog ? prog->dropped + prog->overruns : 0U;
    uint32_t ms      = prog ? prog->elapsed_ms : 0U;
    uint32_t fps10   = prog ? prog->fps_x10 : 0U;
    uint32_t enc_ms  = prog ? (prog->last_enc_us / 1000U) : 0U;
    uint32_t mbps10  = prog ? prog->sd_mbps_x10 : 0U;
    uint32_t sen_hz  = prog ? prog->sensor_hz_x100 : 0U;
    uint16_t clip10  = prog ? prog->clip_pct_x10 : 0U;
    uint16_t rem_s   = prog ? prog->rem_sec : 0U;
    uint8_t  seg_i   = prog ? prog->segment_idx : 0U;
    bool     flush   = (prog && prog->phase == 1U);

    uint32_t sec = ms / 1000U;
    uint32_t mm  = (sec / 60U) % 100U;
    uint32_t ss  = sec % 60U;

    /* --- Bold Semi-Transparent Top Cinema Strip (y=0..34, 50% dark tint so Open Gate stays visible!) --- */
    g_svc->disp_fill_rect(0, 0, 720, 34, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 34, 720, 1, flush ? LCOL_YELLOW : LCOL_RED);

    bool blink = ((ms / 400U) & 1U) == 0U;
    if (flush) {
        g_svc->disp_fill_rect(12, 10, 14, 14, LCOL_YELLOW);
        g_svc->disp_draw_text_ex(34, 9, "FLS", LCOL_YELLOW, LCOL_TRANSP, 2, 2);
    } else {
        g_svc->disp_fill_rect(12, 10, 14, 14, blink ? LCOL_RED : LCOL_WINE);
        g_svc->disp_draw_text_ex(34, 9, "REC", LCOL_RED, LCOL_TRANSP, 2, 2);
    }

    char top_mid[40];
    if (seg_i > 0U) {
        snprintf(top_mid, sizeof(top_mid), "%02u:%02u %u.%uF S%u %u.%uHz",
                 (unsigned)mm, (unsigned)ss,
                 (unsigned)(fps10 / 10U), (unsigned)(fps10 % 10U),
                 (unsigned)(seg_i + 1U),
                 (unsigned)(sen_hz / 100U), (unsigned)((sen_hz % 100U) / 10U));
    } else {
        snprintf(top_mid, sizeof(top_mid), "%02u:%02u F%04u %u.%ufps",
                 (unsigned)mm, (unsigned)ss, (unsigned)frames,
                 (unsigned)(fps10 / 10U), (unsigned)(fps10 % 10U));
    }
    uint8_t fps_col = (fps10 == 0U) ? LCOL_WHITE :
                      (fps10 >= 230U) ? LCOL_GREEN :
                      (fps10 >= 150U) ? LCOL_YELLOW : LCOL_ORANGE;
    g_svc->disp_draw_text_ex(94, 9, top_mid, fps_col, LCOL_TRANSP, 2, 2);

    /* Live Internal/Ext Mic VU Meter (top-middle-right, x=416..534, log-dBFS -54..0 dB) */
    if (prog && prog->audio_active && prog->audio_full) {
        /* The WAV stopped here: the video goes on without sound. */
        g_svc->disp_fill_rect(416, 9, 118, 16, LCOL_SHADE50);
        g_svc->disp_draw_text_ex(416, 9, "M:FULL", LCOL_RED, LCOL_TRANSP, 2, 2);
    } else if ((prog && prog->audio_active) || (!prog && g_rec_audio)) {
        uint8_t vpct = prog ? prog->audio_peak_pct : 0U;
        /* M turns yellow in the last 30 s of audio buffer. */
        bool aud_low = prog && prog->audio_rem_sec != 0xFFFFU && prog->audio_rem_sec < 30U;
        g_svc->disp_draw_text_ex(416, 9, "M", aud_low ? LCOL_YELLOW : LCOL_OFFWHITE, LCOL_TRANSP, 2, 2);
        int vx = 438, vy = 10, vw = 96, vh = 14;
        g_svc->disp_fill_rect(vx, vy, vw, vh, LCOL_BLACK);
        g_svc->disp_draw_rect(vx, vy, vw, vh, LCOL_DIM_GRAY);
        int fill = ((int)vpct * (vw - 4)) / 100;
        if (fill > vw - 4) fill = vw - 4;
        if (fill > 0) {
            uint8_t vcol = (vpct >= 88U) ? LCOL_RED :
                           (vpct >= 72U) ? LCOL_YELLOW : LCOL_GREEN;
            g_svc->disp_fill_rect(vx + 2, vy + 2, fill, vh - 4, vcol);
        }
    } else if (g_rec_audio) {
        g_svc->disp_draw_text_ex(432, 9, "M:---", LCOL_DIM_GRAY, LCOL_TRANSP, 2, 2);
    }

    /* True-RAW Highlight Clip Indicator (top-right) */
    char clip_s[16];
    snprintf(clip_s, sizeof(clip_s), "CLP:%u.%u%%", (unsigned)(clip10 / 10U), (unsigned)(clip10 % 10U));
    uint8_t clip_col = (clip10 >= 20U) ? LCOL_RED : (clip10 >= 5U) ? LCOL_YELLOW : LCOL_OFFWHITE;
    g_svc->disp_draw_text_ex(548, 9, clip_s, clip_col, LCOL_TRANSP, 2, 2);

    /* --- Bold Semi-Transparent Bottom Status Strip (y=446..480) + True-RAW Mini Histogram --- */
    g_svc->disp_fill_rect(0, 446, 720, 34, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 445, 720, 1, LCOL_DIM_GRAY);
    g_svc->disp_draw_text_ex(12, 455, "SET: STOP REC", LCOL_WHITE, LCOL_TRANSP, 2, 2);
    char rem_buf[12];
    if (!prog || rem_s == 0xFFFFU) {
        snprintf(rem_buf, sizeof(rem_buf), "--:--");
    } else if (rem_s >= 6000U) {
        snprintf(rem_buf, sizeof(rem_buf), ">99m");
    } else {
        snprintf(rem_buf, sizeof(rem_buf), "-%02u:%02u",
                 (unsigned)(rem_s / 60U), (unsigned)(rem_s % 60U));
    }
    char bot[32];
    snprintf(bot, sizeof(bot), "%u.%uM/s %s D%u",
             (unsigned)(mbps10 / 10U), (unsigned)(mbps10 % 10U),
             rem_buf, (unsigned)dropped);
    g_svc->disp_draw_text_ex(240, 455, bot, dropped ? LCOL_ORANGE : LCOL_OFFWHITE, LCOL_TRANSP, 2, 2);

    /* 16-bin live monochrome true-RAW histogram (x=594..708, y=450..474) */
    int hx = 594, hy = 450, hw = 114, hh = 24;
    g_svc->disp_fill_rect(hx, hy, hw, hh, LCOL_BLACK);
    g_svc->disp_draw_rect(hx, hy, hw, hh, LCOL_DIM_GRAY);
    if (prog) {
        for (int b = 0; b < 16; b++) {
            int bh = (int)prog->hist16[b];
            if (bh > 22) bh = 22;
            if (bh > 0) {
                uint8_t bcol = (b >= 14 && clip10 >= 5U) ? LCOL_RED : LCOL_OFFWHITE;
                g_svc->disp_fill_rect(hx + 2 + b * 7, hy + 23 - bh, 5, bh, bcol);
            }
        }
    }

    g_svc->disp_commit();
    if (init_clear) {
        /* Subsequent HUD ticks blit ONLY the 56 dirty HUD rows (< 0.3 ms!) */
        kern_disp_set_force_full(false);
    }
}

static bool raw_rec_progress_cb(const lantern_raw_rec_progress_t *prog, void *ctx)
{
    (void)ctx;
    raw_draw_rec_hud(prog, false);
    return true;
}

/* ============================================================================
 * 5-Pass SD Card Speed & 64 MiB Sustained Endurance Progress + Verdict Screen
 * ============================================================================ */
typedef struct {
    uint32_t done_mbps10[5];
    bool     done_flag[5];
} raw_sd_prog_t;

static void raw_sd_progress_cb(uint32_t pass_idx, uint32_t pass_total,
                               const char *chunk_label, uint32_t mbps_x10,
                               bool finished_pass, void *ctx)
{
    if (!g_svc || !ctx) return;
    raw_sd_prog_t *st = (raw_sd_prog_t *)ctx;
    if (finished_pass && pass_idx < 5U) {
        st->done_mbps10[pass_idx] = mbps_x10;
        st->done_flag[pass_idx]   = true;
    }

    const lantern_theme_t *th = g_svc->get_theme ? g_svc->get_theme() : NULL;
    uint8_t bg  = th ? th->bg : LCOL_BLACK;
    uint8_t fg  = th ? th->fg : LCOL_WHITE;
    uint8_t dim = th ? th->fg_dim : LCOL_DIM_GRAY;
    uint8_t acc = th ? th->accent : LCOL_CYAN;
    uint8_t ok  = th ? th->ok : LCOL_GREEN;
    uint8_t brd = th ? th->border : LCOL_DIM_GRAY;
    uint8_t pnl = th ? th->panel_bg : LCOL_BLACK;

    g_svc->disp_clear(bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_fill_rect(0, 48, 720, 2, acc);
    g_svc->disp_draw_text_ex(18, 15, "SD SPEED TEST (64M)", fg, LCOL_TRANSP, 2, 2);

    char hdr[40];
    snprintf(hdr, sizeof(hdr), "PASS %u/%u: %s WRITE...",
             (unsigned)(pass_idx + 1U), (unsigned)pass_total,
             chunk_label ? chunk_label : "");
    g_svc->disp_draw_text_ex(24, 64, hdr, acc, LCOL_TRANSP, 2, 2);

    /* Overall progress bar */
    uint32_t done_cnt = 0;
    for (uint32_t i = 0; i < 5U; i++) if (st->done_flag[i]) done_cnt++;
    int fill_w = (int)((done_cnt * 668U) / 5U);
    if (!finished_pass && fill_w < 600) fill_w += 54;
    g_svc->disp_fill_rect(24, 96, 672, 22, pnl);
    g_svc->disp_draw_rect(24, 96, 672, 22, brd);
    if (fill_w > 0) g_svc->disp_fill_rect(26, 98, fill_w, 18, acc);

    static const char *const k_lbls[5] = {
        "64K", "256K", "1M", "4M", "64M"
    };
    for (uint32_t i = 0; i < 5U; i++) {
        int y = 132 + (int)i * 56;
        g_svc->disp_fill_rect(24, y, 672, 48, pnl);
        g_svc->disp_draw_rect(24, y, 672, 48, (i == pass_idx && !finished_pass) ? acc : brd);
        g_svc->disp_draw_text_ex(36, y + 16, k_lbls[i], fg, LCOL_TRANSP, 2, 2);
        if (st->done_flag[i]) {
            char sp[24];
            snprintf(sp, sizeof(sp), "%u.%u MB/s",
                     (unsigned)(st->done_mbps10[i] / 10U), (unsigned)(st->done_mbps10[i] % 10U));
            uint32_t bar_w = (st->done_mbps10[i] * 320U) / 1000U;
            if (bar_w > 320U) bar_w = 320U;
            uint8_t bc = (st->done_mbps10[i] >= 320U) ? ok :
                         (st->done_mbps10[i] >= 200U) ? LCOL_YELLOW : LCOL_RED;
            g_svc->disp_fill_rect(140, y + 14, (int)bar_w, 20, bc);
            g_svc->disp_draw_text_ex(492, y + 16, sp, bc, LCOL_TRANSP, 2, 2);
        } else if (i == pass_idx) {
            g_svc->disp_draw_text_ex(140, y + 16, "WRITING...", acc, LCOL_TRANSP, 2, 2);
        } else {
            g_svc->disp_draw_text_ex(140, y + 16, "WAITING", dim, LCOL_TRANSP, 2, 2);
        }
    }

    g_svc->disp_fill_rect(0, 434, 720, 46, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_draw_text_ex(24, 449, "64M PASS CHECKS SUSTAINED SPEED", dim, LCOL_TRANSP, 2, 2);
    g_svc->disp_commit();
}

static void raw_render_sd_verdict(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    uint32_t mbps10 = g_bench.mbps_x10;
    uint8_t grade_col = (mbps10 >= 500U) ? th->ok :
                        (mbps10 >= 320U) ? LCOL_GREEN :
                        (mbps10 >= 200U) ? LCOL_YELLOW : th->err;
    const char *grade_lbl = (mbps10 >= 1050U) ? "EXCELLENT (V90)" :
                            (mbps10 >= 500U)  ? "GREAT (V60)" :
                            (mbps10 >= 320U)  ? "GOOD (V30)" :
                            (mbps10 >= 200U)  ? "FAIR (BASIC)" : "TOO SLOW";

    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 2, grade_col);
    g_svc->disp_draw_text_ex(18, 15, "SD CARD VERDICT", th->fg, LCOL_TRANSP, 2, 2);

    /* Big Rating Banner (y=58..136) */
    g_svc->disp_fill_rect(18, 58, 684, 76, th->panel_bg);
    g_svc->disp_draw_rect(18, 58, 684, 76, grade_col);
    g_svc->disp_draw_rect(19, 59, 682, 74, grade_col);
    g_svc->disp_draw_text_ex(32, 70, grade_lbl, grade_col, LCOL_TRANSP, 2, 2);

    char sp_big[24];
    snprintf(sp_big, sizeof(sp_big), "%u.%u MB/s", (unsigned)(mbps10 / 10U), (unsigned)(mbps10 % 10U));
    g_svc->disp_draw_text_ex(480, 70, sp_big, th->fg, LCOL_TRANSP, 2, 2);

    char sub[48];
    snprintf(sub, sizeof(sub), "64M:%u.%u TAIL:%u.%u MIN:%u.%u (%ums)",
             (unsigned)(g_bench.sustained_64m_mbps_x10 / 10U), (unsigned)(g_bench.sustained_64m_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_tail_mbps_x10 / 10U), (unsigned)(g_bench.sustained_tail_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_min_chunk_mbps_x10 / 10U), (unsigned)(g_bench.sustained_min_chunk_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_max_ms ? g_bench.sustained_max_ms : g_bench.max_chunk_ms));
    g_svc->disp_draw_text_ex(32, 106, sub, th->fg_dim, LCOL_TRANSP, 2, 2);

    /* Bold 16x16 Mode Readiness Checklist (6 clean 44px rows, y=144..408) */
    struct { const char *name; uint32_t need10; } modes[6] = {
        { "1080P LOG6/7  (21 MB/s)", 210U },
        { "2K OG LOG6/7  (27 MB/s)", 270U },
        { "3K 2.39 LOG6  (30 MB/s)", 300U },
        { "3K 2.39 LOG7  (37 MB/s)", 370U },
        { "2K OG LOSS12  (49 MB/s)", 490U },
        { "3K OG LOG6/7  (59 MB/s)", 590U },
    };
    for (int i = 0; i < 6; i++) {
        int y = 144 + i * 46;
        bool ok = (mbps10 >= modes[i].need10);
        g_svc->disp_fill_rect(18, y, 684, 40, th->panel_bg);
        g_svc->disp_draw_rect(18, y, 684, 40, ok ? th->ok : th->border);
        g_svc->disp_draw_text_ex(30, y + 12, ok ? "[ OK ]" : "[BRST]",
                                 ok ? th->ok : LCOL_YELLOW, LCOL_TRANSP, 2, 2);
        g_svc->disp_draw_text_ex(152, y + 12, modes[i].name, ok ? th->fg : th->fg_dim, LCOL_TRANSP, 2, 2);
    }

    g_svc->disp_fill_rect(0, 434, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 434, 720, 2, th->border);
    g_svc->disp_draw_text_ex(18, 449, "SAVED SDBENCH.TXT | Q/SET:BACK", th->fg, LCOL_TRANSP, 2, 2);
    g_svc->disp_commit();
}

static void raw_render(void)
{
    if (!g_svc) return;
    if (g_show_sd_card && g_have_bench) {
        raw_render_sd_verdict();
        return;
    }

    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);

    /* Header (y=0..50) */
    g_svc->disp_fill_rect(0, 0, 720, 50, th->header_bg);
    g_svc->disp_fill_rect(0, 50, 720, 2, th->accent);
    g_svc->disp_draw_text_ex(18, 16, "RAW VIDEO", th->fg, LCOL_TRANSP, 2, 2);

    uint32_t est = est_mbps_24p(g_rec_codec, g_rec_crop);
    char badge[24];
    if (g_rec_mode == S5RV_REC_BURST) {
        snprintf(badge, sizeof(badge), "BURST DDR");
    } else if (est <= 36U) {
        snprintf(badge, sizeof(badge), "~%uMB/s V30", (unsigned)est);
    } else if (est <= 60U) {
        snprintf(badge, sizeof(badge), "~%uMB/s V60", (unsigned)est);
    } else {
        snprintf(badge, sizeof(badge), "~%uMB/s V90", (unsigned)est);
    }
    uint8_t bcol = (g_rec_mode == S5RV_REC_BURST || est <= 36U) ? th->ok :
                   (est <= 60U) ? LCOL_YELLOW : LCOL_ORANGE;
    g_svc->disp_draw_text_ex(484, 16, badge, bcol, LCOL_TRANSP, 2, 2);

    static const char *const k_diag_lbl[4] = {
        "1-FRAME TAP",
        "HW 12B PROBE",
        "SENSOR PROBE",
        "AUDIO-IN PROBE",
    };

    char rows[7][44];
    snprintf(rows[0], sizeof(rows[0]), "START RAW RECORDING");
    snprintf(rows[1], sizeof(rows[1]), "MODE : < %s >",
             g_rec_mode == S5RV_REC_STREAM ? "STREAM (SD)" : "BURST (DDR)");
    snprintf(rows[2], sizeof(rows[2]), "CODEC: < %s >", codec_friendly_label(g_rec_codec));
    snprintf(rows[3], sizeof(rows[3]), "CROP : < %s >", crop_friendly_label(g_rec_crop));
    snprintf(rows[4], sizeof(rows[4]), "AUDIO: < %s >",
             g_rec_audio ? "ON (48k WAV)" : "OFF");
    if (g_have_bench) {
        snprintf(rows[5], sizeof(rows[5]), "SD SPEED: %u.%u MB/s (SET)",
                 (unsigned)(g_bench.mbps_x10 / 10U), (unsigned)(g_bench.mbps_x10 % 10U));
    } else {
        snprintf(rows[5], sizeof(rows[5]), "SD CARD SPEED TEST (64M)");
    }
    snprintf(rows[6], sizeof(rows[6]), "DIAG : < %s >", k_diag_lbl[g_diag_sel]);

    /* 7 Clean Bold 16x16 Rows (y=56..364, 40px tall each, 4px gap) */
    for (int i = 0; i < 7; i++) {
        int y = 56 + i * 44;
        bool sel = (i == g_sel);
        uint8_t rbg = sel ? ((i == 0) ? LCOL_CRIMSON : th->sel_bg) :
                            ((i == 0) ? LCOL_WINE : th->card_bg);
        uint8_t rfg = sel ? ((i == 0) ? LCOL_WHITE : th->sel_fg) :
                            ((i == 0) ? LCOL_WHITE : th->fg);
        uint8_t rbr = sel ? th->sel_border : ((i == 0) ? LCOL_RED : th->border);
        g_svc->disp_fill_rect(18, y, 684, 40, rbg);
        g_svc->disp_draw_rect(18, y, 684, 40, rbr);
        if (sel) g_svc->disp_draw_rect(19, y + 1, 682, 38, rbr);
        g_svc->disp_draw_text_ex(32, y + 12, rows[i], rfg, LCOL_TRANSP, 2, 2);
    }

    /* Single Clean Status Strip (y=372..424) — ALWAYS shows most recent action! */
    g_svc->disp_fill_rect(18, 372, 684, 52, th->panel_bg);
    g_svc->disp_draw_rect(18, 372, 684, 52, th->border);
    char stat[44];
    uint8_t scol = th->accent;
    if (g_last_status_kind == 2U && g_have_diag) {
        snprintf(stat, sizeof(stat), "%.41s", g_diag_msg);
        scol = (strstr(g_diag_msg, "ERR") || strstr(g_diag_msg, "FAIL")) ? th->err : th->ok;
    } else if (g_last_status_kind == 1U && g_have_rec) {
        snprintf(stat, sizeof(stat), "LAST:%uF %u.%ufps %u.%uM%s",
                 (unsigned)g_rec.frames_recorded,
                 (unsigned)(g_rec.fps_x10 / 10U), (unsigned)(g_rec.fps_x10 % 10U),
                 (unsigned)(g_rec.sd_mbps_x10 / 10U), (unsigned)(g_rec.sd_mbps_x10 % 10U),
                 g_rec.audio_bytes > 0U ? " +WAV" : "");
        scol = th->ok;
    } else if (g_have_diag) {
        snprintf(stat, sizeof(stat), "%.41s", g_diag_msg);
        scol = th->ok;
    } else {
        snprintf(stat, sizeof(stat), "TIP: 1080P + LOG6/7 = 24p V30");
    }
    g_svc->disp_draw_text_ex(30, 390, stat, scol, LCOL_TRANSP, 2, 2);

    /* Footer (y=434..480) */
    g_svc->disp_fill_rect(0, 434, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 434, 720, 2, th->border);
    g_svc->disp_draw_text_ex(18, 449, "U/D:Sel L/R:Opt SET:Go Q:Home", th->fg_dim, LCOL_TRANSP, 2, 2);
    g_svc->disp_commit();
}

static void raw_do_record(void)
{
    if (!g_svc || !g_svc->capture_raw_record) return;
    /* Switch immediately to the flicker-free transparent Live-View REC HUD! */
    raw_draw_rec_hud(NULL, true);

    lantern_raw_rec_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.codec_id           = g_rec_codec;
    cfg.crop_id            = g_rec_crop;
    cfg.rec_mode           = g_rec_mode;
    cfg.enable_payload_crc = (g_rec_mode == S5RV_REC_BURST) ? 1U : 0U;
    cfg.enable_audio       = g_rec_audio;
    cfg.max_frames         = 0U;

    memset(&g_rec, 0, sizeof(g_rec));
    (void)g_svc->capture_raw_record(&cfg, &g_rec, raw_rec_progress_cb, NULL);
    kern_disp_set_force_full(true);
    g_have_rec = true;
    g_last_status_kind = 1U;
    raw_refresh_summary();
}

static void raw_do_sd_bench(void)
{
    if (!g_svc || !g_svc->capture_sd_bench) return;
    raw_sd_prog_t pst;
    memset(&pst, 0, sizeof(pst));
    memset(&g_bench, 0, sizeof(g_bench));
    if (g_svc->capture_sd_bench_prog) {
        (void)g_svc->capture_sd_bench_prog(16U, &g_bench, raw_sd_progress_cb, &pst);
    } else {
        (void)g_svc->capture_sd_bench(16U, &g_bench);
    }
    g_have_bench       = true;
    g_show_sd_card     = true;
    g_last_status_kind = 3U;
    raw_refresh_summary();
}

static void raw_do_diag(void)
{
    if (!g_svc) return;
    /* Immediate on-screen feedback before running the diagnostic probe! */
    snprintf(g_diag_msg, sizeof(g_diag_msg), "RUNNING PROBE...");
    g_have_diag        = true;
    g_last_status_kind = 2U;
    raw_render();

    g_diag_msg[0] = '\0';
    if (g_diag_sel == 0 && g_svc->capture_raw_tap_1frame) {
        lantern_raw_tap_result_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_tap_1frame(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 1 && g_svc->capture_raw_fmt_probe) {
        lantern_raw_fmt_result_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_fmt_probe(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 2 && g_svc->capture_raw_probe_export) {
        lantern_raw_probe_summary_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_probe_export(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 3 && g_svc->capture_audio_in_probe) {
        (void)g_svc->capture_audio_in_probe(g_diag_msg, sizeof(g_diag_msg));
    }
    if (!g_diag_msg[0]) snprintf(g_diag_msg, sizeof(g_diag_msg), "DIAG COMPLETE");
    g_have_diag        = true;
    g_last_status_kind = 2U;
}

static int raw_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    if (!g_svc || !g_svc->disp_acquire || !g_svc->capture_raw_record) {
        g_status = MOD_FAILED;
        return -1;
    }
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    g_show_sd_card = false;
    raw_refresh_summary();
    raw_render();
    return 0;
}

static void cycle_option(int dir)
{
    if (g_sel == 1) {
        g_rec_mode = (uint8_t)((g_rec_mode + S5RV_REC_COUNT + (uint32_t)dir) % S5RV_REC_COUNT);
    } else if (g_sel == 2) {
        uint32_t idx = codec_order_idx(g_rec_codec);
        idx = (idx + S5RV_CODEC_COUNT + (uint32_t)dir) % S5RV_CODEC_COUNT;
        g_rec_codec = k_codec_order[idx];
    } else if (g_sel == 3) {
        g_rec_crop = (uint8_t)((g_rec_crop + S5RV_CROP_COUNT + (uint32_t)dir) % S5RV_CROP_COUNT);
    } else if (g_sel == 4) {
        g_rec_audio = g_rec_audio ? 0U : 1U;
    } else if (g_sel == 6) {
        g_diag_sel = (uint8_t)((g_diag_sel + 4U + (uint32_t)dir) % 4U);
    }
    raw_refresh_summary();
}

static bool raw_tick(void)
{
    if (!g_svc || g_status != MOD_RUNNING) return false;

    bool dirty = false;
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        dirty = true;
        if (g_show_sd_card) {
            g_show_sd_card = false;
            continue;
        }
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_UP:
                g_sel = (g_sel + 6) % 7;
                break;
            case LBTN_DOWN:
                g_sel = (g_sel + 1) % 7;
                break;
            case LBTN_LEFT:
                cycle_option(-1);
                break;
            case LBTN_RIGHT:
                cycle_option(1);
                break;
            case LBTN_Q:
            case LBTN_PLAY:
                g_status = g_have_rec ? MOD_RESULT_READY : MOD_IDLE;
                return false;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_sel == 0) raw_do_record();
                else if (g_sel == 5) raw_do_sd_bench();
                else if (g_sel == 6) raw_do_diag();
                else cycle_option(1);
                break;
            default:
                break;
        }
    }

    if (dirty) raw_render();
    return g_status == MOD_RUNNING;
}

static int raw_request_stop(void)
{
    g_status = g_have_rec ? MOD_RESULT_READY : MOD_IDLE;
    return 0;
}

static mod_status_t raw_get_status(void)  { return g_status; }
static const char  *raw_get_summary(void) { return g_summary; }

static void raw_release(void)
{
    if (g_svc && g_svc->disp_release) g_svc->disp_release();
    g_svc = NULL;
    if (g_status == MOD_RUNNING || g_status == MOD_STOPPING)
        g_status = g_have_rec ? MOD_RESULT_READY : MOD_IDLE;
}

const lantern_module_t g_mod_raw = {
    .id            = 5,
    .name          = "Direct RAW Video",
    .category      = LANTERN_MOD_CAT_RAW,
    .min_abi_major = 0,
    .min_abi_minor = 2,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_FILE_WRITE |
                     LANTERN_SVC_CAPTURE | LANTERN_SVC_JOBS,
    .start         = raw_start,
    .tick          = raw_tick,
    .request_stop  = raw_request_stop,
    .get_status    = raw_get_status,
    .get_summary   = raw_get_summary,
    .release       = raw_release,
};
