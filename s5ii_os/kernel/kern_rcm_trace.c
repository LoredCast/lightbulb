/* FW 3.7. Passive observation of the stock front ISP's live and still contexts.
 * Never touch the RCM peripheral (its clock can be gated), follow a DMA
 * address, install a callback, or call the filesystem in the sampling loop. */
#include "lantern_internal.h"
#include "lb_ssd.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef LB_TARGET_S5IIX
#define CTX0 0x117CDA6F8UL
#define STAT 0x16020000UL
#define MAILBOX 0x117B7F500UL
#define MAX_CHANGES 48U
#define WINDOW_MS 15000U

static const uintptr_t slots[] = {
    CTX0, CTX0+0xa18, 0x117CD4EE8UL, 0x117CD5918UL,
    0x117CD6350UL, 0x117CD6D68UL, 0x117CD7798UL, 0x117CD81B0UL
};
#define PLAN_BASE 0x117875938UL
#else
#define CTX0 0x117CD48F8UL
#define STAT 0x16020000UL
#define MAILBOX 0x117B79700UL
#define MAX_CHANGES 48U
#define WINDOW_MS 15000U

static const uintptr_t slots[] = {
    CTX0, CTX0+0xa18, 0x117CCF0E8UL, 0x117CCFB18UL,
    0x117CD0550UL, 0x117CD0F68UL, 0x117CD1998UL, 0x117CD23B0UL
};
#define PLAN_BASE 0x11786FB38UL
#endif
#define SLOT_COUNT (sizeof(slots)/sizeof(slots[0]))

typedef struct {
    uint32_t hidden, shutter, route, sen0, sen1, sro0, sro1, b2b0, b2b1;
    uint32_t irq_enabled, owner;
    uint32_t pointers, enabled, source, depth, compress, stripe, done;
    uint32_t start[2], width[2], count, bits[2], distance;
} rcm_sample_t;
/* The still worker selects its input tile at ctx+0x920. Each snapshot
 * describes the tile and active readers, never their buffer contents. */
/* Fixed order across passes and stripes. Every supported port has a
 * record, even when the first 16 triggers all report STOP (value 2). */
#define MAX_READERS (19U+2U+30U+9U + 18U+2U+24U+3U)
#define PLAN_GROUP 20U
#define PLAN_STEP 0x2d0U
#define PLAN_LAST 0x140U
typedef struct {
    uint32_t base, trg, ctl, stride, height, width;
    uint32_t history, valid;
    uint64_t bank0;
} reader_t;
typedef struct {
    uint32_t id, kind, unit, mode, feed, prev, links54, links58, links5c, links60, size, tile, origin;
} node_t;
/* Full register sets of the replay chain for one stripe, at the offsets
 * Panasonic's own dump routines read (PRCH at 11d846e58, M2P at 11d845140).
 * Only channels with a nonzero trigger, never _PRCHINTFLG (+0x14) or RCM. */
#define SNAP_PRCH 14U   /* SRO1 PRCH 0..9, STAT PRCH 0..1, B2B1 PRCH 0..1 */
#define SNAP_M2P  12U   /* SRO1 M2P 0..7, STAT M2P 0..1, B2B1 M2P 0..1 */
static const uint8_t prch_word[] = {0x00,0x04,0x08,0x0c,0x10,0x18,0x1c,0x20,0x80,0x84,0x88,0x8c};
static const uint8_t m2p_word[] = {0x00,0x04,0x08,0x14,0x18,0x1c,0x20,0x24};
static const uint8_t top_word[] = {0x08,0x0c,0x10,0x14,0x18,0x20,0x24,0x28,0x2c,0x30,0x34,0x38,0x3c,
                                   0x40,0x44,0x48,0x4c,0x58,0x5c,0x68};
typedef struct {
    uint32_t base, word[sizeof(prch_word)];
    uint64_t bank[8];   /* PRSAA[0..3], PRSAB[0..3] */
} prch_snap_t;
typedef struct { uint32_t base, word[sizeof(m2p_word)]; } m2p_snap_t;
/* SRO1 (0x16108000) processing registers as listed by Panasonic's SRO
 * dump at 11d99da1c: SROTOP, FSHD0..2, PGAIN0/4, SDC0/1, DPC, CSG0/1,
 * FFC, CAG, VRB, HRB, BRZ and the PZSFT pairs. Without the three
 * interrupt flags (SROTOP +0x30, SDC +0x1110 / +0x1910). */
#define SRO1_BASE 0x16108000U
static const uint16_t sro_run[][2] = {
    {0x0004,1}, {0x0010,4}, {0x0028,2}, {0x004c,2}, {0x0060,1}, {0x00a0,2},
    {0x0400,33}, {0x0488,1}, {0x0500,9}, {0x0b00,10}, {0x0b30,5}, {0x1000,2},
    {0x1020,3}, {0x1104,3}, {0x1114,1}, {0x1400,1}, {0x1480,18}, {0x1500,18},
    {0x1580,3}, {0x1590,3}, {0x15a0,5}, {0x15c0,5}, {0x15e0,5}, {0x1600,5},
    {0x1620,5}, {0x1640,5}, {0x1660,5}, {0x1680,5}, {0x16c0,42}, {0x1800,2},
    {0x1820,3}, {0x1904,3}, {0x1914,1}, {0x1a1c,1}, {0x1b1c,1}, {0x1c00,1},
    {0x1c80,18}, {0x1d00,18}, {0x1d80,3}, {0x1d90,3}, {0x1da0,5}, {0x1dc0,5},
    {0x1de0,5}, {0x1e00,5}, {0x1e20,5}, {0x1e40,5}, {0x1e60,5}, {0x1e80,5},
    {0x1ec0,42}, {0x2000,10}, {0x2030,3}, {0x2040,3}, {0x2050,3}, {0x2060,3},
    {0x2070,1}, {0x2078,20}, {0x20d0,11}, {0x2400,33}, {0x2488,1}, {0x2500,9},
    {0x2800,10}, {0x2830,5}, {0x2a00,1}, {0x2a20,24}, {0x2b00,2}, {0x2b0c,4},
    {0x2b38,3}, {0x2b80,3}, {0x2ba0,1}, {0x2c00,57}, {0x2d00,1}, {0x2d20,24},
    {0x2f00,7}, {0x2f40,15}, {0x2f80,15}, {0x2fc0,1}, {0x3000,8}, {0x3100,50},
    {0x3400,5}, {0x3420,3}, {0x3440,5}, {0x3460,7}, {0x3480,3}, {0x3490,3},
    {0x34a0,2}, {0x3800,33}, {0x3888,1}, {0x3900,2}, {0x3910,5}
};
/* SRO1 linkage sampled only while its PRCH0 is running. Skip interrupt
 * flags, trigger targets and bank address registers. */
static const uint16_t ak_word[] = {4,8,0xc,0x10,0xa0,0x400,0x404,0x408,0x40c,0x410,0x414,0x418};
/* Stock B2BTOP dump at 11d83f128..748, excluding interrupt flags
 * +24 and +84. Keep CTL1, CTL2 and CTL3 first for the route comparison. */
static const uint8_t b2b_word[] = {8,12,0x44,4,0x10,0x14,0x18,0x1c,0x20,0x3c,0x40,0x80,0x88,0xa0,0xa4};
/* Stock dump_B2B_WNR1 at 11d85a45c, names at 10fab3570, and
 * dump_B2B_FLR1 at 11d85a6cc, names at 10fab2470. Only during replay.
 * Skip FLIRQ (FLR1 +40). WNR1 +40 is WNR_OUT. */
