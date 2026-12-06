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

static int     g_sel         = 0; /* 0=REC, 1=MODE, 2=CODEC, 3=CROP, 4=SD_BENCH, 5=DIAG */
static uint8_t g_rec_mode    = S5RV_REC_STREAM;
static uint8_t g_rec_codec   = S5RV_CODEC_LOG7_DPCM; /* Default: 5:1 Lossy HQ (fast + V30!) */
static uint8_t g_rec_crop    = S5RV_CROP_1080P;      /* Default: 1080P (guaranteed 24p on V30!) */
static uint8_t g_diag_sel    = 0; /* 0=1-Frame Tap, 1=HW Packing Probe, 2=Sensor Probe */

static bool g_show_sd_card   = false;
static bool g_have_bench     = false;
static bool g_have_rec       = false;
static bool g_have_diag      = false;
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
        case S5RV_CODEC_LOG7_DPCM:  return "LOG7 5:1 LOSSY HQ (Recommended V30)";
        case S5RV_CODEC_LOG6_DPCM:  return "LOG6 6:1 COMPACT (Max Record Time)";
        case S5RV_CODEC_LOG8_DPCM:  return "LOG8 4:1 HQ (70dB Cinema Log-RAW)";
        case S5RV_CODEC_LOG8_RAW:   return "LOG8 FAST (No DPCM, Ultra-Fast CPU)";
        case S5RV_CODEC_HW12P:      return "HW12P 12-BIT (0ms CPU, Best BURST)";
        case S5RV_CODEC_LOSSLESS12: return "LOSSLESS12 (Bit-Exact 12-Bit)";
        case S5RV_CODEC_LOG9_DPCM:  return "LOG9 1:1 SHADOWS (77dB Archival)";
        case S5RV_CODEC_RAW12P:     return "RAW12P (Uncompressed 12-Bit)";
        case S5RV_CODEC_RAW16:      return "RAW16 (Uncompressed 16-Bit)";
        default:                    return "UNKNOWN";
    }
}

