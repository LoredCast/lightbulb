/*
 * Lumix Lightbulb OS — Pure-Integer Real-Time SMPTE 12M Audio LTC Decoder
 * (kernel/kern_ltc.c)
 *
 * Strictly freestanding, 0 FP/NEON, 0 LSE atomics, 0 heap allocation.
 * Decodes Bi-Phase Mark (Manchester) LTC on both Left and Right channels
 * of the 48 kHz 16-bit stereo mic capture stream. Polarity-independent.
 */
#include "kern_ltc.h"
#include <string.h>

#define LTC_SYNC_WORD 0xBFFCU

typedef struct {
    int32_t  dc_q8;
    int32_t  prev_v;
    int32_t  peak_env;
    int8_t   state;          /* -1, 0, +1 hysteresis polarity */
    uint8_t  half_pending;
    uint8_t  ring_idx;
    uint8_t  bits_seen;
    uint8_t  ring_bits[80];
    uint16_t sync_reg;
    uint64_t sample_idx, last_valid_sample;
    uint64_t last_edge_q8;
    uint32_t t_half_q8;
    uint8_t  have_prev;
    uint8_t  prev_hh, prev_mm, prev_ss, prev_ff, prev_df;
    uint32_t streak;
    uint32_t locked_frames;
    uint32_t start_packed;   /* (hh<<24)|(mm<<16)|(ss<<8)|ff */
    uint32_t cur_packed;
    uint8_t  cur_df;
} ltc_ch_t;

static ltc_ch_t g_ltc_ch[2];
static uint64_t g_last_jam_sample;
static uint32_t g_ltc_rate       = 48000U;
static uint32_t g_ltc_thalf_min  = 1807U;
static uint32_t g_ltc_thalf_max  = 5585U;
static uint32_t g_ltc_dt_glitch  = 877U;
static uint32_t g_ltc_dt_timeout = 13653U;

/* Lock-free snapshot read by HUD / metadata writer (writer = audio callback only). */
static volatile uint32_t g_snap_cur;      /* (hh<<24)|(mm<<16)|(ss<<8)|ff */
static volatile uint32_t g_snap_start;    /* (hh<<24)|(mm<<16)|(ss<<8)|ff */
static volatile uint32_t g_snap_meta;     /* bit0=locked, bit1=ch, bit2=df, bits 8..31=frames_ok */

static inline uint8_t bcd_n(const uint8_t bits[80], unsigned pos, unsigned n)
{
    uint8_t v = 0U;
    for (unsigned i = 0U; i < n; ++i) v |= (uint8_t)((bits[pos + i] & 1U) << i);
    return v;
}

static bool ltc_step_matches(uint8_t h0, uint8_t m0, uint8_t s0, uint8_t f0,
                             uint8_t h1, uint8_t m1, uint8_t s1, uint8_t f1,
                             uint8_t df)
{
    /* Fast check: same second, frame + 1 */
    if (h0 == h1 && m0 == m1 && s0 == s1 && f1 == (uint8_t)(f0 + 1U)) return true;
    /* Second rollover (24, 25, or 30 fps; with optional 29.97 DF skip of :00,:01) */
    uint8_t ns = (uint8_t)(s0 + 1U), nm = m0, nh = h0;
    if (ns >= 60U) {
        ns = 0U;
        nm++;
        if (nm >= 60U) {
            nm = 0U;
            nh = (uint8_t)((nh + 1U) % 24U);
        }
    }
    if (h1 != nh || m1 != nm || s1 != ns) return false;
    if (f0 == 23U || f0 == 24U || f0 == 29U) {
        if (f1 == 0U) return true;
        if (df && f0 == 29U && ns == 0U && (nm % 10U) != 0U && f1 == 2U) return true;
    }
    return false;
}

