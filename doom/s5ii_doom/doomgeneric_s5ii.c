/*
 * Lumix S5 II (MC8223 FW 3.7) bare-metal AArch64 backend for doomgeneric.
 * Supports:
 *   - Auto-loading \FREEDOOM.WAD from SD via DFS into 0x1_C27E_0000 if not resident
 *   - Synchronous timed run inside op 0x66 (default 20 s attract mode)
 *   - Background T-Kernel SMP task mode (param0 bit 18) with raw tk_slp_tsk yields
 *     so USB stays alive for live op 0x76 keyboard input via 0x4_C8C0_F100
 *   - Host x86_64 verification build (-DS5II_HOST_TEST)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "doomgeneric.h"
#include "doomkeys.h"
#include "doomtype.h"
#include "i_video.h"
#include "s5ii_runtime.h"
#include "s5ii_palette.h"
#include "s5ii_sound.h"

/* Exported by i_video.c under -DCMAP256 */
extern boolean palette_changed;
extern struct color colors[256];

static uint8_t  g_active_lut[256];
static uint8_t  g_pal0_ref[256 * 3];
static bool     g_pal0_captured = false;
static uint64_t g_start_ticks   = 0;
static uint32_t g_frame_count   = 0;
static uint32_t g_tic_count     = 0;
static uint32_t g_duration_ms   = 20000;
static bool     g_bg_mode       = false;
static bool     g_should_quit   = false;

#ifndef S5II_HOST_TEST
static volatile s5ii_telemetry_t *g_telem   = (volatile s5ii_telemetry_t *)S5II_TELEMETRY_UNCACHED;
static volatile s5ii_keyring_t   *g_keyring = (volatile s5ii_keyring_t *)S5II_KEYRING_UNCACHED;
static s5ii_jmp_buf g_exit_env;
static uint64_t g_bg_loaded_bytes = 0;
static uint64_t g_bg_param0       = 0;

/* Proven RTOS DFS & T-Kernel function pointer types */
typedef uint16_t (*dfs_open_fn)(uint64_t vol, uint64_t *fh_out, const char *path,
                                uint32_t access, uint32_t flags, void *opt);
typedef uint16_t (*dfs_read_fn)(uint64_t fh, void *buf, uint32_t len,
                                uint32_t *bytes_out, uint32_t flag, void *opt);
typedef uint16_t (*dfs_close_fn)(uint64_t fh, void *opt);

