#ifndef KERN_AUDIO_DSP_H
#define KERN_AUDIO_DSP_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ============================================================================
 * Lumix Lightbulb OS — Pure-Integer Audio DSP Engine (0 FP / 0 NEON / 0 alloc)
 *
 * Shared by:
 *   1. Direct RAW Video real-time recording audio chain (kern_raw_rec.c)
 *   2. Standalone on-camera Audio Studio processor for SD/SSD files (mod_audio_fx.c)
 *
 * Stages:
 *   - Noise Gate (smooth Q15 envelope follower, -50..-30 dBFS threshold)
 *   - 3-Band Equalizer (Q28 DF-II-T biquads: Low 100 Hz, Mid 1 kHz, High 8 kHz)
 *   - Dynamic Range Compressor (stereo-linked log-domain gain reduction + makeup)
 *   - Normalizer (Peak -1/-3 dBFS or ITU-R BS.1770-4 K-weighted LUFS -14/-16/-23)
 * ============================================================================ */

enum {
    LAUD_GATE_OFF   = 0,
    LAUD_GATE_M50   = 1, /* -50 dBFS */
    LAUD_GATE_M42   = 2, /* -42 dBFS */
    LAUD_GATE_M36   = 3, /* -36 dBFS */
    LAUD_GATE_M30   = 4, /* -30 dBFS */
    LAUD_GATE_COUNT = 5
};

enum {
    LAUD_COMP_OFF       = 0,
    LAUD_COMP_GENTLE    = 1, /* 2:1 @ -18 dBFS, +3 dB makeup */
    LAUD_COMP_BROADCAST = 2, /* 4:1 @ -14 dBFS, +6 dB makeup */
    LAUD_COMP_LIMITER   = 3, /* 8:1 @ -6 dBFS,  +2 dB makeup */
    LAUD_COMP_COUNT     = 4
};

enum {
    LAUD_NORM_OFF     = 0,
    LAUD_NORM_PEAK_M1 = 1, /* Peak -1.0 dBFS */
    LAUD_NORM_PEAK_M3 = 2, /* Peak -3.0 dBFS */
    LAUD_NORM_LUFS_14 = 3, /* -14.0 LUFS (Web/YouTube) */
    LAUD_NORM_LUFS_16 = 4, /* -16.0 LUFS (Podcast/Mobile) */
    LAUD_NORM_LUFS_23 = 5, /* -23.0 LUFS (EBU R128 Broadcast) */
    LAUD_NORM_COUNT   = 6
};

typedef struct {
    uint8_t enabled;
    uint8_t gate_mode;   /* LAUD_GATE_* */
    int8_t  eq_lo_db;    /* -6, -4, -2, 0, +2, +4, +6 */
    int8_t  eq_mid_db;   /* -6, -4, -2, 0, +2, +4, +6 */
    int8_t  eq_hi_db;    /* -6, -4, -2, 0, +2, +4, +6 */
    uint8_t comp_mode;   /* LAUD_COMP_* */
    uint8_t norm_mode;   /* LAUD_NORM_* */
    uint8_t _pad;
} kern_audio_dsp_cfg_t;

typedef struct {
    int64_t z1, z2;
} kern_biquad_state_t;

typedef struct {
    kern_audio_dsp_cfg_t cfg;
    uint32_t             rate_hz;
    /* Noise gate state */
    int32_t              gate_env_q15;
    int32_t              gate_gain_q15;
    uint32_t             gate_hold_rem;
    /* 3-band EQ biquad states [band 0..2][ch 0..1] */
    kern_biquad_state_t  eq_st[3][2];
    /* Compressor state */
    int32_t              comp_env_q15;
    int32_t              comp_gain_q15;
    /* Streaming AGC normalizer state (for live recording) */
    kern_biquad_state_t  kw_s1[2];
    kern_biquad_state_t  kw_s2[2];
    int64_t              rt_loud_acc;
    uint32_t             rt_loud_cnt;
    int32_t              rt_peak_win;
    int32_t              rt_norm_gain_q12;
    /* Offline fixed normalization gain (Q12, 4096 = 1.0; 0 = use streaming AGC) */
    int32_t              fixed_gain_q12;
    /* Live metering */
    uint32_t             last_peak_l;
    uint32_t             last_peak_r;
} kern_audio_dsp_t;

typedef struct {
    uint64_t frames;
    uint32_t peak_abs;     /* 0..32768 */
    int32_t  peak_db_x10;  /* e.g. -60 = -6.0 dBFS, -999 = silence */
    int32_t  rms_db_x10;   /* e.g. -185 = -18.5 dBFS */
    int32_t  lufs_x10;     /* ITU-R BS.1770-4 K-weighted integrated LUFS * 10 */
    uint64_t sum_sq;
    uint64_t kw_sum_sq;
    kern_biquad_state_t kw_s1[2];
    kern_biquad_state_t kw_s2[2];
} kern_audio_meter_t;

/* Initialize/reset DSP state for streaming (fixed_gain_q12=0) or offline pass-2. */
void kern_audio_dsp_init(kern_audio_dsp_t *dsp, const kern_audio_dsp_cfg_t *cfg,
                         uint32_t rate_hz, int32_t fixed_gain_q12);

/* Process interleaved 16-bit stereo PCM in-place (0 FP/NEON). */
void kern_audio_dsp_process_s16(kern_audio_dsp_t *dsp, int16_t *pcm_lr, uint32_t stereo_frames);

/* Offline 2-pass analyzer: measures exact Peak, RMS, and ITU-R BS.1770-4 LUFS. */
void kern_audio_meter_init(kern_audio_meter_t *m);
void kern_audio_meter_feed_s16(kern_audio_meter_t *m, const int16_t *pcm_lr, uint32_t stereo_frames);
void kern_audio_meter_finish(kern_audio_meter_t *m);

/* Compute exact Q12 linear gain (4096 = 0 dB) to normalize measured audio to norm_mode. */
int32_t kern_audio_compute_norm_gain_q12(const kern_audio_meter_t *m, uint8_t norm_mode);

/* Pure-integer dB conversion helper: dB_x10 (e.g. +60 -> +6.0 dB) to Q12 linear gain. */
int32_t kern_audio_db_x10_to_q12(int32_t db_x10);
/* Pure-integer log10(val / ref) * 200 (tenths of dB, amplitude ratio). */
int32_t kern_audio_amp_to_db_x10(uint32_t amp, uint32_t full_scale);

/* Human-readable preset names for UI */
const char *kern_audio_gate_label(uint8_t gate_mode);
const char *kern_audio_comp_label(uint8_t comp_mode);
const char *kern_audio_norm_label(uint8_t norm_mode);

#endif /* KERN_AUDIO_DSP_H */
