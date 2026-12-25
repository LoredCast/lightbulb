/*
 * Lumix Lightbulb OS v0.2 — Kernel Core, Registry, Settings, Lifecycle & RIG!
 * (kernel/kern_main.c)
 */

#include "lb_ssd.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_modes.h"
#include "lantern_raw.h"
#include "s5raw2_codec.h"
#include "lantern_warm_boot_stub.h"

#ifndef LANTERN_HOST_TEST
extern void kern_broker_set_osal_loop_active(bool active);
typedef void    (*osal_dly_fn)(uint32_t ms);
typedef int32_t (*tk_cre_tsk_fn)(const void *pk_ctsk);
typedef int32_t (*tk_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*tk_exd_tsk_fn)(void);
typedef int32_t (*tk_slp_tsk_fn)(int32_t tmout);
typedef uint32_t (*pwrsw_get_fn)(void);

typedef struct {
    void     *exinf;
    uint32_t  tskatr;
    uint32_t  _pad0;
    void    (*task)(int32_t stacd, void *exinf);
    int32_t   itskpri;
    int32_t   stksz;
    int32_t   sstksz;
    uint32_t  _pad1;
    void     *bufptr;
    uint64_t  ttbr0;
    uint32_t  asid;
    int32_t   slicetime;
    uint32_t  domid;
    uint32_t  _pad2;
    uint64_t  assprc;
    char      dsname[8];
} lantern_T_CTSK;
#endif

/* Statically linked v0.2 module registry — Home Shell is 100% data-driven over this!
 * Adding Timing & Capture Inspector (mod 1) and Settings (mod 3) requires ZERO
 * changes to Doom or Home's module-dispatch logic. */
static const lantern_module_t *const g_modules[] = {
    &g_mod_workbench,
    &g_mod_inspector,
    &g_mod_doom,
    &g_mod_settings,
    &g_mod_patches,
    &g_mod_raw,
    &g_mod_dprobe,
    &g_mod_ssd,
    &g_mod_files,
    &g_mod_audio_fx,
    &g_mod_comp,
};

#define LANTERN_MOD_COUNT ((uint32_t)(sizeof(g_modules) / sizeof(g_modules[0])))

/* Refined cinema-grade opaque CLUT8 themes (verified A=0xFF from 0x1_1E8A_0640) */
static const lantern_theme_t g_themes[LTHEME_COUNT] = {
    [LTHEME_MIDNIGHT] = { /* CLEAN AMOLED: pure black + subtle graphite + mild ice accent */
        .bg         = LCOL_BLACK,       /* 0x01 (  1,  1,  1) Pure AMOLED black */
        .header_bg  = LCOL_BLACK,       /* 0x01 Clean seamless black header */
        .panel_bg   = LCOL_PANEL,       /* 0x0E ( 26, 26, 26) Subtle dark charcoal */
        .card_bg    = LCOL_PANEL,       /* 0x0E Clean dark surface */
        .sel_bg     = LCOL_DKGRAY,      /* 0x16 ( 49, 52, 55) Mild graphite highlight */
        .sel_fg     = LCOL_WHITE,       /* 0x02 Crisp white */
        .border     = LCOL_SUBTLE,      /* 0x1E ( 68, 71, 73) Hairline subtle border */
        .sel_border = LCOL_ICE,         /* 0x69 (161,200,238) Mild cinema ice-blue */
        .fg         = LCOL_OFFWHITE,    /* 0xC8 (222,222,222) Soft clean off-white */
        .fg_dim     = LCOL_DIM_GRAY,    /* 0x98 (143,143,143) Neutral muted gray */
        .accent     = LCOL_ICE,         /* 0x69 Mild ice-blue accent */
        .ok         = LCOL_MINT,        /* 0xE8 ( 95,192,134) Soft mint OK */
        .warn       = LCOL_SAND,        /* 0xC4 (254,220,124) Mild warm sand */
        .err        = LCOL_CRIMSON,     /* 0x2F (196, 46, 41) Muted cinema crimson */
    },
    [LTHEME_HIGH_CONTRAST] = { /* STUDIO NORD: cool slate-teal & ice blue */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_NAVY,        /* 0x10 Deep slate navy */
        .panel_bg   = LCOL_PANEL,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_TEAL_DARK,   /* 0x30 Cinema slate-teal */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_BORDER_SOFT, /* 0x32 Soft slate border */
        .sel_border = LCOL_ICE,
        .fg         = LCOL_WHITE,
        .fg_dim     = LCOL_SAGE,        /* 0x59 Muted sage */
        .accent     = LCOL_ICE,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_AMBER_NIGHT] = { /* WARM TUNGSTEN: low-glare warm night shoot */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_PANEL,
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_BRONZE,      /* 0x82 Dark warm bronze */
        .sel_fg     = LCOL_CREAM,       /* 0xD3 Soft warm off-white */
        .border     = LCOL_SUBTLE,
        .sel_border = LCOL_PEACH,       /* 0x66 Mild tungsten amber */
        .fg         = LCOL_CREAM,
        .fg_dim     = LCOL_DIM_GRAY,
        .accent     = LCOL_PEACH,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_MATRIX_GREEN] = { /* FOREST NIGHT: muted pine & sage (zero harsh neon) */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_PANEL,
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_PINE,        /* 0x25 Deep forest pine */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_DARKGREEN,   /* 0x80 Muted dark forest */
        .sel_border = LCOL_MINT,        /* 0xE8 Soft mint */
        .fg         = LCOL_PALE_MINT,   /* 0xEA Pale sage text */
        .fg_dim     = LCOL_SAGE,
        .accent     = LCOL_MINT,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_SLATE_MONO] = { /* MONOCHROME: Studio pitch-black AMOLED grayscale, pure white accent */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_BLACK,
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_BLACK,
        .sel_bg     = LCOL_PANEL,       /* 0x0E Subtle dark highlight inside 1px white outline */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_SUBTLE,      /* 0x1E Hairline 1px monochrome separator */
        .sel_border = LCOL_WHITE,       /* 0x02 Crisp 1px pure white outline */
        .fg         = LCOL_OFFWHITE,
        .fg_dim     = LCOL_DIM_GRAY,
        .accent     = LCOL_WHITE,       /* Pure white default accent */
        .ok         = LCOL_MINT,
        .warn       = LCOL_YELLOW,
        .err        = LCOL_CRIMSON,
    },
    [LTHEME_CRIMSON_DARK] = { /* ASTRO RED: dark-adaptation low-glare wine */
        .bg         = LCOL_BLACK,
        .header_bg  = LCOL_WINE,        /* 0x13 Deep dark wine */
        .panel_bg   = LCOL_BLACK,
        .card_bg    = LCOL_PANEL,
        .sel_bg     = LCOL_ROSEWOOD,    /* 0x84 Muted rosewood */
        .sel_fg     = LCOL_WHITE,
        .border     = LCOL_WINE,
        .sel_border = LCOL_CORAL,       /* 0x62 Soft rose coral */
        .fg         = LCOL_OFFWHITE,
        .fg_dim     = LCOL_DIM_GRAY,
        .accent     = LCOL_CORAL,
        .ok         = LCOL_MINT,
        .warn       = LCOL_SAND,
        .err        = LCOL_CRIMSON,
    },
};

static lantern_theme_t g_active_theme;

static lantern_svc_table_t g_mod_svcs[LANTERN_MOD_COUNT];
static char                g_mod_last_err[LANTERN_MOD_COUNT][96];
static lantern_settings_t  g_settings;
static uint32_t g_rec_edges_at_hide, g_shutter_edges_at_hide;

static uint64_t g_boot_ticks     = 0;
static uint64_t g_param0         = 0;
static uint32_t g_loaded_bytes   = 0;
static uint32_t g_duration_ms    = 0;
static bool     g_bg_mode        = false;
static bool     g_anchor_ok      = true;
static bool     g_os_visible           = true;
static void     logmark_visible(bool visible);
static bool     g_lcd_had_video, g_lcd_dark;
static uint32_t g_lcd_dark_since;
static bool     g_warm_armed           = false;
static bool     g_warm_upgrade_pending = false;
static uint32_t g_warm_return_ms;

