/*
 * Lumix Lightbulb OS v0.3 — Kernel Instruments, Expanded RegSnap, Passive Frame
 * Probe, vdtime, Persistent Dataset Store & Job Table (kernel/kern_instruments.c)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lb_ssd.h"
#include "s5raw2_codec.h"

#define DATASET_STORE_MAGIC 0x4C445332U  /* "LDS2" */
#define SNAP_MAGIC          0x534E4150U  /* "SNAP" */

/* Expanded whitelisted read-only SEN/P2M/PWCH table. */
static const lantern_reg_desc_t g_pwch_reg_table[] = {
    /* IM_PRO SENTOP (0x1600_0000) */
    { "SENTOP", "SR",            S5II_IMPRO_SENTOP_BASE + 0x00UL, LANTERN_REG_SRC_MMIO32, {0} },
    { "SENTOP", "CLKSTP1",       S5II_IMPRO_SENTOP_BASE + 0x04UL, LANTERN_REG_SRC_MMIO32, {0} },
    { "SENTOP", "SENTOPCTL1",    S5II_IMPRO_SENTOP_BASE + 0x10UL, LANTERN_REG_SRC_MMIO32, {0} },
    { "SENTOP", "SENTOPCTL2",    S5II_IMPRO_SENTOP_BASE + 0x14UL, LANTERN_REG_SRC_MMIO32, {0} },

    /* IM_PRO SEN P2M ch0 (0x1600_6800), FW 3.7 offsets. */
    { "P2M0",   "P2MTRG",        S5II_IMPRO_P2M0_BASE + 0x00UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "P2MPAEN",       S5II_IMPRO_P2M0_BASE + 0x04UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "P2MCTL",        S5II_IMPRO_P2M0_BASE + 0x08UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "P2MOFS",        S5II_IMPRO_P2M0_BASE + 0x0CUL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PBSFT",         S5II_IMPRO_P2M0_BASE + 0x10UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PCLPH",         S5II_IMPRO_P2M0_BASE + 0x14UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PKNECTL",       S5II_IMPRO_P2M0_BASE + 0x18UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PTRMV",         S5II_IMPRO_P2M0_BASE + 0x50UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PTRMH",         S5II_IMPRO_P2M0_BASE + 0x54UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PTRMVW",        S5II_IMPRO_P2M0_BASE + 0x58UL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "PTRMHW",        S5II_IMPRO_P2M0_BASE + 0x5CUL,   LANTERN_REG_SRC_MMIO32, {0} },
    { "P2M0",   "P2M_60",        S5II_IMPRO_P2M0_BASE + 0x60UL,   LANTERN_REG_SRC_MMIO32, {0} },

    /* IM_PRO SEN PWCH ch0 (0x1600_7000), FW 3.7 offsets. */
    { "PWCH0",  "TRG",           S5II_IMPRO_PWCH0_BASE + 0x00UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PAEN",          S5II_IMPRO_PWCH0_BASE + 0x04UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWS",           S5II_IMPRO_PWCH0_BASE + 0x08UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWAXCTL",       S5II_IMPRO_PWCH0_BASE + 0x0CUL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWCHCTL",       S5II_IMPRO_PWCH0_BASE + 0x10UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWCHSCCTL",     S5II_IMPRO_PWCH0_BASE + 0x14UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWCHABCTL",     S5II_IMPRO_PWCH0_BASE + 0x18UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWCHINTENB",    S5II_IMPRO_PWCH0_BASE + 0x1CUL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWCHINTFLG",    S5II_IMPRO_PWCH0_BASE + 0x20UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWCHBRESP",     S5II_IMPRO_PWCH0_BASE + 0x24UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA0_L",      S5II_IMPRO_PWCH0_BASE + 0x40UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA0_H",      S5II_IMPRO_PWCH0_BASE + 0x44UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA1_L",      S5II_IMPRO_PWCH0_BASE + 0x48UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA1_H",      S5II_IMPRO_PWCH0_BASE + 0x4CUL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA2_L",      S5II_IMPRO_PWCH0_BASE + 0x50UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA2_H",      S5II_IMPRO_PWCH0_BASE + 0x54UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA3_L",      S5II_IMPRO_PWCH0_BASE + 0x58UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAA3_H",      S5II_IMPRO_PWCH0_BASE + 0x5CUL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB0_L",      S5II_IMPRO_PWCH0_BASE + 0x60UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB0_H",      S5II_IMPRO_PWCH0_BASE + 0x64UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB1_L",      S5II_IMPRO_PWCH0_BASE + 0x68UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB1_H",      S5II_IMPRO_PWCH0_BASE + 0x6CUL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB2_L",      S5II_IMPRO_PWCH0_BASE + 0x70UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB2_H",      S5II_IMPRO_PWCH0_BASE + 0x74UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB3_L",      S5II_IMPRO_PWCH0_BASE + 0x78UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWSAB3_H",      S5II_IMPRO_PWCH0_BASE + 0x7CUL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWLSIZE",       S5II_IMPRO_PWCH0_BASE + 0x80UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWDW",          S5II_IMPRO_PWCH0_BASE + 0x84UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH0",  "PWBANKMONI",    S5II_IMPRO_PWCH0_BASE + 0x88UL,  LANTERN_REG_SRC_MMIO32, {0} },

    /* IM_PRO SEN PWCH ch1 (0x1600_7100) */
    { "PWCH1",  "TRG",           S5II_IMPRO_PWCH1_BASE + 0x00UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH1",  "PAEN",          S5II_IMPRO_PWCH1_BASE + 0x04UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH1",  "PWS",           S5II_IMPRO_PWCH1_BASE + 0x08UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH1",  "PWCHCTL",       S5II_IMPRO_PWCH1_BASE + 0x10UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH1",  "PWSA0_L",       S5II_IMPRO_PWCH1_BASE + 0x40UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH1",  "PWSA0_H",       S5II_IMPRO_PWCH1_BASE + 0x44UL,  LANTERN_REG_SRC_MMIO32, {0} },
    { "PWCH1",  "PWLSIZE",       S5II_IMPRO_PWCH1_BASE + 0x80UL,  LANTERN_REG_SRC_MMIO32, {0} },

    /* IM_PRO SRO0 TOP (0x1610_0000) */
    { "SROTOP", "SR",            S5II_IMPRO_SROTOP_BASE + 0x00UL, LANTERN_REG_SRC_MMIO32, {0} },
    { "SROTOP", "CLKSTP1",       S5II_IMPRO_SROTOP_BASE + 0x04UL, LANTERN_REG_SRC_MMIO32, {0} },
    { "SROTOP", "SROTOPCTL1",    S5II_IMPRO_SROTOP_BASE + 0x10UL, LANTERN_REG_SRC_MMIO32, {0} },

    /* IM_DISP Pipe-1 & Pipe-0 Masks */
    { "DISP",   "P1_BLEND",      S5II_DISP_PIPE1_BLEND,           LANTERN_REG_SRC_MMIO32, {0} },
    { "DISP",   "P1_GR0_L",      S5II_DISP_PIPE1_GR0_ADDR,        LANTERN_REG_SRC_MMIO32, {0} },
    { "DISP",   "P1_GR1_L",      S5II_DISP_PIPE1_GR1_ADDR,        LANTERN_REG_SRC_MMIO32, {0} },
    { "DISP",   "P0_REQ_MASK",   S5II_DISP_REQ_MASKS_VA,          LANTERN_REG_SRC_RAM32,  {0} },
    { "DISP",   "P0_EFF_MASK",   S5II_DISP_EFF_MASKS_VA,          LANTERN_REG_SRC_RAM32,  {0} },

    /* Cirrus CS47L35 Audio Codec (via OSAL broker) */
    { "CRUS",   "DEVID_0000",    0x0000UL,                        LANTERN_REG_SRC_CRUS16, {0} },
    { "CRUS",   "OUT_EN_0400",   0x0400UL,                        LANTERN_REG_SRC_CRUS16, {0} },
    { "CRUS",   "SPK_VOL_0429",  0x0429UL,                        LANTERN_REG_SRC_CRUS16, {0} },
    { "CRUS",   "AIF1_0507",     0x0507UL,                        LANTERN_REG_SRC_CRUS16, {0} },
    { "CRUS",   "AMP_GPIO_1700", 0x1700UL,                        LANTERN_REG_SRC_CRUS16, {0} },

    /* Milbeaut M20V GPIO PDR sample */
    { "GPIO",   "MAIN_P0",       S5II_GPIO_MAIN_PDR + 0x00UL,     LANTERN_REG_SRC_MMIO32, {0} },
    { "GPIO",   "PMC_P0",        S5II_GPIO_PMC_PDR  + 0x00UL,     LANTERN_REG_SRC_MMIO32, {0} },
};

#define PWCH_REG_COUNT (sizeof(g_pwch_reg_table) / sizeof(g_pwch_reg_table[0]))
_Static_assert(PWCH_REG_COUNT <= LANTERN_MAX_SNAP_REGS, "Too many PWCH registers");

typedef struct {
    uint32_t          magic;
    uint32_t          next_snap_id;
    uint32_t          next_export_idx;
    uint32_t          count;
    lantern_regsnap_t snaps[LANTERN_MAX_DATASETS];
} dataset_store_t;

static dataset_store_t *g_ds_store        = NULL;
static char            *g_export_buf      = NULL;
static size_t           g_export_cap      = 0;
static uint8_t         *g_frame_pool      = NULL;
static size_t           g_frame_pool_cap  = 0;
static size_t           g_frame_last_bytes = 0;

static lantern_job_t    g_jobs[LANTERN_MAX_JOBS];
static void            *g_job_view_bufs[LANTERN_MAX_JOBS]; /* A4: checked against view gen before write */
static uint32_t         g_job_count          = 0;
static uint32_t         g_next_job_id        = 1;
static uint32_t         g_next_gen_id        = 1;
static uint32_t         g_inject_missing_reg = 0xFFFFU;
static bool             g_sim_active_capture = false;

static inline bool is_bit_set(const uint64_t bm[2], uint32_t idx)
{
    return ((bm[idx >> 6] >> (idx & 63U)) & 1ULL) != 0;
}

static inline void set_bit(uint64_t bm[2], uint32_t idx)
{
    bm[idx >> 6] |= (1ULL << (idx & 63U));
}

static uint32_t simple_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

/* Issue 13: the dataset store lives in the video ring, which stock capture overwrites
 * while Lightbulb is hidden. The ring guard fingerprints it on hide and resets it when
 * the fingerprint changed. */
void kern_inst_dataset_span(uintptr_t *base, size_t *len)
{
    *base = (uintptr_t)g_ds_store;
    *len = g_ds_store ? sizeof(dataset_store_t) : 0U;
}

void kern_inst_datasets_reset(void)
{
    if (!g_ds_store) return;
    memset(g_ds_store, 0, sizeof(dataset_store_t));
    g_ds_store->magic        = DATASET_STORE_MAGIC;
    g_ds_store->next_snap_id = 1;
}

void kern_inst_init(void *dataset_mem, size_t dataset_bytes,
                    void *export_mem, size_t export_bytes,
                    void *frame_pool, size_t frame_pool_bytes)
{
    g_ds_store         = (dataset_store_t *)dataset_mem;
    g_export_buf       = (char *)export_mem;
    g_export_cap       = export_bytes;
    g_frame_pool       = (uint8_t *)frame_pool;
    g_frame_pool_cap   = frame_pool_bytes;
    g_frame_last_bytes = 0;

    if (g_ds_store && dataset_bytes >= sizeof(dataset_store_t)) {
        memset(g_ds_store, 0, sizeof(dataset_store_t));
        g_ds_store->magic           = DATASET_STORE_MAGIC;
        g_ds_store->next_snap_id    = 1;
        g_ds_store->next_export_idx = 0;
        g_ds_store->count           = 0;
    }

    memset(g_jobs, 0, sizeof(g_jobs));
    memset(g_job_view_bufs, 0, sizeof(g_job_view_bufs));
    g_job_count          = 0;
    g_next_job_id        = 1;
    g_next_gen_id        = 1;
    g_inject_missing_reg = 0xFFFFU;
    g_sim_active_capture = false;
}

const lantern_reg_desc_t *kern_inst_reg_table(size_t *out_count)
{
    if (out_count) *out_count = PWCH_REG_COUNT;
    return g_pwch_reg_table;
}

void kern_inst_set_inject_missing(uint32_t reg_idx) { g_inject_missing_reg = reg_idx; }
void kern_inst_set_sim_active_capture(bool active)  { g_sim_active_capture = active; }

static lantern_job_t *alloc_job(lantern_job_kind_t kind, bool is_capture)
{
    uint32_t slot = g_job_count < LANTERN_MAX_JOBS ? g_job_count++ : (LANTERN_MAX_JOBS - 1U);
    if (g_job_count == LANTERN_MAX_JOBS && slot == LANTERN_MAX_JOBS - 1U) {
        memmove(&g_jobs[0], &g_jobs[1], sizeof(lantern_job_t) * (LANTERN_MAX_JOBS - 1U));
        memmove(&g_job_view_bufs[0], &g_job_view_bufs[1], sizeof(void *) * (LANTERN_MAX_JOBS - 1U));
    }
    lantern_job_t *j = &g_jobs[slot];
    g_job_view_bufs[slot] = NULL;
    memset(j, 0, sizeof(*j));
    j->id             = g_next_job_id++;
    j->generation_id  = g_next_gen_id++;
    j->owner_view_gen = kern_view_generation();
    j->kind           = (uint8_t)kind;
    j->state          = (uint8_t)LANTERN_JOB_RUNNING;
    j->is_capture     = is_capture ? 1U : 0U;
    j->export_state   = is_capture ? (uint8_t)LANTERN_EXPORT_CAPTURED_NOT_EXPORTED
                                   : (uint8_t)LANTERN_EXPORT_NONE;
    j->result_vocab   = (uint8_t)LANTERN_RES_INDETERMINATE;
    j->started_ms     = kern_time_ms();
    return j;
}

/* A3/A4: Background/async job submission carrying generation_id + owner_view_gen.
 * Closing a view increments kern_view_generation() and NEVER cancels the job;
 * when the job completes late, it updates kernel state ONLY and NEVER writes
 * into departed view_cb_buf! */
uint32_t kern_inst_submit_async_job(lantern_job_kind_t kind, bool is_capture,
                                    uint32_t owner_view_gen, void *view_cb_buf,
                                    uint32_t *out_gen_id)
{
    lantern_job_t *j = alloc_job(kind, is_capture);
    uint32_t slot = (uint32_t)(j - g_jobs);
    j->owner_view_gen     = owner_view_gen;
    g_job_view_bufs[slot] = view_cb_buf;
    if (out_gen_id) *out_gen_id = j->generation_id;
    return j->id;
}

bool kern_inst_complete_async_job(uint32_t job_id, uint32_t gen_id,
                                  uint32_t current_view_gen, int32_t rc,
                                  lantern_result_vocab_t vocab, const char *detail)
{
    for (uint32_t i = 0; i < g_job_count; i++) {
        lantern_job_t *j = &g_jobs[i];
        if (j->id != job_id || j->generation_id != gen_id)
            continue;
        j->state        = (rc == 0) ? (uint8_t)LANTERN_JOB_DONE : (uint8_t)LANTERN_JOB_FAILED;
        j->finished_ms  = kern_time_ms();
        j->result_code  = rc;
        j->result_vocab = (uint8_t)vocab;
        if (detail) {
            strncpy(j->detail, detail, sizeof(j->detail) - 1);
            j->detail[sizeof(j->detail) - 1] = '\0';
        }
        bool same_view = (j->owner_view_gen == current_view_gen);
        if (same_view && g_job_view_bufs[i] != NULL) {
            *(uint32_t *)g_job_view_bufs[i] = j->generation_id;
        } else {
            /* Late completion after view departed: drop view callback safely! */
            j->late_completed = 1U;
            g_job_view_bufs[i] = NULL;
        }
        return same_view;
    }
    return false;
}

int kern_inst_capture_regsnap(const char *label, uint32_t *out_job_id, uint32_t *out_snap_id)
{
    if (!g_ds_store || g_ds_store->magic != DATASET_STORE_MAGIC)
        return -1;

    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_REGSNAP, true);
    if (out_job_id) *out_job_id = job->id;

    uint32_t slot;
    if (g_ds_store->count < LANTERN_MAX_DATASETS) {
        slot = g_ds_store->count++;
    } else {
        memmove(&g_ds_store->snaps[0], &g_ds_store->snaps[1],
                sizeof(lantern_regsnap_t) * (LANTERN_MAX_DATASETS - 1U));
        slot = LANTERN_MAX_DATASETS - 1U;
    }

    lantern_regsnap_t *s = &g_ds_store->snaps[slot];
    memset(s, 0, sizeof(*s));
    s->id           = g_ds_store->next_snap_id++;
    s->magic        = SNAP_MAGIC;
    s->cntvct_ticks = lantern_cntvct();
    s->cntvct_hz    = (uint32_t)S5II_CNTVCT_HZ;
    s->uptime_ms    = kern_time_ms();
    s->job_id       = job->id;
    s->reg_count    = (uint8_t)PWCH_REG_COUNT;
    strncpy(s->fw_id, LANTERN_FW_ID_STR, sizeof(s->fw_id) - 1);
    strncpy(s->label, label ? label : "SNAP", sizeof(s->label) - 1);

    uint8_t missing = 0;
    for (size_t i = 0; i < PWCH_REG_COUNT; i++) {
        const lantern_reg_desc_t *d = &g_pwch_reg_table[i];
        bool ok = false;
        uint32_t val = 0;

        if (g_inject_missing_reg == (uint32_t)i) {
            ok = false;
        } else if (d->src == LANTERN_REG_SRC_MMIO32 || d->src == LANTERN_REG_SRC_RAM32) {
            val = lantern_mmio_read32((uintptr_t)d->addr);
            ok  = true;
        } else if (d->src == LANTERN_REG_SRC_CRUS16) {
            ok = (kern_broker_crus_read((uint32_t)d->addr, &val) == 0);
        }

        if (ok) {
            s->values[i] = val;
        } else {
            s->values[i] = 0xDEADBEEFU;
            set_bit(s->missing_bitmap, (uint32_t)i);
            missing++;
        }
    }

    s->missing_count = missing;
    if (missing == 0)                s->quality = (uint8_t)LANTERN_CAP_COMPLETE;
    else if (missing < s->reg_count) s->quality = (uint8_t)LANTERN_CAP_PARTIAL;
    else                             s->quality = (uint8_t)LANTERN_CAP_INVALID;

    s->crc32 = simple_crc32(s, offsetof(lantern_regsnap_t, crc32));

    job->state        = (uint8_t)LANTERN_JOB_DONE;
    job->finished_ms  = kern_time_ms();
    job->result_code  = 0;
    job->dataset_id   = s->id;
    job->result_vocab = (uint8_t)LANTERN_RES_OK;
    job->export_state = (uint8_t)LANTERN_EXPORT_CAPTURED_NOT_EXPORTED;
    snprintf(job->detail, sizeof(job->detail), "%s id=%u %s miss=%u",
             s->label, (unsigned)s->id,
             s->quality == LANTERN_CAP_COMPLETE ? "COMPLETE" :
             (s->quality == LANTERN_CAP_PARTIAL ? "PARTIAL" : "INVALID"),
             (unsigned)s->missing_count);

    if (out_snap_id) *out_snap_id = s->id;
    lantern_log_printf("INST: regsnap job=%u %s\n", (unsigned)job->id, job->detail);
    return 0;
}

uint32_t kern_inst_dataset_count(void)
{
    if (!g_ds_store || g_ds_store->magic != DATASET_STORE_MAGIC) return 0;
    return g_ds_store->count;
}

const lantern_regsnap_t *kern_inst_dataset_get(uint32_t index)
{
    if (!g_ds_store || g_ds_store->magic != DATASET_STORE_MAGIC) return NULL;
    if (index >= g_ds_store->count) return NULL;
    return &g_ds_store->snaps[index];
}

const lantern_regsnap_t *kern_inst_dataset_find_by_id(uint32_t snap_id)
{
    if (!g_ds_store || g_ds_store->magic != DATASET_STORE_MAGIC) return NULL;
    for (uint32_t i = 0; i < g_ds_store->count; i++) {
        if (g_ds_store->snaps[i].id == snap_id)
            return &g_ds_store->snaps[i];
    }
    return NULL;
}

