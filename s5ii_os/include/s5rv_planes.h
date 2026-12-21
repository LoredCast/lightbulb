#ifndef S5RV_PLANES_H
#define S5RV_PLANES_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* HW_RCM12 profile 2 (Bounded12) / profile 3 (Bounded12High). Two
 * independently predicted stripes, in order. skip is relative to the payload
 * start. Each stream occupies whole 4 KiB blocks so the SSD can consume the
 * encoder DMA buffers directly. */
#define S5RV_RCM_PAIR_MAGIC 0x32504352U /* RCP2 */
typedef struct {
    uint32_t left_bits;
    uint8_t profile, in_sft;
    uint16_t clip;
    uint32_t right_bits, skip;
    uint16_t split, reserved;
    uint32_t magic;
} s5rv_rcm_pair_t;

static inline size_t s5rv_rcm_span(uint32_t bits)
{
    return (((size_t)bits + 32767U) / 32768U) * 4096U;
}

/* HW12P extension. On disk, LE "SEN2", displacement to the first plane,
 * seam and crop in pixels, FNV-1a of the first 12 bytes, alignment padding,
 * then left and right 3072-wide packed planes. Both planes include guards.
 * The file dimensions describe the final active image. */
#define S5RV_FLAG_SEN_PLANES (1U << 6)
#define S5RV_PLANE_STEP 4608U
#define S5RV_PLANE_MAGIC 0x324E4553U
typedef struct {
    uint32_t magic, skip;
    uint16_t seam, crop;
    uint32_t hash;
} s5rv_plane_hdr_t;

static inline uint32_t s5rv_plane_hash(const s5rv_plane_hdr_t *h)
{
    const uint8_t *p = (const uint8_t *)h;
    uint32_t v = 2166136261U;
    for (unsigned i = 0; i < 12; ++i) v = (v ^ p[i]) * 16777619U;
    return v;
}

static inline int s5rv_plane_valid(uint32_t w, uint32_t h, unsigned seam, unsigned crop)
{
    return w == 5952U && h && h <= 3968U && !(h & 3U) &&
           !((seam | crop) & 1U) && seam <= 3056U && seam >= 2880U &&
           crop <= seam && w - (seam - crop) <= 3072U;
}

static inline int s5rv_decode_planes(const uint8_t *src, size_t n, uint16_t *dst,
                                     uint32_t w, uint32_t h)
{
    s5rv_plane_hdr_t d;
    if (!src || !dst || n < sizeof(d)) return -2;
    memcpy(&d, src, sizeof(d));
    if (d.magic != S5RV_PLANE_MAGIC || d.hash != s5rv_plane_hash(&d) ||
        !s5rv_plane_valid(w, h, d.seam, d.crop) ||
        d.skip < sizeof(d) || d.skip >= sizeof(d) + 4096U ||
        n != d.skip + (size_t)h * 2U * S5RV_PLANE_STEP) return -2;
    const unsigned left = d.seam - d.crop;
    const uint8_t *a = src + d.skip + 3U * (d.crop / 2U);
    const uint8_t *b = src + d.skip + (size_t)h * S5RV_PLANE_STEP;
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned side = 0; side < 2; ++side) {
            const uint8_t *p = (side ? b : a) + (size_t)y * S5RV_PLANE_STEP;
            unsigned count = side ? w - left : left;
            for (unsigned x = 0; x < count; x += 2, p += 3) {
                *dst++ = (uint16_t)((p[0] << 4) | (p[1] << 12));
                *dst++ = (uint16_t)((p[1] & 0xF0U) | (p[2] << 8));
            }
        }
    }
    return 0;
}
#endif
