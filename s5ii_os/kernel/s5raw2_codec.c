/*
 * Lumix Lightbulb OS & Studio — Portable C99 S5RAW 2 Bayer Codec (s5raw2_codec.c)
 *
 * Strictly freestanding C99, 0 FP/NEON, 0 malloc, 0 LSE, -mstrict-align safe.
 * Implements:
 *   - S5RV_CODEC_LOSSLESS10 (9)  : Bit-exact 10-bit (px >> 6) MED + adaptive Rice
 *   - S5RV_CODEC_S5R2_LL12  (10) : Bit-exact 12-bit (px >> 4) MED + adaptive Rice
 *   - S5RV_CODEC_S5R2_HQ    (11) : Noise-matched 0.75 sigma (~5:1)
 *   - S5RV_CODEC_S5R2_STD   (12) : Noise-matched 1.00 sigma (~6:1, V60 Open Gate)
 *   - S5RV_CODEC_S5R2_CMP   (13) : Noise-matched 1.50 sigma (~7:1, V60/V30 Wide)
 *   - S5RV_CODEC_S5R2_V30   (14) : Noise-matched 2.00 sigma (~8:1, V30 Open Gate)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "s5raw2_codec.h"

#if !defined(LANTERN_HOST_TEST) && !defined(LB_STUDIO_BUILD)
extern void kern_raw_keepalive_tick(void);
#endif

/* Smooth 16-step k ladder (milli-sigma) from 0.50s to 3.00s for smooth AUTO rate control */
const uint16_t s5r2_k_ladder[S5R2_K_STEPS] = {
    500U,  600U,  750U,  850U,
    1000U, 1150U, 1300U, 1500U,
    1700U, 1900U, 2000U, 2200U,
    2400U, 2600U, 2800U, 3000U
};

/* Precomputed encode LUTs for each k step (16 * 4096 * 2 B = 128 KiB static BSS).
 * Only the active k step's 8 KiB LUT stays hot in L1 cache during recording. */
static uint16_t g_s5r2_enc[S5R2_K_STEPS][4096];
static uint16_t g_s5r2_dec[S5R2_K_STEPS][1024];
static uint16_t g_s5r2_ncodes[S5R2_K_STEPS];
static uint8_t  g_s5r2_bits[S5R2_K_STEPS];
static uint8_t  g_s5r2_hlut[4096]; /* 16-bin perceptual exposure histogram LUT */
static bool     g_s5r2_inited = false;

