/*
 * Pure-integer, lock-free SMP-safe 16-voice DMX SFX mixer for Lumix S5 II Freedoom.
 * Zero FP / zero NEON / zero SDL / zero OSAL calls.
 *
 * Producer ("DOOM" task on Core 0/1) writes per-voice request fields and publishes
 * via atomic req_seq / stop_seq / param updates.
 * Consumer (AUD_OUT callback on Core 2 or host_test) latches pending requests at the
 * start of each block and mixes 16-bit interleaved stereo PCM directly into the DMA ring.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include "doomtype.h"
#include "i_sound.h"
#include "m_config.h"
#include "m_misc.h"
#include "w_wad.h"
#include "z_zone.h"
#include "s5ii_sound.h"

#define S5II_MAX_VOICES 16

int snd_sfxdevice       = SNDDEVICE_SB;
int snd_musicdevice     = SNDDEVICE_NONE;
int snd_samplerate      = 48000;
int snd_cachesize       = 4 * 1024 * 1024;
int snd_maxslicetime_ms = 28;
char *snd_musiccmd      = "";
int opl_io_port         = 0;
char *timidity_cfg_path = "";

typedef struct {
    /* Producer -> consumer request mailbox (wait-free per voice) */
    volatile uint32_t req_seq;
    volatile uint32_t stop_seq;
    const uint8_t    *req_pcm;
    uint32_t          req_len;
    uint32_t          req_rate;
    volatile uint32_t gain_l;    /* 0..255 (updated atomically for I_UpdateSoundParams) */
    volatile uint32_t gain_r;    /* 0..255 */

    /* Consumer-only playback state */
    uint32_t          ack_seq;
    uint32_t          ack_stop;
    volatile uint32_t playing;   /* 1 while active, read by I_SoundIsPlaying */
    const uint8_t    *pcm;
    uint32_t          len;
    uint32_t          pos_fp16;
    uint32_t          src_rate;
} s5ii_voice_t;

static s5ii_voice_t     g_voices[S5II_MAX_VOICES];
static boolean          g_use_sfx_prefix = true;
static volatile uint32_t g_sound_inited  = 0;
static volatile uint32_t g_stat_starts   = 0;
static volatile uint32_t g_stat_frames   = 0;
static volatile uint32_t g_stat_peak     = 0;

static inline uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void compute_gains(int vol, int sep, uint32_t *out_l, uint32_t *out_r)
{
    if (vol < 0) vol = 0;
    if (vol > 127) vol = 127;
    if (sep < 0) sep = 0;
    if (sep > 255) sep = 255;

    *out_l = (uint32_t)((vol * (255 - sep)) >> 7);
    *out_r = (uint32_t)((vol * sep) >> 7);
}

void I_InitSound(boolean use_sfx_prefix)
{
    __atomic_store_n(&g_sound_inited, 0, __ATOMIC_RELEASE);
    g_use_sfx_prefix = use_sfx_prefix;
    memset(g_voices, 0, sizeof(g_voices));
    g_stat_starts = 0;
    g_stat_frames = 0;
    g_stat_peak   = 0;
    __atomic_store_n(&g_sound_inited, 1, __ATOMIC_RELEASE);
}

void I_ShutdownSound(void)
{
    __atomic_store_n(&g_sound_inited, 0, __ATOMIC_RELEASE);
    for (int i = 0; i < S5II_MAX_VOICES; i++)
        __atomic_store_n(&g_voices[i].playing, 0, __ATOMIC_RELEASE);
}

int I_GetSfxLumpNum(sfxinfo_t *sfx)
{
    char namebuf[16];
    if (!sfx)
        return -1;
    if (sfx->link != NULL)
        sfx = sfx->link;

    if (g_use_sfx_prefix)
        M_snprintf(namebuf, sizeof(namebuf), "ds%s", sfx->name);
    else
        M_StringCopy(namebuf, sfx->name, sizeof(namebuf));

    return W_CheckNumForName(namebuf);
}

void I_UpdateSound(void)
{
    /* Mixing is driven asynchronously by AUD_OUT callback (or host_test) */
}

void I_UpdateSoundParams(int channel, int vol, int sep)
{
    if (channel < 0 || channel >= S5II_MAX_VOICES)
        return;
    uint32_t gl = 0, gr = 0;
    compute_gains(vol, sep, &gl, &gr);
    __atomic_store_n(&g_voices[channel].gain_l, gl, __ATOMIC_RELAXED);
    __atomic_store_n(&g_voices[channel].gain_r, gr, __ATOMIC_RELAXED);
}