static const uint8_t wnr_word[] = {0,0x1c,0x20,0x24,0x28,0x2c,0x30,0x40};
static const uint8_t flr_word[] = {0,4,8,12,16,0x20,0x44,0x48,0x4c};
#define SRO_WORDS 737U
typedef struct {
    uint32_t pass, prchs, m2ps, top[sizeof(top_word)], sro_pass, sro[SRO_WORDS];
    uint32_t wnr[sizeof(wnr_word)], wnr_cfg;
    uint32_t b2b[sizeof(b2b_word)], flr[sizeof(flr_word)];
    uint32_t down[4];   /* kind 5 unit 1 +a40/+a44/+804, kind 9 unit 1 +80c */
    uint32_t k9[RCM_K9_WORDS];
    uint32_t b2ball[RCM_B2B_WORDS];
    uint32_t rcm[68];   /* encoder +0x00..+0x10C while the replay encodes */
    uint32_t ak[sizeof(ak_word)/sizeof(ak_word[0])];
    prch_snap_t prch[SNAP_PRCH];
    m2p_snap_t m2p[SNAP_M2P];
} regs_t;
typedef struct {
    uint32_t ms, observations, width, height, x, depth, readers, dropped;
    uint32_t plan_id, kind, unit, mode, flags, issue;
    uint32_t nodes;
    node_t graph[PLAN_GROUP];
    reader_t channel[MAX_READERS];
    regs_t regs;
} input_t;

static struct {
    input_t input[2];
    bool armed, started, frozen;
    uint32_t arm_ms, hide_ms, last, polls, missed, count;
    uint32_t last_shutter, fast_start, max_gap;
    bool fast;
    rcm_sample_t prev[SLOT_COUNT];
    struct { uint32_t ms, slot; rcm_sample_t s; } entries[MAX_CHANGES];
    /* Resource states (read-only query) when armed and once while SRO1 replays. */
    bool matched_pair;
    bool refs_ok[2];
    uint32_t refs[2][RCM_ISP_REF_COUNT];
    bool res_idle_ok, res_run_ok;
    uint32_t res_run_pass;
    uint8_t res_idle[RCM_RES_COUNT], res_run[RCM_RES_COUNT];
} rcm;

static uint64_t pair(uintptr_t a)
{
    uint32_t lo = lantern_mmio_read32(a);
    return lo | ((uint64_t)lantern_mmio_read32(a+4) << 32);
}

static bool anchors(void)
{
#ifdef LB_TARGET_S5IIX
    return lantern_mmio_read32(0x11D7FEB60UL) == 0xD2814302U &&
           pair(0x11D7FEB80UL) == CTX0 &&
           pair(0x11D7B9CF0UL) == slots[2] && pair(0x11D7BEA10UL) == slots[3] &&
           pair(0x11D7D41E8UL) == slots[4] && pair(0x11D7F0BB0UL) == slots[6] &&
           pair(0x11D78F280UL)+8 == MAILBOX &&
           lantern_mmio_read32(0x11D78E33CUL) == 0xF940041CU &&
           lantern_mmio_read32(0x11D6FEBB4UL) == 0xB9406801U &&
           pair(0x11D6FEDC0UL) == 0x16000000UL &&
           pair(0x11D4EC798UL) == 0x1178AE008UL &&
           lantern_mmio_read32(0x11D421844UL) == 0x7980A442U &&
           lantern_mmio_read32(0x11D42567CUL) == 0x7100081FU &&
           pair(0x11D4EC7C8UL) == PLAN_BASE && pair(0x11D4221C8UL) == PLAN_BASE &&
           lantern_mmio_read32(0x11D4EC7ACUL) == 0x52805A02U &&
           lantern_mmio_read32(0x11D7A90C8UL) == 0xF9049274U &&
           pair(0x11D6FEDB8UL) == 0x1178B95DCUL &&
           lantern_mmio_read32(0x11D6FE9E8UL) == 0xF9449014U &&
           lantern_mmio_read32(0x11D6FEA54UL) == 0x3944E682U &&
           lantern_mmio_read32(0x11D6FEB44UL) == 0x79415421U &&
           lantern_mmio_read32(0x11DACD0F0UL) == 0xD29EA002U &&
           lantern_mmio_read32(0x11DAD0DA4UL) == 0xD2820903U &&
           lantern_mmio_read32(0x11DAB7DF0UL) == 0xD28406C3U &&
           lantern_mmio_read32(0x11DA09A08UL) == 0xB9730003U &&
           lantern_mmio_read32(0x11DAC4CC8UL) == 0xB9008004U &&
           lantern_mmio_read32(0x11D6FEB60UL) == 0xF904DC40U &&
           lantern_mmio_read32(0x11D78E960UL) == 0xB9011822U &&
           pair(0x11DAD1FA0UL) == 0x16000000UL &&
           lantern_mmio_read32(0x11DAD1D84UL) == 0xB9405851U;
#else
    return lantern_mmio_read32(0x11D7F2140UL) == 0xD2814302U &&
           pair(0x11D7F2160UL) == CTX0 &&
           pair(0x11D7AC2D0UL) == slots[2] && pair(0x11D7B0FF0UL) == slots[3] &&
           pair(0x11D7C67C8UL) == slots[4] && pair(0x11D7E3190UL) == slots[6] &&
           pair(0x11D783860UL)+8 == MAILBOX &&
           lantern_mmio_read32(0x11D78291CUL) == 0xF940041CU &&
           lantern_mmio_read32(0x11D6F2194UL) == 0xB9406801U &&
           pair(0x11D6F23A0UL) == 0x16000000UL &&
           pair(0x11D4DFD78UL) == 0x1178A8208UL &&
           lantern_mmio_read32(0x11D416E24UL) == 0x7980A442U &&
           lantern_mmio_read32(0x11D41AC5CUL) == 0x7100081FU &&
           pair(0x11D4DFDA8UL) == PLAN_BASE && pair(0x11D4177A8UL) == PLAN_BASE &&
           lantern_mmio_read32(0x11D4DFD8CUL) == 0x52805A02U &&
           lantern_mmio_read32(0x11D79C6A8UL) == 0xF9049274U &&
           pair(0x11D6F2398UL) == 0x1178B37DCUL &&
           lantern_mmio_read32(0x11D6F1FC8UL) == 0xF9449014U &&
           lantern_mmio_read32(0x11D6F2034UL) == 0x3944E682U &&
           lantern_mmio_read32(0x11D6F2124UL) == 0x79415421U &&
           lantern_mmio_read32(0x11DAAC6D0UL) == 0xD29EA002U &&
           lantern_mmio_read32(0x11DAB0384UL) == 0xD2820903U &&
           lantern_mmio_read32(0x11DA993D0UL) == 0xD28406C3U &&
           lantern_mmio_read32(0x11D9EBFE8UL) == 0xB9730003U &&
           lantern_mmio_read32(0x11DAA52A8UL) == 0xB9008004U &&
           lantern_mmio_read32(0x11D6F2140UL) == 0xF904DC40U &&
           lantern_mmio_read32(0x11D782F40UL) == 0xB9011822U &&
           pair(0x11DAB2580UL) == 0x16000000UL &&
           lantern_mmio_read32(0x11DAB2364UL) == 0xB9405851U;
#endif
}

/* Pointers owned by the camera can be null or change during a transition.
 * Restrict all indirection to the known program data, BSS and heap dump windows. */