static uint32_t isqrt_u64(uint64_t x)
{
    if (x == 0ULL) return 0U;
    uint64_t r = 0ULL;
    uint64_t bit = 1ULL << 62;
    while (bit > x) bit >>= 2;
    while (bit != 0ULL) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

static uint8_t bits_needed_u32(uint32_t max_val)
{
    uint8_t b = 1U;
    while (b < 12U && ((1U << b) - 1U) < max_val) b++;
    return b;
}

/* S5 II measured 12-bit noise model (S5RAW2_SPECS.md §3.4):
 *   sigma^2(v) = 1.13 + 0.194 * max(0, v - 32)   (12-bit DN)
 * Returns sigma * 64 in pure integer math. */
static uint32_t s5m2_sigma_x64(uint32_t v12)
{
    uint32_t sig = (v12 > 32U) ? (v12 - 32U) : 0U;
    /* (1.13 + 0.194 * sig) * 4096 = (113 * 4096 + 194 * 4096 * sig) / 100 */
    uint64_t var_x4096 = (113ULL * 4096ULL + 194ULL * 4096ULL * (uint64_t)sig + 50ULL) / 100ULL;
    uint32_t s = isqrt_u64(var_x4096);
    return (s < 64U) ? 64U : s;
}

uint32_t s5r2_build_noise_lut(uint16_t k_x1000,
                              uint16_t *enc_out,
                              uint16_t *dec_out,
                              uint8_t  *code_bits_out)
{
    if (k_x1000 < 250U) k_x1000 = 250U;
    if (k_x1000 > 4000U) k_x1000 = 4000U;

    uint32_t code = 0U;
    uint32_t pos  = 0U;
    while (pos < 4096U && code < 1023U) {
        uint32_t sig_x64 = s5m2_sigma_x64(pos);
        /* step = round(k * sigma) = (k_x1000 * sig_x64 + 32000) / 64000 */
        uint32_t step = (uint32_t)(((uint64_t)k_x1000 * (uint64_t)sig_x64 + 32000ULL) / 64000ULL);
        if (step < 1U) step = 1U;
        uint32_t end = pos + step;
        if (end > 4096U) end = 4096U;
        if (enc_out) {
            for (uint32_t v = pos; v < end; v++) enc_out[v] = (uint16_t)code;
        }
        if (dec_out) {
            uint32_t rec = pos + ((end - pos) >> 1);
            if (rec > 4095U) rec = 4095U;
            dec_out[code] = (uint16_t)rec;
        }
        code++;
        pos = end;
    }
    if (pos < 4096U) {
        /* Tail clamp if k < 0.35s ever hits 1023 codes */
        if (enc_out) {
            for (uint32_t v = pos; v < 4096U; v++) enc_out[v] = (uint16_t)code;
        }
        if (dec_out) {
            uint32_t rec = pos + ((4096U - pos) >> 1);
            dec_out[code] = (uint16_t)(rec > 4095U ? 4095U : rec);
        }
        code++;
    }
    if (dec_out) {
        for (uint32_t c = code; c < 1024U; c++) dec_out[c] = 4095U;
    }
    uint8_t cb = bits_needed_u32(code > 0U ? (code - 1U) : 1U);
    if (cb < 6U) cb = 6U;
    if (code_bits_out) *code_bits_out = cb;
    return code;
}

static int find_k_step(uint16_t k_x1000)
{
    int best = 0;
    uint32_t best_d = 0xFFFFFFFFU;
    for (int i = 0; i < (int)S5R2_K_STEPS; i++) {
        uint32_t d = (k_x1000 > s5r2_k_ladder[i])
                         ? (uint32_t)(k_x1000 - s5r2_k_ladder[i])
                         : (uint32_t)(s5r2_k_ladder[i] - k_x1000);
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}

void s5r2_codec_init(void)
{
    if (g_s5r2_inited) return;
    for (uint32_t i = 0; i < S5R2_K_STEPS; i++) {
        uint8_t cb = 8U;
        uint32_t nc = s5r2_build_noise_lut(s5r2_k_ladder[i], g_s5r2_enc[i], g_s5r2_dec[i], &cb);
        g_s5r2_ncodes[i] = (uint16_t)nc;
        g_s5r2_bits[i]   = cb;
    }
    /* Perceptual 16-bin histogram mapping (matches LOG6 >> 2 bins) */
    static const uint16_t k_ends[5] = { 64U, 256U, 512U, 1536U, 4096U };
    static const uint8_t  k_sh[5]   = {  3U,   4U,   5U,    6U,    7U };
    uint32_t code = 0U, pos = 0U;
    for (size_t s = 0; s < 5U; s++) {
        for (uint32_t v = pos; v < k_ends[s]; v++) {
            uint32_t c6 = code + ((v - pos) >> k_sh[s]);
            if (c6 > 63U) c6 = 63U;
            g_s5r2_hlut[v] = (uint8_t)(c6 >> 2);
        }
        code += (k_ends[s] - pos) >> k_sh[s];
        pos = k_ends[s];
    }
    g_s5r2_inited = true;
}

bool s5r2_codec_is_s5r2(s5rv_codec_t codec)
{
    return codec == S5RV_CODEC_LOSSLESS10 ||
           codec == S5RV_CODEC_S5R2_LL12  ||
           codec == S5RV_CODEC_S5R2_HQ    ||
           codec == S5RV_CODEC_S5R2_STD   ||
           codec == S5RV_CODEC_S5R2_CMP   ||
           codec == S5RV_CODEC_S5R2_V30;
}

uint16_t s5r2_default_k_x1000(s5rv_codec_t codec)
{
    switch (codec) {
        case S5RV_CODEC_S5R2_HQ:  return 750U;
        case S5RV_CODEC_S5R2_STD: return 1000U;
        case S5RV_CODEC_S5R2_CMP: return 1500U;
        case S5RV_CODEC_S5R2_V30: return 2000U;
        default:                  return 0U; /* lossless */
    }
}

static uint8_t worst_bits_for_codec(s5rv_codec_t codec)
{
    switch (codec) {
        case S5RV_CODEC_LOSSLESS10: return 10U;
        case S5RV_CODEC_S5R2_LL12:  return 12U;
        case S5RV_CODEC_S5R2_HQ:    return 10U; /* allows AUTO down to 0.50s if needed */
        case S5RV_CODEC_S5R2_STD:   return 9U;
        case S5RV_CODEC_S5R2_CMP:   return 8U;
        case S5RV_CODEC_S5R2_V30:   return 8U;
        default:                    return 12U;
    }
}

size_t s5r2_codec_row_bound(s5rv_codec_t codec, uint32_t width)
{
    if (!s5r2_codec_is_s5r2(codec) || width < 16U || (width & 1U)) return 0U;
    /* Worst case per row: raw packed code_bits + amortized 16 B slice header + 8 B pad */
    size_t bits = worst_bits_for_codec(codec);
    return ((size_t)width * bits + 7U) / 8U + 16U;
}

size_t s5r2_codec_bound(s5rv_codec_t codec, uint32_t width, uint32_t height)
{
    if (!s5r2_codec_is_s5r2(codec) || width < 16U || height < 2U || (width & 1U) || (height & 1U))
        return 0U;
    size_t nslices = ((size_t)height + S5R2_SLICE_ROWS - 1U) / S5R2_SLICE_ROWS;
    size_t bits = worst_bits_for_codec(codec);
    size_t raw_payload = ((size_t)width * (size_t)height * bits + 7U) / 8U;
    return nslices * (sizeof(s5r2_slice_hdr_t) + 16U) + raw_payload + 64U;
}

/* ---------- Little-endian header helpers (-mstrict-align safe) ---------- */
static inline void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}
static inline void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}
static inline uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}
static inline uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_slice_hdr(uint8_t *dst, const s5r2_slice_hdr_t *h)
{
    wr_le32(dst + 0,  h->magic);
    wr_le16(dst + 4,  h->rows);
    wr_le16(dst + 6,  h->k_x1000);
    dst[8] = h->code_bits;
    dst[9] = h->flags;
    wr_le16(dst + 10, h->max_code);
    wr_le32(dst + 12, h->payload_bytes);
}

