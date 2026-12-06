/*
 * Lumix Lightbulb OS — Pure-Integer ARM64 Bayer RAW Codec & S5RV v1 Helpers
 * (kernel/kern_raw_codec.c)
 *
 * Strictly freestanding, 0 FP/NEON, 0 LSE, -mstrict-align safe.
 * Implements 5 codecs over 16-bit LE SRO0 Bayer input:
 *   0: RAW16      — exact 16-bit LE, row-stride padding stripped
 *   1: RAW12P     — 12-bit tightly packed (px >> 4, 2 px / 3 B)
 *   2: LOSSLESS12 — bit-exact 12-bit (px >> 4) + Block-16 same-color DPCM
 *   3: LOG8_DPCM  — 12->8-bit PWL shot-noise Log-RAW + Block-16 DPCM (V30 24p)
 *   4: LOG9_DPCM  — 12->9-bit PWL shot-noise Log-RAW + Block-16 DPCM (1:1 shadows)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "lantern_raw.h"

/* 4 KiB L1-resident LUTs initialized once by s5rv_codec_init() */
static uint8_t  g_lut_12to8[4096];
static uint16_t g_lut_8to12[256];
static uint16_t g_lut_12to9[4096];
static uint16_t g_lut_9to12[512];
static uint32_t g_crc_tbl[256];
static bool     g_codec_inited = false;

typedef struct {
    uint16_t end_excl;
    uint8_t  shift;
} pwl_seg_t;

static const pwl_seg_t k_pwl8_segs[5] = {
    {   64U, 1U }, /* 32 codes, step 2  (<= 1 sigma dark noise) */
    {  192U, 2U }, /* 32 codes, step 4  */
    {  448U, 3U }, /* 32 codes, step 8  */
    { 1472U, 4U }, /* 64 codes, step 16 */
    { 4096U, 5U }, /* 82 codes, step 32 -> 242 codes total */
};

static const pwl_seg_t k_pwl9_segs[5] = {
    {   64U, 0U }, /*  64 codes, step 1  (1:1 bit-exact shadows!) */
    {  192U, 1U }, /*  64 codes, step 2  */
    {  448U, 2U }, /*  64 codes, step 4  */
    {  960U, 3U }, /*  64 codes, step 8  */
    { 4096U, 4U }, /* 196 codes, step 16 -> 452 codes total */
};

void s5rv_codec_init(void)
{
    if (g_codec_inited) return;

    /* Standard CRC-32/ISO-HDLC lookup table (256 entries = 1 KiB) */
    for (uint32_t i = 0; i < 256U; i++) {
        uint32_t c = i;
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(c & 1U);
            c = (c >> 1) ^ (0xEDB88320U & mask);
        }
        g_crc_tbl[i] = c;
    }

    /* Build 12->8 and 8->12 PWL tables */
    uint32_t code = 0, pos = 0;
    memset(g_lut_8to12, 0, sizeof(g_lut_8to12));
    for (size_t s = 0; s < 5U; s++) {
        uint32_t end = k_pwl8_segs[s].end_excl;
        uint32_t sh  = k_pwl8_segs[s].shift;
        uint32_t step = 1U << sh;
        for (uint32_t v = pos; v < end; v++) {
            g_lut_12to8[v] = (uint8_t)(code + ((v - pos) >> sh));
        }
        uint32_t n = (end - pos) >> sh;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t rec = pos + i * step + (step > 1U ? (step >> 1) : 0U);
            if (rec > 4095U) rec = 4095U;
            g_lut_8to12[code + i] = (uint16_t)rec;
        }
        code += n;
        pos = end;
    }
    for (uint32_t i = code; i < 256U; i++) g_lut_8to12[i] = 4095U;

    /* Build 12->9 and 9->12 PWL tables */
    code = 0;
    pos  = 0;
    memset(g_lut_9to12, 0, sizeof(g_lut_9to12));
    for (size_t s = 0; s < 5U; s++) {
        uint32_t end = k_pwl9_segs[s].end_excl;
        uint32_t sh  = k_pwl9_segs[s].shift;
        uint32_t step = 1U << sh;
        for (uint32_t v = pos; v < end; v++) {
            g_lut_12to9[v] = (uint16_t)(code + ((v - pos) >> sh));
        }
        uint32_t n = (end - pos) >> sh;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t rec = pos + i * step + (step > 1U ? (step >> 1) : 0U);
            if (rec > 4095U) rec = 4095U;
            g_lut_9to12[code + i] = (uint16_t)rec;
        }
        code += n;
        pos = end;
    }
    for (uint32_t i = code; i < 512U; i++) g_lut_9to12[i] = 4095U;

    g_codec_inited = true;
}