typedef int32_t  (*tk_cre_tsk_fn)(const s5ii_T_CTSK *pk_ctsk);
typedef int32_t  (*tk_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void     (*tk_exd_tsk_fn)(void);
typedef int32_t  (*tk_slp_tsk_fn)(int32_t tmout_ms);
typedef uint32_t (*tsk4302_prefilter_fn)(const uint32_t *msg);
typedef uint32_t (*disp_set_mask_fn)(uint32_t pipe, uint32_t mask,
                                     void *cb_arg, void (*cb)(void *));
typedef void     (*aud_void_fn)(void);
typedef void     (*aud_play_init_fn)(uint32_t sample_freq, uint32_t bit_depth,
                                     uint32_t ch_num, uint32_t downconvert_hdmi);
typedef void     (*aud_play_start_srv_fn)(void *base_adr, uint32_t buf_size,
                                          uint32_t page_size, void (*cb)(void *buf));
typedef void     (*aud_play_mute_fn)(uint8_t flag);
typedef void     (*aud_osal_dly_fn)(uint32_t ms);
typedef int32_t  (*crus_reg_read_fn)(uint32_t reg, uint32_t *val_out);

/* OSAL Audio playback state: plain 2ch stereo on AUIF unit 0 (mode=0).
 * The codec speaker mixers use AIF1RX1/2, so the 4ch dual-unit path is not
 * required and its unit-pairing can glitch.  48 kHz, 24-bit in 32-bit slots,
 * 4 x 1024-frame blocks (block_bytes = 0x2000 = 8,192 B, ring = 32 KiB = 42.7 ms). */
#define S5II_AUD_RATE_HZ      48000U
#define S5II_AUD_BLOCK_FRAMES 1024U   /* MUST be multiple of 256 (0x1_1DA5_3D94); 21.33 ms/block */
#define S5II_AUD_CH           2U      /* ch_count=2 -> mode=0 (AUIF unit 0 stereo) */
#define S5II_AUD_SAMPLE_BYTES 4U      /* bits_enum=2 -> 24-bit in 32-bit slots */
#define S5II_AUD_FRAME_BYTES  (S5II_AUD_CH * S5II_AUD_SAMPLE_BYTES) /* 8 B/frame */
#define S5II_AUD_BLOCK_BYTES  (S5II_AUD_BLOCK_FRAMES * S5II_AUD_FRAME_BYTES) /* 0x2000 = 8,192 B */
#define S5II_AUD_NUM_BLOCKS   4U
#define S5II_AUD_RING_BYTES   (S5II_AUD_NUM_BLOCKS * S5II_AUD_BLOCK_BYTES)   /* 32,768 B */

/* Contiguous 48-byte diagnostic block (readable in one --peek75 <g_audio_diag> 48) */
typedef struct {
    uint32_t started;       /* +0x00: 1 while 0x1_1DA5_5CF0 stream active */
    uint32_t running;       /* +0x04: 1 while mixer active */
    uint32_t stop_req;      /* +0x08: BG exit requested TSK4302 OSAL stop */
    uint32_t stopped;       /* +0x0C: 1 after 0x1_1DA5_63A0(0) ran */
    uint32_t cb_entered;    /* +0x10: every s5ii_doom_audio_cb entry */
    uint32_t cb_hits;       /* +0x14: blocks actually filled + flushed */
    uint32_t cb_bad;        /* +0x18: rejected callback args */
    uint32_t route_rc;      /* +0x1C: 0x1_1DA5_5830 return code */
    uint32_t play_rc;       /* +0x20: 0x1_1DA5_5CF0 return code */
    uint32_t cb_last_buf;   /* +0x24: low 32 bits of last filled block VA */
    uint32_t cb_last_bytes; /* +0x28: byte length filled on last callback */
    uint32_t cb_last_idx;   /* +0x2C: ring block index on last callback */
} s5ii_audio_diag_t;

static uint8_t                    g_audio_ring[S5II_AUD_RING_BYTES] __attribute__((aligned(128)));
static int16_t                    g_audio_mix_tmp[S5II_AUD_BLOCK_FRAMES * 2U];
static volatile s5ii_audio_diag_t g_audio_diag;
static volatile uint32_t          g_audio_acquired    = 0;
static volatile uint32_t          g_audio_vol_changed = 0;
static uint8_t                    g_audio_saved_vol   = 0;
static volatile uint32_t          g_audio_tone        = 0;
static uint32_t                   g_audio_tone_frame  = 0;

/* Fill `frames` 4-channel 32-bit PCM frames (<= S5II_AUD_BLOCK_FRAMES) into `dst`.
 * Uses static .bss g_audio_mix_tmp (zero stack usage inside AUD_OUT). */
static void s5ii_audio_fill_block(int32_t *dst, uint32_t frames)
{
    if (frames > S5II_AUD_BLOCK_FRAMES)
        frames = S5II_AUD_BLOCK_FRAMES;

    if (g_audio_tone) {
        /* Diagnostic 667 Hz sine on the audible left-justified lane [31:8].
         * 64-entry table, linear interpolation, 25% full scale (+/-0x400000).
         * A sine (instead of the old square lane test) makes any block-rate
         * tick or cache/DMA corruption audible as roughness. */
        static const int32_t sine64[64] = {
                  0,    411114,    818268,   1217542,   1605091,   1977181,   2330230,   2660838,
            2965821,   3242241,   3487436,   3699046,   3875032,   4013699,   4113712,   4174107,
            4194304,   4174107,   4113712,   4013699,   3875032,   3699046,   3487436,   3242241,
            2965821,   2660838,   2330230,   1977181,   1605091,   1217542,    818268,    411114,
                  0,   -411114,   -818268,  -1217542,  -1605091,  -1977181,  -2330230,  -2660838,
           -2965821,  -3242241,  -3487436,  -3699046,  -3875032,  -4013699,  -4113712,  -4174107,
           -4194304,  -4174107,  -4113712,  -4013699,  -3875032,  -3699046,  -3487436,  -3242241,
           -2965821,  -2660838,  -2330230,  -1977181,  -1605091,  -1217542,   -818268,   -411114,
        };
        const uint32_t step = 59682149U; /* 667 Hz * 2^32 / 48000 */
        uint32_t ph = g_audio_tone_frame;
        for (uint32_t i = 0; i < frames; i++) {
            uint32_t idx  = (ph >> 26) & 63U;
            uint32_t frac = (ph >> 18) & 0xFFU;
            int32_t  s0   = sine64[idx];
            int32_t  s1   = sine64[(idx + 1U) & 63U];
            int32_t  s    = s0 + (((s1 - s0) * (int32_t)frac) >> 8);
            int32_t  out  = s << 8; /* 24-bit [31:8] */
            dst[i * 2U + 0U] = out;
            dst[i * 2U + 1U] = out;
            ph += step;
        }
        g_audio_tone_frame = ph;
        return;
    }

    s5ii_sound_mix_s16_stereo(g_audio_mix_tmp, frames, S5II_AUD_RATE_HZ);
    for (uint32_t i = 0; i < frames; i++) {
        /* 24-bit PCM is left-justified in the 32-bit AUIF slot ([31:8]), matching
         * the audible 667 Hz half of the lane test (0x40000000).  The old <<8
         * put SFX in [23:0], ~48 dB down and inaudible on this codec. */
        int32_t l = ((int32_t)g_audio_mix_tmp[i * 2U + 0U]) << 16;
        int32_t r = ((int32_t)g_audio_mix_tmp[i * 2U + 1U]) << 16;
        dst[i * 2U + 0U] = l;
        dst[i * 2U + 1U] = r;
    }
}

/* Runs inside AUD_OUT (Core 2) via 0x1_1DA5_4420 (manager wrapper).
 * 0x1_1D3D_B130 calls 0x1_1DA5_4420(&info); for mode=0x10 it accumulates
 * (info->bytes << 1) until >= block_bytes (0x2000), then calls our user callback
 * with x0 = pcm_buf (0x1_1DA5_4540: ldr x0,[x0]; blr x1).
 * Accept direct ring pointers first, with fallback to ce_aud_cb_info_t* if called directly. */
static void s5ii_doom_audio_cb(void *arg)
{
    uintptr_t base  = (uintptr_t)g_audio_ring;
    uintptr_t limit = base + S5II_AUD_RING_BYTES - S5II_AUD_BLOCK_BYTES;
    uintptr_t p     = 0;
    uint32_t  bytes = 0;

    __atomic_fetch_add(&g_audio_diag.cb_entered, 1, __ATOMIC_RELAXED);

    uintptr_t raw_arg = (uintptr_t)arg;
    uintptr_t raw_cached = (raw_arg >= 0x400000000UL && raw_arg < 0x700000000UL)
                           ? (raw_arg - 0x300000000UL) : raw_arg;

    if (raw_cached >= base && raw_cached <= limit && (raw_cached & 3U) == 0U) {
        /* Proven 0x1_1DA5_4420 wrapper ABI: arg is the PCM block pointer itself */
        p     = raw_cached;
        bytes = S5II_AUD_BLOCK_BYTES;
        __atomic_store_n(&g_audio_diag.cb_last_idx,
                         (uint32_t)((raw_cached - base) / S5II_AUD_BLOCK_BYTES),
                         __ATOMIC_RELAXED);
    } else if (arg != NULL) {
        /* Fallback for direct AUD_OUT cb(&info) convention */
        s5ii_aud_cb_info_t *info = (s5ii_aud_cb_info_t *)arg;
        uintptr_t ib = (uintptr_t)info->buf;
        uintptr_t ib_cached = (ib >= 0x400000000UL && ib < 0x700000000UL)
                              ? (ib - 0x300000000UL) : ib;
        if (ib_cached >= base && ib_cached <= limit && (ib_cached & 3U) == 0U &&
            info->bytes >= S5II_AUD_FRAME_BYTES &&
            (info->bytes & (S5II_AUD_FRAME_BYTES - 1U)) == 0U &&
            info->bytes <= S5II_AUD_BLOCK_BYTES) {
            p     = ib_cached;
            bytes = info->bytes;
            __atomic_store_n(&g_audio_diag.cb_last_idx, info->block_idx, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&g_audio_diag.cb_bad, 1, __ATOMIC_RELAXED);
            return;
        }
    } else {
        __atomic_fetch_add(&g_audio_diag.cb_bad, 1, __ATOMIC_RELAXED);
        return;
    }

    if (__atomic_load_n(&g_audio_diag.running, __ATOMIC_ACQUIRE)) {
        s5ii_audio_fill_block((int32_t *)p, bytes / S5II_AUD_FRAME_BYTES);
    } else {
        memset((void *)p, 0, bytes);
    }
    s5ii_dc_cvac_range(p, bytes);
    __atomic_store_n(&g_audio_diag.cb_last_buf, (uint32_t)p, __ATOMIC_RELAXED);
    __atomic_store_n(&g_audio_diag.cb_last_bytes, bytes, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_audio_diag.cb_hits, 1, __ATOMIC_RELAXED);
}

/* Read-only CS47L35 + Play_Init/F4B0 mailbox/CTX state snapshot (zero writes; OSAL context only) */
static void s5ii_audio_log_live_state(const char *tag)
{
    aud_void_fn      bus_lock   = (aud_void_fn)S5II_CRUS_BUS_LOCK_VA;
    crus_reg_read_fn reg_read   = (crus_reg_read_fn)S5II_CRUS_REG_READ_VA;
    aud_void_fn      bus_unlock = (aud_void_fn)S5II_CRUS_BUS_UNLOCK_VA;
    static const uint16_t k_live_regs[] = { 0x0400U, 0x0409U, 0x0411U, 0x0415U, 0x0429U, 0x1700U };
    uint32_t rv[6] = {0};
    for (size_t i = 0; i < 6U; i++) {
        uint32_t v = 0xFFFFU;
        bus_lock();
        int32_t r = reg_read((uint32_t)k_live_regs[i], &v);
        bus_unlock();
        rv[i] = (r == 0) ? (v & 0xFFFFU) : 0xEEEEU;
    }
    const volatile uint8_t  *pcfg = (const volatile uint8_t  *)0x115CB8590UL;
    const volatile uint8_t  *cctx = (const volatile uint8_t  *)0x115CB8158UL;
    const volatile uint8_t  *mbox = (const volatile uint8_t  *)0x115CB7EB0UL;
    const volatile uint32_t *mute = (const volatile uint32_t *)0x115CB8580UL;
    uint16_t pcfg_gain = *(const volatile uint16_t *)0x115CB85B4UL;
    uint32_t fsm_now   = *(const volatile uint32_t *)S5II_AUD_FSM_MODE_VA;
    printf("S5II DOOM: LIVE(%s) CRUS 0400=%04x 0409=%04x 0411=%04x 0415=%04x 0429=%04x 1700=%04x\n",
           tag, (unsigned)rv[0], (unsigned)rv[1], (unsigned)rv[2],
           (unsigned)rv[3], (unsigned)rv[4], (unsigned)rv[5]);
    printf("S5II DOOM: LIVE(%s) CFG fsm=%u hdmi=%u hp=%u sp=%u gain=0x%04x cur=%u/%u act=%u/%u ctx_g=%02x%02x m=%x/%x/%x\n",
           tag, (unsigned)fsm_now, (unsigned)pcfg[0x0B], (unsigned)pcfg[0x0C], (unsigned)pcfg[0x0D],
           (unsigned)pcfg_gain, (unsigned)cctx[0x23], (unsigned)cctx[0x24],
           (unsigned)cctx[0x29], (unsigned)cctx[0x28],
           (unsigned)cctx[0x0D], (unsigned)cctx[0x0C],
           (unsigned)mute[0], (unsigned)mute[1], (unsigned)mute[2]);
    printf("S5II DOOM: LIVE(%s) F4B0_MBOX hp=%u sp=%u pend=%u fs_pend=%u\n",
           tag, (unsigned)mbox[0x08], (unsigned)mbox[0x14],
           (unsigned)mbox[0x0B], (unsigned)mbox[0x0C]);
}

static void s5ii_audio_osal_stop(void)
{
    __atomic_store_n(&g_audio_diag.running, 0, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&g_audio_diag.started, 0, __ATOMIC_ACQ_REL) == 1U) {
        aud_play_mute_fn mute_fn = (aud_play_mute_fn)S5II_AUD_PLAY_MUTE_VA;
        aud_void_fn      stop_fn = (aud_void_fn)S5II_AUD_PLAY_STOP_SRV;
        mute_fn(0U); /* AUD_AvuPlayMute(0), matching 0x1_1F82_0328 */
        stop_fn();   /* AVIO_AUDIO_Play_Stop(): F4B0(0,0) + 0x1_1DA5_63A0(0) */
        g_audio_diag.stopped = 1U;
    }
    if (__atomic_exchange_n(&g_audio_acquired, 0, __ATOMIC_ACQ_REL) == 1U) {
        if (*(volatile uint8_t *)S5II_AUD_CH0_STATE_VA == 0U) {
            aud_void_fn rel_fn = (aud_void_fn)S5II_AUD_RELEASE_VA;
            rel_fn(); /* AUD_avchd_release(): mode 2->0 */
        }
    }
    if (__atomic_exchange_n(&g_audio_vol_changed, 0, __ATOMIC_ACQ_REL) == 1U) {
        aud_play_mute_fn vol_fn = (aud_play_mute_fn)S5II_AUD_SET_VOL_VA;
        vol_fn(g_audio_saved_vol);
    }
}