static void read_slice_hdr(const uint8_t *src, s5r2_slice_hdr_t *h)
{
    h->magic         = rd_le32(src + 0);
    h->rows          = rd_le16(src + 4);
    h->k_x1000       = rd_le16(src + 6);
    h->code_bits     = src[8];
    h->flags         = src[9];
    h->max_code      = rd_le16(src + 10);
    h->payload_bytes = rd_le32(src + 12);
}

/* ---------- Context-Adaptive Golomb-Rice Engine ---------- */
#define S5R2_Q_LIMIT  12U   /* bounded escape: 12 zeros + 1 + code_bits <= 25 bits */
#define S5R2_N_CTX    4U    /* 4 gradient contexts per CFA plane */
#define S5R2_MAX_W    4096U

typedef struct {
    uint32_t A;
    uint32_t N;
} s5r2_ctx_t;

static inline uint32_t rice_k_from_ctx(const s5r2_ctx_t *c, uint32_t max_k)
{
    /* Optimal Golomb-Rice k for zigzagged residual u (mean ~2*E[|e|]):
     * target 2^k ~ 0.75 * (A / N) -> smallest k where (N << k) >= (3*A)/4. */
    uint32_t thr = (c->A * 3U) >> 2;
    if (thr <= c->N) return 0U;
    int32_t sh = __builtin_clz(c->N) - __builtin_clz(thr);
    uint32_t k = (sh > 0) ? (uint32_t)sh : 0U;
    if ((c->N << k) < thr) k++;
    return (k > max_k) ? max_k : k;
}

static inline void ctx_update(s5r2_ctx_t *c, uint32_t u)
{
    c->A += u;
    c->N += 1U;
    if (c->N >= 64U) {
        c->A = (c->A >> 1) + 1U;
        c->N >>= 1;
    }
}

static inline uint32_t grad_to_ctx(int32_t g)
{
    /* 4 fast branchless thresholds separating smooth / mild / textured / edge */
    if (g <= 2)  return 0U;
    if (g <= 8)  return 1U;
    if (g <= 28) return 2U;
    return 3U;
}

static inline int32_t med_predict(int32_t a, int32_t b, int32_t c)
{
    int32_t mn = (a < b) ? a : b;
    int32_t mx = (a > b) ? a : b;
    if (c >= mx) return mn;
    if (c <= mn) return mx;
    return a + b - c;
}

static inline int32_t iabs32(int32_t x)
{
    return (x < 0) ? -x : x;
}

/* Pack raw code_bits symbols directly for worst-case escape (guaranteed never to expand) */
static size_t encode_slice_raw_packed(const uint16_t *src_u16, uint32_t width,
                                      uint32_t y0, uint32_t rows,
                                      uint32_t row_stride_bytes,
                                      uint8_t shift_in,
                                      const uint16_t *lut,
                                      uint8_t code_bits,
                                      uint8_t *dst, size_t dst_cap)
{
    size_t need = ((size_t)width * (size_t)rows * (size_t)code_bits + 7U) / 8U;
    if (need > dst_cap) return 0U;
    uint8_t *p = dst;
    uint64_t acc = 0ULL;
    uint32_t nbits = 0U;
    for (uint32_t ry = 0; ry < rows; ry++) {
        const uint16_t *row = (const uint16_t *)((const uint8_t *)src_u16 + (size_t)(y0 + ry) * row_stride_bytes);
        for (uint32_t x = 0; x < width; x++) {
            uint32_t sym = lut ? (uint32_t)lut[row[x] >> 4] : (uint32_t)(row[x] >> shift_in);
            acc |= ((uint64_t)sym << nbits);
            nbits += code_bits;
            while (nbits >= 32U) {
                wr_le32(p, (uint32_t)acc);
                p += 4U;
                acc >>= 32;
                nbits -= 32U;
            }
        }
    }
    while (nbits >= 8U) {
        *p++ = (uint8_t)(acc & 0xFFU);
        acc >>= 8;
        nbits -= 8U;
    }
    if (nbits > 0U) {
        *p++ = (uint8_t)(acc & 0xFFU);
    }
    return (size_t)(p - dst);
}