static void warm_mark_healthy(void)
{
    lantern_mmio_write32(S5II_WARM_STATUS_VA, S5II_WARM_HEALTHY);
#ifndef LANTERN_HOST_TEST
    lantern_dc_cvac_range(S5II_WARM_STATUS_VA, 4U);
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static void kern_warm_boot_set(bool enable)
{
#ifndef LANTERN_HOST_TEST
    volatile uint32_t *a0   = (volatile uint32_t *)S5II_WARM_ANCHOR0_VA;
    volatile uint32_t *a1   = (volatile uint32_t *)S5II_WARM_ANCHOR1_VA;
    volatile uint32_t *hook = (volatile uint32_t *)S5II_WARM_HOOK_VA;
    uint32_t w0 = *a0, w1 = *a1, wh = *hook;
    if (w0 != S5II_WARM_ANCHOR0_WORD || w1 != S5II_WARM_ANCHOR1_WORD ||
        (wh != S5II_WARM_HOOK_STOCK && wh != S5II_WARM_HOOK_ARMED)) {
        lantern_log_printf("WARM: anchor mismatch (%08x/%08x/%08x) - refused\n",
                           (unsigned)w0, (unsigned)w1, (unsigned)wh);
        g_warm_armed = false;
        return;
    }
    uint8_t *dst = (uint8_t *)S5II_WARM_STUB_VA;
    if (enable) {
        if (sizeof(g_lantern_warm_boot_stub) > 1488U) return;
        /* Never overwrite the stage-1 cave while it already holds the exact same
         * armed stub (especially when booted via warm_osal_entry from that cave!). */
        if (wh == S5II_WARM_HOOK_ARMED &&
            memcmp(dst, g_lantern_warm_boot_stub, sizeof(g_lantern_warm_boot_stub)) == 0) {
            uint32_t prev_st  = lantern_mmio_read32(S5II_WARM_STATUS_VA);
            uint32_t prev_usb = lantern_mmio_read32(S5II_WARM_STATUS_VA + 4UL);
            /* An explicit Studio start can release a retained failed-boot latch. */
            warm_mark_healthy();
            g_warm_armed = true;
            lantern_log_printf("WARM: stage-1 warm auto-start already armed (%u B @ 0x%lx, prev_st=%u prev_usb=0x%x)\n",
                               (unsigned)sizeof(g_lantern_warm_boot_stub),
                               (unsigned long)S5II_WARM_STUB_VA,
                               (unsigned)prev_st, (unsigned)prev_usb);
            return;
        }
        memset(dst, 0, S5II_WARM_STUB_CAP);
        memcpy(dst, g_lantern_warm_boot_stub, sizeof(g_lantern_warm_boot_stub));
        lantern_dc_cvac_range((uintptr_t)dst, S5II_WARM_STUB_CAP);
        __asm__ volatile("dsb ish" ::: "memory");
        *hook = S5II_WARM_HOOK_ARMED;
        lantern_dc_cvac_range((uintptr_t)hook, 4U);
        __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
        warm_mark_healthy();
        g_warm_armed = true;
        lantern_log_printf("WARM: armed stage-1 warm auto-start (%u B @ 0x%lx)\n",
                           (unsigned)sizeof(g_lantern_warm_boot_stub),
                           (unsigned long)S5II_WARM_STUB_VA);
    } else if (wh == S5II_WARM_HOOK_ARMED || g_warm_armed) {
        *hook = S5II_WARM_HOOK_STOCK;
        lantern_dc_cvac_range((uintptr_t)hook, 4U);
        __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
        /* The caller can still be returning through this RAM on startup
         * failure. Restoring the call site is sufficient to disarm it. */
        g_warm_armed = false;
        lantern_log_printf("WARM: disarmed stage-1 warm auto-start (stock)\n");
    }
#else
    g_warm_armed = enable;
#endif
}
static uint32_t g_active_mod_idx = 0xFFFFFFFFU;
static uint32_t g_resume_mod_idx = 0xFFFFFFFFU; /* tool to reopen when the OS is shown again */
static bool     g_plane_resume   = false;        /* active LCD plane suspended for passthrough */
static bool     g_first_return   = true;         /* one automatic LCD recovery attempt per boot */
static bool     g_own_resume     = false;        /* own-GR0 experiment was on when hidden */
static bool     g_keep_for_rec   = false; /* one exit only, never persisted */
static volatile bool g_shutdown_req = false;
static volatile bool g_shell_done   = false;
static uint32_t g_heartbeat      = 0;
static uint32_t g_doom_launches  = 0;
static uint32_t g_wb_exports     = 0;
static uint32_t g_err_count      = 0;
static uint32_t g_last_refresh_ms = 0;
static uint32_t g_view_generation = 1;
static bool     g_runtime_degraded = false;
static uint32_t g_home_active_ms  = 0;
static uint32_t g_home_idle_ms    = 0;
static uint32_t g_last_step_ms    = 0;

static lantern_status_page_t *g_status = NULL;
static lantern_cmd_page_t    *g_cmd    = NULL;

#ifdef LANTERN_HOST_TEST
static lantern_status_page_t g_host_status;
static lantern_cmd_page_t    g_host_cmd;
static uint8_t               g_host_backbuf[LANTERN_DISP_BACKBUF_SIZE];
static uint8_t               g_host_dataset_mem[256 * 1024];
static uint8_t               g_host_export_mem[64 * 1024];
static uint8_t               g_host_frame_pool[128 * 1024];

lantern_cmd_page_t    *kern_host_cmd_page(void)    { return &g_host_cmd; }
lantern_status_page_t *kern_host_status_page(void) { return &g_host_status; }
#endif

/* ---------- Time, Settings & Health ---------- */
uint32_t kern_time_ms(void)
{
    uint64_t delta = lantern_cntvct() - g_boot_ticks;
    return (uint32_t)(delta / S5II_TICKS_PER_MS);
}

void kern_sleep_ms(uint32_t ms)
{
    if (ms == 0) ms = 1;
    kern_input_gpio_sample();
#ifndef LANTERN_HOST_TEST
    if (ms > 1000) ms = 1000;
    tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    (void)slp((int32_t)ms);
#else
    host_hal_advance_ms(ms);
#endif
}

const lantern_settings_t *kern_get_settings(void) { return &g_settings; }

const char *kern_toggle_hotkey_label(uint8_t mode)
{
    static const char *const k_names[LTOGGLE_COUNT] = {
        "AF-ON HOLD (0.5s)",
        "DISP+Q CHORD",
        "Q HOLD (0.6s)",
        "DISP HOLD (0.6s)",
        "AF-ON+DISP CHORD",
        "PLAY HOLD (0.6s)",
        "SET HOLD (0.6s)",
    };
    return k_names[mode < LTOGGLE_COUNT ? mode : 0U];
}

const char *kern_toggle_hotkey_short_label(uint8_t mode)
{
    static const char *const k_short[LTOGGLE_COUNT] = {
        "AF-ON",
        "DISP+Q",
        "Q-HOLD",
        "DISP",
        "AF+DSP",
        "PLAY",
        "SET",
    };
    return k_short[mode < LTOGGLE_COUNT ? mode : 0U];
}

const char *kern_tdnr_preset_label(uint8_t preset)
{
    static const char *const k_names[LTDNR_COUNT] = {
        "STOCK (1.00x)",
        "WGHT 2.0x (LESS NR)",
        "WGHT 4.0x (LESS NR)",
        "WGHT MAX 2047",
        "SMOOTH 0.50x",
        "MAX SMOOTH 0.00x",
    };
    return k_names[preset < LTDNR_COUNT ? preset : 0U];
}

static uint16_t tdnr_preset_word(uint8_t preset)
{
    static const uint16_t k_words[LTDNR_COUNT] = {
        0x8080U, /* STOCK      1.000x -> [1024, 320, 256, 1280, 1280] */
        0xFF80U, /* WGHT 2.0x  1.992x -> [2040, 638, 510, 2047, 2047] */
        0xFF40U, /* WGHT 4.0x  3.984x -> [2047, 1275, 1020, 2047, 2047] */
        0xFF10U, /* WGHT MAX  15.938x -> [2047, 2047, 2047, 2047, 2047] */
        0x4080U, /* SMOOTH     0.500x -> [512, 160, 128, 640, 640] */
        0x0080U, /* MAX SMOOTH 0.000x -> [0, 0, 0, 0, 0] */
    };
    return k_words[preset < LTDNR_COUNT ? preset : 0U];
}

static void rebuild_active_theme(void)
{
    uint8_t idx = g_settings.theme_id < LTHEME_COUNT ? g_settings.theme_id : 0U;
    g_active_theme = g_themes[idx];

    static const uint8_t k_bg_map[LBG_COUNT] = {
        LCOL_BLACK,   /* SOLID BLACK 100% opaque (0x01) */
        LCOL_SHADE70, /* DARK TINT 70% (0xFC) */
        LCOL_SHADE50, /* SEMI-TRANS 50% (0xE6) */
        LCOL_SHADE35, /* LIGHT TINT 35% (0x8F) */
        LCOL_TRANSP,  /* CLEAR OVERLAY 0% (0xFA) */
    };
    uint8_t bg_idx = g_settings.bg_mode < LBG_COUNT ? g_settings.bg_mode : 0U;
    g_active_theme.bg = k_bg_map[bg_idx];

    if (g_settings.accent_override > LACCENT_DEFAULT &&
        g_settings.accent_override < LACCENT_COUNT) {
        static const uint8_t k_acc_map[LACCENT_COUNT] = {
            LCOL_CYAN, LCOL_CYAN, LCOL_YELLOW, LCOL_GREEN,
            LCOL_ORANGE, LCOL_RED, LCOL_WHITE,
        };
        uint8_t acc = k_acc_map[g_settings.accent_override];
        g_active_theme.accent     = acc;
        g_active_theme.sel_border = acc;
    }
}

const lantern_theme_t *kern_get_theme(void)
{
    return &g_active_theme;
}

static const char *imx410_mode_name(int16_t mi)
{
    switch (mi) {
        case 0:  return "6K 6064x4040 14b";
        case 1:  return "6K 6064x4040 1x1";
        case 4:  return "6K 6064x1342 1x3";
        case 5:  return "2K 2020x1342 3x3";
        case 6:  return "2K 2020x952 3x3";
        case 7:  return "2K 2020x1156 3x3";
        case 9:  return "LV 2020x1342 3x3";
        case 10: return "2K 2020x672 3x6";
        case 11: return "3K 3032x1708 2x2";
        case 12: return "3K 3032x2012 2x2";
        case 13: return "3K 3032x952 2x2";
        case 14: return "3K 3032x1152 2x2";
        case 16: return "3K 3032x1176 2x2";
        case 17: return "3K 3032x2012 HS";
        case 20: return "6K 6064x2360 1x1";
        case 21: return "4K 4160x2772 1x1";
        case 22: return "4K 4160x2320 1x1";
        default: return "UNKNOWN";
    }
}

void kern_isp_patches_tick(void)
{
    kern_patches_tick();
}

uint8_t kern_active_patch_count(void)
{
    return kern_patches_active_count();
}

void kern_isp_restore_all_stock(void)
{
    g_settings.tdnr_preset              = LTDNR_STOCK;
    g_settings.patch_tdnr_alpha_bypass  = 0;
    g_settings.patch_r2y_ynr_off        = 0;
    g_settings.patch_r2y_edge_off       = 0;
    g_settings.patch_r2y_edgenr_cnr_off = 0;
    g_settings.patch_cnr_otf_c_off      = 0;
    g_settings.patch_b2r_hpf_off        = 0;
    kern_patches_restore_all_stock();
}

void kern_get_isp_status(lantern_isp_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->preconditions_ok = kern_patches_preconditions_ok() ? 1U : 0U;
    out->os_visible       = g_os_visible ? 1U : 0U;
    out->active_patches   = kern_patches_active_count();
    out->imx410_mode_idx  = -1;

    out->b2r_hpf_ctl    = lantern_mmio_read32(S5II_B2R_HPF_CTL_MMIO);
    out->tdnr_alphasel  = lantern_mmio_read32(S5II_TDNR0_ALPHASEL_MMIO);
    out->tdnr_alphaval  = lantern_mmio_read32(S5II_TDNR0_ALPHAVAL_MMIO);
    out->tdnr_spnr0_en  = lantern_mmio_read32(S5II_TDNR0_SPNR0_EN_MMIO);
    out->tdnr_spnr1_en  = lantern_mmio_read32(S5II_TDNR0_SPNR1_EN_MMIO);
    out->r2y_ynr_ctl    = lantern_mmio_read32(S5II_R2Y_YNR_CTL_MMIO);
    out->r2y_edgenr_ctl = lantern_mmio_read32(S5II_R2Y_EDGENR_CTL_MMIO);
    out->r2y_high_edge  = lantern_mmio_read32(S5II_R2Y_HIGH_EDGE_MMIO);
    out->r2y_med_edge   = lantern_mmio_read32(S5II_R2Y_MED_EDGE_MMIO);
    out->r2y_low_edge   = lantern_mmio_read32(S5II_R2Y_LOW_EDGE_MMIO);
    out->r2y_color_nr   = lantern_mmio_read32(S5II_R2Y_COLOR_NR_MMIO);
    out->cnr_otf_c_en   = lantern_mmio_read32(S5II_CNR_OTF_C_EN_MMIO);
    out->cnr_otf_y_en   = lantern_mmio_read32(S5II_CNR_OTF_Y_EN_MMIO);

#ifndef LANTERN_HOST_TEST
    out->tdnr_nr0_word = *(volatile uint16_t *)S5II_TDNR_MOVIE_TBL_VA;
    out->tdnr0_wght0   = (uint16_t)(lantern_mmio_read32(S5II_TDNR0_WGHT0_MMIO) & 0xFFFFU);
    out->b2b_elf_en    = *(volatile uint32_t *)S5II_PQ_B2B_ELF_EN_VA;
    uint64_t mptr      = *(volatile uint64_t *)S5II_IMX410_MODE_PTR_VA;
    if (mptr >= S5II_IMX410_MODES_BASE_VA &&
        mptr < S5II_IMX410_MODES_BASE_VA + S5II_IMX410_MODE_COUNT * S5II_IMX410_MODE_STRIDE) {
        uint64_t rel = mptr - S5II_IMX410_MODES_BASE_VA;
        if ((rel % S5II_IMX410_MODE_STRIDE) == 0UL) {
            out->imx410_mode_idx = (int16_t)(rel / S5II_IMX410_MODE_STRIDE);
        }
    }
#else
    out->tdnr_nr0_word   = kern_patches_host_read_tdnr0();
    uint32_t hi          = (uint32_t)(out->tdnr_nr0_word >> 8);
    uint32_t lo          = (uint32_t)(out->tdnr_nr0_word & 0xFFU);
    uint64_t factor      = (lo == 128U) ? ((uint64_t)hi << 9)
                         : (lo == 0U)   ? 0xFFFFFFFFULL
                                        : (((uint64_t)hi << 16) + (lo >> 1)) / lo;
    uint64_t w0          = ((1024ULL * factor) + 0x8000ULL) >> 16;
    if (w0 > 2047ULL) w0 = 2047ULL;
    out->tdnr0_wght0     = (uint16_t)w0;
    out->b2b_elf_en      = 0U;
    out->imx410_mode_idx = 1; /* 6K 6064x4040 1x1 mock */
#endif
    snprintf(out->imx410_label, sizeof(out->imx410_label), "%s",
             imx410_mode_name(out->imx410_mode_idx));
}

bool kern_os_is_visible(void) { return g_os_visible; }

static int select_display_plane(bool on)
{
    /* A manual selection in Settings or Display Probe overrides automatic recovery. */
    g_first_return = false;
    return kern_disp_plane_set(on);
}

void kern_os_set_visible(bool visible)
{
    if (visible == g_os_visible)
        return;
    if (visible) kern_disp_ready_stop();
    g_os_visible = visible;
    logmark_visible(visible);
    g_lcd_had_video = g_lcd_dark = false;
    kern_input_flush();
    if (!visible) {
        /* Switch cleanly into Camera Passthrough Mode. A tool (not a game) opens again when
         * the OS comes back, so RAW returns straight to its live view after a camera-menu trip. */
        g_resume_mod_idx = 0xFFFFFFFFU;
        if (g_active_mod_idx < LANTERN_MOD_COUNT) {
            if (g_modules[g_active_mod_idx]->category != LANTERN_MOD_CAT_GAME)
                g_resume_mod_idx = g_active_mod_idx;
            kern_stop_active_module();
        }
        /* The camera's own GR0 drawing must be visible again while hidden. */
        g_own_resume = kern_disp_own_requested();
        if (g_own_resume) (void)kern_disp_own_set(false);
        /* On the first ordinary return GR0 can be cleared or voted off by AF.
         * Use a private frame for this session without changing the saved preference.
         * A lost plane, a manual opt-out or a test variant must still escape to GR0. */
        g_plane_resume = kern_disp_plane_variant(-1) == 0 && !g_own_resume &&
                         (kern_disp_plane_active() ||
                          (g_first_return && !kern_disp_plane_requested() && kern_input_is_hooked()));
        g_first_return = false;
        if (kern_disp_plane_requested()) {
            /* Stop repaints GR0 before switching modes. Hand back a transparent frame. */
            kern_disp_clear(LCOL_TRANSP);
            if (kern_disp_plane_set(false) != 0) g_plane_resume = false;
            if (!g_plane_resume) g_settings.stable_display = 0U;
        }
        /* Clear our old menu before giving the camera its HUD back. */
        kern_disp_clear_port2_transparent();
        g_rec_edges_at_hide = kern_input_camera_rec_count();
        g_shutter_edges_at_hide = kern_input_camera_shutter_count();
        kern_input_set_suppress(false);
        (void)kern_broker_disp_restore_gr1();
        /* Sensor diagnostics need only the input hook. Leave the stock display
         * path alone during its transition into and out of movie recording. */
        if (kern_capture_trace_active() || (g_settings.background_diag & LBG_NO_DOT)) {
            kern_disp_own_shutdown();
            lantern_log_printf("DISP: background dot disabled, stock commits\n");
        } else kern_disp_ready_start();
        kern_ringwatch_arm();
        lantern_log_printf("OS: HIDDEN -> Camera Passthrough (toggle=%s)\n",
                           kern_toggle_hotkey_label(g_settings.toggle_hotkey));
    } else {
        /* Switch back to Lightbulb OS UI */
        kern_ringwatch_disarm();
        kern_input_set_suppress((g_param0 & LANTERN_PARAM_NO_SUPPRESS) == 0UL);
        if (g_settings.hide_gr1)
            (void)kern_broker_disp_hide_gr1();
        if (g_own_resume) (void)kern_disp_own_set(true);
        g_own_resume = false;
        uint32_t resume = g_resume_mod_idx;
        g_resume_mod_idx = 0xFFFFFFFFU;
        /* Avoid flashing a partial menu on the stock layer during mode changes. */
        kern_disp_stage_frame(g_plane_resume);
        if (resume >= LANTERN_MOD_COUNT || kern_launch_module(resume) != 0)
            home_ui_render();
        kern_disp_stage_frame(false);
        /* Start only after Home/the tool has drawn. Plane startup scales the whole
         * back buffer into buffer 0 before it becomes visible and dirties both spares. */
        if (g_plane_resume) {
            g_plane_resume = false;
            int rc = kern_disp_plane_set(true);
            if (rc != 0) {
                g_settings.stable_display = 0U;
                kern_disp_repaint_port2_all();
                lantern_log_printf("PLANE: resume failed rc=%d, repainted GR0\n", rc);
            }
        }
        lantern_log_printf("OS: VISIBLE -> Lightbulb OS UI restored (resume=%d)\n",
                           resume < LANTERN_MOD_COUNT ? (int)resume : -1);
    }
}

#define CFG_BUF_BYTES 8192U /* 20 settings + 64 patches of up to 32 characters fit twice */
static char g_cfg_buf[CFG_BUF_BYTES] __attribute__((aligned(64)));
static char g_cfg_verify[CFG_BUF_BYTES] __attribute__((aligned(64)));

/* DFS can overwrite a prefix without truncating the old file. Blank the
 * entire old tail in the same write, including any obsolete patch keys.
 * Keep the strict readback below for short writes and real corruption. */
static int cfg_write(const char *path, char *buf, int n, int *written)
{
    size_t old = 0;
    if (!kern_broker_file_read(path, g_cfg_verify, sizeof(g_cfg_verify), &old)) {
        if (old >= CFG_BUF_BYTES - 1U) return -28;
        if (old > (size_t)n) {
            memset(buf + n, '\n', old - (size_t)n);
            n = (int)old;
        }
    }
    *written = n;
    char actual[128];
    return kern_broker_file_write(path, buf, (size_t)n, actual, sizeof(actual));
}

int kern_settings_save_sd(void)
{
    char *buf = g_cfg_buf;
    int n = snprintf(buf, CFG_BUF_BYTES,
        "version=11\n"
        "audio_enabled=%u\n"
        "speaker_vol=%u\n"
        "hide_gr1=%u\n"
        "ui_large_font=%u\n"
        "theme_id=%u\n"
        "bg_mode=%u\n"
        "accent_override=%u\n"
        "toggle_hotkey=%u\n"
        "tdnr_all_floor=%u\n"
        "tdnr_keep_on_exit=%u\n"
        "keep_boot_hook=%u\n"
        "show_isp_bar=%u\n"
        "home_chord_mode=%u\n"
        "doom_warp_e1m1=%u\n"
        "doom_keymap=%u\n"
        "wad_keep_cached=%u\n"
        "auto_shutdown_min=%u\n"
        "show_experimental=%u\n"
        "raw_codec=%u\n"
        "raw_crop=%u\n"
        "raw_tap=%u\n"
        "raw_mode=%u\n"
        "raw_audio=%u\n"
        "raw_split=%u\n"
        "raw_hud=%u\n"
        "raw_iso=%u\n"
        "raw_iso_camera=%u\n"
        "rec_bank=%u\n"
        "rec_mask=%u\n"
        "stable_display=%u\n"
        "background_diag=%u\n"
        "raw_rec_frame_crop=%u\n"
        "modes_follow=%u\n"
        "startup_view=%u\n"
        "raw_tc_mode=%u\n"
        "raw_ltc_mute=%u\n"
        "raw_aud_fx=%u\n"
        "raw_aud_gate=%u\n"
        "raw_aud_eq_lo=%d\n"
        "raw_aud_eq_mid=%d\n"
        "raw_aud_eq_hi=%d\n"
        "raw_aud_comp=%u\n"
        "raw_aud_norm=%u\n",
        (unsigned)g_settings.audio_enabled,
        (unsigned)g_settings.speaker_vol,
        (unsigned)g_settings.hide_gr1,
        (unsigned)g_settings.ui_large_font,
        (unsigned)g_settings.theme_id,
        (unsigned)g_settings.bg_mode,
        (unsigned)g_settings.accent_override,
        (unsigned)g_settings.toggle_hotkey,
        (unsigned)g_settings.tdnr_all_floor,
        (unsigned)g_settings.tdnr_keep_on_exit,
        (unsigned)g_settings.keep_boot_hook,
        (unsigned)g_settings.show_isp_bar,
        (unsigned)g_settings.home_chord_mode,
        (unsigned)g_settings.doom_warp_e1m1,
        (unsigned)g_settings.doom_keymap,
        (unsigned)g_settings.wad_keep_cached,
        (unsigned)g_settings.auto_shutdown_min,
        (unsigned)g_settings.show_experimental,
        (unsigned)g_settings.raw_codec,
        (unsigned)g_settings.raw_crop,
        (unsigned)g_settings.raw_tap,
        (unsigned)g_settings.raw_mode,
        (unsigned)g_settings.raw_audio,
        (unsigned)g_settings.raw_split,
        (unsigned)g_settings.raw_hud,
        (unsigned)s5r2_iso_of_model(g_settings.raw_iso_model),
        (unsigned)g_settings.raw_iso_camera,
        (unsigned)g_settings.rec_bank,
        (unsigned)g_settings.rec_mask,
        (unsigned)g_settings.stable_display, (unsigned)g_settings.background_diag,
        (unsigned)g_settings.raw_rec_frame_crop, (unsigned)g_settings.modes_follow,
        (unsigned)g_settings.startup_view,
        (unsigned)g_settings.raw_tc_mode,
        (unsigned)g_settings.raw_ltc_mute,
        (unsigned)g_settings.raw_aud_fx,
        (unsigned)g_settings.raw_aud_gate,
        (int)g_settings.raw_aud_eq_lo,
        (int)g_settings.raw_aud_eq_mid,
        (int)g_settings.raw_aud_eq_hi,
        (unsigned)g_settings.raw_aud_comp,
        (unsigned)g_settings.raw_aud_norm);
    if (n <= 0 || (size_t)n >= CFG_BUF_BYTES) return -1;

    /* Dynamically persist every registered built-in & SD-loaded patch choice */
    uint32_t np = kern_patches_count();
    for (uint32_t i = 0; i < np; i++) {
        const lantern_patch_t *pt = kern_patches_get(i);
        if (!pt || !pt->id[0]) continue;
        int add = snprintf(buf + n, CFG_BUF_BYTES - (size_t)n,
                           "patch.%s=%u\n", pt->id, (unsigned)pt->cur_choice);
        if (add <= 0 || (size_t)add >= CFG_BUF_BYTES - (size_t)n) return -28;
        n += add;
    }

    /* The camera cannot create folders. On a card without DATA, save to
     * the root, which kern_settings_load_sd reads when DATA has no file.
     * Never write the root copy while a DATA copy exists: it would be
     * shadowed at the next boot. */
    const char *path = LANTERN_CFG_SD_PATH;
    const int logical = n;
    int rc = cfg_write(path, buf, logical, &n);
    if (rc) {
        size_t probe = 0;
        if (kern_broker_file_read(LANTERN_CFG_SD_PATH, g_cfg_verify, sizeof(g_cfg_verify), &probe) != 0) {
            path = LANTERN_CFG_ROOT_PATH;
            lantern_log_printf("CFG: no DATA folder, saving to the card root\n");
            rc = cfg_write(path, buf, logical, &n);
        }
    }
    if (!rc) {
        size_t got = 0;
        rc = kern_broker_file_read(path, g_cfg_verify, sizeof(g_cfg_verify), &got);
        if (!rc && (got != (size_t)n || memcmp(buf, g_cfg_verify, got))) rc = -5;
        if (rc) lantern_log_printf("CFG: readback failed rc=%d bytes=%u expected=%u\n",
                                   rc, (unsigned)got, (unsigned)n);
    }
    lantern_log_printf("CFG: save '%s' rc=%d (%d B, patches=%u)\n",
                       path, rc, n, (unsigned)np);
    return rc;
}

static uint32_t parse_u32_simple(const char *s)
{
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10U + (uint32_t)(*s - '0');
        s++;
    }
    return v;
}