static uintptr_t ram_ptr(uintptr_t addr)
{
    uint64_t p = pair(addr);
    if ((p & 7U) || p < 0x10F926000ULL || p > 0x11BF90500ULL-0x1000U ||
        (p > 0x117D347F0ULL-0x1000U && p < 0x117D34800ULL)) return 0;
    return (uintptr_t)p;
}

/* 0 = empty, 1..8 = slot + 1, 9 = unrecognized/transition.
 * Only compare the returned pointer with the allowlist. */
static unsigned completion_owner(void)
{
    uintptr_t desc = ram_ptr(MAILBOX);
    if (!desc) return 0;
    uint32_t kind = lantern_mmio_read32(desc);
    uintptr_t ctx;
    if (kind) ctx = pair(desc+8);
    else {
        uint32_t flags = lantern_mmio_read32(desc+4);
        unsigned i = ((flags >> 16) & 1U) ^ ((flags & 255U) != 0);
        ctx = slots[i];
    }
    if (desc != ram_ptr(MAILBOX)) return 9;
    for (unsigned i=0; i<SLOT_COUNT; ++i) if (ctx == slots[i]) return i+1;
    return 9;
}

static bool sample_slot(uintptr_t ctx, rcm_sample_t *s)
{
    uintptr_t cfg = ram_ptr(ctx+0x318), fmt = ram_ptr(ctx+0x320), result = ram_ptr(ctx+0x3a0);
    s->pointers = !!cfg | ((unsigned)!!fmt << 1) | ((unsigned)!!result << 2);
    if (cfg) {
        s->enabled = lantern_mmio_read32(cfg+0xc00) & 255U;
        s->source = lantern_mmio_read32(cfg+0xc08);
    }
    if (fmt) {
        s->depth = lantern_mmio_read32(fmt+0x188);
        s->compress = lantern_mmio_read32(fmt+0x190);
    }
    /* Read the context geometry even if the format has already retired.
     * Its independent copy in the completion record survives reconfiguration. */
    if (result || s->compress == 3 || (s->enabled && s->source == 7) ||
        lantern_mmio_read32(ctx+0x9a8)) {
        s->stripe = lantern_mmio_read32(ctx+12) & 255U;
        s->done = lantern_mmio_read32(ctx+0x85c);
        for (unsigned j = 0; j < 2; ++j) {
            s->start[j] = lantern_mmio_read32(ctx+0x998+j*4);
            s->width[j] = lantern_mmio_read32(ctx+0x9a8+j*4);
        }
        if (result) {
            s->count = lantern_mmio_read32(result+0x190) & 255U;
            if (s->count > 8U) return false;
            for (unsigned j=0; j<2 && j<s->count; ++j) {
                uint32_t width = lantern_mmio_read32(result+0x218+j*8);
                if (width && width <= 8192) s->width[j] = width;
                s->bits[j] = lantern_mmio_read32(result+0x298+j*4);
            }
            if (s->count >= 2U) {
                uint64_t a = pair(result+0x198), b = pair(result+0x1a0);
                if (a && b >= a && b-a <= 0x10000000ULL) s->distance = (uint32_t)(b-a);
            }
            if ((lantern_mmio_read32(result+0x190) & 255U) != s->count) return false;
        }
    }
    return cfg == ram_ptr(ctx+0x318) && fmt == ram_ptr(ctx+0x320) && result == ram_ptr(ctx+0x3a0);
}

/* FW 3.7 IM_PRO driver tables. PRCH has its own channel numbering,
 * independent of M2P. The SDK excludes B2B channel 4 on units 1/2.
 * Read trigger/configuration only, no interrupt status or ack registers. */
static void read_bank(input_t *p, uint32_t base, unsigned channels, bool unpack)
{
    for (unsigned j=0; j<channels; ++j) {
        if (j==4 && (base==0x1620b600U || base==0x16213600U)) continue;
        if (p->readers >= MAX_READERS) { p->dropped = 1; return; }
        reader_t *r = &p->channel[p->readers++];
        uint32_t a = base + j*0x100U;
        uint32_t trg = lantern_mmio_read32(a) & 3U;
        r->base = a;
        r->history |= trg << (2U*(p->observations-1U));
        /* The firmware waits for 2 at 11d41ac5c and issues 1 to start.
         * Save idle configuration on the final pass only. A later active
         * trigger supersedes a stopped/empty pass. Never clear a flag. */
        /* Leave zero-trigger channels alone, including clocked-down units. */
        if (!trg) continue;
        if (!(trg & 1U) && (p->observations < 3 || (r->valid && (r->trg & 1U)))) continue;
        if (r->valid && r->trg == trg && (unpack || (r->height && r->width))) continue;
        reader_t sample = { .base=a, .trg=trg, .history=r->history, .valid=1 };
        if (unpack) {
            sample.ctl = lantern_mmio_read32(a+8);
            sample.stride = lantern_mmio_read32(a+0x14); /* M2PBSFT */
        } else {
            sample.ctl = lantern_mmio_read32(a+4);
            sample.stride = lantern_mmio_read32(a+0x80);
            sample.height = lantern_mmio_read32(a+0x84) & 0x3fffU;
            sample.width = lantern_mmio_read32(a+0x88) & 0xffffffU;
            if (sample.height && sample.width) sample.bank0 = pair(a+0x40);
        }
        if ((lantern_mmio_read32(a) & 3U) == trg) *r = sample;
    }
}

/* The 16 front jobs have 20 plan entries each (11d4dfd50/80). Record
 * scalar fields and link indices only. In particular 11d416e10 uses +78,
 * the +52 predecessor and its +0c byte to decide whether to start PRCH0/1.
 * A link is never followed or treated as an address. */
static void sample_graph(input_t *p, unsigned stripe)
{
    unsigned first = p->plan_id / PLAN_GROUP * PLAN_GROUP;
    if (first + PLAN_GROUP > PLAN_LAST) return;
    for (unsigned j=0; j<PLAN_GROUP; ++j) {
        unsigned id = first+j;
        uintptr_t a = PLAN_BASE + id*PLAN_STEP;
        uint32_t kind = lantern_mmio_read32(a);
        if (!kind || kind >= 22 || (lantern_mmio_read32(a+4)&0xffffU) != id) continue;
        node_t *n = &p->graph[p->nodes];
        n->id = id;
        n->kind = kind;
        n->unit = lantern_mmio_read32(a+8);
        n->mode = lantern_mmio_read32(a+0x7c);
        n->feed = lantern_mmio_read32(a+0x78);
        n->prev = lantern_mmio_read32(a+0x50)>>16;
        n->links54 = lantern_mmio_read32(a+0x54);
        n->links58 = lantern_mmio_read32(a+0x58);
        n->links5c = lantern_mmio_read32(a+0x5c);
        n->links60 = lantern_mmio_read32(a+0x60);
        n->size = (lantern_mmio_read32(a+0x38)&0xffffU) | (lantern_mmio_read32(a+0x3c)<<16);
        uintptr_t tile = a+0xa8+stripe*16U;
        n->tile = lantern_mmio_read32(tile);
        n->origin = (lantern_mmio_read32(tile+4)&0xffffU) | ((lantern_mmio_read32(a+12)&255U)<<16);
        if (kind == lantern_mmio_read32(a) && n->tile == lantern_mmio_read32(tile) &&
            (lantern_mmio_read32(a+4)&0xffffU) == id) ++p->nodes;
    }
}