#define S5R2_PUT_BITS(val, nb) do { \
    acc |= ((uint64_t)(val) << nbits); \
    nbits += (nb); \
    if (nbits >= 32U) { \
        if (p + 4U > p_limit) { overflow = true; break; } \
        uint32_t _w = (uint32_t)acc; \
        p[0] = (uint8_t)(_w); \
        p[1] = (uint8_t)(_w >> 8); \
        p[2] = (uint8_t)(_w >> 16); \
        p[3] = (uint8_t)(_w >> 24); \
        p += 4U; \
        acc >>= 32; \
        nbits -= 32U; \
    } \
} while (0)

size_t s5r2_encode_rows(s5rv_codec_t codec,
                        uint16_t k_override_x1000,
                        const uint16_t *src_u16, uint32_t width,
                        uint32_t y0, uint32_t y1,
                        uint32_t row_stride_bytes,
                        uint8_t *out, size_t out_cap,
                        s5rv_exposure_stats_t *stats_out,
                        bool keepalive)
{
    if (!g_s5r2_inited) s5r2_codec_init();
    if (!src_u16 || !out || !s5r2_codec_is_s5r2(codec)) return 0U;
    if (width < 16U || width > S5R2_MAX_W || (width & 1U) || y1 <= y0 || (y0 & 1U) || (y1 & 1U)) return 0U;
    if (row_stride_bytes < width * 2U) return 0U;

    const uint16_t *lut = NULL;
    uint8_t  shift_in   = 4U;
    uint8_t  code_bits  = 12U;
    uint16_t max_code   = 4095U;
    uint16_t k_x1000    = 0U;
    uint8_t  base_flags = 0U;

    if (codec == S5RV_CODEC_LOSSLESS10) {
        shift_in   = 6U;
        code_bits  = 10U;
        max_code   = 1023U;
        k_x1000    = 0U;
        base_flags = S5R2_SLICE_FLAG_10B_LIN;
    } else if (codec == S5RV_CODEC_S5R2_LL12) {
        shift_in   = 4U;
        code_bits  = 12U;
        max_code   = 4095U;
        k_x1000    = 0U;
        base_flags = 0U;
    } else {
        uint16_t req_k = (k_override_x1000 > 0U) ? k_override_x1000 : s5r2_default_k_x1000(codec);
        int idx = find_k_step(req_k);
        k_x1000    = s5r2_k_ladder[idx];
        lut        = g_s5r2_enc[idx];
        code_bits  = g_s5r2_bits[idx];
        max_code   = (uint16_t)(g_s5r2_ncodes[idx] - 1U);
        base_flags = S5R2_SLICE_FLAG_NOISE_V1;
    }

    const uint32_t max_k = (code_bits > 1U) ? (uint32_t)(code_bits - 1U) : 1U;
    const int32_t  init_val = (int32_t)(max_code >> 2); /* near dark/mid */

    uint32_t s_hist[16];
    uint32_t s_samples = 0U, s_clipped = 0U, s_peak = 0U;
    if (stats_out) memset(s_hist, 0, sizeof(s_hist));

    /* Two previous rows of quantized symbols (even-row plane & odd-row plane):
     * 2 * 4096 * 2 B = 16 KiB — fits cleanly inside 64 KiB thread stack (Wait: camera worker
     * stack sstksz = 0x4000 = 16 KiB!! NEVER allocate 16 KiB on the camera stack!).
     * Instead, compute prev-row symbols directly from src_u16[-2*stride] on the fly (only
     * 4 bytes per pixel pair, zero stack blowup — total stack usage < 384 bytes!!). */
    (void)keepalive;
    size_t out_pos = 0U;

    for (uint32_t sy = y0; sy < y1; sy += S5R2_SLICE_ROWS) {
        uint32_t srows = y1 - sy;
        if (srows > S5R2_SLICE_ROWS) srows = S5R2_SLICE_ROWS;

        size_t raw_bytes = ((size_t)width * (size_t)srows * (size_t)code_bits + 7U) / 8U;
        if (out_pos + sizeof(s5r2_slice_hdr_t) + raw_bytes + 8U > out_cap) return 0U;

        uint8_t *hdr_dst = out + out_pos;
        uint8_t *pay_dst = hdr_dst + sizeof(s5r2_slice_hdr_t);
        uint8_t *p       = pay_dst;
        /* Stop Rice encoding immediately if it ever exceeds raw_bytes -> fall back to raw packed */
        uint8_t *p_limit = pay_dst + raw_bytes;
        uint64_t acc     = 0ULL;
        uint32_t nbits   = 0U;
        bool     overflow = false;

        /* 4 CFA channels (row_parity 0/1 x col_parity 0/1) x 4 gradient contexts = 16 contexts (128 B stack!) */
        s5r2_ctx_t ctx[4][S5R2_N_CTX];
        uint32_t init_A = (code_bits >= 11U) ? 64U : (code_bits >= 9U) ? 24U : 12U;
        for (uint32_t ch = 0; ch < 4U; ch++) {
            for (uint32_t g = 0; g < S5R2_N_CTX; g++) {
                ctx[ch][g].A = init_A;
                ctx[ch][g].N = 4U;
            }
        }

        for (uint32_t ry = 0; ry < srows && !overflow; ry++) {
            uint32_t y = sy + ry;
#if !defined(LANTERN_HOST_TEST) && !defined(LB_STUDIO_BUILD)
            if (keepalive && (y & 63U) == 63U) kern_raw_keepalive_tick();
#endif
            const uint16_t *row = (const uint16_t *)((const uint8_t *)src_u16 + (size_t)y * row_stride_bytes);
            const uint16_t *prow = (ry >= 2U)
                ? (const uint16_t *)((const uint8_t *)src_u16 + (size_t)(y - 2U) * row_stride_bytes)
                : NULL;
            const uint32_t rpar = ry & 1U;
            s5r2_ctx_t *ctx0 = ctx[rpar * 2U + 0U];
            s5r2_ctx_t *ctx1 = ctx[rpar * 2U + 1U];

            bool do_sample = (stats_out != NULL) && ((y & 3U) <= 1U);

            int32_t a0 = init_val, a1 = init_val;
            int32_t c0 = init_val, c1 = init_val;

            for (uint32_t x = 0; x < width; x += 2U) {
                if ((x & 31U) == 0U) {
                    __builtin_prefetch(row + x + 64U, 0, 0);
                    if (prow) __builtin_prefetch(prow + x + 64U, 0, 0);
                }

                uint32_t raw0 = row[x + 0U];
                uint32_t raw1 = row[x + 1U];

                if (do_sample && (x & 15U) == 0U) {
                    uint32_t sp12 = raw0 >> 4;
                    uint32_t sp2  = raw1 >> 4;
                    if (sp2 > sp12) sp12 = sp2;
                    s_hist[g_s5r2_hlut[sp12]]++;
                    s_samples++;
                    if (sp12 >= S5RV_CLIP_12B) s_clipped++;
                    if (sp12 > s_peak) s_peak = sp12;
                }

                int32_t v0, v1, b0, b1;
                if (lut) {
                    v0 = (int32_t)lut[raw0 >> 4];
                    v1 = (int32_t)lut[raw1 >> 4];
                    if (prow) {
                        b0 = (int32_t)lut[prow[x + 0U] >> 4];
                        b1 = (int32_t)lut[prow[x + 1U] >> 4];
                    } else {
                        b0 = a0;
                        b1 = a1;
                    }
                } else {
                    v0 = (int32_t)(raw0 >> shift_in);
                    v1 = (int32_t)(raw1 >> shift_in);
                    if (prow) {
                        b0 = (int32_t)(prow[x + 0U] >> shift_in);
                        b1 = (int32_t)(prow[x + 1U] >> shift_in);
                    } else {
                        b0 = a0;
                        b1 = a1;
                    }
                }

                /* --- Even column pixel (CFA color 0 of this row) --- */
                {
                    int32_t pred = (x == 0U) ? (prow ? b0 : init_val)
                                 : (prow ? med_predict(a0, b0, c0) : a0);
                    int32_t gval = prow ? (iabs32(b0 - c0) + iabs32(a0 - c0)) : iabs32(a0 - c0);
                    s5r2_ctx_t *st = &ctx0[grad_to_ctx(gval)];
                    uint32_t k = rice_k_from_ctx(st, max_k);
                    int32_t err = v0 - pred;
                    uint32_t u = (uint32_t)((err << 1) ^ (err >> 31));
                    uint32_t q = u >> k;
                    if (q < S5R2_Q_LIMIT) {
                        uint32_t rem = u & ((1U << k) - 1U);
                        S5R2_PUT_BITS((1U << q) | (rem << (q + 1U)), q + 1U + k);
                    } else {
                        S5R2_PUT_BITS((1U << S5R2_Q_LIMIT) | ((uint32_t)v0 << (S5R2_Q_LIMIT + 1U)),
                                      (S5R2_Q_LIMIT + 1U) + code_bits);
                    }
                    ctx_update(st, u);
                    c0 = b0;
                    a0 = v0;
                }
                if (overflow) break;

                /* --- Odd column pixel (CFA color 1 of this row) --- */
                {
                    int32_t pred = (x == 0U) ? (prow ? b1 : init_val)
                                 : (prow ? med_predict(a1, b1, c1) : a1);
                    int32_t gval = prow ? (iabs32(b1 - c1) + iabs32(a1 - c1)) : iabs32(a1 - c1);
                    s5r2_ctx_t *st = &ctx1[grad_to_ctx(gval)];
                    uint32_t k = rice_k_from_ctx(st, max_k);
                    int32_t err = v1 - pred;
                    uint32_t u = (uint32_t)((err << 1) ^ (err >> 31));
                    uint32_t q = u >> k;
                    if (q < S5R2_Q_LIMIT) {
                        uint32_t rem = u & ((1U << k) - 1U);
                        S5R2_PUT_BITS((1U << q) | (rem << (q + 1U)), q + 1U + k);
                    } else {
                        S5R2_PUT_BITS((1U << S5R2_Q_LIMIT) | ((uint32_t)v1 << (S5R2_Q_LIMIT + 1U)),
                                      (S5R2_Q_LIMIT + 1U) + code_bits);
                    }
                    ctx_update(st, u);
                    c1 = b1;
                    a1 = v1;
                }
            }
        }

        if (!overflow) {
            while (nbits >= 8U) {
                if (p >= p_limit) { overflow = true; break; }
                *p++ = (uint8_t)(acc & 0xFFU);
                acc >>= 8;
                nbits -= 8U;
            }
            if (!overflow && nbits > 0U) {
                if (p >= p_limit) overflow = true;
                else *p++ = (uint8_t)(acc & 0xFFU);
            }
        }

        s5r2_slice_hdr_t sh;
        sh.magic     = S5R2_SLICE_MAGIC;
        sh.rows      = (uint16_t)srows;
        sh.k_x1000   = k_x1000;
        sh.code_bits = code_bits;
        sh.max_code  = max_code;

        if (overflow) {
            /* Worst-case fallback: tightly packed raw symbols (NEVER expands past raw_bytes!) */
            size_t plen = encode_slice_raw_packed(src_u16, width, sy, srows, row_stride_bytes,
                                                  shift_in, lut, code_bits, pay_dst,
                                                  out_cap - out_pos - sizeof(s5r2_slice_hdr_t));
            if (plen == 0U) return 0U;
            sh.flags         = (uint8_t)(base_flags | S5R2_SLICE_FLAG_RAW);
            sh.payload_bytes = (uint32_t)plen;
            write_slice_hdr(hdr_dst, &sh);
            out_pos += sizeof(s5r2_slice_hdr_t) + plen;
        } else {
            size_t plen = (size_t)(p - pay_dst);
            sh.flags         = base_flags;
            sh.payload_bytes = (uint32_t)plen;
            write_slice_hdr(hdr_dst, &sh);
            out_pos += sizeof(s5r2_slice_hdr_t) + plen;
        }
    }

    if (stats_out) {
        memcpy(stats_out->hist16, s_hist, sizeof(s_hist));
        stats_out->sample_count  = s_samples;
        stats_out->clipped_count = s_clipped;
        stats_out->clip_pct_x10  = s_samples ? (uint16_t)(((uint64_t)s_clipped * 1000ULL) / s_samples) : 0U;
        stats_out->peak_12b      = (uint16_t)s_peak;
    }

    return out_pos;
}

