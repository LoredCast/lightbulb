/*
 * Lumix Lightbulb OS — Stable display on plane 0x15 (kernel/kern_disp_plane.c)
 *
 * Why: Lightbulb draws in the stock Port-2 GR0 buffers, and the firmware writes them too (its
 * ~2 Hz clear, AF boxes). Lightbulb repaints what the firmware wiped, so the two writers take
 * turns on screen: that is the flicker. Repairing faster only makes the turns shorter.
 *
 * How: Lightbulb becomes the only writer of what is on screen.
 *   - Display plane 0x15 (GR2) is the firmware's full-screen image layer. Lightbulb points it at
 *     three private 960x640 ARGB8888 buffers after the frame pool (LANTERN_DISP_PLANE_BASE),
 *     through the same high-level calls the firmware uses for its own images.
 *   - The layer votes then hide everything the firmware draws on: our slot 19 keeps GR0, the
 *     plane-6 layer and (with "hide camera HUD") GR1 off and lets GR2 through; slots 9, 16 and 18
 *     get the GR2 bit. Video stays on, so transparent pixels still show live view.
 *   - The stock "hide plane 0x15" keeps the bit while we own the plane (one patched word).
 *   - Frames are converted from the 720x480 CLUT8 back buffer (live palette, 4:3 linear scale)
 *     into a buffer that is not on screen, cleaned to memory, then put on screen with one
 *     set-address call. A buffer is written again only REUSE_MS after it left the screen.
 *   - Every pass checks the vote AND and the firmware's plane descriptor. Votes that changed
 *     are put back a few times; when the firmware puts its own image on the plane, or the votes
 *     keep changing, Lightbulb gives the screen back to GR0 instead of fighting.
 * Firmware calls run in the OSAL context (kern_broker_osal_poll_once). The shell side only
 * renders and posts a buffer index. GR0 is repainted before it is shown again.
 * Evidence and addresses: research/notes/display/s5ii_plane15_stable_display.md.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "lantern_internal.h"
#include "lb_raw_monitor.h"
#include "s5ii_clut_opaque.h"

#define PL_DISP          0U       /* the LCD */
#define PL_REUSE_MS      40U      /* > 2 frames at 60 Hz before a buffer that left the screen is written */
#define PL_WAIT_MS       60U      /* longest a commit waits for a free buffer */
#define PL_CHECK_MS      16U      /* vote and descriptor check period */
#define PL_RECAST_MAX    6U       /* vote repairs per second before giving up */
#define PL_RECOVER_MS    500U     /* cooldown after LCD sleep before re-acquiring plane 0x15 */
#define PL_RECOVER_MAX   8U       /* bounded auto-recoveries per continuous session */
#define PL_RECOVER_RESET_MS 10000U /* stable run clears recovery counter */
#define PL_START_MS      3500U    /* the graphics-layer mode switch may wait up to 3 s */
#define PL_STOP_MS       3500U

#define PL_AND_MASK      0x07U    /* GR0, plane-6 and GR2 vote bits ... */
#define PL_AND_WANT      0x04U    /* ... of which only GR2 may be on */

#define PEND_NONE        0xFFFFFFFFU
#define PEND_INFLIGHT    0x100U   /* the OSAL side is putting (index) on screen */

#define SRC_W  S5II_PORT2_WIN_W
#define SRC_H  S5II_PORT2_WIN_H
#define DST_W  LANTERN_DISP_PLANE_W
#define DST_H  LANTERN_DISP_PLANE_H

_Static_assert(SRC_W * 4 == DST_W * 3 && SRC_H * 4 == DST_H * 3, "plane scale must be 4:3");

typedef struct {
    uint32_t disp;    /* +0x00 */
    uint32_t plane;   /* +0x04 */
    uint64_t addr;    /* +0x08 buffer, uncached alias */
    uint32_t pitch;   /* +0x10 bytes */
    uint32_t x, y;    /* +0x14, +0x18 */
    uint32_t w, h;    /* +0x1C, +0x20 */
    uint32_t flag;    /* +0x24: 0 for the LCD */
} pl_desc_t;
_Static_assert(sizeof(pl_desc_t) == 0x28, "firmware plane descriptor is 0x28 bytes");

/* ---- state shared by the shell and the OSAL side ---- */
static volatile uint32_t g_want      = 0U;           /* shell: 1 = plane wanted */
static volatile uint32_t g_state     = LPLANE_OFF;   /* OSAL side owns it */
static volatile uint32_t g_pending   = PEND_NONE;    /* buffer posted for the screen */
static volatile int32_t  g_front     = -1;           /* buffer on screen (OSAL side) */
static volatile uint32_t g_released[3];              /* ms when each buffer left the screen */
static volatile uint32_t g_gr0_ready = 0U;           /* shell: GR0 repainted, safe to show */
static volatile uint32_t g_recover_want = 0U;        /* OSAL -> shell: LCD awake again, re-acquire plane */
static uint32_t          g_recover_tries = 0U;       /* bounded auto-recovery attempts */
static uint32_t          g_on_since_ms   = 0U;       /* timestamp when plane last became ON */

static lantern_disp_plane_status_t g_st;              /* counters and the last snapshot */
static uint32_t g_pal[256];
static bool     g_pal_ok = false;

/* Test variants (Display Probe LEFT/RIGHT) for how the plane is composed with the layers below:
 * bit 0 = alpha inverted in the buffers, bit 1 = video layers voted off behind the plane. */
#define PL_VAR_ALPHA_INV  1U
#define PL_VAR_VIDEO_OFF  2U
#define PL_VARIANTS       4U
static volatile uint32_t g_variant    = 0U;
static volatile uint32_t g_vote_again = 0U;   /* shell -> OSAL: cast the votes for a new variant */

/* shell side: per-row dirty flags each buffer still lacks (handles split top+bottom HUD bars fast!) */
static uint8_t  g_bd_rows[3][SRC_H];
static bool     g_bd_any[3];

/* True when stock display votes allow plane 0x15 again (LCD awake and no foreign
 * slot blocking GR2). Ignores Lightbulb-owned slots (9, 16, 18, 19). */
bool kern_disp_plane_votes_ready(const uint8_t *votes, uint32_t gr_mode, bool out_is1)
{
    if (!votes || out_is1 || gr_mode != 0U) return false;
    if ((votes[1] & 1U) == 0U) return false; /* LCD awake bit (slot 1 bit 0) must be on */
    for (uint32_t k = 0U; k < S5II_DISP_LAYER_SLOTS; k++) {
        if (k == S5II_DISP_PLANE_SLOT_STOCK || k == 16U || k == 18U || k == S5II_DISP_LAYER_VOTE_SLOT)
            continue;
        if ((votes[k] & S5II_DISP_PLANE_VOTE_BIT) == 0U) return false;
    }
    return true;
}

static inline uint32_t now_ms(void) { return kern_time_ms(); }

static uint8_t *buf_va(uint32_t b)
{
#ifndef LANTERN_HOST_TEST
    return (uint8_t *)(uintptr_t)(LANTERN_DISP_PLANE_BASE + (uintptr_t)b * LANTERN_DISP_PLANE_BUF_SIZE);
#else
    (void)b;
    return NULL;
#endif
}

