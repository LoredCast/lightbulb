/*
 * Lumix Lightbulb OS v0.2 — Module 3: Freedoom (modules/mod_doom.c)
 *
 * v0.2 improvements:
 *   - Multi-path WAD discovery: tries \GAMES\FREEDOOM.WAD, \GAMES\FREEDOOM.TXT,
 *     \GAMES\FREEDO~1.WAD, \FREEDOOM.WAD, \FREEDOOM.TXT, \FREEDO~1.WAD.
 *   - Live on-screen WAD loading progress bar (no silent blank wait!).
 *   - Smart WAD RAM cache: when Settings -> WAD Cache = KEEP IN RAM (default),
 *     validates existing IWAD in LANTERN_WAD_BASE for <0.5s instant relaunch!
 *   - Respects Settings: audio_enabled, doom_warp_e1m1, doom_keymap (Preset A/B).
 *   - Least-privilege unchanged: DISP | INPUT | AUDIO | FILE_READ only!
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include "doomtype.h"
#include "doomgeneric.h"
#include "doomkeys.h"
#include "lantern_mod.h"
#include "lantern_internal.h"
#include "s5ii_clut_opaque.h"
#include "../../doom/s5ii_doom/s5ii_sound.h"

typedef struct { uint8_t b, g, r, a; } dg_color_t;
extern dg_color_t colors[256];
extern boolean palette_changed;

static const lantern_svc_table_t *g_svc         = NULL;
static mod_status_t               g_status      = MOD_IDLE;
static bool                       g_stop_req    = false;
static uint8_t                   *g_disp_fb     = NULL;
static uint32_t                   g_doom_start_ms = 0;
static uint32_t                   g_frame_count = 0;
static uint32_t                   g_tic_count   = 0;
static bool                       g_pal0_cap    = false;
static uint8_t                    g_pal0_ref[256 * 3];
static uint8_t                    g_pal0_lut[256];
static uint8_t                    g_active_lut[256];
static uint8_t                    g_weapon_idx  = 0;
static uint8_t                    g_weapon_held = 0;
static uint8_t                    g_keymap      = 0;
static char                       g_summary[80] = "Freedoom Phase 1 (E1M1)";
static lantern_jmp_buf            g_doom_exit_env;

#ifdef LANTERN_HOST_TEST
static uint8_t g_host_wad_buf[30 * 1024 * 1024];
static char    g_host_iwad_path[256] = "freedoom1.wad";
void mod_doom_host_set_iwad_path(const char *p)
{
    if (p) {
        strncpy(g_host_iwad_path, p, sizeof(g_host_iwad_path) - 1);
        g_host_iwad_path[sizeof(g_host_iwad_path) - 1] = '\0';
    }
}
void mod_doom_host_clear_wad_cache(void)
{
    memset(g_host_wad_buf, 0, 4096);
    g_lantern_wad_base = NULL;
    g_lantern_wad_size = 0;
}
#endif

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t validate_iwad(const uint8_t *base, size_t max_sz, uint32_t *out_lumps)
{
    if (!base || max_sz < 12) return 0;
    if (base[0] != 'I' || base[1] != 'W' || base[2] != 'A' || base[3] != 'D')
        return 0;
    uint32_t numlumps = rd_le32(base + 4);
    uint32_t dirofs   = rd_le32(base + 8);
    if (numlumps == 0 || numlumps > 16384 || dirofs < 12)
        return 0;
    uint32_t total = dirofs + numlumps * 16U;
    if (total > max_sz + 0x10000U || total > LANTERN_WAD_SIZE + 0x01000000U)
        return 0;
    uint32_t first_pos = rd_le32(base + dirofs);
    uint32_t first_sz  = rd_le32(base + dirofs + 4);
    if (first_pos == 0xFFFFFFFFU || first_pos + first_sz > total)
        return 0;
    if (out_lumps) *out_lumps = numlumps;
    return total;
}

typedef struct {
    const char *path;
    uint32_t    last_paint_ms;
} wad_prog_ctx_t;

static void draw_wad_loading(const char *path, size_t done, size_t max_b)
{
    if (!g_svc || !g_svc->disp_clear) return;
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 46, th->header_bg);
    g_svc->disp_fill_rect(0, 46, 720, 2, th->accent);
    g_svc->disp_draw_text_ex(16, 8, "LAUNCHING DOOM (FREEDOOM)", th->fg, LCOL_TRANSP, 2, 2);

    char msg[96];
    snprintf(msg, sizeof(msg), "Reading %s ...", path);
    g_svc->disp_draw_text_ex(40, 140, msg, th->fg, LCOL_TRANSP, 2, 2);

    uint32_t mb_done = (uint32_t)(done / (1024U * 1024U));
    uint32_t mb_tot  = (uint32_t)(max_b / (1024U * 1024U));
    if (mb_tot == 0) mb_tot = 28;
    int bar_w = 640;
    int fill  = (int)((done * (size_t)bar_w) / (max_b ? max_b : 1));
    if (fill > bar_w) fill = bar_w;

    g_svc->disp_fill_rect(40, 210, bar_w, 36, th->panel_bg);
    if (fill > 0) g_svc->disp_fill_rect(40, 210, fill, 36, th->ok);
    g_svc->disp_draw_rect(40, 210, bar_w, 36, th->fg);

    char stat[64];
    snprintf(stat, sizeof(stat), "%u / %u MiB   (cached in RAM for instant relaunch)",
             (unsigned)mb_done, (unsigned)mb_tot);
    g_svc->disp_draw_text_ex(40, 268, stat, th->accent, LCOL_TRANSP, 1, 2);
    g_svc->disp_commit();
}

static void wad_progress_cb(size_t bytes_done, size_t max_bytes, void *vctx)
{
    wad_prog_ctx_t *ctx = (wad_prog_ctx_t *)vctx;
    uint32_t now = g_svc ? g_svc->time_ms() : 0;
    if (now - ctx->last_paint_ms >= 35U || bytes_done == 0) {
        draw_wad_loading(ctx->path, bytes_done, max_bytes);
        ctx->last_paint_ms = now;
    }
}

static uint8_t map_rgb_to_opaque_clut(int r, int g, int b)
{
    /* Search strictly over the 145 hardware-verified A == 0xFF entries from 0x1_1E8A_0640
     * so ZERO transparent/translucent indices (0x00, 0x0C, 0xF4, 0xFA) can ever be chosen! */
    uint8_t best_idx = LCOL_BLACK;
    int best_dist = 0x7fffffff;
    for (uint32_t c = 0; c < S5II_OPAQUE_CLUT_COUNT; c++) {
        int dr = r - (int)s5ii_opaque_clut[c].r;
        int dg = g - (int)s5ii_opaque_clut[c].g;
        int db = b - (int)s5ii_opaque_clut[c].b;
        int d = dr * dr * 2 + dg * dg * 4 + db * db;
        if (d < best_dist) {
            best_dist = d;
            best_idx  = s5ii_opaque_clut[c].idx;
            if (d == 0) break;
        }
    }
    return best_idx;
}