static void ltc_push_bit(ltc_ch_t *c, uint8_t bit)
{
    c->ring_bits[c->ring_idx] = bit;
    c->ring_idx++;
    if (c->ring_idx >= 80U) c->ring_idx = 0U;
    if (c->bits_seen < 80U) c->bits_seen++;
    c->sync_reg = (uint16_t)((c->sync_reg >> 1) | ((uint16_t)bit << 15));

    if (c->sync_reg != LTC_SYNC_WORD || c->bits_seen < 80U) return;

    uint8_t fb[80];
    unsigned idx = c->ring_idx;
    for (unsigned k = 0U; k < 80U; ++k) {
        fb[k] = c->ring_bits[idx];
        if (++idx >= 80U) idx = 0U;
    }

    uint8_t fu = bcd_n(fb, 0U, 4U),  ft = bcd_n(fb, 8U, 2U);
    uint8_t su = bcd_n(fb, 16U, 4U), st = bcd_n(fb, 24U, 3U);
    uint8_t mu = bcd_n(fb, 32U, 4U), mt = bcd_n(fb, 40U, 3U);
    uint8_t hu = bcd_n(fb, 48U, 4U), ht = bcd_n(fb, 56U, 2U);
    if (fu > 9U || su > 9U || mu > 9U || hu > 9U) return;
    uint8_t ff = (uint8_t)(ft * 10U + fu);
    uint8_t ss = (uint8_t)(st * 10U + su);
    uint8_t mm = (uint8_t)(mt * 10U + mu);
    uint8_t hh = (uint8_t)(ht * 10U + hu);
    uint8_t df = fb[10] ? 1U : 0U;
    if (ff > 29U || ss > 59U || mm > 59U || hh > 23U) return;

    if (c->have_prev &&
        ltc_step_matches(c->prev_hh, c->prev_mm, c->prev_ss, c->prev_ff,
                         hh, mm, ss, ff, df | c->prev_df)) {
        c->streak++;
    } else {
        c->streak = 1U;
    }

    uint32_t packed = ((uint32_t)hh << 24) | ((uint32_t)mm << 16) | ((uint32_t)ss << 8) | ff;
    if (c->streak >= 2U) {
        if (c->locked_frames == 0U) {
            c->start_packed = ((uint32_t)c->prev_hh << 24) | ((uint32_t)c->prev_mm << 16) |
                              ((uint32_t)c->prev_ss << 8) | c->prev_ff;
        }
        c->locked_frames++;
        c->last_valid_sample = c->sample_idx;
        c->cur_packed = packed;
        c->cur_df = df;
    }

    c->have_prev = 1U;
    c->prev_hh = hh; c->prev_mm = mm; c->prev_ss = ss; c->prev_ff = ff; c->prev_df = df;
}

void kern_ltc_reset(uint32_t sample_rate)
{
    if (sample_rate < 8000U || sample_rate > 192000U) sample_rate = 48000U;
    g_ltc_rate       = sample_rate;
    g_ltc_thalf_min  = (uint32_t)(((uint64_t)sample_rate * 256ULL) / 6800ULL);
    g_ltc_thalf_max  = (uint32_t)(((uint64_t)sample_rate * 256ULL) / 2200ULL);
    g_ltc_dt_glitch  = (uint32_t)(((uint64_t)sample_rate * 256ULL) / 14000ULL);
    g_ltc_dt_timeout = (uint32_t)(((uint64_t)sample_rate * 256ULL) / 900ULL);
    uint32_t init_th = (uint32_t)(((uint64_t)sample_rate * 256ULL) / 4174ULL);
    memset(g_ltc_ch, 0, sizeof(g_ltc_ch));
    g_last_jam_sample = 0;
    g_ltc_ch[0].t_half_q8 = init_th;
    g_ltc_ch[1].t_half_q8 = init_th;
    __atomic_store_n(&g_snap_cur, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&g_snap_start, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&g_snap_meta, 0U, __ATOMIC_RELEASE);
}