int kern_settings_load_sd(void)
{
    char *buf = g_cfg_buf;
    size_t got = 0;
    const char *path = LANTERN_CFG_SD_PATH;
    int rc = kern_broker_file_read(path, buf, CFG_BUF_BYTES - 1U, &got);
    if (rc != 0) {
        /* Cards without a DATA folder keep the file in the root. */
        path = LANTERN_CFG_ROOT_PATH;
        got = 0;
        rc = kern_broker_file_read(path, buf, CFG_BUF_BYTES - 1U, &got);
    }
    if (rc != 0 || !got || got >= CFG_BUF_BYTES - 1U) {
        lantern_log_printf("CFG: cannot load settings rc=%d bytes=%u\n", rc, (unsigned)got);
        return -1;
    }
    buf[got] = '\0';

    lantern_settings_t s = g_settings;
    uint32_t cfg_ver = 0U;
    /* Defer dynamic patch.<id> applications until after settings apply */
    static uint8_t dyn_idx[LANTERN_MAX_PATCHES];
    static uint8_t dyn_vals[LANTERN_MAX_PATCHES];
    uint32_t dyn_n = 0, unknown = 0;

    char *p = buf;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if (*p) *p++ = '\0';
        while (*p == '\n' || *p == '\r') p++;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        uint32_t v = parse_u32_simple(eq + 1);
        if (strncmp(k, "patch.", 6U) == 0) {
            int idx = kern_patches_find_by_id(k + 6);
            if (idx < 0 || v > 255U) {
                ++unknown;
                continue;
            }
            /* Unknown and duplicate keys must never crowd out later choices. */
            uint32_t j = 0;
            while (j < dyn_n && dyn_idx[j] != (uint32_t)idx) ++j;
            if (j == LANTERN_MAX_PATCHES) return -28;
            if (j == dyn_n) ++dyn_n;
            dyn_idx[j] = (uint8_t)idx;
            dyn_vals[j] = (uint8_t)v;
        }
        else if (strcmp(k, "version") == 0)                  cfg_ver                  = v;
        else if (strcmp(k, "audio_enabled") == 0)            s.audio_enabled            = v ? 1U : 0U;
        else if (strcmp(k, "speaker_vol") == 0)              s.speaker_vol              = (uint8_t)v;
        else if (strcmp(k, "hide_gr1") == 0)                 s.hide_gr1                 = v ? 1U : 0U;
        else if (strcmp(k, "ui_large_font") == 0)            s.ui_large_font            = v ? 1U : 0U;
        else if (strcmp(k, "theme_id") == 0)                 s.theme_id                 = (uint8_t)v;
        else if (strcmp(k, "bg_mode") == 0)                  s.bg_mode                  = (uint8_t)v;
        else if (strcmp(k, "accent_override") == 0)          s.accent_override          = (uint8_t)v;
        else if (strcmp(k, "toggle_hotkey") == 0)            s.toggle_hotkey            = (uint8_t)v;
        else if (strcmp(k, "tdnr_preset") == 0)              s.tdnr_preset              = (uint8_t)v;
        else if (strcmp(k, "tdnr_all_floor") == 0)           s.tdnr_all_floor           = v ? 1U : 0U;
        else if (strcmp(k, "tdnr_keep_on_exit") == 0)        s.tdnr_keep_on_exit        = v ? 1U : 0U;
        else if (strcmp(k, "keep_boot_hook") == 0) {
#ifndef LANTERN_HOST_TEST
            if (cfg_ver >= 11U) s.keep_boot_hook = v ? 1U : 0U;
#else
            (void)v;
#endif
        }
        else if (strcmp(k, "show_isp_bar") == 0)             s.show_isp_bar             = v ? 1U : 0U;
        else if (strcmp(k, "raw_codec") == 0)                s.raw_codec                = (uint8_t)v;
        else if (strcmp(k, "raw_crop") == 0)                 s.raw_crop                 = (uint8_t)v;
        else if (strcmp(k, "raw_tap") == 0)                  s.raw_tap                  = (uint8_t)v;
        else if (strcmp(k, "raw_mode") == 0)                 s.raw_mode                 = (uint8_t)v;
        else if (strcmp(k, "raw_audio") == 0)                s.raw_audio                = v ? 1U : 0U;
        else if (strcmp(k, "raw_split") == 0)                s.raw_split                = v ? 1U : 0U;
        else if (strcmp(k, "raw_hud") == 0)                  s.raw_hud                  = (uint8_t)(v & LRAW_HUD_ALL);
        else if (strcmp(k, "raw_iso") == 0)                  s.raw_iso_model            = s5r2_iso_model_of(v);
        else if (strcmp(k, "raw_iso_camera") == 0)           s.raw_iso_camera           = v ? 1U : 0U;
        else if (strcmp(k, "rec_bank") == 0)                 s.rec_bank                 = (uint8_t)v;
        else if (strcmp(k, "rec_mask") == 0)                 s.rec_mask                 = v;
        else if (strcmp(k, "patch_tdnr_alpha_bypass") == 0)  s.patch_tdnr_alpha_bypass  = v ? 1U : 0U;
        else if (strcmp(k, "patch_r2y_ynr_off") == 0)        s.patch_r2y_ynr_off        = v ? 1U : 0U;
        else if (strcmp(k, "patch_r2y_edge_off") == 0)       s.patch_r2y_edge_off       = v ? 1U : 0U;
        else if (strcmp(k, "patch_r2y_edgenr_cnr_off") == 0) s.patch_r2y_edgenr_cnr_off = v ? 1U : 0U;
        else if (strcmp(k, "patch_cnr_otf_c_off") == 0)      s.patch_cnr_otf_c_off      = v ? 1U : 0U;
        else if (strcmp(k, "patch_b2r_hpf_off") == 0)        s.patch_b2r_hpf_off        = v ? 1U : 0U;
        else if (strcmp(k, "home_chord_mode") == 0)          s.home_chord_mode          = (uint8_t)v;
        else if (strcmp(k, "doom_warp_e1m1") == 0)           s.doom_warp_e1m1           = v ? 1U : 0U;
        else if (strcmp(k, "doom_keymap") == 0)              s.doom_keymap              = v ? 1U : 0U;
        else if (strcmp(k, "wad_keep_cached") == 0)          s.wad_keep_cached          = v ? 1U : 0U;
        else if (strcmp(k, "auto_shutdown_min") == 0)        s.auto_shutdown_min        = (uint8_t)v;
        else if (strcmp(k, "show_experimental") == 0)        s.show_experimental        = v ? 1U : 0U;
        else if (strcmp(k, "background_diag") == 0) s.background_diag = v <= 3U ? (uint8_t)v : 0U;
        else if (strcmp(k, "raw_rec_frame_crop") == 0) s.raw_rec_frame_crop = v ? 1U : 0U;
        else if (strcmp(k, "modes_follow") == 0) s.modes_follow = v ? 1U : 0U;
        else if (strcmp(k, "startup_view") == 0) s.startup_view = v < LSTART_COUNT ? (uint8_t)v : 0U;
        else if (strcmp(k, "raw_tc_mode") == 0)  s.raw_tc_mode  = v < LRAW_TC_COUNT ? (uint8_t)v : 0U;
        else if (strcmp(k, "raw_ltc_mute") == 0) s.raw_ltc_mute = v ? 1U : 0U;
        else if (strcmp(k, "raw_aud_fx") == 0)   s.raw_aud_fx   = v ? 1U : 0U;
        else if (strcmp(k, "raw_aud_gate") == 0) s.raw_aud_gate = v <= 4U ? (uint8_t)v : 0U;
        else if (strcmp(k, "raw_aud_eq_lo") == 0 || strcmp(k, "raw_aud_eq_mid") == 0 || strcmp(k, "raw_aud_eq_hi") == 0) {
            const char *vp = eq + 1;
            int neg = (*vp == '-');
            if (neg || *vp == '+') vp++;
            int sv = (int)parse_u32_simple(vp);
            if (neg) sv = -sv;
            if (sv < -6) sv = -6;
            if (sv > 6) sv = 6;
            if (strcmp(k, "raw_aud_eq_lo") == 0)       s.raw_aud_eq_lo  = (int8_t)sv;
            else if (strcmp(k, "raw_aud_eq_mid") == 0) s.raw_aud_eq_mid = (int8_t)sv;
            else                                       s.raw_aud_eq_hi  = (int8_t)sv;
        }
        else if (strcmp(k, "raw_aud_comp") == 0) s.raw_aud_comp = v <= 3U ? (uint8_t)v : 0U;
        else if (strcmp(k, "raw_aud_norm") == 0) s.raw_aud_norm = v <= 5U ? (uint8_t)v : 0U;
        else if (strcmp(k, "stable_display") == 0) {
#ifndef LANTERN_HOST_TEST
            if (cfg_ver >= 10U) s.stable_display = v ? 1U : 0U;
#else
            (void)v; (void)cfg_ver;
#endif
        }
    }
    /* Modern patch.* choices override their legacy spellings in either
     * file order. Apply only the final value, including explicit Stock. */
    for (uint32_t i = 0; i < dyn_n; ++i) {
        const char *id = kern_patches_get(dyn_idx[i])->id;
        uint8_t v = dyn_vals[i];
        if      (!strcmp(id, "tdnr_wght"))      s.tdnr_preset = v;
        else if (!strcmp(id, "tdnr_alpha"))     s.patch_tdnr_alpha_bypass = !!v;
        else if (!strcmp(id, "r2y_ynr"))        s.patch_r2y_ynr_off = !!v;
        else if (!strcmp(id, "r2y_edge"))       s.patch_r2y_edge_off = !!v;
        else if (!strcmp(id, "r2y_edgenr_cnr")) s.patch_r2y_edgenr_cnr_off = !!v;
        else if (!strcmp(id, "cnr_otf_c"))      s.patch_cnr_otf_c_off = !!v;
        else if (!strcmp(id, "b2r_hpf"))        s.patch_b2r_hpf_off = !!v;
    }
    uint32_t t0 = kern_time_ms();
    uint32_t problems0 = kern_patches_problem_count();
    int arc = kern_apply_settings(&s);
    for (uint32_t i = 0; i < dyn_n; i++) {
        if (kern_patches_get(dyn_idx[i])->cur_choice == dyn_vals[i]) continue;
        (void)kern_patches_set_choice(dyn_idx[i], dyn_vals[i]);
    }
    uint32_t problems = kern_patches_problem_count() - problems0;
    lantern_log_printf("CFG: loaded '%s' (%u B, dyn_patches=%u, unknown=%u, problems=%u) in %u ms\n",
                       path, (unsigned)got, (unsigned)dyn_n, (unsigned)unknown,
                       (unsigned)problems, (unsigned)(kern_time_ms() - t0));
    if (problems != 0U)
        lantern_log_printf("CFG: last patch problem: %s\n", kern_patches_last_note());
    return arc;
}

