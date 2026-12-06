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

    bool active = ((trg & 1U) != 0U) || (paen != 0U) || (lsize != 0U) || (sa0 != 0ULL);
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
 * Direct Internal Bayer RAW — Gate G3 Sustained DFS SD Write Benchmark
 *
 * Streams non-compressible pseudo-random chunks via proven kern_broker_file_open/
 * write_fd/close timed with 24 MHz CNTVCT_EL0. Pure integer math (0 FP/NEON!).
 * ============================================================================ */
int kern_inst_sd_bench(uint32_t total_mib, lantern_sd_bench_result_t *out)
{
    if (!g_frame_pool || g_frame_pool_cap < 65536U || !g_export_buf || g_export_cap < 4096U)
        return -1;

    lantern_sd_bench_result_t res;
    memset(&res, 0, sizeof(res));
    lantern_job_t *job = alloc_job(LANTERN_JOB_KIND_SD_BENCH, false);

    uint32_t chunk_bytes = (g_frame_pool_cap >= 1048576U) ? 1048576U : 65536U;
    uint32_t chunks = (total_mib == 0U) ? 32U : total_mib;
    if (chunks > 64U) chunks = 64U;
#ifdef LANTERN_HOST_TEST
    if (chunks > 4U) chunks = 4U;
#endif

    /* Fill 1 chunk with non-compressible xorshift32 pattern */
    uint32_t x = 0x13579BDFU;
    uint32_t *wptr = (uint32_t *)g_frame_pool;
    uint32_t words = chunk_bytes / 4U;
    for (uint32_t i = 0; i < words; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        wptr[i] = x;
    }

    char bin_path[64];
    bin_path[0] = '\0';
    int fd = kern_broker_file_open("\\DATA\\SDBENCH.BIN", LANTERN_FMODE_WRITE, bin_path, sizeof(bin_path));
    if (fd < 1) {
        job->state        = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms  = kern_time_ms();
        job->result_code  = fd;
        job->result_vocab = (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        snprintf(res.detail, sizeof(res.detail), "SDBENCH open FAILED rc=%d", fd);
        strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
        if (out) *out = res;
        return fd;
    }

    uint32_t chunk_ms[64];
    uint64_t t_start = lantern_cntvct();
    uint64_t min_ticks = UINT64_MAX;
    uint64_t max_ticks = 0;
    uint64_t sum_ticks = 0;
    uint32_t total_written = 0;
    int rc = 0;

    for (uint32_t i = 0; i < chunks; i++) {
        uint64_t c0 = lantern_cntvct();
        size_t wrote = 0;
        rc = kern_broker_file_write_fd(fd, g_frame_pool, chunk_bytes, &wrote);
        uint64_t c1 = lantern_cntvct();
        uint64_t dt = (c1 > c0) ? (c1 - c0) : 1ULL;
        chunk_ms[i] = (uint32_t)(dt / S5II_TICKS_PER_MS);
        if (dt < min_ticks) min_ticks = dt;
        if (dt > max_ticks) max_ticks = dt;
        sum_ticks += dt;
        total_written += (uint32_t)wrote;
        if (rc != 0 || wrote != chunk_bytes) {
            if (rc == 0) rc = -6;
            break;
        }
        res.chunks_written = i + 1U;
    }

    int crc = kern_broker_file_close(fd);
    uint64_t t_end = lantern_cntvct();
    if (rc == 0 && crc != 0) rc = crc;

    uint64_t total_ticks = (t_end > t_start) ? (t_end - t_start) : 1ULL;
    res.total_bytes = total_written;
    res.chunk_bytes = chunk_bytes;
    res.total_ms    = (uint32_t)(total_ticks / S5II_TICKS_PER_MS);
    if (res.chunks_written > 0U) {
        res.min_chunk_ms = (uint32_t)(min_ticks / S5II_TICKS_PER_MS);
        res.avg_chunk_ms = (uint32_t)((sum_ticks / (uint64_t)res.chunks_written) / S5II_TICKS_PER_MS);
        res.max_chunk_ms = (uint32_t)(max_ticks / S5II_TICKS_PER_MS);
    }
    /* Decimal MB/s * 10 = (total_bytes * 240,000,000) / (total_ticks * 1,000,000) = (total_bytes * 240) / total_ticks */
    uint64_t mbps10_u64 = ((uint64_t)total_written * 240ULL) / total_ticks;
    res.mbps_x10 = (mbps10_u64 > 99999ULL) ? 99999U : (uint32_t)mbps10_u64;

    if (rc != 0) {
        job->state        = (uint8_t)LANTERN_JOB_FAILED;
        job->finished_ms  = kern_time_ms();
        job->result_code  = rc;
        job->result_vocab = (uint8_t)LANTERN_RES_PIPELINE_ERROR;
        snprintf(res.detail, sizeof(res.detail), "SDBENCH write FAILED rc=%d (%u B)",
                 rc, (unsigned)total_written);
        strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
        if (out) *out = res;
        return rc;
    }

    size_t pos = 0, cap = g_export_cap;
    const char *v2k_raw  = (res.mbps_x10 >= 1000U) ? "PASS" : "TOO_SLOW";
    const char *v2k_comp = (res.mbps_x10 >= 550U)  ? "PASS" : "TOO_SLOW";
    const char *v3k_comp = (res.mbps_x10 >= 1150U) ? "PASS" : "TOO_SLOW";
    pos += (size_t)snprintf(g_export_buf + pos, cap - pos,
        "# LUMIX LIGHTBULB OS — DFS SD WRITE BENCHMARK (GATE G3)\n"
        "SCHEMA=sdbench-v1\n"
        "FW_ID=%s\n"
        "BIN_PATH=%s\n"
        "TOTAL_BYTES=%u\n"
        "CHUNK_BYTES=%u\n"
        "CHUNKS=%u\n"
        "TOTAL_MS=%u\n"
        "SUSTAINED_MBPS=%u.%u\n"
        "MIN_CHUNK_MS=%u\n"
        "AVG_CHUNK_MS=%u\n"
        "MAX_CHUNK_MS=%u\n"
        "VERDICT_2K_OG_24P_RAW12=%s\n"
        "VERDICT_2K_OG_24P_2TO1=%s\n"
        "VERDICT_3K_OG_24P_2TO1=%s\n"
        "# CHUNK_IDX MS\n",
        LANTERN_FW_ID_STR, bin_path[0] ? bin_path : "\\DATA\\SDBENCH.BIN",
        (unsigned)res.total_bytes, (unsigned)res.chunk_bytes, (unsigned)res.chunks_written,
        (unsigned)res.total_ms, (unsigned)(res.mbps_x10 / 10U), (unsigned)(res.mbps_x10 % 10U),
        (unsigned)res.min_chunk_ms, (unsigned)res.avg_chunk_ms, (unsigned)res.max_chunk_ms,
        v2k_raw, v2k_comp, v3k_comp);
    for (uint32_t i = 0; i < res.chunks_written && pos + 32U < cap; i++) {
        pos += (size_t)snprintf(g_export_buf + pos, cap - pos, "%02u %u\n",
                                (unsigned)i, (unsigned)chunk_ms[i]);
    }

    char rep_path[64];
    rep_path[0] = '\0';
    int wrc = kern_broker_file_write("\\DATA\\SDBENCH.TXT", g_export_buf, pos, rep_path, sizeof(rep_path));
    strncpy(res.out_path, rep_path[0] ? rep_path : "\\DATA\\SDBENCH.TXT", sizeof(res.out_path) - 1);
    snprintf(res.detail, sizeof(res.detail), "%u.%u MB/s | max=%ums | 2K:%s 2K-2:1:%s",
             (unsigned)(res.mbps_x10 / 10U), (unsigned)(res.mbps_x10 % 10U),
             (unsigned)res.max_chunk_ms, v2k_raw, v2k_comp);

    job->state         = (wrc == 0) ? (uint8_t)LANTERN_JOB_DONE : (uint8_t)LANTERN_JOB_FAILED;
    job->finished_ms   = kern_time_ms();
    job->result_code   = wrc;
    job->export_state  = (wrc == 0) ? (uint8_t)LANTERN_EXPORT_DONE : (uint8_t)LANTERN_EXPORT_FAILED;
    job->result_vocab  = (wrc == 0) ? (uint8_t)LANTERN_RES_OK : (uint8_t)LANTERN_RES_PIPELINE_ERROR;
    job->bytes_written = res.total_bytes;
    strncpy(job->detail, res.detail, sizeof(job->detail) - 1);
    lantern_log_printf("INST: sd_bench %s (%u B in %u ms)\n",
                       res.detail, (unsigned)res.total_bytes, (unsigned)res.total_ms);
    if (out) *out = res;
    return wrc;
}