static inline uint64_t buf_fw_addr(uint32_t b)
{
    return (uint64_t)LANTERN_DISP_PLANE_BASE + (uint64_t)b * LANTERN_DISP_PLANE_BUF_SIZE +
           LANTERN_UNCACHED_DELTA;
}

/* ===================================================================== palette and scaling */

static void pal_load(void)
{
    bool ok = false;
#ifndef LANTERN_HOST_TEST
    const volatile uint32_t *clut = (const volatile uint32_t *)kern_body()->palette;
    for (int i = 0; i < 256; i++) g_pal[i] = clut[i];
    ok = g_pal[LCOL_BLACK] == 0xFF010101U && g_pal[LCOL_WHITE] == 0xFFFFFFFFU &&
         (g_pal[LCOL_TRANSP] >> 24) == 0U;
#endif
    if (!ok) {
        /* the opaque entries as extracted from the camera, plus the shades Lightbulb uses */
        memset(g_pal, 0, sizeof(g_pal));
        for (uint32_t i = 0; i < S5II_OPAQUE_CLUT_COUNT; i++) {
            const s5ii_clut_entry_t *e = &s5ii_opaque_clut[i];
            g_pal[e->idx] = 0xFF000000U | ((uint32_t)e->r << 16) | ((uint32_t)e->g << 8) | e->b;
        }
        g_pal[LCOL_SHADE70] = 0xB3010101U;
        g_pal[LCOL_SHADE50] = 0x80010101U;
        g_pal[LCOL_SHADE35] = 0x58010101U;
        g_pal[LCOL_TRANSP]  = 0x00000000U;
    }
    g_pal_ok = ok;
    /* the graphics layer in mode 1 reads R and B the other way round from the CLUT words
     * (seen on the camera 2026-12-12: red and blue swapped) */
    for (int i = 0; i < 256; i++) {
        uint32_t c = g_pal[i];
        g_pal[i] = (c & 0xFF00FF00U) | ((c >> 16) & 0xFFU) | ((c & 0xFFU) << 16);
    }
    if (g_variant & PL_VAR_ALPHA_INV)
        for (int i = 0; i < 256; i++)
            g_pal[i] = ((255U - (g_pal[i] >> 24)) << 24) | (g_pal[i] & 0x00FFFFFFU);
}

/* (p * wp + q * (4 - wp)) / 4 per byte lane, rounded; lanes are 16 bits apart so nothing carries */
static inline uint32_t mix4(uint32_t p, uint32_t q, uint32_t wp)
{
    uint32_t wq = 4U - wp;
    uint32_t rb = (((p & 0x00FF00FFU) * wp + (q & 0x00FF00FFU) * wq + 0x00020002U) >> 2) & 0x00FF00FFU;
    uint32_t ag = ((((p >> 8) & 0x00FF00FFU) * wp + ((q >> 8) & 0x00FF00FFU) * wq + 0x00020002U) >> 2) & 0x00FF00FFU;
    return rb | (ag << 8);
}

/* One 720-pixel CLUT8 row to 960 ARGB pixels: every 3 source pixels give 4, sampled at
 * 0, 0.75, 1.5 and 2.25. */
static void hscale_row(uint32_t *dst, const uint8_t *src, const uint32_t *pal)
{
    for (int g = 0; g < SRC_W / 3; g++) {
        const uint8_t *s = src + g * 3;
        uint32_t a = pal[s[0]], b = pal[s[1]], c = pal[s[2]];
        uint32_t d = (g < SRC_W / 3 - 1) ? pal[s[3]] : c;
        uint32_t *o = dst + g * 4;
        o[0] = a;
        o[1] = mix4(a, b, 1U);
        o[2] = mix4(b, c, 2U);
        o[3] = mix4(c, d, 3U);
    }
}

/* Destination rows [dy0, dy1) that read source rows [s0, s1) */
static void dst_rows_for(int s0, int s1, int *dy0, int *dy1)
{
    int a = (s0 <= 1) ? 0 : (4 * (s0 - 1) + 2) / 3;
    int b = (4 * s1 + 2) / 3;
    if (b > DST_H) b = DST_H;
    *dy0 = a;
    *dy1 = b;
}

/* The Copy module keeps RGB in its frame pool until the next clear.
 * Composite after the CLUT scale, before cache clean, for every back buffer.
 * Rectangle inputs are menu coordinates, sampling uses native plane pixels. */
static struct {
    const uint8_t *rgb;
    unsigned sw, sh, dx, dy, w, h, step_x, step_y;
    int first, last;
} preview;

static void mark_all_dirty(int s0, int s1);

void kern_disp_plane_preview(const uint8_t *rgb, unsigned sw, unsigned sh,
                             int x, int y, int w, int h)
{
    if (preview.rgb) mark_all_dirty(preview.first, preview.last);
    preview.rgb = NULL;
    if (!rgb || !sw || !sh || sw > 8192 || sh > 8192 || x < 0 || y < 0 ||
        w < 1 || h < 1 || w > SRC_W || h > SRC_H || x > SRC_W-w || y > SRC_H-h) return;
    unsigned dw = (unsigned)w*4/3, dh = (unsigned)h*4/3;
    unsigned rw = dw, rh = dh;
    if (sw*dh > sh*dw) rh = sh*dw/sw;
    else rw = sw*dh/sh;
    if (!rw || !rh) return;
    preview.sw = sw; preview.sh = sh;
    preview.dx = ((unsigned)x*4+2)/3 + (dw-rw)/2;
    preview.dy = ((unsigned)y*4+2)/3 + (dh-rh)/2;
    preview.w = rw; preview.h = rh;
    preview.step_x = (sw << 16)/rw;
    preview.step_y = (sh << 16)/rh;
    preview.first = y; preview.last = y+h;
    preview.rgb = rgb;
    mark_all_dirty(y, y+h);
}

static inline unsigned sample_pos(unsigned i, unsigned step, unsigned n)
{
    unsigned v = i*step + step/2;
    v = v > 32768U ? v-32768U : 0U;
    return v < ((n-1)<<16) ? v : ((n-1)<<16);
}

static void preview_row(uint32_t *dst, unsigned y)
{
    unsigned sy = sample_pos(y-preview.dy, preview.step_y, preview.sh);
    unsigned fy = (sy>>8)&255U, pitch = preview.sw*3;
    const uint8_t *a = preview.rgb + (sy>>16)*pitch;
    const uint8_t *b = fy ? a+pitch : a;
    for (unsigned x = 0; x < preview.w; ++x) {
        unsigned sx = sample_pos(x, preview.step_x, preview.sw);
        unsigned fx = (sx>>8)&255U, i = (sx>>16)*3, j = fx ? i+3 : i;
        uint32_t pixel = (g_variant & PL_VAR_ALPHA_INV) ? 0U : 0xff000000U;
        for (unsigned k = 0; k < 3; ++k) {
            unsigned top = a[i+k]*(256-fx) + a[j+k]*fx;
            unsigned bot = b[i+k]*(256-fx) + b[j+k]*fx;
            pixel |= ((top*(256-fy)+bot*fy+32768U)>>16) << (8*k);
        }
        dst[preview.dx+x] = pixel; /* mode 1 reads 0xAABBGGRR */
    }
}

