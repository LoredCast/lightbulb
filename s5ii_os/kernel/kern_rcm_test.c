/* FW 3.7 RAW encoder and diagnostics. The memory test feeds a known 12-bit
 * tile through B2B1 readers 0/1 and checks the compressed stream bit for
 * bit. Replay tests the SRO1 input separately with the same tile.
 * The separate live test captures calibration windows and a short cadence
 * trace from the live B2B0 feed. The 6K recorder shares the replay setup and teardown. */
#include "lantern_internal.h"
#include "lantern_mem.h"
#include "lb_sensor.h"
#include "s5rv_rcm_profiles.h"
#include "lb_ssd.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef LANTERN_HOST_TEST
static void lantern_dc_civac_range(uintptr_t a, size_t n) { (void)a; (void)n; }
static void lantern_dc_ivac_range(uintptr_t a, size_t n) { (void)a; (void)n; }
static void lantern_dc_cvac_range(uintptr_t a, size_t n) { (void)a; (void)n; }
#define DSB() do { } while (0)
#else
#define DSB() __asm__ volatile("dsb sy" ::: "memory")
#endif

/* Resource services the plan uses around an SRO job (FW 3.7): enable at
 * 11d4182a0 (inside the job setup 11d417ab0, before the reader drivers),
 * release at 11d41aa58 (11d41a910), state query at 11d41d158. The id of
 * SRO unit n is the word at 1178ab6e8 + 4n. Return 0 on success. */
#ifdef LB_TARGET_S5IIX
#define FW_RES_ENABLE  0x11CA37B2CUL
#define FW_RES_RELEASE 0x11CA372F4UL
#define FW_RES_QUERY   0x11CA37254UL
#define FW_B2B_IDS     0x1178B1330UL
#define FW_SRO_IDS     0x1178B14E8UL
#define ISP_POWER_ON   0x11D846780UL
#define ISP_POWER_OFF  0x11D848940UL
#define ISP_REFS       0x117CDC280UL
#else
#define FW_RES_ENABLE  0x11CA3657CUL
#define FW_RES_RELEASE 0x11CA364CCUL
#define FW_RES_QUERY   0x11CA3641CUL
#define FW_B2B_IDS     0x1178AB530UL
#define FW_SRO_IDS     0x1178AB6E8UL
#define ISP_POWER_ON   0x11D83AD60UL
#define ISP_POWER_OFF  0x11D83CF20UL
#define ISP_REFS       0x117CD6480UL
#endif
#define SRO1_REF       (ISP_REFS + 2U*4U)
#define B2B1_REF       (ISP_REFS + 5U*4U)
#define PD8_REF        (ISP_REFS + 6U*4U)
/* The still replay plan is four unit-1 nodes: kind 3 (SRO1, 0x4), kind 4
 * (B2B1, 0x60), kind 5 (0x100, 11d83ac6c) and kind 9 (0x800, 11d83acbc).
 * PS529388 shows exactly refs 2, 5, 6, 8 and 11 rising for the replay. */
#define K5U1_REF       (ISP_REFS + 8U*4U)
#define K9U1_REF       (ISP_REFS + 11U*4U)
#define REPLAY_MASK    0x964U
#define K5U1           0x16221000UL   /* kind 5 clock driver 11da655a0 */
#define K9U1           0x16242000UL   /* kind 9 clock driver 11da8fa40 */
#define B2B_CLOCK      0x0D1520E0UL
#define B2B1           0x16208000UL
#define WNR1           0x172A3000UL
#define FLR1           0x172A3400UL
#define SRO_CLOCK      0x0D1520B0UL
typedef int (*res_fn_t)(uint32_t id);
typedef int (*query_fn_t)(uint32_t id, void *out);
#ifdef LANTERN_HOST_TEST
unsigned g_host_rcm_res_on, g_host_rcm_res_off, g_host_rcm_fail_acquire;
unsigned g_host_rcm_no_wake, g_host_rcm_power_on, g_host_rcm_power_off;
static bool host_sro, host_b2b;
static int res_enable(uint32_t id)
{
    if (g_host_rcm_fail_acquire == 1) return -1;
    if (id == 0x010000C4U) {
        if (g_host_rcm_fail_acquire == 2 || host_b2b) return -1;
        host_b2b = true;
    } else if (id == 0x010000C0U && !host_sro) host_sro = true;
    else return -1;
    ++g_host_rcm_res_on;
    return 0;
}
static int res_release(uint32_t id)
{
    if (id == 0x010000C4U && host_b2b) host_b2b = false;
    else if (id == 0x010000C0U && host_sro && !host_b2b) host_sro = false;
    else return -1;
    ++g_host_rcm_res_off;
    return 0;
}
static int res_query(uint32_t id, uint32_t *out)
{
    out[3] = ((id == 0x010000C0U && host_sro) || (id == 0x010000C4U && host_b2b)) ? 15 : 16;
    return 0;
}
static void replay_power(bool on)
{
    if (on) ++g_host_rcm_power_on;
    else ++g_host_rcm_power_off;
    lantern_mmio_write32(SRO1_REF, on);
    lantern_mmio_write32(B2B1_REF, on);
    lantern_mmio_write32(PD8_REF, on);
    lantern_mmio_write32(K5U1_REF, on);
    lantern_mmio_write32(K9U1_REF, on);
}
#else
static int res_enable(uint32_t id) { return ((res_fn_t)FW_RES_ENABLE)(id); }
static int res_release(uint32_t id) { return ((res_fn_t)FW_RES_RELEASE)(id); }
static int res_query(uint32_t id, uint32_t *out) { return ((query_fn_t)FW_RES_QUERY)(id, out); }
static void replay_power(bool on)
{
    typedef void (*isp_power_fn)(uint32_t mask);
    ((isp_power_fn)(on ? ISP_POWER_ON : ISP_POWER_OFF))(REPLAY_MASK);
}
#endif

#define STAT      0x16020000UL
#define SRO1      0x16108000UL
#define AKICK     (SRO1 + 0x7800UL)
#define AK_TRG    (AKICK + 4UL)
#define B2B1_M2P  (B2B1 + 0x2F00UL)
#define B2B1_PRCH (B2B1 + 0x3600UL)
#define SRO1_PRCH 0x1610C800UL
#define SRO1_M2P  0x1610C000UL
#define RCM       0x17284400UL

#define TW 512U                  /* test tile, multiple of 16 */
#define TH 64U                   /* even; the RW2 contains four more zero rows */
#define SRC_BYTES (TW * TH * 2U)
#define DST_BYTES 0x20000U       /* >= 512 x 68 x 26 bits (Still14 bound) */
#define GUARD     0x1000U
#define HDR_BYTES 0x2000U
#define BLOCK     (HDR_BYTES + SRC_BYTES + 2U * (DST_BYTES + GUARD))
/* The still reader spans more columns than the first stripe. Feed a
 * complete window, including the zero tail, plus spare columns and lines.
 * This private DMA buffer follows the unchanged on-disk diagnostic. */
#define FEED_W (TW + 32U)
#define FEED_H (TH + 8U)
/* One pair per 4 KiB page. Neither reader has to split a row across
 * the AXI page boundary, even with the extra columns in the input. */
#define PAIR_BYTES 4096U
#define ROW_BYTES (PAIR_BYTES / 2U)
#define FEED_BYTES (ROW_BYTES * FEED_H)
_Static_assert(BLOCK % PAIR_BYTES == 0 && FEED_W * 2U <= ROW_BYTES, "reader boundaries");
#define ALLOC_BYTES (BLOCK + FEED_BYTES)
_Static_assert((FEED_W * 2U) % 64U == 0 && FEED_H % 2U == 0, "aligned row pairs");
_Static_assert(FEED_W * FEED_H * 26U <= DST_BYTES * 8U, "full feed fits Still14 slot");
#define FILL      0xA5A5A5A5U
#define POLL_MS   250U

#define RCM_DUMP_WORDS 68U
#define MAX_RUNS 2U
typedef struct { uint16_t word; uint8_t len; } code_t;
/* Stock table from the FW 3.7 parameter block at 1e8a6e88 (RW2 0x40). */
static const code_t k_still[17] = {
    {62,6},{126,7},{61,6},{28,5},{12,4},{4,3},{2,3},{0,2},{3,3},{5,3},
    {13,4},{29,5},{60,6},{254,8},{255,8},{4094,12},{4095,12}};
/* Bounded12 from studio/src/core/rcm_v8.h (low/base ISO). */
static const code_t k_bounded[17] = {
    {0,2},{1,2},{2,2},{12,4},{58,6},{59,6},{60,6},{124,7},{125,7},{126,7},
    {61,6},{28,5},{13,4},{1016,10},{1017,10},{1018,10},{1019,10}};
/* Bounded12High from studio/src/core/rcm_v8.h (mid/high ISO, still <=16b worst case). */
static const code_t k_bounded_hi[17] = {
    {28,5},{10,4},{11,4},{0,3},{1,3},{2,3},{3,3},{4,3},{12,4},{29,5},
    {62,6},{30,5},{13,4},{252,8},{253,8},{254,8},{255,8}};
static const code_t k_sparse[17] = {S5RV_RCM_SPARSE_CODES};
static const code_t k_gm9[17] = {S5RV_RCM_GM9_CODES};
static const code_t k_gm_tight[17] = {S5RV_RCM_GMTIGHT_CODES};

typedef struct {
    const char *name;
    const code_t *table;
    const s5rv_gm_curve_t *gm;
    uint8_t gm_mode; /* 0: in_sft=0 x<<4|y<<16, 1: in_sft=0 y|(x<<4)<<16, 2: in_sft=4 x|y<<16, 3: in_sft=4 y|x<<16 */
    uint32_t in_sft, offset, huff_clip;
    uint32_t scope_w, scope_x;
    /* results */
    uint32_t pre_e4, e4, status, bits, axi_dc, axi_e0, us, polls;
    uint32_t prch_trg[2], prch_flg[2], m2p_trg[2], changed, guard_bad, done, early[3];
    /* status / bit count / raw status whenever one of them changes */
    uint32_t tl_n, tl_us[8], tl_st[8], tl_bits[8], tl_e4[8];
    uint32_t slot, exact, reference_bits;
    uint32_t pre_trigger, tl_reader[8], tl_kick[8];
    uint32_t ak_start, ak_end, ak_stop, ak_lines, ak_link, ak_queue;
    uint32_t release_us, release_trg;
    uint32_t pg_before, pg_armed, pg_kick, pg_end, pg_stop;
    bool kick_sent;
    uint32_t sro_monitor[3], bus[2], bank[2], reader_error;
    uint32_t bmon_before[3], bmon_after[3], stat_before[2], stat_after[2];
    uint32_t vhd_before[3], vhd_after[3];

    uint32_t regs[RCM_DUMP_WORDS];   /* RCM +0x00..+0x10C at the end of the poll */
} run_t;

/* Undo log shared by the two memory routes. */
typedef struct { uintptr_t addr; uint32_t val, want, back; } saved_t;
enum { SAVE_COUNT = 224 };
static saved_t g_saved[SAVE_COUNT];
static unsigned g_nsaved, g_nlog;
static saved_t g_log[SAVE_COUNT];          /* first run: original, written, read back */
static char g_txt[65536];

static bool remember(uintptr_t a, uint32_t v)
{
    for (unsigned i = 0; i < g_nsaved; ++i)
        if (g_saved[i].addr == a) { g_saved[i].want = v; return true; }
    if (g_nsaved >= SAVE_COUNT) return false;
    g_saved[g_nsaved].addr = a;
    g_saved[g_nsaved].want = v;
    g_saved[g_nsaved++].val = lantern_mmio_read32(a);
    return true;
}

static void put(uintptr_t a, uint32_t v)
{
    if (remember(a, v)) lantern_mmio_write32(a, v);
}

/* PRCH's address setter at 11daa5214 uses STR X1. Keep the two words
 * adjacent in the undo log and restore them with the same width. RCM's
 * own write address is unaligned and explicitly uses two STR W stores. */
static void reader_address(uintptr_t reg, uint64_t pa)
{
#ifdef LANTERN_HOST_TEST
    lantern_mmio_write32(reg, (uint32_t)pa);
    lantern_mmio_write32(reg + 4, (uint32_t)(pa >> 32));
#else
    *(volatile uint64_t *)reg = pa;
#endif
}

static void restore_all(void)
{
    while (g_nsaved) {
        --g_nsaved;
        saved_t *hi = &g_saved[g_nsaved];
        uintptr_t ro = hi->addr - (hi->addr >= B2B1_PRCH ? B2B1_PRCH : SRO1_PRCH);   /* PRSAA/PRSAB high words of readers 0, 1 */
        if (g_nsaved && hi->addr >= SRO1_PRCH && (ro & 0xffUL) >= 0x44 && (ro & 0xffUL) <= 0x7c &&
            ((ro & 0xffUL) & 7UL) == 4 && (ro >> 8) < 2 &&
            g_saved[g_nsaved-1].addr == hi->addr-4) {
            saved_t *lo = &g_saved[--g_nsaved];
            reader_address(lo->addr, ((uint64_t)hi->val << 32) | lo->val);
        } else lantern_mmio_write32(hi->addr, hi->val);
    }
}

static uint32_t g_sro_end[RCM_SRO_WORDS];
static bool g_pg0_on;     /* PGAIN0 started by this test */
/* B2B1 offset stages the stock replay runs (dump_B2B_PZSFT*: +0 PZSFTTRG,
 * +4 PZOFST): PZSFTA1, PZSFTA2R, PZSFTD. Started here with offset 0. */
static const uint16_t g_pz_off[3] = {0x300, 0x1200, 0x1C00};
static bool g_pz_on[3];
static uint32_t g_k9[3][RCM_K9_WORDS];  /* unit 1 at open, unit 1 and unit 0 at the end */
static bool g_k9_taken[3];
static uint32_t g_b2b_end[RCM_B2B_WORDS];   /* B2B1 at the end of the poll */
static bool g_sro_taken;
static char g_sro_txt[12288];
#ifndef LANTERN_HOST_TEST
/* Live SRO0 and B2B0, read by the live probe (camera only). */
static uint32_t g_sro0_live[RCM_SRO_WORDS];
static bool g_sro0_taken;
static uint32_t g_b2b0_live[RCM_B2B_WORDS];
static bool g_b2b0_taken;
#endif

static size_t tprintf(size_t n, const char *fmt, ...)
{
    if (n >= sizeof(g_txt)) return n;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(g_txt + n, sizeof(g_txt) - n, fmt, ap);
    va_end(ap);
    if (k < 0) return n;
    return (size_t)k >= sizeof(g_txt) - n ? sizeof(g_txt) : n + (size_t)k;
}

/* FW 3.7 instructions and the parameter block the sequence was taken from. */
/* The id tables at 1178ab400.. name 0x01000002..7e and 0x010000bb..147. */
static bool res_known(unsigned i) { return (i >= 0x02U && i <= 0x7EU) || (i >= 0xBBU && i < RCM_RES_COUNT); }

bool kern_rcm_res_survey(uint8_t st[RCM_RES_COUNT])
{
#ifdef LB_TARGET_S5IIX
    if (lantern_mmio_read32(0x11D427B78UL) != 0x97D83DB7U ||          /* bl query */
        lantern_mmio_read32(FW_SRO_IDS + 4U) != 0x010000C0U ||
        lantern_mmio_read32(0x1178B1200UL) != 0x01000033U) return false;
#else
    if (lantern_mmio_read32(0x11D41D158UL) != 0x97D864B1U ||          /* bl query */
        lantern_mmio_read32(FW_SRO_IDS + 4U) != 0x010000C0U ||
        lantern_mmio_read32(0x1178AB400UL) != 0x01000033U) return false;
#endif
    for (unsigned i = 0; i < RCM_RES_COUNT; ++i) {
        uint32_t q[16] = {0};
        st[i] = !res_known(i) ? 0xEE : res_query(0x01000000U + i, q) ? 0xFF : q[3] > 0xFDU ? 0xFD : (uint8_t)q[3];
    }
    return true;
}

/* One line: the tag, then each known id's state in hex, two ranges. */
size_t kern_rcm_res_format(char *out, size_t cap, const char *tag, const uint8_t st[RCM_RES_COUNT])
{
    size_t n = 0;
    int k = snprintf(out, cap, "RES=%s", tag);
    if (k < 0 || (size_t)k >= cap) return 0;
    n = (size_t)k;
    for (unsigned i = 0; i < RCM_RES_COUNT; ++i) {
        if (!res_known(i)) continue;
        if (i == 0x02U || i == 0xBBU) {
            if (n + 5 >= cap) return 0;
            n += (size_t)snprintf(out + n, cap - n, " %03x:", i);
        }
        if (n + 3 >= cap) return 0;
        n += (size_t)snprintf(out + n, cap - n, "%02x", st[i]);
    }
    if (n + 2 >= cap) return 0;
    out[n++] = '\n';
    out[n] = 0;
    return n;
}

static bool isp_table_known(void)
{
#ifdef LB_TARGET_S5IIX
    return lantern_mmio_read32(0x11D848788UL) == (uint32_t)ISP_REFS &&
           lantern_mmio_read32(0x11D84878CUL) == 1 &&
           lantern_mmio_read32(0x11D84A8E0UL) == (uint32_t)ISP_REFS &&
           lantern_mmio_read32(0x11D84A8E4UL) == 1;
#else
    return lantern_mmio_read32(0x11D83CD68UL) == (uint32_t)ISP_REFS &&
           lantern_mmio_read32(0x11D83CD6CUL) == 1 &&
           lantern_mmio_read32(0x11D83EEC0UL) == (uint32_t)ISP_REFS &&
           lantern_mmio_read32(0x11D83EEC4UL) == 1;
#endif
}

bool kern_rcm_isp_refs(uint32_t refs[RCM_ISP_REF_COUNT])
{
    if (!isp_table_known()) return false;
    for (unsigned i = 0; i < RCM_ISP_REF_COUNT; ++i)
        refs[i] = lantern_mmio_read32(ISP_REFS + i*4U);
    return true;
}

/* FW 3.7 ce_imgpipe_sro_set_start, AKICK start/stop and Ctrl_Variable.
 * The init at 11d4c3b7c copies 0x1e0 bytes from 11eb0eaa8. This is
 * the complete template including all 48 zero 64-bit bank entries. */