static const char *crop_friendly_label(uint8_t crop)
{
    switch ((s5rv_crop_t)crop) {
        case S5RV_CROP_1080P: return "1080P (1920x1080 - Fast 24p V30!)";
        case S5RV_CROP_239:   return "2.39:1 SCOPE (Cinema Wide, V30!)";
        case S5RV_CROP_16_9:  return "16:9 WIDE (Widescreen Crop)";
        case S5RV_CROP_FULL:  return "FULL SENSOR (Open Gate 3:2)";
        default:              return "FULL SENSOR";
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
    uint32_t dropped = prog ? prog->dropped : 0U;
    uint32_t ms      = prog ? prog->elapsed_ms : 0U;
    uint32_t fps10   = prog ? prog->fps_x10 : 0U;
    uint32_t enc_ms  = prog ? (prog->last_enc_us / 1000U) : 0U;
    uint32_t mbps10  = prog ? prog->sd_mbps_x10 : 0U;
    uint32_t mb_tot  = prog ? (uint32_t)(prog->bytes_written / 1048576ULL) : 0U;
    bool     flush   = (prog && prog->phase == 1U);

    uint32_t sec = ms / 1000U;
    uint32_t mm  = (sec / 60U) % 100U;
    uint32_t ss  = sec % 60U;

    /* --- Slim Semi-Transparent Top Cinema Strip (y=0..28, 50% dark tint so Open Gate stays visible!) --- */
    g_svc->disp_fill_rect(0, 0, 720, 28, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 28, 720, 1, flush ? LCOL_YELLOW : LCOL_RED);

    bool blink = ((ms / 400U) & 1U) == 0U;
    if (flush) {
        g_svc->disp_fill_rect(12, 8, 12, 12, LCOL_YELLOW);
        g_svc->disp_draw_text_ex(30, 6, "FLUSH", LCOL_YELLOW, LCOL_TRANSP, 1, 2);
    } else {
        g_svc->disp_fill_rect(12, 8, 12, 12, blink ? LCOL_RED : LCOL_WINE);
        g_svc->disp_draw_text_ex(30, 6, "REC", LCOL_RED, LCOL_TRANSP, 1, 2);
    }

    char top_mid[80];
    snprintf(top_mid, sizeof(top_mid), "%02u:%02u  F:%04u  %u.%uFPS  %s %s",
             (unsigned)mm, (unsigned)ss, (unsigned)frames,
             (unsigned)(fps10 / 10U), (unsigned)(fps10 % 10U),
             s5rv_codec_name((s5rv_codec_t)g_rec_codec),
             s5rv_crop_name((s5rv_crop_t)g_rec_crop));
    uint8_t fps_col = (fps10 == 0U) ? LCOL_WHITE :
                      (fps10 >= 230U) ? LCOL_GREEN :
                      (fps10 >= 150U) ? LCOL_YELLOW : LCOL_ORANGE;
    g_svc->disp_draw_text_ex(84, 6, top_mid, fps_col, LCOL_TRANSP, 1, 2);

    /* --- Slim Semi-Transparent Bottom Status Strip (y=452..480) --- */
    g_svc->disp_fill_rect(0, 452, 720, 28, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 451, 720, 1, LCOL_DIM_GRAY);
    char bot[96];
    snprintf(bot, sizeof(bot), "SET/DISP: STOP  |  SD:%u.%uMB/s %uMB  |  ENC:%ums  DROP:%u",
             (unsigned)(mbps10 / 10U), (unsigned)(mbps10 % 10U),
             (unsigned)mb_tot, (unsigned)enc_ms, (unsigned)dropped);
    g_svc->disp_draw_text_ex(12, 458, bot, dropped ? LCOL_ORANGE : LCOL_OFFWHITE, LCOL_TRANSP, 1, 2);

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
    g_svc->disp_draw_text_ex(16, 12, "SD CARD SPEED & 64M ENDURANCE TEST", fg, LCOL_TRANSP, 2, 2);

    char hdr[80];
    snprintf(hdr, sizeof(hdr), "Pass %u/%u: Testing %s write... (checks post-SLC speed!)",
             (unsigned)(pass_idx + 1U), (unsigned)pass_total,
             chunk_label ? chunk_label : "");
    g_svc->disp_draw_text_ex(24, 68, hdr, acc, LCOL_TRANSP, 1, 2);

    /* Overall progress bar */
    uint32_t done_cnt = 0;
    for (uint32_t i = 0; i < 5U; i++) if (st->done_flag[i]) done_cnt++;
    int fill_w = (int)((done_cnt * 668U) / 5U);
    if (!finished_pass && fill_w < 600) fill_w += 54;
    g_svc->disp_fill_rect(24, 102, 672, 24, pnl);
    g_svc->disp_draw_rect(24, 102, 672, 24, brd);
    if (fill_w > 0) g_svc->disp_fill_rect(26, 104, fill_w, 20, acc);

    static const char *const k_lbls[5] = {
        "1. 64K  Quick (16M)",
        "2. 256K Quick (16M)",
        "3. 1M   Quick (16M)",
        "4. 4M   Quick (16M)",
        "5. 64M  SUSTAINED  "
    };
    for (uint32_t i = 0; i < 5U; i++) {
        int y = 148 + (int)i * 48;
        g_svc->disp_fill_rect(24, y, 672, 40, pnl);
        g_svc->disp_draw_rect(24, y, 672, 40, (i == pass_idx && !finished_pass) ? acc : brd);
        g_svc->disp_draw_text_ex(36, y + 12, k_lbls[i], fg, LCOL_TRANSP, 1, 2);
        if (st->done_flag[i]) {
            char sp[32];
            snprintf(sp, sizeof(sp), "%u.%u MB/s",
                     (unsigned)(st->done_mbps10[i] / 10U), (unsigned)(st->done_mbps10[i] % 10U));
            uint32_t bar_w = (st->done_mbps10[i] * 260U) / 1000U;
            if (bar_w > 260U) bar_w = 260U;
            uint8_t bc = (st->done_mbps10[i] >= 320U) ? ok :
                         (st->done_mbps10[i] >= 200U) ? LCOL_YELLOW : LCOL_RED;
            g_svc->disp_fill_rect(250, y + 10, (int)bar_w, 20, bc);
            g_svc->disp_draw_text_ex(536, y + 12, sp, bc, LCOL_TRANSP, 1, 2);
        } else if (i == pass_idx) {
            g_svc->disp_draw_text_ex(250, y + 12, "Writing to SD card...", acc, LCOL_TRANSP, 1, 2);
        } else {
            g_svc->disp_draw_text_ex(250, y + 12, "Waiting...", dim, LCOL_TRANSP, 1, 2);
        }
    }

    g_svc->disp_fill_rect(0, 436, 720, 44, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_draw_text_ex(24, 450, "Pass 5 writes 64 MiB nonstop to catch SLC cache speed drops.", dim, LCOL_TRANSP, 1, 2);
    g_svc->disp_commit();
}

static void raw_render_sd_verdict(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    uint32_t mbps10 = g_bench.mbps_x10;
    uint8_t grade_col = (mbps10 >= 500U) ? th->ok :
                        (mbps10 >= 320U) ? LCOL_GREEN :
                        (mbps10 >= 200U) ? LCOL_YELLOW : th->err;
    const char *grade_lbl = (mbps10 >= 1050U) ? "EXCELLENT (V90+)" :
                            (mbps10 >= 500U)  ? "GREAT (V60+)" :
                            (mbps10 >= 320U)  ? "GOOD (V30 READY)" :
                            (mbps10 >= 200U)  ? "FAIR (BASIC)" : "TOO SLOW (BURST)";

    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 46, 720, 2, grade_col);
    g_svc->disp_draw_text_ex(16, 11, "SD CARD VERDICT (64M VERIFIED)", th->fg, LCOL_TRANSP, 2, 2);

    /* Big Rating Banner */
    g_svc->disp_fill_rect(18, 56, 684, 72, th->panel_bg);
    g_svc->disp_draw_rect(18, 56, 684, 72, grade_col);
    g_svc->disp_draw_rect(19, 57, 682, 70, grade_col);
    g_svc->disp_draw_text_ex(32, 64, grade_lbl, grade_col, LCOL_TRANSP, 2, 2);

    char sp_big[48];
    snprintf(sp_big, sizeof(sp_big), "%u.%u MB/s", (unsigned)(mbps10 / 10U), (unsigned)(mbps10 % 10U));
    g_svc->disp_draw_text_ex(470, 64, sp_big, th->fg, LCOL_TRANSP, 2, 2);

    char sub[96];
    snprintf(sub, sizeof(sub), "64M Avg:%u.%u  Post-SLC:%u.%u  Worst Chunk:%u.%u MB/s (%ums)",
             (unsigned)(g_bench.sustained_64m_mbps_x10 / 10U), (unsigned)(g_bench.sustained_64m_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_tail_mbps_x10 / 10U), (unsigned)(g_bench.sustained_tail_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_min_chunk_mbps_x10 / 10U), (unsigned)(g_bench.sustained_min_chunk_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_max_ms ? g_bench.sustained_max_ms : g_bench.max_chunk_ms));
    g_svc->disp_draw_text_ex(32, 102, sub, th->fg_dim, LCOL_TRANSP, 1, 2);

    /* What Your Card Can Record Checklist */
    g_svc->disp_draw_text_ex(22, 138, "WHAT THIS CARD CAN RECORD CONTINUOUSLY (24p):", th->accent, LCOL_TRANSP, 1, 2);
    struct { const char *name; uint32_t need10; } modes[6] = {
        { "1080P LOG6 6:1 / LOG7 5:1  (17-21 MB/s)", 210U },
        { "2K Open Gate LOG6 / LOG7   (22-27 MB/s)", 270U },
        { "3K 2.39:1 Scope LOG6 6:1   (30 MB/s)",    300U },
        { "3K 2.39:1 Scope LOG7 5:1   (37 MB/s)",    370U },
        { "2K Open Gate LOSSLESS 12b  (49 MB/s)",    490U },
        { "3K Open Gate LOG6/LOG7     (48-59 MB/s)", 590U },
    };
    for (int i = 0; i < 6; i++) {
        int y = 166 + i * 36;
        bool ok = (mbps10 >= modes[i].need10);
        g_svc->disp_fill_rect(18, y, 684, 30, th->panel_bg);
        g_svc->disp_draw_rect(18, y, 684, 30, ok ? th->ok : th->border);
        g_svc->disp_draw_text_ex(28, y + 7, ok ? "[  OK  ]" : "[BURST ]",
                                 ok ? th->ok : LCOL_YELLOW, LCOL_TRANSP, 1, 2);
        g_svc->disp_draw_text_ex(122, y + 7, modes[i].name, ok ? th->fg : th->fg_dim, LCOL_TRANSP, 1, 2);
    }

    /* Quick sweep summary strip */
    char sw[96];
    snprintf(sw, sizeof(sw), "Sweep: 64K:%u.%u  256K:%u.%u  1M:%u.%u  4M:%u.%u  64M:%u.%u MB/s",
             (unsigned)(g_bench.sweep_mbps_x10[0] / 10U), (unsigned)(g_bench.sweep_mbps_x10[0] % 10U),
             (unsigned)(g_bench.sweep_mbps_x10[1] / 10U), (unsigned)(g_bench.sweep_mbps_x10[1] % 10U),
             (unsigned)(g_bench.sweep_mbps_x10[2] / 10U), (unsigned)(g_bench.sweep_mbps_x10[2] % 10U),
             (unsigned)(g_bench.sweep_mbps_x10[3] / 10U), (unsigned)(g_bench.sweep_mbps_x10[3] % 10U),
             (unsigned)(g_bench.sustained_64m_mbps_x10 / 10U), (unsigned)(g_bench.sustained_64m_mbps_x10 % 10U));
    g_svc->disp_draw_text_ex(22, 396, sw, th->fg_dim, LCOL_TRANSP, 1, 2);

    g_svc->disp_fill_rect(0, 434, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 434, 720, 2, th->border);
    g_svc->disp_draw_text_ex(18, 449, "Saved \\DATA\\SDBENCH.TXT  |  SET/PLAY: Back to RAW Video", th->fg, LCOL_TRANSP, 1, 2);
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

    /* Header */
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 2, th->accent);
    g_svc->disp_draw_text_ex(16, 12, "DIRECT BAYER RAW VIDEO", th->fg, LCOL_TRANSP, 2, 2);

    uint32_t est = est_mbps_24p(g_rec_codec, g_rec_crop);
    char badge[32];
    if (g_rec_mode == S5RV_REC_BURST) {
        snprintf(badge, sizeof(badge), "BURST DDR");
    } else if (est <= 36U) {
        snprintf(badge, sizeof(badge), "~%uMB/s V30 OK", (unsigned)est);
    } else if (est <= 60U) {
        snprintf(badge, sizeof(badge), "~%uMB/s V60+", (unsigned)est);
    } else {
        snprintf(badge, sizeof(badge), "~%uMB/s V90+", (unsigned)est);
    }
    uint8_t bcol = (g_rec_mode == S5RV_REC_BURST || est <= 36U) ? th->ok :
                   (est <= 60U) ? LCOL_YELLOW : LCOL_ORANGE;
    g_svc->disp_fill_rect(510, 10, 194, 28, th->panel_bg);
    g_svc->disp_draw_rect(510, 10, 194, 28, bcol);
    g_svc->disp_draw_text_ex(522, 16, badge, bcol, LCOL_TRANSP, 1, 2);

    static const char *const k_diag_lbl[3] = {
        "1-Frame RAW Snapshot (-> RAWTEST.BIN)",
        "HW 12-Bit Packing Probe (-> RAWFMT.TXT)",
        "Read-Only Sensor Probe (-> RAWPROBE.TXT)",
    };

    char rows[6][92];
    snprintf(rows[0], sizeof(rows[0]), "START RAW RECORDING  [%s | %s | %s]",
             s5rv_rec_mode_name((s5rv_rec_mode_t)g_rec_mode),
             s5rv_codec_name((s5rv_codec_t)g_rec_codec),
             s5rv_crop_name((s5rv_crop_t)g_rec_crop));
    snprintf(rows[1], sizeof(rows[1]), "Mode  : < %s >",
             g_rec_mode == S5RV_REC_STREAM
                 ? "STREAM (Continuous to SD + Live HUD)"
                 : "BURST (Max-FPS DDR Ring, Any SD Card)");
    snprintf(rows[2], sizeof(rows[2]), "Codec : < %s >", codec_friendly_label(g_rec_codec));
    snprintf(rows[3], sizeof(rows[3]), "Crop  : < %s >", crop_friendly_label(g_rec_crop));
    if (g_have_bench) {
        snprintf(rows[4], sizeof(rows[4]), "SD Speed Test (64M): %u.%u MB/s sustained (SET to run/view)",
                 (unsigned)(g_bench.mbps_x10 / 10U), (unsigned)(g_bench.mbps_x10 % 10U));
    } else {
        snprintf(rows[4], sizeof(rows[4]), "SD Card Speed & 64M Endurance Test (Is my card OK?)");
    }
    snprintf(rows[5], sizeof(rows[5]), "Diag  : < %s >", k_diag_lbl[g_diag_sel]);

    for (int i = 0; i < 6; i++) {
        int y = 58 + i * 44;
        bool sel = (i == g_sel);
        uint8_t rbg = sel ? ((i == 0) ? LCOL_CRIMSON : th->sel_bg) :
                            ((i == 0) ? LCOL_WINE : th->card_bg);
        uint8_t rfg = sel ? ((i == 0) ? LCOL_WHITE : th->sel_fg) :
                            ((i == 0) ? LCOL_WHITE : th->fg);
        uint8_t rbr = sel ? th->sel_border : ((i == 0) ? LCOL_RED : th->border);
        g_svc->disp_fill_rect(18, y, 684, 38, rbg);
        g_svc->disp_draw_rect(18, y, 684, 38, rbr);
        if (sel) g_svc->disp_draw_rect(19, y + 1, 682, 36, rbr);
        g_svc->disp_draw_text_ex(28, y + 11, rows[i], rfg, LCOL_TRANSP, 1, 2);
    }

    /* Telemetry / Guidance Strip (y=328..424) */
    g_svc->disp_fill_rect(18, 328, 684, 96, th->panel_bg);
    g_svc->disp_draw_rect(18, 328, 684, 96, th->border);
    char t1[96], t2[96], t3[96];
    if (g_have_rec) {
        snprintf(t1, sizeof(t1), "LAST CLIP: %s (enc:%ums drop:%u)",
                 g_rec.detail, (unsigned)(g_rec.avg_enc_us / 1000U), (unsigned)g_rec.frames_dropped);
    } else {
        snprintf(t1, sizeof(t1), "TIP: Use 1080P or 2.39:1 + LOG7 5:1 / LOG6 6:1 for true 24p on V30!");
    }
    if (g_have_bench) {
        snprintf(t2, sizeof(t2), "SD BENCH : Sustained %u.%uMB/s (64M:%u.%u  Worst:%u.%uMB/s %ums)",
                 (unsigned)(g_bench.mbps_x10 / 10U), (unsigned)(g_bench.mbps_x10 % 10U),
                 (unsigned)(g_bench.sustained_64m_mbps_x10 / 10U), (unsigned)(g_bench.sustained_64m_mbps_x10 % 10U),
                 (unsigned)(g_bench.sustained_min_chunk_mbps_x10 / 10U), (unsigned)(g_bench.sustained_min_chunk_mbps_x10 % 10U),
                 (unsigned)g_bench.sustained_max_ms);
    } else {
        snprintf(t2, sizeof(t2), "LIVE HUD : Center clears transparently during REC so you can frame cleanly.");
    }
    if (g_have_diag) {
        snprintf(t3, sizeof(t3), "DIAG     : %s", g_diag_msg);
    } else {
        snprintf(t3, sizeof(t3), "EXPORT   : Open Lightbulb Studio -> RAW Video tab for playback & DaVinci DNG.");
    }
    g_svc->disp_draw_text_ex(28, 338, t1, g_have_rec ? th->ok : th->accent, LCOL_TRANSP, 1, 2);
    g_svc->disp_draw_text_ex(28, 366, t2, g_have_bench ? th->ok : th->fg_dim, LCOL_TRANSP, 1, 2);
    g_svc->disp_draw_text_ex(28, 394, t3, g_have_diag ? th->ok : th->fg_dim, LCOL_TRANSP, 1, 2);

    /* Footer */
    g_svc->disp_fill_rect(0, 434, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 434, 720, 2, th->border);
    g_svc->disp_draw_text_ex(16, 449,
        "U/D: Select   L/R: Change Option   SET: Run   PLAY: Back/Home",
        th->fg, LCOL_TRANSP, 1, 2);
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
    cfg.max_frames         = 0U;

    memset(&g_rec, 0, sizeof(g_rec));
    (void)g_svc->capture_raw_record(&cfg, &g_rec, raw_rec_progress_cb, NULL);
    kern_disp_set_force_full(true);
    g_have_rec = true;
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
    g_have_bench   = true;
    g_show_sd_card = true;
    raw_refresh_summary();
}

static void raw_do_diag(void)
{
    if (!g_svc) return;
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
    }
    g_have_diag = true;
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
    } else if (g_sel == 5) {
        g_diag_sel = (uint8_t)((g_diag_sel + 3U + (uint32_t)dir) % 3U);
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
                g_sel = (g_sel + 5) % 6;
                break;
            case LBTN_DOWN:
                g_sel = (g_sel + 1) % 6;
                break;
            case LBTN_LEFT:
                cycle_option(-1);
                break;
            case LBTN_RIGHT:
                cycle_option(1);
                break;
            case LBTN_PLAY:
                g_status = g_have_rec ? MOD_RESULT_READY : MOD_IDLE;
                return false;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_sel == 0) raw_do_record();
                else if (g_sel == 4) raw_do_sd_bench();
                else if (g_sel == 5) raw_do_diag();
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
