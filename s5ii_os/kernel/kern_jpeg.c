/*
 * Lumix Lightbulb OS — Pure-Integer Baseline JPEG Thumbnail & Preview Decoder
 * (kernel/kern_jpeg.c)
 *
 * Freestanding ARM64 (-mgeneral-regs-only, 0 FP/NEON, 0 dynamic allocation).
 * Supports SOF0 baseline YCbCr (4:4:4, 4:2:2, 4:2:0) and grayscale JPEGs,
 * restart intervals and scaled integer inverse transforms.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "kern_jpeg.h"
#include "s5ii_clut_opaque.h"

static const uint8_t k_zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63,
};

typedef struct {
    uint8_t  bits[16];
    uint8_t  hval[256];
    uint16_t maxcode[17];
    int32_t  valoffset[17];
    uint8_t  fast_sym[256];
    uint8_t  fast_len[256];
    bool     valid;
} jhuff_t;

typedef struct {
    uint8_t id;
    uint8_t hsamp;
    uint8_t vsamp;
    uint8_t qt;
    uint8_t dc_t;
    uint8_t ac_t;
    int32_t dc_pred;
} jcomp_t;

typedef struct {
    const uint8_t *data;
    size_t         len;
    size_t         pos;
    uint32_t       bitbuf;
    int            bitcnt;
    int            pad; /* synthetic lookahead bits after entropy data */
    uint16_t       w, h;
    uint8_t        ncomp;
    uint8_t        max_h, max_v;
    uint16_t       rst_interval;
    uint16_t       qt[4][64];
    bool           qt_ok[4];
    jhuff_t        dc_huff[4];
    jhuff_t        ac_huff[4];
    jcomp_t        comp[3];
    uint8_t        scan_n;
    uint8_t        scan_idx[3];
} jdec_t;

/* Single static decoder state (called sequentially from UI thread only, ~6 KiB BSS) */
static jdec_t  g_jdec;
static uint8_t g_rgb444_lut[4096];
static bool    g_rgb444_ready = false;

static inline uint16_t rd_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint8_t clamp_u8(int32_t v)
{
    if (v < 0) return 0U;
    if (v > 255) return 255U;
    return (uint8_t)v;
}

static void build_huff(jhuff_t *h)
{
    memset(h->fast_len, 0, sizeof(h->fast_len));
    memset(h->fast_sym, 0, sizeof(h->fast_sym));
    uint32_t code = 0U;
    int32_t k = 0;
    for (int len = 1; len <= 16; len++) {
        int cnt = h->bits[len - 1];
        if (code + (unsigned)cnt > (1U << len)) { h->valid = false; return; }
        if (cnt > 0) {
            h->valoffset[len] = k - (int32_t)code;
            for (int i = 0; i < cnt && k < 256; i++, k++) {
                uint8_t sym = h->hval[k];
                if (len <= 8) {
                    uint32_t fill = 1U << (8 - len);
                    uint32_t base = code << (8 - len);
                    for (uint32_t f = 0; f < fill; f++) {
                        uint32_t idx = (base + f) & 0xFFU;
                        h->fast_sym[idx] = sym;
                        h->fast_len[idx] = (uint8_t)len;
                    }
                }
                code++;
            }
            h->maxcode[len] = (uint16_t)(code - 1U);
        } else {
            h->valoffset[len] = 0;
            h->maxcode[len] = 0xFFFFU;
        }
        code <<= 1;
    }
    h->valid = true;
}

static inline void j_fill(jdec_t *d)
{
    while (d->bitcnt <= 24) {
        if (d->pos >= d->len) {
            d->bitbuf <<= 8;
            d->bitcnt += 8;
            d->pad += 8;
            continue;
        }
        uint8_t b = d->data[d->pos++];
        if (b == 0xFFU) {
            if (d->pos < d->len && d->data[d->pos] == 0x00U) {
                d->pos++; /* stuffed 0xFF byte */
            } else {
                /* Marker hit inside entropy stream: step back and zero-pad */
                d->pos--;
                d->bitbuf <<= 8;
                d->bitcnt += 8;
                d->pad += 8;
                continue;
            }
        }
        d->bitbuf = (d->bitbuf << 8) | b;
        d->bitcnt += 8;
    }
}

