/*
 * Lumix Lightbulb OS v0.2 — Single-Owner TSK4302 Input Manager (kernel/kern_input.c)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lb_raw_monitor.h"
#include "lantern_btn_boot_stub.h"

#define INPUT_Q_CAP 64U

static lantern_input_ev_t g_ev_q[INPUT_Q_CAP];
static volatile uint32_t  g_ev_head = 0;
static volatile uint32_t  g_ev_tail = 0;

static uint32_t g_held_mask        = 0;

/* The REC button: a bit in one of the three k19 button banks. Bank 0 bit 0x800 is the old guess;
 * Settings > REC Button learns the real one (kern_input_learn_rec_*), kept in BULBCFG.TXT. */
static volatile uint8_t  g_rec_bank = 0U;
static volatile uint32_t g_rec_mask = 0x00000800U;
static bool              g_rec_prev = false;

/* REC learning: the first bit that turns on in any bank (compared with the banks at start). */
static volatile uint8_t  g_learn_state = 0U;   /* 0 off, 1 waiting, 2 found */
static uint32_t          g_learn_base[3];
static uint8_t           g_learn_bank  = 0U;
static uint32_t          g_learn_mask  = 0U;

/* Other TSK4302 messages counted while learning, in case REC is not a k19 bank bit. */
#define CENSUS_CAP 16U
static volatile uint32_t g_census_on = 0U;
static lantern_input_census_t g_census[CENSUS_CAP];
static volatile uint32_t g_census_n = 0U;
static uint32_t g_q_press_start_ms = 0;
static bool     g_q_held           = false;
static bool     g_chord_latched    = false;
static volatile bool g_home_chord  = false;
static uint8_t  g_chord_mode       = LCHORD_BOTH;

/* One atomic snapshot across TSK4302 and the shell. High word = press time in ms.
 * Only packets change DOWN. Polls can expire a hold, never synthesize an edge. */
#define TOG_MODE    0xffULL
#define TOG_DOWN    (1ULL << 8)
#define TOG_FIRED   (1ULL << 9)
#define TOG_PENDING (1ULL << 10)
#define AFON_BIT    0x00400000U
static uint64_t g_toggle = LTOGGLE_AFON_HOLD;

void kern_input_set_chord_mode(uint8_t mode)
{
    if (mode < LCHORD_COUNT)
        g_chord_mode = mode;
}

void kern_input_set_toggle_mode(uint8_t mode)
{
    if (mode >= LTOGGLE_COUNT) return;
    /* Applying unrelated settings during a hold must not rearm the same press. */
    if ((__atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE) & TOG_MODE) != mode)
        __atomic_store_n(&g_toggle, mode, __ATOMIC_RELEASE);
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
        __atomic_fetch_or(&g_toggle, TOG_PENDING, __ATOMIC_RELEASE);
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

/* ---------- Bank processing shared by the camera hook and the host tests ---------- */

/* Bits that already have a job, never learned as REC. */
#define KNOWN_B0 0x0000237FU  /* arrows, SET, PLAY, DISP, shutter half/full, Q */
#define KNOWN_B2 0x0040001FU  /* joystick, AF-ON */

static volatile uint32_t g_bank_now[3];   /* latest k19 banks, written per packet */
/* Bits that went down or came up in any packet since the last poll. A take or slow
 * UI frame can span a full tap or release+re-press; tracking both catches every press. */
static uint32_t          g_bank_taps[3];
static uint32_t          g_bank_rels[3];
static volatile uint32_t g_last_press_ms;
/* Key packets, REC press packets and REC presses that came with their own release in the
 * same packet (a starved key task coalesces a tap): cumulative, for take reports. */
static uint32_t          g_key_counts[5];   /* + other messages, GPIO REC presses */

/* Press bits are edges: under a full encode load the key task can deliver a tap as one
 * packet with both the press and the release set, so the held state never shows it. */
static void note_press(const uint32_t press[3], const uint32_t rel[3])
{
    for (int i = 0; i < 3; i++) {
        if (press[i]) __atomic_fetch_or(&g_bank_taps[i], press[i], __ATOMIC_RELEASE);
        if (rel[i])   __atomic_fetch_or(&g_bank_rels[i], rel[i], __ATOMIC_RELEASE);
    }
    if ((press[0] | press[1] | press[2]) && kern_os_is_visible())
        __atomic_store_n(&g_last_press_ms, kern_time_ms(), __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_key_counts[0], 1U, __ATOMIC_RELAXED);
    unsigned bank = g_rec_bank;
    if (bank < 3U && (press[bank] & g_rec_mask)) {
        __atomic_fetch_add(&g_key_counts[1], 1U, __ATOMIC_RELAXED);
        if (rel[bank] & g_rec_mask) __atomic_fetch_add(&g_key_counts[2], 1U, __ATOMIC_RELAXED);
    }
}

uint32_t kern_input_last_press_ms(void)
{
    return __atomic_load_n(&g_last_press_ms, __ATOMIC_RELAXED);
}

void kern_input_key_counts(uint32_t out[5])
{
    for (int i = 0; i < 5; i++) out[i] = __atomic_load_n(&g_key_counts[i], __ATOMIC_RELAXED);
}
static uint32_t          g_prev_banks[3];
static bool g_afon_blocked; /* packet producer only: which side saw the press */

static bool toggle_active(uint8_t mode, uint32_t b0, uint32_t b2, uint32_t *hold_ms)
{
    switch (mode) {
        case LTOGGLE_AFON_HOLD: *hold_ms = 500U; return (b2 & AFON_BIT) != 0U;
        case LTOGGLE_DISP_Q:    *hold_ms = 0U;   return (b0 & 0x00002040U) == 0x00002040U;
        case LTOGGLE_Q_HOLD:    *hold_ms = 600U; return (b0 & 0x00002000U) != 0U;
        case LTOGGLE_DISP_HOLD: *hold_ms = 600U; return (b0 & 0x00000040U) != 0U;
        case LTOGGLE_AFON_DISP: *hold_ms = 0U;
            return ((b0 & 0x00000040U) != 0U) && ((b2 & AFON_BIT) != 0U);
        case LTOGGLE_PLAY_HOLD: *hold_ms = 600U; return (b0 & 0x00000020U) != 0U;
        case LTOGGLE_SET_HOLD:  *hold_ms = 600U; return (b0 & 0x00000010U) != 0U;
        default:                *hold_ms = 0U;   return false;
    }
}

/* A release packet can complete a hold even if the shell was busy for its
 * entire duration. A timer racing that release can only win once. */
