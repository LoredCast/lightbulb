/*
 * Lumix Lightbulb OS — Dedicated Direct RAW Video Module (modules/mod_raw.c)
 *
 * Lives on its own top-level [ RAW VIDEO ] Home Screen tab. Opening it goes straight to
 * the live view with the RAW HUD (REC records, SET/DISP opens the settings, Q goes Home);
 * the settings page has every Direct Internal Bayer RAW tool:
 *   - Direct RAW Recording (STREAM / BURST) with Flicker-Free Transparent
 *     Live-View Cinema REC HUD (top/bottom bars only; unobstructed center!)
 *   - 12-bit lossless RAW (with AUTO: S5RAW 2 HQ while the card is behind) and the
 *     S5RAW 2 noise-matched codecs HQ / STD / CMP / V30, fixed or AUTO
 *   - Hardware Aspect Crop on SRO0_P2M (1080P / 2.39:1 / 16:9 / FULL)
 *   - Live 5-Pass SD Card Speed & 64 MiB Sustained Endurance Test with
 *     plain-English Card Verdict & Mode Readiness Checklist
 *   - RAW Diagnostics (1-Frame Tap, HW 12-Bit Packing Probe, Sensor Probe)
 */

#include "lb_ssd.h"
#include "lb_sensor.h"
#include "lb_raw_monitor.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_mod.h"
#include "lantern_raw.h"
#include "s5raw2_codec.h"
#include "kern_audio_dsp.h"
#include "kern_ltc.h"
extern void home_ui_set_banner(const char *msg, uint8_t color);
extern void kern_disp_set_force_full(bool full);
extern uint32_t kern_inst_camera_iso(void);
extern bool kern_inst_camera_exposure(uint32_t *shutter_x10, uint32_t *av_q8);
extern void lantern_log_printf(const char *fmt, ...);
extern void kern_broker_log_votes(const char *tag);
extern bool kern_broker_lcd_dials_asleep(void);
extern int kern_raw_sen_dual(char *detail, size_t cap);

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t g_status = MOD_IDLE;
static char g_summary[96] = "Direct Bayer RAW: 12-bit lossless & S5RAW 2, Live HUD & SD Test";

enum { ROW_REC, ROW_MODE, ROW_SSD, ROW_CODEC, ROW_COMPRESSION, ROW_ISO, ROW_CROP, ROW_TAP, ROW_AUDIO, ROW_SPLIT, ROW_FAN, ROW_HUD, ROW_BENCH, ROW_DIAG,
       ROW_HOME, ROW_COUNT };
#define RAW_VIS_ROWS 8
static int     g_sel         = ROW_CODEC;
static int     g_scroll      = 0;
/* What the screen shows: the live view with the RAW HUD (ready to record) or the settings. */
enum { VIEW_LIVE, VIEW_SETTINGS, VIEW_AUDIO };
static uint8_t  g_view       = VIEW_LIVE;
static int      g_aud_sel    = 0;
static int      g_aud_scroll = 0;
#define AUD_ROW_COUNT 10
#define AUD_VIS_ROWS  7
static uint8_t  g_rec_tc_mode  = LRAW_TC_REC_RUN;
static uint8_t  g_rec_ltc_mute = 0U;
static uint8_t  g_rec_aud_fx   = 0U;
static uint8_t  g_rec_aud_gate = 0U;
static int8_t   g_rec_aud_lo   = 0;
static int8_t   g_rec_aud_mid  = 0;
static int8_t   g_rec_aud_hi   = 0;
static uint8_t  g_rec_aud_comp = 0U;
static uint8_t  g_rec_aud_norm = 0U;

static const char *tc_mode_short(uint8_t m)
{
    static const char *const k[LRAW_TC_COUNT] = { "RecRun", "TOD", "LTC", "LTC Jam" };
    return k[m < LRAW_TC_COUNT ? m : 0U];
}
static uint32_t g_live_drawn_ms = 0;   /* last standby HUD refresh */
static uint8_t *g_fb;                  /* 720x480 overlay back buffer */
static uint32_t g_mon_drawn;           /* monitors on screen after the last draw */
static bool     g_iso_hint;            /* the stock ISO selector may be open */
static bool     g_dials_asleep;        /* the camera ignores its dials until a half-press */
static uint64_t g_take_free_bytes;     /* SSD free space when the take started, 0 = not known */

/* "1h23m left" from free bytes and a rate in MB/s x 10; empty when not known. */
static void fmt_left(char *o, size_t cap, uint64_t free_bytes, uint32_t mbps_x10)
{
    o[0] = '\0';
    if (!free_bytes || !mbps_x10) return;
    uint64_t sec = (free_bytes * 10ULL) / ((uint64_t)mbps_x10 * 1000000ULL);
    uint32_t min = (uint32_t)(sec / 60ULL);
    if (min >= 6000U) snprintf(o, cap, ">99h left");
    else if (min >= 60U) snprintf(o, cap, "%uh%02um left", (unsigned)(min / 60U), (unsigned)(min % 60U));
    else snprintf(o, cap, "%um left", (unsigned)min);
}
/* Loaded from / saved to BULBCFG.TXT through the kernel settings (raw_*). */
static bool g_rec_ssd;
static uint8_t g_rec_mode    = S5RV_REC_STREAM;
static uint8_t g_rec_tap     = S5RV_TAP_SRO0_BIN;    /* 0=Binned SRO0, 1=6K Full SEN, 2=6K->3K Oversampled */
/* Codec choice: an s5rv_codec_t, or RAW_CODEC_AUTO | top codec for AUTO quality (the recorder
 * steps down per frame when the card falls behind, then climbs back: 12-bit lossless to S5R2
 * HQ and up its noise ladder, S5R2 up its ladder). */
#define RAW_CODEC_AUTO 0x80U
static uint8_t g_rec_codec   = RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12;
static uint8_t g_rec_crop    = S5RV_CROP_FULL;       /* Default: FULL 3:2 Open Gate (full-frame!) */
static uint8_t g_rec_audio   = 1U;                   /* Default: ON (48 kHz audio inside the clip) */
static uint8_t g_rec_split   = 0U;                   /* Default: one file per take */
static uint8_t g_rec_fan     = 0U;                   /* 0=Stock, 1=Fast (REC) */
static uint8_t g_rec_hud     = LRAW_HUD_DEFAULT;
static uint8_t g_rec_frame_crop = 0U;                /* 0=Full 3:2, 1=Active crop */
/* The ISO the codec quantises to (its sensor noise) and Studio writes into the DNGs: the
 * camera's own (read when recording starts), or a manual S5RAW 2 noise model id (0 = not set). */
static uint8_t g_rec_iso_cam = 1U;                   /* follow the camera */
static uint8_t g_rec_iso     = 12U;                  /* manual: ISO 640 */
static uint8_t g_hud_item    = 0U;                   /* HUD row: which item L/R points at */
static bool    g_cfg_dirty   = false;
static uint8_t g_diag_sel    = 0; /* Index in k_diag_lbl. */
#define RAW_DIAG_COUNT 15U

static const char *const k_hud_item_lbl[LRAW_HUD_COUNT] = {
    "Timecode", "Clip Name", "Audio L/R", "Histogram", "Tech Stats", "Frame Lines",
    "REC Frame", "Stby Clip",
};

static bool codec_offered(uint8_t c);

static bool raw_show_experimental(void)
{
    const lantern_settings_t *s = (g_svc && g_svc->get_settings) ? g_svc->get_settings() : NULL;
    return s && s->show_experimental != 0U;
}

static bool raw_codec_allowed(uint8_t c, bool show_exp)
{
    const uint8_t base = c & 0x7FU;
    if (g_rec_tap == S5RV_TAP_SEN_1X1) {
        if (base == S5RV_CODEC_RCM12) return true;
        if (show_exp && s5rv_is_gm(c))
            return true;
        if (base == S5RV_CODEC_HW12P) return (c & RAW_CODEC_AUTO) == 0U;
        if (show_exp && (c == S5RV_CODEC_LOG10_RAW || c == S5RV_CODEC_LOG8_RAW))
            return true;
        return false;
    }
    if (g_rec_tap == S5RV_TAP_SEN_3K) {
        if (!s5r2_codec_is_s5r2((s5rv_codec_t)base)) return false;
        if (!show_exp && c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_V30)) return false;
        return true;
    }
    /* S5RV_TAP_SRO0_BIN (Live 3K / 4K) */
    if (s5rv_codec_is_hw_rcm((s5rv_codec_t)base)) {
        if (s5rv_is_gm(base) && !show_exp)
            return false;
        return g_rec_mode == S5RV_REC_STREAM && (c & RAW_CODEC_AUTO) == 0U;
    }
    if (s5r2_codec_is_s5r2((s5rv_codec_t)base))
        return show_exp || c != (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_V30);
    if (c == S5RV_CODEC_HW12P) return true;
    if (show_exp && (c == S5RV_CODEC_LOG10_RAW || c == S5RV_CODEC_LOG8_RAW))
        return true;
    return false;
}

static bool raw_crop_allowed(uint8_t tap, uint8_t codec, uint8_t crop, bool show_exp)
{
    if (crop >= S5RV_CROP_COUNT) return false;
    const uint8_t base = codec & 0x7FU;
    if (tap == S5RV_TAP_SEN_1X1) {
        if (base == S5RV_CODEC_RCM12 || s5rv_is_gm(base)) return true;
        if (base == S5RV_CODEC_HW12P) {
            if (!show_exp && (crop == S5RV_CROP_FULL || crop == S5RV_CROP_16_9))
                return false;
            return true;
        }
        return show_exp;
    }
    if (tap == S5RV_TAP_SEN_3K) {
        if (crop == S5RV_CROP_FULL) return show_exp;
        if (!show_exp && (crop == S5RV_CROP_5K_239 || crop == S5RV_CROP_4K_DCI ||
                          crop == S5RV_CROP_4K_239))
            return false;
        return true;
    }
    /* S5RV_TAP_SRO0_BIN (Live 3K / 4K): hide 6K-specific duplicate labels */
    return crop == S5RV_CROP_FULL || crop == S5RV_CROP_16_9 ||
           crop == S5RV_CROP_239  || crop == S5RV_CROP_1080P;
}

static void raw_coerce_config(void)
{
    const bool show_exp = raw_show_experimental();
    if (g_rec_tap != S5RV_TAP_SRO0_BIN)
        g_rec_mode = S5RV_REC_STREAM;
    if (!raw_codec_allowed(g_rec_codec, show_exp)) {
        if (g_rec_tap == S5RV_TAP_SEN_1X1)
            g_rec_codec = S5RV_CODEC_RCM12;
        else if (g_rec_tap == S5RV_TAP_SEN_3K)
            g_rec_codec = RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12;
        else
            g_rec_codec = (g_rec_mode == S5RV_REC_STREAM)
                        ? S5RV_CODEC_RCM12
                        : (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12);
    }
    if (!raw_crop_allowed(g_rec_tap, g_rec_codec, g_rec_crop, show_exp)) {
        g_rec_crop = raw_crop_allowed(g_rec_tap, g_rec_codec, S5RV_CROP_FULL, show_exp)
                   ? S5RV_CROP_FULL : S5RV_CROP_239;
    }
}

static uint16_t raw_scope_clip_x10(const lb_scope_t *sc)
{
    if (!sc || !sc->valid) return 0xFFFFU;
    uint32_t clipped = 0U;
    const uint32_t total = (uint32_t)LB_SCOPE_W * (uint32_t)LB_SCOPE_H;
    for (unsigned y = 0; y < LB_SCOPE_H; ++y)
        for (unsigned x = 0; x < LB_SCOPE_W; ++x)
            if (sc->under[y][x] == 0U) clipped++;
    return (uint16_t)((clipped * 1000U + (total / 2U)) / total);
}

static void raw_load_settings(void)
{
    g_rec_ssd = kern_ssd_present();
    const lantern_settings_t *s = (g_svc && g_svc->get_settings) ? g_svc->get_settings() : NULL;
    if (!s) return;
    if (codec_offered(s->raw_codec)) g_rec_codec = s->raw_codec;
    if (s->raw_crop < S5RV_CROP_COUNT)   g_rec_crop  = s->raw_crop;
    if (s->raw_tap  < S5RV_TAP_COUNT)    g_rec_tap   = s->raw_tap;
    if (s->raw_mode < S5RV_REC_COUNT)    g_rec_mode  = s->raw_mode;
    if (g_rec_ssd) g_rec_mode = S5RV_REC_STREAM;
    raw_coerce_config();
    g_rec_audio = s->raw_audio ? 1U : 0U;
    g_rec_split = s->raw_split ? 1U : 0U;
    g_rec_hud   = s->raw_hud & LRAW_HUD_ALL;
    g_rec_frame_crop = s->raw_rec_frame_crop ? 1U : 0U;
    g_rec_iso   = (s->raw_iso_model <= S5R2_ISO_STEPS) ? s->raw_iso_model : 0U;
    g_rec_iso_cam = s->raw_iso_camera ? 1U : 0U;
    g_rec_tc_mode  = s->raw_tc_mode < LRAW_TC_COUNT ? s->raw_tc_mode : LRAW_TC_REC_RUN;
    g_rec_ltc_mute = s->raw_ltc_mute ? 1U : 0U;
    g_rec_aud_fx   = s->raw_aud_fx ? 1U : 0U;
    g_rec_aud_gate = s->raw_aud_gate < LAUD_GATE_COUNT ? s->raw_aud_gate : 0U;
    g_rec_aud_lo   = s->raw_aud_eq_lo;
    g_rec_aud_mid  = s->raw_aud_eq_mid;
    g_rec_aud_hi   = s->raw_aud_eq_hi;
    g_rec_aud_comp = s->raw_aud_comp < LAUD_COMP_COUNT ? s->raw_aud_comp : 0U;
    g_rec_aud_norm = s->raw_aud_norm < LAUD_NORM_COUNT ? s->raw_aud_norm : 0U;
    g_cfg_dirty = false;
}

/* Saves the RAW choices to BULBCFG.TXT when they changed (before REC and when leaving). */
static void raw_save_settings(void)
{
    if (!g_cfg_dirty || !g_svc || !g_svc->get_settings || !g_svc->settings_apply) return;
    lantern_settings_t s = *g_svc->get_settings();
    s.raw_codec = g_rec_codec;
    s.raw_crop  = g_rec_crop;
    s.raw_tap   = g_rec_tap;
    s.raw_mode  = g_rec_mode;
    s.raw_audio = g_rec_audio;
    s.raw_split = g_rec_split;
    s.raw_hud   = g_rec_hud;
    s.raw_rec_frame_crop = g_rec_frame_crop;
    s.raw_iso_model = g_rec_iso;
    s.raw_iso_camera = g_rec_iso_cam;
    s.raw_tc_mode    = g_rec_tc_mode;
    s.raw_ltc_mute   = g_rec_ltc_mute;
    s.raw_aud_fx     = g_rec_aud_fx;
    s.raw_aud_gate   = g_rec_aud_gate;
    s.raw_aud_eq_lo  = g_rec_aud_lo;
    s.raw_aud_eq_mid = g_rec_aud_mid;
    s.raw_aud_eq_hi  = g_rec_aud_hi;
    s.raw_aud_comp   = g_rec_aud_comp;
    s.raw_aud_norm   = g_rec_aud_norm;
    (void)g_svc->settings_apply(&s);
    if (g_svc->settings_save_sd && g_svc->settings_save_sd() != 0) {
        home_ui_set_banner("RAW settings save failed", LCOL_RED);
        return;
    }
    g_cfg_dirty = false;
}

static bool g_show_sd_card   = false;
static bool g_have_bench     = false;
static bool g_have_ssd_bench = false;
static uint32_t g_ssd_bench_mbps10 = 0U;
static bool g_have_rec       = false;
static bool g_have_diag      = false;
static uint8_t g_last_status_kind = 0; /* 0=tip, 1=rec, 2=diag, 3=bench */
static lantern_sd_bench_result_t g_bench;
static lantern_raw_rec_result_t  g_rec;
static char g_diag_msg[96];

/* The codecs offered, best first. S5RAW 2 codecs stay intact; the 3 ARRI-style
 * Fast-RAW codecs (Direct 12-bit, Fast 10-bit Log, Fast 8-bit Log) protect tonal
 * precision first — skipping entropy coding for low-CPU 4K/5K/6K 24p SSD streaming
 * while offloading linearization, PDAF repair & lossless DNG packing to Studio. */