int kern_apply_settings(const lantern_settings_t *next)
{
    if (!next) return -1;
    lantern_settings_t s = *next;
    if (s.speaker_vol < 1U) s.speaker_vol = 1U;
    if (s.speaker_vol > 6U) s.speaker_vol = 6U;
    if (s.theme_id >= LTHEME_COUNT) s.theme_id = 0U;
    if (s.bg_mode >= LBG_COUNT) s.bg_mode = LBG_SOLID_BLACK;
    if (s.accent_override >= LACCENT_COUNT) s.accent_override = LACCENT_DEFAULT;
    if (s.toggle_hotkey >= LTOGGLE_COUNT) s.toggle_hotkey = LTOGGLE_AFON_HOLD;
    if (s.tdnr_preset >= LTDNR_COUNT) s.tdnr_preset = LTDNR_STOCK;
    if (s.home_chord_mode >= LCHORD_COUNT) s.home_chord_mode = 0U;
    if (s.doom_keymap > 1U) s.doom_keymap = 0U;
    {
        /* The RAW module offers 12-bit lossless and the S5RAW 2 codecs (fixed, or AUTO from
         * lossless / HQ / STD / V30); a legacy choice saved before (LOG, LOSSLESS10/12, packed)
         * becomes 12-bit lossless AUTO. */
        const uint8_t c = s.raw_codec & 0x7FU, a = s.raw_codec & 0x80U;
        const bool s5r2 = c == S5RV_CODEC_S5R2_LL12 || c == S5RV_CODEC_S5R2_HQ || c == S5RV_CODEC_S5R2_STD ||
                          c == S5RV_CODEC_S5R2_CMP || c == S5RV_CODEC_S5R2_V30;
        const bool fast_raw = !a && (c == S5RV_CODEC_HW12P || c == S5RV_CODEC_LOG10_RAW || c == S5RV_CODEC_LOG8_RAW);
        const bool hw_rcm   = !a && (c == S5RV_CODEC_RCM12 || c == S5RV_CODEC_RCM14 ||
                                     s5rv_is_gm(c));
        const bool auto_ok = s5r2 && c != S5RV_CODEC_S5R2_CMP;
        if ((!s5r2 && !fast_raw && !hw_rcm) || (a && !auto_ok)) s.raw_codec = 0x80U | S5RV_CODEC_S5R2_LL12;
    }
    if (s.raw_crop >= S5RV_CROP_COUNT) s.raw_crop = S5RV_CROP_FULL;
    if (s.background_diag > 3U) s.background_diag = 0;
    s.raw_rec_frame_crop = s.raw_rec_frame_crop ? 1U : 0U;
    s.modes_follow = s.modes_follow ? 1U : 0U;
    if (s.startup_view >= LSTART_COUNT) s.startup_view = LSTART_HOME;
    if (s.raw_tc_mode >= LRAW_TC_COUNT) s.raw_tc_mode = LRAW_TC_REC_RUN;
    s.raw_ltc_mute = s.raw_ltc_mute ? 1U : 0U;
    s.raw_aud_fx   = s.raw_aud_fx ? 1U : 0U;
    if (s.raw_aud_gate > 4U) s.raw_aud_gate = 0U;
    if (s.raw_aud_eq_lo < -6) s.raw_aud_eq_lo = -6;
    if (s.raw_aud_eq_lo > 6)  s.raw_aud_eq_lo = 6;
    if (s.raw_aud_eq_mid < -6) s.raw_aud_eq_mid = -6;
    if (s.raw_aud_eq_mid > 6)  s.raw_aud_eq_mid = 6;
    if (s.raw_aud_eq_hi < -6) s.raw_aud_eq_hi = -6;
    if (s.raw_aud_eq_hi > 6)  s.raw_aud_eq_hi = 6;
    if (s.raw_aud_comp > 3U) s.raw_aud_comp = 0U;
    if (s.raw_aud_norm > 5U) s.raw_aud_norm = 0U;
    bool follow_chg   = (s.modes_follow != g_settings.modes_follow);
    if (s.raw_tap >= S5RV_TAP_COUNT) s.raw_tap = S5RV_TAP_SRO0_BIN;
    if (s.raw_mode >= S5RV_REC_COUNT) s.raw_mode = S5RV_REC_STREAM;
    s.raw_hud &= LRAW_HUD_ALL;
    if (s.raw_iso_model > S5R2_ISO_STEPS) s.raw_iso_model = 0U;
    s.raw_iso_camera = s.raw_iso_camera ? 1U : 0U;
    s.keep_boot_hook = s.keep_boot_hook ? 1U : 0U;
    bool warm_chg = (s.keep_boot_hook != g_settings.keep_boot_hook);

    bool gr1_changed  = (s.hide_gr1 != g_settings.hide_gr1);
    s.stable_display  = s.stable_display ? 1U : 0U;
    bool plane_chg    = (s.stable_display != g_settings.stable_display);
    bool floor_chg    = (s.tdnr_all_floor != g_settings.tdnr_all_floor);
    bool tdnr_changed = (s.tdnr_preset != g_settings.tdnr_preset);
    bool a_chg        = (s.patch_tdnr_alpha_bypass  != g_settings.patch_tdnr_alpha_bypass);
    bool y_chg        = (s.patch_r2y_ynr_off        != g_settings.patch_r2y_ynr_off);
    bool e_chg        = (s.patch_r2y_edge_off       != g_settings.patch_r2y_edge_off);
    bool ec_chg       = (s.patch_r2y_edgenr_cnr_off != g_settings.patch_r2y_edgenr_cnr_off);
    bool c_chg        = (s.patch_cnr_otf_c_off      != g_settings.patch_cnr_otf_c_off);
    bool b_chg        = (s.patch_b2r_hpf_off        != g_settings.patch_b2r_hpf_off);

    g_settings = s;
    rebuild_active_theme();

    kern_broker_set_audio_allowed(g_settings.audio_enabled != 0);
    kern_broker_set_speaker_vol(g_settings.speaker_vol);
    kern_input_set_chord_mode(g_settings.home_chord_mode);
    kern_input_set_toggle_mode(g_settings.toggle_hotkey);
    if (kern_input_set_rec_button(g_settings.rec_bank, g_settings.rec_mask) != 0) {
        g_settings.rec_bank = 0U;
        g_settings.rec_mask = 0x00000800U;
        (void)kern_input_set_rec_button(0U, 0x00000800U);
    }

    if (gr1_changed && g_os_visible) {
        if (g_settings.hide_gr1) (void)kern_broker_disp_hide_gr1();
        else                     (void)kern_broker_disp_restore_gr1();
    }
    if (plane_chg && g_os_visible) {
        int prc = select_display_plane(g_settings.stable_display != 0U);
        if (prc != 0)
            lantern_log_printf("SET: stable display %s rc=%d\n", g_settings.stable_display ? "on" : "off", prc);
    }
    if (floor_chg)    kern_patches_set_tdnr_all_floor(g_settings.tdnr_all_floor != 0);
    if (warm_chg && !g_warm_upgrade_pending) kern_warm_boot_set(g_settings.keep_boot_hook != 0U);
    if (follow_chg) {
        int frc = kern_modes_set_follow(g_settings.modes_follow != 0U);
        if (frc != 0) lantern_log_printf("SET: modes follow quality rc=%d\n", frc);
    }
    if (tdnr_changed) (void)kern_patches_set_by_id("tdnr_wght",      g_settings.tdnr_preset);
    if (a_chg)        (void)kern_patches_set_by_id("tdnr_alpha",     g_settings.patch_tdnr_alpha_bypass);
    if (y_chg)        (void)kern_patches_set_by_id("r2y_ynr",        g_settings.patch_r2y_ynr_off);
    if (e_chg)        (void)kern_patches_set_by_id("r2y_edge",       g_settings.patch_r2y_edge_off);
    if (ec_chg)       (void)kern_patches_set_by_id("r2y_edgenr_cnr", g_settings.patch_r2y_edgenr_cnr_off);
    if (c_chg)        (void)kern_patches_set_by_id("cnr_otf_c",      g_settings.patch_cnr_otf_c_off);
    if (b_chg)        (void)kern_patches_set_by_id("b2r_hpf",        g_settings.patch_b2r_hpf_off);

    if (g_settings.auto_shutdown_min > 0) {
        g_duration_ms = kern_time_ms() + (uint32_t)g_settings.auto_shutdown_min * 60000U;
    } else if ((g_param0 & LANTERN_PARAM_DUR_MASK) == 0) {
        g_duration_ms = 0;
    }

    lantern_log_printf("SET: aud=%u vol=%u gr1=%u theme=%u bg=%u tog=%u tdnr=%u(all=%u)\n",
                       (unsigned)g_settings.audio_enabled, (unsigned)g_settings.speaker_vol,
                       (unsigned)g_settings.hide_gr1, (unsigned)g_settings.theme_id,
                       (unsigned)g_settings.bg_mode, (unsigned)g_settings.toggle_hotkey,
                       (unsigned)g_settings.tdnr_preset, (unsigned)g_settings.tdnr_all_floor);
    return 0;
}

void kern_get_health(lantern_health_t *out)
{
    if (!out) return;
    out->fw_id           = LANTERN_FW_ID_STR;
    out->cntvct_hz       = (uint32_t)S5II_CNTVCT_HZ;
    out->uptime_ms       = kern_time_ms();
    out->kheap_used      = lantern_kheap_used();
    out->kheap_total     = (uint32_t)LANTERN_KHEAP_SIZE;
    out->doom_arena_peak = lantern_doom_arena_peak();
    out->dataset_count   = kern_inst_dataset_count();
    out->active_jobs     = kern_inst_active_job_count();
    out->last_commit_us  = kern_disp_last_commit_us();
    out->anchor_ok       = g_anchor_ok ? 1U : 0U;
    out->gr1_hidden      = kern_broker_is_gr1_hidden() ? 1U : 0U;
    out->tsk4302_hooked  = kern_input_is_hooked() ? 1U : 0U;
    out->audio_active    = kern_broker_audio_is_active() ? 1U : 0U;
    out->home_active_ms  = g_home_active_ms;
    out->home_idle_ms    = g_home_idle_ms;
    out->audio_cb_hits   = kern_broker_audio_cb_hits();
    out->runtime_degraded = g_runtime_degraded ? 1U : 0U;
}

uint32_t kern_get_doom_launches(void) { return g_doom_launches; }
uint32_t kern_get_wb_exports(void)    { return g_wb_exports; }
void     kern_inc_wb_exports(void)    { g_wb_exports++; }

uint32_t kern_view_generation(void)   { return g_view_generation; }
bool     kern_runtime_is_degraded(void) { return g_runtime_degraded; }
void     kern_runtime_clear_degraded(void) { g_runtime_degraded = false; }

void kern_home_record_budget(uint32_t dt_ms, bool is_idle)
{
    if (is_idle) g_home_idle_ms += dt_ms;
    else         g_home_active_ms += dt_ms;
}

uint32_t kern_home_active_ms(void) { return g_home_active_ms; }
uint32_t kern_home_idle_ms(void)   { return g_home_idle_ms; }

/* ---------- Least-Privilege Service Table Builder & A1 Contract Gate ---------- */
int kern_validate_module_contract(const lantern_module_t *m, uint32_t runtime_caps,
                                  char *err_buf, size_t err_cap)
{
    if (!m || !m->name || !m->start || !m->get_status) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Invalid module descriptor");
        return -22;
    }
    if (m->min_abi_major != LANTERN_SVC_ABI_MAJOR) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "ABI major mismatch (mod=%u rt=%u)",
                     (unsigned)m->min_abi_major, (unsigned)LANTERN_SVC_ABI_MAJOR);
        return -38;
    }
    if (m->min_abi_minor > LANTERN_SVC_ABI_MINOR) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "Module needs ABI v%u.%u > runtime v%u.%u",
                     (unsigned)m->min_abi_major, (unsigned)m->min_abi_minor,
                     (unsigned)LANTERN_SVC_ABI_MAJOR, (unsigned)LANTERN_SVC_ABI_MINOR);
        return -38;
    }
    uint32_t missing = m->svc_mask & ~runtime_caps;
    if (missing != 0U) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "Missing required services mask=0x%03x", (unsigned)missing);
        return -95;
    }
    if (err_buf && err_cap) err_buf[0] = '\0';
    return 0;
}

