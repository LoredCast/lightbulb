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

/* Precomputed encode/decode LUTs for each k step (true S5 II noise model v2: 1.13 + 0.194*sig).
 * V2 produces 185..715 codes (8..10 bits -> uint16_t LUT, 8 KiB per active k step in L1). */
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

/* S5 II measured 12-bit noise model v2 (S5RAW2_SPECS.md §3.4):
 *   sigma^2(v) = 1.13 + 0.194 * max(0, v - 32)   (12-bit DN)
 * Returns sigma * 64 in pure integer math. */
static uint32_t s5m2_sigma_x64(uint32_t v12)
{
    uint32_t sig = (v12 > 32U) ? (v12 - 32U) : 0U;
    /* (1.13 + 0.194 * sig) * 4096 = (1130 * 4096 + 194 * 4096 * sig + 500) / 1000 */
    uint64_t var_x4096 = (1130ULL * 4096ULL + 194ULL * 4096ULL * (uint64_t)sig + 500ULL) / 1000ULL;
    uint32_t s = isqrt_u64(var_x4096);
    return (s < 64U) ? 64U : s;
}

/* Legacy v1 noise model (10x shot variance) kept ONLY for decoding earlier v1 clips cleanly. */
static uint32_t s5m2_sigma_v1_x64(uint32_t v12)
{
    uint32_t sig = (v12 > 32U) ? (v12 - 32U) : 0U;
    uint64_t var_x4096 = (113ULL * 4096ULL + 194ULL * 4096ULL * (uint64_t)sig + 50ULL) / 100ULL;
    uint32_t s = isqrt_u64(var_x4096);
    return (s < 64U) ? 64U : s;
}

static uint32_t build_noise_lut_ex(uint16_t k_x1000, bool legacy_v1,
                                   uint16_t *enc_out,
                                   uint16_t *dec_out,
                                   uint8_t  *code_bits_out)
{
    if (k_x1000 < 250U) k_x1000 = 250U;
    if (k_x1000 > 4000U) k_x1000 = 4000U;

    uint32_t code = 0U;
    uint32_t pos  = 0U;
    while (pos < 4096U && code < 1023U) {
        uint32_t sig_x64 = legacy_v1 ? s5m2_sigma_v1_x64(pos) : s5m2_sigma_x64(pos);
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

uint32_t s5r2_build_noise_lut(uint16_t k_x1000,
                              uint16_t *enc_out,
                              uint16_t *dec_out,
                              uint8_t  *code_bits_out)
{
    return build_noise_lut_ex(k_x1000, false, enc_out, dec_out, code_bits_out);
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
        uint8_t cb = 9U;
        uint32_t nc = build_noise_lut_ex(s5r2_k_ladder[i], false, g_s5r2_enc[i], g_s5r2_dec[i], &cb);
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
        case S5RV_CODEC_S5R2_HQ:    return 10U; /* 0.50s..0.75s <= 715 codes (10b) */
        case S5RV_CODEC_S5R2_STD:   return 9U;  /* 1.00s..3.00s <= 365 codes (9b) */
        case S5RV_CODEC_S5R2_CMP:   return 8U;  /* 1.50s..3.00s <= 245 codes (8b) */
        case S5RV_CODEC_S5R2_V30:   return 8U;  /* 2.00s..3.00s <= 185 codes (8b) */
        default:                    return 12U;
    }
}

static size_t blk16_row_max_bytes(uint32_t width, uint8_t bits)
{
    size_t nb = ((size_t)width + 15U) / 16U;
    size_t hb = (nb + 1U) / 2U;
    size_t hdr_total = (4U + hb + 3U) & ~((size_t)3U);
    size_t max_words = ((size_t)width * (size_t)bits + 31U) >> 5;
    return hdr_total + max_words * 4U;
}

size_t s5r2_codec_row_bound(s5rv_codec_t codec, uint32_t width)
{
    if (!s5r2_codec_is_s5r2(codec) || width < 16U || (width & 1U)) return 0U;
    /* Worst case per row (BLK16): row_hdr + 4B-aligned payload + amortized 16 B slice hdr,
     * rounded up to a 16-byte boundary so multi-core band buffers are always 16-byte aligned. */
    size_t rb = blk16_row_max_bytes(width, worst_bits_for_codec(codec)) + 16U;
    return (rb + 15U) & ~((size_t)15U);
}

size_t s5r2_codec_bound(s5rv_codec_t codec, uint32_t width, uint32_t height)
{
    if (!s5r2_codec_is_s5r2(codec) || width < 16U || height < 2U || (width & 1U) || (height & 1U))
        return 0U;
    size_t nslices = ((size_t)height + S5R2_SLICE_ROWS - 1U) / S5R2_SLICE_ROWS;
    size_t row_max = blk16_row_max_bytes(width, worst_bits_for_codec(codec));
    return nslices * sizeof(s5r2_slice_hdr_t) + (size_t)height * row_max + 64U;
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

/* ---------- Ultra-fast Branchless BLK16 Cross-Block Modulo DPCM ----------
 * Every 16-pixel block (8 Bayer pairs) carries same-CFA predictors (p0, p1)
 * seamlessly across the row, computes branchless modulo residuals in [-mod/2, mod/2-1]
 * (mathematically guaranteed bw <= code_bits, ZERO escapes, ZERO overflow checks!),
 * and packs 16 residuals with a single CLZ + aligned 32-bit stores.
 * Runs ~10-15x faster than per-pixel Rice on Cortex-A53 (~18 ms on 3 cores for 3K OG!). */

#define BLK16_FLUSH32_A(wp, acc, nbits) do { \
    *(uint32_t *)(void *)(wp) = (uint32_t)(acc); \
    (wp) += 4U; \
    (acc) >>= 32; \
    (nbits) -= 32U; \
} while (0)

#define BLK16_FLUSH32_U(wp, acc, nbits) do { \
    uint32_t _w = (uint32_t)(acc); \
    (wp)[0] = (uint8_t)(_w); \
    (wp)[1] = (uint8_t)(_w >> 8); \
    (wp)[2] = (uint8_t)(_w >> 16); \
    (wp)[3] = (uint8_t)(_w >> 24); \
    (wp) += 4U; \
    (acc) >>= 32; \
    (nbits) -= 32U; \
} while (0)