static void update_toggle(bool packet, uint32_t b0, uint32_t b2, uint32_t packet_ms)
{
    uint64_t old = __atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE);
    for (;;) {
        bool down = (old & TOG_DOWN) != 0;
        if (!packet && (!down || (old & TOG_FIRED))) return;
        uint32_t hold_ms;
        bool active = toggle_active((uint8_t)old, b0, b2, &hold_ms);
        if (!packet) active = down;
        uint64_t next = old;
        if (active && !down)
            next = (old & (TOG_MODE | TOG_PENDING)) | TOG_DOWN | ((uint64_t)packet_ms << 32);
        if ((next & TOG_DOWN) && !(next & TOG_FIRED)) {
            /* Take the poll clock after loading the snapshot. Otherwise a newer
             * press could appear almost 2^32 ms old via unsigned subtraction. */
            uint32_t now = packet ? packet_ms : kern_time_ms();
            if (now - (uint32_t)(next >> 32) >= hold_ms)
                next |= TOG_FIRED | TOG_PENDING;
        }
        if (!active) next &= TOG_MODE | TOG_PENDING;
        if (next == old || __atomic_compare_exchange_n(&g_toggle, &old, next, false,
                                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    }
}

static void learn_note(const uint32_t cur[3])
{
    if (g_learn_state == 1U) {           /* waiting for a new bit */
        static const uint32_t known[3] = { KNOWN_B0, 0U, KNOWN_B2 };
        for (uint32_t b = 0; b < 3U; b++) {
            uint32_t fresh = cur[b] & ~g_learn_base[b] & ~known[b];
            g_learn_base[b] &= cur[b];   /* a released bit may be learned when pressed again */
            if (fresh && g_learn_state == 1U) {
                g_learn_bank  = (uint8_t)b;
                g_learn_mask  = fresh & (0U - fresh);   /* lowest new bit */
                g_learn_state = 3U;
            }
        }
    } else if (g_learn_state == 3U) {    /* candidate held: a button, not a switch, releases */
        if ((cur[g_learn_bank] & g_learn_mask) == 0U)
            g_learn_state = 2U;
    }
}

static void banks_note(const uint32_t cur[3], uint32_t now_ms)
{
    for (int i = 0; i < 3; i++) {
        uint32_t down = cur[i] & ~g_bank_now[i];
        if (down) __atomic_fetch_or(&g_bank_taps[i], down, __ATOMIC_RELEASE);
    }
    g_bank_now[0] = cur[0];
    g_bank_now[1] = cur[1];
    g_bank_now[2] = cur[2];
    update_toggle(true, cur[0], cur[2], now_ms);
    if (g_learn_state != 0U)
        learn_note(cur);
}


/* ---------- REC read straight from the GPIO data registers ----------
 * During a take on the SD card the camera nearly stops delivering key packets
 * (RAW369: one in 12 s, RAW370: six in 40 s, RAW371: none), so REC presses never
 * reach the hook. The camera's KEY task polls the GPIO data registers (0x0D151000
 * main ports, 0x0DFFB000 always-on ports; both proven read-safe).
 *
 * The REC line of this body is known: 0x0D151038 bit 0x20, low while held. It was
 * learned on the camera and stopped RAW371 and RAW372, neither of which got a single
 * REC packet. Each ready-view REC press checks it again. If a press shows no change on
 * the line twice in a row, Lightbulb forgets it and learns the line again.
 *
 * Packets arrive late: the line often moves before the hook sees the press, and in
 * LBLOG8 an idle sample taken during that gap marked the REC line as noise for the
 * whole session. So changes are kept in one-second buckets: a press looks back three
 * seconds, and a bucket counts as noise only when no REC press came near it. */
#define GPIO_MAIN_VA  0x0D151000UL
#define GPIO_MAIN_N   26U
#define GPIO_PMC_VA   0x0DFFB000UL
#define GPIO_PMC_N    8U
#define GPIO_N        (GPIO_MAIN_N + GPIO_PMC_N)
#define GPIO_REC_KNOWN_WORD 14U          /* 0x0D151038 */
#define GPIO_REC_KNOWN_BIT  0x20U        /* low while REC is held */
#define GPIO_BK       3U                 /* one-second change buckets */
static uint32_t g_gpio_prev[GPIO_N];    /* the last snapshot */
static uint32_t g_gpio_chg[GPIO_BK][GPIO_N];  /* bits that moved in each bucket */
static uint32_t g_gpio_rest[GPIO_BK][GPIO_N]; /* snapshot at the start of each bucket */
static uint32_t g_gpio_bk_ms[GPIO_BK];  /* start of each bucket */
static uint32_t g_gpio_bk, g_gpio_last_ms, g_gpio_buckets;
static uint32_t g_gpio_quiet;           /* buckets checked for noise so far */
static uint32_t g_line_edge_ms;         /* when the line in use last went to its held level */
static bool     g_line_held;
/* A REC packet with no press of its own on the line: dropped until the packet shows REC
 * up. LBLOG9: the stop press of RAW379 was read from the line; its packet came 110 ms
 * after the take had ended and started RAW380. */
static bool     g_rec_veto;
static uint32_t g_rec_vetoed;
static uint32_t g_gpio_rec_ms[4];       /* the last REC presses the hook saw */
static uint32_t g_gpio_noise[GPIO_N];   /* bits that moved with no REC press nearby */
static uint32_t g_gpio_cand[GPIO_N];    /* bits that followed every REC press so far */
static uint32_t g_gpio_level[GPIO_N];   /* their level while REC is held */
static uint32_t g_gpio_samples;
static int32_t  g_gpio_word = (int32_t)GPIO_REC_KNOWN_WORD;  /* the REC line, or -1 */
static uint32_t g_gpio_bit = GPIO_REC_KNOWN_BIT, g_gpio_on = 0U;
static bool     g_gpio_known = true;    /* the line is the built-in one, not learned */
static uint32_t g_gpio_seen, g_gpio_missed, g_gpio_miss_run;
static bool     g_gpio_have_prev;
static bool     g_rec_src_gpio;         /* REC currently also read from GPIO (a take) */
static uint32_t g_gpio_tap;             /* REC seen down by a 1 ms sample since the last poll */
static bool     g_rec_force;            /* emit_edges: count REC as down (a sampled tap) */

static uintptr_t gpio_addr(uint32_t i)
{
    return i < GPIO_MAIN_N ? GPIO_MAIN_VA + 4UL * i : GPIO_PMC_VA + 4UL * (i - GPIO_MAIN_N);
}

static void gpio_snap(uint32_t out[GPIO_N])
{
    for (uint32_t i = 0; i < GPIO_N; i++) out[i] = lantern_mmio_read32(gpio_addr(i));
}

static bool gpio_rec_near(uint32_t from_ms, uint32_t to_ms)
{
    for (uint32_t i = 0; i < 4U; i++) {
        uint32_t t = g_gpio_rec_ms[i];
        if (t && (int32_t)(t - from_ms) >= 0 && (int32_t)(to_ms - t) < 0) return true;
    }
    return false;
}

/* Outside a take, about every 10 ms while Lightbulb is visible. A gap (a take, the
 * camera view) starts the buckets over and never adds noise. */
static void gpio_watch(uint32_t now_ms)
{
    if (g_gpio_have_prev && now_ms - g_gpio_last_ms < 10U) return;
    uint32_t s[GPIO_N];
    gpio_snap(s);
    bool fresh = !g_gpio_have_prev || now_ms - g_gpio_last_ms > 300U;
    if (fresh) {
        memset(g_gpio_chg, 0, sizeof(g_gpio_chg));
        for (uint32_t k = 0; k < GPIO_BK; k++) memcpy(g_gpio_rest[k], s, sizeof(s));
        g_gpio_bk = 0U;
        g_gpio_bk_ms[0] = now_ms;
        g_gpio_buckets = 1U;
    } else {
        for (uint32_t i = 0; i < GPIO_N; i++) g_gpio_chg[g_gpio_bk][i] |= s[i] ^ g_gpio_prev[i];
        if (now_ms - g_gpio_bk_ms[g_gpio_bk] >= 1000U) {
            uint32_t old = (g_gpio_bk + 1U) % GPIO_BK;   /* the bucket about to be reused */
            if (g_gpio_buckets >= GPIO_BK &&
                !gpio_rec_near(g_gpio_bk_ms[old] - 1000U, now_ms)) {
                for (uint32_t i = 0; i < GPIO_N; i++) g_gpio_noise[i] |= g_gpio_chg[old][i];
                g_gpio_quiet++;
            }
            g_gpio_bk = old;
            g_gpio_bk_ms[old] = now_ms;
            memset(g_gpio_chg[old], 0, sizeof(g_gpio_chg[old]));
            memcpy(g_gpio_rest[old], s, sizeof(s));
            if (g_gpio_buckets < GPIO_BK) g_gpio_buckets++;
        }
    }
    memcpy(g_gpio_prev, s, sizeof(s));
    g_gpio_last_ms = now_ms;
    g_gpio_have_prev = true;
    if (g_gpio_word >= 0) {
        /* After a gap a line already held is not a new press (REC still down from the
         * stop of a take). */
        bool held = (s[g_gpio_word] & g_gpio_bit) == g_gpio_on;
        if (held && !g_line_held && !fresh) g_line_edge_ms = now_ms ? now_ms : 1U;
        g_line_held = held;
    }
}

static void gpio_rec_push(uint32_t now_ms)
{
    for (uint32_t i = 3U; i > 0U; i--) g_gpio_rec_ms[i] = g_gpio_rec_ms[i - 1U];
    g_gpio_rec_ms[0] = now_ms ? now_ms : 1U;
}

/* REC just went down according to the hook, outside a take. False: the line in use
 * shows no press of its own for this packet, so the packet is stale. */
static bool gpio_rec_note(uint32_t now_ms)
{
    gpio_rec_push(now_ms);
    if (!g_gpio_have_prev) return true;
    bool line_ok = true;
    uint32_t s[GPIO_N], cand[GPIO_N];
    gpio_snap(s);
    /* The oldest bucket start is the level at rest, up to three seconds back. */
    uint32_t oldest = g_gpio_buckets >= GPIO_BK ? (g_gpio_bk + 1U) % GPIO_BK : 0U;
    uint32_t n = 0, w = 0, bit = 0;
    for (uint32_t i = 0; i < GPIO_N; i++) {
        uint32_t moved = (s[i] ^ g_gpio_rest[oldest][i]) | (s[i] ^ g_gpio_prev[i]);
        for (uint32_t k = 0; k < GPIO_BK; k++) moved |= g_gpio_chg[k][i];
        uint32_t d = moved & ~g_gpio_noise[i];
        uint32_t held = ~g_gpio_rest[oldest][i];        /* the level away from rest */
        cand[i] = g_gpio_samples ? (g_gpio_cand[i] & d & ~(held ^ g_gpio_level[i])) : d;
        for (uint32_t m = cand[i]; m; m &= m - 1U) { n++; w = i; bit = m & (0U - m); }
        if (!g_gpio_samples) g_gpio_level[i] = held & d;
        if (g_gpio_word >= 0 && i == (uint32_t)g_gpio_word) {
            /* Check the line in use: it went down within three seconds and after the
             * press before this one (each press needs its own edge; a line still held
             * from an earlier press does not count). */
            uint32_t before = g_gpio_rec_ms[1];
            bool held_now = (s[i] & g_gpio_bit) == g_gpio_on;
            if (held_now && !g_line_held) {      /* went down since the last watch sample */
                g_line_edge_ms = now_ms ? now_ms : 1U;
                g_line_held = true;
            }
            bool ok = g_line_edge_ms && now_ms - g_line_edge_ms <= 3000U &&
                      (!before || (int32_t)(g_line_edge_ms - before) > 0);
            if (ok) { g_gpio_seen++; g_gpio_miss_run = 0U; }
            else    { g_gpio_missed++; g_gpio_miss_run++; }
            line_ok = ok;
            lantern_log_printf("INPUT: REC press %s on the REC GPIO line (%u seen, %u missed)\n",
                               ok ? "seen" : "NOT seen", (unsigned)g_gpio_seen, (unsigned)g_gpio_missed);
        }
    }
    if (g_gpio_word >= 0) {
        if (g_gpio_miss_run < 2U) {
            if (!line_ok)
                lantern_log_printf("INPUT: REC packet without its own press on the line: ignored\n");
            return line_ok;
        }
        lantern_log_printf("INPUT: REC GPIO line 0x%08lx bit 0x%08x missed two presses: learning again\n",
                           (unsigned long)gpio_addr((uint32_t)g_gpio_word), (unsigned)g_gpio_bit);
        g_gpio_word = -1;
        g_gpio_known = false;
        g_gpio_samples = 0U;
        g_gpio_miss_run = 0U;
        return true;   /* this press counts towards the new line from the next one */
    }
    if (n == 0U) {   /* nothing followed this press: start over */
        g_gpio_samples = 0U;
        lantern_log_printf("INPUT: REC press without a GPIO change, GPIO learning restarts\n");
        return true;
    }
    memcpy(g_gpio_cand, cand, sizeof(cand));
    g_gpio_samples++;
    /* One press is enough once a few quiet seconds have shown which lines move alone. */
    if (n == 1U && (g_gpio_samples >= 2U || g_gpio_quiet >= 3U)) {
        g_gpio_word = (int32_t)w;
        g_gpio_bit = bit;
        g_gpio_on = g_gpio_level[w] & bit;
        g_gpio_known = false;
        g_line_edge_ms = now_ms;
        g_line_held = true;
        g_gpio_miss_run = 0U;
        lantern_log_printf("INPUT: REC also read from GPIO 0x%08lx bit 0x%08x (%s while held) after %u press%s\n",
                           (unsigned long)gpio_addr(w), (unsigned)bit, g_gpio_on ? "high" : "low",
                           (unsigned)g_gpio_samples, g_gpio_samples == 1U ? "" : "es");
    } else {
        lantern_log_printf("INPUT: REC GPIO candidates %u after %u press%s\n", (unsigned)n,
                           (unsigned)g_gpio_samples, g_gpio_samples == 1U ? "" : "es");
    }
    return true;
}

static bool gpio_rec_held(void)
{
    if (g_gpio_word < 0) return false;
    return (lantern_mmio_read32(gpio_addr((uint32_t)g_gpio_word)) & g_gpio_bit) == g_gpio_on;
}

/* Called from every 1 ms sleep (the capture task sleeps 1 ms at a time during a take):
 * a REC tap shorter than one take loop is still caught. */
void kern_input_gpio_sample(void)
{
    if (!g_rec_src_gpio || g_gpio_word < 0) return;
    if (gpio_rec_held()) __atomic_store_n(&g_gpio_tap, 1U, __ATOMIC_RELEASE);
}

void kern_input_rec_gpio_checks(uint32_t *seen, uint32_t *missed)
{
    if (seen) *seen = g_gpio_seen;
    if (missed) *missed = g_gpio_missed;
}

int kern_input_rec_gpio(char *out, size_t cap)
{
    if (g_gpio_word >= 0)
        return snprintf(out, cap, "0x%08lx:0x%08x:%s%s", (unsigned long)gpio_addr((uint32_t)g_gpio_word),
                        (unsigned)g_gpio_bit, g_gpio_on ? "HIGH" : "LOW", g_gpio_known ? ":KNOWN" : "");
    uint32_t n = 0;
    for (uint32_t i = 0; i < GPIO_N; i++)
        for (uint32_t m = g_gpio_cand[i]; m; m &= m - 1U) n++;
    return snprintf(out, cap, "NONE (%u candidates after %u presses)", (unsigned)(g_gpio_samples ? n : 0U),
                    (unsigned)g_gpio_samples);
}

static void emit_edges(uint32_t b0, uint32_t b1, uint32_t b2, uint32_t now_ms);
static bool take_running(void);

static void process_banks(uint32_t now_ms)
{
    uint32_t b0 = g_bank_now[0], b1 = g_bank_now[1], b2 = g_bank_now[2];
    uint32_t taps[3], rels[3];
    for (int i = 0; i < 3; i++) {
        taps[i] = __atomic_exchange_n(&g_bank_taps[i], 0U, __ATOMIC_ACQUIRE);
        rels[i] = __atomic_exchange_n(&g_bank_rels[i], 0U, __ATOMIC_ACQUIRE);
    }

    /* Always evaluate the OS toggle (works both VISIBLE and HIDDEN) */
    update_toggle(false, 0, 0, 0);
    uint8_t mode = (uint8_t)__atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE);

    bool rec_now = ((g_rec_bank == 0U ? b0 : g_rec_bank == 1U ? b1 : b2) & g_rec_mask) != 0U;
    /* During a take REC is also read from GPIO, when learned. Switching the source
     * never makes an edge: a stale held bit must not start a new take. */
    bool gpio_src = take_running() && g_gpio_word >= 0;
    if (gpio_src != g_rec_src_gpio) {
        g_rec_src_gpio = gpio_src;
        g_rec_prev = rec_now || (gpio_src && gpio_rec_held());
    }

    /* When OS is hidden (Camera Passthrough Mode), do NOT queue camera presses into
     * Lightbulb OS's UI queue; just keep prev masks synced. */
    if (!kern_os_is_visible()) {
        /* Do not carry a pending Q hold or Home chord into the resumed tool. */
        g_q_held = g_chord_latched = g_home_chord = false;
        g_prev_banks[0] = b0; g_prev_banks[1] = b1; g_prev_banks[2] = b2;
        g_rec_prev = rec_now;
        return;
    }
    if (!take_running()) {
        gpio_watch(now_ms);
        uint32_t rt = (g_rec_bank == 0U ? taps[0] : g_rec_bank == 1U ? taps[1] : taps[2]) & g_rec_mask;
        /* Only the camera's own REC button moves the line; a REC learned on another
         * key is never checked against it. */
        bool own_rec = g_rec_bank == 0U && g_rec_mask == 0x800U;
        if ((rec_now || rt) && !g_rec_prev && !g_rec_veto && (b0 & 0x300U) == 0U &&
            !gpio_rec_note(now_ms) && own_rec) {
            g_rec_veto = true;
            g_rec_vetoed++;
        }
    }

    /* A key that was released and re-pressed between polls must emit release -> press
     * instead of looking continuously held and dropping the second press. */
    uint32_t r0 = taps[0] & rels[0] & b0 & g_prev_banks[0];
    uint32_t r1 = taps[1] & rels[1] & b1 & g_prev_banks[1];
    uint32_t r2 = taps[2] & rels[2] & b2 & g_prev_banks[2];
    if (r0 | r1 | r2) {
        emit_edges(g_prev_banks[0] & ~r0, g_prev_banks[1] & ~r1, g_prev_banks[2] & ~r2, now_ms);
    }

    /* A key that went down and came back up since the last poll is still a press. */
    uint32_t t0 = taps[0] & ~b0 & ~g_prev_banks[0];
    uint32_t t1 = taps[1] & ~b1 & ~g_prev_banks[1];
    uint32_t t2 = taps[2] & ~b2 & ~g_prev_banks[2];
    bool gtap = __atomic_exchange_n(&g_gpio_tap, 0U, __ATOMIC_ACQUIRE) != 0U;
    bool rec_tap = g_rec_src_gpio && gtap && !g_rec_prev && !gpio_rec_held();
    if (t0 | t1 | t2 | (uint32_t)rec_tap) {
        g_rec_force = rec_tap;
        emit_edges(b0 | t0, b1 | t1, b2 | t2, now_ms);
        g_rec_force = false;
    }

    /* Reserved Home chord #1: simultaneous DISP (0x40) + Q (0x2000) */
    bool allow_dispq = (g_chord_mode == LCHORD_BOTH || g_chord_mode == LCHORD_DISPQ_ONLY) &&
                       (mode != LTOGGLE_DISP_Q);
    bool allow_qhold = (g_chord_mode == LCHORD_BOTH || g_chord_mode == LCHORD_QHOLD_ONLY) &&
                       (mode != LTOGGLE_Q_HOLD);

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
    emit_edges(b0, b1, b2, now_ms);
}