/* ---------- Decoder (Slice Indexing + Parallel-Safe Slice Decode) ---------- */

int s5r2_index_slices(const uint8_t *in, size_t in_len,
                      uint32_t height,
                      s5r2_slice_info_t *slices_out, size_t slices_cap)
{
    if (!in || height < 2U || (height & 1U)) return -1;
    size_t pos = 0U;
    uint32_t y = 0U;
    int count = 0;

    while (y < height) {
        if (pos + sizeof(s5r2_slice_hdr_t) > in_len) return -2;
        s5r2_slice_hdr_t sh;
        read_slice_hdr(in + pos, &sh);
        if (sh.magic != S5R2_SLICE_MAGIC) return -3;
        if (sh.rows < 2U || (sh.rows & 1U) || sh.rows > S5R2_SLICE_ROWS || y + sh.rows > height) return -4;
        if (sh.code_bits < 6U || sh.code_bits > 12U) return -5;
        if (pos + sizeof(s5r2_slice_hdr_t) + sh.payload_bytes > in_len) return -6;
        if (slices_out && (size_t)count < slices_cap) {
            slices_out[count].offset = pos;
            slices_out[count].y0     = y;
            slices_out[count].hdr    = sh;
        }
        pos += sizeof(s5r2_slice_hdr_t) + sh.payload_bytes;
        y += sh.rows;
        count++;
    }
    if (slices_out && (size_t)count > slices_cap) return -7;
    return count;
}

