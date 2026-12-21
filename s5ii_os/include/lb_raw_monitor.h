#ifndef LB_RAW_MONITOR_H
#define LB_RAW_MONITOR_H

#include <stdint.h>
#include <stdbool.h>

/* Session-only monitoring. Never stored in the clip or the SD configuration. */
#define LB_SCOPE_W 96U
#define LB_SCOPE_H 48U
#define LB_WAVE 1U
#define LB_FALSE 2U
#define LB_CLIP 4U

typedef struct {
    /* Green, in stops below the sensor clip: 0 = clipped, otherwise
     * 1 + sixteenths of a stop under clip, 255 = black or deeper. */
    uint8_t under[LB_SCOPE_H][LB_SCOPE_W];
    bool valid;
    bool preview;
    bool fresh;   /* new samples not yet fully on screen */
} lb_scope_t;

/* Camera keys that reach the stock firmware while the RAW HUD owns input.
 * Bank 1 (front and rear dials: shutter, aperture in M) always passes.
 * ISO adds the ISO key and, for 5 s after it, the confirming half-press.
 * DIALS keeps ISO back, during a take. */
#define LB_EXPO_OFF   0U
#define LB_EXPO_DIALS 1U
#define LB_EXPO_ISO   2U
void kern_input_raw_exposure(uint32_t mode);
/* During a take false colour is held back (the waveform stays); it returns after. */
void kern_raw_monitor_take(bool on);
#define LB_EXPO_COUNTS 6U /* ISO, half-press, front L, front R, rear L, rear R */
uint32_t kern_input_exposure_b0_seen(void);
void kern_input_iso_hint_touch(void);
void kern_input_exposure_counts(uint32_t out[LB_EXPO_COUNTS], uint32_t *b1_seen);
uint32_t kern_input_iso_confirm_ms(void);
uint32_t kern_input_expo_busy_ms(void);
#ifdef LANTERN_HOST_TEST
uint8_t kern_raw_host_scope_code(unsigned v, unsigned black);
void kern_input_host_exposure_mask(uint32_t now, uint32_t b0, uint32_t *keep0, uint32_t *keep1);
void kern_input_host_exposure_press(uint32_t b0_press, uint32_t b1_press, uint32_t keep0);
#endif
void kern_raw_monitor_toggle(uint32_t bit);
void kern_raw_monitor_set_clip(bool on);
void kern_raw_monitor_reset(void);
uint32_t kern_raw_monitor_mode(void);
const lb_scope_t *kern_raw_monitor_samples(void);
void kern_raw_monitor_preview(uint8_t tap, uint8_t crop);
/* During a take the recorder calls the progress callback for scope-only steps
 * in spare frame time. The module draws one step, then reports a full pass. */
bool kern_raw_monitor_scope_only(void);
bool kern_raw_monitor_needs_draw(void);
void kern_raw_monitor_drawn(void);
#endif