/* Button events from one bank state against the previous one. */
static void emit_edges(uint32_t b0, uint32_t b1, uint32_t b2, uint32_t now_ms)
{
    bool rec_now = ((g_rec_bank == 0U ? b0 : g_rec_bank == 1U ? b1 : b2) & g_rec_mask) != 0U;
    if (g_rec_src_gpio && !rec_now && (g_rec_force || gpio_rec_held())) {
        rec_now = true;
        if (!g_rec_prev) {
            __atomic_fetch_add(&g_key_counts[4], 1U, __ATOMIC_RELAXED);
            gpio_rec_push(now_ms);   /* this press is used: its late packet must not count */
        }
    }
    if (g_rec_veto) {
        if (rec_now) rec_now = false;
        else g_rec_veto = false;
    }
    static const struct { uint32_t mask; lantern_btn_t btn; } b0_map[] = {
        { 0x00000001U, LBTN_LEFT    },
        { 0x00000002U, LBTN_RIGHT   },
        { 0x00000004U, LBTN_UP      },
        { 0x00000008U, LBTN_DOWN    },
        { 0x00000010U, LBTN_SET     },
        { 0x00000020U, LBTN_PLAY    },
        { 0x00000040U, LBTN_DISP    },
        { 0x00002000U, LBTN_Q       },
    };
    uint32_t diff0 = b0 ^ g_prev_banks[0];
    if (diff0) {
        for (size_t i = 0; i < sizeof(b0_map) / sizeof(b0_map[0]); i++) {
            if (diff0 & b0_map[i].mask)
                push_ev(b0_map[i].btn, (b0 & b0_map[i].mask) != 0, now_ms);
        }
        bool shut_old = (g_prev_banks[0] & 0x00000300U) != 0;
        bool shut_new = (b0 & 0x00000300U) != 0;
        if (shut_old != shut_new)
            push_ev(LBTN_SHUTTER, shut_new, now_ms);
    }

    static const struct { uint32_t mask; lantern_btn_t btn; } b2_map[] = {
        { 0x00000001U, LBTN_LEFT      },
        { 0x00000002U, LBTN_RIGHT     },
        { 0x00000004U, LBTN_UP        },
        { 0x00000008U, LBTN_DOWN      },
        { 0x00000010U, LBTN_JOY_PRESS },
        { 0x00400000U, LBTN_AFON      },
    };
    uint32_t diff2 = b2 ^ g_prev_banks[2];
    if (diff2) {
        for (size_t i = 0; i < sizeof(b2_map) / sizeof(b2_map[0]); i++) {
            if (diff2 & b2_map[i].mask)
                push_ev(b2_map[i].btn, (b2 & b2_map[i].mask) != 0, now_ms);
        }
    }

    /* REC: the learned bit (bank 0 bit 0x800 until learned); quiet while learning */
    if (rec_now != g_rec_prev && g_learn_state == 0U)
        push_ev(LBTN_REC, rec_now, now_ms);
    g_rec_prev = rec_now;

    g_prev_banks[0] = b0; g_prev_banks[1] = b1; g_prev_banks[2] = b2;
}

