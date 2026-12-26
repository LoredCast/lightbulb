#ifndef KERN_JPEG_H
#define KERN_JPEG_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/*
 * Pure-integer freestanding Baseline JPEG (SOF0) thumbnail & preview decoder
 * for Lumix S5 II (-mgeneral-regs-only, 0 FP/NEON, 0 malloc).
 *
 * Decode to the largest of 1, 1/2, 1/4 or 1/8 that fits the preview pool.
 * The display plane can show RGB888 directly. GR0 uses the palette fallback.
 */

#define KERN_JPEG_MAX_W   1024U
#define KERN_JPEG_MAX_H    768U

typedef struct {
    uint16_t src_w;       /* original JPEG width (e.g. 1620, 1920, 160) */
    uint16_t src_h;       /* original JPEG height (e.g. 1080, 1280, 120) */
    uint16_t out_w;       /* display width after rotation */
    uint16_t out_h;       /* display height after rotation */
    uint8_t  scale_div;   /* 1, 2, 4 or 8 */
} kern_jpeg_info_t;

/* Scan a bounded file region (JPG, RW2, MOV, MP4) for the best embedded
 * baseline (SOF0) JPEG preview. When prefer_thumb is true (for .JPG),
 * prefers a small embedded EXIF thumbnail (<= 320x240) before falling back
 * to offset 0. Returns pointer into buf and sets *out_len, or NULL if none. */
const uint8_t *kern_jpeg_find_embedded(const uint8_t *buf, size_t len,
                                       bool prefer_thumb,
                                       size_t *out_len,
                                       uint16_t *out_w, uint16_t *out_h);

/* The original JPEG APP1 or RW2 IFD0 owns the display orientation.
 * Missing, invalid or incomplete metadata returns identity (1). */
unsigned kern_jpeg_orientation(const uint8_t *head, size_t len);

/* Apply EXIF transform during decode, without a second RGB buffer.
 * For 5..8 the output dimensions are swapped. Source dimensions stay native. */
int kern_jpeg_decode_oriented(const uint8_t *jpeg, size_t len, unsigned orientation,
                               uint8_t *rgb_out, size_t rgb_cap, kern_jpeg_info_t *info_out);

/* Decode a baseline (SOF0) JPEG into rgb_out (3 bytes/pixel RGB888, capacity
 * >= KERN_JPEG_MAX_W * KERN_JPEG_MAX_H * 3). Returns 0 on success, <0 on error. */
int kern_jpeg_decode_rgb(const uint8_t *jpeg, size_t len,
                         uint8_t *rgb_out, size_t rgb_cap,
                         kern_jpeg_info_t *info_out);

/* Blit an RGB888 image aspect-fit into rectangle (dx, dy, dw, dh) of the
 * 720x480 CLUT8 framebuffer using S5 II opaque palette + 4x4 Bayer dithering. */
void kern_jpeg_blit_clut8(uint8_t *fb, uint32_t fb_w, uint32_t fb_h,
                          int dx, int dy, int dw, int dh,
                          const uint8_t *rgb, uint32_t sw, uint32_t sh);

#endif /* KERN_JPEG_H */