/* Converts source rows [s0, s1) of fb into dst (pitch in 32-bit words); destination row y
 * samples source row 0.75 * y. Cleans each written row to memory when clean is set. */
void kern_disp_plane_scale_rows(uint32_t *dst, size_t pitch_words, const uint8_t *fb, int s0, int s1,
                                bool clean)
{
    static uint32_t hrow[3][DST_W] __attribute__((aligned(64)));
    int tag[3] = { -1, -1, -1 };
    if (!g_pal_ok && g_pal[LCOL_WHITE] == 0U) pal_load();
    if (s0 < 0) s0 = 0;
    if (s1 > SRC_H) s1 = SRC_H;
    if (s0 >= s1) return;
    int dy0, dy1;
    dst_rows_for(s0, s1, &dy0, &dy1);

    for (int y = dy0; y < dy1; y++) {
        int i = (3 * y) >> 2, f = (3 * y) & 3;
        int j = (i + 1 < SRC_H) ? i + 1 : i;
        const uint32_t *ri = NULL, *rj = NULL;
        for (int k = 0; k < 3; k++) {
            if (tag[k] == i) ri = hrow[k];
            if (tag[k] == j) rj = hrow[k];
        }
        for (int need = 0; need < 2; need++) {
            int row = need ? j : i;
            if ((need ? rj : ri) != NULL) continue;
            if (f == 0 && need) { rj = ri; continue; }
            int slot = 0;   /* drop a row older than i */
            for (int k = 0; k < 3; k++)
                if (tag[k] < i) { slot = k; break; }
            hscale_row(hrow[slot], fb + (size_t)row * SRC_W, g_pal);
            tag[slot] = row;
            if (need) rj = hrow[slot]; else ri = hrow[slot];
        }
        uint32_t *o = dst + (size_t)y * pitch_words;
        if (f == 0) {
            memcpy(o, ri, DST_W * 4U);
        } else {
            uint32_t wi = 4U - (uint32_t)f;
            for (int x = 0; x < DST_W; x++)
                o[x] = mix4(ri[x], rj[x], wi);
        }
        if (preview.rgb && (unsigned)y-preview.dy < preview.h) preview_row(o, (unsigned)y);
#ifndef LANTERN_HOST_TEST
        if (clean) {
            uintptr_t p = (uintptr_t)o, end = p + DST_W * 4U;
            for (; p < end; p += 64)
                __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        }
#else
        (void)clean;
#endif
    }
}

/* ===================================================================== OSAL side */

#ifndef LANTERN_HOST_TEST

typedef uint32_t (*vote_set_fn)(uint32_t disp, uint32_t slot, uint32_t vote, void *cb);
typedef uint32_t (*vote_get_fn)(uint32_t disp, uint32_t slot, uint8_t *out);
typedef uint32_t (*hl_set_desc_fn)(const pl_desc_t *desc, void *cb);
typedef uint32_t (*hl_set_addr_fn)(uint32_t disp, uint32_t plane, uint64_t addr, uint32_t pitch, void *cb);
typedef uint32_t (*out_is1_fn)(void);
typedef uint32_t (*gr_mode_fn)(uint32_t disp, uint32_t mode);

static uint8_t  g_saved17    = 0xFFU;
static bool     g_mode_set   = false;   /* we switched the LCD's graphics layer to plane 0x15 */

static uint32_t g_check_ms   = 0U;
static uint32_t g_recast_ms  = 0U;   /* start of the current one-second repair window */
static uint32_t g_recast_win = 0U;
static uint32_t g_losing_ms  = 0U;

/* `mov w2, w19` -> `orr w2, w19, #4` before two stock slot 9 writes that clear the plane bit */
static const uintptr_t k_patch_sites[2] = { S5II_DISP_PLANE_HIDE_SITE_VA, S5II_DISP_PLANE_STATE_SITE_VA };

static bool site_ok(uintptr_t site)
{
    uint32_t w = *(volatile uint32_t *)site;
    return (w == S5II_DISP_PLANE_HIDE_STOCK || w == S5II_DISP_PLANE_HIDE_PATCH) &&
           *(volatile uint32_t *)(site + 4) == S5II_DISP_PLANE_SITE_NEXT;
}

static inline volatile uint8_t *votes_of(uint32_t d)
{
    return (volatile uint8_t *)(uintptr_t)(S5II_DISP_LAYER_VOTES_VA + d * S5II_DISP_LAYER_SLOTS);
}

static bool fw_matches(void)
{
    const volatile uint32_t *vs = (const volatile uint32_t *)S5II_DISP_LAYER_VOTE_VA;
    const volatile uint32_t *vg = (const volatile uint32_t *)S5II_DISP_LAYER_GET_VA;
    const volatile uint32_t *sd = (const volatile uint32_t *)S5II_DISP_HL_SET_DESC_VA;
    const volatile uint32_t *sa = (const volatile uint32_t *)S5II_DISP_HL_SET_ADDR_VA;
    const volatile uint32_t *oi = (const volatile uint32_t *)S5II_DISP_OUTPUT_IS1_VA;
    const volatile uint32_t *hf = (const volatile uint32_t *)S5II_DISP_PLANE_HIDE_FN_VA;
    return vs[0] == S5II_DISP_LAYER_VOTE_SIG0 && vs[3] == S5II_DISP_LAYER_VOTE_SIG3 &&
           *(const volatile uint64_t *)S5II_DISP_LAYER_VOTE_TBL_LIT == S5II_DISP_LAYER_VOTES_VA &&
           vg[0] == S5II_DISP_LAYER_GET_SIG0 && vg[1] == S5II_DISP_LAYER_GET_SIG1 &&
           sd[0] == S5II_DISP_HL_SET_DESC_SIG0 && sd[2] == S5II_DISP_HL_SET_DESC_SIG2 &&
           sa[0] == S5II_DISP_HL_SET_ADDR_SIG0 && sa[1] == S5II_DISP_HL_SET_ADDR_SIG1 &&
           *(const volatile uint64_t *)S5II_DISP_HL_DESC_TBL_LIT == S5II_DISP_HL_DESC_TBL_VA &&
           oi[0] == S5II_DISP_OUTPUT_IS1_SIG0 && hf[0] == S5II_DISP_PLANE_HIDE_FN_W0 &&
           site_ok(S5II_DISP_PLANE_HIDE_SITE_VA) && site_ok(S5II_DISP_PLANE_STATE_SITE_VA) &&
           ((const volatile uint32_t *)S5II_DISP_GR_MODE_SET_VA)[0] == S5II_DISP_GR_MODE_SET_SIG0 &&
           ((const volatile uint32_t *)S5II_DISP_GR_MODE_SET_VA)[2] == S5II_DISP_GR_MODE_SET_SIG2 &&
           *(const volatile uint64_t *)S5II_DISP_GR_MODE_TBL_LIT == S5II_DISP_GR_MODE_TBL_VA;
}

static inline uint32_t gr_mode_now(void)
{
    return ((const volatile uint32_t *)S5II_DISP_GR_MODE_TBL_VA)[PL_DISP];
}

/* Switches what feeds the LCD's graphics layer: 1 = plane 0x15, 0 = GR0. Blocks for a frame or
 * two (OSAL context only). */
