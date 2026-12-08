#ifndef S5RAW2_CODEC_H
#define S5RAW2_CODEC_H

/* ============================================================================
 * Portable, Allocation-Free C99 S5RAW 2 Bayer Codec (libs5raw)
 *
 * Shared verbatim by Lumix Lightbulb OS (freestanding ARM64, 0 FP/NEON, 0 LSE,
 * -mstrict-align safe) and Lightbulb Studio (Desktop / Android / Virtual DNG).
 *
 * Supports:
 *   - LOSSLESS10 : 10-bit linear (px >> 6), lossless after the cut. Bands in the
 *                  shadows (one step is 4-9 sigma of the real noise there).
 *   - S5R2_LL12  : 12-bit linear (px >> 4), lossless after the cut.
 *   - S5R2_HQ/STD/CMP/V30 : noise-matched quantiser, step = k x sigma(level).
 *
 * Slices written today (flag BRICE) use same-colour left prediction and
 * block-adaptive Rice coding: one Rice parameter per 16 samples, plus a raw and
 * an all-zero block mode. The noise-matched codecs use noise model v3, measured
 * on the 16-bit tap (2026-12-08): sigma^2 = 36 + 0.45 * (v - 512), 16-bit units.
 * Older slices (BLK16, noise v1/v2) still decode.
 *
 * Every slice (up to 64 rows, always even) is self-contained with a 16-byte
 * header, enabling 3-core parallel encoding on the S5 II and multi-threaded
 * decoding in Studio with byte-identical output.
 * ============================================================================ */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "lantern_raw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define S5R2_SLICE_MAGIC     0x32533553U  /* "S5S2" */
#define S5R2_SLICE_ROWS      64U          /* max rows per independent slice (even) */
#define S5R2_SLICE_FLAG_RAW      (1U << 0)/* payload is tightly packed code_bits raw codes */
#define S5R2_SLICE_FLAG_NOISE_V1 (1U << 1)/* legacy noise model v1 (10x var, decode compat) */
#define S5R2_SLICE_FLAG_10B_LIN  (1U << 2)/* lossless 10-bit linear (px >> 6, << 6) */
#define S5R2_SLICE_FLAG_BLK16    (1U << 3)/* ultra-fast branchless 16-px cross-block modulo DPCM */
#define S5R2_SLICE_FLAG_NOISE_V2 (1U << 4)/* noise model v2: 1.13 + 0.194*sig (12-bit DN), too coarse */
#define S5R2_SLICE_FLAG_NOISE_V3 (1U << 5)/* noise model v3 on the 16-bit value (see s5r2_v3_index) */
#define S5R2_SLICE_FLAG_BRICE    (1U << 6)/* block-adaptive Rice rows (see s5raw2_codec.c) */

/* Noise model v3, 16-bit units: sigma^2 = A + B * max(0, v - black). */
#define S5R2_V3_BLACK        512U
#define S5R2_V3_A_X1000      36000U
#define S5R2_V3_B_X1000      450U
#define S5R2_V3_LUT_SIZE     16384U       /* encoder table entries, one per 4 units */
#define S5R2_V3_MAX_CODES    2048U

#define S5R2_K_STEPS         16U

typedef struct {
    uint32_t magic;         /* +0x00: S5R2_SLICE_MAGIC ("S5S2") */
    uint16_t rows;          /* +0x04: even row count in this slice (2..64) */
    uint16_t k_x1000;       /* +0x06: 0 = lossless, else quant step in milli-sigma (500..3000) */
    uint8_t  code_bits;     /* +0x08: symbol bit width (6..12) */
    uint8_t  flags;         /* +0x09: S5R2_SLICE_FLAG_* */
    uint16_t max_code;      /* +0x0A: maximum valid symbol value (num_codes - 1) */
    uint32_t payload_bytes; /* +0x0C: byte length immediately following this 16 B header */
} s5r2_slice_hdr_t;

#ifndef __cplusplus
_Static_assert(sizeof(s5r2_slice_hdr_t) == 16, "s5r2_slice_hdr_t must be 16 B");
#else
static_assert(sizeof(s5r2_slice_hdr_t) == 16, "s5r2_slice_hdr_t must be 16 B");
#endif

typedef struct {
    size_t           offset;  /* byte offset of s5r2_slice_hdr_t in frame payload */
    uint32_t         y0;      /* starting row in frame */
    s5r2_slice_hdr_t hdr;
} s5r2_slice_info_t;

/* k ladder in milli-sigma (0.50 .. 3.60) for S5R2 AUTO rate control */
extern const uint16_t s5r2_k_ladder[S5R2_K_STEPS];

/* Initialize precomputed noise-matched LUTs (idempotent, ~0.4 ms, 0 heap allocs). */
void s5r2_codec_init(void);

