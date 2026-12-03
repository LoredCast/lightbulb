#ifndef S5II_RUNTIME_H
#define S5II_RUNTIME_H

#include <stdint.h>
#include <stddef.h>

/* Proven Lumix S5 II (MC8223 FW 3.7) DRAM layout inside 180 MiB RWX video ring (L2[14]) */
#define S5II_WAD_BASE            0x1C27E0000UL
#define S5II_WAD_MAX_SIZE        0x01C00000UL   /* 28 MiB cap (freedoom1.wad = 28,795,076 B) */
#define S5II_BIN_BASE            0x1C4400000UL
#define S5II_STACK_TOP           0x1C4BFFFF0UL  /* 4 MiB stack: 0x1_C4800000..0x1_C4BFFFFF */
#define S5II_HEAP_BASE           0x1C4C00000UL
#define S5II_HEAP_SIZE           0x04000000UL   /* 64 MiB heap: 0x1_C4C00000..0x1_C8BFFFFF */

/* Proven port-2 CLUT8 display buffers (A/B/C, stride 0x130000, pitch 1280, 720x480 window) */
#define S5II_PORT2_BASE_A        0x123B9E000UL
#define S5II_PORT2_BUF_STRIDE    0x00130000UL
#define S5II_PORT2_NUM_BUFS      3
#define S5II_PORT2_PITCH         1280
#define S5II_PORT2_WIN_W         720
#define S5II_PORT2_WIN_H         480
#define S5II_PORT2_TRANSPARENT   0xFA

/* High-ring uncached scratch after 64 MiB heap (TTBR0 L2[38] 0x00000004C0000729,
 * zero compositor overlap; read via --peek75 0x1c8c0xxxx, write via op 0x76). */
#define S5II_LOG_UNCACHED        0x4C8C00000UL  /* 56 KiB ASCII log (--peek75 0x1c8c00000) */
#define S5II_LOG_SIZE            0x0000E000UL
#define S5II_TELEMETRY_UNCACHED  0x4C8C0F000UL  /* s5ii_telemetry_t (--peek75 0x1c8c0f000 64) */
#define S5II_KEYRING_UNCACHED    0x4C8C0F100UL  /* input mailbox (op 0x76 via 0x1_C8C0_F100) */

/* Proven RTOS DFS API addresses (s5ii_dfs_opcode_table.md) */
#define S5II_DFS_VOL_TBL         0x115D48A38UL
#define S5II_DFS_OPEN_VA         0x11CF325D0UL
#define S5II_DFS_CLOSE_VA        0x11CF32750UL
#define S5II_DFS_READ_VA         0x11CF32880UL

/* Proven T-Kernel 2.0 SMP SVC #6 & OSAL API addresses (s5ii_tk_kernel_128k.dis & s5ii_key_16k.dis) */
#define S5II_TK_CRE_TSK_VA       0x10F9595A0UL  /* fn 0x80010100 -> kern 0x10F95F350 */
#define S5II_TK_STA_TSK_VA       0x10F959D80UL  /* fn 0x80030200 -> kern 0x10F95FD10 */
#define S5II_TK_EXD_TSK_VA       0x10F959840UL  /* fn 0x80050000 -> kern 0x10F9604E0 */
#define S5II_TK_SLP_TSK_VA       0x10F959CE0UL  /* fn 0x801B0100 -> kern 0x10F9644A0 (zero-OSAL ms sleep) */
#define S5II_OSAL_DLY_TSK_VA     0x11CA37064UL  /* proven in KEY task 0x11D529384 (ms) */

/* Proven Milbeaut M20V GPIO & rotary-encoder MMIO bases (s5ii_dtb.dts & pvc_pci_power.ko) */
#define S5II_GPIO_MAIN_PDR       0x0D151000UL   /* 26 ports x 4B: P0..P9,PA..PH,PJ..PN,PP,PR,PT */
#define S5II_GPIO_MAIN_PORTS     26
#define S5II_GPIO_PMC_PDR        0x0DFFB000UL   /* PMC always-on GPIO PDRs (proven in KEY task) */
#define S5II_GPIO_PMC_PORTS      8
#define S5II_UPDOWN_BASE         0x0E004000UL   /* 6x quadrature rotary counters, stride 0x20 */
#define S5II_UPDOWN_CHANNELS     6

/* Generic timer frequency: CNTVCT_EL0 is 24.0 MHz on the S5 II (uclk48xi_div2),
 * NOT the DTB genclk 27 MHz.  Live T8 confirmation: a 60 s nominal BG run
 * exited at ~67.5 s wall clock = 60 * 27/24.  Using 24 MHz also restores
 * Doom's exact 35 Hz tic pacing. */