static const uint8_t k_codec_order[] = {
    RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12, /* 12-bit lossless, adaptive noise step when behind */
    S5RV_CODEC_RCM12,  /* Quality variants share one Codec row entry. */
    S5RV_CODEC_RCM_FINE,
    S5RV_CODEC_RCM_5_1,
    S5RV_CODEC_RCM_8_1,
    S5RV_CODEC_RCM_ECONOMY,
    S5RV_CODEC_RCM14,                      /* Hardware RCM 14-bit lossless (0% CPU, B2B0->WNR0->RCM) */
    S5RV_CODEC_S5R2_LL12,                  /* 12-bit lossless, never less */
    RAW_CODEC_AUTO | S5RV_CODEC_S5R2_HQ,   /* S5RAW 2 AUTO from 1.0 sigma */
    RAW_CODEC_AUTO | S5RV_CODEC_S5R2_STD,  /* S5RAW 2 AUTO from 1.25 sigma */
    S5RV_CODEC_S5R2_HQ,                    /* S5RAW 2 1.0 sigma */
    S5RV_CODEC_S5R2_STD,                   /* S5RAW 2 1.25 sigma */
    S5RV_CODEC_S5R2_CMP,                   /* S5RAW 2 1.5 sigma */
    S5RV_CODEC_S5R2_V30,                   /* S5RAW 2 2.0 sigma */
    RAW_CODEC_AUTO | S5RV_CODEC_S5R2_V30,  /* throughput priority, lossy 2.0..6.0 */
    S5RV_CODEC_HW12P,                      /* Direct 12-bit packed RAW (1.5 B/px, zero tonal loss) */
    S5RV_CODEC_LOG10_RAW,                  /* Fast 10-bit PWL Log RAW (1.25 B/px, 1:1 shadows, >82 dB) */
    S5RV_CODEC_LOG8_RAW,                   /* Fast 8-bit PWL Log RAW (1.0 B/px, lightweight 6K/5K) */
};

#define K_CODEC_CHOICES (sizeof(k_codec_order) / sizeof(k_codec_order[0]))

static bool raw_rcm12(uint8_t codec)
{
    return codec == S5RV_CODEC_RCM12 || s5rv_is_gm(codec);
}

static const char *rcm_quality(uint8_t codec)
{
    static const char *const labels[] = {
        "Fine (~3:1)",
        "Balanced (~3.5:1)",
        "Compact (~4:1)",
        "Economy (~5:1)",
        "Lossless (~2.5:1)",
    };
    return labels[s5rv_gm_index(codec)];
}

static bool codec_offered(uint8_t c)
{
    for (uint32_t i = 0; i < K_CODEC_CHOICES; i++) {
        if (k_codec_order[i] == c) return true;
    }
    return false;
}

static uint32_t codec_order_idx(uint8_t c)
{
    for (uint32_t i = 0; i < K_CODEC_CHOICES; i++) {
        if (k_codec_order[i] == c) return i;
    }
    return 0U;
}

static const char *codec_friendly_label(uint8_t c)
{
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_V30)) return "24p Auto (Lossy)";
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12)) return "12-Bit Lossless Auto";
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_STD))  return "S5R2 Auto 1.25s";
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_HQ))   return "S5R2 Auto 1.0s";
    switch ((s5rv_codec_t)c) {
        case S5RV_CODEC_S5R2_LL12:  return "12-Bit Lossless";
        case S5RV_CODEC_S5R2_HQ:    return "S5R2 HQ (1.0s)";
        case S5RV_CODEC_S5R2_STD:   return "S5R2 Standard (1.25s)";
        case S5RV_CODEC_S5R2_CMP:   return "S5R2 Compact (1.5s)";
        case S5RV_CODEC_S5R2_V30:   return "S5R2 V30 (2.0s)";
        case S5RV_CODEC_LOG10_RAW:  return "Fast 10-Bit Log (SSD)";
        case S5RV_CODEC_LOG8_RAW:   return "Fast 8-Bit Log (SSD)";
        case S5RV_CODEC_HW12P:      return "Direct 12-Bit (SSD)";
        case S5RV_CODEC_RCM12:      return "RCM Lossless (~2.5:1)";
        case S5RV_CODEC_RCM_FINE:   return "RCM Fine (~3:1)";
        case S5RV_CODEC_RCM_5_1:    return "RCM Balanced (~3.5:1)";
        case S5RV_CODEC_RCM_8_1:    return "RCM Compact (~4:1)";
        case S5RV_CODEC_RCM_ECONOMY:return "RCM Economy (~5:1)";
        case S5RV_CODEC_RCM14:      return "HW RCM 14-Bit (0% CPU)";
        default:                    return s5rv_codec_name((s5rv_codec_t)(c & 0x7FU));
    }
}

static const char *codec_hud_label(uint8_t c)
{
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12)) return "LL12 Auto";
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_HQ))   return "HQ Auto";
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_STD))  return "STD Auto";
    if (c == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_V30))  return "24p Auto";
    if (c & RAW_CODEC_AUTO)                           return "Auto";
    switch ((s5rv_codec_t)(c & 0x7FU)) {
        case S5RV_CODEC_S5R2_LL12:  return "LL12";
        case S5RV_CODEC_S5R2_HQ:    return "HQ12";
        case S5RV_CODEC_S5R2_STD:   return "STD12";
        case S5RV_CODEC_S5R2_CMP:   return "CMP12";
        case S5RV_CODEC_S5R2_V30:   return "V30";
        case S5RV_CODEC_LOG10_RAW:  return "LOG10";
        case S5RV_CODEC_LOG8_RAW:   return "LOG8";
        case S5RV_CODEC_HW12P:      return "HW12P";
        case S5RV_CODEC_RCM12:      return "RCM12";
        case S5RV_CODEC_RCM_5_1:    return "RCM Bal";
        case S5RV_CODEC_RCM_8_1:    return "RCM Cmp";
        case S5RV_CODEC_RCM_FINE:   return "RCM Fine";
        case S5RV_CODEC_RCM_ECONOMY:return "RCM Eco";
        case S5RV_CODEC_RCM14:      return "RCM14";
        default:                    return "RAW";
    }
}

static const char *crop_friendly_label(uint8_t crop)
{
    switch ((s5rv_crop_t)crop) {
        case S5RV_CROP_FULL:   return "Full 3:2 Open Gate";
        case S5RV_CROP_16_9:   return "16:9 Full Width";
        case S5RV_CROP_239:    return "2.39:1 Scope";
        case S5RV_CROP_5K_239: return "5K 2.39:1 Scope";
        case S5RV_CROP_4K_DCI: return "4K DCI (1:1)";
        case S5RV_CROP_4K_239: return "4K 2.39:1 (1:1)";
        case S5RV_CROP_1080P:  return "1080p Center Crop";
        default:               return "Full 3:2 Open Gate";
    }
}

/* Rough 24p bitrate estimate in MB/s for live on-screen guidance */
static uint32_t est_mbps_24p(uint8_t codec, uint8_t crop)
{
    if (codec == S5RV_CODEC_HW12P && g_rec_tap == S5RV_TAP_SEN_1X1 && g_rec_ssd &&
        kern_ssd_rtos_mounted() && !kern_ssd_slow_link()) {
        unsigned rows = crop == S5RV_CROP_239 ? 2496U : crop == S5RV_CROP_16_9 ? 3348U :
                        crop == S5RV_CROP_FULL ? 3968U : 0U;
        if (rows) return (rows * 9216U * 24U + 999999U) / 1000000U;
    }
    /* Approximate megapixels * 10 for 3K (binned/oversampled) vs 6K 1x1 full readout */
    uint32_t mp_x10 = (g_rec_tap == S5RV_TAP_SEN_1X1) ? 236U : 59U;
    if (crop == S5RV_CROP_1080P)       mp_x10 = 21U; /* 1920x1080 = 2.07 MP */
    else if (crop == S5RV_CROP_4K_239) mp_x10 = (g_rec_tap == S5RV_TAP_SEN_1X1) ? 70U  : (g_rec_tap == S5RV_TAP_SEN_3K ? 18U : 37U);
    else if (crop == S5RV_CROP_4K_DCI) mp_x10 = (g_rec_tap == S5RV_TAP_SEN_1X1) ? 89U  : (g_rec_tap == S5RV_TAP_SEN_3K ? 22U : 47U);
    else if (crop == S5RV_CROP_5K_239) mp_x10 = (g_rec_tap == S5RV_TAP_SEN_1X1) ? 110U : (g_rec_tap == S5RV_TAP_SEN_3K ? 27U : 37U);
    else if (crop == S5RV_CROP_239)    mp_x10 = (g_rec_tap == S5RV_TAP_SEN_1X1) ? 149U : 37U;
    else if (crop == S5RV_CROP_16_9)   mp_x10 = (g_rec_tap == S5RV_TAP_SEN_1X1) ? 199U : 50U;

    /* Approximate bits/pixel * 10 */
    uint32_t bpp_x10 = 41U;
    switch ((s5rv_codec_t)codec) {
        /* S5RAW 2 block Rice (measured 2026-12-08 on 3K OG scenes) less ~5% for BRICE2
         * rows; 12-bit lossless grows with exposure (2.8 dim .. ~4.5 bright). */
        case S5RV_CODEC_S5R2_V30:   bpp_x10 = 27U; break;
        case S5RV_CODEC_S5R2_CMP:   bpp_x10 = 30U; break;
        case S5RV_CODEC_S5R2_STD:   bpp_x10 = 32U; break;
        case S5RV_CODEC_S5R2_HQ:    bpp_x10 = 35U; break;
        case S5RV_CODEC_S5R2_LL12:  bpp_x10 = 36U; break;
        /* Fixed-rate zero-entropy Fast-RAW codecs (exact bits/px!) */
        case S5RV_CODEC_LOG8_RAW:   bpp_x10 = 80U; break;
        case S5RV_CODEC_LOG10_RAW:  bpp_x10 = 100U; break;
        case S5RV_CODEC_HW12P:      bpp_x10 = 120U; break;
        /* Planning values, variable with noise and scene detail. */
        case S5RV_CODEC_RCM12:      bpp_x10 = 45U; break;
        case S5RV_CODEC_RCM_FINE:   bpp_x10 = 39U; break;
        case S5RV_CODEC_RCM_5_1:    bpp_x10 = 35U; break;
        case S5RV_CODEC_RCM_8_1:    bpp_x10 = 32U; break;
        case S5RV_CODEC_RCM_ECONOMY:bpp_x10 = 26U; break;
        case S5RV_CODEC_RCM14:      bpp_x10 = 56U; break;
        default: break;
    }
    /* MB/s = (mp_x10 / 10) * (bpp_x10 / 80) * 24 = (mp_x10 * bpp_x10 * 3) / 100 */
    if (g_rec_tap == S5RV_TAP_SRO0_BIN && s5rv_codec_is_hw_rcm((s5rv_codec_t)codec)) {
        uint32_t pixels = kern_raw_live_rcm_pixels(crop);
        if (pixels) return (uint32_t)(((uint64_t)pixels * bpp_x10 * 3U + 9999999U) / 10000000U);
    }
    return (mp_x10 * bpp_x10 * 3U + 99U) / 100U;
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
                 codec_friendly_label(g_rec_codec),
                 s5rv_crop_name((s5rv_crop_t)g_rec_crop));
    } else {
        snprintf(g_summary, sizeof(g_summary), "Ready: %s | %s | %s (est ~%u MB/s)",
                 g_rec_ssd ? "USB SSD" : s5rv_rec_mode_name((s5rv_rec_mode_t)g_rec_mode),
                 codec_friendly_label(g_rec_codec),
                 s5rv_crop_name((s5rv_crop_t)g_rec_crop),
                 (unsigned)est_mbps_24p(g_rec_codec & 0x7FU, g_rec_crop));
    }
}

/* ============================================================================
 * Flicker-Free Transparent Live-View Cinema REC HUD
 * Center (y=44..436) is LCOL_TRANSP (0xFA) so camera live view is 100% clear!
 * ============================================================================ */
static void raw_draw_level_bar(int x, int y, int w, int h, uint8_t pct)
{
    g_svc->disp_fill_rect(x, y, w, h, LCOL_BLACK);
    int fill = ((int)pct * w) / 100;
    if (fill > w) fill = w;
    if (fill <= 0) return;
    /* green to -12 dBFS (77%), yellow to -6 dBFS (88%), red above */
    int g_end = (77 * w) / 100, y_end = (88 * w) / 100;
    g_svc->disp_fill_rect(x, y, fill < g_end ? fill : g_end, h, LCOL_GREEN);
    if (fill > g_end) g_svc->disp_fill_rect(x + g_end, y, (fill < y_end ? fill : y_end) - g_end, h, LCOL_YELLOW);
    if (fill > y_end) g_svc->disp_fill_rect(x + y_end, y, fill - y_end, h, LCOL_RED);
}

/* ============================================================================
 * Waveform and false colour from the RAW green samples (stops below clip).
 * Both are session-only and use the overlay's transparent picture area.
 * ============================================================================ */
#define PIC_TOP 35
#define PIC_BOT 445 /* first row of the bottom strip */

/* Screen area of the recorded picture, matching the frame lines. */
static void raw_crop_rect(int *x, int *y, int *w, int *h)
{
    *x = 0; *y = 0; *w = 720; *h = 480;
    switch (g_rec_crop) {
        case S5RV_CROP_16_9:   *y = 38;  *h = 405; break;
        case S5RV_CROP_239:    *y = 90;  *h = 301; break;
        case S5RV_CROP_5K_239: *x = 50;  *y = 110; *w = 620; *h = 260; break;
        case S5RV_CROP_4K_DCI: *x = 112; *y = 109; *w = 496; *h = 262; break;
        case S5RV_CROP_4K_239: *x = 112; *y = 136; *w = 496; *h = 208; break;
        case S5RV_CROP_1080P:
            *w = g_rec_tap == S5RV_TAP_SEN_1X1 ? 232 : 464;
            *h = *w * 9 / 16;
            *x = (720 - *w) / 2; *y = (480 - *h) / 2;
            break;
        default: break;
    }
}

static void raw_draw_guides(void)
{
    if (!(g_rec_hud & LRAW_HUD_GUIDES)) return;
    if (g_rec_crop == S5RV_CROP_239) {
        g_svc->disp_fill_rect(0, 90, 720, 1, LCOL_DIM_GRAY);
        g_svc->disp_fill_rect(0, 390, 720, 1, LCOL_DIM_GRAY);
    } else if (g_rec_crop == S5RV_CROP_16_9) {
        g_svc->disp_fill_rect(0, 38, 720, 1, LCOL_DIM_GRAY);
        g_svc->disp_fill_rect(0, 442, 720, 1, LCOL_DIM_GRAY);
    } else if (g_rec_crop == S5RV_CROP_5K_239 || g_rec_crop == S5RV_CROP_4K_DCI ||
               g_rec_crop == S5RV_CROP_4K_239) {
        int x, y, w, h;
        raw_crop_rect(&x, &y, &w, &h);
        g_svc->disp_draw_rect(x, y, w, h, LCOL_DIM_GRAY);
    }
}

/* False colour zones in sixteenths of a stop below clip (code - 1).
 * Studio's views put 18% grey about five stops under clip. */
static uint8_t false_colour(uint8_t code);

/* Hysteresis: a drawn zone stays while the sample is within 'slack' sixteenths of a
 * stop of it, so noise at a zone edge does not redraw cells on every pass. Clipping
 * always shows at once. */
static bool fc_still(uint16_t drawn, uint8_t code, unsigned slack)
{
    if (code == 0U) return drawn == LCOL_RED;
    unsigned under = code - 1U;
    switch (drawn) {
        case LCOL_RED:    return under < slack;
        case LCOL_ORANGE: return under < 8U + slack;
        case LCOL_PEACH:  return under + slack >= 60U && under < 68U + slack;
        case LCOL_GREEN:  return under + slack >= 76U && under < 84U + slack;
        case LCOL_BLUE:   return under + slack >= 128U;
        default:          return false;
    }
}

static uint8_t false_colour(uint8_t code)
{
    if (code == 0U)   return LCOL_RED;            /* clipped */
    unsigned under = code - 1U;
    if (under < 8U)   return LCOL_ORANGE;         /* within 1/2 stop of clip */
    if (under >= 60U && under < 68U) return LCOL_PEACH; /* about 1 stop over grey */
    if (under >= 76U && under < 84U) return LCOL_GREEN; /* about 18% grey */
    if (under >= 128U) return LCOL_BLUE;          /* 8+ stops under clip */
    return LCOL_TRANSP;
}

#define WAVE_X 12
#define WAVE_Y 337
#define WAVE_W (2 * (int)LB_SCOPE_W + 4)
#define WAVE_H 96  /* 8 px per stop, 12 stops */
#define FC_UNKNOWN 0x100U
#define FC_BANDS 6U  /* 8 cell rows per step: about 70 screen rows */

/* What the scopes left on screen, so each step redraws only what changed. */
static uint16_t g_fc_drawn[LB_SCOPE_H][LB_SCOPE_W];
static uint8_t  g_scope_step;

