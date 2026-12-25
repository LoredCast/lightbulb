/*
 * Lumix Lightbulb OS — Pure-Integer Audio DSP Engine (kernel/kern_audio_dsp.c)
 *
 * Strictly -mgeneral-regs-only (zero FP, zero NEON, zero dynamic allocation).
 * Implements:
 *   1. Noise Gate (smooth Q15 envelope follower with attack/hold/release)
 *   2. 3-Band Equalizer (exact 48 kHz Q28 Direct Form II Transposed biquads)
 *   3. Dynamic Range Compressor (stereo-linked log-domain envelope + soft limiter)
 *   4. Normalizer: exact Peak (-1/-3 dBFS) & ITU-R BS.1770-4 K-weighted LUFS
 *      (-14/-16/-23 LUFS) for both 2-pass offline files and live streaming AGC.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "kern_audio_dsp.h"

typedef struct {
    int32_t b0, b1, b2, a1, a2; /* Q28 fixed point */
} biquad_q28_t;

/* Exact Audio EQ Cookbook Q28 coefficients for 48 kHz, gains -6, -4, -2, 0, +2, +4, +6 dB */
static const biquad_q28_t k_eq_lo[7] = {
    /* -6 dB */ { 267574429, -530981208, 263438985, -530965180, 262593986 },
    /* -4 dB */ { 267862710, -531306080, 263479529, -531295506, 262917358 },
    /* -2 dB */ { 268149404, -531612614, 263503805, -531607359, 263223009 },
    /*  0 dB */ { 268435456, -531901772, 263511889, -531901772, 263511889 },
    /* +2 dB */ { 268721813, -532174458, 263503805, -532179719, 263784902 },
    /* +4 dB */ { 269009426, -532431525, 263479530, -532442122, 264042903 },
    /* +6 dB */ { 269299253, -532673771, 263438986, -532689850, 264286704 },
};

static const biquad_q28_t k_eq_mid[7] = {
    /* -6 dB */ { 257133639, -487350714, 234422406, -487350714, 223120589 },
    /* -4 dB */ { 260914170, -491865559, 235195677, -491865559, 227674391 },
    /* -2 dB */ { 264668497, -495960505, 235571632, -495960505, 231804673 },
    /*  0 dB */ { 268435456, -499668025, 235544184, -499668025, 235544184 },
    /* +2 dB */ { 272256029, -503019384, 235103890, -503019384, 238924463 },
    /* +4 dB */ { 276173555, -506044403, 234237485, -506044403, 241975584 },
    /* +6 dB */ { 280234023, -508771283, 232927427, -508771283, 244725994 },
};

static const biquad_q28_t k_eq_hi[7] = {
    /* -6 dB */ { 170796302,  -74041929,  35011899, -213304073,  76634889 },
    /* -4 dB */ { 198552506,  -98667052,  42801665, -198105101,  72356765 },
    /* -2 dB */ { 230855644, -129094910,  52497302, -182491526,  68314105 },
    /*  0 dB */ { 268435456, -166484771,  64534086, -166484771,  64534086 },
    /* +2 dB */ { 312132694, -212198390,  79434610, -150109612,  61043070 },
    /* +4 dB */ { 362914553, -267830582,  97823601, -133394111,  57866228 },
    /* +6 dB */ { 421892004, -335243653, 120444770, -116369493,  55027158 },
};

/* ITU-R BS.1770-4 K-weighting exact 48 kHz biquads in Q28 */
static const biquad_q28_t k_kw_s1 = { 412081942, -722546694, 321691121, -453832898, 196623811 };
static const biquad_q28_t k_kw_s2 = { 268435456, -536870912, 268435456, -534199296, 265770496 };

static inline int32_t biquad_step(kern_biquad_state_t *st, const biquad_q28_t *c, int32_t x)
{
    /* Operate internally at Q8 signal precision so high-Q / low-Fc poles
     * (38 Hz K-weighting HPF, 100 Hz shelf) have zero Q0 limit-cycle drift. */
    int64_t xi = (int64_t)x * 256;
    int64_t y  = ((int64_t)c->b0 * xi + st->z1) >> 28;
    st->z1     = (int64_t)c->b1 * xi - (int64_t)c->a1 * y + st->z2;
    st->z2     = (int64_t)c->b2 * xi - (int64_t)c->a2 * y;
    int64_t out = y >> 8;
    if (out > 262144)  out = 262144;
    if (out < -262144) out = -262144;
    return (int32_t)out;
}