static void update_active_palette(void)
{
    if (!palette_changed) return;
    palette_changed = false;

    if (!g_pal0_cap) {
        for (int i = 0; i < 256; i++) {
            g_pal0_ref[i * 3 + 0] = colors[i].r;
            g_pal0_ref[i * 3 + 1] = colors[i].g;
            g_pal0_ref[i * 3 + 2] = colors[i].b;
            g_pal0_lut[i] = map_rgb_to_opaque_clut(colors[i].r, colors[i].g, colors[i].b);
        }
        memcpy(g_active_lut, g_pal0_lut, 256);
        g_pal0_cap = true;
        return;
    }

    bool same_as_pal0 = true;
    for (int i = 0; i < 256; i++) {
        if (colors[i].r != g_pal0_ref[i * 3 + 0] ||
            colors[i].g != g_pal0_ref[i * 3 + 1] ||
            colors[i].b != g_pal0_ref[i * 3 + 2]) {
            same_as_pal0 = false;
            break;
        }
    }
    if (same_as_pal0) {
        memcpy(g_active_lut, g_pal0_lut, 256);
        return;
    }

    for (int i = 0; i < 256; i++) {
        g_active_lut[i] = map_rgb_to_opaque_clut(colors[i].r, colors[i].g, colors[i].b);
    }
}