static void put_rect(int x0, int y0, int x1, int y1, uint8_t c)
{
    if (y0 < PIC_TOP) y0 = PIC_TOP;
    if (y1 > PIC_BOT) y1 = PIC_BOT;
    if (x0 < 0) x0 = 0;
    if (x1 > 720) x1 = 720;
    for (int y = y0; y < y1 && x1 > x0; ++y)
        memset(g_fb + (size_t)y * 720U + (size_t)x0, c, (size_t)(x1 - x0));
}

/* Inside the frame lines, so cells never cover them. */
static void cell_rect(unsigned gx, unsigned gy, int *x0, int *y0, int *x1, int *y1)
{
    int rx, ry, rw, rh;
    raw_crop_rect(&rx, &ry, &rw, &rh);
    if (g_rec_crop != S5RV_CROP_FULL) { rx++; ry++; rw -= 2; rh -= 2; }
    *x0 = rx + (int)(gx * (unsigned)rw / LB_SCOPE_W);
    *x1 = rx + (int)((gx + 1U) * (unsigned)rw / LB_SCOPE_W);
    *y0 = ry + (int)(gy * (unsigned)rh / LB_SCOPE_H);
    *y1 = ry + (int)((gy + 1U) * (unsigned)rh / LB_SCOPE_H);
}

static bool cell_under_wave(unsigned gx, unsigned gy)
{
    int x0, y0, x1, y1;
    cell_rect(gx, gy, &x0, &y0, &x1, &y1);
    return x0 < WAVE_X + WAVE_W && x1 > WAVE_X && y0 < WAVE_Y + WAVE_H + 4 && y1 > WAVE_Y;
}

/* After the picture area was cleared to transparent (a full HUD clear). */
static void raw_scopes_forget(void)
{
    for (unsigned y = 0; y < LB_SCOPE_H; ++y)
        for (unsigned x = 0; x < LB_SCOPE_W; ++x)
            g_fc_drawn[y][x] = LCOL_TRANSP;
    g_mon_drawn = 0U;
    g_scope_step = 0U;
}

static void scopes_switch(uint32_t mode)
{
    const uint32_t was = g_mon_drawn;
    if ((was & LB_WAVE) && !(mode & LB_WAVE)) {
        put_rect(WAVE_X, WAVE_Y, WAVE_X + WAVE_W, WAVE_Y + WAVE_H + 4, LCOL_TRANSP);
        for (unsigned y = 0; y < LB_SCOPE_H; ++y)
            for (unsigned x = 0; x < LB_SCOPE_W; ++x)
                if (cell_under_wave(x, y)) g_fc_drawn[y][x] = LCOL_TRANSP;
    }
    if (!(mode & LB_FALSE)) {
        for (unsigned y = 0; y < LB_SCOPE_H; ++y)
            for (unsigned x = 0; x < LB_SCOPE_W; ++x) {
                if (g_fc_drawn[y][x] == LCOL_TRANSP) continue;
                if (!((mode & LB_WAVE) && cell_under_wave(x, y))) {
                    int x0, y0, x1, y1;
                    cell_rect(x, y, &x0, &y0, &x1, &y1);
                    put_rect(x0, y0, x1, y1, LCOL_TRANSP);
                }
                g_fc_drawn[y][x] = LCOL_TRANSP;
            }
    }
    if ((mode & LB_WAVE) && !(was & LB_WAVE))
        for (unsigned y = 0; y < LB_SCOPE_H; ++y)
            for (unsigned x = 0; x < LB_SCOPE_W; ++x)
                if (cell_under_wave(x, y)) g_fc_drawn[y][x] = FC_UNKNOWN;
    g_mon_drawn = mode;
    g_scope_step = 0U;
}

static void scope_wave(const lb_scope_t *sc)
{
    const int bx = WAVE_X, by = WAVE_Y, bw = WAVE_W;
    put_rect(bx, by, bx + bw, by + WAVE_H + 4, LCOL_SHADE70);
    for (int st = 2; st < 12; st += 2)
        put_rect(bx + 2, by + 2 + st * 8, bx + bw - 2, by + 3 + st * 8, LCOL_SHADE50);
    put_rect(bx + 2, by + 2 + 5 * 8, bx + bw - 2, by + 3 + 5 * 8, LCOL_DARKGREEN);
    put_rect(bx + 2, by + 1, bx + bw - 2, by + 2, LCOL_CRIMSON);
    if (!sc->valid) {
        g_svc->disp_ui_text(bx + 8, by + 38, "No RAW sample", LCOL_DIM_GRAY, LUI_FONT_SM);
        return;
    }
    for (unsigned gx = 0; gx < LB_SCOPE_W; ++gx) {
        uint8_t hits[WAVE_H];
        memset(hits, 0, sizeof(hits));
        bool clipped = false;
        for (unsigned gy = 0; gy < LB_SCOPE_H; ++gy) {
            unsigned code = sc->under[gy][gx];
            clipped |= code == 0U;
            unsigned row = code ? (code - 1U) / 2U : 0U;
            if (row >= WAVE_H) row = WAVE_H - 1U;
            if (hits[row] < 255U) hits[row]++;
        }
        uint8_t *col = g_fb + (size_t)(by + 2) * 720U + (size_t)(bx + 2 + 2 * (int)gx);
        for (unsigned r = 0; r < WAVE_H; ++r) {
            if (!hits[r]) continue;
            uint8_t c = hits[r] >= 4U ? LCOL_WHITE : hits[r] >= 2U ? LCOL_LTGRAY : LCOL_DIM_GRAY;
            col[(size_t)r * 720U] = c;
            col[(size_t)r * 720U + 1U] = c;
        }
        if (clipped) col[0] = col[1] = LCOL_RED;
    }
    if (sc->preview)
        g_svc->disp_ui_text_right(bx + bw - 6, by + WAVE_H - 18, "3K preview", LCOL_DIM_GRAY, LUI_FONT_SM);
}

static void scope_false_band(const lb_scope_t *sc, unsigned band, bool wave_on)
{
    const unsigned rows = LB_SCOPE_H / FC_BANDS;
    for (unsigned gy = band * rows; gy < (band + 1U) * rows; ++gy)
        for (unsigned gx = 0; gx < LB_SCOPE_W; ++gx) {
            if (wave_on && cell_under_wave(gx, gy)) continue;
            uint8_t c = sc->valid ? false_colour(sc->under[gy][gx]) : LCOL_TRANSP;
            if (g_fc_drawn[gy][gx] == c) continue;
            if (sc->valid && fc_still(g_fc_drawn[gy][gx], sc->under[gy][gx], 2U)) continue;
            int x0, y0, x1, y1;
            cell_rect(gx, gy, &x0, &y0, &x1, &y1);
            put_rect(x0, y0, x1, y1, c);
            g_fc_drawn[gy][gx] = c;
        }
}

/* One step: the waveform, or a third of the false colour. Returns true
 * when the latest samples are fully on screen. */
static bool raw_scopes_step(void)
{
    if (!g_fb) { kern_raw_monitor_drawn(); return true; }
    const uint32_t mode = kern_raw_monitor_mode();
    const lb_scope_t *sc = kern_raw_monitor_samples();
    if (mode != g_mon_drawn) scopes_switch(mode);
    for (;;) {
        if (g_scope_step == 0U) {
            g_scope_step = 1U;
            if (mode & LB_WAVE) { scope_wave(sc); break; }
        }
        if (g_scope_step >= 1U && g_scope_step <= FC_BANDS) {
            unsigned band = g_scope_step - 1U;
            g_scope_step++;
            if (mode & LB_FALSE) { scope_false_band(sc, band, (mode & LB_WAVE) != 0U); break; }
            continue;
        }
        break;
    }
    if (g_scope_step > FC_BANDS) {
        g_scope_step = 0U;
        kern_raw_monitor_drawn();
        return true;
    }
    return false;
}

static void raw_scopes_all(void)
{
    for (unsigned i = 0; i < 1U + FC_BANDS; ++i)
        if (raw_scopes_step()) break;
}

/* ============================================================================
 * The camera's exposure, read from its own state (shutter 1/s x 10, APEX Av x 256).
 * ============================================================================ */
static void fmt_shutter(char *o, size_t cap, uint32_t v)
{
    if (!v) snprintf(o, cap, "1/--");
    else if (v >= 13U) snprintf(o, cap, "1/%u", (unsigned)((v + 5U) / 10U));
    else snprintf(o, cap, "%u\"", (unsigned)((10U + v / 2U) / v));
}