static inline uint32_t j_getbits(jdec_t *d, int n)
{
    if (n <= 0) return 0U;
    if (d->bitcnt < n) j_fill(d);
    d->bitcnt -= n;
    return (d->bitbuf >> d->bitcnt) & ((1U << n) - 1U);
}

static inline int32_t j_extend(uint32_t v, int n)
{
    if (n <= 0) return 0;
    uint32_t vt = 1U << (n - 1);
    return (v < vt) ? (int32_t)(v - ((1U << n) - 1U)) : (int32_t)v;
}

static int j_huff_dec(jdec_t *d, const jhuff_t *h)
{
    if (!h->valid) return -1;
    if (d->bitcnt < 16) j_fill(d);
    uint32_t top8 = (d->bitbuf >> (d->bitcnt - 8)) & 0xFFU;
    uint8_t fl = h->fast_len[top8];
    if (fl) {
        d->bitcnt -= fl;
        return (int)h->fast_sym[top8];
    }
    uint32_t code = 0U;
    for (int len = 1; len <= 16; len++) {
        if (d->bitcnt < 1) j_fill(d);
        d->bitcnt--;
        code = (code << 1) | ((d->bitbuf >> d->bitcnt) & 1U);
        if (h->maxcode[len] != 0xFFFFU && code <= h->maxcode[len]) {
            int32_t idx = (int32_t)code + h->valoffset[len];
            if (idx >= 0 && idx < 256) return (int)h->hval[idx];
            return -1;
        }
    }
    return -1;
}

/* Parse a baseline JPEG's header up to SOS; returns offset of entropy stream or 0 */
static size_t parse_jpeg_headers(jdec_t *d, const uint8_t *buf, size_t len)
{
    memset(d, 0, sizeof(*d));
    d->data = buf;
    d->len  = len;
    if (len < 16U || buf[0] != 0xFFU || buf[1] != 0xD8U) return 0U;
    size_t p = 2U;
    while (p + 4U <= len) {
        if (buf[p] != 0xFFU) return 0U;
        while (p < len && buf[p] == 0xFFU) p++;
        if (p >= len) return 0U;
        uint8_t m = buf[p++];
        if (m == 0xD9U || m == 0x00U) return 0U;
        if (m >= 0xD0U && m <= 0xD7U) continue;
        if (p + 2U > len) return 0U;
        uint16_t seglen = rd_be16(buf + p);
        if (seglen < 2U || p + seglen > len) return 0U;
        const uint8_t *seg = buf + p + 2U;
        size_t slen = (size_t)seglen - 2U;

        if (m == 0xDBU) { /* DQT */
            size_t q = 0U;
            while (q < slen) {
                uint8_t pq = seg[q] >> 4;
                uint8_t tq = seg[q] & 0x0FU;
                q++;
                if (tq >= 4U || pq != 0U) return 0U;
                size_t need = (pq == 0U) ? 64U : 128U;
                if (q + need > slen) return 0U;
                for (unsigned k = 0; k < 64U; k++) {
                    d->qt[tq][k] = (pq == 0U) ? seg[q + k] : rd_be16(seg + q + k * 2U);
                }
                d->qt_ok[tq] = true;
                q += need;
            }
        } else if (m == 0xC4U) { /* DHT */
            size_t q = 0U;
            while (q + 17U <= slen) {
                uint8_t tc = seg[q] >> 4;
                uint8_t th = seg[q] & 0x0FU;
                q++;
                if (tc > 1U || th >= 4U) return 0U;
                jhuff_t *ht = (tc == 0U) ? &d->dc_huff[th] : &d->ac_huff[th];
                uint32_t total = 0U;
                for (unsigned i = 0; i < 16U; i++) {
                    ht->bits[i] = seg[q + i];
                    total += ht->bits[i];
                }
                q += 16U;
                if (total > 256U || q + total > slen) return 0U;
                memcpy(ht->hval, seg + q, total);
                q += total;
                build_huff(ht);
            }
        } else if (m == 0xC0U) { /* SOF0 baseline */
            if (slen < 6U) return 0U;
            uint8_t prec = seg[0];
            d->h = rd_be16(seg + 1U);
            d->w = rd_be16(seg + 3U);
            d->ncomp = seg[5];
            if (prec != 8U || d->w == 0U || d->h == 0U ||
                (d->ncomp != 1U && d->ncomp != 3U) ||
                slen < 6U + (size_t)d->ncomp * 3U) return 0U;
            d->max_h = 1U; d->max_v = 1U;
            for (unsigned c = 0; c < d->ncomp; c++) {
                d->comp[c].id    = seg[6U + c * 3U + 0U];
                uint8_t sf       = seg[6U + c * 3U + 1U];
                d->comp[c].hsamp = sf >> 4;
                d->comp[c].vsamp = sf & 0x0FU;
                d->comp[c].qt    = seg[6U + c * 3U + 2U];
                if (d->comp[c].hsamp == 0U || d->comp[c].hsamp > 2U ||
                    d->comp[c].vsamp == 0U || d->comp[c].vsamp > 2U ||
                    d->comp[c].qt >= 4U) return 0U;
                if (d->comp[c].hsamp > d->max_h) d->max_h = d->comp[c].hsamp;
                if (d->comp[c].vsamp > d->max_v) d->max_v = d->comp[c].vsamp;
            }
        } else if (m == 0xC2U) {
            return 0U; /* Progressive not supported */
        } else if (m == 0xDDU) { /* DRI */
            if (slen >= 2U) d->rst_interval = rd_be16(seg);
        } else if (m == 0xDAU) { /* SOS */
            if (d->w == 0U || d->h == 0U || slen < 1U) return 0U;
            d->scan_n = seg[0];
            if (d->scan_n != d->ncomp || slen < 1U + (size_t)d->scan_n * 2U) return 0U;
            unsigned seen = 0;
            for (unsigned s = 0; s < d->scan_n; s++) {
                uint8_t cid = seg[1U + s * 2U];
                uint8_t td  = seg[2U + s * 2U] >> 4;
                uint8_t ta  = seg[2U + s * 2U] & 0x0FU;
                if (td >= 4U || ta >= 4U) return 0U;
                bool found = false;
                for (unsigned c = 0; c < d->ncomp; c++) {
                    if (d->comp[c].id == cid) {
                        if (seen & (1U << c)) return 0;
                        seen |= 1U << c;
                        d->comp[c].dc_t = td;
                        d->comp[c].ac_t = ta;
                        d->scan_idx[s]  = (uint8_t)c;
                        found = true;
                        break;
                    }
                }
                if (!found) return 0U;
            }
            return p + seglen;
        }
        p += seglen;
    }
    return 0U;
}