/* 11d4dfd80 returns a fixed table entry. 11d79c6a8 saves the B2B
 * entry in the context. The reader start routine advances +0x139
 * (11d4170f0) independently of the in-flight stripe. Use the context's
 * index for the tile, and collect the plan index only as evidence. */
static void sample_plan(input_t *p, const rcm_sample_t *s)
{
    uintptr_t ref = slots[6]+0x920;
    uint64_t plan = pair(ref);
    if (!plan) { p->issue |= 1U; return; }
    if (plan < PLAN_BASE || plan > PLAN_BASE+PLAN_LAST*PLAN_STEP ||
        (plan-PLAN_BASE)%PLAN_STEP) { p->issue |= 2U; return; }
    uintptr_t tile = plan+0xa8+s->stripe*16U;
    uint32_t flags = lantern_mmio_read32(plan+0x138) & 0xffffU;
    uint32_t wh = lantern_mmio_read32(tile), x = lantern_mmio_read32(tile+4) & 0xffffU;
    uint32_t kind = lantern_mmio_read32(plan), unit = lantern_mmio_read32(plan+8);
    uint32_t mode = lantern_mmio_read32(plan+0x7c);
    if (plan != pair(ref) || wh != lantern_mmio_read32(tile)) { p->issue |= 4U; return; }
    p->plan_id = (plan-PLAN_BASE)/PLAN_STEP;
    p->kind = kind;
    p->unit = unit;
    p->mode = mode;
    p->flags = flags;
    if ((flags & 255U) != 2) p->issue |= 8U;
    if ((flags >> 8) != s->stripe) p->issue |= 16U;
    if (!(wh >> 16) || (wh >> 16) > 16384U || (wh & 0xffffU) > 8192U ||
        (wh & 0xffffU) < s->width[s->stripe] + s->start[s->stripe]) {
        p->issue |= 32U;
        return;
    }
    p->width = wh & 0xffffU;
    p->height = wh >> 16;
    p->x = x;
}

static void snap_bank(regs_t *r, uint32_t base, unsigned channels, bool unpack)
{
    for (unsigned j=0; j<channels; ++j) {
        uint32_t a = base + j*0x100U;
        if (!(lantern_mmio_read32(a) & 3U)) continue;
        if (unpack) {
            if (r->m2ps >= SNAP_M2P) return;
            m2p_snap_t *m = &r->m2p[r->m2ps++];
            m->base = a;
            for (unsigned k=0; k<sizeof(m2p_word); ++k) m->word[k] = lantern_mmio_read32(a+m2p_word[k]);
        } else {
            if (r->prchs >= SNAP_PRCH) return;
            prch_snap_t *c = &r->prch[r->prchs++];
            c->base = a;
            for (unsigned k=0; k<sizeof(prch_word); ++k) c->word[k] = lantern_mmio_read32(a+prch_word[k]);
            for (unsigned k=0; k<8; ++k) c->bank[k] = pair(a+0x40+k*8U);
        }
    }
}

/* Keep the pass in which SRO1 PRCH0 runs; otherwise the first pass. */
static void snap_regs(input_t *p)
{
    regs_t r = { .pass = p->observations };
    for (unsigned k=0; k<sizeof(top_word); ++k) r.top[k] = lantern_mmio_read32(STAT+top_word[k]);
    snap_bank(&r, 0x1610c800U, 10, false);
    snap_bank(&r, 0x16027300U, 2, false);
    snap_bank(&r, 0x1620b600U, 2, false);
    snap_bank(&r, 0x1610c000U, 8, true);
    snap_bank(&r, 0x16027100U, 2, true);
    snap_bank(&r, 0x1620af00U, 2, true);
    bool running = r.prchs && r.prch[0].base == 0x1610c800U && (r.prch[0].word[0] & 3U) == 3U;
    if (running) {
        for (unsigned k=0; k<sizeof(b2b_word); ++k)
            r.b2b[k] = lantern_mmio_read32(0x16208000UL + b2b_word[k]);
        /* Local gates written by the kind 5 (11da655a0) and kind 9
         * (11da8fa40) clock drivers, powered during the replay. */
        r.down[0] = lantern_mmio_read32(0x16221a40UL);
        r.down[1] = lantern_mmio_read32(0x16221a44UL);
        r.down[2] = lantern_mmio_read32(0x16221804UL);
        r.down[3] = lantern_mmio_read32(0x1624280cUL);
        kern_rcm_k9_read(1, r.k9);
        kern_rcm_b2b_read(1, r.b2ball);
        /* Same cfg pointer as the active slot. Read the byte at +b7a
         * from an aligned word, and never save the pointer. */
        uintptr_t cfg = ram_ptr(slots[6]+0x318);
        r.wnr_cfg = cfg ? (lantern_mmio_read32(cfg+0xb78) >> 16) & 255U : 0x100U;
        for (unsigned k=0; k<sizeof(wnr_word); ++k)
            r.wnr[k] = lantern_mmio_read32(0x172a3000UL + wnr_word[k]);
        for (unsigned k=0; k<sizeof(flr_word); ++k)
            r.flr[k] = lantern_mmio_read32(0x172a3400UL + flr_word[k]);
        for (unsigned k=0; k<sizeof(ak_word)/sizeof(ak_word[0]); ++k)
            r.ak[k] = lantern_mmio_read32(SRO1_BASE + 0x7800 + ak_word[k]);
    }
    if (!p->regs.pass || running) {
        if (p->regs.sro_pass) {
            r.sro_pass = p->regs.sro_pass;
            memcpy(r.sro, p->regs.sro, sizeof(r.sro));
            memcpy(r.rcm, p->regs.rcm, sizeof(r.rcm));
        }
        p->regs = r;
    }
    /* Read the processing registers once, while the replay reader runs. */
    if (running && !p->regs.sro_pass) {
        /* Encoder +0x00..+0x10C, once per stripe, read only. The encode
         * test reads these in idle video mode before its own clock writes
         * without trouble; here the stock encode is running. */
        for (unsigned k=0; k<68U; ++k) p->regs.rcm[k] = lantern_mmio_read32(0x17284400UL + 4U*k);
        unsigned w = 0;
        for (unsigned k=0; k<sizeof(sro_run)/sizeof(sro_run[0]); ++k)
            for (unsigned j=0; j<sro_run[k][1] && w<SRO_WORDS; ++j)
                p->regs.sro[w++] = lantern_mmio_read32(SRO1_BASE + sro_run[k][0] + j*4U);
        p->regs.sro_pass = p->observations;
    }
    if (running && !rcm.res_run_ok) {
        rcm.refs_ok[1] = kern_rcm_isp_refs(rcm.refs[1]);
        rcm.res_run_ok = kern_rcm_res_survey(rcm.res_run);
        rcm.res_run_pass = p->observations;
    }
}