static void build_module_svc_table(lantern_svc_table_t *t, uint32_t mask, uint32_t runtime_caps)
{
    memset(t, 0, sizeof(*t));
    t->abi_major    = LANTERN_SVC_ABI_MAJOR;
    t->abi_minor    = LANTERN_SVC_ABI_MINOR;
    t->struct_size  = (uint32_t)sizeof(lantern_svc_table_t);
    t->runtime_caps = runtime_caps;
    t->granted_mask = mask & runtime_caps;

    t->time_ms      = kern_time_ms;
    t->cntvct       = lantern_cntvct;
    t->sleep_ms     = kern_sleep_ms;
    t->log_msg      = lantern_log_printf;
    t->get_health   = kern_get_health;
    t->get_settings = kern_get_settings;
    t->get_theme    = kern_get_theme;

    if (mask & LANTERN_SVC_DISP) {
        t->disp_acquire      = kern_disp_acquire;
        t->disp_commit       = kern_disp_commit;
        t->disp_release      = kern_disp_release;
        t->disp_clear        = kern_disp_clear;
        t->disp_fill_rect    = kern_disp_fill_rect;
        t->disp_draw_rect    = kern_disp_draw_rect;
        t->disp_draw_text    = kern_disp_draw_text;
        t->disp_draw_text_ex = kern_disp_draw_text_ex;
        t->disp_probe        = kern_disp_own_probe;
        t->disp_own_set      = kern_disp_own_set;
        t->disp_probe_log    = kern_disp_own_log;
        t->disp_plane_set    = select_display_plane;
        t->disp_plane_status = kern_disp_plane_status;
        t->disp_plane_variant = kern_disp_plane_variant;
        t->disp_ui_measure   = kern_disp_ui_measure;
        t->disp_ui_text      = kern_disp_ui_text;
        t->disp_ui_text_right = kern_disp_ui_text_right;
        t->disp_ui_icon      = kern_disp_ui_icon;
    }
    if (mask & LANTERN_SVC_INPUT) {
        t->input_poll      = kern_input_pop;
        t->input_held_mask = kern_input_held_mask;
        t->input_flush     = kern_input_flush;
        t->input_raw_banks       = kern_input_raw_banks;
        t->input_rec_learn_start = kern_input_learn_rec_start;
        t->input_rec_learn_state = kern_input_learn_rec_state;
        t->input_rec_learn_stop  = kern_input_learn_rec_stop;
        t->input_census          = kern_input_census;
    }
    if (mask & LANTERN_SVC_AUDIO) {
        t->audio_start     = kern_broker_audio_start;
        t->audio_stop      = kern_broker_audio_stop;
        t->audio_is_active = kern_broker_audio_is_active;
    }
    if (mask & LANTERN_SVC_FILE_READ) {
        t->file_read      = kern_broker_file_read;
        t->file_read_prog = kern_broker_file_read_prog;
    }
    if (mask & LANTERN_SVC_FILE_WRITE) {
        t->file_write    = kern_broker_file_write;
        t->file_open     = kern_broker_file_open;
        t->file_write_fd = kern_broker_file_write_fd;
        t->file_seek     = kern_broker_file_seek;
        t->file_sync     = kern_broker_file_sync;
        t->file_close    = kern_broker_file_close;
        t->file_append   = kern_broker_file_append;
    }
    if (mask & LANTERN_SVC_CAPTURE) {
        t->capture_regsnap          = kern_inst_capture_regsnap;
        t->capture_regdiff          = kern_inst_capture_regdiff;
        t->capture_reg_table        = kern_inst_reg_table;
        t->capture_timing_sample    = kern_inst_timing_sample;
        t->capture_frame_probe      = kern_inst_frame_probe;
        t->capture_raw_probe_export = kern_inst_raw_probe_export;
        t->capture_sd_bench         = kern_inst_sd_bench;
        t->capture_sd_bench_prog    = kern_inst_sd_bench_prog;
        t->capture_raw_tap_1frame   = kern_inst_raw_tap_1frame;
        t->capture_raw_fmt_probe    = kern_raw_fmt_probe;
        t->capture_raw_record       = kern_raw_record;
        t->capture_audio_in_probe   = kern_raw_audio_in_probe;
        t->capture_linux_dump       = kern_inst_linux_dump;
        t->capture_memsnap          = kern_inst_memsnap;
        t->capture_gui_dump         = kern_dump_gui;
        t->capture_flash_gap_probe  = kern_flash_gap_probe;
        t->capture_svc_latch_probe  = kern_svc_latch_probe;
    }
    if (mask & LANTERN_SVC_DATASET) {
        t->dataset_count       = kern_inst_dataset_count;
        t->dataset_get         = kern_inst_dataset_get;
        t->dataset_find_by_id  = kern_inst_dataset_find_by_id;
        t->dataset_export_diff = kern_inst_export_diff;
    }
    if (mask & LANTERN_SVC_JOBS) {
        t->job_count = kern_inst_job_count;
        t->job_get   = kern_inst_job_get;
        t->job_find  = kern_inst_job_find;
    }
    if (mask & LANTERN_SVC_SETTINGS) {
        t->capture_raw_tap_1x1_1frame = kern_inst_raw_tap_1x1_1frame;
        t->settings_apply   = kern_apply_settings;
        t->get_isp_status   = kern_get_isp_status;
        t->settings_save_sd = kern_settings_save_sd;
    }
}

/* ---------- Module Registry & Lifecycle ---------- */
uint32_t kern_module_count(void) { return LANTERN_MOD_COUNT; }

const lantern_module_t *kern_module_get(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return NULL;
    return g_modules[idx];
}

mod_status_t kern_module_status(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return MOD_FAILED;
    return g_modules[idx]->get_status();
}

const char *kern_module_summary(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return "";
    return g_modules[idx]->get_summary ? g_modules[idx]->get_summary() : "";
}

const char *kern_module_last_error(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return "";
    return g_mod_last_err[idx];
}

static void finish_active_module(void)
{
    if (g_active_mod_idx >= LANTERN_MOD_COUNT)
        return;

    const lantern_module_t *m = g_modules[g_active_mod_idx];
    mod_status_t st = m->get_status();
    if (st == MOD_FAILED && m->get_summary) {
        strncpy(g_mod_last_err[g_active_mod_idx], m->get_summary(),
                sizeof(g_mod_last_err[0]) - 1);
        home_ui_set_banner(m->get_summary(), kern_get_theme()->err);
        g_err_count++;
    } else if (st == MOD_DEGRADED || st == MOD_RUNNING || st == MOD_STOPPING) {
        g_runtime_degraded = true;
        /* Crash-safe isolation: immediately close leaked SD handles & stop audio */
        kern_broker_file_close_all();
        snprintf(g_mod_last_err[g_active_mod_idx], sizeof(g_mod_last_err[0]),
                 "DEGRADED: failed to settle on stop");
        home_ui_set_banner("Runtime DEGRADED: module failed settle deadline", kern_get_theme()->err);
        g_err_count++;
    }

    if (m->release) m->release();
    if (kern_broker_audio_is_active()) kern_broker_audio_stop();
    if (kern_broker_audrec_is_active()) kern_broker_audrec_stop();
    kern_disp_set_game_owner(false);
    kern_disp_release();
    kern_input_flush();
    kern_input_clear_home_chord();

    /* A3/A4: Advance view generation without cancelling live background jobs! */
    g_view_generation++;

    lantern_log_printf("KERN: module '%s' returned to Home (status=%u view_gen=%u degraded=%u)\n",
                       m->name, (unsigned)st, (unsigned)g_view_generation,
                       g_runtime_degraded ? 1U : 0U);
    g_active_mod_idx = 0xFFFFFFFFU;
    if (g_os_visible) home_ui_render();
}

int kern_launch_module_adhoc(const lantern_module_t *m, uint32_t runtime_caps)
{
    if (g_runtime_degraded) {
        lantern_log_printf("KERN: adhoc launch refused — runtime DEGRADED\n");
        return -11;
    }
    char err_msg[96];
    int vrc = kern_validate_module_contract(m, runtime_caps, err_msg, sizeof(err_msg));
    if (vrc != 0) {
        /* A1: Fail BEFORE touching focus, display, or audio! */
        lantern_log_printf("KERN: contract rejected '%s': %s (rc=%d)\n",
                           (m && m->name) ? m->name : "<null>", err_msg, vrc);
        return vrc;
    }

    lantern_svc_table_t svc;
    build_module_svc_table(&svc, m->svc_mask, runtime_caps);
    int rc = m->start(&svc);
    if (rc != 0) {
        if (m->release) m->release();
        kern_disp_set_game_owner(false);
        kern_disp_release();
        g_view_generation++;
        return rc;
    }

    /* Request stop and enforce A2 bounded settle deadline (4 ticks max). */
    if (m->request_stop) (void)m->request_stop();
    for (int step = 0; step < 4; step++) {
        mod_status_t st = m->get_status();
        if (st == MOD_IDLE || st == MOD_SETTLED || st == MOD_RECLAIMABLE ||
            st == MOD_RESULT_READY || st == MOD_FAILED) {
            break;
        }
        if (m->tick) (void)m->tick();
    }
    mod_status_t final_st = m->get_status();
    if (final_st == MOD_RUNNING || final_st == MOD_STOPPING || final_st == MOD_DEGRADED) {
        g_runtime_degraded = true;
        lantern_log_printf("KERN: adhoc '%s' missed settle deadline -> DEGRADED\n", m->name);
        if (m->release) m->release();
        kern_disp_set_game_owner(false);
        kern_disp_release();
        g_view_generation++;
        return -110;
    }

    if (m->release) m->release();
    kern_disp_set_game_owner(false);
    kern_disp_release();
    g_view_generation++;
    return 0;
}

int kern_launch_module(uint32_t idx)
{
    if (idx >= LANTERN_MOD_COUNT) return -1;
    if (g_active_mod_idx != 0xFFFFFFFFU) return -2;

    const lantern_module_t *m = g_modules[idx];

    if (g_runtime_degraded) {
        snprintf(g_mod_last_err[idx], sizeof(g_mod_last_err[idx]),
                 "Refused: runtime DEGRADED");
        home_ui_set_banner("Runtime DEGRADED — recover/reboot before relaunch", kern_get_theme()->err);
        lantern_log_printf("KERN: refused '%s' launch (runtime DEGRADED)\n", m->name);
        return -11;
    }

    /* A1: Validate ABI version & required services BEFORE grabbing focus/display */
    int vrc = kern_validate_module_contract(m, LANTERN_SVC_ALL_KNOWN,
                                            g_mod_last_err[idx], sizeof(g_mod_last_err[idx]));
    if (vrc != 0) {
        home_ui_set_banner(g_mod_last_err[idx], kern_get_theme()->err);
        g_err_count++;
        lantern_log_printf("KERN: contract rejected '%s': %s\n", m->name, g_mod_last_err[idx]);
        return vrc;
    }

    if (m->category == LANTERN_MOD_CAT_GAME && kern_inst_has_active_capture_job()) {
        snprintf(g_mod_last_err[idx], sizeof(g_mod_last_err[idx]),
                 "Refused: active capture job running");
        home_ui_set_banner("Cannot launch Doom while capture job is RUNNING", kern_get_theme()->warn);
        lantern_log_printf("KERN: refused '%s' launch (active capture job)\n", m->name);
        return -16;
    }

    g_mod_last_err[idx][0] = '\0';
    kern_input_flush();
    kern_input_clear_home_chord();

    if (m->category == LANTERN_MOD_CAT_GAME) {
        lantern_doom_arena_reset();
        lantern_doom_sections_reset();
        kern_disp_set_game_owner(true);
        g_doom_launches++;
    }

    lantern_log_printf("KERN: launching module[%u] '%s' (abi=%u.%u svc_mask=0x%03x)\n",
                       (unsigned)idx, m->name, (unsigned)m->min_abi_major,
                       (unsigned)m->min_abi_minor, (unsigned)m->svc_mask);

    uint32_t t_start = kern_time_ms();
    int rc = m->start(&g_mod_svcs[idx]);
    uint32_t t_took = kern_time_ms() - t_start;
    if (rc != 0) {
        const char *msg = (m->get_summary && m->get_summary()[0]) ? m->get_summary() : "Module start failed";
        strncpy(g_mod_last_err[idx], msg, sizeof(g_mod_last_err[idx]) - 1);
        home_ui_set_banner(msg, kern_get_theme()->err);
        g_err_count++;
        if (m->release) m->release();
        if (kern_broker_audio_is_active()) kern_broker_audio_stop();
    if (kern_broker_audrec_is_active()) kern_broker_audrec_stop();
        kern_disp_set_game_owner(false);
        kern_disp_release();
        kern_input_flush();
        lantern_log_printf("KERN: module '%s' start failed rc=%d after %u ms (%s)\n", m->name, rc,
                           (unsigned)t_took, msg);
        home_ui_render();
        return rc;
    }

    lantern_log_printf("KERN: module '%s' started in %u ms\n", m->name, (unsigned)t_took);
    g_active_mod_idx = idx;
    return 0;
}

int kern_stop_active_module(void)
{
    if (g_active_mod_idx >= LANTERN_MOD_COUNT)
        return 0;
    const lantern_module_t *m = g_modules[g_active_mod_idx];
    if (m->request_stop) (void)m->request_stop();
    for (int step = 0; step < 4; step++) {
        mod_status_t st = m->get_status();
        if (st == MOD_IDLE || st == MOD_SETTLED || st == MOD_RECLAIMABLE ||
            st == MOD_RESULT_READY || st == MOD_FAILED) {
            break;
        }
        if (m->tick) (void)m->tick();
    }
    finish_active_module();
    return 0;
}

void kern_request_rec_exit(void)
{
    g_keep_for_rec = true;
    kern_request_shutdown();
}

static bool g_exit_markers;
/* Diagnostics: exit like Exit to Stock OS, then leave memory markers for the next start. */
void kern_request_marker_exit(void)
{
    g_exit_markers = true;
    kern_request_shutdown();
}

void kern_request_shutdown(void)   { g_shutdown_req = true; }
bool kern_shutdown_requested(void) { return g_shutdown_req; }

/* ---------- Status Page & USB RIG! Command Channel ---------- */
static void update_status_page(void)
{
    if (!g_status) return;
    g_status->heartbeat        = g_heartbeat;
    g_status->uptime_ms        = kern_time_ms();
    g_status->active_mod_id    = g_active_mod_idx;
    g_status->active_mod_state = (g_active_mod_idx < LANTERN_MOD_COUNT)
                               ? (uint32_t)g_modules[g_active_mod_idx]->get_status() : 0U;
    g_status->active_jobs      = kern_inst_active_job_count();
    g_status->total_jobs       = kern_inst_job_count();
    g_status->dataset_count    = kern_inst_dataset_count();
    g_status->log_len          = lantern_log_length();
    g_status->loaded_size      = g_loaded_bytes;
    g_status->param0           = (uint32_t)g_param0;
    g_status->kheap_used       = lantern_kheap_used();
    g_status->doom_arena_peak  = lantern_doom_arena_peak();
    g_status->gr1_hidden       = kern_broker_is_gr1_hidden() ? 1U : 0U;
    g_status->tsk4302_hooked   = kern_input_is_hooked() ? 1U : 0U;
    g_status->audio_active     = kern_broker_audio_is_active() ? 1U : 0U;
    g_status->anchor_audit_ok  = g_anchor_ok ? 1U : 0U;
    g_status->doom_launches     = g_doom_launches;
    g_status->wb_exports        = g_wb_exports;
    g_status->err_count         = g_err_count;
    g_status->recipe_runs       = kern_recipe_run_count();
    g_status->home_active_ms    = g_home_active_ms;
    g_status->home_idle_ms      = g_home_idle_ms;
    g_status->audio_cb_hits     = kern_broker_audio_cb_hits();
    g_status->runtime_degraded  = g_runtime_degraded ? 1U : 0U;

    lantern_dump_progress_t dp;
    kern_dump_get_progress(&dp);
    g_status->rt_export_version = 0x3144424cU;
    g_status->rt_export_bytes   = kern_rt_export_size();
    g_status->dump_active       = dp.active;
    g_status->dump_chunks       = dp.chunks;
    g_status->dump_bytes        = dp.bytes;
    g_status->dump_total        = dp.total;
    g_status->dump_errors       = dp.errors;
    g_status->dump_eta_ms       = dp.eta_ms;
}