int I_StartSound(sfxinfo_t *sfxinfo, int channel, int vol, int sep)
{
    if (!__atomic_load_n(&g_sound_inited, __ATOMIC_ACQUIRE) ||
        !sfxinfo || channel < 0 || channel >= S5II_MAX_VOICES)
        return -1;
    if (sfxinfo->lumpnum < 0)
        return -1;

    int lump_len = W_LumpLength(sfxinfo->lumpnum);
    if (lump_len <= 8)
        return -1;

    const uint8_t *data = (const uint8_t *)W_CacheLumpNum(sfxinfo->lumpnum, PU_STATIC);
    if (!data)
        return -1;

    uint16_t fmt      = rd_u16(data + 0);
    uint16_t src_rate = rd_u16(data + 2);
    uint32_t samples  = rd_u32(data + 4);

    if (fmt != 3 || src_rate < 4000 || src_rate > 48000)
        return -1;

    uint32_t avail = (uint32_t)(lump_len - 8);
    if (samples > avail)
        samples = avail;

    const uint8_t *pcm = data + 8;
    uint32_t pcm_len   = samples;
    if (pcm_len > 32) {
        pcm     += 16;
        pcm_len -= 32;
    }
    if (pcm_len == 0)
        return -1;

    uint32_t gl = 0, gr = 0;
    compute_gains(vol, sep, &gl, &gr);

    s5ii_voice_t *v = &g_voices[channel];
    /* Odd req_seq marks update-in-progress so consumer skips latching mid-write */
    uint32_t seq = v->req_seq;
    __atomic_store_n(&v->req_seq, seq + 1U, __ATOMIC_RELEASE);
    v->req_pcm  = pcm;
    v->req_len  = pcm_len;
    v->req_rate = src_rate;
    __atomic_store_n(&v->gain_l, gl, __ATOMIC_RELAXED);
    __atomic_store_n(&v->gain_r, gr, __ATOMIC_RELAXED);
    __atomic_store_n(&v->playing, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&v->req_seq, seq + 2U, __ATOMIC_RELEASE);

    g_stat_starts++;
    return channel;
}

void I_StopSound(int channel)
{
    if (channel < 0 || channel >= S5II_MAX_VOICES)
        return;
    s5ii_voice_t *v = &g_voices[channel];
    __atomic_store_n(&v->playing, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&v->stop_seq, v->stop_seq + 1U, __ATOMIC_RELEASE);
}

boolean I_SoundIsPlaying(int channel)
{
    if (channel < 0 || channel >= S5II_MAX_VOICES)
        return false;
    return __atomic_load_n(&g_voices[channel].playing, __ATOMIC_ACQUIRE) != 0;
}

void I_PrecacheSounds(sfxinfo_t *sounds, int num_sounds)
{
    (void)sounds;
    (void)num_sounds;
}