static void expand_row_320_to_720(uint8_t *dst720, const uint8_t *src320)
{
    uint8_t *d = dst720;
    const uint8_t *s = src320;
    for (int g = 0; g < 80; g++) {
        uint8_t p0 = g_active_lut[s[0]];
        uint8_t p1 = g_active_lut[s[1]];
        uint8_t p2 = g_active_lut[s[2]];
        uint8_t p3 = g_active_lut[s[3]];
        s += 4;
        d[0] = p0; d[1] = p0;
        d[2] = p1; d[3] = p1;
        d[4] = p2; d[5] = p2;
        d[6] = p3; d[7] = p3; d[8] = p3;
        d += 9;
    }
}

static const uint8_t g_vpat[5] = { 2, 2, 3, 2, 3 };

/* ---------- doomgeneric Platform Callbacks ---------- */
void DG_Init(void)
{
    memset(g_active_lut, LCOL_BLACK, 256);
    g_pal0_cap      = false;
    palette_changed = true;
    g_frame_count   = 0;
    g_doom_start_ms = g_svc ? g_svc->time_ms() : 0;
}

void DG_DrawFrame(void)
{
    update_active_palette();
    if (!DG_ScreenBuffer || !g_disp_fb || !g_svc || !g_svc->disp_commit)
        return;

    const uint8_t *src = (const uint8_t *)DG_ScreenBuffer;
    uint8_t rowbuf[S5II_PORT2_WIN_W];
    int dst_y = 0, vp = 0;
    for (int sy = 0; sy < 200; sy++) {
        expand_row_320_to_720(rowbuf, src + sy * 320);
        int reps = g_vpat[vp++];
        if (vp == 5) vp = 0;
        for (int r = 0; r < reps; r++) {
            memcpy(g_disp_fb + (size_t)dst_y * S5II_PORT2_WIN_W, rowbuf, S5II_PORT2_WIN_W);
            dst_y++;
        }
    }
    g_svc->disp_commit();
    g_frame_count++;
}

uint32_t DG_GetTicksMs(void)
{
    if (!g_svc || !g_svc->time_ms) return 0;
    return g_svc->time_ms() - g_doom_start_ms;
}

void DG_SleepMs(uint32_t ms)
{
    if (g_svc && g_svc->sleep_ms)
        g_svc->sleep_ms(ms);
}

int DG_GetKey(int *pressed, unsigned char *doomKey)
{
    if (!g_svc || !g_svc->input_poll)
        return 0;
    lantern_input_ev_t ev;
    while (g_svc->input_poll(&ev)) {
        unsigned char dk = 0;
        switch ((lantern_btn_t)ev.btn) {
            case LBTN_LEFT:      dk = KEY_LEFTARROW;  break;
            case LBTN_RIGHT:     dk = KEY_RIGHTARROW; break;
            case LBTN_UP:        dk = KEY_UPARROW;    break;
            case LBTN_DOWN:      dk = KEY_DOWNARROW;  break;
            case LBTN_PLAY:      dk = KEY_RALT;       break;
            case LBTN_JOY_PRESS: dk = KEY_ENTER;      break;
            case LBTN_SET:       dk = g_keymap ? KEY_TAB  : KEY_USE;    break;
            case LBTN_DISP:      dk = g_keymap ? KEY_FIRE : KEY_TAB;    break;
            case LBTN_Q:         dk = g_keymap ? KEY_USE  : KEY_ESCAPE; break;
            case LBTN_AFON:
            case LBTN_SHUTTER:   dk = KEY_FIRE;       break;
            case LBTN_REC: {
                static const uint8_t weapons[7] = { '2','3','4','5','6','7','1' };
                if (ev.pressed) {
                    g_weapon_held = weapons[g_weapon_idx];
                    g_weapon_idx  = (uint8_t)((g_weapon_idx + 1U) % 7U);
                    dk = g_weapon_held;
                } else if (g_weapon_held) {
                    dk = g_weapon_held;
                    g_weapon_held = 0;
                }
                break;
            }
            default:
                continue;
        }
        if (dk) {
            *doomKey = dk;
            *pressed = ev.pressed ? 1 : 0;
            return 1;
        }
    }
    return 0;
}