static void s5ii_audio_osal_start(uint64_t param0)
{
    memset((void *)&g_audio_diag, 0, sizeof(g_audio_diag));
    g_audio_acquired    = 0;
    g_audio_vol_changed = 0;
    g_audio_saved_vol   = 0;
    g_audio_tone        = (param0 & S5II_PARAM_AUDIO_TONE) ? 1U : 0U;
    g_audio_tone_frame  = 0;

    if (!(param0 & (S5II_PARAM_AUDIO | S5II_PARAM_AUDIO_TONE)))
        return;

    /* Hard safety guards (T13_AUDIO_NEON_NEXT.md):
     * Refuse to start if ch0 is already running, user_cb[0] is non-NULL,
     * audio FSM is not IDLE/free, or ring crosses a 64 MiB boundary. */
    uint64_t cb0      = *(volatile uint64_t *)S5II_AUD_MGR_CB0_VA;
    uint8_t  ch0_st   = *(volatile uint8_t  *)S5II_AUD_CH0_STATE_VA;
    uint32_t fsm_mode = *(volatile uint32_t *)S5II_AUD_FSM_MODE_VA;
    uint32_t fsm_busy = *(volatile uint32_t *)S5II_AUD_FSM_BUSY_VA;
    /* Proven from 0x1_0F93_F110 (HDMAC dev=0x44 translator) and 0x1_1D5D_9094:
     *   - HDMAC requires physical/uncached 0x4_xxxx_xxxx (0x4_0000_0000..0x7_FFFF_FFFF);
     *     cached 0x1_ underflows (addr - 0x4_0000_0000) and fails Dd_Hdmac_Ctrl_Common silently!
     *   - 0x1_1D5D_9094 requires 128-byte alignment (tst x0, #0x7f).
     *   - 0x1_1CE1_8E0C requires single 64 MiB window ((addr>>26) == ((addr+size)>>26)). */
    uintptr_t ring_va  = (uintptr_t)g_audio_ring;
    uintptr_t ring_dma = ring_va + 0x300000000UL;
    if (cb0 != 0UL) {
        g_audio_diag.route_rc = 0xE1U;
        printf("S5II DOOM: audio refused (user_cb0=0x%x busy)\n", (unsigned)(cb0 & 0xFFFFFFFFU));
        return;
    }
    if (ch0_st != 0U) {
        g_audio_diag.route_rc = 0xE2U;
        printf("S5II DOOM: audio refused (ch0_state=%u running)\n", (unsigned)ch0_st);
        return;
    }
    if (fsm_mode != 0U) {
        g_audio_diag.route_rc = 0xE3U;
        printf("S5II DOOM: audio refused (fsm_mode=%u != 0)\n", (unsigned)fsm_mode);
        return;
    }
    if (fsm_busy != 0U) {
        g_audio_diag.route_rc = 0xE4U;
        printf("S5II DOOM: audio refused (fsm_busy=%u != 0)\n", (unsigned)fsm_busy);
        return;
    }
    if ((ring_dma & 0x7FUL) != 0UL ||
        (ring_dma >> 26) != ((ring_dma + sizeof(g_audio_ring)) >> 26)) {
        g_audio_diag.route_rc = 0xE5U;
        printf("S5II DOOM: audio refused (ring alignment/64MiB check failed)\n");
        return;
    }

    /* Pre-fill ring via cached 0x1_ VA and clean D-cache to PoC so HDMAC sees PCM */
    if (g_audio_tone) {
        for (uint32_t b = 0; b < S5II_AUD_NUM_BLOCKS; b++) {
            int32_t *blk = (int32_t *)(g_audio_ring + b * S5II_AUD_BLOCK_BYTES);
            s5ii_audio_fill_block(blk, S5II_AUD_BLOCK_FRAMES);
        }
    } else {
        memset(g_audio_ring, 0, sizeof(g_audio_ring));
    }
    s5ii_dc_cvac_range(ring_va, sizeof(g_audio_ring));

    /* Official Panasonic OSAL Audio Service sequence (proven from 0x1_1F82_0280 + 0x1_1CE1_8xxx):
     *   0. If menu speaker vol == 0 in cold Service Mode, temporarily raise to 10 (restored on stop)
     *   1. AUD_avchd_acquire()                   -> FSM mode 0->2 (codec/domain wake)
     *   2. AVIO_AUDIO_Play_Init(2, 1, 4, 0)      -> posts F7C0/F700 to codec task + 5830 route
     *   3. osal_dly_tsk(100)                     -> let Core 0 codec task finish I2C rate/vol setup
     *   4. AVIO_AUDIO_Play_Start(ring,32K,8K,cb)-> 5CF0 DMA start + posts F4B0 speaker amp ON
     *   5. osal_dly_tsk(50)                      -> let codec task power on/unmute speaker amp */
    aud_void_fn           acq_fn   = (aud_void_fn)S5II_AUD_ACQUIRE_VA;
    aud_play_init_fn      init_fn  = (aud_play_init_fn)S5II_AUD_PLAY_INIT_VA;
    aud_play_start_srv_fn start_fn = (aud_play_start_srv_fn)S5II_AUD_PLAY_START_SRV;
    aud_play_mute_fn      vol_fn   = (aud_play_mute_fn)S5II_AUD_SET_VOL_VA;
    aud_osal_dly_fn       dly_fn   = (aud_osal_dly_fn)S5II_AUD_OSAL_DLY_VA;

    uint8_t orig_vol = *(volatile uint8_t *)S5II_AUD_SPK_VOL_VA;
    if (orig_vol == 0U || orig_vol > 6U) {
        g_audio_saved_vol = orig_vol;
        vol_fn(6U); /* 0x1_1CDF_D170 valid enum is 1..6 (6 = max 0x0273; >6 falls to 0x0200 mute!) */
        __atomic_store_n(&g_audio_vol_changed, 1U, __ATOMIC_RELEASE);
    }

    acq_fn();
    uint32_t mode_after = *(volatile uint32_t *)S5II_AUD_FSM_MODE_VA;
    if (mode_after != 2U) {
        g_audio_diag.route_rc = 0xE6U;
        if (__atomic_exchange_n(&g_audio_vol_changed, 0U, __ATOMIC_ACQ_REL) == 1U)
            vol_fn(g_audio_saved_vol);
        printf("S5II DOOM: AUD_avchd_acquire failed (fsm_mode=%u)\n", (unsigned)mode_after);
        return;
    }
    __atomic_store_n(&g_audio_acquired, 1U, __ATOMIC_RELEASE);

    /* SampleFreq=2 (48kHz), BitDepth=1 (24-bit), ch_num=4 (mode=0x10), downconvert_hdmi=0 */
    init_fn(2U, 1U, S5II_AUD_CH, 0U);
    dly_fn(100U);

    __atomic_store_n(&g_audio_diag.running, 1U, __ATOMIC_RELEASE);
    start_fn((void *)ring_dma, S5II_AUD_RING_BYTES, S5II_AUD_BLOCK_BYTES, s5ii_doom_audio_cb);
    dly_fn(100U);

    uint64_t cb0_after = *(volatile uint64_t *)S5II_AUD_MGR_CB0_VA;
    uint8_t  ch0_after = *(volatile uint8_t  *)S5II_AUD_CH0_STATE_VA;
    uint8_t  spk_vol   = *(volatile uint8_t  *)S5II_AUD_SPK_VOL_VA;
    if (cb0_after == (uint64_t)(uintptr_t)s5ii_doom_audio_cb && ch0_after == 2U) {
        g_audio_diag.play_rc = 0U;
        __atomic_store_n(&g_audio_diag.started, 1U, __ATOMIC_RELEASE);
    } else {
        g_audio_diag.play_rc = 0xE7U;
        __atomic_store_n(&g_audio_diag.running, 0U, __ATOMIC_RELEASE);
        if (ch0_after == 0U && __atomic_exchange_n(&g_audio_acquired, 0U, __ATOMIC_ACQ_REL) == 1U) {
            aud_void_fn rel_fn = (aud_void_fn)S5II_AUD_RELEASE_VA;
            rel_fn();
        }
        if (__atomic_exchange_n(&g_audio_vol_changed, 0U, __ATOMIC_ACQ_REL) == 1U)
            vol_fn(g_audio_saved_vol);
    }
    printf("S5II DOOM: AVIO_AUDIO_Play start 48k/24b/%uch tone=%u vol=%u(was %u) ch0=%u rc=0x%x\n",
           (unsigned)S5II_AUD_CH, (unsigned)g_audio_tone, (unsigned)spk_vol, (unsigned)orig_vol,
           (unsigned)ch0_after, (unsigned)g_audio_diag.play_rc);

    s5ii_audio_log_live_state("START");
}

/* OSAL DISP Pipe-0 GR1 hide/restore state (only touched from op 0x66 or TSK4302 OSAL contexts) */
static volatile uint32_t g_disp_gr1_hidden  = 0;
static volatile uint32_t g_disp_restore_req = 0;
static volatile uint32_t g_disp_restored    = 0;
static uint32_t          g_disp_saved_mask  = 0;

static void s5ii_disp_osal_restore_gr1(void)
{
    if (__atomic_exchange_n(&g_disp_gr1_hidden, 0, __ATOMIC_ACQ_REL) == 1U) {
        disp_set_mask_fn set_mask = (disp_set_mask_fn)S5II_DISP_SET_MASK_VA;
        (void)set_mask(0, g_disp_saved_mask, NULL, NULL);
        g_disp_restored = 1;
    }
}