static bool kick_anchors(void)
{
    static const uint32_t cfg[0x1e0/4] = {
        [0]=1, [3]=0x100, [5]=0x01000100, [7]=1, [8]=2,
        [10]=0x7a00, [11]=0x7a00, [12]=0x7a00, [13]=0x7a00, [14]=0x7a00, [15]=0x7a00,
        [0x1c4/4]=1, [0x1c8/4]=1, [0x1d0/4]=1, [0x1dc/4]=0x300
    };
#ifdef LB_TARGET_S5IIX
    for (unsigned i = 0; i < sizeof(cfg)/sizeof(cfg[0]); ++i)
        if (lantern_mmio_read32(0x11EB2E718UL + 4U*i) != cfg[i]) return false;
    return lantern_mmio_read32(0x11D4CE5ACUL) == 0x941809BDU &&
           lantern_mmio_read32(0x11D4CE5BCUL) == 0x9418095DU &&
           lantern_mmio_read32(0x11D4CE5D0UL) == 0x941809B4U &&
           lantern_mmio_read32(0x11D4CE5E0UL) == 0x94180954U &&
           lantern_mmio_read32(0x11D4CE5F8UL) == 0x94180C12U &&
           lantern_mmio_read32(0x11D4CE7F4UL) == 0x94180B07U &&
           lantern_mmio_read32(0x11DAD1448UL) == 0x16000000U &&
           lantern_mmio_read32(0x11DAC4DF4UL) == 0xB9000401U &&
           lantern_mmio_read32(0x11DAC4E08UL) == 0xB9000402U &&
           lantern_mmio_read32(0x11D4D8FA8UL) == 0x9417E15EU &&
           lantern_mmio_read32(0x11D4CF9D0UL) == 0x1EB2E718U &&
           lantern_mmio_read32(0x11D4CF9D4UL) == 0x00000001U &&
           lantern_mmio_read32(0x11DAD1488UL) == 0x16000000U &&
           lantern_mmio_read32(0x11D4D8F98UL) == 0x53017C00U &&
           lantern_mmio_read32(0x11DAC4FFCUL) == 0xB9040402U &&
           lantern_mmio_read32(0x11D4CF5B8UL) == 0x941807B6U &&
           lantern_mmio_read32(0x11DAC4F74UL) == 0xB9040002U &&
           lantern_mmio_read32(0x11DAC4E78UL) == 0xB900A002U &&
           lantern_mmio_read32(0x11DAC4F04UL) == 0xB900C802U;
#else
    for (unsigned i = 0; i < sizeof(cfg)/sizeof(cfg[0]); ++i)
        if (lantern_mmio_read32(0x11EB0EAA8UL + 4U*i) != cfg[i]) return false;
    return lantern_mmio_read32(0x11D4C2B8CUL) == 0x9417B5BDU &&
           lantern_mmio_read32(0x11D4C2B9CUL) == 0x9417B55DU &&
           lantern_mmio_read32(0x11D4C2BB0UL) == 0x9417B5B4U &&
           lantern_mmio_read32(0x11D4C2BC0UL) == 0x9417B554U &&
           lantern_mmio_read32(0x11D4C2BD8UL) == 0x9417B812U &&
           lantern_mmio_read32(0x11D4C2DD4UL) == 0x9417B707U &&
           lantern_mmio_read32(0x11DAB0A28UL) == 0x16000000U &&
           lantern_mmio_read32(0x11DAA53D4UL) == 0xB9000401U &&
           lantern_mmio_read32(0x11DAA53E8UL) == 0xB9000402U &&
           lantern_mmio_read32(0x11D4CC588UL) == 0x9417915EU &&
           lantern_mmio_read32(0x11D4C3FB0UL) == 0x1EB0EAA8U &&
           lantern_mmio_read32(0x11D4C3FB4UL) == 0x00000001U &&
           lantern_mmio_read32(0x11DAB0A68UL) == 0x16000000U &&
           lantern_mmio_read32(0x11D4CC578UL) == 0x53017C00U &&
           lantern_mmio_read32(0x11DAA55DCUL) == 0xB9040402U &&
           lantern_mmio_read32(0x11D4C3B98UL) == 0x9417B3B6U &&
           lantern_mmio_read32(0x11DAA5554UL) == 0xB9040002U &&
           lantern_mmio_read32(0x11DAA5458UL) == 0xB900A002U &&
           lantern_mmio_read32(0x11DAA54E4UL) == 0xB900C802U;
#endif
}

static bool anchors(void)
{
#ifdef LB_TARGET_S5IIX
    return lantern_mmio_read32(0x11DAFA408UL) == 0xD2888000U &&
           lantern_mmio_read32(0x11DAFA434UL) == 0xD288A081U &&
           lantern_mmio_read32(0x11DAFA668UL) == 0xD2888300U &&
           lantern_mmio_read32(0x11DAFAA04UL) == 0xD2889C81U &&
           lantern_mmio_read32(0x11DAFA8ECUL) == 0xD2888381U &&
           lantern_mmio_read32(0x11D6FEBB4UL) == 0xB9406801U &&
           lantern_mmio_read32(0x11DAC4C34UL) == 0xF9002001U &&
           lantern_mmio_read32(0x11DAC4CD0UL) == 0xB9008402U &&
           lantern_mmio_read32(0x11DACD76CUL) == 0xB9000402U &&
           lantern_mmio_read32(0x11D252468UL) == 0x1E8C6A68U &&
           lantern_mmio_read32(0x11D25246CUL) == 1U &&
           lantern_mmio_read32(0x11D422CC0UL) == 0x97D8539BU &&   /* bl enable */
           lantern_mmio_read32(0x11D425478UL) == 0x97D8479FU &&   /* bl release */
           lantern_mmio_read32(0x11D427B78UL) == 0x97D83DB7U &&   /* bl query */
           lantern_mmio_read32(FW_SRO_IDS + 4U) == 0x010000C0U &&
           lantern_mmio_read32(0x11D8466ACUL) == 0x321E0002U &&
           lantern_mmio_read32(ISP_POWER_ON) == 0xA9BA53F3U &&
           lantern_mmio_read32(0x11D8467A0UL) == 0x9407B640U &&
           lantern_mmio_read32(0x11D8467E8UL) == 0x52802480U &&
           lantern_mmio_read32(0x11D8468A4UL) == 0x361000B4U &&
           lantern_mmio_read32(0x11D846A64UL) == 0xB8337820U &&
           lantern_mmio_read32(0x11D847690UL) == 0xB920B001U &&
           lantern_mmio_read32(0x11D84771CUL) == 0x97F38865U &&
           lantern_mmio_read32(ISP_POWER_OFF) == 0xA9BA53F3U &&
           lantern_mmio_read32(0x11D848960UL) == 0x9407ADD0U &&
           lantern_mmio_read32(0x11D848A24UL) == 0xB8337820U &&
           lantern_mmio_read32(0x11D848A48UL) == 0x361000B4U &&
           lantern_mmio_read32(0x11D849120UL) == 0x97F3813CU &&
           lantern_mmio_read32(0x11D84974CUL) == 0xB920B020U &&
           lantern_mmio_read32(0x1178B1334UL) == 0x010000C4U &&
           lantern_mmio_read32(0x11D4228E8UL) == 0x97D85491U &&
           lantern_mmio_read32(0x11D8466BCUL) == 0x321B0402U &&
           lantern_mmio_read32(0x11D8468CCUL) == 0x362800B4U &&
           lantern_mmio_read32(0x11D847250UL) == 0x97F38998U &&
           lantern_mmio_read32(0x11D847594UL) == 0xB920E001U &&
           lantern_mmio_read32(0x11D8497ECUL) == 0xB920E020U &&
           lantern_mmio_read32(0x11D8491C8UL) == 0x97F38112U &&
           lantern_mmio_read32(0x11DAB50ECUL) == 0xB9000402U &&
           lantern_mmio_read32(0x11DAB51A4UL) == 0xB9000862U &&
           lantern_mmio_read32(0x11DAB525CUL) == 0xB9000846U &&
           lantern_mmio_read32(0x11DAB527CUL) == 0xB9000C44U &&
           lantern_mmio_read32(0x11DAB5280UL) == 0xB9004403U &&
           lantern_mmio_read32(0x11D7B31B4UL) == 0x97FD2DEFU &&
           lantern_mmio_read32(0x11D7B33E4UL) == 0x17FFFF29U &&
           lantern_mmio_read32(0x11D7B3090UL) == 0x97FD21FCU &&
           lantern_mmio_read32(0x11D6FB8D0UL) == 0x35000260U &&
           lantern_mmio_read32(0x11D6FB940UL) == 0x290403FFU &&
           lantern_mmio_read32(0x11D6FB908UL) == 0x940E1A96U &&
           lantern_mmio_read32(0x11DA823B4UL) == 0xF2A2E542U &&
           lantern_mmio_read32(0x11D41FD10UL) == 0x941A5728U &&
           lantern_mmio_read32(0x11D4D7ADCUL) == 0x9417D969U &&
           lantern_mmio_read32(0x11DABFC74UL) == 0xB9000402U &&
           lantern_mmio_read32(0x11DABFC84UL) == 0xB9000802U &&
           lantern_mmio_read32(0x11DABFC94UL) == 0xB9000C02U &&
           lantern_mmio_read32(0x11DABFCC4UL) == 0xB9001802U &&
           lantern_mmio_read32(0x11DABFC40UL) == 0xB900001FU &&
           lantern_mmio_read32(0x11DA814A8UL) == 0xB9000040U &&
           lantern_mmio_read32(0x11DA814DCUL) == 0xB9000020U &&
           lantern_mmio_read32(0x11DA823B8UL) == 0xB9000041U &&
           lantern_mmio_read32(0x11D6FEC34UL) == 0x940E071BU &&
           lantern_mmio_read32(0x11DA80A38UL) == 0xB9000060U &&
           lantern_mmio_read32(0x11DA80AE4UL) == 0xB9000020U &&
           lantern_mmio_read32(0x11D4D2D44UL) == 0x9417F9C3U &&
           isp_table_known() && kick_anchors();
#else
    return lantern_mmio_read32(0x11DADA9E8UL) == 0xD2888000U &&
           lantern_mmio_read32(0x11DADAA14UL) == 0xD288A081U &&
           lantern_mmio_read32(0x11DADAC48UL) == 0xD2888300U &&
           lantern_mmio_read32(0x11DADAFE4UL) == 0xD2889C81U &&
           lantern_mmio_read32(0x11DADAECCUL) == 0xD2888381U &&
           lantern_mmio_read32(0x11D6F2194UL) == 0xB9406801U &&
           lantern_mmio_read32(0x11DAA5214UL) == 0xF9002001U &&
           lantern_mmio_read32(0x11DAA52B0UL) == 0xB9008402U &&
           lantern_mmio_read32(0x11DAACD4CUL) == 0xB9000402U &&
           lantern_mmio_read32(0x11D23C158UL) == 0x1E8A6E88U &&
           lantern_mmio_read32(0x11D23C15CUL) == 1U &&
           lantern_mmio_read32(0x11D4182A0UL) == 0x97D878B7U &&   /* bl enable */
           lantern_mmio_read32(0x11D41AA58UL) == 0x97D86E9DU &&   /* bl release */
           lantern_mmio_read32(0x11D41D158UL) == 0x97D864B1U &&   /* bl query */
           lantern_mmio_read32(FW_SRO_IDS + 4U) == 0x010000C0U &&
           lantern_mmio_read32(0x11D83AC8CUL) == 0x321E0002U &&
           lantern_mmio_read32(ISP_POWER_ON) == 0xA9BA53F3U &&
           lantern_mmio_read32(0x11D83AD80UL) == 0x94077240U &&
           lantern_mmio_read32(0x11D83ADC8UL) == 0x52802480U &&
           lantern_mmio_read32(0x11D83AE84UL) == 0x361000B4U &&
           lantern_mmio_read32(0x11D83B044UL) == 0xB8337820U &&
           lantern_mmio_read32(0x11D83BC70UL) == 0xB920B001U &&
           lantern_mmio_read32(0x11D83BCFCUL) == 0x97F38465U &&
           lantern_mmio_read32(ISP_POWER_OFF) == 0xA9BA53F3U &&
           lantern_mmio_read32(0x11D83CF40UL) == 0x940769D0U &&
           lantern_mmio_read32(0x11D83D004UL) == 0xB8337820U &&
           lantern_mmio_read32(0x11D83D028UL) == 0x361000B4U &&
           lantern_mmio_read32(0x11D83D700UL) == 0x97F37D3CU &&
           lantern_mmio_read32(0x11D83DD2CUL) == 0xB920B020U &&
           lantern_mmio_read32(0x1178AB534UL) == 0x010000C4U &&
           lantern_mmio_read32(0x11D417EC8UL) == 0x97D879ADU &&
           lantern_mmio_read32(0x11D83AC9CUL) == 0x321B0402U &&
           lantern_mmio_read32(0x11D83AEACUL) == 0x362800B4U &&
           lantern_mmio_read32(0x11D83B830UL) == 0x97F38598U &&
           lantern_mmio_read32(0x11D83BB74UL) == 0xB920E001U &&
           lantern_mmio_read32(0x11D83DDCCUL) == 0xB920E020U &&
           lantern_mmio_read32(0x11D83D7A8UL) == 0x97F37D12U &&
           lantern_mmio_read32(0x11DA966CCUL) == 0xB9000402U &&
           lantern_mmio_read32(0x11DA96784UL) == 0xB9000862U &&
           lantern_mmio_read32(0x11DA9683CUL) == 0xB9000846U &&
           lantern_mmio_read32(0x11DA9685CUL) == 0xB9000C44U &&
           lantern_mmio_read32(0x11DA96860UL) == 0xB9004403U &&
           lantern_mmio_read32(0x11D7A5794UL) == 0x97FD31EFU &&
           lantern_mmio_read32(0x11D7A59C4UL) == 0x17FFFF29U &&
           lantern_mmio_read32(0x11D7A5670UL) == 0x97FD25FCU &&
           lantern_mmio_read32(0x11D6EEEB0UL) == 0x35000260U &&
           lantern_mmio_read32(0x11D6EEF20UL) == 0x290403FFU &&
           lantern_mmio_read32(0x11D6EEEE8UL) == 0x940DD296U &&
           lantern_mmio_read32(0x11DA63994UL) == 0xF2A2E542U &&
           lantern_mmio_read32(0x11D4142F0UL) == 0x941A0B28U &&
           lantern_mmio_read32(0x11D4CB0BCUL) == 0x94178969U &&
           lantern_mmio_read32(0x11DAA0254UL) == 0xB9000402U &&
           lantern_mmio_read32(0x11DAA0264UL) == 0xB9000802U &&
           lantern_mmio_read32(0x11DAA0274UL) == 0xB9000C02U &&
           lantern_mmio_read32(0x11DAA02A4UL) == 0xB9001802U &&
           lantern_mmio_read32(0x11DAA0220UL) == 0xB900001FU &&
           lantern_mmio_read32(0x11DA62A88UL) == 0xB9000040U &&
           lantern_mmio_read32(0x11DA62ABCUL) == 0xB9000020U &&
           lantern_mmio_read32(0x11DA63998UL) == 0xB9000041U &&
           lantern_mmio_read32(0x11D6F2214UL) == 0x940DBF1BU &&
           lantern_mmio_read32(0x11DA62018UL) == 0xB9000060U &&
           lantern_mmio_read32(0x11DA620C4UL) == 0xB9000020U &&
           lantern_mmio_read32(0x11D4C7324UL) == 0x9417A5C3U &&
           isp_table_known() && kick_anchors();
#endif
}

/* 0 when idle, otherwise a reason code for the report. */
static int chain_busy(void)
{
    if (lantern_mmio_read32(STAT + 0x04UL)) return 1;               /* STAT clock stopped */
    if (lantern_mmio_read32(STAT + 0x68UL) & 0x8000U) return 2;     /* encoder IRQ owned */
    if (lantern_mmio_read32(RCM) & 1U) return 3;                    /* RCM_ON */
    for (unsigned j = 0; j < 10; ++j)
        if (lantern_mmio_read32(SRO1_PRCH + j*0x100UL) & 1U) return 4;
    for (unsigned j = 0; j < 8; ++j)
        if (lantern_mmio_read32(SRO1_M2P + j*0x100UL) & 1U) return 5;
    static const uint16_t stage[] = {0x400,0xB00,0x1000,0x1800,0x2000,0x2400,0x2800,
                                     0x2A00,0x2B00,0x2C00,0x2D00,0x2F00,0x3000,0x3400,0x3800};
    for (unsigned j = 0; j < sizeof(stage)/sizeof(stage[0]); ++j)
        if (!(g_pg0_on && stage[j] == 0xB00) && (lantern_mmio_read32(SRO1 + stage[j]) & 1U)) return 6;
    return 0;
}

/* Active rows of the open scope session: RCM_HEIGHT (2.39:1) or
 * RCM_OG_HEIGHT (open gate). The readers fetch 8 more rows of timing
 * margin; the encoder window stays at the active rows. */
static unsigned g_scope_h = RCM_HEIGHT;
static uint8_t  g_scope_profile = 2U;
static bool     g_scope_regs_loaded;
static unsigned g_scope_retries;
unsigned kern_rcm_scope_retries(void) { return g_scope_retries; }
static unsigned g_scope_first_x = 0xFFFFU;
static uint32_t g_scope_ema_us[2];
#define SCOPE_ROWS RCM_ROWS_FOR(g_scope_h)

/* One-shot CPU work to run while the next scope stripe encodes (the recorder's
 * HUD). The encoder runs on its own; polling later only delays noticing the end. */
static void (*g_scope_idle)(void *);
static void *g_scope_idle_ctx;
void kern_rcm_scope_idle(void (*fn)(void *), void *ctx)
{
    g_scope_idle = fn;
    g_scope_idle_ctx = ctx;
}

/* The still trace's SRO1 node has feed 1. The firmware clears the
 * automatic mode bit for feed != 2, then sets LKVSZ to tile height/2
 * (11d4cc550..588). Leave bank addresses untouched and require them
 * empty, as in the firmware template. Never arm an external table. */
static int configure_kick(bool scope)
{
    if (lantern_mmio_read32(AK_TRG) != 2 || lantern_mmio_read32(AKICK + 0x10)) return 13;
    for (unsigned i = 0; i < 0xc0; i += 4)
        if (lantern_mmio_read32(AKICK + 0x100+i) || lantern_mmio_read32(AKICK + 0x200+i))
            return 14;
    const struct { uint16_t off; uint32_t val; } cfg[] = {
        {8,0}, {0xc,0}, {0xa0,1}, {0xa8,0x01000100}, {0xac,0},
        {0xb0,1}, {0xb4,2}, {0xb8,0},
        {0xc0,0x7a007a00}, {0xc4,0x7a007a00}, {0xc8,0x7a007a00},
        {0x400,0xc}, {0x404,(scope ? SCOPE_ROWS : FEED_H)/2}, {0x408,0}, {0x40c,0}, {0x410,0}, {0x414,3}
    };
    for (unsigned i = 0; i < sizeof(cfg)/sizeof(cfg[0]); ++i)
        put(AKICK + cfg[i].off, cfg[i].val);
    DSB();
    if (lantern_mmio_read32(AKICK + 0x404) != (scope ? SCOPE_ROWS : FEED_H)/2 ||
        lantern_mmio_read32(AKICK + 0x400) != 0xc) return 15;
    return 0;
}

/* Run 28: B2B1 has its own linkage unit (AKICK at B2B1 + 0x7800; names
 * from dump_B2B_AKICK: +04 AKICKCNF, +10 AKICK_INTEN, +a0 KICKPARAC,
 * +a8 KICKTRGA, +b0 KICKTRGD, +400 LKCNF, +404 LKVSZ, +408 DELAY_CONFIG,
 * +414 VD_QUEINT_CONF). During the still replay (PS529392) it reads
 * AKICKCNF 0x12, the SRO1 kick parameters, LKCNF 0xc, LKVSZ 1, delay 0;
 * the test left it at reset (LKCNF 2, delay 2). Copy the replay values,
 * AKICKCNF last, only from an idle unit with no bank addresses. */
