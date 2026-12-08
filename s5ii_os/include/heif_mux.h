#ifndef HEIF_MUX_H
#define HEIF_MUX_H

#include <stdint.h>
#include <stddef.h>

/* One still frame to encapsulate. Everything here is already produced by the
 * encoder; the muxer never looks inside the NAL payloads beyond SPS parsing. */
typedef struct {
    uint16_t width, height;
    uint8_t  bitdepth;
    const uint8_t *vps, *sps, *pps;
    uint16_t vps_len, sps_len, pps_len;
    const uint8_t *pic;      /* image NAL, without start code */
    uint32_t pic_len;
} heif_in_t;

/* Upper bound of the output, including a 64-byte slack. */
size_t heif_file_size(const heif_in_t *in);

/* Writes the whole file; returns bytes written, 0 on failure.
 * Fails if the SPS disagrees with in->width/height (self-consistency guard). */
size_t heif_write(uint8_t *out, size_t cap, const heif_in_t *in);

#endif