int kern_inst_capture_regdiff(uint32_t base_id, uint32_t follow_id, lantern_regdiff_t *out_diff)
{
    if (!out_diff) return -1;
    memset(out_diff, 0, sizeof(*out_diff));
    out_diff->base_id   = base_id;
    out_diff->follow_id = follow_id;
    out_diff->quality   = (uint8_t)LANTERN_CAP_INVALID;

    const lantern_regsnap_t *b = kern_inst_dataset_find_by_id(base_id);
    const lantern_regsnap_t *f = kern_inst_dataset_find_by_id(follow_id);
    if (!b || !f || b->magic != SNAP_MAGIC || f->magic != SNAP_MAGIC) return -2;
    if (b->reg_count != f->reg_count || b->reg_count > LANTERN_MAX_SNAP_REGS) return -3;

    if (simple_crc32(b, offsetof(lantern_regsnap_t, crc32)) != b->crc32 ||
        simple_crc32(f, offsetof(lantern_regsnap_t, crc32)) != f->crc32) {
        out_diff->quality = (uint8_t)LANTERN_CAP_INVALID;
        return -4;
    }

    out_diff->reg_count = b->reg_count;
    uint8_t changed = 0, missing = 0;

    for (uint8_t i = 0; i < b->reg_count; i++) {
        bool mb = is_bit_set(b->missing_bitmap, i);
        bool mf = is_bit_set(f->missing_bitmap, i);
        out_diff->base_val[i]   = b->values[i];
        out_diff->follow_val[i] = f->values[i];

        if (mb && mf) {
            out_diff->kind[i] = (uint8_t)LANTERN_DIFF_MISSING_BOTH;
            missing++;
        } else if (mb) {
            out_diff->kind[i] = (uint8_t)LANTERN_DIFF_MISSING_BASE;
            missing++;
        } else if (mf) {
            out_diff->kind[i] = (uint8_t)LANTERN_DIFF_MISSING_FOLLOW;
            missing++;
        } else if (b->values[i] != f->values[i]) {
            out_diff->kind[i] = (uint8_t)LANTERN_DIFF_CHANGED;
            changed++;
        } else {
            out_diff->kind[i] = (uint8_t)LANTERN_DIFF_SAME;
        }
    }

    out_diff->changed_count = changed;
    out_diff->missing_count = missing;
    if (b->quality == LANTERN_CAP_INVALID || f->quality == LANTERN_CAP_INVALID)
        out_diff->quality = (uint8_t)LANTERN_CAP_INVALID;
    else if (missing > 0 || b->quality == LANTERN_CAP_PARTIAL || f->quality == LANTERN_CAP_PARTIAL)
        out_diff->quality = (uint8_t)LANTERN_CAP_PARTIAL;
    else
        out_diff->quality = (uint8_t)LANTERN_CAP_COMPLETE;

    return 0;
}

static const char *quality_str(uint8_t q)
{
    if (q == LANTERN_CAP_COMPLETE) return "COMPLETE";
    if (q == LANTERN_CAP_PARTIAL)  return "PARTIAL";
    return "INVALID";
}

size_t kern_inst_format_regs_csv(char *buf, size_t cap, uint32_t snap_a, uint32_t snap_b)
{
    if (!buf || cap < 256) return 0;
    lantern_regdiff_t diff;
    int rc = kern_inst_capture_regdiff(snap_a, snap_b, &diff);
    if (rc != 0) return 0;

    size_t pos = (size_t)snprintf(buf, cap, "idx,group,name,addr,base_val,follow_val,state\n");
    for (uint8_t i = 0; i < diff.reg_count && pos + 128U < cap; i++) {
        const lantern_reg_desc_t *d = &g_pwch_reg_table[i];
        const char *kstr = "SAME";
        char bstr[16], fstr[16];
        snprintf(bstr, sizeof(bstr), "0x%08x", (unsigned)diff.base_val[i]);
        snprintf(fstr, sizeof(fstr), "0x%08x", (unsigned)diff.follow_val[i]);
        if (diff.kind[i] == LANTERN_DIFF_CHANGED) kstr = "CHANGED";
        else if (diff.kind[i] == LANTERN_DIFF_MISSING_BASE)   { strcpy(bstr, "MISSING"); kstr = "MISSING_BASE"; }
        else if (diff.kind[i] == LANTERN_DIFF_MISSING_FOLLOW) { strcpy(fstr, "MISSING"); kstr = "MISSING_FOLLOW"; }
        else if (diff.kind[i] == LANTERN_DIFF_MISSING_BOTH)   { strcpy(bstr, "MISSING"); strcpy(fstr, "MISSING"); kstr = "MISSING_BOTH"; }
        pos += (size_t)snprintf(buf + pos, cap - pos, "%u,%s,%s,0x%08lx,%s,%s,%s\n",
                                (unsigned)i, d->group, d->name, (unsigned long)d->addr, bstr, fstr, kstr);
    }
    return pos;
}

int kern_inst_export_diff(uint32_t base_id, uint32_t follow_id, uint32_t *out_job_id,
                          char *out_path, size_t out_path_cap)
{
    if (!g_ds_store || !g_export_buf || g_export_cap < 4096U)
        return -1;

    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_EXPORT, false);
    if (out_job_id) *out_job_id = job->id;

    lantern_regdiff_t diff;
    int rc = kern_inst_capture_regdiff(base_id, follow_id, &diff);
    const lantern_regsnap_t *b = kern_inst_dataset_find_by_id(base_id);
    const lantern_regsnap_t *f = kern_inst_dataset_find_by_id(follow_id);
    if (rc != 0 || !b || !f) {
        job->state       = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms = kern_time_ms();
        job->result_code = rc ? rc : -2;
        snprintf(job->detail, sizeof(job->detail), "EXPORT INVALID snap(%u,%u)",
                 (unsigned)base_id, (unsigned)follow_id);
        return job->result_code;
    }

    size_t pos = 0, cap = g_export_cap;
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# LUMIX LIGHTBULB OS v0.3 — PWCH-BASELINE EXPORT\n"
        "FW_ID=%s\n"
        "TIMING_BASIS=CNTVCT_EL0:%uHz\n"
        "CAPTURE_STATUS=%s\n"
        "EXPORT_JOB_ID=%u\n"
        "BASE_SNAP_ID=%u BASE_JOB_ID=%u BASE_LABEL=%s BASE_TICKS=%lu BASE_MS=%u BASE_STATUS=%s BASE_MISSING_LO=0x%016lx BASE_MISSING_HI=0x%016lx\n"
        "FOLLOW_SNAP_ID=%u FOLLOW_JOB_ID=%u FOLLOW_LABEL=%s FOLLOW_TICKS=%lu FOLLOW_MS=%u FOLLOW_STATUS=%s FOLLOW_MISSING_LO=0x%016lx FOLLOW_MISSING_HI=0x%016lx\n"
        "SUMMARY_REGS=%u CHANGED=%u MISSING=%u\n"
        "# IDX GROUP NAME ADDR BASE_VAL FOLLOW_VAL STATUS\n",
        LANTERN_FW_ID_STR, (unsigned)S5II_CNTVCT_HZ, quality_str(diff.quality), (unsigned)job->id,
        (unsigned)b->id, (unsigned)b->job_id, b->label, (unsigned long)b->cntvct_ticks, (unsigned)b->uptime_ms,
        quality_str(b->quality), (unsigned long)b->missing_bitmap[0], (unsigned long)b->missing_bitmap[1],
        (unsigned)f->id, (unsigned)f->job_id, f->label, (unsigned long)f->cntvct_ticks, (unsigned)f->uptime_ms,
        quality_str(f->quality), (unsigned long)f->missing_bitmap[0], (unsigned long)f->missing_bitmap[1],
        (unsigned)diff.reg_count, (unsigned)diff.changed_count, (unsigned)diff.missing_count);

    for (uint8_t i = 0; i < diff.reg_count && pos + 160U < cap; i++) {
        const lantern_reg_desc_t *d = &g_pwch_reg_table[i];
        const char *kstr = "SAME";
        char bstr[16], fstr[16];
        snprintf(bstr, sizeof(bstr), "0x%08x", (unsigned)diff.base_val[i]);
        snprintf(fstr, sizeof(fstr), "0x%08x", (unsigned)diff.follow_val[i]);
        if (diff.kind[i] == LANTERN_DIFF_CHANGED) kstr = "CHANGED";
        else if (diff.kind[i] == LANTERN_DIFF_MISSING_BASE)   { strcpy(bstr, "MISSING"); kstr = "MISSING_BASE"; }
        else if (diff.kind[i] == LANTERN_DIFF_MISSING_FOLLOW) { strcpy(fstr, "MISSING"); kstr = "MISSING_FOLLOW"; }
        else if (diff.kind[i] == LANTERN_DIFF_MISSING_BOTH)   { strcpy(bstr, "MISSING"); strcpy(fstr, "MISSING"); kstr = "MISSING_BOTH"; }
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
            "%02u %-6s %-14s 0x%08lx %-10s %-10s %s\n",
            (unsigned)i, d->group, d->name, (unsigned long)d->addr, bstr, fstr, kstr);
    }

    uint32_t idx = g_ds_store->next_export_idx % 100U;
    char target_path[32];
    snprintf(target_path, sizeof(target_path), "\\DATA\\PWCH%02u.TXT", (unsigned)idx);

    char actual_path[64];
    actual_path[0] = '\0';
    rc = kern_broker_file_write(target_path, g_export_buf, pos, actual_path, sizeof(actual_path));
    if (rc != 0) {
        job->state        = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms  = kern_time_ms();
        job->result_code  = rc;
        job->export_state = (uint8_t)LANTERN_EXPORT_FAILED;
        job->result_vocab = (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        snprintf(job->detail, sizeof(job->detail), "EXPORT FAILED %s rc=%d", target_path, rc);
        return rc;
    }

    g_ds_store->next_export_idx++;
    kern_inc_wb_exports();
    job->state         = (uint8_t)LANTERN_JOB_DONE;
    job->finished_ms   = kern_time_ms();
    job->result_code   = 0;
    job->export_state  = (uint8_t)LANTERN_EXPORT_DONE;
    job->result_vocab  = (uint8_t)LANTERN_RES_OK;
    job->bytes_written = (uint32_t)pos;
    snprintf(job->detail, sizeof(job->detail), "OK %s (%u B)",
             actual_path[0] ? actual_path : target_path, (unsigned)pos);
    if (out_path && out_path_cap > 0) {
        strncpy(out_path, actual_path[0] ? actual_path : target_path, out_path_cap - 1);
        out_path[out_path_cap - 1] = '\0';
    }
    return 0;
}

/* ============================================================================
 * Passive Frame Probe + Read-Only 24 MHz vdtime (Requirement #11)
 *
 * NEVER starts PWCH, NEVER writes P2M or PWCH registers!
 * If PWCH0 TRG == 0 or PWSA0 == 0 or PWLSIZE == 0 -> returns UNAVAILABLE.
 * ============================================================================ */
int kern_inst_frame_probe(lantern_frame_probe_t *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->cntvct_ticks = lantern_cntvct();
    out->status       = (uint8_t)LANTERN_FRAME_UNAVAILABLE;

    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_FRAME, true);

    uint32_t trg     = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x00UL);
    uint32_t pwsa_lo = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x40UL);
    uint32_t pwsa_hi = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x44UL);
    uint32_t lsize   = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x80UL);
    uint32_t p2m_vw  = lantern_mmio_read32(S5II_IMPRO_P2M0_BASE  + 0x58UL) & 0xFFFFU;
    uint32_t p2m_hw  = lantern_mmio_read32(S5II_IMPRO_P2M0_BASE  + 0x5CUL) & 0xFFFFU;

    uint64_t pwsa_phys = ((uint64_t)(pwsa_hi & 0xFFU) << 32) | (uint64_t)pwsa_lo;
    out->pwsa_phys    = pwsa_phys;
    out->width_px     = p2m_hw;
    out->height_lines = p2m_vw;
    out->stride_bytes = lsize;

    if ((trg & 1U) == 0 || pwsa_phys == 0 || lsize == 0 || p2m_vw == 0) {
        snprintf(out->detail, sizeof(out->detail), "UNAVAILABLE (PWCH0 not streaming: trg=%u)", (unsigned)trg);
        job->state       = (uint8_t)LANTERN_JOB_DONE;
        job->finished_ms = kern_time_ms();
        job->result_code = 1; /* passive unavailable */
        strncpy(job->detail, out->detail, sizeof(job->detail) - 1);
        g_frame_last_bytes = 0;
        return 1;
    }

    /* Measure read-only 24 MHz vdtime over a brief <= 60 ms observation window */
    uint64_t win_end = lantern_cntvct() + 60UL * S5II_TICKS_PER_MS;
    uint32_t prev_sa = pwsa_lo;
    uint64_t first_t = 0, last_t = 0;
    uint32_t trans   = 0;
#ifndef LANTERN_HOST_TEST
    while (lantern_cntvct() < win_end && trans < 3U) {
        uint32_t cur_sa = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x40UL);
        if (cur_sa != prev_sa) {
            uint64_t now = lantern_cntvct();
            if (trans == 0) first_t = now;
            last_t = now;
            trans++;
            prev_sa = cur_sa;
        }
        kern_sleep_ms(1);
    }
#else
    (void)win_end; (void)prev_sa;
    first_t = out->cntvct_ticks;
    last_t  = first_t + 16667ULL * S5II_TICKS_PER_US;
    trans   = 2;
#endif
    out->vd_samples = trans;
    if (trans >= 2U && last_t > first_t) {
        out->vd_period_us = (uint32_t)(((last_t - first_t) / (uint64_t)(trans - 1U)) / S5II_TICKS_PER_US);
    }

    size_t want_bytes = (size_t)lsize * (size_t)p2m_vw;
    if (!g_frame_pool || g_frame_pool_cap == 0) {
        out->status = (uint8_t)LANTERN_FRAME_ERROR;
        snprintf(out->detail, sizeof(out->detail), "ERROR no frame pool");
        job->state = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms = kern_time_ms();
        job->result_code = -2;
        return -2;
    }
    if (want_bytes > g_frame_pool_cap) want_bytes = g_frame_pool_cap;

#ifndef LANTERN_HOST_TEST
    /* Translate physical 0x4_xxxx_xxxx DMA address -> cached 0x1_xxxx_xxxx VA safely */
    uintptr_t src_va = 0;
    if (pwsa_phys >= 0x400000000ULL && pwsa_phys + want_bytes <= 0x4E0000000ULL) {
        src_va = (uintptr_t)(pwsa_phys - LANTERN_UNCACHED_DELTA);
    } else if (pwsa_phys >= 0x100000000ULL && pwsa_phys + want_bytes <= 0x1E0000000ULL) {
        src_va = (uintptr_t)pwsa_phys;
    } else {
        out->status = (uint8_t)LANTERN_FRAME_UNAVAILABLE;
        snprintf(out->detail, sizeof(out->detail), "UNAVAILABLE (pwsa 0x%lx out of DRAM)", (unsigned long)pwsa_phys);
        job->state = (uint8_t)LANTERN_JOB_DONE;
        job->finished_ms = kern_time_ms();
        job->result_code = 1;
        return 1;
    }
    lantern_dc_ivac_range(src_va, want_bytes);
    memcpy(g_frame_pool, (const void *)src_va, want_bytes);
#else
    /* Synthesize deterministic 12-bit Bayer ramp in host mock frame pool */
    for (size_t i = 0; i < want_bytes; i++) {
        g_frame_pool[i] = (uint8_t)((i * 13U + 0x5AU) & 0xFFU);
    }
#endif

    out->status       = (uint8_t)LANTERN_FRAME_CAPTURED;
    out->bytes_copied = (uint32_t)want_bytes;
    out->crc32        = simple_crc32(g_frame_pool, want_bytes);
    g_frame_last_bytes = want_bytes;

    snprintf(out->detail, sizeof(out->detail), "CAPTURED %ux%u stride=%u %uB vd=%uus",
             (unsigned)p2m_hw, (unsigned)p2m_vw, (unsigned)lsize,
             (unsigned)want_bytes, (unsigned)out->vd_period_us);
    job->state         = (uint8_t)LANTERN_JOB_DONE;
    job->finished_ms   = kern_time_ms();
    job->result_code   = 0;
    job->bytes_written = (uint32_t)want_bytes;
    strncpy(job->detail, out->detail, sizeof(job->detail) - 1);
    lantern_log_printf("INST: frame_probe %s crc=0x%08x\n", out->detail, (unsigned)out->crc32);
    return 0;
}

const uint8_t *kern_inst_frame_pool_ptr(size_t *out_bytes)
{
    if (out_bytes) *out_bytes = g_frame_last_bytes;
    return g_frame_pool;
}

uint32_t kern_inst_job_count(void) { return g_job_count; }

bool kern_inst_job_get(uint32_t index, lantern_job_t *out)
{
    if (index >= g_job_count || !out) return false;
    *out = g_jobs[index];
    return true;
}

bool kern_inst_job_find(uint32_t job_id, lantern_job_t *out)
{
    for (uint32_t i = 0; i < g_job_count; i++) {
        if (g_jobs[i].id == job_id) {
            if (out) *out = g_jobs[i];
            return true;
        }
    }
    return false;
}

bool kern_inst_has_active_capture_job(void)
{
    if (g_sim_active_capture) return true;
    for (uint32_t i = 0; i < g_job_count; i++) {
        if (g_jobs[i].is_capture &&
            (g_jobs[i].state == LANTERN_JOB_QUEUED || g_jobs[i].state == LANTERN_JOB_RUNNING)) {
            return true;
        }
    }
    return false;
}

uint32_t kern_inst_active_job_count(void)
{
    uint32_t n = g_sim_active_capture ? 1U : 0U;
    for (uint32_t i = 0; i < g_job_count; i++) {
        if (g_jobs[i].state == LANTERN_JOB_QUEUED || g_jobs[i].state == LANTERN_JOB_RUNNING)
            n++;
    }
    return n;
}

void kern_inst_cancel_pending_jobs(void)
{
    g_sim_active_capture = false;
    for (uint32_t i = 0; i < g_job_count; i++) {
        if (g_jobs[i].state == LANTERN_JOB_QUEUED || g_jobs[i].state == LANTERN_JOB_RUNNING) {
            g_jobs[i].state       = (uint8_t)LANTERN_JOB_CANCELLED;
            g_jobs[i].finished_ms = kern_time_ms();
        }
    }
}

void kern_inst_timing_sample(lantern_timing_sample_t *out)
{
    if (!out) return;
    out->cntvct_ticks   = lantern_cntvct();
    out->disp_commit_us = kern_disp_last_commit_us();
    out->disp_commits   = kern_disp_commit_count();
    out->pwch0_trg      = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x00UL);
    out->pwch0_intflg   = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x20UL);
    out->pwch0_pwsa0_l  = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x40UL);
    out->pwch0_lsize    = lantern_mmio_read32(S5II_IMPRO_PWCH0_BASE + 0x80UL);
    out->disp_gr0_addr  = lantern_mmio_read32(S5II_DISP_PIPE1_GR0_ADDR);
}

/* ============================================================================
 * Direct Internal Bayer RAW — Gate G1 Read-Only Hardware Probe (\DATA\RAWPROBE.TXT)
 *
 * 100% READ-ONLY MMIO/RAM snapshot of IMX410 active mode, SENTOP, SRO0..2_TOP,
 * B2B0..2_TOP, all SEN/SRO/B2B P2M & PWCH channels, and B2R_PIPE0..1.
 * ============================================================================ */