#define B2B_AK (B2B1 + 0x7800UL)
static int configure_b2b_kick(bool direct)
{
    if ((lantern_mmio_read32(B2B_AK + 4) & 1U) || lantern_mmio_read32(B2B_AK + 0x10)) return 29;
    for (unsigned i = 0; i < 0xc0; i += 4)
        if (lantern_mmio_read32(B2B_AK + 0x100+i) || lantern_mmio_read32(B2B_AK + 0x200+i))
            return 29;
    static const struct { uint16_t off; uint32_t val; } cfg[] = {
        {8,0}, {0xc,0}, {0xa0,1}, {0xa8,0x01000100}, {0xac,0},
        {0xb0,1}, {0xb4,2}, {0xb8,0},
        {0xc0,0x7a007a00}, {0xc4,0x7a007a00}, {0xc8,0x7a007a00},
        {0x400,0xc}, {0x404,1}, {0x408,0}, {0x40c,0}, {0x410,0}, {0x414,3},
        {4,0x12}
    };
    /* Memory input supplies its own VD and one event per row pair. */
    const uint32_t rows = direct ? FEED_H / 2U : 1U;
    const uint32_t trigger = direct ? 2U : 0x12U;
    for (unsigned i = 0; i < sizeof(cfg)/sizeof(cfg[0]); ++i) {
        uint16_t off = cfg[i].off;
        put(B2B_AK + off, off == 4 ? trigger : off == 0x404 ? rows : cfg[i].val);
    }
    DSB();
    if (lantern_mmio_read32(B2B_AK + 4) != trigger ||
        lantern_mmio_read32(B2B_AK + 0x400) != 0xc || lantern_mmio_read32(B2B_AK + 0x404) != rows ||
        lantern_mmio_read32(B2B_AK + 0x408) != 0) return 30;
    return 0;
}

/* Refuse active B2B1 DMA or interrupt owners before selecting memory input. */
static int b2b_busy(void)
{
    static const uint16_t dma[] = {0x2500,0x2600,0x2a00,0x2b00,0x2f00,0x3000,
        0x3100,0x3200,0x3300,0x3400,0x3600,0x3700,0x3800,0x3900,0x3b00,0x3c00};
    if (lantern_mmio_read32(B2B1 + 0x20) || lantern_mmio_read32(B2B1 + 0x80))
        return 18;
    for (unsigned i=0; i<sizeof(dma)/sizeof(dma[0]); ++i)
        if (lantern_mmio_read32(B2B1 + dma[i]) & 1U) return 18;
    return 0;
}

/* Run 48: AKICK activated PG with reset geometry 2 x 2. Memory nodes
 * configure PG before the kick (11d4139ac, 11d4c9980). The common setter
 * at 11daa0240 takes dimensions, not inclusive coordinates. The two
 * unpackers supply one row pair per line. Use the conservative kind-4
 * blanking from 11d725880, including the longest horizontal interval. */
#define B2B_PG (B2B1 + 0x100UL)
#define SRO_PG (SRO1 + 0x100UL)
_Static_assert(!(FEED_W & 1U) && !(FEED_H & 3U), "PG needs even width and row pairs");
static int configure_memory_pg(uintptr_t pg, bool scope)
{
    const uint32_t timing[] = {0x11, (scope ? SCOPE_ROWS : FEED_H) / 2U, scope ? RCM_STRIDE : FEED_W, 72, 130, 0};
    if (lantern_mmio_read32(pg) != 2U) return 33;
    for (unsigned i = 0; i < sizeof(timing)/sizeof(timing[0]); ++i)
        put(pg + 4U + i*4U, timing[i]);
    DSB();
    for (unsigned i = 0; i < sizeof(timing)/sizeof(timing[0]); ++i)
        if (lantern_mmio_read32(pg + 4U + i*4U) != timing[i]) return 34;
    return lantern_mmio_read32(pg) == 2U ? 0 : 33;
}

static int configure_b2b(const uint32_t ctl[3])
{
    int busy = b2b_busy();
    if (busy) return busy;
    if (lantern_mmio_read32(B2B1 + 0x3600) != 2 || lantern_mmio_read32(B2B1 + 0x3700) != 2)
        return 19;
    put(B2B1 + 8, ctl[0]);
    put(B2B1 + 0x0c, ctl[1]);
    put(B2B1 + 0x44, ctl[2]);
    DSB();
    if (lantern_mmio_read32(B2B1 + 8) != ctl[0] ||
        lantern_mmio_read32(B2B1 + 0x0c) != ctl[1] || lantern_mmio_read32(B2B1 + 0x44) != ctl[2])
        return 20;
    return 0;
}

/* PS529387 and all three run-18 idle checks agree. WNR_FUNC_SW
 * contains persistent configuration bits even in the stock bypass
 * state. Check before changing WNR1. Reject any other configuration. */
static int replay_path_check(void)
{
    if (lantern_mmio_read32(WNR1) != 0x01030000U ||
        lantern_mmio_read32(FLR1) || lantern_mmio_read32(FLR1 + 0x44)) return 24;
    if (lantern_mmio_read32(WNR1 + 0x30) != 0x10 ||
        lantern_mmio_read32(WNR1 + 0x1c) != 0x111 ||
        lantern_mmio_read32(WNR1 + 0x20) != 0x111 ||
        lantern_mmio_read32(WNR1 + 0x24)) return 25;
    return 0;
}

/* FLR windows use units of four columns and two lines (11da61e80).
 * Leave the function switches, gating and FLIRQ completely alone. */
static int configure_replay_path(bool scope)
{
    const uint32_t h = ((((scope ? RCM_STRIDE : FEED_W) + 3U) / 4U) - 1U) << 16;
    const uint32_t v = ((((scope ? SCOPE_ROWS : FEED_H) + 9U) / 2U) - 1U) << 16;
    int busy = replay_path_check();
    if (busy) return busy;
    put(FLR1 + 4, h); put(FLR1 + 8, v);
    put(FLR1 + 12, h); put(FLR1 + 16, v);
    DSB();
    busy = replay_path_check();
    if (busy) return busy;
    if (lantern_mmio_read32(FLR1 + 4) != h || lantern_mmio_read32(FLR1 + 8) != v ||
        lantern_mmio_read32(FLR1 + 12) != h || lantern_mmio_read32(FLR1 + 16) != v)
        return 26;
    return 0;
}

static void sample_link(uint32_t bmon[3], uint32_t stat[2])
{
    bmon[0] = lantern_mmio_read32(B2B1 + 0x14);
    bmon[1] = lantern_mmio_read32(B2B1 + 0x18);
    bmon[2] = lantern_mmio_read32(B2B1 + 0xa4);
    stat[0] = lantern_mmio_read32(STAT + 0x14);
    stat[1] = lantern_mmio_read32(STAT + 0x18);
}

static uint64_t dma_pa(uintptr_t va)
{
#ifndef LANTERN_HOST_TEST
    return (uint64_t)va + LANTERN_UNCACHED_DELTA;
#else
    return 0x4C0000000ULL + (va & 0xFFFFFFULL);
#endif
}

/* Capture each first-pass register once, including any refused setup. */
static void log_setup(void)
{
    while (g_nlog < g_nsaved) {
        g_log[g_nlog] = g_saved[g_nlog];
        g_log[g_nlog].back = lantern_mmio_read32(g_saved[g_nlog].addr);
        ++g_nlog;
    }
}

static void stop_rcm(bool completed)
{
    if (!completed) lantern_mmio_write32(RCM + 0x10, 1);
    lantern_mmio_write32(RCM + 0xEC, 0x1F);
    lantern_mmio_write32(RCM + 0x00, 0);
    lantern_mmio_write32(RCM + 0x04, 0);
    lantern_mmio_write32(RCM + 0x108, 0);
    lantern_mmio_write32(RCM + 0x104, 3);
    DSB();
}

static uint32_t rcm_irq(void)
{
    return lantern_mmio_read32(RCM + 0xE4) | lantern_mmio_read32(RCM + 0xE8);
}

#ifndef LANTERN_HOST_TEST
/* Probe RCM directly on live view (rcm_in_sel=0, stock still14 + fixed CLKCFG_RCM_ENC=3).
 * Isolates RCM+STAT+AXI from SRO1+B2B1 replay without touching SRO1/B2B1. */
/* Run 47 windows 5 and 6 exceeded 32 KiB. Reserve enough space for
 * the longest prefix plus 16 data bits, including the final DMA burst. */
#define LIVE_WINDOWS 8U
#define LIVE_SLOT_BYTES DST_BYTES
#define LIVE_DST_BYTES (LIVE_WINDOWS * LIVE_SLOT_BYTES)
_Static_assert(TW * (TH + 4U) * 28U <= LIVE_SLOT_BYTES * 8U, "live stripe capacity");
/* Run 44: Run 43 proved WNR0 +0x30 = 0x11 (keeping bit 0 live, setting bit 4)
 * delivers real live Bayer pixels to RCM with 0 AXI errors and undisturbed live
 * view (spatial corr 0.9822, ~6 ms encode). Calibrate in_sft (0..4), offset,
 * still14 vs bounded12, and top-left (0,0) origin, then run a 4-frame full-frame
 * back-to-back cadence test into LANTERN_FRAME_POOL_BASE. */
#define SRO0_TOPCTL1    0x16100010UL
#define B2B0            0x16200000UL
#define WNR0            0x172A2000UL
#define FULL_FRAMES     4U
/* Preserve frame 0, reuse the second slot only after completion, and
 * save the final still14 frame too. The windows are outside both slots. */
#define FULL_SLOT_BYTES (24U * 1024U * 1024U)
#define LIVE_BASE (LANTERN_FRAME_POOL_BASE + 2U * FULL_SLOT_BYTES)
_Static_assert(3024U * 2016U * 28U <= FULL_SLOT_BYTES * 8U, "full RCM frame capacity");
_Static_assert(2U * FULL_SLOT_BYTES + LIVE_DST_BYTES <= LANTERN_FRAME_POOL_SIZE, "RCM fits pool");

typedef struct {
    uint16_t hstart, vstart;
    uint8_t  in_sft;
    uint16_t offset, huff_clip;
    bool     b12;
} live_cal_t;

static const live_cal_t g_live_cal[LIVE_WINDOWS] = {
    {1024, 512, 0,    0, 0x0FFFU, true }, /* w=0: bounded12 unshifted (in_sft=0) */
    {1024, 512, 1,    0, 0x0FFFU, true }, /* w=1: bounded12 in_sft=1 */
    {1024, 512, 2,    0, 0x0FFFU, true }, /* w=2: bounded12 in_sft=2 (14b->12b) */
    {1024, 512, 3,    0, 0x0FFFU, true }, /* w=3: bounded12 in_sft=3 */
    {1024, 512, 4,    0, 0x0FFFU, true }, /* w=4: bounded12 in_sft=4 (Run 43 baseline) */
    {1024, 512, 2, 2048, 0x3FFFU, false}, /* w=5: stock still14 (in_sft=2, off=2048) */
    {1024, 512, 0,    0, 0x3FFFU, false}, /* w=6: still14 unshifted (in_sft=0, off=0) */
    {   0,   0, 2,    0, 0x0FFFU, true }, /* w=7: top-left (0,0) crop check (in_sft=2) */
};
static uint32_t g_live_done[LIVE_WINDOWS];
static uint32_t g_full_bytes0, g_full_bytes3;

static size_t probe_live_rcm(size_t n, uintptr_t dst_va, volatile uint32_t *dst_u, unsigned w)
{
    const live_cal_t *cal = &g_live_cal[w];
    const uint32_t hstart = cal->hstart, vstart = cal->vstart;
    g_live_done[w] = 0;
    if (w == 0) {
        n = tprintf(n, "IQ0 wnr=%08x path=%08x slp=%08x ce=%08x flr=%08x hdet=%08x vdet=%08x gate=%08x\n",
                    lantern_mmio_read32(0x172A2000UL), lantern_mmio_read32(0x172A2030UL),
                    lantern_mmio_read32(0x172A201CUL), lantern_mmio_read32(0x172A2020UL),
                    lantern_mmio_read32(0x172A2400UL), lantern_mmio_read32(0x172A2404UL),
                    lantern_mmio_read32(0x172A2408UL), lantern_mmio_read32(0x172A2444UL));
    }
    if (lantern_mmio_read32(STAT + 0x04UL) || (lantern_mmio_read32(STAT + 0x68UL) & 0x8000U) ||
        (lantern_mmio_read32(RCM) & 1U)) {
        return tprintf(n, "LIVE_RCM skipped=busy\n");
    }
    uint64_t dst_pa = dma_pa(dst_va);
    for (unsigned i = 0; i < LIVE_SLOT_BYTES / 4U; ++i) dst_u[i] = FILL;
    DSB();
    uint32_t old_ctl2 = lantern_mmio_read32(STAT + 0x58UL);
    uint32_t old_wnrp = lantern_mmio_read32(WNR0 + 0x30UL);
    uint32_t old_rcm[68];
    for (unsigned k = 0; k < 68; ++k) old_rcm[k] = lantern_mmio_read32(RCM + 4U * k);

    lantern_mmio_write32(RCM + 0xF8, 0);
    lantern_mmio_write32(RCM + 0xFC, 3);
    lantern_mmio_write32(RCM + 0x100, 1);
    lantern_mmio_write32(RCM + 0xF4, 0);
    const code_t *tbl = cal->b12 ? k_bounded : k_still;
    lantern_mmio_write32(RCM + 0x1C, cal->offset);
    for (unsigned k = 0; k < 5; ++k) lantern_mmio_write32(RCM + 0x20 + 4U * k, 0);
    for (unsigned k = 0; k < 6; ++k) lantern_mmio_write32(RCM + 0x34 + 4U * k, 0);
    lantern_mmio_write32(RCM + 0x4C, 0xFFFFU);
    for (unsigned k = 0; k < 4; ++k) lantern_mmio_write32(RCM + 0x50 + 4U * k, 0);
    for (unsigned k = 0; k < 17; ++k)
        lantern_mmio_write32(RCM + 0x60 + 4U * k,
                             tbl[k].word | ((uint32_t)tbl[k].len << 16));
    lantern_mmio_write32(RCM + 0xA4, cal->huff_clip);
    lantern_mmio_write32(RCM + 0x18, cal->in_sft);
    lantern_mmio_write32(RCM + 0xA8, hstart);
    lantern_mmio_write32(RCM + 0xB0, vstart);
    lantern_mmio_write32(RCM + 0xAC, TW);
    lantern_mmio_write32(RCM + 0xB4, TH + 4U);
    lantern_mmio_write32(RCM + 0xBC, (uint32_t)dst_pa);
    lantern_mmio_write32(RCM + 0xC0, (uint32_t)(dst_pa >> 32) & 15U);
    lantern_mmio_write32(RCM + 0xEC, 0x1FU);
    lantern_mmio_write32(RCM + 0xF0, 0x1CU);
    lantern_mmio_write32(RCM + 0x104, 2U);
    lantern_mmio_write32(RCM + 0x108, 1U);
    lantern_mmio_write32(RCM + 0x04, 0U);
    lantern_mmio_write32(RCM + 0x00, 1U);
    lantern_mmio_write32(RCM + 0x0C, 1U); (void)lantern_mmio_read32(RCM + 0x0C);
    lantern_mmio_write32(RCM + 0x0C, 0U); (void)lantern_mmio_read32(RCM + 0x0C);
    if (w == 0) {
        kern_rcm_sro_read_at(0x16100000UL, g_sro0_live); g_sro0_taken = true;
        kern_rcm_b2b_read(0, g_b2b0_live); g_b2b0_taken = true;
    }
    lantern_mmio_write32(WNR0 + 0x30UL, old_wnrp | 0x10U);
    DSB();
    const uint32_t set_wnrp = lantern_mmio_read32(WNR0 + 0x30UL);
    lantern_mmio_write32(STAT + 0x58UL, old_ctl2 & ~(1U << 28));
    DSB();

    uint64_t t0 = lantern_cntvct(), t1 = t0;
    uint64_t deadline = t0 + 120ULL * S5II_TICKS_PER_MS;
    uint32_t tl_n = 0, tl_us[8], tl_st[8], tl_bits[8], tl_e4[8];
    uint32_t done = 0, polls = 0;
    do {
        ++polls;
        t1 = lantern_cntvct();
        uint32_t e4 = rcm_irq();
        uint32_t st = lantern_mmio_read32(RCM + 0x14);
        uint32_t bits = lantern_mmio_read32(RCM + 0xD4);
        if (tl_n < 8 && (!tl_n || st != tl_st[tl_n-1] || bits != tl_bits[tl_n-1] || e4 != tl_e4[tl_n-1])) {
            tl_us[tl_n] = (uint32_t)((t1 - t0) / (S5II_TICKS_PER_MS / 1000U));
            tl_st[tl_n] = st; tl_bits[tl_n] = bits; tl_e4[tl_n++] = e4;
        }
        if ((e4 & 0x1FU) && !st && bits) { done = 1; break; }
        if (polls >= 64 || t1 - t0 >= S5II_TICKS_PER_MS / 4U) kern_sleep_ms(1);
    } while (lantern_cntvct() < deadline);
    uint32_t st = lantern_mmio_read32(RCM + 0x14);
    uint32_t bits = lantern_mmio_read32(RCM + 0xD4);
    uint32_t e4 = rcm_irq();
    uint32_t axi_dc = lantern_mmio_read32(RCM + 0xDC);
    uint32_t axi_e0 = lantern_mmio_read32(RCM + 0xE0);
    uint32_t us = (uint32_t)((t1 - t0) / (S5II_TICKS_PER_MS / 1000U));

    lantern_mmio_write32(STAT + 0x58UL, old_ctl2);
    lantern_mmio_write32(WNR0 + 0x30UL, old_wnrp);
    DSB();
    const uint32_t end_wnrp = lantern_mmio_read32(WNR0 + 0x30UL);
    stop_rcm(done != 0);
    static const uint16_t rest_off[] = {
        0x18,0x1c,0x20,0x24,0x28,0x2c,0x30,0x34,0x38,0x3c,0x40,0x44,0x48,0x4c,
        0x50,0x54,0x58,0x5c,0x60,0x64,0x68,0x6c,0x70,0x74,0x78,0x7c,0x80,0x84,
        0x88,0x8c,0x90,0x94,0x98,0x9c,0xa0,0xa4,0xa8,0xac,0xb0,0xb4,0xbc,0xc0,
        0xf0,0xf4,0xf8,0xfc,0x100,0x104,0x108
    };
    for (unsigned k = 0; k < sizeof(rest_off)/sizeof(rest_off[0]); ++k)
        lantern_mmio_write32(RCM + rest_off[k], old_rcm[rest_off[k] / 4U]);
    DSB();

    uint32_t chg = 0;
    for (unsigned i = 0; i < LIVE_SLOT_BYTES / 4U; ++i)
        if (dst_u[i] != FILL) ++chg;
    if (axi_dc || axi_e0 || !bits || bits > LIVE_SLOT_BYTES * 8U) done = 0;
    g_live_done[w] = done;
    n = tprintf(n, "LIVE_WIN=%u hstart=%u vstart=%u window=%ux%u in_sft=%u offset=%u table=%s file_offset=%u\n",
                w, hstart, vstart, TW, TH + 4U, (unsigned)cal->in_sft, (unsigned)cal->offset,
                cal->b12 ? "bounded12" : "still14", w * LIVE_SLOT_BYTES);
    n = tprintf(n, "LIVE_CFG wnr=%08x->%08x->%08x\n", old_wnrp, set_wnrp, end_wnrp);
    n = tprintf(n, "LIVE_RCM done=%u bits=%u status=%08x e4=%08x axi=%08x,%08x changed=%u first=%08x,%08x us=%u polls=%u\n",
                done, bits, st, e4, axi_dc, axi_e0, chg, dst_u[0], dst_u[1], us, polls);
    for (unsigned k = 0; k < tl_n; ++k)
        n = tprintf(n, "LIVE_TL us=%u status=%08x bits=%u e4=%08x\n",
                    tl_us[k], tl_st[k], tl_bits[k], tl_e4[k]);
    return n;
}