static void ltc_feed_ch(ltc_ch_t *c, uint8_t ch_idx, const int16_t *pcm_lr, uint32_t stereo_frames)
{
    /* Fast per-block peak scan so silent channels cost ~2 cycles/sample */
    int32_t blk_peak = 0;
    for (uint32_t i = 0U; i < stereo_frames; ++i) {
        int32_t s = pcm_lr[i * 2U + ch_idx];
        int32_t a = s < 0 ? -s : s;
        if (a > blk_peak) blk_peak = a;
    }
    if (blk_peak > c->peak_env) c->peak_env = blk_peak;
    else c->peak_env = (c->peak_env * 7 + blk_peak) >> 3;

    if (c->peak_env < 180) {
        c->sample_idx += stereo_frames;
        c->half_pending = 0U;
        c->bits_seen = 0U;
        c->sync_reg = 0U;
        return;
    }

    int32_t hyst = c->peak_env >> 4;
    if (hyst < 96) hyst = 96;

    for (uint32_t i = 0U; i < stereo_frames; ++i) {
        int32_t raw = (int32_t)pcm_lr[i * 2U + ch_idx];
        c->dc_q8 += ((raw * 256) - c->dc_q8) >> 8;
        int32_t v = raw - (c->dc_q8 >> 8);
        uint64_t idx = c->sample_idx++;

        if (c->state == 0) {
            if (v > hyst) c->state = 1;
            else if (v < -hyst) c->state = -1;
            c->prev_v = v;
            continue;
        }

        if ((c->state > 0 && v < -hyst) || (c->state < 0 && v > hyst)) {
            int32_t dv = v - c->prev_v;
            uint32_t frac_q8 = 128U;
            if (dv != 0) {
                int32_t num = -c->prev_v * 256;
                int32_t f = num / dv;
                if (f < 0) f = 0;
                else if (f > 256) f = 256;
                frac_q8 = (uint32_t)f;
            }
            uint64_t edge_q8 = (idx > 0ULL ? ((idx - 1ULL) << 8) : 0ULL) + (uint64_t)frac_q8;
            c->state = (int8_t)(-c->state);

            if (c->last_edge_q8 != 0ULL && edge_q8 > c->last_edge_q8) {
                uint64_t dt64 = edge_q8 - c->last_edge_q8;
                if (dt64 < (uint64_t)g_ltc_dt_glitch) {
                    c->prev_v = v;
                    continue;
                }
                if (dt64 > (uint64_t)g_ltc_dt_timeout) {
                    c->half_pending = 0U;
                    c->bits_seen = 0U;
                    c->sync_reg = 0U;
                } else {
                    uint32_t dt_q8 = (uint32_t)dt64;
                    uint32_t mid_q8 = c->t_half_q8 + (c->t_half_q8 >> 1);
                    if (dt_q8 < mid_q8) {
                        uint32_t th = (c->t_half_q8 * 7U + dt_q8) >> 3;
                        if (th < g_ltc_thalf_min) th = g_ltc_thalf_min;
                        else if (th > g_ltc_thalf_max) th = g_ltc_thalf_max;
                        c->t_half_q8 = th;
                        if (c->half_pending) {
                            ltc_push_bit(c, 1U);
                            c->half_pending = 0U;
                        } else {
                            c->half_pending = 1U;
                        }
                    } else {
                        uint32_t th = (c->t_half_q8 * 7U + (dt_q8 >> 1)) >> 3;
                        if (th < g_ltc_thalf_min) th = g_ltc_thalf_min;
                        else if (th > g_ltc_thalf_max) th = g_ltc_thalf_max;
                        c->t_half_q8 = th;
                        c->half_pending = 0U;
                        ltc_push_bit(c, 0U);
                    }
                }
            }
            c->last_edge_q8 = edge_q8;
        }
        c->prev_v = v;
    }
}

void kern_ltc_feed_s16(const int16_t *pcm_lr, uint32_t stereo_frames)
{
    if (!pcm_lr || stereo_frames == 0U) return;
    ltc_feed_ch(&g_ltc_ch[0], 0U, pcm_lr, stereo_frames);
    ltc_feed_ch(&g_ltc_ch[1], 1U, pcm_lr, stereo_frames);
    /* Release the mute after three missing 24p labels, even on silence.
     * Keep the jam clock and clip metadata independent of live lock. */
    for (unsigned i = 0; i < 2; ++i) {
        ltc_ch_t *c = &g_ltc_ch[i];
        if (c->locked_frames && c->sample_idx - c->last_valid_sample > g_ltc_rate / 8U) {
            c->locked_frames = c->streak = 0;
            c->have_prev = c->half_pending = c->bits_seen = 0;
            c->sync_reg = 0;
        }
    }
    unsigned ch = g_ltc_ch[1].locked_frames > g_ltc_ch[0].locked_frames;
    const ltc_ch_t *winner = &g_ltc_ch[ch];
    uint32_t cnt = winner->locked_frames;
    if (cnt > 0xFFFFFFU) cnt = 0xFFFFFFU;
    uint32_t meta = cnt ? 1U | (ch << 1) | ((uint32_t)winner->cur_df << 2) | (cnt << 8) : 0U;
    __atomic_store_n(&g_snap_start, winner->start_packed, __ATOMIC_RELAXED);
    __atomic_store_n(&g_snap_cur, winner->cur_packed, __ATOMIC_RELAXED);
    __atomic_store_n(&g_snap_meta, meta, __ATOMIC_RELEASE);
}

void kern_ltc_get(kern_ltc_state_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    uint32_t meta = __atomic_load_n(&g_snap_meta, __ATOMIC_ACQUIRE);
    if (!(meta & 1U)) return;
    uint32_t cur   = __atomic_load_n(&g_snap_cur, __ATOMIC_RELAXED);
    uint32_t start = __atomic_load_n(&g_snap_start, __ATOMIC_RELAXED);
    out->locked     = 1U;
    out->channel    = (uint8_t)((meta >> 1) & 1U);
    out->drop_frame = (uint8_t)((meta >> 2) & 1U);
    out->frames_ok  = meta >> 8;
    out->hh         = (uint8_t)((cur >> 24) & 0xFFU);
    out->mm         = (uint8_t)((cur >> 16) & 0xFFU);
    out->ss         = (uint8_t)((cur >> 8) & 0xFFU);
    out->ff         = (uint8_t)(cur & 0xFFU);
    out->start_hh   = (uint8_t)((start >> 24) & 0xFFU);
    out->start_mm   = (uint8_t)((start >> 16) & 0xFFU);
    out->start_ss   = (uint8_t)((start >> 8) & 0xFFU);
    out->start_ff   = (uint8_t)(start & 0xFFU);
}