#define S5II_CNTVCT_HZ           24000000UL
#define S5II_TICKS_PER_MS        24000UL

/* param0 control bits (passed via uncached cave 0x1_1FCF0200) */
#define S5II_PARAM_DUR_MASK      0x0000FFFFUL   /* low 16 bits = duration in seconds */
#define S5II_PARAM_WARP_E1M1     (1UL << 16)    /* pass -warp 1 1 */
#define S5II_PARAM_FORCE_WAD     (1UL << 17)    /* force DFS reload of \FREEDOOM.WAD */
#define S5II_PARAM_BG_TASK       (1UL << 18)    /* spawn T-Kernel background task & return to op 0x66 */
#define S5II_PARAM_NO_SUPPRESS   (1UL << 19)    /* do not zero button banks / suppress UI on TSK1019 */
#define S5II_PARAM_NO_NATIVE_KEY (1UL << 20)    /* disable TSK4302 native button hook (USB kbd only) */
#define S5II_PARAM_HIDE_GR1      (1UL << 21)    /* hide Pipe-0 GR1 ARGB OSD via OSAL DISP queue (0x1_1DA3_ED30) */
#define S5II_PARAM_AUDIO         (1UL << 22)    /* enable live 48 kHz 24-bit 2ch audio via AVIO_AUDIO_Play_* */
#define S5II_PARAM_AUDIO_TONE    (1UL << 23)    /* emit 667 Hz sine on the audible [31:8] lane (implies AUDIO) */
#define S5II_PARAM_AUDIO_UNCACHED (1UL << 24)   /* pass the uncached 0x4_ ring alias to AVIO_AUDIO_Play_Start (HDMAC PA test) */
#define S5II_PARAM_CODEC_PROBE   (1UL << 25)    /* read-only Cirrus CS47Lxx + GPIO PDR + audio RAM probe (sync, exits immediately) */

/* Proven read-only Cirrus CS47Lxx register-read API (stock CLI cmd 0x1_1CE1_1A90)
 * MUST only be called from an OSAL task (op 0x66 s5ii_main), NEVER raw Doom task. */
#define S5II_CRUS_BUS_LOCK_VA    0x11D16A3B0UL  /* void crus_bus_lock(void) */
#define S5II_CRUS_REG_READ_VA    0x11D16A600UL  /* int32_t crus_reg_read(uint32_t reg, uint32_t *val_out) */
#define S5II_CRUS_BUS_UNLOCK_VA  0x11D16A420UL  /* void crus_bus_unlock(void) */

/* Proven Panasonic OSAL Audio Service API (s5ii_aud_srv_{83c0,87c0,8b40,bd80}.bin, codec_f480, enum_d4c0)
 * MUST only be called from an OSAL task (op 0x66 s5ii_main or TSK4302), NEVER raw Doom task. */
#define S5II_AUD_ACQUIRE_VA      0x11CE18890UL  /* void AUD_avchd_acquire(void): mode 0->2 (codec/domain wake) */
#define S5II_AUD_RELEASE_VA      0x11CE188C0UL  /* void AUD_avchd_release(void): mode 2->0 */
#define S5II_AUD_PLAY_INIT_VA    0x11CE183E0UL  /* void AVIO_AUDIO_Play_Init(u32 fs, u32 bits, u32 ch, u32 hdmi_dc) */
#define S5II_AUD_PLAY_START_SRV  0x11CE18530UL  /* void AVIO_AUDIO_Play_Start(void *buf, u32 total, u32 page, void (*cb)(void *)) */
#define S5II_AUD_PLAY_STOP_SRV   0x11CE185C0UL  /* void AVIO_AUDIO_Play_Stop(void): F4B0(0,0) + 63A0(0) */
#define S5II_AUD_PLAY_MUTE_VA    0x11CE18600UL  /* void AUD_AvuPlayMute(uint8_t flag) */
#define S5II_AUD_SET_VOL_VA      0x11CE18930UL  /* void set_speaker_vol(uint8_t vol) -> updates 0x1_15CB_858D + F7C0 */
#define S5II_AUD_OSAL_DLY_VA     S5II_OSAL_DLY_TSK_VA /* proven yielding osal_dly_tsk(ms) 0x1_1CA3_7064 (KEY + AUD_OUT); 0x1_1CA3_781C did NOT yield! */