typedef struct {
    const uint8_t *src;
    size_t         pos;
    size_t         len;
    uint64_t       acc;
    uint32_t       nbits;
} s5r2_br_t;

static inline void s5r2_br_refill(s5r2_br_t *r)
{
    while (r->nbits <= 56U && r->pos < r->len) {
        r->acc |= ((uint64_t)r->src[r->pos++] << r->nbits);
        r->nbits += 8U;
    }
}

static inline bool s5r2_br_get(s5r2_br_t *r, uint32_t k, uint32_t *out)
{
    if (k == 0U) { *out = 0U; return true; }
    if (r->nbits < k) {
        s5r2_br_refill(r);
        if (r->nbits < k) return false;
    }
    *out = (uint32_t)(r->acc & ((1ULL << k) - 1ULL));
    r->acc   >>= k;
    r->nbits -= k;
    return true;
}

static inline bool s5r2_decode_sym(s5r2_br_t *r, uint32_t k, uint32_t code_bits,
                                   int32_t pred, uint16_t max_code,
                                   int32_t *val_out, uint32_t *u_out)
{
    if (r->nbits < 32U) s5r2_br_refill(r);
    if (r->nbits == 0U) return false;

    /* Count trailing zeros (LSB-first unary prefix) */
    uint32_t avail = r->nbits;
    uint64_t low   = r->acc;
    uint32_t q;
    if (low == 0ULL) {
        q = avail;
    } else {
        q = (uint32_t)__builtin_ctzll(low);
    }

    if (q < S5R2_Q_LIMIT) {
        uint32_t need = q + 1U + k;
        if (r->nbits < need) {
            s5r2_br_refill(r);
            if (r->nbits < need) return false;
        }
        r->acc   >>= (q + 1U);
        r->nbits -= (q + 1U);
        uint32_t rem = (k > 0U) ? (uint32_t)(r->acc & ((1ULL << k) - 1ULL)) : 0U;
        r->acc   >>= k;
        r->nbits -= k;
        uint32_t u = (q << k) | rem;
        int32_t err = (int32_t)((u >> 1) ^ (0U - (u & 1U)));
        int32_t v = pred + err;
        if (v < 0 || v > (int32_t)max_code) return false;
        *val_out = v;
        *u_out   = u;
        return true;
    }

    if (q == S5R2_Q_LIMIT) {
        uint32_t need = (S5R2_Q_LIMIT + 1U) + code_bits;
        if (r->nbits < need) {
            s5r2_br_refill(r);
            if (r->nbits < need) return false;
        }
        r->acc   >>= (S5R2_Q_LIMIT + 1U);
        r->nbits -= (S5R2_Q_LIMIT + 1U);
        uint32_t v = (uint32_t)(r->acc & ((1ULL << code_bits) - 1ULL));
        r->acc   >>= code_bits;
        r->nbits -= code_bits;
        if (v > (uint32_t)max_code) return false;
        int32_t err = (int32_t)v - pred;
        *val_out = (int32_t)v;
        *u_out   = (uint32_t)((err << 1) ^ (err >> 31));
        return true;
    }

    return false;
}