__attribute__((unused)) static void census_note(uint32_t src, uint32_t event_id)
{
    uint32_t n = g_census_n;
    for (uint32_t i = 0; i < n; i++) {
        if (g_census[i].src == src && g_census[i].event_id == event_id) {
            g_census[i].count++;
            return;
        }
    }
    if (n < CENSUS_CAP) {
        g_census[n].src      = src;
        g_census[n].event_id = event_id;
        g_census[n].count    = 1U;
        __asm__ volatile("" ::: "memory");
        g_census_n = n + 1U;
    }
}

/* FW 3.7 key table at 0x11e74b410: ISO is bank 0 bit 23. The front
 * and rear dial pairs start the next bank at 0x11e74b4a0. Keep native
 * exposure handling in the camera's own input task. The RAW recorder
 * retains REC, full shutter, AF-ON, navigation and menu keys. Bank 1
 * (dials, levers, grip dials) always reaches the camera, as it did
 * before the RAW HUD passed exposure keys: only the REC bit is held. */
#define RAW_KEY_ISO  0x00800000U
#define RAW_KEY_HALF 0x00000100U
/* The control dial around the four-way pad (bank 0, 2026-12-18 log: keys0=0xc000000). */
#define RAW_KEY_CTRL_DIAL 0x0C000000U
#define RAW_DIALS    0x0000000fU
#define ISO_WINDOW_MS 5000U
#define EXPO_BUSY_MS  2500U
static uint32_t g_exposure_enabled, g_iso_until, g_expo_busy_until;
static uint32_t g_exposure_held; /* input task only, includes pending releases */
/* Presses passed to the camera while the RAW HUD owns input:
 * ISO, half-press, front L/R, rear L/R; plus every bank 1 press bit seen. */