static size_t probe_live_full(size_t n)
{
    g_full_bytes0 = g_full_bytes3 = 0;
    uint32_t b2b_vstart = lantern_mmio_read32(B2B0 + 0x1410UL) & 0xFFFFU;
    uint32_t b2b_hstart = lantern_mmio_read32(B2B0 + 0x1414UL) & 0xFFFFU;
    uint32_t raw_h = lantern_mmio_read32(B2B0 + 0x1418UL);
    uint32_t raw_w = lantern_mmio_read32(B2B0 + 0x141CUL);
    uint32_t fw = raw_w & ~15U;
    uint32_t fh = raw_h & ~15U;
    if (fw > 3024U) fw = 3024U;
    if (fh > 2016U) fh = 2016U;

    {
        uint32_t sw = 0U, sh = 0U, bin = 0U;
        int sm = kern_raw_sensor_info(&sw, &sh, &bin);
        uint32_t b1_ref = lantern_mmio_read32(B2B1_REF);
        uint32_t b1_v = b1_ref ? lantern_mmio_read32(B2B1 + 0x1410UL) : 0U;
        uint32_t b1_h = b1_ref ? lantern_mmio_read32(B2B1 + 0x1414UL) : 0U;
        uint32_t b1_szh = b1_ref ? lantern_mmio_read32(B2B1 + 0x1418UL) : 0U;
        uint32_t b1_szw = b1_ref ? lantern_mmio_read32(B2B1 + 0x141CUL) : 0U;
        n = tprintf(n, "PIPE6K sen=%d:%ux%u:bin=%08x b2b0=%u,%u:%ux%u b2b1(ref=%u)=%u,%u:%ux%u wnr0=%08x wnr1=%08x stat58=%08x\n",
                    sm, sw, sh, bin, b2b_hstart, b2b_vstart, raw_w, raw_h,
                    b1_ref, b1_h, b1_v, b1_szw, b1_szh,
                    lantern_mmio_read32(WNR0 + 0x30UL),
                    lantern_mmio_read32(WNR1 + 0x30UL),
                    lantern_mmio_read32(STAT + 0x58UL));
    }

    if (fw < 512U || fh < 256U || lantern_mmio_read32(STAT + 0x04UL) ||
        (lantern_mmio_read32(STAT + 0x68UL) & 0x8000U) || (lantern_mmio_read32(RCM) & 1U)) {
        return tprintf(n, "LIVE_FULL skipped raw=%ux%u clamped=%ux%u\n", raw_w, raw_h, fw, fh);
    }

    lantern_dc_civac_range(LANTERN_FRAME_POOL_BASE, 2U * FULL_SLOT_BYTES);
    DSB();
    uint32_t old_ctl2 = lantern_mmio_read32(STAT + 0x58UL);
    uint32_t old_wnrp = lantern_mmio_read32(WNR0 + 0x30UL);
    uint32_t old_rcm[68];
    for (unsigned k = 0; k < 68; ++k) old_rcm[k] = lantern_mmio_read32(RCM + 4U * k);

    lantern_mmio_write32(RCM + 0xF8, 0);
    lantern_mmio_write32(RCM + 0xFC, 3);
    lantern_mmio_write32(RCM + 0x100, 1);
    lantern_mmio_write32(RCM + 0xF4, 0);
    lantern_mmio_write32(RCM + 0x1C, 0U);
    for (unsigned k = 0; k < 5; ++k) lantern_mmio_write32(RCM + 0x20 + 4U * k, 0);
    for (unsigned k = 0; k < 6; ++k) lantern_mmio_write32(RCM + 0x34 + 4U * k, 0);
    lantern_mmio_write32(RCM + 0x4C, 0xFFFFU);
    for (unsigned k = 0; k < 4; ++k) lantern_mmio_write32(RCM + 0x50 + 4U * k, 0);
    lantern_mmio_write32(RCM + 0xA8, b2b_hstart & ~1U);
    lantern_mmio_write32(RCM + 0xB0, b2b_vstart & ~1U);
    lantern_mmio_write32(RCM + 0xAC, fw);
    lantern_mmio_write32(RCM + 0xB4, fh);
    lantern_mmio_write32(RCM + 0xF0, 0x1CU);
    lantern_mmio_write32(RCM + 0x104, 2U);
    lantern_mmio_write32(RCM + 0x108, 1U);
    lantern_mmio_write32(RCM + 0x04, 0U);
    lantern_mmio_write32(WNR0 + 0x30UL, old_wnrp | 0x10U);
    lantern_mmio_write32(STAT + 0x58UL, old_ctl2 & ~(1U << 28));
    DSB();

    uint64_t prev_done = 0;
    uint32_t last_done = 0;
    for (unsigned f = 0; f < FULL_FRAMES; ++f) {
        bool is14 = (f >= 2U);
        const code_t *tbl = is14 ? k_still : k_bounded;
        uint32_t in_sft = is14 ? 2U : 4U;
        uint32_t huff_clip = is14 ? 0x3FFFU : 0x0FFFU;
        lantern_mmio_write32(RCM + 0x00, 0U);
        for (unsigned k = 0; k < 17; ++k)
            lantern_mmio_write32(RCM + 0x60 + 4U * k,
                                 tbl[k].word | ((uint32_t)tbl[k].len << 16));
        lantern_mmio_write32(RCM + 0xA4, huff_clip);
        lantern_mmio_write32(RCM + 0x18, in_sft);
        lantern_mmio_write32(RCM + 0x00, 1U);

        uintptr_t slot_va = LANTERN_FRAME_POOL_BASE + (f ? FULL_SLOT_BYTES : 0U);
        uint64_t f_pa = dma_pa(slot_va);
        volatile uint32_t *slot_u = (volatile uint32_t *)(slot_va + LANTERN_UNCACHED_DELTA);
        lantern_mmio_write32(RCM + 0xBC, (uint32_t)f_pa);
        lantern_mmio_write32(RCM + 0xC0, (uint32_t)(f_pa >> 32) & 15U);
        lantern_mmio_write32(RCM + 0xEC, 0x1FU);
        lantern_mmio_write32(RCM + 0x0C, 1U); (void)lantern_mmio_read32(RCM + 0x0C);
        lantern_mmio_write32(RCM + 0x0C, 0U); (void)lantern_mmio_read32(RCM + 0x0C);
        DSB();

        uint64_t t_arm = lantern_cntvct(), t_busy = 0, t_done = t_arm;
        uint64_t deadline = t_arm + 120ULL * S5II_TICKS_PER_MS;
        uint32_t done = 0, polls = 0;
        do {
            ++polls;
            uint64_t now = lantern_cntvct();
            uint32_t e4 = rcm_irq();
            uint32_t st = lantern_mmio_read32(RCM + 0x14);
            uint32_t bits = lantern_mmio_read32(RCM + 0xD4);
            if (!t_busy && st == 1U) t_busy = now;
            if ((e4 & 0x1FU) && !st && bits) { done = 1; t_done = now; break; }
            t_done = now;
            if (polls >= 64 || now - t_arm >= S5II_TICKS_PER_MS / 4U) kern_sleep_ms(1);
        } while (lantern_cntvct() < deadline);

        uint32_t bits = lantern_mmio_read32(RCM + 0xD4);
        uint32_t used = (uint32_t)((((uint64_t)bits + 255U) / 256U) * 32U);
        uint32_t axi_dc = lantern_mmio_read32(RCM + 0xDC);
        uint32_t axi_e0 = lantern_mmio_read32(RCM + 0xE0);
        uint32_t bpp_x100 = (uint32_t)(((uint64_t)bits * 100ULL) / ((uint64_t)fw * fh));
        uint32_t arm_to_busy = t_busy ? (uint32_t)((t_busy - t_arm) / (S5II_TICKS_PER_MS / 1000U)) : 0U;
        uint32_t enc_us = t_busy ? (uint32_t)((t_done - t_busy) / (S5II_TICKS_PER_MS / 1000U)) : 0U;
        uint32_t dt_us = prev_done ? (uint32_t)((t_done - prev_done) / (S5II_TICKS_PER_MS / 1000U)) : 0U;
        prev_done = t_done;
        if (axi_dc || axi_e0 || !used || used > FULL_SLOT_BYTES) done = 0;
        last_done = done;

        n = tprintf(n, "LIVE_FULL f=%u origin=%u,%u window=%ux%u table=%s in_sft=%u clip=%04x done=%u bits=%u bytes=%u bpp_x100=%u arm_to_busy_us=%u enc_us=%u frame_dt_us=%u axi=%08x,%08x first=%08x,%08x\n",
                    f, b2b_hstart & ~1U, b2b_vstart & ~1U, fw, fh,
                    is14 ? "still14" : "bounded12", in_sft, huff_clip,
                    done, bits, used, bpp_x100, arm_to_busy, enc_us, dt_us,
                    axi_dc, axi_e0, slot_u[0], slot_u[1]);
        if (done && f == 0) g_full_bytes0 = used;
        if (done && f == 3) g_full_bytes3 = used;
        if (!done) break;
    }

    lantern_mmio_write32(STAT + 0x58UL, old_ctl2);
    lantern_mmio_write32(WNR0 + 0x30UL, old_wnrp);
    DSB();
    stop_rcm(last_done != 0);
    static const uint16_t rest_off[] = {
        0x18,0x1c,0x20,0x24,0x28,0x2c,0x30,0x34,0x38,0x3c,0x40,0x44,0x48,0x4c,
        0x50,0x54,0x58,0x5c,0x60,0x64,0x68,0x6c,0x70,0x74,0x78,0x7c,0x80,0x84,
        0x88,0x8c,0x90,0x94,0x98,0x9c,0xa0,0xa4,0xa8,0xac,0xb0,0xb4,0xbc,0xc0,
        0xf0,0xf4,0xf8,0xfc,0x100,0x104,0x108
    };
    for (unsigned k = 0; k < sizeof(rest_off)/sizeof(rest_off[0]); ++k)
        lantern_mmio_write32(RCM + rest_off[k], old_rcm[rest_off[k] / 4U]);
    DSB();
    return n;
}

#endif

/* Run 48. Only the first start drained both channels in runs 46/47.
 * Select the route seen on the working live encoder before that start.
 * 11da629d0 packs inclusive horizontal and row-pair windows at +28/+2c.
 * The memory route is experimental. Keep FLIRQ and FSHD untouched. */
static int configure_wnr_input(void)
{
    const uint32_t h = (FEED_W - 1U) << 16;
    const uint32_t v = (FEED_H / 2U - 1U) << 16;
    put(WNR1 + 0x1C, 0); put(WNR1 + 0x20, 0);
    put(WNR1 + 0x28, h); put(WNR1 + 0x2C, v);
    put(WNR1 + 0x30, 0x11);
    DSB();
    if (lantern_mmio_read32(WNR1 + 0x1C) || lantern_mmio_read32(WNR1 + 0x20) ||
        lantern_mmio_read32(WNR1 + 0x28) != h || lantern_mmio_read32(WNR1 + 0x2C) != v ||
        lantern_mmio_read32(WNR1 + 0x30) != 0x11) return 31;
    return 0;
}

extern void kern_raw_keepalive_tick(void);

static void gm_pack_regs(const s5rv_gm_curve_t *gm, uint8_t gm_mode,
                         uint32_t knots[5], uint32_t slopes[6], uint32_t *clip_out)
{
    if (gm_mode == 4U) {
        for (unsigned k = 0; k < 5U; ++k)
            knots[k] = (uint32_t)gm->x[k] | ((uint32_t)gm->y[k] << 16);
        for (unsigned k = 0; k < 6U; ++k)
            slopes[k] = (uint32_t)gm->slope[k] & 0x1FU;
        *clip_out = gm->clip;
        return;
    }
    const bool post_sft4 = (gm_mode == 1U || gm_mode == 2U);
    for (unsigned k = 0; k < 5U; ++k) {
        uint32_t xk = (uint32_t)gm->x[k] << 4;
        uint32_t yk = post_sft4 ? ((uint32_t)gm->y[k] << 4) : (uint32_t)gm->y[k];
        knots[k] = xk | (yk << 16);
    }
    for (unsigned k = 0; k < 6U; ++k) {
        if (gm_mode == 0U)      slopes[k] = (uint32_t)(gm->slope[k] + 4U) & 0xFU;
        else if (gm_mode == 1U) slopes[k] = (uint32_t)gm->slope[k] & 0xFU;
        else if (gm_mode == 2U) slopes[k] = ((uint32_t)gm->slope[k] & 0xFU) | S5RV_RCM_SLOPE_RSHIFT;
        else                    slopes[k] = ((16U - (uint32_t)(gm->slope[k] + 4U)) & 0xFU) | S5RV_RCM_SLOPE_RSHIFT;
    }
    *clip_out = post_sft4 ? (((uint32_t)gm->clip << 4) | 0xFU) : (uint32_t)gm->clip;
}

static unsigned rcm_decode_first8(const uint8_t *out, uint32_t total_bits,
                                  const code_t *tbl, int vals[8])
{
    uint32_t pos = 0;
    int prev[4] = {0, 0, 0, 0};
    unsigned n = 0;
    for (unsigned idx = 0; idx < 8U; ++idx) {
        int matched = -1;
        for (unsigned cat = 0; cat < 17U; ++cat) {
            unsigned len = tbl[cat].len;
            if (!len || pos + len > total_bits) continue;
            uint32_t acc = 0;
            for (unsigned b = 0; b < len; ++b) {
                uint32_t bi = pos + b;
                uint32_t bit = (out[bi >> 3] >> (bi & 7U)) & 1U;
                acc = (acc << 1) | bit;
            }
            if (acc == tbl[cat].word) {
                pos += len;
                int delta = 0;
                if (cat > 0U) {
                    if (pos + cat > total_bits) return n;
                    uint32_t v = 0;
                    for (unsigned b = 0; b < cat; ++b) {
                        uint32_t bi = pos + b;
                        uint32_t bit = (out[bi >> 3] >> (bi & 7U)) & 1U;
                        v = (v << 1) | bit;
                    }
                    pos += cat;
                    delta = (v >= (1U << (cat - 1U))) ? (int)v : -(int)(((1U << cat) - 1U) - v);
                }
                unsigned k = ((idx >> 1) & 1U) * 2U + (idx & 1U);
                prev[k] += delta;
                vals[idx] = prev[k];
                matched = (int)cat;
                n++;
                break;
            }
        }
        if (matched < 0) break;
    }
    return n;
}