int s5r2_decode_slice(const uint8_t *frame_in, size_t frame_len,
                      const s5r2_slice_info_t *sl,
                      uint16_t *dst_u16, uint32_t width)
{
    if (!g_s5r2_inited) s5r2_codec_init();
    if (!frame_in || !sl || !dst_u16 || width < 16U || width > S5R2_MAX_W || (width & 1U)) return -1;
    const s5r2_slice_hdr_t *sh = &sl->hdr;
    if (sl->offset + sizeof(s5r2_slice_hdr_t) + sh->payload_bytes > frame_len) return -2;

    const uint8_t *pay = frame_in + sl->offset + sizeof(s5r2_slice_hdr_t);
    const size_t   plen = sh->payload_bytes;
    const uint32_t srows = sh->rows;
    const uint32_t code_bits = sh->code_bits;
    const uint16_t max_code  = sh->max_code;
    const uint32_t max_k = (code_bits > 1U) ? (code_bits - 1U) : 1U;
    const int32_t  init_val = (int32_t)(max_code >> 2);

    /* Determine reconstruction map */
    const uint16_t *dec_lut = NULL;
    uint16_t custom_dec[1024];
    uint8_t  out_shift = 4U;

    if (sh->k_x1000 == 0U) {
        out_shift = (sh->flags & S5R2_SLICE_FLAG_10B_LIN) ? 6U : 4U;
    } else {
        int idx = find_k_step(sh->k_x1000);
        if (s5r2_k_ladder[idx] == sh->k_x1000) {
            dec_lut = g_s5r2_dec[idx];
        } else {
            (void)s5r2_build_noise_lut(sh->k_x1000, NULL, custom_dec, NULL);
            dec_lut = custom_dec;
        }
        out_shift = 4U;
    }

    s5r2_br_t br;
    br.src   = pay;
    br.pos   = 0U;
    br.len   = plen;
    br.acc   = 0ULL;
    br.nbits = 0U;

    if (sh->flags & S5R2_SLICE_FLAG_RAW) {
        for (uint32_t ry = 0; ry < srows; ry++) {
            uint16_t *drow = dst_u16 + (size_t)(sl->y0 + ry) * (size_t)width;
            for (uint32_t x = 0; x < width; x++) {
                uint32_t sym = 0U;
                if (!s5r2_br_get(&br, code_bits, &sym)) return -3;
                if (sym > max_code) sym = max_code;
                drow[x] = dec_lut ? (uint16_t)(dec_lut[sym] << 4) : (uint16_t)(sym << out_shift);
            }
        }
        return 0;
    }

    /* Decode quantized codes directly into dst_u16 first (zero heap, zero huge stack buffer!),
     * so row (ry - 2) is immediately available as raw codes for MED prediction, then expand
     * all symbols in-place to 16-bit linear at the end of the slice! */
    s5r2_ctx_t ctx[4][S5R2_N_CTX];
    uint32_t init_A = (code_bits >= 11U) ? 64U : (code_bits >= 9U) ? 24U : 12U;
    for (uint32_t ch = 0; ch < 4U; ch++) {
        for (uint32_t g = 0; g < S5R2_N_CTX; g++) {
            ctx[ch][g].A = init_A;
            ctx[ch][g].N = 4U;
        }
    }

    for (uint32_t ry = 0; ry < srows; ry++) {
        uint16_t *drow = dst_u16 + (size_t)(sl->y0 + ry) * (size_t)width;
        const uint16_t *prow = (ry >= 2U)
            ? (dst_u16 + (size_t)(sl->y0 + ry - 2U) * (size_t)width)
            : NULL;
        const uint32_t rpar = ry & 1U;
        s5r2_ctx_t *ctx0 = ctx[rpar * 2U + 0U];
        s5r2_ctx_t *ctx1 = ctx[rpar * 2U + 1U];

        int32_t a0 = init_val, a1 = init_val;
        int32_t c0 = init_val, c1 = init_val;

        for (uint32_t x = 0; x < width; x += 2U) {
            int32_t b0 = prow ? (int32_t)prow[x + 0U] : a0;
            int32_t b1 = prow ? (int32_t)prow[x + 1U] : a1;

            /* Even column */
            {
                int32_t pred = (x == 0U) ? (prow ? b0 : init_val)
                             : (prow ? med_predict(a0, b0, c0) : a0);
                int32_t gval = prow ? (iabs32(b0 - c0) + iabs32(a0 - c0)) : iabs32(a0 - c0);
                s5r2_ctx_t *st = &ctx0[grad_to_ctx(gval)];
                uint32_t k = rice_k_from_ctx(st, max_k);
                int32_t v0 = 0;
                uint32_t u0 = 0U;
                if (!s5r2_decode_sym(&br, k, code_bits, pred, max_code, &v0, &u0)) return -4;
                ctx_update(st, u0);
                drow[x + 0U] = (uint16_t)v0;
                c0 = b0;
                a0 = v0;
            }
            /* Odd column */
            {
                int32_t pred = (x == 0U) ? (prow ? b1 : init_val)
                             : (prow ? med_predict(a1, b1, c1) : a1);
                int32_t gval = prow ? (iabs32(b1 - c1) + iabs32(a1 - c1)) : iabs32(a1 - c1);
                s5r2_ctx_t *st = &ctx1[grad_to_ctx(gval)];
                uint32_t k = rice_k_from_ctx(st, max_k);
                int32_t v1 = 0;
                uint32_t u1 = 0U;
                if (!s5r2_decode_sym(&br, k, code_bits, pred, max_code, &v1, &u1)) return -5;
                ctx_update(st, u1);
                drow[x + 1U] = (uint16_t)v1;
                c1 = b1;
                a1 = v1;
            }
        }
    }

    /* Expand codes in-place to 16-bit linear */
    uint16_t *base = dst_u16 + (size_t)sl->y0 * (size_t)width;
    size_t n = (size_t)srows * (size_t)width;
    if (dec_lut) {
        for (size_t i = 0; i < n; i++) base[i] = (uint16_t)(dec_lut[base[i]] << 4);
    } else {
        for (size_t i = 0; i < n; i++) base[i] = (uint16_t)(base[i] << out_shift);
    }
    return 0;
}