uint32_t s5rv_crc32(const void *data, size_t len)
{
    if (!g_codec_inited) s5rv_codec_init();
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc = g_crc_tbl[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8);
    }
    return ~crc;
}

const char *s5rv_codec_name(s5rv_codec_t codec)
{
    switch (codec) {
        case S5RV_CODEC_RAW16:      return "RAW16";
        case S5RV_CODEC_RAW12P:     return "RAW12P";
        case S5RV_CODEC_LOSSLESS12: return "LOSSLESS12";
        case S5RV_CODEC_LOG8_DPCM:  return "LOG8_DPCM";
        case S5RV_CODEC_LOG9_DPCM:  return "LOG9_DPCM";
        case S5RV_CODEC_LOG8_RAW:   return "LOG8_RAW";
        case S5RV_CODEC_HW12P:      return "HW12P";
        default:                    return "UNKNOWN";
    }
}

const char *s5rv_crop_name(s5rv_crop_t crop)
{
    switch (crop) {
        case S5RV_CROP_FULL:  return "FULL";
        case S5RV_CROP_16_9:  return "16:9";
        case S5RV_CROP_239:   return "2.39:1";
        case S5RV_CROP_1080P: return "1080P";
        default:              return "FULL";
    }
}

const char *s5rv_rec_mode_name(s5rv_rec_mode_t mode)
{
    switch (mode) {
        case S5RV_REC_STREAM: return "STREAM";
        case S5RV_REC_BURST:  return "BURST";
        default:              return "STREAM";
    }
}

static bool valid_dims(uint32_t width, uint32_t height)
{
    return (width >= 16U && height >= 2U && (width & 1U) == 0U && (height & 1U) == 0U &&
            width <= 8192U && height <= 8192U);
}

size_t s5rv_codec_bound(s5rv_codec_t codec, uint32_t width, uint32_t height)
{
    if (!valid_dims(width, height)) return 0;
    size_t w = width, h = height;
    size_t nb = (w + 15U) / 16U;
    size_t hb = (nb + 1U) / 2U;
    switch (codec) {
        case S5RV_CODEC_RAW16:
            return w * h * 2U;
        case S5RV_CODEC_RAW12P:
        case S5RV_CODEC_HW12P:
            return (w * h * 3U) / 2U;
        case S5RV_CODEC_LOSSLESS12:
            return h * (hb + ((w * 12U + 7U) / 8U) + 4U);
        case S5RV_CODEC_LOG8_DPCM:
            return h * (hb + w + 4U);
        case S5RV_CODEC_LOG9_DPCM:
            return h * (hb + ((w * 9U + 7U) / 8U) + 4U);
        case S5RV_CODEC_LOG8_RAW:
            return w * h;
        default:
            return 0;
    }
}

/* ---------- Byte-safe 64-bit accumulator bit writer (-mstrict-align safe) ---------- */
typedef struct {
    uint8_t *dst;
    size_t   pos;
    size_t   cap;
    uint64_t acc;
    uint32_t nbits;
    bool     overflow;
} bw_t;

static inline void bw_put(bw_t *b, uint32_t val, uint32_t k)
{
    b->acc |= ((uint64_t)val << b->nbits);
    b->nbits += k;
    if (b->nbits >= 32U) {
        if (b->pos + 4U > b->cap) {
            b->overflow = true;
            b->nbits -= 32U;
            b->acc >>= 32;
            return;
        }
        uint32_t w = (uint32_t)b->acc;
        uint8_t *p = b->dst + b->pos;
        p[0] = (uint8_t)(w);
        p[1] = (uint8_t)(w >> 8);
        p[2] = (uint8_t)(w >> 16);
        p[3] = (uint8_t)(w >> 24);
        b->pos   += 4U;
        b->acc  >>= 32;
        b->nbits -= 32U;
    }
}