static int encode(run_t *r, uint64_t src_pa, uint64_t dst_pa, volatile uint32_t *dst,
                  bool direct)
{
    const bool scope = r->scope_w != 0;
    const unsigned row = scope ? RCM_STRIDE*2U : ROW_BYTES, pitch = 2U*row;
    const unsigned fw = scope ? RCM_STRIDE : FEED_W, fh = scope ? SCOPE_ROWS : FEED_H;
    const unsigned w = scope ? r->scope_w : TW, h = scope ? g_scope_h : TH+4U;
    const uintptr_t prch = direct ? B2B1_PRCH : SRO1_PRCH;
    const uintptr_t m2p = direct ? B2B1_M2P : SRO1_M2P;
    const uintptr_t ak = direct ? B2B_AK : AKICK;
    const uintptr_t kick_reg = ak + 4;
    const uintptr_t pg = direct ? B2B_PG : SRO_PG;
    if (!scope || !g_scope_regs_loaded) {
        /* RCM clock words as 11dada8d0 writes them (called from 11d6f1fe8). */
        /* Run 31: 11dada8d0 writes 0, 1 or 3 to each word from its mode
         * fields. The stock encode of PS529393 reads +F8 0, +FC 3, +100 1,
         * +F4 0 (RCMR1=); +100 keeps one bit, so 3 reads 1. The test had
         * +FC 1. */
        put(RCM + 0xF8, 0); put(RCM + 0xFC, 3); put(RCM + 0x100, 1); put(RCM + 0xF4, 0);
        /* Parameters as 11dadae60 writes them: linear or PWL GM curve, zero predictors. */
        put(RCM + 0x1C, r->offset);
        if (r->gm) {
            uint32_t knots[5], slopes[6], gm_clip = 0;
            gm_pack_regs(r->gm, r->gm_mode, knots, slopes, &gm_clip);
            for (unsigned k = 0; k < 5; ++k) put(RCM + 0x20 + 4*k, knots[k]);
            for (unsigned k = 0; k < 6; ++k) put(RCM + 0x34 + 4*k, slopes[k]);
            put(RCM + 0x4C, gm_clip);
        } else {
            for (unsigned k = 0; k < 5; ++k) put(RCM + 0x20 + 4*k, 0);
            for (unsigned k = 0; k < 6; ++k) put(RCM + 0x34 + 4*k, 0);
            put(RCM + 0x4C, 0xFFFF);
        }
        for (unsigned k = 0; k < 4; ++k) put(RCM + 0x50 + 4*k, 0);
        for (unsigned k = 0; k < 17; ++k)
            put(RCM + 0x60 + 4*k, r->table[k].word | ((uint32_t)r->table[k].len << 16));
        put(RCM + 0xA4, r->huff_clip);
        put(RCM + 0x18, r->in_sft);
        if (r->gm) {
            uint32_t knots[5], slopes[6], gm_clip = 0;
            gm_pack_regs(r->gm, r->gm_mode, knots, slopes, &gm_clip);
            DSB();
            uint32_t rb_clip = lantern_mmio_read32(RCM + 0x4C);
            if (rb_clip != gm_clip) {
                lantern_log_printf("RCMSCOPE: GM reg +4C got=%x exp=%x (mode=%u)\n",
                    rb_clip, gm_clip, (unsigned)r->gm_mode);
                return 36;
            }
            for (unsigned k = 0; k < 5; ++k) {
                uint32_t rb = lantern_mmio_read32(RCM + 0x20 + k*4);
                if (rb != knots[k]) {
                    lantern_log_printf("RCMSCOPE: GM reg +%x got=%x exp=%x (mode=%u)\n",
                        0x20U + k*4U, rb, knots[k], (unsigned)r->gm_mode);
                    return 36;
                }
            }
            for (unsigned k = 0; k < 6; ++k) {
                uint32_t rb = lantern_mmio_read32(RCM + 0x34 + k*4);
                if (rb != slopes[k]) {
                    lantern_log_printf("RCMSCOPE: GM reg +%x got=%x exp=%x (mode=%u)\n",
                        0x34U + k*4U, rb, slopes[k], (unsigned)r->gm_mode);
                    return 36;
                }
            }
        }
        if (scope) g_scope_regs_loaded = true;
    }
    /* Encode window and destination as 11dadaba0 writes them. */
    put(RCM + 0xA8, r->scope_x); put(RCM + 0xB0, 0);
    put(RCM + 0xAC, w); put(RCM + 0xB4, h);
    put(RCM + 0xBC, (uint32_t)dst_pa); put(RCM + 0xC0, (uint32_t)(dst_pa >> 32) & 15U);
    lantern_mmio_write32(RCM + 0xEC, 0x1F);                         /* clear status */
    /* Names from the stock RCM dump (pool 11d9f0118): +E4 IRQ_STATUS,
     * +E8 IRQ_RAW, +EC IRQ_CLR, +F0 IRQ_EN. IRQ_STATUS is IRQ_RAW masked
     * by IRQ_EN, so with IRQ_EN 0 it never showed completion; poll both.
     * IRQ_EN 0x1C as in the stock encode (PS529393). The interrupt only
     * reaches the CPU through STATTOP +68 bit 15, which must stay clear
     * (refusal 2). */
    put(RCM + 0xF0, 0x1C);
    r->pre_e4 = rcm_irq();
    if (r->pre_e4 & 0x1FU) return 32; /* stale event after IRQ clear */
    /* Even rows on PRCH0, odd rows on PRCH1 (PS529382). */
    for (unsigned j = 0; j < 2U; ++j) {
        uintptr_t m = m2p + j*0x100UL, p = prch + j*0x100UL;
        uint64_t pa = src_pa + (uint64_t)j * row;
        put(m + 0x04, 1); put(m + 0x08, 3); put(m + 0x14, 0x00100000U); put(m + 0x18, 0);
        put(m + 0x1C, 0xFFFF); put(m + 0x20, 0); put(m + 0x24, 0x880);
        put(p + 0x04, 3); put(p + 0x08, 0); put(p + 0x0C, 0x203); put(p + 0x10, 0);
        put(p + 0x1C, 0);
        if (!remember(p + 0x40, (uint32_t)pa) || !remember(p + 0x44, (uint32_t)(pa >> 32)))
            return 21;
        reader_address(p + 0x40, pa);
        /* Runs 29 and 32: with B2B1's AKICK linked, the linkage moves each
         * reader through its bank addresses (PRSAA[0..3] +40, PRSAB[0..3]
         * +60); an empty one gives bus response 3. The replay's PRCH lines
         * are consistent with all eight equal, so point all at the buffer. */
        for (unsigned b = 1; b < 8U; ++b) {
            uintptr_t a = p + 0x40 + b*8U;
            if (!remember(a, (uint32_t)pa) || !remember(a + 4, (uint32_t)(pa >> 32)))
                return 21;
            reader_address(a, pa);
        }
        /* FW 11daa52a8..52b0 commits count last. */
        put(p + 0x80, pitch); put(p + 0x88, fw * 2U);
        put(p + 0x84, fh / 2U); put(p + 0x8C, 1);
        lantern_mmio_write32(p + 0x14, 0x111);
    }
    DSB();
    if (!scope) log_setup();
    /* Do not arm either reader or the encoder after a partial setup. */
    for (unsigned j = 0; j < 2; ++j) {
        uintptr_t p = prch + j*0x100UL;
        uint64_t pa = src_pa + j*row;
        for (unsigned bank = 0; bank < 8; ++bank) {
            uintptr_t addr = p + 0x40 + bank * 8U;
            if (lantern_mmio_read32(addr) != (uint32_t)pa ||
                lantern_mmio_read32(addr + 4) != (uint32_t)(pa >> 32)) return 21 + (int)j;
        }
        if ((src_pa & (PAIR_BYTES-1U)) ||
            lantern_mmio_read32(p + 0x80) != pitch || lantern_mmio_read32(p + 0x88) != fw*2U ||
            lantern_mmio_read32(p + 0x84) != fh/2U || lantern_mmio_read32(p + 0x8c) != 1 ||
            (lantern_mmio_read32(p + 0x14) & 0x110U)) return 21 + (int)j;
    }
    if (scope && (lantern_mmio_read32(RCM + 0xA8) != r->scope_x ||
                  lantern_mmio_read32(RCM + 0xAC) != w || lantern_mmio_read32(RCM + 0xB4) != h ||
                  lantern_mmio_read32(RCM + 0x18) != r->in_sft || lantern_mmio_read32(RCM + 0x1C))) return 35;
    if (lantern_mmio_read32(RCM + 0xBC) != (uint32_t)dst_pa ||
        lantern_mmio_read32(RCM + 0xC0) != (uint32_t)(dst_pa >> 32)) return 23;
    /* Encode mode as 11dada9d0(1), then the soft reset pulse of 11dada990. */
    put(RCM + 0x104, 2); put(RCM + 0x108, 1); put(RCM + 0x04, 0);
    lantern_mmio_write32(RCM + 0x00, 1);
    r->pg_before = lantern_mmio_read32(pg);
    int setup = r->pg_before == 2U ? configure_replay_path(scope) : 33;
    if (!setup && direct) setup = configure_wnr_input();
    if (!scope) log_setup();
    if (setup) {
        /* No reader started. Undo the RCM enable before releasing power. */
        stop_rcm(false);
        return setup;
    }
    lantern_mmio_write32(RCM + 0x0C, 1); (void)lantern_mmio_read32(RCM + 0x0C);
    lantern_mmio_write32(RCM + 0x0C, 0); (void)lantern_mmio_read32(RCM + 0x0C);

    if (!scope) lantern_log_printf("RCMTEST: %s readers start (%s)\n", r->name, direct ? "b2b1" : "sro1");
    sample_link(r->bmon_before, r->stat_before);
#ifndef LANTERN_HOST_TEST
    r->vhd_before[0] = lantern_mmio_read32(SRO1 + 0x30UL);
    r->vhd_before[1] = lantern_mmio_read32(B2B1 + 0x24UL);
    r->vhd_before[2] = lantern_mmio_read32(B2B1 + 0x84UL);
#endif
    r->pre_trigger = lantern_mmio_read32(RCM + 0x14);
    uint64_t t0 = lantern_cntvct();
    /* Match 11d4c2b84..2bec, then 11d4c2dd4. A TRG value of 3 on
     * the four channels alone did not deliver a frame (video run 13). */
    DSB();
    for (unsigned j = 0; j < 2U; ++j) {
        lantern_mmio_write32(prch + j*0x100UL, 1);
        if (!direct) lantern_mmio_write32(m2p + j*0x100UL, 1);
    }
    if (direct)
        for (unsigned j = 0; j < 2U; ++j) lantern_mmio_write32(m2p + j*0x100UL, 1);
    DSB();
#ifndef LANTERN_HOST_TEST
    if (scope) {
        uint64_t wait_end = lantern_cntvct() + S5II_TICKS_PER_MS / 10U;
        while (lantern_cntvct() < wait_end) {
            if ((lantern_mmio_read32(prch) & 3U) == 3U &&
                (lantern_mmio_read32(prch + 0x100UL) & 3U) == 3U &&
                (lantern_mmio_read32(m2p) & 3U) == 3U &&
                (lantern_mmio_read32(m2p + 0x100UL) & 3U) == 3U)
                break;
        }
    }
#endif
    r->pg_armed = lantern_mmio_read32(pg);
    if (lantern_mmio_read32(kick_reg) == 2) {
        r->kick_sent = true;
        lantern_mmio_write32(kick_reg, 1);
        DSB();
        r->ak_start = lantern_mmio_read32(kick_reg);
        r->pg_kick = lantern_mmio_read32(pg);
    }

    r->early[0] = lantern_mmio_read32(prch);
    r->early[1] = lantern_mmio_read32(m2p);
    r->early[2] = lantern_mmio_read32(RCM);
    if (scope && r->kick_sent && g_scope_idle) {
        void (*idle)(void *) = g_scope_idle;
        g_scope_idle = NULL;
        idle(g_scope_idle_ctx);
    }
    uint64_t deadline = t0 + (uint64_t)POLL_MS * S5II_TICKS_PER_MS;
    uint64_t t1 = t0;
    do {
        ++r->polls;
        r->e4 = rcm_irq();
        t1 = lantern_cntvct();
        uint32_t st = lantern_mmio_read32(RCM + 0x14), bits = lantern_mmio_read32(RCM + 0xD4);
        uint32_t reader = (lantern_mmio_read32(prch + 0x14) & 0x111U) |
                          ((lantern_mmio_read32(prch + 0x114) & 0x111U) << 16);
        uint32_t kick = lantern_mmio_read32(kick_reg);
        if (r->tl_n < 8 && (!r->tl_n || st != r->tl_st[r->tl_n-1] || bits != r->tl_bits[r->tl_n-1] ||
                            r->e4 != r->tl_e4[r->tl_n-1] || reader != r->tl_reader[r->tl_n-1] ||
                            kick != r->tl_kick[r->tl_n-1])) {
            r->tl_reader[r->tl_n] = reader;
            r->tl_kick[r->tl_n] = kick;
            r->tl_us[r->tl_n] = (uint32_t)((t1 - t0) / (S5II_TICKS_PER_MS / 1000U));
            r->tl_st[r->tl_n] = st; r->tl_bits[r->tl_n] = bits; r->tl_e4[r->tl_n++] = r->e4;
        }
        /* Run 16 had a PRCH1 bus fault on the first poll. Preserve
         * which reader failed even if its flag subsequently clears. */
        if (reader & 0x01100110U) {
            r->reader_error = (reader & 0x110U ? 1U : 0U) | (reader & 0x01100000U ? 2U : 0U);
            break;
        }
        /* Successful live frames assert raw bit 0. Wait for both memory
         * channels as well, even if the encoder finishes its window first. */
        bool complete = (r->e4 & 1U) && reader == 0x00010001U;
        if (complete && !st && bits) { r->done = 1; break; }
        /* The still snapshot has AKICK stopped while both readers remain
         * armed. If the run-17 stall recurs, advance only that teardown
         * step and continue observing RCM without issuing a second start. */
        if (!scope && r->kick_sent && !r->release_us && kick == 3 && st == 1 && !bits && !r->e4 &&
            reader == 0x00010001U && t1 - t0 >= 8ULL*S5II_TICKS_PER_MS &&
            !lantern_mmio_read32(prch + 0x18) && !lantern_mmio_read32(prch + 0x118) &&
            !lantern_mmio_read32(RCM + 0xDC) && !lantern_mmio_read32(RCM + 0xE0)) {
            r->release_us = (uint32_t)((t1 - t0) / (S5II_TICKS_PER_MS / 1000U));
            lantern_mmio_write32(kick_reg, 2);
            DSB();
            r->release_trg = lantern_mmio_read32(kick_reg);
            continue;
        }
        /* Capture sub-tick transitions for this tiny tile. On scope streams,
         * sleep in coarse chunks (up to 4 ms) until ~4 ms before the measured
         * stripe EMA, then poll tightly so tick quantization and scheduler
         * wakeups do not burn ms per frame. */
        if (scope) {
            uint32_t us_now = (uint32_t)((t1 - t0) / (S5II_TICKS_PER_MS / 1000U));
            unsigned side = (r->scope_x == g_scope_first_x) ? 0U : 1U;
            uint32_t ema = g_scope_ema_us[side];
            uint32_t sleep_until = ema > 4000U ? (ema - 4000U) : 2000U;
            if (us_now < sleep_until) {
                uint32_t rem_ms = (sleep_until - us_now) / 1000U;
                if (rem_ms > 4U) rem_ms = 4U;
                if (rem_ms < 1U) rem_ms = 1U;
                kern_raw_keepalive_tick();
                kern_sleep_ms(rem_ms);
            }
        } else if (r->polls >= 128 || t1 - t0 >= S5II_TICKS_PER_MS / 4U) {
            kern_sleep_ms(1);
        }
    } while (lantern_cntvct() < deadline);
    r->us = (uint32_t)((t1 - t0) / (S5II_TICKS_PER_MS / 1000U));
    if (scope && r->done) {
        unsigned side = (r->scope_x == g_scope_first_x) ? 0U : 1U;
        uint32_t prev = g_scope_ema_us[side];
        if (!prev) {
            g_scope_ema_us[side] = r->us;
        } else if (r->us <= prev + 4000U) {
            g_scope_ema_us[side] = (prev * 7U + r->us) / 8U;
        }
    }
    if (!scope && r->done) kern_sleep_ms(2);
#ifdef LANTERN_HOST_TEST
    if (!scope && r->done) dst[0] = 0; /* simulated DMA payload */
#endif
    r->status = lantern_mmio_read32(RCM + 0x14);
    r->bits = lantern_mmio_read32(RCM + 0xD4);
    r->axi_dc = lantern_mmio_read32(RCM + 0xDC);
    r->axi_e0 = lantern_mmio_read32(RCM + 0xE0);
    r->e4 = rcm_irq();
    if (!scope || !r->done) {
        for (unsigned k = 0; k < RCM_DUMP_WORDS; ++k) r->regs[k] = lantern_mmio_read32(RCM + 4U*k);
        for (unsigned j = 0; j < 2U; ++j) {
            r->bank[j] = lantern_mmio_read32(prch + j*0x100UL + 0x20);
            r->prch_trg[j] = lantern_mmio_read32(prch + j*0x100UL);
            r->prch_flg[j] = lantern_mmio_read32(prch + j*0x100UL + 0x14);
            r->m2p_trg[j] = lantern_mmio_read32(m2p + j*0x100UL);
        }

        sample_link(r->bmon_after, r->stat_after);
#ifndef LANTERN_HOST_TEST
        r->vhd_after[0] = lantern_mmio_read32(SRO1 + 0x30UL);
        r->vhd_after[1] = lantern_mmio_read32(B2B1 + 0x24UL);
        r->vhd_after[2] = lantern_mmio_read32(B2B1 + 0x84UL);
#endif
        r->pg_end = lantern_mmio_read32(pg);
        r->ak_end = lantern_mmio_read32(kick_reg);
        r->ak_link = lantern_mmio_read32(ak + 0x400);
        r->ak_lines = lantern_mmio_read32(ak + 0x404);
        r->ak_queue = lantern_mmio_read32(ak + 0x418);
        r->sro_monitor[0] = lantern_mmio_read32(SRO1 + 0x20);
        r->sro_monitor[1] = lantern_mmio_read32(SRO1 + 0x24);
        r->sro_monitor[2] = lantern_mmio_read32(SRO1 + 0xa4);
        for (unsigned j=0; j<2; ++j) r->bus[j] = lantern_mmio_read32(prch + j*0x100UL + 0x18);
    } else {
        r->prch_flg[0] = lantern_mmio_read32(prch + 0x14);
        r->prch_flg[1] = lantern_mmio_read32(prch + 0x114);
    }
    /* Run 22: the data never left SRO1 (B2B1 and STAT monitors unmoved).
     * Keep SRO1's processing registers, read before anything is stopped,
     * to compare stage by stage with the stock replay (RCMREGS SROR=). */
    if (!scope && !g_sro_taken) { kern_rcm_sro_read(g_sro_end); g_sro_taken = true; }
    if (!scope && !g_k9_taken[1]) {
        kern_rcm_k9_read(1, g_k9[1]); kern_rcm_k9_read(0, g_k9[2]);
        kern_rcm_b2b_read(1, g_b2b_end);
        g_k9_taken[1] = g_k9_taken[2] = true;
    }
    /* Stop linkage before tearing down its two reader pairs. */
    if (r->kick_sent && r->ak_end != 2) {
        lantern_mmio_write32(kick_reg, 2);
        DSB();
    }
    r->ak_stop = lantern_mmio_read32(kick_reg);
    /* Stock teardown stops the local PG after AKICK (11d41b63c,
     * 11d4c7330). PG stop is a zero write, unlike a reader stop. */
    if (r->kick_sent && (lantern_mmio_read32(pg) & 1U)) {
        lantern_mmio_write32(pg, 0);
        DSB();
    }
    /* Stop readers, abort an unfinished encode, then the stop path of 11d795a50. */
    for (unsigned j = 0; j < 2U; ++j) lantern_mmio_write32(prch + j*0x100UL, 2);
    for (unsigned j = 0; j < 2U; ++j) lantern_mmio_write32(m2p + j*0x100UL, 2);
    DSB();
#ifndef LANTERN_HOST_TEST
    {
        uint64_t stop_end = lantern_cntvct() + S5II_TICKS_PER_MS;
        while (lantern_cntvct() < stop_end) {
            if ((lantern_mmio_read32(prch) & 3U) == 2U &&
                (lantern_mmio_read32(prch + 0x100UL) & 3U) == 2U &&
                (lantern_mmio_read32(m2p) & 3U) == 2U &&
                (lantern_mmio_read32(m2p + 0x100UL) & 3U) == 2U)
                break;
        }
    }
#endif
    if (r->reader_error) {
        /* Match FW 11d4c7fa8 teardown: drop PRCHPAEN before clearing flags or re-arming. */
        for (unsigned j = 0; j < 2U; ++j) lantern_mmio_write32(prch + j*0x100UL + 0x8C, 0);
        DSB();
    }
    stop_rcm(r->done);
    r->pg_stop = lantern_mmio_read32(pg);
    for (unsigned j = 0; j < 2U; ++j) lantern_mmio_write32(prch + j*0x100UL + 0x14, 0x111);

    uint32_t used = (uint32_t)(((uint64_t)r->bits + 255U) / 256U * 32U);
    for (unsigned i = 0; !scope && i < (DST_BYTES + GUARD)/4U; ++i) {
        if (dst[i] == FILL) continue;
        ++r->changed;
        if (i*4U >= used || i*4U >= DST_BYTES) ++r->guard_bad;
    }
    /* A status transition alone is insufficient to try a second DMA. */
    if (r->status || r->reader_error || !(r->e4 & 1U) || r->pg_stop != 2U ||
        !r->kick_sent || r->ak_stop != 2 || r->bus[0] || r->bus[1] ||
        (!scope && (!r->bits || used > DST_BYTES || !r->changed)) || r->guard_bad ||
        r->axi_dc || r->axi_e0 || (r->prch_flg[0] & 0x110) || (r->prch_flg[1] & 0x110))
        r->done = 0;
    if (scope && r->done) {
        unsigned min_bpp = r->table == k_bounded_hi ? 5U : r->table[0].len;
        if (r->bits < min_bpp*w*h || r->bits > 16U*w*h) {
            r->done = 0;
            /* Only retry an impossible length after *clean* completion and
             * teardown. Never retry a timeout, AXI error, or guard violation. */
            if (r->prch_flg[0] == 1 && r->prch_flg[1] == 1) return -11;
        }
    }
    if (!scope) lantern_log_printf("RCMTEST: %s done=%u bits=%u status=%08x e4=%08x us=%u\n", r->name, r->done,
                       r->bits, r->status, r->e4, r->us);
    return 0;
}

/* The offset is added at sensor precision and saturated before the shift.
 * Padding rows go through the same transform. */