void kern_status_refresh(void)
{
    g_heartbeat++;
    update_status_page();
}

bool kern_poll_dump_stop_cmd(void)
{
    if (!g_cmd || g_cmd->magic != LANTERN_CMD_MAGIC) return false;
    if (g_cmd->seq == g_cmd->ack_seq) return false;
    if (g_cmd->cmd == RIG_CMD_DUMP_STOP) {
        kern_dump_request_stop();
        return true;
    }
    if (g_cmd->cmd == RIG_CMD_QUIT) {
        kern_dump_request_stop();
        kern_request_shutdown();
        return true;
    }
    return false;
}

static void poll_usb_rig_cmd(void)
{
    if (!g_cmd || g_cmd->magic != LANTERN_CMD_MAGIC) return;
    uint32_t seq = g_cmd->seq;
    if (seq == g_cmd->ack_seq) return;

    uint32_t cmd = g_cmd->cmd, arg0 = g_cmd->arg0, arg1 = g_cmd->arg1;
    char out[1024];
    out[0] = '\0';
    int rc = 0;

    switch ((lantern_rig_cmd_t)cmd) {
        case RIG_CMD_MOD_LIST: {
            size_t p = 0;
            for (uint32_t i = 0; i < LANTERN_MOD_COUNT && p + 64 < sizeof(out); i++) {
                p += (size_t)snprintf(out + p, sizeof(out) - p, "%u:%s:cat=%u:st=%u:mask=0x%03x\n",
                                      (unsigned)i, g_modules[i]->name, (unsigned)g_modules[i]->category,
                                      (unsigned)g_modules[i]->get_status(), (unsigned)g_modules[i]->svc_mask);
            }
            break;
        }
        case RIG_CMD_MOD_LAUNCH:
            rc = kern_launch_module(arg0);
            snprintf(out, sizeof(out), "{\"cmd\":\"mod.launch\",\"id\":%u,\"rc\":%d}", (unsigned)arg0, rc);
            break;
        case RIG_CMD_MOD_STOP:
            rc = kern_stop_active_module();
            snprintf(out, sizeof(out), "{\"cmd\":\"mod.stop\",\"rc\":%d}", rc);
            break;
        case RIG_CMD_JOB_LIST: {
            uint32_t n = kern_inst_job_count();
            size_t p = (size_t)snprintf(out, sizeof(out), "jobs=%u active=%u\n",
                                        (unsigned)n, (unsigned)kern_inst_active_job_count());
            uint32_t start = (n > 8) ? (n - 8) : 0;
            for (uint32_t i = start; i < n && p + 80 < sizeof(out); i++) {
                lantern_job_t j;
                if (kern_inst_job_get(i, &j)) {
                    p += (size_t)snprintf(out + p, sizeof(out) - p, "#%u st=%u rc=%d %s\n",
                                          (unsigned)j.id, (unsigned)j.state, (int)j.result_code, j.detail);
                }
            }
            break;
        }
        case RIG_CMD_JOB_RESULT: {
            lantern_job_t j;
            if (kern_inst_job_find(arg0, &j)) {
                snprintf(out, sizeof(out), "#%u kind=%u st=%u rc=%d ds=%u bytes=%u %s",
                         (unsigned)j.id, (unsigned)j.kind, (unsigned)j.state,
                         (int)j.result_code, (unsigned)j.dataset_id, (unsigned)j.bytes_written, j.detail);
            } else {
                rc = -2;
                snprintf(out, sizeof(out), "job #%u not found", (unsigned)arg0);
            }
            break;
        }
        case RIG_CMD_KEY_EVENT:
            kern_input_inject((lantern_btn_t)arg0, arg1 != 0);
            snprintf(out, sizeof(out), "key btn=%u pressed=%u", (unsigned)arg0, (unsigned)arg1);
            break;
        case RIG_CMD_INJECT_EXPORT_FAIL:
            kern_broker_set_inject_export_fail(arg0 != 0);
            snprintf(out, sizeof(out), "inject_export_fail=%u", (unsigned)(arg0 != 0));
            break;
        case RIG_CMD_INJECT_MISSING_REG:
            kern_inst_set_inject_missing(arg0);
            snprintf(out, sizeof(out), "inject_missing_reg=%u", (unsigned)arg0);
            break;
        case RIG_CMD_RECIPE_RUN_SD:
            rc = kern_recipe_run_sd("\\DATA\\RECIPE.TXT", out, sizeof(out));
            break;
        case RIG_CMD_RECIPE_RUN_BUF: {
            char local_rcp[2048];
            uint32_t plen = g_cmd->payload_len;
            if (plen >= sizeof(local_rcp)) plen = sizeof(local_rcp) - 1;
            for (uint32_t i = 0; i < plen; i++) local_rcp[i] = g_cmd->payload[i];
            local_rcp[plen] = '\0';
            rc = kern_recipe_run_text(local_rcp, out, sizeof(out));
            break;
        }
        case RIG_CMD_FRAME_PROBE: {
            lantern_frame_probe_t fp;
            rc = kern_inst_frame_probe(&fp);
            if (g_status) g_status->last_frame_status = fp.status;
            snprintf(out, sizeof(out),
                     "{\"status\":%u,\"pwsa\":\"0x%lx\",\"width\":%u,\"height\":%u,\"stride\":%u,\"bytes\":%u,\"vd_us\":%u,\"crc32\":\"0x%08x\",\"detail\":\"%s\"}",
                     (unsigned)fp.status, (unsigned long)fp.pwsa_phys,
                     (unsigned)fp.width_px, (unsigned)fp.height_lines, (unsigned)fp.stride_bytes,
                     (unsigned)fp.bytes_copied, (unsigned)fp.vd_period_us, (unsigned)fp.crc32, fp.detail);
            if (rc == 1) rc = 0; /* UNAVAILABLE is valid passive observation */
            break;
        }
        case RIG_CMD_RECOVERY_AUDIT: {
            lantern_health_t h;
            kern_get_health(&h);
            snprintf(out, sizeof(out),
                     "{\"os\":\"%s\",\"fw\":\"%s\",\"anchor_ok\":%u,\"gr1_hidden\":%u,\"tsk4302\":%u,\"audio\":%u,\"datasets\":%u,\"uptime_ms\":%u}",
                     LANTERN_VERSION_STR, h.fw_id, (unsigned)h.anchor_ok, (unsigned)h.gr1_hidden,
                     (unsigned)h.tsk4302_hooked, (unsigned)h.audio_active,
                     (unsigned)h.dataset_count, (unsigned)h.uptime_ms);
            break;
        }
        case RIG_CMD_RT_EXPORT:
            if (!g_anchor_ok || g_active_mod_idx < LANTERN_MOD_COUNT || kern_inst_active_job_count() ||
                kern_movie_active() || kern_runtime_is_degraded() || !kern_os_is_visible()) {
                rc = -16;
                snprintf(out,sizeof(out),"Return to Lightbulb Home and stop recording first.");
            } else {
                rc = kern_rt_export(arg0,arg1,out,sizeof(out));
            }
            break;
        case RIG_CMD_DUMP_STOP:
            kern_dump_request_stop();
            snprintf(out, sizeof(out), "{\"dump_stop_requested\":true}");
            break;
        case RIG_CMD_QUIT:
            g_settings.keep_boot_hook = 0U;
            if (arg0 == 1U) kern_request_rec_exit();
            else kern_request_shutdown();
            snprintf(out, sizeof(out), "{\"shutdown\":true,\"keep_hook\":0}");
            break;
        default:
            rc = -22;
            snprintf(out, sizeof(out), "{\"error\":\"unknown cmd\",\"cmd\":%u}", (unsigned)cmd);
            break;
    }

    size_t olen = strlen(out);
    if (olen >= sizeof(g_cmd->result_buf)) olen = sizeof(g_cmd->result_buf) - 1;
    for (size_t i = 0; i < olen; i++) g_cmd->result_buf[i] = out[i];
    g_cmd->result_buf[olen] = '\0';
    g_cmd->result_len = (uint32_t)olen;
    g_cmd->result_rc  = rc;
    if (g_status) {
        g_status->last_cmd_seq = seq;
        g_status->last_cmd_rc  = rc;
    }
    g_cmd->ack_seq = seq;
}

/* ---------- Single Cooperative Shell/Kernel Step ---------- */
/* Each boot rotates through ten log slots. Camera DFS write-open leaves
 * old tails intact and its emulated append replays up to 64 KiB from the
 * previous session. Write a snapshot of this boot instead. The first
 * flush blanks the largest legacy slot (64 KiB plus an 8 KiB append). */
#define LOG_FLUSH_TICKS     (3ULL * S5II_CNTVCT_HZ)
static char g_logf_path[24];
static char g_logf_buf[74U*1024U] __attribute__((aligned(64)));

/* Log save mark (lantern_mem.h): magic, bytes of the log ring on the card,
 * session number, visible. A crash leaves it next to the log ring, and both
 * survive a power-switch restart. */
#define LOGMARK_MAGIC 0x4B4D474CU   /* "LGMK" */
enum { LM_MAGIC, LM_SAVED, LM_SEQ, LM_VISIBLE };
#ifndef LANTERN_HOST_TEST
#define LOGMARK ((volatile uint32_t *)LANTERN_LOGMARK_UNCACHED)
#else
static uint32_t g_host_logmark[LANTERN_LOGMARK_SIZE / 4U];
static char g_host_lastlog[LANTERN_LOG_SIZE];
static lantern_status_page_t g_host_last_status;
#define LOGMARK ((volatile uint32_t *)g_host_logmark)
#endif
static void logmark_visible(bool visible) { LOGMARK[LM_VISIBLE] = visible ? 1U : 0U; }
static char g_lost_buf[LANTERN_LOG_SIZE + 192U];
static uint32_t g_lost_len, g_lost_seq, g_lost_up, g_lost_mod, g_lost_vis;
static bool g_lost_valid;

void kern_lastlog_capture(void)
{
#ifndef LANTERN_HOST_TEST
    const volatile uint8_t *b = (const volatile uint8_t *)LANTERN_LOG_UNCACHED;
    const volatile lantern_status_page_t *st =
        (const volatile lantern_status_page_t *)LANTERN_STATUS_UNCACHED;
#else
    const volatile uint8_t *b = (const volatile uint8_t *)g_host_lastlog;
    const volatile lantern_status_page_t *st = &g_host_last_status;
#endif
    volatile uint32_t *mk = LOGMARK;
    g_lost_valid = false;
    g_lost_len = 0;
    if (mk[LM_MAGIC] == LOGMARK_MAGIC && st->magic == LANTERN_STATUS_MAGIC_RUN) {
        uint32_t len = 0;
        while (len < LANTERN_LOG_SIZE && b[len]) len++;
        uint32_t saved = mk[LM_SAVED];
        g_lost_valid = true;
        g_lost_seq = mk[LM_SEQ];
        g_lost_vis = mk[LM_VISIBLE];
        g_lost_up  = st->uptime_ms;
        g_lost_mod = st->active_mod_id;
        if (len < LANTERN_LOG_SIZE && saved < len) {
            g_lost_len = len - saved;
            for (uint32_t i = 0; i < g_lost_len; i++) g_lost_buf[i] = (char)b[saved + i];
        }
    }
    mk[LM_MAGIC] = 0;
}

#ifdef LANTERN_HOST_TEST
/* Host test: lay out what a crashed session leaves behind. */
void kern_lastlog_host_set(const char *log, uint32_t saved, uint32_t up_ms, bool visible)
{
    memset(g_host_lastlog, 0, sizeof(g_host_lastlog));
    memcpy(g_host_lastlog, log, strlen(log));
    g_host_last_status.magic = LANTERN_STATUS_MAGIC_RUN;
    g_host_last_status.uptime_ms = up_ms;
    g_host_last_status.active_mod_id = 0xFFFFFFFFU;
    g_host_logmark[LM_MAGIC] = LOGMARK_MAGIC;
    g_host_logmark[LM_SAVED] = saved;
    g_host_logmark[LM_SEQ] = 6;
    g_host_logmark[LM_VISIBLE] = visible ? 1U : 0U;
}
#endif

void kern_lastlog_report(void)
{
    if (!g_lost_valid) return;
    g_lost_valid = false;
    char mod[16];
    if (g_lost_mod == 0xFFFFFFFFU) snprintf(mod, sizeof(mod), "Home");
    else snprintf(mod, sizeof(mod), "module[%u]", (unsigned)g_lost_mod);
    lantern_log_printf("LOG: session log %u ended without Exit at %u.%03u s, %s, %s\n",
                       (unsigned)g_lost_seq, (unsigned)(g_lost_up / 1000U),
                       (unsigned)(g_lost_up % 1000U), g_lost_vis ? "visible" : "hidden", mod);
    if (!g_lost_len) return;
    char head[192];
    int h = snprintf(head, sizeof(head),
                     "=== end of session log %u that never reached the card (%u B, last status %u.%03u s) ===\n",
                     (unsigned)g_lost_seq, (unsigned)g_lost_len,
                     (unsigned)(g_lost_up / 1000U), (unsigned)(g_lost_up % 1000U));
    if (h < 0) return;
    if ((size_t)h >= sizeof(head)) h = (int)sizeof(head) - 1;
    memmove(g_lost_buf + h, g_lost_buf, g_lost_len);
    memcpy(g_lost_buf, head, (size_t)h);
    int rc = kern_broker_file_write("\\DATA\\LBLAST.TXT", g_lost_buf, (size_t)h + g_lost_len, NULL, 0);
    lantern_log_printf("LOG: %u B of it never reached the card; saved to \\DATA\\LBLAST.TXT rc=%d\n",
                       (unsigned)g_lost_len, rc);
}
static uint64_t g_logf_done, g_logf_last_t;
static size_t g_logf_header, g_logf_previous;
static uint8_t g_logf_errors;