/* Q12 IDCT basis cos((2x+1)u*pi/16)/2, DC=1/sqrt(8). Each
 * reduced-resolution row averages adjacent basis rows before rounding.
 * This retains AC detail and low-passes before reducing a preview. */
static const int16_t basis[14][8] = {
    {1448, 2009, 1892, 1703, 1448, 1138, 784, 400},
    {1448, 1703, 784, -400, -1448, -2009, -1892, -1138},
    {1448, 1138, -784, -2009, -1448, 400, 1892, 1703},
    {1448, 400, -1892, -1138, 1448, 1703, -784, -2009},
    {1448, -400, -1892, 1138, 1448, -1703, -784, 2009},
    {1448, -1138, -784, 2009, -1448, -400, 1892, -1703},
    {1448, -1703, 784, 400, -1448, 2009, -1892, 1138},
    {1448, -2009, 1892, -1703, 1448, -1138, 784, -400},
    {1448, 1856, 1338, 652, 0, -435, -554, -369},
    {1448, 769, -1338, -1573, 0, 1051, 554, -153},
    {1448, -769, -1338, 1573, 0, -1051, 554, 153},
    {1448, -1856, 1338, -652, 0, 435, -554, 369},
    {1448, 1312, 0, -461, 0, 308, 0, -261},
    {1448, -1312, 0, 461, 0, -308, 0, 261},
};