static inline int rcm_sample_ex(const run_t *r, unsigned v, bool gm_round)
{
    v += r->offset;
    unsigned sat = v > 65535U ? 65535U : v;
    if (r->gm) {
        if (r->gm_mode == 1U || r->gm_mode == 2U) {
            unsigned k = 0;
            while (k < 5U && sat >= ((uint32_t)r->gm->x[k] << 4)) ++k;
            unsigned s = r->gm->slope[k];
            uint32_t dx = sat - (k ? ((uint32_t)r->gm->x[k - 1U] << 4) : 0U);
            uint32_t y16 = (k ? ((uint32_t)r->gm->y[k - 1U] << 4) : 0U)
                         + ((dx + (s && gm_round ? (1U << (s - 1U)) : 0U)) >> s);
            uint32_t c16 = ((uint32_t)r->gm->clip << 4) | 0xFU;
            if (y16 > c16) y16 = c16;
            return (int)(y16 >> 4);
        }
        return (int)s5rv_gm_eval16(sat, r->gm, gm_round);
    }
    return (int)(sat >> r->in_sft);
}

static bool check_tile_pass(run_t *r, const uint16_t *src, const uint8_t *out, bool gm_round, bool log_mismatch)
{
    unsigned width = r->scope_w ? r->scope_w : TW;
    unsigned stride = r->scope_w ? RCM_STRIDE : TW;
    unsigned rows = r->scope_w ? g_scope_h : TH;
    unsigned height = r->scope_w ? g_scope_h : TH + 4;
    unsigned bit = 0, pending = 0, acc = 0;
    bool same = true;
    uint8_t rev[256];
    for (unsigned i = 0; i < 256; ++i) {
        unsigned v = ((i & 0x55U)<<1) | ((i & 0xAAU)>>1);
        v = ((v & 0x33U)<<2) | ((v & 0xCCU)>>2);
        rev[i] = (uint8_t)((v<<4) | (v>>4));
    }
    for (unsigned y = 0; y < height; y += 2) {
        if (r->scope_w && !(y & 31)) kern_raw_keepalive_tick();
        int prev[4] = {0};
        if (y)
            for (unsigned k = 0; k < 4; ++k)
                prev[k] = rcm_sample_ex(r, y <= rows ? src[(y-2+k%2)*stride + k/2] : 0, gm_round);
        for (unsigned x = 0; x < width; ++x) {
            for (unsigned j = 0; j < 2; ++j) {
                unsigned k = (x & 1)*2+j;
                int v = rcm_sample_ex(r, y < rows ? src[(y+j)*stride+x] : 0, gm_round);
                if (r->scope_w && v > (int)r->huff_clip) return false;
                int delta = v - prev[k];
                prev[k] = v;
                unsigned mag = (unsigned)(delta < 0 ? -delta : delta);
                unsigned cat = mag ? 32U - (unsigned)__builtin_clz(mag) : 0;
                code_t prefix = r->table[cat];
                unsigned value = delta < 0 ? (1U << cat) - 1U - mag : mag;
                unsigned code = ((unsigned)prefix.word << cat) | value;
                pending += prefix.len + cat;
                acc = (acc << (prefix.len + cat)) | code;
                while (pending >= 8) {
                    pending -= 8;
                    if (bit + 8 > r->bits || rev[out[bit/8]] != (uint8_t)(acc >> pending)) {
                        if (r->scope_w) {
                            if (log_mismatch)
                                lantern_log_printf("RCMSCOPE: mismatch x=%u y=%u bit=%u v=%d gm_round=%u\n",
                                                   x, y+j, bit, v, (unsigned)gm_round);
                            return false;
                        }
                        same = false;
                    }
                    bit += 8;
                }
            }
        }
    }
    r->reference_bits = bit + pending;
    return same && r->bits == bit + pending &&
        (!pending || (rev[out[bit/8]] >> (8-pending)) == (int)(acc & ((1U<<pending)-1)));
}

/* Independent reference for the tile and first full sensor frame only.
 * V8 sends codewords MSB first, filling each output byte from bit zero. */
static void check_tile(run_t *r, const uint16_t *src, const uint8_t *out)
{
    if (!r->done || !r->bits) return;
    r->exact = check_tile_pass(r, src, out, true, r->gm == NULL);
    if (!r->exact && r->gm) {
        if (check_tile_pass(r, src, out, false, true)) {
            lantern_log_printf("RCMSCOPE: GM hardware matched truncating shift (bits=%u)\n", r->bits);
            /* Scope files carry the rounded transfer function. Do not
             * publish a different curve under the same profile ID. */
            if (!r->scope_w) r->exact = 1;
        }
    }
}

static void fill_source(volatile uint16_t *s)
{
    uint32_t lcg = 0x2545F491U;
    for (unsigned y = 0; y < TH; ++y)
        for (unsigned x = 0; x < TW; ++x) {
            lcg = lcg * 1664525U + 1013904223U;
            uint32_t v = 900U + ((x >> 3) * 37U + (y >> 1) * 53U) % 1800U +
                         (x & 1U) * 220U + (y & 1U) * 140U + (lcg >> 26);
            if (x >= 448U) v = (lcg >> 20);                  /* full-range noise */
            s[y*TW + x] = (uint16_t)((v & 0xFFFU) << 4);
        }
}

static int test_ready(char *detail, size_t cap)
{
    if (!kern_os_is_visible()) return -16;
    if (kern_movie_active() || kern_sensor_trace_active() || kern_rcm_trace_active() ||
        kern_memsurvey_active()) {
        snprintf(detail, cap, "Stop movie, traces or survey first");
        return -16;
    }
    if (!anchors()) {
        snprintf(detail, cap, "RCM test unavailable on this firmware");
        return -22;
    }
    return 0;
}

int kern_rcm_live_test(char *detail, size_t cap)
{
    int ready = test_ready(detail, cap);
    if (ready) return ready;
#ifdef LANTERN_HOST_TEST
    snprintf(detail, cap, "Live RCM needs camera");
    return -22;
#else
    static unsigned live_seq;
    unsigned seq = live_seq++ % 9U + 1U;
    size_t n = tprintf(0, "SCHEMA=rcmlive-v1\nFW_ID=%s\n", LANTERN_FW_ID_STR);
    g_sro0_taken = g_b2b0_taken = false;
    g_full_bytes0 = g_full_bytes3 = 0;
    lantern_dc_civac_range(LIVE_BASE, LIVE_DST_BYTES);
    DSB();
    unsigned valid = 0;
    for (unsigned w = 0; w < LIVE_WINDOWS; ++w) {
        uintptr_t va = LIVE_BASE + w * LIVE_SLOT_BYTES;
        n = probe_live_rcm(n, va, (volatile uint32_t *)(va + LANTERN_UNCACHED_DELTA), w);
        if (!g_live_done[w]) break;
        ++valid;
    }
    if (valid == LIVE_WINDOWS) n = probe_live_full(n);
    if (g_sro0_taken && kern_rcm_sro_format(g_sro_txt, sizeof(g_sro_txt), "SRO0L", g_sro0_live))
        n = tprintf(n, "%s", g_sro_txt);
    if (g_b2b0_taken && n < sizeof(g_txt)) {
        size_t k = kern_rcm_b2b_format(g_txt + n, sizeof(g_txt) - n, "B2B0L", g_b2b0_live);
        if (k) n += k;
    }
    char path[64], name[32];
    int rc = 0;
    const struct { const char *name; uintptr_t va; uint32_t bytes; } files[] = {
        { "RCMLIVE", LIVE_BASE, valid * LIVE_SLOT_BYTES },
        { "RCMFULL", LANTERN_FRAME_POOL_BASE, g_full_bytes0 },
        { "RCM14", LANTERN_FRAME_POOL_BASE + FULL_SLOT_BYTES, g_full_bytes3 }
    };
    for (unsigned i = 0; !rc && i < sizeof(files)/sizeof(files[0]); ++i) {
        if (!files[i].bytes) continue;
        snprintf(name, sizeof(name), "\\DATA\\%s%u.BIN", files[i].name, seq);
        lantern_dc_ivac_range(files[i].va, files[i].bytes);
        DSB();
        rc = kern_broker_file_write(name, (const void *)files[i].va, files[i].bytes, path, sizeof(path));
    }
    snprintf(name, sizeof(name), "\\DATA\\RCMLIVE%u.TXT", seq);
    n = tprintf(n, "SAVED windows=%u frame0=%u frame3=%u rc=%d\n", valid, g_full_bytes0, g_full_bytes3, rc);
    if (n < sizeof(g_txt)) memset(g_txt+n, '\n', sizeof(g_txt)-n);
    int rc2 = kern_broker_file_write(name, g_txt, sizeof(g_txt), path, sizeof(path));
    if (rc || rc2) snprintf(detail, cap, "Live RCM save error %d", rc ? rc : rc2);
    else snprintf(detail, cap, "RCMLIVE%u: %u/8 windows, %u/2 full saved", seq, valid,
                  (unsigned)(g_full_bytes0 != 0) + (unsigned)(g_full_bytes3 != 0));
    return rc ? rc : rc2;
#endif
}

/* Keep the same hardware reservations across both stripes and repeated frames.
 * Both callers run synchronously in the foreground RAW task. */
typedef struct {
    bool held, powered, clock_set, b_held, down_set, k5_held, k9_held, k9_rst;
    uint32_t old_clock, old_bclock, id, bid, k5_id, k9_id, before;
} replay_lease_t;
static replay_lease_t lease;

static int replay_begin(bool direct, bool scope, size_t *len)
{
    size_t n = *len;
    int busy = 0;
    g_nsaved = g_nlog = 0;
    g_sro_taken = false;
    g_pg0_on = false;
    memset(g_pz_on, 0, sizeof(g_pz_on));
    memset(g_k9_taken, 0, sizeof(g_k9_taken));
    const uint32_t id = lantern_mmio_read32(FW_SRO_IDS + 4U);
    uint32_t q[16] = {0};
    int qrc = res_query(id, q);
    const uint32_t before = lantern_mmio_read32(SRO1_REF);
    n = tprintf(n, "RESOURCE sro1 id=%08x state=%u,%d\nISP=idle mask=%x ref=%u clock=%08x\n",
                id, q[3], qrc, REPLAY_MASK, before, lantern_mmio_read32(SRO_CLOCK));
    uint32_t refs[RCM_ISP_REF_COUNT];
    if (kern_rcm_isp_refs(refs)) {
        n = tprintf(n, "ISP_REFS=idle");
        for (unsigned i = 0; i < RCM_ISP_REF_COUNT; ++i) n = tprintf(n, " %u", refs[i]);
        n = tprintf(n, "\n");
    }
    bool held = false, powered = false, clock_set = false;
    uint32_t old_clock = 0, old_bclock = 0;
    const uint32_t bid = lantern_mmio_read32(FW_B2B_IDS + 4U);
    uint32_t bq[16] = {0};
    bool b_held = false;
    int bqrc = res_query(bid, bq);
    n = tprintf(n, "RESOURCE b2b1 id=%08x state=%u,%d refs=%u,%u clock=%08x\n",
                bid,bq[3],bqrc,lantern_mmio_read32(B2B1_REF),lantern_mmio_read32(PD8_REF),
                lantern_mmio_read32(B2B_CLOCK));
    if (qrc || q[3] != 16 || before) busy = 7;
    if (!busy && (bqrc || bq[3] != 16 || lantern_mmio_read32(B2B1_REF) ||
                  lantern_mmio_read32(PD8_REF) || lantern_mmio_read32(K5U1_REF) ||
                  lantern_mmio_read32(K9U1_REF))) busy = 16;
    if (!busy) busy = chain_busy();
    if (!busy) {
        held = res_enable(id) == 0;
        if (!held || res_query(id, q) || q[3] != 15 || lantern_mmio_read32(SRO1_REF)) busy = 8;
    }
    if (!busy) {
        b_held = res_enable(bid) == 0;
        if (!b_held || res_query(bid, bq) || bq[3] != 15 || lantern_mmio_read32(SRO1_REF) ||
            lantern_mmio_read32(B2B1_REF) || lantern_mmio_read32(PD8_REF)) busy = 17;
    }
    if (!busy) {
        lantern_log_printf("RCMTEST: SRO1+B2B1 reserved, requesting ISP power mask %x\n", REPLAY_MASK);
        replay_power(true);
        powered = true;
        DSB();
        uint32_t ref = lantern_mmio_read32(SRO1_REF);
        n = tprintf(n, "ISP=on ref=%u clock=%08x resource=%u\n",
                    ref, lantern_mmio_read32(SRO_CLOCK), q[3]);
        n = tprintf(n, "B2B=on refs=%u,%u clock=%08x resource=%u\n",
                    lantern_mmio_read32(B2B1_REF),lantern_mmio_read32(PD8_REF),
                    lantern_mmio_read32(B2B_CLOCK),bq[3]);
        /* Local gates of the two downstream nodes, read only. */
        n = tprintf(n, "DOWN=on refs=%u,%u k5u1 a40:%08x a44:%08x 804:%08x k9u1 80c:%08x\n",
                    lantern_mmio_read32(K5U1_REF), lantern_mmio_read32(K9U1_REF),
                    lantern_mmio_read32(K5U1 + 0xA40), lantern_mmio_read32(K5U1 + 0xA44),
                    lantern_mmio_read32(K5U1 + 0x804), lantern_mmio_read32(K9U1 + 0x80C));
        if (ref != 1 || lantern_mmio_read32(B2B1_REF) != 1 || lantern_mmio_read32(PD8_REF) != 1 ||
            lantern_mmio_read32(K5U1_REF) != 1 || lantern_mmio_read32(K9U1_REF) != 1)
            busy = 9;
    }
    /* Open the two downstream clocks like the plan's clock drivers. Kind 5
     * (11da655a0): key 0x331f3 at +a44, gates at +a40, then +804. Kind 9
     * (11da8fa40): +80c. Values from the stock replay (PS529389 DOWN1).
     * Only from the idle all-zero state; closed again before power off. */
    bool down_set = false, k5_held = false, k9_held = false, k9_rst = false;
    const uint32_t k5_id = lantern_mmio_read32(FW_B2B_IDS + 0x14UL), k9_id = lantern_mmio_read32(FW_B2B_IDS + 0x8CUL);
    if (!busy) {
        if (lantern_mmio_read32(K5U1 + 0xA40) || lantern_mmio_read32(K5U1 + 0x804) ||
            lantern_mmio_read32(K9U1 + 0x80C)) busy = 27;
    }
    if (!busy) {
        down_set = true;
        lantern_mmio_write32(K5U1 + 0xA44, 0x331F3U);
        lantern_mmio_write32(K5U1 + 0xA40, 0x00011020U);
        lantern_mmio_write32(K5U1 + 0x804, 0x11U);
        lantern_mmio_write32(K9U1 + 0x80C, 1U);
        DSB();
        n = tprintf(n, "DOWN=open k5u1 a40:%08x a44:%08x 804:%08x k9u1 80c:%08x 808:%08x u0_808:%08x\n",
                    lantern_mmio_read32(K5U1 + 0xA40), lantern_mmio_read32(K5U1 + 0xA44),
                    lantern_mmio_read32(K5U1 + 0x804), lantern_mmio_read32(K9U1 + 0x80C),
                    lantern_mmio_read32(K9U1 + 0x808), lantern_mmio_read32(0x16240808UL));
        /* Run 21: kind 5 held its gates, kind 9 +80c read 0. The plan
         * reserves both nodes' job resources (tables 1178ab540 and
         * 1178ab5b8, unit 1) before their clocks; retry kind 9 that way. */
        if (lantern_mmio_read32(K9U1 + 0x80C) != 1U && k5_id == 0x010000C8U && k9_id == 0x0100011CU) {
            uint32_t rq[16] = {0}, s5 = 0, s9 = 0;
            if (!res_query(k5_id, rq)) s5 = rq[3];
            memset(rq, 0, sizeof(rq));
            if (!res_query(k9_id, rq)) s9 = rq[3];
            if (s5 == 16) k5_held = res_enable(k5_id) == 0;
            if (s9 == 16) k9_held = res_enable(k9_id) == 0;
            lantern_mmio_write32(K9U1 + 0x80C, 1U);
            DSB();
            n = tprintf(n, "DOWN=retry k5=%u,%u k9=%u,%u k9u1 80c:%08x 808:%08x\n", s5, k5_held, s9, k9_held,
                        lantern_mmio_read32(K9U1 + 0x80C), lantern_mmio_read32(K9U1 + 0x808));
        }
        /* Run 26: unit 1 reads +800 = 1, the replay and live unit 0 read 0.
         * The plan pulses +800 (11da8e850 writes 1 only when no unit up to
         * this one reads state 3, then 11da8e790 writes 0): a soft reset.
         * Release it as 11da8e790 does, then open the gate again. */
        uint32_t rst_before = lantern_mmio_read32(K9U1 + 0x800);
        if (lantern_mmio_read32(K9U1 + 0x80C) != 1U && rst_before == 1U &&
            (lantern_mmio_read32(K9U1 + 0x808) & 3U) != 3U) {
            lantern_mmio_write32(K9U1 + 0x800, 0);
            DSB();
            k9_rst = true;
            lantern_mmio_write32(K9U1 + 0x80C, 1U);
            DSB();
        }
        n = tprintf(n, "DOWN=reset before=%x released=%u k9u1 800:%08x 804:%08x 808:%08x 80c:%08x\n", rst_before,
                    k9_rst, lantern_mmio_read32(K9U1 + 0x800), lantern_mmio_read32(K9U1 + 0x804),
                    lantern_mmio_read32(K9U1 + 0x808), lantern_mmio_read32(K9U1 + 0x80C));
        /* Run 25: kind 9 is a processing unit (trigger +800, state +808).
         * Record unit 1's registers here, read only, while powered. */
        kern_rcm_k9_read(1, g_k9[0]);
        g_k9_taken[0] = true;
        /* Kind 9 is optional for this tile: earlier runs had it closed. */
        if (lantern_mmio_read32(K5U1 + 0xA40) != 0x00011020U || lantern_mmio_read32(K5U1 + 0x804) != 0x11U)
            busy = 28;
    }
    if (!busy) {
        old_clock = lantern_mmio_read32(SRO1 + 4);
        old_bclock = lantern_mmio_read32(B2B1 + 4);
        lantern_mmio_write32(B2B1 + 4, 0);
        lantern_mmio_write32(SRO1 + 4, 0);
        clock_set = true;
        DSB();
        lantern_mmio_write32(SRO1_PRCH + 0x14, 0x111);
        lantern_mmio_write32(SRO1_PRCH + 0x114, 0x111);
#ifndef LANTERN_HOST_TEST
        if (scope) kern_sleep_ms(1);
#endif
        busy = chain_busy();
        if (!busy) {
            /* Prove bus access with a reversible pitch change on an idle
             * reader. A gated register bank can return all zeroes. */
            uintptr_t pitch = SRO1_PRCH + 0x980;
            uint32_t old = lantern_mmio_read32(pitch);
            uint32_t trial = old == 64 ? 128 : 64;
            lantern_mmio_write32(pitch, trial);
            DSB();
            uint32_t back = lantern_mmio_read32(pitch);
            lantern_mmio_write32(pitch, old);
            DSB();
            bool awake = back == trial && lantern_mmio_read32(pitch) == old;
#ifdef LANTERN_HOST_TEST
            if (g_host_rcm_no_wake) awake = false;
#endif
            n = tprintf(n, "WAKE awake=%u pitch=%x,%x,%x clkstp=%x prch=%x,%x m2p=%x,%x\n",
                        awake, old, trial, back, old_clock, lantern_mmio_read32(SRO1_PRCH),
                        lantern_mmio_read32(SRO1_PRCH+256), lantern_mmio_read32(SRO1_M2P),
                        lantern_mmio_read32(SRO1_M2P+256));
            if (!awake) busy = 10;
        }
    }
    if (!busy) busy = chain_busy();
    if (!busy) {
        n = tprintf(n, "B2B_IDLE ctl=%x,%x,%x irq=%x,%x prch=%x,%x\n",
                    lantern_mmio_read32(B2B1+8),lantern_mmio_read32(B2B1+12),lantern_mmio_read32(B2B1+0x44),
                    lantern_mmio_read32(B2B1+0x20),lantern_mmio_read32(B2B1+0x80),
                    lantern_mmio_read32(B2B1+0x3600),lantern_mmio_read32(B2B1+0x3700));
        uint32_t ctl[3] = {0x00200010U,0x300,0x11};
        bool learned = !scope && !direct && kern_rcm_b2b_route(ctl);
        if (direct) ctl[0] |= 1U;
        n = tprintf(n, "B2B_ROUTE=%s ctl=%08x,%08x,%08x\n",
                    direct ? "memory" : learned ? "still" : "live-reference",ctl[0],ctl[1],ctl[2]);
        uintptr_t pg = direct ? B2B_PG : SRO_PG;
        busy = b2b_busy();
        if (!busy) busy = configure_memory_pg(pg, scope);
        n = tprintf(n, "PG_SETUP route=%s rc=%d trg=%x ctl=%x pairs=%u width=%u vblank=%u hblank=%u gap=%u\n",
                    direct ? "b2b1" : "sro1", busy, lantern_mmio_read32(pg), lantern_mmio_read32(pg+4),
                    lantern_mmio_read32(pg+8), lantern_mmio_read32(pg+12), lantern_mmio_read32(pg+16),
                    lantern_mmio_read32(pg+20), lantern_mmio_read32(pg+24));
        if (!busy) busy = configure_b2b(ctl);
        if (!busy) {
            n = tprintf(n, "IQ_IDLE wnr=%x path=%x slp=%x ce=%x clk=%x flr=%x gate=%x\n",
                        lantern_mmio_read32(WNR1), lantern_mmio_read32(WNR1+0x30),
                        lantern_mmio_read32(WNR1+0x1c), lantern_mmio_read32(WNR1+0x20),
                        lantern_mmio_read32(WNR1+0x24), lantern_mmio_read32(FLR1),
                        lantern_mmio_read32(FLR1+0x44));
            busy = replay_path_check();
        }
    }
    if (!busy) {
        n = tprintf(n, "AK_IDLE trg=%x irq=%x link=%x rows=%u\n",
                    lantern_mmio_read32(AK_TRG), lantern_mmio_read32(AKICK + 0x10),
                    lantern_mmio_read32(AKICK + 0x400), lantern_mmio_read32(AKICK + 0x404));
        if (!direct) busy = configure_kick(scope);
        if (!busy) {
            n = tprintf(n, "B2B_AK_IDLE cnf=%x inten=%x lkcnf=%x lkvsz=%x delay=%x\n",
                        lantern_mmio_read32(B2B_AK + 4), lantern_mmio_read32(B2B_AK + 0x10),
                        lantern_mmio_read32(B2B_AK + 0x400), lantern_mmio_read32(B2B_AK + 0x404),
                        lantern_mmio_read32(B2B_AK + 0x408));
            busy = configure_b2b_kick(direct);
            n = tprintf(n, "B2B_AK_SET busy=%d cnf=%x lkcnf=%x lkvsz=%x delay=%x\n", busy,
                        lantern_mmio_read32(B2B_AK + 4), lantern_mmio_read32(B2B_AK + 0x400),
                        lantern_mmio_read32(B2B_AK + 0x404), lantern_mmio_read32(B2B_AK + 0x408));
        }
    }
    if (!busy) {
        n = tprintf(n, "PATH=%s\n", direct ? "b2b1-memory" : "sro1+b2b1");
        if (!direct) {
            put(SRO1 + 0x2C, 0);                                         /* VHD interrupt off */
            put(SRO1 + 0x10, 0x00100011U); put(SRO1 + 0x14, 0);
            put(SRO1 + 0x18, 0x300); put(SRO1 + 0x1C, 0); put(SRO1 + 0x28, 0);
            put(SRO1 + 0x4C, 0); put(SRO1 + 0x50, 0); put(SRO1 + 0x60, 1); put(SRO1 + 0xA0, 0);
            put(STAT + 0x38, 4); put(STAT + 0x3C, 4);
        }
        put(STAT + 0x48, 4); put(STAT + 0x4C, 4);
        put(STAT + 0x58, lantern_mmio_read32(STAT + 0x58) | (1U << 28));
        /* Run 24: SRO1 matched the stock replay apart from its stages and
         * nothing reached STAT. STATTOPCTL1 +0x0C reads 0x0005_0000 in both
         * replay stripes against 0x0001_0000 idle: the second 2-bit field
         * (bits 18-19, setter struct +0x34 at 11dab210c) is 1 there. */
        put(STAT + 0x0C, (lantern_mmio_read32(STAT + 0x0C) & ~0x000C0000U) | 0x00040000U);
        /* Run 23: the stock replay runs seven SRO1 stages; the test had all
         * stopped and nothing left SRO1. PGAIN0's settings already equal
         * the stock replay's (unity gains), only its trigger differs, so
         * start it alone: neutral for the samples. FSHD1 and FFC need
         * grid readers and stay stopped. Stopped again before cleanup. */
        uint32_t pg_before = lantern_mmio_read32(SRO1 + 0xB00);
        if (!direct && !busy && !(pg_before & 1U)) {
            lantern_mmio_write32(SRO1 + 0xB00, 1);
            DSB();
            g_pg0_on = true;
        }
        /* Run 34: B2B1's offset stages run in the replay; start them with
         * PZOFST 0 (no change to the samples), only from stopped. */
        for (unsigned k = 0; k < 3U && !busy; ++k) {
            uintptr_t st = B2B1 + g_pz_off[k];
            if (lantern_mmio_read32(st) & 1U) continue;
            put(st + 4, 0);
            DSB();
            lantern_mmio_write32(st, 1);
            DSB();
            g_pz_on[k] = true;
        }
        n = tprintf(n, "STAGE pzsft a1=%x a2r=%x d=%x ofst=%x,%x,%x\n", lantern_mmio_read32(B2B1 + 0x300),
                    lantern_mmio_read32(B2B1 + 0x1200), lantern_mmio_read32(B2B1 + 0x1C00),
                    lantern_mmio_read32(B2B1 + 0x304), lantern_mmio_read32(B2B1 + 0x1204),
                    lantern_mmio_read32(B2B1 + 0x1C04));
        n = tprintf(n, "STAGE pgain0 before=%x after=%x gains=%x,%x,%x,%x\n", pg_before,
                    lantern_mmio_read32(SRO1 + 0xB00), lantern_mmio_read32(SRO1 + 0xB04),
                    lantern_mmio_read32(SRO1 + 0xB08), lantern_mmio_read32(SRO1 + 0xB0C),
                    lantern_mmio_read32(SRO1 + 0xB10));
    }
    lease = (replay_lease_t){held, powered, clock_set, b_held, down_set, k5_held, k9_held,
                             k9_rst, old_clock, old_bclock, id, bid, k5_id, k9_id, before};
    *len = n;
    return busy;
}