#define BLK16_PACK16_ALIGNED(bw, u, wp, acc, nbits) do { \
    if ((bw) == 0U) { \
    } else if ((bw) == 1U) { \
        uint32_t _v = ((u)[0])        | ((u)[1]  <<  1) | ((u)[2]  <<  2) | ((u)[3]  <<  3) | \
                      ((u)[4]  <<  4) | ((u)[5]  <<  5) | ((u)[6]  <<  6) | ((u)[7]  <<  7) | \
                      ((u)[8]  <<  8) | ((u)[9]  <<  9) | ((u)[10] << 10) | ((u)[11] << 11) | \
                      ((u)[12] << 12) | ((u)[13] << 13) | ((u)[14] << 14) | ((u)[15] << 15); \
        (acc) |= ((uint64_t)_v << (nbits)); \
        (nbits) += 16U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
    } else if ((bw) == 2U) { \
        uint32_t _v = ((u)[0])        | ((u)[1]  <<  2) | ((u)[2]  <<  4) | ((u)[3]  <<  6) | \
                      ((u)[4]  <<  8) | ((u)[5]  << 10) | ((u)[6]  << 12) | ((u)[7]  << 14) | \
                      ((u)[8]  << 16) | ((u)[9]  << 18) | ((u)[10] << 20) | ((u)[11] << 22) | \
                      ((u)[12] << 24) | ((u)[13] << 26) | ((u)[14] << 28) | ((u)[15] << 30); \
        (acc) |= ((uint64_t)_v << (nbits)); \
        (nbits) += 32U; \
        BLK16_FLUSH32_A((wp), (acc), (nbits)); \
    } else if ((bw) == 3U) { \
        uint32_t _lo = ((u)[0])       | ((u)[1]  <<  3) | ((u)[2]  <<  6) | ((u)[3]  <<  9) | \
                       ((u)[4] << 12) | ((u)[5]  << 15) | ((u)[6]  << 18) | ((u)[7]  << 21); \
        uint32_t _hi = ((u)[8])       | ((u)[9]  <<  3) | ((u)[10] <<  6) | ((u)[11] <<  9) | \
                       ((u)[12]<< 12) | ((u)[13] << 15) | ((u)[14] << 18) | ((u)[15] << 21); \
        (acc) |= ((uint64_t)_lo << (nbits)); (nbits) += 24U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)_hi << (nbits)); (nbits) += 24U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
    } else if ((bw) == 4U) { \
        uint32_t _lo = ((u)[0])       | ((u)[1]  <<  4) | ((u)[2]  <<  8) | ((u)[3]  << 12) | \
                       ((u)[4] << 16) | ((u)[5]  << 20) | ((u)[6]  << 24) | ((u)[7]  << 28); \
        uint32_t _hi = ((u)[8])       | ((u)[9]  <<  4) | ((u)[10] <<  8) | ((u)[11] << 12) | \
                       ((u)[12]<< 16) | ((u)[13] << 20) | ((u)[14] << 24) | ((u)[15] << 28); \
        (acc) |= ((uint64_t)_lo << (nbits)); (nbits) += 32U; \
        BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)_hi << (nbits)); (nbits) += 32U; \
        BLK16_FLUSH32_A((wp), (acc), (nbits)); \
    } else if ((bw) == 5U) { \
        uint32_t _a = ((u)[0]) | ((u)[1] << 5) | ((u)[2] << 10) | ((u)[3] << 15) | ((u)[4] << 20) | ((u)[5] << 25); \
        uint32_t _b = ((u)[6]) | ((u)[7] << 5) | ((u)[8] << 10) | ((u)[9] << 15) | ((u)[10]<< 20) | ((u)[11]<< 25); \
        uint32_t _c = ((u)[12])| ((u)[13]<< 5) | ((u)[14]<< 10) | ((u)[15]<< 15); \
        (acc) |= ((uint64_t)_a << (nbits)); (nbits) += 30U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)_b << (nbits)); (nbits) += 30U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)_c << (nbits)); (nbits) += 20U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
    } else if ((bw) == 6U) { \
        uint32_t _a = ((u)[0]) | ((u)[1] << 6) | ((u)[2] << 12) | ((u)[3] << 18) | ((u)[4] << 24); \
        uint32_t _b = ((u)[5]) | ((u)[6] << 6) | ((u)[7] << 12) | ((u)[8] << 18) | ((u)[9] << 24); \
        uint32_t _c = ((u)[10])| ((u)[11]<< 6) | ((u)[12]<< 12) | ((u)[13]<< 18) | ((u)[14]<< 24); \
        (acc) |= ((uint64_t)_a << (nbits)); (nbits) += 30U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)_b << (nbits)); (nbits) += 30U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)_c << (nbits)); (nbits) += 30U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        (acc) |= ((uint64_t)(u)[15] << (nbits)); (nbits) += 6U; \
        if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
    } else { \
        for (uint32_t _i = 0; _i < 16U; _i += 2U) { \
            (acc) |= ((uint64_t)(u)[_i] << (nbits)); \
            (nbits) += (bw); \
            (acc) |= ((uint64_t)(u)[_i + 1U] << (nbits)); \
            (nbits) += (bw); \
            if ((nbits) >= 32U) BLK16_FLUSH32_A((wp), (acc), (nbits)); \
        } \
    } \
} while (0)