static void s5ii_disp_osal_hide_gr1(uint64_t param0)
{
    g_disp_gr1_hidden  = 0;
    g_disp_restore_req = 0;
    g_disp_restored    = 0;
    g_disp_saved_mask  = 0;

    if (!(param0 & S5II_PARAM_HIDE_GR1))
        return;

    volatile uint32_t *req_masks = (volatile uint32_t *)S5II_DISP_REQ_MASKS_VA;
    volatile uint32_t *eff_masks = (volatile uint32_t *)S5II_DISP_EFF_MASKS_VA;
    uint32_t orig = req_masks[0];
    uint32_t eff  = eff_masks[0];

    /* Only clear bit 4 (GR1) if currently set and mask satisfies (mask & 0xC) != 0xC */
    if ((orig & S5II_DISP_MASK_GR1) == 0 || (orig & 0x0CU) == 0x0CU) {
        printf("S5II DOOM: DISP hide GR1 skipped (req=0x%x eff=0x%x)\n",
               (unsigned)orig, (unsigned)eff);
        return;
    }

    uint32_t new_mask = orig & ~S5II_DISP_MASK_GR1;
    g_disp_saved_mask = orig;
    g_disp_gr1_hidden = 1;
    __asm__ volatile("dmb ishst" ::: "memory");

    disp_set_mask_fn set_mask = (disp_set_mask_fn)S5II_DISP_SET_MASK_VA;
    uint32_t rc = set_mask(0, new_mask, NULL, NULL);
    if (rc != 0)
        g_disp_gr1_hidden = 0;
    printf("S5II DOOM: DISP hide GR1 req=0x%x eff=0x%x -> 0x%x rc=%u\n",
           (unsigned)orig, (unsigned)eff, (unsigned)new_mask, (unsigned)rc);
}

/* Native camera button state captured from TSK1019 (src=0x0013, evt=0x0011F001) */
static volatile uint32_t g_cam_hook_active  = 0;
static volatile uint32_t g_cam_suppress_ui  = 1;
static volatile int32_t  g_cam_in_hook      = 0;
static volatile uint32_t g_cam_b0_held      = 0;
static volatile uint32_t g_cam_b2_held      = 0;
static volatile uint32_t g_cam_k19_hits     = 0;
static volatile uint32_t g_cam_suppressed   = 0;
static bool              g_cam_hooked       = false;

/* Previous debounced native state + small key event queue for DG_GetKey() */
static uint32_t g_prev_b0      = 0;
static uint32_t g_prev_b2      = 0;
static bool     g_prev_fire    = false;
static uint8_t  g_weapon_idx   = 0;
static uint8_t  g_weapon_held  = 0;
static uint16_t g_native_q[32];
static uint32_t g_native_head  = 0;
static uint32_t g_native_tail  = 0;

static void native_q_push(uint8_t doom_key, int pressed)
{
    if ((g_native_head - g_native_tail) >= 32)
        return;
    g_native_q[g_native_head & 31U] = (uint16_t)((pressed ? 0x100U : 0U) | doom_key);
    g_native_head++;
}

static void s5ii_flush_code_smp(uintptr_t addr, size_t len)
{
    uintptr_t p = addr & ~(uintptr_t)63;
    uintptr_t end = addr + len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64;
    }
    __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
}

/*
 * Hook called on Core 2 from TSK4302 @ 0x1_1D0A_BA10 (replacing bl 0x1_1D0A_ACC0).
 *
 * Test 1 vs Test 2 proved:
 *   - Stock 0x1_1D0A_ACC0(msg) MUST run on TSK1019 events to ACK/release the
 *     TSK1019 event slot; skipping orig(msg) completely stalls TSK1019 after 1 press.
 *   - Stock 0x1_1D0A_ACC0(msg) also reads the 3 button banks at p[0..11] to drive
 *     camera menus/shutter/REC.
 *
 * Fix:
 *   1. Read held + edge words (p[0]/p[1]/p[3] and p[8]/p[9]/p[11]) so presses and
 *      releases are both tracked cleanly and can never stick.
 *   2. When g_cam_suppress_ui is set: save p[0..11], zero p[0..11] (leaving slot
 *      metadata p[12..21] untouched), call stock 0x1_1D0A_ACC0(msg) so TSK1019
 *      gets its normal ACK while seeing zero buttons pressed, restore p[0..11],
 *      and return 1 so TSK4302 skips 0x1_1CFE_2E80 as well.
 */
static uint32_t s5ii_doom_tsk4302_hook(const uint32_t *msg)
{
    __atomic_fetch_add(&g_cam_in_hook, 1, __ATOMIC_ACQ_REL);
    bool is_k19 = false;
    bool zeroed = false;
    volatile uint32_t *p = NULL;
    uint32_t saved[12];

    if (g_cam_hook_active && msg) {
        uint32_t src_tsk  = msg[1];
        uint32_t event_id = msg[2];
        uint64_t param    = *(const uint64_t *)(msg + 4);
        if (src_tsk == 0x0013U && event_id == 0x0011F001U &&
            param >= 0x100000000UL && param < 0x1E0000000UL && (param & 3UL) == 0) {
            p = (volatile uint32_t *)(uintptr_t)param;
            uint32_t b0_held = p[0], b0_press = p[1], b0_rel = p[3];
            uint32_t b2_held = p[8], b2_press = p[9], b2_rel = p[11];

            /* Combine held + explicit press/release edges so releases always clear */
            uint32_t cur_b0 = (b0_held | b0_press) & ~b0_rel;
            g_cam_b0_held = cur_b0;
            g_cam_b2_held = (b2_held | b2_press) & ~b2_rel;
            __asm__ volatile("dmb ishst" ::: "memory");
            __atomic_fetch_add(&g_cam_k19_hits, 1, __ATOMIC_RELAXED);
            is_k19 = true;

            /* Restore GR1 & stop audio cleanly from TSK4302's OSAL context on DISP+Q or teardown */
            if ((cur_b0 & 0x2040U) == 0x2040U || g_disp_restore_req) {
                if (g_disp_gr1_hidden)
                    s5ii_disp_osal_restore_gr1();
            }
            if ((cur_b0 & 0x2040U) == 0x2040U || g_audio_diag.stop_req) {
                if (g_audio_diag.started || g_audio_acquired)
                    s5ii_audio_osal_stop();
            }

            if (g_cam_suppress_ui) {
                for (int i = 0; i < 12; i++) {
                    saved[i] = p[i];
                    p[i] = 0;
                }
                __asm__ volatile("dmb ishst" ::: "memory");
                zeroed = true;
            }
        }
    }

    tsk4302_prefilter_fn orig = (tsk4302_prefilter_fn)S5II_TSK4302_ORIG_IN_VA;
    uint32_t rc = orig(msg);

    if (zeroed) {
        for (int i = 0; i < 12; i++)
            p[i] = saved[i];
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_fetch_add(&g_cam_suppressed, 1, __ATOMIC_RELAXED);
    }
    if (is_k19 && g_cam_hook_active && g_cam_suppress_ui)
        rc = 1;

    __atomic_fetch_sub(&g_cam_in_hook, 1, __ATOMIC_ACQ_REL);
    return rc;
}

static void s5ii_native_keys_install(uint64_t param0)
{
    g_cam_hooked = false;
    if (param0 & S5II_PARAM_NO_NATIVE_KEY)
        return;

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    volatile uint32_t *cave = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    if (*site != S5II_TSK4302_IN_STOCK) {
        printf("S5II DOOM: TSK4302 hook skipped (site=0x%08x)\n", (unsigned)*site);
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (cave[i] != 0) {
            printf("S5II DOOM: TSK4302 hook skipped (cave+%d=0x%08x)\n", i * 4, (unsigned)cave[i]);
            return;
        }
    }

    g_cam_b0_held     = 0;
    g_cam_b2_held     = 0;
    g_cam_k19_hits    = 0;
    g_cam_suppressed  = 0;
    g_cam_in_hook     = 0;
    g_cam_suppress_ui = (param0 & S5II_PARAM_NO_SUPPRESS) ? 0U : 1U;
    g_prev_b0         = 0;
    g_prev_b2         = 0;
    g_prev_fire       = false;
    g_weapon_idx      = 0;
    g_weapon_held     = 0;
    g_native_head     = 0;
    g_native_tail     = 0;

    /* Write 16-byte trampoline: ldr x16, .+8; br x16; .quad &s5ii_doom_tsk4302_hook */
    volatile uint64_t *cave64 = (volatile uint64_t *)(S5II_CAVE_TRAMP_IN_VA + 8);
    cave[0]   = 0x58000050U;
    cave[1]   = 0xD61F0200U;
    cave64[0] = (uint64_t)(uintptr_t)&s5ii_doom_tsk4302_hook;
    s5ii_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16);

    g_cam_hook_active = 1;
    __asm__ volatile("dmb ish" ::: "memory");

    int64_t delta = (int64_t)S5II_CAVE_TRAMP_IN_VA - (int64_t)S5II_TSK4302_IN_VA;
    uint32_t bl_insn = 0x94000000U | (((uint32_t)(delta >> 2)) & 0x03FFFFFFU);
    *site = bl_insn;
    s5ii_flush_code_smp(S5II_TSK4302_IN_VA, 4);

    g_cam_hooked = true;
    printf("S5II DOOM: native keys hooked (suppress=%u, DISP+Q=exit)\n",
           (unsigned)g_cam_suppress_ui);
}