static void sample_input(const rcm_sample_t *s, uint32_t ms)
{
    /* Only observe readers in the verified two-stripe still window.
     * Their register addresses are fixed, independent of the plan. */
    if (!s->hidden || !s->irq_enabled || s->done || !s->enabled || s->source != 7 ||
        s->compress != 3 || s->stripe > 1 || s->count != s->stripe ||
        !s->width[0] || !s->width[1] || s->width[0] > 8192 || s->width[1] > 8192 ||
        s->pointers != 7) return;
    input_t *p = &rcm.input[s->stripe];
    if (p->observations >= 3 || (p->observations && ms-p->ms < p->observations*4U)) return;
    if (!p->observations) {
        p->ms = ms;
        p->depth = lantern_mmio_read32(0x1178B37DCUL) ? 14U : 16U;
    }
    if (!p->height) sample_plan(p, s);
    if (p->height && !p->nodes) sample_graph(p, s->stripe);
    ++p->observations;
    p->readers = 0;
    /* 11daac6c0, 11d9ebfe8, 11dab0370, 11da993b0 (PRCH)
     * 11daac570, 11d9eb8e8, 11daacaa0, 11da99160 (M2P). */
    for (unsigned u=0; u<3; ++u) read_bank(p, 0x16203600U + u*0x8000U, 7, false);
    read_bank(p, 0x16027300U, 2, false);
    for (unsigned u=0; u<3; ++u) read_bank(p, 0x16104800U + u*0x8000U, 10, false);
    read_bank(p, 0x1600f500U, 9, false);
    for (unsigned u=0; u<3; ++u) read_bank(p, 0x16202f00U + u*0x8000U, 6, true);
    read_bank(p, 0x16027100U, 2, true);
    for (unsigned u=0; u<3; ++u) read_bank(p, 0x16104000U + u*0x8000U, 8, true);
    read_bank(p, 0x1600f200U, 3, true);
    snap_regs(p);
}

bool kern_rcm_b2b_route(uint32_t ctl[3])
{
    /* Only use the direct path (bit 0 clear) and the fields packed by
     * IM_PRO at 11da96740 and 11da96800. No external files or DMA data. */
    if (!ctl || rcm.armed || !rcm.matched_pair) return false;
    const uint32_t *a = rcm.input[0].regs.b2b;
    for (unsigned i=0; i<2; ++i) {
        const input_t *p = &rcm.input[i];
        if (!p->regs.sro_pass || p->kind != 4 || p->unit != 1 ||
            memcmp(p->regs.b2b, a, 3*sizeof(uint32_t))) return false;
    }
    if (!(a[0] | a[1] | a[2]) || (a[0] & ~0x770010U) ||
        (a[1] & ~0x303U) || (a[2] & ~0x11U)) return false;
    memcpy(ctl,a,3*sizeof(uint32_t));
    return true;
}

/* The table leaves out the read-to-clear flags (_VHDINTFLG, _SDCINTFLG),
 * so a running unit can be read. */
void kern_rcm_sro_read_at(uintptr_t sro_base, uint32_t w[RCM_SRO_WORDS])
{
    unsigned n = 0;
    for (unsigned k=0; k<sizeof(sro_run)/sizeof(sro_run[0]); ++k)
        for (unsigned j=0; j<sro_run[k][1] && n<RCM_SRO_WORDS; ++j)
            w[n++] = lantern_mmio_read32(sro_base + sro_run[k][0] + j*4U);
    while (n < RCM_SRO_WORDS) w[n++] = 0;
}

void kern_rcm_sro_read(uint32_t w[RCM_SRO_WORDS])
{
    kern_rcm_sro_read_at(SRO1_BASE, w);
}

size_t kern_rcm_sro_format(char *out, size_t cap, const char *tag, const uint32_t w[RCM_SRO_WORDS])
{
    size_t n = 0;
    unsigned i = 0;
    for (unsigned k=0; k<sizeof(sro_run)/sizeof(sro_run[0]) && i<RCM_SRO_WORDS; ++k) {
        int len = snprintf(out+n, n < cap ? cap-n : 0, "%s %04x", tag, sro_run[k][0]);
        if (len < 0 || n+(size_t)len >= cap) return 0;
        n += (size_t)len;
        for (unsigned j=0; j<sro_run[k][1] && i<RCM_SRO_WORDS; ++j, ++i) {
            len = snprintf(out+n, cap-n, " %08x", w[i]);
            if (len < 0 || n+(size_t)len >= cap) return 0;
            n += (size_t)len;
        }
        if (n+2 >= cap) return 0;
        out[n++] = '\n';
        out[n] = 0;
    }
    return n;
}

/* Offsets and lengths from the stock dump_B2B_* functions (B2BTOP at
 * 11d83f128 .. AKICK at 11d84d5c8, names 11ebc0450..), 0x16000000 +
 * (unit << 15) + 0x200000 + offset. */
