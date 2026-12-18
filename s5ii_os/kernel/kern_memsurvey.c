/* Memory Survey (issue 13): find DRAM the camera never touches.
 *
 * Stock recording writes into the 180 MiB shared video ring that holds all of
 * Lightbulb's memory (RECORDING_VALIDATION.md, December 18). Lightbulb needs about
 * 16 MiB elsewhere. The survey reads, never writes, 64 words of every 1 MiB block of
 * cached DRAM 0x1_0000_0000..0x1_FFFF_FFFF through the uncached alias, a few blocks
 * per loop step, visible or hidden. It notes whether a block ever changes and in which
 * state: visible, hidden, or hidden after a REC press. Blocks that start blank (all
 * zero or all 0xFF) and never change are candidates; a marker test must confirm them.
 *
 * A read of memory protected by the memory controller could fault. Before each batch
 * the next block is noted in a record in the zero cave, which survives a warm restart.
 * A survey that ended with that record still active is reported at boot, and the next
 * survey stops before that block. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "lantern_internal.h"
#include "lantern_mem.h"

#define MS_BASE     0x100000000UL
#define MS_BLOCKS   4096U          /* 1 MiB each: 4 GiB */
#define MS_SAMPLES  64U            /* one word every 16 KiB */
#define MS_PER_STEP 48U
#define MS_MAGIC    0x5652534DU    /* "MSRV" */

enum { CH_VISIBLE = 1, CH_HIDDEN = 2, CH_AFTER_REC = 4 };
enum { CL_NONE = 0, CL_ZERO, CL_FF, CL_SAME, CL_DATA };

typedef struct { uint32_t magic, active, block, limit; } ms_record_t;

static struct {
    bool     active;
    uint32_t next, limit, passes, start_ms, rec_at_hide, hidden_ms, hidden_since;
    bool     was_hidden;
    uint32_t hash[MS_BLOCKS];
    uint8_t  cls[MS_BLOCKS], chg[MS_BLOCKS];
    uint16_t nchg[MS_BLOCKS];
} g_ms;
static uint32_t g_fault_block = MS_BLOCKS;

#ifdef LANTERN_HOST_TEST
static uint32_t    g_host_mem[MS_BLOCKS][4];
static ms_record_t g_host_rec;
static ms_record_t *rec(void) { return &g_host_rec; }
static void rec_flush(void) {}
static uint32_t rd(uint32_t b, unsigned k) { return g_host_mem[b][k & 3U]; }
void kern_memsurvey_host_set(uint32_t block, uint32_t v)
{
    for (unsigned k = 0; k < 4; ++k) g_host_mem[block][k] = v;
}
void kern_memsurvey_host_crash(void) { g_ms.active = false; } /* the record stays active */
#else
#define MS_RECORD_VA 0x10F937F40UL
_Static_assert(MS_RECORD_VA >= 0x10F937F30UL && MS_RECORD_VA + sizeof(ms_record_t) <= 0x10F937F90UL,
               "survey record outside the zero cave or over the ring record");
static ms_record_t *rec(void) { return (ms_record_t *)MS_RECORD_VA; }
static void rec_flush(void)
{
    lantern_dc_cvac_range(MS_RECORD_VA, sizeof(ms_record_t));
    __asm__ volatile("dsb sy" ::: "memory");
}
static uint32_t rd(uint32_t b, unsigned k)
{
    uintptr_t a = MS_BASE + ((uintptr_t)b << 20) + (uintptr_t)k * (1U << 20) / MS_SAMPLES;
    return *(volatile uint32_t *)(a + LANTERN_UNCACHED_DELTA);
}
#endif

static void read_block(uint32_t b, uint32_t *hash, uint8_t *cls)
{
    uint32_t h = 2166136261U, first = rd(b, 0);
    bool same = true;
    for (unsigned k = 0; k < MS_SAMPLES; ++k) {
        uint32_t v = rd(b, k);
        same &= v == first;
        h = (h ^ v) * 16777619U;
    }
    *hash = h;
    *cls = !same ? CL_DATA : first == 0U ? CL_ZERO : first == 0xFFFFFFFFU ? CL_FF : CL_SAME;
}

bool kern_memsurvey_active(void) { return g_ms.active; }

void kern_memsurvey_boot(void)
{
    ms_record_t *r = rec();
    if (r->magic == MS_MAGIC && r->active && r->block < MS_BLOCKS) {
        g_fault_block = r->block;
        lantern_log_printf("MEMSURV: last session ended during a survey near 0x%lx; "
                           "the next survey stops there\n",
                           (unsigned long)(MS_BASE + ((uintptr_t)r->block << 20)));
    }
    memset(r, 0, sizeof(*r));
    rec_flush();
}

/* Loop step, visible or hidden. Bounded: MS_PER_STEP blocks of 64 uncached reads. */
void kern_memsurvey_tick(void)
{
    if (!g_ms.active) return;
    uint32_t now = kern_time_ms();
    bool hidden = !kern_os_is_visible();
    if (hidden && !g_ms.was_hidden) {
        g_ms.rec_at_hide = kern_input_camera_rec_count();
        g_ms.hidden_since = now;
    } else if (!hidden && g_ms.was_hidden) g_ms.hidden_ms += now - g_ms.hidden_since;
    g_ms.was_hidden = hidden;
    uint8_t state = !hidden ? CH_VISIBLE :
                    kern_input_camera_rec_count() != g_ms.rec_at_hide ? CH_AFTER_REC : CH_HIDDEN;
    ms_record_t *r = rec();
    r->block = g_ms.next;
    rec_flush();
    for (unsigned n = 0; n < MS_PER_STEP; ++n) {
        uint32_t b = g_ms.next, h;
        uint8_t c;
        read_block(b, &h, &c);
        if (g_ms.cls[b] == CL_NONE) g_ms.cls[b] = c;
        else if (h != g_ms.hash[b]) {
            g_ms.chg[b] |= state;
            if (g_ms.nchg[b] != 0xFFFFU) ++g_ms.nchg[b];
        }
        g_ms.hash[b] = h;
        if (++g_ms.next >= g_ms.limit) { g_ms.next = 0; ++g_ms.passes; }
    }
}