/* Read-only precondition & diagnostic addresses for hard safety guards */
#define S5II_AUD_FSM_MODE_VA     0x115CE948CUL  /* u32: audio FSM mode (0=IDLE, 1=REC, 2=PLAY) */
#define S5II_AUD_FSM_BUSY_VA     0x115CE9494UL  /* u32: must be 0 before acquire(2) */
#define S5II_AUD_SPK_VOL_VA      0x115CB858DUL  /* u8: camera menu speaker volume */
#define S5II_AUD_MGR_CB0_VA      0x117D02E28UL  /* u64: user_cb[0] (must be 0 before start) */
#define S5II_AUD_CH0_STATE_VA    0x10FA6F808UL  /* u8: AUD_OUT ch0 status (0=IDLE, 2=RUNNING) */

/* Block-done worker 0x1_1D3D_B130 calls the registered callback as
 *     cb(&info)
 * with x0 = pointer to this struct (NOT the PCM buffer).  The completed block
 * is info->buf; its byte length is info->bytes. */
typedef struct {
    uint32_t unit;            /* +0x00: unit / channel */
    uint32_t _pad;            /* +0x04 */
    void    *buf;             /* +0x08: completed PCM block */
    uint32_t bytes;           /* +0x10: block byte length */
    uint32_t block_idx;       /* +0x14: ring block index */
} s5ii_aud_cb_info_t;

typedef struct {
    uint32_t _pad0;           /* +0x00: 0 */
    uint32_t bits_enum;       /* +0x04: 1 = 16-bit PCM (2 B/sample), 2 = 24-bit (4 B/sample) */
    void    *pcm_ring_buf;    /* +0x08: 64-byte aligned DRAM ring buffer */
    uint32_t total_buf_bytes; /* +0x10: num_blocks * block_bytes (num_blocks 2..64) */
    uint32_t block_bytes;     /* +0x14: frames_per_block * ch_even * bytes_per_sample (frames % 256 == 0!) */
    uint16_t ch_count;        /* +0x18: 2 = stereo (mode=0, unit 0), 4 = dual-unit 4ch (mode=0x10, units 0+1) */
    uint16_t _pad1;           /* +0x1A: 0 */
    uint32_t out_route;       /* +0x1C: 0 = Speaker/HP (out_id=0), 1 = HDMI (out_id=1) */
    uint8_t  unmute_out0;     /* +0x20: 1 = unmute out 0 (0x00), 0 = mute (0xFF) */
    uint8_t  unmute_out1;     /* +0x21: 1 = unmute out 1 (0x00), 0 = mute (0xFF) */
    uint16_t _pad2;           /* +0x22: 0 */
} s5ii_aud_play_cfg_t;

/* Proven DISP Pipe-1 MMIO addresses (read-only diagnostics only) */
#define S5II_DISP_PIPE1_BLEND    0x16485480UL   /* 4-nibble layer Z-order */
#define S5II_DISP_PIPE1_GR0_ADDR 0x16486440UL   /* 64-bit GR0 (CLUT8 Doom) hw_addr */
#define S5II_DISP_PIPE1_GR1_ADDR 0x16487440UL   /* 64-bit GR1 (32-bit ARGB OSD) hw_addr */

/* Proven OSAL DISP layer-mask API (disp_ec00.dis & s5ii_disp_masks_peek.txt)
 * MUST only be called from an OSAL task (op 0x66 s5ii_main or TSK4302), NEVER raw Doom task. */
#define S5II_DISP_SET_MASK_VA    0x11DA3ED30UL  /* u32(u32 pipe, u32 mask, void *arg, void (*cb)(void *)) */
#define S5II_DISP_REQ_MASKS_VA   0x117CE18C0UL  /* u32[4] requested layer masks (Pipe 0 = 0x17) */
#define S5II_DISP_EFF_MASKS_VA   0x117CE18E0UL  /* u32[4] effective layer masks (Pipe 0 = 0x15) */
#define S5II_DISP_MASK_GR1       0x00000010U    /* bit 4 = GR1 32-bit ARGB OSD plane */

/* Proven TSK4302 native key-input hook constants (tsk4302_va.dis & evtscan_v2) */
#define S5II_TSK4302_IN_VA       0x11D0ABA10UL  /* stock: 0x97FFFCAC = bl 0x1_1D0A_ACC0 */
#define S5II_TSK4302_IN_STOCK    0x97FFFCACU
#define S5II_TSK4302_ORIG_IN_VA  0x11D0AACC0UL
#define S5II_CAVE_TRAMP_IN_VA    0x11FCF0270UL  /* 16-byte free cave trampoline slot */