static const uint16_t b2b_run[][2] = {
    {0x0004,8}, {0x003c,3}, {0x0080,1}, {0x0088,1}, {0x00a0,2}, {0x0100,7},
    {0x0200,47}, {0x0300,2}, {0x0800,5}, {0x0818,5}, {0x0830,19}, {0x0880,11},
    {0x08b0,1}, {0x08b8,3}, {0x08c8,3}, {0x08d8,1}, {0x08e0,1}, {0x08e8,1},
    {0x08f0,1}, {0x08f8,1}, {0x0900,1}, {0x0908,1}, {0x0910,1}, {0x0918,1},
    {0x0920,1}, {0x0928,1}, {0x0930,1}, {0x0938,1}, {0x0940,1}, {0x0948,1},
    {0x0950,1}, {0x0960,5}, {0x0980,1}, {0x0988,1}, {0x0990,7}, {0x09b0,3},
    {0x09c0,7}, {0x09e0,3}, {0x09f0,6}, {0x0a10,26}, {0x0a80,5}, {0x0aac,27},
    {0x0b20,5}, {0x0b4c,27}, {0x0bc0,5}, {0x0bf0,26}, {0x0c60,5}, {0x0c90,5},
    {0x1004,1}, {0x1100,2}, {0x1200,2}, {0x1400,33}, {0x1488,1}, {0x1500,9},
    {0x1800,10}, {0x1830,5}, {0x1900,10}, {0x1930,5}, {0x1a00,1}, {0x1a08,7},
    {0x1a28,2}, {0x1a50,4}, {0x1a70,3}, {0x1b00,1}, {0x1b08,7}, {0x1b28,2},
    {0x1b50,4}, {0x1b70,3}, {0x1c00,2}, {0x2004,1}, {0x2010,4}, {0x2080,25},
    {0x2100,25}, {0x2200,49}, {0x2400,1}, {0x2440,17}, {0x2500,7}, {0x2550,7},
    {0x2570,1}, {0x2578,1}, {0x2600,7}, {0x2650,7}, {0x2670,1}, {0x2678,1},
    {0x2700,7}, {0x2750,7}, {0x2770,1}, {0x2778,1}, {0x2800,7}, {0x2850,7},
    {0x2870,1}, {0x2878,1}, {0x2a00,10}, {0x2a40,1}, {0x2a48,1}, {0x2a50,1},
    {0x2a58,1}, {0x2a60,1}, {0x2a68,1}, {0x2a70,1}, {0x2a78,1}, {0x2a80,3},
    {0x2b00,10}, {0x2b40,1}, {0x2b48,1}, {0x2b50,1}, {0x2b58,1}, {0x2b60,1},
    {0x2b68,1}, {0x2b70,1}, {0x2b78,1}, {0x2b80,3}, {0x2c00,10}, {0x2c40,1},
    {0x2c48,1}, {0x2c50,1}, {0x2c58,1}, {0x2c60,1}, {0x2c68,1}, {0x2c70,1},
    {0x2c78,1}, {0x2c80,3}, {0x2d00,10}, {0x2d40,1}, {0x2d48,1}, {0x2d50,1},
    {0x2d58,1}, {0x2d60,1}, {0x2d68,1}, {0x2d70,1}, {0x2d78,1}, {0x2d80,3},
    {0x2f00,3}, {0x2f14,5}, {0x3004,2}, {0x3014,5}, {0x3100,3}, {0x3114,5},
    {0x3200,3}, {0x3214,5}, {0x3300,3}, {0x3314,5}, {0x3400,3}, {0x3414,5},
    {0x3600,5}, {0x3618,3}, {0x3640,1}, {0x3648,1}, {0x3650,1}, {0x3658,1},
    {0x3660,1}, {0x3668,1}, {0x3670,1}, {0x3678,1}, {0x3680,4}, {0x3700,5},
    {0x3718,3}, {0x3740,1}, {0x3748,1}, {0x3750,1}, {0x3758,1}, {0x3760,1},
    {0x3768,1}, {0x3770,1}, {0x3778,1}, {0x3780,4}, {0x3800,5}, {0x3818,3},
    {0x3840,1}, {0x3848,1}, {0x3850,1}, {0x3858,1}, {0x3860,1}, {0x3868,1},
    {0x3870,1}, {0x3878,1}, {0x3880,4}, {0x3900,5}, {0x3918,3}, {0x3940,1},
    {0x3948,1}, {0x3950,1}, {0x3958,1}, {0x3960,1}, {0x3968,1}, {0x3970,1},
    {0x3978,1}, {0x3980,4}, {0x3a00,5}, {0x3a18,3}, {0x3a40,1}, {0x3a48,1},
    {0x3a50,1}, {0x3a58,1}, {0x3a60,1}, {0x3a68,1}, {0x3a70,1}, {0x3a78,1},
    {0x3a80,4}, {0x3b00,5}, {0x3b18,3}, {0x3b40,1}, {0x3b48,1}, {0x3b50,1},
    {0x3b58,1}, {0x3b60,1}, {0x3b68,1}, {0x3b70,1}, {0x3b78,1}, {0x3b80,4},
    {0x3c00,5}, {0x3c18,3}, {0x3c40,1}, {0x3c48,1}, {0x3c50,1}, {0x3c58,1},
    {0x3c60,1}, {0x3c68,1}, {0x3c70,1}, {0x3c78,1}, {0x3c80,4}, {0x7800,8},
    {0x7840,6}, {0x7880,6}, {0x78a0,1}, {0x78a8,5}, {0x78c0,3}, {0x7900,1},
    {0x7908,1}, {0x7910,1}, {0x7918,1}, {0x7920,1}, {0x7928,1}, {0x7930,1},
    {0x7938,1}, {0x7940,1}, {0x7948,1}, {0x7950,1}, {0x7958,1}, {0x7960,1},
    {0x7968,1}, {0x7970,1}, {0x7978,1}, {0x7980,1}, {0x7988,1}, {0x7990,1},
    {0x7998,1}, {0x79a0,1}, {0x79a8,1}, {0x79b0,1}, {0x79b8,1}, {0x7a00,1},
    {0x7a08,1}, {0x7a10,1}, {0x7a18,1}, {0x7a20,1}, {0x7a28,1}, {0x7a30,1},
    {0x7a38,1}, {0x7a40,1}, {0x7a48,1}, {0x7a50,1}, {0x7a58,1}, {0x7a60,1},
    {0x7a68,1}, {0x7a70,1}, {0x7a78,1}, {0x7a80,1}, {0x7a88,1}, {0x7a90,1},
    {0x7a98,1}, {0x7aa0,1}, {0x7aa8,1}, {0x7ab0,1}, {0x7ab8,1}, {0x7c00,7}
};

void kern_rcm_b2b_read(unsigned unit, uint32_t w[RCM_B2B_WORDS])
{
    const uintptr_t b = 0x16200000UL + ((uintptr_t)(unit & 1U) << 15);
    unsigned n = 0;
    for (unsigned k = 0; k < sizeof(b2b_run)/sizeof(b2b_run[0]); ++k)
        for (unsigned j = 0; j < b2b_run[k][1] && n < RCM_B2B_WORDS; ++j)
            w[n++] = lantern_mmio_read32(b + b2b_run[k][0] + j*4U);
    while (n < RCM_B2B_WORDS) w[n++] = 0;
}

size_t kern_rcm_b2b_format(char *out, size_t cap, const char *tag, const uint32_t w[RCM_B2B_WORDS])
{
    size_t n = 0;
    unsigned i = 0;
    for (unsigned k = 0; k < sizeof(b2b_run)/sizeof(b2b_run[0]) && i < RCM_B2B_WORDS; ++k)
        for (unsigned j = 0; j < b2b_run[k][1] && i < RCM_B2B_WORDS; ) {
            int len = snprintf(out+n, n < cap ? cap-n : 0, "%s %04x", tag, b2b_run[k][0] + j*4U);
            if (len < 0 || n+(size_t)len >= cap) return 0;
            n += (size_t)len;
            for (unsigned c = 0; c < 8U && j < b2b_run[k][1] && i < RCM_B2B_WORDS; ++c, ++j, ++i) {
                len = snprintf(out+n, cap-n, " %08x", w[i]);
                if (len < 0 || n+(size_t)len >= cap) return 0;
                n += (size_t)len;
            }
            if (n+2 >= cap) return 0;
            out[n++] = '\n';
            out[n] = 0;
        }
    return n;
}

void kern_rcm_k9_read(unsigned unit, uint32_t w[RCM_K9_WORDS])
{
    const uintptr_t b = 0x16240000UL + ((uintptr_t)(unit & 1U) << 13);
    for (unsigned i = 0; i < 4U; ++i) w[i] = lantern_mmio_read32(b + 0x800U + i*4U);
    for (unsigned i = 0; i < 132U; ++i) w[4U+i] = lantern_mmio_read32(b + 0x9F0U + i*4U);
}

size_t kern_rcm_k9_format(char *out, size_t cap, const char *tag, const uint32_t w[RCM_K9_WORDS])
{
    size_t n = 0;
    for (unsigned i = 0; i < RCM_K9_WORDS; ) {
        unsigned off = i < 4U ? 0x800U : 0x9F0U + (i-4U)*4U;
        unsigned cnt = i < 4U ? 4U : (RCM_K9_WORDS - i < 8U ? RCM_K9_WORDS - i : 8U);
        int len = snprintf(out+n, n < cap ? cap-n : 0, "%s %03x", tag, off);
        if (len < 0 || n+(size_t)len >= cap) return 0;
        n += (size_t)len;
        for (unsigned j = 0; j < cnt; ++j) {
            len = snprintf(out+n, cap-n, " %08x", w[i+j]);
            if (len < 0 || n+(size_t)len >= cap) return 0;
            n += (size_t)len;
        }
        if (n+2 >= cap) return 0;
        out[n++] = '\n';
        out[n] = 0;
        i += cnt;
    }
    return n;
}

bool kern_rcm_trace_active(void) { return rcm.armed; }
bool kern_rcm_trace_sampling(void) { return rcm.armed && !rcm.frozen; }

uint32_t kern_rcm_trace_delay_ms(void)
{
    if (!kern_rcm_trace_sampling()) return 25U;
    return rcm.fast ? 1U : 5U;
}