void DG_SetWindowTitle(const char *title) { (void)title; }

/* ---------- Lantern Module Lifecycle ---------- */
static int doom_start(const lantern_svc_table_t *svc)
{
    g_svc         = svc;
    g_stop_req    = false;
    g_frame_count = 0;
    g_tic_count   = 0;
    g_weapon_idx  = 0;
    g_weapon_held = 0;
    g_status      = MOD_STARTING;

    if (!g_svc || !g_svc->disp_acquire || !g_svc->file_read) {
        snprintf(g_summary, sizeof(g_summary), "Missing display/file services");
        g_status = MOD_FAILED;
        return -1;
    }

    const lantern_settings_t *cfg = g_svc->get_settings ? g_svc->get_settings() : NULL;
    g_keymap = cfg ? cfg->doom_keymap : 0U;
    bool keep_cache = cfg ? (cfg->wad_keep_cached != 0) : true;
    bool warp_e1m1  = cfg ? (cfg->doom_warp_e1m1  != 0) : true;

    g_disp_fb = g_svc->disp_acquire(NULL, NULL);

#ifndef LANTERN_HOST_TEST
    uint8_t *wad_buf = (uint8_t *)LANTERN_WAD_BASE;
    size_t   wad_cap = LANTERN_WAD_SIZE;
#else
    uint8_t *wad_buf = g_host_wad_buf;
    size_t   wad_cap = sizeof(g_host_wad_buf);
#endif

    /* Fast path: check if a valid IWAD is ALREADY cached in RAM (instant <0.5s relaunch!) */
    uint32_t lumps = 0;
    uint32_t valid_sz = 0;
    if (keep_cache) {
        valid_sz = validate_iwad(wad_buf, wad_cap, &lumps);
        if (valid_sz > 0) {
            g_svc->log_msg("DOOM: WAD RAM cache hit (%u B, %u lumps)\n",
                           (unsigned)valid_sz, (unsigned)lumps);
        }
    }

    if (valid_sz == 0) {
        static const char *const k_wad_paths[] = {
            "\\GAMES\\FREEDOOM.WAD",
            "\\GAMES\\FREEDOOM.TXT",
            "\\GAMES\\FREEDO~1.WAD",
            "\\FREEDOOM.WAD",
            "\\FREEDOOM.TXT",
            "\\FREEDO~1.WAD",
        };
        int last_rc = -1;
        size_t wad_got = 0;
        for (size_t i = 0; i < sizeof(k_wad_paths) / sizeof(k_wad_paths[0]); i++) {
            wad_prog_ctx_t pctx = { k_wad_paths[i], 0 };
            wad_got = 0;
            if (g_svc->file_read_prog) {
                last_rc = g_svc->file_read_prog(k_wad_paths[i], wad_buf, wad_cap, &wad_got,
                                                wad_progress_cb, &pctx);
            } else {
                last_rc = g_svc->file_read(k_wad_paths[i], wad_buf, wad_cap, &wad_got);
            }
            if (last_rc == 0 && wad_got >= 12) {
                valid_sz = validate_iwad(wad_buf, wad_got, &lumps);
                if (valid_sz > 0) {
                    g_svc->log_msg("DOOM: loaded %s (%u B, %u lumps)\n",
                                   k_wad_paths[i], (unsigned)wad_got, (unsigned)lumps);
                    break;
                }
            }
        }
        if (valid_sz == 0) {
            snprintf(g_summary, sizeof(g_summary),
                     "WAD missing in \\GAMES\\ or root (rc=%d)", last_rc);
            g_status = MOD_FAILED;
            return -2;
        }
        g_lantern_wad_size = wad_got;
    } else {
        g_lantern_wad_size = valid_sz;
    }

    g_lantern_wad_base = wad_buf;

    if (g_svc->audio_start && (!cfg || cfg->audio_enabled))
        (void)g_svc->audio_start(s5ii_sound_mix_s16_stereo);

    lantern_set_exit_jmp(&g_doom_exit_env);
    if (lantern_setjmp(g_doom_exit_env) == 0) {
#ifndef LANTERN_HOST_TEST
        char *iwad_arg = "freedoom1.wad";
#else
        char *iwad_arg = g_host_iwad_path;
#endif
        char *argv_title[] = { "doom", "-iwad", iwad_arg, "-mb", "16", "-nogui", NULL };
        char *argv_warp[]  = { "doom", "-iwad", iwad_arg, "-mb", "16", "-nogui", "-warp", "1", "1", NULL };
        doomgeneric_Create(warp_e1m1 ? 9 : 6, warp_e1m1 ? argv_warp : argv_title);
        g_doom_start_ms = g_svc->time_ms();
        g_status        = MOD_RUNNING;
        snprintf(g_summary, sizeof(g_summary), "Running (%u lumps)", (unsigned)lumps);
        return 0;
    } else {
        int code = lantern_last_exit_code();
        snprintf(g_summary, sizeof(g_summary), "Doom exited (code=%d)", code);
        g_status = (code == 0) ? MOD_IDLE : MOD_FAILED;
        return (code == 0) ? 0 : -3;
    }
}