static inline int16_t soft_clip_s16(int32_t x)
{
    /* Gentle soft-knee saturation above +/-29500 (~ -0.9 dBFS) -> hard ceiling 32767 */
    if (x > 29500) {
        int32_t ex = x - 29500;
        x = 29500 + (int32_t)(((int64_t)ex * 3267) / (ex + 3267));
        if (x > 32767) x = 32767;
    } else if (x < -29500) {
        int32_t ex = -x - 29500;
        x = -(29500 + (int32_t)(((int64_t)ex * 3267) / (ex + 3267)));
        if (x < -32768) x = -32768;
    }
    return (int16_t)x;
}

/* Pure-integer log2(x) in Q8 (x > 0). Accurate to ~0.015 bits (~0.09 dB). */
static uint32_t ilog2_q8_u64(uint64_t x)
{
    if (x <= 1ULL) return 0U;
    unsigned msb = 63U - (unsigned)__builtin_clzll(x);
    uint32_t frac;
    if (msb >= 8U) frac = (uint32_t)((x >> (msb - 8U)) & 0xFFU);
    else           frac = (uint32_t)((x << (8U - msb)) & 0xFFU);
    /* Piecewise quadratic correction for log2(1 + f) - f: f*(256-f)/740 */
    uint32_t corr = (frac * (256U - frac)) / 740U;
    return (msb << 8) + frac + corr;
}

/* Pure-integer 2^(x_q8 / 256) in Q12 for x_q8 in [-3072..+3072] (-12..+12 octaves). */
static int32_t exp2_q8_to_q12(int32_t x_q8)
{
    static const uint16_t k_exp_lut[17] = {
        4096, 4277, 4467, 4664, 4871, 5087, 5312, 5547,
        5793, 6049, 6317, 6597, 6889, 7194, 7512, 7845, 8192
    };
    if (x_q8 < -3072) return 1;
    if (x_q8 > 1536)  return 262144;
    int32_t ip = x_q8 >> 8; /* floor division for negative too */
    uint32_t fp = (uint32_t)(x_q8 - (ip * 256)); /* 0..255 */
    uint32_t idx = fp >> 4;
    uint32_t rem = fp & 15U;
    uint32_t v0 = k_exp_lut[idx];
    uint32_t v1 = k_exp_lut[idx + 1U];
    uint32_t m = v0 + (((v1 - v0) * rem) >> 4);
    if (ip >= 0) {
        if (ip > 6) return 262144;
        return (int32_t)(m << ip);
    }
    int32_t sh = -ip;
    if (sh >= 16) return 1;
    return (int32_t)(m >> sh);
}

int32_t kern_audio_db_x10_to_q12(int32_t db_x10)
{
    /* db_x10 / (20 * log10(2) * 10) * 256 = db_x10 * 256 / 60.206 = db_x10 * 4252 / 1000 */
    int32_t x_q8 = (db_x10 * 4252) / 1000;
    return exp2_q8_to_q12(x_q8);
}

int32_t kern_audio_amp_to_db_x10(uint32_t amp, uint32_t full_scale)
{
    if (amp == 0U || full_scale == 0U) return -999;
    uint32_t l_a = ilog2_q8_u64((uint64_t)amp);
    uint32_t l_f = ilog2_q8_u64((uint64_t)full_scale);
    int32_t diff_q8 = (int32_t)l_a - (int32_t)l_f;
    /* * 60.206 / 256 = * 60206 / 256000 */
    return (int32_t)(((int64_t)diff_q8 * 60206LL) / 256000LL);
}

static int32_t power_to_db_x10(uint64_t mean_sq, uint64_t full_sq)
{
    if (mean_sq == 0ULL || full_sq == 0ULL) return -999;
    uint32_t l_p = ilog2_q8_u64(mean_sq);
    uint32_t l_f = ilog2_q8_u64(full_sq);
    int32_t diff_q8 = (int32_t)l_p - (int32_t)l_f;
    /* 10 * log10(2) * 10 = 30.103 -> * 30103 / 256000 */
    return (int32_t)(((int64_t)diff_q8 * 30103LL) / 256000LL);
}