/* Exact 64-bit T-Kernel 2.0 SMP T_CTSK layout proven from 0x10F95F350 (tk_cre_tsk) */
typedef struct {
    void     *exinf;      /* +0x00 */
    uint32_t  tskatr;     /* +0x08: 0x0043 = TA_HLNG(1) | TA_SSTKSZ(2) | TA_DSNAME(0x40), TA_RNG0 */
    uint32_t  _pad0;      /* +0x0c */
    void    (*task)(int32_t stacd, void *exinf); /* +0x10 */
    int32_t   itskpri;    /* +0x18: 1..255 */
    int32_t   stksz;      /* +0x1c: 0 for TA_RNG0 */
    int32_t   sstksz;     /* +0x20: >= 0x400 when TA_SSTKSZ set */
    uint32_t  _pad1;      /* +0x24 */
    void     *bufptr;     /* +0x28 */
    uint64_t  ttbr0;      /* +0x30 */
    uint32_t  asid;       /* +0x38 */
    int32_t   slicetime;  /* +0x3c */
    uint32_t  domid;      /* +0x40 */
    uint32_t  _pad2;      /* +0x44 */
    uint64_t  assprc;     /* +0x48: CPU affinity mask if bit 17 (TA_ASSPRC) */
    char      dsname[8];  /* +0x50: task name if bit 6 (TA_DSNAME) */
} s5ii_T_CTSK;

/* Telemetry written to 0x4_C8C0_F000 (readable via --peek75 0x1c8c0f000 64) */
typedef struct {
    uint32_t magic;       /* 0xD0000001 running, 0xD0000002 clean exit, 0xD000EEEE error */
    uint32_t stage;       /* 1=start, 2=wad_loading, 3=wad_ok, 4=bg_spawned, 5=doom_init, 6=running, 7=exiting */
    uint32_t frames;      /* DG_DrawFrame count */
    uint32_t tics;        /* doomgeneric_Tick count */
    uint32_t elapsed_ms;  /* ms elapsed */
    uint32_t exit_code;   /* 0=clean, else error/exit status */
    uint32_t wad_size;    /* IWAD bytes loaded/verified */
    uint32_t num_lumps;   /* IWAD lump count */
    uint32_t heap_used;   /* peak heap bytes */
    uint32_t log_len;     /* bytes written to 0x4_C8C0_0000 */
    uint32_t loaded_size; /* loaded DOOM.TXT size passed by loader */
    uint32_t param0;      /* host param0 passed by loader */
    uint32_t bg_tskid;    /* T-Kernel task ID when launched in background mode */
    uint32_t wad_dfs_rc;  /* last DFS status during auto-WAD load */
} s5ii_telemetry_t;

/* Key mailbox for USB op 0x76 keyboard or camera button hook (at 0x4_C8C0_F100).
 * Uses 16-bit head/tail/flags so a single op 0x76 write16 atomically updates each field! */
typedef struct {
    volatile uint32_t magic;      /* +0x00: 0x4B455953 ("KEYS") when host/hook active */
    volatile uint16_t head;       /* +0x04: writer increments (mod 65536, indexed & 63) */
    volatile uint16_t _pad0;      /* +0x06 */
    volatile uint16_t tail;       /* +0x08: Doom increments */
    volatile uint16_t _pad1;      /* +0x0A */
    volatile uint16_t flags;      /* +0x0C: bit 0 = request clean exit */
    volatile uint16_t _pad2;      /* +0x0E */
    volatile uint16_t events[64]; /* +0x10: low byte = Doom key, bit 8 = pressed (1=down, 0=up) */
} s5ii_keyring_t;

/* Setjmp buffer for clean exit/I_Error unwinding (x19..x30 + sp = 14 u64s) */
typedef uint64_t s5ii_jmp_buf[14];

extern int  s5ii_setjmp(s5ii_jmp_buf env);
extern void s5ii_longjmp(s5ii_jmp_buf env, int val);

extern uint64_t s5ii_cntvct(void);
extern void s5ii_dc_ivac_range(uintptr_t addr, size_t len);
extern void s5ii_dc_cvac_range(uintptr_t addr, size_t len);

/* Shared runtime globals */
extern uint8_t *g_s5ii_wad_base;
extern size_t   g_s5ii_wad_size;

extern void s5ii_libc_init(uintptr_t heap_base, size_t heap_size,
                           uintptr_t log_base, size_t log_size);
extern uint32_t s5ii_heap_peak_used(void);
extern uint32_t s5ii_log_length(void);
extern void s5ii_set_exit_jmp(s5ii_jmp_buf *env);
extern int  s5ii_last_exit_code(void);

#endif