void kern_rcm_trace_tick(void)
{
    if (!kern_rcm_trace_sampling()) return;
    uint32_t now = kern_time_ms();
    bool hidden = !kern_os_is_visible();
    if (rcm.started && (!hidden || now-rcm.hide_ms >= WINDOW_MS)) {
        rcm.frozen = true;
        return;
    }
    if (hidden && !rcm.started) {
        rcm.started = true;
        rcm.hide_ms = now;
    } else if (rcm.polls) {
        if (!hidden || now == rcm.last) return;
        if (now-rcm.last > rcm.max_gap) rcm.max_gap = now-rcm.last;
    }
    rcm.last = now;
    rcm_sample_t common = {0};
    common.hidden = hidden;
    common.shutter = kern_input_camera_shutter_count();
    if (hidden && common.shutter != rcm.last_shutter) {
        rcm.fast = true;
        rcm.fast_start = now;
    }
    if (rcm.fast && now-rcm.fast_start >= 1200U) rcm.fast = false;
    rcm.last_shutter = common.shutter;
    /* The same read-only configuration words read at 0x11dab2334..2364.
     * No status/acknowledge or clock-control accesses. */
    common.route = lantern_mmio_read32(STAT+0x58);
    common.sen0 = lantern_mmio_read32(STAT+0x20);
    common.sen1 = lantern_mmio_read32(STAT+0x24);
    common.sro0 = lantern_mmio_read32(STAT+0x30);
    common.sro1 = lantern_mmio_read32(STAT+0x38);
    common.b2b0 = lantern_mmio_read32(STAT+0x40);
    common.b2b1 = lantern_mmio_read32(STAT+0x48);
    /* STATTOP enable bit set at 11d6f219c and cleared at 11d795a74. */
    common.irq_enabled = (lantern_mmio_read32(STAT+0x68) >> 15) & 1U;
    common.owner = completion_owner();
    if (hidden && common.irq_enabled && !rcm.prev[0].irq_enabled) {
        rcm.fast = true;
        rcm.fast_start = now;
    }
    ++rcm.polls;
    for (unsigned i = 0; i < SLOT_COUNT; ++i) {
        rcm_sample_t s = common;
        if (!sample_slot(slots[i], &s)) { ++rcm.missed; continue; }
        if (i == 6) sample_input(&s, now-rcm.arm_ms);
        /* Record common events once on slot 0. Keep all eight baselines
         * and every per-slot change, including results after IRQ teardown. */
        size_t off = i ? offsetof(rcm_sample_t, pointers) : 0;
        if (rcm.polls > 1U && !memcmp((const char *)&s+off, (const char *)&rcm.prev[i]+off,
                                     sizeof(s)-off)) continue;
        rcm.prev[i] = s;
        rcm.entries[rcm.count].ms = now-rcm.arm_ms;
        rcm.entries[rcm.count].slot = i;
        rcm.entries[rcm.count++].s = s;
        if (rcm.count == MAX_CHANGES) { rcm.frozen = true; break; }
    }
}

static char trace_buf[98304] __attribute__((aligned(64)));
static size_t emit(size_t pos, const char *fmt, ...)
{
    if (pos >= sizeof(trace_buf)) return sizeof(trace_buf);
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(trace_buf+pos, sizeof(trace_buf)-pos, fmt, ap);
    va_end(ap);
    if (len <= 0 || (size_t)len >= sizeof(trace_buf)-pos) return sizeof(trace_buf);
    return pos+(size_t)len;
}

/* DATA/RCMREGS.TXT: the replay chain as configured during each stripe.
 * Buffer banks are written relative to the stripe's first running reader. */
static int save_regs(void)
{
    size_t n = emit(0, "SCHEMA=rcmregs-v2\nFW_ID=%s\n", LANTERN_FW_ID_STR);
    for (unsigned i=0; i<2; ++i) {
        const regs_t *r = &rcm.input[i].regs;
        if (!r->pass) continue;
        uint64_t origin = 0;
        for (unsigned j=0; j<r->prchs && !origin; ++j)
            if ((r->prch[j].word[0] & 3U) == 3U) origin = r->prch[j].bank[0];
        n = emit(n, "STRIPE=%u pass=%u prch=%u m2p=%u\nTOP=%u", i, r->pass, r->prchs, r->m2ps, i);
        for (unsigned k=0; k<sizeof(top_word); ++k) n = emit(n, " %02x:%08x", top_word[k], r->top[k]);
        n = emit(n, "\n");
        for (unsigned j=0; j<r->prchs; ++j) {
            const prch_snap_t *c = &r->prch[j];
            n = emit(n, "PRCH=%u %08x", i, c->base);
            for (unsigned k=0; k<sizeof(prch_word); ++k) n = emit(n, " %02x:%08x", prch_word[k], c->word[k]);
            for (unsigned k=0; k<8; ++k) {
                int64_t rel = c->bank[k] && origin && c->bank[k]+0x40000000ULL >= origin &&
                              origin+0x40000000ULL >= c->bank[k] ? (int64_t)(c->bank[k]-origin) : 0;
                n = emit(n, " %s%u:%s%lld", k<4 ? "a" : "b", k&3U, c->bank[k] && !rel && c->bank[k]!=origin ? "far" : "",
                         (long long)rel);
            }
            n = emit(n, "\n");
        }
        /* SRO1 in runs. The second stripe lists changed words only. */
        const regs_t *r0 = &rcm.input[0].regs;
        bool diff = i && r0->sro_pass;
        if (r->sro_pass) {
            n = emit(n, "B2B1=%u", i);
            for (unsigned k=0; k<sizeof(b2b_word); ++k)
                n = emit(n, " %02x:%08x", b2b_word[k], r->b2b[k]);
            n = emit(n, "\nDOWN1=%u k5u1 a40:%08x a44:%08x 804:%08x k9u1 80c:%08x", i,
                     r->down[0], r->down[1], r->down[2], r->down[3]);
            {
                char tag[8];
                snprintf(tag, sizeof(tag), "K9U1=%u", i);
                n = emit(n, "\n");
                if (n < sizeof(trace_buf)) {
                    size_t k = kern_rcm_k9_format(trace_buf + n, sizeof(trace_buf) - n, tag, r->k9);
                    if (k) n += k;
                }
                snprintf(tag, sizeof(tag), "B2BR=%u", i);
                if (n < sizeof(trace_buf)) {
                    size_t k = kern_rcm_b2b_format(trace_buf + n, sizeof(trace_buf) - n, tag, r->b2ball);
                    if (k) n += k - 1;   /* the next line brings its own newline */
                }
            }
            n = emit(n, "\nRCMR1=%u", i);
            for (unsigned k=0; k<68U; ++k) n = emit(n, " %08x", r->rcm[k]);
            n = emit(n, "\nWNR1=%u cfg_b7a=%x", i, r->wnr_cfg);
            for (unsigned k=0; k<sizeof(wnr_word); ++k)
                n = emit(n, " %02x:%08x", wnr_word[k], r->wnr[k]);
            n = emit(n, "\nFLR1=%u", i);
            for (unsigned k=0; k<sizeof(flr_word); ++k)
                n = emit(n, " %02x:%08x", flr_word[k], r->flr[k]);
            n = emit(n, "\nAKICK=%u", i);
            for (unsigned k=0; k<sizeof(ak_word)/sizeof(ak_word[0]); ++k)
                n = emit(n, " %03x:%08x", ak_word[k], r->ak[k]);
            n = emit(n, "\n");
            n = emit(n, "SRO=%u pass=%u base=%08x%s\n", i, r->sro_pass, SRO1_BASE, diff ? " changed" : "");
            unsigned w = 0;
            for (unsigned k=0; k<sizeof(sro_run)/sizeof(sro_run[0]); ++k) {
                bool open = false;
                for (unsigned j=0; j<sro_run[k][1] && w<SRO_WORDS; ++j, ++w) {
                    if (diff && r->sro[w] == r0->sro[w]) continue;
                    if (diff) n = emit(n, "SROW=%u %04x:%08x\n", i, sro_run[k][0]+j*4U, r->sro[w]);
                    else {
                        if (!open) n = emit(n, "SROR=%u %04x", i, sro_run[k][0]);
                        open = true;
                        n = emit(n, " %08x", r->sro[w]);
                    }
                }
                if (open) n = emit(n, "\n");
            }
        }
        for (unsigned j=0; j<r->m2ps; ++j) {
            const m2p_snap_t *m = &r->m2p[j];
            n = emit(n, "M2P=%u %08x", i, m->base);
            for (unsigned k=0; k<sizeof(m2p_word); ++k) n = emit(n, " %02x:%08x", m2p_word[k], m->word[k]);
            n = emit(n, "\n");
        }
    }
    char line[1024];
    for (unsigned i = 0; i < 2; ++i) {
        if (!rcm.refs_ok[i]) continue;
        n = emit(n, "ISP_REFS=%s", i ? "replay" : "armed");
        for (unsigned k = 0; k < RCM_ISP_REF_COUNT; ++k) n = emit(n, " %u", rcm.refs[i][k]);
        n = emit(n, "\n");
    }
    if (rcm.res_idle_ok && kern_rcm_res_format(line, sizeof(line), "armed", rcm.res_idle)) n = emit(n, "%s", line);
    if (rcm.res_run_ok && kern_rcm_res_format(line, sizeof(line), "replay", rcm.res_run))
        n = emit(n, "RES_PASS=%u\n%s", rcm.res_run_pass, line);
    if (n >= sizeof(trace_buf)) return -28;
    memset(trace_buf+n, '\n', sizeof(trace_buf)-n);
    return kern_broker_file_write("\\DATA\\RCMREGS.TXT", trace_buf, sizeof(trace_buf), NULL, 0);
}

