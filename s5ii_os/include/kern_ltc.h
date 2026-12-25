#ifndef KERN_LTC_H
#define KERN_LTC_H

#include <stdint.h>
#include <stdbool.h>

/* Pure-integer, zero-FP/NEON, zero-alloc SMPTE 12M Bi-Phase Mark (LTC)
 * real-time audio decoder for 48 kHz 16-bit stereo mic input (3.5mm jack). */

typedef struct {
    uint8_t  locked;      /* 1 = >=2 consecutive monotonically advancing LTC frames verified */
    uint8_t  channel;     /* 0 = Left, 1 = Right */
    uint8_t  drop_frame;  /* 1 = 29.97 DF (semicolon separator) */
    uint8_t  hh;          /* latest live hours   (0..23) */
    uint8_t  mm;          /* latest live minutes (0..59) */
    uint8_t  ss;          /* latest live seconds (0..59) */
    uint8_t  ff;          /* latest live frames  (0..29) */
    uint8_t  start_hh;    /* first locked frame's timecode (for RAWnnn.TXT metadata) */
    uint8_t  start_mm;
    uint8_t  start_ss;
    uint8_t  start_ff;
    uint8_t  _pad;
    uint32_t frames_ok;   /* total consecutive valid LTC frames decoded on winning channel */
} kern_ltc_state_t;

void kern_ltc_reset(uint32_t sample_rate);
void kern_ltc_feed_s16(const int16_t *pcm_lr, uint32_t stereo_frames);
void kern_ltc_get(kern_ltc_state_t *out);

/* Jam-sync: latch the latest locked LTC frame against CNTVCT so accurate
 * SMPTE timecode continues running even after unplugging the LTC source. */
void kern_ltc_jam_update(uint64_t now_ticks, uint32_t fps_base, bool fractional);
bool kern_ltc_jam_valid(void);
bool kern_ltc_jam_now(uint64_t now_ticks, uint32_t tick_hz,
                      uint8_t *hh, uint8_t *mm, uint8_t *ss, uint8_t *ff, uint8_t *df);
/* Format SMPTE timecode from a base HH:MM:SS + elapsed ms at fps_base (24/25/30). */
void kern_tc_from_base(uint8_t base_hh, uint8_t base_mm, uint8_t base_ss,
                       uint32_t elapsed_ms, uint32_t fps_base,
                       uint8_t *hh, uint8_t *mm, uint8_t *ss, uint8_t *ff);

#endif /* KERN_LTC_H */