static void s5ii_native_keys_uninstall(bool is_bg)
{
    if (!g_cam_hooked)
        return;

    g_cam_hook_active = 0;
    __asm__ volatile("dmb ish" ::: "memory");

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    *site = S5II_TSK4302_IN_STOCK;
    s5ii_flush_code_smp(S5II_TSK4302_IN_VA, 4);

    /* Wait for any in-flight Core 2 call to return + 150 ms safety margin */
    uint64_t deadline = s5ii_cntvct() + 2000UL * S5II_TICKS_PER_MS;
    while (g_cam_in_hook > 0 && s5ii_cntvct() < deadline) {}
    if (is_bg) {
        tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
        (void)slp(150);
    } else {
        uint64_t end = s5ii_cntvct() + 150UL * S5II_TICKS_PER_MS;
        while (s5ii_cntvct() < end) {}
    }

    volatile uint32_t *cave = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    for (int i = 0; i < 4; i++)
        cave[i] = 0;
    s5ii_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16);

    g_cam_hooked = false;
    printf("S5II DOOM: native keys unhooked (k19=%u suppressed=%u)\n",
           (unsigned)g_cam_k19_hits, (unsigned)g_cam_suppressed);
}

static void s5ii_poll_native_keys(void)
{
    if (!g_cam_hooked)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    uint32_t b0 = g_cam_b0_held;
    uint32_t b2 = g_cam_b2_held;

    /* Untethered clean-exit chord: hold DISP (0x40) + Q (0x2000) simultaneously */
    if ((b0 & 0x2040U) == 0x2040U) {
        g_should_quit = true;
        return;
    }

    static const struct { uint32_t mask; uint8_t key; } b0_map[] = {
        { 0x00000001U, KEY_LEFTARROW  }, /* D-pad Left  */
        { 0x00000002U, KEY_RIGHTARROW }, /* D-pad Right */
        { 0x00000004U, KEY_UPARROW    }, /* D-pad Up    */
        { 0x00000008U, KEY_DOWNARROW  }, /* D-pad Down  */
        { 0x00000010U, KEY_USE        }, /* MENU/SET -> Use / Open door */
        { 0x00000020U, KEY_RALT       }, /* PLAY     -> Hold to Strafe with D-pad L/R */
        { 0x00000040U, KEY_TAB        }, /* DISP     -> Automap */
        { 0x00002000U, KEY_ESCAPE     }, /* Q        -> Menu / Pause */
    };
    uint32_t diff0 = b0 ^ g_prev_b0;
    if (diff0) {
        for (size_t i = 0; i < sizeof(b0_map) / sizeof(b0_map[0]); i++) {
            if (diff0 & b0_map[i].mask)
                native_q_push(b0_map[i].key, (b0 & b0_map[i].mask) != 0);
        }
        /* REC (0x0800) cycles weapons '2','3','4','5','6','7','1' */
        if (diff0 & 0x00000800U) {
            static const uint8_t weapons[7] = { '2', '3', '4', '5', '6', '7', '1' };
            if (b0 & 0x00000800U) {
                g_weapon_held = weapons[g_weapon_idx];
                g_weapon_idx = (uint8_t)((g_weapon_idx + 1U) % 7U);
                native_q_push(g_weapon_held, 1);
            } else if (g_weapon_held) {
                native_q_push(g_weapon_held, 0);
                g_weapon_held = 0;
            }
        }
        g_prev_b0 = b0;
    }

    uint32_t diff2 = b2 ^ g_prev_b2;
    if (diff2) {
        /* Joystick directions (EVTSCAN v3.1, controlled 2026-11-27):
         * b2 0x01 = Left, 0x02 = Right, 0x04 = Up, 0x08 = Down.
         * Same bit order as the stock D-pad in b0. */
        if (diff2 & 0x00000001U)
            native_q_push(KEY_LEFTARROW, (b2 & 0x00000001U) != 0);
        if (diff2 & 0x00000002U)
            native_q_push(KEY_RIGHTARROW, (b2 & 0x00000002U) != 0);
        if (diff2 & 0x00000004U)
            native_q_push(KEY_UPARROW, (b2 & 0x00000004U) != 0);
        if (diff2 & 0x00000008U)
            native_q_push(KEY_DOWNARROW, (b2 & 0x00000008U) != 0);
        /* Joystick Press (b2 0x10) -> ENTER (start game / menu select) */
        if (diff2 & 0x00000010U)
            native_q_push(KEY_ENTER, (b2 & 0x00000010U) != 0);
        g_prev_b2 = b2;
    }

    /* FIRE = AF-ON (b2 0x400000) OR Shutter S1/S2 (b0 0x100 | 0x200) */
    bool fire_now = ((b2 & 0x00400000U) != 0) || ((b0 & 0x00000300U) != 0);
    if (fire_now != g_prev_fire) {
        native_q_push(KEY_FIRE, fire_now ? 1 : 0);
        g_prev_fire = fire_now;
    }
}

static inline void s5ii_bg_sleep_ms(uint32_t ms)
{
    if (ms == 0) ms = 1;
    if (ms > 1000) ms = 1000;
    tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    (void)slp((int32_t)ms);
}
#else
extern void host_on_frame(const uint8_t *fb720x480, uint32_t frame_idx, uint32_t tic_idx);
extern uint32_t host_get_ticks_ms(void);
extern void host_sleep_ms(uint32_t ms);
static uint8_t g_host_fb[S5II_PORT2_WIN_H * S5II_PORT2_WIN_W];
#endif

static void update_active_palette(void)
{
    if (!palette_changed)
        return;
    palette_changed = false;

    if (!g_pal0_captured) {
        for (int i = 0; i < 256; i++) {
            g_pal0_ref[i * 3 + 0] = colors[i].r;
            g_pal0_ref[i * 3 + 1] = colors[i].g;
            g_pal0_ref[i * 3 + 2] = colors[i].b;
        }
        memcpy(g_active_lut, s5ii_playpal0_lut, 256);
        g_pal0_captured = true;
        return;
    }

    bool same_as_pal0 = true;
    for (int i = 0; i < 256; i++) {
        if (colors[i].r != g_pal0_ref[i * 3 + 0] ||
            colors[i].g != g_pal0_ref[i * 3 + 1] ||
            colors[i].b != g_pal0_ref[i * 3 + 2]) {
            same_as_pal0 = false;
            break;
        }
    }
    if (same_as_pal0) {
        memcpy(g_active_lut, s5ii_playpal0_lut, 256);
        return;
    }

    /* Dynamic palette (pain/pickup/radsuit flash): nearest RGB in camera CLUT, avoiding 0xFA */
    for (int i = 0; i < 256; i++) {
        int r = colors[i].r;
        int g = colors[i].g;
        int b = colors[i].b;
        int best_idx = 0;
        int best_dist = 0x7fffffff;
        for (int c = 0; c < 256; c++) {
            if (c == S5II_PORT2_TRANSPARENT)
                continue;
            int dr = r - (int)s5ii_camera_clut_rgb[c][0];
            int dg = g - (int)s5ii_camera_clut_rgb[c][1];
            int db = b - (int)s5ii_camera_clut_rgb[c][2];
            int d = dr * dr * 2 + dg * dg * 4 + db * db;
            if (d < best_dist) {
                best_dist = d;
                best_idx = c;
                if (d == 0) break;
            }
        }
        g_active_lut[i] = (uint8_t)best_idx;
    }
}

/* Expand one 320-pixel Doom indexed row -> 720 camera CLUT8 pixels (2,2,2,3 pattern) */
static void expand_row_320_to_720(uint8_t *dst720, const uint8_t *src320)
{
    uint8_t *d = dst720;
    const uint8_t *s = src320;
    for (int g = 0; g < 80; g++) {
        uint8_t p0 = g_active_lut[s[0]];
        uint8_t p1 = g_active_lut[s[1]];
        uint8_t p2 = g_active_lut[s[2]];
        uint8_t p3 = g_active_lut[s[3]];
        s += 4;
        d[0] = p0; d[1] = p0;
        d[2] = p1; d[3] = p1;
        d[4] = p2; d[5] = p2;
        d[6] = p3; d[7] = p3; d[8] = p3;
        d += 9;
    }
}

static const uint8_t g_vpat[5] = { 2, 2, 3, 2, 3 };

#ifndef S5II_HOST_TEST
static void clear_port2_transparent(void)
{
    static uint8_t clear_row[S5II_PORT2_WIN_W];
    memset(clear_row, S5II_PORT2_TRANSPARENT, sizeof(clear_row));
    for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
        uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
        for (int y = 0; y < S5II_PORT2_WIN_H; y++) {
            uint8_t *row = base + (size_t)y * S5II_PORT2_PITCH;
            memcpy(row, clear_row, S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)row, S5II_PORT2_WIN_W);
        }
    }
}
#endif

void DG_Init(void)
{
    memcpy(g_active_lut, s5ii_playpal0_lut, 256);
    g_pal0_captured = false;
    g_frame_count = 0;
#ifndef S5II_HOST_TEST
    g_start_ticks = s5ii_cntvct();
#else
    g_start_ticks = 0;
#endif
}