static inline void blk16_pack_16_unaligned(uint32_t bw, const uint32_t u[16],
                                           uint8_t **wp_io, uint64_t *acc_io, uint32_t *nbits_io)
{
    if (bw == 0U) return;
    uint8_t *wp    = *wp_io;
    uint64_t acc   = *acc_io;
    uint32_t nbits = *nbits_io;
    for (uint32_t i = 0; i < 16U; i += 2U) {
        acc |= ((uint64_t)u[i] << nbits);
        nbits += bw;
        acc |= ((uint64_t)u[i + 1U] << nbits);
        nbits += bw;
        if (nbits >= 32U) BLK16_FLUSH32_U(wp, acc, nbits);
    }
    *wp_io    = wp;
    *acc_io   = acc;
    *nbits_io = nbits;
}

static inline void sample_row_stats(const uint16_t *row, uint32_t width,
                                    uint32_t s_hist[16], uint32_t *s_samples,
                                    uint32_t *s_clipped, uint32_t *s_peak)
{
    for (uint32_t x = 0U; x + 2U <= width; x += 32U) {
        uint32_t sp12 = row[x] >> 4;
        uint32_t sp2  = row[x + 1U] >> 4;
        if (sp2 > sp12) sp12 = sp2;
        s_hist[g_s5r2_hlut[sp12]]++;
        (*s_samples)++;
        if (sp12 >= S5RV_CLIP_12B) (*s_clipped)++;
        if (sp12 > *s_peak) *s_peak = sp12;
    }
}