static void idct_scaled(const int32_t in[64], uint8_t out[64], unsigned n)
{
    const int16_t (*m)[8] = basis + (16U - 2U*n);
    int32_t t[64];
    for (unsigned v = 0; v < 8; ++v) {
        const int32_t *r = in + 8*v;
        if (!(r[1]|r[2]|r[3]|r[4]|r[5]|r[6]|r[7])) {
            for (unsigned x = 0; x < n; ++x) t[v*n+x] = r[0] * m[0][0];
            continue;
        }
        for (unsigned x = 0; x < n; ++x) {
            int32_t sum = 0;
            for (unsigned u = 0; u < 8; ++u) sum += r[u] * m[x][u];
            t[v*n+x] = sum;
        }
    }
    for (unsigned y = 0; y < n; ++y)
        for (unsigned x = 0; x < n; ++x) {
            int64_t sum = 1 << 23;
            for (unsigned v = 0; v < 8; ++v) sum += (int64_t)t[v*n+x] * m[y][v];
            out[y*n+x] = clamp_u8(128 + (int32_t)(sum >> 24));
        }
}

static bool decode_block(jdec_t *d, jcomp_t *c, bool dc_only, int32_t block[64], uint8_t *dc_out)
{
    int s = j_huff_dec(d, &d->dc_huff[c->dc_t]);
    if (s < 0 || s > 11) return false;
    int32_t diff = s ? j_extend(j_getbits(d, s), s) : 0;
    c->dc_pred += diff;
    int32_t dc_q = c->dc_pred * (int32_t)d->qt[c->qt][0];

    if (dc_q < -4096 || dc_q > 4096) return false;
    if (dc_only) {
        if (dc_out) *dc_out = clamp_u8(((dc_q + 4) >> 3) + 128);
        /* Fast-skip AC coefficients without touching block[] */
        const jhuff_t *ac = &d->ac_huff[c->ac_t];
        int k = 1;
        while (k < 64) {
            int rs = j_huff_dec(d, ac);
            if (rs < 0) return false;
            int r = rs >> 4;
            int s2 = rs & 0x0F;
            if (s2 == 0) {
                if (r == 0) break;     /* EOB */
                if (r == 15 && k <= 48) k += 16;  /* ZRL */
                else return false;
            } else {
                k += r;
                if (k >= 64 || s2 > 10) return false;
                (void)j_getbits(d, s2);
                k++;
            }
        }
        return true;
    }

    memset(block, 0, sizeof(int32_t) * 64U);
    block[0] = dc_q;
    const jhuff_t *ac = &d->ac_huff[c->ac_t];
    const uint16_t *qt = d->qt[c->qt];
    int k = 1;
    while (k < 64) {
        int rs = j_huff_dec(d, ac);
        if (rs < 0) return false;
        int r = rs >> 4;
        int s2 = rs & 0x0F;
        if (s2 == 0) {
            if (r == 0) break;
            if (r == 15 && k <= 48) k += 16;
            else return false;
        } else {
            k += r;
            if (k >= 64 || s2 > 10) return false;
            int32_t v = j_extend(j_getbits(d, s2), s2);
            int32_t coeff = v * (int32_t)qt[k];
            if (coeff < -4096 || coeff > 4096) return false;
            block[k_zigzag[k]] = coeff;
            k++;
        }
    }
    return true;
}

static inline void ycbcr_to_rgb(int32_t y, int32_t cb, int32_t cr, uint8_t *dst)
{
    int32_t c = cb - 128;
    int32_t e = cr - 128;
    dst[0] = clamp_u8(y + ((359 * e + 128) >> 8));
    dst[1] = clamp_u8(y - ((88 * c + 183 * e + 128) >> 8));
    dst[2] = clamp_u8(y + ((454 * c + 128) >> 8));
}

static bool handle_restart(jdec_t *d, unsigned seq)
{
    d->bitbuf = 0;
    d->bitcnt = d->pad = 0;
    if (d->pos >= d->len || d->data[d->pos] != 0xff) return false;
    while (d->pos < d->len && d->data[d->pos] == 0xff) ++d->pos;
    if (d->pos >= d->len || d->data[d->pos++] != 0xd0U + (seq & 7U)) return false;
    for (unsigned c = 0; c < d->ncomp; c++) d->comp[c].dc_pred = 0;
    return true;
}

/* EOI inside an EXIF thumbnail is not the end of the outer image.
 * Start after SOS, skip stuffed bytes and restart markers. */