static uint32_t gr_mode_set(uint32_t mode)
{
    gr_mode_fn fn = (gr_mode_fn)S5II_DISP_GR_MODE_SET_VA;
    uint32_t t0 = now_ms();
    uint32_t rc = fn(PL_DISP, mode);
    lantern_log_printf("PLANE: graphics layer mode %u rc=%u now %u (%ums) votes 16=%02x 17=%02x 18=%02x\n",
                       (unsigned)mode, (unsigned)rc, (unsigned)gr_mode_now(), (unsigned)(now_ms() - t0),
                       (unsigned)votes_of(PL_DISP)[16], (unsigned)votes_of(PL_DISP)[17],
                       (unsigned)votes_of(PL_DISP)[18]);
    return rc;
}


/* The firmware's descriptor for plane 0x15 of the LCD: entry [disp][1] */
static inline volatile uint8_t *fw_desc(void)
{
    return (volatile uint8_t *)(uintptr_t)(S5II_DISP_HL_DESC_TBL_VA + PL_DISP * 0x50U + 0x28U);
}

static uint8_t vote_and(void)
{
    uint8_t v = 0;
    vote_get_fn get = (vote_get_fn)S5II_DISP_LAYER_GET_VA;
    if (get(PL_DISP, S5II_DISP_LAYER_AND_SLOT, &v) != 0U) {
        v = 0xFF;   /* fall back to the table */
        volatile uint8_t *t = votes_of(PL_DISP);
        for (uint32_t s = 0; s < S5II_DISP_LAYER_SLOTS; s++) v &= t[s];
    }
    return v;
}

static void hide_patch(bool on)
{
    uint32_t want = on ? S5II_DISP_PLANE_HIDE_PATCH : S5II_DISP_PLANE_HIDE_STOCK;
    uint32_t n = 0;
    for (int i = 0; i < 2; i++) {
        uintptr_t site = k_patch_sites[i];
        if (!site_ok(site)) continue;
        volatile uint32_t *w = (volatile uint32_t *)site;
        if (*w != want) {
            *w = want;
            lantern_flush_code_smp(site, 4);
        }
        n += on ? 1U : 0U;
    }
    g_st.hide_patched = n;
}

/* Puts the GR2 bit into the slots the stock code uses for plane 0x15 and our slot 19 vote. */
static uint32_t cast_votes(bool log)
{
    vote_set_fn vote = (vote_set_fn)S5II_DISP_LAYER_VOTE_VA;
    volatile uint8_t *t = votes_of(PL_DISP);
    static const uint8_t slots[3] = { S5II_DISP_PLANE_SLOT_STOCK, 16U, 18U };
    uint32_t n = 0;
    for (int k = 0; k < 3; k++) {
        uint8_t cur = t[slots[k]];
        if (cur & S5II_DISP_PLANE_VOTE_BIT) continue;
        uint32_t rc = vote(PL_DISP, slots[k], cur | S5II_DISP_PLANE_VOTE_BIT, NULL);
        if (rc) g_st.last_rc = (int32_t)rc;
        if (log) lantern_log_printf("PLANE: slot %u 0x%02x -> 0x%02x rc=%u\n", (unsigned)slots[k],
                                    (unsigned)cur, (unsigned)(cur | S5II_DISP_PLANE_VOTE_BIT), (unsigned)rc);
        n++;
    }
    uint8_t want = kern_disp_plane_slot19(PL_DISP, kern_broker_gr1_slot19_base());
    uint8_t cur = t[S5II_DISP_LAYER_VOTE_SLOT];
    if (cur != want) {
        uint32_t rc = vote(PL_DISP, S5II_DISP_LAYER_VOTE_SLOT, want, NULL);
        if (rc) g_st.last_rc = (int32_t)rc;
        if (log) lantern_log_printf("PLANE: slot 19 0x%02x -> 0x%02x rc=%u\n",
                                    (unsigned)cur, (unsigned)want, (unsigned)rc);
        n++;
    }
    return n;
}

/* Gives the screen back to GR0: graphics layer back to mode 0, slot 9's GR2 bit and slots
 * 16/17/18 as they were before the start. */
static void release_votes(void)
{
    vote_set_fn vote = (vote_set_fn)S5II_DISP_LAYER_VOTE_VA;
    volatile uint8_t *t = votes_of(PL_DISP);
    uint8_t base = kern_broker_gr1_slot19_base();
    uint32_t rc = vote(PL_DISP, S5II_DISP_LAYER_VOTE_SLOT, base, NULL);   /* GR0 on, GR2 off at once */
    lantern_log_printf("PLANE: slot 19 -> 0x%02x rc=%u\n", (unsigned)base, (unsigned)rc);
    uint8_t cur9 = t[S5II_DISP_PLANE_SLOT_STOCK];
    uint8_t want9 = (uint8_t)((cur9 & ~S5II_DISP_PLANE_VOTE_BIT) | (g_st.saved[0] & S5II_DISP_PLANE_VOTE_BIT));
    if (want9 != cur9) (void)vote(PL_DISP, S5II_DISP_PLANE_SLOT_STOCK, want9, NULL);
    hide_patch(false);
    if (g_mode_set || gr_mode_now() != 0U) {
        (void)gr_mode_set(0U);
        g_mode_set = false;
    }
    /* the switch leaves 16/17/18 at 0xBB/0xBE/0xBB; 17 = 0xBE would keep GR0 hidden */
    const uint8_t slots[3] = { 16U, 17U, 18U };
    const uint8_t was[3]   = { g_st.saved[1], g_saved17, g_st.saved[2] };
    for (int k = 0; k < 3; k++)
        if (t[slots[k]] != was[k]) (void)vote(PL_DISP, slots[k], was[k], NULL);
    lantern_log_printf("PLANE: votes back 9=%02x 16=%02x 17=%02x 18=%02x mask=0x%x\n",
                       (unsigned)t[S5II_DISP_PLANE_SLOT_STOCK], (unsigned)t[16], (unsigned)t[17],
                       (unsigned)t[18], (unsigned)((volatile uint32_t *)S5II_DISP_REQ_MASKS_VA)[PL_DISP]);
}