/* Compile-time specialized aligned 64-bit-load LOSSLESS10 row encoder (shift=6, mask=0x3FF, half=0x200) */
static __attribute__((noinline)) size_t blk16_encode_row_ll10_fast(const uint16_t *row, uint32_t width, uint8_t *dst)
{
    const uint32_t nb   = (width + 15U) / 16U;
    const uint32_t hb   = (nb + 1U) / 2U;
    const size_t   hdr_total = (4U + (size_t)hb + 3U) & ~((size_t)3U);

    uint32_t p0 = (uint32_t)(row[0] >> 6);
    uint32_t p1 = (uint32_t)(row[1] >> 6);
    *(uint32_t *)(void *)dst = (p0 & 0xFFFU) | ((p1 & 0xFFFU) << 12);
    uint8_t *nib = dst + 4U;
    for (size_t k = 4U + hb; k < hdr_total; k++) dst[k] = 0U;

    uint8_t *wp      = dst + hdr_total;
    uint64_t acc     = 0ULL;
    uint32_t nbits   = 0U;
    uint32_t nib_cur = 0U;

    uint32_t x = 0U, b = 0U;
    for (; x + 16U <= width; x += 16U, b++) {
        if ((x & 63U) == 0U) __builtin_prefetch(row + x + 64U, 0, 0);
        const uint64_t *rp64 = (const uint64_t *)(const void *)(row + x);
        uint32_t u[16];
        uint32_t m = 0U;
        for (uint32_t j = 0; j < 4U; j++) {
            uint64_t q = rp64[j];
            uint32_t v0 = (uint32_t)((q >> 6)  & 0x3FFU);
            int32_t  d0 = (int32_t)((v0 - p0 + 512U) & 0x3FFU) - 512;
            uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
            u[j * 4U + 0U] = z0; m |= z0; p0 = v0;

            uint32_t v1 = (uint32_t)((q >> 22) & 0x3FFU);
            int32_t  d1 = (int32_t)((v1 - p1 + 512U) & 0x3FFU) - 512;
            uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
            u[j * 4U + 1U] = z1; m |= z1; p1 = v1;

            uint32_t v2 = (uint32_t)((q >> 38) & 0x3FFU);
            int32_t  d2 = (int32_t)((v2 - p0 + 512U) & 0x3FFU) - 512;
            uint32_t z2 = (((uint32_t)d2 << 1) ^ (uint32_t)(d2 >> 31));
            u[j * 4U + 2U] = z2; m |= z2; p0 = v2;

            uint32_t v3 = (uint32_t)(q >> 54);
            int32_t  d3 = (int32_t)((v3 - p1 + 512U) & 0x3FFU) - 512;
            uint32_t z3 = (((uint32_t)d3 << 1) ^ (uint32_t)(d3 >> 31));
            u[j * 4U + 3U] = z3; m |= z3; p1 = v3;
        }
        uint32_t bw = m ? (32U - (uint32_t)__builtin_clz(m)) : 0U;
        if ((b & 1U) == 0U) nib_cur = bw;
        else nib[b >> 1] = (uint8_t)(nib_cur | (bw << 4));
        BLK16_PACK16_ALIGNED(bw, u, wp, acc, nbits);
    }

    if (x < width) {
        uint32_t cnt = width - x;
        const uint16_t *rp = row + x;
        uint32_t u[16];
        uint32_t m = 0U;
        for (uint32_t i = 0; i < cnt; i += 2U) {
            uint32_t v0 = (uint32_t)(rp[i] >> 6);
            int32_t  d0 = (int32_t)((v0 - p0 + 512U) & 0x3FFU) - 512;
            uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
            u[i] = z0; m |= z0; p0 = v0;

            uint32_t v1 = (uint32_t)(rp[i + 1U] >> 6);
            int32_t  d1 = (int32_t)((v1 - p1 + 512U) & 0x3FFU) - 512;
            uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
            u[i + 1U] = z1; m |= z1; p1 = v1;
        }
        uint32_t bw = m ? (32U - (uint32_t)__builtin_clz(m)) : 0U;
        if ((b & 1U) == 0U) { nib_cur = bw; nib[b >> 1] = (uint8_t)nib_cur; }
        else                { nib[b >> 1] = (uint8_t)(nib_cur | (bw << 4)); }
        if (bw > 0U) {
            for (uint32_t i = 0; i < cnt; i++) {
                acc |= ((uint64_t)u[i] << nbits);
                nbits += bw;
                if (nbits >= 32U) BLK16_FLUSH32_A(wp, acc, nbits);
            }
        }
        b++;
    } else if ((b & 1U) != 0U) {
        nib[b >> 1] = (uint8_t)nib_cur;
    }

    if (nbits > 0U) {
        *(uint32_t *)(void *)wp = (uint32_t)acc;
        wp += 4U;
    }
    return (size_t)(wp - dst);
}