static inline void bw_flush_row(bw_t *b)
{
    while (b->nbits >= 8U) {
        if (b->pos >= b->cap) { b->overflow = true; b->nbits = 0; b->acc = 0; return; }
        b->dst[b->pos++] = (uint8_t)(b->acc & 0xFFU);
        b->acc >>= 8;
        b->nbits -= 8U;
    }
    if (b->nbits > 0U) {
        if (b->pos >= b->cap) { b->overflow = true; b->nbits = 0; b->acc = 0; return; }
        b->dst[b->pos++] = (uint8_t)(b->acc & 0xFFU);
        b->acc   = 0;
        b->nbits = 0;
    }
}

/* ---------- Byte-safe 64-bit accumulator bit reader ---------- */
typedef struct {
    const uint8_t *src;
    size_t         pos;
    size_t         len;
    uint64_t       acc;
    uint32_t       nbits;
} br_t;

static inline bool br_get(br_t *r, uint32_t k, uint32_t *out)
{
    if (k == 0U) { *out = 0U; return true; }
    while (r->nbits < k) {
        if (r->pos >= r->len) return false;
        r->acc |= ((uint64_t)r->src[r->pos++] << r->nbits);
        r->nbits += 8U;
    }
    *out = (uint32_t)(r->acc & ((1ULL << k) - 1ULL));
    r->acc   >>= k;
    r->nbits -= k;
    return true;
}

static inline void br_align_row(br_t *r)
{
    uint32_t drop = r->nbits & 7U;
    r->acc   >>= drop;
    r->nbits -= drop;
    /* Rewind any whole prefetched bytes not consumed by this row */
    size_t back = r->nbits >> 3;
    r->pos  -= back;
    r->acc   = 0;
    r->nbits = 0;
}

#define BW_PUT_FAST(val, k) do { \
    acc |= ((uint64_t)(val) << nbits); \
    nbits += (k); \
    if (nbits >= 32U) { \
        uint32_t _w = (uint32_t)acc; \
        dst[0] = (uint8_t)(_w); \
        dst[1] = (uint8_t)(_w >> 8); \
        dst[2] = (uint8_t)(_w >> 16); \
        dst[3] = (uint8_t)(_w >> 24); \
        dst += 4; \
        acc >>= 32; \
        nbits -= 32U; \
    } \
} while (0)