void DG_DrawFrame(void)
{
    update_active_palette();
    if (!DG_ScreenBuffer)
        return;

    uint8_t rowbuf[S5II_PORT2_WIN_W];
    const uint8_t *src = (const uint8_t *)DG_ScreenBuffer;

#ifndef S5II_HOST_TEST
    uint8_t *b0 = (uint8_t *)(S5II_PORT2_BASE_A + 0 * S5II_PORT2_BUF_STRIDE);
    uint8_t *b1 = (uint8_t *)(S5II_PORT2_BASE_A + 1 * S5II_PORT2_BUF_STRIDE);
    uint8_t *b2 = (uint8_t *)(S5II_PORT2_BASE_A + 2 * S5II_PORT2_BUF_STRIDE);
    int dst_y = 0;
    int vp = 0;
    for (int sy = 0; sy < 200; sy++) {
        expand_row_320_to_720(rowbuf, src + sy * 320);
        int reps = g_vpat[vp++];
        if (vp == 5) vp = 0;
        for (int r = 0; r < reps; r++) {
            size_t off = (size_t)dst_y * S5II_PORT2_PITCH;
            memcpy(b0 + off, rowbuf, S5II_PORT2_WIN_W);
            memcpy(b1 + off, rowbuf, S5II_PORT2_WIN_W);
            memcpy(b2 + off, rowbuf, S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)(b0 + off), S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)(b1 + off), S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)(b2 + off), S5II_PORT2_WIN_W);
            dst_y++;
        }
    }
    g_frame_count++;
    g_telem->frames     = g_frame_count;
    g_telem->tics       = g_tic_count;
    g_telem->elapsed_ms = DG_GetTicksMs();
    g_telem->heap_used  = s5ii_heap_peak_used();
    g_telem->log_len    = s5ii_log_length();
#else
    int dst_y = 0;
    int vp = 0;
    for (int sy = 0; sy < 200; sy++) {
        expand_row_320_to_720(rowbuf, src + sy * 320);
        int reps = g_vpat[vp++];
        if (vp == 5) vp = 0;
        for (int r = 0; r < reps; r++) {
            memcpy(g_host_fb + dst_y * S5II_PORT2_WIN_W, rowbuf, S5II_PORT2_WIN_W);
            dst_y++;
        }
    }
    g_frame_count++;
    host_on_frame(g_host_fb, g_frame_count, g_tic_count);
#endif
}

uint32_t DG_GetTicksMs(void)
{
#ifndef S5II_HOST_TEST
    uint64_t delta = s5ii_cntvct() - g_start_ticks;
    return (uint32_t)(delta / S5II_TICKS_PER_MS);
#else
    return host_get_ticks_ms();
#endif
}

void DG_SleepMs(uint32_t ms)
{
#ifndef S5II_HOST_TEST
    if (g_bg_mode) {
        /* Yield CPU cleanly via raw T-Kernel tk_slp_tsk (zero OSAL dependency) */
        s5ii_bg_sleep_ms(ms);
        if (g_keyring->magic == 0x4B455953U && (g_keyring->flags & 1U))
            g_should_quit = true;
        if (g_duration_ms > 0 && DG_GetTicksMs() >= g_duration_ms)
            g_should_quit = true;
        return;
    }
    uint64_t end = s5ii_cntvct() + (uint64_t)ms * S5II_TICKS_PER_MS;
    while (s5ii_cntvct() < end) {
        if (g_keyring->magic == 0x4B455953U && (g_keyring->flags & 1U)) {
            g_should_quit = true;
            break;
        }
        if (g_duration_ms > 0 && DG_GetTicksMs() >= g_duration_ms) {
            g_should_quit = true;
            break;
        }
    }
#else
    host_sleep_ms(ms);
#endif
}

int DG_GetKey(int *pressed, unsigned char *doomKey)
{
#ifndef S5II_HOST_TEST
    /* 1. Native camera buttons (TSK1019 via TSK4302 hook) */
    s5ii_poll_native_keys();
    if (g_native_tail != g_native_head) {
        uint16_t ev = g_native_q[g_native_tail & 31U];
        g_native_tail++;
        *doomKey = (unsigned char)(ev & 0xFFU);
        *pressed = (ev >> 8) & 1U;
        return 1;
    }

    /* 2. USB op 0x76 keyboard mailbox (0x4_C8C0_F100) — works simultaneously! */
    if (g_keyring->magic == 0x4B455953U) {
        if (g_keyring->flags & 1U) {
            g_should_quit = true;
            return 0;
        }
        uint16_t tail = g_keyring->tail;
        if (tail != g_keyring->head) {
            uint16_t ev = g_keyring->events[tail & 63U];
            g_keyring->tail = (uint16_t)(tail + 1U);
            *doomKey = (unsigned char)(ev & 0xFFU);
            *pressed = (ev >> 8) & 1U;
            return 1;
        }
    }
#else
    (void)pressed;
    (void)doomKey;
#endif
    return 0;
}