static size_t scan_end(const uint8_t *buf, size_t len, size_t pos)
{
    while (pos + 1U < len) {
        if (buf[pos++] != 0xff) continue;
        while (pos < len && buf[pos] == 0xff) ++pos;
        if (pos == len) break;
        unsigned m = buf[pos++];
        if (m == 0xd9) return pos;
        if (m && (m < 0xd0 || m > 0xd7)) break;
    }
    return 0;
}

const uint8_t *kern_jpeg_find_embedded(const uint8_t *buf, size_t len,
                                       bool prefer_thumb,
                                       size_t *out_len,
                                       uint16_t *out_w, uint16_t *out_h)
{
    if (!buf || len < 32U) return NULL;
    const uint8_t *best = NULL;
    size_t best_len = 0U;
    uint16_t best_w = 0U, best_h = 0U;

    for (size_t pos = 0; pos + 16 <= len; ++pos) {
        if (buf[pos] != 0xff || buf[pos+1] != 0xd8 || buf[pos+2] != 0xff) continue;
        size_t scan = parse_jpeg_headers(&g_jdec, buf+pos, len-pos);
        unsigned w = g_jdec.w, h = g_jdec.h;
        if (!scan || w < 16 || h < 16 || w > 8192 || h > 6144) continue;
        bool thumb = w <= 320 && h <= 240;
        if (best && !(prefer_thumb && thumb) && w*h <= (unsigned)best_w*best_h) continue;
        size_t bytes = scan_end(buf+pos, len-pos, scan);
        if (!bytes) continue;
        best = buf+pos;
        best_len = bytes;
        best_w = (uint16_t)w;
        best_h = (uint16_t)h;
        if (prefer_thumb && thumb) break;
        if (!prefer_thumb) pos += bytes-1;
    }

    if (best) {
        if (out_len) *out_len = best_len;
        if (out_w)   *out_w   = best_w;
        if (out_h)   *out_h   = best_h;
    }
    return best;
}

static unsigned ifd16(const uint8_t *p, bool le)
{
    return le ? p[0] | ((unsigned)p[1] << 8) : rd_be16(p);
}

static uint32_t ifd32(const uint8_t *p, bool le)
{
    return ifd16(p + (le ? 0 : 2), le) | (ifd16(p + (le ? 2 : 0), le) << 16);
}

unsigned kern_jpeg_orientation(const uint8_t *head, size_t len)
{
    if (!head || len < 8) return 1;
    if (rd_be16(head) == 0xffd8) {
        size_t pos = 2;
        while (len - pos >= 4 && head[pos] == 0xff) {
            unsigned marker = head[pos+1];
            if (marker == 0xff) { ++pos; continue; }
            if (marker == 0xda || marker == 0xd9) return 1;
            pos += 2;
            unsigned bytes = rd_be16(head + pos);
            if (bytes < 2) return 1;
            if (marker == 0xe1 && bytes >= 16 && len - pos >= 16 &&
                !memcmp(head + pos + 2, "Exif\0\0", 6)) {
                len -= pos;
                if (len > bytes) len = bytes;
                head += pos + 8;
                len -= 8;
                break;
            }
            if (bytes > len - pos) return 1;
            pos += bytes;
        }
    }
    bool le = head[0] == 'I' && head[1] == 'I';
    if (!le && !(head[0] == 'M' && head[1] == 'M')) return 1;
    unsigned magic = ifd16(head + 2, le);
    if (magic != 42 && magic != 0x55) return 1;
    size_t off = ifd32(head + 4, le);
    if (off < 8 || off > len - 2) return 1;
    unsigned count = ifd16(head + off, le);
    off += 2;
    if (count > (len - off) / 12) return 1;
    for (unsigned i = 0; i < count; ++i, off += 12) {
        const uint8_t *p = head + off;
        if (ifd16(p, le) != 0x112 || ifd16(p+2, le) != 3 || ifd32(p+4, le) != 1) continue;
        unsigned v = ifd16(p+8, le);
        return (v >= 1 && v <= 8) ? v : 1;
    }
    return 1;
}