/* Deterministically build the S5 II noise-matched quantiser/dequantiser LUT for any k_x1000
 * (pure integer math, identical on ARM64 camera and host Studio).
 * enc_out (optional, 4096 entries): 12-bit input -> code.
 * dec_out (optional, >= 1024 entries): code -> 12-bit midpoint reconstruction.
 * Returns number of codes generated (<= 1024), and sets *code_bits_out if non-NULL. */
uint32_t s5r2_build_noise_lut(uint16_t k_x1000,
                              uint16_t *enc_out,
                              uint16_t *dec_out,
                              uint8_t  *code_bits_out);

/* Default k_x1000 for an S5RV S5R2 codec preset (0 for lossless10 / s5r2_ll12). */
uint16_t s5r2_default_k_x1000(s5rv_codec_t codec);

/* The same for clips recorded before noise model v3 (their k was relative to model v2). */
uint16_t s5r2_v2_default_k_x1000(s5rv_codec_t codec);

/* Noise model v3 table index of a 16-bit value: one entry per 4 units (bin edges fall on
 * multiples of 4; the encoder needs a single shift). */
static inline uint32_t s5r2_v3_index(uint32_t v16)
{
    return v16 >> 2;
}

/* Build the v3 quantiser for k_x1000. enc_out (optional, S5R2_V3_LUT_SIZE entries):
 * s5r2_v3_index(v) -> code. dec_out (optional, S5R2_V3_MAX_CODES entries): code -> 16-bit
 * midpoint. lo_out (optional, S5R2_V3_MAX_CODES entries): code -> lowest 16-bit value of
 * its bin (bins are contiguous, so bin c is [lo[c], lo[c + 1] - 1]). Returns the code count.
 * Bin edges follow the ideal k x sigma steps exactly and are rounded to the 4-unit grid, so
 * near black, where a step is 1-3 grid units, the bins alternate in width but average right. */
uint32_t s5r2_build_v3_lut(uint16_t k_x1000, uint16_t *enc_out, uint16_t *dec_out,
                           uint16_t *lo_out, uint8_t *code_bits_out);

/* k_x1000 and flags of the first slice of an encoded frame. Returns false if unreadable. */
bool s5r2_frame_params(const uint8_t *in, size_t in_len, uint16_t *k_x1000_out, uint8_t *flags_out);

/* True for LOSSLESS10, S5R2_LL12, S5R2_HQ, S5R2_STD, S5R2_CMP, S5R2_V30. */
bool s5r2_codec_is_s5r2(s5rv_codec_t codec);

/* Worst-case encoded byte bound for a full frame or per-row band reservation. */
size_t s5r2_codec_row_bound(s5rv_codec_t codec, uint32_t width);
size_t s5r2_codec_bound(s5rv_codec_t codec, uint32_t width, uint32_t height);

/* Encode rows [y0, y1) (both even) into self-contained S5R2 slices.
 * If k_override_x1000 > 0 (e.g. from smooth AUTO rate control), overrides the preset's k.
 * keepalive: true ONLY on the main recorder thread (never on worker cores). */
size_t s5r2_encode_rows(s5rv_codec_t codec,
                        uint16_t k_override_x1000,
                        const uint16_t *src_u16, uint32_t width,
                        uint32_t y0, uint32_t y1,
                        uint32_t row_stride_bytes,
                        uint8_t *out, size_t out_cap,
                        s5rv_exposure_stats_t *stats_out,
                        bool keepalive);

/* Parse the slice table of an encoded S5R2 frame payload without decoding pixels.
 * Returns slice count (>0) on success, or <0 on malformed/truncated headers. */
int s5r2_index_slices(const uint8_t *in, size_t in_len,
                      uint32_t height,
                      s5r2_slice_info_t *slices_out, size_t slices_cap);

/* Decode one indexed slice into dst_u16[y0 * width .. (y0 + rows) * width).
 * Thread-safe when each thread decodes disjoint slices! Returns 0 on success. */
int s5r2_decode_slice(const uint8_t *frame_in, size_t frame_len,
                      const s5r2_slice_info_t *sl,
                      uint16_t *dst_u16, uint32_t width);

/* Decode an entire S5R2 frame payload into tightly packed 16-bit LE Bayer pixels.
 * Returns 0 on success, <0 on malformed/truncated input. */
int s5r2_decode_frame(const uint8_t *in, size_t in_len,
                      uint16_t *dst_u16, uint32_t width, uint32_t height);

/* Return the sensor clip value (16-bit domain) for an S5R2 codec + k_x1000 (model v2 clips). */
uint16_t s5r2_white_level(s5rv_codec_t codec, uint16_t k_x1000);

/* The same for a noise model v3 frame. */
uint16_t s5r2_white_level_v3(uint16_t k_x1000);

#ifdef __cplusplus
}
#endif

#endif /* S5RAW2_CODEC_H */