static void osal_start(void)
{
    __atomic_store_n(&g_state, LPLANE_STARTING, __ATOMIC_RELEASE);
    g_st.stop_reason = LPLANE_WHY_NONE;
    g_st.last_rc = 0;
    if (!fw_matches()) {
        g_st.stop_reason = LPLANE_WHY_FIRMWARE;
        lantern_log_printf("PLANE: firmware functions do not match FW 3.7, not starting\n");
        __atomic_store_n(&g_state, LPLANE_FAILED, __ATOMIC_RELEASE);
        return;
    }
    out_is1_fn is1 = (out_is1_fn)S5II_DISP_OUTPUT_IS1_VA;
    if (is1() & 0xFFU) {
        g_st.stop_reason = LPLANE_WHY_OUTPUT;
        lantern_log_printf("PLANE: picture is on output 1, not the LCD; not starting\n");
        __atomic_store_n(&g_state, LPLANE_FAILED, __ATOMIC_RELEASE);
        return;
    }
    volatile uint8_t *t = votes_of(PL_DISP);
    g_st.saved[0] = t[S5II_DISP_PLANE_SLOT_STOCK];
    g_st.saved[1] = t[16];
    g_st.saved[2] = t[18];
    g_st.saved[3] = t[S5II_DISP_LAYER_VOTE_SLOT];
    g_saved17     = t[17];
    if (gr_mode_now() != 0U) {
        g_st.stop_reason = LPLANE_WHY_MODE;
        lantern_log_printf("PLANE: graphics layer already in mode %u, not starting\n", (unsigned)gr_mode_now());
        __atomic_store_n(&g_state, LPLANE_FAILED, __ATOMIC_RELEASE);
        return;
    }

    /* 1. the LCD's graphics layer reads plane 0x15 (ARGB) instead of GR0 */
    hide_patch(true);
    lantern_log_printf("PLANE: %u of 2 stock slot 9 writes keep the plane bit\n", (unsigned)g_st.hide_patched);
    uint32_t mrc = gr_mode_set(1U);
    g_mode_set = true;
    if (mrc != 0U || gr_mode_now() != 1U) {
        g_st.last_rc = (int32_t)mrc;
        release_votes();
        g_st.stop_reason = LPLANE_WHY_MODE;
        __atomic_store_n(&g_state, LPLANE_FAILED, __ATOMIC_RELEASE);
        return;
    }

    /* 2. descriptor (its apply step raises slot 18, which the switch left at 0xBB) */
    pl_desc_t d = {
        .disp = PL_DISP, .plane = S5II_DISP_PLANE_GR2, .addr = buf_fw_addr(0),
        .pitch = LANTERN_DISP_PLANE_PITCH, .x = 0, .y = 0, .w = DST_W, .h = DST_H, .flag = 0,
    };
    hl_set_desc_fn set_desc = (hl_set_desc_fn)S5II_DISP_HL_SET_DESC_VA;
    uint32_t rc = set_desc(&d, NULL);
    volatile uint8_t *fd = fw_desc();
    uint32_t fplane = *(volatile uint32_t *)(fd + 4);
    uint64_t faddr  = *(volatile uint64_t *)(fd + 8);
    lantern_log_printf("PLANE: set descriptor rc=%u table plane=0x%x addr=0x%llx votes 9=%02x 16=%02x 18=%02x 19=%02x\n",
                       (unsigned)rc, (unsigned)fplane, (unsigned long long)faddr,
                       (unsigned)g_st.saved[0], (unsigned)g_st.saved[1], (unsigned)t[18], (unsigned)g_st.saved[3]);
    if (rc != 0U || fplane != S5II_DISP_PLANE_GR2 || faddr != buf_fw_addr(0)) {
        g_st.last_rc = (int32_t)rc;
        release_votes();
        g_st.stop_reason = LPLANE_WHY_DESC;
        __atomic_store_n(&g_state, LPLANE_FAILED, __ATOMIC_RELEASE);
        return;
    }
    g_front = 0;
    g_released[0] = 0U;

    /* 3. the votes */
    (void)cast_votes(true);
    uint8_t a = vote_and();
    uint32_t mask = ((volatile uint32_t *)S5II_DISP_REQ_MASKS_VA)[PL_DISP];
    lantern_log_printf("PLANE: AND=0x%02x layer mask=0x%x\n", (unsigned)a, (unsigned)mask);
    if ((a & PL_AND_MASK) != PL_AND_WANT) {
        for (uint32_t s = 0; s < S5II_DISP_LAYER_SLOTS; s++)
            if (!(t[s] & S5II_DISP_PLANE_VOTE_BIT))
                lantern_log_printf("PLANE: slot %u = 0x%02x keeps GR2 off\n", (unsigned)s, (unsigned)t[s]);
        release_votes();
        g_front = -1;
        g_st.stop_reason = LPLANE_WHY_VOTE;
        __atomic_store_n(&g_state, LPLANE_FAILED, __ATOMIC_RELEASE);
        return;
    }
    g_check_ms = g_recast_ms = g_on_since_ms = now_ms();
    g_recast_win = 0U;
    __atomic_store_n(&g_recover_want, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_state, LPLANE_ON, __ATOMIC_RELEASE);
    lantern_log_printf("PLANE: ON, LCD shows buffer 0x%llx\n", (unsigned long long)buf_fw_addr(0));
}

static void osal_stop(uint32_t final_state)
{
    release_votes();
    __atomic_store_n(&g_pending, PEND_NONE, __ATOMIC_RELEASE);
    g_front = -1;
    lantern_log_printf("PLANE: %s after %u flips, %u vote repairs\n",
                       final_state == LPLANE_OFF ? "OFF" : "LOST", (unsigned)g_st.flips, (unsigned)g_st.recasts);
    __atomic_store_n(&g_state, final_state, __ATOMIC_RELEASE);
}

static void begin_losing(uint8_t why)
{
    volatile uint8_t *t = votes_of(PL_DISP);
    volatile uint8_t *fd = fw_desc();
    uint8_t a = 0xFF;
    for (uint32_t k = 0; k < S5II_DISP_LAYER_SLOTS; k++) { g_st.lost_votes[k] = t[k]; a &= t[k]; }
    g_st.lost_and   = a;
    g_st.lost_plane = *(volatile uint32_t *)(fd + 4);
    g_st.lost_addr  = *(volatile uint64_t *)(fd + 8);
    g_st.lost_ms    = now_ms();
    g_st.stop_reason = why;
    g_losing_ms = now_ms();
    __atomic_store_n(&g_gr0_ready, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_state, LPLANE_LOSING, __ATOMIC_RELEASE);
    lantern_log_printf("PLANE: giving the screen back to GR0 (reason %u)\n", (unsigned)why);
}