static void fmt_aperture(char *o, size_t cap, uint32_t av)
{
    /* Nominal 1/3-stop f-numbers x 10 from f/1.0 (Av 0). */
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

/* Hold the last valid ISO on the HUD across brief (<800 ms) dial-update transitions
 * where the camera's live ISO copies momentarily disagree and kern_inst_camera_iso() returns 0. */
static uint32_t g_hud_iso;
static uint32_t g_hud_iso_zero_ms;

static uint32_t raw_hud_iso(uint32_t now, uint32_t cur_iso)
{
    if (cur_iso != 0U) {
        g_hud_iso = cur_iso;
        g_hud_iso_zero_ms = 0U;
        return cur_iso;
    }
    if (g_hud_iso == 0U) return 0U;
    if (g_hud_iso_zero_ms == 0U) g_hud_iso_zero_ms = now ? now : 1U;
    if ((uint32_t)(now - g_hud_iso_zero_ms) < 800U) return g_hud_iso;
    g_hud_iso = 0U;
    return 0U;
}

static void raw_expo_text(char *o, size_t cap)
{
    uint32_t ss = 0, av = 0;
    (void)kern_inst_camera_exposure(&ss, &av);
    uint32_t now = g_svc && g_svc->time_ms ? g_svc->time_ms() : 0U;
    uint32_t iso = raw_hud_iso(now, kern_inst_camera_iso());
    char a[12], b[12];
    fmt_shutter(a, sizeof(a), ss);
    fmt_aperture(b, sizeof(b), av);
    if (iso) snprintf(o, cap, "%s  %s  ISO %u", a, b, (unsigned)iso);
    else snprintf(o, cap, "%s  %s  ISO Auto", a, b);
}

/* Log the keys passed to the camera and what the camera then set, at most twice a
 * second and only on a change: shows whether a dial reached the camera at all. */
static uint32_t g_expo_logged[LB_EXPO_COUNTS + 5];
static uint32_t g_expo_log_ms;
/* Pause standby SRO0 monitor DMA while ISO/exposure is changing (dual-native gain switches
 * reconfigure SRO0 on the stock ISP task). */
static uint32_t g_expo_settle_ms;
static uint32_t g_last_preview_ms;
static uint32_t g_live_last_iso;
/* Dial steps passed since the camera's shutter or aperture last changed. */
static uint32_t g_dial_base, g_dial_ss, g_dial_av, g_dial_iso;
static bool     g_dial_ignored;

static void raw_expo_log(void)
{
    uint32_t now = g_svc && g_svc->time_ms ? g_svc->time_ms() : 0U;
    if (now - g_expo_log_ms < 500U) return;
    uint32_t v[LB_EXPO_COUNTS + 5];
    kern_input_exposure_counts(v, &v[LB_EXPO_COUNTS]);
    (void)kern_inst_camera_exposure(&v[LB_EXPO_COUNTS + 1], &v[LB_EXPO_COUNTS + 2]);
    v[LB_EXPO_COUNTS + 3] = kern_inst_camera_iso();
    v[LB_EXPO_COUNTS + 4] = kern_input_exposure_b0_seen();
    if (!memcmp(v, g_expo_logged, sizeof(v))) return;
    /* ISO moved: the camera's ISO screen is open under Lightbulb. Say so until a half-press. */
    if (g_expo_logged[LB_EXPO_COUNTS + 3] && v[LB_EXPO_COUNTS + 3] != g_expo_logged[LB_EXPO_COUNTS + 3])
        kern_input_iso_hint_touch();
    if (v[LB_EXPO_COUNTS + 1] != g_expo_logged[LB_EXPO_COUNTS + 1] ||
        v[LB_EXPO_COUNTS + 2] != g_expo_logged[LB_EXPO_COUNTS + 2] ||
        v[LB_EXPO_COUNTS + 3] != g_expo_logged[LB_EXPO_COUNTS + 3] ||
        v[LB_EXPO_COUNTS + 3] == 0U)
        g_expo_settle_ms = now + 2500U;
    memcpy(g_expo_logged, v, sizeof(v));
    g_expo_log_ms = now;
    char a[12], b[12];
    fmt_shutter(a, sizeof(a), v[LB_EXPO_COUNTS + 1]);
    fmt_aperture(b, sizeof(b), v[LB_EXPO_COUNTS + 2]);
    lantern_log_printf("EXPO: camera %s %s ISO %u (ss=%u av=%u) | passed iso=%u half=%u front=%u/%u rear=%u/%u bank1=0x%x keys0=0x%x\n",
                       a, b, (unsigned)v[LB_EXPO_COUNTS + 3], (unsigned)v[LB_EXPO_COUNTS + 1],
                       (unsigned)v[LB_EXPO_COUNTS + 2], (unsigned)v[0], (unsigned)v[1], (unsigned)v[2],
                       (unsigned)v[3], (unsigned)v[4], (unsigned)v[5], (unsigned)v[LB_EXPO_COUNTS],
                       (unsigned)v[LB_EXPO_COUNTS + 4]);
    /* Four rear dial steps reached the camera and none of shutter, aperture and ISO moved.
     * (The front dial alone can stop at the lens's widest aperture.) */
    uint32_t dials = v[4] + v[5];
    if (v[LB_EXPO_COUNTS + 1] != g_dial_ss || v[LB_EXPO_COUNTS + 2] != g_dial_av ||
        v[LB_EXPO_COUNTS + 3] != g_dial_iso) {
        if (g_dial_ignored) lantern_log_printf("EXPO: camera follows the dials again\n");
        g_dial_ss = v[LB_EXPO_COUNTS + 1];
        g_dial_av = v[LB_EXPO_COUNTS + 2];
        g_dial_iso = v[LB_EXPO_COUNTS + 3];
        g_dial_base = dials;
        g_dial_ignored = false;
    } else if (!g_dial_ignored && dials - g_dial_base >= 4U) {
        g_dial_ignored = true;
        lantern_log_printf("EXPO: camera ignored %u rear dial steps at %s %s\n",
                           (unsigned)(dials - g_dial_base), a, b);
        kern_broker_log_votes("dials ignored");
    }
}

static void raw_draw_rec_hud(const lantern_raw_rec_progress_t *prog, bool init_clear)
{
    if (!g_svc) return;
    const uint8_t hud = g_rec_hud;
    if (init_clear) {
        /* Make the entire live-view window transparent ONCE!
         * Open Gate (FULL) has NO black bars — full 3:2 live view visible edge-to-edge! */
        kern_disp_set_force_full(true);
        g_svc->disp_clear(LCOL_TRANSP);
        raw_scopes_forget();
        raw_draw_guides();
    }

    /* Sensor frames missing from the clip so far (late loops and frames that never came). */
    uint32_t dropped = prog ? prog->dropped : 0U;
    uint32_t ms      = prog ? prog->elapsed_ms : 0U;
    uint32_t fps10   = prog ? prog->fps_x10 : 0U;
    uint32_t mbps10  = prog ? prog->sd_mbps_x10 : 0U;
    uint32_t sen_hz  = prog ? prog->sensor_hz_x100 : 0U;
    uint16_t clip10  = prog ? prog->clip_pct_x10 : 0U;
    uint16_t rem_s   = prog ? prog->rem_sec : 0U;
    bool     flush   = (prog && prog->phase == 1U);

    /* Optional red REC frame border is drawn after the strips so it frames the full 3:2 screen
     * (or the active crop cutout when REC Frame = Crop). */

    /* --- Top strip (y=0..34): REC, time, clip, levels, highlight clipping --- */
    g_svc->disp_fill_rect(0, 0, 720, 34, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 34, 720, 1, flush ? LCOL_YELLOW : LCOL_CRIMSON);

    bool blink = ((ms / 400U) & 1U) == 0U;
    if (flush) {
        g_svc->disp_ui_icon(14, 13, LUI_ICON_DOT, LCOL_YELLOW);
        g_svc->disp_ui_text(28, 7, "FLUSH", LCOL_YELLOW, LUI_FONT_SM);
    } else {
        g_svc->disp_ui_icon(14, 13, LUI_ICON_DOT, blink ? LCOL_RED : LCOL_WINE);
        g_svc->disp_ui_text(28, 7, "REC", LCOL_RED, LUI_FONT_SM);
    }

    /* Live SMPTE LTC from 3.5mm audio if locked, else record-run timecode. */
    char tbuf[20];
    int x = 84;
    uint8_t tcol = LCOL_WHITE;
    if (prog && (prog->ltc_flags & 1U)) {
        const char *tag = (prog->ltc_flags & 8U) ? "JAM" : ((prog->ltc_flags & 16U) ? "TOD" : "LTC");
        snprintf(tbuf, sizeof(tbuf), "%s %02u:%02u:%02u%c%02u",
                 tag, (unsigned)prog->ltc_hh, (unsigned)prog->ltc_mm,
                 (unsigned)prog->ltc_ss, (prog->ltc_flags & 4U) ? ';' : ':',
                 (unsigned)prog->ltc_ff);
        tcol = (prog->ltc_flags & 16U) ? LCOL_WHITE : ((prog->ltc_flags & 8U) ? LCOL_CYAN : LCOL_GREEN);
    } else if (hud & LRAW_HUD_TIMECODE) {
        uint32_t hz100 = sen_hz ? sen_hz : 2400U;
        uint32_t base  = (hz100 + 50U) / 100U;
        if (base == 0U) base = 24U;
        uint64_t tc_frames = ((uint64_t)ms * hz100) / 100000ULL;
        uint32_t ff = (uint32_t)(tc_frames % base);
        uint64_t tsec = tc_frames / base;
        snprintf(tbuf, sizeof(tbuf), "%02u:%02u:%02u:%02u",
                 (unsigned)((tsec / 3600U) % 100U), (unsigned)((tsec / 60U) % 60U),
                 (unsigned)(tsec % 60U), (unsigned)ff);
    } else {
        uint32_t sec = ms / 1000U;
        snprintf(tbuf, sizeof(tbuf), "%02u:%02u", (unsigned)((sec / 60U) % 100U), (unsigned)(sec % 60U));
    }
    g_svc->disp_ui_text(x, 7, tbuf, tcol, LUI_FONT_SM);
    x += g_svc->disp_ui_measure(tbuf, LUI_FONT_SM) + 18;

    if ((hud & LRAW_HUD_CLIPNAME) && prog) {
        char cbuf[12];
        snprintf(cbuf, sizeof(cbuf), "RAW%03u", (unsigned)(prog->clip_idx % 1000U));
        g_svc->disp_ui_text(x, 7, cbuf, LCOL_OFFWHITE, LUI_FONT_SM);
        x += g_svc->disp_ui_measure(cbuf, LUI_FONT_SM) + 18;
    }
    {
        /* Shutter, aperture and ISO, where they fit before the audio meters. */
        char expo[40];
        raw_expo_text(expo, sizeof(expo));
        if (x + g_svc->disp_ui_measure(expo, LUI_FONT_SM) <= 412)
            g_svc->disp_ui_text(x, 7, expo, LCOL_OFFWHITE, LUI_FONT_SM);
        raw_expo_log();
    }

    /* L/R levels (x=420..560), log-dBFS -54..0 dB. */
    if (hud & LRAW_HUD_AUDIO) {
        if (prog && prog->audio_active && prog->audio_full) {
            g_svc->disp_ui_text(420, 7, "Audio Lost", LCOL_RED, LUI_FONT_SM);
        } else if ((prog && prog->audio_active) || (!prog && g_rec_audio)) {
            raw_draw_level_bar(420, 9, 140, 7, prog ? prog->audio_peak_pct : 0U);
            raw_draw_level_bar(420, 19, 140, 7, prog ? prog->audio_peak_r_pct : 0U);
        } else if (g_rec_audio) {
            g_svc->disp_ui_text(420, 7, "Audio ---", LCOL_DIM_GRAY, LUI_FONT_SM);
        }
    }

    /* True-RAW highlight clipping (always shown: it is the exposure warning). */
    char clip_s[16];
    snprintf(clip_s, sizeof(clip_s), "Clip %u.%u%%", (unsigned)(clip10 / 10U), (unsigned)(clip10 % 10U));
    uint8_t clip_col = (clip10 >= 20U) ? LCOL_RED : (clip10 >= 5U) ? LCOL_YELLOW : LCOL_OFFWHITE;
    g_svc->disp_ui_text_right(706, 7, clip_s, clip_col, LUI_FONT_SM);

    /* --- Bottom strip (y=446..480): stop hint, stats, storage, drops, histogram --- */
    g_svc->disp_fill_rect(0, 446, 720, 34, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 445, 720, 1, LCOL_SUBTLE);
    g_svc->disp_ui_text(14, 453, "REC Stop", LCOL_WHITE, LUI_FONT_SM);

    char bot[72];
    size_t n = 0;
    bot[0] = '\0';
    /* Keep a drop warning visible even when the optional fields fill
     * the strip. Use the existing refresh cadence, with no extra I/O. */
    if (dropped)
        n = (size_t)snprintf(bot, sizeof(bot), "DROP %u  ", (unsigned)dropped);
    if (hud & LRAW_HUD_TECH) {
        n += (size_t)snprintf(bot + n, sizeof(bot) - n, "%u.%u", fps10 / 10U, fps10 % 10U);
        if (sen_hz && n < sizeof(bot))
            n += (size_t)snprintf(bot + n, sizeof(bot) - n, "/%up", (sen_hz + 50U) / 100U);
        else if (n < sizeof(bot))
            n += (size_t)snprintf(bot + n, sizeof(bot) - n, " fps");
        if (n < sizeof(bot))
            n += (size_t)snprintf(bot + n, sizeof(bot) - n, "  %u.%u MB/s  ", mbps10 / 10U, mbps10 % 10U);
    }
    if (g_rec_codec == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_LL12) && prog && n < sizeof(bot)) {
        n += (size_t)snprintf(bot + n, sizeof(bot) - n, "%s   ",
                              prog->codec_now == S5RV_CODEC_S5R2_LL12 ? "Lossless" : "Lossy");
    }
    if (n < sizeof(bot)) {
        if (prog && prog->split_on) {
            if (rem_s == 0xFFFFU)  n += (size_t)snprintf(bot + n, sizeof(bot) - n, "--:--");
            else if (rem_s >= 6000U) n += (size_t)snprintf(bot + n, sizeof(bot) - n, ">99m");
            else n += (size_t)snprintf(bot + n, sizeof(bot) - n, "-%02u:%02u",
                                       (unsigned)(rem_s / 60U), (unsigned)(rem_s % 60U));
        } else {
            uint64_t mb = prog ? (prog->bytes_written >> 20) : 0ULL;
            n += (size_t)snprintf(bot + n, sizeof(bot) - n, "%u.%u GB",
                                  (unsigned)(mb / 1024U), (unsigned)(((mb % 1024U) * 10U) / 1024U));
        }
        /* SSD: time left at the rate measured so far in this take. */
        uint64_t used = prog ? prog->bytes_written : 0ULL;
        char left[20];
        fmt_left(left, sizeof(left), g_take_free_bytes > used ? g_take_free_bytes - used : 0ULL, mbps10);
        if (left[0] && n < sizeof(bot))
            n += (size_t)snprintf(bot + n, sizeof(bot) - n, "  %s", left);
    }
    if (prog && prog->temp_body_dc > 0U && n < sizeof(bot)) {
        n += (size_t)snprintf(bot + n, sizeof(bot) - n, "  %uC",
                              (unsigned)((prog->temp_body_dc + 5U) / 10U));
    }
    int room = (hud & LRAW_HUD_HISTOGRAM) ? 468 : 588;
    while (g_svc->disp_ui_measure(bot, LUI_FONT_SM) > room) {
        char *cut = strrchr(bot, ' ');
        if (!cut) break;
        while (cut > bot && cut[-1] == ' ') --cut;
        *cut = '\0';
    }
    {
        uint8_t bot_col = dropped ? LCOL_YELLOW : LCOL_OFFWHITE;
        if (prog && prog->temp_body_dc >= 620U) bot_col = LCOL_RED;
        else if (prog && prog->temp_body_dc >= 520U) bot_col = LCOL_YELLOW;
        g_svc->disp_ui_text(118, 453, bot, bot_col, LUI_FONT_SM);
    }

    /* 16-bin live monochrome true-RAW histogram (x=594..708, y=450..474) */
    if (hud & LRAW_HUD_HISTOGRAM) {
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
    }

    /* Optional red REC frame border: full 3:2 screen (default) or active crop. */
    if ((hud & LRAW_HUD_REC_FRAME) && !flush) {
        if (!g_rec_frame_crop || g_rec_crop == S5RV_CROP_FULL) {
            g_svc->disp_fill_rect(0, 0, 720, 3, LCOL_RED);
            g_svc->disp_fill_rect(0, 477, 720, 3, LCOL_RED);
            g_svc->disp_fill_rect(0, 0, 3, 480, LCOL_RED);
            g_svc->disp_fill_rect(717, 0, 3, 480, LCOL_RED);
        } else {
            int rx, ry, rw, rh;
            raw_crop_rect(&rx, &ry, &rw, &rh);
            if (rx < 0) { rw += rx; rx = 0; }
            if (ry < 0) { rh += ry; ry = 0; }
            if (rx + rw > 720) rw = 720 - rx;
            if (ry + rh > 480) rh = 480 - ry;
            if (rw >= 6 && rh >= 6) {
                g_svc->disp_fill_rect(rx, ry, rw, 3, LCOL_RED);
                g_svc->disp_fill_rect(rx, ry + rh - 3, rw, 3, LCOL_RED);
                g_svc->disp_fill_rect(rx, ry, 3, rh, LCOL_RED);
                g_svc->disp_fill_rect(rx + rw - 3, ry, 3, rh, LCOL_RED);
            }
        }
    }

    /* Scopes are not redrawn here: the recorder gives them their own steps. */
    g_svc->disp_commit();
    if (init_clear) {
        /* Subsequent HUD ticks blit ONLY the 56 dirty HUD rows (< 0.3 ms!) */
        kern_disp_set_force_full(false);
    }
}

static const char *crop_short_label(uint8_t crop)
{
    switch (crop) {
        case S5RV_CROP_FULL:   return "3:2 OG";
        case S5RV_CROP_16_9:   return "16:9";
        case S5RV_CROP_239:    return "2.39:1";
        case S5RV_CROP_5K_239: return "5K 2.39";
        case S5RV_CROP_4K_DCI: return "4K DCI";
        case S5RV_CROP_4K_239: return "4K 2.39";
        case S5RV_CROP_1080P:  return "1080P";
        default:               return "CROP?";
    }
}

/* Ready to record: the live view with the same top and bottom strips as during REC, showing the
 * settings that the next take uses and the buttons. Redrawn about once a second (camera ISO). */
static void raw_draw_live_hud(bool init_clear)
{
    if (!g_svc) return;
    if (init_clear) {
        kern_disp_set_force_full(true);
        g_svc->disp_clear(LCOL_TRANSP);
        raw_scopes_forget();
        raw_draw_guides();
    }

    lb_sensor_t live = kern_sensor_live();
    bool wrong_sensor = g_rec_tap != S5RV_TAP_SRO0_BIN && !kern_sensor_open_gate(live);
    const char *why = kern_sensor_config_error(g_rec_tap, g_rec_mode, g_rec_codec & 0x7fU, g_rec_crop, g_rec_ssd);
    bool blocked = wrong_sensor || why;
    /* Top strip: STBY, then codec, crop and ISO of the next take. */
    g_svc->disp_fill_rect(0, 0, 720, 34, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 34, 720, 1, LCOL_SUBTLE);
    g_svc->disp_ui_icon(14, 13, LUI_ICON_DOT, LCOL_DIM_GRAY);
    g_svc->disp_ui_text(28, 7, blocked ? "WAIT" : "STBY",
                        blocked ? LCOL_YELLOW : LCOL_OFFWHITE, LUI_FONT_SM);
    char expo[40];
    raw_expo_text(expo, sizeof(expo));
    g_svc->disp_ui_text(84, 7, expo, g_iso_hint ? LCOL_YELLOW : LCOL_WHITE, LUI_FONT_SM);
    char iso[24] = "";
    bool iso_off = false;
    if (!g_rec_iso_cam && g_rec_iso) {
        /* Lossy S5RAW 2 codecs quantise to this ISO's noise. If the camera is set to a
         * different ISO, a lower one shows coarser steps and a higher one wastes space. */
        const uint8_t c = g_rec_codec & 0x7FU;
        const bool noise_codec = (g_rec_codec & RAW_CODEC_AUTO) || s5rv_is_gm(c) ||
                                 (c >= S5RV_CODEC_S5R2_HQ && c <= S5RV_CODEC_S5R2_V30);
        const uint32_t ci = kern_inst_camera_iso();
        iso_off = noise_codec && ci && s5r2_iso_model_of(ci) != g_rec_iso;
        if (iso_off)
            snprintf(iso, sizeof(iso), "M%u/%u", (unsigned)s5r2_iso_of_model(g_rec_iso), (unsigned)ci);
        else
            snprintf(iso, sizeof(iso), "M%u", (unsigned)s5r2_iso_of_model(g_rec_iso));
    }
    char top[72];
    const bool usb2      = g_rec_ssd && kern_ssd_slow_link();
    const char *dest_tag = usb2 ? "USB2 " : g_rec_ssd ? "SSD " : "";
    const char *tap_tag  = (g_rec_tap == S5RV_TAP_SEN_1X1) ? "6K " :
                           (g_rec_tap == S5RV_TAP_SEN_3K)  ? "6K3K " : "";
    const char *cdc_lbl  = codec_hud_label(g_rec_codec);
    const char *crp_lbl  = crop_short_label(g_rec_crop);
    const int left_end   = 84 + g_svc->disp_ui_measure(expo, LUI_FONT_SM) + 12;
    snprintf(top, sizeof(top), "%s%s%s %s%s%s",
             dest_tag, tap_tag, cdc_lbl, crp_lbl, iso[0] ? " " : "", iso);
    if (iso[0] && (706 - g_svc->disp_ui_measure(top, LUI_FONT_SM) < left_end))
        snprintf(top, sizeof(top), "%s%s%s %s", dest_tag, tap_tag, cdc_lbl, crp_lbl);
    if (tap_tag[0] && (706 - g_svc->disp_ui_measure(top, LUI_FONT_SM) < left_end))
        snprintf(top, sizeof(top), "%s%s %s", dest_tag, cdc_lbl, crp_lbl);
    if (706 - g_svc->disp_ui_measure(top, LUI_FONT_SM) < left_end)
        snprintf(top, sizeof(top), "%s%s", dest_tag, cdc_lbl);
    g_svc->disp_ui_text_right(706, 7, top, (usb2 || iso_off) ? LCOL_YELLOW : LCOL_WHITE, LUI_FONT_SM);
    if ((g_rec_hud & LRAW_HUD_STBY_CLIP) || (kern_raw_monitor_mode() & (LB_WAVE | LB_FALSE))) {
        uint16_t clip10 = raw_scope_clip_x10(kern_raw_monitor_samples());
        if (clip10 != 0xFFFFU) {
            char cs[16];
            snprintf(cs, sizeof(cs), "Clip %u.%u%%", (unsigned)(clip10 / 10U), (unsigned)(clip10 % 10U));
            int cx = 84 + g_svc->disp_ui_measure(expo, LUI_FONT_SM) + 14;
            int cw = g_svc->disp_ui_measure(cs, LUI_FONT_SM);
            int max_x = 706 - g_svc->disp_ui_measure(top, LUI_FONT_SM) - 10;
            if (cx + cw <= max_x) {
                uint8_t ccol = (clip10 >= 20U) ? LCOL_RED : (clip10 >= 5U) ? LCOL_YELLOW : LCOL_OFFWHITE;
                g_svc->disp_ui_text(cx, 7, cs, ccol, LUI_FONT_SM);
            }
        }
    }

    /* Bottom strip: the buttons, then the last take (or the card speed the settings need). */
    g_svc->disp_fill_rect(0, 446, 720, 34, LCOL_SHADE50);
    g_svc->disp_fill_rect(0, 445, 720, 1, LCOL_SUBTLE);
    if (blocked) {
        char hint[64];
        if (wrong_sensor) kern_sensor_hint(live, hint, sizeof(hint));
        else snprintf(hint, sizeof(hint), "%s", why);
        g_svc->disp_ui_text(14, 453, hint, LCOL_YELLOW, LUI_FONT_SM);
        g_svc->disp_ui_text_right(706, 453, "SET Menu", LCOL_OFFWHITE, LUI_FONT_SM);
    } else {
        const char *keys = g_iso_hint ? "ISO screen open: dials set ISO, half-press closes" :
                           g_dials_asleep ? "Camera dials asleep: half-press once to wake them" :
                           "REC Record   SET Menu   Q Home   L/R Scopes";
        g_svc->disp_ui_text(14, 453, keys, (g_iso_hint || g_dials_asleep) ? LCOL_YELLOW : LCOL_OFFWHITE,
                            LUI_FONT_SM);
        char right[28];
        uint8_t rcol = LCOL_OFFWHITE;
        if (g_have_rec && g_rec.stop_reason != 0U) {
            snprintf(right, sizeof(right), "%s", g_rec.stop_reason == 4U ? "Check Tap (SET)" : "Error (SET)");
            rcol = LCOL_CRIMSON;
        } else if (g_have_rec) {
            const char *bn = strrchr(g_rec.clip_path, g_rec.clip_path[0] == 'S' ? '/' : '\\');
            if (!bn) bn = strrchr(g_rec.clip_path, '/');
            bn = bn ? (bn + 1) : g_rec.clip_path;
            snprintf(right, sizeof(right), "%.6s %uF", bn[0] ? bn : "CLIP", (unsigned)g_rec.frames_recorded);
            if (g_rec.frames_dropped) {
                snprintf(right, sizeof(right), "%.6s  DROP %u", bn, (unsigned)g_rec.frames_dropped);
                rcol = LCOL_YELLOW;
            }
        } else if (g_rec_mode == S5RV_REC_BURST) {
            snprintf(right, sizeof(right), "Burst DDR");
        } else if (g_rec_tap == S5RV_TAP_SEN_3K && g_rec_crop == S5RV_CROP_FULL) {
            /* RAW349, 359 and 360: 51 ms encodes per frame, 9-12 fps recorded. */
            snprintf(right, sizeof(right), "OG: about 10 fps");
            rcol = LCOL_YELLOW;
        } else {
            uint32_t est = est_mbps_24p(g_rec_codec & 0x7FU, g_rec_crop);
            char left[20];
            fmt_left(left, sizeof(left), (g_rec_ssd && kern_ssd_rtos_mounted()) ? kern_exfat_free_bytes() : 0ULL,
                     est * 10U);
            snprintf(right, sizeof(right), left[0] ? "~%u MB/s  %s" : "~%u MB/s%s", (unsigned)est, left);
        }
        g_svc->disp_ui_text_right(706, 453, right, rcol, LUI_FONT_SM);
    }

    raw_scopes_all();
    g_svc->disp_commit();
    if (init_clear) kern_disp_set_force_full(false);
    g_live_drawn_ms = g_svc->time_ms ? g_svc->time_ms() : 0U;
}