static int replay_end(int busy, size_t *len)
{
    size_t n = *len;
    uint32_t q[16] = {0}, bq[16] = {0};
    int qrc, bqrc;
    for (unsigned k = 0; k < 3U; ++k)
        if (g_pz_on[k]) { lantern_mmio_write32(B2B1 + g_pz_off[k], 2); g_pz_on[k] = false; }
    DSB();
    n = tprintf(n, "STAGE pzsft stopped=%x,%x,%x\n", lantern_mmio_read32(B2B1 + 0x300),
                lantern_mmio_read32(B2B1 + 0x1200), lantern_mmio_read32(B2B1 + 0x1C00));
    if (g_pg0_on) {
        lantern_mmio_write32(SRO1 + 0xB00, 2);
        DSB();
        n = tprintf(n, "STAGE pgain0 stopped=%x\n", lantern_mmio_read32(SRO1 + 0xB00));
        g_pg0_on = false;
    }
    static const char *const k9tag[3] = {"K9OPEN1", "K9END1", "K9END0"};
    for (unsigned u = 0; u < 3U; ++u)
        if (g_k9_taken[u] && kern_rcm_k9_format(g_sro_txt, sizeof(g_sro_txt), k9tag[u], g_k9[u]))
            n = tprintf(n, "%s", g_sro_txt);
    if (g_k9_taken[1] && n < sizeof(g_txt)) {
        size_t k = kern_rcm_b2b_format(g_txt + n, sizeof(g_txt) - n, "B2BT", g_b2b_end);
        if (k) n += k;
    }
    if (g_sro_taken && kern_rcm_sro_format(g_sro_txt, sizeof(g_sro_txt), "SROT", g_sro_end))
        n = tprintf(n, "%s", g_sro_txt);
    restore_all();
    DSB();
    if (lease.clock_set) {
        lantern_mmio_write32(SRO1 + 4, lease.old_clock);
        lantern_mmio_write32(B2B1 + 4, lease.old_bclock);
        DSB();
    }
    if (lease.down_set) {
        if (lease.k9_rst) {   /* back into reset, as found */
            lantern_mmio_write32(K9U1 + 0x800, 1U);
            DSB();
        }
        lantern_mmio_write32(K9U1 + 0x80C, 0);
        lantern_mmio_write32(K5U1 + 0xA44, 0x331F3U);
        lantern_mmio_write32(K5U1 + 0xA40, 0);
        lantern_mmio_write32(K5U1 + 0x804, 0);
        DSB();
        n = tprintf(n, "DOWN=closed k5u1 a40:%08x 804:%08x k9u1 80c:%08x 800:%08x 808:%08x\n",
                    lantern_mmio_read32(K5U1 + 0xA40), lantern_mmio_read32(K5U1 + 0x804),
                    lantern_mmio_read32(K9U1 + 0x80C), lantern_mmio_read32(K9U1 + 0x800),
                    lantern_mmio_read32(K9U1 + 0x808));
    }
    if (lease.k9_held || lease.k5_held) {
        int r9 = lease.k9_held ? res_release(lease.k9_id) : 0, r5 = lease.k5_held ? res_release(lease.k5_id) : 0;
        n = tprintf(n, "DOWN=released rc=%d,%d\n", r5, r9);
        if (r5 || r9) busy = busy ? busy : 12;
    }
    if (lease.powered) {
        replay_power(false);
        DSB();
        uint32_t after = lantern_mmio_read32(SRO1_REF);
        n = tprintf(n, "ISP=off ref=%u clock=%08x\n", after, lantern_mmio_read32(SRO_CLOCK));
        n = tprintf(n, "B2B=off refs=%u,%u clock=%08x\n",
                    lantern_mmio_read32(B2B1_REF),lantern_mmio_read32(PD8_REF),lantern_mmio_read32(B2B_CLOCK));
        if (after != lease.before || lantern_mmio_read32(B2B1_REF) || lantern_mmio_read32(PD8_REF) ||
            lantern_mmio_read32(K5U1_REF) || lantern_mmio_read32(K9U1_REF)) busy = 11;
    }
    if (lease.b_held) {
        int urc = res_release(lease.bid);
        bqrc = res_query(lease.bid, bq);
        n = tprintf(n, "B2B_RELEASE rc=%d state=%u,%d\n", urc, bq[3], bqrc);
        if (urc || bqrc || bq[3] != 16) busy = 12;
    }
    if (lease.held) {
        int urc = res_release(lease.id);
        qrc = res_query(lease.id, q);
        n = tprintf(n, "RELEASE rc=%d state=%u,%d\n", urc, q[3], qrc);
        if (urc || qrc || q[3] != 16) busy = 12;
    }
    lantern_log_printf("RCMTEST: restored, held=%u powered=%u reason=%d\n", lease.held, lease.powered, busy);
    *len = n;
    return busy;
}

static bool scope_active;
static uint8_t g_scope_gm_mode; /* locked GM HW layout (0..3) after frame-0 preflight */

int kern_rcm_scope_open(unsigned height)
{
    char detail[80];
    if (height < 1080U || height > RCM_OG_HEIGHT || (height & 3U)) return -22;
    if (scope_active || test_ready(detail, sizeof(detail))) return -16;
    g_scope_h = height;
    g_scope_retries = 0;
    g_scope_profile = 2U;
    g_scope_regs_loaded = false;
    g_scope_gm_mode = 0U;
    g_scope_first_x = 0xFFFFU;
    g_scope_ema_us[0] = 0;
    g_scope_ema_us[1] = 0;
    size_t len = 0;
    int busy = replay_begin(false, true, &len);
    if (busy) return replay_end(busy, &len);
    scope_active = true;
    return 0;
}

int kern_rcm_scope_close(void)
{
    if (!scope_active) return 0;
    scope_active = false;
    g_scope_profile = 2U;
    g_scope_regs_loaded = false;
    size_t len = 0;
    return replay_end(0, &len);
}

void kern_rcm_scope_set_profile(uint8_t profile)
{
    uint8_t p = (profile == 3U || (profile >= 12U && profile <= 15U) ||
                 (profile >= 20U && profile <= 23U) ||
                 (profile >= 28U && profile <= 31U)) ? profile : 2U;
    if (g_scope_profile != p) {
        g_scope_profile = p;
        g_scope_regs_loaded = false;
    }
}

int kern_rcm_scope_stripe(const uint16_t *src, unsigned x, unsigned width,
                          uint8_t *dst, size_t capacity, uint32_t *bits, bool verify)
{
    if (!scope_active || !src || !dst || !bits || !width || width > RCM_STRIDE ||
        x > RCM_STRIDE-width || (width & 15U) || (x & 1U) ||
        (((uintptr_t)src | (uintptr_t)dst) & 4095U) || capacity < RCM_SLOT_FOR(g_scope_h) ||
        chain_busy() || b2b_busy() || lantern_mmio_read32(AK_TRG) != 2) return -16;
    if (g_scope_first_x == 0xFFFFU) g_scope_first_x = x;
    run_t r;
    volatile uint32_t *dma = (volatile uint32_t *)dma_pa((uintptr_t)dst);
#ifdef LANTERN_HOST_TEST
    dma = (volatile uint32_t *)dst;
#endif
    /* RCM shifts every 16-bit input right by four before prediction.
     * Even an uncropped feed at the 16-bit Bounded12 maximum fits. */
    unsigned guard = RCM_STRIDE * SCOPE_ROWS / 2U;
    int rc = 0;
    const bool is_gm = (g_scope_profile >= 12U);
    uint8_t gm_try = g_scope_gm_mode;
    const unsigned gm_probes = (verify && is_gm) ? 4U : 1U;
    for (unsigned probe = 0; probe < gm_probes; ++probe) {
        if (probe > 0U) {
            gm_try = (uint8_t)((g_scope_gm_mode + probe) & 3U);
            g_scope_regs_loaded = false;
        }
        const unsigned max_attempts = verify ? 4U : 2U;
        for (unsigned attempt = 0; attempt < max_attempts; ++attempt) {
            memset(&r, 0, sizeof(r));
            r.name = "scope";
            if (is_gm) {
                if (g_scope_profile >= 28U && g_scope_profile <= 31U) {
                    unsigned q = g_scope_profile - 28U;
                    r.table = (q == 3U) ? k_gm_tight : k_gm9;
                    r.gm = &s5rv_gm_curves_hi[q];
                } else if (g_scope_profile >= 20U && g_scope_profile <= 23U) {
                    unsigned q = g_scope_profile - 20U;
                    r.table = (q == 3U) ? k_gm_tight : k_gm9;
                    r.gm = &s5rv_gm_curves_v2[q];
                } else {
                    r.table = g_scope_profile >= 14U ? k_sparse : k_bounded;
                    r.gm = &s5rv_gm_curves[g_scope_profile-12U];
                }
                r.gm_mode = gm_try;
                r.huff_clip = r.gm->clip;
                r.in_sft = (gm_try == 1U || gm_try == 2U) ? 4U : 0U;
            } else {
                r.table = (g_scope_profile == 3U) ? k_bounded_hi : k_bounded;
                r.gm = NULL;
                r.gm_mode = 0U;
                r.huff_clip = 4095;
                r.in_sft = 4;
            }
            r.scope_w = width;
            r.scope_x = x;
            for (unsigned i = 0; i < 8; ++i) dma[guard+i] = FILL;
            DSB();
            rc = encode(&r, dma_pa((uintptr_t)src), dma_pa((uintptr_t)dst), dma, false);
            DSB();
            for (unsigned i = 0; i < 8; ++i) if (dma[guard+i] != FILL) rc = -5;
            if (rc || !r.done) {
                g_scope_regs_loaded = false;
                /* The next capture is armed into the other bank. This
                 * stripe still owns its source and has not reached the SSD.
                 * RAW429 reported 601 bits with both readers complete. */
                if (!verify && !attempt && rc == -11 && !chain_busy() && !b2b_busy() &&
                    lantern_mmio_read32(AK_TRG) == 2U) {
                    ++g_scope_retries;
                    lantern_log_printf("RCMSCOPE: retry short/invalid stripe x=%u w=%u bits=%u\n",
                                       x, width, r.bits);
                    continue;
                }
                if (verify && !rc && r.reader_error && attempt + 1U < max_attempts) {
                    lantern_log_printf("RCMSCOPE: retry %u/%u after reader fault err=%x "
                        "prch0(a=%x:%x,b=%x:%x,bnk=%x,br=%x) prch1(a=%x:%x,b=%x:%x,bnk=%x,br=%x) clk=%x\n",
                        attempt + 1U, max_attempts, r.reader_error,
                        lantern_mmio_read32(SRO1_PRCH + 0x44), lantern_mmio_read32(SRO1_PRCH + 0x40),
                        lantern_mmio_read32(SRO1_PRCH + 0x64), lantern_mmio_read32(SRO1_PRCH + 0x60),
                        r.bank[0], r.bus[0],
                        lantern_mmio_read32(SRO1_PRCH + 0x144), lantern_mmio_read32(SRO1_PRCH + 0x140),
                        lantern_mmio_read32(SRO1_PRCH + 0x164), lantern_mmio_read32(SRO1_PRCH + 0x160),
                        r.bank[1], r.bus[1], lantern_mmio_read32(SRO_CLOCK));
                    /* A cold-start PRCH1 br=3 fault latches inside SRO1 until PD5/SRO1+B2B1
                     * is power-cycled through Isp_PowerOff/Isp_PowerOn; bare encode() retries
                     * fail identically on the same lease. */
                    size_t rlen = 0;
                    int end_rc = replay_end(0, &rlen);
                    if (end_rc) {
                        scope_active = false;
                        rc = -5;
                        break;
                    }
#ifndef LANTERN_HOST_TEST
                    kern_sleep_ms(15);
#endif
                    rlen = 0;
                    int busy = replay_begin(false, true, &rlen);
                    if (busy) {
                        (void)replay_end(busy, &rlen);
                        scope_active = false;
                        rc = -5;
                        break;
                    }
                    continue;
                }
            }
            break;
        }
        if (rc == 36 && verify && is_gm && probe + 1U < gm_probes) continue;
        if (rc || !r.done || !verify) break;
        lantern_dc_ivac_range((uintptr_t)dst, ((r.bits+511U)/512U)*64U);
        DSB();
        check_tile(&r, src+x, dst);
        /* Modes 1 and 2 shift after companding and truncate to 12 bits.
         * They remain diagnostic only until they have their own format ID. */
        if (is_gm && (gm_try == 1U || gm_try == 2U)) r.exact = 0;
        if (r.exact) {
            if (is_gm) {
                g_scope_gm_mode = gm_try;
                lantern_log_printf("RCMSCOPE: GM mode=%u exact=1 bits=%u\n", (unsigned)gm_try, r.bits);
            }
            break;
        }
        if (is_gm) {
            int dv[8] = {-1,-1,-1,-1,-1,-1,-1,-1};
            unsigned dn = rcm_decode_first8(dst, r.bits, r.table, dv);
            lantern_log_printf("RCMSCOPE: GM probe mode=%u mismatch bits=%u in=%u,%u,%u,%u dec(%u)=%d,%d,%d,%d\n",
                (unsigned)gm_try, r.bits,
                (unsigned)(src+x)[0], (unsigned)(src+x+RCM_STRIDE)[0],
                (unsigned)(src+x)[1], (unsigned)(src+x+RCM_STRIDE)[1],
                dn, dv[0], dv[1], dv[2], dv[3]);
        }
    }
    /* If none of the 4 GM layouts matched bit-for-bit, run 3 fast unclipped
     * probes to record the exact hardware input->output transfer function. */
    if (!rc && r.done && verify && is_gm && !r.exact) {
        static const s5rv_gm_curve_t k_diags[3] = {
            {{0,0,0,0,0}, {0,0,0,0,0}, {0x01,0x01,0x01,0x01,0x01,0x01}, 0xFFFF},
            {{0,0,0,0,0}, {0,0,0,0,0}, {0x11,0x11,0x11,0x11,0x11,0x11}, 0xFFFF},
            {{512,1024,2048,4096,8192}, {100,200,300,400,500}, {0x02,0x02,0x02,0x02,0x02,0x02}, 0xFFFF},
        };
        for (unsigned d = 0; d < 3U; ++d) {
            run_t dr;
            memset(&dr, 0, sizeof(dr));
            dr.name = "scope";
            dr.table = k_bounded;
            dr.gm = &k_diags[d];
            dr.gm_mode = 4U;
            dr.huff_clip = 0xFFFF;
            dr.in_sft = 0U;
            dr.scope_w = width;
            dr.scope_x = x;
            g_scope_regs_loaded = false;
            int drc = encode(&dr, dma_pa((uintptr_t)src), dma_pa((uintptr_t)dst), dma, false);
            DSB();
            if (!drc && dr.bits >= 64U) {
                lantern_dc_ivac_range((uintptr_t)dst, 256U);
                DSB();
                int dv[8] = {-1,-1,-1,-1,-1,-1,-1,-1};
                unsigned dn = rcm_decode_first8(dst, dr.bits, dr.table, dv);
                lantern_log_printf("RCMSCOPE: GM diag=%u done=%u bits=%u in=%u,%u,%u,%u dec(%u)=%d,%d,%d,%d,%d,%d\n",
                    d, dr.done, dr.bits,
                    (unsigned)(src+x)[0], (unsigned)(src+x+RCM_STRIDE)[0],
                    (unsigned)(src+x)[1], (unsigned)(src+x+RCM_STRIDE)[1],
                    dn, dv[0], dv[1], dv[2], dv[3], dv[4], dv[5]);
            } else {
                lantern_log_printf("RCMSCOPE: GM diag=%u drc=%d done=%u bits=%u\n", d, drc, dr.done, dr.bits);
            }
        }
        g_scope_regs_loaded = false;
    }
    if (!rc && r.done && verify && !r.exact) rc = -5;
    if (verify || rc || !r.done)
        lantern_log_printf("RCMSCOPE: x=%u w=%u rc=%d done=%u bits=%u us=%u irq=%x readers=%x,%x exact=%u\n",
            x,width,rc,r.done,r.bits,r.us,r.e4,r.prch_flg[0],r.prch_flg[1],r.exact);
    if (rc || !r.done)
        lantern_log_printf("RCMSCOPE: fail h=%u src=%llx dst=%llx status=%x axi=%x,%x bus=%x,%x bank=%x,%x "
            "trg=%x,%x m2p=%x,%x ak=%x,%x pg=%x,%x polls=%u guard=%u\n",
            g_scope_h, (unsigned long long)dma_pa((uintptr_t)src), (unsigned long long)dma_pa((uintptr_t)dst),
            r.status, r.axi_dc, r.axi_e0, r.bus[0], r.bus[1], r.bank[0], r.bank[1],
            r.prch_trg[0], r.prch_trg[1], r.m2p_trg[0], r.m2p_trg[1], r.ak_start, r.ak_end,
            r.pg_kick, r.pg_end, r.polls, r.guard_bad);
    if (rc || !r.done) return -5;
    *bits = r.bits;
    return 0;
}