static char map_char(uint32_t b)
{
    if (b >= g_ms.limit) return 'x';
    uint8_t c = g_ms.chg[b];
    if (c & CH_AFTER_REC) return '#';
    if (c & CH_HIDDEN) return '+';
    if (c & CH_VISIBLE) return 'v';
    static const char k[] = { '?', '0', 'F', '=', 's' };
    return k[g_ms.cls[b] < 5U ? g_ms.cls[b] : 0];
}

static bool free_block(uint32_t b)
{
    return b < g_ms.limit && !g_ms.chg[b] && (g_ms.cls[b] == CL_ZERO || g_ms.cls[b] == CL_FF);
}

static int write_report(char *detail, size_t cap)
{
    static char buf[16384] __attribute__((aligned(64)));
    uint32_t now = kern_time_ms(), hidden = g_ms.hidden_ms;
    if (g_ms.was_hidden) hidden += now - g_ms.hidden_since;
    size_t n = (size_t)snprintf(buf, sizeof(buf),
        "SCHEMA=memsurv-v1\nBASE=0x%lx\nBLOCK=1MiB\nSAMPLES=%u\nBLOCKS=%u\nPASSES=%u\nDURATION_MS=%u\nHIDDEN_MS=%u\n"
        "REC_PRESSES=%u\n"
        "# Changed: '#' while hidden after a REC press, '+' while hidden, 'v' only while visible.\n"
        "# Never changed: '0' all zero, 'F' all 0xFF, '=' one repeated value, 's' data. 'x' not read.\n"
        "# Lightbulb itself writes 0x1c4400000-0x1c5400000 and 0x1c8c00000-0x1c8d50000.\n",
        (unsigned long)MS_BASE, MS_SAMPLES, (unsigned)g_ms.limit, (unsigned)g_ms.passes,
        (unsigned)(now - g_ms.start_ms), (unsigned)hidden, (unsigned)kern_input_camera_rec_count());
    for (uint32_t row = 0; row < MS_BLOCKS / 64U; ++row) {
        n += (size_t)snprintf(buf + n, sizeof(buf) - n, "%09lx ",
                              (unsigned long)(MS_BASE + ((uintptr_t)row << 26)));
        for (uint32_t i = 0; i < 64U; ++i) buf[n++] = map_char(row * 64U + i);
        buf[n++] = '\n';
    }
    /* Runs of at least 8 MiB that started blank and never changed, largest first. */
    unsigned shown = 0;
    uint32_t used[MS_BLOCKS / 8U] = {0};
    while (shown < 12U) {
        uint32_t best = 0, best_at = 0;
        for (uint32_t b = 0; b < g_ms.limit; ) {
            if (!free_block(b) || (used[b >> 5] >> (b & 31U) & 1U)) { ++b; continue; }
            uint32_t e = b;
            while (e < g_ms.limit && free_block(e) && !(used[e >> 5] >> (e & 31U) & 1U)) ++e;
            if (e - b > best) { best = e - b; best_at = b; }
            b = e;
        }
        if (best < 8U) break;
        for (uint32_t b = best_at; b < best_at + best; ++b) used[b >> 5] |= 1U << (b & 31U);
        n += (size_t)snprintf(buf + n, sizeof(buf) - n, "FREE 0x%lx-0x%lx %u MiB\n",
                              (unsigned long)(MS_BASE + ((uintptr_t)best_at << 20)),
                              (unsigned long)(MS_BASE + ((uintptr_t)(best_at + best) << 20)), (unsigned)best);
        ++shown;
    }
    if (!shown) n += (size_t)snprintf(buf + n, sizeof(buf) - n, "FREE none of 8 MiB or more\n");
    memset(buf + n, '\n', sizeof(buf) - n);
    char path[64];
    int rc = kern_broker_file_write("\\DATA\\MEMSURV.TXT", buf, sizeof(buf), path, sizeof(path));
    if (rc) snprintf(detail, cap, "ERR saving survey (%d). SET to retry", rc);
    else snprintf(detail, cap, "%u passes, %u free runs  MEMSURV.TXT saved", (unsigned)g_ms.passes, shown);
    return rc;
}

/* SET starts the survey; SET again saves MEMSURV.TXT and stops. */
int kern_memsurvey_toggle(char *detail, size_t cap)
{
    ms_record_t *r = rec();
    if (!g_ms.active) {
        if (g_fault_block < 64U) {
            snprintf(detail, cap, "ERR last survey faulted near the start");
            return -14;
        }
        memset(&g_ms, 0, sizeof(g_ms));
        g_ms.limit = g_fault_block;
        g_ms.start_ms = kern_time_ms();
        g_ms.active = true;
        *r = (ms_record_t){ MS_MAGIC, 1U, 0U, g_ms.limit };
        rec_flush();
        lantern_log_printf("MEMSURV: started, %u MiB\n", (unsigned)g_ms.limit);
        snprintf(detail, cap, "Survey on. Use the camera, record, return, SET to save");
        return 0;
    }
    int rc = write_report(detail, cap);
    if (!rc) {
        g_ms.active = false;
        memset(r, 0, sizeof(*r));
        rec_flush();
        lantern_log_printf("MEMSURV: saved after %u passes\n", (unsigned)g_ms.passes);
    }
    return rc;
}