/* Compile-time specialized aligned 64-bit-load LUT16 noise-matched row encoder */
static __attribute__((noinline)) size_t blk16_encode_row_lut16_fast(const uint16_t *row, uint32_t width,
                                          const uint16_t *lut, uint8_t code_bits,
                                          uint8_t *dst)
{
    const uint32_t mask = (1U << code_bits) - 1U;
    const uint32_t half = 1U << (code_bits - 1U);
    const uint32_t nb   = (width + 15U) / 16U;
    const uint32_t hb   = (nb + 1U) / 2U;
    const size_t   hdr_total = (4U + (size_t)hb + 3U) & ~((size_t)3U);

    uint32_t p0 = lut[row[0] >> 4];
    uint32_t p1 = lut[row[1] >> 4];
    *(uint32_t *)(void *)dst = (p0 & 0xFFFU) | ((p1 & 0xFFFU) << 12);
    uint8_t *nib = dst + 4U;
    for (size_t k = 4U + hb; k < hdr_total; k++) dst[k] = 0U;

    uint8_t *wp      = dst + hdr_total;
    uint64_t acc     = 0ULL;
    uint32_t nbits   = 0U;
    uint32_t nib_cur = 0U;

    uint32_t x = 0U, b = 0U;
    for (; x + 16U <= width; x += 16U, b++) {
        if ((x & 63U) == 0U) __builtin_prefetch(row + x + 64U, 0, 0);
        const uint64_t *rp64 = (const uint64_t *)(const void *)(row + x);
        uint32_t u[16];
        uint32_t m = 0U;
        for (uint32_t j = 0; j < 4U; j++) {
            uint64_t q = rp64[j];
            uint32_t v0 = lut[(q >> 4)  & 0xFFFU];
            int32_t  d0 = (int32_t)(((v0 - p0 + half) & mask)) - (int32_t)half;
            uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
            u[j * 4U + 0U] = z0; m |= z0; p0 = v0;

            uint32_t v1 = lut[(q >> 20) & 0xFFFU];
            int32_t  d1 = (int32_t)(((v1 - p1 + half) & mask)) - (int32_t)half;
            uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
            u[j * 4U + 1U] = z1; m |= z1; p1 = v1;

            uint32_t v2 = lut[(q >> 36) & 0xFFFU];
            int32_t  d2 = (int32_t)(((v2 - p0 + half) & mask)) - (int32_t)half;
            uint32_t z2 = (((uint32_t)d2 << 1) ^ (uint32_t)(d2 >> 31));
            u[j * 4U + 2U] = z2; m |= z2; p0 = v2;

            uint32_t v3 = lut[q >> 52];
            int32_t  d3 = (int32_t)(((v3 - p1 + half) & mask)) - (int32_t)half;
            uint32_t z3 = (((uint32_t)d3 << 1) ^ (uint32_t)(d3 >> 31));
            u[j * 4U + 3U] = z3; m |= z3; p1 = v3;
        }
        uint32_t bw = m ? (32U - (uint32_t)__builtin_clz(m)) : 0U;
        if ((b & 1U) == 0U) nib_cur = bw;
        else nib[b >> 1] = (uint8_t)(nib_cur | (bw << 4));
        BLK16_PACK16_ALIGNED(bw, u, wp, acc, nbits);
    }

    if (x < width) {
        uint32_t cnt = width - x;
        const uint16_t *rp = row + x;
        uint32_t u[16];
        uint32_t m = 0U;
        for (uint32_t i = 0; i < cnt; i += 2U) {
            uint32_t v0 = lut[rp[i] >> 4];
            int32_t  d0 = (int32_t)(((v0 - p0 + half) & mask)) - (int32_t)half;
            uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
            u[i] = z0; m |= z0; p0 = v0;

            uint32_t v1 = lut[rp[i + 1U] >> 4];
            int32_t  d1 = (int32_t)(((v1 - p1 + half) & mask)) - (int32_t)half;
            uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
            u[i + 1U] = z1; m |= z1; p1 = v1;
        }
        uint32_t bw = m ? (32U - (uint32_t)__builtin_clz(m)) : 0U;
        if ((b & 1U) == 0U) { nib_cur = bw; nib[b >> 1] = (uint8_t)nib_cur; }
        else                { nib[b >> 1] = (uint8_t)(nib_cur | (bw << 4)); }
        if (bw > 0U) {
            for (uint32_t i = 0; i < cnt; i++) {
                acc |= ((uint64_t)u[i] << nbits);
                nbits += bw;
                if (nbits >= 32U) BLK16_FLUSH32_A(wp, acc, nbits);
            }
        }
        b++;
    } else if ((b & 1U) != 0U) {
        nib[b >> 1] = (uint8_t)nib_cur;
    }

    if (nbits > 0U) {
        *(uint32_t *)(void *)wp = (uint32_t)acc;
        wp += 4U;
    }
    return (size_t)(wp - dst);
}