static uint64_t read_mmio64_pair(uintptr_t addr)
{
    uint32_t lo = lantern_mmio_read32(addr);
    uint32_t hi = lantern_mmio_read32(addr + 4UL);
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static int sensor_raster(uint32_t *width, uint32_t *height, uint32_t *binning)
{
    uint64_t ptr = read_mmio64_pair(S5II_IMX410_MODE_PTR_VA);
    uint64_t rel = ptr - S5II_IMX410_MODES_BASE_VA;
    int mode = -1;
    uint32_t active_w = 0, active_h = 0, bin = 0;
    if (rel < S5II_IMX410_MODE_COUNT * S5II_IMX410_MODE_STRIDE &&
        rel % S5II_IMX410_MODE_STRIDE == 0) {
        mode = (int)(rel / S5II_IMX410_MODE_STRIDE);
        active_w = lantern_mmio_read32(ptr + 0x3cU) >> 16;
        active_h = lantern_mmio_read32(ptr + 0x40U) & 0xffffU;
        bin = lantern_mmio_read32(ptr + 0x24U);
    }
    *width = active_w;
    *height = active_h;
    *binning = bin;
    return mode;
}

int kern_raw_sensor_info(uint32_t *width, uint32_t *height, uint32_t *binning)
{
    return sensor_raster(width, height, binning);
}

bool kern_raw_sensor_covers(unsigned w, unsigned h)
{
    uint32_t sw, sh, bin;
    return sensor_raster(&sw, &sh, &bin) >= 0 && bin == 0x10001U && sw >= w && sh >= h;
}

/* The selected MOV format and the active live-view path can differ. The
 * descriptor and crop are RAM reads only, also safe during a mode change. */
lb_sensor_t kern_sensor_live(void)
{
    lb_sensor_t s;
    s.mode = sensor_raster(&s.width, &s.height, &s.bin);
    s.crop_w = lantern_mmio_read32(0x1172C1FF8UL);
    s.crop_h = lantern_mmio_read32(0x1172C1FFCUL);
    return s;
}

bool kern_sensor_open_gate(lb_sensor_t s)
{
    return s.mode == 1 && s.width == 6064 && s.height == 4040 &&
           s.bin == 0x10001U && s.crop_w == 5952 && s.crop_h == 3968;
}

/* FW 3.7 recording configuration. Read the MOV slot only as MOV.
 * +0x59ae is the AVCHD slot even with the dial set to Creative Video. */
static uint32_t movie_format(void) { return (lantern_mmio_read32(0x116091AD8UL) >> 16) & 255U; }
static uint32_t movie_quality(void) { return lantern_mmio_read32(0x116092590UL) >> 16; }
bool kern_movie_mov_quality(uint32_t *qid)
{
    if (movie_format() != 6U) return false;
    *qid = movie_quality();
    return true;
}
static uint32_t movie_area(void) { return (lantern_mmio_read32(0x1160924D8UL) >> 16) & 255U; }

static uint32_t mmio_byte(uintptr_t a)
{
    return (lantern_mmio_read32(a & ~(uintptr_t)3U) >> ((a & 3U)*8U)) & 0xffU;
}

/* FW 3.7 calls 0x11d25e980 with contexts from the literals at 0x11ce9dfb8
 * and 0x11cd7d320. 0x11d25c9e0 looks up ctx+0x1c. Keep these observations
 * independent of the capture gate until we know which follows standby. */
static uint32_t sensor_drive(unsigned i)
{
    return lantern_mmio_read32((i ? 0x1172B7DA8UL : 0x1172B7D58UL) + 0x1cU);
}

static uint32_t drive_rate(uint32_t slot)
{
    if (slot >= 96U) return 0;
    uint32_t pair = lantern_mmio_read32(0x11EAB8470UL + (slot & ~1U)*2U);
    uint32_t rate = (pair >> ((slot & 1U)*16U)) & 0xffffU;
    return rate == 0xffffU ? 0U : rate;
}

/* Resolve the two stock drive requests separately from the active descriptor.
 * Read only the fixed tables. Never dereference a pointer from a dispatch entry. */
typedef struct {
    uint32_t slot, hz100;
    int dispatch, mode;
} sensor_route_t;

static int dispatch_mode(unsigned id)
{
    if (id >= 25U) return -1;
    uintptr_t entry = 0x11EADA6B0UL + 16UL * id;
    if (read_mmio64_pair(entry) != id) return -1;
    uint64_t delta = read_mmio64_pair(entry + 8U) - S5II_IMX410_MODES_BASE_VA;
    if (delta >= S5II_IMX410_MODE_COUNT * S5II_IMX410_MODE_STRIDE ||
        delta % S5II_IMX410_MODE_STRIDE) return -1;
    return (int)(delta / S5II_IMX410_MODE_STRIDE);
}

static sensor_route_t sensor_route(unsigned i)
{
    uint32_t slot = sensor_drive(i);
    sensor_route_t r = {slot, drive_rate(slot), -1, -1};
    if (slot < 96U) {
        uint32_t d = lantern_mmio_read32(0x11EAB4C30UL + 4UL * slot);
        if (d < 25U) {
            r.dispatch = (int)d;
            r.mode = dispatch_mode(d);
        }
    }
    return r;
}

/* FW 3.7, issue 18. 0x11d375b20 reads +0x110 during the first drive
 * selection. The movie standby branch at 0x11d25a598 can replace that
 * selection. 0x11d262440 checks +0x111 through 0x11d376530 for value 2.
 * Menu item 0x114e has separate saved, camera and sensor-task copies.
 * Observe them only. The camera must reconfigure the entire live pipeline. */
#define MOV_AF_SAVED_VA  0x10F81FF3EUL
#define MOV_AF_CAMERA_VA 0x116092952UL
#define MOV_AF_SENSOR_VA 0x1172B9931UL

/* The last check in 0x11d262440 calls 0x11cf2f270. */
static uint32_t standby_inhibit(void) { return (mmio_byte(0x10F88882EUL) >> 1) & 1U; }

static const char *standby_verdict(sensor_route_t a, sensor_route_t b)
{
    if (a.mode < 0 || b.mode < 0) return "UNKNOWN";
    if (a.mode != b.mode) return "MIXED";
    if (a.mode == 12) return "BINNED";
    if (a.mode == 1) return "FULL";
    return "OTHER";
}

void kern_sensor_hint(lb_sensor_t s, char *out, size_t cap)
{
    uint32_t qid = movie_quality();
    if (kern_sensor_open_gate(s))
        snprintf(out, cap, "6K live  5952x3968  1x1");
    else if (s.mode < 0 || !s.width || !s.height)
        snprintf(out, cap, "No live sensor. Return to movie live view");
    else if (s.mode == 12 && s.bin == 0x20002U && movie_format() == 6 &&
             qid >= 0x138U && qid <= 0x13bU) {
        sensor_route_t a = sensor_route(0), b = sensor_route(1);
        if (!movie_area() && a.mode == 12 && b.mode == 12 && dispatch_mode(1) == 1 &&
            mmio_byte(MOV_AF_SENSOR_VA) < 2 && mmio_byte(MOV_AF_SAVED_VA) < 2 &&
            mmio_byte(MOV_AF_CAMERA_VA) < 2 && !standby_inhibit())
            snprintf(out, cap, "M12 2x2. Try Video > Focus > Continuous AF > MODE2");
        else
            snprintf(out, cap, "M12 2x2 live. Check 6K 3:2 FULL and SENDUAL.TXT");
    } else if (s.bin == 0x20002U)
        snprintf(out, cap, "M%d 2x2 live. Use Creative Video, 6K 3:2 FULL", s.mode);
    else if (s.mode == 1 && s.bin == 0x10001U)
        snprintf(out, cap, "Crop %ux%u. Set 6K 3:2 FULL, check E-Stab", s.crop_w, s.crop_h);
    else
        snprintf(out, cap, "M%d %ux%u. Set Creative Video, 6K 3:2 FULL", s.mode, s.width, s.height);
}

typedef struct {
    uint32_t setting, flag12, f22, f4f4, f4fc, a414;
    uint32_t af_saved, af_camera, af_sensor, inhibit;
} standby_drive_t;

static standby_drive_t standby_drive(void)
{
    const uintptr_t set = 0x1172B9820UL;
    standby_drive_t s = {
        mmio_byte(set + 0x110U), lantern_mmio_read32(0x10FA5D7E0UL + 4U*12U),
        mmio_byte(set + 0x22U), mmio_byte(set + 0x4F4U),
        lantern_mmio_read32(set + 0x4FCU) & 0xffffU,
        lantern_mmio_read32(0x115D5A1B0UL + 0x414U) & 0xffffU,
        mmio_byte(MOV_AF_SAVED_VA), mmio_byte(MOV_AF_CAMERA_VA), mmio_byte(MOV_AF_SENSOR_VA),
        standby_inhibit(),
    };
    return s;
}

size_t kern_sensor_report(char *buf, size_t cap)
{
    sensor_route_t a = sensor_route(0), b = sensor_route(1);
    standby_drive_t sd = standby_drive();
    return (size_t)snprintf(buf, cap,
        "MOVIE_FMT=%u\nMOV_QID=0x%04x\nAREA_FLAG=%u\n"
        "DRIVE_A=%u\nDRIVE_A_HZ100=%u\nDISPATCH_A=%d\nREQUEST_MODE_A=%d\n"
        "DRIVE_B=%u\nDRIVE_B_HZ100=%u\nDISPATCH_B=%d\nREQUEST_MODE_B=%d\n"
        "DISPATCH1_MODE=%d\nDISPATCH7_MODE=%d\n"
        "STANDBY_SETTING=%u\nSTANDBY_FLAG12=%u\nSTANDBY_FORCE=%u,%u,%u,%u\nSTANDBY_DRIVE=%s\n"
        "CONT_AF_SAVED=%u\nCONT_AF_CAMERA=%u\nCONT_AF_SENSOR=%u\nSTANDBY_INHIBIT=%u\n",
        movie_format(), movie_quality(), movie_area(),
        a.slot, a.hz100, a.dispatch, a.mode, b.slot, b.hz100, b.dispatch, b.mode,
        dispatch_mode(1), dispatch_mode(7),
        sd.setting, sd.flag12, sd.f22, sd.f4f4, sd.f4fc, sd.a414, standby_verdict(a, b),
        sd.af_saved, sd.af_camera, sd.af_sensor, sd.inhibit);
}

/* Issue 18: selected drive inputs as hex for a field-by-field
 * comparison between cameras. Both key builders (0x11d25b2f0 with its getters at
 * 0x11d375780..0x11d375c50, and 0x11d25a3d0) use these fields: settings block
 * 0x1172B9820 (+0x8, +0x22, +0x10C..+0x117, +0x1B3..+0x206, +0x250..+0x264, +0x4F4..+0x50F),
 * run flags 0x10FA5D7E0, status word 0x1172BE1A8, the two drive contexts, the EEPROM
 * mirror u16 0x10F888830 (bit 0 selects a separate key path in 0x11d25a3d0) and
 * 0x115D5A5C4. Settings and calibration values only: any run of 4 or more printable
 * bytes is masked as "..", so no names or text can leave the camera. */
static const struct { const char *name; uintptr_t va; uint32_t len; } k_drv_win[] = {
    { "SET000",   0x1172B9820UL, 0x30 }, { "SET100", 0x1172B9920UL, 0x20 },
    { "SET1B0",   0x1172B99D0UL, 0x60 }, { "SET250", 0x1172B9A70UL, 0x18 },
    { "SET4F0",   0x1172B9D10UL, 0x20 }, { "RUNFLAGS", 0x10FA5D7E0UL, 0x80 },
    { "STATUS",   0x1172BE1A8UL, 0x04 }, { "CTX_A", 0x1172B7D58UL, 0x50 },
    { "CTX_B",    0x1172B7DA8UL, 0x50 }, { "EE8820", 0x10F888820UL, 0x20 },
    { "A400",     0x115D5A5B0UL, 0x20 },
};

size_t kern_sensor_drive_state(char *buf, size_t cap)
{
    static const char hx[] = "0123456789abcdef";
    size_t n = (size_t)snprintf(buf, cap, "DRV_SCHEMA=drv-v1\n");
    for (unsigned w = 0; w < sizeof(k_drv_win) / sizeof(k_drv_win[0]); ++w) {
        uint8_t d[0x80];
        bool text[0x80] = {false};
        uint32_t len = k_drv_win[w].len;
        for (uint32_t i = 0; i < len; ++i) d[i] = (uint8_t)mmio_byte(k_drv_win[w].va + i);
        for (uint32_t i = 0; i < len; ) {
            uint32_t e = i;
            while (e < len && d[e] >= 0x20U && d[e] < 0x7fU) ++e;
            if (e - i >= 4U) for (uint32_t k = i; k < e; ++k) text[k] = true;
            i = e + 1U;
        }
        if (n + 16U + 2U * len >= cap) break;
        n += (size_t)snprintf(buf + n, cap - n, "DRV_%s=", k_drv_win[w].name);
        for (uint32_t i = 0; i < len; ++i) {
            buf[n++] = text[i] ? '.' : hx[d[i] >> 4];
            buf[n++] = text[i] ? '.' : hx[d[i] & 15U];
        }
        buf[n++] = '\n';
        buf[n] = '\0';
    }
    return n;
}

typedef struct {
    lb_sensor_t live;
    sensor_route_t a, b;
    uint32_t hidden, rec, shutter, format, mov_qid, area;
    int d1, d7;
    standby_drive_t sb;
} sensor_sample_t;
enum { TRACE_CAP = 40 };
static struct {
    bool active;
    unsigned count, samples;
    uint32_t start, last;
    struct { uint32_t ms; sensor_sample_t value; } changes[TRACE_CAP];
} trace;

bool kern_sensor_trace_active(void) { return trace.active; }

/* Shell context only. Keep the first transition and stop at capacity.
 * Never call the file broker from the stock recording path. */
void kern_sensor_trace_tick(void)
{
    if (!trace.active || trace.count == TRACE_CAP) return;
    uint32_t now = kern_time_ms();
    if (trace.samples && now - trace.last < 100U) return;
    trace.last = now;
    ++trace.samples;
    sensor_sample_t sample = {kern_sensor_live(), sensor_route(0), sensor_route(1),
                              !kern_os_is_visible(), kern_input_camera_rec_count(),
                              kern_input_camera_shutter_count(), movie_format(), movie_quality(),
                              movie_area(), dispatch_mode(1), dispatch_mode(7), standby_drive()};
    if (trace.count && !memcmp(&trace.changes[trace.count-1].value, &sample, sizeof(sample))) return;
    trace.changes[trace.count].ms = now - trace.start;
    trace.changes[trace.count++].value = sample;
}

int kern_sensor_trace_toggle(char *detail, size_t cap)
{
    bool starting = !trace.active;
    if (starting) {
        if (kern_rcm_trace_active()) {
            snprintf(detail, cap, "Save RCM trace first");
            return -16;
        }
        if (kern_movie_active()) {
            snprintf(detail, cap, "ERR disarm Direct Movie or Mirror first");
            return -16;
        }
        memset(&trace, 0, sizeof(trace));
        trace.active = true;
        trace.start = kern_time_ms();
    } else trace.last = kern_time_ms() - 100U;
    kern_sensor_trace_tick();
    static char buf[12288] __attribute__((aligned(64)));
    char path[64];
    bool any_ready = false, hidden_ready = false;
    size_t n = snprintf(buf, sizeof(buf),
        "SCHEMA=sentrace-v5\nSTATUS=%s\nDOT=OFF_WHILE_HIDDEN\nSAMPLES=%u\nCHANGES=%u\nFULL=%u\nDURATION_MS=%u\n"
        "ms hidden rec_edges shutter_edges mode active bin crop driveA hz100A driveB hz100B ready "
        "fmt mov_qid area dispatchA requestA dispatchB requestB d1_mode d7_mode sb_setting sb_flag12 sb_force af_saved af_camera af_sensor sb_inhibit\n",
        starting ? "ARMED" : "SAVED", trace.samples, trace.count, trace.count == TRACE_CAP, kern_time_ms() - trace.start);
    for (unsigned i = 0; i < trace.count; ++i) {
        sensor_sample_t v = trace.changes[i].value;
        lb_sensor_t s = v.live;
        bool ready = kern_sensor_open_gate(s);
        any_ready |= ready;
        hidden_ready |= ready && v.hidden;
        int len = snprintf(buf+n, sizeof(buf)-n, "%u %u %u %u %d %ux%u %ux%u %ux%u %u %u %u %u %u "
                           "%u 0x%04x %u %d %d %d %d %d %d %u %u %u,%u,%u,%u %u %u %u %u\n",
                           trace.changes[i].ms, v.hidden, v.rec, v.shutter, s.mode, s.width, s.height,
                           s.bin & 0xffffU, s.bin >> 16, s.crop_w, s.crop_h, v.a.slot, v.a.hz100,
                           v.b.slot, v.b.hz100, (unsigned)ready, v.format, v.mov_qid, v.area,
                           v.a.dispatch, v.a.mode, v.b.dispatch, v.b.mode, v.d1, v.d7,
                           v.sb.setting, v.sb.flag12, v.sb.f22, v.sb.f4f4, v.sb.f4fc, v.sb.a414,
                           v.sb.af_saved, v.sb.af_camera, v.sb.af_sensor, v.sb.inhibit);
        if (len <= 0 || (size_t)len >= sizeof(buf)-n) {
            snprintf(detail, cap, "ERR sensor trace too large");
            return -28;
        }
        n += (size_t)len;
    }
    /* Save a baseline before handing control to stock. Never stream trace
     * data to the card during REC. Blank any previous, longer trace. */
    memset(buf+n, '\n', sizeof(buf)-n);
    int rc = kern_broker_file_write("\\DATA\\SENTRACE.TXT", buf, sizeof(buf), path, sizeof(path));
    if (rc) {
        if (starting) trace.active = false;
        snprintf(detail, cap, "ERR saving sensor trace (%d). SET to retry", rc);
    } else if (starting) {
        lantern_log_printf("SENTRACE: armed, stock display during passthrough\n");
        kern_log_flush_sd(true);
        snprintf(detail, cap, "Trace on, dot off. Hold AF-ON, test, return to save");
    } else {
        trace.active = false;
        const char *result = trace.count == TRACE_CAP ? "Trace full" :
                             kern_sensor_open_gate(kern_sensor_live()) ? "6K live now" :
                             hidden_ready ? "6K seen in camera, gone now" :
                             any_ready ? "6K seen earlier, gone now" : "No 6K seen";
        snprintf(detail, cap, "%s  SENTRACE.TXT saved", result);
    }
    return rc;
}

/* Record the three distinct rasters at capture time. The sensor descriptor
 * and ISP crop do not tell us how many samples reached the Bayer tap. */
size_t kern_raw_readout(char *buf, size_t cap)
{
    lb_sensor_t s = kern_sensor_live();
    return (size_t)snprintf(buf, cap,
        "SENSOR_MODE=%d\nSENSOR_ACTIVE=%ux%u\nSENSOR_BIN=%ux%u\nISP_CROP=%ux%u\nB2B_WINDOW=%ux%u\n",
        s.mode, s.width, s.height, s.bin & 0xffffU, s.bin >> 16, s.crop_w, s.crop_h,
        lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x5cU) & 0xffffU,
        (lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x58U) & 0xffffU) * 2U);
}

static size_t append_p2m_row(char *buf, size_t pos, size_t cap, const char *name, uintptr_t base)
{
    if (pos + 160U >= cap) return pos;
    uint32_t trg  = lantern_mmio_read32(base + 0x00UL);
    uint32_t paen = lantern_mmio_read32(base + 0x04UL);
    uint32_t ctl  = lantern_mmio_read32(base + 0x08UL);
    uint32_t ofs  = lantern_mmio_read32(base + 0x0CUL);
    uint32_t vs   = lantern_mmio_read32(base + 0x50UL) & 0xFFFFU;
    uint32_t hs   = lantern_mmio_read32(base + 0x54UL) & 0xFFFFU;
    uint32_t vw   = lantern_mmio_read32(base + 0x58UL) & 0xFFFFU;
    uint32_t hw   = lantern_mmio_read32(base + 0x5CUL) & 0xFFFFU;
    return pos + (size_t)snprintf(buf + pos, cap - pos,
        "P2M %-10s base=0x%08lx trg=0x%x paen=0x%x ctl=0x%08x ofs=0x%x crop=%u,%u size=%ux%u\n",
        name, (unsigned long)base, (unsigned)trg, (unsigned)paen, (unsigned)ctl,
        (unsigned)ofs, (unsigned)hs, (unsigned)vs, (unsigned)hw, (unsigned)vw);
}