static void osal_flip(void)
{
    uint32_t p = __atomic_load_n(&g_pending, __ATOMIC_ACQUIRE);
    if (p >= LANTERN_DISP_PLANE_BUFS) return;
    if (!__atomic_compare_exchange_n(&g_pending, &p, p | PEND_INFLIGHT, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;   /* the shell took it back */
    hl_set_addr_fn set_addr = (hl_set_addr_fn)S5II_DISP_HL_SET_ADDR_VA;
    uint32_t rc = set_addr(PL_DISP, S5II_DISP_PLANE_GR2, buf_fw_addr(p), LANTERN_DISP_PLANE_PITCH, NULL);
    if (rc) g_st.last_rc = (int32_t)rc;
    int32_t old = g_front;
    g_front = (int32_t)p;
    if (old >= 0 && old != (int32_t)p) g_released[old] = now_ms();
    g_st.flips++;
    __atomic_store_n(&g_pending, PEND_NONE, __ATOMIC_RELEASE);
}

static bool is_our_addr(uint64_t a)
{
    for (uint32_t b = 0; b < LANTERN_DISP_PLANE_BUFS; b++)
        if (a == buf_fw_addr(b)) return true;
    return false;
}

static void osal_check(void)
{
    uint32_t now = now_ms();
    if (now - g_check_ms < PL_CHECK_MS) return;
    g_check_ms = now;

    /* The table keeps one entry for every plane other than 6, so the firmware's planes 0xF..0x11
     * (all on layer 0x10, not ours) land there too. Only plane 0x15 with an address that is not
     * one of our buffers means the firmware put its own image on our layer. */
    if (gr_mode_now() != 1U) {
        lantern_log_printf("PLANE: firmware switched the graphics layer back to mode %u\n", (unsigned)gr_mode_now());
        g_mode_set = false;   /* not ours to switch back any more */
        begin_losing(LPLANE_WHY_MODE);
        return;
    }
    volatile uint8_t *fd = fw_desc();
    uint32_t fplane = *(volatile uint32_t *)(fd + 4);
    uint64_t faddr  = *(volatile uint64_t *)(fd + 8);
    if (fplane == S5II_DISP_PLANE_GR2 && !is_our_addr(faddr)) {
        lantern_log_printf("PLANE: firmware put 0x%llx on plane 0x15\n", (unsigned long long)faddr);
        begin_losing(LPLANE_WHY_TAKEN);
        return;
    }
    if (fplane != S5II_DISP_PLANE_GR2 && g_st.desc_shared++ < 4U)
        lantern_log_printf("PLANE: shared descriptor entry now plane=0x%x addr=0x%llx (not ours, ignored)\n",
                           (unsigned)fplane, (unsigned long long)faddr);

    uint8_t a = vote_and();
    uint8_t want19 = kern_disp_plane_slot19(PL_DISP, kern_broker_gr1_slot19_base());
    volatile uint8_t *t = votes_of(PL_DISP);
    bool bad = (a & PL_AND_MASK) != PL_AND_WANT || t[S5II_DISP_LAYER_VOTE_SLOT] != want19;
    if (!bad) {
        if (g_recover_tries && now - g_on_since_ms >= PL_RECOVER_RESET_MS) g_recover_tries = 0U;
        return;
    }
    for (uint32_t k = 0; k < S5II_DISP_LAYER_SLOTS; k++) {
        uint8_t v = t[k];
        bool blocks = (k == S5II_DISP_LAYER_VOTE_SLOT) ? (v != want19) : !(v & S5II_DISP_PLANE_VOTE_BIT);
        if (!blocks) continue;
        if (!(g_st.bad_slots & (1U << k)) || g_st.recasts < 8U)
            lantern_log_printf("PLANE: slot %u = 0x%02x blocks the plane (AND 0x%02x)\n",
                               (unsigned)k, (unsigned)v, (unsigned)a);
        g_st.bad_slots |= 1U << k;
        g_st.bad_vals[k] = v;
    }
    if (now - g_recast_ms >= 1000U) { g_recast_ms = now; g_recast_win = 0U; }
    if (++g_recast_win > PL_RECAST_MAX) {
        begin_losing(LPLANE_WHY_VOTES_CHG);
        return;
    }
    g_st.recasts++;
    (void)cast_votes(g_st.recasts <= 8U);
}

void kern_disp_plane_osal_service(void)
{
    uint32_t want = __atomic_load_n(&g_want, __ATOMIC_ACQUIRE);
    uint32_t st   = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    switch (st) {
        case LPLANE_OFF:
            if (want) osal_start();
            break;
        case LPLANE_ON:
            if (!want) { osal_stop(LPLANE_OFF); break; }
            if (__atomic_exchange_n(&g_vote_again, 0U, __ATOMIC_ACQ_REL))
                (void)cast_votes(true);
            osal_flip();
            osal_check();
            break;
        case LPLANE_LOSING:
            /* wait until the shell has repainted GR0, at most 200 ms */
            if (__atomic_load_n(&g_gr0_ready, __ATOMIC_ACQUIRE) || now_ms() - g_losing_ms > 200U)
                osal_stop(want ? LPLANE_LOST : LPLANE_OFF);
            break;
        case LPLANE_LOST:
            if (!want) {
                __atomic_store_n(&g_recover_want, 0U, __ATOMIC_RELEASE);
                __atomic_store_n(&g_state, LPLANE_OFF, __ATOMIC_RELEASE);
                break;
            }
            /* Only auto-recover after temporary vote blocks (LCD sleep / EVF switch),
             * never when the firmware put its own image on plane 0x15 or changed mode. */
            if (g_st.stop_reason == LPLANE_WHY_VOTES_CHG &&
                g_recover_tries < PL_RECOVER_MAX &&
                !__atomic_load_n(&g_recover_want, __ATOMIC_ACQUIRE)) {
                uint32_t now = now_ms();
                if (now - g_st.lost_ms >= PL_RECOVER_MS && now - g_check_ms >= 100U) {
                    g_check_ms = now;
                    uint8_t snap[S5II_DISP_LAYER_SLOTS];
                    volatile uint8_t *t = votes_of(PL_DISP);
                    for (uint32_t k = 0U; k < S5II_DISP_LAYER_SLOTS; k++) snap[k] = t[k];
                    out_is1_fn is1 = (out_is1_fn)S5II_DISP_OUTPUT_IS1_VA;
                    if (kern_disp_plane_votes_ready(snap, gr_mode_now(), (is1() & 0xFFU) != 0U)) {
                        g_recover_tries++;
                        __atomic_store_n(&g_recover_want, 1U, __ATOMIC_RELEASE);
                    }
                }
            }
            break;
        case LPLANE_FAILED:
            if (!want) {
                __atomic_store_n(&g_recover_want, 0U, __ATOMIC_RELEASE);
                __atomic_store_n(&g_state, LPLANE_OFF, __ATOMIC_RELEASE);
            }
            break;
        default:
            break;
    }
}

#else /* Host tests can supply a simulated LCD for the initial frame. */

static uint32_t *g_host_first_frame;

void kern_disp_plane_host_buffer(uint32_t *first_frame)
{
    g_host_first_frame = first_frame;
}

void kern_disp_plane_osal_service(void)
{
    uint32_t want = __atomic_load_n(&g_want, __ATOMIC_ACQUIRE);
    if (want && g_state == LPLANE_OFF) {
        if (g_host_first_frame) {
            g_st.stop_reason = LPLANE_WHY_NONE;
            g_front = 0;
            g_state = LPLANE_ON;
            return;
        }
        g_st.stop_reason = LPLANE_WHY_HOST;
        g_state = LPLANE_FAILED;
    } else if (!want && g_state != LPLANE_OFF) {
        g_front = -1;
        g_state = LPLANE_OFF;
    }
}

#endif

/* Slot 19 vote for display d: while Lightbulb owns plane 0x15 there, GR0 and the plane-6 layer
 * are off and GR2 is on; GR1 follows base (0xF3 hides it, 0xFF shows it). */
uint8_t kern_disp_plane_slot19(uint32_t d, uint8_t base)
{
    uint32_t st = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    if (d != PL_DISP || (st != LPLANE_STARTING && st != LPLANE_ON && st != LPLANE_LOSING))
        return base;
    uint8_t v = (uint8_t)((base & ~0x03U) | S5II_DISP_PLANE_VOTE_BIT);
    if (__atomic_load_n(&g_variant, __ATOMIC_ACQUIRE) & PL_VAR_VIDEO_OFF)
        v &= (uint8_t)~0x30U;   /* vote bits 4/5: the video layers */
    return v;
}

bool kern_disp_plane_owns(uint32_t d)
{
    uint32_t st = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    return d == PL_DISP && (st == LPLANE_STARTING || st == LPLANE_ON || st == LPLANE_LOSING);
}

/* ===================================================================== shell side */

bool kern_disp_plane_active(void)
{
    return __atomic_load_n(&g_state, __ATOMIC_ACQUIRE) == LPLANE_ON;
}

bool kern_disp_plane_requested(void) { return __atomic_load_n(&g_want, __ATOMIC_ACQUIRE) != 0U; }

static void mark_all_dirty(int s0, int s1)
{
    if (s0 < 0) s0 = 0;
    if (s1 > SRC_H) s1 = SRC_H;
    if (s0 >= s1) return;
    for (int b = 0; b < (int)LANTERN_DISP_PLANE_BUFS; b++) {
        memset(g_bd_rows[b] + s0, 1, (size_t)(s1 - s0));
        g_bd_any[b] = true;
    }
}

static void mark_all_dirty_rows(const uint8_t *dirty_rows)
{
    if (!dirty_rows) return;
    bool any = false;
    for (int y = 0; y < SRC_H; y++) {
        if (dirty_rows[y]) {
            for (int b = 0; b < (int)LANTERN_DISP_PLANE_BUFS; b++) g_bd_rows[b][y] = 1U;
            any = true;
        }
    }
    if (any) {
        for (int b = 0; b < (int)LANTERN_DISP_PLANE_BUFS; b++) g_bd_any[b] = true;
    }
}

static bool any_buffer_behind(void)
{
    for (int b = 0; b < (int)LANTERN_DISP_PLANE_BUFS; b++)
        if (g_bd_any[b]) return true;
    return false;
}

/* A buffer the shell may write now, or -1. Takes a posted, not yet shown buffer back. */
static int pick_buffer(void)
{
    uint32_t p = __atomic_load_n(&g_pending, __ATOMIC_ACQUIRE);
    if (p < LANTERN_DISP_PLANE_BUFS &&
        __atomic_compare_exchange_n(&g_pending, &p, PEND_NONE, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return (int)p;   /* never shown: free at once, and it is the newest */
    if (p != PEND_NONE) return -1;   /* a flip is in progress */
    int32_t f = g_front;
    uint32_t now = kern_time_ms();
    int best = -1;
    uint32_t best_age = 0;
    for (int b = 0; b < (int)LANTERN_DISP_PLANE_BUFS; b++) {
        if (b == f) continue;
        uint32_t age = now - g_released[b];
        if (g_released[b] != 0U && age < PL_REUSE_MS) continue;
        if (best < 0 || age > best_age) { best = b; best_age = age; }
    }
    return best;
}

static void kick(void) { kern_broker_osal_kick(); }

/* Brings one free buffer up to date with fb and posts it. False when no buffer was free in time. */
static bool present(const uint8_t *fb, bool may_wait)
{
    if (!any_buffer_behind()) return true;
    int b = pick_buffer();
    if (b < 0 && may_wait) {
        g_st.waits++;
        uint32_t t0 = kern_time_ms();
        while (b < 0 && kern_time_ms() - t0 < PL_WAIT_MS) {
            kick();
            kern_sleep_ms(1);
            if (!kern_disp_plane_active()) return false;
            b = pick_buffer();
        }
    }
    if (b < 0) { g_st.deferred++; return false; }
    uint64_t t0 = lantern_cntvct();
#ifndef LANTERN_HOST_TEST
    if (g_bd_any[b]) {
        int y = 0;
        while (y < SRC_H) {
            while (y < SRC_H && !g_bd_rows[b][y]) y++;
            if (y >= SRC_H) break;
            int r0 = y;
            while (y < SRC_H && g_bd_rows[b][y]) y++;
            kern_disp_plane_scale_rows((uint32_t *)buf_va((uint32_t)b), DST_W, fb, r0, y, true);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)fb;
#endif
    memset(g_bd_rows[b], 0, SRC_H);
    g_bd_any[b] = false;
    g_st.render_us = (uint32_t)((lantern_cntvct() - t0) / S5II_TICKS_PER_US);
    __atomic_store_n(&g_pending, (uint32_t)b, __ATOMIC_RELEASE);
    kick();
    return true;
}

static volatile bool g_plane_nonblock = false;
void kern_disp_plane_set_nonblock(bool nb) { __atomic_store_n(&g_plane_nonblock, nb, __ATOMIC_RELEASE); }

/* Called by kern_disp_commit with the source rows that changed, [s0, s1) */
void kern_disp_plane_commit(const uint8_t *fb, int s0, int s1)
{
    if (s0 < s1) mark_all_dirty(s0, s1);
    if (kern_disp_plane_active()) (void)present(fb, !__atomic_load_n(&g_plane_nonblock, __ATOMIC_ACQUIRE));
}

/* Split-band commit: rescales only contiguous runs of changed rows (7x faster for REC HUD!) */
void kern_disp_plane_commit_rows(const uint8_t *fb, const uint8_t *dirty_rows)
{
    mark_all_dirty_rows(dirty_rows);
    if (kern_disp_plane_active()) (void)present(fb, !__atomic_load_n(&g_plane_nonblock, __ATOMIC_ACQUIRE));
}

/* Shell tick: posts a frame a commit could not, and repaints GR0 before the plane lets go. */
void kern_disp_plane_tick(const uint8_t *fb)
{
    uint32_t st = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    if (st == LPLANE_ON) {
        uint32_t p = __atomic_load_n(&g_pending, __ATOMIC_ACQUIRE);
        if (p != PEND_NONE) kick();   /* make sure a posted frame goes up */
        else if (any_buffer_behind()) (void)present(fb, false);
    } else if (st == LPLANE_LOSING && !__atomic_load_n(&g_gr0_ready, __ATOMIC_ACQUIRE)) {
        kern_disp_repaint_port2_all();
        __atomic_store_n(&g_gr0_ready, 1U, __ATOMIC_RELEASE);
        kick();
    } else if (st == LPLANE_LOST &&
               !__atomic_load_n(&g_plane_nonblock, __ATOMIC_ACQUIRE) &&
               kern_os_is_visible() && !kern_disp_is_game_owner() &&
               !kern_broker_req_pending() && kern_input_iso_confirm_ms() == 0U &&
               kern_input_expo_busy_ms() == 0U &&
               __atomic_exchange_n(&g_recover_want, 0U, __ATOMIC_ACQ_REL)) {
        int rrc = kern_disp_plane_set(true);
        lantern_log_printf("PLANE: auto-recover after LCD wake rc=%d (try %u/%u)\n",
                           rrc, (unsigned)g_recover_tries, (unsigned)PL_RECOVER_MAX);
    }
}

static bool wait_state(uint32_t ms, bool for_on)
{
    uint32_t t0 = kern_time_ms();
    for (;;) {
        kick();
        uint32_t st = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
        if (for_on && st != LPLANE_OFF && st != LPLANE_STARTING) return true;
        if (!for_on && st == LPLANE_OFF) return true;
        if (kern_time_ms() - t0 >= ms) return false;
        kern_sleep_ms(1);
    }
}

int kern_disp_plane_set(bool on)
{
    const uint8_t *fb = kern_disp_get_backbuf();
    if (on) {
        uint32_t st = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
        if (g_want && (st == LPLANE_ON || st == LPLANE_STARTING)) return 0;
        if (kern_disp_own_requested()) {
            g_st.stop_reason = LPLANE_WHY_BUSY;
            return -16;
        }
        if (g_want) {   /* LOST or FAILED: let it go back to OFF first */
            __atomic_store_n(&g_want, 0U, __ATOMIC_RELEASE);
            (void)wait_state(PL_STOP_MS, false);
        }
        pal_load();
        for (int b = 0; b < (int)LANTERN_DISP_PLANE_BUFS; b++) {
            memset(g_bd_rows[b], 1, SRC_H);
            g_bd_any[b] = true;
            g_released[b] = 0U;
        }
        g_pending = PEND_NONE;
        g_st.flips = g_st.recasts = g_st.waits = g_st.deferred = 0U;
        g_st.bad_slots = g_st.desc_shared = g_st.lost_ms = 0U;
        memset(g_st.bad_vals, 0, sizeof(g_st.bad_vals));
        /* buffer 0 goes on screen first: it must hold the picture before the descriptor names it */
#ifdef LANTERN_HOST_TEST
        uint32_t *first = g_host_first_frame;
#else
        uint32_t *first = (uint32_t *)buf_va(0);
#endif
        if (fb && first) {
            kern_disp_plane_scale_rows(first, DST_W, fb, 0, SRC_H, true);
#ifndef LANTERN_HOST_TEST
            __asm__ volatile("dsb sy" ::: "memory");
#endif
            memset(g_bd_rows[0], 0, SRC_H);
            g_bd_any[0] = false;
        }
        __atomic_store_n(&g_want, 1U, __ATOMIC_RELEASE);
        if (!wait_state(PL_START_MS, true)) {
            lantern_log_printf("PLANE: start timed out\n");
            g_st.stop_reason = LPLANE_WHY_TIMEOUT;
            __atomic_store_n(&g_want, 0U, __ATOMIC_RELEASE);
            (void)wait_state(PL_STOP_MS, false);
            return -110;
        }
        uint32_t now = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
        if (now != LPLANE_ON) {
            int why = (int)g_st.stop_reason;
            __atomic_store_n(&g_want, 0U, __ATOMIC_RELEASE);
            (void)wait_state(PL_STOP_MS, false);
            return -(100 + why);
        }
        if (fb) (void)present(fb, true);   /* buffers 1 and 2 catch up */
        return 0;
    }

    if (!g_want) return 0;
    g_recover_tries = 0U;
    __atomic_store_n(&g_recover_want, 0U, __ATOMIC_RELEASE);
    /* GR0 must hold the current picture before it is shown again */
    if (__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) == LPLANE_ON)
        kern_disp_repaint_port2_all();
    __atomic_store_n(&g_want, 0U, __ATOMIC_RELEASE);
    if (!wait_state(PL_STOP_MS, false)) {
        lantern_log_printf("PLANE: stop timed out (state %u)\n", (unsigned)g_state);
        return -110;
    }
    return 0;
}

/* Sets the test variant (v < 0 only reads it); the buffers are redrawn and the votes recast. */
int kern_disp_plane_variant(int v)
{
    if (v < 0) return (int)g_variant;
    uint32_t nv = (uint32_t)v % PL_VARIANTS;
    if (nv == g_variant) return (int)nv;
    __atomic_store_n(&g_variant, nv, __ATOMIC_RELEASE);
    lantern_log_printf("PLANE: test variant %u (alpha %s, video %s)\n", (unsigned)nv,
                       (nv & PL_VAR_ALPHA_INV) ? "inverted" : "normal",
                       (nv & PL_VAR_VIDEO_OFF) ? "off" : "on");
    pal_load();
    mark_all_dirty(0, SRC_H);
    __atomic_store_n(&g_vote_again, 1U, __ATOMIC_RELEASE);
    kick();
    const uint8_t *fb = kern_disp_get_backbuf();
    if (fb && kern_disp_plane_active()) (void)present(fb, true);
    return (int)nv;
}

void kern_disp_plane_status(lantern_disp_plane_status_t *out)
{
    if (!out) return;
    g_st.requested = g_want ? 1U : 0U;
    g_st.state     = (uint8_t)g_state;
    g_st.front     = (int8_t)g_front;
    g_st.variant   = (uint8_t)g_variant;
    for (uint32_t b = 0; b < LANTERN_DISP_PLANE_BUFS; b++) g_st.buf_addr[b] = buf_fw_addr(b);
#ifndef LANTERN_HOST_TEST
    volatile uint8_t *t = votes_of(PL_DISP);
    uint8_t a = 0xFF;
    for (uint32_t s = 0; s < S5II_DISP_LAYER_SLOTS; s++) { g_st.votes[s] = t[s]; a &= t[s]; }
    g_st.and_vote   = a;
    g_st.layer_mask = ((volatile uint32_t *)S5II_DISP_REQ_MASKS_VA)[PL_DISP];
    volatile uint8_t *fd = fw_desc();
    g_st.desc_plane = *(volatile uint32_t *)(fd + 4);
    g_st.desc_addr  = *(volatile uint64_t *)(fd + 8);
    g_st.desc_pitch = *(volatile uint32_t *)(fd + 0x10);
    g_st.desc_w     = *(volatile uint32_t *)(fd + 0x1C);
    g_st.desc_h     = *(volatile uint32_t *)(fd + 0x20);
#endif
    *out = g_st;
}

void kern_disp_plane_log(void)
{
    lantern_disp_plane_status_t s;
    kern_disp_plane_status(&s);
    if (s.lost_ms)
        lantern_log_printf("PLANE: let go at %u ms: AND=%02x table plane=0x%x addr=0x%llx blocking slots 0x%05x shared-entry hits %u\n",
                           (unsigned)s.lost_ms, (unsigned)s.lost_and, (unsigned)s.lost_plane,
                           (unsigned long long)s.lost_addr, (unsigned)s.bad_slots, (unsigned)s.desc_shared);
    lantern_log_printf("PLANE: want=%u state=%u why=%u rc=%d front=%d flips=%u repairs=%u waits=%u deferred=%u render=%uus hidepatch=%u pal=%s\n",
                       (unsigned)s.requested, (unsigned)s.state, (unsigned)s.stop_reason, (int)s.last_rc,
                       (int)s.front, (unsigned)s.flips, (unsigned)s.recasts, (unsigned)s.waits,
                       (unsigned)s.deferred, (unsigned)s.render_us, (unsigned)s.hide_patched,
                       g_pal_ok ? "live" : "built-in");
    lantern_log_printf("PLANE: LCD votes %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x AND=%02x mask=0x%x\n",
                       s.votes[0], s.votes[1], s.votes[2], s.votes[3], s.votes[4], s.votes[5], s.votes[6],
                       s.votes[7], s.votes[8], s.votes[9], s.votes[10], s.votes[11], s.votes[12], s.votes[13],
                       s.votes[14], s.votes[15], s.votes[16], s.votes[17], s.votes[18], s.votes[19],
                       (unsigned)s.and_vote, (unsigned)s.layer_mask);
    lantern_log_printf("PLANE: descriptor plane=0x%x addr=0x%llx pitch=%u %ux%u saved 9=%02x 16=%02x 18=%02x 19=%02x\n",
                       (unsigned)s.desc_plane, (unsigned long long)s.desc_addr, (unsigned)s.desc_pitch,
                       (unsigned)s.desc_w, (unsigned)s.desc_h, s.saved[0], s.saved[1], s.saved[2], s.saved[3]);
}

void kern_disp_plane_shutdown(void)
{
    (void)kern_disp_plane_set(false);
}