void DG_SetWindowTitle(const char *title)
{
    (void)title;
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Validate an IWAD in memory (header + directory bounds + first lump sanity) */
static uint32_t validate_iwad(const uint8_t *base, uint32_t *out_numlumps)
{
    if (!base) return 0;
    if (base[0] != 'I' || base[1] != 'W' || base[2] != 'A' || base[3] != 'D')
        return 0;
    uint32_t numlumps = rd_le32(base + 4);
    uint32_t dirofs   = rd_le32(base + 8);
    if (numlumps == 0 || numlumps > 16384 || dirofs < 12)
        return 0;
    uint32_t total = dirofs + numlumps * 16U;
    if (total > S5II_WAD_MAX_SIZE + 0x01000000U)
        return 0;
    /* Spot-check first directory entry isn't erased 0xFF */
    uint32_t first_pos = rd_le32(base + dirofs);
    uint32_t first_sz  = rd_le32(base + dirofs + 4);
    if (first_pos == 0xFFFFFFFFU || first_pos + first_sz > total)
        return 0;
    if (out_numlumps) *out_numlumps = numlumps;
    return total;
}

#ifndef S5II_HOST_TEST
/* Auto-load \FREEDOOM.WAD from SD into 0x1_C27E_0000 in 1 MiB DFS chunks */
static uint32_t s5ii_dfs_load_wad(void)
{
    dfs_open_fn  dfs_open  = (dfs_open_fn)S5II_DFS_OPEN_VA;
    dfs_read_fn  dfs_read  = (dfs_read_fn)S5II_DFS_READ_VA;
    dfs_close_fn dfs_close = (dfs_close_fn)S5II_DFS_CLOSE_VA;

    uint64_t vol_a = *(volatile uint64_t *)S5II_DFS_VOL_TBL;
    static const char wad_path[] = "\\FREEDOOM.WAD";
    uint64_t fh = 0;
    uint16_t rc = dfs_open(vol_a, &fh, wad_path, 0, 2, NULL);
    g_telem->wad_dfs_rc = rc;
    if (rc != 0) {
        printf("S5II DOOM: DFS_Open(\\FREEDOOM.WAD) failed rc=0x%x\n", rc);
        return 0;
    }

    g_telem->stage   = 2;
    g_telem->log_len = s5ii_log_length();
    uint32_t total = 0;
    const uint32_t chunk = 0x00100000U; /* 1 MiB (proven on S5 II DFS proxy) */
    const uint32_t max_wad = S5II_WAD_MAX_SIZE + 0x00020000U;
    while (total < max_wad) {
        uint32_t rem = max_wad - total;
        uint32_t req = (rem < chunk) ? rem : chunk;
        uint32_t got = 0;
        rc = dfs_read(fh, (void *)(S5II_WAD_BASE + total), req, &got, 0, NULL);
        g_telem->wad_dfs_rc = rc;
        if (rc != 0) {
            printf("S5II DOOM: DFS_Read failed at off=0x%x rc=0x%x\n", total, rc);
            break;
        }
        if (got == 0)
            break;
        total += got;
        g_telem->wad_size = total;
    }
    dfs_close(fh, NULL);

    if (total > 0)
        s5ii_dc_ivac_range(S5II_WAD_BASE, total);
    printf("S5II DOOM: auto-loaded \\FREEDOOM.WAD (%u bytes)\n", (unsigned)total);
    g_telem->log_len = s5ii_log_length();
    return total;
}

/*
 * MUST run in the op 0x66 OSAL service task context (NOT a raw tk_cre_tsk task):
 * DFS request builder 0x1_1CF3_0F30 calls osal_get_tid() (0x1_1CA3_635C) to route
 * IPC replies; an unregistered T-Kernel task hangs forever inside DFS_Open.
 */
static bool s5ii_ensure_wad_loaded(uint64_t param0)
{
    bool force_wad = (param0 & S5II_PARAM_FORCE_WAD) != 0;
    uint32_t numlumps = 0;
    uint32_t wad_sz   = 0;

    if (!force_wad) {
        s5ii_dc_ivac_range(S5II_WAD_BASE, 64);
        const uint8_t *w = (const uint8_t *)S5II_WAD_BASE;
        if (w[0] == 'I' && w[1] == 'W' && w[2] == 'A' && w[3] == 'D') {
            uint32_t dirofs = rd_le32(w + 8);
            if (dirofs >= 12 && dirofs < S5II_WAD_MAX_SIZE)
                s5ii_dc_ivac_range(S5II_WAD_BASE + dirofs, 64);
            wad_sz = validate_iwad(w, &numlumps);
        }
    }
    if (wad_sz == 0) {
        if (s5ii_dfs_load_wad() > 0)
            wad_sz = validate_iwad((const uint8_t *)S5II_WAD_BASE, &numlumps);
    }
    if (wad_sz == 0) {
        printf("S5II DOOM: ERROR invalid/missing IWAD\n");
        g_telem->magic     = 0xD000EEEEU;
        g_telem->exit_code = 0xE001U;
        g_telem->log_len   = s5ii_log_length();
        return false;
    }

    s5ii_dc_ivac_range(S5II_WAD_BASE, wad_sz);
    g_s5ii_wad_base    = (uint8_t *)S5II_WAD_BASE;
    g_s5ii_wad_size    = wad_sz;
    g_telem->wad_size  = wad_sz;
    g_telem->num_lumps = numlumps;
    g_telem->stage     = 3;
    printf("S5II DOOM: IWAD ok size=%u lumps=%u\n", (unsigned)wad_sz, (unsigned)numlumps);
    g_telem->log_len   = s5ii_log_length();
    return true;
}

static uint32_t s5ii_doom_run(uint64_t loaded_bytes, uint64_t param0, bool is_bg)
{
    g_bg_mode     = is_bg;
    g_should_quit = false;
    g_tic_count   = 0;
    g_frame_count = 0;

    uint32_t dur_sec = (uint32_t)(param0 & S5II_PARAM_DUR_MASK);
    if (!is_bg && dur_sec == 0)
        dur_sec = 20; /* sync mode always bounded for safety */
    if (dur_sec > 3600)
        dur_sec = 3600;
    g_duration_ms = dur_sec * 1000U;

    printf("S5II DOOM: engine start bg=%d loaded=%u param0=0x%x dur=%us wad=%u\n",
           is_bg ? 1 : 0, (unsigned)loaded_bytes, (unsigned)param0,
           (unsigned)dur_sec, (unsigned)g_s5ii_wad_size);
    g_telem->stage   = 5;
    g_telem->log_len = s5ii_log_length();

    /* Read-only log of live DISP pipe-1 planes & pipe-0 layer masks */
    uint32_t blend_val = *(volatile uint32_t *)S5II_DISP_PIPE1_BLEND;
    uint64_t gr0_hw    = *(volatile uint64_t *)S5II_DISP_PIPE1_GR0_ADDR;
    uint64_t gr1_hw    = *(volatile uint64_t *)S5II_DISP_PIPE1_GR1_ADDR;
    uint32_t disp_req  = ((volatile uint32_t *)S5II_DISP_REQ_MASKS_VA)[0];
    uint32_t disp_eff  = ((volatile uint32_t *)S5II_DISP_EFF_MASKS_VA)[0];
    printf("S5II DOOM: DISP blend=0x%04x gr0=0x%x gr1=0x%x req=0x%x eff=0x%x\n",
           (unsigned)blend_val,
           (unsigned)(gr0_hw & 0xFFFFFFFFU),
           (unsigned)(gr1_hw & 0xFFFFFFFFU),
           (unsigned)disp_req, (unsigned)disp_eff);

    /* Install reversible TSK4302 native camera button hook before starting engine */
    s5ii_native_keys_install(param0);

    /* Catch I_Error / I_Quit / exit() cleanly */
    s5ii_set_exit_jmp(&g_exit_env);
    if (s5ii_setjmp(g_exit_env) == 0) {
        char *argv_attract[] = { "doom", "-iwad", "freedoom1.wad", "-mb", "16", "-nogui", NULL };
        char *argv_warp[]    = { "doom", "-iwad", "freedoom1.wad", "-mb", "16", "-nogui", "-warp", "1", "1", NULL };
        bool warp = (param0 & S5II_PARAM_WARP_E1M1) != 0;

        doomgeneric_Create(warp ? 9 : 6, warp ? argv_warp : argv_attract);
        g_start_ticks  = s5ii_cntvct();
        g_telem->stage = 6;
        printf("S5II DOOM: loop entered\n");
        g_telem->log_len = s5ii_log_length();

        while (!g_should_quit) {
            if (g_duration_ms > 0 && DG_GetTicksMs() >= g_duration_ms)
                break;
            doomgeneric_Tick();
            g_tic_count++;
            if (g_bg_mode) {
                /* Yield >= 5 ms every tick via raw T-Kernel tk_slp_tsk */
                s5ii_bg_sleep_ms(5);
            } else if (g_audio_diag.started) {
                /* In sync op 0x66 OSAL mode, yield 5 ms so Core 0 codec/amp OSAL tasks run */
                aud_osal_dly_fn dly_fn = (aud_osal_dly_fn)S5II_AUD_OSAL_DLY_VA;
                dly_fn(5U);
            }
        }
        g_telem->exit_code = 0;
        g_telem->magic     = 0xD0000002U;
    } else {
        g_telem->exit_code = (uint32_t)s5ii_last_exit_code();
        g_telem->magic     = (g_telem->exit_code == 0) ? 0xD0000002U : 0xD000EEEEU;
    }

    /* Always restore GR1, stop audio (OSAL-safe only!), unhook TSK4302 & clear port-2 */
    __atomic_store_n(&g_audio_diag.running, 0, __ATOMIC_RELEASE);
    if (!is_bg) {
        if (g_audio_diag.started)
            s5ii_audio_log_live_state("PRE_STOP");
        s5ii_audio_osal_stop();
        s5ii_disp_osal_restore_gr1();
    } else {
        if (g_audio_diag.started || g_audio_acquired)
            g_audio_diag.stop_req = 1;
        if (g_disp_gr1_hidden)
            g_disp_restore_req = 1;
        __asm__ volatile("dmb ishst" ::: "memory");
    }
    s5ii_native_keys_uninstall(is_bg);
    if (g_disp_saved_mask) {
        printf("S5II DOOM: DISP GR1 restore %s (saved=0x%x)\n",
               g_disp_restored ? "ok" : "deferred_to_ui", (unsigned)g_disp_saved_mask);
    }
    if (param0 & (S5II_PARAM_AUDIO | S5II_PARAM_AUDIO_TONE)) {
        printf("S5II DOOM: audio exit stop=%u cb=%u entered=%u bad=%u route_rc=%u play_rc=%u last=0x%x/%u idx=%u\n",
               (unsigned)g_audio_diag.stopped, (unsigned)g_audio_diag.cb_hits,
               (unsigned)g_audio_diag.cb_entered, (unsigned)g_audio_diag.cb_bad,
               (unsigned)g_audio_diag.route_rc, (unsigned)g_audio_diag.play_rc,
               (unsigned)g_audio_diag.cb_last_buf, (unsigned)g_audio_diag.cb_last_bytes,
               (unsigned)g_audio_diag.cb_last_idx);
    }
    g_telem->stage      = 7;
    g_telem->frames     = g_frame_count;
    g_telem->tics       = g_tic_count;
    g_telem->elapsed_ms = DG_GetTicksMs();
    g_telem->heap_used  = s5ii_heap_peak_used();
    clear_port2_transparent();
    printf("S5II DOOM: exit frames=%u tics=%u ms=%u code=%d\n",
           (unsigned)g_frame_count, (unsigned)g_tic_count,
           (unsigned)g_telem->elapsed_ms, (int)g_telem->exit_code);
    g_telem->log_len = s5ii_log_length();
    return g_frame_count;
}

static void s5ii_bg_task_entry(int32_t stacd, void *exinf)
{
    (void)stacd;
    (void)exinf;
    s5ii_doom_run(g_bg_loaded_bytes, g_bg_param0, true);
    tk_exd_tsk_fn exd = (tk_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    exd();
    while (1) {}
}

/* Strictly read-only Cirrus CS47Lxx + audio RAM + Milbeaut GPIO PDR snapshot.
 * Zero writes to codec registers, zero writes to GPIO, zero audio start.
 * MUST be called from op 0x66 OSAL context (s5ii_main). */
static void s5ii_codec_probe_readonly(void)
{
    static const uint16_t k_crus_regs[] = {
        /* Chip ID & clocks / FLL1 */
        0x0000U, 0x0001U,
        0x0100U, 0x0101U, 0x0102U, 0x0120U, 0x0171U,
        /* Outputs & DAC volumes (HP OUT1, SPK OUT4) */
        0x0400U, 0x0409U, 0x0411U, 0x0415U, 0x0429U,
        /* AIF1 (SoC I2S) & AIF2 */
        0x0500U, 0x0504U, 0x0507U, 0x0508U, 0x0519U, 0x051AU,
        0x0540U, 0x0547U, 0x0559U,
        /* Output & DSP mixers (CRUS_SetRoute 0x1_1CE1_0B80) */
        0x0680U, 0x0688U, 0x06B0U, 0x0700U, 0x0708U,
        0x0880U, 0x0881U, 0x088AU, 0x088BU, 0x0890U, 0x0892U, 0x08C0U,
        0x0900U, 0x0908U,
        /* EQ / DRC / DSP1 */
        0x0E01U, 0x0E10U, 0x0E26U, 0x0E80U,
        /* Proven MICBIAS & CS47L35 internal GPIOs (0x1_1D16_ADD0 / 0x1_1D16_AFC0; 0x1700 = GPIO 0x5000) */
        0x021CU, 0x021EU,
        0x1700U, 0x1702U, 0x1704U, 0x1706U, 0x1708U, 0x170AU, 0x170CU, 0x171EU,
    };
    const size_t n_regs = sizeof(k_crus_regs) / sizeof(k_crus_regs[0]);

    uint32_t fsm_mode  = *(volatile uint32_t *)S5II_AUD_FSM_MODE_VA;
    uint32_t fsm_busy  = *(volatile uint32_t *)S5II_AUD_FSM_BUSY_VA;
    uint8_t  ch0_state = *(volatile uint8_t  *)S5II_AUD_CH0_STATE_VA;
    uint8_t  spk_vol   = *(volatile uint8_t  *)S5II_AUD_SPK_VOL_VA;
    uint8_t  hp_det    = *(volatile uint8_t  *)0x115CAC63DUL;
    uint32_t crus_init = *(volatile uint32_t *)0x10FA3AE70UL;
    uint16_t crus_hvol = *(volatile uint16_t *)0x10FA3AE74UL;
    uint8_t  crus_slp  = *(volatile uint8_t  *)0x10FA3AE7AUL;
    const volatile uint32_t *crus_ctx = (const volatile uint32_t *)0x115CB8158UL;

    printf("CODEC_PROBE: RO snapshot (zero writes, no audio start)\n");
    printf("RAM: fsm=%u busy=%u ch0=%u vol=%u hp=%u init=%u hvol=0x%04x slp=%u\n",
           (unsigned)fsm_mode, (unsigned)fsm_busy, (unsigned)ch0_state,
           (unsigned)spk_vol, (unsigned)hp_det, (unsigned)crus_init,
           (unsigned)crus_hvol, (unsigned)crus_slp);
    printf("CTX: %08x %08x %08x %08x %08x %08x %08x\n",
           (unsigned)crus_ctx[0], (unsigned)crus_ctx[1], (unsigned)crus_ctx[2],
           (unsigned)crus_ctx[3], (unsigned)crus_ctx[4], (unsigned)crus_ctx[5],
           (unsigned)crus_ctx[6]);
    printf("CTX+:%08x %08x %08x %08x %08x %08x %08x\n",
           (unsigned)crus_ctx[7], (unsigned)crus_ctx[8], (unsigned)crus_ctx[9],
           (unsigned)crus_ctx[10], (unsigned)crus_ctx[11], (unsigned)crus_ctx[12],
           (unsigned)crus_ctx[13]);
    g_telem->log_len = s5ii_log_length();

    aud_void_fn      bus_lock   = (aud_void_fn)S5II_CRUS_BUS_LOCK_VA;
    crus_reg_read_fn reg_read   = (crus_reg_read_fn)S5II_CRUS_REG_READ_VA;
    aud_void_fn      bus_unlock = (aud_void_fn)S5II_CRUS_BUS_UNLOCK_VA;

    uint32_t ok_cnt = 0;
    uint32_t err_cnt = 0;
    for (size_t i = 0; i < n_regs; i++) {
        if ((i % 6U) == 0U)
            printf("CRUS:");
        uint32_t val = 0U;
        bus_lock();
        int32_t rc = reg_read((uint32_t)k_crus_regs[i], &val);
        bus_unlock();
        if (rc == 0) {
            ok_cnt++;
            if (val > 0xFFFFU)
                printf(" %04x=%08x", (unsigned)k_crus_regs[i], (unsigned)val);
            else
                printf(" %04x=%04x", (unsigned)k_crus_regs[i], (unsigned)val);
        } else {
            err_cnt++;
            printf(" %04x=E%d", (unsigned)k_crus_regs[i], (int)rc);
        }
        if (((i + 1U) % 6U) == 0U || (i + 1U) == n_regs) {
            printf("\n");
            g_telem->log_len = s5ii_log_length();
        }
    }

    /* Proven read-only Milbeaut M20V Main & PMC GPIO PDRs (same MMIO as input_scan.c) */
    for (uint32_t p = 0; p < S5II_GPIO_MAIN_PORTS; p++) {
        if ((p % 8U) == 0U)
            printf("GPIO_M[%02u]:", (unsigned)p);
        uint32_t v = *(volatile uint32_t *)(S5II_GPIO_MAIN_PDR + (uintptr_t)p * 4UL);
        __asm__ volatile("dsb ld" ::: "memory");
        printf(" %02x", (unsigned)(v & 0xFFU));
        if (((p + 1U) % 8U) == 0U || (p + 1U) == S5II_GPIO_MAIN_PORTS)
            printf("\n");
    }
    printf("GPIO_P:");
    for (uint32_t p = 0; p < S5II_GPIO_PMC_PORTS; p++) {
        uint32_t v = *(volatile uint32_t *)(S5II_GPIO_PMC_PDR + (uintptr_t)p * 4UL);
        __asm__ volatile("dsb ld" ::: "memory");
        printf(" %02x", (unsigned)(v & 0xFFU));
    }
    printf("\nCODEC_PROBE: done ok=%u err=%u\n", (unsigned)ok_cnt, (unsigned)err_cnt);
    g_telem->log_len = s5ii_log_length();
}

uint32_t s5ii_main(uint64_t loaded_bytes, uint64_t param0)
{
    /* Guard against re-spawning while a background task is already active */
    if ((param0 & S5II_PARAM_BG_TASK) && g_telem->magic == 0xD0000001U) {
        return 0xE002U;
    }

    s5ii_libc_init(S5II_HEAP_BASE, S5II_HEAP_SIZE, S5II_LOG_UNCACHED, S5II_LOG_SIZE);

    g_telem->magic       = 0xD0000001U;
    g_telem->stage       = 1;
    g_telem->frames      = 0;
    g_telem->tics        = 0;
    g_telem->elapsed_ms  = 0;
    g_telem->exit_code   = 0;
    g_telem->wad_size    = 0;
    g_telem->num_lumps   = 0;
    g_telem->heap_used   = 0;
    g_telem->log_len     = 0;
    g_telem->loaded_size = (uint32_t)loaded_bytes;
    g_telem->param0      = (uint32_t)param0;
    g_telem->bg_tskid    = 0;
    g_telem->wad_dfs_rc  = 0;

    /* Clear exit flag on fresh launch */
    if (g_keyring->magic == 0x4B455953U)
        g_keyring->flags = 0;

    printf("S5II DOOM: main loaded=%u param0=0x%x\n",
           (unsigned)loaded_bytes, (unsigned)param0);
    g_telem->log_len = s5ii_log_length();

    /* Read-only Cirrus CS47Lxx + GPIO probe (sync op 0x66, skips WAD/GR1/audio/Doom) */
    if (param0 & S5II_PARAM_CODEC_PROBE) {
        s5ii_codec_probe_readonly();
        g_telem->stage     = 7;
        g_telem->exit_code = 0;
        g_telem->magic     = 0xD0000002U;
        g_telem->log_len   = s5ii_log_length();
        __asm__ volatile("dsb sy" ::: "memory");
        return 0U;
    }

    /* Validate or DFS-load \FREEDOOM.WAD here in op 0x66 OSAL context BEFORE spawning BG task */
    if (!s5ii_ensure_wad_loaded(param0))
        return 0xE001U;

    /* Optional OSAL-safe Pipe-0 GR1 hide (param0 bit 21) via stock 0x1_1DA3_ED30 mailbox API */
    s5ii_disp_osal_hide_gr1(param0);
    /* Optional OSAL-safe live 48 kHz 16-bit stereo audio (param0 bit 22) via 0x1_1DA5_5CF0 */
    s5ii_audio_osal_start(param0);
    g_telem->log_len = s5ii_log_length();

    if (param0 & S5II_PARAM_BG_TASK) {
        g_bg_loaded_bytes = loaded_bytes;
        g_bg_param0       = param0;

        s5ii_T_CTSK ctsk;
        memset(&ctsk, 0, sizeof(ctsk));
        ctsk.exinf   = (void *)param0;
        ctsk.tskatr  = 0x00000043U; /* TA_HLNG | TA_SSTKSZ | TA_DSNAME, TA_RNG0 (EL1h) */
        ctsk.task    = s5ii_bg_task_entry;
        ctsk.itskpri = 120;         /* lower than USB/DFS/ISP tasks */
        ctsk.stksz   = 0;
        ctsk.sstksz  = 0x00010000;  /* 64 KiB kernel task stack */
        memcpy(ctsk.dsname, "DOOM\0\0\0\0", 8);

        tk_cre_tsk_fn cre = (tk_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
        tk_sta_tsk_fn sta = (tk_sta_tsk_fn)S5II_TK_STA_TSK_VA;

        int32_t tid = cre(&ctsk);
        if (tid <= 0) {
            printf("S5II DOOM: tk_cre_tsk failed rc=%d (0x%x)\n", (int)tid, (unsigned)tid);
            s5ii_audio_osal_stop();
            s5ii_disp_osal_restore_gr1();
            g_telem->magic     = 0xD000EEEEU;
            g_telem->exit_code = (uint32_t)tid;
            g_telem->log_len   = s5ii_log_length();
            return (uint32_t)tid;
        }
        g_telem->bg_tskid = (uint32_t)tid;
        g_telem->stage    = 4;
        g_telem->log_len  = s5ii_log_length();

        /* Ensure globals and WAD metadata are visible across all cores before task starts */
        __asm__ volatile("dsb sy" ::: "memory");

        int32_t rc = sta(tid, 0);
        if (rc != 0) {
            printf("S5II DOOM: tk_sta_tsk(0x%x) failed rc=%d\n", (unsigned)tid, (int)rc);
            s5ii_audio_osal_stop();
            s5ii_disp_osal_restore_gr1();
            g_telem->magic     = 0xD000EEEEU;
            g_telem->exit_code = (uint32_t)rc;
            g_telem->log_len   = s5ii_log_length();
            return (uint32_t)rc;
        }
        return (uint32_t)tid;
    }

    return s5ii_doom_run(loaded_bytes, param0, false);
}
#endif
