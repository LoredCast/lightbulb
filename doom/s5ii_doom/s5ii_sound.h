#ifndef S5II_SOUND_H
#define S5II_SOUND_H

#include <stdint.h>

typedef struct {
    uint32_t starts;
    uint32_t active_voices;
    uint32_t mixed_frames;
    uint32_t peak_abs;
} s5ii_sound_stats_t;

/* Pure-integer 8-channel DMX -> 16-bit interleaved stereo PCM mixer (0 FP / 0 NEON). */
void s5ii_sound_mix_s16_stereo(int16_t *dst_lr, uint32_t frames, uint32_t out_rate_hz);
void s5ii_sound_get_stats(s5ii_sound_stats_t *out);

#endif