static size_t encode_block16(s5rv_codec_t codec,
                             const uint16_t *src_u16, uint32_t width, uint32_t height,
                             uint32_t row_stride_bytes,
                             uint8_t *out, size_t out_cap)
{
    uint32_t bits = (codec == S5RV_CODEC_LOG8_DPCM) ? 8U :
                    ((codec == S5RV_CODEC_LOG9_DPCM) ? 9U : 12U);
    uint32_t nb = (width + 15U) / 16U;
    uint32_t hb = (nb + 1U) / 2U;
    size_t row_max = hb + ((size_t)width * bits + 7U) / 8U + 8U;
    size_t pos = 0;
    const uint8_t  *lut8 = g_lut_12to8;
    const uint16_t *lut9 = g_lut_12to9;

    for (uint32_t y = 0; y < height; y++) {
        if (pos + row_max > out_cap) return 0;
        uint8_t *hdr = out + pos;
        memset(hdr, 0, hb);
        uint8_t *dst = hdr + hb;
        uint64_t acc = 0ULL;
        uint32_t nbits = 0U;

        const uint16_t *row = (const uint16_t *)((const uint8_t *)src_u16 + (size_t)y * row_stride_bytes);
        uint32_t full_b = width >> 4;

        /* Fast specialized loop for full 16-pixel blocks (99% of every frame):
         * zero per-pixel bounds checks, local register bit-buffer, DDR prefetch! */
        for (uint32_t b = 0; b < full_b; b++) {
            const uint16_t *rp = row + (b << 4);
            __builtin_prefetch(rp + 64, 0, 0);

            uint32_t v[16];
            if (codec == S5RV_CODEC_LOG8_DPCM) {
                for (uint32_t i = 0; i < 16U; i += 4U) {
                    v[i + 0U] = lut8[rp[i + 0U] >> 4];
                    v[i + 1U] = lut8[rp[i + 1U] >> 4];
                    v[i + 2U] = lut8[rp[i + 2U] >> 4];
                    v[i + 3U] = lut8[rp[i + 3U] >> 4];
                }
            } else if (codec == S5RV_CODEC_LOG9_DPCM) {
                for (uint32_t i = 0; i < 16U; i += 4U) {
                    v[i + 0U] = lut9[rp[i + 0U] >> 4];
                    v[i + 1U] = lut9[rp[i + 1U] >> 4];
                    v[i + 2U] = lut9[rp[i + 2U] >> 4];
                    v[i + 3U] = lut9[rp[i + 3U] >> 4];
                }
            } else {
                for (uint32_t i = 0; i < 16U; i += 4U) {
                    v[i + 0U] = (uint32_t)(rp[i + 0U] >> 4);
                    v[i + 1U] = (uint32_t)(rp[i + 1U] >> 4);
                    v[i + 2U] = (uint32_t)(rp[i + 2U] >> 4);
                    v[i + 3U] = (uint32_t)(rp[i + 3U] >> 4);
                }
            }

            uint32_t zz[16];
            uint32_t mask = 0U;
            for (uint32_t i = 2U; i < 16U; i++) {
                int32_t d = (int32_t)v[i] - (int32_t)v[i - 2U];
                uint32_t u = (uint32_t)((d << 1) ^ (d >> 31));
                zz[i] = u;
                mask |= u;
            }

            uint32_t k = mask ? (32U - (uint32_t)__builtin_clz(mask)) : 0U;
            if (k < bits && k < 15U) {
                hdr[b >> 1] |= (uint8_t)((b & 1U) ? (k << 4) : k);
                BW_PUT_FAST(v[0], bits);
                BW_PUT_FAST(v[1], bits);
                if (k > 0U) {
                    for (uint32_t i = 2U; i < 16U; i++) {
                        BW_PUT_FAST(zz[i], k);
                    }
                }
            } else {
                hdr[b >> 1] |= (uint8_t)((b & 1U) ? 0xF0U : 0x0FU);
                for (uint32_t i = 0; i < 16U; i++) {
                    BW_PUT_FAST(v[i], bits);
                }
            }
        }

        /* Optional tail block (< 16 pixels, even width) */
        if (nb > full_b) {
            uint32_t b  = full_b;
            uint32_t x0 = b << 4;
            uint32_t z  = width - x0;
            uint32_t v[16], zz[16];
            if (codec == S5RV_CODEC_LOG8_DPCM) {
                for (uint32_t i = 0; i < z; i++) v[i] = lut8[row[x0 + i] >> 4];
            } else if (codec == S5RV_CODEC_LOG9_DPCM) {
                for (uint32_t i = 0; i < z; i++) v[i] = lut9[row[x0 + i] >> 4];
            } else {
                for (uint32_t i = 0; i < z; i++) v[i] = (uint32_t)(row[x0 + i] >> 4);
            }
            uint32_t mask = 0U;
            for (uint32_t i = 2U; i < z; i++) {
                int32_t d = (int32_t)v[i] - (int32_t)v[i - 2U];
                uint32_t u = (uint32_t)((d << 1) ^ (d >> 31));
                zz[i] = u;
                mask |= u;
            }
            uint32_t k = mask ? (32U - (uint32_t)__builtin_clz(mask)) : 0U;
            uint32_t cb_bits = 2U * bits + (z - 2U) * k;
            uint32_t rb_bits = z * bits;
            if (k < 15U && cb_bits < rb_bits) {
                hdr[b >> 1] |= (uint8_t)((b & 1U) ? (k << 4) : k);
                BW_PUT_FAST(v[0], bits);
                BW_PUT_FAST(v[1], bits);
                if (k > 0U) {
                    for (uint32_t i = 2U; i < z; i++) BW_PUT_FAST(zz[i], k);
                }
            } else {
                hdr[b >> 1] |= (uint8_t)((b & 1U) ? 0xF0U : 0x0FU);
                for (uint32_t i = 0; i < z; i++) BW_PUT_FAST(v[i], bits);
            }
        }

        while (nbits >= 8U) {
            *dst++ = (uint8_t)(acc & 0xFFU);
            acc >>= 8;
            nbits -= 8U;
        }
        if (nbits > 0U) {
            *dst++ = (uint8_t)(acc & 0xFFU);
        }
        pos = (size_t)(dst - out);
    }
    return pos;
}
#undef BW_PUT_FAST