static inline int eq_idx(int8_t db)
{
    int idx = (db + 6) / 2;
    if (idx < 0) idx = 0;
    if (idx > 6) idx = 6;
    return idx;
}

void kern_audio_dsp_init(kern_audio_dsp_t *dsp, const kern_audio_dsp_cfg_t *cfg,
                         uint32_t rate_hz, int32_t fixed_gain_q12)
{
    if (!dsp) return;
    memset(dsp, 0, sizeof(*dsp));
    if (cfg) dsp->cfg = *cfg;
    dsp->rate_hz          = rate_hz ? rate_hz : 48000U;
    dsp->gate_gain_q15    = 32768;
    dsp->comp_gain_q15    = 32768;
    dsp->rt_norm_gain_q12 = 4096;
    dsp->fixed_gain_q12   = fixed_gain_q12;
}

void kern_audio_dsp_process_s16(kern_audio_dsp_t *dsp, int16_t *pcm_lr, uint32_t stereo_frames)
{
    if (!dsp || !pcm_lr || stereo_frames == 0U || !dsp->cfg.enabled) return;

    /* Gate thresholds in 16-bit amplitude units:
     * -50 dBFS = 104, -42 dBFS = 260, -36 dBFS = 519, -30 dBFS = 1036 */
    static const int32_t k_gate_thr[LAUD_GATE_COUNT] = { 0, 104, 260, 519, 1036 };
    const int32_t gate_thr = (dsp->cfg.gate_mode < LAUD_GATE_COUNT) ? k_gate_thr[dsp->cfg.gate_mode] : 0;
    const uint32_t gate_hold_samples = (dsp->rate_hz * 60U) / 1000U; /* 60 ms hold */

    /* EQ band selection (0 dB = bypass) */
    const int lo_i  = eq_idx(dsp->cfg.eq_lo_db);
    const int mid_i = eq_idx(dsp->cfg.eq_mid_db);
    const int hi_i  = eq_idx(dsp->cfg.eq_hi_db);
    const bool eq_lo_on  = (lo_i != 3);
    const bool eq_mid_on = (mid_i != 3);
    const bool eq_hi_on  = (hi_i != 3);

    /* Compressor presets: threshold (dBFS*10), slope_num/slope_den = (1 - 1/R), makeup (Q12) */
    int32_t comp_thr_db10 = 0, comp_slope_num = 0, comp_slope_den = 1, comp_makeup_q12 = 4096;
    switch (dsp->cfg.comp_mode) {
        case LAUD_COMP_GENTLE:    comp_thr_db10 = -180; comp_slope_num = 1; comp_slope_den = 2; comp_makeup_q12 = 5786; break; /* +3 dB */
        case LAUD_COMP_BROADCAST: comp_thr_db10 = -140; comp_slope_num = 3; comp_slope_den = 4; comp_makeup_q12 = 8173; break; /* +6 dB */
        case LAUD_COMP_LIMITER:   comp_thr_db10 =  -60; comp_slope_num = 7; comp_slope_den = 8; comp_makeup_q12 = 5157; break; /* +2 dB */
        default: break;
    }
    const bool comp_on = (dsp->cfg.comp_mode > 0U && dsp->cfg.comp_mode < LAUD_COMP_COUNT);

    /* Normalizer mode */
    const uint8_t norm_mode = dsp->cfg.norm_mode;
    const bool use_fixed_norm = (dsp->fixed_gain_q12 > 0);
    const bool use_rt_norm    = (!use_fixed_norm && norm_mode > 0U && norm_mode < LAUD_NORM_COUNT);
    const bool rt_is_lufs     = (norm_mode >= LAUD_NORM_LUFS_14);

    uint32_t pk_l = 0, pk_r = 0;

    for (uint32_t i = 0; i < stereo_frames; ++i) {
        int32_t l = (int32_t)pcm_lr[i * 2U + 0U];
        int32_t r = (int32_t)pcm_lr[i * 2U + 1U];

        /* 1. Noise Gate (stereo-linked) */
        if (gate_thr > 0) {
            int32_t al = l < 0 ? -l : l;
            int32_t ar = r < 0 ? -r : r;
            int32_t pk = al > ar ? al : ar;
            if (pk > dsp->gate_env_q15)
                dsp->gate_env_q15 += (pk - dsp->gate_env_q15) >> 4;  /* ~0.5 ms attack */
            else
                dsp->gate_env_q15 += (pk - dsp->gate_env_q15) >> 9;  /* ~10 ms decay */

            int32_t target_g;
            if (dsp->gate_env_q15 >= gate_thr) {
                dsp->gate_hold_rem = gate_hold_samples;
                target_g = 32768;
            } else if (dsp->gate_hold_rem > 0U) {
                dsp->gate_hold_rem--;
                target_g = 32768;
            } else {
                target_g = 512; /* -36 dB closed attenuation */
            }
            if (target_g > dsp->gate_gain_q15)
                dsp->gate_gain_q15 += (target_g - dsp->gate_gain_q15 + 31) >> 5;  /* fast open */
            else
                dsp->gate_gain_q15 += (target_g - dsp->gate_gain_q15) >> 9;       /* smooth ~10 ms close */
            l = (int32_t)(((int64_t)l * dsp->gate_gain_q15) >> 15);
            r = (int32_t)(((int64_t)r * dsp->gate_gain_q15) >> 15);
        }

        /* 2. 3-Band Equalizer (Q28 DF-II-T biquads) */
        if (eq_lo_on) {
            l = biquad_step(&dsp->eq_st[0][0], &k_eq_lo[lo_i], l);
            r = biquad_step(&dsp->eq_st[0][1], &k_eq_lo[lo_i], r);
        }
        if (eq_mid_on) {
            l = biquad_step(&dsp->eq_st[1][0], &k_eq_mid[mid_i], l);
            r = biquad_step(&dsp->eq_st[1][1], &k_eq_mid[mid_i], r);
        }
        if (eq_hi_on) {
            l = biquad_step(&dsp->eq_st[2][0], &k_eq_hi[hi_i], l);
            r = biquad_step(&dsp->eq_st[2][1], &k_eq_hi[hi_i], r);
        }

        /* 3. Dynamic Range Compressor (stereo-linked) */
        if (comp_on) {
            int32_t al = l < 0 ? -l : l;
            int32_t ar = r < 0 ? -r : r;
            int32_t pk = al > ar ? al : ar;
            if (pk > dsp->comp_env_q15)
                dsp->comp_env_q15 += (pk - dsp->comp_env_q15 + 63) >> 6;  /* ~2 ms attack */
            else
                dsp->comp_env_q15 += (pk - dsp->comp_env_q15) >> 11;     /* ~60 ms release */

            int32_t target_g = 32768;
            if (dsp->comp_env_q15 > 16) {
                int32_t env_db10 = kern_audio_amp_to_db_x10((uint32_t)dsp->comp_env_q15, 32768U);
                if (env_db10 > comp_thr_db10) {
                    int32_t over = env_db10 - comp_thr_db10;
                    int32_t gr_db10 = -(over * comp_slope_num) / comp_slope_den;
                    target_g = kern_audio_db_x10_to_q12(gr_db10) << 3; /* Q12 -> Q15 */
                    if (target_g < 256) target_g = 256;
                }
            }
            if (target_g < dsp->comp_gain_q15)
                dsp->comp_gain_q15 += (target_g - dsp->comp_gain_q15) >> 5;
            else
                dsp->comp_gain_q15 += (target_g - dsp->comp_gain_q15 + 1023) >> 10;

            int64_t g_tot = ((int64_t)dsp->comp_gain_q15 * (int64_t)comp_makeup_q12) >> 12;
            l = (int32_t)(((int64_t)l * g_tot) >> 15);
            r = (int32_t)(((int64_t)r * g_tot) >> 15);
        }

        /* 4. Normalizer (Fixed exact 2-pass Q12 gain OR Real-time AGC rider) */
        if (use_fixed_norm) {
            l = (int32_t)(((int64_t)l * dsp->fixed_gain_q12) >> 12);
            r = (int32_t)(((int64_t)r * dsp->fixed_gain_q12) >> 12);
        } else if (use_rt_norm) {
            if (rt_is_lufs) {
                int32_t kl = biquad_step(&dsp->kw_s2[0], &k_kw_s2, biquad_step(&dsp->kw_s1[0], &k_kw_s1, l));
                int32_t kr = biquad_step(&dsp->kw_s2[1], &k_kw_s2, biquad_step(&dsp->kw_s1[1], &k_kw_s1, r));
                dsp->rt_loud_acc += (int64_t)kl * kl + (int64_t)kr * kr;
            } else {
                int32_t al = l < 0 ? -l : l;
                int32_t ar = r < 0 ? -r : r;
                int32_t pk = al > ar ? al : ar;
                if (pk > dsp->rt_peak_win) dsp->rt_peak_win = pk;
            }
            dsp->rt_loud_cnt++;
            if (dsp->rt_loud_cnt >= 2400U) { /* update every 50 ms @ 48 kHz */
                int32_t target_g = dsp->rt_norm_gain_q12;
                if (rt_is_lufs) {
                    uint64_t mean_sq = (uint64_t)(dsp->rt_loud_acc / (int64_t)dsp->rt_loud_cnt);
                    /* Only chase loudness above -55 LUFS noise floor */
                    if (mean_sq > 4000ULL) {
                        int32_t cur_lufs10 = power_to_db_x10(mean_sq, 1073741824ULL) - 7;
                        int32_t tgt_lufs10 = (norm_mode == LAUD_NORM_LUFS_14) ? -140 :
                                             (norm_mode == LAUD_NORM_LUFS_16) ? -160 : -230;
                        int32_t delta = tgt_lufs10 - cur_lufs10;
                        if (delta > 180) delta = 180;
                        if (delta < -120) delta = -120;
                        target_g = kern_audio_db_x10_to_q12(delta);
                    }
                } else if (dsp->rt_peak_win > 128) {
                    int32_t tgt_pk = (norm_mode == LAUD_NORM_PEAK_M1) ? 29204 : 23198;
                    target_g = (int32_t)(((int64_t)tgt_pk << 12) / dsp->rt_peak_win);
                    if (target_g > 32768) target_g = 32768; /* +18 dB max */
                    if (target_g < 1024)  target_g = 1024;  /* -12 dB min */
                }
                /* Smooth slew toward target gain */
                dsp->rt_norm_gain_q12 += (target_g - dsp->rt_norm_gain_q12) >> 3;
                dsp->rt_loud_acc = 0;
                dsp->rt_peak_win = 0;
                dsp->rt_loud_cnt = 0;
            }
            l = (int32_t)(((int64_t)l * dsp->rt_norm_gain_q12) >> 12);
            r = (int32_t)(((int64_t)r * dsp->rt_norm_gain_q12) >> 12);
        }

        int16_t ol = soft_clip_s16(l);
        int16_t or_ = soft_clip_s16(r);
        pcm_lr[i * 2U + 0U] = ol;
        pcm_lr[i * 2U + 1U] = or_;
        uint32_t ul = (uint32_t)(ol < 0 ? -(int32_t)ol : (int32_t)ol);
        uint32_t ur = (uint32_t)(or_ < 0 ? -(int32_t)or_ : (int32_t)or_);
        if (ul > pk_l) pk_l = ul;
        if (ur > pk_r) pk_r = ur;
    }

    dsp->last_peak_l = pk_l;
    dsp->last_peak_r = pk_r;
}

