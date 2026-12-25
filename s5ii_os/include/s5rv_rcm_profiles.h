#ifndef S5RV_RCM_PROFILES_H
#define S5RV_RCM_PROFILES_H
#include <stdint.h>

/* Shared by the two camera paths and the Studio inverse.
 * Legacy profiles 4..7 use GM9 + s5rv_gm_curves[1..2].
 * v1 profiles 8..11 (single) / 12..15 (pair) use s5rv_gm_curves[0..3].
 * v2 Base-ISO profiles 16..19 (single) / 20..23 (pair) use shadow-preserving
 * s5rv_gm_curves_v2[0..3] (one-code initial step in 12-bit units).
 * v2 High-ISO profiles 24..27 (single) / 28..31 (pair) activate automatically
 * when the selected ISO model is >= 2000. Two-code initial steps reduce
 * the cost of shadow noise. Savings depend on exposure and texture. */
#define S5RV_GM_HI_ISO_THRESH 2000U

typedef struct {
    uint16_t x[5], y[5];
    uint8_t slope[6];
    uint16_t clip;
} s5rv_gm_curve_t;

#ifdef __cplusplus
#define S5RV_CONST inline constexpr
#else
#define S5RV_CONST static const
#endif
S5RV_CONST uint8_t s5rv_gm_codecs[] = {22, 20, 21, 23};
S5RV_CONST s5rv_gm_curve_t s5rv_gm_curves[] = {
    /* v1 curves (profiles 8..15, kept for backwards-compatible decode) */
    {{96,224,480,992,2016}, {96,160,224,288,352}, {0,1,2,3,4,5}, 511},
    {{48,112,240,496,1008}, {48,80,112,144,176}, {0,1,2,3,4,5}, 511},
    {{64,192,448,960,1984}, {32,64,96,128,160}, {1,2,3,4,5,6}, 511},
    {{128,384,896,1920,3968}, {32,64,96,128,160}, {2,3,4,5,6,7}, 511}
};
S5RV_CONST s5rv_gm_curve_t s5rv_gm_curves_v2[] = {
    /* Fine (22):     one-code initial step, first knot at 128 */
    {{128,256,512,1024,2048}, {128,192,256,320,384}, {0,1,2,3,4,5}, 511},
    /* Balanced (20): one-code initial step, first knot at 80 */
    {{80,176,368,752,1520},   {80,128,176,224,272},  {0,1,2,3,4,5}, 511},
    /* Compact (21):  one-code initial step, first knot at 48 */
    {{48,112,240,496,1520},   {48,80,112,144,176},   {0,1,2,3,5,6}, 511},
    /* Economy (23):  one-code initial step, first knot at 48 */
    {{48,112,240,496,1520},   {48,64,80,96,112},     {0,2,3,4,6,7}, 255}
};
S5RV_CONST s5rv_gm_curve_t s5rv_gm_curves_hi[] = {
    /* Fine-HI (22):     two-code step through 160 at ISO >= 2000 */
    {{160,352,736,1504,3040}, {80,128,176,224,272},  {1,2,3,4,5,6}, 511},
    /* Balanced-HI (20): two-code step through 96 at ISO >= 2000 */
    {{96,224,480,992,2016},   {48,80,112,144,176},   {1,2,3,4,5,6}, 511},
    /* Compact-HI (21):  two-code step through 64 at ISO >= 2000 */
    {{64,192,448,960,1984},   {32,64,96,128,160},    {1,2,3,4,5,6}, 511},
    /* Economy-HI (23):  two-code step through 64 */
    {{64,160,352,736,1760},   {32,56,80,104,120},    {1,2,3,4,6,7}, 255}
};
#undef S5RV_CONST

static inline unsigned s5rv_gm_index(unsigned codec)
{
    for (unsigned i = 0; i < 4; ++i)
        if (s5rv_gm_codecs[i] == codec) return i;
    return 4;
}

static inline int s5rv_is_gm(unsigned codec) { return s5rv_gm_index(codec) < 4; }

/* Compact / Economy v1 sparse table (kept for v1 decode compatibility). */
#define S5RV_RCM_SPARSE_CODES \
    {0,1},{2,2},{26,5},{27,5},{58,6},{59,6},{122,7},{123,7},{124,7},{125,7}, \
    {60,6},{28,5},{12,4},{1008,10},{1009,10},{1010,10},{1011,10}

/* GM-9 companded codebook (Kraft sum = 1.0, len + cat <= 16 for cat 0..9). */
#define S5RV_RCM_GM9_CODES \
    {0,2},{1,2},{2,2},{6,3},{14,4},{60,6},{61,6},{124,7},{125,7},{126,7}, \
    {1016,10},{1017,10},{1018,10},{1019,10},{1020,10},{1021,10},{511,9}

/* GM-Tight codebook for Economy v2 (clip=255, Kraft sum = 1.0, len + cat <= 16 for cat 0..8). */
#define S5RV_RCM_GMTIGHT_CODES \
    {0,1},{2,2},{6,3},{14,4},{30,5},{62,6},{252,8},{253,8},{254,8}, \
    {2040,11},{2041,11},{2042,11},{2043,11},{2044,11},{2045,11},{2046,11},{2047,11}

/* FW 3.7 0x11D2247E4 sets bit 4 (0x10) on every RCM_GM_SLOPE_k register for
 * right-shift (fractional) slopes: 0x10 = >>0 (1.0), 0x11 = >>1 (0.5), etc. */
#define S5RV_RCM_SLOPE_RSHIFT 0x10U

static inline uint32_t s5rv_gm_eval(uint32_t v, const s5rv_gm_curve_t *gm, int rounded)
{
    unsigned k = 0;
    while (k < 5 && v >= gm->x[k]) ++k;
    unsigned s = gm->slope[k], dx = v - (k ? gm->x[k-1] : 0U);
    unsigned y = (k ? gm->y[k-1] : 0U) + ((dx + (s && rounded ? 1U << (s-1U) : 0U)) >> s);
    return y > gm->clip ? gm->clip : y;
}

/* Pre-shift 16-bit evaluation (in_sft = 0, knots at x[k] << 4, slopes at slope[k] + 4).
 * Order-invariant with respect to IN_SFT because IN_SFT == 0. */
static inline uint32_t s5rv_gm_eval16(uint32_t v16, const s5rv_gm_curve_t *gm, int rounded)
{
    unsigned k = 0;
    while (k < 5 && v16 >= ((uint32_t)gm->x[k] << 4)) ++k;
    unsigned s = (unsigned)gm->slope[k] + 4U;
    uint32_t dx = v16 - (k ? ((uint32_t)gm->x[k-1] << 4) : 0U);
    uint32_t y = (k ? (uint32_t)gm->y[k-1] : 0U) + ((dx + (rounded ? (1U << (s - 1U)) : 0U)) >> s);
    return y > gm->clip ? gm->clip : y;
}
#endif