static uint32_t g_expo_cnt[LB_EXPO_COUNTS], g_expo_b1_seen, g_expo_b0_seen;

/* Every bank 0 press bit seen while the RAW HUD passes exposure keys, passed or not:
 * shows which bit the camera's ISO button really sends. */
uint32_t kern_input_exposure_b0_seen(void) { return __atomic_load_n(&g_expo_b0_seen, __ATOMIC_RELAXED); }

void kern_input_exposure_counts(uint32_t out[LB_EXPO_COUNTS], uint32_t *b1_seen)
{
    for (unsigned i = 0; i < LB_EXPO_COUNTS; ++i)
        out[i] = __atomic_load_n(&g_expo_cnt[i], __ATOMIC_RELAXED);
    if (b1_seen) *b1_seen = __atomic_load_n(&g_expo_b1_seen, __ATOMIC_RELAXED);
}

static void count_passed(uint32_t b0_press, uint32_t b1_press, uint32_t keep0)
{
    if (!__atomic_load_n(&g_exposure_enabled, __ATOMIC_RELAXED)) return;
    if ((b0_press & keep0) || b1_press)
        __atomic_store_n(&g_expo_busy_until, kern_time_ms() + EXPO_BUSY_MS, __ATOMIC_RELEASE);
    if (b0_press) __atomic_fetch_or(&g_expo_b0_seen, b0_press, __ATOMIC_RELAXED);
    if (b0_press & keep0 & RAW_KEY_ISO)  __atomic_fetch_add(&g_expo_cnt[0], 1U, __ATOMIC_RELAXED);
    if (b0_press & keep0 & RAW_KEY_HALF) __atomic_fetch_add(&g_expo_cnt[1], 1U, __ATOMIC_RELAXED);
    for (unsigned i = 0; i < 4U; ++i)
        if (b1_press & (1U << i)) __atomic_fetch_add(&g_expo_cnt[2U + i], 1U, __ATOMIC_RELAXED);
    if (b1_press) __atomic_fetch_or(&g_expo_b1_seen, b1_press, __ATOMIC_RELAXED);
}

