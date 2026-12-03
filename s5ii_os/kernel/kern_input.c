/*
 * Lumix Lightbulb OS v0.2 — Single-Owner TSK4302 Input Manager (kernel/kern_input.c)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_btn_boot_stub.h"

#define INPUT_Q_CAP 64U

static lantern_input_ev_t g_ev_q[INPUT_Q_CAP];
static volatile uint32_t  g_ev_head = 0;
static volatile uint32_t  g_ev_tail = 0;

static uint32_t g_held_mask        = 0;
static uint32_t g_prev_b0          = 0;
static uint32_t g_prev_b2          = 0;
static uint32_t g_q_press_start_ms = 0;
static bool     g_q_held           = false;
static bool     g_chord_latched    = false;
static volatile bool g_home_chord  = false;
static uint8_t  g_chord_mode       = LCHORD_BOTH;

/* v1.0: Reliable customizable OS Toggle (default: Hold AF-ON 0.5s — dedicated thumb button!) */
static uint8_t  g_toggle_mode        = LTOGGLE_AFON_HOLD;
static uint32_t g_tog_press_start_ms = 0;
static bool     g_tog_held           = false;
static bool     g_tog_latched        = false;
static volatile bool g_toggle_os     = false;

void kern_input_set_chord_mode(uint8_t mode)
{
    if (mode < LCHORD_COUNT)
        g_chord_mode = mode;
}

void kern_input_set_toggle_mode(uint8_t mode)
{
    if (mode < LTOGGLE_COUNT) {
        g_toggle_mode = mode;
        g_tog_held    = false;
        g_tog_latched = false;
    }
}

static void push_ev(lantern_btn_t btn, bool pressed, uint32_t now_ms)
{
    if (btn == LBTN_NONE || btn >= LBTN_COUNT)
        return;
    if (pressed)
        g_held_mask |= (1U << btn);
    else
        g_held_mask &= ~(1U << btn);

    if (btn == LBTN_HOME_CHORD && pressed) {
        g_home_chord = true;
        return;
    }
    if (btn == LBTN_TOGGLE_OS && pressed) {
        g_toggle_os = true;
        return;
    }

    if ((g_ev_head - g_ev_tail) >= INPUT_Q_CAP)
        return;
    lantern_input_ev_t *e = &g_ev_q[g_ev_head & (INPUT_Q_CAP - 1U)];
    e->btn     = (uint8_t)btn;
    e->pressed = pressed ? 1U : 0U;
    e->_pad    = 0;
    e->time_ms = now_ms;
    g_ev_head++;
}

#ifndef LANTERN_HOST_TEST

typedef uint32_t (*tsk4302_prefilter_fn)(const uint32_t *msg);
typedef int32_t  (*tk_slp_tsk_fn)(int32_t tmout);

static volatile uint32_t g_hook_active   = 0;
static volatile uint32_t g_suppress_ui   = 1;
static volatile int32_t  g_in_hook       = 0;
static volatile uint32_t g_cam_b0_held   = 0;
static volatile uint32_t g_cam_b2_held   = 0;
static volatile uint32_t g_k19_hits      = 0;
static volatile uint32_t g_suppressed    = 0;
static bool              g_hooked        = false;
static bool              g_btn_boot_armed = false;