static int decode_block16(s5rv_codec_t codec,
                          const uint8_t *in, size_t in_len,
                          uint16_t *dst_u16, uint32_t width, uint32_t height)
{
    uint32_t bits = (codec == S5RV_CODEC_LOG8_DPCM) ? 8U :
                    ((codec == S5RV_CODEC_LOG9_DPCM) ? 9U : 12U);
    uint32_t max_code = (1U << bits) - 1U;
    uint32_t nb = (width + 15U) / 16U;
    uint32_t hb = (nb + 1U) / 2U;
    size_t pos = 0;

    for (uint32_t y = 0; y < height; y++) {
        if (pos + hb > in_len) return -2;
        const uint8_t *hdr = in + pos;
        pos += hb;

        br_t br = { in, pos, in_len, 0ULL, 0U };
        uint16_t *row = dst_u16 + (size_t)y * width;

        for (uint32_t b = 0; b < nb; b++) {
            uint32_t x0 = b * 16U;
            uint32_t z  = width - x0;
            if (z > 16U) z = 16U;

            uint32_t h = (b & 1U) ? ((uint32_t)hdr[b >> 1] >> 4) : ((uint32_t)hdr[b >> 1] & 0x0FU);
            uint32_t v[16];

            if (h == 15U) {
                for (uint32_t i = 0; i < z; i++) {
                    if (!br_get(&br, bits, &v[i])) return -3;
                }
            } else {
                if (h > bits + 1U) return -4;
                if (!br_get(&br, bits, &v[0])) return -3;
                if (!br_get(&br, bits, &v[1])) return -3;
                for (uint32_t i = 2U; i < z; i++) {
                    uint32_t u = 0;
                    if (!br_get(&br, h, &u)) return -3;
                    int32_t d = (int32_t)((u >> 1) ^ (uint32_t)(-(int32_t)(u & 1U)));
                    int32_t s = (int32_t)v[i - 2U] + d;
                    if (s < 0 || (uint32_t)s > max_code) return -5;
                    v[i] = (uint32_t)s;
                }
            }

            if (codec == S5RV_CODEC_LOG8_DPCM) {
                for (uint32_t i = 0; i < z; i++) row[x0 + i] = (uint16_t)(g_lut_8to12[v[i] & 0xFFU] << 4);
            } else if (codec == S5RV_CODEC_LOG9_DPCM) {
                for (uint32_t i = 0; i < z; i++) row[x0 + i] = (uint16_t)(g_lut_9to12[v[i] & 0x1FFU] << 4);
            } else {
                for (uint32_t i = 0; i < z; i++) row[x0 + i] = (uint16_t)(v[i] << 4);
            }
        }
        br_align_row(&br);
        pos = br.pos;
    }
    return (pos == in_len) ? 0 : -6;
}