static bool take_running(void)
{
    return __atomic_load_n(&g_exposure_enabled, __ATOMIC_ACQUIRE) == LB_EXPO_DIALS;
}

void kern_input_raw_exposure(uint32_t mode)
{
    if (mode > LB_EXPO_ISO) mode = LB_EXPO_OFF;
    __atomic_store_n(&g_exposure_enabled, mode, __ATOMIC_RELEASE);
    if (mode != LB_EXPO_ISO) __atomic_store_n(&g_iso_until, 0U, __ATOMIC_RELEASE);
}

static uint32_t iso_time_left(uint32_t now)
{
    uint32_t end = __atomic_load_n(&g_iso_until, __ATOMIC_ACQUIRE);
    uint32_t left = end - now;
    return end && left <= ISO_WINDOW_MS ? left : 0U;
}

uint32_t kern_input_iso_confirm_ms(void) { return iso_time_left(kern_time_ms()); }

uint32_t kern_input_expo_busy_ms(void)
{
    uint32_t end = __atomic_load_n(&g_expo_busy_until, __ATOMIC_ACQUIRE);
    uint32_t left = end - kern_time_ms();
    return end && left <= EXPO_BUSY_MS ? left : 0U;
}

/* The camera's ISO changed without an ISO press seen (its ISO screen is still open):
 * show the hint again until a half-press closes it. */
void kern_input_iso_hint_touch(void)
{
    if (__atomic_load_n(&g_exposure_enabled, __ATOMIC_ACQUIRE) == LB_EXPO_ISO) {
        uint32_t now = kern_time_ms();
        __atomic_store_n(&g_iso_until, now + ISO_WINDOW_MS, __ATOMIC_RELEASE);
        __atomic_store_n(&g_expo_busy_until, now + EXPO_BUSY_MS, __ATOMIC_RELEASE);
    }
}

static void exposure_masks(uint32_t now, uint32_t b0, uint32_t *keep0, uint32_t *keep1)
{
    uint32_t mode = __atomic_load_n(&g_exposure_enabled, __ATOMIC_ACQUIRE);
    bool live = mode != LB_EXPO_OFF;
    /* Ready view: ISO, half-press and the control dial reach the camera as they would
     * without Lightbulb. The camera's ISO screen opens under Lightbulb and stays open
     * until a half-press (2026-12-18: dials changed ISO for a minute), so half-press
     * always passes here. During a take, half-press also passes so manual focus
     * zoom-in (MF Assist) can be dismissed. Never forward a full shutter or a movie start. */
    uint32_t allowed = mode == LB_EXPO_ISO   ? (RAW_KEY_ISO | RAW_KEY_HALF | RAW_KEY_CTRL_DIAL)
                     : mode == LB_EXPO_DIALS ? RAW_KEY_HALF
                     : 0U;
    if (g_rec_bank == 0U) allowed &= ~g_rec_mask;
    /* The ISO hint on screen: from an ISO press until a half-press or 5 s. */
    if (b0 & allowed & RAW_KEY_ISO)
        __atomic_store_n(&g_iso_until, now + ISO_WINDOW_MS, __ATOMIC_RELEASE);
    if (b0 & allowed & RAW_KEY_HALF)
        __atomic_store_n(&g_iso_until, 0U, __ATOMIC_RELEASE);
    /* Any passed exposure button or control dial immediately pauses standby SRO0 preview
     * before orig(msg) hands the packet to the stock RTOS. */
    if (b0 & allowed)
        __atomic_store_n(&g_expo_busy_until, now + EXPO_BUSY_MS, __ATOMIC_RELEASE);
    (void)live;
    *keep0 = allowed | g_exposure_held;
    *keep1 = 0xffffffffU;
    if (g_rec_bank == 0U) *keep0 &= ~g_rec_mask;
    if (g_rec_bank == 1U) *keep1 &= ~g_rec_mask;
    g_exposure_held = b0 & *keep0;
}

#ifdef LANTERN_HOST_TEST
void kern_input_host_exposure_mask(uint32_t now, uint32_t b0, uint32_t *keep0, uint32_t *keep1)
{
    exposure_masks(now, b0, keep0, keep1);
}

void kern_input_host_exposure_press(uint32_t b0_press, uint32_t b1_press, uint32_t keep0)
{
    count_passed(b0_press, b1_press, keep0);
}
#endif

static void input_reset_shared(void)
{
    for (int i = 0; i < 3; i++) { g_bank_now[i] = 0; g_prev_banks[i] = 0; g_bank_taps[i] = 0; }
    kern_input_raw_exposure(LB_EXPO_OFF);
    __atomic_store_n(&g_expo_busy_until, 0U, __ATOMIC_RELEASE);
    g_exposure_held = 0;
    g_rec_prev = false;
    g_afon_blocked = false;
    g_learn_state = 0U;
    g_census_on = 0U;
}

void kern_input_raw_banks(uint32_t out[3])
{
    if (!out) return;
    out[0] = g_bank_now[0]; out[1] = g_bank_now[1]; out[2] = g_bank_now[2];
}

int kern_input_set_rec_button(uint8_t bank, uint32_t mask)
{
    static const uint32_t known[3] = { KNOWN_B0, 0U, KNOWN_B2 };
    if (bank > 2U || mask == 0U || (mask & (mask - 1U)) != 0U || (mask & known[bank]))
        return -1;
    g_rec_bank = bank;
    g_rec_mask = mask;
    g_rec_prev = false;
    return 0;
}

void kern_input_get_rec_button(uint8_t *bank, uint32_t *mask)
{
    if (bank) *bank = g_rec_bank;
    if (mask) *mask = g_rec_mask;
}