void s5ii_sound_mix_s16_stereo(int16_t *dst_lr, uint32_t frames, uint32_t out_rate_hz)
{
    if (!dst_lr || frames == 0)
        return;
    if (!__atomic_load_n(&g_sound_inited, __ATOMIC_ACQUIRE)) {
        memset(dst_lr, 0, (size_t)frames * 4U);
        return;
    }
    if (out_rate_hz == 0)
        out_rate_hz = 48000;

    uint32_t steps[S5II_MAX_VOICES];
    uint32_t gains_l[S5II_MAX_VOICES];
    uint32_t gains_r[S5II_MAX_VOICES];
    uint32_t active_mask = 0;

    for (int c = 0; c < S5II_MAX_VOICES; c++) {
        s5ii_voice_t *v = &g_voices[c];

        uint32_t sseq = __atomic_load_n(&v->stop_seq, __ATOMIC_ACQUIRE);
        if (sseq != v->ack_stop) {
            v->ack_stop = sseq;
            v->pcm      = NULL;
            v->len      = 0;
            __atomic_store_n(&v->playing, 0, __ATOMIC_RELEASE);
        }

        uint32_t rseq = __atomic_load_n(&v->req_seq, __ATOMIC_ACQUIRE);
        if ((rseq & 1U) == 0 && rseq != v->ack_seq) {
            const uint8_t *pcm  = v->req_pcm;
            uint32_t       len  = v->req_len;
            uint32_t       rate = v->req_rate;
            if (__atomic_load_n(&v->req_seq, __ATOMIC_ACQUIRE) == rseq) {
                v->ack_seq  = rseq;
                v->pcm      = pcm;
                v->len      = len;
                v->pos_fp16 = 0;
                v->src_rate = rate;
                __atomic_store_n(&v->playing, (pcm && len) ? 1U : 0U, __ATOMIC_RELEASE);
            }
        }

        if (v->pcm && v->len && __atomic_load_n(&v->playing, __ATOMIC_RELAXED)) {
            uint32_t st = (v->src_rate << 16) / out_rate_hz;
            steps[c]   = (st != 0) ? st : 1U;
            gains_l[c] = __atomic_load_n(&v->gain_l, __ATOMIC_RELAXED);
            gains_r[c] = __atomic_load_n(&v->gain_r, __ATOMIC_RELAXED);
            active_mask |= (1U << c);
        } else {
            steps[c] = 0;
        }
    }

    if (active_mask == 0) {
        memset(dst_lr, 0, (size_t)frames * 4U);
        g_stat_frames += frames;
        return;
    }

    uint32_t peak = g_stat_peak;

    for (uint32_t f = 0; f < frames; f++) {
        int32_t acc_l = 0;
        int32_t acc_r = 0;
        uint32_t mask = active_mask;

        while (mask) {
            int c = __builtin_ctz(mask);
            mask &= mask - 1U;
            s5ii_voice_t *v = &g_voices[c];

            uint32_t idx  = v->pos_fp16 >> 16;
            uint32_t frac = v->pos_fp16 & 0xFFFFU;
            if (idx >= v->len) {
                active_mask &= ~(1U << c);
                __atomic_store_n(&v->playing, 0, __ATOMIC_RELEASE);
                continue;
            }

            int32_t s0  = (int32_t)v->pcm[idx] - 128;
            int32_t s1  = (idx + 1U < v->len) ? ((int32_t)v->pcm[idx + 1U] - 128) : 0;
            int32_t smp = s0 + (((s1 - s0) * (int32_t)frac) >> 16);

            acc_l += smp * (int32_t)gains_l[c];
            acc_r += smp * (int32_t)gains_r[c];

            v->pos_fp16 += steps[c];
            if ((v->pos_fp16 >> 16) >= v->len) {
                active_mask &= ~(1U << c);
                __atomic_store_n(&v->playing, 0, __ATOMIC_RELEASE);
            }
        }

        if (acc_l > 32767)  acc_l = 32767;
        if (acc_l < -32768) acc_l = -32768;
        if (acc_r > 32767)  acc_r = 32767;
        if (acc_r < -32768) acc_r = -32768;

        dst_lr[f * 2 + 0] = (int16_t)acc_l;
        dst_lr[f * 2 + 1] = (int16_t)acc_r;

        uint32_t al = (uint32_t)(acc_l < 0 ? -acc_l : acc_l);
        uint32_t ar = (uint32_t)(acc_r < 0 ? -acc_r : acc_r);
        if (al > peak) peak = al;
        if (ar > peak) peak = ar;
    }

    g_stat_peak    = peak;
    g_stat_frames += frames;
}

void s5ii_sound_get_stats(s5ii_sound_stats_t *out)
{
    if (!out)
        return;
    uint32_t active = 0;
    for (int i = 0; i < S5II_MAX_VOICES; i++) {
        if (__atomic_load_n(&g_voices[i].playing, __ATOMIC_ACQUIRE))
            active++;
    }
    out->starts        = g_stat_starts;
    out->active_voices = active;
    out->mixed_frames  = g_stat_frames;
    out->peak_abs      = g_stat_peak;
}

/* Music stubs */
void I_InitMusic(void) {}
void I_ShutdownMusic(void) {}
void I_SetMusicVolume(int volume) { (void)volume; }
void I_PauseSong(void) {}
void I_ResumeSong(void) {}
void *I_RegisterSong(void *data, int len) { (void)data; (void)len; return NULL; }
void I_UnRegisterSong(void *handle) { (void)handle; }
void I_PlaySong(void *handle, boolean looping) { (void)handle; (void)looping; }
void I_StopSong(void) {}
boolean I_MusicIsPlaying(void) { return false; }

void I_BindSoundVariables(void)
{
    M_BindVariable("snd_sfxdevice",   &snd_sfxdevice);
    M_BindVariable("snd_musicdevice", &snd_musicdevice);
    M_BindVariable("snd_samplerate",  &snd_samplerate);
    M_BindVariable("snd_cachesize",   &snd_cachesize);
}