static size_t append_pwch_row(char *buf, size_t pos, size_t cap, const char *name, uintptr_t base,
                              uint8_t *active_cnt, lantern_raw_probe_summary_t *sum)
{
    if (pos + 240U >= cap) return pos;
    uint32_t trg   = lantern_mmio_read32(base + 0x00UL);
    uint32_t paen  = lantern_mmio_read32(base + 0x04UL);
    uint32_t pws   = lantern_mmio_read32(base + 0x08UL);
    uint32_t axctl = lantern_mmio_read32(base + 0x0CUL);
    uint32_t ctl   = lantern_mmio_read32(base + 0x10UL);
    uint32_t scctl = lantern_mmio_read32(base + 0x14UL);
    uint32_t abctl = lantern_mmio_read32(base + 0x18UL);
    uint32_t intf  = lantern_mmio_read32(base + 0x20UL);
    uint64_t sa0   = read_mmio64_pair(base + 0x40UL);
    uint64_t sa1   = read_mmio64_pair(base + 0x48UL);
    uint64_t sa2   = read_mmio64_pair(base + 0x50UL);
    uint64_t sa3   = read_mmio64_pair(base + 0x58UL);
    uint32_t lsize = lantern_mmio_read32(base + 0x80UL);
    uint32_t pwdw  = lantern_mmio_read32(base + 0x84UL);
    uint32_t bmoni = lantern_mmio_read32(base + 0x88UL);

    bool active = ((trg & 1U) != 0U) || (paen != 0U) || (lsize != 0U);
    if (active) {
        if (active_cnt) (*active_cnt)++;
        if (sum && !sum->first_active_name[0]) {
            strncpy(sum->first_active_name, name, sizeof(sum->first_active_name) - 1);
            sum->first_active_pwsa   = sa0;
            sum->first_active_stride = lsize;
        }
    }
    return pos + (size_t)snprintf(buf + pos, cap - pos,
        "PWCH %-10s base=0x%08lx act=%u trg=0x%x paen=0x%x pws=0x%x ax=0x%x ctl=0x%x "
        "sc=0x%x ab=0x%x iflg=0x%x lsize=%u dw=%u bmoni=0x%x "
        "sa0=0x%09lx sa1=0x%09lx sa2=0x%09lx sa3=0x%09lx\n",
        name, (unsigned long)base, active ? 1U : 0U, (unsigned)trg, (unsigned)paen,
        (unsigned)pws, (unsigned)axctl, (unsigned)ctl, (unsigned)scctl, (unsigned)abctl,
        (unsigned)intf, (unsigned)lsize, (unsigned)pwdw, (unsigned)bmoni,
        (unsigned long)sa0, (unsigned long)sa1, (unsigned long)sa2, (unsigned long)sa3);
}

int kern_inst_raw_probe_export(lantern_raw_probe_summary_t *out)
{
    if (!g_export_buf || g_export_cap < 8192U)
        return -1;

    lantern_raw_probe_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_RAW_PROBE, true);

    uint64_t ticks      = lantern_cntvct();
    uint32_t uptime_ms  = kern_time_ms();
    uint64_t sensor_ptr = read_mmio64_pair(S5II_IMX410_MODE_PTR_VA);
    uint64_t b2r0_mmio  = read_mmio64_pair(S5II_B2R_PIPE0_MMIO);
    uint64_t b2r1_mmio  = read_mmio64_pair(S5II_B2R_PIPE1_MMIO);
    uint64_t b2r0_bss   = read_mmio64_pair(S5II_B2R_PIPE0_BSS);
    uint64_t b2r1_bss   = read_mmio64_pair(S5II_B2R_PIPE1_BSS);
    sum.sensor_ptr      = sensor_ptr;
    sum.b2r0_addr       = b2r0_mmio;

    size_t pos = 0, cap = g_export_cap;
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — DIRECT BAYER RAW HW PROBE (READ-ONLY)\n"
        "SCHEMA=rawprobe-v1\n"
        "FW_ID=%s\n"
        "CNTVCT=%lu\n"
        "UPTIME_MS=%u\n"
        "SENSOR_PTR=0x%09lx\n"
        "B2R_PIPE0_MMIO=0x%09lx\n"
        "B2R_PIPE0_BSS=0x%09lx\n"
        "B2R_PIPE1_MMIO=0x%09lx\n"
        "B2R_PIPE1_BSS=0x%09lx\n",
        LANTERN_FW_ID_STR, (unsigned long)ticks, (unsigned)uptime_ms,
        (unsigned long)sensor_ptr,
        (unsigned long)b2r0_mmio, (unsigned long)b2r0_bss,
        (unsigned long)b2r1_mmio, (unsigned long)b2r1_bss);

    pos += kern_raw_readout(g_export_buf + pos, cap - pos);
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos, "SEN_6K_READY=%u\n",
                            (unsigned)kern_sensor_open_gate(kern_sensor_live()));
    pos += kern_sensor_report(g_export_buf + pos, cap - pos);
    pos += kern_sensor_drive_state(g_export_buf + pos, cap - pos);

    /* SENTOP (0x16000000) */
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "TOP SENTOP base=0x%08lx sr=0x%08x clkstp=0x%016lx macro1=0x%016lx macro2=0x%016lx "
        "ctl1_0=0x%016lx ctl1_1=0x%016lx ctl1_2=0x%016lx ctl2=0x%016lx "
        "chout=0x%08x ctl3=0x%016lx\n",
        (unsigned long)S5II_IMPRO_SENTOP_BASE,
        (unsigned)lantern_mmio_read32(S5II_IMPRO_SENTOP_BASE + 0x00UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x08UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x10UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x18UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x20UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x28UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x30UL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x40UL),
        (unsigned)lantern_mmio_read32(S5II_IMPRO_SENTOP_BASE + 0x1DCUL),
        (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x228UL));

    /* SRO[0..2].SROTOP (0x16100000 + u*0x8000) */
    for (uint32_t u = 0; u < 3U; u++) {
        uintptr_t tb = S5II_IMPRO_SROTOP_BASE + (uintptr_t)u * S5II_IMPRO_SRO_STRIDE;
        char tname[16];
        snprintf(tname, sizeof(tname), "SRO%u_TOP", (unsigned)u);
        if (pos + 200U < cap) {
            pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                "TOP %-8s base=0x%08lx sr=0x%08x clkstp=0x%08x ctl1=0x%016lx "
                "ctl2=0x%08x dwctl=0x%08x chout=0x%08x ctl3=0x%08x cstop=0x%08x cmoni=0x%08x\n",
                tname, (unsigned long)tb,
                (unsigned)lantern_mmio_read32(tb + 0x00UL),
                (unsigned)lantern_mmio_read32(tb + 0x04UL),
                (unsigned long)read_mmio64_pair(tb + 0x10UL),
                (unsigned)lantern_mmio_read32(tb + 0x18UL),
                (unsigned)lantern_mmio_read32(tb + 0x1CUL),
                (unsigned)lantern_mmio_read32(tb + 0x50UL),
                (unsigned)lantern_mmio_read32(tb + 0x60UL),
                (unsigned)lantern_mmio_read32(tb + 0xA0UL),
                (unsigned)lantern_mmio_read32(tb + 0xA4UL));
        }
    }

    /* B2B[0..2].B2BTOP (0x16200000 + u*0x8000) */
    for (uint32_t u = 0; u < 3U; u++) {
        uintptr_t tb = S5II_IMPRO_B2BTOP_BASE + (uintptr_t)u * S5II_IMPRO_B2B_STRIDE;
        char tname[16];
        snprintf(tname, sizeof(tname), "B2B%u_TOP", (unsigned)u);
        if (pos + 160U < cap) {
            pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                "TOP %-8s base=0x%08lx sr=0x%08x clkstp=0x%08x ctl1=0x%016lx ctl2=0x%08x\n",
                tname, (unsigned long)tb,
                (unsigned)lantern_mmio_read32(tb + 0x00UL),
                (unsigned)lantern_mmio_read32(tb + 0x04UL),
                (unsigned long)read_mmio64_pair(tb + 0x10UL),
                (unsigned)lantern_mmio_read32(tb + 0x18UL));
        }
    }

    /* SEN.P2M[0..7] & SEN.PWCH[0..7] */
    for (uint32_t ch = 0; ch < 8U; ch++) {
        char nm[16];
        snprintf(nm, sizeof(nm), "SEN_P2M%u", (unsigned)ch);
        pos = append_p2m_row(g_export_buf, pos, cap, nm, S5II_IMPRO_P2M0_BASE + (uintptr_t)ch * 0x100UL);
    }
    for (uint32_t ch = 0; ch < 8U; ch++) {
        char nm[16];
        snprintf(nm, sizeof(nm), "SEN_PWCH%u", (unsigned)ch);
        pos = append_pwch_row(g_export_buf, pos, cap, nm,
                              S5II_IMPRO_PWCH0_BASE + (uintptr_t)ch * 0x100UL,
                              &sum.sen_active_cnt, &sum);
    }

    /* SRO[0..2].P2M[0..1] & SRO[0..2].PWCH[0..1] */
    for (uint32_t u = 0; u < 3U; u++) {
        for (uint32_t ch = 0; ch < 2U; ch++) {
            char nm[16];
            snprintf(nm, sizeof(nm), "SRO%u_P2M%u", (unsigned)u, (unsigned)ch);
            pos = append_p2m_row(g_export_buf, pos, cap, nm,
                                 S5II_IMPRO_SRO0_P2M0_BASE + (uintptr_t)u * S5II_IMPRO_SRO_STRIDE + (uintptr_t)ch * 0x100UL);
        }
        for (uint32_t ch = 0; ch < 2U; ch++) {
            char nm[16];
            snprintf(nm, sizeof(nm), "SRO%u_PWCH%u", (unsigned)u, (unsigned)ch);
            pos = append_pwch_row(g_export_buf, pos, cap, nm,
                                  S5II_IMPRO_SRO0_PWCH0_BASE + (uintptr_t)u * S5II_IMPRO_SRO_STRIDE + (uintptr_t)ch * 0x100UL,
                                  &sum.sro_active_cnt, &sum);
        }
    }

    /* B2B[0..2].P2M[0..1] & B2B[0..2].PWCH[0..1] */
    for (uint32_t u = 0; u < 3U; u++) {
        for (uint32_t ch = 0; ch < 2U; ch++) {
            char nm[16];
            snprintf(nm, sizeof(nm), "B2B%u_P2M%u", (unsigned)u, (unsigned)ch);
            pos = append_p2m_row(g_export_buf, pos, cap, nm,
                                 S5II_IMPRO_B2B0_P2M0_BASE + (uintptr_t)u * S5II_IMPRO_B2B_STRIDE + (uintptr_t)ch * 0x100UL);
        }
        for (uint32_t ch = 0; ch < 2U; ch++) {
            char nm[16];
            snprintf(nm, sizeof(nm), "B2B%u_PWCH%u", (unsigned)u, (unsigned)ch);
            pos = append_pwch_row(g_export_buf, pos, cap, nm,
                                  S5II_IMPRO_B2B0_PWCH0_BASE + (uintptr_t)u * S5II_IMPRO_B2B_STRIDE + (uintptr_t)ch * 0x100UL,
                                  &sum.b2b_active_cnt, &sum);
        }
    }

    if (pos + 128U < cap) {
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
            "SUMMARY sen_active=%u sro_active=%u b2b_active=%u first=%s\n",
            (unsigned)sum.sen_active_cnt, (unsigned)sum.sro_active_cnt,
            (unsigned)sum.b2b_active_cnt,
            sum.first_active_name[0] ? sum.first_active_name : "NONE");
    }

    char actual[64];
    actual[0] = '\0';
    int rc = kern_broker_file_write("\\DATA\\RAWPROBE.TXT", g_export_buf, pos, actual, sizeof(actual));
    if (rc != 0) {
        job->state        = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms  = kern_time_ms();
        job->result_code  = rc;
        job->export_state = (uint8_t)LANTERN_EXPORT_FAILED;
        job->result_vocab = (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        snprintf(sum.detail, sizeof(sum.detail), "RAWPROBE write FAILED rc=%d", rc);
        strncpy(job->detail, sum.detail, sizeof(job->detail) - 1);
        if (out) *out = sum;
        return rc;
    }

    sum.bytes_written = (uint32_t)pos;
    strncpy(sum.out_path, actual[0] ? actual : "\\DATA\\RAWPROBE.TXT", sizeof(sum.out_path) - 1);
    snprintf(sum.detail, sizeof(sum.detail), "OK SEN:%u SRO:%u B2B:%u -> %s",
             (unsigned)sum.sen_active_cnt, (unsigned)sum.sro_active_cnt,
             (unsigned)sum.b2b_active_cnt, sum.out_path);

    job->state         = (uint8_t)LANTERN_JOB_DONE;
    job->finished_ms   = kern_time_ms();
    job->result_code   = 0;
    job->export_state  = (uint8_t)LANTERN_EXPORT_DONE;
    job->result_vocab  = (uint8_t)LANTERN_RES_OK;
    job->bytes_written = (uint32_t)pos;
    strncpy(job->detail, sum.detail, sizeof(job->detail) - 1);
    lantern_log_printf("INST: raw_probe %s (%u B)\n", sum.detail, (unsigned)pos);
    if (out) *out = sum;
    return 0;
}

/* ============================================================================
 * Direct Internal Bayer RAW — Gate G3 Multi-Chunk DFS SD Write Benchmark
 *
 * Sweeps direct dfs_write() chunk sizes: 64 KiB, 256 KiB, 1 MiB, 4 MiB
 * (16 MiB per pass on camera, bounded on host test). Pure integer math (0 FP!).
 * ============================================================================ */
int kern_inst_sd_bench_prog(uint32_t total_mib, lantern_sd_bench_result_t *out,
                            lantern_sd_bench_cb_t cb, void *cb_ctx)
{
    if (!g_frame_pool || g_frame_pool_cap < 65536U || !g_export_buf || g_export_cap < 4096U)
        return -1;

    lantern_sd_bench_result_t res;
    memset(&res, 0, sizeof(res));
    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_SD_BENCH, false);

    static const uint32_t k_sweep_kib[4] = { 64U, 256U, 1024U, 4096U };
    static const char *const k_sweep_lbl[4] = { "64K", "256K", "1M", "4M" };

    /* Fill up to 4 MiB (or g_frame_pool_cap on host) with non-compressible xorshift32 */
    uint32_t fill_bytes = (g_frame_pool_cap >= 4U * 1048576U) ? (4U * 1048576U) : (uint32_t)g_frame_pool_cap;
    uint32_t x = 0x13579BDFU;
    uint32_t *wptr = (uint32_t *)g_frame_pool;
    uint32_t words = fill_bytes / 4U;
    for (uint32_t i = 0; i < words; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        wptr[i] = x;
    }

    uint32_t pass_bytes = (total_mib == 0U) ? (16U * 1048576U) : (total_mib * 1048576U);
    if (pass_bytes > 32U * 1048576U) pass_bytes = 32U * 1048576U;
#ifdef LANTERN_HOST_TEST
    pass_bytes = 4U * 65536U; /* 256 KiB per pass for fast host tests */