void kern_input_learn_rec_start(void)
{
    g_learn_base[0] = g_bank_now[0];
    g_learn_base[1] = g_bank_now[1];
    g_learn_base[2] = g_bank_now[2];
    g_learn_mask  = 0U;
    g_learn_bank  = 0U;
    g_census_n    = 0U;
    g_census_on   = 1U;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    g_learn_state = 1U;
}

int kern_input_learn_rec_state(uint8_t *bank, uint32_t *mask)
{
    uint8_t st = g_learn_state;
    if (st == 2U) {
        if (bank) *bank = g_learn_bank;
        if (mask) *mask = g_learn_mask;
        return 2;
    }
    return st == 0U ? 0 : 1;
}

void kern_input_learn_rec_stop(void)
{
    g_learn_state = 0U;
    g_census_on   = 0U;
    g_rec_prev    = ((g_rec_bank == 0U ? g_bank_now[0] : g_rec_bank == 1U ? g_bank_now[1]
                                                                          : g_bank_now[2]) & g_rec_mask) != 0U;
}

uint32_t kern_input_census(lantern_input_census_t *out, uint32_t cap)
{
    uint32_t n = g_census_n;
    if (out) {
        for (uint32_t i = 0; i < n && i < cap; i++)
            out[i] = g_census[i];
    }
    return n;
}

/* A stock REC edge marks a possible recording. Shutter and remote starts
 * are independent, so never interpret the counter as a recording flag. */
static uint32_t g_camera_rec_edges, g_camera_shutter_edges;
uint32_t kern_input_camera_shutter_count(void)
{
    return __atomic_load_n(&g_camera_shutter_edges, __ATOMIC_RELAXED);
}

uint32_t kern_input_camera_rec_count(void)
{
    return __atomic_load_n(&g_camera_rec_edges, __ATOMIC_RELAXED);
}

/* Keep AF-ON routed to the same owner through release. Otherwise showing the
 * menu mid-hold swallows the camera's release, and hiding leaks a held button.
 * Other keys follow the current suppression policy immediately. */
static uint32_t note_keys(const uint32_t cur[3], bool suppress, uint32_t now_ms)
{
    unsigned bank = g_rec_bank;
    /* The shutter can also start movies. Count the first contact, including
     * half-press, so DFS is quiet by the time the shutter is fully down. */
    if (!suppress && (cur[0] & 0x300U) && !(g_bank_now[0] & 0x300U))
        __atomic_fetch_add(&g_camera_shutter_edges, 1U, __ATOMIC_RELAXED);
    if (!suppress && bank < 3U && (cur[bank] & ~g_bank_now[bank] & g_rec_mask))
        __atomic_fetch_add(&g_camera_rec_edges, 1U, __ATOMIC_RELAXED);
    bool was_down = (g_bank_now[2] & AFON_BIT) != 0;
    if (!was_down) g_afon_blocked = suppress;
    uint32_t pass = suppress ? 0U : 0xffffffffU;
    if (g_afon_blocked) pass &= ~AFON_BIT;
    else pass |= AFON_BIT;
    banks_note(cur, now_ms);
    return pass;
}

#ifndef LANTERN_HOST_TEST

typedef uint32_t (*tsk4302_prefilter_fn)(const uint32_t *msg);
typedef int32_t  (*tk_slp_tsk_fn)(int32_t tmout);

static volatile uint32_t g_hook_active   = 0;
static volatile uint32_t g_suppress_ui   = 1;
static volatile int32_t  g_in_hook       = 0;
static volatile uint32_t g_cam_b0_held   = 0;
static volatile uint32_t g_cam_b1_held   = 0;
static volatile uint32_t g_cam_b2_held   = 0;
static volatile uint32_t g_k19_hits      = 0;
static volatile uint32_t g_suppressed    = 0;
static bool              g_hooked        = false;
static bool              g_btn_boot_armed = false;