size_t s5rv_codec_encode(s5rv_codec_t codec,
                         const uint16_t *src_u16, uint32_t width, uint32_t height,
                         uint32_t row_stride_bytes,
                         uint8_t *out, size_t out_cap)
{
    if (!g_codec_inited) s5rv_codec_init();
    if (!src_u16 || !out || !valid_dims(width, height)) return 0;

    if (codec == S5RV_CODEC_HW12P) {
        /* Source is ALREADY hardware 12-bit packed from SRO0_P2M (P2MCTL=0x200, PBSFT=4)!
         * Only strip 64-byte alignment padding at end of each row (~0.5 ms CPU!). */
        size_t row_bytes = ((size_t)width * 3U) / 2U;
        if (row_stride_bytes < row_bytes) return 0;
        size_t need = row_bytes * (size_t)height;
        if (out_cap < need) return 0;
        if (row_stride_bytes == row_bytes) {
            memcpy(out, src_u16, need);
        } else {
            for (uint32_t y = 0; y < height; y++) {
                const uint8_t *srow = (const uint8_t *)src_u16 + (size_t)y * row_stride_bytes;
                memcpy(out + (size_t)y * row_bytes, srow, row_bytes);
            }
        }
        return need;
    }

    if (row_stride_bytes < width * 2U) return 0;

    if (codec == S5RV_CODEC_LOG8_RAW) {
        /* Ultra-fast 12->8-bit PWL Log-RAW (NO DPCM, ~5-8 ms CPU for 2K!) */
        size_t need = (size_t)width * (size_t)height;
        if (out_cap < need) return 0;
        const uint8_t *lut = g_lut_12to8;
        uint8_t *dst = out;
        for (uint32_t y = 0; y < height; y++) {
            const uint16_t *row = (const uint16_t *)((const uint8_t *)src_u16 + (size_t)y * row_stride_bytes);
            uint32_t x = 0;
            for (; x + 4U <= width; x += 4U) {
                __builtin_prefetch(row + x + 64, 0, 0);
                dst[0] = lut[row[x + 0U] >> 4];
                dst[1] = lut[row[x + 1U] >> 4];
                dst[2] = lut[row[x + 2U] >> 4];
                dst[3] = lut[row[x + 3U] >> 4];
                dst += 4U;
            }
            for (; x < width; x++) {
                *dst++ = lut[row[x] >> 4];
            }
        }
        return need;
    }

    if (codec == S5RV_CODEC_RAW16) {
        size_t row_bytes = (size_t)width * 2U;
        size_t need = row_bytes * (size_t)height;
        if (out_cap < need) return 0;
        for (uint32_t y = 0; y < height; y++) {
            const uint8_t *srow = (const uint8_t *)src_u16 + (size_t)y * row_stride_bytes;
            memcpy(out + (size_t)y * row_bytes, srow, row_bytes);
        }
        return need;
    }

    if (codec == S5RV_CODEC_RAW12P) {
        size_t need = ((size_t)width * (size_t)height * 3U) / 2U;
        if (out_cap < need) return 0;
        uint8_t *dst = out;
        for (uint32_t y = 0; y < height; y++) {
            const uint16_t *row = (const uint16_t *)((const uint8_t *)src_u16 + (size_t)y * row_stride_bytes);
            for (uint32_t x = 0; x < width; x += 2U) {
                uint32_t a = (uint32_t)(row[x] >> 4);
                uint32_t c = (uint32_t)(row[x + 1U] >> 4);
                dst[0] = (uint8_t)(a & 0xFFU);
                dst[1] = (uint8_t)(((a >> 8) & 0x0FU) | ((c & 0x0FU) << 4));
                dst[2] = (uint8_t)((c >> 4) & 0xFFU);
                dst += 3U;
            }
        }
        return need;
    }

    if (codec == S5RV_CODEC_LOSSLESS12 ||
        codec == S5RV_CODEC_LOG8_DPCM ||
        codec == S5RV_CODEC_LOG9_DPCM) {
        return encode_block16(codec, src_u16, width, height, row_stride_bytes, out, out_cap);
    }

    return 0;
}

int s5rv_codec_decode(s5rv_codec_t codec,
                      const uint8_t *in, size_t in_len,
                      uint16_t *dst_u16, uint32_t width, uint32_t height)
{
    if (!g_codec_inited) s5rv_codec_init();
    if (!in || !dst_u16 || !valid_dims(width, height)) return -1;

    if (codec == S5RV_CODEC_RAW16) {
        size_t need = (size_t)width * (size_t)height * 2U;
        if (in_len != need) return -2;
        memcpy(dst_u16, in, need);
        return 0;
    }

    if (codec == S5RV_CODEC_RAW12P || codec == S5RV_CODEC_HW12P) {
        size_t need = ((size_t)width * (size_t)height * 3U) / 2U;
        if (in_len != need) return -2;
        const uint8_t *p = in;
        size_t n = (size_t)width * (size_t)height;
        for (size_t i = 0; i < n; i += 2U) {
            uint32_t b0 = p[0], b1 = p[1], b2 = p[2];
            p += 3U;
            uint32_t a = b0 | ((b1 & 0x0FU) << 8);
            uint32_t c = (b1 >> 4) | (b2 << 4);
            dst_u16[i]      = (uint16_t)(a << 4);
            dst_u16[i + 1U] = (uint16_t)(c << 4);
        }
        return 0;
    }

    if (codec == S5RV_CODEC_LOG8_RAW) {
        size_t need = (size_t)width * (size_t)height;
        if (in_len != need) return -2;
        for (size_t i = 0; i < need; i++) {
            dst_u16[i] = (uint16_t)(g_lut_8to12[in[i]] << 4);
        }
        return 0;
    }

    if (codec == S5RV_CODEC_LOSSLESS12 ||
        codec == S5RV_CODEC_LOG8_DPCM ||
        codec == S5RV_CODEC_LOG9_DPCM) {
        return decode_block16(codec, in, in_len, dst_u16, width, height);
    }

    return -1;
}