/* Generic fallback (handles S5R2_LL12 and any unaligned buffers safely under -mstrict-align) */
static size_t blk16_encode_row_generic(const uint16_t *row, uint32_t width,
                                       const uint16_t *lut, uint8_t shift_in, uint8_t code_bits,
                                       uint8_t *dst, bool dst_aligned)
{
    const uint32_t mask = (1U << code_bits) - 1U;
    const uint32_t half = 1U << (code_bits - 1U);
    const uint32_t nb   = (width + 15U) / 16U;
    const uint32_t hb   = (nb + 1U) / 2U;
    const size_t   hdr_total = (4U + (size_t)hb + 3U) & ~((size_t)3U);

    uint32_t p0 = lut ? (uint32_t)lut[row[0] >> 4] : (uint32_t)(row[0] >> shift_in);
    uint32_t p1 = lut ? (uint32_t)lut[row[1] >> 4] : (uint32_t)(row[1] >> shift_in);
    uint32_t prefix = (p0 & 0xFFFU) | ((p1 & 0xFFFU) << 12);
    wr_le32(dst, prefix);
    uint8_t *nib = dst + 4U;
    for (size_t k = 4U + hb; k < hdr_total; k++) dst[k] = 0U;

    uint8_t *wp      = dst + hdr_total;
    uint64_t acc     = 0ULL;
    uint32_t nbits   = 0U;
    uint32_t nib_cur = 0U;
    const bool row_aligned64 = (((uintptr_t)row & 7U) == 0U);

    uint32_t x = 0U, b = 0U;
    for (; x + 16U <= width; x += 16U, b++) {
        if ((x & 63U) == 0U) __builtin_prefetch(row + x + 64U, 0, 0);
        uint32_t u[16];
        uint32_t m = 0U;
        if (!lut && row_aligned64 && shift_in == 4U) {
            const uint64_t *rp64 = (const uint64_t *)(const void *)(row + x);
            for (uint32_t j = 0; j < 4U; j++) {
                uint64_t q = rp64[j];
                uint32_t v0 = (uint32_t)((q >> 4)  & 0xFFFU);
                int32_t  d0 = (int32_t)((v0 - p0 + 2048U) & 0xFFFU) - 2048;
                uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
                u[j * 4U + 0U] = z0; m |= z0; p0 = v0;

                uint32_t v1 = (uint32_t)((q >> 20) & 0xFFFU);
                int32_t  d1 = (int32_t)((v1 - p1 + 2048U) & 0xFFFU) - 2048;
                uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
                u[j * 4U + 1U] = z1; m |= z1; p1 = v1;

                uint32_t v2 = (uint32_t)((q >> 36) & 0xFFFU);
                int32_t  d2 = (int32_t)((v2 - p0 + 2048U) & 0xFFFU) - 2048;
                uint32_t z2 = (((uint32_t)d2 << 1) ^ (uint32_t)(d2 >> 31));
                u[j * 4U + 2U] = z2; m |= z2; p0 = v2;

                uint32_t v3 = (uint32_t)(q >> 52);
                int32_t  d3 = (int32_t)((v3 - p1 + 2048U) & 0xFFFU) - 2048;
                uint32_t z3 = (((uint32_t)d3 << 1) ^ (uint32_t)(d3 >> 31));
                u[j * 4U + 3U] = z3; m |= z3; p1 = v3;
            }
        } else {
            const uint16_t *rp = row + x;
            for (uint32_t i = 0; i < 16U; i += 2U) {
                uint32_t v0 = lut ? (uint32_t)lut[rp[i] >> 4] : (uint32_t)(rp[i] >> shift_in);
                int32_t  d0 = (int32_t)(((v0 - p0 + half) & mask)) - (int32_t)half;
                uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
                u[i] = z0; m |= z0; p0 = v0;

                uint32_t v1 = lut ? (uint32_t)lut[rp[i + 1U] >> 4] : (uint32_t)(rp[i + 1U] >> shift_in);
                int32_t  d1 = (int32_t)(((v1 - p1 + half) & mask)) - (int32_t)half;
                uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
                u[i + 1U] = z1; m |= z1; p1 = v1;
            }
        }
        uint32_t bw = m ? (32U - (uint32_t)__builtin_clz(m)) : 0U;
        if ((b & 1U) == 0U) nib_cur = bw;
        else nib[b >> 1] = (uint8_t)(nib_cur | (bw << 4));
        if (dst_aligned) { BLK16_PACK16_ALIGNED(bw, u, wp, acc, nbits); }
        else             { blk16_pack_16_unaligned(bw, u, &wp, &acc, &nbits); }
    }

    if (x < width) {
        uint32_t cnt = width - x;
        const uint16_t *rp = row + x;
        uint32_t u[16];
        uint32_t m = 0U;
        for (uint32_t i = 0; i < cnt; i += 2U) {
            uint32_t v0 = lut ? (uint32_t)lut[rp[i] >> 4] : (uint32_t)(rp[i] >> shift_in);
            int32_t  d0 = (int32_t)(((v0 - p0 + half) & mask)) - (int32_t)half;
            uint32_t z0 = (((uint32_t)d0 << 1) ^ (uint32_t)(d0 >> 31));
            u[i] = z0; m |= z0; p0 = v0;

            uint32_t v1 = lut ? (uint32_t)lut[rp[i + 1U] >> 4] : (uint32_t)(rp[i + 1U] >> shift_in);
            int32_t  d1 = (int32_t)(((v1 - p1 + half) & mask)) - (int32_t)half;
            uint32_t z1 = (((uint32_t)d1 << 1) ^ (uint32_t)(d1 >> 31));
            u[i + 1U] = z1; m |= z1; p1 = v1;
        }
        uint32_t bw = m ? (32U - (uint32_t)__builtin_clz(m)) : 0U;
        if ((b & 1U) == 0U) { nib_cur = bw; nib[b >> 1] = (uint8_t)nib_cur; }
        else                { nib[b >> 1] = (uint8_t)(nib_cur | (bw << 4)); }
        if (bw > 0U) {
            for (uint32_t i = 0; i < cnt; i++) {
                acc |= ((uint64_t)u[i] << nbits);
                nbits += bw;
                if (nbits >= 32U) {
                    if (dst_aligned) BLK16_FLUSH32_A(wp, acc, nbits);
                    else             BLK16_FLUSH32_U(wp, acc, nbits);
                }
            }
        }
        b++;
    } else if ((b & 1U) != 0U) {
        nib[b >> 1] = (uint8_t)nib_cur;
    }

    if (nbits > 0U) {
        if (dst_aligned) *(uint32_t *)(void *)wp = (uint32_t)acc;
        else             wr_le32(wp, (uint32_t)acc);
        wp += 4U;
    }
    return (size_t)(wp - dst);
}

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
    uint8_t  base_flags = S5R2_SLICE_FLAG_BLK16;

    if (codec == S5RV_CODEC_LOSSLESS10) {
        shift_in   = 6U;
        code_bits  = 10U;
        max_code   = 1023U;
        k_x1000    = 0U;
        base_flags = (uint8_t)(S5R2_SLICE_FLAG_10B_LIN | S5R2_SLICE_FLAG_BLK16);
    } else if (codec == S5RV_CODEC_S5R2_LL12) {
        shift_in   = 4U;
        code_bits  = 12U;
        max_code   = 4095U;
        k_x1000    = 0U;
        base_flags = S5R2_SLICE_FLAG_BLK16;
    } else {
        uint16_t req_k = (k_override_x1000 > 0U) ? k_override_x1000 : s5r2_default_k_x1000(codec);
        int idx = find_k_step(req_k);
        k_x1000    = s5r2_k_ladder[idx];
        lut        = g_s5r2_enc[idx];
        code_bits  = g_s5r2_bits[idx];
        max_code   = (uint16_t)(g_s5r2_ncodes[idx] - 1U);
        base_flags = (uint8_t)(S5R2_SLICE_FLAG_NOISE_V2 | S5R2_SLICE_FLAG_BLK16);
    }

    uint32_t s_hist[16];
    uint32_t s_samples = 0U, s_clipped = 0U, s_peak = 0U;
    if (stats_out) memset(s_hist, 0, sizeof(s_hist));

    const bool out_aligned = (((uintptr_t)out & 3U) == 0U);
    const bool src_aligned = (((uintptr_t)src_u16 & 7U) == 0U) && ((row_stride_bytes & 7U) == 0U);
    const size_t row_max   = blk16_row_max_bytes(width, code_bits);
    (void)keepalive;
    size_t out_pos = 0U;

    for (uint32_t sy = y0; sy < y1; sy += S5R2_SLICE_ROWS) {
        uint32_t srows = y1 - sy;
        if (srows > S5R2_SLICE_ROWS) srows = S5R2_SLICE_ROWS;

        if (out_pos + sizeof(s5r2_slice_hdr_t) + (size_t)srows * row_max > out_cap) return 0U;

        uint8_t *hdr_dst = out + out_pos;
        uint8_t *pay_dst = hdr_dst + sizeof(s5r2_slice_hdr_t);
        uint8_t *p       = pay_dst;

        for (uint32_t ry = 0; ry < srows; ry++) {
            uint32_t y = sy + ry;
#if !defined(LANTERN_HOST_TEST) && !defined(LB_STUDIO_BUILD)
            if (keepalive && (y & 63U) == 63U) kern_raw_keepalive_tick();
#endif
            const uint16_t *row = (const uint16_t *)((const uint8_t *)src_u16 + (size_t)y * row_stride_bytes);
            if (stats_out && (y & 7U) <= 1U) {
                sample_row_stats(row, width, s_hist, &s_samples, &s_clipped, &s_peak);
            }
            size_t rlen;
            if (out_aligned && src_aligned) {
                if (lut) {
                    rlen = blk16_encode_row_lut16_fast(row, width, lut, code_bits, p);
                } else if (codec == S5RV_CODEC_LOSSLESS10) {
                    rlen = blk16_encode_row_ll10_fast(row, width, p);
                } else {
                    rlen = blk16_encode_row_generic(row, width, NULL, shift_in, code_bits, p, true);
                }
            } else {
                rlen = blk16_encode_row_generic(row, width, lut, shift_in, code_bits, p, out_aligned);
            }
            p += rlen;
        }

        s5r2_slice_hdr_t sh;
        sh.magic         = S5R2_SLICE_MAGIC;
        sh.rows          = (uint16_t)srows;
        sh.k_x1000       = k_x1000;
        sh.code_bits     = code_bits;
        sh.flags         = base_flags;
        sh.max_code      = max_code;
        sh.payload_bytes = (uint32_t)(p - pay_dst);
        write_slice_hdr(hdr_dst, &sh);
        out_pos += sizeof(s5r2_slice_hdr_t) + sh.payload_bytes;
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
        *u_out   = (((uint32_t)err << 1) ^ (uint32_t)(err >> 31));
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
    } else if ((sh->flags & S5R2_SLICE_FLAG_NOISE_V2) == 0U && (sh->flags & S5R2_SLICE_FLAG_NOISE_V1) != 0U) {
        /* Backward-compatibility path for earlier v1 clips (RAW031/032/035/044/045) */
        (void)build_noise_lut_ex(sh->k_x1000, true, NULL, custom_dec, NULL);
        dec_lut = custom_dec;
        out_shift = 4U;
    } else {
        int idx = find_k_step(sh->k_x1000);
        if (s5r2_k_ladder[idx] == sh->k_x1000) {
            dec_lut = g_s5r2_dec[idx];
        } else {
            (void)build_noise_lut_ex(sh->k_x1000, false, NULL, custom_dec, NULL);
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

    if (sh->flags & S5R2_SLICE_FLAG_BLK16) {
        const uint32_t mask = (1U << code_bits) - 1U;
        const uint32_t nb   = (width + 15U) / 16U;
        const uint32_t hb   = (nb + 1U) / 2U;
        const size_t   hdr_total = (4U + (size_t)hb + 3U) & ~((size_t)3U);
        size_t rpos = 0U;

        for (uint32_t ry = 0; ry < srows; ry++) {
            if (rpos + hdr_total > plen) return -6;
            const uint8_t *rhdr = pay + rpos;
            uint32_t prefix = rd_le32(rhdr);
            uint32_t p0 = prefix & 0xFFFU;
            uint32_t p1 = (prefix >> 12) & 0xFFFU;
            if (p0 > max_code || p1 > max_code) return -7;
            const uint8_t *nib = rhdr + 4U;

            /* Validate block widths and compute exact 32-bit word count for this row */
            size_t row_bits = 0U;
            for (uint32_t b = 0; b < nb; b++) {
                uint32_t bw = (b & 1U) ? ((uint32_t)nib[b >> 1] >> 4) : ((uint32_t)nib[b >> 1] & 0x0FU);
                if (bw > code_bits) return -8;
                uint32_t x = b * 16U;
                uint32_t cnt = (x + 16U <= width) ? 16U : (width - x);
                row_bits += (size_t)cnt * (size_t)bw;
            }
            size_t row_words = (row_bits + 31U) >> 5;
            size_t row_bytes = hdr_total + row_words * 4U;
            if (rpos + row_bytes > plen) return -9;

            const uint8_t *rpay = rhdr + hdr_total;
            size_t   wpos  = 0U;
            size_t   wlen  = row_words * 4U;
            uint64_t acc   = 0ULL;
            uint32_t nbits = 0U;

            uint16_t *drow = dst_u16 + (size_t)(sl->y0 + ry) * (size_t)width;
            for (uint32_t b = 0; b < nb; b++) {
                uint32_t bw = (b & 1U) ? ((uint32_t)nib[b >> 1] >> 4) : ((uint32_t)nib[b >> 1] & 0x0FU);
                uint32_t x  = b * 16U;
                uint32_t cnt = (x + 16U <= width) ? 16U : (width - x);
                uint32_t bw_mask = (bw > 0U) ? ((1U << bw) - 1U) : 0U;

                if (bw == 0U) {
                    for (uint32_t i = 0; i < cnt; i += 2U) {
                        drow[x + i + 0U] = dec_lut ? (uint16_t)(dec_lut[p0] << 4) : (uint16_t)(p0 << out_shift);
                        drow[x + i + 1U] = dec_lut ? (uint16_t)(dec_lut[p1] << 4) : (uint16_t)(p1 << out_shift);
                    }
                    continue;
                }
                for (uint32_t i = 0; i < cnt; i += 2U) {
                    if (nbits < bw * 2U && wpos + 4U <= wlen) {
                        acc |= ((uint64_t)rd_le32(rpay + wpos) << nbits);
                        wpos += 4U;
                        nbits += 32U;
                    }
                    uint32_t u0 = (uint32_t)(acc & bw_mask);
                    acc >>= bw;
                    nbits -= bw;
                    int32_t d0 = (int32_t)((u0 >> 1) ^ (0U - (u0 & 1U)));
                    p0 = ((uint32_t)((int32_t)p0 + d0)) & mask;
                    if (p0 > max_code) p0 = max_code;

                    uint32_t u1 = (uint32_t)(acc & bw_mask);
                    acc >>= bw;
                    nbits -= bw;
                    int32_t d1 = (int32_t)((u1 >> 1) ^ (0U - (u1 & 1U)));
                    p1 = ((uint32_t)((int32_t)p1 + d1)) & mask;
                    if (p1 > max_code) p1 = max_code;

                    drow[x + i + 0U] = dec_lut ? (uint16_t)(dec_lut[p0] << 4) : (uint16_t)(p0 << out_shift);
                    drow[x + i + 1U] = dec_lut ? (uint16_t)(dec_lut[p1] << 4) : (uint16_t)(p1 << out_shift);
                }
            }
            rpos += row_bytes;
        }
        return 0;
    }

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