static uint32_t lantern_tsk4302_hook(const uint32_t *msg)
{
    __atomic_fetch_add(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    if (msg) __atomic_fetch_add(&g_key_counts[3], 1U, __ATOMIC_RELAXED);
    bool suppress = false;
    bool masked = false;
    bool is_k19 = false;
    volatile uint32_t *p = NULL;
    uint32_t saved[12];

    if (g_hook_active && msg) {
        uint32_t src_tsk  = msg[1];
        uint32_t event_id = msg[2];
        uint64_t param    = *(const uint64_t *)(msg + 4);
        if (src_tsk == 0x0013U && event_id == 0x0011F001U &&
            param >= 0x100000000UL && param < 0x1E0000000UL && (param & 3UL) == 0) {
            /* Capture before broker work, which can sleep for an SD write or display switch. */
            is_k19 = true;
            uint32_t packet_ms = kern_time_ms();
            suppress = kern_input_get_suppress();
            p = (volatile uint32_t *)(uintptr_t)param;
            uint32_t b0_held = p[0], b0_press = p[1], b0_rel = p[3];
            uint32_t b1_held = p[4], b1_press = p[5], b1_rel = p[7];
            uint32_t b2_held = p[8], b2_press = p[9], b2_rel = p[11];

            uint32_t cur_b0 = (b0_held | b0_press) & ~b0_rel;
            uint32_t cur_b1 = (b1_held | b1_press) & ~b1_rel;
            uint32_t cur_b2 = (b2_held | b2_press) & ~b2_rel;
            g_cam_b0_held = cur_b0;
            g_cam_b1_held = cur_b1;
            g_cam_b2_held = cur_b2;
            const uint32_t press[3] = { b0_press, b1_press, b2_press };
            const uint32_t rel[3] = { b0_rel, b1_rel, b2_rel };
            note_press(press, rel);
            const uint32_t cur[3] = { cur_b0, cur_b1, cur_b2 };
            uint32_t keep2 = note_keys(cur, suppress, packet_ms);
            if (!suppress) g_exposure_held = 0U;
            __asm__ volatile("dmb ishst" ::: "memory");
            __atomic_fetch_add(&g_k19_hits, 1, __ATOMIC_RELAXED);
            if (suppress || keep2 != 0xffffffffU) {
                uint32_t keep0 = 0, keep1 = 0;
                if (suppress) {
                    exposure_masks(packet_ms, cur_b0, &keep0, &keep1);
                    count_passed(b0_press, b1_press & keep1, keep0);
                }
                for (int i = suppress ? 0 : 8; i < 12; i++) {
                    saved[i] = p[i];
                    uint32_t mask = i < 4 ? keep0 : i < 8 ? keep1 : keep2;
                    if (mask != 0xffffffffU) p[i] = saved[i] & mask;
                }
                __asm__ volatile("dmb ishst" ::: "memory");
                masked = true;
            }
        } else {
            if (g_census_on) census_note(src_tsk, event_id);
            kern_broker_osal_poll_once();
        }
    }

    tsk4302_prefilter_fn orig = (tsk4302_prefilter_fn)S5II_TSK4302_ORIG_IN_VA;
    uint32_t rc = orig(msg);

    if (masked) {
        for (int i = suppress ? 0 : 8; i < 12; i++)
            p[i] = saved[i];
        __asm__ volatile("dmb ishst" ::: "memory");
        __atomic_fetch_add(&g_suppressed, 1, __ATOMIC_RELAXED);
    }
    if (suppress) rc = 1;
    if (g_hook_active) {
        if (is_k19) kern_broker_osal_poll_once();
        kern_broker_osal_enforce_gr1_fast();
    }

    __atomic_fetch_sub(&g_in_hook, 1, __ATOMIC_ACQ_REL);
    return rc;
}

void kern_input_init(uint64_t param0)
{
    g_ev_head          = 0;
    g_ev_tail          = 0;
    g_held_mask        = 0;
    input_reset_shared();
    g_q_press_start_ms = 0;
    g_q_held           = false;
    g_chord_latched    = false;
    g_home_chord       = false;
    __atomic_store_n(&g_toggle, LTOGGLE_AFON_HOLD, __ATOMIC_RELEASE);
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
    g_cam_b1_held = 0;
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

    /* Ensure Site B and op 0x66 are also stock and scrub any stale boot-hook magic */
    volatile uint32_t *site_b = (volatile uint32_t *)S5II_TSK4302_SITE_B_VA;
    if (*site_b != S5II_TSK4302_SITE_B_STOCK) {
        *site_b = S5II_TSK4302_SITE_B_STOCK;
        lantern_flush_code_smp(S5II_TSK4302_SITE_B_VA, 4);
    }
    volatile uint32_t *op66 = (volatile uint32_t *)S5II_OP66_HANDLER_VA;
    if (*op66 != S5II_OP66_HANDLER_STOCK) {
        *op66 = S5II_OP66_HANDLER_STOCK;
        lantern_flush_code_smp(S5II_OP66_HANDLER_VA, 4);
    }
    *(volatile uint32_t *)S5II_CAVE_BTN_BUSY_VA  = 0U;
    *(volatile uint32_t *)S5II_CAVE_BTN_MAGIC_VA = 0U;
    lantern_dc_cvac_range(S5II_CAVE_BTN_BUSY_VA, 32U);

    g_hooked = false;
    g_btn_boot_armed = false;
    lantern_log_printf("INPUT: TSK4302 cleanly unhooked & stock anchors verified (k19=%u suppressed=%u)\n",
                       (unsigned)g_k19_hits, (unsigned)g_suppressed);
}

void kern_input_install_btn_boot_hook(void)
{
    /* Disabled for safety: Lightbulb OS always cleanly unhooks TSK4302 on exit
     * and never leaves a persistent/boot hook armed in code cave or TSK4302. */
    g_btn_boot_armed = false;
    lantern_log_printf("INPUT: boot hook disabled (safe clean-unload mode)\n");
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

void kern_input_poll_hw(void)
{
    if (!g_hooked)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    process_banks(kern_time_ms());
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
    __atomic_store_n(&g_toggle, LTOGGLE_AFON_HOLD, __ATOMIC_RELEASE);
    g_host_hooked   = (param0 & LANTERN_PARAM_NO_NATIVE_KEY) == 0;
    g_host_btn_boot = false;
    input_reset_shared();
    g_host_suppress = (param0 & LANTERN_PARAM_NO_SUPPRESS) ? false : true;
}

void kern_input_shutdown(bool is_bg_task) { (void)is_bg_task; g_host_hooked = false; g_host_btn_boot = false; }
void kern_input_install_btn_boot_hook(void) { g_host_btn_boot = false; }
bool kern_input_btn_boot_hook_armed(void) { return g_host_btn_boot; }
void kern_input_poll_hw(void) { if (g_host_hooked) process_banks(kern_time_ms()); }

/* Host tests: what the TSK4302 hook would see in one k19 packet. */
uint32_t kern_input_host_banks(uint32_t b0, uint32_t b1, uint32_t b2)
{
    const uint32_t cur[3] = { b0, b1, b2 };
    return g_host_hooked ? note_keys(cur, g_host_suppress, kern_time_ms()) : 0xffffffffU;
}
/* Host tests: the REC GPIO state as at boot. */
void kern_input_host_gpio_reset(void)
{
    memset(g_gpio_noise, 0, sizeof(g_gpio_noise));
    memset(g_gpio_cand, 0, sizeof(g_gpio_cand));
    memset(g_gpio_rec_ms, 0, sizeof(g_gpio_rec_ms));
    g_gpio_word = (int32_t)GPIO_REC_KNOWN_WORD;
    g_gpio_bit = GPIO_REC_KNOWN_BIT;
    g_gpio_on = 0U;
    g_gpio_known = true;
    g_gpio_samples = g_gpio_seen = g_gpio_missed = g_gpio_miss_run = g_gpio_quiet = 0U;
    g_gpio_have_prev = false;
    g_line_edge_ms = 0U;
    g_line_held = false;
    g_rec_veto = false;
}
/* Host tests: one k19 packet with its held, press and release words, as the hook reads it. */
uint32_t kern_input_host_packet(const uint32_t held[3], const uint32_t press[3], const uint32_t rel[3])
{
    if (!g_host_hooked) return 0xffffffffU;
    uint32_t cur[3];
    for (int i = 0; i < 3; i++) cur[i] = (held[i] | press[i]) & ~rel[i];
    note_press(press, rel);
    return note_keys(cur, g_host_suppress, kern_time_ms());
}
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
    for (int i = 0; i < 3; i++) {
        __atomic_store_n(&g_bank_taps[i], 0U, __ATOMIC_RELEASE);
        __atomic_store_n(&g_bank_rels[i], 0U, __ATOMIC_RELEASE);
    }
}

bool kern_input_home_chord_triggered(void) { return g_home_chord; }
void kern_input_clear_home_chord(void)     { g_home_chord = false; }
bool kern_input_toggle_triggered(void)
{
    return (__atomic_load_n(&g_toggle, __ATOMIC_ACQUIRE) & TOG_PENDING) != 0;
}

bool kern_input_take_toggle(void)
{
    if (!kern_input_toggle_triggered()) return false;
    return (__atomic_fetch_and(&g_toggle, ~TOG_PENDING, __ATOMIC_ACQ_REL) & TOG_PENDING) != 0;
}