#endif

    size_t pos = 0, cap = g_export_cap;
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — MULTI-CHUNK & 64M SUSTAINED SD BENCHMARK (GATE G3)\n"
        "SCHEMA=sdbench-v3\n"
        "FW_ID=%s\n"
        "PASS_BYTES=%u\n"
        "# SWEEP LABEL DFS_CHUNK_B BYTES TOTAL_MS MBPS MIN_MS AVG_MS MAX_MS RC\n",
        LANTERN_FW_ID_STR, (unsigned)pass_bytes);

    int any_ok = 0;
    uint32_t best_mbps10 = 0;
    uint32_t best_kib    = 64U;
    uint32_t best_min_ms = 0, best_avg_ms = 0, best_max_ms = 0;
    uint32_t best_total_ms = 0, best_chunks = 0, best_bytes = 0;

    for (uint32_t s = 0; s < 4U; s++) {
        if (cb) cb(s, 5U, k_sweep_lbl[s], 0U, false, cb_ctx);
        uint32_t dfs_chunk = k_sweep_kib[s] * 1024U;
        uint32_t io_bytes  = (dfs_chunk >= 1048576U) ? dfs_chunk : 1048576U;
        if (io_bytes > fill_bytes) io_bytes = fill_bytes;
        uint32_t iters = pass_bytes / io_bytes;
        if (iters == 0U) iters = 1U;
        if (iters > 64U) iters = 64U;

        char bin_path[64];
        bin_path[0] = '\0';
        int fd = kern_broker_file_open("\\DATA\\SDBENCH.BIN", LANTERN_FMODE_WRITE, bin_path, sizeof(bin_path));
        if (fd < 1) {
            if (pos + 96U < cap) {
                pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                    "SWEEP %-4s %u 0 0 0.0 0 0 0 %d\n",
                    k_sweep_lbl[s], (unsigned)dfs_chunk, fd);
            }
            if (cb) cb(s, 5U, k_sweep_lbl[s], 0U, true, cb_ctx);
            continue;
        }

        uint64_t t_start   = lantern_cntvct();
        uint64_t min_ticks = UINT64_MAX;
        uint64_t max_ticks = 0;
        uint64_t sum_ticks = 0;
        uint32_t wrote_tot = 0;
        uint32_t done_cnt  = 0;
        int rc = 0;

        for (uint32_t i = 0; i < iters; i++) {
            uint64_t c0 = lantern_cntvct();
            size_t wrote = 0;
            rc = kern_broker_file_write_fd_chunk(fd, g_frame_pool, io_bytes, dfs_chunk, &wrote);
            uint64_t c1 = lantern_cntvct();
            uint64_t dt = (c1 > c0) ? (c1 - c0) : 1ULL;
            if (dt < min_ticks) min_ticks = dt;
            if (dt > max_ticks) max_ticks = dt;
            sum_ticks += dt;
            wrote_tot += (uint32_t)wrote;
#ifndef LANTERN_HOST_TEST
            kern_disp_anti_clear_tick();
#endif
            if (rc != 0 || wrote != io_bytes) {
                if (rc == 0) rc = -6;
                break;
            }
            done_cnt++;
        }

        int crc = kern_broker_file_close(fd);
        uint64_t t_end = lantern_cntvct();
        if (rc == 0 && crc != 0) rc = crc;

        uint64_t total_ticks = (t_end > t_start) ? (t_end - t_start) : 1ULL;
        uint32_t total_ms = (uint32_t)(total_ticks / S5II_TICKS_PER_MS);
        uint32_t min_ms   = done_cnt ? (uint32_t)(min_ticks / S5II_TICKS_PER_MS) : 0U;
        uint32_t avg_ms   = done_cnt ? (uint32_t)((sum_ticks / (uint64_t)done_cnt) / S5II_TICKS_PER_MS) : 0U;
        uint32_t max_ms   = done_cnt ? (uint32_t)(max_ticks / S5II_TICKS_PER_MS) : 0U;
        uint64_t mbps10_u64 = (rc == 0) ? (((uint64_t)wrote_tot * 240ULL) / total_ticks) : 0ULL;
        uint32_t mbps10 = (mbps10_u64 > 99999ULL) ? 99999U : (uint32_t)mbps10_u64;
        res.sweep_mbps_x10[s] = mbps10;
        if (cb) cb(s, 5U, k_sweep_lbl[s], mbps10, true, cb_ctx);

        if (pos + 120U < cap) {
            pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                "SWEEP %-4s %u %u %u %u.%u %u %u %u %d\n",
                k_sweep_lbl[s], (unsigned)dfs_chunk, (unsigned)wrote_tot, (unsigned)total_ms,
                (unsigned)(mbps10 / 10U), (unsigned)(mbps10 % 10U),
                (unsigned)min_ms, (unsigned)avg_ms, (unsigned)max_ms, rc);
        }

        if (rc == 0) {
            any_ok = 1;
            if (mbps10 >= best_mbps10) {
                best_mbps10   = mbps10;
                best_kib      = k_sweep_kib[s];
                best_min_ms   = min_ms;
                best_avg_ms   = avg_ms;
                best_max_ms   = max_ms;
                best_total_ms = total_ms;
                best_chunks   = done_cnt;
                best_bytes    = wrote_tot;
            }
        }
    }

    /* Pass 5: Sustained 64 MiB Endurance Stress Test (16 x 4 MiB chunks) to verify
     * honest post-SLC-cache sustained speed and worst-case card GC stall! */
    if (any_ok) {
        if (cb) cb(4U, 5U, "64M", 0U, false, cb_ctx);
        uint32_t dfs_chunk = best_kib * 1024U;
        uint32_t io_bytes  = fill_bytes;
        uint32_t sust_iters = 16U; /* 16 x 4 MiB = 64 MiB on camera */
#ifdef LANTERN_HOST_TEST
        sust_iters = 4U;
#endif
        char bin_path[64];
        bin_path[0] = '\0';
        int fd = kern_broker_file_open("\\DATA\\SDBENCH.BIN", LANTERN_FMODE_WRITE, bin_path, sizeof(bin_path));
        if (fd >= 1) {
            uint64_t t_start = lantern_cntvct();
            uint64_t max_ticks = 0, tail_ticks = 0;
            uint32_t wrote_tot = 0, tail_bytes = 0, done_cnt = 0;
            int rc = 0;
            for (uint32_t i = 0; i < sust_iters; i++) {
                uint64_t c0 = lantern_cntvct();
                size_t wrote = 0;
                rc = kern_broker_file_write_fd_chunk(fd, g_frame_pool, io_bytes, dfs_chunk, &wrote);
                uint64_t c1 = lantern_cntvct();
                uint64_t dt = (c1 > c0) ? (c1 - c0) : 1ULL;
                if (dt > max_ticks) max_ticks = dt;
                wrote_tot += (uint32_t)wrote;
                /* First 4 chunks (16 MiB) warm/fill SLC cache; measure tail on remaining chunks */
                if (i >= (sust_iters / 4U)) {
                    tail_ticks += dt;
                    tail_bytes += (uint32_t)wrote;
                }
#ifndef LANTERN_HOST_TEST
                kern_disp_anti_clear_tick();
#endif
                if (rc != 0 || wrote != io_bytes) { if (rc == 0) rc = -6; break; }
                done_cnt++;
            }
            int crc = kern_broker_file_close(fd);
            uint64_t t_end = lantern_cntvct();
            if (rc == 0 && crc != 0) rc = crc;

            if (rc == 0 && done_cnt > 0U) {
                uint64_t tot_t = (t_end > t_start) ? (t_end - t_start) : 1ULL;
                uint64_t s64   = ((uint64_t)wrote_tot * 240ULL) / tot_t;
                uint64_t stail = (tail_ticks > 0ULL && tail_bytes > 0U)
                                     ? (((uint64_t)tail_bytes * 240ULL) / tail_ticks) : s64;
                uint64_t smin  = (max_ticks > 0ULL) ? (((uint64_t)io_bytes * 240ULL) / max_ticks) : s64;
                res.sustained_64m_mbps_x10       = (s64   > 99999ULL) ? 99999U : (uint32_t)s64;
                res.sustained_tail_mbps_x10      = (stail > 99999ULL) ? 99999U : (uint32_t)stail;
                res.sustained_min_chunk_mbps_x10 = (smin  > 99999ULL) ? 99999U : (uint32_t)smin;
                res.sustained_max_ms             = (uint32_t)(max_ticks / S5II_TICKS_PER_MS);
                if (res.sustained_max_ms > best_max_ms) best_max_ms = res.sustained_max_ms;
                /* Use honest post-SLC sustained speed if lower than quick 16M sweep! */
                if (res.sustained_tail_mbps_x10 > 0U && res.sustained_tail_mbps_x10 < best_mbps10) {
                    best_mbps10 = res.sustained_tail_mbps_x10;
                }
                if (pos + 220U < cap) {
                    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                        "SUSTAINED_64M_BYTES=%u\n"
                        "SUSTAINED_64M_MBPS=%u.%u\n"
                        "SUSTAINED_TAIL_MBPS=%u.%u\n"
                        "SUSTAINED_MIN_CHUNK_MBPS=%u.%u\n"
                        "SUSTAINED_MAX_MS=%u\n",
                        (unsigned)wrote_tot,
                        (unsigned)(res.sustained_64m_mbps_x10 / 10U), (unsigned)(res.sustained_64m_mbps_x10 % 10U),
                        (unsigned)(res.sustained_tail_mbps_x10 / 10U), (unsigned)(res.sustained_tail_mbps_x10 % 10U),
                        (unsigned)(res.sustained_min_chunk_mbps_x10 / 10U), (unsigned)(res.sustained_min_chunk_mbps_x10 % 10U),
                        (unsigned)res.sustained_max_ms);
                }
                if (cb) cb(4U, 5U, "64M", res.sustained_64m_mbps_x10, true, cb_ctx);
            } else {
                if (cb) cb(4U, 5U, "64M", 0U, true, cb_ctx);
            }
        } else {
            if (cb) cb(4U, 5U, "64M", 0U, true, cb_ctx);
        }
    }

    if (!any_ok) {
        job->state        = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms  = kern_time_ms();
        job->result_code  = -5;
        job->result_vocab = (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        snprintf(res.detail, sizeof(res.detail), "SDBENCH all chunk sizes FAILED");
        strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
        if (out) *out = res;
        return -5;
    }

    res.total_bytes    = best_bytes;
    res.chunk_bytes    = best_kib * 1024U;
    res.chunks_written = best_chunks;
    res.total_ms       = best_total_ms;
    res.mbps_x10       = best_mbps10;
    res.best_chunk_kib = best_kib;
    res.min_chunk_ms   = best_min_ms;
    res.avg_chunk_ms   = best_avg_ms;
    res.max_chunk_ms   = best_max_ms;

    const char *rating = (best_mbps10 >= 1050U) ? "EXCELLENT_V90" :
                         (best_mbps10 >= 500U)  ? "GREAT_V60" :
                         (best_mbps10 >= 320U)  ? "GOOD_V30" :
                         (best_mbps10 >= 200U)  ? "FAIR_BASIC" : "TOO_SLOW";
    const char *v2k_scope = (best_mbps10 >= 210U) ? "PASS" : "BURST_ONLY";
    const char *v2k_log8  = (best_mbps10 >= 330U) ? "PASS" : "BURST_ONLY";
    const char *v2k_loss  = (best_mbps10 >= 490U) ? "PASS" : "BURST_ONLY";
    const char *v3k_cont  = (best_mbps10 >= 730U) ? "PASS" : "BURST_ONLY";

    if (pos + 320U < cap) {
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
            "BEST_CHUNK_KIB=%u\n"
            "SUSTAINED_MBPS=%u.%u\n"
            "CARD_RATING=%s\n"
            "MAX_CHUNK_MS=%u\n"
            "VERDICT_2K_SCOPE_24P=%s\n"
            "VERDICT_2K_OG_LOG8_24P=%s\n"
            "VERDICT_2K_OG_LOSSLESS_24P=%s\n"
            "VERDICT_3K_OG_24P=%s\n"
            "# END_SDBENCH\n",
            (unsigned)best_kib,
            (unsigned)(best_mbps10 / 10U), (unsigned)(best_mbps10 % 10U),
            rating, (unsigned)best_max_ms,
            v2k_scope, v2k_log8, v2k_loss, v3k_cont);
    }

    char rep_path[64];
    rep_path[0] = '\0';
    int wrc = kern_broker_file_write("\\DATA\\SDBENCH.TXT", g_export_buf, pos, rep_path, sizeof(rep_path));
    strncpy(res.out_path, rep_path[0] ? rep_path : "\\DATA\\SDBENCH.TXT", sizeof(res.out_path) - 1);
    snprintf(res.detail, sizeof(res.detail), "Best %u.%uMB/s @%uK (64K:%u.%u 256K:%u.%u 1M:%u.%u 4M:%u.%u)",
             (unsigned)(best_mbps10 / 10U), (unsigned)(best_mbps10 % 10U), (unsigned)best_kib,
             (unsigned)(res.sweep_mbps_x10[0] / 10U), (unsigned)(res.sweep_mbps_x10[0] % 10U),
             (unsigned)(res.sweep_mbps_x10[1] / 10U), (unsigned)(res.sweep_mbps_x10[1] % 10U),
             (unsigned)(res.sweep_mbps_x10[2] / 10U), (unsigned)(res.sweep_mbps_x10[2] % 10U),
             (unsigned)(res.sweep_mbps_x10[3] / 10U), (unsigned)(res.sweep_mbps_x10[3] % 10U));

    job->state         = (wrc == 0) ? (uint8_t)LANTERN_JOB_DONE : (uint8_t)LANTERN_JOB_FAILED;
    job->finished_ms   = kern_time_ms();
    job->result_code   = wrc;
    job->export_state  = (wrc == 0) ? (uint8_t)LANTERN_EXPORT_DONE : (uint8_t)LANTERN_EXPORT_FAILED;
    job->result_vocab  = (wrc == 0) ? (uint8_t)LANTERN_RES_OK : (uint8_t)LANTERN_RES_PIPELINE_ERROR;
    job->bytes_written = best_bytes;
    strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
    lantern_log_printf("INST: sd_bench %s\n", res.detail);
    if (out) *out = res;
    return wrc;
}

int kern_inst_sd_bench(uint32_t total_mib, lantern_sd_bench_result_t *out)
{
    return kern_inst_sd_bench_prog(total_mib, out, NULL, NULL);
}

/* ============================================================================
 * Linux image dump (USB-SSD research, step S0-1 in docs/raw/USB_SSD_RAW_PIPE.md)
 *
 * The Linux core boots from images that stay in RAM for the whole session:
 * zboot + Image.gz, the DTB, and the two RAM-backed squashfs root file systems
 * (slram0/slram1). This copies them to \DATA\LX*.BIN plus a manifest, so the
 * USB host modules (dwc3-milbeaut.ko, xhci-plat-hcd.ko, uhadev.ko) and the
 * kernel configuration can be studied on a computer.
 *
 * Read-only: nothing outside the frame pool and the export buffer is written.
 * Every 4 KiB page is checked with AT S1E1R first; a page that is not mapped
 * as normal memory stops that region before it is touched. After each chunk
 * is written, the source is compared with the copy again, so a region that
 * changed while it was copied is reported instead of silently mixed.
 * ============================================================================ */

#define LXD_SPAN_VA     0x100180000ULL                   /* first byte any region can use */
#define LXD_SPAN_END    0x103700000ULL                   /* Linux RAM starts here */
#define LXD_VA_TO_PA    0x300000000ULL                   /* 0x1_xxxx_xxxx -> 0x4_xxxx_xxxx */
#define LXD_CHUNK       (4U * 1048576U)

typedef enum { LXD_FIXED = 0, LXD_FDT = 1, LXD_SQFS = 2 } lxd_kind_t;

typedef struct {
    const char *name;
    const char *path;
    uint64_t    va;
    uint32_t    max_len;
    uint8_t     kind;
} lxd_region_t;

/* Addresses: docs/S5II_MEMORY_MAP.md (Linux boot images rows). */
static const lxd_region_t k_lxd_regions[] = {
    { "kernel",  "\\DATA\\LXKERN.BIN", 0x100180000ULL, 0x01110000U, LXD_FIXED }, /* zboot + Image.gz */
    { "dtb",     "\\DATA\\LXDTB.BIN",  0x101290000ULL, 0x00010000U, LXD_FDT   },
    { "rootfs1", "\\DATA\\LXRFS1.BIN", 0x1012A0000ULL, 0x00400000U, LXD_SQFS  }, /* slram0 */
    { "rootfs2", "\\DATA\\LXRFS2.BIN", 0x1016A0000ULL, 0x02060000U, LXD_SQFS  }, /* slram1 */
};
#define LXD_REGION_COUNT (sizeof(k_lxd_regions) / sizeof(k_lxd_regions[0]))

#ifdef LANTERN_HOST_TEST
static const uint8_t *g_lxd_test_base = NULL;
static size_t         g_lxd_test_len  = 0;

void kern_inst_linux_dump_set_test_image(const uint8_t *base, size_t len)
{
    g_lxd_test_base = base;
    g_lxd_test_len  = len;
}
#endif

/* Pointer to read `va` through, or NULL when it is outside the dump span. */
static const uint8_t *lxd_src(uint64_t va)
{
    if (va < LXD_SPAN_VA || va >= LXD_SPAN_END) return NULL;
#ifdef LANTERN_HOST_TEST
    if (!g_lxd_test_base || va - LXD_SPAN_VA >= g_lxd_test_len) return NULL;
    return g_lxd_test_base + (va - LXD_SPAN_VA);
#else
    return (const uint8_t *)(uintptr_t)va;
#endif
}

/* True when every 4 KiB page of [va, va + len) translates to normal memory. */
static bool lxd_pages_normal(uint64_t va, uint64_t len)
{
    if (len == 0 || va + len < va || va + len > LXD_SPAN_END) return false;
#ifdef LANTERN_HOST_TEST
    return lxd_src(va) != NULL && lxd_src(va + len - 1U) != NULL;
#else
    for (uint64_t p = va & ~0xFFFULL; p < va + len; p += 0x1000ULL) {
        uint64_t par;
        __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(p) : "memory");
        if (par & 1ULL) return false;                   /* translation fault */
        if (((par >> 56) & 0xF0ULL) == 0ULL) return false; /* device memory */
    }
    return true;
#endif
}

static uint32_t g_lxd_crc_tab[256];

static uint32_t lxd_crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    if (g_lxd_crc_tab[1] == 0U) {
        for (uint32_t i = 0; i < 256U; i++) {
            uint32_t c = i;
            for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320U & (uint32_t)-(int32_t)(c & 1U));
            g_lxd_crc_tab[i] = c;
        }
    }
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = g_lxd_crc_tab[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8);
    return ~crc;
}

static inline uint32_t lxd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline uint64_t lxd_le64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

/* Bytes to copy for one region; 0 when its header is missing. `magic` gets a short note for the manifest. */
static uint32_t lxd_region_len(const lxd_region_t *r, char *magic, size_t magic_cap)
{
    if (!lxd_pages_normal(r->va, 0x1000U)) {
        snprintf(magic, magic_cap, "unmapped");
        return 0;
    }
    const uint8_t *h = lxd_src(r->va);
    if (r->kind == LXD_FDT) {
        uint32_t size = lxd_be32(h + 4);
        if (lxd_be32(h) != 0xD00DFEEDU || size < 0x40U || size > r->max_len) {
            snprintf(magic, magic_cap, "no-fdt(%08x,%u)", (unsigned)lxd_be32(h), (unsigned)size);
            return 0;
        }
        snprintf(magic, magic_cap, "fdt");
        return size;
    }
    if (r->kind == LXD_SQFS) {
        uint64_t used = lxd_le64(h + 0x28);
        if (memcmp(h, "hsqs", 4) != 0 || used < 0x60U || used > r->max_len) {
            snprintf(magic, magic_cap, "no-squashfs(%02x%02x%02x%02x,%llu)",
                     h[0], h[1], h[2], h[3], (unsigned long long)used);
            return 0;
        }
        snprintf(magic, magic_cap, "squashfs:%llu", (unsigned long long)used);
        return (uint32_t)((used + 0xFFFULL) & ~0xFFFULL); /* squashfs pads to 4 KiB */
    }
    /* Fixed span: zboot at +0, Image.gz at +0x80000. Dumped either way; the manifest says
     * whether the gzip header was still there. */
    const uint8_t *gz = lxd_pages_normal(r->va + 0x80000ULL, 4U) ? lxd_src(r->va + 0x80000ULL) : NULL;
    snprintf(magic, magic_cap, "%s", (gz && gz[0] == 0x1FU && gz[1] == 0x8BU) ? "gzip@0x80000" : "no-gzip@0x80000");
    return r->max_len;
}