int kern_jpeg_decode_rgb(const uint8_t *jpeg, size_t len,
                         uint8_t *rgb_out, size_t rgb_cap,
                         kern_jpeg_info_t *info_out)
{
    return kern_jpeg_decode_oriented(jpeg, len, 1, rgb_out, rgb_cap, info_out);
}

int kern_jpeg_decode_oriented(const uint8_t *jpeg, size_t len, unsigned orientation,
                         uint8_t *rgb_out, size_t rgb_cap,
                         kern_jpeg_info_t *info_out)
{
    if (!jpeg || !rgb_out || len < 32U) return -22;
    jdec_t *d = &g_jdec;
    size_t ecs = parse_jpeg_headers(d, jpeg, len);
    if (ecs == 0U) return -2;

    for (unsigned c = 0; c < d->ncomp; c++) {
        if (!d->qt_ok[d->comp[c].qt]) return -3;
    }

    if (d->comp[0].hsamp != d->max_h || d->comp[0].vsamp != d->max_v ||
        (d->ncomp == 1 && (d->max_h != 1 || d->max_v != 1))) return -3;
    for (unsigned c = 1; c < d->ncomp; ++c)
        if (d->comp[c].hsamp != 1 || d->comp[c].vsamp != 1) return -3;
    unsigned div = 1;
    while (div < 8 && (d->w > KERN_JPEG_MAX_W*div || d->h > KERN_JPEG_MAX_H*div)) div *= 2;
    unsigned n = 8/div, dst_w = (d->w+div-1)/div, dst_h = (d->h+div-1)/div;
    if (dst_w > KERN_JPEG_MAX_W || dst_h > KERN_JPEG_MAX_H ||
        (size_t)dst_w * dst_h * 3U > rgb_cap) return -12;
    if (orientation < 1 || orientation > 8) orientation = 1;
    const bool transpose = orientation >= 5;
    const bool reverse_x = orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8;
    const bool reverse_y = orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7;
    const unsigned pitch = transpose ? dst_h : dst_w;
    const int step = (reverse_x ? -3 : 3) * (transpose ? (int)pitch : 1);
    d->pos = ecs;
    unsigned cw = d->max_h, ch = d->max_v, cnt = 0, rst = 0;
    uint8_t blocks[3][4][64];
    int32_t coef[64];
    for (unsigned y = 0; y < dst_h; y += ch*n) {
        for (unsigned x = 0; x < dst_w; x += cw*n, ++cnt) {
            if (d->rst_interval && cnt && !(cnt % d->rst_interval) &&
                !handle_restart(d, rst++)) return -5;
            for (unsigned i = 0; i < d->scan_n; ++i) {
                unsigned ci = d->scan_idx[i];
                jcomp_t *c = &d->comp[ci];
                for (unsigned b = 0; b < (unsigned)c->hsamp * c->vsamp; ++b) {
                    uint8_t *px = blocks[ci][b];
                    if (!decode_block(d, c, n == 1, coef, px) || d->bitcnt < d->pad) return -5;
                    if (n != 1) idct_scaled(coef, px, n);
                }
            }
            for (unsigned j = 0; j < ch*n && y+j < dst_h; ++j) {
                unsigned sx = reverse_x ? dst_w - 1 - x : x;
                unsigned sy = reverse_y ? dst_h - 1 - (y+j) : y+j;
                uint8_t *row = rgb_out + 3U*(transpose ? sx*pitch+sy : sy*pitch+sx);
                for (unsigned i = 0; i < cw*n && x+i < dst_w; ++i) {
                    uint8_t *dst = row + (int)i*step;
                    uint8_t lum = blocks[0][(j/n)*cw+i/n][(j%n)*n+i%n];
                    if (d->ncomp == 1) dst[0] = dst[1] = dst[2] = lum;
                    else {
                        unsigned uv = (j/ch)*n+i/cw;
                        ycbcr_to_rgb(lum, blocks[1][0][uv], blocks[2][0][uv], dst);
                    }
                }
            }
        }
    }
    if (!scan_end(jpeg, len, d->pos)) return -5;
    if (info_out) {
        info_out->src_w     = d->w;
        info_out->src_h     = d->h;
        info_out->out_w     = (uint16_t)pitch;
        info_out->out_h     = (uint16_t)(transpose ? dst_w : dst_h);
        info_out->scale_div = (uint8_t)div;
    }
    return 0;
}