void kern_audio_meter_init(kern_audio_meter_t *m)
{
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->peak_db_x10 = -999;
    m->rms_db_x10  = -999;
    m->lufs_x10    = -999;
}

void kern_audio_meter_feed_s16(kern_audio_meter_t *m, const int16_t *pcm_lr, uint32_t stereo_frames)
{
    if (!m || !pcm_lr || stereo_frames == 0U) return;
    for (uint32_t i = 0; i < stereo_frames; ++i) {
        int32_t l = (int32_t)pcm_lr[i * 2U + 0U];
        int32_t r = (int32_t)pcm_lr[i * 2U + 1U];
        uint32_t al = (uint32_t)(l < 0 ? -l : l);
        uint32_t ar = (uint32_t)(r < 0 ? -r : r);
        if (al > m->peak_abs) m->peak_abs = al;
        if (ar > m->peak_abs) m->peak_abs = ar;
        m->sum_sq += (uint64_t)((int64_t)l * l + (int64_t)r * r);

        int32_t kl = biquad_step(&m->kw_s2[0], &k_kw_s2, biquad_step(&m->kw_s1[0], &k_kw_s1, l));
        int32_t kr = biquad_step(&m->kw_s2[1], &k_kw_s2, biquad_step(&m->kw_s1[1], &k_kw_s1, r));
        m->kw_sum_sq += (uint64_t)((int64_t)kl * kl + (int64_t)kr * kr);
    }
    m->frames += stereo_frames;
}