int kern_inst_linux_dump(lantern_linux_dump_result_t *out, lantern_progress_cb_t cb, void *ctx)
{
    lantern_linux_dump_result_t res;
    memset(&res, 0, sizeof(res));
    res.regions_total = (uint32_t)LXD_REGION_COUNT;
    /* 4 MiB chunks on the camera; smaller when the pool is smaller (host tests). */
    uint32_t chunk = (g_frame_pool_cap >= LXD_CHUNK) ? LXD_CHUNK : (uint32_t)(g_frame_pool_cap & ~0xFFFFUL);
    if (!g_frame_pool || chunk < 0x10000U || !g_export_buf || g_export_cap < 4096U) {
        snprintf(res.detail, sizeof(res.detail), "LINUX DUMP ERR: no buffers");
        if (out) *out = res;
        return -1;
    }
    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_LINUX_DUMP, false);

    /* Sizes first, so progress covers the whole job. */
    uint32_t lens[LXD_REGION_COUNT];
    char     magic[LXD_REGION_COUNT][40];
    uint64_t all_bytes = 0;
    for (uint32_t i = 0; i < LXD_REGION_COUNT; i++) {
        lens[i] = lxd_region_len(&k_lxd_regions[i], magic[i], sizeof(magic[i]));
        all_bytes += lens[i];
    }

    size_t pos = 0, cap = g_export_cap;
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# Lightbulb: Linux images kept in RAM (USB-SSD research S0-1)\n"
        "SCHEMA=lxdump-v1\n"
        "FW_ID=%s\n"
        "# REGION NAME FILE VA PA BYTES HEADER CRC32 STATUS\n",
        LANTERN_FW_ID_STR);

    uint64_t t0 = lantern_cntvct();
    uint64_t done_all = 0;
    int first_err = 0;
    for (uint32_t i = 0; i < LXD_REGION_COUNT; i++) {
        const lxd_region_t *r = &k_lxd_regions[i];
        const char *status = "OK";
        uint32_t crc = 0, wrote_tot = 0;
        int rc = 0;
        bool changed = false;
        char used_path[64];
        used_path[0] = '\0';

        if (lens[i] == 0U) {
            status = "SKIPPED";
            rc = -2;
        } else {
            int fd = kern_broker_file_open(r->path, LANTERN_FMODE_WRITE, used_path, sizeof(used_path));
            if (fd < 1) {
                status = "OPEN_FAILED";
                rc = fd ? fd : -1;
            } else {
                for (uint32_t off = 0; off < lens[i]; off += chunk) {
                    uint32_t n = lens[i] - off;
                    if (n > chunk) n = chunk;
                    uint64_t va = r->va + off;
                    if (!lxd_pages_normal(va, n)) { status = "UNMAPPED"; rc = -14; break; }
                    const uint8_t *src = lxd_src(va);
                    memcpy(g_frame_pool, src, n);
                    crc = lxd_crc32_update(crc, g_frame_pool, n);
                    size_t wrote = 0;
                    rc = kern_broker_file_write_fd_chunk(fd, g_frame_pool, n, chunk, &wrote);
                    if (rc == 0 && wrote != n) rc = -6;
                    if (rc != 0) { status = "WRITE_FAILED"; break; }
                    wrote_tot += (uint32_t)wrote;
                    if (memcmp(src, g_frame_pool, n) != 0) changed = true;
                    done_all += n;
                    if (cb) cb((size_t)done_all, (size_t)all_bytes, ctx);
#ifndef LANTERN_HOST_TEST
                    kern_disp_anti_clear_tick();
#endif
                }
                int crc_rc = kern_broker_file_close(fd);
                if (rc == 0 && crc_rc != 0) { rc = crc_rc; status = "CLOSE_FAILED"; }
            }
        }
        if (rc == 0 && changed) {
            status = "CHANGED_WHILE_COPYING";
            res.regions_changed++;
        } else if (rc == 0) {
            res.regions_ok++;
        }
        if (rc != 0 && rc != -2 && first_err == 0) first_err = rc;
        res.total_bytes += wrote_tot;
        if (pos + 200U < cap) {
            pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                "REGION %s %s 0x%llx 0x%llx %u %s 0x%08x %s\n",
                r->name, used_path[0] ? used_path : r->path,
                (unsigned long long)r->va, (unsigned long long)(r->va + LXD_VA_TO_PA),
                (unsigned)wrote_tot, magic[i], (unsigned)crc, status);
        }
        lantern_log_printf("INST: linux_dump %s %u B %s rc=%d\n", r->name, (unsigned)wrote_tot, status, rc);
    }
    uint64_t t1 = lantern_cntvct();
    res.total_ms = (uint32_t)(((t1 > t0) ? (t1 - t0) : 1ULL) / S5II_TICKS_PER_MS);
    if (pos + 96U < cap) {
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
            "TOTAL_BYTES=%u\nTOTAL_MS=%u\nREGIONS_OK=%u/%u\n# END_LXDUMP\n",
            (unsigned)res.total_bytes, (unsigned)res.total_ms,
            (unsigned)res.regions_ok, (unsigned)res.regions_total);
    }

    char rep_path[64];
    rep_path[0] = '\0';
    int wrc = kern_broker_file_write("\\DATA\\LXDUMP.TXT", g_export_buf, pos, rep_path, sizeof(rep_path));
    strncpy(res.out_path, rep_path[0] ? rep_path : "\\DATA\\LXDUMP.TXT", sizeof(res.out_path) - 1);
    int result = wrc ? wrc : first_err;
    if (wrc != 0) {
        snprintf(res.detail, sizeof(res.detail), "LINUX DUMP ERR: manifest rc=%d", wrc);
    } else if (res.regions_ok == res.regions_total) {
        snprintf(res.detail, sizeof(res.detail), "LINUX DUMP OK %u/%u %uMB %ums",
                 (unsigned)res.regions_ok, (unsigned)res.regions_total,
                 (unsigned)(res.total_bytes >> 20), (unsigned)res.total_ms);
    } else {
        snprintf(res.detail, sizeof(res.detail), "LINUX DUMP FAIL %u/%u ok, %u changed: LXDUMP.TXT",
                 (unsigned)res.regions_ok, (unsigned)res.regions_total, (unsigned)res.regions_changed);
        if (result == 0) result = -5;
    }

    if (job) {
        job->state         = (result == 0) ? (uint8_t)LANTERN_JOB_DONE : (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms   = kern_time_ms();
        job->result_code   = result;
        job->export_state  = (wrc == 0) ? (uint8_t)LANTERN_EXPORT_DONE : (uint8_t)LANTERN_EXPORT_FAILED;
        job->result_vocab  = (result == 0) ? (uint8_t)LANTERN_RES_OK : (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        job->bytes_written = res.total_bytes;
        strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
    }
    lantern_log_printf("INST: linux_dump %s\n", res.detail);
    if (out) *out = res;
    return result;
}

/* ============================================================================
 * Memory snapshot (ISO probe): the RTOS memory the camera keeps its settings in, copied to
 * \DATA\MEMSNnn.BIN with a manifest \DATA\MEMSNnn.TXT. Taken at several ISOs (changed on the
 * camera in between), tools/memsnap_diff.py finds the words that follow the ISO.
 * Read-only: every 4 KiB page is checked with AT S1E1R first; a page that is not normal
 * memory is written as zeros and counted.
 * ============================================================================ */
#define MSNAP_CHUNK (4U * 1048576U)

/* docs/S5II_MEMORY_MAP.md, RTOS rows. */
static const lantern_memsnap_region_t k_msnap_regions[] = {
    { "eeprom",  0x10F810000ULL, 0x00080000U },  /* ow / ow_b / adj / fix setting mirrors */
    { "program", 0x10F926000ULL, 0x04D28280U },  /* RTOS image with .data (pq_drv contexts) */
    { "bss",     0x11464E280ULL, 0x036E6570U },
    { "heap",    0x117D34800ULL, 0x0425BD00U },
    { "app",     0x11CA39000ULL, 0x03297000U },  /* app code and driver state (IMX410 mode_ptr) */
};
static const lantern_memsnap_region_t *g_msnap_regions  = k_msnap_regions;
static size_t                          g_msnap_nregions = sizeof(k_msnap_regions) / sizeof(k_msnap_regions[0]);

#ifdef LANTERN_HOST_TEST
static const uint8_t *g_msnap_img     = NULL;
static uint64_t       g_msnap_img_va  = 0;
static size_t         g_msnap_img_len = 0;
static uint64_t       g_msnap_hole_va = 0;

void kern_inst_memsnap_set_test(const lantern_memsnap_region_t *regions, size_t count,
                                const uint8_t *img, uint64_t img_va, size_t img_len, uint64_t hole_page_va)
{
    g_msnap_regions  = regions ? regions : k_msnap_regions;
    g_msnap_nregions = regions ? count : sizeof(k_msnap_regions) / sizeof(k_msnap_regions[0]);
    g_msnap_img      = img;
    g_msnap_img_va   = img_va;
    g_msnap_img_len  = img_len;
    g_msnap_hole_va  = hole_page_va;
}
#endif

/* The 4 KiB page at page_va to read through, or NULL when it is not normal memory. */
static const uint8_t *msnap_page(uint64_t page_va)
{
#ifdef LANTERN_HOST_TEST
    if (page_va == g_msnap_hole_va || !g_msnap_img || page_va < g_msnap_img_va ||
        page_va - g_msnap_img_va + 0x1000U > g_msnap_img_len)
        return NULL;
    return g_msnap_img + (page_va - g_msnap_img_va);
#else
    uint64_t par;
    __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(page_va) : "memory");
    if (par & 1ULL) return NULL;                       /* translation fault */
    if (((par >> 56) & 0xF0ULL) == 0ULL) return NULL;   /* device memory */
    return (const uint8_t *)(uintptr_t)page_va;
#endif
}

/* Keep file offsets aligned with virtual addresses even across holes. */
uint32_t kern_inst_copy_mapped(uint8_t *dst, uint64_t va, size_t len)
{
    uint32_t holes = 0;
    while (len) {
        size_t off = va & 0xFFFU;
        size_t n = 0x1000U - off;
        if (n > len) n = len;
        const uint8_t *src = msnap_page(va - off);
        if (src) {
            memcpy(dst, src + off, n);
        } else {
            memset(dst, 0, n);
            holes++;
        }
        dst += n;
        va += n;
        len -= n;
    }
    return holes;
}

/* The ISO the camera is set to, from the RTOS exposure state (FW 3.7; found with memory
 * snapshots at ISO 640 / 800 / 1000 / 4000 / 640 on 2026-12-08, tools/memsnap_diff.py):
 * the ISO twice at 0x1_15CA_5EAC / 5EB0, once more at 0x1_15CA_B704, and at 0x1_15CA_5EC0 its
 * 1/6-stop index from ISO 40 (= 2 x the s5r2 model id). Returns 0 unless all four agree on a
 * 1/3-stop ISO (Auto ISO in between steps, another firmware or a moved structure: not trusted). */
#define CAM_ISO_VA_A   0x115CA5EACULL
#define CAM_ISO_VA_B   0x115CA5EB0ULL
#define CAM_ISO_VA_C   0x115CAB704ULL
#define CAM_ISO_VA_IDX 0x115CA5EC0ULL

static bool cam_read_u32(uint64_t va, uint32_t *out)
{
    const uint8_t *page = msnap_page(va & ~0xFFFULL);
    if (!page) return false;
    const volatile uint32_t *p = (const volatile uint32_t *)(const void *)(page + (va & 0xFFFULL));
    *out = *p;
    return true;
}

/* FW 3.7 Linux 4.19.124. booti aligns 0x403700000 to 2 MiB and adds
 * Image.text_offset 0x80000. Verify the running image before sampling any
 * records. Only USB event counts leave the camera's Linux log. */
#define LX_IMAGE_VA 0x103880000ULL
#define LX_LOG_OFF  0xd3db80U
#define LX_LOG_SIZE (1U << 17)

static bool usb_log_pages(size_t off, size_t bytes)
{
    for (size_t i = off & ~(size_t)4095; i < off + bytes; i += 4096)
        if (!msnap_page(LX_IMAGE_VA + i)) return false;
    return true;
}

static const volatile uint8_t *usb_log_at(size_t off)
{
    const uint8_t *p = msnap_page(LX_IMAGE_VA + (off & ~(size_t)4095));
    return p ? p + (off & 4095U) : NULL;
}

static const volatile uint8_t *usb_log_ring(const char **failure)
{
    *failure = "LINUX=UNAVAILABLE reason=image_page";
    static const char banner[] = "Linux version 4.19.124 ";
    static const char stamp[] = "#1 SMP Thu Jan 22 11:25:10 JST 2026";
    const volatile uint8_t *b = usb_log_at(0x6f00bc);
    if (!b) return NULL;
    *failure = "LINUX=UNAVAILABLE reason=build";
    for (size_t i = 0; i < sizeof(banner)-1; ++i) if (b[i] != banner[i]) return NULL;
    for (size_t i = 0; i < sizeof(stamp)-1; ++i) if (b[97+i] != stamp[i]) return NULL;
    const volatile uint64_t *ptr = (const volatile uint64_t *)usb_log_at(0xc6bc48);
    const volatile uint32_t *len = (const volatile uint32_t *)usb_log_at(0xc6bcac);
    *failure = "LINUX=UNAVAILABLE reason=layout";
    /* Image RELATIVE relocation at +0xb65188, CONFIG_RANDOMIZE_BASE off.
     * Never follow the pointer. Reject a relocated or resized buffer. */
    if (!ptr || !len || *len != LX_LOG_SIZE || *ptr != 0xffffff8008080000ULL + LX_LOG_OFF)
        return NULL;
    *failure = "LINUX=UNAVAILABLE reason=ring_page";
    if (!usb_log_pages(LX_LOG_OFF, LX_LOG_SIZE)) return NULL;
    return usb_log_at(LX_LOG_OFF);
}

/* The start cursor excludes boot chatter. Refuse a stale, overwritten or
 * concurrently wrapping interval. Never print kernel text or device IDs. */
uint64_t kern_usb_log_cursor(void)
{
    const volatile uint64_t *next = (const volatile uint64_t *)usb_log_at(0xd3adf8);
    const char *failure;
    return usb_log_ring(&failure) && next ? *next : UINT64_MAX;
}