static bool doom_tick(void)
{
    if (g_stop_req) {
        if (g_status == MOD_RUNNING || g_status == MOD_STOPPING)
            g_status = MOD_SETTLED;
        return false;
    }
    if (g_status != MOD_RUNNING)
        return false;

    lantern_set_exit_jmp(&g_doom_exit_env);
    if (lantern_setjmp(g_doom_exit_env) == 0) {
        doomgeneric_Tick();
        g_tic_count++;
        return !g_stop_req;
    } else {
        int code = lantern_last_exit_code();
        snprintf(g_summary, sizeof(g_summary), "Doom exited (code=%d)", code);
        g_status = (code == 0) ? MOD_IDLE : MOD_FAILED;
        return false;
    }
}

static int doom_request_stop(void)
{
    g_stop_req = true;
    g_status   = MOD_STOPPING;
    return 0;
}

static mod_status_t doom_get_status(void)  { return g_status; }
static const char  *doom_get_summary(void) { return g_summary; }

static void doom_release(void)
{
    lantern_set_exit_jmp(NULL);
    const lantern_settings_t *cfg = (g_svc && g_svc->get_settings) ? g_svc->get_settings() : NULL;
    bool keep_cache = cfg ? (cfg->wad_keep_cached != 0) : true;

    if (g_svc && g_svc->audio_stop)   g_svc->audio_stop();
    if (g_svc && g_svc->disp_release) g_svc->disp_release();

    /* Always reclaim Doom arena & pristine Doom .data/.bss;
     * scrub WAD window only if WAD RAM cache is disabled in Settings. */
    if (!keep_cache)
        lantern_wad_window_reclaim();
    lantern_doom_arena_reset();
    lantern_doom_sections_reset();

    if (g_status != MOD_FAILED) {
        snprintf(g_summary, sizeof(g_summary), "Last: %u fr, %u tics%s",
                 (unsigned)g_frame_count, (unsigned)g_tic_count,
                 keep_cache ? " (WAD cached)" : "");
        g_status = MOD_IDLE;
    }
    g_disp_fb = NULL;
    g_svc     = NULL;
}

uint32_t mod_doom_last_frames(void) { return g_frame_count; }
uint32_t mod_doom_last_tics(void)   { return g_tic_count; }

const lantern_module_t g_mod_doom = {
    .id            = 2,
    .name          = "Doom",
    .category      = LANTERN_MOD_CAT_GAME,
    .min_abi_major = 0,
    .min_abi_minor = 1, /* Explicitly targets v0.1 ABI to exercise backwards-compat contract */
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT |
                     LANTERN_SVC_AUDIO | LANTERN_SVC_FILE_READ,
    .start         = doom_start,
    .tick          = doom_tick,
    .request_stop  = doom_request_stop,
    .get_status    = doom_get_status,
    .get_summary   = doom_get_summary,
    .release       = doom_release,
};