void kern_log_open_sd(void)
{
    char seq_txt[8] = { 0 };
    size_t got = 0;
    uint32_t seq = 0;
    if (kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1U, &got) == 0 && got > 0U) {
        seq_txt[got] = '\0';
        seq = (parse_u32_simple(seq_txt) + 1U) % 10U;
    }
    snprintf(seq_txt, sizeof(seq_txt), "%u\n", (unsigned)seq);
    (void)kern_broker_file_write("\\DATA\\LBLOG.SEQ", seq_txt, strlen(seq_txt), NULL, 0);

    snprintf(g_logf_path, sizeof(g_logf_path), "\\DATA\\LBLOG%u.TXT", (unsigned)seq);
    int n = snprintf(g_logf_buf, sizeof(g_logf_buf), "=== %s session log %u ===\n",
                     LANTERN_VERSION_STR, (unsigned)seq);
    g_logf_header = (size_t)n;
    g_logf_previous = sizeof(g_logf_buf);
    g_logf_done   = 0;
    g_logf_errors = 0;
    LOGMARK[LM_SAVED]   = 0;
    LOGMARK[LM_SEQ]     = seq;
    LOGMARK[LM_VISIBLE] = g_os_visible ? 1U : 0U;
    LOGMARK[LM_MAGIC]   = LOGMARK_MAGIC;
    lantern_log_attach_mark(&LOGMARK[LM_SAVED]);
    lantern_log_printf("LOG: this session is saved to %s\n", g_logf_path);
    kern_log_flush_sd(true);
}

void kern_log_flush_sd(bool force)
{
    if (!g_logf_path[0]) return;
    if (kern_usb_dfs_busy()) return;
    uint64_t now = lantern_cntvct();
    if (!force && now - g_logf_last_t < LOG_FLUSH_TICKS) return;
    /* Don't stall TSK4302 with a 74 KiB SD log write while the user is actively
     * navigating menus; flush as soon as input has been quiet for 1.5 s. */
    if (!force && g_os_visible) {
        uint32_t lp = kern_input_last_press_ms();
        if (lp != 0U && (kern_time_ms() - lp) < 1500U) return;
    }
    g_logf_last_t = now;
    if (lantern_log_total() == g_logf_done) return;
    uint64_t skipped = 0;
    size_t n = lantern_log_copy_since(0, g_logf_buf + g_logf_header,
                                      sizeof(g_logf_buf) - g_logf_header, &skipped);
    if (!n) return;
    size_t used = g_logf_header + n;
    size_t send = used > g_logf_previous ? used : g_logf_previous;
    if (send > used) memset(g_logf_buf + used, '\n', send - used);
    /* Use the fd API so a successful flush does not itself generate a
     * new log message. Close before returning to the UI or stock camera. */
    int fd = kern_broker_file_open(g_logf_path, LANTERN_FMODE_WRITE, NULL, 0);
    size_t wrote = 0;
    int rc = fd > 0 ? kern_broker_file_write_fd(fd, g_logf_buf, send, &wrote) : -5;
    if (!rc && wrote == send) rc = kern_broker_file_sync(fd);
    if (fd > 0 && kern_broker_file_close(fd)) rc = -5;
    if (rc || wrote != send) {
        if (++g_logf_errors >= 3U) g_logf_path[0] = '\0';
        return;
    }
    g_logf_errors = 0;
    g_logf_previous = used;
    g_logf_done = skipped + n;
    /* The first n bytes of the ring are on the card. */
    LOGMARK[LM_SAVED] = (uint32_t)n;
}

/* The private graphics plane can stay up after both LCD video layers
 * disappear. Only follow an observed live -> dark transition. Ignore
 * graphics-only startup, mode switches, test variants and active input.
 * The recorder runs synchronously outside this shell loop. */
static bool lcd_video_gone(void)
{
    if (!g_os_visible || !kern_input_is_hooked() || !kern_disp_plane_active() ||
        kern_disp_plane_variant(-1) != 0 || kern_movie_active() ||
        kern_capture_trace_active() || kern_disp_is_game_owner()) {
        g_lcd_had_video = g_lcd_dark = false;
        return false;
    }
    uint32_t mask = lantern_mmio_read32(S5II_DISP_REQ_MASKS_VA);
    if (mask & 3U) {
        g_lcd_had_video = true;
        g_lcd_dark = false;
        return false;
    }
    if (!g_lcd_had_video || kern_input_held_mask()) {
        g_lcd_dark = false;
        return false;
    }
    uint32_t now = kern_time_ms();
    if (!g_lcd_dark) {
        g_lcd_dark_since = now;
        g_lcd_dark = true;
        return false;
    }
    if (now - g_lcd_dark_since < 3000U) return false;
    lantern_log_printf("DISP: LCD video off for 3 s (mask=0x%x), releasing menu\n", mask);
    return true;
}

bool kern_step_once(void)
{
    g_heartbeat++;
    kern_sensor_trace_tick();
    kern_rcm_trace_tick();
    if (!g_os_visible) kern_ringwatch_tick();
    kern_memsurvey_tick();
    /* After stock REC, leave DFS to the camera until the next UI return.
     * A second press does not prove that the file has finished closing. */
    if (g_os_visible || (!(g_settings.background_diag & LBG_DEFER_LOG) &&
                         !kern_capture_trace_active() &&
                         g_rec_edges_at_hide == kern_input_camera_rec_count() &&
                         g_shutter_edges_at_hide == kern_input_camera_shutter_count()))
        kern_log_flush_sd(false);
    kern_input_poll_hw();
    poll_usb_rig_cmd();
    {
        /* Battery level search: the camera's power value block once a minute. */
        static uint32_t power_log_ms;
        uint32_t now = kern_time_ms();
        if (g_os_visible && (power_log_ms == 0U || now - power_log_ms >= 60000U)) {
            power_log_ms = now ? now : 1U;
            kern_inst_log_power_block("minute");
        }
    }

    if (g_warm_upgrade_pending && !g_shutdown_req) {
        /* Do not replace the loader while it is still our caller. Wait
         * through a second of shell activity AFTER it reports completion.
         * Older stubs publish 1 on return instead of 7. */
        uint32_t status = lantern_mmio_read32(S5II_WARM_STATUS_VA);
        if (status == S5II_WARM_WAIT_SHELL || status == S5II_WARM_HEALTHY) {
            uint32_t now = kern_time_ms();
            if (!g_warm_return_ms) g_warm_return_ms = now;
            else if (now - g_warm_return_ms >= 1000U) {
                g_warm_upgrade_pending = false;
                warm_mark_healthy();
                kern_warm_boot_set(g_settings.keep_boot_hook != 0U);
            }
        }
    }

    if (g_duration_ms > 0 && kern_time_ms() >= g_duration_ms) {
        lantern_log_printf("KERN: duration timer reached (%u ms), shutting down\n",
                           (unsigned)g_duration_ms);
        g_shutdown_req = true;
    }

    if (g_shutdown_req) {
        if (g_active_mod_idx < LANTERN_MOD_COUNT)
            kern_stop_active_module();
        update_status_page();
        return false;
    }

    /* v0.5: Reliable customizable OS Toggle (Show/Hide <-> Camera Passthrough) */
    if (kern_input_take_toggle()) {
        uint32_t start = kern_time_ms();
        kern_os_set_visible(!g_os_visible);
        lantern_log_printf("INPUT: toggle -> %s in %u ms, hook=%u plane=%u\n",
                           g_os_visible ? "UI" : "camera", (unsigned)(kern_time_ms() - start),
                           (unsigned)kern_input_is_hooked(), (unsigned)kern_disp_plane_active());
    }

    if (kern_movie_active()) kern_movie_tick();
    if (lcd_video_gone()) kern_os_set_visible(false);

    /* v0.6: Keep active volatile ISP MMIO overrides enforced if pq_drv refreshes */
    if ((g_heartbeat & 0x03U) == 0U && kern_active_patch_count() > 0U) {
        kern_isp_patches_tick();
    }
    /* Every pass: the camera starts live view with the new quality soon after it is selected. */
    if (!kern_movie_active()) kern_modes_follow_tick();
    kern_fwerr_tick();

    if (!g_os_visible) {
        /* Fallback when no LCD commits have arrived. */
        if (!kern_capture_trace_active() && !(g_settings.background_diag & LBG_NO_DOT)) kern_disp_ready_dot();
        update_status_page();
        return !g_shutdown_req;
    }

    bool is_game_running = false;
    if (g_active_mod_idx < LANTERN_MOD_COUNT) {
        const lantern_module_t *m = g_modules[g_active_mod_idx];
        is_game_running = (m->category == LANTERN_MOD_CAT_GAME);
        if (kern_input_home_chord_triggered()) {
            kern_input_clear_home_chord();
            lantern_log_printf("KERN: Home chord triggered while in '%s'\n", m->name);
            kern_stop_active_module();
            is_game_running = false;
        } else {
            bool keep = m->tick ? m->tick() : false;
            mod_status_t st = m->get_status();
            if (!keep || st == MOD_IDLE || st == MOD_RESULT_READY || st == MOD_FAILED) {
                finish_active_module();
                is_game_running = false;
            }
        }
    } else {
        if (kern_input_home_chord_triggered())
            kern_input_clear_home_chord();
        uint32_t now_ms = kern_time_ms();
        uint32_t dt_ms  = (now_ms >= g_last_step_ms) ? (now_ms - g_last_step_ms) : 0U;
        if (dt_ms > 500U) dt_ms = 500U;
        g_last_step_ms = now_ms;
        kern_home_record_budget(dt_ms, home_ui_is_idle());
        home_ui_tick();
    }

    if (g_shutdown_req) return false;
    /* Keep stock GR1/GR2 overlays (AF boxes, peaking, camera OSD) hidden every tick (<0.2 us) */
    if (g_settings.hide_gr1) {
        kern_broker_disp_keep_gr1_hidden();
    }

    /* Zero-tear 6-point sentinel anti-clear check: restores ONLY a Port-2 buffer
     * that the stock ~2 Hz clearer or HUD overdrew! Skipped during Doom. */
    if (!is_game_running && !kern_disp_is_game_owner()) {
        kern_disp_anti_clear_tick();
    }
    /* Stable display: post a frame a commit had to leave, or repaint GR0 when the plane lets go */
    kern_disp_plane_tick(kern_disp_get_backbuf());

    update_status_page();
    return !g_shutdown_req;
}

/* ---------- Boot Safety Audit & Init ---------- */
static void boot_anchor_audit(void)
{
#ifndef LANTERN_HOST_TEST
    uint32_t w_op66  = *(volatile uint32_t *)S5II_OP66_HANDLER_VA;
    uint32_t w_sitea = *(volatile uint32_t *)S5II_TSK4302_IN_VA;
    uint32_t w_siteb = *(volatile uint32_t *)S5II_TSK4302_SITE_B_VA;
    g_anchor_ok = (w_op66 == S5II_OP66_HANDLER_STOCK &&
                   w_sitea == S5II_TSK4302_IN_STOCK &&
                   w_siteb == S5II_TSK4302_SITE_B_STOCK);
    lantern_log_printf("AUDIT: op66=0x%08x siteA=0x%08x siteB=0x%08x -> %s\n",
                       (unsigned)w_op66, (unsigned)w_sitea, (unsigned)w_siteb,
                       g_anchor_ok ? "PASS" : "WARN");
#else
    g_anchor_ok = true;
#endif
}

