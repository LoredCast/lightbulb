#ifndef LB_SENSOR_H
#define LB_SENSOR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int mode;
    uint32_t width, height, bin, crop_w, crop_h;
} lb_sensor_t;

lb_sensor_t kern_sensor_live(void);
bool kern_sensor_open_gate(lb_sensor_t s);
void kern_sensor_hint(lb_sensor_t s, char *out, size_t cap);
uint32_t kern_raw_live_rcm_pixels(uint8_t crop);
const char *kern_sensor_config_error(uint8_t tap, uint8_t mode, uint8_t codec, uint8_t crop, bool ssd);
size_t kern_sensor_report(char *buf, size_t cap);
size_t kern_sensor_drive_state(char *buf, size_t cap);
bool kern_sensor_trace_active(void);
void kern_sensor_trace_tick(void);
int kern_sensor_trace_toggle(char *detail, size_t cap);
bool kern_rcm_trace_active(void);
bool kern_rcm_trace_sampling(void);
uint32_t kern_rcm_trace_delay_ms(void);
void kern_rcm_trace_tick(void);
int kern_rcm_trace_toggle(char *detail, size_t cap);
/* One-shot encoder test on a synthetic tile; visible and idle only. */
int kern_rcm_encode_test(char *detail, size_t cap);
int kern_rcm_replay_test(char *detail, size_t cap);
int kern_rcm_live_test(char *detail, size_t cap);
/* SRO1 processing registers in the still trace's run order (737 words,
 * no interrupt flags). Read only; format as "<tag> <offset> words" lines. */
/* Kind 9 (0x16240000 + unit << 13): +0x800 trigger, +0x808 state
 * (3 running), +0x80C gate (11da8e850, 11da8fa40); +0x9F0..+0xBFC the
 * range its drivers configure. Read only. */
/* SEN 1:1 CinemaScope replay, including the reader's trailing rows. */
#define RCM_STRIDE 3072U
#define RCM_HEIGHT 2496U
#define RCM_ROWS (RCM_HEIGHT + 8U)
#define RCM_SLOT (RCM_STRIDE * RCM_ROWS * 2U + 4096U)
/* SEN 1:1 open gate (5952 x 3968). Any replay height: active rows,
 * reader rows (8 trailing rows of timing margin, never encoded) and the
 * worst-case stripe output (16 bits per sample over a whole plane). */
#define RCM_OG_HEIGHT 3968U
#define RCM_ROWS_FOR(h) ((h) + 8U)
#define RCM_SLOT_FOR(h) (RCM_STRIDE * RCM_ROWS_FOR(h) * 2U + 4096U)
/* height: active rows to encode, RCM_HEIGHT or RCM_OG_HEIGHT. */
int kern_rcm_scope_open(unsigned height);
/* profile: 2 = Bounded12 (low/mid ISO), 3 = Bounded12High (high ISO / textured). */
void kern_rcm_scope_set_profile(uint8_t profile);
int kern_rcm_scope_close(void);
unsigned kern_rcm_scope_retries(void);
/* Run fn(ctx) once, during the next scope stripe's hardware encode. NULL cancels. */
void kern_rcm_scope_idle(void (*fn)(void *), void *ctx);
int kern_rcm_scope_stripe(const uint16_t *src, unsigned x, unsigned width,
                          uint8_t *dst, size_t capacity, uint32_t *bits, bool verify);

#define RCM_K9_WORDS (4U + 132U)
void kern_rcm_k9_read(unsigned unit, uint32_t w[RCM_K9_WORDS]);
size_t kern_rcm_k9_format(char *out, size_t cap, const char *tag, const uint32_t w[RCM_K9_WORDS]);
/* B2B unit (0x16200000 + unit << 15): every word the stock dump_B2B_*
 * functions read (B2BTOP to AKICK), minus the B2BTOP and PRCH interrupt
 * flags. Read only; formatted as "<tag> <offset> words" lines. */
#define RCM_B2B_WORDS 953U
void kern_rcm_b2b_read(unsigned unit, uint32_t w[RCM_B2B_WORDS]);
size_t kern_rcm_b2b_format(char *out, size_t cap, const char *tag, const uint32_t w[RCM_B2B_WORDS]);
#define RCM_SRO_WORDS 737U
void kern_rcm_sro_read(uint32_t w[RCM_SRO_WORDS]);
void kern_rcm_sro_read_at(uintptr_t sro_base, uint32_t w[RCM_SRO_WORDS]);
size_t kern_rcm_sro_format(char *out, size_t cap, const char *tag, const uint32_t w[RCM_SRO_WORDS]);
/* Matched control fields from both stripes of a saved still this session. */
bool kern_rcm_b2b_route(uint32_t ctl[3]);
/* FW 3.7 counts 27 ISP power bits independently of the job resources. */
#define RCM_ISP_REF_COUNT 27U
bool kern_rcm_isp_refs(uint32_t refs[RCM_ISP_REF_COUNT]);
/* Read-only state of every resource id the firmware tables name (FW 3.7).
 * st[i] is the state of id 0x01000000+i; 0xEE for ids not in the tables,
 * 0xFF when the query fails. Returns false on other firmware. */
#define RCM_RES_COUNT 0x148U
bool kern_rcm_res_survey(uint8_t st[RCM_RES_COUNT]);
size_t kern_rcm_res_format(char *out, size_t cap, const char *tag, const uint8_t st[RCM_RES_COUNT]);
static inline bool kern_capture_trace_active(void)
{
    return kern_sensor_trace_active() || kern_rcm_trace_active();
}
bool kern_memsurvey_active(void);
int kern_memsurvey_toggle(char *detail, size_t cap);
void kern_request_marker_exit(void);

#endif