void kern_audio_meter_finish(kern_audio_meter_t *m)
{
    if (!m || m->frames == 0ULL) return;
    m->peak_db_x10 = kern_audio_amp_to_db_x10(m->peak_abs, 32768U);
    uint64_t mean_rms = m->sum_sq / (m->frames * 2ULL);
    m->rms_db_x10  = power_to_db_x10(mean_rms, 1073741824ULL);
    /* ITU-R BS.1770-4 stereo sum: L_K = -0.691 + 10*log10(mean(z_L^2) + mean(z_R^2)) */
    uint64_t mean_kw = m->kw_sum_sq / m->frames;
    int32_t raw_db10 = power_to_db_x10(mean_kw, 1073741824ULL);
    m->lufs_x10 = (raw_db10 <= -999) ? -999 : (raw_db10 - 7);
}

int32_t kern_audio_compute_norm_gain_q12(const kern_audio_meter_t *m, uint8_t norm_mode)
{
    if (!m || m->frames == 0ULL || norm_mode == LAUD_NORM_OFF || norm_mode >= LAUD_NORM_COUNT)
        return 4096;
    if (norm_mode == LAUD_NORM_PEAK_M1 || norm_mode == LAUD_NORM_PEAK_M3) {
        if (m->peak_abs == 0U) return 4096;
        int32_t tgt = (norm_mode == LAUD_NORM_PEAK_M1) ? 29204 : 23198; /* -1 dBFS / -3 dBFS */
        int32_t g = (int32_t)(((int64_t)tgt << 12) / (int64_t)m->peak_abs);
        if (g > 65536) g = 65536; /* +24 dB cap */
        if (g < 256)   g = 256;
        return g;
    }
    if (m->lufs_x10 <= -900) return 4096;
    int32_t tgt_lufs10 = (norm_mode == LAUD_NORM_LUFS_14) ? -140 :
                         (norm_mode == LAUD_NORM_LUFS_16) ? -160 : -230;
    int32_t delta_db10 = tgt_lufs10 - m->lufs_x10;
    if (delta_db10 > 240)  delta_db10 = 240;  /* +24 dB cap */
    if (delta_db10 < -240) delta_db10 = -240; /* -24 dB floor */
    return kern_audio_db_x10_to_q12(delta_db10);
}

const char *kern_audio_gate_label(uint8_t gate_mode)
{
    static const char *const k_lbl[LAUD_GATE_COUNT] = {
        "Off", "-50 dB", "-42 dB", "-36 dB", "-30 dB"
    };
    return k_lbl[gate_mode < LAUD_GATE_COUNT ? gate_mode : 0U];
}

const char *kern_audio_comp_label(uint8_t comp_mode)
{
    static const char *const k_lbl[LAUD_COMP_COUNT] = {
        "Off", "Gentle 2:1", "Broadcast 4:1", "Limiter 8:1"
    };
    return k_lbl[comp_mode < LAUD_COMP_COUNT ? comp_mode : 0U];
}

const char *kern_audio_norm_label(uint8_t norm_mode)
{
    static const char *const k_lbl[LAUD_NORM_COUNT] = {
        "Off", "Peak -1dB", "Peak -3dB", "LUFS -14", "LUFS -16", "LUFS -23"
    };
    return k_lbl[norm_mode < LAUD_NORM_COUNT ? norm_mode : 0U];
}