static bool raw_rec_progress_cb(const lantern_raw_rec_progress_t *prog, void *ctx)
{
    (void)ctx;
    if (kern_raw_monitor_scope_only()) {
        raw_scopes_step();
        g_svc->disp_commit();
        return true;
    }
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
    uint8_t ok  = th ? th->ok : LCOL_GREEN;
    uint8_t wrn = th ? th->warn : LCOL_YELLOW;
    uint8_t err = th ? th->err : LCOL_RED;
    uint8_t brd = th ? th->border : LCOL_DIM_GRAY;
    uint8_t pnl = th ? th->panel_bg : LCOL_BLACK;

    g_svc->disp_clear(bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_fill_rect(0, 48, 720, 1, brd);
    g_svc->disp_ui_text(24, 12, "SD SPEED TEST", LCOL_WHITE, LUI_FONT_LG);

    char hdr[40];
    snprintf(hdr, sizeof(hdr), "Pass %u / %u  %s",
             (unsigned)(pass_idx + 1U), (unsigned)pass_total,
             chunk_label ? chunk_label : "");
    g_svc->disp_ui_text_right(696, 15, hdr, dim, LUI_FONT_SM);

    /* Overall monochrome progress bar */
    uint32_t done_cnt = 0;
    for (uint32_t i = 0; i < 5U; i++) if (st->done_flag[i]) done_cnt++;
    int fill_w = (int)((done_cnt * 668U) / 5U);
    if (!finished_pass && fill_w < 600) fill_w += 54;
    g_svc->disp_fill_rect(24, 66, 672, 16, pnl);
    g_svc->disp_draw_rect(24, 66, 672, 16, brd);
    if (fill_w > 0) g_svc->disp_fill_rect(26, 68, fill_w, 12, LCOL_WHITE);

    static const char *const k_lbls[5] = {
        "64 KB", "256 KB", "1 MB", "4 MB", "64 MB"
    };
    for (uint32_t i = 0; i < 5U; i++) {
        int y = 102 + (int)i * 60;
        bool active = (i == pass_idx && !finished_pass);
        if (active) {
            g_svc->disp_fill_rect(20, y, 680, 50, th ? th->sel_bg : pnl);
            g_svc->disp_draw_rect(20, y, 680, 50, th ? th->sel_border : LCOL_WHITE);
        }
        g_svc->disp_ui_text(34, y + 13, k_lbls[i], fg, LUI_FONT_LG);
        if (st->done_flag[i]) {
            char sp[24];
            snprintf(sp, sizeof(sp), "%u.%u MB/s",
                     (unsigned)(st->done_mbps10[i] / 10U), (unsigned)(st->done_mbps10[i] % 10U));
            uint32_t bar_w = (st->done_mbps10[i] * 360U) / 1000U;
            if (bar_w > 360U) bar_w = 360U;
            uint8_t bc = (st->done_mbps10[i] >= 320U) ? ok :
                         (st->done_mbps10[i] >= 200U) ? wrn : err;
            g_svc->disp_fill_rect(144, y + 19, 360, 12, pnl);
            g_svc->disp_draw_rect(144, y + 19, 360, 12, brd);
            if (bar_w > 0U) g_svc->disp_fill_rect(145, y + 20, (int)bar_w, 10, bc);
            g_svc->disp_ui_text_right(686, y + 15, sp, bc, LUI_FONT_SM);
        } else if (i == pass_idx) {
            g_svc->disp_ui_text(144, y + 15, "Writing...", LCOL_WHITE, LUI_FONT_SM);
        } else {
            g_svc->disp_ui_text(144, y + 15, "Waiting", dim, LUI_FONT_SM);
        }
    }

    g_svc->disp_fill_rect(0, 432, 720, 48, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_fill_rect(0, 432, 720, 1, brd);
    g_svc->disp_ui_text(24, 446, "64 MB pass measures sustained write speed", dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void raw_render_sd_verdict(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    uint32_t mbps10 = g_bench.mbps_x10;
    uint8_t grade_col = (mbps10 >= 320U) ? th->ok :
                        (mbps10 >= 200U) ? th->warn : th->err;
    const char *grade_lbl = (mbps10 >= 1050U) ? "Excellent (V90)" :
                            (mbps10 >= 500U)  ? "Great (V60)" :
                            (mbps10 >= 320U)  ? "Good (V30)" :
                            (mbps10 >= 200U)  ? "Fair (Basic)" : "Too Slow";

    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, "SD CARD VERDICT", LCOL_WHITE, LUI_FONT_LG);

    char sp_big[24];
    snprintf(sp_big, sizeof(sp_big), "%u.%u MB/s", (unsigned)(mbps10 / 10U), (unsigned)(mbps10 % 10U));
    g_svc->disp_ui_text_right(696, 12, sp_big, LCOL_WHITE, LUI_FONT_LG);

    /* Clean Monochrome Rating Summary (y=60..130) */
    g_svc->disp_fill_rect(20, 60, 680, 68, th->panel_bg);
    g_svc->disp_draw_rect(20, 60, 680, 68, th->border);
    g_svc->disp_ui_text(34, 68, grade_lbl, grade_col, LUI_FONT_LG);

    char sub[64];
    snprintf(sub, sizeof(sub), "64M: %u.%u   Tail: %u.%u   Min: %u.%u   Max stall: %u ms",
             (unsigned)(g_bench.sustained_64m_mbps_x10 / 10U), (unsigned)(g_bench.sustained_64m_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_tail_mbps_x10 / 10U), (unsigned)(g_bench.sustained_tail_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_min_chunk_mbps_x10 / 10U), (unsigned)(g_bench.sustained_min_chunk_mbps_x10 % 10U),
             (unsigned)(g_bench.sustained_max_ms ? g_bench.sustained_max_ms : g_bench.max_chunk_ms));
    g_svc->disp_ui_text(34, 98, sub, th->fg_dim, LUI_FONT_SM);

    /* Mode Readiness Checklist (6 clean rows, y=144..408) */
    struct { const char *name; uint32_t need10; } modes[6] = {
        { "1080p Lossless (23 MB/s)", 230U },
        { "3K 2.39:1 S5R2 V30 (30 MB/s)", 300U },
        { "3K 2.39:1 S5R2 Std (36 MB/s)", 360U },
        { "3K 2.39:1 Lossless (40 MB/s)", 400U },
        { "3K Open Gate S5R2 V30 (48 MB/s)", 480U },
        { "3K Open Gate Lossless (64 MB/s)", 640U },
    };
    for (int i = 0; i < 6; i++) {
        int y = 144 + i * 44;
        bool ok = (mbps10 >= modes[i].need10);
        g_svc->disp_ui_text(34, y + 10, modes[i].name, ok ? th->fg : th->fg_dim, LUI_FONT_SM);
        g_svc->disp_ui_text_right(686, y + 10, ok ? "READY" : "BURST",
                                  ok ? th->ok : th->warn, LUI_FONT_SM);
        if (i < 5) g_svc->disp_fill_rect(24, y + 40, 672, 1, th->border);
    }

    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    g_svc->disp_ui_text(24, 446, "Saved SDBENCH.TXT", th->fg_dim, LUI_FONT_SM);
    g_svc->disp_ui_text_right(696, 446, "SET / Q  Back", th->fg, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void raw_sync_scroll(void)
{
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + RAW_VIS_ROWS) g_scroll = g_sel - RAW_VIS_ROWS + 1;
    if (g_scroll < 0) g_scroll = 0;
    if (g_scroll > ROW_COUNT - RAW_VIS_ROWS) g_scroll = ROW_COUNT - RAW_VIS_ROWS;
}

static void raw_render(void)
{
    if (!g_svc) return;
    if (g_show_sd_card && g_have_bench) {
        raw_render_sd_verdict();
        return;
    }

    const lantern_theme_t    *th = g_svc->get_theme();
    const lantern_settings_t *cfg = g_svc->get_settings ? g_svc->get_settings() : NULL;
    uint8_t row_font = (!cfg || cfg->ui_large_font) ? LUI_FONT_LG : LUI_FONT_SM;
    int     row_fh   = (row_font == LUI_FONT_LG) ? 24 : 19;
    raw_sync_scroll();

    g_svc->disp_clear(th->bg);

    /* Minimal Pitch-Black Header (y=0..48) */
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(24, 12, "RAW VIDEO", LCOL_WHITE, LUI_FONT_LG);

    uint32_t est = est_mbps_24p(g_rec_codec & 0x7FU, g_rec_crop);
    char badge_l[24], badge_r[16];
    badge_l[0] = badge_r[0] = '\0';
    uint8_t bcol = th->fg_dim;
    if (g_rec_ssd) {
        snprintf(badge_l, sizeof(badge_l), "~%u MB/s 24p", (unsigned)est);
        snprintf(badge_r, sizeof(badge_r), "%s", kern_ssd_slow_link() ? "USB 2" : (kern_ssd_present() ? "SSD" : "OFF"));
        bcol = kern_ssd_slow_link() ? th->warn : (kern_ssd_present() ? th->ok : th->fg_dim);
    } else if (g_rec_mode == S5RV_REC_BURST) {
        snprintf(badge_l, sizeof(badge_l), "Burst");
        snprintf(badge_r, sizeof(badge_r), "DDR");
        bcol = th->fg_dim;
    } else {
        snprintf(badge_l, sizeof(badge_l), "~%u MB/s 24p", (unsigned)est);
        snprintf(badge_r, sizeof(badge_r), "%s", est <= 24U ? "V30" : est <= 48U ? "V60" : est <= 72U ? "V90" : "Test SD");
        uint32_t tail = g_bench.sustained_tail_mbps_x10;
        if (!tail || (g_bench.mbps_x10 && g_bench.mbps_x10 < tail)) tail = g_bench.mbps_x10;
        bool slow = g_have_bench && tail && 4U * tail < 50U * est;
        if (slow) snprintf(badge_r, sizeof(badge_r), "SD slow");
        bcol = slow || est > 72U ? th->warn : th->fg_dim;
    }
    int rw = g_svc->disp_ui_measure(badge_r, LUI_FONT_SM);
    g_svc->disp_ui_text_right(696, 15, badge_r, bcol, LUI_FONT_SM);
    g_svc->disp_ui_icon(696 - rw - 11, 22, LUI_ICON_BULLET, th->fg_dim);
    g_svc->disp_ui_text_right(696 - rw - 18, 15, badge_l, th->fg_dim, LUI_FONT_SM);

    static const char *const k_diag_lbl[RAW_DIAG_COUNT] = {
        "1-Frame Tap",
        "SEN Pairs",
        "Mount USB SSD",
        "12-Bit Pack Probe",
        "Sensor Probe",
        "Audio-In Probe",
        "Linux Dump",
        "6K Dual Tap Test",
        "Trace Live Sensor",
        "Memory Survey",
        "Trace RCM Still",
        "Exit with Memory Markers",
        "RCM Encode Test",
        "RCM Live Test",
        "RCM Replay Test",
    };

    lb_sensor_t live = kern_sensor_live();
    bool wrong_sensor = g_rec_tap != S5RV_TAP_SRO0_BIN && !kern_sensor_open_gate(live);
    const char *why = kern_sensor_config_error(g_rec_tap, g_rec_mode, g_rec_codec & 0x7fU, g_rec_crop, g_rec_ssd);
    bool blocked = wrong_sensor || why;
    /* Uniform Spacious Rows (8 visible, y=58..394, 42px pitch, 38px tall, 22pt labels!)
     * Row 0 (● REC READY / Back to Live View) uses the exact same height & font as every row. */
    static const char *const k_labels[ROW_COUNT] = {
        "REC READY",
        "Mode",
        "USB SSD",
        "Codec",
        "Compression",
        "Codec ISO",
        "Crop",
        "Sensor Tap",
        "Audio",
        "Split",
        "Cooling Fan",
        "HUD",
        "SD Speed Test",
        "Diagnostics",
        "Home Menu",
    };

    for (int vis = 0; vis < RAW_VIS_ROWS; vis++) {
        int i = g_scroll + vis;
        if (i >= ROW_COUNT) break;
        int y = 58 + vis * 42;
        int row_h = 38;
        bool sel = (i == g_sel);
        if (sel) {
            g_svc->disp_fill_rect(20, y, 676, row_h, th->sel_bg);
            g_svc->disp_draw_rect(20, y, 676, row_h, th->sel_border);
            if (i != ROW_REC)
                g_svc->disp_ui_icon(32, y + (row_h - 10) / 2, LUI_ICON_PTR, LCOL_WHITE);
        }
        int ly = y + (row_h - row_fh) / 2;
        int vy = y + (row_h - 19) / 2;
        uint8_t lcol = (i == ROW_REC) ? th->err : (sel ? th->sel_fg : th->fg);
        if (i == ROW_REC) {
            g_svc->disp_ui_icon(32, y + (row_h - 8) / 2, LUI_ICON_DOT, th->err);
            g_svc->disp_ui_text(52, ly,
                                wrong_sensor ? "CHECK SENSOR" : why ? "CHECK SETUP" : (g_rec_ssd && kern_ssd_slow_link()) ? "REC READY (USB 2)" : "REC READY",
                                th->err, row_font);
        } else {
            const char *lbl = (i == ROW_BENCH && g_rec_ssd) ? "SSD Speed Test" : k_labels[i];
            g_svc->disp_ui_text(52, ly, lbl, lcol, row_font);
        }

        char val[44];
        val[0] = '\0';
        uint8_t vcol = sel ? th->sel_fg : th->fg;
        bool show_warn = false;

        switch (i) {
            case ROW_REC:
                snprintf(val, sizeof(val), "Back to Live View");
                if (!sel) vcol = th->fg_dim;
                break;
            case ROW_MODE:
                if (g_rec_ssd) {
                    snprintf(val, sizeof(val), "%s", kern_ssd_present() ? "Stream (USB SSD)" : "USB SSD (Offline)");
                    vcol = kern_ssd_present() ? th->ok : th->warn;
                } else {
                    snprintf(val, sizeof(val), "%s", g_rec_mode == S5RV_REC_STREAM ? "Stream (SD)" : "Burst (DDR)");
                }
                break;
            case ROW_SSD:
                if (kern_ssd_present()) {
                    char st_s[40];
                    kern_ssd_status_str(st_s, sizeof(st_s));
                    if (kern_ssd_slow_link()) {
                        snprintf(val, sizeof(val), "USB 2 (SET Unmount)");
                        vcol = th->warn;
                    } else {
                        snprintf(val, sizeof(val), "Ready (SET Unmount)");
                        vcol = th->ok;
                    }
                    (void)st_s;
                } else {
                    snprintf(val, sizeof(val), "Mount SSD (SET)");
                    if (!sel) vcol = th->fg_dim;
                }
                break;
            case ROW_CODEC:
                snprintf(val, sizeof(val), "%s", raw_rcm12(g_rec_codec) ? "HW RCM 12-Bit" :
                         codec_friendly_label(g_rec_codec));
                break;
            case ROW_COMPRESSION:
                if (raw_rcm12(g_rec_codec))
                    snprintf(val, sizeof(val), "%s", rcm_quality(g_rec_codec));
                else {
                    snprintf(val, sizeof(val), "Set by codec");
                    if (!sel) vcol = th->fg_dim;
                }
                break;
            case ROW_ISO:
                if (g_rec_iso_cam) {
                    uint32_t ci = kern_inst_camera_iso();
                    if (ci) {
                        snprintf(val, sizeof(val), "Camera (%u)", (unsigned)ci);
                    } else {
                        snprintf(val, sizeof(val), "Camera (Auto)");
                        show_warn = true;
                    }
                } else if (g_rec_iso) {
                    snprintf(val, sizeof(val), "ISO %u", (unsigned)s5r2_iso_of_model(g_rec_iso));
                } else {
                    snprintf(val, sizeof(val), "Not Set");
                    vcol = th->fg_dim;
                }
                break;
            case ROW_CROP:
                snprintf(val, sizeof(val), "%s", crop_friendly_label(g_rec_crop));
                break;
            case ROW_TAP:
                snprintf(val, sizeof(val), "%s",
                         g_rec_tap == S5RV_TAP_SEN_1X1 ? "6K Full Readout" :
                         (g_rec_tap == S5RV_TAP_SEN_3K ? "6K -> 3K Oversampled" : "Live (3K / 4K)"));
                if (wrong_sensor) vcol = th->warn;
                else if (g_rec_tap == S5RV_TAP_SEN_3K) vcol = th->ok;
                break;
            case ROW_AUDIO:
                if (!g_rec_audio) {
                    snprintf(val, sizeof(val), "Off (%s) [SET]", tc_mode_short(g_rec_tc_mode));
                    if (!sel) vcol = th->fg_dim;
                } else if (g_rec_aud_fx) {
                    snprintf(val, sizeof(val), "48k+FX * %s [SET]", tc_mode_short(g_rec_tc_mode));
                    vcol = th->ok;
                } else {
                    snprintf(val, sizeof(val), "48kHz * %s [SET]", tc_mode_short(g_rec_tc_mode));
                }
                break;
            case ROW_SPLIT:
                snprintf(val, sizeof(val), "%s", g_rec_split ? "3.5 GB (~4 min)" : "Single File");
                break;
            case ROW_FAN:
                snprintf(val, sizeof(val), "%s", g_rec_fan ? "Fast (REC)" : "Stock");
                if (g_rec_fan) vcol = th->ok;
                break;
            case ROW_HUD: {
                bool on = (g_rec_hud & (1U << g_hud_item)) != 0U;
                const char *st_txt = on ? "ON" : "OFF";
                if (g_hud_item == 6U) {
                    st_txt = !on ? "Off" : (g_rec_frame_crop ? "Crop" : "Full 3:2");
                }
                int sw = g_svc->disp_ui_measure(st_txt, LUI_FONT_SM);
                g_svc->disp_ui_text_right(680, vy, st_txt, on ? th->ok : th->fg_dim, LUI_FONT_SM);
                g_svc->disp_ui_text_right(680 - sw - 8, vy, k_hud_item_lbl[g_hud_item], lcol, LUI_FONT_SM);
                break;
            }
            case ROW_BENCH:
                if (g_rec_ssd && g_have_ssd_bench) {
                    snprintf(val, sizeof(val), "%u.%u MB/s",
                             (unsigned)(g_ssd_bench_mbps10 / 10U), (unsigned)(g_ssd_bench_mbps10 % 10U));
                    vcol = (g_ssd_bench_mbps10 >= est * 10U) ? th->ok : th->warn;
                } else if (!g_rec_ssd && g_have_bench) {
                    snprintf(val, sizeof(val), "%u.%u MB/s",
                             (unsigned)(g_bench.mbps_x10 / 10U), (unsigned)(g_bench.mbps_x10 % 10U));
                } else {
                    snprintf(val, sizeof(val), "Run 64 MB Test");
                    if (!sel) vcol = th->fg_dim;
                }
                break;
            case ROW_DIAG:
                snprintf(val, sizeof(val), "%s",
                         (g_diag_sel == 2U && kern_ssd_rtos_mounted()) ? "Unmount USB SSD" :
                         (g_diag_sel == 8U && kern_sensor_trace_active()) ? "Save Sensor Trace" :
                         (g_diag_sel == 10U && kern_rcm_trace_active()) ? "Save RCM Trace" :
                         (g_diag_sel == 9U && kern_memsurvey_active()) ? "Save Memory Survey" : k_diag_lbl[g_diag_sel]);
                break;
            case ROW_HOME:
                break;
            default:
                break;
        }

        if (i != ROW_HUD && val[0]) {
            int rx = show_warn ? (680 - 18) : 680;
            g_svc->disp_ui_text_right(rx, vy, val, vcol, LUI_FONT_SM);
            if (show_warn) {
                g_svc->disp_ui_icon(680 - 13, y + (row_h - 12) / 2, LUI_ICON_WARN, th->warn);
            }
        }
    }

    /* Subtle 2px Monochrome Scrollbar (x=706) */
    {
        int track_y = 58, track_h = RAW_VIS_ROWS * 42 - 4;
        g_svc->disp_fill_rect(706, track_y, 2, track_h, th->border);
        int thumb_h = (track_h * RAW_VIS_ROWS) / ROW_COUNT;
        if (thumb_h < 28) thumb_h = 28;
        int max_scr = ROW_COUNT - RAW_VIS_ROWS;
        int thumb_y = track_y + (max_scr > 0 ? ((track_h - thumb_h) * g_scroll) / max_scr : 0);
        g_svc->disp_fill_rect(705, thumb_y, 4, thumb_h, LCOL_LTGRAY);
    }

    /* Subtle Sub-Bar (y=400..424): latest clip/diag status or helpful tip */
    char stat[76];
    uint8_t scol = th->fg_dim;
    if (g_sel == ROW_COMPRESSION) {
        const char *tip = !raw_rcm12(g_rec_codec) ? "Select HW RCM 12-Bit to adjust compression." :
            !raw_show_experimental() ? "Enable Experimental in Settings for lossy compression." :
            !g_rec_ssd && g_rec_tap == S5RV_TAP_SRO0_BIN ?
                "SD at 24p: start with 1080p or Scope. Check drops on detailed shots." :
            s5rv_is_gm(g_rec_codec) ? "Experimental. Coarser steps save space. Rate varies with detail." :
                "Preserves all 12 bits. Rate varies with ISO and detail.";
        snprintf(stat, sizeof(stat), "%s", tip);
    } else if (g_sel == ROW_ISO) {
        snprintf(stat, sizeof(stat), s5rv_is_gm(g_rec_codec) ?
                 "Camera follows gain. Manual selects the RAW curve. High ISO from 2000." :
                 "Sets the noise model. Set gain on the camera.");
    } else if ((g_sel == ROW_TAP && g_rec_tap != S5RV_TAP_SRO0_BIN) || (g_sel == ROW_REC && blocked)) {
        if (why && !wrong_sensor) snprintf(stat, sizeof(stat), "%s", why);
        else kern_sensor_hint(live, stat, sizeof(stat));
        scol = blocked ? th->warn : th->fg_dim;
    } else if (g_last_status_kind == 2U && g_have_diag) {
        snprintf(stat, sizeof(stat), "%.72s", g_diag_msg);
        scol = (g_diag_sel == 12U && !strstr(g_diag_msg, "B2B12 EXACT")) ? th->warn :
               (g_diag_sel == 14U && !strstr(g_diag_msg, "12 EXACT")) ? th->warn :
               (g_diag_sel == 13U && !strstr(g_diag_msg, "2/2 full saved")) ? th->warn :
               (g_diag_sel == 7U && !kern_sensor_open_gate(live)) ? th->warn :
               (strstr(g_diag_msg, "ERR") || strstr(g_diag_msg, "FAIL")) ? th->err :
               (strstr(g_diag_msg, "NO EXACT") || strstr(g_diag_msg, "LOW FPS")) ? th->warn : th->ok;
    } else if (g_last_status_kind == 1U && g_have_rec && g_rec.stop_reason != 0U) {
        snprintf(stat, sizeof(stat), "%.72s", g_rec.detail);
        scol = th->err;
    } else if (g_last_status_kind == 1U && g_have_rec) {
        const char *bn = strrchr(g_rec.clip_path, g_rec.clip_path[0] == 'S' ? '/' : '\\');
        if (!bn) bn = strrchr(g_rec.clip_path, '/');
        bn = bn ? (bn + 1) : g_rec.clip_path;
        uint32_t shz = g_rec.sensor_hz_x100;
        bool hfr_rcm = g_rec_tap == S5RV_TAP_SRO0_BIN &&
                       s5rv_codec_is_hw_rcm((s5rv_codec_t)(g_rec_codec & 0x7FU));
        if (g_rec.frames_dropped && shz > 2600U && !hfr_rcm) {
            snprintf(stat, sizeof(stat), "%.10s  %u.%u fps  Drop %u  (Camera %uHz - set 24p!)",
                     bn[0] ? bn : "CLIP",
                     (unsigned)(g_rec.fps_x10 / 10U), (unsigned)(g_rec.fps_x10 % 10U),
                     (unsigned)g_rec.frames_dropped, (unsigned)((shz + 50U) / 100U));
        } else {
            snprintf(stat, sizeof(stat), "%.10s  %u frames  %u.%u fps  %u.%u MB/s  Drop %u",
                     bn[0] ? bn : "CLIP",
                     (unsigned)g_rec.frames_recorded,
                     (unsigned)(g_rec.fps_x10 / 10U), (unsigned)(g_rec.fps_x10 % 10U),
                     (unsigned)(g_rec.sd_mbps_x10 / 10U), (unsigned)(g_rec.sd_mbps_x10 % 10U),
                     (unsigned)g_rec.frames_dropped);
        }
        scol = g_rec.frames_dropped ? th->warn : th->ok;
    } else if (g_have_diag) {
        snprintf(stat, sizeof(stat), "%.72s", g_diag_msg);
        scol = th->ok;
    } else if (g_rec_ssd && kern_ssd_slow_link() && g_rec_tap == S5RV_TAP_SEN_1X1 &&
               g_rec_crop != S5RV_CROP_1080P) {
        snprintf(stat, sizeof(stat), "USB 2 is too slow for 6K 24p. Check cable and link.");
        scol = th->warn;
    } else if (raw_rcm12(g_rec_codec)) {
        snprintf(stat, sizeof(stat), "RCM %s%s. Variable rate; check drops at your speed.",
                 rcm_quality(g_rec_codec), s5rv_is_gm(g_rec_codec) ? " lossy" : "");
        scol = s5rv_is_gm(g_rec_codec) ? th->warn : th->fg_dim;
    } else if (s5rv_codec_is_fast_raw((s5rv_codec_t)(g_rec_codec & 0x7FU)) && g_rec_tap == S5RV_TAP_SEN_1X1) {
        if (g_rec_ssd && (g_rec_codec & 0x7FU) == S5RV_CODEC_HW12P && est >= 553U) {
            snprintf(stat, sizeof(stat), "Dual plane 12-bit. 24p needs %u MB/s. Use updated Studio.", (unsigned)est);
            scol = th->warn;
        } else {
            snprintf(stat, sizeof(stat), "SSD RAW needs ~%u MB/s at 24p. Export DNG in Studio.", (unsigned)est);
            scol = th->ok;
        }
    } else if (g_rec_tap == S5RV_TAP_SEN_3K) {
        snprintf(stat, sizeof(stat), "Set camera to 24p (23.98p) for 6K->3K 24p. Best: 2.39:1.");
        scol = th->warn;
    } else if (g_rec_tap == S5RV_TAP_SEN_1X1) {
        snprintf(stat, sizeof(stat), "6K/5K/4K 24p: use Direct 12-Bit or Fast 10/8-Bit Log + USB 3 SSD.");
        scol = th->warn;
    } else if (g_rec_codec == (RAW_CODEC_AUTO | S5RV_CODEC_S5R2_V30)) {
        snprintf(stat, sizeof(stat), "Set camera to 24p (23.98p). 24p Auto lossy (2.0-6.0s).");
    } else {
        snprintf(stat, sizeof(stat), "Set camera to 24p (23.98p) for 24p RAW capture.");
    }
    g_svc->disp_ui_text(24, 402, stat, scol, LUI_FONT_SM);

    /* Minimal Monochrome Footer (y=432..480) */
    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    {
        int x = 24, ty = 446;
        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_LEFT, th->fg); x += 8;
        g_svc->disp_ui_text(x, ty, "/", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("/", LUI_FONT_SM) + 2;
        g_svc->disp_ui_icon(x, ty + 4, LUI_ICON_RIGHT, th->fg); x += 12;
        const char *lr_lbl = (g_sel == ROW_HUD) ? "Item" : "Adjust";
        g_svc->disp_ui_text(x, ty, lr_lbl, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(lr_lbl, LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "SET", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("SET", LUI_FONT_SM) + 7;
        const char *set_lbl = (g_sel == ROW_HUD) ? "On/Off" : "Select";
        g_svc->disp_ui_text(x, ty, set_lbl, th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure(set_lbl, LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "DISP", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("DISP", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Live", th->fg_dim, LUI_FONT_SM); x += g_svc->disp_ui_measure("Live", LUI_FONT_SM) + 20;

        g_svc->disp_ui_text(x, ty, "Q", th->fg, LUI_FONT_SM); x += g_svc->disp_ui_measure("Q", LUI_FONT_SM) + 7;
        g_svc->disp_ui_text(x, ty, "Home", th->fg_dim, LUI_FONT_SM);
    }
    g_svc->disp_commit();
}

static void raw_do_record(void)
{
    if (!g_svc || !g_svc->capture_raw_record) return;
    raw_save_settings();
    /* Switch immediately to the flicker-free transparent Live-View REC HUD! */
    if (g_rec_tap == S5RV_TAP_SRO0_BIN || (kern_sensor_open_gate(kern_sensor_live()) &&
        !kern_sensor_config_error(g_rec_tap, g_rec_mode, g_rec_codec & 0x7fU, g_rec_crop, g_rec_ssd)))
        raw_draw_rec_hud(NULL, true);

    lantern_raw_rec_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.codec_id           = g_rec_codec & 0x7FU;
    cfg.auto_quality       = (g_rec_codec & RAW_CODEC_AUTO) ? 1U : 0U;
    cfg.iso_model          = g_rec_iso_cam ? LRAW_ISO_CAMERA : g_rec_iso;
    cfg.crop_id            = g_rec_crop;
    cfg.tap_source         = g_rec_tap;
    cfg.usb_ssd            = g_rec_ssd;
    cfg.rec_mode           = g_rec_mode;
    cfg.enable_payload_crc = (g_rec_mode == S5RV_REC_BURST) ? 1U : 0U;
    cfg.enable_audio       = g_rec_audio;
    cfg.max_frames         = 0U;
    cfg.split_bytes        = g_rec_split ? S5RV_DEFAULT_SPLIT_BYTES : 0ULL;
    cfg.fan_boost          = g_rec_fan;
    cfg.tc_mode            = g_rec_tc_mode;
    cfg.ltc_mute           = g_rec_ltc_mute;
    cfg.aud_fx_en          = (g_rec_audio && g_rec_aud_fx) ? 1U : 0U;
    cfg.aud_gate           = g_rec_aud_gate;
    cfg.aud_eq_lo          = g_rec_aud_lo;
    cfg.aud_eq_mid         = g_rec_aud_mid;
    cfg.aud_eq_hi          = g_rec_aud_hi;
    cfg.aud_comp           = g_rec_aud_comp;
    cfg.aud_norm           = g_rec_aud_norm;

    memset(&g_rec, 0, sizeof(g_rec));
    /* Dials keep working during the take. The ISO key does not: the
     * noise-matched codecs and the clip metadata use the ISO at REC. */
    kern_input_raw_exposure(LB_EXPO_DIALS);
    g_iso_hint = false;
    g_dials_asleep = false;
    g_take_free_bytes = (g_rec_ssd && kern_ssd_rtos_mounted()) ? kern_exfat_free_bytes() : 0ULL;
    kern_raw_monitor_set_clip(false);
    kern_raw_monitor_take(true);
    int rec_rc = g_svc->capture_raw_record(&cfg, &g_rec, raw_rec_progress_cb, NULL);
    if (rec_rc != 0 || g_rec.frames_recorded == 0U) {
        lantern_log_printf("RAWREC: failed rc=%d stop=%u frames=%u tap=%u codec=%u crop=%u ssd=%u detail='%s'\n",
                           rec_rc, (unsigned)g_rec.stop_reason, (unsigned)g_rec.frames_recorded,
                           (unsigned)cfg.tap_source, (unsigned)cfg.codec_id, (unsigned)cfg.crop_id,
                           (unsigned)cfg.usb_ssd, g_rec.detail);
    }
    kern_raw_monitor_take(false);
    kern_raw_monitor_set_clip(g_view == VIEW_LIVE && (g_rec_hud & LRAW_HUD_STBY_CLIP) != 0U);
    {
        uint32_t now = g_svc->time_ms ? g_svc->time_ms() : 0U;
        g_expo_settle_ms = now + 2500U;
        g_last_preview_ms = now;
    }
    kern_disp_set_force_full(true);
    g_have_rec = true;
    g_last_status_kind = 1U;
    raw_refresh_summary();
}

typedef struct {
    uint32_t last_mib;
    bool     cancelled;
} raw_ssd_bench_ui_t;

extern void kern_input_poll_hw(void);

static bool raw_ssd_bench_progress_cb(uint32_t done_mib, uint32_t total_mib,
                                      uint32_t cur_mbps_x10, uint32_t worst_ms, void *ctx)
{
    raw_ssd_bench_ui_t *ui = (raw_ssd_bench_ui_t *)ctx;
    if (!g_svc || !ui) return true;

    kern_input_poll_hw();
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (ev.pressed && (ev.btn == LBTN_Q || ev.btn == LBTN_DISP)) {
            ui->cancelled = true;
            return false;
        }
    }

    if (done_mib != 0U && done_mib < total_mib && done_mib < ui->last_mib + 64U) {
        return true;
    }
    ui->last_mib = done_mib;

    const lantern_theme_t *th = g_svc->get_theme ? g_svc->get_theme() : NULL;
    uint8_t bg  = th ? th->bg : LCOL_BLACK;
    uint8_t fg  = th ? th->fg : LCOL_WHITE;
    uint8_t dim = th ? th->fg_dim : LCOL_DIM_GRAY;
    uint8_t ok  = th ? th->ok : LCOL_GREEN;
    uint8_t wrn = th ? th->warn : LCOL_YELLOW;
    uint8_t brd = th ? th->border : LCOL_DIM_GRAY;
    uint8_t pnl = th ? th->panel_bg : LCOL_BLACK;

    uint32_t pct = total_mib ? (done_mib * 100U) / total_mib : 100U;
    if (pct > 100U) pct = 100U;

    g_svc->disp_clear(bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_fill_rect(0, 48, 720, 1, brd);
    g_svc->disp_ui_text(24, 12, "SSD SUSTAINED SPEED TEST", fg, LUI_FONT_LG);

    char line[64];
    snprintf(line, sizeof(line), "Streaming %u / %u MB (%u%%)",
             (unsigned)done_mib, (unsigned)total_mib, (unsigned)pct);
    g_svc->disp_ui_text(24, 82, line, fg, LUI_FONT_LG);

    g_svc->disp_fill_rect(24, 126, 672, 18, pnl);
    g_svc->disp_draw_rect(24, 126, 672, 18, brd);
    g_svc->disp_fill_rect(26, 128, (int)((pct * 668U) / 100U), 14, fg);

    snprintf(line, sizeof(line), "Live Sustained:  %u.%u MB/s",
             (unsigned)(cur_mbps_x10 / 10U), (unsigned)(cur_mbps_x10 % 10U));
    uint8_t scol = (cur_mbps_x10 >= 2500U) ? ok : (cur_mbps_x10 >= 1500U ? wrn : fg);
    g_svc->disp_ui_text(24, 174, line, scol, LUI_FONT_LG);

    snprintf(line, sizeof(line), "Worst 4 MiB Chunk:  %u ms", (unsigned)worst_ms);
    g_svc->disp_ui_text(24, 218, line, dim, LUI_FONT_SM);
    g_svc->disp_ui_text(24, 260, "Testing 2 GiB continuous exFAT write (128 MiB pre-alloc).", dim, LUI_FONT_SM);
    g_svc->disp_ui_text(24, 290, "Press Q or DISP to stop early and keep measurement.", dim, LUI_FONT_SM);
    g_svc->disp_commit();
    return true;
}

static void raw_do_sd_bench(void)
{
    if (!g_svc) return;
    if (g_rec_ssd) {
        if (!kern_ssd_rtos_mounted()) {
            snprintf(g_diag_msg, sizeof(g_diag_msg), "Mount USB SSD first to benchmark");
            g_have_diag = true;
            g_last_status_kind = 2U;
            return;
        }
        raw_ssd_bench_ui_t ui = { 0U, false };
        uint32_t stream10 = 0U, tail10 = 0U;
        int rc = kern_ssd_bench_sustained(2048U, &stream10, &tail10, g_diag_msg, sizeof(g_diag_msg),
                                          raw_ssd_bench_progress_cb, &ui);
        kern_disp_set_force_full(true);
        if (rc == 0 && stream10 > 0U) {
            g_ssd_bench_mbps10 = (tail10 > 0U && tail10 < stream10) ? tail10 : stream10;
            g_have_ssd_bench   = true;
        }
        g_have_diag = true;
        g_last_status_kind = 2U;
        raw_refresh_summary();
        return;
    }
    if (!g_svc->capture_sd_bench) return;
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

/* Progress screen for the Linux image dump (about 40 MB to the card). */
static void raw_lxdump_progress_cb(size_t done, size_t total, void *ctx)
{
    uint32_t *last_pct = (uint32_t *)ctx;
    if (!g_svc || !last_pct) return;
    uint32_t pct = total ? (uint32_t)((done * 100U) / total) : 100U;
    if (pct == *last_pct) return;
    *last_pct = pct;

    const lantern_theme_t *th = g_svc->get_theme ? g_svc->get_theme() : NULL;
    uint8_t brd = th ? th->border : LCOL_DIM_GRAY;
    uint8_t dim = th ? th->fg_dim : LCOL_DIM_GRAY;
    g_svc->disp_clear(th ? th->bg : LCOL_BLACK);
    g_svc->disp_fill_rect(0, 0, 720, 48, th ? th->header_bg : LCOL_BLACK);
    g_svc->disp_fill_rect(0, 48, 720, 1, brd);
    g_svc->disp_ui_text(24, 12, "LINUX DUMP TO SD", LCOL_WHITE, LUI_FONT_LG);
    char line[48];
    snprintf(line, sizeof(line), "Copying %u / %u MB (%u%%)",
             (unsigned)(done >> 20), (unsigned)(total >> 20), (unsigned)pct);
    g_svc->disp_ui_text(24, 80, line, LCOL_WHITE, LUI_FONT_LG);
    g_svc->disp_fill_rect(24, 124, 672, 18, th ? th->panel_bg : LCOL_BLACK);
    g_svc->disp_draw_rect(24, 124, 672, 18, brd);
    g_svc->disp_fill_rect(26, 126, (int)((pct * 668U) / 100U), 14, LCOL_WHITE);
    g_svc->disp_ui_text(24, 168, "Kernel, DTB, RootFS1, RootFS2", dim, LUI_FONT_SM);
    g_svc->disp_ui_text(24, 198, "Read-only copy. Keep the SD card inserted.", dim, LUI_FONT_SM);
    g_svc->disp_commit();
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
    if (g_diag_sel == 10) {
        (void)kern_rcm_trace_toggle(g_diag_msg, sizeof(g_diag_msg));
    } else if (kern_rcm_trace_active()) {
        snprintf(g_diag_msg, sizeof(g_diag_msg), "Save RCM Trace first");
    } else if (g_diag_sel == 14) {
        (void)kern_rcm_replay_test(g_diag_msg, sizeof(g_diag_msg));
    } else if (g_diag_sel == 13) {
        (void)kern_rcm_live_test(g_diag_msg, sizeof(g_diag_msg));
    } else if (g_diag_sel == 12) {
        (void)kern_rcm_encode_test(g_diag_msg, sizeof(g_diag_msg));
    } else if (g_diag_sel == 11) {
        snprintf(g_diag_msg, sizeof(g_diag_msg), "Exiting. Power off with the switch, then start Lightbulb");
        kern_request_marker_exit();
    } else if (g_diag_sel == 9) {
        (void)kern_memsurvey_toggle(g_diag_msg, sizeof(g_diag_msg));
    } else if (g_diag_sel == 8) {
        (void)kern_sensor_trace_toggle(g_diag_msg, sizeof(g_diag_msg));
    } else if (g_diag_sel == 7) {
        (void)kern_raw_sen_dual(g_diag_msg, sizeof(g_diag_msg));
        kern_disp_set_force_full(true);
    } else if (g_diag_sel == 0 && g_svc->capture_raw_tap_1frame) {
        lantern_raw_tap_result_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_tap_1frame(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 1 && g_svc->abi_minor >= 14U && g_svc->capture_raw_tap_1x1_1frame) {
        lantern_raw_tap_result_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_tap_1x1_1frame(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 2) {
        if (kern_ssd_rtos_mounted()) {
            int rc = kern_ssd_rtos_unmount();
            g_rec_ssd = false;
            snprintf(g_diag_msg, sizeof(g_diag_msg), rc ? "SSD CLOSE FAILED" : "USB SSD UNMOUNTED");
        } else {
            int mrc = kern_ssd_rtos_mount(g_diag_msg, sizeof(g_diag_msg));
            if (mrc == 0) {
                g_rec_ssd  = true;
                g_rec_mode = S5RV_REC_STREAM;
                if (kern_ssd_slow_link())
                    snprintf(g_diag_msg, sizeof(g_diag_msg), "SSD OK  USB 2  LOW FPS");
                raw_refresh_summary();
            }
        }
    } else if (g_diag_sel == 3 && g_svc->capture_raw_fmt_probe) {
        lantern_raw_fmt_result_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_fmt_probe(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 4 && g_svc->capture_raw_probe_export) {
        lantern_raw_probe_summary_t r;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_raw_probe_export(&r);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
    } else if (g_diag_sel == 5 && g_svc->capture_audio_in_probe) {
        (void)g_svc->capture_audio_in_probe(g_diag_msg, sizeof(g_diag_msg));
    } else if (g_diag_sel == 6 && g_svc->abi_minor >= 7U && g_svc->capture_linux_dump) {
        lantern_linux_dump_result_t r;
        uint32_t last_pct = 0xFFFFFFFFU;
        memset(&r, 0, sizeof(r));
        (void)g_svc->capture_linux_dump(&r, raw_lxdump_progress_cb, &last_pct);
        kern_disp_set_force_full(true);
        strncpy(g_diag_msg, r.detail, sizeof(g_diag_msg) - 1);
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
    g_fb = g_svc->disp_acquire(NULL, NULL);
    raw_scopes_forget();
    kern_broker_log_votes("RAW start");
    g_dial_ignored = false;
    g_dial_base = 0xFFFFFFFFU;   /* first log sets the base */
    g_dial_ss = g_dial_av = g_dial_iso = 0xFFFFFFFFU;
    g_expo_settle_ms = 0U;
    g_last_preview_ms = 0U;
    g_live_last_iso = kern_inst_camera_iso();
    g_status = MOD_RUNNING;
    g_show_sd_card = false;
    raw_load_settings();
    raw_refresh_summary();
    g_view = VIEW_LIVE;
    raw_draw_live_hud(true);
    return 0;
}

static void raw_toggle_ssd_mount(bool auto_mode)
{
    if (!g_svc) return;
    if (kern_ssd_rtos_mounted()) {
        int rc = kern_ssd_rtos_unmount();
        g_rec_ssd = false;
        raw_coerce_config();
        snprintf(g_diag_msg, sizeof(g_diag_msg), rc ? "SSD close failed" : "USB SSD unmounted safely");
        g_have_diag = true;
        g_last_status_kind = 2U;
        raw_refresh_summary();
        return;
    }
    snprintf(g_diag_msg, sizeof(g_diag_msg), "Mounting USB-C SSD...");
    g_have_diag = true;
    g_last_status_kind = 2U;
    raw_render();

    g_diag_msg[0] = '\0';
    int mrc = kern_ssd_rtos_mount(g_diag_msg, sizeof(g_diag_msg));
    if (mrc == 0) {
        g_rec_ssd  = true;
        g_rec_mode = S5RV_REC_STREAM;
        raw_coerce_config();
        g_cfg_dirty = true;
        if (kern_ssd_slow_link())
            snprintf(g_diag_msg, sizeof(g_diag_msg), "SSD mounted at USB 2 speed. Try 3K Binned 2.39:1");
    } else if (auto_mode) {
        g_rec_ssd = false;
        if (!g_diag_msg[0]) snprintf(g_diag_msg, sizeof(g_diag_msg), "No USB-C SSD detected");
    }
    g_have_diag = true;
    g_last_status_kind = 2U;
    raw_refresh_summary();
}

static void cycle_option(int dir)
{
    if (g_sel == ROW_MODE) {
        int count = S5RV_REC_COUNT + 1; /* Stream (SD), Burst (DDR), Stream (USB SSD) */
        int selected = g_rec_ssd ? S5RV_REC_COUNT : g_rec_mode;
        selected = (selected + count + dir) % count;
        if (selected == S5RV_REC_COUNT) {
            if (!kern_ssd_present()) {
                raw_toggle_ssd_mount(true);
            } else {
                g_rec_ssd  = true;
                g_rec_mode = S5RV_REC_STREAM;
                raw_coerce_config();
                g_cfg_dirty = true;
            }
        } else {
            g_rec_ssd  = false;
            g_rec_mode = (uint8_t)selected;
            raw_coerce_config();
            g_cfg_dirty = true;
        }
    } else if (g_sel == ROW_SSD) {
        raw_toggle_ssd_mount(false);
    } else if (g_sel == ROW_TAP) {
        g_rec_tap = (uint8_t)((g_rec_tap + S5RV_TAP_COUNT + (uint32_t)dir) % S5RV_TAP_COUNT);
        raw_coerce_config();
        g_cfg_dirty = true;
    } else if (g_sel == ROW_CODEC || g_sel == ROW_COMPRESSION) {
        bool quality = g_sel == ROW_COMPRESSION;
        if (quality && !raw_rcm12(g_rec_codec)) return;
        const bool show_exp = raw_show_experimental();
        uint32_t idx = codec_order_idx(g_rec_codec);
        for (uint32_t step = 0; step < K_CODEC_CHOICES; step++) {
            idx = (idx + K_CODEC_CHOICES + dir) % K_CODEC_CHOICES;
            if (quality ? !raw_rcm12(k_codec_order[idx]) : s5rv_is_gm(k_codec_order[idx])) continue;
            if (raw_codec_allowed(k_codec_order[idx], show_exp)) {
                g_rec_codec = k_codec_order[idx];
                break;
            }
        }
        raw_coerce_config();
        g_cfg_dirty = true;
    } else if (g_sel == ROW_ISO) {
        /* CAMERA, NOT SET, then the 1/3-stop series 50 .. 204800 (manual starts at the camera's) */
        const uint32_t npos = S5R2_ISO_STEPS + 2U;
        uint32_t pos = g_rec_iso_cam ? 0U : (uint32_t)g_rec_iso + 1U;
        if (g_rec_iso_cam && dir > 0) {
            uint8_t cm = s5r2_iso_model_of(kern_inst_camera_iso());
            if (cm) { g_rec_iso = cm; g_rec_iso_cam = 0U; g_cfg_dirty = true; raw_refresh_summary(); return; }
        }
        pos = (pos + npos + (uint32_t)dir) % npos;
        g_rec_iso_cam = (pos == 0U) ? 1U : 0U;
        if (pos > 0U) g_rec_iso = (uint8_t)(pos - 1U);
        g_cfg_dirty = true;
    } else if (g_sel == ROW_CROP) {
        const bool show_exp = raw_show_experimental();
        uint8_t next = g_rec_crop;
        for (uint32_t step = 0; step < S5RV_CROP_COUNT; step++) {
            next = (uint8_t)((next + S5RV_CROP_COUNT + (uint32_t)dir) % S5RV_CROP_COUNT);
            if (raw_crop_allowed(g_rec_tap, g_rec_codec, next, show_exp)) {
                g_rec_crop = next;
                break;
            }
        }
        raw_coerce_config();
        g_cfg_dirty = true;
    } else if (g_sel == ROW_AUDIO) {
        g_rec_audio = g_rec_audio ? 0U : 1U;
        g_cfg_dirty = true;
    } else if (g_sel == ROW_SPLIT) {
        g_rec_split = g_rec_split ? 0U : 1U;
        g_cfg_dirty = true;
    } else if (g_sel == ROW_FAN) {
        g_rec_fan = g_rec_fan ? 0U : 1U;
    } else if (g_sel == ROW_HUD) {
        g_hud_item = (uint8_t)((g_hud_item + LRAW_HUD_COUNT + (uint32_t)dir) % LRAW_HUD_COUNT);
    } else if (g_sel == ROW_DIAG) {
        g_diag_sel = (uint8_t)((g_diag_sel + RAW_DIAG_COUNT + (uint32_t)dir) % RAW_DIAG_COUNT);
    }
    raw_refresh_summary();
}

static void raw_go_home(void)
{
    kern_raw_monitor_set_clip(false);
    kern_input_raw_exposure(LB_EXPO_OFF);
    raw_save_settings();
    g_status = g_have_rec ? MOD_RESULT_READY : MOD_IDLE;
}

static void raw_show(uint8_t view)
{
    g_view = view;
    kern_raw_monitor_set_clip(view == VIEW_LIVE && (g_rec_hud & LRAW_HUD_STBY_CLIP) != 0U);
    if (view == VIEW_LIVE) raw_draw_live_hud(true);
    else raw_render();
}

/* ---------- Integrated Audio DSP & Timecode Sub-Menu (VIEW_AUDIO) ---------- */
static void raw_audio_render(void)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t *th = g_svc->get_theme();
    if (g_aud_sel < g_aud_scroll) g_aud_scroll = g_aud_sel;
    if (g_aud_sel >= g_aud_scroll + AUD_VIS_ROWS) g_aud_scroll = g_aud_sel - AUD_VIS_ROWS + 1;
    if (g_aud_scroll < 0) g_aud_scroll = 0;
    if (g_aud_scroll > AUD_ROW_COUNT - AUD_VIS_ROWS) g_aud_scroll = AUD_ROW_COUNT - AUD_VIS_ROWS;

    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(20, 12, "AUDIO DSP & TIMECODE", LCOL_WHITE, LUI_FONT_LG);
    g_svc->disp_ui_text_right(696, 15, g_rec_aud_fx ? "LIVE FX ON" : "RAW PCM",
                              g_rec_aud_fx ? th->ok : th->fg_dim, LUI_FONT_SM);

    static const char *const k_lbl[AUD_ROW_COUNT] = {
        "Audio Capture",
        "Timecode Mode",
        "Mute LTC Channel",
        "Noise Gate",
        "EQ Low (100 Hz)",
        "EQ Mid (1 kHz)",
        "EQ High (8 kHz)",
        "Compressor",
        "Normalizer",
        "Back to RAW Menu",
    };

    int y0 = 60, pitch = 46;
    for (int vis = 0; vis < AUD_VIS_ROWS; ++vis) {
        int r = g_aud_scroll + vis;
        if (r >= AUD_ROW_COUNT) break;
        int y = y0 + vis * pitch;
        bool sel = (r == g_aud_sel);
        if (sel) {
            g_svc->disp_fill_rect(20, y, 680, 40, th->sel_bg);
            g_svc->disp_draw_rect(20, y, 680, 40, th->sel_border);
            g_svc->disp_ui_icon(32, y + 15, LUI_ICON_PTR, LCOL_WHITE);
        }
        g_svc->disp_ui_text(50, y + 10, k_lbl[r], sel ? th->sel_fg : th->fg, LUI_FONT_SM);

        char val[48];
        uint8_t vc = sel ? LCOL_WHITE : th->fg_dim;
        switch (r) {
            case 0:
                snprintf(val, sizeof(val), "%s", !g_rec_audio ? "Off" : (g_rec_aud_fx ? "48kHz + Live FX" : "48kHz (In-Clip)"));
                if (g_rec_audio && g_rec_aud_fx) vc = th->ok;
                break;
            case 1:
                snprintf(val, sizeof(val), "%s%s", tc_mode_short(g_rec_tc_mode),
                         (g_rec_tc_mode == LRAW_TC_LTC_JAM && kern_ltc_jam_valid()) ? " (JAMMED)" : "");
                if (g_rec_tc_mode != LRAW_TC_REC_RUN) vc = th->ok;
                break;
            case 2:
                snprintf(val, sizeof(val), "%s", g_rec_ltc_mute ? "ON (Mute LTC Track)" : "Off");
                if (g_rec_ltc_mute) vc = th->ok;
                break;
            case 3:
                snprintf(val, sizeof(val), "%s", kern_audio_gate_label(g_rec_aud_gate));
                if (g_rec_aud_gate) vc = th->ok;
                break;
            case 4:
                snprintf(val, sizeof(val), "%+d dB", (int)g_rec_aud_lo);
                if (g_rec_aud_lo != 0) vc = th->ok;
                break;
            case 5:
                snprintf(val, sizeof(val), "%+d dB", (int)g_rec_aud_mid);
                if (g_rec_aud_mid != 0) vc = th->ok;
                break;
            case 6:
                snprintf(val, sizeof(val), "%+d dB", (int)g_rec_aud_hi);
                if (g_rec_aud_hi != 0) vc = th->ok;
                break;
            case 7:
                snprintf(val, sizeof(val), "%s", kern_audio_comp_label(g_rec_aud_comp));
                if (g_rec_aud_comp) vc = th->ok;
                break;
            case 8:
                snprintf(val, sizeof(val), "%s", kern_audio_norm_label(g_rec_aud_norm));
                if (g_rec_aud_norm) vc = th->ok;
                break;
            default:
                snprintf(val, sizeof(val), "SET / Q");
                break;
        }
        g_svc->disp_ui_text_right(684, y + 10, val, vc, LUI_FONT_SM);
    }

    g_svc->disp_fill_rect(0, 432, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 432, 720, 1, th->border);
    g_svc->disp_ui_text(20, 448, "UP/DN Select   L/R Adjust   SET/Q Back", th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void raw_audio_adjust(int row, int dir)
{
    switch (row) {
        case 0: {
            int st = !g_rec_audio ? 0 : (g_rec_aud_fx ? 2 : 1);
            st = (st + 3 + (dir > 0 ? 1 : -1)) % 3;
            g_rec_audio  = (st > 0) ? 1U : 0U;
            g_rec_aud_fx = (st == 2) ? 1U : 0U;
            break;
        }
        case 1:
            g_rec_tc_mode = (uint8_t)((g_rec_tc_mode + LRAW_TC_COUNT + (dir > 0 ? 1 : -1)) % LRAW_TC_COUNT);
            break;
        case 2:
            g_rec_ltc_mute = g_rec_ltc_mute ? 0U : 1U;
            break;
        case 3:
            g_rec_aud_gate = (uint8_t)((g_rec_aud_gate + LAUD_GATE_COUNT + (dir > 0 ? 1 : -1)) % LAUD_GATE_COUNT);
            if (g_rec_aud_gate) { g_rec_audio = 1U; g_rec_aud_fx = 1U; }
            break;
        case 4:
            g_rec_aud_lo = (int8_t)(g_rec_aud_lo + (dir > 0 ? 2 : -2));
            if (g_rec_aud_lo > 6) g_rec_aud_lo = -6;
            if (g_rec_aud_lo < -6) g_rec_aud_lo = 6;
            if (g_rec_aud_lo) { g_rec_audio = 1U; g_rec_aud_fx = 1U; }
            break;
        case 5:
            g_rec_aud_mid = (int8_t)(g_rec_aud_mid + (dir > 0 ? 2 : -2));
            if (g_rec_aud_mid > 6) g_rec_aud_mid = -6;
            if (g_rec_aud_mid < -6) g_rec_aud_mid = 6;
            if (g_rec_aud_mid) { g_rec_audio = 1U; g_rec_aud_fx = 1U; }
            break;
        case 6:
            g_rec_aud_hi = (int8_t)(g_rec_aud_hi + (dir > 0 ? 2 : -2));
            if (g_rec_aud_hi > 6) g_rec_aud_hi = -6;
            if (g_rec_aud_hi < -6) g_rec_aud_hi = 6;
            if (g_rec_aud_hi) { g_rec_audio = 1U; g_rec_aud_fx = 1U; }
            break;
        case 7:
            g_rec_aud_comp = (uint8_t)((g_rec_aud_comp + LAUD_COMP_COUNT + (dir > 0 ? 1 : -1)) % LAUD_COMP_COUNT);
            if (g_rec_aud_comp) { g_rec_audio = 1U; g_rec_aud_fx = 1U; }
            break;
        case 8:
            g_rec_aud_norm = (uint8_t)((g_rec_aud_norm + LAUD_NORM_COUNT + (dir > 0 ? 1 : -1)) % LAUD_NORM_COUNT);
            if (g_rec_aud_norm) { g_rec_audio = 1U; g_rec_aud_fx = 1U; }
            break;
        default:
            return;
    }
    g_cfg_dirty = true;
}

static bool raw_tick(void)
{
    if (!g_svc || g_status != MOD_RUNNING) return false;

    bool dirty = false;
    lantern_input_ev_t ev;
    while (g_svc->input_poll && g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        lantern_btn_t btn = (lantern_btn_t)ev.btn;
        if (g_show_sd_card) {
            g_show_sd_card = false;
            dirty = true;
            continue;
        }
        /* Everywhere: REC records (and comes back to the live view), Q and PLAY go Home. */
        if (btn == LBTN_REC) {
            if (kern_rcm_trace_active()) {
                g_view = VIEW_SETTINGS;
                g_sel = ROW_DIAG;
                g_diag_sel = 10U;
                snprintf(g_diag_msg, sizeof(g_diag_msg), "Save RCM Trace first");
                g_have_diag = true;
                g_last_status_kind = 2U;
                dirty = true;
                continue;
            }
            raw_do_record();
            raw_show(VIEW_LIVE);
            dirty = false;
            continue;
        }
        if (g_view == VIEW_AUDIO) {
            dirty = true;
            if (btn == LBTN_Q || btn == LBTN_DISP || btn == LBTN_PLAY ||
                (g_aud_sel == AUD_ROW_COUNT - 1 && (btn == LBTN_SET || btn == LBTN_JOY_PRESS))) {
                g_view = VIEW_SETTINGS;
            } else if (btn == LBTN_UP) {
                g_aud_sel = (g_aud_sel + AUD_ROW_COUNT - 1) % AUD_ROW_COUNT;
            } else if (btn == LBTN_DOWN) {
                g_aud_sel = (g_aud_sel + 1) % AUD_ROW_COUNT;
            } else if (btn == LBTN_LEFT) {
                raw_audio_adjust(g_aud_sel, -1);
            } else if (btn == LBTN_RIGHT || btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
                raw_audio_adjust(g_aud_sel, 1);
            }
            continue;
        }
        if (btn == LBTN_Q || btn == LBTN_PLAY) {
            raw_go_home();
            return false;
        }
        if (g_view == VIEW_LIVE) {
            /* SET, the joystick or DISP opens the settings. LEFT and RIGHT
             * switch the waveform and false colour, as during a take. Other
             * keys do nothing here, so a bump cannot change the next take. */
            if (btn == LBTN_SET || btn == LBTN_JOY_PRESS || btn == LBTN_DISP) {
                g_view = VIEW_SETTINGS;
                dirty = true;
            } else if (btn == LBTN_LEFT || btn == LBTN_RIGHT) {
                kern_raw_monitor_toggle(btn == LBTN_LEFT ? LB_WAVE : LB_FALSE);
                dirty = true;
            }
            continue;
        }
        dirty = true;
        switch (btn) {
            case LBTN_DISP:
                raw_save_settings();
                raw_show(VIEW_LIVE);
                dirty = false;
                break;
            case LBTN_UP:
                g_sel = (g_sel + ROW_COUNT - 1) % ROW_COUNT;
                break;
            case LBTN_DOWN:
                g_sel = (g_sel + 1) % ROW_COUNT;
                break;
            case LBTN_LEFT:
                cycle_option(-1);
                break;
            case LBTN_RIGHT:
                cycle_option(1);
                break;
            case LBTN_SET:
            case LBTN_JOY_PRESS:
                if (g_sel == ROW_REC) { raw_save_settings(); raw_show(VIEW_LIVE); dirty = false; }
                else if (g_sel == ROW_AUDIO) { g_view = VIEW_AUDIO; g_aud_sel = 0; g_aud_scroll = 0; dirty = true; }
                else if (g_sel == ROW_SSD) raw_toggle_ssd_mount(false);
                else if (g_sel == ROW_HOME) { raw_go_home(); return false; }
                else if (g_sel == ROW_BENCH) raw_do_sd_bench();
                else if (g_sel == ROW_DIAG) raw_do_diag();
                else if (g_sel == ROW_HUD) {
                    if (g_hud_item == 6U) {
                        if (!(g_rec_hud & LRAW_HUD_REC_FRAME)) {
                            g_rec_hud |= LRAW_HUD_REC_FRAME;
                            g_rec_frame_crop = 0U;
                        } else if (!g_rec_frame_crop) {
                            g_rec_frame_crop = 1U;
                        } else {
                            g_rec_hud &= (uint8_t)~LRAW_HUD_REC_FRAME;
                            g_rec_frame_crop = 0U;
                        }
                    } else {
                        g_rec_hud ^= (uint8_t)(1U << g_hud_item);
                    }
                    g_cfg_dirty = true;
                }
                else cycle_option(1);
                break;
            default:
                break;
        }
    }

    if (g_status != MOD_RUNNING) return false;
    kern_input_raw_exposure(g_view == VIEW_LIVE ? LB_EXPO_ISO : LB_EXPO_OFF);
    kern_raw_monitor_set_clip(g_view == VIEW_LIVE && (g_rec_hud & LRAW_HUD_STBY_CLIP) != 0U);
    if (g_view == VIEW_LIVE) {
        uint32_t now = g_svc->time_ms ? g_svc->time_ms() : 0U;
        /* While the stock ISO selector may be open, follow the camera's ISO
         * closely. Monitors refresh about three times a second. */
        bool iso = kern_input_iso_confirm_ms() != 0U;
        bool expo_busy = iso || kern_input_expo_busy_ms() != 0U;
        uint32_t cur_iso = kern_inst_camera_iso();
        uint32_t prev_hud_iso = g_hud_iso;
        uint32_t disp_iso = raw_hud_iso(now, cur_iso);
#ifndef LANTERN_HOST_TEST
        if (cur_iso == 0U || (g_live_last_iso != 0U && cur_iso != g_live_last_iso))
            g_expo_settle_ms = now + 2500U;
#else
        if (g_live_last_iso != 0U && cur_iso != g_live_last_iso)
            g_expo_settle_ms = now + 2500U;
#endif
        if (disp_iso != prev_hud_iso) dirty = true;
        g_live_last_iso = cur_iso;
        raw_expo_log();
        if (expo_busy) g_expo_settle_ms = now + 2500U;
        uint32_t mon = kern_raw_monitor_mode();
        uint32_t period = expo_busy ? 200U : (mon & (LB_WAVE | LB_FALSE)) ? 330U : 500U;
        if (iso != g_iso_hint) { g_iso_hint = iso; dirty = true; }
        /* After a passthrough round trip the camera votes its own GR0 off on the LCD
         * (slot 1 bit 0, set by 0x11EE5BDA0) and ignores the dials; a half-press ends it. */
        bool asleep = kern_broker_lcd_dials_asleep();
        if (asleep != g_dials_asleep) {
            g_dials_asleep = asleep;
            dirty = true;
            lantern_log_printf("EXPO: camera dials %s (LCD vote slot 1 bit 0 %s)\n",
                               asleep ? "asleep" : "awake", asleep ? "off" : "on");
        }
        if (dirty || now - g_live_drawn_ms >= period) {
            uint32_t mon_period = (mon & (LB_WAVE | LB_FALSE)) ? 330U : 1500U;
            bool settle_done = !g_expo_settle_ms || (int32_t)(now - g_expo_settle_ms) >= 0;
            if (!expo_busy && !g_dials_asleep && settle_done &&
                (!g_last_preview_ms || now - g_last_preview_ms >= mon_period)) {
                kern_raw_monitor_preview(g_rec_tap, g_rec_crop);
                g_last_preview_ms = now;
            }
            raw_draw_live_hud(dirty);
        }
    } else if (dirty) {
        if (g_view == VIEW_AUDIO) raw_audio_render();
        else raw_render();
    }
    return g_status == MOD_RUNNING;
}

static int raw_request_stop(void)
{
    kern_raw_monitor_set_clip(false);
    kern_input_raw_exposure(LB_EXPO_OFF);
    raw_save_settings();
    g_status = g_have_rec ? MOD_RESULT_READY : MOD_IDLE;
    return 0;
}

static mod_status_t raw_get_status(void)  { return g_status; }
static const char  *raw_get_summary(void) { return g_summary; }

static void raw_release(void)
{
    kern_raw_monitor_set_clip(false);
    kern_input_raw_exposure(LB_EXPO_OFF);
    g_fb = NULL;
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
    .min_abi_minor = 14,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_FILE_WRITE |
                     LANTERN_SVC_CAPTURE | LANTERN_SVC_JOBS | LANTERN_SVC_SETTINGS,
    .start         = raw_start,
    .tick          = raw_tick,
    .request_stop  = raw_request_stop,
    .get_status    = raw_get_status,
    .get_summary   = raw_get_summary,
    .release       = raw_release,
};