int s5r2_decode_frame(const uint8_t *in, size_t in_len,
                      uint16_t *dst_u16, uint32_t width, uint32_t height)
{
    if (!g_s5r2_inited) s5r2_codec_init();
    s5r2_slice_info_t slices[128];
    int n = s5r2_index_slices(in, in_len, height, slices, 128U);
    if (n <= 0) return n ? n : -1;
    for (int i = 0; i < n; i++) {
        int rc = s5r2_decode_slice(in, in_len, &slices[i], dst_u16, width);
        if (rc != 0) return rc;
    }
    return 0;
}

uint16_t s5r2_white_level(s5rv_codec_t codec, uint16_t k_x1000)
{
    if (!g_s5r2_inited) s5r2_codec_init();
    if (codec == S5RV_CODEC_LOSSLESS10) {
        /* 3999 >> 2 = 999 in 10-bit -> 999 << 6 = 63936 */
        return (uint16_t)((3999U >> 2) << 6);
    }
    if (codec == S5RV_CODEC_S5R2_LL12 || k_x1000 == 0U) {
        return (uint16_t)(3999U << 4);
    }
    int idx = find_k_step(k_x1000);
    if (s5r2_k_ladder[idx] == k_x1000) {
        uint16_t c = g_s5r2_enc[idx][3999U];
        return (uint16_t)(g_s5r2_dec[idx][c] << 4);
    }
    uint16_t enc[4096], dec[1024];
    (void)s5r2_build_noise_lut(k_x1000, enc, dec, NULL);
    return (uint16_t)(dec[enc[3999U]] << 4);
}