void lantern_kernel_boot_common(uint64_t loaded_bytes, uint64_t param0)
{
    g_loaded_bytes    = (uint32_t)loaded_bytes;
    g_param0          = param0;
    g_bg_mode         = (param0 & LANTERN_PARAM_BG_MODE) != 0;
    g_active_mod_idx  = 0xFFFFFFFFU;
    g_keep_for_rec    = false;
    g_exit_markers    = false;
    g_shutdown_req    = false;
    g_shell_done      = false;
    g_heartbeat       = 0;
    g_doom_launches    = 0;
    g_wb_exports       = 0;
    g_err_count        = 0;
    g_last_refresh_ms  = 0;
    g_view_generation  = 1;
    g_runtime_degraded = false;
    g_home_active_ms   = 0;
    g_home_idle_ms     = 0;
    g_last_step_ms     = 0;

    /* Initialize default settings from boot param0 */
    g_os_visible    = true;
    g_lcd_had_video = g_lcd_dark = false;
    g_plane_resume  = false;
    g_first_return  = true;
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.audio_enabled     = (param0 & LANTERN_PARAM_AUDIO_ENABLE) ? 1U : 0U;
    g_settings.speaker_vol       = 6U;
    g_settings.hide_gr1          = (param0 & LANTERN_PARAM_HIDE_GR1) ? 1U : 0U;
    g_settings.ui_large_font     = 1U;
    g_settings.theme_id          = LTHEME_SLATE_MONO; /* Clean Leica/ARRI Monochrome default! */
    g_settings.show_experimental = 0U;                /* Experimental patches hidden until unlocked in Settings */
    g_settings.doom_warp_e1m1    = (param0 & LANTERN_PARAM_DOOM_WARP) ? 1U : 0U;
    g_settings.doom_keymap       = 0U;
    g_settings.home_chord_mode   = LCHORD_BOTH;
    g_settings.wad_keep_cached   = 1U; /* Fast relaunch by default */
#ifndef LANTERN_HOST_TEST
    g_settings.stable_display    = 1U; /* plane 0x15 stable display: zero GR0/live-view flicker on LCD */
#else
    g_settings.stable_display    = 0U;
#endif
    g_settings.auto_shutdown_min = 0U;
    g_settings.bg_mode           = LBG_SOLID_BLACK;   /* 0x01 100% opaque black default! */
    g_settings.accent_override   = LACCENT_DEFAULT;
    g_settings.toggle_hotkey     = LTOGGLE_AFON_HOLD; /* Hold AF-ON 0.5s (dedicated thumb button!) */
    g_settings.tdnr_preset       = LTDNR_STOCK;
    g_settings.tdnr_all_floor    = 1U;                /* Patch NR 0..7 floor slots */
    g_settings.tdnr_keep_on_exit = 0U;                /* Restore stock on full exit */
#ifndef LANTERN_HOST_TEST
    g_settings.keep_boot_hook    = 1U;                /* Level 1 RAM-only warm-resume auto-start */
#else
    g_settings.keep_boot_hook    = 0U;
#endif
    g_settings.show_isp_bar      = 1U;
    g_settings.raw_codec         = 0x80U | S5RV_CODEC_S5R2_LL12; /* 12-bit lossless, AUTO: HQ when behind */
    g_settings.raw_crop          = S5RV_CROP_FULL;               /* FULL 3:2 Open Gate */
    g_settings.raw_tap           = S5RV_TAP_SRO0_BIN;            /* Binned SRO0 default; 1x1 SEN optional */
    g_settings.raw_mode          = S5RV_REC_STREAM;
    g_settings.raw_audio         = 1U;
    g_settings.raw_split         = 0U;               /* one file per take (exFAT) */
    g_settings.raw_hud           = LRAW_HUD_DEFAULT;
    g_settings.raw_rec_frame_crop = 0U;              /* Full 3:2 screen outline by default */
    g_settings.raw_iso_model     = s5r2_iso_model_of(640U); /* used when the camera's ISO is unreadable */
    g_settings.raw_iso_camera    = 1U;                      /* follow the camera's ISO */
    g_settings.rec_bank          = 0U;
    g_settings.rec_mask          = 0x00000800U;             /* until learned in Settings */
    rebuild_active_theme();

    uint32_t dur_sec = (uint32_t)(param0 & LANTERN_PARAM_DUR_MASK);
    if (dur_sec > 3600U) dur_sec = 3600U;
    g_duration_ms = dur_sec * 1000U;

    kern_ringwatch_boot_capture();   /* before any pool is initialised */
    kern_lastlog_capture();          /* before the log ring is reset */
    kern_fwerr_boot_capture();
#ifndef LANTERN_HOST_TEST
    lantern_libc_init(LANTERN_KHEAP_BASE, LANTERN_KHEAP_SIZE,
                      LANTERN_DOOM_ARENA_BASE, LANTERN_DOOM_ARENA_SIZE,
                      LANTERN_LOG_UNCACHED, LANTERN_LOG_SIZE);
    g_status = (lantern_status_page_t *)LANTERN_STATUS_UNCACHED;
    g_cmd    = (lantern_cmd_page_t *)LANTERN_CMD_UNCACHED;
    kern_disp_init((uint8_t *)LANTERN_DISP_BACKBUF_BASE);
    kern_inst_init((void *)LANTERN_DATASET_BASE, LANTERN_DATASET_SIZE,
                   (void *)LANTERN_EXPORT_BASE, LANTERN_EXPORT_SIZE,
                   (void *)LANTERN_FRAME_POOL_BASE, LANTERN_FRAME_POOL_SIZE);
    kern_raw_rec_init((void *)LANTERN_FRAME_POOL_BASE, LANTERN_FRAME_POOL_SIZE,
                      (void *)LANTERN_EXPORT_BASE, LANTERN_EXPORT_SIZE);
#else
    lantern_libc_init(0, LANTERN_KHEAP_SIZE, 0, LANTERN_DOOM_ARENA_SIZE, 0, LANTERN_LOG_SIZE);
    g_status = &g_host_status;
    g_cmd    = &g_host_cmd;
    kern_disp_init(g_host_backbuf);
    kern_inst_init(g_host_dataset_mem, sizeof(g_host_dataset_mem),
                   g_host_export_mem, sizeof(g_host_export_mem),
                   g_host_frame_pool, sizeof(g_host_frame_pool));
    kern_raw_rec_init(g_host_frame_pool, sizeof(g_host_frame_pool),
                      g_host_export_mem, sizeof(g_host_export_mem));
#endif

    memset(g_status, 0, sizeof(*g_status));
    g_status->magic = LANTERN_STATUS_MAGIC_RUN;
    if (g_cmd->magic != LANTERN_CMD_MAGIC) {
        memset(g_cmd, 0, sizeof(*g_cmd));
        g_cmd->magic = LANTERN_CMD_MAGIC;
    }
    /* A previous host session can leave an unacknowledged QUIT/command in the
     * retained CMD page.  Never execute stale host commands on a new boot. */
    g_cmd->magic       = LANTERN_CMD_MAGIC;
    g_cmd->seq         = 0;
    g_cmd->ack_seq     = 0;
    g_cmd->cmd         = 0;
    g_cmd->payload_len = 0;
    g_cmd->result_len  = 0;
    g_cmd->result_rc   = 0;

    g_boot_ticks = lantern_cntvct();
    lantern_log_printf("=== %s (%s) boot loaded=%u param0=0x%x bg=%d ===\n",
                       LANTERN_VERSION_STR, LANTERN_FW_ID_STR,
                       (unsigned)loaded_bytes, (unsigned)param0, g_bg_mode ? 1 : 0);

    boot_anchor_audit();
    (void)kern_movie_heal_hooks();
    (void)kern_vote_probe_heal();
    kern_textmap_heal();
    lantern_doom_sections_capture_init();

    for (uint32_t i = 0; i < LANTERN_MOD_COUNT; i++) {
        build_module_svc_table(&g_mod_svcs[i], g_modules[i]->svc_mask, LANTERN_SVC_ALL_KNOWN);
        g_mod_last_err[i][0] = '\0';
    }

    bool start_hidden = (param0 & LANTERN_PARAM_START_HIDDEN) != 0UL;
    /* Loading BULBCFG may change keep_boot_hook inside the warm callback. */
    g_warm_upgrade_pending = start_hidden;
    g_warm_return_ms = 0U;
    kern_patches_init();
    kern_broker_init(g_bg_mode, g_settings.audio_enabled != 0);
    kern_broker_set_speaker_vol(g_settings.speaker_vol);
    if (!start_hidden && g_settings.hide_gr1)
        (void)kern_broker_disp_hide_gr1();

    kern_input_init(param0);
    kern_input_set_chord_mode(g_settings.home_chord_mode);
    kern_input_set_toggle_mode(g_settings.toggle_hotkey);
    if (kern_input_set_rec_button(g_settings.rec_bank, g_settings.rec_mask) != 0) {
        g_settings.rec_bank = 0U;
        g_settings.rec_mask = 0x00000800U;
        (void)kern_input_set_rec_button(0U, 0x00000800U);
    }
    if (!start_hidden) {
        /* Show what is happening while the card is read and saved patches are applied. */
        const lantern_theme_t *th = kern_get_theme();
        kern_disp_clear(th->bg);
        kern_disp_draw_text_ex(16, 12, LANTERN_VERSION_STR, th->fg, LCOL_TRANSP, 2, 2);
        kern_disp_draw_text_ex(28, 210, "Loading settings & patches...", th->fg, LCOL_TRANSP, 2, 2);
        kern_disp_commit();
    }
    /* Auto-load saved user config from \DATA\BULBCFG.TXT if present on SD card */
    uint32_t boot_problems0 = kern_patches_problem_count();
    (void)kern_settings_load_sd();
    kern_log_open_sd();
    kern_lastlog_report();
    kern_fwerr_report();
    kern_ringwatch_boot();
    kern_memsurvey_boot();
    if (start_hidden) {
        g_warm_armed = true;
        lantern_log_printf("WARM: resumed via stage-1 warm auto-start\n");
    } else if (g_settings.keep_boot_hook) {
        kern_warm_boot_set(true);
    }
    home_ui_init();
    if (kern_patches_problem_count() != boot_problems0) {
        char note[96];
        snprintf(note, sizeof(note), "Saved patch failed: %s", kern_patches_last_note());
        home_ui_set_banner(note, kern_get_theme()->err);
    }
    if (start_hidden) {
        kern_os_set_visible(false);
    } else {
#ifndef LANTERN_HOST_TEST
        if (g_settings.stable_display && !kern_disp_plane_active()) {
            kern_disp_stage_frame(true);
            home_ui_render();
            kern_disp_stage_frame(false);
            if (kern_disp_plane_set(true) != 0) {
                g_settings.stable_display = 0U;
                kern_disp_repaint_port2_all();
            }
        } else
#endif
        {
            home_ui_render();
        }
    }

    if (param0 & LANTERN_PARAM_AUTORECIPE) {
        char rsum[256];
        (void)kern_recipe_run_sd("\\DATA\\RECIPE.TXT", rsum, sizeof(rsum));
    } else if (param0 & LANTERN_PARAM_AUTOLAUNCH_WB) {
        (void)kern_launch_module(0);
    } else if (param0 & LANTERN_PARAM_AUTOLAUNCH_DM) {
        (void)kern_launch_module(2);
    } else if (!start_hidden && g_settings.startup_view == LSTART_RAW) {
        (void)kern_launch_module(5);
    } else if (!start_hidden && g_settings.startup_view == LSTART_HIDDEN) {
        kern_os_set_visible(false);
    }

    update_status_page();
}

void lantern_kernel_teardown_common(bool is_bg_task)
{
    lantern_log_printf("KERN: ordered teardown starting, SSD mounted=%u host=%u\n",
                       (unsigned)kern_ssd_rtos_mounted(), (unsigned)kern_xhci_is_up());
    kern_log_flush_sd(true);
    kern_disp_ready_stop();
    if (g_active_mod_idx < LANTERN_MOD_COUNT)
        kern_stop_active_module();
    kern_inst_cancel_pending_jobs();
    if (kern_badge_on()) (void)kern_badge_set(false);
    kern_ssd_shutdown();
    lantern_log_printf("EXIT: storage released, restoring camera settings\n");
    kern_log_flush_sd(true);
    kern_broker_file_close_all();
    if (!g_keep_for_rec && !g_settings.tdnr_keep_on_exit) {
        kern_isp_restore_all_stock();
    }
    /* Nobody follows the quality after the exit: put back the settings of the modes that stay on. */
    (void)kern_modes_set_follow(false);
    kern_fwerr_shutdown();
    kern_broker_audio_stop();
    kern_broker_audrec_stop();
    lantern_log_printf("EXIT: settings and audio released, restoring display\n");
    kern_log_flush_sd(true);
    /* Match the normal hand-back order. Finish display work while
     * inputs are still suppressed, then let the stock UI redraw. */
    kern_disp_clear(LCOL_TRANSP);
    kern_disp_plane_shutdown();
    kern_disp_own_shutdown();
    kern_disp_clear_port2_transparent();
    (void)kern_broker_disp_restore_gr1();
    lantern_wad_window_reclaim();
    lantern_doom_arena_reset();
    /* Nothing of ours may be written back into the ring once the camera owns it again.
     * Before the input hook goes: after that, log lines no longer reach the card. */
    kern_ring_release_cache();
    if (g_exit_markers) kern_ringwatch_arm_exit();
    lantern_log_printf("EXIT: display released, restoring input\n");
    kern_log_flush_sd(true);
    kern_input_shutdown(is_bg_task);

    /* Explicit Exit to Stock OS always disarms the stage-1 warm auto-start hook.
     * Normal power-switch OFF -> ON bypasses this exit path so the armed hook stays active. */
    kern_warm_boot_set(false);

    if (g_status) {
        g_status->exit_code = 0;
        g_status->magic     = LANTERN_STATUS_MAGIC_EXIT;
        update_status_page();
    }
    lantern_log_printf("KERN: clean shutdown complete (uptime=%u ms)\n",
                       (unsigned)kern_time_ms());
    kern_log_flush_sd(true);
}

#ifndef LANTERN_HOST_TEST
static void lantern_shell_task_entry(int32_t stacd, void *exinf)
{
    (void)stacd;
    (void)exinf;
    while (kern_step_once()) {
        /* Keep 2 ms anti-clear cadence whenever OS is visible (~40 us batched
         * sentinel = 2% bus load); 25 ms when hidden in Camera Passthrough. */
        bool in_game = (g_active_mod_idx < LANTERN_MOD_COUNT &&
                        g_modules[g_active_mod_idx]->category == LANTERN_MOD_CAT_GAME);
        uint32_t sleep_ms = kern_movie_active() ? 2U : (!g_os_visible) ? kern_rcm_trace_delay_ms() : (in_game ? 1U : 2U);
        kern_sleep_ms(sleep_ms);
    }
    if (g_bg_mode) {
        lantern_kernel_teardown_common(true);
    }
    __atomic_store_n(&g_shell_done, true, __ATOMIC_RELEASE);
    tk_exd_tsk_fn exd = (tk_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    exd();
    while (1) {}
}

uint32_t lantern_main(uint64_t loaded_bytes, uint64_t param0)
{
    lantern_status_page_t *st = (lantern_status_page_t *)LANTERN_STATUS_UNCACHED;
    /* Final warm-only check, including an upgrade from an older retained
     * loader. Intentional Studio starts use the service cable normally. */
    if ((param0 & LANTERN_PARAM_START_HIDDEN) &&
        (lantern_mmio_read32(S5II_USB_LINK_A_VA) ||
         *(volatile uint8_t *)S5II_USB_LINK_MASK_VA))
        return 0xE003U;
    /* Only treat as already-running if TSK4302 is STILL hooked (normal power-switch
     * preserves DRAM st->magic via self-refresh while resetting TSK4302 to stock!). */
    if ((param0 & LANTERN_PARAM_BG_MODE) &&
        st->magic == LANTERN_STATUS_MAGIC_RUN &&
        *(volatile uint32_t *)S5II_TSK4302_IN_VA != S5II_TSK4302_IN_STOCK) {
        return 0xE002U;
    }

    lantern_kernel_boot_common(loaded_bytes, param0);

    lantern_T_CTSK ctsk;
    memset(&ctsk, 0, sizeof(ctsk));
    ctsk.exinf   = (void *)param0;
    ctsk.tskatr  = 0x00000043U;
    ctsk.task    = lantern_shell_task_entry;
    ctsk.itskpri = 120;
    ctsk.stksz   = 0;
    ctsk.sstksz  = 0x00020000;
    memcpy(ctsk.dsname, "LBGOS\0\0\0", 8);

    tk_cre_tsk_fn cre = (tk_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
    tk_sta_tsk_fn sta = (tk_sta_tsk_fn)S5II_TK_STA_TSK_VA;
    int32_t tid = cre(&ctsk);
    if (tid <= 0) {
        lantern_kernel_teardown_common(false);
        st->magic     = LANTERN_STATUS_MAGIC_ERR;
        st->exit_code = (uint32_t)tid;
        return (uint32_t)tid;
    }

    st->shell_tskid = (uint32_t)tid;
    kern_broker_set_osal_loop_active(true);
    __asm__ volatile("dsb sy" ::: "memory");

    int32_t rc = sta(tid, 0);
    if (rc != 0) {
        kern_broker_set_osal_loop_active(false);
        lantern_kernel_teardown_common(false);
        st->magic     = LANTERN_STATUS_MAGIC_ERR;
        st->exit_code = (uint32_t)rc;
        return (uint32_t)rc;
    }

    if (g_bg_mode) {
        return (uint32_t)tid;
    }

    osal_dly_fn dly = (osal_dly_fn)S5II_OSAL_DLY_TSK_VA;
    while (!__atomic_load_n(&g_shell_done, __ATOMIC_ACQUIRE)) {
        kern_broker_osal_poll_once();
        dly(4U);
    }

    kern_broker_set_osal_loop_active(false);
    lantern_kernel_teardown_common(false);
    return 0U;
}
#endif
