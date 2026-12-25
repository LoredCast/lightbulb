/*
 * Lumix Lightbulb OS — Direct Internal Bayer RAW Video Recorder & Format Probe
 * (kernel/kern_raw_rec.c)
 *
 * Uses the Gate-G2-proven idle SRO0_P2M0/1 -> SRO0_PWCH0/1 parallel Bayer tap
 * WITHOUT touching live B2B0, SRO0_TOP, SENTOP, or IMX410 registers!
 *
 * Features:
 *   1. kern_raw_fmt_probe(): Self-restoring 1-frame hardware packing probe
 *      testing P2MCTL=0x300 (16b), 0x200 (12b packed, PWDW=1/0), 0x000 (8b)
 *      -> \DATA\RAWFMT.TXT (+ \DATA\RAW12P.BIN if 12-bit packed succeeds).
 *   2. kern_raw_record(): Multi-frame Direct Bayer RAW recorder supporting:
 *      - STREAM mode: ping-pong SRO0 DMA banks + pure-integer ARM64 encoding
 *        + async non-blocking 4 MiB dfs_write() via OSAL Broker (V30-ready!).
 *      - BURST mode: max-FPS consecutive DDR capture into up to 60 MiB ring,
 *        then encode & flush in 4 MiB chunks to SD (works on ANY SD card!).
 *      - Hardware aspect crop on SRO0_P2M0/1 (FULL / 16:9 / 2.39:1 / 1080P)
 *        preserving even crop offsets (strict RGGB CFA phase invariance).
 *      - Self-describing S5RV v1 append-only container (\DATA\RAWnnn.BIN + .TXT).
 */

#include "lb_ssd.h"
#include "lb_sensor.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lb_raw_monitor.h"
#include "lantern_raw.h"
#include "kern_ltc.h"
#include "kern_audio_dsp.h"
#include "s5raw2_codec.h"
#include "s5rv_cadence.h"

/* The recorder task owns this queue. Only band zero and the sensor wait
 * run on that task. Worker tasks must never submit or retire writes. */
typedef struct async_writer async_writer_t;
static async_writer_t *stream_writer;
static void service_stream_writer(void);

static uint8_t *g_raw_pool     = NULL;
static size_t   g_raw_pool_cap = 0;
static char    *g_raw_txt      = NULL;
static size_t   g_raw_txt_cap  = 0;
static uint64_t g_last_keepalive_tick      = 0;
static uint64_t g_last_idle_keepalive_tick = 0;

void kern_raw_keepalive_tick(void)
{
#ifndef LANTERN_HOST_TEST
    if (!kern_os_is_visible()) return;
    uint64_t now = lantern_cntvct();
    if (now >= g_last_keepalive_tick + 3ULL * S5II_TICKS_PER_MS) {
        g_last_keepalive_tick = now;
        /* Hot-path: ONLY the <4 us 3-buffer sentinel HUD guard (zero broker waits, zero full-band scrubs!) */
        kern_disp_anti_clear_rec_hud();
    }
#endif
}

static void kern_raw_idle_keepalive_tick(void)
{
#ifndef LANTERN_HOST_TEST
    if (!kern_os_is_visible()) return;
    uint64_t now = lantern_cntvct();
    if (now >= g_last_idle_keepalive_tick + 5ULL * S5II_TICKS_PER_MS) {
        g_last_idle_keepalive_tick = now;
        kern_broker_disp_keep_gr1_hidden();
        kern_disp_plane_tick(kern_disp_get_backbuf());
        kern_disp_anti_clear_rec_idle();
    }
#endif
}

void kern_raw_rec_init(void *frame_pool, size_t frame_pool_bytes,
                       void *export_mem, size_t export_bytes)
{
    kern_ssd_init(frame_pool, frame_pool_bytes);
    g_raw_pool     = (uint8_t *)frame_pool;
    g_raw_pool_cap = frame_pool_bytes;
    g_raw_txt      = (char *)export_mem;
    g_raw_txt_cap  = export_bytes;
    s5rv_codec_init();
}

/* ===================== Multi-core frame encoding =====================
 * The encoder is CPU-bound (one Cortex-A53 needs ~62 ms for a 3K open-gate frame; 24p allows
 * 41.7 ms). The RTOS schedules tasks across cores 0-2, so two worker tasks encode row bands of
 * the frame while the recorder task encodes the first band. Rows are self-contained in the
 * Block-16 DPCM format, so the bands are moved together afterwards and the result is identical
 * to a one-core encode. Workers only touch the frame, the output buffer and the codec tables:
 * no DFS, OSAL or display calls. If they cannot be created, encoding stays on one core. */
#define ENC_WORKERS      2U
#define ENC_BANDS_MAX    (ENC_WORKERS + 1U)
#define ENC_SLICES_MAX  128U   /* 16-row jobs for oversampled 3K */

typedef struct {
    const uint8_t *raw, *right;
    bool words;
    bool unshifted;          /* RCM does the 16-to-12 shift instead of P2M. */
    uint32_t       step;       /* Packed 12-bit or 16-bit container stride in bytes */
    uint32_t       offset;     /* bit-identical seam offset in SEN0/1 (2988) */
    uint32_t       crop_x;     /* even starting column in SEN0/1 */
    uint32_t       sen_y0;     /* starting sensor row for this batch */
    uint32_t       abs_y0;     /* absolute sensor row offset from vstart=32 (for IMX410 PDAF phase) */
    bool           down2x;     /* false = Full 6K 1x1, true = 6K->3K 2x2 Bayer average + PDAF skip */
} enc_sen_src_t;

typedef struct {
    s5rv_codec_t codec;
    uint32_t     flags;
    const uint16_t *src;
    uint32_t     width, height, stride;
    /* Dynamic 64-row slice work-stealing (S5RAW 2 codecs) */
    bool         slice_mode;
    bool         fast_raw_mode;
    uint32_t     fast_row_bytes;
    bool         do_ivac;
    bool         sen_direct;
    enc_sen_src_t sen;
    uint32_t     nslices;
    uint32_t     slice_rows;
    size_t       slice_cap;
    uint16_t    *unpack;       /* one private 64-row tile per worker for packed / SEN-direct S5R2 */
    uint8_t     *out_base;
    size_t       slice_len[ENC_SLICES_MAX];
    /* Second pass over completed slices, into the unpublished writer ring. */
    uint8_t     *stage_base;
    size_t       stage_size;
    size_t       stage_off[ENC_SLICES_MAX];
    volatile uint32_t next_slice;
    /* Legacy 3-band static split (LOG6/7/8/9/LOSSLESS12) */
    uint32_t     nbands;
    uint32_t     y0[ENC_BANDS_MAX], y1[ENC_BANDS_MAX];
    uint8_t     *out[ENC_BANDS_MAX];
    size_t       cap[ENC_BANDS_MAX];
    size_t       len[ENC_BANDS_MAX];
    s5rv_exposure_stats_t st[ENC_BANDS_MAX];
    bool         want_stats;
    bool         packed;
} enc_job_t;

static enc_job_t         g_enc_job;
static volatile uint32_t g_enc_seq;                    /* job number posted by the recorder */
static uint32_t          g_enc_init_seq[ENC_WORKERS];  /* seq snapshot BEFORE tk_sta_tsk */
static volatile uint32_t g_enc_done[ENC_WORKERS];      /* job number each worker finished */
static volatile uint32_t g_enc_alive[ENC_WORKERS];
static volatile uint32_t g_enc_stop_w[ENC_WORKERS];
static volatile uint32_t g_enc_band_cpu[ENC_BANDS_MAX];/* physical core mask (MPIDR_EL1 & 3) */
static int32_t           g_enc_tid[ENC_WORKERS];
static int32_t           g_enc_main_tid;
static uint32_t          g_enc_workers;                /* 0 = one core */
static bool              g_enc_broken;                 /* a worker missed a frame: stay on one core */
static bool              g_enc_pool_poisoned;          /* a worker failed to exit cleanly: stay 1-core */
static uint64_t          g_enc_band_ticks[ENC_BANDS_MAX];
static uint32_t          g_enc_frames_mt;

static void accum_stats(s5rv_exposure_stats_t *dst, const s5rv_exposure_stats_t *add)
{
    for (uint32_t i = 0; i < 16U; i++) dst->hist16[i] += add->hist16[i];
    dst->sample_count  += add->sample_count;
    dst->clipped_count += add->clipped_count;
    if (add->peak_12b > dst->peak_12b) dst->peak_12b = add->peak_12b;
}

/* 16-bit storage with P2M shift 4 leaves twelve significant bits. */
typedef uint64_t sen_word_t __attribute__((may_alias));
static void sen_words_slice(const enc_sen_src_t *s, unsigned y0, unsigned rows,
                            uint16_t *dst, unsigned width, bool invalidate)
{
    unsigned first = s->sen_y0 + y0;
    unsigned left = s->offset - s->crop_x;
    if (left > width) left = width;
    for (unsigned side = 0; side < 2; ++side) {
        const uint8_t *base = (side ? s->right : s->raw) + (size_t)first*s->step;
        unsigned n = side ? width-left : left;
        if (!n) continue;
#ifndef LANTERN_HOST_TEST
        if (invalidate) lantern_dc_ivac_range((uintptr_t)base, (size_t)rows*s->step);
#else
        (void)invalidate;
#endif
        const uint16_t *src = (const uint16_t *)base + (side ? 0 : s->crop_x);
        uint16_t *d = dst + (side ? left : 0);
        for (unsigned i = 0; i < rows; ++i, d += width) {
            const uint16_t *a = src + (size_t)i*(s->step/2);
            unsigned k = 0;
            if (!(((uintptr_t)a | (uintptr_t)d) & 7U)) {
                for (; k+32 <= n; k+=32) {
                    if (k+192 < n) __builtin_prefetch(a+k+192, 0, 3);
                    for (unsigned j=0; j<32; j+=4)
                        *(sen_word_t *)(d+k+j) = (*(const sen_word_t *)(a+k+j) << 4) & 0xfff0fff0fff0fff0ULL;
                }
            }
            for (; k<n; ++k) d[k] = a[k] << 4;
        }
    }
}

/* P2M 12P_S4_DW0 writes two little-endian 12-bit samples per three
 * bytes. Expand only this slice to the left-aligned S5R2 encoder input. */
static void unpack_dma_slice(const uint8_t *src, size_t stride, uint16_t *dst,
                             unsigned width, unsigned rows)
{
    for (unsigned y = 0; y < rows; ++y) {
        const uint8_t *p = src + y * stride;
        for (unsigned x = 0; x < width; x += 2, p += 3) {
            *dst++ = (uint16_t)((p[0] << 4) | (p[1] << 12));
            *dst++ = (uint16_t)((p[1] & 0xf0U) | (p[2] << 8));
        }
    }
}

/* Fast strictly-aligned GPR 12-bit packed unpack: 8 pixels (12 B = 3 x uint32_t) -> 4 x uint32_t. */
static inline void unpack_12b_span(const uint8_t *restrict p, uint16_t *restrict dst, uint32_t npix)
{
    if ((((uintptr_t)p | (uintptr_t)dst) & 3U) == 0U) {
        uint32_t n8 = npix >> 3;
        const uint32_t *p32 = (const uint32_t *)p;
        uint32_t *d32 = (uint32_t *)dst;
        for (uint32_t i = 0; i < n8; ++i, p32 += 3, d32 += 4) {
            __builtin_prefetch(p32 + 48, 0, 0);
            uint32_t w0 = p32[0], w1 = p32[1], w2 = p32[2];
            uint32_t p0 = (w0 & 0xFFFU) << 4;
            uint32_t p1 = ((w0 >> 12) & 0xFFFU) << 4;
            uint32_t p2 = (((w0 >> 24) | (w1 << 8)) & 0xFFFU) << 4;
            uint32_t p3 = ((w1 >> 4) & 0xFFFU) << 4;
            uint32_t p4 = ((w1 >> 16) & 0xFFFU) << 4;
            uint32_t p5 = (((w1 >> 28) | (w2 << 4)) & 0xFFFU) << 4;
            uint32_t p6 = ((w2 >> 8) & 0xFFFU) << 4;
            uint32_t p7 = ((w2 >> 20) & 0xFFFU) << 4;
            d32[0] = p0 | (p1 << 16);
            d32[1] = p2 | (p3 << 16);
            d32[2] = p4 | (p5 << 16);
            d32[3] = p6 | (p7 << 16);
        }
        p   = (const uint8_t *)p32;
        dst = (uint16_t *)d32;
        npix &= 7U;
    }
    for (uint32_t rem = npix; rem >= 2U; rem -= 2U, p += 3) {
        *dst++ = (uint16_t)((p[0] << 4) | (p[1] << 12));
        *dst++ = (uint16_t)((p[1] & 0xf0U) | (p[2] << 8));
    }
}

/* Zero-copy 3-core direct unpack from dual SEN 0/1 + SEN 2/3 packed buffers (Full 6K 1x1). */
static void unpack_sen_dual_slice(const enc_sen_src_t *s, uint32_t sy0, uint32_t rows,
                                  uint16_t *dst, uint32_t width, bool do_ivac)
{
    const uint32_t row0 = s->sen_y0 + sy0;
    const uint8_t *base_l = s->raw + (size_t)row0 * s->step;
    const uint8_t *base_r = s->right + (size_t)row0 * s->step;
#ifndef LANTERN_HOST_TEST
    if (do_ivac) {
        lantern_dc_ivac_range((uintptr_t)base_l, (size_t)rows * s->step);
        lantern_dc_ivac_range((uintptr_t)base_r, (size_t)rows * s->step);
    }
#else
    (void)do_ivac;
#endif
    const uint32_t left_px = (s->offset > s->crop_x) ? (s->offset - s->crop_x) : 0U;
    const uint32_t l_take  = (left_px < width) ? left_px : width;
    const uint32_t r_take  = width - l_take;
    const size_t   l_off   = (size_t)s->crop_x * 3U / 2U;
    for (uint32_t y = 0; y < rows; ++y) {
        const uint8_t *pl = base_l + (size_t)y * s->step + l_off;
        unpack_12b_span(pl, dst, l_take);
        dst += l_take;
        const uint8_t *pr = base_r + (size_t)y * s->step;
        unpack_12b_span(pr, dst, r_take);
        dst += r_take;
    }
}

/* Each 48-bit window contains RG RG or GB GB. Mask out alternating
 * 12-bit samples, add the two rows in 24-bit lanes, then fold the two
 * horizontal neighbours with a shifted add. Keep the low 14 bits for
 * the rounded mean. Max sum is 4 * 4095, so no carry crosses a lane. */
#ifndef LANTERN_HOST_TEST
extern void lb_down2x_pdaf0_codes_a64(const uint64_t *top, const uint64_t *bot, uint32_t *dst, uint32_t pairs2);
extern void lb_down2x_pdaf0_lin16_a64(const uint64_t *top, const uint64_t *bot, uint32_t *dst, uint32_t pairs2);
extern void lb_down2x_pdaf0_lut12_a64(const uint64_t *top, const uint64_t *bot, uint32_t *dst, uint32_t pairs2, const uint16_t *lut12);
extern void lb_fast_copy_w4_a64(void *dst, const void *src, size_t nbytes);
extern void lb_fast_copy_nt_a64(void *dst, const void *src, size_t nbytes);
extern void lb_hw12p_to_log10_a64(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint16_t *lut10);
extern void lb_hw12p_to_log8_a64(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint8_t *lut);
extern void lb_hw12p_to_log7_a64(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint8_t *lut);
extern void lb_hw12p_to_log6_a64(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint8_t *lut);
#endif

static inline uint32_t hw12p_read_px(const uint8_t *row, uint32_t x)
{
    const uint8_t *p = row + (x >> 1) * 3U;
    if ((x & 1U) == 0U) return (uint32_t)p[0] | (((uint32_t)p[1] & 0x0FU) << 8);
    return ((uint32_t)p[1] >> 4) | ((uint32_t)p[2] << 4);
}

static void hw12p_to_log10_n8(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint16_t *lut10)
{
    if (!n8) return;
#ifndef LANTERN_HOST_TEST
    if (((uintptr_t)src & 1U) == 0U) {
        lb_hw12p_to_log10_a64(src, dst, n8, lut10);
        return;
    }
#endif
    for (uint32_t i = 0; i < n8; i++, src += 12U, dst += 10U) {
        uint32_t w0 = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
        uint32_t w1 = (uint32_t)src[4] | ((uint32_t)src[5] << 8) | ((uint32_t)src[6] << 16) | ((uint32_t)src[7] << 24);
        uint32_t w2 = (uint32_t)src[8] | ((uint32_t)src[9] << 8) | ((uint32_t)src[10] << 16) | ((uint32_t)src[11] << 24);
        uint64_t lo = (uint64_t)lut10[w0 & 0xFFFU]
                    | ((uint64_t)lut10[(w0 >> 12) & 0xFFFU] << 10)
                    | ((uint64_t)lut10[((w0 >> 24) | (w1 << 8)) & 0xFFFU] << 20)
                    | ((uint64_t)lut10[(w1 >> 4) & 0xFFFU] << 30);
        uint64_t hi = (uint64_t)lut10[(w1 >> 16) & 0xFFFU]
                    | ((uint64_t)lut10[((w1 >> 28) | (w2 << 4)) & 0xFFFU] << 10)
                    | ((uint64_t)lut10[(w2 >> 8) & 0xFFFU] << 20)
                    | ((uint64_t)lut10[w2 >> 20] << 30);
        dst[0] = (uint8_t)(lo);
        dst[1] = (uint8_t)(lo >> 8);
        dst[2] = (uint8_t)(lo >> 16);
        dst[3] = (uint8_t)(lo >> 24);
        dst[4] = (uint8_t)(lo >> 32);
        dst[5] = (uint8_t)(hi);
        dst[6] = (uint8_t)(hi >> 8);
        dst[7] = (uint8_t)(hi >> 16);
        dst[8] = (uint8_t)(hi >> 24);
        dst[9] = (uint8_t)(hi >> 32);
    }
}

static void hw12p_to_log8_span(const uint8_t *src, uint8_t *dst, uint32_t npix, const uint8_t *lut)
{
    uint32_t n8 = npix >> 3;
#ifndef LANTERN_HOST_TEST
    if (n8 && (((uintptr_t)src & 1U) == 0U)) {
        lb_hw12p_to_log8_a64(src, dst, n8, lut);
        src += (size_t)n8 * 12U;
        dst += (size_t)n8 * 8U;
        npix &= 7U;
    } else
#endif
    {
        for (uint32_t i = 0; i < n8; i++, src += 12U, dst += 8U) {
            uint32_t w0 = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
            uint32_t w1 = (uint32_t)src[4] | ((uint32_t)src[5] << 8) | ((uint32_t)src[6] << 16) | ((uint32_t)src[7] << 24);
            uint32_t w2 = (uint32_t)src[8] | ((uint32_t)src[9] << 8) | ((uint32_t)src[10] << 16) | ((uint32_t)src[11] << 24);
            dst[0] = lut[w0 & 0xFFFU];
            dst[1] = lut[(w0 >> 12) & 0xFFFU];
            dst[2] = lut[((w0 >> 24) | (w1 << 8)) & 0xFFFU];
            dst[3] = lut[(w1 >> 4) & 0xFFFU];
            dst[4] = lut[(w1 >> 16) & 0xFFFU];
            dst[5] = lut[((w1 >> 28) | (w2 << 4)) & 0xFFFU];
            dst[6] = lut[(w2 >> 8) & 0xFFFU];
            dst[7] = lut[w2 >> 20];
        }
        npix &= 7U;
    }
    for (uint32_t i = 0; i + 2U <= npix; i += 2U, src += 3U, dst += 2U) {
        uint32_t a = (uint32_t)src[0] | (((uint32_t)src[1] & 0x0FU) << 8);
        uint32_t c = ((uint32_t)src[1] >> 4) | ((uint32_t)src[2] << 4);
        dst[0] = lut[a];
        dst[1] = lut[c];
    }
}

static void hw12p_to_log7_n8(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint8_t *lut)
{
    if (!n8) return;
#ifndef LANTERN_HOST_TEST
    if (((uintptr_t)src & 1U) == 0U) {
        lb_hw12p_to_log7_a64(src, dst, n8, lut);
        return;
    }
#endif
    for (uint32_t i = 0; i < n8; i++, src += 12U, dst += 7U) {
        uint32_t w0 = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
        uint32_t w1 = (uint32_t)src[4] | ((uint32_t)src[5] << 8) | ((uint32_t)src[6] << 16) | ((uint32_t)src[7] << 24);
        uint32_t w2 = (uint32_t)src[8] | ((uint32_t)src[9] << 8) | ((uint32_t)src[10] << 16) | ((uint32_t)src[11] << 24);
        uint64_t acc = (uint64_t)lut[w0 & 0xFFFU]
                     | ((uint64_t)lut[(w0 >> 12) & 0xFFFU] << 7)
                     | ((uint64_t)lut[((w0 >> 24) | (w1 << 8)) & 0xFFFU] << 14)
                     | ((uint64_t)lut[(w1 >> 4) & 0xFFFU] << 21)
                     | ((uint64_t)lut[(w1 >> 16) & 0xFFFU] << 28)
                     | ((uint64_t)lut[((w1 >> 28) | (w2 << 4)) & 0xFFFU] << 35)
                     | ((uint64_t)lut[(w2 >> 8) & 0xFFFU] << 42)
                     | ((uint64_t)lut[w2 >> 20] << 49);
        dst[0] = (uint8_t)(acc);
        dst[1] = (uint8_t)(acc >> 8);
        dst[2] = (uint8_t)(acc >> 16);
        dst[3] = (uint8_t)(acc >> 24);
        dst[4] = (uint8_t)(acc >> 32);
        dst[5] = (uint8_t)(acc >> 40);
        dst[6] = (uint8_t)(acc >> 48);
    }
}

static void hw12p_to_log6_n8(const uint8_t *src, uint8_t *dst, uint32_t n8, const uint8_t *lut)
{
    if (!n8) return;
#ifndef LANTERN_HOST_TEST
    if (((uintptr_t)src & 1U) == 0U) {
        lb_hw12p_to_log6_a64(src, dst, n8, lut);
        return;
    }
#endif
    for (uint32_t i = 0; i < n8; i++, src += 12U, dst += 6U) {
        uint32_t w0 = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
        uint32_t w1 = (uint32_t)src[4] | ((uint32_t)src[5] << 8) | ((uint32_t)src[6] << 16) | ((uint32_t)src[7] << 24);
        uint32_t w2 = (uint32_t)src[8] | ((uint32_t)src[9] << 8) | ((uint32_t)src[10] << 16) | ((uint32_t)src[11] << 24);
        uint64_t acc = (uint64_t)lut[w0 & 0xFFFU]
                     | ((uint64_t)lut[(w0 >> 12) & 0xFFFU] << 6)
                     | ((uint64_t)lut[((w0 >> 24) | (w1 << 8)) & 0xFFFU] << 12)
                     | ((uint64_t)lut[(w1 >> 4) & 0xFFFU] << 18)
                     | ((uint64_t)lut[(w1 >> 16) & 0xFFFU] << 24)
                     | ((uint64_t)lut[((w1 >> 28) | (w2 << 4)) & 0xFFFU] << 30)
                     | ((uint64_t)lut[(w2 >> 8) & 0xFFFU] << 36)
                     | ((uint64_t)lut[w2 >> 20] << 42);
        dst[0] = (uint8_t)(acc);
        dst[1] = (uint8_t)(acc >> 8);
        dst[2] = (uint8_t)(acc >> 16);
        dst[3] = (uint8_t)(acc >> 24);
        dst[4] = (uint8_t)(acc >> 32);
        dst[5] = (uint8_t)(acc >> 40);
    }
}

/* Single-pass zero-unpack encoder from SEN dual-pipe HW12P DMA rows directly into
 * stitched sequential HW12P / LOG8_RAW / LOG7_RAW / LOG6_RAW row bytes! */
static void fast_raw_encode_sen_row(s5rv_codec_t codec, const enc_sen_src_t *s,
                                    uint32_t y, uint32_t width, uint8_t *dst)
{
    const uint32_t row     = s->sen_y0 + y;
    const uint32_t left_px = (s->offset > s->crop_x) ? (s->offset - s->crop_x) : 0U;
    const uint32_t l_take  = (left_px < width) ? left_px : width;
    const uint32_t r_take  = width - l_take;
    const uint8_t *pl      = s->raw + (size_t)row * s->step + ((size_t)s->crop_x * 3U) / 2U;
    const uint8_t *pr      = s->right + (size_t)row * s->step;

    if (codec == S5RV_CODEC_HW12P) {
        size_t lb = ((size_t)l_take * 3U) / 2U;
        size_t rb = ((size_t)r_take * 3U) / 2U;
#ifndef LANTERN_HOST_TEST
        if (lb) lb_fast_copy_nt_a64(dst, pl, lb);
        if (rb) lb_fast_copy_nt_a64(dst + lb, pr, rb);
#else
        if (lb) memcpy(dst, pl, lb);
        if (rb) memcpy(dst + lb, pr, rb);
#endif
        return;
    }

    if (codec == S5RV_CODEC_LOG10_RAW) {
        const uint16_t *lut10 = s5rv_codec_pwl10_lut();
        uint32_t l_n8  = l_take >> 3;
        uint32_t l_rem = l_take & 7U;
        uint32_t l_pos = l_n8 * 8U;
        if (l_n8) {
            hw12p_to_log10_n8(pl, dst, l_n8, lut10);
            dst += (size_t)l_n8 * 10U;
        }
        if (l_rem >= 4U) {
            const uint8_t *pt = pl + ((size_t)l_pos * 3U) / 2U;
            uint64_t acc = (uint64_t)lut10[hw12p_read_px(pt, 0U)]
                         | ((uint64_t)lut10[hw12p_read_px(pt, 1U)] << 10)
                         | ((uint64_t)lut10[hw12p_read_px(pt, 2U)] << 20)
                         | ((uint64_t)lut10[hw12p_read_px(pt, 3U)] << 30);
            dst[0] = (uint8_t)(acc);
            dst[1] = (uint8_t)(acc >> 8);
            dst[2] = (uint8_t)(acc >> 16);
            dst[3] = (uint8_t)(acc >> 24);
            dst[4] = (uint8_t)(acc >> 32);
            dst   += 5U;
            l_pos += 4U;
            l_rem -= 4U;
        }
        uint32_t r_pos = 0U;
        if (l_rem) {
            /* Bridge the single 4-pixel (40-bit) group straddling the SEN seam */
            const uint8_t *pt = pl + ((size_t)l_pos * 3U) / 2U;
            uint64_t acc = 0ULL;
            uint32_t sh  = 0U;
            uint32_t cnt = 0U;
            for (uint32_t i = 0; i < l_rem; i++, sh += 10U, cnt++) {
                acc |= ((uint64_t)lut10[hw12p_read_px(pt, i)] << sh);
            }
            uint32_t need_r = 4U - l_rem;
            if (need_r > r_take) need_r = r_take;
            for (uint32_t i = 0; i < need_r; i++, sh += 10U, cnt++) {
                acc |= ((uint64_t)lut10[hw12p_read_px(pr, i)] << sh);
            }
            r_pos = need_r;
            uint32_t nb = (cnt == 4U) ? 5U : ((sh + 7U) >> 3);
            for (uint32_t i = 0; i < nb; i++) dst[i] = (uint8_t)(acc >> (i * 8U));
            dst += nb;
        }
        /* Align dst to 4 bytes before the right-half ASM loop! Since 4 px -> 5 B
         * (5 == 1 mod 4), peeling 1..3 four-pixel groups restores 4-byte alignment
         * so 99.5% of the right half hits the full PRFM + STNP fast path instead of STRB. */
        while (((uintptr_t)dst & 3U) != 0U && r_pos + 4U <= r_take) {
            const uint8_t *pr_cur = pr + ((size_t)r_pos * 3U) / 2U;
            uint64_t acc = (uint64_t)lut10[hw12p_read_px(pr_cur, 0U)]
                         | ((uint64_t)lut10[hw12p_read_px(pr_cur, 1U)] << 10)
                         | ((uint64_t)lut10[hw12p_read_px(pr_cur, 2U)] << 20)
                         | ((uint64_t)lut10[hw12p_read_px(pr_cur, 3U)] << 30);
            dst[0] = (uint8_t)(acc);
            dst[1] = (uint8_t)(acc >> 8);
            dst[2] = (uint8_t)(acc >> 16);
            dst[3] = (uint8_t)(acc >> 24);
            dst[4] = (uint8_t)(acc >> 32);
            dst   += 5U;
            r_pos += 4U;
        }
        uint32_t r_left = r_take - r_pos;
        uint32_t r_n8   = r_left >> 3;
        if (r_n8) {
            const uint8_t *pr_cur = pr + ((size_t)r_pos * 3U) / 2U;
            hw12p_to_log10_n8(pr_cur, dst, r_n8, lut10);
            dst   += (size_t)r_n8 * 10U;
            r_pos += r_n8 * 8U;
        }
        while (r_pos + 4U <= r_take) {
            const uint8_t *pr_cur = pr + ((size_t)r_pos * 3U) / 2U;
            uint64_t acc = (uint64_t)lut10[hw12p_read_px(pr_cur, 0U)]
                         | ((uint64_t)lut10[hw12p_read_px(pr_cur, 1U)] << 10)
                         | ((uint64_t)lut10[hw12p_read_px(pr_cur, 2U)] << 20)
                         | ((uint64_t)lut10[hw12p_read_px(pr_cur, 3U)] << 30);
            dst[0] = (uint8_t)(acc);
            dst[1] = (uint8_t)(acc >> 8);
            dst[2] = (uint8_t)(acc >> 16);
            dst[3] = (uint8_t)(acc >> 24);
            dst[4] = (uint8_t)(acc >> 32);
            dst   += 5U;
            r_pos += 4U;
        }
        if (r_pos < r_take) {
            uint64_t acc = 0ULL;
            uint32_t sh  = 0U;
            for (uint32_t i = r_pos; i < r_take; i++, sh += 10U) {
                acc |= ((uint64_t)lut10[hw12p_read_px(pr, i)] << sh);
            }
            uint32_t nb = (sh + 7U) >> 3;
            for (uint32_t i = 0; i < nb; i++) dst[i] = (uint8_t)(acc >> (i * 8U));
        }
        return;
    }

    const uint8_t *lut = s5rv_codec_pwl_lut(codec);
    if (codec == S5RV_CODEC_LOG8_RAW) {
        if (l_take) hw12p_to_log8_span(pl, dst, l_take, lut);
        if (r_take) hw12p_to_log8_span(pr, dst + l_take, r_take, lut);
        return;
    }

    const uint32_t bits = (codec == S5RV_CODEC_LOG7_RAW) ? 7U : 6U;
    const uint32_t grp_bytes = bits; /* 8 px -> 7 B (LOG7) or 6 B (LOG6) */
    uint32_t l_n8  = l_take >> 3;
    uint32_t l_rem = l_take & 7U;
    if (l_n8) {
        if (bits == 7U) hw12p_to_log7_n8(pl, dst, l_n8, lut);
        else            hw12p_to_log6_n8(pl, dst, l_n8, lut);
        dst += (size_t)l_n8 * grp_bytes;
    }

    uint32_t r_pos = 0U;
    if (l_rem) {
        /* Bridge the single 8-pixel group straddling the SEN left/right seam */
        uint64_t acc = 0ULL;
        uint32_t sh  = 0U;
        uint32_t cnt = 0U;
        const uint8_t *pl_tail = pl + (size_t)l_n8 * 12U;
        for (uint32_t i = 0; i < l_rem; i++, sh += bits, cnt++) {
            acc |= ((uint64_t)lut[hw12p_read_px(pl_tail, i)] << sh);
        }
        uint32_t need_r = 8U - l_rem;
        if (need_r > r_take) need_r = r_take;
        for (uint32_t i = 0; i < need_r; i++, sh += bits, cnt++) {
            acc |= ((uint64_t)lut[hw12p_read_px(pr, i)] << sh);
        }
        r_pos = need_r;
        uint32_t nb = (cnt == 8U) ? grp_bytes : ((sh + 7U) >> 3);
        for (uint32_t i = 0; i < nb; i++) dst[i] = (uint8_t)(acc >> (i * 8U));
        dst += nb;
    }

    uint32_t r_left = r_take - r_pos;
    uint32_t r_n8   = r_left >> 3;
    if (r_n8) {
        const uint8_t *pr_cur = pr + ((size_t)r_pos * 3U) / 2U;
        if (bits == 7U) hw12p_to_log7_n8(pr_cur, dst, r_n8, lut);
        else            hw12p_to_log6_n8(pr_cur, dst, r_n8, lut);
        dst   += (size_t)r_n8 * grp_bytes;
        r_pos += r_n8 * 8U;
    }
    if (r_pos < r_take) {
        uint64_t acc = 0ULL;
        uint32_t sh  = 0U;
        for (uint32_t i = r_pos; i < r_take; i++, sh += bits) {
            acc |= ((uint64_t)lut[hw12p_read_px(pr, i)] << sh);
        }
        uint32_t nb = (sh + 7U) >> 3;
        for (uint32_t i = 0; i < nb; i++) dst[i] = (uint8_t)(acc >> (i * 8U));
    }
}

/* out_mode: 0 = linear 16-bit (val<<4), 1 = raw 12-bit code (0..4095),
 *           2 = 8 KiB lut12[val],       3 = 32 KiB lut[(sum+2)&0x3ffc]. */
static inline uint32_t mean_bayer_pair(uint64_t a, uint64_t b, int pdaf, const uint16_t *lut, int out_mode)
{
    const uint64_t mask = 0xfff000fffULL;
    uint64_t even = (a & mask) + (b & mask);
    uint64_t odd_a = (a >> 12) & mask, odd_b = (b >> 12) & mask;
    uint64_t odd = pdaf == 1 ? odd_b * 2 : pdaf == 2 ? odd_a * 2 : odd_a + odd_b;
    uint32_t lo = (uint32_t)(even + (even >> 24)) & 0x3fff;
    uint32_t hi = (uint32_t)(odd + (odd >> 24)) & 0x3fff;
    if (out_mode == 2) return (uint32_t)lut[(lo + 2U) >> 2] | ((uint32_t)lut[(hi + 2U) >> 2] << 16);
    if (out_mode == 3) return (uint32_t)lut[(lo + 2U) & 0x3ffcU] | ((uint32_t)lut[(hi + 2U) & 0x3ffcU] << 16);
    if (out_mode == 1) return ((lo + 2U) >> 2) | (((hi + 2U) >> 2) << 16);
    return (((lo | (hi << 16)) + 0x00020002U) << 2) & 0xfff0fff0U;
}

/* Six aligned words from two rows yield four values. No overread at
 * the seam. Odd columns on a masked blue row use only its clean mate. */
static inline __attribute__((always_inline)) void down2x_aligned(
        const uint32_t *restrict a, const uint32_t *restrict b, uint32_t *restrict d,
        uint32_t blocks, int pdaf, const uint16_t *lut, int out_mode)
{
    /* The 8-pixel guard places the left span 4 mod 8. Peel one
     * block, then process 16 input pixels from each row per iteration. */
    if (blocks && ((uintptr_t)a & 7U)) {
        uint64_t am = a[1], bm = b[1];
        d[0] = mean_bayer_pair(a[0] | (am << 32), b[0] | (bm << 32), pdaf, lut, out_mode);
        d[1] = mean_bayer_pair((am >> 16) | ((uint64_t)a[2] << 16),
                              (bm >> 16) | ((uint64_t)b[2] << 16), pdaf, lut, out_mode);
        a+=3; b+=3; d+=2; --blocks;
    }
    const sen_word_t *top = (const sen_word_t *)a;
    const sen_word_t *bot = (const sen_word_t *)b;
#ifndef LANTERN_HOST_TEST
    if (pdaf == 0 && blocks >= 2U && out_mode <= 2) {
        uint32_t pairs2 = blocks >> 1;
        if (out_mode == 1)      lb_down2x_pdaf0_codes_a64((const uint64_t *)top, (const uint64_t *)bot, d, pairs2);
        else if (out_mode == 2) lb_down2x_pdaf0_lut12_a64((const uint64_t *)top, (const uint64_t *)bot, d, pairs2, lut);
        else                    lb_down2x_pdaf0_lin16_a64((const uint64_t *)top, (const uint64_t *)bot, d, pairs2);
        top += (size_t)pairs2 * 3U;
        bot += (size_t)pairs2 * 3U;
        d   += (size_t)pairs2 * 4U;
        blocks &= 1U;
    }
#endif
    while (blocks >= 2U) {
        uint64_t a0 = top[0], a1 = top[1], a2 = top[2];
        uint64_t b0 = bot[0], b1 = bot[1], b2 = bot[2];
        d[0] = mean_bayer_pair(a0, b0, pdaf, lut, out_mode);
        d[1] = mean_bayer_pair((a0>>48)|(a1<<16), (b0>>48)|(b1<<16), pdaf, lut, out_mode);
        d[2] = mean_bayer_pair((a1>>32)|(a2<<32), (b1>>32)|(b2<<32), pdaf, lut, out_mode);
        d[3] = mean_bayer_pair(a2>>16, b2>>16, pdaf, lut, out_mode);
        top += 3; bot += 3; d += 4; blocks -= 2U;
    }
    if (blocks) {
        a = (const uint32_t *)top; b = (const uint32_t *)bot;
        uint64_t am = a[1], bm = b[1];
        d[0] = mean_bayer_pair(a[0] | (am << 32), b[0] | (bm << 32), pdaf, lut, out_mode);
        d[1] = mean_bayer_pair((am >> 16) | ((uint64_t)a[2] << 16),
                              (bm >> 16) | ((uint64_t)b[2] << 16), pdaf, lut, out_mode);
    }
}

/* Four packed pairs occupy 24 bytes. A crop of six sensor pixels starts
 * nine bytes into the left row and three into the right. A six-byte step
 * never fixes odd alignment. Reconstruct three words using aligned loads,
 * leaving the first and last pairs to the bounded scalar path. */
static inline __attribute__((always_inline)) void down2x_shifted(
        const uint8_t *pa, const uint8_t *pb, uint32_t *d, unsigned groups,
        unsigned shift, int pdaf, const uint16_t *lut, int mode)
{
    const sen_word_t *a = (const sen_word_t *)(pa - shift/8U);
    const sen_word_t *b = (const sen_word_t *)(pb - shift/8U);
    for (; groups; --groups, a += 3, b += 3, d += 4) {
        uint64_t a0 = (a[0] >> shift) | (a[1] << (64U-shift));
        uint64_t a1 = (a[1] >> shift) | (a[2] << (64U-shift));
        uint64_t a2 = (a[2] >> shift) | (a[3] << (64U-shift));
        uint64_t b0 = (b[0] >> shift) | (b[1] << (64U-shift));
        uint64_t b1 = (b[1] >> shift) | (b[2] << (64U-shift));
        uint64_t b2 = (b[2] >> shift) | (b[3] << (64U-shift));
        d[0] = mean_bayer_pair(a0, b0, pdaf, lut, mode);
        d[1] = mean_bayer_pair((a0>>48)|(a1<<16), (b0>>48)|(b1<<16), pdaf, lut, mode);
        d[2] = mean_bayer_pair((a1>>32)|(a2<<32), (b1>>32)|(b2<<32), pdaf, lut, mode);
        d[3] = mean_bayer_pair(a2>>16, b2>>16, pdaf, lut, mode);
    }
}

static inline void down2x_span(const uint8_t *restrict pa, const uint8_t *restrict pb,
                               uint16_t *restrict dst, uint32_t out_pairs, int pdaf_mode,
                               const uint16_t *lut, int out_mode)
{
    if ((((uintptr_t)pa | (uintptr_t)pb | (uintptr_t)dst) & 3U) == 0U) {
        uint32_t q2 = out_pairs >> 1;
        const uint32_t *a32 = (const uint32_t *)pa;
        const uint32_t *b32 = (const uint32_t *)pb;
        uint32_t *d32 = (uint32_t *)dst;
        /* Keep the mode dispatch outside the packed-pixel loop. */
        if (out_mode == 1) {
            if (!pdaf_mode) down2x_aligned(a32,b32,d32,q2,0,NULL,1);
            else if (pdaf_mode==1) down2x_aligned(a32,b32,d32,q2,1,NULL,1);
            else down2x_aligned(a32,b32,d32,q2,2,NULL,1);
        } else if (out_mode == 2) {
            if (!pdaf_mode) down2x_aligned(a32,b32,d32,q2,0,lut,2);
            else if (pdaf_mode==1) down2x_aligned(a32,b32,d32,q2,1,lut,2);
            else down2x_aligned(a32,b32,d32,q2,2,lut,2);
        } else if (out_mode == 3) {
            if (!pdaf_mode) down2x_aligned(a32,b32,d32,q2,0,lut,3);
            else if (pdaf_mode==1) down2x_aligned(a32,b32,d32,q2,1,lut,3);
            else down2x_aligned(a32,b32,d32,q2,2,lut,3);
        } else {
            if (!pdaf_mode) down2x_aligned(a32,b32,d32,q2,0,NULL,0);
            else if (pdaf_mode==1) down2x_aligned(a32,b32,d32,q2,1,NULL,0);
            else down2x_aligned(a32,b32,d32,q2,2,NULL,0);
        }
        pa += q2 * 12U;
        pb += q2 * 12U;
        dst += q2 * 4U;
        out_pairs &= 1U;
    }
    /* Both sensor rows have the same 64-byte-aligned stride. Peel two
     * pairs to keep even the rounded-down load inside the source span.
     * Reserve two at the end for the final lookahead word. */
    if (out_pairs >= 8U && ((uintptr_t)pa & 1U) && !((uintptr_t)dst & 3U) &&
        !(((uintptr_t)pa ^ (uintptr_t)pb) & 7U)) {
        for (unsigned k = 0; k < 2; ++k) {
            uint64_t a = 0, b = 0;
            for (unsigned i = 0; i < 6; ++i) {
                a |= (uint64_t)*pa++ << (8*i);
                b |= (uint64_t)*pb++ << (8*i);
            }
            uint32_t pair = mean_bayer_pair(a,b,pdaf_mode,lut,out_mode);
            *dst++ = (uint16_t)pair;
            *dst++ = (uint16_t)(pair >> 16);
        }
        out_pairs -= 2U;
        unsigned groups = (out_pairs - 2U) / 4U;
        /* Constant shifts let the AArch64 compiler use EXTR. */
        /* Most rows have no masked pixels. Specialize those two hot
         * cases so quantization and PDAF decisions stay out of the loop. */
#define REDUCE_SHIFT(n) case n: { \
            uint32_t *d = (uint32_t *)dst; \
            if (!pdaf_mode && out_mode == 1) down2x_shifted(pa,pb,d,groups,8U*n,0,NULL,1); \
            else if (!pdaf_mode && out_mode == 2) down2x_shifted(pa,pb,d,groups,8U*n,0,lut,2); \
            else down2x_shifted(pa,pb,d,groups,8U*n,pdaf_mode,lut,out_mode); \
            break; \
        }
        switch ((uintptr_t)pa & 7U) {
            REDUCE_SHIFT(1)
            REDUCE_SHIFT(3)
            REDUCE_SHIFT(5)
            REDUCE_SHIFT(7)
        }
#undef REDUCE_SHIFT
        pa += groups * 24U;
        pb += groups * 24U;
        dst += groups * 8U;
        out_pairs -= groups * 4U;
    }
    /* The seam can leave a single unaligned pair. Only read its six bytes. */
    for (; out_pairs; --out_pairs, pa+=6, pb+=6, dst+=2) {
        uint64_t a=0, b=0;
        for (unsigned i=0; i<6; ++i) {
            a |= (uint64_t)pa[i] << (8*i);
            b |= (uint64_t)pb[i] << (8*i);
        }
        uint32_t pair=mean_bayer_pair(a,b,pdaf_mode,lut,out_mode);
        dst[0]=(uint16_t)pair;
        dst[1]=(uint16_t)(pair>>16);
    }
}

#ifdef LANTERN_HOST_TEST
void kern_raw_host_reduce(const uint8_t *a, const uint8_t *b, uint16_t *dst, unsigned pairs,
                          int pdaf, const uint16_t *lut, int mode)
{
    down2x_span(a, b, dst, pairs, pdaf, lut, mode);
}
#endif

/* Fused 3-core 6K->3K oversampled 2x2 Bayer downscale directly from SEN 0/1 & SEN 2/3,
 * preserving exact RGGB phase and eliminating IMX410 PDAF Blue rows on the fly! */
static void down2x_sen_dual_slice(const enc_sen_src_t *s, uint32_t out_sy0, uint32_t out_rows,
                                  uint16_t *dst, uint32_t out_width, bool do_ivac, const uint16_t *lut)
{
    int out_mode = 0;
    const uint16_t *use_lut = NULL;
    if (lut == S5R2_LUT_RAW12) {
        out_mode = 1;
    } else if (lut) {
        const uint16_t *lut12_ptr = s5r2_active_enc12(lut);
        if (lut12_ptr) { out_mode = 2; use_lut = lut12_ptr; }
        else           { out_mode = 3; use_lut = lut; }
    }
    const uint32_t in_row0 = s->sen_y0 + out_sy0 * 2U;
    const uint32_t in_rows = out_rows * 2U;
    const uint8_t *base_l  = s->raw + (size_t)in_row0 * s->step;
    const uint8_t *base_r  = s->right + (size_t)in_row0 * s->step;
#ifndef LANTERN_HOST_TEST
    if (do_ivac) {
        lantern_dc_ivac_range((uintptr_t)base_l, (size_t)in_rows * s->step);
        lantern_dc_ivac_range((uintptr_t)base_r, (size_t)in_rows * s->step);
    }
#else
    (void)do_ivac;
#endif
    /* Align left span to a multiple of 4 input pixels using the >=84 px bit-identical overlap */
    const uint32_t in_w   = out_width * 2U;
    uint32_t left_in      = (s->offset > s->crop_x) ? (s->offset - s->crop_x) : 0U;
    uint32_t r_start_px   = 0U;
    if (left_in & 2U) { left_in += 2U; r_start_px = 2U; }
    if (left_in > in_w) left_in = in_w;
    const uint32_t l_pairs = left_in / 4U;           /* output RG/GbB pairs from SEN0/1 */
    const uint32_t r_pairs = (in_w - left_in) / 4U;  /* output RG/GbB pairs from SEN2/3 */
    const size_t   l_off   = (size_t)s->crop_x * 3U / 2U;
    const size_t   r_off   = (size_t)r_start_px * 3U / 2U;

    for (uint32_t oy = 0; oy < out_rows; oy += 2U) {
        const uint32_t iy = oy * 2U;
        const uint32_t abs_iy = s->abs_y0 + in_row0 + iy;
        /* Output even row (R, Gr): combines input rows iy and iy+2 */
        const uint8_t *la0 = base_l + (size_t)iy * s->step + l_off;
        const uint8_t *lb0 = base_l + (size_t)(iy + 2U) * s->step + l_off;
        const uint8_t *ra0 = base_r + (size_t)iy * s->step + r_off;
        const uint8_t *rb0 = base_r + (size_t)(iy + 2U) * s->step + r_off;
        uint16_t *out0 = dst + (size_t)oy * out_width;
        down2x_span(la0, lb0, out0, l_pairs, 0, use_lut, out_mode);
        down2x_span(ra0, rb0, out0 + l_pairs * 2U, r_pairs, 0, use_lut, out_mode);

        /* Output odd row (Gb, B): combines input rows iy+1 and iy+3, skipping IMX410 PDAF row! */
        int pdaf_mode = 0;
        if (((abs_iy + 1U) % 12U) == 5U) pdaf_mode = 1;
        else if (((abs_iy + 3U) % 12U) == 5U) pdaf_mode = 2;
        const uint8_t *la1 = base_l + (size_t)(iy + 1U) * s->step + l_off;
        const uint8_t *lb1 = base_l + (size_t)(iy + 3U) * s->step + l_off;
        const uint8_t *ra1 = base_r + (size_t)(iy + 1U) * s->step + r_off;
        const uint8_t *rb1 = base_r + (size_t)(iy + 3U) * s->step + r_off;
        uint16_t *out1 = dst + (size_t)(oy + 1U) * out_width;
        down2x_span(la1, lb1, out1, l_pairs, pdaf_mode, use_lut, out_mode);
        down2x_span(ra1, rb1, out1 + l_pairs * 2U, r_pairs, pdaf_mode, use_lut, out_mode);
    }
}

/* Transient 12-bit expansion fits in 12 KiB per core for 3K and 24 KiB
 * for 6K. Reuse the same two rows immediately instead of writing and
 * rereading a 372/744 KiB intermediate for every 64-row slice. */
static void fill_sen_pair(const void *ctx, uint32_t y, uint32_t width, uint16_t *pair)
{
    const enc_sen_src_t *sen = ctx;
    if (sen->words) sen_words_slice(sen, y, 2, pair, width, false);
    else if (sen->down2x) down2x_sen_dual_slice(sen, y, 2, pair, width, false, NULL);
    else unpack_sen_dual_slice(sen, y, 2, pair, width, false);
}

/* Each band has one owner. Aggregate once per job so the counters
 * never contend on the per-row path. The coordinator reads after join. */
typedef struct {
    const enc_sen_src_t *sen;
    uint64_t convert_ticks;
} sen_pair_timer_t;

static uint64_t g_cache_ticks[ENC_BANDS_MAX], g_convert_ticks[ENC_BANDS_MAX];

static bool timed_sen_pair(const void *ctx, uint32_t y, uint32_t width, uint16_t *pair, const uint16_t *lut)
{
    sen_pair_timer_t *timer = (sen_pair_timer_t *)ctx;
    uint64_t start = lantern_cntvct();
    bool codes = lut && timer->sen->down2x && !timer->sen->words;
    if (codes) down2x_sen_dual_slice(timer->sen,y,2,pair,width,false,lut);
    else fill_sen_pair(timer->sen, y, width, pair);
    timer->convert_ticks += lantern_cntvct() - start;
    return codes;
}

static unsigned sen_tile_rows(void)
{
    return s5r2_encode_pred() == S5R2_PRED_LEFT ? 2U : S5R2_SLICE_ROWS;
}

static void enc_copy_slices(enc_job_t *j)
{
    for (;;) {
        uint32_t i = __atomic_fetch_add(&j->next_slice, 1U, __ATOMIC_RELAXED);
        if (i >= j->nslices) return;
        const uint8_t *src = j->out_base + (size_t)i * j->slice_cap;
        size_t off = j->stage_off[i], len = j->slice_len[i];
        size_t first = j->stage_size - off;
        if (first > len) first = len;
#ifndef LANTERN_HOST_TEST
        lb_fast_copy_nt_a64(j->stage_base + off, src, first);
        if (first < len) lb_fast_copy_nt_a64(j->stage_base, src + first, len - first);
#else
        memcpy(j->stage_base + off, src, first);
        if (first < len) memcpy(j->stage_base, src + first, len - first);
#endif
    }
}

static void enc_run_band(uint32_t b)
{
    enc_job_t *j = &g_enc_job;
    if (j->stage_base) { enc_copy_slices(j); return; }
#ifndef LANTERN_HOST_TEST
    uint64_t mpidr = 0ULL;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    g_enc_band_cpu[b] |= (1U << (uint32_t)(mpidr & 3ULL));
#endif
    uint64_t t0 = lantern_cntvct();
    if (j->fast_raw_mode) {
        uint64_t cache_ticks = 0;
        size_t done_bytes = 0;
        const uint32_t base_y0 = j->y0[0];
        for (;;) {
            uint32_t s = __atomic_fetch_add(&j->next_slice, 1U, __ATOMIC_RELAXED);
            if (s >= j->nslices) break;
            uint32_t rel0 = s * j->slice_rows;
            uint32_t rel1 = rel0 + j->slice_rows;
            if (rel1 > j->height) rel1 = j->height;
            uint32_t sy0 = base_y0 + rel0;
            uint32_t sy1 = base_y0 + rel1;
#ifndef LANTERN_HOST_TEST
            if (j->do_ivac) {
                uint64_t cs = lantern_cntvct();
                size_t off = (size_t)(j->sen.sen_y0 + sy0) * j->sen.step;
                size_t len = (size_t)(sy1 - sy0) * j->sen.step;
                lantern_dc_ivac_range((uintptr_t)(j->sen.raw + off), len);
                lantern_dc_ivac_range((uintptr_t)(j->sen.right + off), len);
                cache_ticks += lantern_cntvct() - cs;
            }
#endif
            uint8_t *dst = j->out_base + (size_t)rel0 * j->fast_row_bytes;
            for (uint32_t y = sy0; y < sy1; y++, dst += j->fast_row_bytes) {
                fast_raw_encode_sen_row(j->codec, &j->sen, y, j->width, dst);
            }
            done_bytes += (size_t)(sy1 - sy0) * j->fast_row_bytes;
            if (b == 0U) service_stream_writer();
        }
        j->len[b] = done_bytes;
        g_cache_ticks[b] += cache_ticks;
    } else if (j->slice_mode) {
        sen_pair_timer_t timer = { &j->sen, 0 };
        uint64_t cache_ticks = 0;
        s5rv_exposure_stats_t st_acc;
        if (j->want_stats) memset(&st_acc, 0, sizeof(st_acc));
        const uint16_t k_ov = (uint16_t)((j->flags >> S5RV_FLAG_S5R2_K_SHIFT) & 0xFFFFU);
        for (;;) {
            uint32_t s = __atomic_fetch_add(&j->next_slice, 1U, __ATOMIC_RELAXED);
            if (s >= j->nslices) break;
            uint32_t sy0 = s * j->slice_rows;
            uint32_t sy1 = sy0 + j->slice_rows;
            if (sy1 > j->height) sy1 = j->height;
            uint8_t *sout = j->out_base + (size_t)s * j->slice_cap;
            s5rv_exposure_stats_t st_one;
            const uint16_t *src = j->src;
            uint32_t stride = j->stride;
            if (j->sen_direct && j->unpack) {
                unsigned tile_rows = sen_tile_rows();
                uint16_t *tile = j->unpack + (size_t)b * tile_rows * j->width;
                if (tile_rows == 2U) {
#ifndef LANTERN_HOST_TEST
                    if (j->do_ivac) {
                        uint64_t start = lantern_cntvct();
                        size_t step = (size_t)j->sen.step * (j->sen.down2x ? 2U : 1U);
                        uintptr_t left = (uintptr_t)j->sen.raw + (size_t)j->sen.sen_y0 * j->sen.step + sy0 * step;
                        lantern_dc_ivac_range(left, (sy1 - sy0) * step);
                        lantern_dc_ivac_range((uintptr_t)j->sen.right + (size_t)j->sen.sen_y0 * j->sen.step + sy0 * step, (sy1 - sy0) * step);
                        cache_ticks += lantern_cntvct() - start;
                    }
#endif
                    const enc_sen_src_t *in = &j->sen;
                    unsigned left = in->offset - in->crop_x;
                    unsigned split = (left+31U)&~31U;
                    if (in->words && !in->down2x && !(j->width & 15U) &&
                        !((in->crop_x | in->offset) & 3U) && split < j->width &&
                        in->crop_x+split <= in->step/2 && j->width-left <= in->step/2) {
                        size_t off = (size_t)in->sen_y0*in->step;
                        j->slice_len[s] = s5r2_encode_split12(j->codec, k_ov,
                            (const uint16_t *)(in->raw+off)+in->crop_x,
                            (const uint16_t *)(in->right+off)+(split-left), split, j->width,
                            sy0, sy1, in->step, sout, j->slice_cap, j->want_stats ? &st_one : NULL, b==0);
                    } else {
                        j->slice_len[s] = s5r2_encode_pairs(j->codec, k_ov, tile, j->width, sy0, sy1,
                            timed_sen_pair, &timer, sout, j->slice_cap, j->want_stats ? &st_one : NULL, b == 0U);
                    }
                    if (b == 0U) service_stream_writer();
                    if (j->want_stats && j->slice_len[s]) accum_stats(&st_acc, &st_one);
                    continue;
                }
                if (j->sen.words) {
                    sen_words_slice(&j->sen, sy0, sy1 - sy0, tile, j->width, j->do_ivac);
                } else if (j->sen.down2x) {
                    down2x_sen_dual_slice(&j->sen, sy0, sy1 - sy0, tile, j->width, j->do_ivac, NULL);
                } else {
                    unpack_sen_dual_slice(&j->sen, sy0, sy1 - sy0, tile, j->width, j->do_ivac);
                }
                src = tile;
                stride = j->width * 2U;
                sy1 -= sy0;
                sy0 = 0;
            } else {
#ifndef LANTERN_HOST_TEST
                if (j->do_ivac) {
                    uint64_t start = lantern_cntvct();
                    lantern_dc_ivac_range((uintptr_t)((const uint8_t *)j->src + (size_t)sy0 * j->stride),
                                          (size_t)(sy1 - sy0) * j->stride);
                    cache_ticks += lantern_cntvct() - start;
                }
#endif
                if (j->unpack) {
                    uint16_t *tile = j->unpack + (size_t)b * S5R2_SLICE_ROWS * j->width;
                    unpack_dma_slice((const uint8_t *)src + (size_t)sy0 * stride, stride,
                                     tile, j->width, sy1 - sy0);
                    src = tile;
                    stride = j->width * 2U;
                    sy1 -= sy0;
                    sy0 = 0;
                }
            }
            j->slice_len[s] = s5r2_encode_rows(j->codec, k_ov, src, j->width, sy0, sy1, stride,
                                               sout, j->slice_cap,
                                               j->want_stats ? &st_one : NULL, b == 0U);
            if (b == 0U) service_stream_writer();
            if (j->want_stats && j->slice_len[s]) accum_stats(&st_acc, &st_one);
        }
        g_cache_ticks[b] += cache_ticks;
        g_convert_ticks[b] += timer.convert_ticks;
        if (j->want_stats) j->st[b] = st_acc;
    } else {
#ifndef LANTERN_HOST_TEST
        if (j->do_ivac) {
            lantern_dc_ivac_range((uintptr_t)((const uint8_t *)j->src + (size_t)j->y0[b] * j->stride),
                                  (size_t)(j->y1[b] - j->y0[b]) * j->stride);
        }
#endif
        j->len[b] = s5rv_codec_encode_rows(j->codec, j->flags, j->src, j->width, j->y0[b], j->y1[b], j->stride,
                                           j->out[b], j->cap[b], j->want_stats ? &j->st[b] : NULL, b == 0U);
    }
    uint64_t t1 = lantern_cntvct();
    g_enc_band_ticks[b] += (t1 > t0) ? (t1 - t0) : 0ULL;
}

#ifndef LANTERN_HOST_TEST
typedef int32_t (*enc_cre_tsk_fn)(const void *pk_ctsk);
typedef int32_t (*enc_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*enc_exd_tsk_fn)(void);
typedef int32_t (*enc_slp_tsk_fn)(int32_t tmout);
typedef int32_t (*enc_tid_fn)(int32_t tskid);
typedef int32_t (*enc_get_tid_fn)(void);
typedef int32_t (*enc_chg_pri_fn)(int32_t tskid, int32_t tskpri);
#define ENC_TK_CHG_PRI_VA  0x10F959440UL  /* svc #6 fn=0x80090200: tk_chg_pri(tskid, tskpri) */
#define ENC_TK_WUP_TSK_VA  0x10F959E60UL  /* svc 0x801C0100: tk_wup_tsk(tskid) */
#define ENC_TK_CAN_WUP_VA  0x10F959420UL  /* svc 0x801D0100: tk_can_wup(tskid), 0 = self */
#define ENC_TK_GET_TID_VA  0x10F959A40UL  /* svc 0x800D0000: tk_get_tid() */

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
} enc_T_CTSK;

static void enc_worker_entry(int32_t stacd, void *exinf)
{
    (void)exinf;
    uint32_t w = (uint32_t)stacd;
    /* Read the sequence snapshot captured BEFORE tk_sta_tsk() so Frame 0 can never be missed! */
    uint32_t seen = g_enc_init_seq[w];
    enc_slp_tsk_fn slp = (enc_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    enc_tid_fn wup = (enc_tid_fn)ENC_TK_WUP_TSK_VA;
    __atomic_store_n(&g_enc_alive[w], 1U, __ATOMIC_RELEASE);
    for (;;) {
        if (__atomic_load_n(&g_enc_stop_w[w], __ATOMIC_ACQUIRE)) break;
        uint32_t seq = __atomic_load_n(&g_enc_seq, __ATOMIC_ACQUIRE);
        if (seq == seen) {
            (void)slp(5);   /* woken by tk_wup_tsk; 5 ms backup covers any missed wakeup */
            continue;
        }
        seen = seq;
        enc_run_band(w + 1U);
        __atomic_store_n(&g_enc_done[w], seq, __ATOMIC_RELEASE);
        (void)wup(g_enc_main_tid);
    }
    __atomic_store_n(&g_enc_alive[w], 0U, __ATOMIC_RELEASE);
    enc_exd_tsk_fn exd = (enc_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    exd();
    for (;;) {}
}
#endif

static bool g_enc_pri_boosted;

static void enc_pool_stop(void)
{
#ifndef LANTERN_HOST_TEST
    if (g_enc_pri_boosted) {
        (void)((enc_chg_pri_fn)ENC_TK_CHG_PRI_VA)(0, 0); /* TPRI_INI: restore initial priority (120) */
        g_enc_pri_boosted = false;
    }
    if (g_enc_workers == 0U) return;
    enc_tid_fn wup = (enc_tid_fn)ENC_TK_WUP_TSK_VA;
    for (uint32_t w = 0; w < g_enc_workers; w++) {
        __atomic_store_n(&g_enc_stop_w[w], 1U, __ATOMIC_RELEASE);
        (void)wup(g_enc_tid[w]);
    }
    bool still_alive = false;
    for (uint32_t ms = 0; ms < 1000U; ms++) {
        bool any = false;
        for (uint32_t w = 0; w < g_enc_workers; w++) {
            if (__atomic_load_n(&g_enc_alive[w], __ATOMIC_ACQUIRE) != 0U) {
                any = true;
                if ((ms % 10U) == 0U) (void)wup(g_enc_tid[w]);
            }
        }
        if (!any) { still_alive = false; break; }
        still_alive = true;
        kern_sleep_ms(1);
    }
    if (still_alive) {
        g_enc_pool_poisoned = true;
        lantern_log_printf("RAWENC: worker did not exit in 1 s, staying 1-core for safety\n");
    }
    enc_tid_fn can = (enc_tid_fn)ENC_TK_CAN_WUP_VA;
    (void)can(0);
#endif
    g_enc_workers = 0U;
}

/* Starts the worker tasks for one take. Returns the number of cores used (1..3). */
static uint32_t enc_pool_start(bool no_workers)
{
    memset(g_enc_band_ticks, 0, sizeof(g_enc_band_ticks));
    memset(g_cache_ticks, 0, sizeof(g_cache_ticks));
    memset(g_convert_ticks, 0, sizeof(g_convert_ticks));
    for (uint32_t b = 0; b < ENC_BANDS_MAX; b++) g_enc_band_cpu[b] = 0U;
    g_enc_frames_mt = 0U;
    g_enc_broken = false;
    if (no_workers) return 0U;
#ifndef LANTERN_HOST_TEST
    if (g_enc_pool_poisoned) return 1U;
    if (g_enc_workers != 0U) return g_enc_workers + 1U;
    g_enc_main_tid = ((enc_get_tid_fn)ENC_TK_GET_TID_VA)();
    if (g_enc_main_tid <= 0) {
        lantern_log_printf("RAWENC: no task id (%d), encoding on one core\n", (int)g_enc_main_tid);
        return 1U;
    }
    enc_cre_tsk_fn cre = (enc_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
    enc_sta_tsk_fn sta = (enc_sta_tsk_fn)S5II_TK_STA_TSK_VA;
    uint32_t base_seq = __atomic_load_n(&g_enc_seq, __ATOMIC_ACQUIRE);
    for (uint32_t w = 0; w < ENC_WORKERS; w++) {
        enc_T_CTSK c;
        memset(&c, 0, sizeof(c));
        c.tskatr  = 0x00000043U;  /* TA_HLNG | TA_SSTKSZ | TA_DSNAME, no FP (general regs only) */
        c.task    = enc_worker_entry;
        c.itskpri = 118;          /* above LBSSD/LBAW (119) & pri-120 tasks so workers wake with 0 lag */
        c.sstksz  = 0x8000;       /* 32 KiB stack margin */
        memcpy(c.dsname, w == 0U ? "LBENC1\0\0" : "LBENC2\0\0", 8);
        g_enc_init_seq[w] = base_seq;
        __atomic_store_n(&g_enc_done[w],   base_seq, __ATOMIC_RELEASE);
        __atomic_store_n(&g_enc_alive[w],  0U,       __ATOMIC_RELEASE);
        __atomic_store_n(&g_enc_stop_w[w], 0U,       __ATOMIC_RELEASE);
        __asm__ volatile("dsb ish" ::: "memory");
        int32_t tid = cre(&c);
        if (tid <= 0) {
            lantern_log_printf("RAWENC: worker %u not created (%d)\n", (unsigned)w, (int)tid);
            break;
        }
        int32_t rc = sta(tid, (int32_t)w);
        if (rc != 0) {
            lantern_log_printf("RAWENC: worker %u not started (%d)\n", (unsigned)w, (int)rc);
            break;
        }
        /* Wait for worker to actually enter its loop before accepting jobs! */
        bool ready = false;
        for (uint32_t ms = 0; ms < 200U; ms++) {
            if (__atomic_load_n(&g_enc_alive[w], __ATOMIC_ACQUIRE) != 0U) { ready = true; break; }
            kern_sleep_ms(1);
        }
        if (!ready) {
            lantern_log_printf("RAWENC: worker %u did not become ready in 200 ms\n", (unsigned)w);
            __atomic_store_n(&g_enc_stop_w[w], 1U, __ATOMIC_RELEASE);
            g_enc_pool_poisoned = true;
            enc_pool_stop();
            return 1U;
        }
        g_enc_tid[w] = tid;
        g_enc_workers = w + 1U;
    }
    /* Match Band 0 (kern_main) to LBENC1/2 priority 118 for the duration of this take so
     * waking LBENC1/2 never preempts Band 0 (which previously lost 3-11.5 ms/frame). */
    if (g_enc_workers > 0U && ((enc_chg_pri_fn)ENC_TK_CHG_PRI_VA)(0, 118) == 0) {
        g_enc_pri_boosted = true;
    }
    lantern_log_printf("RAWENC: encoding on %u core%s\n", (unsigned)(g_enc_workers + 1U), g_enc_workers ? "s" : "");
    return g_enc_workers + 1U;
#else
    return ENC_BANDS_MAX;  /* host: bands run one after another, same split and layout */
#endif
}

static void merge_stats(s5rv_exposure_stats_t *dst, const s5rv_exposure_stats_t *src, uint32_t n)
{
    memset(dst, 0, sizeof(*dst));
    for (uint32_t b = 0; b < n; b++) {
        for (uint32_t i = 0; i < 16U; i++) dst->hist16[i] += src[b].hist16[i];
        dst->sample_count  += src[b].sample_count;
        dst->clipped_count += src[b].clipped_count;
        if (src[b].peak_12b > dst->peak_12b) dst->peak_12b = src[b].peak_12b;
    }
    dst->clip_pct_x10 = dst->sample_count
        ? (uint16_t)(((uint64_t)dst->clipped_count * 1000ULL) / dst->sample_count) : 0U;
}

/* Publish immutable work, then join all workers before reusing a buffer. */
static bool enc_dispatch(uint32_t nb)
{
    if (nb == 1U) {
        enc_run_band(0U);
        return true;
    }
#ifndef LANTERN_HOST_TEST
    uint32_t seq = __atomic_load_n(&g_enc_seq, __ATOMIC_ACQUIRE) + 1U;
    __atomic_store_n(&g_enc_seq, seq, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish" ::: "memory");
    enc_tid_fn wup = (enc_tid_fn)ENC_TK_WUP_TSK_VA;
    for (uint32_t w = 0; w < g_enc_workers; w++) (void)wup(g_enc_tid[w]);
    enc_run_band(0U);
    uint64_t t0 = lantern_cntvct();
    enc_slp_tsk_fn slp = (enc_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    for (;;) {
        bool all = true;
        for (uint32_t w = 0; w < g_enc_workers; w++)
            all &= __atomic_load_n(&g_enc_done[w], __ATOMIC_ACQUIRE) == seq;
        if (all) break;
        uint64_t wait_ticks = lantern_cntvct() - t0;
        if (wait_ticks > 3000ULL * S5II_TICKS_PER_MS) {
            /* A worker never ran: it may still write into this buffer, so stop the take. */
            lantern_log_printf("RAWENC: worker did not finish a frame in 3 s, stopping\n");
            g_enc_broken = true;
            return false;
        }
        kern_raw_keepalive_tick();
        if (wait_ticks < 12ULL * S5II_TICKS_PER_MS) {
            /* Zero-tick-latency spin for the final slice (< 1 ms with work-stealing!) */
            __asm__ volatile("yield" ::: "memory");
        } else {
            (void)slp(1);
        }
    }
    enc_tid_fn can = (enc_tid_fn)ENC_TK_CAN_WUP_VA;
    (void)can(0);  /* drop wakeups that arrived while this task was busy */
#else
    for (uint32_t b = 0; b < nb; b++) enc_run_band(b);
#endif

    return true;
}

/* Encodes one frame, on all cores when the codec allows it.
 * - do_ivac: invalidate each slice/band's DMA lines in parallel on the encoding cores.
 * - pack_output: if false (STREAM w/o payload CRC), leave slices/bands in place for zero-memmove scatter append! */
static size_t enc_frame_ex(s5rv_codec_t codec, uint32_t flags, const uint16_t *src, uint32_t width,
                           uint32_t height, uint32_t stride, uint8_t *out, size_t out_cap,
                           s5rv_exposure_stats_t *stats, bool do_ivac, bool pack_output,
                           uint16_t *unpack, const enc_sen_src_t *sen_src)
{
    enc_job_t *j = &g_enc_job;
    size_t rb = s5rv_codec_row_bound(codec, width);
#ifndef LANTERN_HOST_TEST
    uint32_t nb = (g_enc_broken || rb == 0U) ? 1U : g_enc_workers + 1U;
#else
    uint32_t nb = (rb == 0U) ? 1U : ENC_BANDS_MAX;
#endif
    j->packed        = true;
    j->fast_raw_mode = false;
    j->unpack        = unpack;
    j->sen_direct = (sen_src != NULL);
    if (sen_src) j->sen = *sen_src;
    if (unpack && (!s5r2_codec_is_s5r2(codec) || !rb || (!sen_src && stride < width*3U/2U))) return 0;
    if (rb == 0U) {
#ifndef LANTERN_HOST_TEST
        if (do_ivac && !sen_src) lantern_dc_ivac_range((uintptr_t)src, (size_t)height * stride);
#endif
        return s5rv_codec_encode_ex(codec, src, width, height, stride, out, out_cap, stats);
    }
    if (nb == 1U && !unpack) {
        if ((size_t)height * rb > out_cap) return 0;
#ifndef LANTERN_HOST_TEST
        if (do_ivac) lantern_dc_ivac_range((uintptr_t)src, (size_t)height * stride);
#endif
        return s5rv_codec_encode_rows(codec, flags, src, width, 0U, height, stride, out, out_cap, stats, true);
    }

    bool use_slices = s5r2_codec_is_s5r2(codec);
    /* Smaller jobs bound the final wait for a busy core. Keep the 64-row
     * scratch bound and fall back when the last partial tile won't fit. */
    uint32_t srows = (sen_src && sen_src->down2x && height <= 2048U) ? 16U : S5R2_SLICE_ROWS;
    uint32_t nslices = (height + srows - 1U) / srows;
    size_t slice_cap = (size_t)srows * rb;
    if (use_slices && (nslices == 0U || nslices > ENC_SLICES_MAX || (size_t)nslices * slice_cap > out_cap)) {
        srows = S5R2_SLICE_ROWS;
        nslices = (height + srows - 1U) / srows;
        slice_cap = (size_t)srows * rb;
    }
    if (use_slices && (nslices == 0U || nslices > ENC_SLICES_MAX || (size_t)nslices * slice_cap > out_cap)) {
        use_slices = false;
    }
    if (!use_slices && (unpack || (size_t)height * rb > out_cap)) return 0;

    if (use_slices && sen_src) {
        const uint16_t k_ov = (uint16_t)((flags >> S5RV_FLAG_S5R2_K_SHIFT) & 0xFFFFU);
        (void)s5r2_prepare_enc12(codec, k_ov);
    }

    j->codec      = codec;
    j->flags      = flags;
    j->src        = src;
    j->width      = width;
    j->height     = height;
    j->stride     = stride;
    j->want_stats = stats != NULL;
    j->do_ivac    = do_ivac;
    j->slice_mode = use_slices;
    j->nbands     = nb;
    j->out_base   = out;

    if (use_slices) {
        j->nslices    = nslices;
        j->slice_rows = srows;
        j->slice_cap  = slice_cap;
        for (uint32_t s = 0; s < nslices; s++) j->slice_len[s] = 0U;
        for (uint32_t b = 0; b < nb; b++) memset(&j->st[b], 0, sizeof(j->st[b]));
        __atomic_store_n(&j->next_slice, 0U, __ATOMIC_RELEASE);
    } else {
        for (uint32_t b = 0; b < nb; b++) {
            uint32_t y0 = (uint32_t)(((uint64_t)height * b / nb) & ~1ULL);
            uint32_t y1 = (b + 1U == nb) ? height : (uint32_t)(((uint64_t)height * (b + 1U) / nb) & ~1ULL);
            j->y0[b] = y0;
            j->y1[b] = y1;
            j->out[b] = out + (size_t)y0 * rb;
            j->cap[b] = (size_t)(y1 - y0) * rb;
            j->len[b] = 0U;
            memset(&j->st[b], 0, sizeof(j->st[b]));
        }
    }

    if (!enc_dispatch(nb)) return 0;

    size_t pos = 0;
    if (use_slices) {
        if (pack_output) {
            for (uint32_t s = 0; s < nslices; s++) {
                size_t sl = j->slice_len[s];
                if (sl == 0U) return 0;
                uint8_t *src_s = out + (size_t)s * slice_cap;
                if (out + pos != src_s) memmove(out + pos, src_s, sl);
                pos += sl;
            }
            j->packed = true;
        } else {
            for (uint32_t s = 0; s < nslices; s++) {
                if (j->slice_len[s] == 0U) return 0;
                pos += j->slice_len[s];
            }
            j->packed = false;
        }
    } else {
        if (pack_output) {
            for (uint32_t b = 0; b < nb; b++) {
                if (j->len[b] == 0U) return 0;
                if (b > 0U) memmove(out + pos, j->out[b], j->len[b]);
                pos += j->len[b];
            }
            j->packed = true;
        } else {
            for (uint32_t b = 0; b < nb; b++) {
                if (j->len[b] == 0U) return 0;
                pos += j->len[b];
            }
            j->packed = false;
        }
    }
    if (stats) merge_stats(stats, j->st, nb);
    if (!unpack || (sen_src && sen_src->down2x)) g_enc_frames_mt++;
    return pos;
}

/* Dispatch a contiguous block of SEN dual-pipe rows [y0 .. y0+rows) across all available
 * Cortex-A53 cores, writing HW12P / LOG8_RAW / LOG7_RAW / LOG6_RAW directly into `dst`. */
static bool enc_fast_raw_sen_chunk(s5rv_codec_t codec, const enc_sen_src_t *sen,
                                   uint32_t width, uint32_t y0, uint32_t rows,
                                   uint8_t *dst, uint32_t row_bytes, bool do_ivac)
{
    if (!sen || !dst || rows == 0U || row_bytes == 0U) return false;
#ifndef LANTERN_HOST_TEST
    uint32_t nb = (g_enc_broken || rows < 6U || g_enc_workers == 0U) ? 1U : (g_enc_workers + 1U);
#else
    uint32_t nb = (rows < 6U) ? 1U : ENC_BANDS_MAX;
#endif
    enc_job_t *j = &g_enc_job;
    j->codec          = codec;
    j->flags          = 0U;
    j->width          = width;
    j->height         = rows;
    j->slice_mode     = false;
    j->fast_raw_mode  = true;
    j->fast_row_bytes = row_bytes;
    j->do_ivac        = do_ivac;
    j->sen_direct     = true;
    j->sen            = *sen;
    j->nbands         = nb;
    j->want_stats     = false;
    j->packed         = true;
    j->y0[0]          = y0;
    j->out_base       = dst;
    j->slice_rows     = 16U;
    j->nslices        = (rows + j->slice_rows - 1U) / j->slice_rows;
    __atomic_store_n(&j->next_slice, 0U, __ATOMIC_RELAXED);
    for (uint32_t b = 0; b < nb; b++) {
        j->len[b] = 0U;
    }

    bool ok = enc_dispatch(nb);
    j->fast_raw_mode = false;
    return ok;
}

static size_t enc_frame(s5rv_codec_t codec, uint32_t flags, const uint16_t *src, uint32_t width,
                        uint32_t height, uint32_t stride, uint8_t *out, size_t out_cap,
                        s5rv_exposure_stats_t *stats)
{
    return enc_frame_ex(codec, flags, src, width, height, stride, out, out_cap, stats, false, true, NULL, NULL);
}

/* ============================================================================
 * Live Hardware RCM Stream Encoder (B2B0 -> WNR0(+0x30|=0x10) -> STAT.RCM)
 * Verified in RCM Runs 43-44: exact 23.98p cadence, 0% CPU, 0 AXI errors.
 * ============================================================================ */
#define RCM_STAT_BASE   0x16020000UL
#define RCM_BASE        0x17284400UL
#define RCM_WNR0_BASE   0x172A2000UL
#define RCM_B2B0_BASE   0x16200000UL

typedef struct {
    uint16_t word;
    uint8_t  len;
} rcm_code_t;

static const rcm_code_t k_rcm_still14[17] = {
    {62,6},{126,7},{61,6},{28,5},{12,4},{4,3},{2,3},{0,2},{3,3},{5,3},
    {13,4},{29,5},{60,6},{254,8},{255,8},{4094,12},{4095,12}
};
static const rcm_code_t k_rcm_bounded12[17] = {
    {0,2},{1,2},{2,2},{12,4},{58,6},{59,6},{60,6},{124,7},{125,7},{126,7},
    {61,6},{28,5},{13,4},{1016,10},{1017,10},{1018,10},{1019,10}
};
static const rcm_code_t k_rcm_sparse[17] = {S5RV_RCM_SPARSE_CODES};
static const rcm_code_t k_rcm_gm9[17] = {S5RV_RCM_GM9_CODES};
static const rcm_code_t k_rcm_gm_tight[17] = {S5RV_RCM_GMTIGHT_CODES};

static const s5rv_gm_curve_t *rcm_gm_for_codec(uint8_t codec_id, bool hi_iso)
{
    unsigned i = s5rv_gm_index(codec_id);
    if (i >= 4U) return NULL;
    return hi_iso ? &s5rv_gm_curves_hi[i] : &s5rv_gm_curves_v2[i];
}

/* Live capture has no reference buffer. Check the first 64 Bayer columns
 * of the first row pair against the decoder's range before accepting a
 * clip. This also catches a bypassed curve on bright inputs. */
static bool rcm_gm_prefix_ok(uint8_t codec, bool hi_iso, const uint8_t *data, uint32_t bits)
{
    unsigned quality = s5rv_gm_index(codec);
    if (quality >= 4U) return false;
    const rcm_code_t *table = (quality == 3U) ? k_rcm_gm_tight : k_rcm_gm9;
    const s5rv_gm_curve_t *curve = hi_iso ? &s5rv_gm_curves_hi[quality] : &s5rv_gm_curves_v2[quality];
    int peak = (int)s5rv_gm_eval(4095U, curve, true);
    int prev[4] = {0};
    uint32_t pos = 0;
    for (unsigned i = 0; i < 128U; ++i) {
        unsigned prefix = 0, cat = 10U;
        for (unsigned n = 1; n <= 8U && pos < bits; ++n) {
            prefix = prefix * 2U + ((data[pos / 8U] >> (pos % 8U)) & 1U);
            ++pos;
            for (cat = 0; cat < 10U; ++cat)
                if (table[cat].len == n && table[cat].word == prefix) break;
            if (cat < 10U) break;
        }
        if (cat >= 10U || pos + cat > bits) return false;
        int delta = 0;
        for (unsigned k = 0; k < cat; ++k) {
            delta = delta * 2 + (int)((data[pos / 8U] >> (pos % 8U)) & 1U);
            ++pos;
        }
        if (cat && delta < (1 << (cat-1))) delta -= (1 << cat) - 1;
        prev[i % 4] += delta;
        if (prev[i % 4] < 0 || prev[i % 4] > peak) return false;
    }
    return true;
}

static inline uint8_t rcm_live_profile_for_codec(uint8_t codec_id, bool hi_iso)
{
    unsigned i = s5rv_gm_index(codec_id);
    if (i < 4U) return (uint8_t)((hi_iso ? 24U : 16U) + i);
    return codec_id == S5RV_CODEC_RCM14 ? 1U : 0U;
}

static inline uint16_t rcm_huff_clip_for_codec(uint8_t codec_id)
{
    if (codec_id == S5RV_CODEC_RCM14) return 0x3FFFU;
    unsigned i = s5rv_gm_index(codec_id);
    if (i < 4U) return s5rv_gm_curves_v2[i].clip;
    return 0x0FFFU;
}

typedef struct {
    uint32_t hstart;
    uint32_t vstart;
    uint32_t w_px;
    uint32_t h_px;
} rcm_geom_t;

typedef struct {
    uint32_t old_ctl2;
    uint32_t old_wnrp;
    uint32_t old_rcm[68];
    bool     active;
} rcm_saved_t;

static bool read_live_rcm_geom(rcm_geom_t *rg, s5rv_crop_t crop)
{
    memset(rg, 0, sizeof(*rg));
#ifndef LANTERN_HOST_TEST
    uint32_t b2b_vstart = lantern_mmio_read32(RCM_B2B0_BASE + 0x1410UL) & 0xFFFFU;
    uint32_t b2b_hstart = lantern_mmio_read32(RCM_B2B0_BASE + 0x1414UL) & 0xFFFFU;
    uint32_t b2b_h      = lantern_mmio_read32(RCM_B2B0_BASE + 0x1418UL) & 0xFFFFU;
    uint32_t b2b_w      = lantern_mmio_read32(RCM_B2B0_BASE + 0x141CUL) & 0xFFFFU;
    uint32_t fw         = b2b_w & ~15U;
    uint32_t fh         = b2b_h & ~15U;
    if (fw > 4096U) fw = 4096U;
    if (fh > 2304U) fh = 2304U;
    if (fw < 512U || fh < 256U) return false;
#else
    uint32_t b2b_vstart = lantern_mmio_read32(RCM_B2B0_BASE + 0x1410UL) & 0xFFFFU;
    uint32_t b2b_hstart = lantern_mmio_read32(RCM_B2B0_BASE + 0x1414UL) & 0xFFFFU;
    uint32_t b2b_h      = lantern_mmio_read32(RCM_B2B0_BASE + 0x1418UL) & 0xFFFFU;
    uint32_t b2b_w      = lantern_mmio_read32(RCM_B2B0_BASE + 0x141CUL) & 0xFFFFU;
    uint32_t fw, fh;
    if (b2b_w >= 512U && b2b_h >= 256U) {
        fw = b2b_w & ~15U;
        fh = b2b_h & ~15U;
        if (fw > 4096U) fw = 4096U;
        if (fh > 2304U) fh = 2304U;
    } else {
        b2b_hstart = 0U;
        b2b_vstart = 44U;
        fw = (g_raw_pool_cap >= 32U * 1048576U) ? 2976U : 128U;
        fh = (g_raw_pool_cap >= 32U * 1048576U) ? 1984U : 64U;
    }
#endif

    uint32_t tw = fw, th = fh;
    if (crop == S5RV_CROP_16_9) {
        th = (fw * 9U) / 16U;
    } else if (crop == S5RV_CROP_239 || crop == S5RV_CROP_5K_239 || crop == S5RV_CROP_4K_239) {
        th = (fw * 100U) / 239U;
    } else if (crop == S5RV_CROP_4K_DCI) {
        th = (fw * 135U) / 256U;
    } else if (crop == S5RV_CROP_1080P) {
        tw = (fw > 1920U) ? 1920U : fw;
        th = (fh > 1080U) ? 1080U : fh;
    }

    if (tw > fw) tw = fw;
    if (th > fh) th = fh;
    tw &= ~15U;
    th &= ~3U;
    if (tw < 64U) tw = (fw & ~15U);
    if (th < 32U) th = (fh & ~3U);

    uint32_t dx = ((fw - tw) / 2U) & ~1U;
    uint32_t dy = ((fh - th) / 2U) & ~1U;
    rg->hstart = (b2b_hstart + dx) & ~1U;
    rg->vstart = (b2b_vstart + dy) & ~1U;
    rg->w_px   = tw;
    rg->h_px   = th;
    return (rg->w_px >= 64U && rg->h_px >= 32U);
}

#ifndef LANTERN_HOST_TEST
static int rcm_live_busy_reason(uint32_t *st04_out, uint32_t *st68_out, uint32_t *rcm00_out)
{
    uint32_t st04  = lantern_mmio_read32(RCM_STAT_BASE + 0x04UL);
    uint32_t st68  = lantern_mmio_read32(RCM_STAT_BASE + 0x68UL);
    uint32_t rcm00 = lantern_mmio_read32(RCM_BASE + 0x00UL);
    if (st04_out)  *st04_out  = st04;
    if (st68_out)  *st68_out  = st68;
    if (rcm00_out) *rcm00_out = rcm00;
    if (st04 != 0U) return 1;
    if ((st68 & 0x8000U) != 0U) return 2;
    if ((rcm00 & 1U) != 0U) return 3;
    return 0;
}

static bool rcm_live_start(rcm_saved_t *sv, uint8_t codec_id, bool hi_iso, uint32_t hstart, uint32_t vstart,
                           uint32_t w, uint32_t h)
{
    const bool is14 = (codec_id == S5RV_CODEC_RCM14);
    const s5rv_gm_curve_t *gm = rcm_gm_for_codec(codec_id, hi_iso);
    const rcm_code_t *tbl = is14 ? k_rcm_still14 :
        (gm ? (s5rv_gm_index(codec_id) == 3U ? k_rcm_gm_tight : k_rcm_gm9) : k_rcm_bounded12);
    const uint32_t in_sft = is14 ? 2U : (gm ? 0U : 4U);
    const uint32_t clip   = rcm_huff_clip_for_codec(codec_id);

    sv->old_ctl2 = lantern_mmio_read32(RCM_STAT_BASE + 0x58UL);
    sv->old_wnrp = lantern_mmio_read32(RCM_WNR0_BASE + 0x30UL);
    for (unsigned k = 0; k < 68U; ++k)
        sv->old_rcm[k] = lantern_mmio_read32(RCM_BASE + 4U * k);

    lantern_mmio_write32(RCM_BASE + 0xF8UL, 0U);
    lantern_mmio_write32(RCM_BASE + 0xFCUL, 3U);
    lantern_mmio_write32(RCM_BASE + 0x100UL, 1U);
    lantern_mmio_write32(RCM_BASE + 0xF4UL, 0U);
    lantern_mmio_write32(RCM_BASE + 0x1CUL, 0U);
    if (gm) {
        /* Silicon-verified GM layout: IN_SFT=0, 16-bit knots (x<<4 | y<<16),
         * right-shift slope = (slope[k] + 4) & 0xF (bit 4 clear!). */
        for (unsigned k = 0; k < 5U; ++k)
            lantern_mmio_write32(RCM_BASE + 0x20UL + 4U * k,
                                 ((uint32_t)gm->x[k] << 4) | ((uint32_t)gm->y[k] << 16));
        for (unsigned k = 0; k < 6U; ++k)
            lantern_mmio_write32(RCM_BASE + 0x34UL + 4U * k,
                                 ((uint32_t)gm->slope[k] + 4U) & 0xFU);
        lantern_mmio_write32(RCM_BASE + 0x4CUL, gm->clip);
    } else {
        for (unsigned k = 0; k < 5U; ++k) lantern_mmio_write32(RCM_BASE + 0x20UL + 4U * k, 0U);
        for (unsigned k = 0; k < 6U; ++k) lantern_mmio_write32(RCM_BASE + 0x34UL + 4U * k, 0U);
        lantern_mmio_write32(RCM_BASE + 0x4CUL, 0xFFFFU);
    }
    for (unsigned k = 0; k < 4U; ++k) lantern_mmio_write32(RCM_BASE + 0x50UL + 4U * k, 0U);
    for (unsigned k = 0; k < 17U; ++k)
        lantern_mmio_write32(RCM_BASE + 0x60UL + 4U * k,
                             (uint32_t)tbl[k].word | ((uint32_t)tbl[k].len << 16));
    lantern_mmio_write32(RCM_BASE + 0xA4UL, clip);
    lantern_mmio_write32(RCM_BASE + 0x18UL, in_sft);
    lantern_mmio_write32(RCM_BASE + 0xA8UL, hstart);
    lantern_mmio_write32(RCM_BASE + 0xB0UL, vstart);
    lantern_mmio_write32(RCM_BASE + 0xACUL, w);
    lantern_mmio_write32(RCM_BASE + 0xB4UL, h);
    if (gm) {
        __asm__ volatile("dsb sy" ::: "memory");
        bool valid = lantern_mmio_read32(RCM_BASE + 0x4CUL) == gm->clip;
        for (unsigned k = 0; k < 5; ++k)
            valid &= lantern_mmio_read32(RCM_BASE + 0x20UL + k*4) ==
                     (((uint32_t)gm->x[k] << 4) | ((uint32_t)gm->y[k] << 16));
        for (unsigned k = 0; k < 6; ++k)
            valid &= lantern_mmio_read32(RCM_BASE + 0x34UL + k*4) ==
                     (((uint32_t)gm->slope[k] + 4U) & 0xFU);
        for (unsigned k = 0; k < 13; ++k)
            valid &= lantern_mmio_read32(RCM_BASE + 0x60UL + k*4) ==
                     ((uint32_t)tbl[k].word | ((uint32_t)tbl[k].len << 16));
        if (!valid) {
            sv->active = true;
            return false;
        }
    }
    lantern_mmio_write32(RCM_BASE + 0xF0UL, 0x1CU);
    lantern_mmio_write32(RCM_BASE + 0x104UL, 2U);
    lantern_mmio_write32(RCM_BASE + 0x108UL, 1U);
    lantern_mmio_write32(RCM_BASE + 0x04UL, 0U);
    lantern_mmio_write32(RCM_BASE + 0x00UL, 1U);
    lantern_mmio_write32(RCM_WNR0_BASE + 0x30UL, sv->old_wnrp | 0x10U);
    lantern_mmio_write32(RCM_STAT_BASE + 0x58UL, sv->old_ctl2 & ~(1U << 28));
    __asm__ volatile("dsb sy" ::: "memory");
    sv->active = true;
    return true;
}

static void rcm_live_arm(uint64_t pa)
{
    lantern_mmio_write32(RCM_BASE + 0xBCUL, (uint32_t)pa);
    lantern_mmio_write32(RCM_BASE + 0xC0UL, (uint32_t)(pa >> 32) & 15U);
    lantern_mmio_write32(RCM_BASE + 0xECUL, 0x1FU);
    lantern_mmio_write32(RCM_BASE + 0x0CUL, 1U);
    (void)lantern_mmio_read32(RCM_BASE + 0x0CUL);
    lantern_mmio_write32(RCM_BASE + 0x0CUL, 0U);
    (void)lantern_mmio_read32(RCM_BASE + 0x0CUL);
    __asm__ volatile("dsb sy" ::: "memory");
}

static bool rcm_live_wait(uint32_t timeout_ms, uint32_t *bits_out, uint32_t *axi0_out,
                          uint32_t *axi1_out, uint32_t *hw_us_out, uint64_t *t_done_out)
{
    uint64_t t_arm = lantern_cntvct(), t_busy = 0ULL, t_done = t_arm;
    uint64_t deadline = t_arm + (uint64_t)timeout_ms * S5II_TICKS_PER_MS;
    uint32_t polls = 0U;
    bool done = false;
    do {
        ++polls;
        uint64_t now = lantern_cntvct();
        uint32_t irq = lantern_mmio_read32(RCM_BASE + 0xE4UL) | lantern_mmio_read32(RCM_BASE + 0xE8UL);
        uint32_t st  = lantern_mmio_read32(RCM_BASE + 0x14UL);
        uint32_t bits = lantern_mmio_read32(RCM_BASE + 0xD4UL);
        if (!t_busy && st == 1U) t_busy = now;
        if ((irq & 0x1FU) && !st && bits) {
            done = true;
            t_done = now;
            break;
        }
        t_done = now;
        if (polls >= 64U || now - t_arm >= (S5II_TICKS_PER_MS / 4U)) {
            kern_raw_keepalive_tick();
            kern_sleep_ms(1);
        }
    } while (lantern_cntvct() < deadline);

    if (bits_out)   *bits_out   = lantern_mmio_read32(RCM_BASE + 0xD4UL);
    if (axi0_out)   *axi0_out   = lantern_mmio_read32(RCM_BASE + 0xDCUL);
    if (axi1_out)   *axi1_out   = lantern_mmio_read32(RCM_BASE + 0xE0UL);
    if (hw_us_out)  *hw_us_out  = t_busy ? (uint32_t)((t_done - t_busy) / S5II_TICKS_PER_US) : 0U;
    if (t_done_out) *t_done_out = t_done;
    return done;
}

static void rcm_live_stop(rcm_saved_t *sv, bool wait_idle)
{
    if (!sv || !sv->active) return;
    lantern_mmio_write32(RCM_STAT_BASE + 0x58UL, sv->old_ctl2);
    lantern_mmio_write32(RCM_WNR0_BASE + 0x30UL, sv->old_wnrp);
    __asm__ volatile("dsb sy" ::: "memory");

    bool idle = (lantern_mmio_read32(RCM_BASE + 0x14UL) == 0U);
    if (wait_idle && !idle) {
        uint64_t end = lantern_cntvct() + 50ULL * S5II_TICKS_PER_MS;
        while (lantern_cntvct() < end) {
            if (lantern_mmio_read32(RCM_BASE + 0x14UL) == 0U) { idle = true; break; }
            kern_sleep_ms(1);
        }
    }
    if (!idle) lantern_mmio_write32(RCM_BASE + 0x10UL, 1U);
    lantern_mmio_write32(RCM_BASE + 0xECUL, 0x1FU);
    lantern_mmio_write32(RCM_BASE + 0x00UL, 0U);
    lantern_mmio_write32(RCM_BASE + 0x04UL, 0U);
    lantern_mmio_write32(RCM_BASE + 0x108UL, 0U);
    lantern_mmio_write32(RCM_BASE + 0x104UL, 3U);
    __asm__ volatile("dsb sy" ::: "memory");

    static const uint16_t rest_off[] = {
        0x18,0x1c,0x20,0x24,0x28,0x2c,0x30,0x34,0x38,0x3c,0x40,0x44,0x48,0x4c,
        0x50,0x54,0x58,0x5c,0x60,0x64,0x68,0x6c,0x70,0x74,0x78,0x7c,0x80,0x84,
        0x88,0x8c,0x90,0x94,0x98,0x9c,0xa0,0xa4,0xa8,0xac,0xb0,0xb4,0xbc,0xc0,
        0xf0,0xf4,0xf8,0xfc,0x100,0x104,0x108
    };
    for (unsigned k = 0; k < sizeof(rest_off) / sizeof(rest_off[0]); ++k)
        lantern_mmio_write32(RCM_BASE + rest_off[k], sv->old_rcm[rest_off[k] / 4U]);
    __asm__ volatile("dsb sy" ::: "memory");
    sv->active = false;
}
#else
static int rcm_live_busy_reason(uint32_t *st04_out, uint32_t *st68_out, uint32_t *rcm00_out)
{
    if (st04_out)  *st04_out  = 0U;
    if (st68_out)  *st68_out  = 0U;
    if (rcm00_out) *rcm00_out = 0U;
    return 0;
}
static bool rcm_live_start(rcm_saved_t *sv, uint8_t codec_id, bool hi_iso, uint32_t hstart, uint32_t vstart,
                           uint32_t w, uint32_t h)
{
    (void)codec_id; (void)hi_iso; (void)hstart; (void)vstart; (void)w; (void)h;
    if (sv) sv->active = true;
    return true;
}
static void rcm_live_arm(uint64_t pa) { (void)pa; }
static void rcm_live_stop(rcm_saved_t *sv, bool wait_idle)
{
    (void)wait_idle;
    if (sv) sv->active = false;
}

static bool rcm_host_synth_frame(uint8_t codec_id, bool hi_iso, uint32_t w, uint32_t h, uint32_t frame_idx,
                                 uint8_t *dst, size_t cap, uint32_t *bits_out)
{
    const bool is14 = (codec_id == S5RV_CODEC_RCM14);
    const s5rv_gm_curve_t *gm = rcm_gm_for_codec(codec_id, hi_iso);
    const rcm_code_t *tbl = is14 ? k_rcm_still14 :
        (gm ? (s5rv_gm_index(codec_id) == 3U ? k_rcm_gm_tight : k_rcm_gm9) : k_rcm_bounded12);
    const uint32_t max_val = is14 ? 16383U : 4095U;
    const uint32_t shift_max = gm ? 9U : (is14 ? 14U : 12U);
    uint32_t prev_pair[2][2] = {{0U, 0U}, {0U, 0U}};
    size_t max_bits = cap * 8U;
    size_t bitpos = 0U;
    memset(dst, 0, cap);

    /* Keep only two row pairs in stack/static workspace? We only need left-2 and up-2:
     * synthesize a separable RGGB gradient f(x, y) so predictor-up is exact without allocation. */
    uint32_t y_base = (frame_idx * 17U) & 0xFFU;
    for (uint32_t y = 0U; y < h; y += 2U) {
        for (uint32_t x = 0U; x < w; ++x) {
            for (uint32_t dy = 0U; dy < 2U; ++dy) {
                uint32_t py = y + dy;
                uint32_t ch = ((py & 1U) << 1) | (x & 1U);
                uint32_t val = (y_base + py * (is14 ? 64U : 16U) + x * (is14 ? 48U : 12U) + ch * (is14 ? 120U : 30U));
                if (val > max_val) val = max_val;
                uint32_t pred = 0U;
                if (x >= 2U) {
                    uint32_t px = x - 2U;
                    pred = (y_base + py * (is14 ? 64U : 16U) + px * (is14 ? 48U : 12U) + ch * (is14 ? 120U : 30U));
                    if (pred > max_val) pred = max_val;
                } else if (y > 0U) {
                    uint32_t upy = py - 2U;
                    pred = (y_base + upy * (is14 ? 64U : 16U) + x * (is14 ? 48U : 12U) + ch * (is14 ? 120U : 30U));
                    if (pred > max_val) pred = max_val;
                }
                if (gm) {
                    val = s5rv_gm_eval(val, gm, true);
                    pred = s5rv_gm_eval(pred, gm, true);
                }
                (void)prev_pair;
                int32_t diff = (int32_t)val - (int32_t)pred;
                uint32_t ad = (diff < 0) ? (uint32_t)(-diff) : (uint32_t)diff;
                uint32_t cat = 0U;
                while (ad >= (1U << cat) && cat < shift_max) ++cat;
                uint32_t clen = tbl[cat].len;
                uint32_t cword = tbl[cat].word;
                if (bitpos + clen + cat > max_bits) return false;
                for (uint32_t i = 0U; i < clen; ++i) {
                    if ((cword >> (clen - 1U - i)) & 1U)
                        dst[bitpos >> 3] |= (uint8_t)(1U << (bitpos & 7U));
                    ++bitpos;
                }
                if (cat > 0U) {
                    uint32_t enc = (diff >= 0) ? (uint32_t)diff : (uint32_t)(diff + ((int32_t)1 << cat) - 1);
                    for (uint32_t i = 0U; i < cat; ++i) {
                        if ((enc >> (cat - 1U - i)) & 1U)
                            dst[bitpos >> 3] |= (uint8_t)(1U << (bitpos & 7U));
                        ++bitpos;
                    }
                }
            }
        }
    }
    if (bits_out) *bits_out = (uint32_t)bitpos;
    return (bitpos > 0U);
}
#endif

static inline size_t align_up_sz(size_t v, size_t a)
{
    return (v + (a - 1U)) & ~(a - 1U);
}

static inline uint32_t align_up_u32(uint32_t v, uint32_t a)
{
    return (v + (a - 1U)) & ~(a - 1U);
}

typedef struct {
    uint32_t p2m_ctl, p2m_ofs, p2m_bsft, p2m_clph;
    uint32_t p2m_v, p2m_h, p2m_vw, p2m_hw;
    uint32_t pw_pws, pw_ax, pw_ctl, pw_sc, pw_ab;
    uint32_t pw_sa0_l, pw_sa0_h, pw_lsize, pw_dw;
} sro_saved_ch_t;

/* Active parallel Bayer tap channel pair:
 *   S5RV_TAP_SRO0_BIN -> SRO0_P2M0/1 + SRO0_PWCH0/1 (2984x1992 binned/downscaled)
 *   S5RV_TAP_SEN_1X1  -> SEN_P2M0/1  + SEN_PWCH0/1  (5952x3968 unbinned 1x1 full readout) */
static uintptr_t   g_tap_p2m0     = S5II_IMPRO_SRO0_P2M0_BASE;
static uintptr_t   g_tap_pwch0    = S5II_IMPRO_SRO0_PWCH0_BASE;
static const char *g_txt_tap_name = "SRO0_BIN";

static bool sro_pair_is_busy(void)
{
    uintptr_t pw0 = g_tap_pwch0;
    uintptr_t pw1 = pw0 + 0x100UL;
    for (unsigned i = 0; i < 2; ++i) {
        uintptr_t p = g_tap_p2m0 + i * 0x100UL;
        if ((lantern_mmio_read32(p) & 1U) || lantern_mmio_read32(p + 4)) return true;
    }
    return ((lantern_mmio_read32(pw0 + 0x00UL) & 1U) != 0U ||
            lantern_mmio_read32(pw0 + 0x04UL) != 0U ||
            (lantern_mmio_read32(pw1 + 0x00UL) & 1U) != 0U ||
            lantern_mmio_read32(pw1 + 0x04UL) != 0U);
}

static void sro_save_ch(uintptr_t p2m, uintptr_t pwch, sro_saved_ch_t *s)
{
    s->p2m_ctl  = lantern_mmio_read32(p2m  + 0x08UL);
    s->p2m_ofs  = lantern_mmio_read32(p2m  + 0x0CUL);
    s->p2m_bsft = lantern_mmio_read32(p2m  + 0x10UL);
    s->p2m_clph = lantern_mmio_read32(p2m  + 0x14UL);
    s->p2m_v    = lantern_mmio_read32(p2m  + 0x50UL);
    s->p2m_h    = lantern_mmio_read32(p2m  + 0x54UL);
    s->p2m_vw   = lantern_mmio_read32(p2m  + 0x58UL);
    s->p2m_hw   = lantern_mmio_read32(p2m  + 0x5CUL);
    s->pw_pws   = lantern_mmio_read32(pwch + 0x08UL);
    s->pw_ax    = lantern_mmio_read32(pwch + 0x0CUL);
    s->pw_ctl   = lantern_mmio_read32(pwch + 0x10UL);
    s->pw_sc    = lantern_mmio_read32(pwch + 0x14UL);
    s->pw_ab    = lantern_mmio_read32(pwch + 0x18UL);
    s->pw_sa0_l = lantern_mmio_read32(pwch + 0x40UL);
    s->pw_sa0_h = lantern_mmio_read32(pwch + 0x44UL);
    s->pw_lsize = lantern_mmio_read32(pwch + 0x80UL);
    s->pw_dw    = lantern_mmio_read32(pwch + 0x84UL);
}

static void sro_restore_ch(uintptr_t p2m, uintptr_t pwch, const sro_saved_ch_t *s)
{
    lantern_mmio_write32(p2m  + 0x00UL, 2U); /* stop */
    lantern_mmio_write32(pwch + 0x00UL, 2U); /* stop */
    lantern_mmio_write32(p2m  + 0x04UL, 0U); /* PAEN=0 */
    lantern_mmio_write32(pwch + 0x04UL, 0U); /* PAEN=0 */
    lantern_mmio_write32(p2m  + 0x08UL, s->p2m_ctl);
    lantern_mmio_write32(p2m  + 0x0CUL, s->p2m_ofs);
    lantern_mmio_write32(p2m  + 0x10UL, s->p2m_bsft);
    lantern_mmio_write32(p2m  + 0x14UL, s->p2m_clph);
    lantern_mmio_write32(p2m  + 0x50UL, s->p2m_v);
    lantern_mmio_write32(p2m  + 0x54UL, s->p2m_h);
    lantern_mmio_write32(p2m  + 0x58UL, s->p2m_vw);
    lantern_mmio_write32(p2m  + 0x5CUL, s->p2m_hw);
    lantern_mmio_write32(pwch + 0x08UL, s->pw_pws);
    lantern_mmio_write32(pwch + 0x0CUL, s->pw_ax);
    lantern_mmio_write32(pwch + 0x10UL, s->pw_ctl);
    lantern_mmio_write32(pwch + 0x14UL, s->pw_sc);
    lantern_mmio_write32(pwch + 0x18UL, s->pw_ab);
    lantern_mmio_write32(pwch + 0x40UL, s->pw_sa0_l);
    lantern_mmio_write32(pwch + 0x44UL, s->pw_sa0_h);
    lantern_mmio_write32(pwch + 0x80UL, s->pw_lsize);
    lantern_mmio_write32(pwch + 0x84UL, s->pw_dw);
    lantern_mmio_write32(pwch + 0x20UL, 0x111U);
}

static void restore_rec_pair(uintptr_t p, uintptr_t w, const sro_saved_ch_t *a, const sro_saved_ch_t *b)
{
    sro_restore_ch(p, w, a);
    sro_restore_ch(p+0x100, w+0x100, b);
}

typedef struct {
    uint32_t w_px;
    uint32_t h_half;
    uint32_t vstart;
    uint32_t hstart;
    uint32_t p2m_ctl;
    uint32_t p2m_ofs;
    uint32_t p2m_bsft;
    uint32_t p2m_clph;
    uint32_t pw_ax;
    uint32_t pw_ctl;
    uint32_t pw_dw;
    uint32_t row_stride;
    uint32_t pair_lsize;
} sro_geom_t;

static bool read_live_b2b0_geom(sro_geom_t *g, bool wide_ssd)
{
    memset(g, 0, sizeof(*g));
    g->w_px     = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x5CUL) & 0xFFFFU;
    g->h_half   = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x58UL) & 0xFFFFU;
    g->vstart   = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x50UL) & 0xFFFFU;
    g->hstart   = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x54UL) & 0xFFFFU;
    g->p2m_ctl  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x08UL);
    g->p2m_ofs  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x0CUL);
    g->p2m_bsft = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x10UL);
    g->p2m_clph = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x14UL);
    g->pw_ax    = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x0CUL);
    g->pw_ctl   = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x10UL);
    g->pw_dw    = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x84UL);

    if (g->w_px < 64U || (g->w_px & 1U) || g->w_px > (wide_ssd ? 6144U : 4096U) ||
        g->h_half < 16U || g->h_half > 2048U) return false;
    /* Never fabricate a 6K crop from a 3K tap. Wide capture requires
     * both live output windows to agree before any SRO writes. */
    if (g->w_px > 4096U) {
        uintptr_t second = S5II_IMPRO_B2B0_P2M0_BASE + 0x100UL;
        if (!kern_raw_sensor_covers(g->w_px, g->h_half * 2U) ||
            (lantern_mmio_read32(second + 0x5c) & 0xffffU) != g->w_px ||
            (lantern_mmio_read32(second + 0x58) & 0xffffU) != g->h_half ||
            (lantern_mmio_read32(second + 0x54) & 0xffffU) != g->hstart ||
            (lantern_mmio_read32(second + 0x50) & 0xffffU) != g->vstart ||
            !(lantern_mmio_read32(second + 4) & 1U) ||
            !(lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 4) & 1U)) return false;
    }
    if (g->p2m_clph == 0U) g->p2m_clph = 0xFFFFU;
    g->row_stride = align_up_u32(g->w_px * 2U, 64U);
    g->pair_lsize = g->row_stride * 2U;
    return true;
}

/* Read live 1x1 unbinned sensor geometry for the pre-SRO SEN_P2M0/1 tap.
 * Refuses any binned sensor mode (bin != 1x1) so 1x1 never silently captures binned data. */
static bool read_live_sen_1x1_geom(sro_geom_t *g)
{
    memset(g, 0, sizeof(*g));
    uint32_t sw = 0, sh = 0, bin = 0;
    int mode = kern_raw_sensor_info(&sw, &sh, &bin);
    if (mode < 0 || bin != 0x00010001U || sw < 64U || sw > 6144U || sh < 32U || sh > 4096U)
        return false;

    uint32_t crop_w = lantern_mmio_read32(0x1172C1FF8UL);
    uint32_t crop_h = lantern_mmio_read32(0x1172C1FFCUL);
    uint32_t w_px   = (crop_w >= 64U && crop_w <= sw && !(crop_w & 1U)) ? crop_w : (sw & ~3U);
    uint32_t h_px   = (crop_h >= 32U && crop_h <= sh && !(crop_h & 1U)) ? crop_h : (sh & ~3U);
    w_px &= ~3U;
    h_px &= ~3U;
    if (w_px < 64U || h_px < 32U) return false;

    g->w_px     = w_px;
    g->h_half   = h_px / 2U;
    g->hstart   = ((sw - w_px) / 2U) & ~1U;
    g->vstart   = ((sh - h_px) / 2U) / 2U;
    g->p2m_ctl  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x08UL);
    g->p2m_ofs  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x0CUL);
    g->p2m_bsft = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x10UL);
    g->p2m_clph = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x14UL);
    g->pw_ax    = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x0CUL);
    g->pw_ctl   = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x10UL);
    g->pw_dw    = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x84UL);
    if (!g->p2m_ctl)  g->p2m_ctl  = 0x00000300U;
    if (!g->p2m_ofs)  g->p2m_ofs  = 0x00000200U;
    if (!g->p2m_clph) g->p2m_clph = 0xFFFFU;
    if (!g->pw_ax)    g->pw_ax    = 0x00000203U;
    if (!g->pw_ctl)   g->pw_ctl   = 0x00000101U;
    if (!g->pw_dw)    g->pw_dw    = 1U;
    g->row_stride = align_up_u32(g->w_px * 2U, 64U);
    g->pair_lsize = g->row_stride * 2U;
    return true;
}

static void apply_crop_to_geom(sro_geom_t *g, s5rv_crop_t crop)
{
    uint32_t w0 = g->w_px;
    uint32_t h0 = g->h_half * 2U;
    uint32_t tw = w0, th = h0;

    if (crop == S5RV_CROP_16_9) {
        th = (w0 * 9U) / 16U;
    } else if (crop == S5RV_CROP_239 || crop == S5RV_CROP_5K_239 || crop == S5RV_CROP_4K_239) {
        th = (w0 * 100U) / 239U;
    } else if (crop == S5RV_CROP_4K_DCI) {
        th = (w0 * 135U) / 256U; /* 17:9 DCI aspect on SRO0 */
    } else if (crop == S5RV_CROP_1080P) {
        tw = (w0 > 1920U) ? 1920U : w0;
        th = (h0 > 1080U) ? 1080U : h0;
    }

    if (tw > w0) tw = w0;
    if (th > h0) th = h0;
    tw &= ~3U; /* even & multiple of 4 */
    th &= ~3U; /* h_half even */
    if (tw < 64U) tw = (w0 & ~3U);
    if (th < 32U) th = (h0 & ~3U);

    uint32_t new_h_half = th / 2U;
    /* Strictly preserve RGGB CFA phase: hstart delta is EVEN, vstart is in line-pairs (2 rows) */
    uint32_t dx = ((w0 - tw) / 2U) & ~1U;
    uint32_t dy_half = (g->h_half - new_h_half) / 2U;

    g->w_px       = tw;
    g->h_half     = new_h_half;
    g->hstart    += dx;
    g->vstart    += dy_half;
    g->row_stride = align_up_u32(g->w_px * 2U, 64U);
    g->pair_lsize = g->row_stride * 2U;
}

static uint64_t va_to_dma_pa(const void *va)
{
#ifndef LANTERN_HOST_TEST
    return (uint64_t)(uintptr_t)va + LANTERN_UNCACHED_DELTA;
#else
    (void)va;
    return 0x4C8D60000ULL;
#endif
}

static void configure_pair(const sro_geom_t *g, uint64_t pa0, uintptr_t p, uintptr_t w)
{
    uintptr_t p2ms[2]  = { p, p+0x100UL };
    uintptr_t pwchs[2] = { w, w+0x100UL };
    uint64_t  pas[2]   = { pa0, pa0 + (uint64_t)g->row_stride };

    for (int i = 0; i < 2; i++) {
        lantern_mmio_write32(p2ms[i]  + 0x08UL, g->p2m_ctl);
        lantern_mmio_write32(p2ms[i]  + 0x0CUL, g->p2m_ofs);
        lantern_mmio_write32(p2ms[i]  + 0x10UL, g->p2m_bsft);
        lantern_mmio_write32(p2ms[i]  + 0x14UL, g->p2m_clph);
        lantern_mmio_write32(p2ms[i]  + 0x50UL, g->vstart);
        lantern_mmio_write32(p2ms[i]  + 0x54UL, g->hstart);
        lantern_mmio_write32(p2ms[i]  + 0x58UL, g->h_half);
        lantern_mmio_write32(p2ms[i]  + 0x5CUL, g->w_px);

        lantern_mmio_write32(pwchs[i] + 0x08UL, 0U);
        lantern_mmio_write32(pwchs[i] + 0x0CUL, g->pw_ax);
        lantern_mmio_write32(pwchs[i] + 0x10UL, g->pw_ctl);
        lantern_mmio_write32(pwchs[i] + 0x14UL, 0U); /* linear */
        lantern_mmio_write32(pwchs[i] + 0x18UL, 0U); /* single bank */
        lantern_mmio_write32(pwchs[i] + 0x40UL, (uint32_t)(pas[i] & 0xFFFFFFFFULL));
        lantern_mmio_write32(pwchs[i] + 0x44UL, (uint32_t)(pas[i] >> 32));
        lantern_mmio_write32(pwchs[i] + 0x80UL, g->pair_lsize);
        lantern_mmio_write32(pwchs[i] + 0x84UL, g->pw_dw);
        lantern_mmio_write32(pwchs[i] + 0x20UL, 0x111U);
    }

    lantern_mmio_write32(pwchs[0] + 0x04UL, 1U);
    lantern_mmio_write32(p2ms[0]  + 0x04UL, 1U);
    lantern_mmio_write32(pwchs[1] + 0x04UL, 1U);
    lantern_mmio_write32(p2ms[1]  + 0x04UL, 1U);
}

static void sro_configure_regs(const sro_geom_t *g, uint64_t pa0)
{
    configure_pair(g, pa0, g_tap_p2m0, g_tap_pwch0);
}

static inline void sro_arm_bank(uint64_t pa0, uint32_t row_stride)
{
    uintptr_t p2m0  = g_tap_p2m0;
    uintptr_t p2m1  = p2m0 + 0x100UL;
    uintptr_t pwch0 = g_tap_pwch0;
    uintptr_t pwch1 = pwch0 + 0x100UL;
    uint64_t  pa1   = pa0 + (uint64_t)row_stride;

    lantern_mmio_write32(p2m0  + 0x00UL, 2U);
    lantern_mmio_write32(p2m1  + 0x00UL, 2U);
    lantern_mmio_write32(pwch0 + 0x00UL, 2U);
    lantern_mmio_write32(pwch1 + 0x00UL, 2U);

    lantern_mmio_write32(pwch0 + 0x40UL, (uint32_t)(pa0 & 0xFFFFFFFFULL));
    lantern_mmio_write32(pwch0 + 0x44UL, (uint32_t)(pa0 >> 32));
    lantern_mmio_write32(pwch1 + 0x40UL, (uint32_t)(pa1 & 0xFFFFFFFFULL));
    lantern_mmio_write32(pwch1 + 0x44UL, (uint32_t)(pa1 >> 32));

    lantern_mmio_write32(pwch0 + 0x20UL, 0x111U);
    lantern_mmio_write32(pwch1 + 0x20UL, 0x111U);

    lantern_mmio_write32(pwch0 + 0x00UL, 1U);
    lantern_mmio_write32(p2m0  + 0x00UL, 1U);
    lantern_mmio_write32(pwch1 + 0x00UL, 1U);
    lantern_mmio_write32(p2m1  + 0x00UL, 1U);
}

static inline void sro_stop_pair(void)
{
    uintptr_t p2m0  = g_tap_p2m0;
    uintptr_t pwch0 = g_tap_pwch0;
    lantern_mmio_write32(p2m0  + 0x00UL, 2U);
    lantern_mmio_write32(p2m0  + 0x100UL, 2U);
    lantern_mmio_write32(pwch0 + 0x00UL, 2U);
    lantern_mmio_write32(pwch0 + 0x100UL, 2U);
}

static void sro_stop_pair_wait(void)
{
    uintptr_t p2m0  = g_tap_p2m0;
    uintptr_t pwch0 = g_tap_pwch0;
    sro_stop_pair();
#ifndef LANTERN_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
    uint64_t deadline = lantern_cntvct() + 5ULL * S5II_TICKS_PER_MS;
    while (lantern_cntvct() < deadline) {
        if ((lantern_mmio_read32(p2m0) & 3U) == 2U &&
            (lantern_mmio_read32(p2m0 + 0x100UL) & 3U) == 2U &&
            (lantern_mmio_read32(pwch0) & 3U) == 2U &&
            (lantern_mmio_read32(pwch0 + 0x100UL) & 3U) == 2U)
            break;
    }
#endif
}

/* Round for the one-decimal HUD and sidecar, leaving native timestamps
 * and the nominal rational rate in the file untouched. */
static uint32_t measured_fps10(uint32_t intervals, uint64_t ticks)
{
    if (!ticks) return 0;
    return (uint32_t)(((uint64_t)intervals * S5II_CNTVCT_HZ * 10ULL + ticks / 2) / ticks);
}

/* Sensor frames that went by between two recorded frames without being recorded: the loop was
 * still busy when they landed (a VSYNC overrun skips one or more) or no frame came in time. */
static uint32_t frames_skipped(uint64_t prev_ticks, uint64_t ticks, uint64_t period_ticks)
{
    if (period_ticks == 0ULL || ticks <= prev_ticks) return 0U;
    uint64_t n = (ticks - prev_ticks + period_ticks / 2ULL) / period_ticks;
    return (n > 1ULL) ? (uint32_t)(n - 1ULL) : 0U;
}

/* SRO continuously scans the armed bank. A high-priority producer sleeps
 * between PWF polls, stops the pair on both completions and publishes only
 * frozen banks. The consumer retains its bank through the AUTO probe.
 * A full ring pauses acquisition. Never overwrite an unread frame. */
enum { SRO_QUEUE_BANKS = 3 };
typedef struct {
    uint64_t pa[SRO_QUEUE_BANKS], ticks[SRO_QUEUE_BANKS];
    uint32_t stride, produced, released, stop, exited, error, stalls;
} sro_queue_t;
static sro_queue_t sro_q;

static bool sro_can_arm(uint32_t produced, uint32_t released)
{
    return (uint32_t)(produced - released) < SRO_QUEUE_BANKS;
}

#ifndef LANTERN_HOST_TEST
static void sro_producer(int32_t stacd, void *arg)
{
    (void)stacd; (void)arg;
    uint32_t head = 0;
    bool paused = false;
    while (!__atomic_load_n(&sro_q.stop, __ATOMIC_ACQUIRE)) {
        if (!sro_can_arm(head, __atomic_load_n(&sro_q.released, __ATOMIC_ACQUIRE))) {
            if (!paused) ++sro_q.stalls;
            paused = true;
            kern_sleep_ms(1);
            continue;
        }
        paused = false;
        unsigned i = head % SRO_QUEUE_BANKS;
        sro_arm_bank(sro_q.pa[i], sro_q.stride);
        uint64_t start = lantern_cntvct();
        uint32_t flags = 0;
        for (;;) {
            if (__atomic_load_n(&sro_q.stop, __ATOMIC_ACQUIRE)) break;
            uint32_t a = lantern_mmio_read32(g_tap_pwch0 + 0x20UL);
            uint32_t b = lantern_mmio_read32(g_tap_pwch0 + 0x120UL);
            if ((a | b) & 0x110U) { flags = 2; break; }
            if (a & b & 1U) { flags = 1; break; }
            if (lantern_cntvct() - start > 220ULL*S5II_TICKS_PER_MS) break;
            kern_sleep_ms(1);
        }
        uint64_t stamp = lantern_cntvct();
        sro_stop_pair();
        if (flags != 1 || lantern_mmio_read32(g_tap_pwch0+0x24UL) ||
                          lantern_mmio_read32(g_tap_pwch0+0x124UL)) {
            __atomic_store_n(&sro_q.error, flags ? 2U : 1U, __ATOMIC_RELEASE);
            break;
        }
        sro_q.ticks[i] = stamp;
        __atomic_store_n(&sro_q.produced, ++head, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&sro_q.exited, 1U, __ATOMIC_RELEASE);
    ((enc_exd_tsk_fn)S5II_TK_EXD_TSK_VA)();
    for (;;) {}
}
#endif

static bool sro_queue_start(uint8_t *base, size_t bank_bytes, uint32_t stride)
{
#ifdef LANTERN_HOST_TEST
    (void)base; (void)bank_bytes; (void)stride;
    memset(&sro_q, 0, sizeof(sro_q));
    sro_q.exited = 1;
    return true;
#else
    memset(&sro_q, 0, sizeof(sro_q));
    sro_q.stride = stride;
    for (unsigned i=0; i<SRO_QUEUE_BANKS; ++i)
        sro_q.pa[i] = va_to_dma_pa(base + i*bank_bytes);
    enc_T_CTSK c;
    memset(&c, 0, sizeof(c));
    c.tskatr = 0x43U;
    c.task = sro_producer;
    c.itskpri = 117; /* above the three pri-118 encoders so V-blank bank capture never lags */
    c.sstksz = 0x8000;
    memcpy(c.dsname, "LBSRO", 5);
    int32_t tid = ((enc_cre_tsk_fn)S5II_TK_CRE_TSK_VA)(&c);
    return tid > 0 && !((enc_sta_tsk_fn)S5II_TK_STA_TSK_VA)(tid, 0);
#endif
}

static bool sro_queue_take(uint32_t seq, uint64_t *stamp, uint32_t *bus)
{
#ifdef LANTERN_HOST_TEST
    if (!sro_can_arm(seq, sro_q.released)) return false;
    host_hal_advance_ms(41U);
    sro_q.ticks[seq % SRO_QUEUE_BANKS] = lantern_cntvct();
    sro_q.produced = seq + 1U;
#endif
    uint64_t start = lantern_cntvct();
    while (seq == __atomic_load_n(&sro_q.produced, __ATOMIC_ACQUIRE)) {
        unsigned err = __atomic_load_n(&sro_q.error, __ATOMIC_ACQUIRE);
        if (err || lantern_cntvct()-start > 300ULL*S5II_TICKS_PER_MS) {
            *bus = err == 2;
            return false;
        }
        service_stream_writer();
        kern_raw_idle_keepalive_tick();
        kern_sleep_ms(1);
    }
    *stamp = sro_q.ticks[seq % SRO_QUEUE_BANKS];
    return true;
}

static void sro_queue_stop(void)
{
    __atomic_store_n(&sro_q.stop, 1U, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&sro_q.exited, __ATOMIC_ACQUIRE)) kern_sleep_ms(1);
}

static bool sro_wait_pwf_sync(uint32_t timeout_ms, bool require_fresh_edge,
                              uint32_t *overrun_out,
                              uint32_t *iflg0_out, uint32_t *iflg1_out,
                              uint32_t *bresp_out, uint64_t *done_ticks_out)
{
    uintptr_t pwch0 = g_tap_pwch0;
    uintptr_t pwch1 = pwch0 + 0x100UL;
    uint32_t f0 = 0, f1 = 0;

#ifndef LANTERN_HOST_TEST
    /* ZERO-TEAR GUARANTEE: SRO0_PWCH runs continuously while TRG=1. If PWF is
     * ALREADY set at entry (because CPU encode exceeded 1 frame period), the
     * bank is currently being overwritten mid-scanout! Clear stale PWF (W1C)
     * and wait for the NEXT fresh 0->1 V-blank completion edge so every frame
     * is 100% locked to V-blank with zero horizontal tearing. */
    if (require_fresh_edge) {
        uint32_t init0 = lantern_mmio_read32(pwch0 + 0x20UL);
        uint32_t init1 = lantern_mmio_read32(pwch1 + 0x20UL);
        if (((init0 | init1) & 1U) != 0U) {
            if (overrun_out) (*overrun_out)++;
            lantern_mmio_write32(pwch0 + 0x20UL, 0x111U);
            lantern_mmio_write32(pwch1 + 0x20UL, 0x111U);
        }
    }

    uint64_t deadline = lantern_cntvct() + (uint64_t)timeout_ms * S5II_TICKS_PER_MS;
    while (lantern_cntvct() < deadline) {
        f0 = lantern_mmio_read32(pwch0 + 0x20UL);
        f1 = lantern_mmio_read32(pwch1 + 0x20UL);
        /* Wait until BOTH even (ch0) and odd (ch1) channels report PWF (or any error flag) */
        if (((f0 & 1U) != 0U && (f1 & 1U) != 0U) || (((f0 | f1) & 0x110U) != 0U))
            break;
        service_stream_writer();
        kern_raw_idle_keepalive_tick();
        kern_sleep_ms(1);
    }
#else
    (void)timeout_ms;
    (void)require_fresh_edge;
    (void)overrun_out;
    f0 = lantern_mmio_read32(pwch0 + 0x20UL) & 1U;
    f1 = lantern_mmio_read32(pwch1 + 0x20UL) & 1U;
    host_hal_advance_ms(41U);
#endif
    uint64_t t_done = lantern_cntvct();
    uint32_t br = lantern_mmio_read32(pwch0 + 0x24UL) | lantern_mmio_read32(pwch1 + 0x24UL);
    if (iflg0_out)      *iflg0_out = f0;
    if (iflg1_out)      *iflg1_out = f1;
    if (bresp_out)      *bresp_out = br;
    if (done_ticks_out) *done_ticks_out = t_done;
    return ((f0 & 1U) != 0U && (f1 & 1U) != 0U && ((f0 | f1) & 0x110U) == 0U);
}

static bool sro_wait_pwf(uint32_t timeout_ms, uint32_t *iflg0_out, uint32_t *iflg1_out,
                         uint32_t *bresp_out, uint64_t *done_ticks_out)
{
    return sro_wait_pwf_sync(timeout_ms, false, NULL, iflg0_out, iflg1_out, bresp_out, done_ticks_out);
}

/* ============================================================================
 * 1. Self-Restoring P2MCTL 12-Bit / 8-Bit Hardware Packing Probe (\DATA\RAWFMT.TXT)
 * ============================================================================ */
int kern_raw_fmt_probe(lantern_raw_fmt_result_t *out)
{
    if (!g_raw_pool || g_raw_pool_cap < 65536U || !g_raw_txt || g_raw_txt_cap < 4096U)
        return -1;

    lantern_raw_fmt_result_t res;
    memset(&res, 0, sizeof(res));

    g_tap_p2m0  = S5II_IMPRO_SRO0_P2M0_BASE;
    g_tap_pwch0 = S5II_IMPRO_SRO0_PWCH0_BASE;
    if (sro_pair_is_busy()) {
        snprintf(res.detail, sizeof(res.detail), "REFUSED: SRO0_PWCH busy");
        if (out) *out = res;
        return -16;
    }

    sro_geom_t base_g;
    if (!read_live_b2b0_geom(&base_g, false)) {
        snprintf(res.detail, sizeof(res.detail), "ERR tap %ux%u unsupported", base_g.w_px, 2U * base_g.h_half);
        if (out) *out = res;
        return -22;
    }
    res.width_px     = base_g.w_px;
    res.height_lines = base_g.h_half * 2U;

    typedef struct {
        const char *name;
        uint32_t    p2m_ctl;
        uint32_t    p2m_bsft;
        uint32_t    pw_dw;
        uint32_t    bpp_num; /* bytes/px numerator */
        uint32_t    bpp_den; /* bytes/px denominator */
    } fmt_cand_t;

    static const fmt_cand_t k_cands[4] = {
        { "16B_BASE",   0x00000300U, 0U, 1U, 2U, 1U },
        { "12P_S4_DW1", 0x00000200U, 4U, 1U, 3U, 2U },
        { "12P_S4_DW0", 0x00000200U, 4U, 0U, 3U, 2U },
        { "8B_S8_DW0",  0x00000000U, 8U, 0U, 1U, 1U },
    };

    size_t pos = 0, cap = g_raw_txt_cap;
    pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — SRO0_P2M HARDWARE PACKING PROBE\n"
        "SCHEMA=rawfmt-v1\n"
        "FW_ID=%s\n"
        "GEOM=%ux%u\n"
        "# IDX NAME P2MCTL PBSFT PWDW ROW_STRIDE FRAME_B NON_SENT IFLG0 IFLG1 BRESP MS FIRST16\n",
        LANTERN_FW_ID_STR, (unsigned)res.width_px, (unsigned)res.height_lines);

    bool saved_12p = false;
    sro_saved_ch_t sv0, sv1;
    uintptr_t p2m0  = S5II_IMPRO_SRO0_P2M0_BASE;
    uintptr_t pwch0 = S5II_IMPRO_SRO0_PWCH0_BASE;

    for (uint32_t c = 0; c < 4U; c++) {
        sro_geom_t g = base_g;
        g.p2m_ctl    = k_cands[c].p2m_ctl;
        g.p2m_bsft   = k_cands[c].p2m_bsft;
        g.pw_dw      = k_cands[c].pw_dw;
        uint32_t rb  = (g.w_px * k_cands[c].bpp_num) / k_cands[c].bpp_den;
        g.row_stride = align_up_u32(rb, 64U);
        g.pair_lsize = g.row_stride * 2U;

        size_t fbytes = (size_t)g.pair_lsize * (size_t)g.h_half;
        if (fbytes > g_raw_pool_cap) {
            g.h_half = (uint32_t)(g_raw_pool_cap / (size_t)g.pair_lsize);
            fbytes   = (size_t)g.pair_lsize * (size_t)g.h_half;
        }

        memset(g_raw_pool, 0xA5, fbytes);
#ifndef LANTERN_HOST_TEST
        lantern_dc_cvac_range((uintptr_t)g_raw_pool, fbytes);
        lantern_dc_ivac_range((uintptr_t)g_raw_pool, fbytes);
#endif
        sro_save_ch(p2m0, pwch0, &sv0);
        sro_save_ch(p2m0 + 0x100UL, pwch0 + 0x100UL, &sv1);

        uint64_t pa0 = va_to_dma_pa(g_raw_pool);
        sro_configure_regs(&g, pa0);
        uint64_t t0 = lantern_cntvct();
        sro_arm_bank(pa0, g.row_stride);

        uint32_t f0 = 0, f1 = 0, br = 0;
        uint64_t t1 = t0;
        bool ok = sro_wait_pwf(180U, &f0, &f1, &br, &t1);

        sro_restore_ch(p2m0, pwch0, &sv0);
        sro_restore_ch(p2m0 + 0x100UL, pwch0 + 0x100UL, &sv1);

#ifndef LANTERN_HOST_TEST
        lantern_dc_ivac_range((uintptr_t)g_raw_pool, fbytes);
#else
        if (ok) {
            for (size_t i = 0; i < fbytes; i++)
                g_raw_pool[i] = (uint8_t)((i * (11U + c * 7U) + 0x22U) & 0xFFU);
        }
#endif
        uint32_t non_sent = 0;
        for (size_t i = 0; i < fbytes; i++) {
            if (g_raw_pool[i] != 0xA5U) non_sent++;
        }

        res.non_sentinel[c] = non_sent;
        res.elapsed_ms[c]   = (uint32_t)((t1 > t0 ? (t1 - t0) : 0ULL) / S5II_TICKS_PER_MS);
        res.intflg[c]       = f0 | (f1 << 16);
        res.bresp[c]        = br;
        if (ok && br == 0U && non_sent > 0U) {
            res.pass_mask |= (uint8_t)(1U << c);
            if (!saved_12p && (c == 1U || c == 2U)) {
                int fd = kern_broker_file_open("\\DATA\\RAW12P.BIN", LANTERN_FMODE_WRITE, NULL, 0);
                if (fd >= 1) {
                    size_t w = 0;
                    (void)kern_broker_file_write_fd_chunk(fd, g_raw_pool, fbytes, 4194304U, &w);
                    (void)kern_broker_file_close(fd);
                    saved_12p = true;
                }
            }
        }

        char hex32[36];
        size_t hp = 0;
        for (size_t i = 0; i < 16U && i < fbytes; i++) {
            hp += (size_t)snprintf(hex32 + hp, sizeof(hex32) - hp, "%02x", (unsigned)g_raw_pool[i]);
        }
        if (pos + 180U < cap) {
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                "CAND %u %-10s 0x%03x %u %u %u %u %u 0x%x 0x%x 0x%x %u %s\n",
                (unsigned)c, k_cands[c].name, (unsigned)g.p2m_ctl, (unsigned)g.p2m_bsft,
                (unsigned)g.pw_dw, (unsigned)g.row_stride, (unsigned)fbytes,
                (unsigned)non_sent, (unsigned)f0, (unsigned)f1, (unsigned)br,
                (unsigned)res.elapsed_ms[c], hex32);
        }
    }

    char outp[64];
    outp[0] = '\0';
    int wrc = kern_broker_file_write("\\DATA\\RAWFMT.TXT", g_raw_txt, pos, outp, sizeof(outp));
    strncpy(res.out_path, outp[0] ? outp : "\\DATA\\RAWFMT.TXT", sizeof(res.out_path) - 1);
    snprintf(res.detail, sizeof(res.detail), "MASK=0x%x (16b:%u 12pA:%u 12pB:%u 8b:%u) -> RAWFMT.TXT",
             (unsigned)res.pass_mask,
             (res.pass_mask & 1U) ? 1U : 0U, (res.pass_mask & 2U) ? 1U : 0U,
             (res.pass_mask & 4U) ? 1U : 0U, (res.pass_mask & 8U) ? 1U : 0U);
    lantern_log_printf("RAWFMT: %s\n", res.detail);
    if (out) *out = res;
    return wrc;
}

/* ============================================================================
 * 2. Multi-Frame Direct Internal Bayer RAW Recorder (STREAM & BURST)
 *    + Synced Internal 48 kHz 16-bit Stereo WAV Audio Capture
 * ============================================================================ */
/* Audio ring: the capture callback writes at g_aud_w, the recorder loop drains
 * from g_aud_r into S5AU chunks in the clip, so takes are not limited by RAM.
 * Both counters only grow (bytes since take start); the ring offset is
 * counter % g_aud_pcm_cap. Only the callback writes g_aud_w and the gap
 * fields, only the recorder writes g_aud_r. */
static uint8_t          *g_aud_pcm_buf       = NULL;
static size_t            g_aud_pcm_cap       = 0;
static volatile uint64_t g_aud_w             = 0;
static volatile uint64_t g_aud_r             = 0;
static volatile uint32_t g_aud_cb_hits       = 0;
static volatile uint32_t g_aud_overflow      = 0; /* callbacks dropped because the ring was full */
static volatile uint64_t g_aud_gap_at        = 0; /* g_aud_w where the first unhandled loss happened */
static volatile uint64_t g_aud_gap_bytes     = 0; /* bytes lost there (ring stalls are back to back) */
static volatile uint32_t g_aud_block_bytes   = 0; /* size of the first capture block */
static volatile uint64_t g_aud_first_ticks   = 0; /* CNTVCT at the first audio block (for A/V sync) */
static volatile uint64_t g_aud_last_ticks    = 0; /* CNTVCT at the latest audio block */
static volatile uint8_t  g_aud_peak_hold     = 0;
static volatile uint8_t  g_aud_peak_hold_r   = 0;
static char              g_txt_readout[768];
static uint32_t          g_txt_audio_chunks  = 0; /* for the clip TXT of the segment being closed */
static uint8_t           g_txt_audio_4ch     = 0;
static uint8_t           g_txt_enc_cores     = 1;
static uint8_t           g_txt_auto_q        = 0;
static uint32_t          g_txt_q_frames[4];    /* frames per LOG9/8/7/6 in AUTO quality */
static uint16_t          g_txt_s5r2_k_min    = 0;
static uint16_t          g_txt_s5r2_k_max    = 0;
static uint32_t          g_camera_iso_start;
static const char       *g_txt_iso_src       = "MANUAL";  /* ISO_SOURCE in RAWnnn.TXT */
/* STREAM loop timing: the HUD is redrawn only while the frame still has room for it. */
static uint32_t          g_txt_hud_draws     = 0;
static uint32_t          g_txt_hud_skips     = 0;  /* redraws put off because the frame ran late */
static uint32_t          g_txt_hud_max_us    = 0;
static uint32_t          g_txt_loop_max_us   = 0;  /* frame done -> back waiting for the next one */
static uint32_t          g_txt_scope_steps, g_txt_scope_max_us, g_txt_scope_samples, g_txt_scope_modes;
static char              g_txt_date_time[24];
static char              g_txt_tc_start[16];
static uint8_t           g_raw_tc_mode;
static uint8_t           g_raw_ltc_mute;
static uint8_t           g_raw_tod_hh, g_raw_tod_mm, g_raw_tod_ss;
static uint32_t          g_raw_tc_fps = 24U;
static bool              g_raw_tc_fractional;
static kern_ltc_state_t  g_raw_first_lock;
static kern_audio_dsp_t  g_raw_aud_dsp;
static int16_t           g_aud_fx_tmp[2048U * 2U];

static void raw_fill_progress_tc(lantern_raw_rec_progress_t *prog)
{
    if (!prog) return;
    kern_ltc_state_t ltc;
    kern_ltc_get(&ltc);
    if (ltc.locked) {
        prog->ltc_flags = (uint8_t)(1U | ((ltc.channel & 1U) << 1) | ((ltc.drop_frame & 1U) << 2));
        prog->ltc_hh = ltc.hh; prog->ltc_mm = ltc.mm;
        prog->ltc_ss = ltc.ss; prog->ltc_ff = ltc.ff;
        return;
    }
    if (g_raw_tc_mode == LRAW_TC_LTC_JAM &&
        kern_ltc_jam_now(lantern_cntvct(), S5II_CNTVCT_HZ,
                         &prog->ltc_hh, &prog->ltc_mm, &prog->ltc_ss, &prog->ltc_ff, &ltc.drop_frame)) {
        prog->ltc_flags = (uint8_t)(1U | ((ltc.drop_frame & 1U) << 2) | (1U << 3)); /* bit3 = JAM */
        return;
    }
    if (g_raw_tc_mode == LRAW_TC_TOD) {
        kern_tc_from_base(g_raw_tod_hh, g_raw_tod_mm, g_raw_tod_ss,
                          prog->elapsed_ms, g_raw_tc_fps,
                          &prog->ltc_hh, &prog->ltc_mm, &prog->ltc_ss, &prog->ltc_ff);
        prog->ltc_flags = (uint8_t)(1U | (1U << 4)); /* bit4 = TOD */
    }
}
static uint16_t          g_txt_temp_start_dc, g_txt_temp_max_dc, g_txt_soc_max_dc;
static uint32_t          g_txt_fan_state;
static uint32_t          g_txt_scope_forced;
/* Key packets during the take (see kern_input_key_counts) and the key that ended it. */
static uint32_t          g_txt_keys0[5];
static const char       *g_txt_stop_key;
extern void kern_input_key_counts(uint32_t out[5]);
extern int  kern_input_rec_gpio(char *out, size_t cap);
extern void kern_input_rec_gpio_checks(uint32_t *seen, uint32_t *missed);
static uint64_t g_stream_wait_ticks, g_stream_app_us, g_stream_slot_ticks;
static uint32_t g_stream_slots;
static uint32_t g_stream_frames, g_cpu_late, g_write_late, g_sen_retries;
static bool g_txt_fast_blk16;
static uint32_t g_sen_stale, g_sen_mismatch, g_sen_retry_hud, g_parallel_appends;
static uint32_t          g_txt_late_frames   = 0;  /* loops longer than one frame period */
static uint32_t          g_txt_timeouts      = 0;  /* waits of 220 ms that saw no frame */
static uint32_t          g_txt_pred_frames[3];     /* S5RAW 2 frames per BRICE2 predictor (MED/AVG/LEFT) */
static uint32_t          g_txt_ll_frames     = 0;  /* lossless frames of a 12-bit lossless AUTO take */
/* Where a frame's time goes: frame done -> loop awake, encode, copy into the write ring. */
static uint32_t          g_txt_wake_max_us   = 0;
static uint32_t          g_txt_append_max_us = 0;
static uint64_t          g_txt_late_wake_us  = 0;  /* sums over the late loops */
static uint64_t          g_txt_late_enc_us   = 0;
static uint64_t          g_txt_late_app_us   = 0;
static volatile uint32_t g_aud_hud_epoch     = 0;
static uint32_t          g_aud_cb_seen_epoch = 0;

/* Pure-integer log-dBFS meter (-54 dBFS..0 dBFS -> 0..100%, zero FP/NEON!):
 * peak<=64 (-54 dB)->0%, 256 (-42 dB)->22%, 1024 (-30 dB)->44%,
 * 4096 (-18 dB)->66%, 8192 (-12 dB)->77%, 16384 (-6 dB)->88%, 32768->100%. */
static inline uint8_t pcm_peak_to_db_pct(uint32_t peak)
{
    if (peak <= 64U) return 0U;
    if (peak >= 32768U) return 100U;
    uint32_t msb  = 31U - (uint32_t)__builtin_clz(peak); /* 6..14 */
    uint32_t oct  = msb - 6U;                            /* 0..8 */
    uint32_t frac = ((peak - (1U << msb)) << 4) >> msb;  /* 0..15 */
    uint32_t pct  = ((oct * 16U + frac) * 100U) / 144U;
    return (pct > 100U) ? 100U : (uint8_t)pct;
}

static void raw_audrec_cb(const int16_t *pcm_s16, uint32_t frames, uint32_t sample_rate)
{
    (void)sample_rate;
    if (!pcm_s16 || frames == 0U) return;
    if (__atomic_load_n(&g_aud_first_ticks, __ATOMIC_RELAXED) == 0ULL)
        __atomic_store_n(&g_aud_first_ticks, lantern_cntvct(), __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_last_ticks, lantern_cntvct(), __ATOMIC_RELEASE);
    size_t bytes = (size_t)frames * 4U; /* 16-bit stereo = 4 B/frame */
    if (__atomic_load_n(&g_aud_block_bytes, __ATOMIC_RELAXED) == 0U)
        __atomic_store_n(&g_aud_block_bytes, (uint32_t)bytes, __ATOMIC_RELEASE);

    /* Log-dBFS peak VU per channel with single-writer epoch peak-hold (zero FP/NEON, zero LSE!) */
    uint32_t peak_l = 0U, peak_r = 0U;
    uint32_t nsamp = frames * 2U;
    for (uint32_t i = 0; i < nsamp; i += 2U) {
        int32_t l = (int32_t)pcm_s16[i];
        int32_t r = (int32_t)pcm_s16[i + 1U];
        uint32_t al = (l < 0) ? (uint32_t)(-l) : (uint32_t)l;
        uint32_t ar = (r < 0) ? (uint32_t)(-r) : (uint32_t)r;
        if (al > peak_l) peak_l = al;
        if (ar > peak_r) peak_r = ar;
    }
    uint8_t pct_l = pcm_peak_to_db_pct(peak_l);
    uint8_t pct_r = pcm_peak_to_db_pct(peak_r);
    uint32_t ep = __atomic_load_n(&g_aud_hud_epoch, __ATOMIC_ACQUIRE);
    bool fresh = (ep != g_aud_cb_seen_epoch);
    uint8_t prev_l = fresh ? 0U : __atomic_load_n(&g_aud_peak_hold, __ATOMIC_RELAXED);
    uint8_t prev_r = fresh ? 0U : __atomic_load_n(&g_aud_peak_hold_r, __ATOMIC_RELAXED);
    g_aud_cb_seen_epoch = ep;
    if (pct_l > prev_l) prev_l = pct_l;
    if (pct_r > prev_r) prev_r = pct_r;
    __atomic_store_n(&g_aud_peak_hold, prev_l, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_peak_hold_r, prev_r, __ATOMIC_RELEASE);

    /* Real-time pure-integer SMPTE 12M LTC detection on both L/R mic channels */
    kern_ltc_feed_s16(pcm_s16, frames);
    kern_ltc_state_t ltc_now;
    kern_ltc_get(&ltc_now);
    if (ltc_now.locked) {
        if (!g_raw_first_lock.locked) g_raw_first_lock = ltc_now;
        else if (ltc_now.channel == g_raw_first_lock.channel && ltc_now.frames_ok > g_raw_first_lock.frames_ok)
            g_raw_first_lock.frames_ok = ltc_now.frames_ok;
        if (g_raw_tc_mode == LRAW_TC_LTC_JAM)
            kern_ltc_jam_update(lantern_cntvct(), g_raw_tc_fps, g_raw_tc_fractional);
    }

    const bool need_mute = (g_raw_ltc_mute != 0U && ltc_now.locked != 0U);
    const bool need_dsp  = (g_raw_aud_dsp.cfg.enabled != 0U);

    uint8_t *dst = g_aud_pcm_buf;
    size_t   cap = g_aud_pcm_cap;
    if (dst && cap > 0U) {
        uint64_t w = __atomic_load_n(&g_aud_w, __ATOMIC_RELAXED);
        uint64_t r = __atomic_load_n(&g_aud_r, __ATOMIC_ACQUIRE);
        if (w - r + bytes <= cap) {
            if (!need_mute && !need_dsp) {
                size_t off   = (size_t)(w % cap);
                size_t first = (cap - off < bytes) ? (cap - off) : bytes;
                memcpy(dst + off, pcm_s16, first);
                if (first < bytes) memcpy(dst, (const uint8_t *)pcm_s16 + first, bytes - first);
                __atomic_store_n(&g_aud_w, w + bytes, __ATOMIC_RELEASE);
            } else {
                uint32_t done = 0U;
                uint64_t cur_w = w;
                uint32_t fx_pk_l = 0U, fx_pk_r = 0U;
                while (done < frames) {
                    uint32_t n = frames - done;
                    if (n > 2048U) n = 2048U;
                    size_t nb = (size_t)n * 4U;
                    memcpy(g_aud_fx_tmp, pcm_s16 + (size_t)done * 2U, nb);
                    if (need_mute) {
                        uint32_t ch = ltc_now.channel & 1U;
                        for (uint32_t k = 0; k < n; ++k) g_aud_fx_tmp[k * 2U + ch] = 0;
                    }
                    if (need_dsp) {
                        kern_audio_dsp_process_s16(&g_raw_aud_dsp, g_aud_fx_tmp, n);
                        if (g_raw_aud_dsp.last_peak_l > fx_pk_l) fx_pk_l = g_raw_aud_dsp.last_peak_l;
                        if (g_raw_aud_dsp.last_peak_r > fx_pk_r) fx_pk_r = g_raw_aud_dsp.last_peak_r;
                    }
                    size_t off   = (size_t)(cur_w % cap);
                    size_t first = (cap - off < nb) ? (cap - off) : nb;
                    memcpy(dst + off, g_aud_fx_tmp, first);
                    if (first < nb) memcpy(dst, (const uint8_t *)g_aud_fx_tmp + first, nb - first);
                    cur_w += nb;
                    done += n;
                }
                __atomic_store_n(&g_aud_w, cur_w, __ATOMIC_RELEASE);
                if (need_dsp) {
                    uint8_t fpl = pcm_peak_to_db_pct(fx_pk_l);
                    uint8_t fpr = pcm_peak_to_db_pct(fx_pk_r);
                    __atomic_store_n(&g_aud_peak_hold, fpl, __ATOMIC_RELEASE);
                    __atomic_store_n(&g_aud_peak_hold_r, fpr, __ATOMIC_RELEASE);
                }
            }
        } else {
            /* Ring full (the recorder could not drain): remember where the
             * hole is so the next chunk is placed after it, keeping sync. */
            if (__atomic_load_n(&g_aud_gap_bytes, __ATOMIC_ACQUIRE) == 0ULL)
                __atomic_store_n(&g_aud_gap_at, w, __ATOMIC_RELEASE);
            __atomic_fetch_add(&g_aud_gap_bytes, (uint64_t)bytes, __ATOMIC_ACQ_REL);
            __atomic_fetch_add(&g_aud_overflow, 1U, __ATOMIC_RELAXED);
        }
    }
    __atomic_fetch_add(&g_aud_cb_hits, 1U, __ATOMIC_RELAXED);
}


#define AW_SLOTS_MAX 14U  /* up to 14 x 4 MiB = 56 MiB async RTOS SSD ring (clamped to 8 for SD/Linux) */

struct async_writer {
    int      fd;
    uint8_t *slot[AW_SLOTS_MAX];
    uint64_t frame_end[AW_SLOTS_MAX]; /* last whole frame ending in each pending slot */
    uint32_t nslots;
    size_t   slot_cap;
    size_t   wr_len;
    uint32_t wr_idx;
    uint32_t rd_idx;
    uint32_t queued;
    bool     async_inflight;
    bool     plane_mode;
    size_t   plane_bytes;   /* outstanding DMA read lease, including the metadata prefix */
    uint64_t total_written;
    uint64_t sd_wait_ticks;
    uint64_t submit_ticks;
    uint64_t slot_ticks;       /* smoothed completion time for full slots */
    uint32_t completed_slots;
    int      io_err;
};

/* Private writer handle outside the SD broker's descriptor range. */
#define RAW_SSD_FD 0x7ffffff0

static int clip_open(bool usb, uint32_t idx, const char *path, char *actual, size_t cap)
{
    if (!usb) return kern_broker_file_open(path, LANTERN_FMODE_WRITE, actual, cap);
    int rc = kern_ssd_open(idx);
    if (rc) return rc;
    snprintf(actual, cap, "SSD/RAW%03u.BIN", (unsigned)idx);
    return RAW_SSD_FD;
}

static int clip_close(int fd)
{
    return fd == RAW_SSD_FD ? kern_ssd_close() : kern_broker_file_close(fd);
}

static void aw_init(async_writer_t *aw, int fd, uint8_t *base, uint32_t nslots, size_t slot_cap,
                    uint64_t prev_wait_ticks)
{
    memset(aw, 0, sizeof(*aw));
    if (nslots < 2U) nslots = 2U;
    if (nslots > AW_SLOTS_MAX) nslots = AW_SLOTS_MAX;
    aw->fd            = fd;
    aw->nslots        = nslots;
    aw->slot_cap      = slot_cap;
    aw->sd_wait_ticks = prev_wait_ticks;
    for (uint32_t i = 0; i < nslots; i++) {
        aw->slot[i] = base + (size_t)i * slot_cap;
    }
}

/* Probe identical Bayer row pairs at the current and proposed noise
 * steps. An apparently cheaper quantizer can grow dark LL12 captures. */
static size_t auto_sample_size(const uint16_t *src, unsigned w, unsigned h, unsigned stride,
                               int step, uint8_t *scratch, size_t cap)
{
    size_t total = 0;
    for (unsigned i = 1; i <= 3; ++i) {
        unsigned y = ((h * i) / 4U) & ~1U;
        size_t n = s5r2_encode_rows(step < 0 ? S5RV_CODEC_S5R2_LL12 : S5RV_CODEC_S5R2_HQ,
                                   step < 0 ? 0 : s5r2_k_ladder[step],
                                   src, w, y, y+2, stride, scratch, cap, NULL, false);
        if (!n) return 0;
        total += n;
    }
    return total;
}

static int auto_step(const uint16_t *src, unsigned w, unsigned h, unsigned stride,
                     uint8_t *scratch, size_t cap, size_t payload, size_t budget,
                     int current, int limit)
{
    if (h < 6 || !payload || budget >= payload || current >= limit) return current;
    size_t ref = auto_sample_size(src, w, h, stride, current, scratch, cap);
    if (!ref) return current;
    size_t target = (uint64_t)ref * budget / payload;
    int lo = current < 0 ? 4 : current + 1, hi = limit;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        size_t n = auto_sample_size(src, w, h, stride, mid, scratch, cap);
        if (!n) return current;
        if (n <= target) hi = mid;
        else lo = mid + 1;
    }
    size_t bytes = auto_sample_size(src, w, h, stride, lo, scratch, cap);
    return bytes && bytes < ref ? lo : current;
}

/* The encoded slices have already been copied to independent writer
 * slots. Reuse the export workspace for just three unpacked row pairs.
 * Never sample the other bank, which can be receiving the next frame. */
static int auto_probe(const uint8_t *bank, const enc_sen_src_t *sen, bool wide,
                      unsigned w, unsigned h, unsigned stride, uint8_t *scratch, size_t cap,
                      size_t payload, size_t budget, int current, int limit)
{
    if (!sen && !wide)
        return auto_step((const uint16_t *)bank, w, h, stride, scratch, cap,
                         payload, budget, current, limit);
    size_t rows_bytes = (size_t)6 * w * sizeof(uint16_t);
    if (h < 8 || g_raw_txt_cap <= rows_bytes) return current;
    uint16_t *rows = (uint16_t *)g_raw_txt;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned y = ((h * (i+1)) / 4U) & ~1U;
        uint16_t *pair = rows + i * 2U * w;
        if (sen) fill_sen_pair(sen, y, w, pair);
        else unpack_dma_slice(bank + (size_t)y * stride, stride, pair, w, 2);
    }
    return auto_step(rows, w, 6, 2*w, (uint8_t *)g_raw_txt + rows_bytes,
                     g_raw_txt_cap - rows_bytes, payload, budget, current, limit);
}

#ifdef LANTERN_HOST_TEST
int kern_raw_host_auto_step(const uint16_t *src, unsigned w, unsigned h, uint8_t *scratch,
                            size_t cap, size_t payload, size_t budget, bool target24)
{
    return auto_step(src, w, h, 2*w, scratch, cap, payload, budget,
                     target24 ? 10 : -1, (target24 ? S5R2_K_STEPS : S5R2_NORMAL_STEPS) - 1);
}
#endif

/* Publish only after the writer acknowledges the slot containing the
 * last byte. A frame can span many slots and a slot can span many frames. */
static void aw_mark_frame(async_writer_t *aw, uint64_t end)
{
    if (aw->fd != RAW_SSD_FD || !kern_ssd_rtos_mounted()) return;
    if (aw->wr_len) aw->frame_end[aw->wr_idx] = end;
    else if (aw->queued) aw->frame_end[(aw->wr_idx + aw->nslots - 1U) % aw->nslots] = end;
    else if (!aw->io_err) aw->io_err = kern_exfat_ack_frame(end);
}

static void aw_complete(async_writer_t *aw, int rc, size_t wrote)
{
    uint64_t elapsed = lantern_cntvct() - aw->submit_ticks;
    aw->async_inflight = false;
    aw->total_written += wrote;
    if (!rc && wrote != aw->slot_cap) rc = -5;
    uint64_t end = aw->frame_end[aw->rd_idx];
    aw->frame_end[aw->rd_idx] = 0;
    if (!rc && end) rc = kern_exfat_ack_frame(end);
    if (!rc && elapsed) {
        aw->slot_ticks = aw->slot_ticks ? (aw->slot_ticks * 3 + elapsed) / 4 : elapsed;
        ++aw->completed_slots;
        g_stream_slot_ticks += elapsed;
        ++g_stream_slots;
    }
    aw->rd_idx = (aw->rd_idx + 1U) % aw->nslots;
    if (aw->queued > 0U) aw->queued--;
    if (rc && !aw->io_err) aw->io_err = rc;
}

static int aw_finish_plane(async_writer_t *aw)
{
    if (!aw->plane_bytes) return aw->io_err;
    uint64_t t = lantern_cntvct();
    size_t wrote = 0;
    int rc = kern_ssd_wait(&wrote);
    aw->sd_wait_ticks += lantern_cntvct() - t;
    aw->total_written += wrote;
    if (!rc && wrote != aw->plane_bytes) rc = -5;
    aw->plane_bytes = 0;
    if (rc && !aw->io_err) aw->io_err = rc;
    return aw->io_err;
}

/* Non-blocking pump: reap a completed async write and immediately start the next queued slot. */
static void aw_pump(async_writer_t *aw)
{
    if (!aw) return;
    if (aw->plane_bytes) {
        if (kern_ssd_busy()) return;
        (void)aw_finish_plane(aw);
    }
    if (aw->async_inflight && !(aw->fd == RAW_SSD_FD ? kern_ssd_busy() : kern_broker_file_write_fd_async_busy())) {
        size_t wrote = 0;
        int rc = aw->fd == RAW_SSD_FD ? kern_ssd_wait(&wrote) : kern_broker_file_write_fd_async_wait(&wrote);
        aw_complete(aw, rc, wrote);
    }
    if (!aw->async_inflight && aw->queued > 0U && aw->io_err == 0 && aw->fd >= 1) {
        aw->submit_ticks = lantern_cntvct();
        int rc = aw->fd == RAW_SSD_FD ? kern_ssd_submit(aw->slot[aw->rd_idx], aw->slot_cap) :
            kern_broker_file_write_fd_async_start(
            aw->fd, aw->slot[aw->rd_idx], aw->slot_cap, (uint32_t)aw->slot_cap);
        if (rc != 0) {
            aw->io_err = rc;
        } else {
            aw->async_inflight = true;
        }
    }
}

static void service_stream_writer(void)
{
    /* Retire even a single slot promptly so AUTO sees write time
     * independent of the interval between consecutive frames. */
    if (stream_writer && (stream_writer->async_inflight || stream_writer->plane_bytes)) aw_pump(stream_writer);
}

static int aw_wait_one(async_writer_t *aw)
{
    if (!aw->async_inflight) {
        aw_pump(aw);
        if (!aw->async_inflight) return aw->io_err;
    }
    uint64_t w0 = lantern_cntvct();
    size_t wrote = 0;
    int rc = aw->fd == RAW_SSD_FD ? kern_ssd_wait(&wrote) : kern_broker_file_write_fd_async_wait(&wrote);
    uint64_t w1 = lantern_cntvct();
    if (w1 > w0) aw->sd_wait_ticks += (w1 - w0);
    aw_complete(aw, rc, wrote);
    aw_pump(aw);
    return aw->io_err;
}

static int aw_append(async_writer_t *aw, const void *data, size_t len)
{
    if (!aw || aw->fd < 1 || !data || len == 0U) return aw ? (aw->io_err ? aw->io_err : -22) : -22;
    if (aw->io_err != 0) return aw->io_err;
    const uint8_t *p = (const uint8_t *)data;
    while (len > 0U) {
        size_t space = aw->slot_cap - aw->wr_len;
        size_t take  = (len < space) ? len : space;
        /* Rows and frame headers are word sized but may be 4 mod 8.
         * The freestanding memcpy falls back to a byte loop in that case.
         * Use aligned word loads/stores even when the two alignments differ. */
        uint8_t *dst = aw->slot[aw->wr_idx] + aw->wr_len;
#ifndef LANTERN_HOST_TEST
        /* Variable-size compressed slices rarely share the destination's
         * byte alignment. Avoid the freestanding byte copy on large spans. */
        if (take >= 256U) {
            lb_fast_copy_nt_a64(dst, p, take);
        } else if ((((uintptr_t)dst | (uintptr_t)p) & 3U) == 0U && take >= 32U) {
            lb_fast_copy_w4_a64(dst, p, take);
        } else {
            memcpy(dst, p, take);
        }
#else
        if ((((uintptr_t)dst | (uintptr_t)p | take) & 3U) == 0U &&
            (((uintptr_t)dst | (uintptr_t)p) & 7U) != 0U) {
            typedef uint32_t word_t __attribute__((may_alias));
            word_t *restrict d = (word_t *)dst;
            const word_t *restrict src = (const word_t *)p;
            for (size_t i = 0; i < take / 4U; ++i) d[i] = src[i];
        } else {
            memcpy(dst, p, take);
        }
#endif
        aw->wr_len += take;
        p          += take;
        len        -= take;

        if (aw->wr_len == aw->slot_cap) {
            aw->wr_idx = (aw->wr_idx + 1U) % aw->nslots;
            aw->wr_len = 0U;
            aw->queued++;
            aw_pump(aw);
            kern_raw_keepalive_tick();
            while (aw->queued >= aw->nslots && aw->io_err == 0) {
                if (aw_wait_one(aw) != 0) return aw->io_err;
            }
            if (aw->io_err != 0) return aw->io_err;
        }
    }
    return 0;
}

/* The encoder has already measured every slice. Reserve disjoint spans
 * in the contiguous free part of the ring (aw_init), including wraparound.
 * Only the recorder advances the queue, after the copy workers have joined.
 * Leave a partial slot available. Under pressure use the blocking path. */
static int aw_append_slices(async_writer_t *aw, enc_job_t *j, size_t bytes)
{
    if (aw->io_err) return aw->io_err;
    size_t available = (aw->nslots - aw->queued) * aw->slot_cap - aw->wr_len;
    if (!j->sen_direct || !j->sen.down2x || j->nbands < 2U ||
        bytes < 256U * 1024U || bytes >= available) {
        for (uint32_t i = 0; i < j->nslices; ++i) {
            int rc = aw_append(aw, j->out_base + (size_t)i * j->slice_cap, j->slice_len[i]);
            if (rc) return rc;
        }
        return 0;
    }
    j->stage_size = aw->nslots * aw->slot_cap;
    size_t off = aw->wr_idx * aw->slot_cap + aw->wr_len;
    for (uint32_t i = 0; i < j->nslices; ++i) {
        j->stage_off[i] = off;
        off += j->slice_len[i];
        if (off >= j->stage_size) off -= j->stage_size;
    }
    j->stage_base = aw->slot[0];
    __atomic_store_n(&j->next_slice, 0U, __ATOMIC_RELEASE);
    /* On timeout the last worker may still hold the reservation.
     * Leave its pointers intact until enc_pool_stop has joined it. */
    if (!enc_dispatch(j->nbands)) {
        aw->io_err = -5;
        return aw->io_err;
    }
    j->stage_base = NULL;

    ++g_parallel_appends;
    aw->wr_len += bytes;
    while (aw->wr_len >= aw->slot_cap) {
        aw->wr_len -= aw->slot_cap;
        aw->wr_idx = (aw->wr_idx + 1U) % aw->nslots;
        ++aw->queued;
    }
    aw_pump(aw);
    return aw->io_err;
}

#ifdef LANTERN_HOST_TEST
bool kern_raw_host_stage_wrap(void)
{
    /* Start 31 KiB before the ring wraps. The first slice straddles the
     * boundary. Slot 2 belongs to the writer and must remain untouched. */
    enum { CAP = 128 * 1024, SIZE = 4 * CAP, START = SIZE - 31 * 1024, STRIDE = 65536 };
    static uint8_t ring[SIZE], src[5 * STRIDE];
    memset(ring, 0xCC, sizeof(ring));
    async_writer_t aw;
    aw_init(&aw, 0, ring, 4, CAP, 0);
    aw.queued = 1;
    aw.rd_idx = 2;
    aw.wr_idx = 3;
    aw.wr_len = START % CAP;
    enc_job_t *j = &g_enc_job;
    memset(j, 0, sizeof(*j));
    j->sen_direct = j->sen.down2x = true;
    j->nbands = 3;
    j->nslices = 5;
    j->slice_cap = STRIDE;
    j->out_base = src;
    size_t bytes = 0;
    for (unsigned i = 0; i < j->nslices; ++i) {
        j->slice_len[i] = 54000 + i * 4;
        for (size_t k = 0; k < j->slice_len[i]; ++k)
            src[i * STRIDE + k] = (uint8_t)(bytes++ * 13);
    }
    bool ok = !aw_append_slices(&aw, j, bytes) && aw.queued == 3 &&
              aw.wr_idx == 1 && aw.wr_len == (START + bytes) % CAP;
    for (size_t k = 0; k < SIZE; ++k)
        if (ring[(START + k) % SIZE] != (k < bytes ? (uint8_t)(k * 13) : 0xCC)) ok = false;
    memset(j, 0, sizeof(*j));
    return ok;
}
#endif

static int aw_finish(async_writer_t *aw)
{
    (void)aw_finish_plane(aw);
    aw_pump(aw);
    /* A producer error cannot release a buffer still owned by the worker. */
    while (aw->async_inflight || (aw->queued > 0U && !aw->io_err)) {
        if (aw_wait_one(aw) != 0) break;
    }
    if (aw->io_err == 0 && aw->wr_len > 0U) {
        uint64_t w0 = lantern_cntvct();
        size_t wrote = 0;
        int rc;
        if (aw->fd == RAW_SSD_FD) {
            rc = kern_ssd_submit(aw->slot[aw->wr_idx], aw->wr_len);
            if (!rc) rc = kern_ssd_wait(&wrote);
        } else {
            rc = kern_broker_file_write_fd_chunk(
                aw->fd, aw->slot[aw->wr_idx], aw->wr_len, (uint32_t)aw->slot_cap, &wrote);
        }
        uint64_t w1 = lantern_cntvct();
        if (w1 > w0) aw->sd_wait_ticks += (w1 - w0);
        aw->total_written += wrote;
        if (!rc && wrote != aw->wr_len) rc = -5;
        if (!rc && aw->frame_end[aw->wr_idx])
            rc = kern_exfat_ack_frame(aw->frame_end[aw->wr_idx]);
        aw->frame_end[aw->wr_idx] = 0;
        aw->wr_len = 0U;
        if (rc != 0 && aw->io_err == 0) aw->io_err = rc;
    }
    return aw->io_err;
}

/* LBLOG can be older than a crashed take. Keep a small, closed SD
 * record of startup progress. No per-frame SD writes after frame one. */
static bool ssd_starting;
static void ssd_stage(const char *stage, int rc)
{
    char line[128], actual[64];
    int n = snprintf(line, sizeof(line), "STAGE=%s\nRC=%d\nTIME_MS=%u\nUSB2=%u\n",
                     stage, rc, kern_time_ms(), (unsigned)kern_ssd_slow_link());
    if (n > 0 && (size_t)n < sizeof(line))
        (void)kern_broker_file_write("\\DATA\\SSDREC.TXT", line, (size_t)n, actual, sizeof(actual));
}

/* Bound scratch usage independently of frame height. Begin with a blank
 * frame header, stream full slices in raster order and finalize the header
 * only after the last write succeeds. Supports ALL S5RAW 2 codecs + zero-copy SEN direct! */
static size_t stream_wide_s5r2(async_writer_t *aw, s5rv_codec_t codec, uint32_t enc_flags,
                               const uint8_t *src, const enc_sen_src_t *sen_base,
                               const sro_geom_t *g, s5rv_exposure_stats_t *stats,
                               bool crc, uint32_t *checksum, uint64_t *encode_ticks)
{
    /* Use the same private-tile stride as enc_run_band. LEFT needs
     * only six rows across three workers, freeing room for larger batches. */
    size_t tile = (size_t)g->w_px * 2U * (sen_base ? sen_tile_rows() : S5R2_SLICE_ROWS);
    uint16_t *unpack = (uint16_t *)g_raw_txt;
    uint8_t *dst = (uint8_t *)g_raw_txt + tile * ENC_BANDS_MAX;
    size_t cap = g_raw_txt_cap - tile * ENC_BANDS_MAX;
    size_t stride = S5R2_SLICE_ROWS * s5rv_codec_row_bound(codec, g->w_px);
    unsigned group = (stride > 0U) ? (unsigned)(cap / stride) : 0U;
    if (group > ENC_SLICES_MAX) group = ENC_SLICES_MAX;
    unsigned cores = g_enc_workers + 1U;
    if (group >= cores) group -= group % cores;
    if (!group || aw_finish(aw) || kern_ssd_frame_begin()) return 0;
    size_t total = 0;
    unsigned height = 2U * g->h_half;
    memset(stats, 0, sizeof(*stats));
    *checksum = 0;
    *encode_ticks = 0;
    for (unsigned y = 0; y < height; ) {
        unsigned rows = height - y;
        /* Start feeding USB promptly, then use full, balanced batches. */
        unsigned count = (!y && group > 6U) ? 6U : group;
        if (rows > count * S5R2_SLICE_ROWS) rows = count * S5R2_SLICE_ROWS;
        enc_sen_src_t sen_batch;
        const enc_sen_src_t *sen_ptr = NULL;
        if (sen_base) {
            sen_batch = *sen_base;
            sen_batch.sen_y0 = sen_base->down2x ? (y * 2U) : y;
            sen_ptr = &sen_batch;
        }
        s5rv_exposure_stats_t part;
        uint64_t t = lantern_cntvct();
        size_t length = enc_frame_ex(codec, enc_flags,
            sen_ptr ? NULL : (const uint16_t *)(src + (size_t)y * g->row_stride),
            g->w_px, rows, g->row_stride, dst, cap, &part,
            sen_ptr ? true : (g_tap_p2m0 != S5II_IMPRO_P2M0_BASE), false, unpack, sen_ptr);
        *encode_ticks += lantern_cntvct() - t;
        if (!length) {
            (void)aw_finish(aw);  /* reclaim any in-flight slot before rollback */
            return 0;
        }
        if (ssd_starting && !y) ssd_stage("ENCODED_FIRST_BATCH", 0);
        accum_stats(stats, &part);
        for (unsigned i = 0; i < g_enc_job.nslices; ++i) {
            const uint8_t *payload = dst + i*stride;
            size_t bytes = g_enc_job.slice_len[i];
            if (crc) *checksum = s5rv_crc32_extend(*checksum, payload, bytes);
            if (aw_append(aw, payload, bytes)) return 0;
            aw_pump(aw);
        }
        if (ssd_starting && !y) ssd_stage("WROTE_FIRST_BATCH", 0);
        total += length;
        y += rows;
    }
    stats->clip_pct_x10 = stats->sample_count ?
        (uint16_t)((uint64_t)stats->clipped_count * 1000 / stats->sample_count) : 0;
    if (aw_finish(aw)) return 0;
    ++g_enc_frames_mt;
    return total;
}

/* Only the rows used by the HUD need a CPU view of a native frame. */
static void sen_sparse_stats(const enc_sen_src_t *sen, unsigned width, unsigned height,
                             s5rv_exposure_stats_t *stats, bool sensor_only)
{
    if (stats) {
        memset(stats, 0, sizeof(*stats));
        const uint8_t *hlut = s5rv_codec_pwl_lut(S5RV_CODEC_LOG6_RAW);
        uint32_t y_step = (height >= 32U) ? (height / 16U) : 2U;
        uint32_t left_px = (sen->offset > sen->crop_x) ? (sen->offset - sen->crop_x) : 0U;
        if (left_px > width) left_px = width;
        uint32_t x_step = (width >= 64U) ? (width / 32U) : 2U;
        if (x_step < 2U) x_step = 2U;
        for (uint32_t y = 0; y < height; y += y_step) {
            uint32_t srow = sen->sen_y0 + y;
            const uint8_t *pl = sen->raw + (size_t)srow * sen->step;
            const uint8_t *pr = sen->right + (size_t)srow * sen->step;
#ifndef LANTERN_HOST_TEST
            if (sensor_only) {
                lantern_dc_ivac_range((uintptr_t)pl, sen->step);
                lantern_dc_ivac_range((uintptr_t)pr, sen->step);
                __asm__ volatile("dsb sy" ::: "memory");
            }
#else
            (void)sensor_only;
#endif
            for (uint32_t x = 0; x < width; x += x_step) {
                const uint8_t *row = x < left_px ? pl : pr;
                unsigned col = x < left_px ? sen->crop_x + x : x - left_px;
                uint32_t p12 = sen->words ? ((const uint16_t *)row)[col] >> (sen->unshifted ? 4 : 0)
                                          : hw12p_read_px(row, col);
                p12 &= 4095U;
                stats->hist16[hlut[p12] >> 2]++;
                stats->sample_count++;
                if (p12 >= S5RV_CLIP_12B) stats->clipped_count++;
                if (p12 > stats->peak_12b) stats->peak_12b = (uint16_t)p12;
            }
        }
        stats->clip_pct_x10 = stats->sample_count
            ? (uint16_t)(((uint64_t)stats->clipped_count * 1000ULL) / stats->sample_count) : 0U;
    }

}

/* The bank has a private metadata prefix immediately before the left
 * plane. Only headers, alignment and pending audio are CPU-written. */
static size_t stream_sensor_planes(async_writer_t *aw, const enc_sen_src_t *sen,
                                   unsigned width, unsigned height, uint32_t seq,
                                   uint64_t ticks, uint16_t prev_us,
                                   s5rv_exposure_stats_t *stats, uint64_t *encode_ticks)
{
    size_t bytes = (size_t)height * 2U * S5RV_PLANE_STEP;
    size_t used = aw->wr_len + sizeof(s5rv_frame_hdr_t);
    size_t prefix = align_up_sz(used + sizeof(s5rv_plane_hdr_t), 4096U);
    if (prefix > aw->slot_cap || aw->queued || aw->async_inflight ||
        sen->step != S5RV_PLANE_STEP || sen->right != sen->raw + bytes/2 ||
        !s5rv_plane_valid(width, height, sen->offset, sen->crop_x)) return 0;
    uint64_t t0 = lantern_cntvct();
    uint8_t *base = (uint8_t *)sen->raw - prefix;
    memcpy(base, aw->slot[aw->wr_idx], aw->wr_len);
    s5rv_plane_hdr_t d = { S5RV_PLANE_MAGIC, (uint32_t)(prefix - used),
                           (uint16_t)sen->offset, (uint16_t)sen->crop_x, 0 };
    d.hash = s5rv_plane_hash(&d);
    s5rv_frame_hdr_t fr = {0};
    fr.magic = S5RV_FRAME_MAGIC;
    fr.seq = seq;
    fr.ticks = ticks;
    fr.payload_bytes = (uint32_t)(bytes + d.skip);
    fr.encode_us = prev_us;
    fr.header_crc32 = s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32));
    memcpy(base + aw->wr_len, &fr, sizeof(fr));
    memcpy(base + used, &d, sizeof(d));
    memset(base + used + sizeof(d), 0, d.skip - sizeof(d));
    sen_sparse_stats(sen, width, height, stats, true);
    *encode_ticks = lantern_cntvct() - t0;
    if (aw_finish_plane(aw)) return 0;
    int rc = kern_ssd_submit_planes(base, prefix, bytes);
    if (rc) { aw->io_err = rc; return 0; }
    aw->plane_bytes = prefix + bytes;
    aw->wr_len = 0;
    return fr.payload_bytes;
}

/* Ultra-light direct-to-staging 3-core streamer for fixed-rate 6K/5K/4K RAW
 * (HW12P / LOG8_RAW / LOG7_RAW / LOG6_RAW).
 * Writes s5rv_frame_hdr_t up front (exact payload_bytes is deterministic), then
 * encodes SEN dual-pipe rows directly into the 4 MiB async SSD staging slots with
 * ZERO scratch buffer, ZERO second memcpy, ZERO seek-back, and ZERO pipeline drain! */
static size_t stream_fast_raw_sen(async_writer_t *aw, s5rv_codec_t codec,
                                  const enc_sen_src_t *sen, uint32_t width, uint32_t height,
                                  uint32_t seg_seq, uint64_t t_done, uint16_t prev_enc_us,
                                  s5rv_exposure_stats_t *stats, uint64_t *encode_ticks)
{
    static uint8_t row_tmp[16384] __attribute__((aligned(64)));
    uint32_t row_bytes = (uint32_t)s5rv_codec_fast_row_bytes(codec, width);
    if (!aw || !sen || row_bytes == 0U || row_bytes > sizeof(row_tmp)) return 0U;
    size_t plen = (size_t)row_bytes * (size_t)height;
    if (plen == 0U || plen > 0xFFFFFFFFUL) return 0U;

    s5rv_frame_hdr_t fr;
    memset(&fr, 0, sizeof(fr));
    fr.magic         = S5RV_FRAME_MAGIC;
    fr.seq           = seg_seq;
    fr.ticks         = t_done;
    fr.payload_bytes = (uint32_t)plen;
    fr.payload_crc32 = 0U;
    fr.encode_us     = prev_enc_us;
    fr.flags         = 0U;
    fr.header_crc32  = s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32));
    if (aw_append(aw, &fr, sizeof(fr)) != 0) return 0U;

    *encode_ticks = 0ULL;
    for (uint32_t y = 0U; y < height; ) {
        if (aw->io_err != 0) return 0U;
        size_t avail = aw->slot_cap - aw->wr_len;
        uint32_t rows_fit = (uint32_t)(avail / row_bytes);
        if (rows_fit > (height - y)) rows_fit = height - y;

        if (rows_fit >= 1U) {
            uint8_t *dst = aw->slot[aw->wr_idx] + aw->wr_len;
            uint64_t et0 = lantern_cntvct();
            bool ok = enc_fast_raw_sen_chunk(codec, sen, width, y, rows_fit, dst, row_bytes, true);
            *encode_ticks += (lantern_cntvct() - et0);
            if (!ok) return 0U;
            aw->wr_len += (size_t)rows_fit * row_bytes;
            y += rows_fit;
            if (aw->wr_len == aw->slot_cap) {
                aw->wr_idx = (aw->wr_idx + 1U) % aw->nslots;
                aw->wr_len = 0U;
                aw->queued++;
                aw_pump(aw);
                kern_raw_keepalive_tick();
                while (aw->queued >= aw->nslots && aw->io_err == 0) {
                    if (aw_wait_one(aw) != 0) return 0U;
                }
                if (aw->io_err != 0) return 0U;
            }
        } else {
            /* Single row straddling the 4 MiB async slot boundary */
            uint64_t et0 = lantern_cntvct();
            bool ok = enc_fast_raw_sen_chunk(codec, sen, width, y, 1U, row_tmp, row_bytes, true);
            *encode_ticks += (lantern_cntvct() - et0);
            if (!ok) return 0U;
            if (aw_append(aw, row_tmp, row_bytes) != 0) return 0U;
            y += 1U;
        }
    }

    sen_sparse_stats(sen, width, height, stats, false);
    ++g_enc_frames_mt;
    return plen;
}

/* Recorder-side drain state for one take. */
typedef struct {
    bool     decided;       /* 2ch vs 4ch split pages known */
    bool     four_ch;       /* keep the first 2048 B of each 4096 B page */
    bool     gap_pending;   /* next chunk follows lost audio */
    uint32_t seq;
    uint64_t next_sample;   /* stereo sample index of the next drained byte */
    uint64_t payload_bytes; /* PCM bytes written to the clip */
    uint32_t chunks;
} aud_drain_t;

#define AUD_PAGE_BYTES     4096U
#define AUD_DRAIN_MIN      (48U * 1024U)  /* ~0.25 s stereo: fewer, larger chunks */
#define AUD_CHUNK_MAX_RAW  (512U * 1024U)

static int aud_append_ring(async_writer_t *aw, uint64_t pos, size_t len)
{
    size_t cap = g_aud_pcm_cap;
    size_t off = (size_t)(pos % cap);
    size_t first = (cap - off < len) ? (cap - off) : len;
    int rc = aw_append(aw, g_aud_pcm_buf + off, first);
    if (rc == 0 && first < len) rc = aw_append(aw, g_aud_pcm_buf, len - first);
    return rc;
}

/* Move captured audio from the ring into one S5AU chunk. Returns the bytes
 * appended to the clip (0 when nothing was due). final drains everything. */
static uint64_t aud_drain(async_writer_t *aw, aud_drain_t *st, bool final)
{
    if (!g_aud_pcm_buf || g_aud_pcm_cap == 0U || aw->io_err != 0) return 0ULL;
    uint64_t w = __atomic_load_n(&g_aud_w, __ATOMIC_ACQUIRE);
    uint64_t r = __atomic_load_n(&g_aud_r, __ATOMIC_RELAXED);
    uint32_t hits = __atomic_load_n(&g_aud_cb_hits, __ATOMIC_ACQUIRE);
    uint64_t t0 = __atomic_load_n(&g_aud_first_ticks, __ATOMIC_ACQUIRE);

    if (!st->decided) {
        /* The S5 II delivers either ~46.9 blocks/s of 4096 B stereo or ~93.75
         * blocks/s of 4096 B pages holding CH1/2 then CH3/4. Decide after 1 s. */
        uint64_t t1 = __atomic_load_n(&g_aud_last_ticks, __ATOMIC_ACQUIRE);
        uint64_t span = (t0 != 0ULL && t1 > t0) ? (t1 - t0) : 0ULL;
        if (!final && (span < S5II_CNTVCT_HZ || hits < 16U)) return 0ULL;
        uint64_t per_sec = (span > 0ULL && hits > 1U)
                               ? ((uint64_t)(hits - 1U) * S5II_CNTVCT_HZ) / span : 0ULL;
        /* Same rule as the old WAV path: needs 16 blocks over 200 ms to call it 4ch. */
        st->four_ch = per_sec >= 70ULL && hits >= 16U && span >= S5II_CNTVCT_HZ / 5U &&
                      __atomic_load_n(&g_aud_block_bytes, __ATOMIC_ACQUIRE) == AUD_PAGE_BYTES;
        st->decided = true;
        lantern_log_printf("RAWREC: audio %u blocks/s -> %s\n", (unsigned)per_sec,
                           st->four_ch ? "4ch split pages, keeping CH1/2" : "stereo");
    }

    /* Stop at a pending hole: what follows it belongs later in time. */
    uint64_t gap_bytes = __atomic_load_n(&g_aud_gap_bytes, __ATOMIC_ACQUIRE);
    uint64_t gap_at    = __atomic_load_n(&g_aud_gap_at, __ATOMIC_RELAXED);
    uint64_t end = w;
    if (gap_bytes != 0ULL && gap_at < r) gap_at = r; /* raced with a drain: account it here */
    if (gap_bytes != 0ULL && gap_at <= w) end = gap_at;

    uint64_t avail = end - r;
    uint32_t unit  = st->four_ch ? AUD_PAGE_BYTES : 4U;
    avail -= avail % unit;
    /* Leave room for both headers and 4 KiB alignment in the next bank.
     * A large first audio drain can span successive frames. */
    size_t limit = aw->plane_mode ? aw->slot_cap - 8192U : AUD_CHUNK_MAX_RAW;
    if (avail > limit) avail = limit - (limit % unit);
    if (avail == 0ULL || (!final && avail < AUD_DRAIN_MIN && end == w)) {
        if (avail == 0ULL && gap_bytes != 0ULL && r == end) goto skip_gap;
        return 0ULL;
    }

    {
        uint32_t out_bytes = (uint32_t)(st->four_ch ? (avail / 2U) : avail);
        uint32_t block = __atomic_load_n(&g_aud_block_bytes, __ATOMIC_ACQUIRE);
        s5rv_audio_hdr_t ah;
        memset(&ah, 0, sizeof(ah));
        ah.magic         = S5RV_AUDIO_MAGIC;
        ah.seq           = st->seq;
        ah.start_ticks   = t0;
        ah.payload_bytes = out_bytes;
        ah.first_sample  = (uint32_t)st->next_sample;
        ah.block_frames  = (uint16_t)(st->four_ch ? (block / 8U) : (block / 4U));
        ah.flags         = (uint16_t)((st->gap_pending ? S5RV_AUDIO_FLAG_GAP_BEFORE : 0U) |
                                      (st->four_ch ? S5RV_AUDIO_FLAG_4CH_PAGES : 0U));
        ah.header_crc32  = s5rv_crc32(&ah, offsetof(s5rv_audio_hdr_t, header_crc32));
        if (aw_append(aw, &ah, sizeof(ah)) != 0) return 0ULL;
        if (st->four_ch) {
            for (uint64_t pg = 0; pg < avail; pg += AUD_PAGE_BYTES)
                if (aud_append_ring(aw, r + pg, AUD_PAGE_BYTES / 2U) != 0) return 0ULL;
        } else if (aud_append_ring(aw, r, (size_t)avail) != 0) {
            return 0ULL;
        }
        __atomic_store_n(&g_aud_r, r + avail, __ATOMIC_RELEASE);
        st->seq++;
        st->chunks++;
        st->gap_pending    = false;
        st->next_sample   += out_bytes / 4U;
        st->payload_bytes += out_bytes;
        r += avail;
        if (!(gap_bytes != 0ULL && r == end)) return sizeof(ah) + (uint64_t)out_bytes;
        /* Reached the hole: account for it now, the next chunk starts after it. */
        uint64_t appended = sizeof(ah) + (uint64_t)out_bytes;
        uint64_t lost = __atomic_exchange_n(&g_aud_gap_bytes, 0ULL, __ATOMIC_ACQ_REL);
        st->next_sample += st->four_ch ? (lost / 8U) : (lost / 4U);
        st->gap_pending  = true;
        return appended;
    }

skip_gap:
    {
        uint64_t lost = __atomic_exchange_n(&g_aud_gap_bytes, 0ULL, __ATOMIC_ACQ_REL);
        st->next_sample += st->four_ch ? (lost / 8U) : (lost / 4U);
        st->gap_pending  = true;
    }
    return 0ULL;
}

/* RAW000..RAW999. Opening for write truncates, so an index whose .BIN exists (or can't be
 * checked) is never used: with no free index the recorder refuses instead of overwriting a take.
 * The search starts after the last index used, so each new take (and each split) costs one probe. */
#define RAW_CLIP_INDEX_COUNT 1000U
#define RAW_CLIP_INDEX_NONE  0xFFFFFFFFU
static uint32_t g_next_clip_hint = 0U;

static bool clip_index_free(uint32_t idx)
{
    char path[32];
    bool exists = false;
    snprintf(path, sizeof(path), "\\DATA\\RAW%03u.BIN", (unsigned)idx);
    if (kern_broker_file_has_size(path, 1ULL, &exists) != 0 || exists) return false;
    snprintf(path, sizeof(path), "\\DATA\\RAW%03u.TXT", (unsigned)idx);
    return kern_broker_file_has_size(path, 1ULL, &exists) == 0 && !exists;
}

static uint32_t pick_next_clip_index(void)
{
    /* A cold start used to do hundreds of serial SD opens before the
     * first SSD write. Probe the end of the occupied prefix first. This
     * is only a hint. Recheck both files and wrap if numbering has gaps. */
    if (!g_next_clip_hint && !clip_index_free(0)) {
        uint32_t lo = 1, hi = RAW_CLIP_INDEX_COUNT;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            if (clip_index_free(mid)) hi = mid;
            else lo = mid + 1;
        }
        g_next_clip_hint = lo % RAW_CLIP_INDEX_COUNT;
    }
    for (uint32_t n = 0; n < RAW_CLIP_INDEX_COUNT; ++n) {
        uint32_t idx = (g_next_clip_hint + n) % RAW_CLIP_INDEX_COUNT;
        if (clip_index_free(idx)) {
            g_next_clip_hint = (idx + 1U) % RAW_CLIP_INDEX_COUNT;
            return idx;
        }
    }
    return RAW_CLIP_INDEX_NONE;
}

static bool poll_user_stop_btn(void)
{
    kern_input_poll_hw();
    /* The OS toggle (AF-ON hold) ends the take cleanly; the main loop then hides the OS. */
    if (kern_input_toggle_triggered()) {
        g_txt_stop_key = "AFON_HOLD";
        return true;
    }
    lantern_input_ev_t ev;
    while (kern_input_pop(&ev)) {
        if (!ev.pressed) continue;
        if (ev.btn == LBTN_LEFT || ev.btn == LBTN_RIGHT) {
            kern_raw_monitor_toggle(ev.btn == LBTN_LEFT ? LB_WAVE : LB_FALSE);
            continue;
        }
        if (ev.btn == LBTN_SET || ev.btn == LBTN_DISP ||
            ev.btn == LBTN_JOY_PRESS || ev.btn == LBTN_REC ||
            ev.btn == LBTN_HOME_CHORD) {
            g_txt_stop_key = ev.btn == LBTN_REC ? "REC" : ev.btn == LBTN_SET ? "SET" :
                             ev.btn == LBTN_DISP ? "DISP" : ev.btn == LBTN_JOY_PRESS ? "JOYSTICK" : "HOME";
            return true;
        }
    }
    return false;
}

#ifdef LANTERN_HOST_TEST
static const uint8_t *host_packed_frame;
static bool host_bad_word_probe;
void kern_raw_host_bad_word_probe(bool bad) { host_bad_word_probe = bad; }
void kern_raw_host_packed_frame(const uint8_t *p) { host_packed_frame = p; }

static void synth_host_bayer(uint8_t *buf, uint32_t w, uint32_t h, uint32_t row_stride, uint32_t seq, bool hw12p)
{
    if (host_packed_frame && hw12p && w == 5952 && h == 3968 && row_stride == 8960) {
        memcpy(buf, host_packed_frame, (size_t)row_stride * h);
        return;
    }
    if (hw12p) {
        uint32_t bias = w > 4096U ? 0U : 32U, mask = w > 4096U ? 4095U : 1023U;
        for (uint32_t y = 0; y < h; y++) {
            uint8_t *dst = buf + (size_t)y * row_stride;
            for (uint32_t x = 0; x < w; x += 2U) {
                uint32_t a = bias + ((x * 3U + y * 2U + seq * 12U) & mask);
                uint32_t c = bias + (((x + 1U) * 3U + y * 2U + seq * 12U) & mask);
                dst[0] = (uint8_t)(a & 0xFFU);
                dst[1] = (uint8_t)(((a >> 8) & 0x0FU) | ((c & 0x0FU) << 4));
                dst[2] = (uint8_t)((c >> 4) & 0xFFU);
                dst += 3U;
            }
        }
        return;
    }
    for (uint32_t y = 0; y < h; y++) {
        uint16_t *row = (uint16_t *)(buf + (size_t)y * row_stride);
        for (uint32_t x = 0; x < w; x++) {
            /* Realistic smooth gradient + Bayer color ratio + moving bar (black ~512) */
            uint32_t base = 512U + ((x * 24U + y * 16U + seq * 192U) & 0x3FFFU);
            if (((y & 1U) == 0U) && ((x & 1U) == 0U)) base = (base * 5U) / 4U; /* R */
            if (((y & 1U) == 1U) && ((x & 1U) == 1U)) base = (base * 3U) / 4U; /* B */
            if (base > 65535U) base = 65535U;
            row[x] = (uint16_t)base;
        }
    }
}
#endif

static void snap_sensor_hz_rational(uint32_t hz_x100, uint32_t *num_out, uint32_t *den_out)
{
    uint32_t n = 24U, d = 1U;
    if (hz_x100 >= 2340U && hz_x100 <= 2399U)      { n = 24000U; d = 1001U; }
    else if (hz_x100 >= 2400U && hz_x100 <= 2450U) { n = 24U;    d = 1U;    }
    else if (hz_x100 >= 2451U && hz_x100 <= 2650U) { n = 25U;    d = 1U;    }
    else if (hz_x100 >= 2900U && hz_x100 <= 2998U) { n = 30000U; d = 1001U; }
    else if (hz_x100 >= 2999U && hz_x100 <= 3200U) { n = 30U;    d = 1U;    }
    else if (hz_x100 >= 4700U && hz_x100 <= 4850U) { n = 48U;    d = 1U;    }
    else if (hz_x100 >= 4851U && hz_x100 <= 5250U) { n = 50U;    d = 1U;    }
    else if (hz_x100 >= 5800U && hz_x100 <= 5996U) { n = 60000U; d = 1001U; }
    else if (hz_x100 >= 5997U && hz_x100 <= 6300U) { n = 60U;    d = 1U;    }
    if (num_out) *num_out = n;
    if (den_out) *den_out = d;
}

static void normalize_hist16(const s5rv_exposure_stats_t *st, uint8_t out_bars[16])
{
    uint32_t max_b = 1U;
    for (uint32_t i = 0; i < 16U; i++) {
        if (st->hist16[i] > max_b) max_b = st->hist16[i];
    }
    for (uint32_t i = 0; i < 16U; i++) {
        uint32_t v = st->hist16[i];
        uint32_t h = v ? (1U + (v * 23U) / max_b) : 0U;
        if (h > 24U) h = 24U;
        out_bars[i] = (uint8_t)h;
    }
}

static void write_clip_sidecar_txt(const char *txt_req, const char *clip_path,
                                   const lantern_raw_rec_cfg_t *cfg,
                                   uint32_t width_px, uint32_t height_lines,
                                   uint32_t frames, uint32_t dropped,
                                   uint32_t duration_ms, uint32_t fps_x10,
                                   uint32_t sensor_hz_x100, uint32_t fps_num, uint32_t fps_den,
                                   uint32_t avg_enc_us, uint32_t max_enc_us,
                                   uint64_t total_bytes, uint32_t sd_mbps_x10,
                                   uint32_t sd_wait_ms, uint32_t overruns,
                                   uint16_t clip_pct_x10, uint8_t seg_idx,
                                   uint64_t t_start, uint64_t t_first, uint64_t t_end,
                                   uint8_t stop_reason,
                                   const char *wav_path, uint32_t audio_bytes, uint32_t audio_cb_hits,
                                   char *txt_path_out, size_t txt_path_cap)
{
    if (!g_raw_txt || g_raw_txt_cap < 1024U) return;
    size_t pos = 0, cap = g_raw_txt_cap;
    pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — DIRECT BAYER RAW CLIP TELEMETRY\n"
        "SCHEMA=rawrec-v2\n"
        "FW_ID=%s\n"
        "CLIP=%s\n"
        "DESTINATION=%s\n"
        "TAP=%s\n"
        "AUTO_QUALITY=%u\n"
        "SEGMENT=%u\n"
        "MODE=%s\n"
        "CODEC=%s\n"
        "CROP=%s\n"
        "%sGEOM=%ux%u\n"
        "FRAMES=%u\n"
        "DROPPED=%u\n"
        "DURATION_MS=%u\n"
        "FPS=%u.%u\n"
        "SENSOR_HZ=%u.%02u\n"
        "FPS_RATIONAL=%u/%u\n"
        "CLIP_PCT=%u.%u\n"
        "AVG_ENCODE_US=%u\n"
        "MAX_ENCODE_US=%u\n"
        "TOTAL_BYTES=%lu\n"
        "AVG_%s_MBPS=%u.%u\n"
        "%s_WAIT_MS=%u\n"
        "VSYNC_OVERRUNS=%u\n"
        "CNTVCT_HZ=%lu\n"
        "CNTVCT_START=%lu\n"
        "CNTVCT_FIRST_FRAME=%lu\n"
        "CNTVCT_END=%lu\n"
        "STOP_REASON=%u\n"
        "AUDIO_WAV=%s\n"
        "AUDIO_BYTES=%u\n"
        "AUDIO_CB_HITS=%u\n",
        LANTERN_FW_ID_STR, clip_path, cfg->usb_ssd ? "USB_SSD" : "SD",
        g_txt_tap_name,
        (unsigned)cfg->auto_quality, (unsigned)seg_idx,
        s5rv_rec_mode_name((s5rv_rec_mode_t)cfg->rec_mode),
        s5rv_codec_name((s5rv_codec_t)cfg->codec_id),
        s5rv_crop_name((s5rv_crop_t)cfg->crop_id), g_txt_readout,
        (unsigned)width_px, (unsigned)height_lines,
        (unsigned)frames, (unsigned)dropped,
        (unsigned)duration_ms,
        (unsigned)(fps_x10 / 10U), (unsigned)(fps_x10 % 10U),
        (unsigned)(sensor_hz_x100 / 100U), (unsigned)(sensor_hz_x100 % 100U),
        (unsigned)fps_num, (unsigned)fps_den,
        (unsigned)(clip_pct_x10 / 10U), (unsigned)(clip_pct_x10 % 10U),
        (unsigned)avg_enc_us, (unsigned)max_enc_us,
        (unsigned long)total_bytes,
        cfg->usb_ssd ? "SSD" : "SD", (unsigned)(sd_mbps_x10 / 10U), (unsigned)(sd_mbps_x10 % 10U),
        cfg->usb_ssd ? "SSD" : "SD", (unsigned)sd_wait_ms, (unsigned)overruns,
        (unsigned long)S5II_CNTVCT_HZ,
        (unsigned long)t_start, (unsigned long)t_first, (unsigned long)t_end,
        (unsigned)stop_reason,
        (wav_path && wav_path[0]) ? wav_path : "NONE",
        (unsigned)audio_bytes, (unsigned)audio_cb_hits);
    if (pos < cap) {
        /* Blocks the full audio buffer had to drop: non-zero means the WAV ends before the video. */
        /* AUDIO_FIRST_CB_TICKS: CNTVCT when the first audio block arrived (it holds the block's
         * samples, so the WAV starts one block earlier). Compare with CNTVCT_FIRST_FRAME for sync. */
        pos += (size_t)snprintf(g_raw_txt + pos, cap - pos, "AUDIO_OVERFLOW_BLOCKS=%u\nAUDIO_FIRST_CB_TICKS=%lu\n",
                                (unsigned)__atomic_load_n(&g_aud_overflow, __ATOMIC_ACQUIRE),
                                (unsigned long)__atomic_load_n(&g_aud_first_ticks, __ATOMIC_ACQUIRE));
        if (pos > cap) pos = cap;
        /* Audio lives in S5AU chunks inside the .BIN (48 kHz 16-bit stereo); Studio extracts it. */
        if (pos < cap && g_txt_audio_chunks > 0U)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "AUDIO_IN_BIN=1\nAUDIO_CHUNKS=%u\nAUDIO_RATE=48000\nAUDIO_LAYOUT=%s\n",
                                    (unsigned)g_txt_audio_chunks,
                                    g_txt_audio_4ch ? "4CH_PAGES_CH12" : "STEREO");
        if (pos > cap) pos = cap;
        {
            static const char *const k_tc_names[LRAW_TC_COUNT] = { "REC_RUN", "FREE_RUN_TOD", "LTC_AUDIO", "LTC_JAM" };
            kern_ltc_state_t ltc = g_raw_first_lock;
            if (pos < cap)
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                        "TIMECODE_MODE=%s\n",
                                        k_tc_names[g_raw_tc_mode < LRAW_TC_COUNT ? g_raw_tc_mode : 0U]);
            if (pos > cap) pos = cap;
            if (pos < cap && g_txt_tc_start[0])
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                        "TIMECODE_START=%s\n", g_txt_tc_start);
            if (pos > cap) pos = cap;
            if (pos < cap && ltc.locked)
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                        "AUDIO_LTC_CH=%c\nAUDIO_LTC_START=%02u:%02u:%02u%c%02u\nAUDIO_LTC_DF=%u\nAUDIO_LTC_FRAMES=%u\nAUDIO_LTC_MUTE=%u\n",
                                        ltc.channel ? 'R' : 'L',
                                        (unsigned)ltc.start_hh, (unsigned)ltc.start_mm,
                                        (unsigned)ltc.start_ss, ltc.drop_frame ? ';' : ':',
                                        (unsigned)ltc.start_ff, (unsigned)ltc.drop_frame,
                                        (unsigned)ltc.frames_ok, (unsigned)g_raw_ltc_mute);
            if (pos > cap) pos = cap;
            if (pos < cap && g_raw_aud_dsp.cfg.enabled)
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                        "AUDIO_FX=1\nAUDIO_GATE=%s\nAUDIO_EQ=%d/%d/%d\nAUDIO_COMP=%s\nAUDIO_NORM=%s\n",
                                        kern_audio_gate_label(g_raw_aud_dsp.cfg.gate_mode),
                                        (int)g_raw_aud_dsp.cfg.eq_lo_db, (int)g_raw_aud_dsp.cfg.eq_mid_db,
                                        (int)g_raw_aud_dsp.cfg.eq_hi_db,
                                        kern_audio_comp_label(g_raw_aud_dsp.cfg.comp_mode),
                                        kern_audio_norm_label(g_raw_aud_dsp.cfg.norm_mode));
            if (pos > cap) pos = cap;
        }
        if (pos < cap)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "ENCODE_CORES=%u\nENCODE_CPUS=0x%x/0x%x/0x%x\n",
                                    (unsigned)g_txt_enc_cores,
                                    (unsigned)g_enc_band_cpu[0],
                                    (unsigned)g_enc_band_cpu[1],
                                    (unsigned)g_enc_band_cpu[2]);
        if (pos > cap) pos = cap;
        if (pos < cap && g_txt_auto_q)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "AUTO_QUALITY=1\nFRAMES_LOG9=%u\nFRAMES_LOG8=%u\nFRAMES_LOG7=%u\nFRAMES_LOG6=%u\n",
                                    (unsigned)g_txt_q_frames[0], (unsigned)g_txt_q_frames[1],
                                    (unsigned)g_txt_q_frames[2], (unsigned)g_txt_q_frames[3]);
        if (pos > cap) pos = cap;
        if (pos < cap && g_txt_s5r2_k_max > 0U)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "S5R2_K_MIN=%u\nS5R2_K_MAX=%u\n",
                                    (unsigned)g_txt_s5r2_k_min, (unsigned)g_txt_s5r2_k_max);
        if (pos > cap) pos = cap;
        if (pos < cap && g_txt_date_time[0])
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "DATE_TIME=%s\n", g_txt_date_time);
        if (pos > cap) pos = cap;
        if (pos < cap && (g_txt_temp_start_dc || g_txt_temp_max_dc || g_txt_soc_max_dc))
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "TEMP_BODY_START_DC=%u\nTEMP_BODY_MAX_DC=%u\nTEMP_SOC_MAX_DC=%u\nFAN_STATE=%u\n",
                                    (unsigned)g_txt_temp_start_dc, (unsigned)g_txt_temp_max_dc,
                                    (unsigned)g_txt_soc_max_dc, (unsigned)g_txt_fan_state);
        if (pos > cap) pos = cap;
        if (pos < cap && cfg->codec_id == S5RV_CODEC_S5R2_LL12)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos, "LOSSLESS_FRAMES=%u\n",
                                    (unsigned)(cfg->auto_quality && cfg->rec_mode == S5RV_REC_STREAM ? g_txt_ll_frames : frames));
        if (pos > cap) pos = cap;
        if (pos < cap && (g_txt_pred_frames[0] | g_txt_pred_frames[1] | g_txt_pred_frames[2]))
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "PRED_FRAMES_MED=%u\nPRED_FRAMES_AVG=%u\nPRED_FRAMES_LEFT=%u\n",
                                    (unsigned)g_txt_pred_frames[0], (unsigned)g_txt_pred_frames[1],
                                    (unsigned)g_txt_pred_frames[2]);
        if (pos > cap) pos = cap;
        if (pos < cap) {
            /* The camera's ISO (read at the start) or the one set in the RAW module. */
            uint8_t im = s5r2_encode_noise_model();
            if (im)
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos, "ISO=%u\nISO_SOURCE=%s\nNOISE_MODEL=ISO%u\n",
                                        (unsigned)s5r2_iso_of_model(im), g_txt_iso_src,
                                        (unsigned)s5r2_iso_of_model(im));
            else
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos, "ISO=0\nISO_SOURCE=%s\nNOISE_MODEL=V3\n",
                                        g_txt_iso_src);
            /* The ISO key is held back during a take, but the camera can
             * still change ISO itself (Auto ISO, a selector left open). */
            if (pos < cap)
                pos += (size_t)snprintf(g_raw_txt + pos, cap - pos, "CAMERA_ISO_START=%u\nCAMERA_ISO_NOW=%u\n",
                                        (unsigned)g_camera_iso_start, (unsigned)kern_inst_camera_iso());
        }
        if (pos > cap) pos = cap;
        if (pos < cap) {
            uint32_t k[5], seen = 0, missed = 0;
            char gp[64];
            kern_input_key_counts(k);
            (void)kern_input_rec_gpio(gp, sizeof(gp));
            kern_input_rec_gpio_checks(&seen, &missed);
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "STOP_KEY=%s\nKEY_PACKETS=%u\nREC_PRESS_PACKETS=%u\nREC_TAPS_IN_ONE_PACKET=%u\n"
                                    "INPUT_MESSAGES=%u\nREC_GPIO=%s\nREC_GPIO_PRESSES=%u\n"
                                    "REC_GPIO_CHECKS=%u seen, %u missed\n",
                                    g_txt_stop_key ? g_txt_stop_key : "NONE",
                                    (unsigned)(k[0] - g_txt_keys0[0]), (unsigned)(k[1] - g_txt_keys0[1]),
                                    (unsigned)(k[2] - g_txt_keys0[2]), (unsigned)(k[3] - g_txt_keys0[3]),
                                    gp, (unsigned)(k[4] - g_txt_keys0[4]), (unsigned)seen, (unsigned)missed);
        }
        if (pos > cap) pos = cap;
        if (pos < cap && g_txt_scope_modes)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "MONITORS=%s%s\nSCOPE_SAMPLES=%u\nSCOPE_STEPS=%u\nSCOPE_FORCED=%u\nSCOPE_MAX_US=%u\n",
                                    (g_txt_scope_modes & LB_WAVE) ? "WAVE" : "",
                                    (g_txt_scope_modes & LB_FALSE) ? "+FALSE" : "",
                                    (unsigned)g_txt_scope_samples, (unsigned)g_txt_scope_steps,
                                    (unsigned)g_txt_scope_forced, (unsigned)g_txt_scope_max_us);
        if (pos > cap) pos = cap;
        if (pos < cap && (g_txt_hud_draws > 0U || g_txt_loop_max_us > 0U))
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "HUD_DRAWS=%u\nHUD_SKIPS=%u\nHUD_MAX_US=%u\nLOOP_MAX_US=%u\nLATE_LOOPS=%u\n"
                                    "WAKE_MAX_US=%u\nAPPEND_MAX_US=%u\n"
                                    "LATE_AVG_WAKE_US=%u\nLATE_AVG_ENCODE_US=%u\nLATE_AVG_APPEND_US=%u\n",
                                    (unsigned)g_txt_hud_draws, (unsigned)g_txt_hud_skips,
                                    (unsigned)g_txt_hud_max_us, (unsigned)g_txt_loop_max_us,
                                    (unsigned)g_txt_late_frames,
                                    (unsigned)g_txt_wake_max_us, (unsigned)g_txt_append_max_us,
                                    (unsigned)(g_txt_late_frames ? g_txt_late_wake_us / g_txt_late_frames : 0U),
                                    (unsigned)(g_txt_late_frames ? g_txt_late_enc_us / g_txt_late_frames : 0U),
                                    (unsigned)(g_txt_late_frames ? g_txt_late_app_us / g_txt_late_frames : 0U));
        if (pos > cap) pos = cap;
        if (pos < cap && g_stream_frames)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                                    "STREAM_WAIT_MS=%u\nAVG_APPEND_US=%u\nENCODE_OVER_BUDGET=%u\n"
                                    "WAIT_OVER_BUDGET=%u\nSEN_RETRIES=%u\n"
                                    "SEN_STALE=%u\nSEN_MISMATCH=%u\nSEN_RETRY_AFTER_HUD=%u\n"
                                    "PARALLEL_APPENDS=%u\nFULL_SLOT_COUNT=%u\nAVG_FULL_SLOT_US=%u\n",
                                    (unsigned)(g_stream_wait_ticks / S5II_TICKS_PER_MS),
                                    (unsigned)(g_stream_app_us / g_stream_frames),
                                    (unsigned)g_cpu_late, (unsigned)g_write_late, (unsigned)g_sen_retries,
                                    g_sen_stale, g_sen_mismatch, g_sen_retry_hud, g_parallel_appends,
                                    (unsigned)g_stream_slots, (unsigned)(g_stream_slots ?
                                    g_stream_slot_ticks / g_stream_slots / S5II_TICKS_PER_US : 0));
        if (pos > cap) pos = cap;
        if (pos < cap && g_stream_frames) {
            uint64_t busy = 0, cache = 0, convert = 0;
            for (unsigned b = 0; b < ENC_BANDS_MAX; ++b) {
                busy += g_enc_band_ticks[b];
                cache += g_cache_ticks[b];
                convert += g_convert_ticks[b];
            }
            uint64_t divisor = (uint64_t)g_stream_frames * S5II_TICKS_PER_US;
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                "BAND_SUM_US_PER_FRAME=%u\nCACHE_SUM_US_PER_FRAME=%u\nSEN_CONVERT_SUM_US_PER_FRAME=%u\nFAST_BLK16=%u\n",
                (unsigned)(busy / divisor), (unsigned)(cache / divisor), (unsigned)(convert / divisor),
                (unsigned)(g_txt_fast_blk16 ? 1U : 0U));
        }
        if (pos < cap && cfg->usb_ssd && kern_ssd_rtos_mounted()) {
            int n = kern_ssd_plane_report(g_raw_txt + pos, cap - pos);
            if (n > 0) pos += (size_t)n;
            n = pos < cap ? kern_msc_trace_report(g_raw_txt + pos, cap - pos) : 0;
            if (n > 0) pos += (size_t)n;
            n = pos < cap ? kern_msc_timing_report(g_raw_txt + pos, cap - pos) : 0;
            if (n > 0) pos += (size_t)n;
        }
        if (pos < cap)
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos, "FRAME_TIMEOUTS=%u\n", (unsigned)g_txt_timeouts);
        if (pos > cap) pos = cap;
    }

    char actual_txt[64];
    actual_txt[0] = '\0';
    (void)kern_broker_file_write(txt_req, g_raw_txt, pos, actual_txt, sizeof(actual_txt));
    if (txt_path_out && txt_path_cap > 0U) {
        strncpy(txt_path_out, actual_txt[0] ? actual_txt : txt_req, txt_path_cap - 1U);
        txt_path_out[txt_path_cap - 1U] = '\0';
    }
}

/* Safe Read-Only Audio-In / CS47L35 Mic Path Probe (\DATA\AUDIN.TXT) */
int kern_raw_audio_in_probe(char *detail_out, size_t detail_cap)
{
    if (!g_raw_txt || g_raw_txt_cap < 4096U) return -1;

    static const struct { uint32_t reg; const char *name; } k_crus_regs[] = {
        { 0x0000U, "DEVID"        }, { 0x0001U, "REVID"        },
        { 0x0100U, "SYSCLK1"      }, { 0x0102U, "SAMPLE_RATE1" },
        { 0x0300U, "INPUT_EN"     }, { 0x0310U, "IN1L_CTL"     },
        { 0x0311U, "ADC1L_VOL"    }, { 0x0314U, "IN1R_CTL"     },
        { 0x0315U, "ADC1R_VOL"    }, { 0x0318U, "IN2L_CTL"     },
        { 0x0319U, "ADC2L_VOL"    }, { 0x0400U, "OUT_EN"       },
        { 0x0429U, "DAC_VOL"      }, { 0x0500U, "AIF1_BCLK"    },
        { 0x0502U, "AIF1_TX_LR"   }, { 0x0503U, "AIF1_RX_LR"   },
        { 0x0507U, "AIF1_FMT"     }, { 0x0519U, "AIF1_TX_EN"   },
        { 0x051AU, "AIF1_RX_EN"   }, { 0x0800U, "AIF1TX1_SRC"  },
        { 0x0808U, "AIF1TX2_SRC"  }, { 0x1700U, "IRQ1_STATUS"  },
    };

    size_t pos = 0, cap = g_raw_txt_cap;
    pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — READ-ONLY AUDIO-IN & CS47L35 MIC PROBE\n"
        "SCHEMA=audin-v1\nFW_ID=%s\nCNTVCT_NOW=%lu\n",
        LANTERN_FW_ID_STR, (unsigned long)lantern_cntvct());

#ifndef LANTERN_HOST_TEST
    uint32_t fsm_mode = *(volatile uint32_t *)S5II_AUD_FSM_MODE_VA;
    uint32_t fsm_busy = *(volatile uint32_t *)S5II_AUD_FSM_BUSY_VA;
    uint32_t ch0_st   = *(volatile uint32_t *)S5II_AUD_CH0_STATE_VA;
#else
    uint32_t fsm_mode = 0U, fsm_busy = 0U, ch0_st = 0U;
#endif
    pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
        "AUD_FSM_MODE=0x%08x\nAUD_FSM_BUSY=0x%08x\nAUD_CH0_STATE=0x%08x\n# CS47L35_REG NAME RC VALUE\n",
        (unsigned)fsm_mode, (unsigned)fsm_busy, (unsigned)ch0_st);

    uint32_t ok_cnt = 0U, devid = 0U, in_en = 0U;
    for (size_t i = 0; i < sizeof(k_crus_regs) / sizeof(k_crus_regs[0]); i++) {
        uint32_t val = 0U;
        int rc = kern_broker_crus_read(k_crus_regs[i].reg, &val);
        if (rc == 0) {
            ok_cnt++;
            if (k_crus_regs[i].reg == 0x0000U) devid = val;
            if (k_crus_regs[i].reg == 0x0300U) in_en = val;
        }
        if (pos + 96U < cap) {
            pos += (size_t)snprintf(g_raw_txt + pos, cap - pos,
                "CRUS 0x%04x %-12s %d 0x%04x\n",
                (unsigned)k_crus_regs[i].reg, k_crus_regs[i].name, rc, (unsigned)val);
        }
    }

    char outp[64];
    outp[0] = '\0';
    int wrc = kern_broker_file_write("\\DATA\\AUDIN.TXT", g_raw_txt, pos, outp, sizeof(outp));
    if (detail_out && detail_cap > 0U) {
        if (wrc == 0) {
            snprintf(detail_out, detail_cap, "AUDIN OK: IN=0x%04x (%u regs) -> AUDIN.TXT",
                     (unsigned)in_en, (unsigned)ok_cnt);
        } else {
            snprintf(detail_out, detail_cap, "AUDIN ERR rc=%d (IN=0x%04x %u regs)",
                     wrc, (unsigned)in_en, (unsigned)ok_cnt);
        }
    }
    return wrc;
}

/* The kernel log lives in RAM and is lost at power-off, so each take saves its tail next to the
 * clip (\DATA\RAWnnn.LOG): what happened during the take can be read from the card later. */
static void write_take_log(uint32_t clip_idx)
{
    const char *log = lantern_log_text();
    uint32_t len = lantern_log_length();
    if (!log || len == 0U || !g_raw_txt || g_raw_txt_cap < 4096U || clip_idx == RAW_CLIP_INDEX_NONE) return;
    size_t keep = (g_raw_txt_cap > 32768U) ? 32768U : g_raw_txt_cap - 1U;
    size_t from = (len > keep) ? (size_t)len - keep : 0U;
    size_t n = (size_t)len - from;
    /* Byte reads out of the uncached log ring (no wide or unaligned access on that mapping). */
    const volatile uint8_t *src = (const volatile uint8_t *)log + from;
    for (size_t i = 0; i < n; i++) g_raw_txt[i] = (char)src[i];
    char path[32], actual[64];
    snprintf(path, sizeof(path), "\\DATA\\RAW%03u.LOG", (unsigned)clip_idx);
    actual[0] = '\0';
    (void)kern_broker_file_write(path, g_raw_txt, n, actual, sizeof(actual));
}

/* A PWF completion only proves that the requested byte count arrived.
 * Real 12-bit rows carry read noise even in the blacks. Check the packed
 * pairs in four separated windows, excluding the row padding. A single
 * flat patch (e.g. a clipped sky) is insufficient to reject a frame. */
bool kern_raw_check_packed(const uint8_t *base, unsigned width, unsigned height,
                           unsigned stride, unsigned *flat, unsigned *blank)
{
    *flat = *blank = 0;
    if (!base || width < 128 || (width & 1) || height < 32 || stride < width*3U/2U)
        return false;
    unsigned fixed[4] = {0};
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t *row = base + (size_t)y * stride;
        bool zero = true;
        for (unsigned q = 0; q < 4; ++q) {
            unsigned x = ((2*q+1)*width/8 - 16) & ~1U;
            const uint8_t *v = row + x*3/2;
            unsigned delta = 0;
            for (unsigned n = 3; n < 48; ++n) delta |= v[n] ^ v[n-3];
            if (!delta) ++fixed[q];
            if (delta || v[0] || v[1] || v[2]) zero = false;
        }
        if (zero) ++*blank;
    }
    for (unsigned q = 0; q < 4; ++q) if (fixed[q] > *flat) *flat = fixed[q];
    return *blank < height/16 && *flat < height*3U/4U;
}

/* Each of SEN 0/1 and 2/3 supplied a different 2976-wide image on the
 * camera. Capture both in one arming interval with margin for a seam.
 * No width or time interpolation. Only join an unambiguous bit-identical
 * overlap, checked across the entire height on every frame. */
enum {
    SEN_W = 3072, SEN_H = 3968, SEN_STEP = SEN_W*3/2, SEN_BYTES = SEN_STEP*SEN_H,
    SEN_OUT = 5952, SEN_PITCH = 8960, SEN_DST_BYTES = SEN_PITCH*SEN_H
};
typedef struct {
    uint32_t flags[4], bus, ms, spread, blank[2], flat[2], offset;
    uint32_t left_skip, right_valid, crop;
    uint64_t ticks;
    bool complete;
} sen_dual_t;

static bool sen_mode_ok(void)
{
    return kern_sensor_open_gate(kern_sensor_live());
}

/* Only wait before a take, never inside the frame loop. The crop and
 * descriptor can settle on different refreshes after leaving stock menus. */
static bool sen_wait_open_gate(void)
{
    bool previous = sen_mode_ok();
    for (unsigned i = 0; i < 12; ++i) {
        kern_sleep_ms(25);
        bool ready = sen_mode_ok();
        if (previous && ready) return true;
        previous = ready;
    }
    return false;
}

typedef struct {
    uint8_t *left, *right;
    unsigned step;
    bool unshifted;
} sen_bank_t;

static sen_bank_t sen_packed_bank(uint8_t *raw, unsigned h)
{
    return (sen_bank_t){raw, raw + (size_t)SEN_STEP*h, SEN_STEP, false};
}

static int sen_dual_start(sen_bank_t bank, unsigned vstart, unsigned sen_h,
                          sro_saved_ch_t saved[4], uint64_t *t_start_out)
{
    if (!sen_mode_ok() || sen_h < 64U || sen_h > SEN_H || (sen_h & 3U)) return -22;
    const uintptr_t p = S5II_IMPRO_P2M0_BASE, w = S5II_IMPRO_PWCH0_BASE;
    sro_geom_t lane;
    if (!read_live_sen_1x1_geom(&lane)) return -22;
    const bool words = bank.step == SEN_W*2;
    /* SENTOP already strips horizontal OB (96 px from 6064 -> 5968 = 2988 + 2980).
     * hstart=0 keeps SEN2/3's full 2980 active cols; vstart>=32 skips the top OB rows. */
    lane.hstart = 0;
    lane.vstart = vstart;
    lane.w_px = SEN_W;
    lane.h_half = sen_h / 2U;
    lane.p2m_ctl = words ? 0x300 : 0x200;
    lane.p2m_bsft = bank.unshifted ? 0U : 4U;
    lane.p2m_clph = 0xffff;
    lane.pw_dw = words ? 1 : 0;
    lane.row_stride = bank.step;
    lane.pair_lsize = 2*bank.step;
    for (unsigned i = 0; i < 4; ++i) {
        uintptr_t off = i*256;
        if (lantern_mmio_read32(p+off) != 2 || lantern_mmio_read32(w+off) != 2 ||
            lantern_mmio_read32(p+off+4) || lantern_mmio_read32(w+off+4)) return -16;
        sro_save_ch(p+off, w+off, saved+i);
    }
    for (unsigned k = 0; k < 2; ++k)
        configure_pair(&lane, va_to_dma_pa(k ? bank.right : bank.left), p + k*512, w + k*512);
    uint64_t start = lantern_cntvct();
    for (unsigned i = 0; i < 4; ++i) {
        lantern_mmio_write32(w+i*256, 1);
        lantern_mmio_write32(p+i*256, 1);
    }
    if (t_start_out) *t_start_out = start;
    return 0;
}

static void sen_dual_abort(const sro_saved_ch_t saved[4])
{
    const uintptr_t p = S5II_IMPRO_P2M0_BASE, w = S5II_IMPRO_PWCH0_BASE;
    for (unsigned i = 0; i < 4; ++i) {
        lantern_mmio_write32(p+i*256, 2);
        lantern_mmio_write32(w+i*256, 2);
    }
    for (unsigned i = 0; i < 4; ++i)
        sro_restore_ch(p+i*256, w+i*256, &saved[i]);
}

static int sen_dual_finish(sen_bank_t bank, unsigned vstart, unsigned sen_h,
                           const sro_saved_ch_t saved[4], uint64_t start,
                           sen_dual_t *s, unsigned seq, bool skip_ivac)
{
    memset(s, 0, sizeof(*s));
    const uintptr_t p = S5II_IMPRO_P2M0_BASE, w = S5II_IMPRO_PWCH0_BASE;
    bool done = false;
#ifdef LANTERN_HOST_TEST
    for (unsigned i = 0; i < 4; ++i) s->flags[i] = 1;
    host_hal_advance_ms(41);
    done = true;
#else
    (void)seq;
    uint64_t first = 0;
    bool stale_overwrite = false;
    bool first_poll = true;
    while (lantern_cntvct() - start < 180ULL*S5II_TICKS_PER_MS) {
        unsigned any = 0, all = 1;
        for (unsigned i = 0; i < 4; ++i) {
            unsigned f = lantern_mmio_read32(w+i*256+0x20);
            s->flags[i] = f;
            any |= f;
            all &= f;
        }
        if (first_poll && (all & 1U)) {
            /* PWF was ALREADY asserted before we started waiting (previous frame
             * ran past V-blank), so PWCH has likely already begun overwriting the
             * top rows of this bank with the next sensor frame. Discard this bank
             * so the caller captures a guaranteed tear-free V-blank-locked frame. */
            stale_overwrite = true;
            break;
        }
        first_poll = false;
        if (all & 1U) { done = true; break; }
        if (any & 0x110) break;
        if ((any & 1) && !first) first = lantern_cntvct();
        if (first && lantern_cntvct() - first > 4ULL*S5II_TICKS_PER_MS) break;
        service_stream_writer();
        kern_raw_idle_keepalive_tick();
        kern_sleep_ms(1);
    }
    if (first) s->spread = (unsigned)((lantern_cntvct()-first)/S5II_TICKS_PER_US);
#endif
    s->ticks = lantern_cntvct();
    for (unsigned i = 0; i < 4; ++i) {
        lantern_mmio_write32(p+i*256, 2);
        lantern_mmio_write32(w+i*256, 2);
    }
    for (unsigned i = 0; i < 4; ++i) {
        s->bus |= lantern_mmio_read32(w+i*256+0x24);
        sro_restore_ch(p+i*256, w+i*256, &saved[i]);
    }
    s->ms = (unsigned)((s->ticks-start)/S5II_TICKS_PER_MS);
#ifndef LANTERN_HOST_TEST
    if (stale_overwrite) return -16;
#endif
    if (!done || s->bus || s->spread > 4000 || !sen_mode_ok()) return -5;
#ifndef LANTERN_HOST_TEST
    if (!skip_ivac) {
        lantern_dc_ivac_range((uintptr_t)bank.left, (size_t)bank.step*sen_h);
        lantern_dc_ivac_range((uintptr_t)bank.right, (size_t)bank.step*sen_h);
        __asm__ volatile("dsb sy" ::: "memory");
    }
#else
    (void)skip_ivac;
    /* Replay the measured 2988-pixel second-lane offset, 84 overlapping
     * columns and 8 active guard pixels on either side of the final crop. */
    uint8_t rowbuf[SEN_PITCH];
    for (unsigned y = 0; y < sen_h; ++y) {
        unsigned abs_y = (vstart >= 32U ? (vstart - 32U) * 2U : 0U) + y;
        const uint8_t *row = rowbuf;
        if (host_packed_frame) {
            if (abs_y >= SEN_H) return -22;
            row = host_packed_frame + (size_t)abs_y * SEN_PITCH;
        } else {
            for (unsigned x = 0; x < SEN_OUT; x += 2U) {
                unsigned v0 = (x * 3U + abs_y * 2U + seq * 12U) & 0xFFFU;
                unsigned v1 = (v0 + 3U) & 0xFFFU;
                uint8_t *pair = rowbuf + x * 3 / 2;
                pair[0] = (uint8_t)v0;
                pair[1] = (uint8_t)((v0 >> 8) | (v1 << 4));
                pair[2] = (uint8_t)(v1 >> 4);
            }
        }
        uint8_t *a = bank.left + (size_t)y * bank.step;
        uint8_t *b = bank.right + (size_t)y * bank.step;
        enum { guard = 8*3/2, from = (2988-8)*3/2, valid = 2980*3/2 };
        /* Distinct guard samples separate the fixture from lane padding
         * even for replays that already contain a clamped border. */
        memset(a, 0x12, guard);
        memcpy(a + guard, row, SEN_STEP - guard);
        memcpy(b, row + from, valid - guard);
        memset(b + valid - guard, 0x12, guard);
        memset(b + valid, 0, SEN_STEP - valid);
        if (bank.step == SEN_W*2) {
            for (unsigned side = 0; side < 2; ++side) {
                uint8_t *p = side ? b : a;
                for (unsigned x = SEN_W; x; x-=2) {
                    const uint8_t *q = p + (x-2)*3/2;
                    unsigned bits = q[0] | (q[1]<<8) | (q[2]<<16);
                    ((uint16_t *)p)[x-2] = bits & 4095;
                    ((uint16_t *)p)[x-1] = bits >> 12;
                    if (bank.unshifted) {
                        ((uint16_t *)p)[x-2] <<= 4;
                        ((uint16_t *)p)[x-1] <<= 4;
                    }
                    if (host_bad_word_probe) ((uint16_t *)p)[x-1] |= 0xf000;
                }
            }
        }
    }
#endif
    s->complete = true;
    return 0;
}

static int sen_dual_capture_ex(sen_bank_t bank, unsigned vstart, unsigned sen_h,
                               sen_dual_t *s, unsigned seq, bool skip_ivac)
{
    memset(s, 0, sizeof(*s));
    sro_saved_ch_t saved[4];
    uint64_t t_start = 0;
    int rc = sen_dual_start(bank, vstart, sen_h, saved, &t_start);
    if (rc) return rc;
    return sen_dual_finish(bank, vstart, sen_h, saved, t_start, s, seq, skip_ivac);
}

static int sen_dual_capture(uint8_t *raw, sen_dual_t *s, unsigned seq)
{
    return sen_dual_capture_ex(sen_packed_bank(raw, SEN_H), 32U, SEN_H, s, seq, false);
}

static inline uint16_t sen_packed_px(const uint8_t *row, unsigned x)
{
    const uint8_t *p = row + (x >> 1) * 3U;
    if ((x & 1U) == 0U)
        return (uint16_t)p[0] | ((uint16_t)(p[1] & 0x0FU) << 8);
    return (uint16_t)(p[1] >> 4) | ((uint16_t)p[2] << 4);
}

static unsigned sen_scan_left_skip(const uint8_t *left, unsigned sen_h)
{
    unsigned first_diff = SEN_W;
    unsigned step = (sen_h > 256U) ? ((sen_h - 128U) / 16U) : 4U;
    for (unsigned s = 0; s < 16U; ++s) {
        unsigned y = 32U + s * step;
        if (y >= sen_h) break;
        const uint8_t *row = left + (size_t)y * SEN_STEP;
        uint16_t edge = sen_packed_px(row, 0U);
        for (unsigned x = 1U; x < 256U && x < first_diff; ++x) {
            if (sen_packed_px(row, x) != edge) {
                first_diff = x;
                break;
            }
        }
        if (first_diff <= 1U) return 0U;
    }
    return (first_diff < 256U) ? (first_diff & ~1U) : 0U;
}

static unsigned sen_scan_right_valid(const uint8_t *right, unsigned sen_h)
{
    /* A single noisy row can make clamped padding look like 3072
     * valid pixels. Use the median edge, ignoring featureless rows. */
    unsigned edge_pos[16], count = 0;
    unsigned step = (sen_h > 256U) ? ((sen_h - 128U) / 16U) : 4U;
    for (unsigned s = 0; s < 16U; ++s) {
        unsigned y = 32U + s * step;
        if (y >= sen_h) break;
        const uint8_t *row = right + (size_t)y * SEN_STEP;
        uint16_t edge = sen_packed_px(row, SEN_W - 1U);
        unsigned x = SEN_W - 2U;
        while (x && sen_packed_px(row, x) == edge) --x;
        if (!x) continue;
        unsigned valid = x == SEN_W - 2U ? SEN_W : (x + 1U) & ~1U;
        unsigned j = count++;
        while (j && edge_pos[j-1] > valid) {
            edge_pos[j] = edge_pos[j-1];
            --j;
        }
        edge_pos[j] = valid;
    }
    return count ? edge_pos[(count-1U)/2U] : 0U;
}

#ifdef LANTERN_HOST_TEST
unsigned kern_raw_host_right_valid(const uint8_t *right, unsigned height)
{
    return sen_scan_right_valid(right, height);
}
#endif

static bool sen_dual_layout_ex(const uint8_t *raw, unsigned sen_h, sen_dual_t *s, unsigned expected)
{
    const size_t half_bytes = (size_t)SEN_STEP * sen_h;
    bool valid = true;
    for (unsigned k = 0; k < 2; ++k)
        if (!kern_raw_check_packed(raw + k*half_bytes, SEN_W, sen_h, SEN_STEP,
                                   s->flat+k, s->blank+k)) valid = false;
    if (!valid) return false;
    /* A duplicated region must contain texture. Uniform clipping, blanking
     * and repeated sensor patterns cannot establish a unique offset. */
    const uint8_t *right = raw + half_bytes;
    unsigned match = 0;
    unsigned stride_y = (sen_h >= 2000U) ? 61U : 31U;
    for (unsigned d = SEN_OUT - SEN_W; d <= SEN_W-16; d += 2) {
        unsigned skip = d*3/2, n = SEN_STEP - skip, textured = 0;
        bool equal = true;
        for (unsigned y = 0; y < sen_h; y += stride_y) {
            const uint8_t *a = raw + (size_t)y*SEN_STEP + skip, *b = right + (size_t)y*SEN_STEP;
            if (memcmp(a, b, n)) { equal = false; break; }
            if (memcmp(b, b+3, n-3)) ++textured;
        }
        if (equal && textured >= 16) {
            if (match) return false;
            match = d;
        }
    }
    if (!match || (expected && match != expected)) return false;
    unsigned skip = match*3/2;
    for (unsigned y = 0; y < sen_h; ++y)
        if (memcmp(raw + (size_t)y*SEN_STEP + skip, right + (size_t)y*SEN_STEP, SEN_STEP-skip)) return false;

    /* Measure exact non-clamped horizontal bounds so SEN2/3's hardware end-of-line
     * never enters the 5952-px output (prevents right-edge clamped purple strip). */
    unsigned left_skip   = sen_scan_left_skip(raw, sen_h);
    unsigned right_valid = sen_scan_right_valid(right, sen_h);
    if (left_skip >= match || (match - left_skip) + right_valid < SEN_OUT) return false;
    unsigned usable = (match - left_skip) + right_valid;
    unsigned crop   = left_skip + (((usable - SEN_OUT) / 2U) & ~1U);
    if (crop > match) crop = match;
    if (SEN_OUT - (match - crop) > right_valid) {
        unsigned shift = (SEN_OUT - (match - crop) - right_valid + 1U) & ~1U;
        if (shift > crop - left_skip) return false;
        crop -= shift;
    }

    s->offset      = match;
    s->left_skip   = left_skip;
    s->right_valid = right_valid;
    s->crop        = crop;
    return true;
}

static bool sen_dual_layout(const uint8_t *raw, sen_dual_t *s, unsigned expected)
{
    return sen_dual_layout_ex(raw, SEN_H, s, expected);
}

/* Fast per-frame seam & liveness check (~0.2 ms vs ~60 ms full-frame memcmp):
 * invalidates and verifies 32 evenly spaced rows after the seam is locked on warmup. */
static bool sen_dual_verify_fast(sen_bank_t bank, unsigned sen_h, unsigned offset)
{
    if (offset < SEN_OUT - SEN_W || offset > SEN_W - 16U || (offset & 1U)) return false;
    const unsigned skip = offset * bank.step / SEN_W;
    const unsigned n    = bank.step - skip;
    unsigned non_zero = 0U;
    for (unsigned k = 0; k < 32U; ++k) {
        /* Sample both channel pairs, including the final odd row. */
        unsigned y = (((k * (sen_h - 1U)) / 31U) & ~1U) | (k & 1U);
        const uint8_t *a = bank.left + (size_t)y * bank.step + skip;
        const uint8_t *b = bank.right + (size_t)y * bank.step;
#ifndef LANTERN_HOST_TEST
        lantern_dc_ivac_range((uintptr_t)a, n);
        lantern_dc_ivac_range((uintptr_t)b, n);
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        if (memcmp(a, b, n) != 0) return false;
        unsigned pair = bank.step == SEN_STEP ? 3 : 4;
        if (memcmp(b, b + pair, n - pair) != 0) non_zero++;
    }
    return non_zero >= 4U;
}

#ifdef LANTERN_HOST_TEST
unsigned kern_raw_host_dual_offset(const uint8_t *raw)
{
    sen_dual_t s = {0};
    return sen_dual_layout(raw, &s, 0) ? s.offset : 0;
}
#endif

static void sen_dual_join(const uint8_t *raw, unsigned offset, unsigned crop, uint8_t *dst)
{
    unsigned left = (offset-crop)*3/2;
    for (unsigned y = 0; y < SEN_H; ++y) {
        const uint8_t *row = raw + y*SEN_STEP;
        memcpy(dst, row + crop*3/2, left);
        memcpy(dst+left, row+SEN_BYTES, SEN_OUT*3/2-left);
        dst += SEN_PITCH;
        if ((y & 63U) == 63U) kern_raw_keepalive_tick();
    }
}

static void sen_dma_prepare_bytes(uint8_t *raw, size_t bytes)
{
#ifndef LANTERN_HOST_TEST
    lantern_dc_cvac_range((uintptr_t)raw, bytes);
    lantern_dc_ivac_range((uintptr_t)raw, bytes);
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)raw;
    (void)bytes;
#endif
}

/* One compact green-channel map drives both monitors. The shell owns
 * this storage. No worker, on-card format or asynchronous DMA uses it. */
static lb_scope_t g_scope;
static uint32_t g_monitor;
static bool g_preview_failed;
static bool g_mon_dirty;   /* a monitor was switched: the screen needs a step */
static bool g_scope_only;  /* the current progress callback draws only the scopes */
/* False colour waits during a take: a full pass takes seven steps, so on 6K->3K it
 * lagged by seconds (RAW373: 19 samples in 27 s) and its steps cost frames. */
static bool g_mon_take;

static uint32_t mon_now(void) { return g_monitor & (g_mon_take ? ~(uint32_t)(LB_FALSE | LB_CLIP) : ~0U); }

void kern_raw_monitor_take(bool on)
{
    if (on == g_mon_take) return;
    g_mon_take = on;
    g_scope.fresh = false;
    g_mon_dirty = true;
}

void kern_raw_monitor_reset(void)
{
    g_monitor = 0;
    g_scope.valid = g_scope.fresh = g_preview_failed = false;
    g_mon_dirty = true;
}

void kern_raw_monitor_toggle(uint32_t bit)
{
    g_monitor ^= bit & (LB_WAVE | LB_FALSE);
    g_scope.valid = g_scope.fresh = g_preview_failed = false;
    g_mon_dirty = true;
    lantern_log_printf("RAW: scopes %s%s%s%s\n", g_monitor ? "" : "off",
                       (g_monitor & LB_WAVE) ? "waveform " : "", (g_monitor & LB_FALSE) ? "false colour" : "",
                       (g_mon_take && (g_monitor & LB_FALSE)) ? " (after the take)" : "");
}

void kern_raw_monitor_set_clip(bool on)
{
    uint32_t next = on ? (g_monitor | LB_CLIP) : (g_monitor & ~(uint32_t)LB_CLIP);
    if (next == g_monitor) return;
    g_monitor = next;
    if (!g_monitor) g_scope.valid = g_scope.fresh = g_preview_failed = false;
}

bool kern_raw_monitor_scope_only(void) { return g_scope_only; }
bool kern_raw_monitor_needs_draw(void) { return g_mon_dirty || ((mon_now() & (LB_WAVE | LB_FALSE)) && g_scope.fresh); }
void kern_raw_monitor_drawn(void) { g_mon_dirty = false; g_scope.fresh = false; }

uint32_t kern_raw_monitor_mode(void) { return mon_now(); }
const lb_scope_t *kern_raw_monitor_samples(void) { return &g_scope; }

/* log2 in sixteenths of a stop, accurate to about 1/16 for 12-bit input. */
static unsigned log2_16th(unsigned x)
{
    static const uint8_t frac[64] = {
        0,1,1,1,2,2,2,3,3,3,4,4,4,4,5,5,5,6,6,6,6,7,7,7,7,8,8,8,9,9,9,9,
        9,10,10,10,10,11,11,11,11,12,12,12,12,12,13,13,13,13,13,14,14,14,14,14,15,15,15,15,15,16,16,16 };
    if (!x) return 0;
    unsigned m = 31U - (unsigned)__builtin_clz(x);
    return 16U*m + frac[((x << 6) >> m) & 63U];
}

/* 0 = at or above clip, else 1 + sixteenths of a stop below clip. */
static uint8_t scope_code(unsigned v, unsigned black)
{
    if (v >= S5RV_CLIP_12B) return 0U;
    if (v <= black) return 255U;
    unsigned top = log2_16th(S5RV_CLIP_12B - black), sig = log2_16th(v - black);
    unsigned under = top > sig ? top - sig : 0U;
    return (uint8_t)(under >= 254U ? 255U : under + 1U);
}

#ifdef LANTERN_HOST_TEST
uint8_t kern_raw_host_scope_code(unsigned v, unsigned black) { return scope_code(v, black); }
#endif

/* Sample Gr (even row, odd column) at the centre of each grid cell.
 * Gr avoids the masked blue rows. Use the actual split and crop for SEN,
 * including the full input raster before an oversampled encode. */
static void monitor_sample(const uint8_t *base, const enc_sen_src_t *sen,
                           unsigned width, unsigned height, unsigned stride,
                           unsigned black, bool packed, bool preview)
{
    g_scope.valid = false;
    if (sen) {
        base = sen->raw;
        stride = sen->step;
        packed = !sen->words;
        if (sen->down2x) { width *= 2; height *= 2; }
    }
    if (!base || !width || !height || !stride || black >= S5RV_CLIP_12B) return;
    unsigned split = width, crop = 0;
    if (sen) {
        if (!sen->right || sen->offset < sen->crop_x) return;
        crop = sen->crop_x;
        split = sen->offset - crop;
        if (split > width) split = width;
    }
    unsigned limit = packed ? stride / 3U * 2U : stride / 2U;
    if (crop + split > limit || width - split > limit) return;
    unsigned xmap[LB_SCOPE_W];
    for (unsigned x = 0; x < LB_SCOPE_W; ++x)
        xmap[x] = ((2*x+1)*width / (2*LB_SCOPE_W)) | 1U;
    for (unsigned y = 0; y < LB_SCOPE_H; ++y) {
        unsigned row = ((2*y+1)*height / (2*LB_SCOPE_H)) & ~1U;
        size_t off = (size_t)row * stride;
        const uint8_t *a = base + off, *b = sen ? sen->right + off : NULL;
#ifndef LANTERN_HOST_TEST
        /* Only the cache lines read: a whole 6K row pair is ~9 KiB per sample row. */
        for (unsigned x = 0; x < LB_SCOPE_W; ++x) {
            unsigned col = xmap[x];
            const uint8_t *src = col < split ? a : b;
            unsigned px = col < split ? crop + col : col - split;
            uintptr_t at = (uintptr_t)src + (packed ? (size_t)px * 3U / 2U : (size_t)px * 2U);
            __asm__ volatile("dc ivac, %0" :: "r"(at & ~(uintptr_t)63) : "memory");
            if (((at + 2U) ^ at) & ~(uintptr_t)63)
                __asm__ volatile("dc ivac, %0" :: "r"((at + 2U) & ~(uintptr_t)63) : "memory");
        }
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        for (unsigned x = 0; x < LB_SCOPE_W; ++x) {
            unsigned col = xmap[x];
            const uint8_t *src = col < split ? a : b;
            unsigned px = col < split ? crop + col : col - split;
            unsigned v = packed ? hw12p_read_px(src, px) :
                         ((const uint16_t *)src)[px] >> (sen && !sen->unshifted ? 0 : 4);
            g_scope.under[y][x] = scope_code(v, black);
        }
    }
    g_scope.preview = preview;
    g_scope.valid = true;
    g_scope.fresh = true;
}

static uint32_t g_preview_last_iso;
static uint32_t g_preview_settle_until;

static bool sro_wait_pwf_preview(uint32_t timeout_ms, uint32_t expected_iso,
                                 uint32_t *bresp_out, bool *aborted_out)
{
    uintptr_t pwch0 = g_tap_pwch0;
    uintptr_t pwch1 = pwch0 + 0x100UL;
    uint32_t f0 = 0U, f1 = 0U;
    bool aborted = false;

#ifndef LANTERN_HOST_TEST
    uint64_t deadline = lantern_cntvct() + (uint64_t)timeout_ms * S5II_TICKS_PER_MS;
    while (lantern_cntvct() < deadline) {
        f0 = lantern_mmio_read32(pwch0 + 0x20UL);
        f1 = lantern_mmio_read32(pwch1 + 0x20UL);
        if (((f0 & 1U) != 0U && (f1 & 1U) != 0U) || (((f0 | f1) & 0x110U) != 0U))
            break;
        /* Abort immediately if an exposure dial/key arrives, ISO shifts/transitions,
         * or the live B2B0 pipeline stops for a sensor/gain reconfiguration. */
        if (kern_input_iso_confirm_ms() != 0U || kern_input_expo_busy_ms() != 0U ||
            (lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE) & 3U) != 3U ||
            (lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x100UL) & 3U) != 3U) {
            aborted = true;
            break;
        }
        uint32_t cur_iso = kern_inst_camera_iso();
        if (cur_iso == 0U || (expected_iso != 0U && cur_iso != expected_iso)) {
            aborted = true;
            break;
        }
        kern_raw_idle_keepalive_tick();
        kern_sleep_ms(1);
    }
#else
    (void)timeout_ms;
    (void)expected_iso;
    f0 = lantern_mmio_read32(pwch0 + 0x20UL) & 1U;
    f1 = lantern_mmio_read32(pwch1 + 0x20UL) & 1U;
    host_hal_advance_ms(41U);
#endif
    uint32_t br = lantern_mmio_read32(pwch0 + 0x24UL) | lantern_mmio_read32(pwch1 + 0x24UL);
    if (bresp_out) *bresp_out = br;
    if (aborted_out) *aborted_out = aborted;
    return !aborted && (f0 & 1U) != 0U && (f1 & 1U) != 0U && ((f0 | f1) & 0x110U) == 0U;
}

/* Standby only: borrow the idle 16-bit binned pair for one bounded
 * frame. Never reconfigure the camera's active path or touch the disk.
 * During a take the recorder samples its own completed bank instead. */
void kern_raw_monitor_preview(uint8_t tap, uint8_t crop)
{
    if (!g_monitor || g_preview_failed || !g_raw_pool || stream_writer ||
        g_enc_job.stage_base || kern_movie_active() || kern_ssd_busy() ||
        kern_capture_trace_active() || crop >= S5RV_CROP_COUNT) {
        g_scope.valid = false;
        return;
    }
    uint32_t now = kern_time_ms();
    if (kern_input_iso_confirm_ms() != 0U || kern_input_expo_busy_ms() != 0U) {
        g_preview_settle_until = now + 2500U;
        g_scope.valid = false;
        return;
    }
#ifndef LANTERN_HOST_TEST
    /* Unthrottled ISO transition guard: never touch live SRO0 while camera ISO is 0
     * (in transition) or within 2.5 s of an ISO/dual-native gain change. */
    uint32_t cur_iso = kern_inst_camera_iso();
    if (cur_iso == 0U || (g_preview_last_iso != 0U && cur_iso != g_preview_last_iso)) {
        g_preview_last_iso = cur_iso;
        g_preview_settle_until = now + 2500U;
        g_scope.valid = false;
        return;
    }
    g_preview_last_iso = cur_iso;
    if (g_preview_settle_until && (uint32_t)(g_preview_settle_until - now) <= 2500U) {
        g_scope.valid = false;
        return;
    }
#else
    uint32_t cur_iso = 0U;
#endif
    g_scope.valid = false;
    sro_geom_t g;
    if (!read_live_b2b0_geom(&g, false)) return;
#ifndef LANTERN_HOST_TEST
    /* Only borrow idle SRO0 P2M0/1 when the live B2B0 pipeline is actively running
     * (not mid-reconfig during a dual-native ISO switch or sensor mode change). */
    if ((lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE) & 3U) != 3U ||
        (lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x100UL) & 3U) != 3U) return;
#endif
    const uintptr_t p = S5II_IMPRO_SRO0_P2M0_BASE, w = S5II_IMPRO_SRO0_PWCH0_BASE;
    /* A cropped direct tap sees only the centre of the wider binned preview. */
    if (tap != S5RV_TAP_SRO0_BIN && crop >= S5RV_CROP_1080P) {
        unsigned full = crop == S5RV_CROP_5K_239 ? 5120U :
                        crop == S5RV_CROP_1080P ? (tap == S5RV_TAP_SEN_3K ? 3840U : 1920U) : 4096U;
        unsigned cols = (g.w_px * full / SEN_OUT) & ~3U;
        if (cols < 64U) return;
        g.hstart += ((g.w_px - cols)/2U) & ~1U;
        g.w_px = cols;
        if (crop == S5RV_CROP_1080P) crop = S5RV_CROP_16_9;
    }
    apply_crop_to_geom(&g, (s5rv_crop_t)crop);
#ifdef LANTERN_HOST_TEST
    if (g_raw_pool_cap < 8U*1048576U) {
        g.w_px = 256; g.h_half = 64; g.row_stride = 512; g.pair_lsize = 1024;
    }
#else
    if (g.p2m_ctl != 0x300U || g.pw_dw != 1U ||
        !(lantern_mmio_read32(S5II_DISP_REQ_MASKS_VA) & 3U)) return;
#endif
    size_t bytes = (size_t)g.pair_lsize * g.h_half;
    if (bytes > g_raw_pool_cap) return;
    uint8_t *buf = g_raw_pool + ((g_raw_pool_cap - bytes) & ~(size_t)4095U);
    for (unsigned i = 0; i <= 256; i += 256)
        if (lantern_mmio_read32(p+i) != 2 || lantern_mmio_read32(w+i) != 2 ||
            lantern_mmio_read32(p+i+4) || lantern_mmio_read32(w+i+4)) return;
    sen_dma_prepare_bytes(buf, bytes);
    uintptr_t old_p = g_tap_p2m0, old_w = g_tap_pwch0;
    g_tap_p2m0 = p;
    g_tap_pwch0 = w;
    sro_saved_ch_t ch[2];
    bool ok = false;
    if (!sro_pair_is_busy()) {
        sro_save_ch(p, w, ch);
        sro_save_ch(p+256, w+256, ch+1);
        uint64_t pa = va_to_dma_pa(buf);
        sro_configure_regs(&g, pa);
        sro_arm_bank(pa, g.row_stride);
        uint32_t bus = 0;
        bool aborted = false;
        ok = sro_wait_pwf_preview(120U, cur_iso, &bus, &aborted) && !bus;
        sro_stop_pair_wait();
        if (aborted) {
            /* Camera began an ISO/mode transition mid-preview: drop PAEN cleanly without
             * overwriting any registers the stock ISP may have updated, and defer preview. */
            lantern_mmio_write32(p + 0x04UL, 0U);
            lantern_mmio_write32(p + 0x104UL, 0U);
            lantern_mmio_write32(w + 0x04UL, 0U);
            lantern_mmio_write32(w + 0x104UL, 0U);
            lantern_mmio_write32(w + 0x20UL, 0x111U);
            lantern_mmio_write32(w + 0x120UL, 0x111U);
            g_preview_settle_until = kern_time_ms() + 2500U;
        } else {
            restore_rec_pair(p, w, ch, ch+1);
            if (!ok) {
                g_preview_failed = true;
                lantern_log_printf("RAW: monitor preview paused after incomplete frame (bus=%u)\n", bus);
            }
        }
    }
    g_tap_p2m0 = old_p;
    g_tap_pwch0 = old_w;
    if (!ok) return;
#ifdef LANTERN_HOST_TEST
    synth_host_bayer(buf, g.w_px, 2*g.h_half, g.row_stride, 0, false);
#endif
    monitor_sample(buf, NULL, g.w_px, 2*g.h_half, g.row_stride,
                   (g.p2m_ofs & 0x7fffU) >> 4, false, true);
}

void kern_raw_pool_info(uint8_t **base_out, size_t *cap_out)
{
    if (base_out) *base_out = g_raw_pool;
    if (cap_out)  *cap_out  = g_raw_pool_cap;
}

/* Capture one 16-bit Bayer frame from the idle SRO0 live tap into caller memory.
 * Used by Computational Photography (Focus Stack / HDR Merge) without touching
 * active video pipelines. Returns 0 on success or negative error code. */
int kern_raw_capture_single_bayer(uint8_t *dst_buf, size_t dst_cap,
                                  uint32_t *w_out, uint32_t *h_out,
                                  uint32_t *stride_out, uint16_t *black_out)
{
    if (!dst_buf || dst_cap < 65536U) return -1;
    if (stream_writer || g_enc_job.stage_base || kern_movie_active() || kern_ssd_busy())
        return -16;

    sro_geom_t g;
    if (!read_live_b2b0_geom(&g, false)) return -19;
#ifndef LANTERN_HOST_TEST
    uint32_t cur_iso = kern_inst_camera_iso();
    if (cur_iso == 0U) return -11;
    if ((lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE) & 3U) != 3U ||
        (lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x100UL) & 3U) != 3U)
        return -11;
    if (g.p2m_ctl != 0x300U || g.pw_dw != 1U) return -22;
#else
    uint32_t cur_iso = 100U;
    if (dst_cap < 4U * 1048576U) {
        g.w_px = 128; g.h_half = 48; g.row_stride = 256; g.pair_lsize = 512;
        g.p2m_ofs = 512U;
    }
#endif
    size_t bytes = (size_t)g.pair_lsize * g.h_half;
    if (bytes == 0U || bytes > dst_cap) return -12;

    const uintptr_t p = S5II_IMPRO_SRO0_P2M0_BASE, w = S5II_IMPRO_SRO0_PWCH0_BASE;
#ifndef LANTERN_HOST_TEST
    for (unsigned i = 0; i <= 256; i += 256)
        if (lantern_mmio_read32(p+i) != 2 || lantern_mmio_read32(w+i) != 2 ||
            lantern_mmio_read32(p+i+4) || lantern_mmio_read32(w+i+4)) return -16;
#endif
    sen_dma_prepare_bytes(dst_buf, bytes);
    uintptr_t old_p = g_tap_p2m0, old_w = g_tap_pwch0;
    g_tap_p2m0  = p;
    g_tap_pwch0 = w;
    sro_saved_ch_t ch[2];
    bool ok = false;
    if (!sro_pair_is_busy()) {
        sro_save_ch(p, w, ch);
        sro_save_ch(p + 256, w + 256, ch + 1);
        uint64_t pa = va_to_dma_pa(dst_buf);
        sro_configure_regs(&g, pa);
        sro_arm_bank(pa, g.row_stride);
        uint32_t bus = 0;
        bool aborted = false;
        ok = sro_wait_pwf_preview(200U, cur_iso, &bus, &aborted) && !bus;
        sro_stop_pair_wait();
        if (aborted) {
            lantern_mmio_write32(p + 0x04UL, 0U);
            lantern_mmio_write32(p + 0x104UL, 0U);
            lantern_mmio_write32(w + 0x04UL, 0U);
            lantern_mmio_write32(w + 0x104UL, 0U);
            lantern_mmio_write32(w + 0x20UL, 0x111U);
            lantern_mmio_write32(w + 0x120UL, 0x111U);
            ok = false;
        } else {
            restore_rec_pair(p, w, ch, ch + 1);
        }
    }
    g_tap_p2m0  = old_p;
    g_tap_pwch0 = old_w;
    if (!ok) return -5;
#ifdef LANTERN_HOST_TEST
    static uint32_t s_comp_seq = 0U;
    synth_host_bayer(dst_buf, g.w_px, 2U * g.h_half, g.row_stride, s_comp_seq++, false);
#endif
    if (w_out)      *w_out      = g.w_px;
    if (h_out)      *h_out      = 2U * g.h_half;
    if (stride_out) *stride_out = g.row_stride;
    if (black_out)  *black_out  = (uint16_t)(g.p2m_ofs & 0x7FFFU);
    return 0;
}

/* Warm up in the established packed format first. The same overlap
 * must match across every row in the new format, including both Bayer
 * phases, and shift 4 must leave all samples in range. */
static uint64_t sen_reference_level(const uint8_t *raw, unsigned h)
{
    uint64_t total = 0;
    for (unsigned y=0; y<h; y+=16) {
        const uint8_t *line = raw + (size_t)y*SEN_STEP;
        for (unsigned x=16; x<2960; x+=61)
            total += sen_packed_px(line, x) + sen_packed_px(line + (size_t)h*SEN_STEP, x);
    }
    return total;
}

static bool sen_words_ok(sen_bank_t bank, unsigned h, unsigned seam, uint64_t reference)
{
    uint64_t total = 0;
    if (!sen_dual_verify_fast(bank, h, seam)) return false;
    unsigned peak = 0;
    for (unsigned y=0; y<h; ++y) {
        const uint16_t *l = (const uint16_t *)(bank.left + (size_t)y*bank.step);
        const uint16_t *r = (const uint16_t *)(bank.right + (size_t)y*bank.step);
        if (memcmp(l+seam, r, 2*(SEN_W-seam))) return false;
        for (unsigned x=16; x<2960; x+=61) {
            unsigned shift = bank.unshifted ? 4U : 0U;
            unsigned a = l[x] >> shift, b = r[x] >> shift;
            if (!(y & 15U)) total += a+b;
            if (a > peak) peak = a;
            if (b > peak) peak = b;
        }
    }
    /* Gross shift errors can preserve a perfect seam. A sudden change
     * in illumination also falls back to the validated packed mode. */
    return peak && peak <= 4095 && total*2 >= reference && total <= 2*reference;
}

/* The optional game cache and the reset game arena are disjoint from
 * the encoder, audio, display, and writer. No game can run during RAW.
 * Keep the first page clear so cached WAD detection always misses. */
static bool sen_spare_bank(sen_bank_t *out, unsigned step, unsigned h)
{
    size_t bytes = (size_t)step*h;
    if (bytes > LANTERN_WAD_SIZE-4096 || bytes > LANTERN_DOOM_ARENA_SIZE) return false;
#ifdef LANTERN_HOST_TEST
    static _Alignas(64) uint8_t l[SEN_W*2*SEN_H], r[SEN_W*2*SEN_H];
#else
    if (lantern_doom_arena_peak() != 0) return false;
    uint8_t *l = (uint8_t *)LANTERN_WAD_BASE + 4096;
    uint8_t *r = (uint8_t *)LANTERN_DOOM_ARENA_BASE;
    memset((void *)LANTERN_WAD_BASE, 0, 64);
#endif
    *out = (sen_bank_t){l,r,step,false};
    sen_dma_prepare_bytes(l, bytes);
    sen_dma_prepare_bytes(r, bytes);
    return true;
}

static void sen_dma_prepare(uint8_t *raw)
{
    sen_dma_prepare_bytes(raw, 2*SEN_BYTES);
}

int kern_raw_sen_dual(char *detail, size_t cap)
{
    if (!g_raw_pool || g_raw_pool_cap < 2*SEN_BYTES+SEN_DST_BYTES) {
        snprintf(detail, cap, "SEN DUAL ERR  FRAME POOL");
        return -12;
    }
    sen_dual_t s = {0};
    uint8_t *raw = g_raw_pool;
    if (kern_movie_active()) {
        snprintf(detail, cap, "ERR disarm Direct Movie or Mirror first");
        return -16;
    }
    int rc = -22;
    if (sen_wait_open_gate()) {
        memset(raw, 0xa5, 2*SEN_BYTES);
        sen_dma_prepare(raw);
        rc = sen_dual_capture(raw, &s, 0);
    }
    bool joined = !rc && sen_dual_layout(raw, &s, 0);
    uint32_t crc = 0;
    char actual[64];
    static char line[3072];
    if (s.complete) {
        crc = s5rv_crc32(raw, 2*SEN_BYTES);
        int fd = kern_broker_file_open("\\DATA\\SENDUAL.BIN", LANTERN_FMODE_WRITE, actual, sizeof(actual));
        if (fd <= 0) rc = -5;
        else {
            size_t bytes = 0;
            rc = kern_broker_file_write_fd_chunk(fd, raw, 2*SEN_BYTES, 1048576, &bytes);
            if (kern_broker_file_close(fd) || bytes != 2*SEN_BYTES) rc = -5;
        }
    }
    lb_sensor_t live_pre = kern_sensor_live();
    int n = snprintf(line, sizeof(line),
        "SCHEMA=sendual-v1\nRC=%d\nPAIR_GEOM=3072x3968\nROW_STRIDE=4608\nCROP_ORIGIN=0,32\n"
        "FORMAT=HW12P\nPAIRS=01,23\nFLAGS=%x,%x,%x,%x\nBUS=%x\nMS=%u\nSPREAD_US=%u\n"
        "FLAT=%u,%u\nBLANK=%u,%u\nOFFSET=%u\nLEFT_SKIP=%u\nRIGHT_VALID=%u\nCROP=%u\nMATCH=%u\nCRC32=%08x\n"
        "LIVE_MODE=%d\nLIVE_RAW=%ux%u\nLIVE_BIN=%08x\nLIVE_CROP=%ux%u\n",
        rc, s.flags[0], s.flags[1], s.flags[2], s.flags[3], s.bus, s.ms, s.spread,
        s.flat[0], s.flat[1], s.blank[0], s.blank[1], s.offset,
        s.left_skip, s.right_valid, s.crop, (unsigned)joined, crc,
        live_pre.mode, (unsigned)live_pre.width, (unsigned)live_pre.height,
        (unsigned)live_pre.bin, (unsigned)live_pre.crop_w, (unsigned)live_pre.crop_h);
    if (n > 0 && (size_t)n < sizeof(line))
        n += (int)kern_raw_readout(line + n, sizeof(line) - (size_t)n);
    if (n > 0 && (size_t)n < sizeof(line))
        n += (int)kern_sensor_report(line + n, sizeof(line) - (size_t)n);
    if (n > 0 && (size_t)n < sizeof(line))
        n += (int)kern_sensor_drive_state(line + n, sizeof(line) - (size_t)n);
    if (n <= 0 || (size_t)n >= sizeof(line) ||
        kern_broker_file_write("\\DATA\\SENDUAL.TXT", line, n, actual, sizeof(actual))) rc = -5;
    lb_sensor_t live = kern_sensor_live();
    if (rc == -22 && !kern_sensor_open_gate(live)) kern_sensor_hint(live, detail, cap);
    else if (rc == -22) snprintf(detail, cap, "SEN DUAL ERR  Unstable 6K. Retry in live view");
    else if (rc) snprintf(detail, cap, "SEN DUAL ERR %d  SEE SENDUAL.TXT", rc);
    else if (joined) snprintf(detail, cap, "SEN DUAL MATCH  OFFSET %u", s.offset);
    else snprintf(detail, cap, "SEN DUAL SAVED  NO EXACT MATCH");
    return rc;
}

/* Keep standby guidance and recorder validation identical. */
/* One word-format sensor bank lives in the frame pool, the other in the
 * existing spare arena. The compressed frame can grow beyond 16 MiB.
 * Start the next left stripe in free space while xHCI consumes its peer.
 * If noise defeats the short slot, wait and retry with the full arena. */
#define RCM_PREFIX (256U * 1024U)
#define RCM_ALT (16U * 1048576U)
#define RCM_ARENA (39U * 1048576U)
_Static_assert(RCM_PREFIX + RCM_SLOT <= RCM_ALT && RCM_ALT * 2 <= RCM_ARENA,
               "RCM slots must each hold a whole left stripe");
/* Open gate: two 23.3 MiB word banks leave no room for the output in the
 * frame pool, so it goes to the top-memory arena. Each slot holds a
 * worst-case left and right stripe. RAW391 had a 24 MiB low slot: every
 * low frame waited for the SSD before its right stripe (36.4 ms average
 * against 33.8 ms of encoding, 33 drops). */
#define RCM_OG_ALT (47U * 1048576U)
_Static_assert(RCM_PREFIX + 2U * (size_t)RCM_SLOT_FOR(RCM_OG_HEIGHT) <= RCM_OG_ALT &&
               RCM_OG_ALT * 2U <= LANTERN_RCM_TOP_SIZE,
               "open-gate RCM slots must each hold a whole worst-case frame");
_Static_assert(SEN_W == RCM_STRIDE && sizeof(s5rv_rcm_pair_t) == 24, "RCM format");

typedef struct {
    uint8_t *arena;
    size_t arena_bytes, slot, wr_off;
    unsigned out_w, h, split, x[2];
    uint8_t profile;
    unsigned retries;
    struct { size_t start, end; uint32_t seq; } inflight[8];
    unsigned in_head, in_tail;
} scope_stream_t;

/* 6K RCM: the HUD runs during the next frame's left stripe, while the CPU
 * would only wait for the encoder. RAW393 lost 5 frames, each right after a
 * HUD draw of up to 6.3 ms on top of 35.8 ms of encoding. */
typedef struct {
    lantern_raw_rec_cb_t cb;
    void *ctx;
    lantern_raw_rec_progress_t prog;
    bool stop;
    uint32_t us, draws;
} scope_hud_t;

static void scope_hud_draw(void *p)
{
    scope_hud_t *h = (scope_hud_t *)p;
    const uint64_t t0 = lantern_cntvct();
    if (!h->cb(&h->prog, h->ctx)) h->stop = true;
    const uint64_t t1 = lantern_cntvct();
    h->us = (uint32_t)((t1 > t0 ? t1 - t0 : 0ULL) / S5II_TICKS_PER_US);
    h->draws++;
}

/* The open-gate output arena (top memory; a host buffer in tests). */
static uint8_t *rcm_og_arena(void)
{
#ifdef LANTERN_HOST_TEST
    static _Alignas(4096) uint8_t p[LANTERN_RCM_TOP_SIZE];
    return p;
#else
    return (uint8_t *)LANTERN_RCM_TOP_BASE;
#endif
}

/* RCM writes directly to DRAM. Clear unused bits and the final partial
 * block through the uncached alias, never a dirty line of sensor data. */
static void scope_pad(uint8_t *dst, uint32_t bits)
{
#ifndef LANTERN_HOST_TEST
    dst += LANTERN_UNCACHED_DELTA;
#endif
    size_t n = (bits + 7U)/8U;
    if (bits & 7U) dst[n-1] &= (uint8_t)((1U << (bits & 7U))-1U);
    memset(dst+n, 0, s5rv_rcm_span(bits)-n);
#ifndef LANTERN_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

/* Choose between Bounded12 (profile 2, best for low/base ISO) and Bounded12High
 * (profile 3, saves ~22-28% at ISO 1600+ / high detail, still <=16b worst case)
 * by evaluating exact 2-col-left CFA residual bit totals on a sparse grid of the
 * first live frame. Pure integer math; reads via uncached alias on camera. */
static uint8_t scope_pick_profile(const uint16_t *src, unsigned x0, unsigned w, unsigned h)
{
    static const uint8_t k_tot_lo[13] = {2, 3, 4, 7, 10, 11, 12, 14, 15, 16, 16, 16, 16};
    static const uint8_t k_tot_hi[13] = {5, 5, 6, 6,  7,  8,  9, 10, 12, 14, 16, 16, 16};
    if (!src || w < 8U || h < 4U) return 2U;
#ifdef LANTERN_HOST_TEST
    const volatile uint16_t *p = (const volatile uint16_t *)src;
#else
    const volatile uint16_t *p = (const volatile uint16_t *)((uintptr_t)src + LANTERN_UNCACHED_DELTA);
#endif
    uint64_t bits_lo = 0ULL, bits_hi = 0ULL;
    for (unsigned y = 0U; y + 1U < h; y += 32U) {
        const volatile uint16_t *r0 = p + (size_t)y * SEN_W;
        const volatile uint16_t *r1 = r0 + SEN_W;
        for (unsigned x = x0; x + 3U < x0 + w; x += 32U) {
            uint32_t a0 = (uint32_t)(r0[x]     >> 4), b0 = (uint32_t)(r0[x + 2U] >> 4);
            uint32_t a1 = (uint32_t)(r0[x + 1U] >> 4), b1 = (uint32_t)(r0[x + 3U] >> 4);
            uint32_t c0 = (uint32_t)(r1[x]     >> 4), d0 = (uint32_t)(r1[x + 2U] >> 4);
            uint32_t c1 = (uint32_t)(r1[x + 1U] >> 4), d1 = (uint32_t)(r1[x + 3U] >> 4);
            uint32_t m[4] = {
                b0 >= a0 ? b0 - a0 : a0 - b0,
                b1 >= a1 ? b1 - a1 : a1 - b1,
                d0 >= c0 ? d0 - c0 : c0 - d0,
                d1 >= c1 ? d1 - c1 : c1 - d1
            };
            for (unsigned i = 0U; i < 4U; ++i) {
                unsigned cat = m[i] ? (32U - (unsigned)__builtin_clz(m[i])) : 0U;
                if (cat > 12U) cat = 12U;
                bits_lo += k_tot_lo[cat];
                bits_hi += k_tot_hi[cat];
            }
        }
    }
    return (bits_lo > 0ULL && bits_hi * 100ULL < bits_lo * 98ULL) ? 3U : 2U;
}

static int scope_prepare(scope_stream_t *stream, uint8_t *arena, size_t arena_bytes,
                         unsigned out_w, unsigned h, sen_bank_t bank, unsigned seam, unsigned crop,
                         uint8_t codec_id, bool hi_iso)
{
    if (!arena || h < 1080U || h > RCM_OG_HEIGHT || (h & 3U) ||
        out_w < 64U || out_w > SEN_OUT || (out_w & 15U) ||
        !s5rv_plane_valid(SEN_OUT, h, seam, crop > (((SEN_OUT - out_w) / 2U) & ~3U) ?
                          crop - (((SEN_OUT - out_w) / 2U) & ~3U) : 0U))
        return -22;
    unsigned left_x = crop;
    if (left_x >= seam || (left_x & 1U)) return -22;
    unsigned active_left = seam - left_x;
    unsigned split = align_up_u32(active_left, 16U);
    if (split < 64U || split >= out_w) return -22;
    unsigned right_w = out_w - split;
    unsigned right_x = split - active_left;
    if (right_w < 64U || (right_x & 1U) || left_x + split > SEN_W || right_x + right_w > SEN_W)
        return -22;
    size_t slot = RCM_SLOT_FOR(h);
    if (RCM_PREFIX + 2U * slot > arena_bytes) return -22;
    memset(stream, 0, sizeof(*stream));
    stream->arena = arena;
    stream->arena_bytes = arena_bytes;
    stream->slot = slot;
    stream->out_w = out_w;
    stream->h = h;
    stream->split = split;
    stream->x[0] = left_x;
    stream->x[1] = right_x;
    stream->profile = s5rv_is_gm(codec_id) ? (uint8_t)((hi_iso ? 28U : 20U) + s5rv_gm_index(codec_id)) :
        scope_pick_profile((const uint16_t *)bank.left, left_x, split, h);
    int rc = kern_rcm_scope_open(h);
    if (rc) return rc;
    kern_rcm_scope_set_profile(stream->profile);
    uint32_t bits[2] = {0};
    for (unsigned k = 0; k < 2; ++k) {
        const uint16_t *src = (const uint16_t *)(k ? bank.right : bank.left);
        rc = kern_rcm_scope_stripe(src, stream->x[k], k ? right_w : split,
                                   arena + RCM_PREFIX, arena_bytes - RCM_PREFIX, &bits[k], true);
        if (rc) return rc;
    }
    lantern_log_printf("RCMSCOPE: preflight OK %ux%u split=%u x=%u,%u left=%u right=%u tbl=%s%s\n",
                       out_w, h, split, left_x, right_x, bits[0], bits[1],
                       stream->profile >= 12U ? s5rv_codec_name((s5rv_codec_t)codec_id) :
                       stream->profile == 3U ? "BOUNDED12_HI" : "BOUNDED12",
                       (stream->profile >= 28U && stream->profile <= 31U) ? " (HI-ISO)" : "");
    return 0;
}

static void scope_reap(scope_stream_t *stream)
{
    uint32_t done = kern_ssd_rcm_completed();
    while (stream->in_head != stream->in_tail &&
           (int32_t)(done - stream->inflight[stream->in_head & 7U].seq) >= 0) {
        stream->in_head++;
    }
}

static int scope_wait_free(scope_stream_t *stream, async_writer_t *aw, size_t start, size_t end)
{
    scope_reap(stream);
    for (;;) {
        bool clash = (unsigned)(stream->in_tail - stream->in_head) >= 7U;
        if (!clash) {
            for (unsigned i = stream->in_head; i != stream->in_tail; ++i) {
                size_t s = stream->inflight[i & 7U].start;
                size_t e = stream->inflight[i & 7U].end;
                if (start < e && s < end) { clash = true; break; }
            }
        }
        if (!clash) return aw->io_err;
        if (stream->in_head == stream->in_tail) return aw->io_err;
        uint32_t target = stream->inflight[stream->in_head & 7U].seq;
        uint64_t t = lantern_cntvct();
        int rc = kern_ssd_rcm_wait_until(target);
        aw->sd_wait_ticks += lantern_cntvct() - t;
        if (rc && !aw->io_err) aw->io_err = rc;
        stream->in_head++;
        scope_reap(stream);
        if (aw->io_err) return aw->io_err;
    }
}

static inline bool scope_offset_needs_wrap(size_t offset, size_t slot, size_t arena_bytes)
{
    return offset + RCM_PREFIX + 2U * slot > arena_bytes;
}

static size_t stream_scope(scope_stream_t *stream, async_writer_t *aw, const enc_sen_src_t *sen,
                           uint32_t seq, uint64_t ticks, uint16_t prev_us,
                           s5rv_exposure_stats_t *stats, uint64_t *encode_ticks)
{
    size_t used = aw->wr_len + sizeof(s5rv_frame_hdr_t);
    size_t prefix = align_up_sz(used + sizeof(s5rv_rcm_pair_t), 4096U);
    if (prefix > RCM_PREFIX || aw->queued || aw->async_inflight || aw->io_err || !sen->words) return 0;
    uint64_t t0 = lantern_cntvct();
    const uint8_t prof = stream->profile ? stream->profile : 2U;
    const uint16_t clip = (prof == 23U || prof == 31U) ? 0x00FFU : (prof >= 12U) ? 0x01FFU : 4095U;
    s5rv_rcm_pair_t d = {0, prof, 4, clip, 0, (uint32_t)(prefix - used),
                         (uint16_t)stream->split, 0, S5RV_RCM_PAIR_MAGIC};
    size_t offset = stream->wr_off;
    if (scope_offset_needs_wrap(offset, stream->slot, stream->arena_bytes)) offset = 0;
    if (scope_wait_free(stream, aw, offset, offset + RCM_PREFIX + stream->slot)) return 0;
    uint8_t *left;
    size_t left_len, available;
    for (;;) {
        left = stream->arena + offset + RCM_PREFIX;
        available = stream->arena_bytes - offset - RCM_PREFIX;
        if (kern_rcm_scope_stripe((const uint16_t *)sen->raw, stream->x[0], stream->split,
                                  left, available, &d.left_bits, false)) return 0;
        left_len = s5rv_rcm_span(d.left_bits);
        if (offset + RCM_PREFIX + left_len + stream->slot <= stream->arena_bytes) break;
        if (!offset) return 0;
        /* Wrap cleanly: drain in-flight queue before retrying at offset 0. */
        if (aw_finish_plane(aw)) return 0;
        stream->in_head = stream->in_tail = 0;
        ++stream->retries;
        offset = 0;
    }
    if (scope_wait_free(stream, aw, offset + RCM_PREFIX + left_len,
                        offset + RCM_PREFIX + left_len + stream->slot)) return 0;
    if (kern_rcm_scope_stripe((const uint16_t *)sen->right, stream->x[1], stream->out_w - stream->split,
                              left + left_len, available - left_len, &d.right_bits, false)) return 0;
    scope_pad(left, d.left_bits);
    scope_pad(left + left_len, d.right_bits);
    size_t bytes = left_len + s5rv_rcm_span(d.right_bits);
    uint8_t *base = left - prefix;
    memcpy(base, aw->slot[aw->wr_idx], aw->wr_len);
    s5rv_frame_hdr_t fr = {0};
    fr.magic = S5RV_FRAME_MAGIC;
    fr.seq = seq;
    fr.ticks = ticks;
    fr.payload_bytes = (uint32_t)(bytes + d.skip);
    fr.encode_us = prev_us;
    fr.header_crc32 = s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32));
    memcpy(base + aw->wr_len, &fr, sizeof(fr));
    memcpy(base + used, &d, sizeof(d));
    memset(base + used + sizeof(d), 0, d.skip - sizeof(d));
    sen_sparse_stats(sen, stream->out_w, stream->h, stats, true);
    *encode_ticks = lantern_cntvct() - t0;
    int rc = kern_ssd_submit_rcm(base, prefix, bytes);
    if (rc) { aw->io_err = rc; return 0; }
    size_t bstart = (size_t)(base - stream->arena);
    size_t bend = bstart + prefix + bytes;
    unsigned ti = stream->in_tail++ & 7U;
    stream->inflight[ti].start = bstart;
    stream->inflight[ti].end = bend;
    stream->inflight[ti].seq = kern_ssd_rcm_submitted();
    stream->wr_off = align_up_sz(bend, 4096U);
    aw->plane_bytes += prefix + bytes;
    aw->wr_len = 0;
    return fr.payload_bytes;
}

uint32_t kern_raw_live_rcm_pixels(uint8_t crop)
{
    rcm_geom_t rg;
    return read_live_rcm_geom(&rg, (s5rv_crop_t)crop) ? rg.w_px * rg.h_px : 0U;
}

#ifdef LANTERN_HOST_TEST
bool kern_raw_host_live_rcm_geom(uint8_t crop, uint32_t *w, uint32_t *h)
{
    rcm_geom_t rg;
    if (!read_live_rcm_geom(&rg, (s5rv_crop_t)crop)) return false;
    if (w) *w = rg.w_px;
    if (h) *h = rg.h_px;
    return true;
}

int kern_raw_host_scope_prepare(uint8_t *arena, size_t arena_bytes, unsigned out_w, unsigned h,
                                uint8_t *left, uint8_t *right, unsigned seam, unsigned crop,
                                unsigned *split_out, unsigned *x0_out, unsigned *x1_out)
{
    scope_stream_t st;
    sen_bank_t bank = {left, right, SEN_W * 2U, true};
    int rc = scope_prepare(&st, arena, arena_bytes, out_w, h, bank, seam, crop, S5RV_CODEC_RCM12, false);
    if (!rc) {
        if (split_out) *split_out = st.split;
        if (x0_out) *x0_out = st.x[0];
        if (x1_out) *x1_out = st.x[1];
    }
    return rc;
}

uint8_t kern_raw_host_scope_pick_profile(const uint16_t *src, unsigned x0, unsigned w, unsigned h)
{
    return scope_pick_profile(src, x0, w, h);
}

bool kern_raw_host_scope_wrap_check(void)
{
    const size_t arena_bytes = LANTERN_RCM_TOP_SIZE;
    const size_t slot = RCM_SLOT_FOR(RCM_OG_HEIGHT);
    size_t off = 0;
    unsigned wraps = 0, retries = 0;
    for (unsigned f = 0; f < 30U; ++f) {
        /* Realistic OG compressed frame sizes cycling 10..15 MiB */
        size_t left_len = (5U + (f % 4U)) * 1024U * 1024U;
        size_t frame_bytes = left_len + (5U + ((f + 1U) % 3U)) * 1024U * 1024U;
        if (scope_offset_needs_wrap(off, slot, arena_bytes)) {
            off = 0;
            ++wraps;
        }
        if (off + RCM_PREFIX + left_len + slot > arena_bytes) {
            ++retries;
            return false;
        }
        off = align_up_sz(off + RCM_PREFIX + frame_bytes, 4096U);
    }
    return wraps >= 2U && retries == 0U;
}
#endif

const char *kern_sensor_config_error(uint8_t tap, uint8_t mode, uint8_t codec, uint8_t crop, bool ssd)
{
    if (s5rv_codec_is_hw_rcm((s5rv_codec_t)codec)) {
        if (tap == S5RV_TAP_SEN_1X1 &&
            (codec == S5RV_CODEC_RCM12 || s5rv_is_gm(codec)))
            return mode == S5RV_REC_STREAM && ssd && crop < S5RV_CROP_COUNT ?
                NULL : "6K RCM needs Stream and USB SSD";
        if (tap != S5RV_TAP_SRO0_BIN || mode != S5RV_REC_STREAM)
            return "HW RCM requires SRO0 Binned Stream";
        return NULL;
    }
    if (tap == S5RV_TAP_SRO0_BIN) return NULL;
    if (mode != S5RV_REC_STREAM) return "6K tap needs Stream mode";
    if (tap == S5RV_TAP_SEN_1X1 && !ssd && crop != S5RV_CROP_1080P)
        return "Full readout needs USB SSD for this crop";
    if (s5r2_codec_is_s5r2((s5rv_codec_t)codec)) return NULL;
    if (tap == S5RV_TAP_SEN_3K) return "6K to 3K needs S5RAW 2. Try 12-Bit Lossless";
    return s5rv_codec_is_fast_raw((s5rv_codec_t)codec) ? NULL : "6K needs S5RAW 2 or Direct RAW";
}

static int raw_record_impl(const lantern_raw_rec_cfg_t *cfg, lantern_raw_rec_result_t *out,
                    lantern_raw_rec_cb_t cb, void *cb_ctx)
{
    if (!cfg || !g_raw_pool || g_raw_pool_cap < 65536U || !g_raw_txt || g_raw_txt_cap < 4096U)
        return -1;
    s5rv_codec_init();

    lantern_raw_rec_result_t res;
    memset(&res, 0, sizeof(res));
    res.codec_id = cfg->codec_id;
    res.crop_id  = cfg->crop_id;
    res.rec_mode = cfg->rec_mode;
    if (g_enc_job.stage_base) {
        snprintf(res.detail, sizeof(res.detail), "RAW worker still owns buffers. Restart camera.");
        if (out) *out = res;
        return -16;
    }
    if (kern_movie_direct_active() && !kern_movie_direct_recording()) {
        kern_movie_direct_disarm();
    }
    if (kern_movie_active()) {
        snprintf(res.detail, sizeof(res.detail), "SSD Movie active. Stop recording or disarm first.");
        if (out) *out = res;
        return -16;
    }

    if (cfg->codec_id >= S5RV_CODEC_COUNT || cfg->crop_id >= S5RV_CROP_COUNT ||
        cfg->rec_mode >= S5RV_REC_COUNT || cfg->tap_source >= S5RV_TAP_COUNT) {
        snprintf(res.detail, sizeof(res.detail), "Invalid RAW rec config");
        if (out) *out = res;
        return -22;
    }
    if (cfg->usb_ssd && (cfg->rec_mode != S5RV_REC_STREAM || kern_ssd_ping() != 0)) {
        res.stop_reason = 3U;
        snprintf(res.detail, sizeof(res.detail), "USB SSD writer unavailable");
        if (out) *out = res;
        return -19;
    }
    /* Noise-matched S5RAW 2 codecs quantise to the noise of the ISO the camera is set to;
     * the clip's slices name it. Not set or unreadable: noise model v3. Before any encoder runs. */
    g_camera_iso_start = kern_inst_camera_iso();
    uint32_t eff_iso = 0U;
    {
        uint8_t im = cfg->iso_model;
        g_txt_iso_src = "MANUAL";
        if (im == LRAW_ISO_CAMERA) {
            uint32_t ci = g_camera_iso_start;
            eff_iso = ci;
            im = s5r2_iso_model_of(ci);
            g_txt_iso_src = ci ? "CAMERA" : "CAMERA_UNREADABLE";
            lantern_log_printf("RAWREC: camera ISO %u%s\n", (unsigned)ci, ci ? "" : " (unreadable: noise model v3)");
        } else if (im > S5R2_ISO_STEPS) {
            im = 0U;
        } else {
            eff_iso = s5r2_iso_of_model(im);
        }
        s5r2_set_encode_noise_model(im);
    }
    const bool rcm_hi_iso = (eff_iso >= S5RV_GM_HI_ISO_THRESH);

    const bool hw_rcm     = s5rv_codec_is_hw_rcm((s5rv_codec_t)cfg->codec_id);
    const bool rcm14      = (cfg->codec_id == S5RV_CODEC_RCM14);
    const bool scope      = hw_rcm && cfg->tap_source == S5RV_TAP_SEN_1X1;
    uint32_t   scope_h    = 0U;
    scope_stream_t replay = {0};
    bool replay_failed = false;
    const char *invalid = hw_rcm ? kern_sensor_config_error(cfg->tap_source, cfg->rec_mode, cfg->codec_id,
                                                          cfg->crop_id, cfg->usb_ssd) : NULL;
    if (invalid || (scope && (!kern_ssd_rtos_mounted() || kern_ssd_slow_link()))) {
        res.stop_reason = 4U;
        snprintf(res.detail, sizeof(res.detail), "%s", invalid ? invalid : "6K RCM needs USB 3 SSD");
        if (out) *out = res;
        return -22;
    }

    const bool tap_1x1    = (cfg->tap_source == S5RV_TAP_SEN_1X1);
    const bool tap_sen3k  = (cfg->tap_source == S5RV_TAP_SEN_3K);
    const bool tap_sen    = tap_1x1 || tap_sen3k;
    g_tap_p2m0     = tap_sen ? S5II_IMPRO_P2M0_BASE  : S5II_IMPRO_SRO0_P2M0_BASE;
    g_tap_pwch0    = tap_sen ? S5II_IMPRO_PWCH0_BASE : S5II_IMPRO_SRO0_PWCH0_BASE;
    g_txt_tap_name = tap_sen3k ? "SEN_6K3K" : (tap_1x1 ? "SEN_1X1" : "SRO0_BIN");

    if (hw_rcm && !scope) {
        uint32_t st04 = 0U, st68 = 0U, rcm00 = 0U;
        int busy_why = rcm_live_busy_reason(&st04, &st68, &rcm00);
        if (busy_why) {
            static const char *const k_why[4] = {
                "REFUSED: STAT/RCM busy",
                "REFUSED: STAT clk stopped",
                "REFUSED: RCM IRQ busy",
                "REFUSED: RCM active",
            };
            lantern_log_printf("RAWREC: live RCM busy why=%d stat04=0x%08x stat68=0x%08x rcm00=0x%08x\n",
                               busy_why, (unsigned)st04, (unsigned)st68, (unsigned)rcm00);
            res.stop_reason = 4U;
            snprintf(res.detail, sizeof(res.detail), "%s",
                     (busy_why >= 1 && busy_why <= 3) ? k_why[busy_why] : k_why[0]);
            if (out) *out = res;
            return -16;
        }
    } else if (sro_pair_is_busy()) {
        res.stop_reason = 4U;
        snprintf(res.detail, sizeof(res.detail),
                 tap_sen ? "REFUSED: SEN_PWCH busy" : "REFUSED: SRO0_PWCH busy");
        if (out) *out = res;
        return -16;
    }

    sro_geom_t g;
    memset(&g, 0, sizeof(g));
    rcm_geom_t rcm_g;
    memset(&rcm_g, 0, sizeof(rcm_g));
    bool sensor_ready = !tap_sen || sen_wait_open_gate();
    kern_raw_readout(g_txt_readout, sizeof(g_txt_readout));
    const bool fast_raw   = s5rv_codec_is_fast_raw((s5rv_codec_t)cfg->codec_id);
    const bool fast_direct = scope || (fast_raw && tap_1x1 && cfg->rec_mode == S5RV_REC_STREAM);
    bool s5r2_usb = cfg->usb_ssd && (s5r2_codec_is_s5r2((s5rv_codec_t)cfg->codec_id) || fast_raw || hw_rcm);
    uint32_t sen_vstart = 32U;
    uint32_t sen_h      = SEN_H;
    uint32_t sen_in_w   = SEN_OUT;
    if (hw_rcm && !scope) {
        if (!read_live_rcm_geom(&rcm_g, (s5rv_crop_t)cfg->crop_id)) {
            res.stop_reason = 4U;
            snprintf(res.detail, sizeof(res.detail), "ERR RCM B2B0 geometry unavailable");
            if (out) *out = res;
            return -22;
        }
        g.w_px       = rcm_g.w_px;
        g.h_half     = rcm_g.h_px / 2U;
        g.hstart     = rcm_g.hstart;
        g.vstart     = rcm_g.vstart;
        g.p2m_ctl    = 0U;
        g.p2m_ofs    = 0U;
        g.row_stride = rcm_g.w_px * 2U;
        g.pair_lsize = g.row_stride * 2U;
    } else if (tap_sen) {
        if (!sensor_ready || !read_live_sen_1x1_geom(&g) || !sen_mode_ok()) {
            res.stop_reason = 4U;
            lb_sensor_t live = kern_sensor_live();
            if (!kern_sensor_open_gate(live)) kern_sensor_hint(live, res.detail, sizeof(res.detail));
            else snprintf(res.detail, sizeof(res.detail), "6K live view changed. Retry REC");
            lantern_log_printf("RAWREC: %s\n%s", res.detail, g_txt_readout);
            if (out) *out = res;
            return -22;
        }
        const char *why = kern_sensor_config_error(cfg->tap_source, cfg->rec_mode, cfg->codec_id,
                                                   cfg->crop_id, cfg->usb_ssd);
        if (why) {
            res.stop_reason = 4U;
            snprintf(res.detail, sizeof(res.detail), "%s", why);
            lantern_log_printf("RAWREC: %s\n%s", res.detail, g_txt_readout);
            if (out) *out = res;
            return -22;
        }
        /* Compute exact RGGB-phase-preserving crop on the 5952x3968 active SEN window.
         * Every sen_h is a multiple of 4 so 2x2 Bayer downscale (SEN_6K3K) is exact! */
        if (cfg->crop_id == S5RV_CROP_16_9) {
            sen_h = 3348U; /* 5952x3348 (16:9) -> 2976x1674 in 6K->3K */
        } else if (cfg->crop_id == S5RV_CROP_239) {
            sen_h = 2496U; /* 5952x2496 (2.39:1) -> 2976x1248 in 6K->3K */
        } else if (cfg->crop_id == S5RV_CROP_5K_239) {
            sen_in_w = 5120U; /* 5120x2144 (5K 2.39:1 Scope) -> 2560x1072 in 6K->3K */
            sen_h    = 2144U;
        } else if (cfg->crop_id == S5RV_CROP_4K_DCI) {
            sen_in_w = 4096U; /* 4096x2160 (DCI 4K 1:1) -> 2048x1080 in 6K->3K */
            sen_h    = 2160U;
        } else if (cfg->crop_id == S5RV_CROP_4K_239) {
            sen_in_w = 4096U; /* 4096x1712 (4K 2.39:1 Scope 1:1) -> 2048x856 in 6K->3K */
            sen_h    = 1712U;
        } else if (cfg->crop_id == S5RV_CROP_1080P) {
            if (tap_sen3k) {
                sen_in_w = 3840U; /* 3840x2160 -> 1920x1080 2x2 oversampled */
                sen_h    = 2160U;
            } else {
                sen_in_w = 1920U;
                sen_h    = 1080U;
            }
        }
        sen_vstart = 32U + ((SEN_H - sen_h) / 4U); /* line-pairs: even row delta preserves RGGB! */
        g.w_px       = tap_sen3k ? (sen_in_w / 2U) : sen_in_w;
        g.h_half     = tap_sen3k ? (sen_h / 4U)    : (sen_h / 2U);
        g.p2m_ctl    = 0x00000200U;
        g.p2m_bsft   = 4U;
        g.pw_dw      = 0U;
        g.row_stride = align_up_u32((g.w_px * 3U) / 2U, 64U);
        g.pair_lsize = g.row_stride * 2U;
    } else {
        if (!read_live_b2b0_geom(&g, s5r2_usb)) {
            res.stop_reason = 4U;
            snprintf(res.detail, sizeof(res.detail), g.w_px > 4096 && !s5r2_usb ?
                     "%ux%u needs USB SSD + S5RAW 2" : "ERR tap %ux%u unsupported",
                     g.w_px, 2U * g.h_half);
            lantern_log_printf("RAWREC: %s\n%s", res.detail, g_txt_readout);
            if (out) *out = res;
            return -22;
        }
        apply_crop_to_geom(&g, (s5rv_crop_t)cfg->crop_id);
    }

    /* Hardware 12-bit packed mode (proven in RAWFMT.TXT: P2MCTL=0x200, PBSFT=4, PWDW=0):
     * cuts DDR footprint & bandwidth by 25% with ZERO CPU packing! */
    const bool wide = g.w_px > 4096U;
    if (!tap_sen && (wide || cfg->codec_id == S5RV_CODEC_HW12P)) {
        g.p2m_ctl    = 0x00000200U;
        g.p2m_bsft   = 4U;
        g.pw_dw      = 0U;
        g.row_stride = align_up_u32((g.w_px * 3U) / 2U, 64U);
        g.pair_lsize = g.row_stride * 2U;
    }

#ifdef LANTERN_HOST_TEST
    /* On host tests, scale dimensions down if g_host_frame_pool is small */
    if (!wide && !tap_sen && g_raw_pool_cap < 8U * 1048576U) {
        g.w_px       = 128U;
        g.h_half     = 32U;
        uint32_t rb  = (cfg->codec_id == S5RV_CODEC_HW12P) ? ((g.w_px * 3U) / 2U) : (g.w_px * 2U);
        g.row_stride = align_up_u32(rb, 64U);
        g.pair_lsize = g.row_stride * 2U;
    }
#endif

    uint32_t height = g.h_half * 2U;
    if (scope) {
        scope_h = sen_h;
        if (sen_h + 8U <= SEN_H) sen_h += 8U; /* extra reader margin rows, active crop unchanged */
    }
    const bool dual = tap_sen;
    const size_t sen_half_bytes = (size_t)SEN_STEP * sen_h;
    res.width_px     = g.w_px;
    res.height_lines = height;

    /* Partition LANTERN_FRAME_POOL dynamically:
     * [0 .. stage_slots*stage_cap)    : 2..8 x 4 MiB async SD/SSD staging ring (up to 32 MiB!)
     * [+0 .. +scratch_cap)            : single-frame encode scratch (0 when streaming wide stripes)
     * [ring_off .. tail - aud_cap)    : N full DMA Bayer frame banks (or 2x SEN halves for dual)
     * [tail - aud_cap .. tail)        : synced 48 kHz 16-bit stereo PCM audio ring */
    size_t stage_cap = (g_raw_pool_cap >= 20U * 1048576U) ? (4U * 1048576U) : 16384U;
    size_t enc_bound = s5rv_codec_bound((s5rv_codec_t)cfg->codec_id, g.w_px, height);
    {
        /* Band/slice encoding lays rows out at row_bound strides (and 64-row slice slots for S5R2). */
        size_t rb = s5rv_codec_row_bound((s5rv_codec_t)cfg->codec_id, g.w_px);
        size_t band_bound = (size_t)height * rb;
        if (s5r2_codec_is_s5r2((s5rv_codec_t)cfg->codec_id)) {
            size_t nslices = ((size_t)height + S5R2_SLICE_ROWS - 1U) / S5R2_SLICE_ROWS;
            size_t slice_bound = nslices * (size_t)S5R2_SLICE_ROWS * rb;
            if (slice_bound > band_bound) band_bound = slice_bound;
        }
        if (band_bound > enc_bound) enc_bound = band_bound;
    }
    size_t scratch_cap = hw_rcm ? 0U : align_up_sz(enc_bound + 4096U, 4096U);
    size_t bank_bytes  = dual ? align_up_sz(sen_half_bytes, 4096U)
                              : hw_rcm ? align_up_sz(enc_bound + 4096U, 4096U)
                              : align_up_sz((size_t)g.pair_lsize * (size_t)g.h_half, 4096U);
    /* The RCM writer has no bank limit register. Keep its full codeword
     * bound (16 or 22 bits/sample) and let the pool check refuse undersized
     * configurations before DMA. A post-capture size check is too late. */

    /* Audio drains into S5AU chunks every 0.25 s, so 4 MiB (~21.8 s headroom) is ample and leaves
     * up to 32 MiB (8 x 4 MiB) for the non-blocking SD write ring to absorb wear-leveling stalls! */
    size_t aud_cap = 0U;
    if (cfg->enable_audio) {
        if (g_raw_pool_cap >= 48U * 1048576U) {
            aud_cap = 4U * 1048576U;
        } else if (g_raw_pool_cap >= 64U * 1024U) {
            aud_cap = 32768U;
        }
    }

    if ((wide || dual) && !fast_direct) {
        size_t tile_need = ENC_BANDS_MAX * (size_t)g.w_px * 2U * S5R2_SLICE_ROWS;
        size_t minimum   = tile_need + (wide ? s5rv_codec_row_bound((s5rv_codec_t)cfg->codec_id, g.w_px) * S5R2_SLICE_ROWS : 0U);
        if (g_raw_txt_cap < minimum || ((uintptr_t)g_raw_txt & 7U)) {
            snprintf(res.detail, sizeof(res.detail), "SEN slice workspace unavailable");
            if (out) *out = res;
            return -12;
        }
    }
    /* A whole encoded scope frame fits beside one word DMA bank.
     * Leave larger wide frames on the bounded stripe path.
     * Fast-RAW direct streaming writes straight into 4 MiB async slots (scratch_cap=0)
     * so all crops including Full 6K Open Gate get 2 ping-pong SEN banks + up to 32 MiB SSD ring! */
    const size_t words_bytes = (size_t)sen_h*SEN_W*4;
    /* RAW220/226 measured 117-120 ms of worker conversion per scope
     * frame in words vs 81-84 ms packed. Keep the two-bank pipeline but
     * avoid moving 33% more sensor bytes for oversampling. */
    const bool word_candidate = scope || (!fast_direct && dual && tap_1x1 && sen_h <= 2496 &&
        words_bytes + scratch_cap + 2U*stage_cap + aud_cap + 4096 <= g_raw_pool_cap);
    const bool striped = !fast_direct && wide && !word_candidate;
    if (fast_direct) {
        scratch_cap = 0U;
        if (aud_cap > 2U * 1048576U) aud_cap = 2U * 1048576U;
    } else if (striped) {
        scratch_cap = 0;
        stage_cap = 1024U * 1024U;
        if (aud_cap) aud_cap = 1024U * 1024U;
    }
    const size_t dual_bank_stride = align_up_sz(2U * sen_half_bytes, 4096U);
    size_t capture_bytes = dual ? (word_candidate ? words_bytes : dual_bank_stride) : (2U * bank_bytes);
    /* A third bank lets us arm the next scope capture before waiting
     * for the last SSD transfer. Taller rasters use two protected banks. */
    bool planes = fast_direct && cfg->codec_id == S5RV_CODEC_HW12P &&
                  cfg->usb_ssd && kern_ssd_rtos_mounted() && !kern_ssd_slow_link() &&
                  g.w_px == SEN_OUT && (uintptr_t)g_raw_pool % 64U == 0;
    unsigned plane_banks = sen_h == 2496U ? 3U : 2U;
    size_t plane_head = sen_h == SEN_H ? 128U*1024U : 256U*1024U;
    size_t plane_stride = dual_bank_stride + plane_head;
    size_t plane_audio = aud_cap && sen_h == SEN_H ? 640U*1024U : aud_cap;
    if (planes && 2U*plane_head + plane_banks*plane_stride + plane_audio <= g_raw_pool_cap) {
        stage_cap = plane_head;
        aud_cap = plane_audio;
        capture_bytes = plane_banks * plane_stride;
    } else planes = false;
    if (scope) {
        stage_cap = RCM_PREFIX;
        if (aud_cap) aud_cap = 1048576U;
        capture_bytes = words_bytes;
        bank_bytes = words_bytes/2;
    }
    sen_bank_t dual_banks[3] = {0};
    bool dual_db = false;
    const bool queue_fit = !dual && !wide && cfg->rec_mode == S5RV_REC_STREAM &&
        s5r2_codec_is_s5r2(cfg->codec_id) && height >= 1600 &&
        SRO_QUEUE_BANKS*bank_bytes + scratch_cap + aud_cap + 2U*stage_cap + 4096 <= g_raw_pool_cap;
    if (queue_fit) capture_bytes = SRO_QUEUE_BANKS*bank_bytes;
    uint32_t stage_slots = 2U;
    uint32_t max_slots = (cfg->usb_ssd && kern_ssd_rtos_mounted()) ? AW_SLOTS_MAX : 8U;
    if (!planes && !scope && cfg->rec_mode == S5RV_REC_STREAM && g_raw_pool_cap >= 48U * 1048576U) {
        size_t need_min = scratch_cap + capture_bytes + aud_cap + 4096U;
        if (g_raw_pool_cap > need_min) {
            uint32_t fit = (uint32_t)((g_raw_pool_cap - need_min) / stage_cap);
            if (fit > max_slots) fit = max_slots;
            if (fit >= 2U) stage_slots = fit;
        }
    }

    size_t stage_total = (size_t)stage_slots * stage_cap;
    if ((!wide && !fast_direct && !hw_rcm && scratch_cap == 0U) || (stage_total + scratch_cap) >= g_raw_pool_cap) {
        snprintf(res.detail, sizeof(res.detail), "Frame pool too small for %ux%u", (unsigned)g.w_px, (unsigned)height);
        if (out) *out = res;
        return -12;
    }

    uint8_t *stage_base = g_raw_pool;
    uint8_t *scratch    = g_raw_pool + stage_total;
    size_t   ring_off   = align_up_sz(stage_total + scratch_cap, 4096U);
    uint8_t *ring       = g_raw_pool + ring_off;
    size_t   pool_rem   = (ring_off < g_raw_pool_cap) ? (g_raw_pool_cap - ring_off) : 0U;
    if (aud_cap > 0U && pool_rem < (capture_bytes + aud_cap)) {
        aud_cap = 0U; /* Always guarantee >= 2 video DMA banks first */
    }
    size_t   ring_cap = pool_rem - aud_cap;
    uint8_t *aud_buf  = (aud_cap > 0U) ? (g_raw_pool + g_raw_pool_cap - aud_cap) : NULL;

    uint32_t max_banks = (bank_bytes > 0U) ? (uint32_t)(ring_cap / bank_bytes) : 0U;
    if ((!dual && max_banks < 2U) || ring_cap < capture_bytes) {
        snprintf(res.detail, sizeof(res.detail), "Need >=2 DMA banks (%u B each, have %u B)",
                 (unsigned)bank_bytes, (unsigned)ring_cap);
        if (out) *out = res;
        return -12;
    }

    ssd_starting = false; /* avoid 9x 40ms SD card SSDREC.TXT writes during startup; only write on error/close */
    unsigned seam = 0, seam_crop = 0;

    /* Save active tap (SRO0 or SEN) registers before touching hardware */
    sro_saved_ch_t sv0, sv1;
    uintptr_t p2m0  = g_tap_p2m0;
    uintptr_t pwch0 = g_tap_pwch0;
    if (!dual && !hw_rcm) {
        sro_save_ch(p2m0, pwch0, &sv0);
        sro_save_ch(p2m0 + 0x100UL, pwch0 + 0x100UL, &sv1);
    }

    /* Ensure stock GR1/GR2 (AF boxes & camera OSD) stay suppressed for the entire recording */
    kern_broker_disp_keep_gr1_hidden();

#ifndef LANTERN_HOST_TEST
    if ((wide && !dual) || queue_fit) {
        /* Retire dirty cache lines left by a previous use of the frame
         * pool before handing either bank to the sensor DMA. */
        lantern_dc_cvac_range((uintptr_t)ring, capture_bytes);
        lantern_dc_ivac_range((uintptr_t)ring, capture_bytes);
        __asm__ volatile("dsb sy" ::: "memory");
    }
#endif
    /* Auto-detect live camera V-blank rate (23.98p / 24p / 25p / 29.97p / 30p / 50p / 59.94p)
     * during 2 warmup V-blanks so S5RV header carries exact sensor rational FPS! */
    uint32_t sensor_hz_x100 = 2400U;
    uint32_t fps_num = 24U, fps_den = 1U;
    if (hw_rcm && !scope) {
        /* Read live camera cadence passively from hardware without touching SRO0/SEN;
         * RCM frame timestamps refine fps_num/fps_den automatically via s5rv_cadence_resolve(). */
        snap_sensor_hz_rational(sensor_hz_x100, &fps_num, &fps_den);
    } else if (dual) {
        sen_dual_t first, second;
        /* Invalidate DMA buffer cleanly without a slow 36 MB CPU memset; sen_dual_layout_ex
         * verifies textured overlap across all rows! */
        sen_dma_prepare_bytes(ring, capture_bytes);
        /* Each native bank owns its prefix until the matching write ACK. */
        if (planes) ring += plane_head;
        dual_banks[0] = sen_packed_bank(ring, sen_h);
        int rc = sen_dual_capture_ex(dual_banks[0], sen_vstart, sen_h, &first, 0, false);
        if (!rc) rc = sen_dual_capture_ex(dual_banks[0], sen_vstart, sen_h, &second, 0, false);
        if (rc || !sen_dual_layout_ex(ring, sen_h, &second, 0)) {
            res.stop_reason = 4;
            snprintf(res.detail, sizeof(res.detail), rc ? "SEN sync failed. Run SEN DUAL." :
                     "SEN seam failed. Run SEN DUAL.");
            if (cfg->usb_ssd && kern_ssd_rtos_mounted())
                ssd_stage(rc ? "SEN_DUAL_SYNC" : "SEN_DUAL_LAYOUT", rc ? rc : -22);
            if (out) *out = res;
            return rc ? rc : -22;
        }
        seam      = second.offset;
        seam_crop = second.crop + (((SEN_OUT - sen_in_w) / 2U) & ~3U);
        if (word_candidate) {
            sen_bank_t word = {ring, ring + words_bytes/2, SEN_W*2, scope};
            sen_dual_t probe;
            uint64_t reference = sen_reference_level(ring, sen_h);
            if (!sen_dual_capture_ex(word, sen_vstart, sen_h, &probe, 0, false) &&
                sen_words_ok(word, sen_h, seam, reference)) {
                dual_banks[0] = word;
                g.p2m_ctl = 0x300;
                if (scope) g.p2m_bsft = 0;
                g.pw_dw = 1;
            }
        }
        if (scope) {
            int check = -22;
            const char *step = "12-bit input";
            if (dual_banks[0].step == SEN_W*2) {
                step = "spare bank";
                if (sen_spare_bank(&dual_banks[1], SEN_W*2, sen_h)) {
                    dual_banks[1].unshifted = true;
                    step = "encode check";
                    uint8_t *arena = rcm_og_arena();
                    size_t arena_bytes = LANTERN_RCM_TOP_SIZE;
                    if (arena) {
                        sen_dma_prepare_bytes(arena, arena_bytes);
                        kern_ssd_set_rcm_arena(arena, arena_bytes);
                    }
                    check = scope_prepare(&replay, arena, arena_bytes,
                                          sen_in_w, scope_h,
                                          dual_banks[0], seam, seam_crop,
                                          cfg->codec_id, rcm_hi_iso);
                }
            }
            if (check) {
                res.stop_reason = 4;
                snprintf(res.detail, sizeof(res.detail), "6K RCM %s failed (%d)", step, check);
                lantern_log_printf("RCMSCOPE: %s seam=%u crop=%u\n", res.detail, seam, seam_crop);
                if (out) *out = res;
                return -5;
            }
            dual_db = true;
        } else if (planes) {
            for (unsigned i = 1; i < plane_banks; ++i)
                dual_banks[i] = sen_packed_bank(ring + i * plane_stride, sen_h);
            dual_db = true;
        } else if (!striped) {
            size_t bytes = 2U * dual_banks[0].step * sen_h;
            if (ring_cap >= 2U*bytes) {
                sen_dma_prepare_bytes(ring+bytes, bytes);
                dual_banks[1] = (sen_bank_t){ring+bytes, ring+bytes+bytes/2, dual_banks[0].step, false};
                dual_db = true;
            } else {
                dual_db = sen_spare_bank(&dual_banks[1], dual_banks[0].step, sen_h);
            }
        }
        size_t used = strlen(g_txt_readout);
        snprintf(g_txt_readout + used, sizeof(g_txt_readout)-used,
                 "SEN_OFFSET=%u\nSEN_OVERLAP=%u\nSEN_LEFT_SKIP=%u\nSEN_RIGHT_VALID=%u\nSEN_CROP=%u\nSEN_VSTART=%u\nSEN_H=%u\n"
                 "SEN_DMA_BITS=%u\nSEN_BANKS=%u\nSEN_STRIPES=%u\nSTAGE_SLOTS=%u\n",
                 seam, SEN_W-seam, second.left_skip, second.right_valid, seam_crop,
                 (unsigned)sen_vstart, (unsigned)sen_h, dual_banks[0].step == SEN_STEP ? 12 : 16,
                 planes ? plane_banks : (dual_db ? 2U : 1U), (unsigned)striped, (unsigned)stage_slots);
        if (planes) {
            used = strlen(g_txt_readout);
            snprintf(g_txt_readout + used, sizeof(g_txt_readout)-used,
                     "SEN_PLANES=1\nSEN_NATIVE_BYTES=%u\n", (unsigned)dual_bank_stride);
        }
        if (scope) {
            used = strlen(g_txt_readout);
            snprintf(g_txt_readout+used, sizeof(g_txt_readout)-used,
                     "RCM_PAIR=1\nRCM_SHIFT=%u\nRCM_PROFILE=%u\nRCM_TABLE=%s\nRCM_SPLIT=%u\nRCM_WINDOW_X=%u,%u\nRCM_WIDTH=%u\nRCM_HEIGHT=%u\nRCM_ARENA=TOP\n",
                     replay.profile >= 12U ? 0U : 4U, (unsigned)replay.profile, replay.profile >= 20U ?
                        ((replay.profile & 3U) == 3U ? "GM_TIGHT" : "GM9") :
                        replay.profile == 3U ? "BOUNDED12_HI" : "BOUNDED12",
                     replay.split, replay.x[0], replay.x[1], replay.out_w, replay.h);
        }
        if (ssd_starting) ssd_stage("SENSOR_SYNCED", 0);
        uint64_t dt = second.ticks - first.ticks;
        if (dt >= 200000 && dt <= 4000000)
            sensor_hz_x100 = (uint32_t)((S5II_CNTVCT_HZ * 100ULL + dt/2)/dt);
        snap_sensor_hz_rational(sensor_hz_x100, &fps_num, &fps_den);
        if (sensor_hz_x100 < 2300U || sensor_hz_x100 > 6300U)
            sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
    } else {
        sro_configure_regs(&g, va_to_dma_pa(ring));
        uint64_t tw0 = 0ULL, tw1 = 0ULL;
        sro_arm_bank(va_to_dma_pa(ring), g.row_stride);
        bool ok0 = sro_wait_pwf_sync(180U, false, NULL, NULL, NULL, NULL, &tw0);
        sro_arm_bank(va_to_dma_pa(ring), g.row_stride);
        bool ok1 = sro_wait_pwf_sync(180U, true, NULL, NULL, NULL, NULL, &tw1);
        if (wide) {
            sro_stop_pair();
            if (!ok0 || !ok1) {
                sro_restore_ch(p2m0, pwch0, &sv0);
                sro_restore_ch(p2m0 + 0x100UL, pwch0 + 0x100UL, &sv1);
                res.stop_reason = 1U;
                snprintf(res.detail, sizeof(res.detail), "Wide RAW sensor sync failed");
                if (ssd_starting) ssd_stage("SENSOR_SYNC_FAILED", -110);
                if (out) *out = res;
                return -110;
            }
            if (ssd_starting) ssd_stage("SENSOR_SYNCED", 0);
        }
        if (ok0 && ok1 && tw1 > tw0) {
            uint64_t dt_vb = tw1 - tw0;
            if (dt_vb >= 200000ULL && dt_vb <= 4000000ULL) {
                sensor_hz_x100 = (uint32_t)(((uint64_t)S5II_CNTVCT_HZ * 100ULL + (dt_vb >> 1)) / dt_vb);
            }
        }
        snap_sensor_hz_rational(sensor_hz_x100, &fps_num, &fps_den);
        if (sensor_hz_x100 < 2300U || sensor_hz_x100 > 6300U)
            sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
    }
    res.sensor_hz_x100 = sensor_hz_x100;
    res.fps_num        = fps_num;
    res.fps_den        = fps_den;

    /* 0 = one file per take (exFAT cards, the default); otherwise roll over to the
     * next RAWnnn.BIN at this size (S5RV_DEFAULT_SPLIT_BYTES ~ 4 min for FAT32 cards). */
    uint64_t split_limit = (cfg->split_bytes == 0ULL) ? S5RV_SPLIT_NEVER
                         : (cfg->split_bytes >= 16384ULL) ? cfg->split_bytes : S5RV_DEFAULT_SPLIT_BYTES;
    uint32_t clip_idx = pick_next_clip_index();
    if (clip_idx == RAW_CLIP_INDEX_NONE) {
        if (!dual && !hw_rcm) restore_rec_pair(p2m0, pwch0, &sv0, &sv1);
        res.stop_reason = 3U;
        snprintf(res.detail, sizeof(res.detail), "Card full of clips: RAW000-RAW999 exist");
        lantern_log_printf("RAWREC: refused, no free RAWnnn.BIN index\n");
        if (out) *out = res;
        return -28;
    }
    char bin_req[32], txt_req[32], actual_bin[64];
    snprintf(bin_req, sizeof(bin_req), "\\DATA\\RAW%03u.BIN", (unsigned)clip_idx);
    snprintf(txt_req, sizeof(txt_req), "\\DATA\\RAW%03u.TXT", (unsigned)clip_idx);
    actual_bin[0] = '\0';

    /* Start synced 48 kHz 16-bit stereo audio capture right before recording (graceful fallback on error!) */
    bool audio_started = false;
    g_aud_pcm_buf       = aud_buf;
    g_aud_pcm_cap       = aud_cap;
    g_aud_cb_seen_epoch = 0U;
    __atomic_store_n(&g_aud_w,         0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_r,         0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_gap_at,    0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_gap_bytes, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_block_bytes, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_last_ticks, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_peak_hold_r, 0U, __ATOMIC_RELEASE);
    g_txt_audio_chunks = 0U;
    g_txt_audio_4ch    = 0U;
    g_txt_auto_q       = 0U;
    memset(g_txt_q_frames, 0, sizeof(g_txt_q_frames));
    g_txt_s5r2_k_min   = 0U;
    g_txt_s5r2_k_max   = 0U;
    g_txt_hud_draws    = 0U;
    g_txt_hud_skips    = 0U;
    g_txt_hud_max_us   = 0U;
    g_txt_loop_max_us  = 0U;
    g_txt_scope_steps = g_txt_scope_max_us = g_txt_scope_samples = g_txt_scope_modes = 0U;
    g_txt_scope_forced = 0U;
    kern_input_key_counts(g_txt_keys0);
    g_txt_stop_key = "NONE";
    g_stream_wait_ticks = g_stream_app_us = g_stream_slot_ticks = 0;
    g_stream_slots = 0;
    g_stream_frames = g_cpu_late = g_write_late = g_sen_retries = 0;
    g_sen_stale = g_sen_mismatch = g_sen_retry_hud = g_parallel_appends = 0;
    g_txt_late_frames  = 0U;
    g_txt_timeouts     = 0U;
    memset(g_txt_pred_frames, 0, sizeof(g_txt_pred_frames));
    g_txt_ll_frames    = 0U;
    g_txt_wake_max_us  = 0U;
    g_txt_append_max_us = 0U;
    g_txt_late_wake_us = 0ULL;
    g_txt_late_enc_us  = 0ULL;
    g_txt_late_app_us  = 0ULL;
    __atomic_store_n(&g_aud_cb_hits,   0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_overflow,  0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_first_ticks, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_peak_hold, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_aud_hud_epoch, 0U, __ATOMIC_RELEASE);
    g_raw_tc_fps = fps_den ? (fps_num + fps_den / 2U) / fps_den : 24U;
    while (g_raw_tc_fps > 30U) g_raw_tc_fps = (g_raw_tc_fps + 1U) / 2U;
    g_raw_tc_fractional = fps_den == 1001U;
    kern_ltc_reset(S5RV_AUDIO_RATE_HZ);
    if (cfg->enable_audio && aud_buf && aud_cap >= 4096U) {
        int arc = kern_broker_audrec_start(raw_audrec_cb);
        if (arc == 0) {
            audio_started = true;
            res.audio_enabled = 1U;
        } else {
            lantern_log_printf("RAWREC: audio capture skipped rc=%d (video-only)\n", arc);
        }
    }

    int fd = clip_open(cfg->usb_ssd, clip_idx, bin_req, actual_bin, sizeof(actual_bin));
    if (ssd_starting) ssd_stage(fd < 1 ? "OPEN_FAILED" : "SSD_OPEN", fd < 1 ? fd : 0);
    if (fd < 1) {
        if (audio_started) kern_broker_audrec_stop();
        if (!dual && !hw_rcm) restore_rec_pair(p2m0, pwch0, &sv0, &sv1);
        res.stop_reason = 3U;
        snprintf(res.detail, sizeof(res.detail), "%s open RAW%03u failed rc=%d", cfg->usb_ssd ? "SSD" : "SD", (unsigned)clip_idx, fd);
        if (out) *out = res;
        return fd ? fd : -5;
    }
    strncpy(res.clip_path, actual_bin[0] ? actual_bin : bin_req, sizeof(res.clip_path) - 1);

    async_writer_t aw;
    aw_init(&aw, fd, stage_base, stage_slots, stage_cap, 0ULL);
    aw.plane_mode = planes || scope;

    uint64_t t_rec_start = lantern_cntvct();
    uint64_t t_seg_start = t_rec_start;
    uint8_t  seg_idx     = 0U;

    s5rv_file_hdr_t fhdr;
    memset(&fhdr, 0, sizeof(fhdr));
    fhdr.magic        = S5RV_FILE_MAGIC;
    fhdr.version      = S5RV_VERSION;
    fhdr.header_bytes = (uint16_t)sizeof(s5rv_file_hdr_t);
    fhdr.width        = g.w_px;
    fhdr.height       = height;
    fhdr.bits_in      = hw_rcm ? (rcm14 ? 14U : 12U) : ((wide || dual || cfg->codec_id == S5RV_CODEC_HW12P) ? 12U : 16U);
    fhdr.black_level  = hw_rcm && !scope ? 0U : (uint16_t)(g.p2m_ofs & 0x7FFFU);
    fhdr.cfa_phase    = 0U; /* RGGB proven in Gate G2 */
    fhdr.codec_id     = cfg->codec_id;
    fhdr.rec_mode     = cfg->rec_mode;
    fhdr.crop_id      = cfg->crop_id;
    fhdr.cntvct_hz    = (uint32_t)S5II_CNTVCT_HZ;
    fhdr.p2m_ctl      = g.p2m_ctl;
    fhdr.p2m_ofs      = g.p2m_ofs;
    const uint32_t codec_flags = s5rv_codec_is_dpcm((s5rv_codec_t)cfg->codec_id) ? S5RV_FLAG_DPCM_XBLK : 0U;
    const uint32_t tap_flags   = planes ? (S5RV_FLAG_TAP_SEN_1X1 | S5RV_FLAG_SEN_PLANES) :
                                 tap_sen3k ? S5RV_FLAG_TAP_SEN_3K :
                                 (tap_1x1  ? S5RV_FLAG_TAP_SEN_1X1 : S5RV_FLAG_TAP_SRO0_BIN);
    fhdr.flags        = ((cfg->enable_payload_crc && !fast_direct) ? S5RV_FLAG_PAYLOAD_CRC : 0U) |
                        (audio_started ? S5RV_FLAG_AUDIO_CHUNKS : 0U) | codec_flags | tap_flags;
    fhdr.start_ticks  = t_rec_start;
    fhdr.fps_num      = fps_num;
    fhdr.fps_den      = fps_den;
    fhdr.sensor_meta  = (sensor_hz_x100 & 0x00FFFFFFU);
    fhdr.header_crc32 = s5rv_crc32(&fhdr, offsetof(s5rv_file_hdr_t, header_crc32));

    if (aw_append(&aw, &fhdr, sizeof(fhdr)) != 0) {
        if (audio_started) kern_broker_audrec_stop();
        (void)clip_close(fd);
        if (!dual && !hw_rcm) restore_rec_pair(p2m0, pwch0, &sv0, &sv1);
        res.stop_reason = 3U;
        snprintf(res.detail, sizeof(res.detail), "Clip header write failed");
        if (out) *out = res;
        return aw.io_err;
    }

    uint64_t sum_enc_us = 0;
    uint32_t max_enc_us = 0;
    uint32_t frames     = 0;
    uint32_t seg_frames = 0;
    uint32_t dropped    = 0;   /* sensor frames missing from the clip, from the frame times */
    uint32_t overruns   = 0;
    const uint64_t period_ticks = sensor_hz_x100 ? (S5II_CNTVCT_HZ * 100ULL) / sensor_hz_x100
                                                 : S5II_CNTVCT_HZ / 24ULL;
    s5rv_cadence_t cadence = {0};
    uint64_t first_frame_ticks = 0;
    uint64_t seg_first_ticks   = 0;
    uint64_t seg_first_bytes   = 0;
    uint64_t last_frame_ticks  = 0;
    uint64_t logical_bytes     = sizeof(fhdr);
    uint64_t total_all_bytes   = 0;
    uint16_t last_clip_pct_x10 = 0;
    uint8_t  hud_vu_pct        = 0;
    uint8_t  hud_vu_pct_r      = 0;
    uint32_t hud_vu_epoch      = 0;
    aud_drain_t ad;
    memset(&ad, 0, sizeof(ad));
    uint32_t seg_audio_chunks0 = 0; /* ad.chunks when the current segment started */
    uint8_t  last_hist16[16];
    memset(last_hist16, 0, sizeof(last_hist16));
    const uint32_t enc_cores = hw_rcm ? 0U : enc_pool_start(planes);

    /* AUTO quality:
     *  - Legacy LOG codecs: step down LOG9 -> LOG8 -> LOG7 -> LOG6.
     *  - S5RAW 2 AUTO uses the queue and completed writes to select k.
     *    Only the explicit 24p AUTO preset may exceed 3.60 sigma.
     *  - LL12 AUTO stays lossless while the writer keeps up. On a
     *    deficit, streams can enter the ladder above HQ if needed.
     *    Index -1 denotes lossless. Fixed LL12 never enters the ladder. */
    static const uint8_t k_ladder[4] = { S5RV_CODEC_LOG9_DPCM, S5RV_CODEC_LOG8_DPCM,
                                         S5RV_CODEC_LOG7_DPCM, S5RV_CODEC_LOG6_DPCM };
    int32_t q_top = -1;
    int32_t s5r2_k_top = -1, s5r2_k_idx = -1;
    bool    s5r2_auto = false, ll_auto = false;
    const bool target24 = cfg->auto_quality && cfg->codec_id == S5RV_CODEC_S5R2_V30;
    const int32_t k_limit = (target24 ? S5R2_K_STEPS : S5R2_NORMAL_STEPS) - 1;
    const int32_t ll_first = 4;   /* s5r2_k_ladder[4] = 1.00 sigma, S5R2 HQ */
    if (cfg->auto_quality) {
        for (int32_t i = 0; i < 4; i++) if (k_ladder[i] == cfg->codec_id) q_top = i;
        if (cfg->codec_id == S5RV_CODEC_S5R2_LL12) {
            ll_auto = s5r2_auto = true;
            s5r2_k_top = s5r2_k_idx = -1;
        }
        if (q_top < 0 && s5r2_codec_is_s5r2((s5rv_codec_t)cfg->codec_id) &&
            s5r2_default_k_x1000((s5rv_codec_t)cfg->codec_id) > 0U) {
            uint16_t def_k = s5r2_default_k_x1000((s5rv_codec_t)cfg->codec_id);
            s5r2_k_top = 4; /* 1.00 sigma if the default is not on the ladder */
            for (int32_t i = 0; i < (int32_t)S5R2_K_STEPS; i++) {
                if (s5r2_k_ladder[i] == def_k) { s5r2_k_top = i; break; }
            }
            s5r2_k_idx = s5r2_k_top;
            /* At 31 MB/s the USB2 budget is 1.29 MB per frame. Avoid
             * filling the queue with oversized open-gate frames before
             * AUTO has any measured throughput. Keep recovery enabled. */
            /* Full 6K -> 3K lost its first five deadlines on SD even
             * with no writer stalls. Start 24p Auto at the same step
             * it settled on and recover quality only with CPU headroom. */
            if (target24 && tap_sen3k && height>=1900U) {
                s5r2_k_idx = k_limit;
            } else if (target24 && cfg->usb_ssd && kern_ssd_slow_link() &&
                (uint64_t)g.w_px*height >= 4900000U) {
                int start_k = wide || (!dual && height >= 1900) ? 6000 : dual ? 4000 : 5000;
                while (s5r2_k_idx < k_limit && s5r2_k_ladder[s5r2_k_idx] < start_k)
                    ++s5r2_k_idx;
            }
            s5r2_auto = true;
        }
    }
    int32_t  q_lvl = q_top;
    uint32_t q_hold = 0U, q_calm = 0U, q_downs = 0U;
    uint32_t q_frames[4] = { 0U, 0U, 0U, 0U };
    uint64_t q_wait_prev = 0ULL, q_wait_ema = 0ULL;
    uint32_t q_overruns_prev = 0U;
    uint64_t q_ring_hist[24];  /* bytes waiting in the write ring, last 24 frames */
    uint32_t q_ring_pos = 0U;
    memset(q_ring_hist, 0, sizeof(q_ring_hist));

    if (cfg->rec_mode == S5RV_REC_BURST) {
        /* ==================== BURST MODE (DDR Max-FPS) ==================== */
        uint32_t target = (cfg->max_frames > 0U && cfg->max_frames < max_banks)
                              ? cfg->max_frames : max_banks;
        if (target > 64U) target = 64U;
        uint64_t bank_ticks[64];

        for (uint32_t i = 0; i < target; i++) {
            uint8_t *bptr = ring + (size_t)i * bank_bytes;
            uint64_t bpa  = va_to_dma_pa(bptr);
            sro_arm_bank(bpa, g.row_stride);

            uint32_t f0 = 0, f1 = 0, br = 0;
            uint64_t t_done = 0;
            bool ok = sro_wait_pwf_sync(220U, true, &overruns, &f0, &f1, &br, &t_done);
            if (br != 0U) {
                res.stop_reason = 2U;
                break;
            }
            if (!ok) {
                g_txt_timeouts++;
                res.stop_reason = 1U;
                break;
            }
#ifdef LANTERN_HOST_TEST
            synth_host_bayer(bptr, g.w_px, height, g.row_stride, i, cfg->codec_id == S5RV_CODEC_HW12P);
#endif
            if (frames > 0U) dropped += frames_skipped(last_frame_ticks, t_done, period_ticks);
            bank_ticks[frames] = t_done;
            if (frames == 0U) { first_frame_ticks = t_done; seg_first_ticks = t_done; }
            if (frames) s5rv_cadence_add(&cadence, t_done - last_frame_ticks, S5II_CNTVCT_HZ);
            last_frame_ticks = t_done;
            frames++;
            seg_frames++;
            if (poll_user_stop_btn()) break;
        }

        /* Immediately restore SRO0 before encoding/writing to SD! */
        if (!dual) restore_rec_pair(p2m0, pwch0, &sv0, &sv1);

        /* Encode & flush captured DDR burst to SD in 4 MiB async chunks. No frame deadline
         * here: the best BRICE2 predictor. */
        s5r2_set_encode_pred(S5R2_PRED_MED);
        if (s5r2_codec_is_s5r2((s5rv_codec_t)cfg->codec_id)) g_txt_pred_frames[S5R2_PRED_MED] = frames;
        for (uint32_t i = 0; i < frames; i++) {
            uint8_t *bptr = ring + (size_t)i * bank_bytes;
#ifndef LANTERN_HOST_TEST
            lantern_dc_ivac_range((uintptr_t)bptr, bank_bytes);
#endif
            s5rv_exposure_stats_t exp_st;
            uint64_t e0 = lantern_cntvct();
            size_t plen = enc_frame((s5rv_codec_t)cfg->codec_id, codec_flags,
                                    (const uint16_t *)bptr, g.w_px, height,
                                    g.row_stride, scratch, scratch_cap, &exp_st);
            uint64_t e1 = lantern_cntvct();
            uint32_t enc_us = (uint32_t)((e1 > e0 ? (e1 - e0) : 0ULL) / S5II_TICKS_PER_US);
            sum_enc_us += enc_us;
            if (enc_us > max_enc_us) max_enc_us = enc_us;
            if (plen == 0U) { res.stop_reason = 3U; break; }
            last_clip_pct_x10 = exp_st.clip_pct_x10;
            normalize_hist16(&exp_st, last_hist16);

            s5rv_frame_hdr_t fr;
            memset(&fr, 0, sizeof(fr));
            fr.magic         = S5RV_FRAME_MAGIC;
            fr.seq           = i;
            fr.ticks         = bank_ticks[i];
            fr.payload_bytes = (uint32_t)plen;
            fr.payload_crc32 = cfg->enable_payload_crc ? s5rv_crc32(scratch, plen) : 0U;
            fr.encode_us     = (enc_us > 65535U) ? 65535U : (uint16_t)enc_us;
            fr.flags         = cfg->enable_payload_crc ? 1U : 0U;
            fr.header_crc32  = s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32));

            if (aw_append(&aw, &fr, sizeof(fr)) != 0 || aw_append(&aw, scratch, plen) != 0) {
                res.stop_reason = 3U;
                break;
            }
            logical_bytes += sizeof(fr) + plen;

            uint32_t el_ms = (uint32_t)((lantern_cntvct() - t_rec_start) / S5II_TICKS_PER_MS);
            if (cb && ((i & 3U) == 0U || i + 1U == frames)) {
                lantern_raw_rec_progress_t prog;
                memset(&prog, 0, sizeof(prog));
                prog.frames         = i + 1U;
                prog.dropped        = dropped;
                prog.elapsed_ms     = el_ms;
                prog.last_enc_us    = enc_us;
                prog.bytes_written  = logical_bytes;
                if (s5rv_cadence_resolve(&cadence, S5II_CNTVCT_HZ, &fps_num, &fps_den))
                    sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
                prog.sensor_hz_x100 = sensor_hz_x100;
                prog.clip_pct_x10   = last_clip_pct_x10;
                prog.rem_sec        = 0xFFFFU;
                prog.phase          = 1U; /* FLUSHING */
                memcpy(prog.hist16, last_hist16, sizeof(prog.hist16));
                (void)cb(&prog, cb_ctx);
            }
        }
    } else if (hw_rcm && !scope) {
        /* ==================== LIVE HARDWARE RCM STREAM (0% CPU) ==================== */
        uint8_t *banks[2] = { ring, ring + bank_bytes };
        uint64_t bpas[2]  = { va_to_dma_pa(banks[0]), va_to_dma_pa(banks[1]) };
        uint32_t cur = 0U;
        uint32_t max_f = cfg->max_frames;
        uint32_t timeouts_in_row = 0U;
        bool     rcm_hz_snapped = false;
        uint64_t last_hud_ticks = lantern_cntvct();
        uint8_t  hud_vu_pct = 0U, hud_vu_pct_r = 0U;
        uint32_t hud_vu_epoch = 0U;
        (void)hud_vu_epoch;
        rcm_saved_t rcm_sv;
        memset(&rcm_sv, 0, sizeof(rcm_sv));

#ifndef LANTERN_HOST_TEST
        lantern_dc_civac_range((uintptr_t)ring, 2U * bank_bytes);
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        stream_writer = &aw;
        kern_disp_plane_set_nonblock(true);
        bool ready = rcm_live_start(&rcm_sv, cfg->codec_id, rcm_hi_iso, rcm_g.hstart, rcm_g.vstart, rcm_g.w_px, rcm_g.h_px);
        if (ready) rcm_live_arm(bpas[0]);
        else {
            lantern_log_printf("RAWREC: GM curve or Huffman readback failed before arm\n");
            res.stop_reason = 2U;
        }

        while (ready && (max_f == 0U || frames < max_f)) {
            uint32_t bits = 0U, axi0 = 0U, axi1 = 0U, hw_us = 0U;
            uint64_t t_done = 0ULL;
            bool ok = false;
#ifndef LANTERN_HOST_TEST
            ok = rcm_live_wait(220U, &bits, &axi0, &axi1, &hw_us, &t_done);
#else
            t_done = lantern_cntvct() + (uint64_t)(frames + 1U) * (S5II_CNTVCT_HZ / 24ULL);
            ok = rcm_host_synth_frame(cfg->codec_id, rcm_hi_iso, rcm_g.w_px, rcm_g.h_px, frames, banks[cur], bank_bytes, &bits);
            hw_us = 24000U;
#endif
            if (!ok) {
                g_txt_timeouts++;
                if (++timeouts_in_row >= 5U) {
                    res.stop_reason = 1U;
                    break;
                }
                rcm_live_arm(bpas[cur]);
                continue;
            }
            timeouts_in_row = 0U;

            bool user_stop = poll_user_stop_btn();
            bool will_cont = !user_stop && (max_f == 0U || (frames + 1U) < max_f);
            uint32_t next = cur ^ 1U;
            uint32_t used_bytes = (uint32_t)((((uint64_t)bits + 255U) / 256U) * 32U);
            uint32_t stream_bytes = (bits + 7U) / 8U;
            unsigned quality = s5rv_gm_index(cfg->codec_id);
            uint32_t pixels = rcm_g.w_px * rcm_g.h_px;
            bool invalid_gm = quality < 4U && (bits < pixels * (quality == 3U ? 1U : 2U) || bits > pixels * 16U);
            if (axi0 || axi1 || bits == 0U || invalid_gm || used_bytes > bank_bytes || stream_bytes > bank_bytes) {
                res.stop_reason = 2U;
                lantern_log_printf("RAWREC: RCM error axi=%08x,%08x bits=%u bank=%u\n",
                                   (unsigned)axi0, (unsigned)axi1, (unsigned)bits, (unsigned)bank_bytes);
                break;
            }
            if (will_cont) rcm_live_arm(bpas[next]);

#ifndef LANTERN_HOST_TEST
            kern_raw_keepalive_tick();
            lantern_dc_ivac_range((uintptr_t)banks[cur], used_bytes);
            __asm__ volatile("dsb sy" ::: "memory");
#else
            if (audio_started) {
                int16_t spcm[2048];
                for (uint32_t k = 0U; k < 1024U; k++) {
                    int16_t s = (int16_t)(((k * 64U) & 0x3FFFU) - 8192);
                    spcm[k * 2U + 0U] = s;
                    spcm[k * 2U + 1U] = s;
                }
                raw_audrec_cb(spcm, 1024U, 48000U);
            }
#endif
            if (!frames && quality < 4U && !rcm_gm_prefix_ok(cfg->codec_id, rcm_hi_iso, banks[cur], bits)) {
                lantern_log_printf("RAWREC: invalid live GM codes, quality=%u bits=%u\n", quality, bits);
                res.stop_reason = 2U;
                break;
            }
            uint64_t e0 = lantern_cntvct();
            s5rv_rcm_hdr_t rh;
            rh.bits      = bits;
            rh.profile   = rcm_live_profile_for_codec(cfg->codec_id, rcm_hi_iso);
            rh.in_sft    = rcm14 ? 2U : 4U;
            rh.huff_clip = rcm_huff_clip_for_codec(cfg->codec_id);

            uint32_t plen = (uint32_t)sizeof(rh) + stream_bytes;
            uint32_t pcrc = 0U;
            if (cfg->enable_payload_crc) {
                pcrc = s5rv_crc32(&rh, sizeof(rh));
                pcrc = s5rv_crc32_extend(pcrc, banks[cur], stream_bytes);
            }
            uint64_t e1 = lantern_cntvct();
            uint32_t cpu_us = (uint32_t)((e1 > e0 ? e1 - e0 : 0ULL) / S5II_TICKS_PER_US);
            sum_enc_us += cpu_us;
            if (cpu_us > max_enc_us) max_enc_us = cpu_us;

            s5rv_frame_hdr_t fr;
            memset(&fr, 0, sizeof(fr));
            fr.magic         = S5RV_FRAME_MAGIC;
            fr.seq           = seg_frames;
            fr.ticks         = t_done;
            fr.payload_bytes = plen;
            fr.payload_crc32 = pcrc;
            fr.encode_us     = (hw_us > 65535U) ? 65535U : (uint16_t)hw_us;
            fr.flags         = (uint16_t)(cfg->enable_payload_crc ? S5RV_FRAME_FLAG_CRC : 0U);
            fr.header_crc32  = s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32));

            uint64_t wait_before = aw.sd_wait_ticks;
            int app_rc = aw_append(&aw, &fr, sizeof(fr));
            if (!app_rc) app_rc = aw_append(&aw, &rh, sizeof(rh));
            if (!app_rc) app_rc = aw_append(&aw, banks[cur], stream_bytes);
            if (app_rc != 0) {
                res.stop_reason = 3U;
                break;
            }
            logical_bytes += sizeof(fr) + plen;
            aw_mark_frame(&aw, logical_bytes);
            if (audio_started) logical_bytes += aud_drain(&aw, &ad, false);
            aw_pump(&aw);
            g_stream_wait_ticks += (aw.sd_wait_ticks - wait_before);
            ++g_stream_frames;

            if (frames == 0U) first_frame_ticks = t_done;
            else dropped += frames_skipped(last_frame_ticks, t_done, period_ticks);
            if (seg_frames == 0U) {
                seg_first_ticks = t_done;
                seg_first_bytes = logical_bytes;
            }
            if (frames) s5rv_cadence_add(&cadence, t_done - last_frame_ticks, S5II_CNTVCT_HZ);
            last_frame_ticks = t_done;
            frames++;
            seg_frames++;
            cur = next;

            uint64_t now = lantern_cntvct();
            uint64_t dt  = (now > t_rec_start) ? (now - t_rec_start) : 1ULL;
            uint64_t seg_dt = (now > t_seg_start) ? (now - t_seg_start) : 1ULL;
            uint32_t el_ms = (uint32_t)(dt / S5II_TICKS_PER_MS);
            uint32_t fps10 = (frames >= 2U && last_frame_ticks > first_frame_ticks)
                ? measured_fps10(frames - 1U, last_frame_ticks - first_frame_ticks)
                : measured_fps10(frames, dt);
            uint64_t grand_bytes = total_all_bytes + logical_bytes;
            uint64_t seg_iv_ticks = (seg_frames >= 2U && last_frame_ticks > seg_first_ticks)
                                        ? (last_frame_ticks - seg_first_ticks) : 0ULL;
            uint64_t seg_iv_bytes = (seg_frames >= 2U && logical_bytes > seg_first_bytes)
                                        ? (logical_bytes - seg_first_bytes) : 0ULL;
            uint32_t mbps10 = (seg_iv_ticks > 0ULL && seg_iv_bytes > 0ULL)
                ? (uint32_t)((seg_iv_bytes * 240ULL) / seg_iv_ticks)
                : (uint32_t)((grand_bytes * 240ULL) / dt);

            if (will_cont && split_limit != S5RV_SPLIT_NEVER &&
                (logical_bytes + (uint64_t)plen + 128ULL) >= split_limit && seg_idx < 99U) {
                s5rv_end_hdr_t seg_end;
                memset(&seg_end, 0, sizeof(seg_end));
                seg_end.magic        = S5RV_END_MAGIC;
                seg_end.frame_count  = seg_frames;
                seg_end.total_bytes  = logical_bytes;
                seg_end.end_ticks    = now;
                seg_end.dropped      = dropped;
                seg_end.footer_crc32 = s5rv_crc32(&seg_end, offsetof(s5rv_end_hdr_t, footer_crc32));
                (void)aw_append(&aw, &seg_end, sizeof(seg_end));
                logical_bytes += sizeof(seg_end);

                int s_frc = aw_finish(&aw);
                if (s_frc && fd == RAW_SSD_FD && kern_ssd_rtos_mounted()) kern_exfat_fail_raw(s_frc);
                (void)clip_close(fd);
                total_all_bytes += aw.total_written;

                g_txt_audio_chunks = ad.chunks - seg_audio_chunks0;
                g_txt_audio_4ch    = ad.four_ch ? 1U : 0U;
                seg_audio_chunks0  = ad.chunks;
                if (s5rv_cadence_resolve(&cadence, S5II_CNTVCT_HZ, &fps_num, &fps_den))
                    sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
                write_clip_sidecar_txt(txt_req, res.clip_path, cfg,
                                       res.width_px, res.height_lines, seg_frames, dropped,
                                       (uint32_t)(seg_dt / S5II_TICKS_PER_MS), fps10,
                                       sensor_hz_x100, fps_num, fps_den,
                                       frames ? (uint32_t)(sum_enc_us / frames) : 0U, max_enc_us,
                                       aw.total_written, (uint32_t)((aw.total_written * 240ULL) / seg_dt),
                                       (uint32_t)(aw.sd_wait_ticks / S5II_TICKS_PER_MS), overruns,
                                       0U, seg_idx, t_seg_start, seg_first_ticks, now, 0U,
                                       res.wav_path, (uint32_t)ad.payload_bytes,
                                       __atomic_load_n(&g_aud_cb_hits, __ATOMIC_ACQUIRE),
                                       res.txt_path, sizeof(res.txt_path));
                uint32_t next_idx = pick_next_clip_index();
                if (next_idx == RAW_CLIP_INDEX_NONE) { fd = -1; res.stop_reason = 3U; break; }
                clip_idx = next_idx;
                snprintf(bin_req, sizeof(bin_req), "\\DATA\\RAW%03u.BIN", (unsigned)clip_idx);
                snprintf(txt_req, sizeof(txt_req), "\\DATA\\RAW%03u.TXT", (unsigned)clip_idx);
                actual_bin[0] = '\0';
                fd = clip_open(cfg->usb_ssd, clip_idx, bin_req, actual_bin, sizeof(actual_bin));
                if (fd < 1) { res.stop_reason = 3U; break; }
                seg_idx++;
                strncpy(res.clip_path, actual_bin[0] ? actual_bin : bin_req, sizeof(res.clip_path) - 1);
                aw_init(&aw, fd, stage_base, stage_slots, stage_cap, aw.sd_wait_ticks);
                t_seg_start = lantern_cntvct();
                seg_frames = 0U;
                seg_first_ticks = 0ULL;
                seg_first_bytes = 0ULL;
                fhdr.flags = (cfg->enable_payload_crc ? S5RV_FLAG_PAYLOAD_CRC : 0U) | S5RV_FLAG_SPLIT_CONT |
                             (audio_started ? S5RV_FLAG_AUDIO_CHUNKS : 0U) | S5RV_FLAG_TAP_SRO0_BIN;
                fhdr.start_ticks = t_seg_start;
                fhdr.sensor_meta = (sensor_hz_x100 & 0x00FFFFFFU) | ((uint32_t)seg_idx << 24);
                fhdr.header_crc32 = s5rv_crc32(&fhdr, offsetof(s5rv_file_hdr_t, header_crc32));
                if (aw_append(&aw, &fhdr, sizeof(fhdr)) != 0) { res.stop_reason = 3U; break; }
                logical_bytes = sizeof(fhdr);
            }

            if (cb && ((frames <= 2U) || (frames % 6U) == 0U || !will_cont ||
                       (now - last_hud_ticks) >= 500ULL * S5II_TICKS_PER_MS)) {
                if (s5rv_cadence_resolve(&cadence, S5II_CNTVCT_HZ, &fps_num, &fps_den)) {
                    sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
                    rcm_hz_snapped = true;
                } else if (!rcm_hz_snapped && frames >= 4U && last_frame_ticks > first_frame_ticks) {
                    uint64_t span = last_frame_ticks - first_frame_ticks;
                    uint32_t est_hz = (uint32_t)(((uint64_t)(frames - 1U) * S5II_CNTVCT_HZ * 100ULL + (span >> 1)) / span);
                    if (est_hz >= 2300U && est_hz <= 6300U) {
                        snap_sensor_hz_rational(est_hz, &fps_num, &fps_den);
                        sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
                        rcm_hz_snapped = true;
                    }
                }
                lantern_raw_rec_progress_t prog;
                memset(&prog, 0, sizeof(prog));
                prog.frames         = frames;
                prog.dropped        = dropped;
                prog.elapsed_ms     = el_ms;
                prog.fps_x10        = fps10;
                prog.last_enc_us    = cpu_us;
                prog.sd_mbps_x10    = mbps10;
                prog.bytes_written  = grand_bytes;
                prog.sensor_hz_x100 = sensor_hz_x100;
                prog.rem_sec        = 0xFFFFU;
                prog.segment_idx    = seg_idx;
                prog.audio_active     = audio_started ? 1U : 0U;
                prog.audio_peak_pct   = hud_vu_pct;
                prog.audio_peak_r_pct = hud_vu_pct_r;
                prog.codec_now        = cfg->codec_id;
                prog.audio_rem_sec    = 0xFFFFU;
                prog.clip_idx         = (uint16_t)clip_idx;
                prog.split_on         = (split_limit != S5RV_SPLIT_NEVER) ? 1U : 0U;
                {
                    uint16_t bdc = 0U, sdc = 0U;
                    uint32_t fst = 0U;
                    if (kern_thermal_read(&bdc, &sdc, &fst)) {
                        prog.temp_body_dc = bdc;
                        prog.temp_soc_dc  = sdc;
                        prog.fan_state    = (uint8_t)(fst & 0xFFU);
                        if (bdc > g_txt_temp_max_dc) g_txt_temp_max_dc = bdc;
                        if (sdc > g_txt_soc_max_dc)  g_txt_soc_max_dc  = sdc;
                        g_txt_fan_state = fst;
                    }
                }
                raw_fill_progress_tc(&prog);
                cb(&prog, cb_ctx);
                last_hud_ticks = lantern_cntvct();
                g_txt_hud_draws++;
            }
            kern_raw_keepalive_tick();
            if (!will_cont) break;
        }

        stream_writer = NULL;
        kern_disp_plane_set_nonblock(false);
        rcm_live_stop(&rcm_sv, true);
    } else {
        /* ==================== STREAM MODE (Zero-Tear V-Blank Locked + 3.5 GiB Split) ==================== */
        uint8_t *banks[SRO_QUEUE_BANKS] = { ring, ring + bank_bytes, queue_fit ? ring + 2U*bank_bytes : NULL };
        uint64_t bpas[2]  = { va_to_dma_pa(banks[0]), va_to_dma_pa(banks[1]) };
        uint32_t cur = 0U;
        uint32_t max_f = cfg->max_frames; /* 0 = unlimited until user stops */
        uint32_t timeouts_in_row = 0U;    /* a long take may see a few; only a stalled sensor stops it */
        /* The loop must be back waiting before the next frame lands (two DMA banks): a HUD
         * redraw that would not fit is put off by at most half a second. */
        const uint64_t frame_ticks = sensor_hz_x100 ? (S5II_CNTVCT_HZ * 100ULL) / sensor_hz_x100
                                                    : S5II_CNTVCT_HZ / 24ULL;
        uint64_t hud_cost = 4ULL * S5II_TICKS_PER_MS; /* estimate, follows what redraws take */
        uint64_t scope_cost = 2ULL * S5II_TICKS_PER_MS; /* one scope step, measured */
        uint64_t last_scope_ticks = lantern_cntvct();   /* the last scope step */
        uint32_t last_scope_frame = 0U - 3U;
        uint64_t last_hud_ticks = lantern_cntvct();
        bool     hud_owed = false, previous_hud = false;
        scope_hud_t scope_hud;
        memset(&scope_hud, 0, sizeof(scope_hud));
        uint32_t scope_slow_logs = 0U;
        uint32_t hud_put_off = 0U;
        /* BRICE2 predictor of the S5RAW 2 codecs: a take starts on LEFT, as fast as the rows
         * before BRICE2. While a frame's work leaves room it steps up to AVG, then MED (each
         * about 1.25x the encode time of the one before, 1-4% smaller); a late loop steps
         * back at once, and the take stays there. */
        const bool br2_on = s5r2_codec_is_s5r2((s5rv_codec_t)cfg->codec_id);
        const bool fast_ssd = (cfg->usb_ssd != 0U) && !kern_ssd_slow_link();
        const bool want_blk16 = br2_on && (tap_sen3k || fast_ssd);
        uint32_t br2_pred = S5R2_PRED_LEFT, br2_best = want_blk16 ? S5R2_PRED_LEFT : S5R2_PRED_MED, br2_calm = 0U;
        uint64_t br2_work_ema = 0ULL, br2_enc_ema = 0ULL;
        uint16_t prev_fast_enc_us = 0U;
        g_txt_fast_blk16 = want_blk16;
        s5r2_set_encode_pred(S5R2_PRED_LEFT);
        s5r2_set_encode_fast_blk16(want_blk16);

        sro_saved_ch_t dual_saved[4];
        uint64_t dual_t_start = 0ULL;
        bool dual_armed = false;

        enc_sen_src_t sen_src;
        memset(&sen_src, 0, sizeof(sen_src));
        if (dual) {
            sen_src.step       = dual_banks[0].step;
            sen_src.words      = sen_src.step != SEN_STEP;
            sen_src.unshifted  = dual_banks[0].unshifted;
            sen_src.offset     = seam;
            sen_src.crop_x     = seam_crop;
            sen_src.sen_y0     = 0U;
            sen_src.abs_y0     = (sen_vstart >= 32U) ? ((sen_vstart - 32U) * 2U) : 0U;
            sen_src.down2x     = tap_sen3k;
        }

        stream_writer = &aw;
        kern_disp_plane_set_nonblock(true);
        bool queued_sro = queue_fit && sro_queue_start(ring, bank_bytes, g.row_stride);
        if (!dual) {
            size_t used = strlen(g_txt_readout);
            if (queue_fit) snprintf(g_txt_readout+used, sizeof(g_txt_readout)-used,
                                    "SRO_BANKS=%u\n", queued_sro ? SRO_QUEUE_BANKS : 2);
            if (!queued_sro) sro_arm_bank(bpas[0], g.row_stride);
        } else if (dual_db) {
            if (sen_dual_start(dual_banks[0], sen_vstart, sen_h, dual_saved, &dual_t_start) == 0) {
                dual_armed = true;
            }
        }

        while (max_f == 0U || frames < max_f) {
            uint32_t f0 = 0, f1 = 0, br = 0;
            uint64_t t_done = 0;
            bool ok;
            sen_bank_t cur_dual_buf = dual_banks[dual_db ? cur : 0U];
            if (dual) {
                sen_dual_t sample;
                int rc;
                if (dual_armed) {
                    dual_armed = false;
                    rc = sen_dual_finish(cur_dual_buf, sen_vstart, sen_h, dual_saved, dual_t_start,
                                         &sample, frames, true);
                    /* A slow previous frame can leave a stale or split
                     * completion. Discard it and rearm all lanes once.
                     * Never encode a frame that failed the overlap check. */
                    if (rc || !sen_dual_verify_fast(cur_dual_buf, sen_h, seam)) {
                        ++g_sen_retries;
                        if (rc == -16) ++g_sen_stale;
                        if (!rc) ++g_sen_mismatch;
                        if (previous_hud) ++g_sen_retry_hud;
                        rc = sen_dual_capture_ex(cur_dual_buf, sen_vstart, sen_h, &sample, frames, true);
                        if (!rc && !sen_dual_verify_fast(cur_dual_buf, sen_h, seam)) rc = -22;
                    }
                } else {
                    rc = sen_dual_capture_ex(cur_dual_buf, sen_vstart, sen_h, &sample, frames, true);
                    if (!rc && !sen_dual_verify_fast(cur_dual_buf, sen_h, seam)) rc = -22;
                }
                if (rc) {
                    res.stop_reason = 4;
                    if (cfg->usb_ssd && kern_ssd_rtos_mounted())
                        ssd_stage(rc == -22 ? "SEN_DUAL_LAYOUT" : "SEN_DUAL_SYNC", rc);
                    break;
                }
                sen_src.raw = cur_dual_buf.left;
                sen_src.right = cur_dual_buf.right;
                t_done = sample.ticks;
                ok = true;
            } else if (queued_sro) {
                cur = frames % SRO_QUEUE_BANKS;
                ok = sro_queue_take(frames, &t_done, &br);
                if (!ok) {
                    if (!br) ++g_txt_timeouts;
                    res.stop_reason = br ? 2U : 1U;
                    break;
                }
            } else {
                ok = sro_wait_pwf_sync(220U, true, &overruns, &f0, &f1, &br, &t_done);
            }
            if (br != 0U) {
                res.stop_reason = 2U;
                break;
            }
            if (!ok) {
                g_txt_timeouts++;
                if (++timeouts_in_row >= 5U) {
                    res.stop_reason = 1U;
                    break;
                }
                lantern_log_printf("RAWREC: no frame in 220 ms (F%u, %u in a row)\n",
                                   (unsigned)frames, (unsigned)timeouts_in_row);
                sro_arm_bank(bpas[cur], g.row_stride);
                continue;
            }
            timeouts_in_row = 0U;
            const uint64_t t_awake = lantern_cntvct();
            const uint64_t wait_before = aw.sd_wait_ticks;
            const uint32_t wake_us = (uint32_t)((t_awake > t_done ? t_awake - t_done : 0ULL) / S5II_TICKS_PER_US);
            if (wake_us > g_txt_wake_max_us) g_txt_wake_max_us = wake_us;

            /* Check stop button / USB stop before re-arming next bank */
            bool user_stop = poll_user_stop_btn();
            bool will_cont = !user_stop && (max_f == 0U || (frames + 1U) < max_f);

            /* Ping-pong arm the next bank immediately so SEN/SRO DMA overlaps with
             * 3-core encoding and async SD/SSD writes! */
            /* With two banks the previous writer owns next. With three
             * it owns neither cur nor next, and is reaped before submit. */
            uint32_t next = planes ? (cur + 1U) % plane_banks : cur ^ 1U;
            if (planes && plane_banks == 2U && aw_finish_plane(&aw)) {
                res.stop_reason = 3U;
                break;
            }
            if (!dual && !queued_sro) {
                if (will_cont) sro_arm_bank(bpas[next], g.row_stride);
                else sro_stop_pair();
            } else if (dual_db && will_cont) {
                if (sen_dual_start(dual_banks[next], sen_vstart, sen_h, dual_saved, &dual_t_start) == 0) {
                    dual_armed = true;
                }
            }

#ifndef LANTERN_HOST_TEST
            kern_raw_keepalive_tick();
            /* Cache invalidation now happens in parallel per-slice/per-band inside enc_frame_ex()! */
#else
            if (!dual) synth_host_bayer(banks[cur], g.w_px, height, g.row_stride, frames, wide || cfg->codec_id == S5RV_CODEC_HW12P);
            if (audio_started) {
                int16_t spcm[2048];
                for (uint32_t k = 0; k < 1024U; k++) {
                    int16_t s = (int16_t)(((k * 64U) & 0x3FFFU) - 8192);
                    spcm[k * 2U + 0U] = s;
                    spcm[k * 2U + 1U] = s;
                }
                raw_audrec_cb(spcm, 1024U, 48000U);
            }
#endif
            s5rv_exposure_stats_t exp_st;
            uint8_t codec_now = (q_lvl >= 0) ? k_ladder[q_lvl]
                              : (ll_auto && s5r2_k_idx >= 0) ? (uint8_t)S5RV_CODEC_S5R2_HQ : cfg->codec_id;
            uint32_t frame_enc_flags = codec_flags;
            if (s5r2_k_idx >= 0) {
                uint16_t k_cur = s5r2_k_ladder[s5r2_k_idx];
                frame_enc_flags |= ((uint32_t)k_cur << S5RV_FLAG_S5R2_K_SHIFT);
                if (g_txt_s5r2_k_min == 0U || k_cur < g_txt_s5r2_k_min) g_txt_s5r2_k_min = k_cur;
                if (k_cur > g_txt_s5r2_k_max) g_txt_s5r2_k_max = k_cur;
            }
            if (ssd_starting) ssd_stage("GOT_FRAME", 0);
            const bool need_pack = (cfg->enable_payload_crc != 0U);
            uint64_t e0 = lantern_cntvct();
            /* The current DMA bank is still owned by the recorder here.
             * Sample only on HUD cadence, before releasing it to the queue. */
            if (cb && mon_now() && !g_scope.fresh && frames - last_scope_frame >= 3U) {
                last_scope_frame = frames;
                g_txt_scope_samples++;
                g_txt_scope_modes |= mon_now();
                monitor_sample(dual ? NULL : banks[cur], dual ? &sen_src : NULL,
                               g.w_px, height, g.row_stride, fhdr.black_level >> 4,
                               wide || cfg->codec_id == S5RV_CODEC_HW12P, false);
            }
            uint64_t stripe_ticks = 0;
            uint32_t stripe_crc = 0;
            size_t plen = scope ?
                stream_scope(&replay, &aw, &sen_src, seg_frames, t_done,
                             prev_fast_enc_us, &exp_st, &stripe_ticks) :
                planes ?
                stream_sensor_planes(&aw, &sen_src, g.w_px, height, seg_frames, t_done,
                                     prev_fast_enc_us, &exp_st, &stripe_ticks) :
                fast_direct ?
                stream_fast_raw_sen(&aw, (s5rv_codec_t)codec_now, &sen_src, g.w_px, height,
                                    seg_frames, t_done, prev_fast_enc_us, &exp_st, &stripe_ticks) :
                (striped ?
                stream_wide_s5r2(&aw, (s5rv_codec_t)codec_now, frame_enc_flags,
                                 dual ? NULL : banks[cur], dual ? &sen_src : NULL,
                                 &g, &exp_st, need_pack, &stripe_crc, &stripe_ticks) :
                enc_frame_ex((s5rv_codec_t)codec_now, frame_enc_flags,
                             dual ? NULL : (const uint16_t *)banks[cur], g.w_px, height, g.row_stride,
                             scratch, scratch_cap, &exp_st, true, need_pack,
                             dual ? (uint16_t *)g_raw_txt : NULL, dual ? &sen_src : NULL));
            uint64_t e1 = (fast_direct || striped) ? e0 + stripe_ticks : lantern_cntvct();
            uint32_t enc_us = (uint32_t)((e1 > e0 ? (e1 - e0) : 0ULL) / S5II_TICKS_PER_US);
            prev_fast_enc_us = (enc_us > 65535U) ? 65535U : (uint16_t)enc_us;
            sum_enc_us += enc_us;
            if (enc_us > max_enc_us) max_enc_us = enc_us;
            if (plen == 0U) {
                /* No part of this frame was submitted. Retain the previous
                 * write and finalize its footer on an encoder failure. */
                if (scope && !aw.io_err) {
                    replay_failed = true;
                    res.stop_reason = 4U;
                    break;
                }
                if ((fast_direct || striped) && !aw.io_err) aw.io_err = -5;
                res.stop_reason = 3U;
                break;
            }
            last_clip_pct_x10 = exp_st.clip_pct_x10;
            normalize_hist16(&exp_st, last_hist16);

            int app_rc = 0;
            if (!fast_direct) {
                s5rv_frame_hdr_t fr;
                memset(&fr, 0, sizeof(fr));
                fr.magic         = S5RV_FRAME_MAGIC;
                fr.seq           = seg_frames;
                fr.ticks         = t_done;
                fr.payload_bytes = (uint32_t)plen;
                fr.payload_crc32 = striped ? stripe_crc : need_pack ? s5rv_crc32(scratch, plen) : 0U;
                fr.encode_us     = (enc_us > 65535U) ? 65535U : (uint16_t)enc_us;
                fr.flags         = (uint16_t)((cfg->enable_payload_crc ? S5RV_FRAME_FLAG_CRC : 0U) |
                                              ((q_lvl >= 0 || ll_auto) ? ((uint32_t)codec_now + 1U) << S5RV_FRAME_CODEC_SHIFT : 0U));
                fr.header_crc32  = s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32));

                if (striped) {
                    /* aw_finish drained all slots. Reuse an idle slot for the
                     * header, and keep file accounting identical to append. */
                    memcpy(aw.slot[0], &fr, sizeof(fr));
                    if (ssd_starting) ssd_stage("WROTE_PAYLOAD", 0);
                    app_rc = kern_ssd_frame_end(aw.slot[0]);
                    if (ssd_starting) {
                        ssd_stage(app_rc ? "COMMIT_FAILED" : "FIRST_FRAME_SAVED", app_rc);
                        ssd_starting = false;
                    }
                    if (!app_rc) aw.total_written += sizeof(fr);
                    else aw.io_err = app_rc;
                } else app_rc = aw_append(&aw, &fr, sizeof(fr));
                if (!striped && app_rc == 0) {
                    if (g_enc_job.packed) {
                        app_rc = aw_append(&aw, scratch, plen);
                    } else if (g_enc_job.slice_mode) {
                        app_rc = aw_append_slices(&aw, &g_enc_job, plen);
                    } else {
                        for (uint32_t b = 0; b < g_enc_job.nbands && app_rc == 0; b++) {
                            app_rc = aw_append(&aw, g_enc_job.out[b], g_enc_job.len[b]);
                        }
                    }
                }
            }
            if (app_rc != 0) {
                res.stop_reason = 3U;
                break;
            }
            logical_bytes += sizeof(s5rv_frame_hdr_t) + plen;
            if (!planes && !scope && !striped) aw_mark_frame(&aw, logical_bytes);
            if (audio_started) logical_bytes += aud_drain(&aw, &ad, false);
            aw_pump(&aw);
            const uint64_t t_app = lantern_cntvct();
            const uint32_t app_us = (uint32_t)((t_app > e1 ? t_app - e1 : 0ULL) / S5II_TICKS_PER_US);
            /* Exclude final drain at stop. Wide stripes include their
             * interleaved I/O time in app_us as well. */
            uint64_t blocked = aw.sd_wait_ticks - wait_before;
            g_stream_wait_ticks += blocked;
            g_stream_app_us += app_us;
            ++g_stream_frames;
            if (e1 - e0 >= frame_ticks) ++g_cpu_late;
            else if (t_app - t_done >= frame_ticks && t_app - t_done < frame_ticks + blocked)
                ++g_write_late;
            if (app_us > g_txt_append_max_us) g_txt_append_max_us = app_us;

            if (q_lvl >= 0 || s5r2_auto) {
                /* Time this frame spent waiting for the card, smoothed over ~8 frames (writes
                 * complete in 4 MiB chunks, so single frames are bursty). With a multi-slot
                 * async ring, also watch ring fill past ~60% deadband so routine SD wear-leveling
                 * stalls never pump quality while sustained card deficits step down smoothly
                 * BEFORE the ring ever blocks! */
                uint64_t period = sensor_hz_x100 ? (S5II_CNTVCT_HZ * 100ULL) / sensor_hz_x100 : S5II_CNTVCT_HZ / 24ULL;
                uint64_t wd = aw.sd_wait_ticks - q_wait_prev;
                q_wait_prev = aw.sd_wait_ticks;
                q_wait_ema = (q_wait_ema * 7ULL + wd) / 8ULL;
                bool missed = overruns != q_overruns_prev;
                q_overruns_prev = overruns;
                bool ring_high = (aw.nslots >= 4U) && (aw.queued * 5U >= aw.nslots * 3U);
                bool ring_low  = (aw.queued <= 1U);
                /* A high ring that is already draining needs no more steps: stepping on it
                 * overshot (RAW115 went on to k=3.6 after frames had fallen to ~60% of the
                 * card). Writes finish in 4 MiB slots, so compare with ~1 s ago. */
                uint64_t ring_bytes = (uint64_t)aw.queued * aw.slot_cap + aw.wr_len;
                bool ring_filling = ring_bytes > q_ring_hist[q_ring_pos];
                q_ring_hist[q_ring_pos] = ring_bytes;
                q_ring_pos = (q_ring_pos + 1U) % 24U;
                bool ring_push = ring_high && ring_filling;
                if (q_lvl >= 0) {
                    q_frames[q_lvl]++;
                    if (q_hold > 0U) {
                        q_hold--;
                    } else if (q_lvl < 3 && (ring_push || q_wait_ema > period / 8ULL || (missed && wd > 0ULL))) {
                        q_lvl++;
                        q_downs++;
                        q_hold = 12U;
                        q_calm = 0U;
                        lantern_log_printf("RAWREC: card behind (q=%u/%u wait %u ms/frame) -> %s from F%u\n",
                                           (unsigned)aw.queued, (unsigned)aw.nslots,
                                           (unsigned)(q_wait_ema / S5II_TICKS_PER_MS),
                                           s5rv_codec_name((s5rv_codec_t)k_ladder[q_lvl]), (unsigned)frames);
                    } else if (q_lvl > q_top && ring_low && q_wait_ema < period / 64ULL) {
                        if (++q_calm >= 96U) {
                            q_lvl--;
                            q_calm = 0U;
                            q_hold = 24U;
                            lantern_log_printf("RAWREC: card caught up -> %s from F%u\n",
                                               s5rv_codec_name((s5rv_codec_t)k_ladder[q_lvl]), (unsigned)frames);
                        }
                    } else {
                        q_calm = 0U;
                    }
                } else {
                    /* Slow sensor conversion can hide a storage deficit.
                     * For 24p sensor streams use the measured service
                     * rate even if the encoder hasn't filled the ring. */
                    bool measured = aw.completed_slots && aw.slot_ticks;
                    uint64_t budget = measured ? (uint64_t)aw.slot_cap * period / aw.slot_ticks : 0;
                    bool pressure = ring_push || q_wait_ema > period / 8ULL || (missed && wd);
                    /* aw_append must retire a slot before returning. On
                     * two-slot rings the highest observable queue is one. */
                    bool backlog = ring_filling && aw.queued >= (aw.nslots == 2 ? 1U : 2U);
                    bool deficit = measured && (wide || backlog || (target24 && aw.completed_slots >= 2)) &&
                                   (target24 ? budget * 95U < (uint64_t)plen * 100U : budget * 10 < (uint64_t)plen * 9);
                    if (q_hold > 0U) {
                        q_hold--;
                    } else if (s5r2_k_idx < k_limit && (deficit || pressure)) {
                        int old = s5r2_k_idx;
                        if (measured && (target24 || old < 0 || wide)) {
                            /* More headroom for variable scene detail in 24p AUTO. */
                            size_t goal = budget * (target24 ? 90U : 95U) / 100U;
                            s5r2_k_idx = auto_probe(banks[cur], dual ? &sen_src : NULL, wide,
                                g.w_px, height, g.row_stride, scratch, scratch_cap, plen, goal, old, k_limit);
                        } else if (old >= 0 && pressure) {
                            ++s5r2_k_idx;
                        }
                        q_hold = measured ? 8U : 0U;
                        q_calm = 0U;
                        if (s5r2_k_idx != old) {
                            ++q_downs;
                            unsigned k = s5r2_k_ladder[s5r2_k_idx];
                            lantern_log_printf("RAWREC: S5R2 AUTO step (q=%u/%u) -> k=%u.%02us from F%u\n",
                                               (unsigned)aw.queued, (unsigned)aw.nslots,
                                               k / 1000U, (k % 1000U) / 10U, (unsigned)frames);
                        }
                    } else if (s5r2_k_idx > s5r2_k_top && ring_low && q_wait_ema < period / 64ULL &&
                               (!target24 || (budget * 8 > (uint64_t)plen * 10 &&
                                 (!tap_sen3k || height<1900U || (e1-e0)*10 < period*9)))) {
                        if (++q_calm >= 64U) {
                            s5r2_k_idx = (ll_auto && s5r2_k_idx == ll_first) ? -1 : s5r2_k_idx - 1;
                            q_calm = 0U;
                            q_hold = 16U;
                            if (s5r2_k_idx < 0)
                                lantern_log_printf("RAWREC: S5R2 caught up -> lossless from F%u\n", (unsigned)frames);
                            else
                                lantern_log_printf("RAWREC: S5R2 caught up -> k=%u.%02us from F%u\n",
                                                   (unsigned)(s5r2_k_ladder[s5r2_k_idx] / 1000U),
                                                   (unsigned)((s5r2_k_ladder[s5r2_k_idx] % 1000U) / 10U),
                                                   (unsigned)frames);
                        }
                    } else {
                        q_calm = 0U;
                    }
                }
            }
            if (queued_sro) __atomic_store_n(&sro_q.released, frames + 1U, __ATOMIC_RELEASE);
            if (frames == 0U) first_frame_ticks = t_done;
            else dropped += frames_skipped(last_frame_ticks, t_done, period_ticks);
            if (seg_frames == 0U) {
                seg_first_ticks = t_done;
                seg_first_bytes = logical_bytes;
            }
            if (frames) s5rv_cadence_add(&cadence, t_done - last_frame_ticks, S5II_CNTVCT_HZ);
            last_frame_ticks = t_done;
            frames++;
            seg_frames++;
            if (ll_auto && codec_now == S5RV_CODEC_S5R2_LL12) g_txt_ll_frames++;
            cur = next;

            uint64_t now = lantern_cntvct();
            uint64_t dt  = (now > t_rec_start) ? (now - t_rec_start) : 1ULL;
            uint64_t seg_dt = (now > t_seg_start) ? (now - t_seg_start) : 1ULL;
            uint32_t el_ms   = (uint32_t)(dt / S5II_TICKS_PER_MS);
            uint32_t fps10   = (frames >= 2U && last_frame_ticks > first_frame_ticks)
                ? measured_fps10(frames - 1U, last_frame_ticks - first_frame_ticks)
                : measured_fps10(frames, dt);
            uint64_t grand_bytes = total_all_bytes + logical_bytes;
            uint64_t seg_iv_ticks = (seg_frames >= 2U && last_frame_ticks > seg_first_ticks)
                                        ? (last_frame_ticks - seg_first_ticks) : 0ULL;
            uint64_t seg_iv_bytes = (seg_frames >= 2U && logical_bytes > seg_first_bytes)
                                        ? (logical_bytes - seg_first_bytes) : 0ULL;
            uint32_t mbps10  = (seg_iv_ticks > 0ULL && seg_iv_bytes > 0ULL)
                ? (uint32_t)((seg_iv_bytes * 240ULL) / seg_iv_ticks)
                : (uint32_t)((grand_bytes * 240ULL) / dt);

            /* Remaining time to 3.5 GiB seamless segment split:
             * 0xFFFFU while calibrating (first 3 frames) so HUD shows "--:--" instead of startup noise. */
            uint16_t rem_sec = 0xFFFFU;
            if (seg_frames >= 4U && seg_iv_ticks > 0ULL && seg_iv_bytes > 0ULL) {
                uint64_t bps = (seg_iv_bytes * S5II_CNTVCT_HZ) / seg_iv_ticks;
                if (split_limit == S5RV_SPLIT_NEVER) {
                    rem_sec = 0xFFFFU;
                } else if (bps > 0ULL && split_limit > logical_bytes) {
                    uint64_t rsec = (split_limit - logical_bytes) / bps;
                    rem_sec = (rsec >= 6000ULL) ? 6000U : (uint16_t)rsec;
                } else {
                    rem_sec = 0U;
                }
            }

            /* Optional seamless split (FAT32 cards or ~4 min files). */
            if (will_cont && split_limit != S5RV_SPLIT_NEVER &&
                (logical_bytes + (uint64_t)plen + 128ULL) >= split_limit && seg_idx < 99U) {
                s5rv_end_hdr_t seg_end;
                memset(&seg_end, 0, sizeof(seg_end));
                seg_end.magic        = S5RV_END_MAGIC;
                seg_end.frame_count  = seg_frames;
                seg_end.total_bytes  = logical_bytes;
                seg_end.end_ticks    = now;
                seg_end.dropped      = dropped;
                seg_end.footer_crc32 = s5rv_crc32(&seg_end, offsetof(s5rv_end_hdr_t, footer_crc32));
                (void)aw_append(&aw, &seg_end, sizeof(seg_end));
                logical_bytes += sizeof(seg_end);

                int s_frc = aw_finish(&aw);
                if (s_frc && fd == RAW_SSD_FD && kern_ssd_rtos_mounted()) kern_exfat_fail_raw(s_frc);
                int s_crc = clip_close(fd);
                total_all_bytes += aw.total_written;

                uint32_t seg_ms = (uint32_t)(seg_dt / S5II_TICKS_PER_MS);
                uint32_t seg_fps10 = (seg_frames >= 2U && last_frame_ticks > seg_first_ticks)
                    ? measured_fps10(seg_frames - 1U, last_frame_ticks - seg_first_ticks)
                    : fps10;
                uint32_t seg_mbps10 = (uint32_t)((aw.total_written * 240ULL) / seg_dt);
                g_txt_audio_chunks = ad.chunks - seg_audio_chunks0;
                g_txt_audio_4ch    = ad.four_ch ? 1U : 0U;
                g_txt_enc_cores    = (uint8_t)enc_cores;
                g_txt_auto_q       = q_top >= 0 ? 1U : 0U;
                memcpy(g_txt_q_frames, q_frames, sizeof(q_frames));
                seg_audio_chunks0  = ad.chunks;
                if (s5rv_cadence_resolve(&cadence, S5II_CNTVCT_HZ, &fps_num, &fps_den)) {
                    fhdr.fps_num = fps_num;
                    fhdr.fps_den = fps_den;
                    sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
                }
                write_clip_sidecar_txt(txt_req, res.clip_path, cfg,
                                       res.width_px, res.height_lines,
                                       seg_frames, dropped, seg_ms, seg_fps10,
                                       sensor_hz_x100, fps_num, fps_den,
                                       frames ? (uint32_t)(sum_enc_us / frames) : 0U, max_enc_us,
                                       aw.total_written, seg_mbps10,
                                       (uint32_t)(aw.sd_wait_ticks / S5II_TICKS_PER_MS), overruns,
                                       last_clip_pct_x10, seg_idx,
                                       t_seg_start, seg_first_ticks, now, (s_frc || s_crc) ? 3U : 0U,
                                       NULL, 0U, 0U,
                                       res.txt_path, sizeof(res.txt_path));

                if (s_frc != 0 || s_crc != 0) {
                    res.stop_reason = 3U;
                    fd = -1;
                    break;
                }

                uint32_t next_idx = pick_next_clip_index();
                if (next_idx == RAW_CLIP_INDEX_NONE) {
                    lantern_log_printf("RAWREC: split stopped, no free RAWnnn.BIN index\n");
                    res.stop_reason = 3U;
                    fd = -1;
                    break;
                }
                snprintf(bin_req, sizeof(bin_req), "\\DATA\\RAW%03u.BIN", (unsigned)next_idx);
                snprintf(txt_req, sizeof(txt_req), "\\DATA\\RAW%03u.TXT", (unsigned)next_idx);
                actual_bin[0] = '\0';
                fd = clip_open(cfg->usb_ssd, next_idx, bin_req, actual_bin, sizeof(actual_bin));
                if (fd < 1) {
                    res.stop_reason = 3U;
                    break;
                }
                /* Publish a new segment only after its file was created. */
                clip_idx = next_idx;
                seg_idx++;
                strncpy(res.clip_path, actual_bin[0] ? actual_bin : bin_req, sizeof(res.clip_path) - 1);

                uint64_t prev_wait = aw.sd_wait_ticks;
                aw_init(&aw, fd, stage_base, stage_slots, stage_cap, prev_wait);
                aw.plane_mode = planes || scope;

                t_seg_start = lantern_cntvct();
                seg_frames  = 0U;
                g_txt_ll_frames = 0U;
                seg_first_ticks = 0ULL;
                seg_first_bytes = 0ULL;
                fhdr.flags        = ((cfg->enable_payload_crc && !fast_direct) ? S5RV_FLAG_PAYLOAD_CRC : 0U) | S5RV_FLAG_SPLIT_CONT |
                                    (audio_started ? S5RV_FLAG_AUDIO_CHUNKS : 0U) | codec_flags | tap_flags;
                fhdr.start_ticks  = t_seg_start;
                fhdr.sensor_meta  = (sensor_hz_x100 & 0x00FFFFFFU) | ((uint32_t)seg_idx << 24);
                fhdr.header_crc32 = s5rv_crc32(&fhdr, offsetof(s5rv_file_hdr_t, header_crc32));
                if (aw_append(&aw, &fhdr, sizeof(fhdr)) != 0) {
                    res.stop_reason = 3U;
                    break;
                }
                logical_bytes = sizeof(fhdr);
                lantern_log_printf("RAWREC: auto-split -> seg %u (%s)\n", (unsigned)seg_idx, res.clip_path);
            }

            if (scope && enc_us > 38000U && scope_slow_logs < 8U) {
                scope_slow_logs++;
                lantern_log_printf("RAWREC: slow scope F%u enc=%u us hud=%u us drop=%u\n",
                                   (unsigned)frames, (unsigned)enc_us,
                                   (unsigned)scope_hud.us, (unsigned)dropped);
            }
            if (scope && scope_hud.stop) break;  /* a deferred draw asked to stop */
            if (scope && scope_hud.us > g_txt_hud_max_us) g_txt_hud_max_us = scope_hud.us;
            bool hud_now = false;
            const uint32_t hud_every = (scope && (g.h_half * 2U) > 3000U) ? 12U : 6U;
            if (cb && (striped || hud_owed || (frames <= 2U) || (frames % hud_every) == 0U || !will_cont ||
                       (lantern_cntvct() - last_hud_ticks) >= 500ULL * S5II_TICKS_PER_MS)) {
                uint64_t t_h = lantern_cntvct();
                uint64_t spent = (t_h > t_done) ? (t_h - t_done) : 0ULL;
                uint64_t force_ms = dual ? 2000ULL : 500ULL;
                /* A late first poll discards the next SEN bank. Reserve the
                 * measured display peak plus scheduler jitter on 6K->3K.
                 * Keep a bounded refresh interval for the REC indicator. */
                uint64_t draw_budget = hud_cost;
                if (tap_sen3k) {
                    const uint64_t peak = (uint64_t)g_txt_hud_max_us * S5II_TICKS_PER_US;
                    if (peak > draw_budget) draw_budget = peak;
                    if (draw_budget < 5000ULL*S5II_TICKS_PER_US) draw_budget = 5000ULL*S5II_TICKS_PER_US;
                    if (draw_budget > 6500ULL*S5II_TICKS_PER_US) draw_budget = 6500ULL*S5II_TICKS_PER_US;
                }
                if (striped || !will_cont || (max_f && max_f <= 3U) || scope ||
                    (t_h - last_hud_ticks) >= force_ms * S5II_TICKS_PER_MS ||
                    spent + draw_budget + 2ULL * S5II_TICKS_PER_MS < frame_ticks) {
                    hud_now = true;
                } else {
                    hud_owed = true;
                    hud_put_off++;
                    g_txt_hud_skips++;
                }
            }
            previous_hud = hud_now;
            if (hud_now) {
                const uint64_t t_hud0 = lantern_cntvct();
                if (audio_started) {
                    uint8_t blk_peak   = __atomic_load_n(&g_aud_peak_hold, __ATOMIC_ACQUIRE);
                    uint8_t blk_peak_r = __atomic_load_n(&g_aud_peak_hold_r, __ATOMIC_ACQUIRE);
                    hud_vu_epoch++;
                    __atomic_store_n(&g_aud_hud_epoch, hud_vu_epoch, __ATOMIC_RELEASE);
                    /* Instant attack, 8%/update release, per channel. */
                    hud_vu_pct   = (blk_peak >= hud_vu_pct) ? blk_peak
                                 : ((hud_vu_pct > 8U && (uint8_t)(hud_vu_pct - 8U) > blk_peak)
                                        ? (uint8_t)(hud_vu_pct - 8U) : blk_peak);
                    hud_vu_pct_r = (blk_peak_r >= hud_vu_pct_r) ? blk_peak_r
                                 : ((hud_vu_pct_r > 8U && (uint8_t)(hud_vu_pct_r - 8U) > blk_peak_r)
                                        ? (uint8_t)(hud_vu_pct_r - 8U) : blk_peak_r);
                } else {
                    hud_vu_pct = 0U;
                    hud_vu_pct_r = 0U;
                }
                lantern_raw_rec_progress_t prog;
                memset(&prog, 0, sizeof(prog));
                prog.frames         = frames;
                prog.dropped        = dropped;
                prog.elapsed_ms     = el_ms;
                prog.fps_x10        = fps10;
                prog.last_enc_us    = enc_us;
                prog.sd_mbps_x10    = mbps10;
                prog.bytes_written  = grand_bytes;
                if (s5rv_cadence_resolve(&cadence, S5II_CNTVCT_HZ, &fps_num, &fps_den))
                    sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
                prog.sensor_hz_x100 = sensor_hz_x100;
                prog.clip_pct_x10   = last_clip_pct_x10;
                prog.rem_sec        = rem_sec;
                prog.segment_idx    = seg_idx;
                prog.phase          = 0U;
                prog.audio_active   = audio_started ? 1U : 0U;
                prog.audio_peak_pct = hud_vu_pct;
                prog.overruns       = overruns;
                prog.codec_now      = codec_now;
                prog.audio_rem_sec  = 0xFFFFU;
                prog.audio_peak_r_pct = hud_vu_pct_r;
                prog.clip_idx       = (uint16_t)clip_idx;
                prog.split_on       = (split_limit != S5RV_SPLIT_NEVER) ? 1U : 0U;
                {
                    uint16_t bdc = 0U, sdc = 0U;
                    uint32_t fst = 0U;
                    if (kern_thermal_read(&bdc, &sdc, &fst)) {
                        prog.temp_body_dc = bdc;
                        prog.temp_soc_dc  = sdc;
                        prog.fan_state    = (uint8_t)(fst & 0xFFU);
                        if (bdc > g_txt_temp_max_dc) g_txt_temp_max_dc = bdc;
                        if (sdc > g_txt_soc_max_dc)  g_txt_soc_max_dc  = sdc;
                        g_txt_fan_state = fst;
                    }
                }
                if (audio_started) {
                    raw_fill_progress_tc(&prog);
                    /* audio_full now means "some audio was lost" (the ring ran over because
                     * the card stalled); audio_rem_sec is the ring headroom left. */
                    uint64_t aw_bytes = __atomic_load_n(&g_aud_w, __ATOMIC_ACQUIRE);
                    uint64_t fill = aw_bytes - __atomic_load_n(&g_aud_r, __ATOMIC_ACQUIRE);
                    prog.audio_full = __atomic_load_n(&g_aud_overflow, __ATOMIC_ACQUIRE) != 0U ? 1U : 0U;
                    if (el_ms >= 2000U && aw_bytes > 0U) {
                        uint64_t bps = (aw_bytes * 1000ULL) / el_ms;
                        uint64_t rs = (bps > 0ULL && aud_cap > fill) ? (uint64_t)(aud_cap - fill) / bps : 0ULL;
                        prog.audio_rem_sec = (rs >= 6000ULL) ? 6000U : (uint16_t)rs;
                    }
                }
                memcpy(prog.hist16, last_hist16, sizeof(prog.hist16));
                bool go_on = true;
                if (scope && will_cont) {
                    scope_hud.cb = cb;
                    scope_hud.ctx = cb_ctx;
                    scope_hud.prog = prog;
                    kern_rcm_scope_idle(scope_hud_draw, &scope_hud);
                } else {
                    go_on = cb(&prog, cb_ctx);
                }
                const uint64_t t_hud1 = lantern_cntvct();
                const uint64_t c = (t_hud1 > t_hud0) ? (t_hud1 - t_hud0) : 0ULL;
                hud_cost = (c > hud_cost) ? c : (hud_cost * 7ULL + c) / 8ULL;
                const uint32_t c_us = (uint32_t)(c / S5II_TICKS_PER_US);
                if (c_us > g_txt_hud_max_us) g_txt_hud_max_us = c_us;
                g_txt_hud_draws++;
                last_hud_ticks = t_hud1;
                hud_owed = false;
                hud_put_off = 0U;
                if (!go_on) break;
            } else if (cb && kern_raw_monitor_needs_draw()) {
                /* Scopes refresh in small steps of their own, only in a frame's spare
                 * time, so they neither wait for the full HUD nor push a frame late. */
                const uint64_t t_s0 = lantern_cntvct();
                const uint64_t spent = (t_s0 > t_done) ? (t_s0 - t_done) : 0ULL;
                /* A busy take has no spare time for seconds: one step at least every
                 * 200 ms keeps the scopes current (false colour: about 1.4 s a full pass). */
                const bool forced = (t_s0 - last_scope_ticks) >= 200ULL * S5II_TICKS_PER_MS;
                if (forced || spent + scope_cost + 3ULL * S5II_TICKS_PER_MS < frame_ticks) {
                    lantern_raw_rec_progress_t sprog;
                    memset(&sprog, 0, sizeof(sprog));
                    sprog.frames = frames;
                    sprog.dropped = dropped;
                    g_scope_only = true;
                    (void)cb(&sprog, cb_ctx);
                    g_scope_only = false;
                    const uint64_t t_s1 = lantern_cntvct();
                    const uint64_t c = (t_s1 > t_s0) ? (t_s1 - t_s0) : 0ULL;
                    /* Up at once, down slowly: one slow step must not be followed by
                     * another started on an optimistic estimate. */
                    scope_cost = (c > scope_cost) ? c : (scope_cost * 15ULL + c) / 16ULL;
                    const uint32_t c_us = (uint32_t)(c / S5II_TICKS_PER_US);
                    if (c_us > g_txt_scope_max_us) g_txt_scope_max_us = c_us;
                    g_txt_scope_steps++;
                    if (forced) g_txt_scope_forced++;
                    last_scope_ticks = t_s1;
                } else {
                    /* No step ran, so nothing measured: let one slow step age out. */
                    scope_cost = (scope_cost * 15ULL) / 16ULL;
                }
            }
            kern_raw_keepalive_tick();
            {
                const uint64_t t_l = lantern_cntvct();
                const uint64_t loop = (t_l > t_done) ? (t_l - t_done) : 0ULL;
                const uint32_t l_us = (uint32_t)(loop / S5II_TICKS_PER_US);
                if (l_us > g_txt_loop_max_us) g_txt_loop_max_us = l_us;
                if (loop > frame_ticks) {
                    g_txt_late_frames++;
                    g_txt_late_wake_us += wake_us;
                    g_txt_late_enc_us  += enc_us;
                    g_txt_late_app_us  += app_us;
                }
                if (br2_on) {
                    static const char *const k_pred_name[3] = { "MED", "AVG", "LEFT" };
                    const uint64_t work  = (uint64_t)(wake_us + enc_us + app_us) * S5II_TICKS_PER_US;
                    const uint64_t enc_t = (uint64_t)enc_us * S5II_TICKS_PER_US;
                    br2_work_ema = br2_work_ema ? (br2_work_ema * 7ULL + work) / 8ULL : work;
                    br2_enc_ema  = br2_enc_ema ? (br2_enc_ema * 7ULL + enc_t) / 8ULL : enc_t;
                    g_txt_pred_frames[br2_pred]++;
                    if (loop > frame_ticks * 9ULL / 10ULL && br2_pred < S5R2_PRED_LEFT) {
                        br2_pred++;
                        br2_best = br2_pred;
                        br2_calm = 0U;
                        s5r2_set_encode_pred((uint8_t)br2_pred);
                        lantern_log_printf("RAWREC: frame loop %u us of %u: predictor %s from F%u\n",
                                           (unsigned)l_us, (unsigned)(frame_ticks / S5II_TICKS_PER_US),
                                           k_pred_name[br2_pred], (unsigned)frames);
                    } else if (!target24 && br2_pred > br2_best &&
                               br2_work_ema + br2_enc_ema / 3ULL + hud_cost < frame_ticks * 7ULL / 10ULL) {
                        if (++br2_calm >= 48U) {
                            br2_pred--;
                            br2_calm = 0U;
                            s5r2_set_encode_pred((uint8_t)br2_pred);
                            lantern_log_printf("RAWREC: encode %u us of %u: predictor %s from F%u\n",
                                               (unsigned)(br2_enc_ema / S5II_TICKS_PER_US),
                                               (unsigned)(frame_ticks / S5II_TICKS_PER_US),
                                               k_pred_name[br2_pred], (unsigned)frames);
                        }
                    } else {
                        br2_calm = 0U;
                    }
                }
            }
            if (!will_cont) break;
            if (dual && poll_user_stop_btn()) break;
        }
        if (scope) {
            kern_rcm_scope_idle(NULL, NULL);  /* a HUD still pending has nothing to run it */
            if (scope_hud.us > g_txt_hud_max_us) g_txt_hud_max_us = scope_hud.us;
        }

        if (queued_sro) {
            sro_queue_stop();
            size_t used = strlen(g_txt_readout);
            snprintf(g_txt_readout+used, sizeof(g_txt_readout)-used, "SRO_QUEUE_FULL=%u\n", sro_q.stalls);
        }
        if (scope) {
            size_t used = strlen(g_txt_readout);
            snprintf(g_txt_readout + used, sizeof(g_txt_readout)-used,
                     "RCM_REENCODES=%u\nRCM_STRIPE_RETRIES=%u\nRCM_FAILED=%u\n",
                     replay.retries, kern_rcm_scope_retries(), (unsigned)replay_failed);
        }
        stream_writer = NULL;
        /* Unconditionally stop & restore active tap channels! */
        kern_disp_plane_set_nonblock(false);
        if (dual_armed) {
            sen_dual_abort(dual_saved);
            dual_armed = false;
        }
        if (!dual) restore_rec_pair(p2m0, pwch0, &sv0, &sv1);
        s5r2_set_encode_fast_blk16(false);
    }

    enc_pool_stop();
    if (!g_enc_pool_poisoned) g_enc_job.stage_base = NULL;
    if (g_enc_frames_mt > 0U) {
        uint32_t nb = enc_cores > ENC_BANDS_MAX ? ENC_BANDS_MAX : enc_cores;
        char bt[48];
        size_t bp = 0;
        for (uint32_t b = 0; b < nb && bp < sizeof(bt); b++)
            bp += (size_t)snprintf(bt + bp, sizeof(bt) - bp, "%s%u", b ? "/" : "",
                                   (unsigned)(g_enc_band_ticks[b] / g_enc_frames_mt / S5II_TICKS_PER_US / 100U));
        lantern_log_printf("RAWENC: %u frames on %u cores (cpu 0x%x/0x%x/0x%x), band time %s (x0.1 ms)\n",
                           (unsigned)g_enc_frames_mt, (unsigned)nb,
                           (unsigned)g_enc_band_cpu[0], (unsigned)g_enc_band_cpu[1], (unsigned)g_enc_band_cpu[2],
                           bt);
    }
    if (q_top >= 0) {
        lantern_log_printf("RAWREC: AUTO quality frames LOG9 %u, LOG8 %u, LOG7 %u, LOG6 %u (%u step%s down)\n",
                           (unsigned)q_frames[0], (unsigned)q_frames[1], (unsigned)q_frames[2], (unsigned)q_frames[3],
                           (unsigned)q_downs, q_downs == 1U ? "" : "s");
    }
    g_txt_enc_cores = (uint8_t)enc_cores;
    g_txt_auto_q    = q_top >= 0 ? 1U : 0U;
    memcpy(g_txt_q_frames, q_frames, sizeof(q_frames));

    /* Unconditionally stop audio capture BEFORE writing WAV sidecar! */
    if (audio_started) {
        kern_broker_audrec_stop();
    }

    /* Append S5EN end-of-clip footer and flush remaining bytes */
    uint64_t t_rec_end = lantern_cntvct();
    int frc = fd < 1 && res.stop_reason == 3U ? -5 : 0;
    if ((planes || scope) && fd >= 1) (void)aw_finish_plane(&aw);
    if (fd >= 1 && audio_started) {
        /* Everything still in the ring goes into the last segment. */
        for (int i = 0; i < 4096 && aw.io_err == 0; i++) {
            uint64_t r_before = __atomic_load_n(&g_aud_r, __ATOMIC_ACQUIRE);
            uint64_t n = aud_drain(&aw, &ad, true);
            logical_bytes += n;
            if (n == 0ULL && __atomic_load_n(&g_aud_r, __ATOMIC_ACQUIRE) == r_before &&
                __atomic_load_n(&g_aud_gap_bytes, __ATOMIC_ACQUIRE) == 0ULL)
                break;
        }
    }
    if (fd >= 1) {
        s5rv_end_hdr_t ehdr;
        memset(&ehdr, 0, sizeof(ehdr));
        ehdr.magic        = S5RV_END_MAGIC;
        ehdr.frame_count  = seg_frames;
        ehdr.total_bytes  = logical_bytes;
        ehdr.end_ticks    = t_rec_end;
        ehdr.dropped      = dropped;
        ehdr.footer_crc32 = s5rv_crc32(&ehdr, offsetof(s5rv_end_hdr_t, footer_crc32));

        if (aw.io_err == 0) {
            (void)aw_append(&aw, &ehdr, sizeof(ehdr));
            logical_bytes += sizeof(ehdr);
        }
        frc = aw_finish(&aw);
        if (frc && fd == RAW_SSD_FD && kern_ssd_rtos_mounted()) kern_exfat_fail_raw(frc);
        int crc = clip_close(fd);
        if (frc == 0 && crc != 0) frc = crc;
        total_all_bytes += aw.total_written;
    }
    if (wide && cfg->usb_ssd && kern_ssd_rtos_mounted() && frames && res.stop_reason != 4)
        ssd_stage(frc ? "CLOSE_FAILED" : "CLOSED", frc);
    if (frc != 0) res.stop_reason = 3U;
    if (res.stop_reason == 3U && !frc) frc = -5;
    /* exFAT has no 4 GiB file limit; FAT32 (cards up to 32 GB) does. */
    bool fat32_stop = !cfg->usb_ssd && res.stop_reason == 3U && split_limit == S5RV_SPLIT_NEVER &&
                      logical_bytes + 8ULL * 1048576ULL >= 0x100000000ULL;
    if (fat32_stop)
        lantern_log_printf("RAWREC: write failed at %llu B, the 4 GiB FAT32 limit: turn SPLIT on for this card\n",
                           (unsigned long long)logical_bytes);

    /* Audio went into S5AU chunks in the clip as it was captured. */
    uint32_t ahits   = __atomic_load_n(&g_aud_cb_hits, __ATOMIC_ACQUIRE);
    uint32_t aover   = __atomic_load_n(&g_aud_overflow, __ATOMIC_ACQUIRE);
    if (audio_started && aover > 0U) {
        lantern_log_printf("RAWREC: audio ring ran over (%u B): %u blocks lost, gaps are marked in the clip\n",
                           (unsigned)aud_cap, (unsigned)aover);
    }
    g_aud_pcm_buf    = NULL;
    g_aud_pcm_cap    = 0U;
    res.audio_cb_hits = ahits;
    res.audio_bytes   = (ad.payload_bytes > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)ad.payload_bytes;
    g_txt_audio_chunks = ad.chunks - seg_audio_chunks0;
    g_txt_audio_4ch    = ad.four_ch ? 1U : 0U;
    if (audio_started) {
        lantern_log_printf("RAWREC: audio %u chunks, %u B PCM (%u.%03u s) in the clip, %u blocks\n",
                           (unsigned)ad.chunks, (unsigned)res.audio_bytes,
                           (unsigned)(ad.next_sample / 48000ULL),
                           (unsigned)((ad.next_sample % 48000ULL) / 48ULL), (unsigned)ahits);
    }

    uint64_t total_ticks = (t_rec_end > t_rec_start) ? (t_rec_end - t_rec_start) : 1ULL;
    uint64_t cap_ticks   = (frames >= 2U && last_frame_ticks > first_frame_ticks)
                               ? (last_frame_ticks - first_frame_ticks) : total_ticks;
    if (s5rv_cadence_resolve(&cadence, S5II_CNTVCT_HZ, &fps_num, &fps_den))
        sensor_hz_x100 = (fps_num * 100U + fps_den / 2U) / fps_den;
    res.fps_num = fps_num;
    res.fps_den = fps_den;
    res.sensor_hz_x100 = sensor_hz_x100;
    res.frames_recorded = frames;
    res.frames_dropped  = dropped;
    res.duration_ms     = (uint32_t)(total_ticks / S5II_TICKS_PER_MS);
    res.fps_x10         = (frames >= 2U)
                              ? measured_fps10(frames - 1U, cap_ticks)
                              : measured_fps10(frames, total_ticks);
    res.avg_enc_us       = frames ? (uint32_t)(sum_enc_us / frames) : 0U;
    res.max_enc_us       = max_enc_us;
    res.sd_mbps_x10      = (uint32_t)((total_all_bytes * 240ULL) / total_ticks);
    res.sd_wait_ms       = (uint32_t)(aw.sd_wait_ticks / S5II_TICKS_PER_MS);
    res.total_bytes      = total_all_bytes;
    res.clip_pct_x10     = last_clip_pct_x10;
    res.segments_written = (uint8_t)(seg_idx + 1U);

    uint64_t seg_ticks = (t_rec_end > t_seg_start) ? (t_rec_end - t_seg_start) : 1ULL;
    /* A failed rollover already closed and reported the last real segment. */
    if (fd >= 1) {
        write_clip_sidecar_txt(txt_req, res.clip_path, cfg,
                               res.width_px, res.height_lines,
                               seg_frames, dropped,
                               (uint32_t)(seg_ticks / S5II_TICKS_PER_MS), res.fps_x10,
                               sensor_hz_x100, fps_num, fps_den,
                               res.avg_enc_us, res.max_enc_us,
                               aw.total_written, (uint32_t)((aw.total_written * 240ULL) / seg_ticks),
                               res.sd_wait_ms, overruns,
                               last_clip_pct_x10, seg_idx,
                               t_seg_start, seg_first_ticks, t_rec_end, res.stop_reason,
                               res.wav_path, res.audio_bytes, res.audio_cb_hits,
                               res.txt_path, sizeof(res.txt_path));
    }

    snprintf(res.detail, sizeof(res.detail), "%s %uF %u.%ufps %u.%uMB/s S%u -> RAW%03u",
             s5rv_codec_name((s5rv_codec_t)cfg->codec_id),
             (unsigned)res.frames_recorded,
             (unsigned)(res.fps_x10 / 10U), (unsigned)(res.fps_x10 % 10U),
             (unsigned)(res.sd_mbps_x10 / 10U), (unsigned)(res.sd_mbps_x10 % 10U),
             (unsigned)res.segments_written,
             (unsigned)clip_idx);
    if (frc != 0)
        snprintf(res.detail, sizeof(res.detail), "%s recording failed rc=%d", cfg->usb_ssd ? "SSD" : "SD", frc);
    if (res.stop_reason == 4U) {
        snprintf(res.detail, sizeof(res.detail), replay_failed ? "6K RCM stopped at %uF. Check LBLOG." :
                 "SEN sync/seam lost at %uF. Run SEN DUAL.", (unsigned)frames);
        frc = -22;
    }
    if (fat32_stop)
        snprintf(res.detail, sizeof(res.detail), "Stopped at 4 GB (FAT32 card): turn SPLIT on");
    lantern_log_printf("RAWREC: %s (sensor=%u.%02uHz clip=%u.%u%%)\n",
                       res.detail, (unsigned)(sensor_hz_x100 / 100U), (unsigned)(sensor_hz_x100 % 100U),
                       (unsigned)(last_clip_pct_x10 / 10U), (unsigned)(last_clip_pct_x10 % 10U));
    write_take_log(clip_idx);
    kern_log_flush_sd(true);
    if (out) *out = res;
    return frc;
}

/* Release the replay path even on file-open, split, or early preflight errors. */
int kern_raw_record(const lantern_raw_rec_cfg_t *cfg, lantern_raw_rec_result_t *out,
                    lantern_raw_rec_cb_t cb, void *cb_ctx)
{
    g_txt_date_time[0]  = '\0';
    g_txt_tc_start[0]   = '\0';
    g_txt_temp_start_dc = 0U;
    g_txt_temp_max_dc   = 0U;
    g_txt_soc_max_dc    = 0U;
    g_txt_fan_state     = 0U;
    (void)kern_rtc_dos_timestamp(NULL, g_txt_date_time, sizeof(g_txt_date_time));
    memset(&g_raw_first_lock, 0, sizeof(g_raw_first_lock));
    g_raw_tc_mode  = cfg ? cfg->tc_mode : 0U;
    g_raw_ltc_mute = cfg ? cfg->ltc_mute : 0U;
    g_raw_tod_hh = g_raw_tod_mm = g_raw_tod_ss = 0U;
    if (strlen(g_txt_date_time) >= 19U) {
        g_raw_tod_hh = (uint8_t)((g_txt_date_time[11] - '0') * 10 + (g_txt_date_time[12] - '0'));
        g_raw_tod_mm = (uint8_t)((g_txt_date_time[14] - '0') * 10 + (g_txt_date_time[15] - '0'));
        g_raw_tod_ss = (uint8_t)((g_txt_date_time[17] - '0') * 10 + (g_txt_date_time[18] - '0'));
    }
    if (g_raw_tc_mode == LRAW_TC_TOD && g_txt_date_time[0]) {
        snprintf(g_txt_tc_start, sizeof(g_txt_tc_start), "%02u:%02u:%02u:00",
                 (unsigned)g_raw_tod_hh, (unsigned)g_raw_tod_mm, (unsigned)g_raw_tod_ss);
    } else if (g_raw_tc_mode == LRAW_TC_LTC_JAM && kern_ltc_jam_valid()) {
        uint8_t jh, jm, js, jf, jdf;
        if (kern_ltc_jam_now(lantern_cntvct(), S5II_CNTVCT_HZ, &jh, &jm, &js, &jf, &jdf))
            snprintf(g_txt_tc_start, sizeof(g_txt_tc_start), "%02u:%02u:%02u%c%02u",
                     (unsigned)jh, (unsigned)jm, (unsigned)js, jdf ? ';' : ':', (unsigned)jf);
    } else if (g_raw_tc_mode == LRAW_TC_REC_RUN) {
        snprintf(g_txt_tc_start, sizeof(g_txt_tc_start), "00:00:00:00");
    }
    {
        kern_audio_dsp_cfg_t acfg;
        memset(&acfg, 0, sizeof(acfg));
        if (cfg && cfg->aud_fx_en) {
            acfg.enabled   = 1U;
            acfg.gate_mode = cfg->aud_gate;
            acfg.eq_lo_db  = cfg->aud_eq_lo;
            acfg.eq_mid_db = cfg->aud_eq_mid;
            acfg.eq_hi_db  = cfg->aud_eq_hi;
            acfg.comp_mode = cfg->aud_comp;
            acfg.norm_mode = cfg->aud_norm;
        }
        kern_audio_dsp_init(&g_raw_aud_dsp, &acfg, S5RV_AUDIO_RATE_HZ, 0);
    }
    {
        uint16_t bdc = 0U, sdc = 0U;
        uint32_t fst = 0U;
        if (kern_thermal_read(&bdc, &sdc, &fst)) {
            g_txt_temp_start_dc = bdc;
            g_txt_temp_max_dc   = bdc;
            g_txt_soc_max_dc    = sdc;
            g_txt_fan_state     = fst;
        }
    }
    bool fan_boosted = false;
    if (cfg && cfg->fan_boost) {
        fan_boosted = kern_fan_boost_set(true);
        lantern_log_printf("THERM: fan boost FAST requested -> %s (start=%u.%uC soc=%u.%uC)\n",
                           fan_boosted ? "ok" : "unavailable",
                           (unsigned)(g_txt_temp_start_dc / 10U), (unsigned)(g_txt_temp_start_dc % 10U),
                           (unsigned)(g_txt_soc_max_dc / 10U), (unsigned)(g_txt_soc_max_dc % 10U));
    }
    int rc = raw_record_impl(cfg, out, cb, cb_ctx);
    if (fan_boosted) {
        (void)kern_fan_boost_set(false);
        lantern_log_printf("THERM: fan restored to NORMAL (max=%u.%uC soc_max=%u.%uC)\n",
                           (unsigned)(g_txt_temp_max_dc / 10U), (unsigned)(g_txt_temp_max_dc % 10U),
                           (unsigned)(g_txt_soc_max_dc / 10U), (unsigned)(g_txt_soc_max_dc % 10U));
    }
    if (cfg && cfg->tap_source == S5RV_TAP_SEN_1X1 &&
        (cfg->codec_id == S5RV_CODEC_RCM12 || s5rv_is_gm(cfg->codec_id))) {
        kern_ssd_set_rcm_arena(NULL, 0);
        int release = kern_rcm_scope_close();
        kern_log_flush_sd(true);
        if (release) {
            if (out) {
                out->stop_reason = 4;
                snprintf(out->detail, sizeof(out->detail), "RCM restore error %d", release);
            }
            return -5;
        }
    }
    return rc;
}