static uint32_t lantern_tsk4302_hook(const uint32_t *msg)
{
    __atomic_fetch_add(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    bool is_k19 = false;
    bool zeroed = false;
    volatile uint32_t *p = NULL;
    uint32_t saved[12];

    if (g_hook_active && msg) {
        kern_broker_osal_poll_once();

        uint32_t src_tsk  = msg[1];
        uint32_t event_id = msg[2];
        uint64_t param    = *(const uint64_t *)(msg + 4);
        if (src_tsk == 0x0013U && event_id == 0x0011F001U &&
            param >= 0x100000000UL && param < 0x1E0000000UL && (param & 3UL) == 0) {
            p = (volatile uint32_t *)(uintptr_t)param;
            uint32_t b0_held = p[0], b0_press = p[1], b0_rel = p[3];
            uint32_t b2_held = p[8], b2_press = p[9], b2_rel = p[11];

            uint32_t cur_b0 = (b0_held | b0_press) & ~b0_rel;
            uint32_t cur_b2 = (b2_held | b2_press) & ~b2_rel;
            g_cam_b0_held = cur_b0;
            g_cam_b2_held = cur_b2;
            __asm__ volatile("dmb ishst" ::: "memory");
            __atomic_fetch_add(&g_k19_hits, 1, __ATOMIC_RELAXED);
            is_k19 = true;

            if (g_suppress_ui) {
                /* Suppress UI button banks 0 (p[0..3]) & 2 (p[8..11]) only;
                 * leave bank 1 (p[4..7], dials/switches) untouched. */
                for (int i = 0; i < 4; i++) {
                    saved[i] = p[i];
                    p[i] = 0;
                }
                for (int i = 8; i < 12; i++) {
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
        for (int i = 0; i < 4; i++)
            p[i] = saved[i];
        for (int i = 8; i < 12; i++)
            p[i] = saved[i];
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_fetch_add(&g_suppressed, 1, __ATOMIC_RELAXED);
    }
    if (is_k19 && g_hook_active && g_suppress_ui)
        rc = 1;

    __atomic_fetch_sub(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    return rc;
}

void kern_input_init(uint64_t param0)
{
    g_ev_head          = 0;
    g_ev_tail          = 0;
    g_held_mask        = 0;
    g_prev_b0          = 0;
    g_prev_b2          = 0;
    g_q_press_start_ms = 0;
    g_q_held           = false;
    g_chord_latched    = false;
    g_home_chord       = false;
    g_toggle_os        = false;
    g_tog_held         = false;
    g_tog_latched      = false;
    g_hooked           = false;

    if (param0 & LANTERN_PARAM_NO_NATIVE_KEY) {
        lantern_log_printf("INPUT: TSK4302 hook disabled by param0\n");
        return;
    }

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    volatile uint32_t *cave = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    if (*site != S5II_TSK4302_IN_STOCK) {
        lantern_log_printf("INPUT: TSK4302 skipped (site=0x%08x != stock)\n", (unsigned)*site);
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (cave[i] != 0) {
            lantern_log_printf("INPUT: TSK4302 skipped (cave+%d=0x%08x busy)\n", i * 4, (unsigned)cave[i]);
            return;
        }
    }

    g_cam_b0_held = 0;
    g_cam_b2_held = 0;
    g_k19_hits    = 0;
    g_suppressed  = 0;
    g_in_hook     = 0;
    g_suppress_ui = (param0 & LANTERN_PARAM_NO_SUPPRESS) ? 0U : 1U;

    volatile uint64_t *cave64 = (volatile uint64_t *)(S5II_CAVE_TRAMP_IN_VA + 8);
    cave[0]   = 0x58000050U;
    cave[1]   = 0xD61F0200U;
    cave64[0] = (uint64_t)(uintptr_t)&lantern_tsk4302_hook;
    lantern_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16);

    g_hook_active = 1;
    __asm__ volatile("dmb ish" ::: "memory");

    int64_t delta = (int64_t)S5II_CAVE_TRAMP_IN_VA - (int64_t)S5II_TSK4302_IN_VA;
    uint32_t bl_insn = 0x94000000U | (((uint32_t)(delta >> 2)) & 0x03FFFFFFU);
    *site = bl_insn;
    lantern_flush_code_smp(S5II_TSK4302_IN_VA, 4);

    g_hooked = true;
    lantern_log_printf("INPUT: TSK4302 hooked (suppress=%u)\n", (unsigned)g_suppress_ui);
}

void kern_input_shutdown(bool is_bg_task)
{
    if (!g_hooked)
        return;

    g_hook_active = 0;
    __asm__ volatile("dmb ish" ::: "memory");

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    *site = S5II_TSK4302_IN_STOCK;
    lantern_flush_code_smp(S5II_TSK4302_IN_VA, 4);

    uint64_t deadline = lantern_cntvct() + 2000UL * S5II_TICKS_PER_MS;
    while (g_in_hook > 0 && lantern_cntvct() < deadline) {}
    if (is_bg_task) {
        tk_slp_tsk_fn slp = (tk_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
        (void)slp(150);
    } else {
        uint64_t end = lantern_cntvct() + 150UL * S5II_TICKS_PER_MS;
        while (lantern_cntvct() < end) {}
    }

    volatile uint32_t *cave = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    for (int i = 0; i < 4; i++)
        cave[i] = 0;
    lantern_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16);

    g_hooked = false;
    g_btn_boot_armed = false;
    lantern_log_printf("INPUT: TSK4302 unhooked (k19=%u suppressed=%u)\n",
                       (unsigned)g_k19_hits, (unsigned)g_suppressed);
}

void kern_input_install_btn_boot_hook(void)
{
    if (g_hooked)
        return;

    volatile uint32_t *site = (volatile uint32_t *)S5II_TSK4302_IN_VA;
    if (*site != S5II_TSK4302_IN_STOCK) {
        lantern_log_printf("INPUT: btn-boot hook skipped (siteA=0x%08x != stock)\n", (unsigned)*site);
        return;
    }

    /* Copy <= 512 B volatile AF-ON+DISP SD boot stub into cave 0x1_1FCF_0000
     * (100% OUTSIDE the 180 MiB video ring [0x1_C27E_0000 .. 0x1_CDBE_0000]!). */
    uint8_t *dst = (uint8_t *)S5II_CAVE_BASE_VA;
    size_t   len = sizeof(g_lantern_btn_boot_stub);
    if (len > 512U) return;
    memcpy(dst, g_lantern_btn_boot_stub, len);
    *(volatile uint32_t *)S5II_CAVE_BTN_BUSY_VA    = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_MAGIC_VA   = S5II_CAVE_BTN_MAGIC_VAL;
    *(volatile uint32_t *)S5II_CAVE_BTN_K19_VA     = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_TRIG_VA    = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_OPEN_RC_VA = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_READ_B_VA  = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_MAIN_RC_VA = 0U;
    lantern_dc_cvac_range(S5II_CAVE_BTN_BUSY_VA, 32U);
    lantern_flush_code_smp(S5II_CAVE_BASE_VA, len);

    /* Point cave trampoline 0x1_1FCF_0270 -> 0x1_1FCF_0000 */
    volatile uint32_t *cave   = (volatile uint32_t *)S5II_CAVE_TRAMP_IN_VA;
    volatile uint64_t *cave64 = (volatile uint64_t *)(S5II_CAVE_TRAMP_IN_VA + 8UL);
    cave[0]   = 0x58000050U;
    cave[1]   = 0xD61F0200U;
    cave64[0] = (uint64_t)S5II_CAVE_BASE_VA;
    lantern_flush_code_smp(S5II_CAVE_TRAMP_IN_VA, 16U);

    int64_t delta = (int64_t)S5II_CAVE_TRAMP_IN_VA - (int64_t)S5II_TSK4302_IN_VA;
    uint32_t bl_insn = 0x94000000U | (((uint32_t)(delta >> 2)) & 0x03FFFFFFU);
    *site = bl_insn;
    lantern_flush_code_smp(S5II_TSK4302_IN_VA, 4U);

    g_btn_boot_armed = true;
    lantern_log_printf("INPUT: volatile AF-ON+DISP SD boot hook armed (%u B @0x11FCF0000)\n",
                       (unsigned)len);
}

bool kern_input_btn_boot_hook_armed(void) { return g_btn_boot_armed; }

void kern_input_set_suppress(bool suppress)
{
    __atomic_store_n(&g_suppress_ui, suppress ? 1U : 0U, __ATOMIC_RELEASE);
}

bool kern_input_get_suppress(void)
{
    return __atomic_load_n(&g_suppress_ui, __ATOMIC_ACQUIRE) != 0U;
}

static void poll_toggle_hotkey(uint32_t b0, uint32_t b2, uint32_t now_ms)
{
    bool active = false;
    uint32_t hold_ms = 0;
    switch (g_toggle_mode) {
        case LTOGGLE_AFON_HOLD:
            active  = (b2 & 0x00400000U) != 0U; /* AF-ON (dedicated thumb button) */
            hold_ms = 500U;
            break;
        case LTOGGLE_DISP_Q:
            active  = (b0 & 0x00002040U) == 0x00002040U; /* DISP + Q */
            hold_ms = 0U;
            break;
        case LTOGGLE_Q_HOLD:
            active  = (b0 & 0x00002000U) != 0U; /* Q */
            hold_ms = 600U;
            break;
        case LTOGGLE_DISP_HOLD:
            active  = (b0 & 0x00000040U) != 0U; /* DISP */
            hold_ms = 600U;
            break;
        case LTOGGLE_AFON_DISP:
            active  = ((b0 & 0x00000040U) != 0U) && ((b2 & 0x00400000U) != 0U); /* AF-ON + DISP */
            hold_ms = 0U;
            break;
        case LTOGGLE_PLAY_HOLD:
            active  = (b0 & 0x00000020U) != 0U; /* PLAY */
            hold_ms = 600U;
            break;
        case LTOGGLE_SET_HOLD:
            active  = (b0 & 0x00000010U) != 0U; /* MENU/SET */
            hold_ms = 600U;
            break;
        default:
            return;
    }

    if (!active) {
        g_tog_held    = false;
        g_tog_latched = false;
        return;
    }
    if (g_tog_latched)
        return;

    if (hold_ms == 0U) {
        g_tog_latched = true;
        g_toggle_os   = true;
    } else {
        if (!g_tog_held) {
            g_tog_held           = true;
            g_tog_press_start_ms = now_ms;
        } else if ((now_ms - g_tog_press_start_ms) >= hold_ms) {
            g_tog_latched = true;
            g_toggle_os   = true;
        }
    }
}

void kern_input_poll_hw(void)
{
    if (!g_hooked)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    uint32_t b0 = g_cam_b0_held;
    uint32_t b2 = g_cam_b2_held;
    uint32_t now_ms = kern_time_ms();

    /* Always evaluate the customizable OS Toggle Hotkey (works both VISIBLE & HIDDEN!) */
    poll_toggle_hotkey(b0, b2, now_ms);

    /* When OS is hidden (Camera Passthrough Mode), do NOT queue normal camera
     * presses into Lightbulb OS's UI queue; just keep prev masks synced. */
    if (!kern_os_is_visible()) {
        g_prev_b0 = b0;
        g_prev_b2 = b2;
        return;
    }

    /* Reserved Home chord #1: simultaneous DISP (0x40) + Q (0x2000) */
    bool allow_dispq = (g_chord_mode == LCHORD_BOTH || g_chord_mode == LCHORD_DISPQ_ONLY) &&
                       (g_toggle_mode != LTOGGLE_DISP_Q);
    bool allow_qhold = (g_chord_mode == LCHORD_BOTH || g_chord_mode == LCHORD_QHOLD_ONLY) &&
                       (g_toggle_mode != LTOGGLE_Q_HOLD);

    bool disp_q = allow_dispq && ((b0 & 0x2040U) == 0x2040U);
    if (disp_q && !g_chord_latched) {
        g_chord_latched = true;
        g_home_chord    = true;
    } else if (!disp_q && !(b0 & 0x2000U)) {
        g_chord_latched = false;
    }

    /* Reserved Home chord #2: Q held continuously >= 1200 ms */
    bool q_now = allow_qhold && ((b0 & 0x2000U) != 0);
    if (q_now && !g_q_held) {
        g_q_held = true;
        g_q_press_start_ms = now_ms;
    } else if (!q_now) {
        g_q_held = false;
    } else if (g_q_held && !g_chord_latched && (now_ms - g_q_press_start_ms) >= 1200U) {
        g_chord_latched = true;
        g_home_chord    = true;
    }

    static const struct { uint32_t mask; lantern_btn_t btn; } b0_map[] = {
        { 0x00000001U, LBTN_LEFT    },
        { 0x00000002U, LBTN_RIGHT   },
        { 0x00000004U, LBTN_UP      },
        { 0x00000008U, LBTN_DOWN    },
        { 0x00000010U, LBTN_SET     },
        { 0x00000020U, LBTN_PLAY    },
        { 0x00000040U, LBTN_DISP    },
        { 0x00000800U, LBTN_REC     },
        { 0x00002000U, LBTN_Q       },
    };
    uint32_t diff0 = b0 ^ g_prev_b0;
    if (diff0) {
        for (size_t i = 0; i < sizeof(b0_map) / sizeof(b0_map[0]); i++) {
            if (diff0 & b0_map[i].mask)
                push_ev(b0_map[i].btn, (b0 & b0_map[i].mask) != 0, now_ms);
        }
        bool shut_old = (g_prev_b0 & 0x00000300U) != 0;
        bool shut_new = (b0 & 0x00000300U) != 0;
        if (shut_old != shut_new)
            push_ev(LBTN_SHUTTER, shut_new, now_ms);
        g_prev_b0 = b0;
    }

    static const struct { uint32_t mask; lantern_btn_t btn; } b2_map[] = {
        { 0x00000001U, LBTN_LEFT      },
        { 0x00000002U, LBTN_RIGHT     },
        { 0x00000004U, LBTN_UP        },
        { 0x00000008U, LBTN_DOWN      },
        { 0x00000010U, LBTN_JOY_PRESS },
        { 0x00400000U, LBTN_AFON      },
    };
    uint32_t diff2 = b2 ^ g_prev_b2;
    if (diff2) {
        for (size_t i = 0; i < sizeof(b2_map) / sizeof(b2_map[0]); i++) {
            if (diff2 & b2_map[i].mask)
                push_ev(b2_map[i].btn, (b2 & b2_map[i].mask) != 0, now_ms);
        }
        g_prev_b2 = b2;
    }
}

bool kern_input_is_hooked(void) { return g_hooked; }

#else /* LANTERN_HOST_TEST */

static bool g_host_hooked   = false;
static bool g_host_suppress = true;
static bool g_host_btn_boot = false;

void kern_input_init(uint64_t param0)
{
    g_ev_head       = 0;
    g_ev_tail       = 0;
    g_held_mask     = 0;
    g_home_chord    = false;
    g_chord_latched = false;
    g_toggle_os     = false;
    g_tog_held      = false;
    g_tog_latched   = false;
    g_host_hooked   = true;
    g_host_btn_boot = false;
    g_host_suppress = (param0 & LANTERN_PARAM_NO_SUPPRESS) ? false : true;
}

void kern_input_shutdown(bool is_bg_task) { (void)is_bg_task; g_host_hooked = false; g_host_btn_boot = false; }
void kern_input_install_btn_boot_hook(void) { if (!g_host_hooked && sizeof(g_lantern_btn_boot_stub) <= 512U) g_host_btn_boot = true; }
bool kern_input_btn_boot_hook_armed(void) { return g_host_btn_boot; }
void kern_input_poll_hw(void) {}
bool kern_input_is_hooked(void) { return g_host_hooked; }
void kern_input_set_suppress(bool suppress) { g_host_suppress = suppress; }
bool kern_input_get_suppress(void) { return g_host_suppress; }

#endif

void kern_input_inject(lantern_btn_t btn, bool pressed)
{
    push_ev(btn, pressed, kern_time_ms());
}

int kern_input_pop(lantern_input_ev_t *ev_out)
{
    if (g_ev_tail == g_ev_head)
        return 0;
    lantern_input_ev_t ev = g_ev_q[g_ev_tail & (INPUT_Q_CAP - 1U)];
    g_ev_tail++;
    if (ev_out)
        *ev_out = ev;
    return 1;
}

uint32_t kern_input_held_mask(void) { return g_held_mask; }

void kern_input_flush(void)
{
    g_ev_tail   = g_ev_head;
    g_held_mask = 0;
}

bool kern_input_home_chord_triggered(void) { return g_home_chord; }
void kern_input_clear_home_chord(void)     { g_home_chord = false; }
bool kern_input_toggle_triggered(void)     { return g_toggle_os; }
void kern_input_clear_toggle(void)         { g_toggle_os = false; }