static uint16_t usb_log_word(const volatile uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

const char *kern_usb_log_summary(uint64_t start, char *out, size_t cap)
{
    const char *failure;
    const volatile uint8_t *ring = usb_log_ring(&failure);
    if (!ring) return failure;
    const volatile uint64_t *next = (const volatile uint64_t *)usb_log_at(0xd3adf8);
    const volatile uint64_t *first = (const volatile uint64_t *)usb_log_at(0xd3ae00);
    const volatile uint32_t *idx = (const volatile uint32_t *)usb_log_at(0xd3ae08);
    if (!next || !first || !idx || start == UINT64_MAX) return "LINUX=UNAVAILABLE reason=cursor";
    uint64_t oldest = *first, end = *next;
    uint32_t pos = *idx;
    if (start < oldest || end < start || end - oldest > LX_LOG_SIZE / 16) return "LINUX=STALE";
    unsigned buses = 0, devices = 0, storage = 0, disks = 0, partitions = 0, errors = 0, unplug = 0;
    for (uint64_t seq = oldest; seq < end; ++seq) {
        if (pos > LX_LOG_SIZE - 16 || (pos & 3)) return "LINUX=BAD_INDEX";
        if (!usb_log_word(ring + pos + 8)) pos = 0;  /* wrap marker */
        uint16_t len = usb_log_word(ring + pos + 8);
        uint16_t text = usb_log_word(ring + pos + 10);
        uint16_t dict = usb_log_word(ring + pos + 12);
        if (len < 16 || (len & 3U) || len > LX_LOG_SIZE - pos ||
            16U + text + dict > len) return "LINUX=BAD_RECORD";
        if (seq >= start) {
            char msg[192];
            if (text >= sizeof(msg)) text = sizeof(msg) - 1;
            for (size_t j = 0; j < text; ++j) msg[j] = (char)ring[pos + 16 + j];
            msg[text] = 0;
            if (strstr(msg, "new USB bus registered")) ++buses;
            if (strstr(msg, "New USB device found") && !strstr(msg, "idVendor=1d6b")) ++devices;
            if (strstr(msg, "USB Mass Storage device detected") || (strstr(msg, "scsi host") && strstr(msg, "uas"))) ++storage;
            if (strstr(msg, "[sda] Attached SCSI") && strstr(msg, "disk")) ++disks;
            if (strstr(msg, "sda:") && strstr(msg, "sda1")) ++partitions;
            if (strstr(msg, "unable to enumerate USB") || strstr(msg, "device descriptor read") ||
                strstr(msg, "over-current") || strstr(msg, "device not accepting address")) ++errors;
            if (strstr(msg, "USB disconnect")) ++unplug;
        }
        pos += len;
    }
    if (*first != oldest) return "LINUX=STALE";
    snprintf(out, cap, "LINUX=OK buses=%u devices=%u storage=%u disks=%u sda1=%u errors=%u disconnects=%u",
             buses, devices, storage, disks, partitions, errors, unplug);
    return out;
}

/* Read-only Path 2 diagnostic: walk live Linux 4.19.124 swapper_pg_dir (VA_BITS=39,
 * 4 KiB pages) and the loaded `modules` list to locate live `sdd.ko`, its
 * register layout and live Slot 1/2 `sdd_devinfo` state -> \DATA\SDD1PRB.TXT.
 * Zero writes to Linux memory! */
static bool lx_pa_read64(uint64_t pa, uint64_t *val)
{
    if (pa < 0x400000000ULL || pa >= 0x4FF000000ULL || (pa & 7ULL)) return false;
    uint64_t rva = (pa - 0x400000000ULL) + 0x100000000ULL;
    const uint8_t *p = msnap_page(rva & ~4095ULL);
    if (!p) return false;
    memcpy(val, p + (rva & 4095U), 8U);
    return true;
}

static bool lx_va_to_pa(uint64_t lx_va, uint64_t *pa_out)
{
    /* Direct-mapped kernel linear region (VA_BITS=39: 0xffffffc000000000.. or Image) */
    if (lx_va >= 0xFFFFFF8008080000ULL && lx_va < 0xFFFFFF8009000000ULL) {
        *pa_out = 0x403880000ULL + (lx_va - 0xFFFFFF8008080000ULL);
        return true;
    }
    if (lx_va < 0xFFFFFF8000000000ULL) return false;
    /* 3-level 4 KiB page-table walk from swapper_pg_dir (PA 0x4_0465_3000) */
    uint64_t l1_idx = (lx_va >> 30) & 0x1FFULL;
    uint64_t l2_idx = (lx_va >> 21) & 0x1FFULL;
    uint64_t l3_idx = (lx_va >> 12) & 0x1FFULL;
    uint64_t pte = 0ULL;
    if (!lx_pa_read64(0x404653000ULL + l1_idx * 8ULL, &pte) || !(pte & 1ULL)) return false;
    if ((pte & 3ULL) == 1ULL) { /* 1 GiB block */
        *pa_out = (pte & 0x0000FFFFC0000000ULL) | (lx_va & 0x3FFFFFFFULL);
        return true;
    }
    uint64_t l2_pa = pte & 0x0000FFFFFFFFF000ULL;
    if (!lx_pa_read64(l2_pa + l2_idx * 8ULL, &pte) || !(pte & 1ULL)) return false;
    if ((pte & 3ULL) == 1ULL) { /* 2 MiB block */
        *pa_out = (pte & 0x0000FFFFFFE00000ULL) | (lx_va & 0x1FFFFFULL);
        return true;
    }
    uint64_t l3_pa = pte & 0x0000FFFFFFFFF000ULL;
    if (!lx_pa_read64(l3_pa + l3_idx * 8ULL, &pte) || (pte & 3ULL) != 3ULL) return false;
    *pa_out = (pte & 0x0000FFFFFFFFF000ULL) | (lx_va & 0xFFFULL);
    return true;
}

static bool lx_read_bytes(uint64_t lx_va, void *dst, size_t n)
{
    uint8_t *out = (uint8_t *)dst;
    size_t done = 0;
    while (done < n) {
        uint64_t pa = 0;
        if (!lx_va_to_pa(lx_va + done, &pa)) return false;
        if (pa < 0x400000000ULL || pa >= 0x4FF000000ULL) return false;
        uint64_t rva = (pa - 0x400000000ULL) + 0x100000000ULL;
        const uint8_t *p = msnap_page(rva & ~4095ULL);
        if (!p) return false;
        size_t off = (size_t)(rva & 4095U);
        size_t chunk = 4096U - off;
        if (chunk > n - done) chunk = n - done;
        memcpy(out + done, p + off, chunk);
        done += chunk;
    }
    return true;
}

int kern_inst_probe_sdd1(char *detail, size_t cap)
{
    const char *fail = NULL;
    if (!usb_log_ring(&fail)) {
        snprintf(detail, cap, "ERR %s", fail ? fail : "LINUX_UNAVAILABLE");
        return -19;
    }
    char txt[4096];
    int n = snprintf(txt, sizeof(txt),
        "SCHEMA=sdd1-probe-v3\nFW=%s\nLX_IMAGE_PA=0x403880000\nSWAPPER_PG_DIR_PA=0x404653000\n",
        LANTERN_FW_ID_STR);

    const uint64_t head_va = 0xFFFFFF8008080000ULL + 0x00C71E80ULL; /* modules */
    uint64_t cur = 0ULL;
    if (!lx_read_bytes(head_va, &cur, 8U)) {
        snprintf(detail, cap, "ERR read modules head failed");
        return -5;
    }
    uint32_t count = 0U;
    uint64_t sdd_mod_va = 0ULL;
    n += snprintf(txt + n, sizeof(txt) - (size_t)n, "MODULES_HEAD=0x%016lx FIRST=0x%016lx\n",
                  (unsigned long)head_va, (unsigned long)cur);

    while (cur != head_va && cur >= 0xFFFFFF8000000000ULL && count < 64U) {
        uint64_t mod_va = cur - 8ULL; /* offsetof(struct module, list) == 8 */
        uint64_t next_va = 0ULL;
        char name[56];
        memset(name, 0, sizeof(name));
        if (!lx_read_bytes(cur, &next_va, 8U) || !lx_read_bytes(mod_va + 24ULL, name, 55U))
            break;
        name[55] = '\0';
        uint64_t mod_pa = 0ULL;
        (void)lx_va_to_pa(mod_va, &mod_pa);
        if (n < (int)sizeof(txt) - 750) {
            n += snprintf(txt + n, sizeof(txt) - (size_t)n, "MOD[%02u]=%-20s va=0x%016lx pa=0x%09lx\n",
                          (unsigned)count, name, (unsigned long)mod_va, (unsigned long)mod_pa);
        }
        if (strcmp(name, "sdd") == 0) sdd_mod_va = mod_va;
        if (next_va == cur) break;
        cur = next_va;
        count++;
    }

    /* v1 confirmed core_layout at +0x180 on MC8223. Derive the
     * per-boot device array from the relocated SDD_Init references.
     * Keep the CID (including serial number) out of the report. */
    bool matched = false;
    uint64_t core = 0;
    uint32_t size = 0, page = 0, low = 0;
    if (sdd_mod_va && lx_read_bytes(sdd_mod_va+0x180, &core, 8) &&
        lx_read_bytes(sdd_mod_va+0x188, &size, 4) &&
        core >= 0xffffff8000000000ULL && core < 0xffffff8008080000ULL &&
        !(core & 4095) && size == 0x3d000 && core+0x33080 == sdd_mod_va &&
        lx_read_bytes(core+0x1688, &page, 4) && lx_read_bytes(core+0x16a4, &low, 4) &&
        (page & 0x9f00001fU) == 0x90000013U && (low & 0xffc003ffU) == 0x91000273U) {
        uint32_t pages = ((page >> 29) & 3) | (((page >> 5) & 0x7ffff) << 2);
        uint64_t off = 4096ULL + (uint64_t)pages*4096 + ((low >> 10) & 4095);
        if (off >= 0x333c0 && off+0x330 <= size && !(off & 7)) {
            matched = true;
            for (unsigned i=0; i<2; ++i) {
                uint64_t dev = core + off + 0x198*i;
                uint32_t present = 0, wp = 0;
                uint8_t csd[16];
                if (!lx_read_bytes(dev+0x18c, &present, 4) ||
                    !lx_read_bytes(dev+0x108, &wp, 4) ||
                    !lx_read_bytes(dev+0x130, csd, sizeof(csd))) {
                    matched = false;
                    break;
                }
                unsigned format = csd[0] >> 6;
                uint64_t sectors = 0;
                if (present && format == 1) {
                    unsigned csize = ((csd[7]&63U)<<16) | (csd[8]<<8) | csd[9];
                    sectors = (csize+1ULL)*1024;
                }
                if (n < (int)sizeof(txt)-128)
                    n += snprintf(txt+n, sizeof(txt)-(size_t)n,
                        "SLOT%u present=%u reported_sectors=%u wp=%u csd_format=%u sectors=%llu\n",
                        i+1, present != 0, present, wp, format, (unsigned long long)sectors);
            }
        }
    }
    const volatile uint64_t *first_seq = (const volatile uint64_t *)usb_log_at(0xd3ae00);
    char summary[160];
    const char *status = kern_usb_log_summary(first_seq ? *first_seq : UINT64_MAX,
                                              summary, sizeof(summary));
    if (n < (int)sizeof(txt)-260)
        n += snprintf(txt+n, sizeof(txt)-(size_t)n,
                      "SDD_LAYOUT=%s\nRTOS_USB_MOUNTED=%u\nUSB_LOG_HISTORY %s\n",
                      matched ? "MATCH" : "UNKNOWN", (unsigned)kern_ssd_rtos_mounted(), status);
    char actual[64];
    int wrc = kern_broker_file_write("\\DATA\\SDD1PRB.TXT", txt, (size_t)n, actual, sizeof(actual));
    if (sdd_mod_va) {
        snprintf(detail, cap, "Slot layout %s. %s", matched ? "matched" : "unknown", wrc ? "Save failed" : "SDD1PRB.TXT saved");
    } else {
        snprintf(detail, cap, "SDD1PRB: %u mods, sdd NOT FOUND", (unsigned)count);
    }
    return wrc;
}

uint32_t kern_inst_camera_iso(void)
{
    uint32_t a = 0, b = 0, c = 0, idx = 0;
    if (!cam_read_u32(CAM_ISO_VA_A, &a) || !cam_read_u32(CAM_ISO_VA_B, &b) ||
        !cam_read_u32(CAM_ISO_VA_C, &c) || !cam_read_u32(CAM_ISO_VA_IDX, &idx))
        return 0U;
    if (a != b || a != c) return 0U;
    uint8_t m = s5r2_iso_model_of(a);
    if (m == 0U || s5r2_iso_of_model(m) != a || idx != 2U * m) return 0U;
    return a;
}

/* Shutter and aperture from the same exposure block (FW 3.7; snapshots MEMSN05..07 on
 * 2026-12-17 at 1/50 f/2.8, 1/100 f/2.8 and 1/50 f/5.6):
 *   0x1_15CA_5D00 and 5D04  shutter as 1/s x 10 (500 = 1/50, 1000 = 1/100)
 *   0x1_15CA_5D34           APEX Tv x 256 (1445 = 1/50, 1701 = 1/100)
 *   0x1_15CA_5D30 bits 16+  APEX Av x 256 (760 = f/2.8, 1280 = f/5.6)
 * The shutter is trusted only when both copies agree and Tv matches them to 1/8 stop. */
#define CAM_SS_VA_A 0x115CA5D00ULL
#define CAM_SS_VA_B 0x115CA5D04ULL
#define CAM_AV_VA   0x115CA5D30ULL
#define CAM_TV_VA   0x115CA5D34ULL

static int log2_q8(uint32_t x) /* floor-ish log2 in 1/256 stops, x > 0 */
{
    int m = 31 - __builtin_clz(x);
    uint64_t v = (uint64_t)x << (32 - m); /* 1.xxx in Q32 */
    int r = m * 256;
    for (int bit = 128; bit; bit >>= 1) {
        v = (v >> 16) * (v >> 16);         /* square, back to Q32 */
        if (v >= (2ULL << 32)) { v >>= 1; r += bit; }
    }
    return r;
}

bool kern_inst_camera_exposure(uint32_t *shutter_x10, uint32_t *av_q8)
{
    uint32_t a = 0, b = 0, tv = 0, av = 0;
    if (shutter_x10) *shutter_x10 = 0;
    if (av_q8) *av_q8 = 0;
    if (!cam_read_u32(CAM_SS_VA_A, &a) || !cam_read_u32(CAM_SS_VA_B, &b) ||
        !cam_read_u32(CAM_TV_VA, &tv) || !cam_read_u32(CAM_AV_VA, &av))
        return false;
    bool ok = false;
    if (a == b && a >= 1U && a <= 320000U) {
        int want = log2_q8(a) - log2_q8(10U); /* Tv of 1/(a/10) s */
        int diff = (int)tv - want;
        ok = diff >= -32 && diff <= 32;
    }
    if (ok && shutter_x10) *shutter_x10 = a;
    av >>= 16;
    bool av_ok = av >= 128U && av <= 3072U; /* f/1.2 .. f/64 */
    if (av_ok && av_q8) *av_q8 = av;
    return ok || av_ok;
}

#ifdef LANTERN_HOST_TEST
int kern_inst_host_log2_q8(uint32_t x) { return log2_q8(x); }
#endif

int kern_inst_memsnap(uint32_t iso_label, lantern_memsnap_result_t *out, lantern_progress_cb_t cb, void *ctx)
{
    lantern_memsnap_result_t res;
    memset(&res, 0, sizeof(res));
    uint32_t chunk = (g_frame_pool_cap >= MSNAP_CHUNK) ? MSNAP_CHUNK : (uint32_t)(g_frame_pool_cap & ~0xFFFUL);
    if (!g_frame_pool || chunk < 0x10000U || !g_export_buf || g_export_cap < 4096U) {
        snprintf(res.detail, sizeof(res.detail), "MEM SNAP ERR: no buffers");
        if (out) *out = res;
        return -1;
    }

    /* First free MEMSNnn. */
    uint32_t idx = 100U;
    char bin_path[32], txt_path[32];
    for (uint32_t n = 0; n < 100U; n++) {
        snprintf(txt_path, sizeof(txt_path), "\\DATA\\MEMSN%02u.TXT", (unsigned)n);
        bool exists = false;
        if (kern_broker_file_has_size(txt_path, 1ULL, &exists) == 0 && !exists) { idx = n; break; }
    }
    if (idx >= 100U) {
        snprintf(res.detail, sizeof(res.detail), "MEM SNAP ERR: MEMSN00..99 all used");
        if (out) *out = res;
        return -17;
    }
    snprintf(bin_path, sizeof(bin_path), "\\DATA\\MEMSN%02u.BIN", (unsigned)idx);
    snprintf(txt_path, sizeof(txt_path), "\\DATA\\MEMSN%02u.TXT", (unsigned)idx);
    res.index     = idx;
    res.iso_label = iso_label;

    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_MEMSNAP, true);
    uint64_t all_bytes = 0;
    for (size_t i = 0; i < g_msnap_nregions; i++) all_bytes += g_msnap_regions[i].len;

    size_t pos = 0, cap = g_export_cap;
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# Lightbulb memory snapshot (ISO probe): RTOS memory as it was at this ISO\n"
        "SCHEMA=memsnap-v1\n"
        "FW_ID=%s\n"
        "INDEX=%u\n"
        "ISO=%u\n"
        "UPTIME_MS=%u\n"
        "FILE=MEMSN%02u.BIN\n"
        "# REGION NAME VA FILE_OFFSET BYTES ZERO_PAGES\n",
        LANTERN_FW_ID_STR, (unsigned)idx, (unsigned)iso_label, (unsigned)kern_time_ms(), (unsigned)idx);

    uint64_t t0 = lantern_cntvct();
    int rc = 0;
    char used_path[64];
    used_path[0] = '\0';
    int fd = kern_broker_file_open(bin_path, LANTERN_FMODE_WRITE, used_path, sizeof(used_path));
    if (fd < 1) rc = fd ? fd : -1;
    uint64_t file_off = 0, done_all = 0;
    for (size_t ri = 0; rc == 0 && ri < g_msnap_nregions; ri++) {
        const lantern_memsnap_region_t *r = &g_msnap_regions[ri];
        uint32_t zero_pages = 0;
        for (uint32_t off = 0; rc == 0 && off < r->len; off += chunk) {
            uint32_t n = r->len - off;
            if (n > chunk) n = chunk;
            zero_pages += kern_inst_copy_mapped(g_frame_pool, r->va + off, n);
            size_t wrote = 0;
            rc = kern_broker_file_write_fd_chunk(fd, g_frame_pool, n, chunk, &wrote);
            if (rc == 0 && wrote != n) rc = -6;
            done_all += n;
            if (cb) cb((size_t)done_all, (size_t)all_bytes, ctx);
#ifndef LANTERN_HOST_TEST
            kern_disp_anti_clear_tick();
#endif
        }
        if (pos + 160U < cap)
            pos += (size_t)snprintf(g_export_buf + pos, cap - pos, "REGION %s 0x%llx %llu %u %u\n",
                                    r->name, (unsigned long long)r->va, (unsigned long long)file_off,
                                    (unsigned)r->len, (unsigned)zero_pages);
        file_off += r->len;
        res.zero_pages += zero_pages;
    }
    if (fd >= 1) {
        int crc = kern_broker_file_close(fd);
        if (rc == 0 && crc != 0) rc = crc;
    }
    res.total_bytes = (uint32_t)((rc == 0) ? file_off : done_all);
    uint64_t t1 = lantern_cntvct();
    res.total_ms = (uint32_t)(((t1 > t0) ? (t1 - t0) : 1ULL) / S5II_TICKS_PER_MS);
    if (pos + 96U < cap)
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
                                "TOTAL_BYTES=%u\nZERO_PAGES=%u\nTOTAL_MS=%u\nSTATUS=%s\n# END_MEMSNAP\n",
                                (unsigned)res.total_bytes, (unsigned)res.zero_pages, (unsigned)res.total_ms,
                                rc == 0 ? "OK" : "FAILED");
    /* The manifest last: a MEMSNnn.TXT means its .BIN is complete (or says it failed). */
    char rep_path[64];
    rep_path[0] = '\0';
    int wrc = kern_broker_file_write(txt_path, g_export_buf, pos, rep_path, sizeof(rep_path));
    strncpy(res.out_path, used_path[0] ? used_path : bin_path, sizeof(res.out_path) - 1);
    int result = rc ? rc : wrc;
    if (result == 0)
        snprintf(res.detail, sizeof(res.detail), "MEM SNAP OK MEMSN%02u ISO %u %uMB %ums",
                 (unsigned)idx, (unsigned)iso_label, (unsigned)(res.total_bytes >> 20), (unsigned)res.total_ms);
    else
        snprintf(res.detail, sizeof(res.detail), "MEM SNAP FAIL MEMSN%02u rc=%d", (unsigned)idx, result);

    if (job) {
        job->state         = (result == 0) ? (uint8_t)LANTERN_JOB_DONE : (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms   = kern_time_ms();
        job->result_code   = result;
        job->export_state  = (wrc == 0) ? (uint8_t)LANTERN_EXPORT_DONE : (uint8_t)LANTERN_EXPORT_FAILED;
        job->result_vocab  = (result == 0) ? (uint8_t)LANTERN_RES_OK : (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        job->bytes_written = res.total_bytes;
        strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
    }
    lantern_log_printf("INST: memsnap %s zero_pages=%u\n", res.detail, (unsigned)res.zero_pages);
    if (out) *out = res;
    return result;
}

/* ============================================================================
 * Direct Internal Bayer RAW — Gate G2 Safe 1-Frame Parallel Bayer Tap
 *
 * Tests idle SRO0_P2M0/1 + SRO0_PWCH0/1 first (then idle SEN_P2M0/1 + PWCH0/1)
 * WITHOUT touching live B2B0/SRO0_TOP/SENTOP! Restores every modified register
 * immediately after 1 frame or 180 ms timeout. Saves \DATA\RAWTEST.TXT and, if
 * non-sentinel sensor pixels arrived, \DATA\RAWTEST.BIN!
 * ============================================================================ */
typedef struct {
    uint32_t p2m_ctl, p2m_ofs, p2m_v, p2m_h, p2m_vw, p2m_hw;
    uint32_t pw_pws, pw_ax, pw_ctl, pw_sc, pw_ab, pw_sa0_l, pw_sa0_h, pw_lsize, pw_dw;
} raw_tap_saved_ch_t;

typedef struct {
    uint32_t intflg0, intflg1;
    uint32_t bresp0, bresp1;
    uint32_t elapsed_ms;
    uint32_t non_sentinel;
    uint8_t  skipped_busy;
} raw_tap_attempt_t;

static void save_p2m_pwch_ch(uintptr_t p2m, uintptr_t pwch, raw_tap_saved_ch_t *s)
{
    s->p2m_ctl  = lantern_mmio_read32(p2m  + 0x08UL);
    s->p2m_ofs  = lantern_mmio_read32(p2m  + 0x0CUL);
    s->p2m_v    = lantern_mmio_read32(p2m  + 0x50UL);
    s->p2m_h    = lantern_mmio_read32(p2m  + 0x54UL);
    s->p2m_vw   = lantern_mmio_read32(p2m  + 0x58UL);
    s->p2m_hw   = lantern_mmio_read32(p2m  + 0x5CUL);
    s->pw_pws   = lantern_mmio_read32(pwch + 0x08UL);
    s->pw_ax    = lantern_mmio_read32(pwch + 0x0CUL);
    s->pw_ctl   = lantern_mmio_read32(pwch + 0x10UL);
    s->pw_sc    = lantern_mmio_read32(pwch + 0x14UL);
    s->pw_ab    = lantern_mmio_read32(pwch + 0x18UL);
    s->pw_sa0_l = lantern_mmio_read32(pwch + 0x40UL);
    s->pw_sa0_h = lantern_mmio_read32(pwch + 0x44UL);
    s->pw_lsize = lantern_mmio_read32(pwch + 0x80UL);
    s->pw_dw    = lantern_mmio_read32(pwch + 0x84UL);
}

static void restore_p2m_pwch_ch(uintptr_t p2m, uintptr_t pwch, const raw_tap_saved_ch_t *s)
{
    lantern_mmio_write32(p2m  + 0x00UL, 2U); /* stop */
    lantern_mmio_write32(pwch + 0x00UL, 2U); /* stop */
    lantern_mmio_write32(p2m  + 0x04UL, 0U); /* PAEN=0 */
    lantern_mmio_write32(pwch + 0x04UL, 0U); /* PAEN=0 */
    lantern_mmio_write32(p2m  + 0x08UL, s->p2m_ctl);
    lantern_mmio_write32(p2m  + 0x0CUL, s->p2m_ofs);
    lantern_mmio_write32(p2m  + 0x50UL, s->p2m_v);
    lantern_mmio_write32(p2m  + 0x54UL, s->p2m_h);
    lantern_mmio_write32(p2m  + 0x58UL, s->p2m_vw);
    lantern_mmio_write32(p2m  + 0x5CUL, s->p2m_hw);
    lantern_mmio_write32(pwch + 0x08UL, s->pw_pws);
    lantern_mmio_write32(pwch + 0x0CUL, s->pw_ax);
    lantern_mmio_write32(pwch + 0x10UL, s->pw_ctl);
    lantern_mmio_write32(pwch + 0x14UL, s->pw_sc);
    lantern_mmio_write32(pwch + 0x18UL, s->pw_ab);
    lantern_mmio_write32(pwch + 0x40UL, s->pw_sa0_l);
    lantern_mmio_write32(pwch + 0x44UL, s->pw_sa0_h);
    lantern_mmio_write32(pwch + 0x80UL, s->pw_lsize);
    lantern_mmio_write32(pwch + 0x84UL, s->pw_dw);
    lantern_mmio_write32(pwch + 0x20UL, 0x111U); /* W1C intflg */
}

static void run_parallel_tap_pair(uintptr_t p2m0, uintptr_t pwch0,
                                  uint32_t p2m_ctl, uint32_t p2m_ofs,
                                  uint32_t vstart, uint32_t hstart,
                                  uint32_t h_half, uint32_t w_px,
                                  uint32_t pw_ax, uint32_t pw_ctl,
                                  uint32_t lsize, uint32_t pw_dw,
                                  size_t frame_bytes, raw_tap_attempt_t *att)
{
    memset(att, 0, sizeof(*att));
    uintptr_t p2m1  = p2m0  + 0x100UL;
    uintptr_t pwch1 = pwch0 + 0x100UL;

    /* Fail closed if channel is already active! */
    if ((lantern_mmio_read32(pwch0 + 0x00UL) & 1U) != 0U ||
        lantern_mmio_read32(pwch0 + 0x04UL) != 0U ||
        (lantern_mmio_read32(pwch1 + 0x00UL) & 1U) != 0U ||
        lantern_mmio_read32(pwch1 + 0x04UL) != 0U) {
        att->skipped_busy = 1U;
        return;
    }

    /* Prefill frame pool with 0xA5 sentinel and flush/invalidate D-cache */
    memset(g_frame_pool, 0xA5, frame_bytes);
#ifndef LANTERN_HOST_TEST
    lantern_dc_cvac_range((uintptr_t)g_frame_pool, frame_bytes);
    lantern_dc_ivac_range((uintptr_t)g_frame_pool, frame_bytes);
    uint64_t pa0 = (uint64_t)(uintptr_t)g_frame_pool + LANTERN_UNCACHED_DELTA;
#else
    uint64_t pa0 = 0x4C8D60000ULL;
#endif
    uint64_t pa1 = pa0 + (uint64_t)(lsize / 2U);

    raw_tap_saved_ch_t sv0, sv1;
    save_p2m_pwch_ch(p2m0, pwch0, &sv0);
    save_p2m_pwch_ch(p2m1, pwch1, &sv1);

    /* Configure P2M0/1 + PWCH0/1 in linear single-bank mode into FRAME_POOL PA */
    uintptr_t p2ms[2]  = { p2m0,  p2m1  };
    uintptr_t pwchs[2] = { pwch0, pwch1 };
    uint64_t  pas[2]   = { pa0,   pa1   };
    for (int i = 0; i < 2; i++) {
        lantern_mmio_write32(p2ms[i]  + 0x08UL, p2m_ctl);
        lantern_mmio_write32(p2ms[i]  + 0x0CUL, p2m_ofs);
        lantern_mmio_write32(p2ms[i]  + 0x50UL, vstart);
        lantern_mmio_write32(p2ms[i]  + 0x54UL, hstart);
        lantern_mmio_write32(p2ms[i]  + 0x58UL, h_half);
        lantern_mmio_write32(p2ms[i]  + 0x5CUL, w_px);

        lantern_mmio_write32(pwchs[i] + 0x08UL, 0U);      /* PWS = 0 */
        lantern_mmio_write32(pwchs[i] + 0x0CUL, pw_ax);
        lantern_mmio_write32(pwchs[i] + 0x10UL, pw_ctl);
        lantern_mmio_write32(pwchs[i] + 0x14UL, 0U);      /* SCCTL = 0 (linear!) */
        lantern_mmio_write32(pwchs[i] + 0x18UL, 0U);      /* ABCTL = 0 (single bank!) */
        lantern_mmio_write32(pwchs[i] + 0x40UL, (uint32_t)(pas[i] & 0xFFFFFFFFULL));
        lantern_mmio_write32(pwchs[i] + 0x44UL, (uint32_t)(pas[i] >> 32));
        lantern_mmio_write32(pwchs[i] + 0x80UL, lsize);
        lantern_mmio_write32(pwchs[i] + 0x84UL, pw_dw);
        lantern_mmio_write32(pwchs[i] + 0x20UL, 0x111U);  /* Clear PWF/PWEF/PWXF */
    }

    /* Exact Panasonic start sequence: PAEN=1 then TRG=1 (PWCH then P2M) */
    lantern_mmio_write32(pwch0 + 0x04UL, 1U);
    lantern_mmio_write32(p2m0  + 0x04UL, 1U);
    lantern_mmio_write32(pwch1 + 0x04UL, 1U);
    lantern_mmio_write32(p2m1  + 0x04UL, 1U);

    uint64_t t0 = lantern_cntvct();
    lantern_mmio_write32(pwch0 + 0x00UL, 1U);
    lantern_mmio_write32(p2m0  + 0x00UL, 1U);
    lantern_mmio_write32(pwch1 + 0x00UL, 1U);
    lantern_mmio_write32(p2m1  + 0x00UL, 1U);

    uint64_t deadline = t0 + 180ULL * S5II_TICKS_PER_MS;
    uint32_t f0 = 0, f1 = 0;
#ifndef LANTERN_HOST_TEST
    while (lantern_cntvct() < deadline) {
        f0 = lantern_mmio_read32(pwch0 + 0x20UL);
        f1 = lantern_mmio_read32(pwch1 + 0x20UL);
        if ((f0 & f1 & 1U) || ((f0 | f1) & 0x110U)) break;
        kern_sleep_ms(2);
    }
#else
    (void)deadline;
    f0 = lantern_mmio_read32(pwch0 + 0x20UL);
    f1 = lantern_mmio_read32(pwch1 + 0x20UL);
    /* The host MMIO store retains the W1C mask written during setup. */
    f0 &= 1U;
    f1 &= 1U;
    if ((f0 & 1U) != 0U) {
        /* Host test simulation: write deterministic non-0xA5 Bayer pattern */
        for (size_t i = 0; i < frame_bytes; i++) {
            g_frame_pool[i] = (uint8_t)((i * 29U + 0x11U) & 0xFFU);
        }
    }
#endif
    uint64_t t1 = lantern_cntvct();
    att->intflg0    = f0;
    att->intflg1    = f1;
    att->bresp0     = lantern_mmio_read32(pwch0 + 0x24UL);
    att->bresp1     = lantern_mmio_read32(pwch1 + 0x24UL);
    att->elapsed_ms = (uint32_t)((t1 > t0 ? (t1 - t0) : 0ULL) / S5II_TICKS_PER_MS);

    /* Stop & restore all registers cleanly! */
    restore_p2m_pwch_ch(p2m0, pwch0, &sv0);
    restore_p2m_pwch_ch(p2m1, pwch1, &sv1);

#ifndef LANTERN_HOST_TEST
    lantern_dc_ivac_range((uintptr_t)g_frame_pool, frame_bytes);
#endif
    uint32_t non_sent = 0;
    for (size_t i = 0; i < frame_bytes; i++) {
        if (g_frame_pool[i] != 0xA5U) non_sent++;
    }
    att->non_sentinel = non_sent;
}

int kern_inst_raw_tap_1frame(lantern_raw_tap_result_t *out)
{
    if (!g_frame_pool || g_frame_pool_cap < 65536U || !g_export_buf || g_export_cap < 4096U)
        return -1;

    lantern_raw_tap_result_t res;
    memset(&res, 0, sizeof(res));
    /* Only use geometry actually observed on the live path. */
    uint32_t w_px    = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x5CUL) & 0xFFFFU;
    uint32_t h_half  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x58UL) & 0xFFFFU;
    uint32_t vstart  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x50UL) & 0xFFFFU;
    uint32_t hstart  = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x54UL) & 0xFFFFU;
    uint32_t p2m_ctl = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x08UL);
    uint32_t p2m_ofs = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x0CUL);
    uint32_t pw_ax   = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x0CUL);
    uint32_t pw_ctl  = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x10UL);
    uint32_t lsize   = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x80UL);
    uint32_t pw_dw   = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 0x84UL);

    size_t frame_bytes = (size_t)lsize * h_half;