int kern_rcm_trace_toggle(char *detail, size_t cap)
{
    if (!kern_os_is_visible()) return -16;
    if (!rcm.armed) {
        if (kern_sensor_trace_active() || kern_movie_active() || kern_memsurvey_active()) {
            snprintf(detail, cap, "Stop sensor trace, survey or SSD movie first");
            return -16;
        }
        if (!anchors()) {
            snprintf(detail, cap, "RCM trace unavailable on this firmware");
            return -22;
        }
        memset(&rcm, 0, sizeof(rcm));
        rcm.armed = true;
        rcm.arm_ms = kern_time_ms();
        rcm.refs_ok[0] = kern_rcm_isp_refs(rcm.refs[0]);
        rcm.res_idle_ok = kern_rcm_res_survey(rcm.res_idle);
        kern_rcm_trace_tick();
        snprintf(detail, cap, "Hold AF-ON. Take 1 RAW still in 15s. Return and save");
        return 0;
    }
    rcm.frozen = true;
    char path[64];
    size_t n = emit(0,
        "SCHEMA=rcmtrace-v5\nFW_ID=%s\nPOLLS=%u\nCHANGES=%u\nUNSTABLE=%u\nFULL=%u\nMAX_GAP_MS=%u\n",
        LANTERN_FW_ID_STR, rcm.polls, rcm.count, rcm.missed, rcm.count==MAX_CHANGES, rcm.max_gap);
    for (unsigned i=0; i<2; ++i) {
        const input_t *p = &rcm.input[i];
        n = emit(n,
            "INPUT=%u ms=%u polls=%u tile=%ux%u x=%u depth=%u channels=%u overflow=%u\n",
            i, p->ms, p->observations, p->width, p->height, p->x, p->depth, p->readers, p->dropped);
        n = emit(n,
            "PLAN=%u id=%u kind=%u unit=%u mode=%u tiles=%u cursor=%u issues=%02x\n",
            i, p->plan_id, p->kind, p->unit, p->mode, p->flags & 255U, p->flags >> 8, p->issue);
        for (unsigned j=0; j<p->nodes; ++j) {
            const node_t *a = &p->graph[j];
            n = emit(n, "NODE=%u %u %u %u %u %u %u %u %08x %08x %08x %08x %ux%u %ux%u %u\n",
                     i, a->id, a->kind, a->unit, a->mode, a->feed, a->prev, a->origin>>16,
                     a->links54, a->links58, a->links5c, a->links60, a->size&65535U, a->size>>16,
                     a->tile&65535U, a->tile>>16, a->origin&65535U);
        }
        for (unsigned j=0; j<p->readers; ++j) {
            const reader_t *r = &p->channel[j], *a = &rcm.input[0].channel[j];
            int delta = 0;
            if (i && r->bank0 && a->base == r->base && a->bank0 &&
                r->bank0+0x10000000ULL >= a->bank0 && a->bank0+0x10000000ULL >= r->bank0)
                delta = (int)(r->bank0-a->bank0);
            n = emit(n, "CHANNEL=%u %08x %u %08x %08x %u %u %d %02x %u\n",
                     i, r->base, r->trg, r->ctl, r->stride, r->height, r->width, delta,
                     r->history, r->valid);
        }
    }
    n = emit(n,
        "ms slot hidden shutter sel ctl2 sen0 sen1 sro0 sro1 b2b0 b2b1 enable src depth_code compress "
        "stripe done start0 width0 start1 width1 count bits0 bits1 delta_bytes irq_enable owner pointers\n");
    bool saw_size = false;
    uint32_t initial[SLOT_COUNT] = {0};
    for (unsigned i=0; i<rcm.count; ++i) {
        const rcm_sample_t *s = &rcm.entries[i].s;
        n = emit(n,
            "%u %u %u %u %u %08x %08x %08x %08x %08x %08x %08x %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n",
            rcm.entries[i].ms, rcm.entries[i].slot, s->hidden, s->shutter, (s->route>>28)&1U, s->route,
            s->sen0, s->sen1, s->sro0, s->sro1, s->b2b0, s->b2b1, s->enabled, s->source, s->depth,
            s->compress, s->stripe, s->done, s->start[0], s->width[0], s->start[1], s->width[1], s->count,
            s->bits[0], s->bits[1], s->distance, s->irq_enabled, s->owner, s->pointers);
        if (!s->hidden) initial[rcm.entries[i].slot] = s->bits[0];
        else if (s->count == 2 && s->bits[0] && s->bits[1] && s->bits[0] != initial[rcm.entries[i].slot]
                 && s->distance == ((s->bits[0]+255ULL)/256U)*32U) {
            saw_size = true;
            if (rcm.entries[i].slot == 6) rcm.matched_pair = true;
        }
    }
    if (n >= sizeof(trace_buf)) {
        snprintf(detail, cap, "RCM trace overflow");
        return -28;
    }
    memset(trace_buf+n, '\n', sizeof(trace_buf)-n);
    int rc = kern_broker_file_write("\\DATA\\RCMTRACE.TXT",trace_buf,sizeof(trace_buf),path,sizeof(path));
    if (!rc && (rcm.input[0].regs.pass || rcm.input[1].regs.pass)) rc = save_regs();
    if (rc) snprintf(detail, cap, "RCM save error %d. SET to retry", rc);
    else {
        rcm.armed = false;
        uint32_t route[3];
        snprintf(detail, cap, "RCM trace saved. %s", kern_rcm_b2b_route(route) ?
                 "B2B1 route ready" : saw_size ? "New pair seen" : "No new pair seen");
    }
    return rc;
}