static void init_rgb444_lut(void)
{
    if (g_rgb444_ready) return;
    for (uint32_t r4 = 0; r4 < 16U; r4++) {
        int32_t r = (int32_t)(r4 * 17U);
        for (uint32_t g4 = 0; g4 < 16U; g4++) {
            int32_t g = (int32_t)(g4 * 17U);
            for (uint32_t b4 = 0; b4 < 16U; b4++) {
                int32_t b = (int32_t)(b4 * 17U);
                uint32_t best_d = 0xFFFFFFFFU;
                uint8_t  best_i = 0x01U;
                for (uint32_t i = 0; i < S5II_OPAQUE_CLUT_COUNT; i++) {
                    int32_t dr = r - (int32_t)s5ii_opaque_clut[i].r;
                    int32_t dg = g - (int32_t)s5ii_opaque_clut[i].g;
                    int32_t db = b - (int32_t)s5ii_opaque_clut[i].b;
                    /* Perceptual RGB distance (weighted green > red > blue) */
                    uint32_t dist = (uint32_t)(2 * dr * dr + 4 * dg * dg + db * db);
                    if (dist < best_d) {
                        best_d = dist;
                        best_i = s5ii_opaque_clut[i].idx;
                    }
                }
                g_rgb444_lut[(r4 << 8) | (g4 << 4) | b4] = best_i;
            }
        }
    }
    g_rgb444_ready = true;
}

void kern_jpeg_blit_clut8(uint8_t *fb, uint32_t fb_w, uint32_t fb_h,
                          int dx, int dy, int dw, int dh,
                          const uint8_t *rgb, uint32_t sw, uint32_t sh)
{
    if (!fb || !rgb || dw <= 0 || dh <= 0 || sw == 0U || sh == 0U) return;
    init_rgb444_lut();

    /* Aspect-fit centered inside (dx, dy, dw, dh) */
    uint32_t rw = (uint32_t)dw;
    uint32_t rh = (uint32_t)dh;
    if ((uint64_t)sw * rh > (uint64_t)sh * rw) {
        rh = (uint32_t)(((uint64_t)sh * rw) / sw);
    } else {
        rw = (uint32_t)(((uint64_t)sw * rh) / sh);
    }
    if (rw == 0U) rw = 1U;
    if (rh == 0U) rh = 1U;
    int ox = dx + ((dw - (int)rw) >> 1);
    int oy = dy + ((dh - (int)rh) >> 1);

    /* 4x4 Bayer ordered dither matrix centered around 0 (-8..+7) */
    static const int8_t k_bayer4[4][4] = {
        { -8,  0, -6,  2 },
        {  4, -4,  6, -2 },
        { -5,  3, -7,  1 },
        {  7, -1,  5, -3 },
    };

    for (uint32_t y = 0; y < rh; y++) {
        int fy = oy + (int)y;
        if (fy < 0 || (uint32_t)fy >= fb_h) continue;
        uint32_t sy = (uint32_t)(((uint64_t)y * sh) / rh);
        if (sy >= sh) sy = sh - 1U;
        const uint8_t *srow = rgb + (size_t)sy * sw * 3U;
        uint8_t *drow = fb + (size_t)fy * fb_w;
        const int8_t *brow = k_bayer4[y & 3U];
        for (uint32_t x = 0; x < rw; x++) {
            int fx = ox + (int)x;
            if (fx < 0 || (uint32_t)fx >= fb_w) continue;
            uint32_t sx = (uint32_t)(((uint64_t)x * sw) / rw);
            if (sx >= sw) sx = sw - 1U;
            const uint8_t *p = srow + sx * 3U;
            int32_t d = (int32_t)brow[x & 3U];
            uint32_t r4 = (uint32_t)clamp_u8((int32_t)p[0] + d) >> 4;
            uint32_t g4 = (uint32_t)clamp_u8((int32_t)p[1] + d) >> 4;
            uint32_t b4 = (uint32_t)clamp_u8((int32_t)p[2] + d) >> 4;
            drow[fx] = g_rgb444_lut[(r4 << 8) | (g4 << 4) | b4];
        }
    }
}