#ifdef LANTERN_HOST_TEST
    /* The synthetic camera has a 128 KiB test pool. */
    if (frame_bytes > g_frame_pool_cap && lsize) {
        h_half = (uint32_t)(g_frame_pool_cap / lsize);
        frame_bytes = (size_t)lsize * h_half;
    }
#endif
    if (w_px < 64U || w_px > 6064U || (w_px & 1U) || !h_half || h_half > 2048U ||
        lsize < w_px * 4U || (lsize & 1U) || frame_bytes > g_frame_pool_cap) {
        snprintf(res.detail, sizeof(res.detail), "ERR tap %ux%u stride %u", w_px, h_half * 2U, lsize);
        if (out) *out = res;
        return -22;
    }
    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_RAW_TAP, true);

    res.width_px     = w_px;
    res.height_lines = h_half * 2U;
    res.stride_bytes = lsize / 2U; /* per-row stride (even+odd interleaved) */
    res.frame_bytes  = (uint32_t)frame_bytes;

    raw_tap_attempt_t att_sro, att_sen;
    memset(&att_sro, 0, sizeof(att_sro));
    memset(&att_sen, 0, sizeof(att_sen));

    /* Attempt A: idle SRO0_P2M0/1 + SRO0_PWCH0/1 */
    run_parallel_tap_pair(S5II_IMPRO_SRO0_P2M0_BASE, S5II_IMPRO_SRO0_PWCH0_BASE,
                          p2m_ctl, p2m_ofs, vstart, hstart, h_half, w_px,
                          pw_ax, pw_ctl, lsize, pw_dw, frame_bytes, &att_sro);
    res.sro_intflg = att_sro.intflg0 | (att_sro.intflg1 << 16);

    if (att_sro.non_sentinel > 0U) {
        res.captured           = 1U;
        res.source             = 1U; /* SRO0 */
        res.non_sentinel_bytes = att_sro.non_sentinel;
        res.elapsed_ms         = att_sro.elapsed_ms;
    } else {
        /* Attempt B: idle SEN_P2M0/1 + SEN_PWCH0/1 */
        run_parallel_tap_pair(S5II_IMPRO_P2M0_BASE, S5II_IMPRO_PWCH0_BASE,
                              p2m_ctl, p2m_ofs, vstart, hstart, h_half, w_px,
                              pw_ax, pw_ctl, lsize, pw_dw, frame_bytes, &att_sen);
        res.sen_intflg = att_sen.intflg0 | (att_sen.intflg1 << 16);
        if (att_sen.non_sentinel > 0U) {
            res.captured           = 1U;
            res.source             = 2U; /* SEN */
            res.non_sentinel_bytes = att_sen.non_sentinel;
            res.elapsed_ms         = att_sen.elapsed_ms;
        } else {
            res.elapsed_ms = att_sro.elapsed_ms + att_sen.elapsed_ms;
        }
    }

    if (res.captured) {
        res.crc32 = simple_crc32(g_frame_pool, frame_bytes);
        char bin_path[64];
        bin_path[0] = '\0';
        int fd = kern_broker_file_open("\\DATA\\RAWTEST.BIN", LANTERN_FMODE_WRITE, bin_path, sizeof(bin_path));
        if (fd >= 1) {
            size_t wrote = 0;
            (void)kern_broker_file_write_fd_chunk(fd, g_frame_pool, frame_bytes, 1048576U, &wrote);
            (void)kern_broker_file_close(fd);
            strncpy(res.out_path, bin_path[0] ? bin_path : "\\DATA\\RAWTEST.BIN", sizeof(res.out_path) - 1);
        }
    }

    size_t pos = 0, cap = g_export_cap;
    const char *src_name = (res.source == 1U) ? "SRO0" : ((res.source == 2U) ? "SEN" : "NONE");
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — GATE G2 1-FRAME PARALLEL BAYER TAP\n"
        "SCHEMA=rawtap-v1\n"
        "FW_ID=%s\n"
        "CAPTURED=%u\n"
        "SOURCE=%s\n"
        "GEOM=%ux%u\n"
        "ROW_STRIDE=%u\n"
        "PAIR_LSIZE=%u\n"
        "FRAME_BYTES=%u\n"
        "NON_SENTINEL=%u\n"
        "CRC32=0x%08x\n"
        "SRO0 busy=%u iflg0=0x%x iflg1=0x%x bresp0=0x%x bresp1=0x%x ms=%u non_a5=%u\n"
        "SEN  busy=%u iflg0=0x%x iflg1=0x%x bresp0=0x%x bresp1=0x%x ms=%u non_a5=%u\n"
        "FIRST32=",
        LANTERN_FW_ID_STR, (unsigned)res.captured, src_name,
        (unsigned)res.width_px, (unsigned)res.height_lines,
        (unsigned)res.stride_bytes, (unsigned)lsize,
        (unsigned)res.frame_bytes, (unsigned)res.non_sentinel_bytes, (unsigned)res.crc32,
        (unsigned)att_sro.skipped_busy, (unsigned)att_sro.intflg0, (unsigned)att_sro.intflg1,
        (unsigned)att_sro.bresp0, (unsigned)att_sro.bresp1, (unsigned)att_sro.elapsed_ms, (unsigned)att_sro.non_sentinel,
        (unsigned)att_sen.skipped_busy, (unsigned)att_sen.intflg0, (unsigned)att_sen.intflg1,
        (unsigned)att_sen.bresp0, (unsigned)att_sen.bresp1, (unsigned)att_sen.elapsed_ms, (unsigned)att_sen.non_sentinel);
    for (size_t i = 0; i < 32U && i < frame_bytes && pos + 8U < cap; i++) {
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos, "%02x", (unsigned)g_frame_pool[i]);
    }
    if (pos + 2U < cap) g_export_buf[pos++] = '\n';

    char txt_path[64];
    txt_path[0] = '\0';
    int wrc = kern_broker_file_write("\\DATA\\RAWTEST.TXT", g_export_buf, pos, txt_path, sizeof(txt_path));
    if (!res.out_path[0]) {
        strncpy(res.out_path, txt_path[0] ? txt_path : "\\DATA\\RAWTEST.TXT", sizeof(res.out_path) - 1);
    }
    if (res.captured) {
        snprintf(res.detail, sizeof(res.detail), "CAPTURED via %s %ux%u (%u B) -> RAWTEST.BIN",
                 src_name, (unsigned)res.width_px, (unsigned)res.height_lines,
                 (unsigned)res.non_sentinel_bytes);
    } else {
        snprintf(res.detail, sizeof(res.detail), "NO PIXELS (SRO iflg=0x%x SEN iflg=0x%x) -> RAWTEST.TXT",
                 (unsigned)res.sro_intflg, (unsigned)res.sen_intflg);
    }

    job->state         = (wrc == 0) ? (uint8_t)LANTERN_JOB_DONE : (uint8_t)LANTERN_JOB_FAILED;
    job->finished_ms   = kern_time_ms();
    job->result_code   = wrc;
    job->export_state  = (wrc == 0) ? (uint8_t)LANTERN_EXPORT_DONE : (uint8_t)LANTERN_EXPORT_FAILED;
    job->result_vocab  = res.captured ? (uint8_t)LANTERN_RES_OK : (uint8_t)LANTERN_RES_UNAVAILABLE;
    job->bytes_written = res.captured ? res.frame_bytes : (uint32_t)pos;
    strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
    lantern_log_printf("INST: raw_tap %s\n", res.detail);
    if (out) *out = res;
    return wrc;
}

/* One short, sequential exposure per idle pair. These samples identify
 * routing and overlap. Never assemble different exposures into a frame.
 * 2976x1984 stays inside the measured valid portion of SEN 0/1. */
int kern_inst_raw_tap_1x1_1frame(lantern_raw_tap_result_t *out)
{
    enum { W = 2976, H = 1984, STRIDE = 4480, BYTES = H*STRIDE };
    lantern_raw_tap_result_t res = {0};
    if (!g_frame_pool || g_frame_pool_cap < BYTES || !g_export_buf || g_export_cap < 4096) return -12;
    uint32_t sw, sh, bin;
    int mode = sensor_raster(&sw, &sh, &bin);
    if (mode < 0 || bin != 0x10001U || sw < 5952 || sh < 3968) {
        snprintf(res.detail, sizeof(res.detail), "Need 6K open gate for SEN pairs");
        if (out) *out = res;
        return -22;
    }
    const uint32_t ax = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 12);
    const uint32_t ctl = lantern_mmio_read32(S5II_IMPRO_B2B0_PWCH0_BASE + 16);
    const uint32_t ofs = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 12);
    res.width_px = W;
    res.height_lines = H;
    res.stride_bytes = STRIDE;
    res.frame_bytes = BYTES;
    size_t pos = kern_raw_readout(g_export_buf, 512);
    pos += (size_t)snprintf(g_export_buf+pos, 256,
        "SCHEMA=senpairs-v1\nGEOM=%ux%u\nROW_STRIDE=%u\nCROP_ORIGIN=56,32\n"
        "FORMAT=HW12P\nSEQUENTIAL=1\nROUTE=%016lx\n",
        W, H, STRIDE, (unsigned long)read_mmio64_pair(S5II_IMPRO_SENTOP_BASE + 0x20));
    unsigned saved = 0;
    for (unsigned ch = 0; ch < 8; ch += 2) {
        uintptr_t p = S5II_IMPRO_P2M0_BASE + 256*ch;
        uintptr_t w = S5II_IMPRO_PWCH0_BASE + 256*ch;
        if (sensor_raster(&sw, &sh, &bin) != mode || bin != 0x10001U) break;
        bool idle = true;
        for (unsigned k = 0; k <= 256; k += 256) {
            if (lantern_mmio_read32(p+k) != 2 || lantern_mmio_read32(w+k) != 2 ||
                lantern_mmio_read32(p+k+4) || lantern_mmio_read32(w+k+4)) idle = false;
        }
        if (!idle) {
            pos += (size_t)snprintf(g_export_buf+pos, 128, "PAIR=%u%u SKIP=busy_or_unmapped\n", ch, ch+1);
            continue;
        }
        uint32_t bs[2], clip[2];
        for (unsigned k = 0; k < 2; ++k) {
            uintptr_t a = p + 256*k;
            bs[k] = lantern_mmio_read32(a+16);
            clip[k] = lantern_mmio_read32(a+20);
            lantern_mmio_write32(a+16, 4);
            lantern_mmio_write32(a+20, 0xffff);
        }
        raw_tap_attempt_t att;
        run_parallel_tap_pair(p, w, 0x200, ofs ? ofs : 0x200, 32, 56, H/2, W,
                              ax ? ax : 0x203, ctl ? ctl : 0x101, STRIDE*2, 0, BYTES, &att);
        for (unsigned k = 0; k < 2; ++k) {
            lantern_mmio_write32(p+256*k+16, bs[k]);
            lantern_mmio_write32(p+256*k+20, clip[k]);
        }
        unsigned flat = 0, blank = 0;
        bool complete = !att.skipped_busy && (att.intflg0 & 0x111) == 1 &&
            (att.intflg1 & 0x111) == 1 && !att.bresp0 && !att.bresp1 && att.non_sentinel;
        bool valid = complete && kern_raw_check_packed(g_frame_pool, W, H, STRIDE, &flat, &blank);
        int rc = -5;
        uint32_t crc = 0;
        if (complete) {
            char file[32], actual[64];
            snprintf(file, sizeof(file), "\\DATA\\SEN%u%u.BIN", ch, ch+1);
            crc = s5rv_crc32(g_frame_pool, BYTES);
            int fd = kern_broker_file_open(file, LANTERN_FMODE_WRITE, actual, sizeof(actual));
            if (fd > 0) {
                size_t written = 0;
                rc = kern_broker_file_write_fd_chunk(fd, g_frame_pool, BYTES, 1048576, &written);
                if (kern_broker_file_close(fd) || written != BYTES) rc = -5;
            }
        }
        res.elapsed_ms += att.elapsed_ms;
        if (!rc) {
            ++saved;
            res.source = 2;
            res.captured |= valid;
            res.non_sentinel_bytes = att.non_sentinel;
            res.crc32 = crc;
        }
        pos += (size_t)snprintf(g_export_buf+pos, 256,
            "PAIR=%u%u PWF=%x,%x BRESP=%x,%x MS=%u NON_A5=%u FLAT=%u BLANK=%u VALID=%u CRC32=%08x WRITE_RC=%d\n",
            ch, ch+1, att.intflg0, att.intflg1, att.bresp0, att.bresp1, att.elapsed_ms,
            att.non_sentinel, flat, blank, (unsigned)valid, crc, rc);
    }
    int rc = kern_broker_file_write("\\DATA\\SENPAIRS.TXT", g_export_buf, pos, res.out_path, sizeof(res.out_path));
    snprintf(res.detail, sizeof(res.detail), rc ? "ERR SENPAIRS.TXT write" :
             "SENPAIRS.TXT  %u/4 pairs saved", saved);
    if (out) *out = res;
    return rc;
}

/* The camera keeps its temperatures in one block of 16-bit values: image sensor at
 * +0x1222 and battery at +0x1226 (Kelvin, printed as value - 273 by 0x11CE955F4). The
 * battery level code (bat_remain.c, 0x11CE777E0) reads +0x1228 from the same block.
 * Log offsets 0x1200..0x127F so a session's battery drain shows which value follows it. */
#define CAM_POWER_BLOCK_VA 0x10F819200UL
void kern_inst_log_power_block(const char *tag)
{
#ifndef LANTERN_HOST_TEST
    const volatile uint16_t *w = (const volatile uint16_t *)CAM_POWER_BLOCK_VA;
    char line[64 * 5 + 1];
    size_t n = 0;
    for (unsigned i = 0; i < 64U && n + 6U < sizeof(line); i++)
        n += (size_t)snprintf(line + n, sizeof(line) - n, "%04x ", (unsigned)w[i]);
    if (n) line[n - 1] = '\0';
    lantern_log_printf("BATT: %s +0x1200: %s\n", tag, line);
#else
    lantern_log_printf("BATT: %s +0x1200: (host)\n", tag);
#endif
}

uint32_t kern_rtc_dos_timestamp(uint8_t *out_10ms, char *iso_buf, size_t iso_cap)
{
    uint32_t year = 2026U, mon = 12U, day = 20U, hour = 12U, min = 0U, sec = 0U;
#ifndef LANTERN_HOST_TEST
    if (lantern_mmio_read32(S5II_RTC_GET_DATETIME_VA) == S5II_RTC_GET_DATETIME_W0) {
        uint8_t dt[32] __attribute__((aligned(8)));
        memset(dt, 0, sizeof(dt));
        ((void (*)(void *))S5II_RTC_GET_DATETIME_VA)(dt);
        uint32_t y = (uint32_t)dt[0] | ((uint32_t)dt[1] << 8);
        uint32_t mo = dt[2], d = dt[3], h = dt[4], mi = dt[5], s = dt[6];
        if (y >= 2020U && y <= 2099U && mo >= 1U && mo <= 12U &&
            d >= 1U && d <= 31U && h <= 23U && mi <= 59U && s <= 59U) {
            year = y; mon = mo; day = d; hour = h; min = mi; sec = s;
        }
    }
#endif
    if (out_10ms) *out_10ms = (uint8_t)((sec & 1U) * 100U);
    if (iso_buf && iso_cap > 0U) {
        snprintf(iso_buf, iso_cap, "%04u-%02u-%02u %02u:%02u:%02u",
                 (unsigned)year, (unsigned)mon, (unsigned)day,
                 (unsigned)hour, (unsigned)min, (unsigned)sec);
    }
    return ((year - 1980U) << 25) | (mon << 21) | (day << 16) |
           (hour << 11) | (min << 5) | (sec >> 1);
}

bool kern_thermal_read(uint16_t *body_dc, uint16_t *soc_dc, uint32_t *fan_state)
{
    if (body_dc)   *body_dc   = 0U;
    if (soc_dc)    *soc_dc    = 0U;
    if (fan_state) *fan_state = 0U;
#ifdef LANTERN_HOST_TEST
    return false;
#else
    bool ok = false;
    uint32_t valid_w = lantern_mmio_read32(S5II_THERMO_VALID_VA & ~3UL);
    uint8_t valid = (uint8_t)(valid_w >> 24);
    if (valid) {
        uint16_t b = (uint16_t)(lantern_mmio_read32(S5II_THERMO_BODY_DC_VA) & 0xFFFFU);
        if (b > 0U && b < 1200U) {
            if (body_dc) *body_dc = b;
            ok = true;
        }
    }
    uint16_t s = (uint16_t)(lantern_mmio_read32(S5II_THERMO_SOC_DC_VA & ~3UL) >> 16);
    if (s > 0U && s < 1200U) {
        if (soc_dc) *soc_dc = s;
        ok = true;
    }
    if (fan_state) *fan_state = lantern_mmio_read32(S5II_FAN_STATE_VA);
    return ok;
#endif
}

bool kern_fan_boost_set(bool fast)
{
#ifdef LANTERN_HOST_TEST
    (void)fast;
    return false;
#else
    if (lantern_mmio_read32(S5II_FAN_SET_SPEED_VA) != S5II_FAN_SET_SPEED_W0)
        return false;
    /* 4 = FAST cooling fan, 2 = NORMAL (never pass 0 = OFF). */
    ((void (*)(uint32_t))S5II_FAN_SET_SPEED_VA)(fast ? 4U : 2U);
    return true;
#endif
}