/* ---------- LTC Jam-Sync & TOD Timecode Generator (Pure Integer) ---------- */
static volatile uint32_t g_jam_valid;
static uint64_t g_jam_ticks;
static uint32_t g_jam_base_frames;
static uint32_t g_jam_fps;
static uint8_t  g_jam_df;
static bool g_jam_fractional;

void kern_ltc_jam_update(uint64_t now_ticks, uint32_t fps_base, bool fractional)
{
    kern_ltc_state_t st;
    kern_ltc_get(&st);
    if (!st.locked) return;
    uint64_t sample = g_ltc_ch[st.channel].last_valid_sample;
    if (sample == g_last_jam_sample) return;
    g_last_jam_sample = sample;
    if (st.drop_frame) fps_base = 30U;
    if (fps_base < 24U || fps_base > 30U) fps_base = 24U;
    uint32_t total_sec = (uint32_t)st.hh * 3600U + (uint32_t)st.mm * 60U + (uint32_t)st.ss;
    uint32_t fnum = total_sec * fps_base + (uint32_t)(st.ff < fps_base ? st.ff : 0U);
    if (st.drop_frame) {
        uint32_t minutes = total_sec / 60U;
        fnum -= 2U * (minutes - minutes / 10U);
    }
    g_jam_fractional = fractional || st.drop_frame;
    g_jam_ticks       = now_ticks;
    g_jam_base_frames = fnum;
    g_jam_fps         = fps_base;
    g_jam_df          = st.drop_frame;
    __atomic_store_n(&g_jam_valid, 1U, __ATOMIC_RELEASE);
}

bool kern_ltc_jam_valid(void)
{
    return __atomic_load_n(&g_jam_valid, __ATOMIC_ACQUIRE) != 0U;
}

bool kern_ltc_jam_now(uint64_t now_ticks, uint32_t tick_hz,
                      uint8_t *hh, uint8_t *mm, uint8_t *ss, uint8_t *ff, uint8_t *df)
{
    if (!kern_ltc_jam_valid() || tick_hz == 0U || g_jam_fps == 0U) return false;
    uint64_t dt_ticks = (now_ticks >= g_jam_ticks) ? (now_ticks - g_jam_ticks) : 0ULL;
    uint64_t num = g_jam_fps * (g_jam_fractional ? 1000ULL : 1ULL);
    uint64_t den = tick_hz * (g_jam_fractional ? 1001ULL : 1ULL);
    uint64_t add_f = (dt_ticks / den) * num + (dt_ticks % den) * num / den;
    uint64_t day_f = g_jam_df ? 2589408ULL : 86400ULL * (uint64_t)g_jam_fps;
    uint64_t cur_f = ((uint64_t)g_jam_base_frames + add_f) % day_f;
    if (g_jam_df) {
        uint64_t rem = cur_f % 17982U;
        cur_f += 18U * (cur_f / 17982U) + (rem >= 2U ? 2U * ((rem - 2U) / 1798U) : 0U);
    }
    uint32_t tot_s = (uint32_t)(cur_f / (uint64_t)g_jam_fps);
    uint32_t fr    = (uint32_t)(cur_f % (uint64_t)g_jam_fps);
    if (hh) *hh = (uint8_t)((tot_s / 3600U) % 24U);
    if (mm) *mm = (uint8_t)((tot_s / 60U) % 60U);
    if (ss) *ss = (uint8_t)(tot_s % 60U);
    if (ff) *ff = (uint8_t)fr;
    if (df) *df = g_jam_df;
    return true;
}

void kern_tc_from_base(uint8_t base_hh, uint8_t base_mm, uint8_t base_ss,
                       uint32_t elapsed_ms, uint32_t fps_base,
                       uint8_t *hh, uint8_t *mm, uint8_t *ss, uint8_t *ff)
{
    if (fps_base < 24U || fps_base > 60U) fps_base = 24U;
    uint32_t add_s = elapsed_ms / 1000U;
    uint32_t rem_ms = elapsed_ms % 1000U;
    uint32_t tot_s = ((uint32_t)base_hh * 3600U + (uint32_t)base_mm * 60U + (uint32_t)base_ss + add_s) % 86400U;
    uint32_t fr = (rem_ms * fps_base) / 1000U;
    if (fr >= fps_base) fr = fps_base - 1U;
    if (hh) *hh = (uint8_t)(tot_s / 3600U);
    if (mm) *mm = (uint8_t)((tot_s / 60U) % 60U);
    if (ss) *ss = (uint8_t)(tot_s % 60U);
    if (ff) *ff = (uint8_t)fr;
}