static int memory_test(char *detail, size_t cap, bool direct)
{
    int ready = test_ready(detail, cap);
    if (ready) return ready;
    size_t n = tprintf(0, "SCHEMA=rcmtest-v1\nFW_ID=%s\nTILE=%ux%u extra_rows=4\n",
                       LANTERN_FW_ID_STR, TW, TH);
    n = tprintf(n, "IDLE stat_clkstp=%08x stat_ctl2=%08x stat_sro1in=%08x,%08x stat_irq=%08x "
                   "sro1_clkstp=%08x\n",
                lantern_mmio_read32(STAT + 0x04), lantern_mmio_read32(STAT + 0x58),
                lantern_mmio_read32(STAT + 0x38), lantern_mmio_read32(STAT + 0x3C),
                lantern_mmio_read32(STAT + 0x68), lantern_mmio_read32(SRO1 + 0x04));
    /* Match the passive snapshot. Do not sweep interrupt flag offsets. */
    static const uint8_t stat_regs[] = {8,12,16,0x20,0x24,0x28,0x2c,0x30,0x34,0x38,0x3c,
                                        0x40,0x44,0x48,0x4c,0x58,0x5c,0x68};
    n = tprintf(n, "STAT_IDLE");
    for (unsigned k=0; k<sizeof(stat_regs); ++k)
        n = tprintf(n, " %02x:%08x", stat_regs[k], lantern_mmio_read32(STAT + stat_regs[k]));
    n = tprintf(n, "\n");
    lantern_log_printf("RCMTEST: %s", g_txt);
    uint8_t *block = lantern_kalloc(ALLOC_BYTES + PAIR_BYTES - 1U);
    if (!block) {
        snprintf(detail, cap, "RCM test: no memory");
        return -12;
    }
    uintptr_t base = ((uintptr_t)block + PAIR_BYTES - 1U) & ~(uintptr_t)(PAIR_BYTES-1U);
    lantern_dc_civac_range(base, ALLOC_BYTES);
    DSB();
#ifndef LANTERN_HOST_TEST
    uintptr_t cpu = base + LANTERN_UNCACHED_DELTA;
#else
    uintptr_t cpu = base;
#endif
    /* Initialize both output slots before reserving SRO1. A timeout can
     * skip slot 0, but the diagnostic still saves the whole fixed-size BIN. */
    volatile uint32_t *slots = (volatile uint32_t *)(cpu + HDR_BYTES + SRC_BYTES);
    for (unsigned i = 0; i < MAX_RUNS * (DST_BYTES + GUARD)/4U; ++i) slots[i] = FILL;
    volatile uint16_t *src = (volatile uint16_t *)(cpu + HDR_BYTES);
    fill_source(src);
    volatile uint16_t *feed = (volatile uint16_t *)(cpu + BLOCK);
    for (unsigned y = 0; y < FEED_H; ++y)
        for (unsigned x = 0; x < ROW_BYTES/2U; ++x)
            feed[y*(ROW_BYTES/2U)+x] = y < TH && x < TW ? src[y*TW+x] : 0;
    n = tprintf(n, "FEED=%ux%u stride=%u window=%ux%u first=bounded12\n",
                FEED_W, FEED_H, ROW_BYTES, TW, TH+4U);
    DSB();
#ifndef LANTERN_HOST_TEST
    n = tprintf(n, "IQ0 path=%x h=%08x v=%08x slp=%x ce=%x feed=%ux%u\n",
                lantern_mmio_read32(WNR0 + 0x30), lantern_mmio_read32(WNR0 + 0x28),
                lantern_mmio_read32(WNR0 + 0x2C), lantern_mmio_read32(WNR0 + 0x1C),
                lantern_mmio_read32(WNR0 + 0x20), lantern_mmio_read32(B2B0 + 0x141C),
                lantern_mmio_read32(B2B0 + 0x1418));
#endif

    static run_t runs[MAX_RUNS];
    memset(runs, 0, sizeof(runs));
    runs[0] = (run_t){ .name = "still14", .table = k_still, .in_sft = 2, .offset = 2048, .huff_clip = 0x3FFF,
                       .slot = 0 };
    runs[1] = (run_t){ .name = "bounded12", .table = k_bounded, .in_sft = 4, .offset = 0, .huff_clip = 0x0FFF,
                       .slot = 1 };
    int busy = replay_begin(direct, false, &n);
    if (!busy) {
        /* Try the video profile first. Preserve the file's slot numbers. */
        for (unsigned pass = 0; pass < MAX_RUNS; ++pass) {
            unsigned i = MAX_RUNS - 1U - pass;
            uintptr_t d = base + HDR_BYTES + SRC_BYTES + i * (DST_BYTES + GUARD);
            int setup = encode(&runs[i], dma_pa(base + BLOCK), dma_pa(d),
                               (volatile uint32_t *)(cpu + (d - base)), direct);
            if (runs[i].polls)
                n = tprintf(n, "PG_RUN=%u before=%x armed=%x kick=%x end=%x stopped=%x\n", i,
                            runs[i].pg_before, runs[i].pg_armed, runs[i].pg_kick, runs[i].pg_end, runs[i].pg_stop);
            if (direct) {
                n = tprintf(n, "B2B_MEM setup=%d path=%x h=%08x v=%08x slp=%x ce=%x prch_f=%x,%x ak=%x done=%u bits=%u\n",
                            setup, lantern_mmio_read32(WNR1 + 0x30), lantern_mmio_read32(WNR1 + 0x28),
                            lantern_mmio_read32(WNR1 + 0x2C), lantern_mmio_read32(WNR1 + 0x1C),
                            lantern_mmio_read32(WNR1 + 0x20), runs[i].prch_flg[0], runs[i].prch_flg[1],
                            runs[i].ak_end, runs[i].done, runs[i].bits);
            }
            if (setup) {
                if (pass == 0) busy = setup;
                else n = tprintf(n, "SKIPPED=%u setup=%d\n", i, setup);
                break;
            }
            if (direct || !runs[i].done || chain_busy() || b2b_busy()) break;
        }
    }
    busy = replay_end(busy, &n);
    lantern_dc_ivac_range(base, ALLOC_BYTES);
    DSB();
    if (busy) n = tprintf(n, "REFUSED busy=%d\n", busy);
    for (unsigned pass = 0; pass < MAX_RUNS && !busy; ++pass) {
        unsigned i = MAX_RUNS - 1U - pass;
        run_t *r = &runs[i];
        if (!r->polls) continue;
        check_tile(r, (const uint16_t *)(base + HDR_BYTES),
                   (const uint8_t *)(base + HDR_BYTES + SRC_BYTES + r->slot * (DST_BYTES + GUARD)));
        n = tprintf(n, "AKICK=%u start=%x end=%x stop=%x link=%x rows=%u queue=%x mon=%x,%x,%x bus=%x,%x pre_trigger=%x\n",
                    i,r->ak_start,r->ak_end,r->ak_stop,r->ak_link,r->ak_lines,r->ak_queue,
                    r->sro_monitor[0],r->sro_monitor[1],r->sro_monitor[2],r->bus[0],r->bus[1],r->pre_trigger);
        n = tprintf(n, "DRAIN=%u release_us=%u trigger=%x\n",i,r->release_us,r->release_trg);
        n = tprintf(n, "READERS=%u bank=%x,%x error_mask=%x\n", i, r->bank[0],r->bank[1],r->reader_error);
        n = tprintf(n, "LINK=%u b2b=%x,%x,%x->%x,%x,%x stat=%x,%x->%x,%x\n",i,
                    r->bmon_before[0],r->bmon_before[1],r->bmon_before[2],
                    r->bmon_after[0],r->bmon_after[1],r->bmon_after[2],
                    r->stat_before[0],r->stat_before[1],r->stat_after[0],r->stat_after[1]);
#ifndef LANTERN_HOST_TEST
        n = tprintf(n, "VHD=%u sro1=%08x->%08x b2b1=%08x->%08x b2bip=%08x->%08x\n", i,
                    r->vhd_before[0], r->vhd_after[0], r->vhd_before[1], r->vhd_after[1],
                    r->vhd_before[2], r->vhd_after[2]);
#endif
        n = tprintf(n, "VERIFY=%u exact=%u reference_bits=%u\n", i, r->exact, r->reference_bits);
        n = tprintf(n, "RUN=%u %s in_sft=%u offset=%u huff_clip=%u done=%u us=%u polls=%u bits=%u "
                       "status=%08x e4=%08x pre_e4=%08x axi=%08x,%08x prch=%x,%x flags=%x,%x "
                       "m2p=%x,%x changed_words=%u outside_words=%u after_start=%x,%x,%x dst_offset=%u\n",
                    i, r->name, r->in_sft, r->offset, r->huff_clip, r->done, r->us, r->polls,
                    r->bits, r->status, r->e4, r->pre_e4, r->axi_dc, r->axi_e0,
                    r->prch_trg[0], r->prch_trg[1], r->prch_flg[0], r->prch_flg[1],
                    r->m2p_trg[0], r->m2p_trg[1], r->changed, r->guard_bad,
                    r->early[0], r->early[1], r->early[2], HDR_BYTES + SRC_BYTES + r->slot * (DST_BYTES + GUARD));
        n = tprintf(n, "RCMR=%u", i);
        for (unsigned k = 0; k < RCM_DUMP_WORDS; ++k) n = tprintf(n, " %08x", r->regs[k]);
        n = tprintf(n, "\n");
        for (unsigned k = 0; k < r->tl_n; ++k)
            n = tprintf(n, "TL=%u us=%u status=%08x bits=%u e4=%08x flags=%x,%x kick=%x\n",
                        i, r->tl_us[k], r->tl_st[k], r->tl_bits[k], r->tl_e4[k],
                        r->tl_reader[k] & 0xffffU, r->tl_reader[k] >> 16, r->tl_kick[k]);
    }
    for (unsigned i = 0; i < g_nlog; ++i)
        n = tprintf(n, "W %09lx was=%08x wrote=%08x read=%08x%s\n", (unsigned long)g_log[i].addr,
                    g_log[i].val, g_log[i].want, g_log[i].back,
                    g_log[i].back == g_log[i].want ? "" : " DIFF");
    n = tprintf(n, "BIN src_offset=%u src_bytes=%u dst_bytes=%u guard=%u\n",
                HDR_BYTES, SRC_BYTES, DST_BYTES, GUARD);

    memset((void *)base, 0, HDR_BYTES);
    memcpy((void *)base, g_txt, n < HDR_BYTES ? n : HDR_BYTES);
    lantern_dc_cvac_range(base, BLOCK);
    DSB();
    /* RCMTEST1, 2, ... within a session, so photo and video runs can be compared. */
    static unsigned seq_by_route[2];
    unsigned seq = seq_by_route[direct]++ % 9U + 1U;
    const char *prefix = direct ? "RCMTEST" : "RCMRPLY";
    char path[64], bin_name[32], txt_name[32];
    snprintf(bin_name, sizeof(bin_name), "\\DATA\\%s%u.BIN", prefix, seq);
    snprintf(txt_name, sizeof(txt_name), "\\DATA\\%s%u.TXT", prefix, seq);
    int rc = busy ? 0 : kern_broker_file_write(bin_name, (const void *)base, BLOCK, path, sizeof(path));
#ifndef LANTERN_HOST_TEST
    if (!rc && !busy && direct && runs[1].done) {
        char b2b_name[32];
        snprintf(b2b_name, sizeof(b2b_name), "\\DATA\\RCMB2B%u.BIN", seq);
        uintptr_t payload = base + HDR_BYTES + SRC_BYTES + DST_BYTES + GUARD;
        uint32_t bytes = ((runs[1].bits + 255U) / 256U) * 32U;
        rc = kern_broker_file_write(b2b_name, (const void *)payload, bytes,
                                    path, sizeof(path));
    }
#endif
    /* Camera DFS overwrites in place. Shorter reports otherwise retain
     * a previous run's BIN and RUN lines, including on refusal. */
    if (n < sizeof(g_txt)) memset(g_txt+n, '\n', sizeof(g_txt)-n);
    int rc2 = kern_broker_file_write(txt_name, g_txt, sizeof(g_txt), path, sizeof(path));
    lantern_kfree(block);
    if (rc || rc2) snprintf(detail, cap, "RCM test save error %d", rc ? rc : rc2);
    else if (busy) snprintf(detail, cap, "RCM test refused (%d). %s%u.TXT saved", busy, prefix, seq);
    else if (runs[1].reader_error || runs[0].reader_error) {
        run_t *fault = runs[1].reader_error ? &runs[1] : &runs[0];
        snprintf(detail, cap, "%s%u: %s reader %s fault, bus %x/%x", prefix, seq,
                 fault->slot ? "12" : "14", fault->reader_error == 3 ? "0+1" :
                 fault->reader_error == 2 ? "1" : "0", fault->bus[0], fault->bus[1]);
    } else if (direct)
        snprintf(detail, cap, "RCMTEST%u: B2B12 %s %u bits", seq,
                 runs[1].exact ? "EXACT" : runs[1].done ? "DIFF" : runs[1].bits ? "failed" : "no data",
                 runs[1].bits);
    else if (!runs[0].polls)
        snprintf(detail, cap, "RCMRPLY%u: 12 %s / 14 skipped", seq,
                 runs[1].exact ? "EXACT" : runs[1].done ? "DIFF" : runs[1].bits ? "failed" : "no data");
    else snprintf(detail, cap, "RCMRPLY%u: 14 %s/12 %s, %u+%u bits", seq,
                  runs[0].exact ? "EXACT" : runs[0].done ? "DIFF" : "failed",
                  runs[1].exact ? "EXACT" : runs[1].done ? "DIFF" : "failed",
                  runs[0].bits, runs[1].bits);
    return rc ? rc : rc2;
}

int kern_rcm_encode_test(char *detail, size_t cap)
{
    return memory_test(detail, cap, true);
}

int kern_rcm_replay_test(char *detail, size_t cap)
{
    return memory_test(detail, cap, false);
}
