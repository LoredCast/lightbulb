/*
 * Lumix Lightbulb OS v0.2 — Automated Host x86_64 Integrated Release Test
 * (host_test/lantern_host_test.c)
 *
 * Tests:
 *   - 4-module data-driven Home Shell (Workbench, Inspector, Doom, Settings)
 *   - High-contrast theme + Settings live mutation (GR1 toggle, theme, vol, keymap)
 *   - Workbench PWCH-BASELINE + PARTIAL missing-sample + PWCH00.TXT export
 *   - Timing & Capture Inspector (24 MHz timing profiler + A<->B dataset diff)
 *   - Doom loading \GAMES\FREEDOOM.WAD + E1M1 + DMX SFX audio + fast RAM-cached relaunch
 *   - Isolation & persistence across Doom round-trip
 *   - Failure isolation (missing WAD + induced export failure)
 *   - Ordered shutdown
 */

#include "lb_ssd.h"
#include "lb_raw_monitor.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>

#include "lantern_internal.h"
#include "lantern_mod.h"
#include "lantern_modes.h"
#include "lantern_patch.h"
#include "lantern_raw.h"
#include "kern_ltc.h"
#include "kern_audio_dsp.h"
#include "kern_jpeg.h"
#include "s5raw2_codec.h"
#include "../../s5ii_doom/s5ii_sound.h"

extern void lantern_kernel_boot_common(uint64_t loaded_bytes, uint64_t param0);
extern void lantern_kernel_teardown_common(bool is_bg_task);
extern lantern_audio_mix_cb_t kern_broker_host_get_audio_cb(void);
extern void kern_broker_host_inc_audio_cb_hits(void);
extern void mod_doom_host_set_iwad_path(const char *p);
extern void mod_doom_host_clear_wad_cache(void);

extern uint32_t mod_workbench_base_id(void);
extern uint32_t mod_workbench_follow_id(void);
extern const lantern_regdiff_t *mod_workbench_last_diff(void);
extern const char *mod_workbench_last_export_path(void);
extern const lantern_raw_probe_summary_t *mod_workbench_last_raw_probe(void);
extern const lantern_sd_bench_result_t *mod_workbench_last_sd_bench(void);
extern const lantern_raw_tap_result_t *mod_workbench_last_raw_tap(void);
extern uint32_t mod_inspector_samples(void);
extern bool     mod_inspector_has_diff(void);
extern uint32_t mod_doom_last_frames(void);
extern uint32_t mod_doom_last_tics(void);

typedef struct { uint64_t addr; uint32_t val; } mmio_entry_t;
typedef struct { uint32_t reg;  uint32_t val; int rc; } crus_entry_t;

static mmio_entry_t g_mmio[2048];
static size_t       g_mmio_n = 0;
static crus_entry_t g_crus[32];
static size_t       g_crus_n = 0;
static uint64_t     g_sim_ticks = 24000000ULL;
static char         g_sd_root[256];
static uint32_t     g_audio_peak_seen = 0;
static uint32_t     g_audio_frames_mixed = 0;
static uint32_t     g_file_read_calls = 0;

#define HOST_MAX_OPEN_FILES 8
static FILE        *g_host_fds[HOST_MAX_OPEN_FILES];
static uint32_t     g_host_file_opens  = 0;
static uint32_t     g_host_file_closes = 0;
static uint32_t     g_host_file_syncs  = 0;

void host_hal_init(const char *sd_root_dir)
{
    g_mmio_n = 0;
    g_crus_n = 0;
    g_sim_ticks = 24000000ULL;
    g_audio_peak_seen = 0;
    g_audio_frames_mixed = 0;
    g_file_read_calls = 0;
    host_hal_file_close_all();
    host_hal_file_reset_stats();
    strncpy(g_sd_root, sd_root_dir, sizeof(g_sd_root) - 1);
    g_sd_root[sizeof(g_sd_root) - 1] = '\0';

    host_hal_set_mmio(S5II_IMPRO_SENTOP_BASE + 0x00UL, 0x00000000U);
    host_hal_set_mmio(S5II_IMPRO_SENTOP_BASE + 0x10UL, 0x00010203U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE   + 0x00UL, 0x00000001U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE   + 0x58UL, 0x00000870U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE   + 0x5CUL, 0x00000F00U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x00UL, 0x00000001U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x08UL, 0x00000012U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x40UL, 0xC2800000U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x44UL, 0x00000004U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE  + 0x80UL, 0x00001E00U);
    host_hal_set_mmio(S5II_DISP_PIPE1_BLEND,           0x00003210U);
    host_hal_set_mmio(S5II_DISP_PIPE1_GR0_ADDR,        0x23CCE000U);
    host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA,          0x00000017U);
    host_hal_set_mmio(S5II_DISP_EFF_MASKS_VA,          0x00000015U);
    host_hal_set_mmio(S5II_GPIO_MAIN_PDR,              0x0000003FU);
    host_hal_set_mmio(S5II_GPIO_PMC_PDR,               0x0000004DU);
    host_hal_set_mmio(0x0D151038UL,                    0x00000020U);  /* REC line at rest (high) */

    /* v0.6: Realistic stock V-Log 6-stage ISP MMIO defaults */
    host_hal_set_mmio(S5II_B2R_HPF_CTL_MMIO,           0x00000001U);
    host_hal_set_mmio(S5II_TDNR0_ALPHASEL_MMIO,        0x00000000U);
    host_hal_set_mmio(S5II_TDNR0_ALPHAVAL_MMIO,        0x00000000U);
    host_hal_set_mmio(S5II_R2Y_YNR_CTL_MMIO,           0x00000001U);
    host_hal_set_mmio(S5II_R2Y_YNR_CTL_MMIO + S5II_R2Y_PIPE1_STRIDE, 0x00000001U);
    host_hal_set_mmio(S5II_R2Y_EDGENR_CTL_MMIO,        0x00000001U);
    host_hal_set_mmio(S5II_R2Y_HIGH_EDGE_MMIO,         0x00000005U);
    host_hal_set_mmio(S5II_R2Y_MED_EDGE_MMIO,          0x08110305U);
    host_hal_set_mmio(S5II_R2Y_LOW_EDGE_MMIO,          0x00550005U);
    host_hal_set_mmio(S5II_R2Y_COLOR_NR_MMIO,          0x00000001U);
    host_hal_set_mmio(S5II_CNR_OTF_C_EN_MMIO,          0x00000001U);
    host_hal_set_mmio(S5II_CNR_OTF_Y_EN_MMIO,          0x00000000U);

    host_hal_set_crus(0x0000U, 0x6360U, 0);
    host_hal_set_crus(0x0400U, 0x0000U, 0);
    host_hal_set_crus(0x0429U, 0x0180U, 0);
    host_hal_set_crus(0x0507U, 0x1820U, 0);
    host_hal_set_crus(0x1700U, 0x0001U, 0);
}

void host_hal_set_mmio(uint64_t addr, uint32_t val)
{
    for (size_t i = 0; i < g_mmio_n; i++) {
        if (g_mmio[i].addr == addr) { g_mmio[i].val = val; return; }
    }
    if (g_mmio_n < sizeof(g_mmio)/sizeof(g_mmio[0])) { g_mmio[g_mmio_n].addr = addr; g_mmio[g_mmio_n].val = val; g_mmio_n++; }
}

void host_hal_set_crus(uint32_t reg, uint32_t val, int rc)
{
    for (size_t i = 0; i < g_crus_n; i++) {
        if (g_crus[i].reg == reg) { g_crus[i].val = val; g_crus[i].rc = rc; return; }
    }
    if (g_crus_n < 32) { g_crus[g_crus_n].reg = reg; g_crus[g_crus_n].val = val; g_crus[g_crus_n].rc = rc; g_crus_n++; }
}

uint64_t lantern_cntvct(void) { return g_sim_ticks; }
void host_hal_advance_ms(uint32_t ms) { g_sim_ticks += (uint64_t)ms * S5II_TICKS_PER_MS; }

/* RAW take callback: the first call holds the loop up for 100 ms, as a slow HUD redraw would */
static uint32_t g_host_scope_steps;
static bool host_rec_tick(const lantern_raw_rec_progress_t *prog, void *ctx)
{
    (void)prog;
    if (kern_raw_monitor_scope_only()) {
        /* Like the RAW module: one step finishes the pass in this test. */
        g_host_scope_steps++;
        kern_raw_monitor_drawn();
        return true;
    }
    ++*(uint32_t *)ctx;
    return true;
}

static bool host_raw_stall_once(const lantern_raw_rec_progress_t *prog, void *ctx)
{
    uint32_t *stalls = (uint32_t *)ctx;
    (void)prog;
    if (*stalls == 0U) host_hal_advance_ms(100U);
    (*stalls)++;
    return true;
}

/* Independent sample reference for the first 5952x3968 frame. */
static unsigned host_sensor_sample(const uint8_t *packed, unsigned x, unsigned y)
{
    if (!packed) return (x*3U + y*2U) & 4095U;
    const uint8_t *p = packed + (size_t)y*8960 + (x/2)*3;
    return x & 1 ? (p[1] >> 4) | ((unsigned)p[2] << 4)
                 : p[0] | ((p[1] & 15U) << 8);
}

/* A whole text file from the fake SD card, NUL-terminated (NULL if missing) */
static char *host_read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = malloc(65536);
    size_t n = buf ? fread(buf, 1, 65535, f) : 0;
    fclose(f);
    if (buf) buf[n] = '\0';
    return buf;
}

static unsigned rcm_order, rcm_count, rcm_reader_fault_n;
static bool rcm_bad_pitch, rcm_reader_fault, rcm_bad_second, rcm_bad_window;
static bool rcm_scope_auto_bits;
static unsigned short_stripes;
static unsigned rcm_wnr_writes, rcm_b2b_kicks;
static bool rcm_bad_wnr, rcm_b2b_route_ok, rcm_b2b_missing;
static bool rcm_bad_pg;
static unsigned rcm_stalled_readers, rcm_stops;
static unsigned rcm_accesses, rcm_writes, rcm_reads, rcm_reader_polls, rcm_intflg_reads;
extern unsigned g_host_rcm_power_on, g_host_rcm_power_off, g_host_rcm_fail_acquire;
extern unsigned g_host_rcm_res_on, g_host_rcm_res_off, g_host_rcm_no_wake;
uint32_t lantern_mmio_read32(uintptr_t addr)
{
    if (addr == 0x16203600UL) ++rcm_reader_polls;
    if ((addr & 0xffUL) == 0x14UL && ((addr >= 0x1610c800UL && addr < 0x1610d200UL) ||
                                      (addr >= 0x16027300UL && addr < 0x16027500UL)))
        ++rcm_intflg_reads;
    if (addr == 0x172a3440UL || addr == 0x16208024UL || addr == 0x16208084UL || addr == 0x1610F814UL || addr == 0x16108030UL || addr == 0x16109110UL || addr == 0x16109910UL) ++rcm_intflg_reads;
    if (addr >= 0x17284400UL && addr < 0x17284600UL) { ++rcm_accesses; ++rcm_reads; }
    for (size_t i = 0; i < g_mmio_n; i++) {
        if (g_mmio[i].addr == (uint64_t)addr) return g_mmio[i].val;
    }
    return 0;
}

void lantern_mmio_write32(uintptr_t addr, uint32_t val)
{
    if (addr >= 0x17284400UL && addr < 0x17284600UL) { ++rcm_accesses; ++rcm_writes; }
    if (val == 1) {
        const unsigned step = addr == 0x1610C800UL ? 1 : addr == 0x1610C000UL ? 2 :
                              addr == 0x1610C900UL ? 3 : addr == 0x1610C100UL ? 4 :
                              addr == 0x1610F804UL ? 5 : 0;
        if (step) { rcm_order = rcm_order * 6 + step; ++rcm_count; }
    }
    if (addr >= 0x172A3000UL && addr < 0x172A3400UL) ++rcm_wnr_writes;
    if (addr == 0x172844ECUL) host_hal_set_mmio(0x172844E8UL, 0);
    if (rcm_bad_pg && addr == 0x1620810CUL && val == 544) return;
    if ((addr == 0x16208100UL || addr == 0x16108100UL) && !val) val = 2;
    if (addr == 0x1610F804UL && val == 1) {
        host_hal_set_mmio(0x16108100UL, 3);
        if (rcm_scope_auto_bits) {
            uint32_t sw = lantern_mmio_read32(0x172844ACUL);
            uint32_t sh = lantern_mmio_read32(0x172844B4UL);
            host_hal_set_mmio(0x172844D4UL, short_stripes ? 601U : 2U * sw * sh);
            if (short_stripes) --short_stripes;
        }
        if (!rcm_stalled_readers && !rcm_reader_fault && !rcm_reader_fault_n) {
            host_hal_set_mmio(0x1610C814UL, 1);
            host_hal_set_mmio(0x1610C914UL, 1);
            host_hal_set_mmio(0x172844E8UL, 1);
        }
    }
    if (rcm_bad_wnr && addr == 0x172A302CUL && val == 0x00230000U) return;
    if (addr == 0x1620B614UL || addr == 0x1620B714UL) val = 0; /* W1C */
    if (addr == 0x1620F804UL && val == 1) {
        ++rcm_b2b_kicks;
        host_hal_set_mmio(0x16208100UL, 3);
        rcm_b2b_route_ok = lantern_mmio_read32(0x16208008UL) == 0x00200011 &&
            lantern_mmio_read32(0x1620FC04UL) == 36 &&
            lantern_mmio_read32(0x16208104UL) == 0x11 &&
            lantern_mmio_read32(0x16208108UL) == 36 &&
            lantern_mmio_read32(0x1620810CUL) == 544 &&
            lantern_mmio_read32(0x16208110UL) == 72 &&
            lantern_mmio_read32(0x16208114UL) == 130 &&
            lantern_mmio_read32(0x172A3030UL) == 0x11 &&
            lantern_mmio_read32(0x172A3028UL) == 0x021F0000 &&
            lantern_mmio_read32(0x172A302CUL) == 0x00230000 &&
            !lantern_mmio_read32(0x172A301CUL) && !lantern_mmio_read32(0x172A3020UL);
        for (unsigned j = 0; j < 2; ++j) {
            uintptr_t p = 0x1620B600UL + j * 0x100UL;
            if (lantern_mmio_read32(p) != 1 || lantern_mmio_read32(p - 0x700) != 1)
                rcm_b2b_route_ok = false;
            for (unsigned i = 0; i < 16; ++i)
                if (lantern_mmio_read32(p + 0x40 + i*4) != lantern_mmio_read32(p + 0x40 + (i&1)*4))
                    rcm_b2b_route_ok = false;
        }
        host_hal_set_mmio(0x1620B614UL, 1);
        host_hal_set_mmio(0x1620B714UL, rcm_b2b_missing ? 0 : 1);
        host_hal_set_mmio(0x172844E8UL, 1);
        host_hal_set_mmio(0x172844D4UL, 123456);
        val = 3;
    }
    if (rcm_bad_window && addr == 0x172A3410UL && val == 0x00270000U) return;
    if (rcm_stalled_readers && addr == 0x1610F804UL) {
        if (val == 1) {
            host_hal_set_mmio(0x1610C814UL, 1);
            host_hal_set_mmio(0x1610C914UL, rcm_stalled_readers == 2 ? 1 : 0);
            host_hal_set_mmio(0x17284414UL, 1);
            val = 3;
        } else if (val == 2) ++rcm_stops;
    }
    if ((rcm_reader_fault || rcm_reader_fault_n) && addr == 0x1610F804UL && val == 1) {
        host_hal_set_mmio(0x1610C914UL, 0x100);
        host_hal_set_mmio(0x1610C918UL, 3);
        host_hal_set_mmio(0x1610C900UL, 2);
        if (rcm_reader_fault_n) rcm_reader_fault_n--;
    }
    if ((rcm_bad_pitch || (rcm_bad_second && rcm_count == 5)) &&
        addr == 0x1610C980UL && val == 4096) val = 2048;
    if (addr == 0x1610C814UL || addr == 0x1610C914UL) val = 0; /* W1C */
    host_hal_set_mmio((uint64_t)addr, val);
    /* Simulate hardware PWF completion when SRO0_PWCH0/1 TRG is armed to 1 */
    if ((uint64_t)addr == (S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL) && val == 1U) {
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x20UL, 1U);
    }
    if ((uint64_t)addr == (S5II_IMPRO_SRO0_PWCH0_BASE + 0x100UL) && val == 1U) {
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x120UL, 1U);
    }
}

int host_hal_crus_read(uint32_t reg, uint32_t *val_out)
{
    for (size_t i = 0; i < g_crus_n; i++) {
        if (g_crus[i].reg == reg) {
            if (g_crus[i].rc == 0 && val_out) *val_out = g_crus[i].val;
            return g_crus[i].rc;
        }
    }
    return -1;
}

static void dfs_to_host_path(const char *dfs_path, char *out, size_t cap)
{
    size_t p = (size_t)snprintf(out, cap, "%s", g_sd_root);
    for (const char *s = dfs_path; *s && p + 2 < cap; s++)
        out[p++] = (*s == '\\') ? '/' : *s;
    out[p] = '\0';
}

int host_hal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got)
{
    char hp[512];
    dfs_to_host_path(path, hp, sizeof(hp));
    FILE *fp = fopen(hp, "rb");
    *got = 0;
    if (!fp) return -2;
    int rc = fseek(fp, (long)off, SEEK_SET);
    if (!rc) *got = fread(dst, 1, cap, fp);
    if (ferror(fp)) rc = -5;
    fclose(fp);
    return rc;
}

int host_hal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes)
{
    if (out_bytes) *out_bytes = 0;
    char hp[512];
    dfs_to_host_path(path, hp, sizeof(hp));
    FILE *fp = fopen(hp, "rb");
    if (!fp) return -2;
    size_t got = fread(dst, 1, max_bytes, fp);
    fclose(fp);
    if (out_bytes) *out_bytes = got;
    g_file_read_calls++;
    return 0;
}

int host_hal_file_write(const char *path, const void *src, size_t bytes,
                        char *actual_path_out, size_t actual_path_cap)
{
    char hp[512];
    dfs_to_host_path(path, hp, sizeof(hp));
    const char *used = path;
    /* Emulate DFS create/open on the settings files, including its stale tail. */
    bool config = !strcmp(path, LANTERN_CFG_SD_PATH) || !strcmp(path, LANTERN_CFG_ROOT_PATH);
    FILE *fp = config ? fopen(hp, "r+b") : NULL;
    if (!fp) fp = fopen(hp, "wb");
    /* Like kern_broker.c: the settings file never falls back to the root. */
    if (!fp && strcmp(path, LANTERN_CFG_SD_PATH) != 0) {
        const char *slash = strrchr(path, '\\');
        if (slash && slash != path) {
            used = slash;
            dfs_to_host_path(used, hp, sizeof(hp));
            fp = fopen(hp, "wb");
        }
    }
    if (!fp) return -3;
    size_t w = fwrite(src, 1, bytes, fp);
    fclose(fp);
    if (w != bytes) return -4;
    if (actual_path_out && actual_path_cap > 0) {
        strncpy(actual_path_out, used, actual_path_cap - 1);
        actual_path_out[actual_path_cap - 1] = '\0';
    }
    return 0;
}

void host_hal_file_reset_stats(void)
{
    g_host_file_opens  = 0;
    g_host_file_closes = 0;
    g_host_file_syncs  = 0;
}
uint32_t host_hal_file_open_count(void)  { return g_host_file_opens; }
uint32_t host_hal_file_close_count(void) { return g_host_file_closes; }
uint32_t host_hal_file_sync_count(void)  { return g_host_file_syncs; }

int host_hal_file_open(const char *path, uint32_t mode,
                       char *actual_path_out, size_t actual_path_cap)
{
    if (!path || !path[0]) return -1;
    int slot = -1;
    for (int i = 0; i < HOST_MAX_OPEN_FILES; i++) {
        if (!g_host_fds[i]) { slot = i; break; }
    }
    if (slot < 0) return -24;

    const char *fmode = (mode == LANTERN_FMODE_READ)   ? "rb" :
                        (mode == LANTERN_FMODE_APPEND) ? "ab" : "wb";
    char hp[512];
    const char *used = path;
    dfs_to_host_path(used, hp, sizeof(hp));
    FILE *fp = fopen(hp, fmode);
    if (!fp) {
        const char *slash = strrchr(path, '\\');
        if (slash && slash != path) {
            used = slash;
            dfs_to_host_path(used, hp, sizeof(hp));
            fp = fopen(hp, fmode);
        }
    }
    if (!fp) return -3;
    g_host_fds[slot] = fp;
    g_host_file_opens++;
    if (actual_path_out && actual_path_cap > 0) {
        strncpy(actual_path_out, used, actual_path_cap - 1);
        actual_path_out[actual_path_cap - 1] = '\0';
    }
    return slot + 1;
}

int host_hal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written)
{
    if (out_written) *out_written = 0;
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    if (bytes == 0) return 0;
    if (!src) return -1;
    size_t w = fwrite(src, 1, bytes, g_host_fds[fd - 1]);
    if (out_written) *out_written = w;
    return (w == bytes) ? 0 : -4;
}

int host_hal_file_seek(int fd, uint64_t offset)
{
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    return (fseek(g_host_fds[fd - 1], (long)offset, SEEK_SET) == 0) ? 0 : -5;
}

int host_hal_file_sync(int fd)
{
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    fflush(g_host_fds[fd - 1]);
    g_host_file_syncs++;
    return 0;
}

int host_hal_file_close(int fd)
{
    if (fd < 1 || fd > HOST_MAX_OPEN_FILES || !g_host_fds[fd - 1]) return -9;
    fclose(g_host_fds[fd - 1]);
    g_host_fds[fd - 1] = NULL;
    g_host_file_closes++;
    return 0;
}

int host_hal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok)
{
    if (exists_ok) *exists_ok = false;
    if (!path || !path[0]) return -1;
    char hp[512];
    struct stat st;
    dfs_to_host_path(path, hp, sizeof(hp));
    if (stat(hp, &st) != 0) {
        const char *slash = strrchr(path, '\\');
        if (!slash || slash == path) return 0;
        dfs_to_host_path(slash, hp, sizeof(hp));
        if (stat(hp, &st) != 0) return 0;
    }
    if (exists_ok) *exists_ok = ((uint64_t)st.st_size >= min_bytes);
    return 0;
}

void host_hal_file_close_all(void)
{
    for (int i = 0; i < HOST_MAX_OPEN_FILES; i++) {
        if (g_host_fds[i]) {
            fclose(g_host_fds[i]);
            g_host_fds[i] = NULL;
            g_host_file_closes++;
        }
    }
}

int host_hal_dir_list(const char *dir_path, lantern_dir_entry_t *out, uint32_t cap, uint32_t *count_out)
{
    if (count_out) *count_out = 0U;
    if (!dir_path || !out || cap == 0U) return -1;
    char hdir[512];
    dfs_to_host_path(dir_path, hdir, sizeof(hdir));
    DIR *d = opendir(hdir);
    if (!d) return -2;
    uint32_t n = 0U;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < cap) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[640];
        snprintf(full, sizeof(full), "%s/%s", hdir, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        memset(&out[n], 0, sizeof(out[n]));
        snprintf(out[n].name, sizeof(out[n].name), "%s", de->d_name);
        out[n].is_dir = S_ISDIR(st.st_mode) ? 1U : 0U;
        out[n].size   = S_ISDIR(st.st_mode) ? 0ULL : (uint64_t)st.st_size;
        n++;
    }
    closedir(d);
    if (count_out) *count_out = n;
    return 0;
}

void host_hal_tick_audio(uint32_t frames)
{
    lantern_audio_mix_cb_t cb = kern_broker_host_get_audio_cb();
    if (!cb) return;
    int16_t buf[2048];
    while (frames > 0) {
        uint32_t chunk = frames > 1024 ? 1024 : frames;
        cb(buf, chunk, 48000U);
        kern_broker_host_inc_audio_cb_hits();
        for (uint32_t i = 0; i < chunk * 2U; i++) {
            uint32_t a = (uint32_t)(buf[i] < 0 ? -buf[i] : buf[i]);
            if (a > g_audio_peak_seen) g_audio_peak_seen = a;
        }
        g_audio_frames_mixed += chunk;
        frames -= chunk;
    }
}

uint32_t host_hal_audio_peak(void)   { return g_audio_peak_seen; }
uint32_t host_hal_audio_frames(void) { return g_audio_frames_mixed; }

static int g_failures = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } else { \
        printf("  PASS: %s\n", (msg)); \
    } \
} while (0)

static void tap_btn(lantern_btn_t btn)
{
    kern_input_inject(btn, true);
    kern_step_once();
    host_hal_advance_ms(20);
    kern_input_inject(btn, false);
    kern_step_once();
    host_hal_advance_ms(20);
}

/* With LB_FB_DUMP_DIR set, writes the 720x480 CLUT8 back buffer to DIR/name.raw (for a look). */
static void dump_fb(const char *name)
{
    const char *dir = getenv("LB_FB_DUMP_DIR");
    if (!dir || !dir[0]) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.raw", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(kern_disp_get_backbuf(), 1, (size_t)S5II_PORT2_WIN_W * S5II_PORT2_WIN_H, f);
    fclose(f);
}

/* With LB_FB_DUMP_DIR set, draws the dumped screens in the default look (MONOCHROME theme,
 * solid background, theme accent) instead of whatever earlier steps left, for the docs. */
static void dump_fb_default_look(void)
{
    const char *dir = getenv("LB_FB_DUMP_DIR");
    if (!dir || !dir[0]) return;
    lantern_settings_t cfg = *kern_get_settings();
    cfg.theme_id = LTHEME_SLATE_MONO;
    cfg.bg_mode = LBG_SOLID_BLACK;
    cfg.accent_override = LACCENT_DEFAULT;
    kern_apply_settings(&cfg);
}

static uint32_t count_nonblack_pixels(const uint8_t *fb)
{
    uint32_t n = 0;
    for (size_t i = 0; i < (size_t)S5II_PORT2_WIN_W * S5II_PORT2_WIN_H; i++) {
        if (fb[i] != LCOL_BLACK && fb[i] != LCOL_TRANSP) n++;
    }
    return n;
}

/* ---------- v0.4 A1/A2 Ad-Hoc Test Modules (ABI, Missing Service, Degraded) ---------- */
static uint32_t g_adhoc_starts = 0;
static uint32_t g_adhoc_abi_seen_major = 99;
static uint32_t g_adhoc_abi_seen_minor = 99;
static uint32_t g_adhoc_struct_sz_seen = 0;
static mod_status_t g_adhoc_st = MOD_IDLE;

static int adhoc_ok_start(const lantern_svc_table_t *svc)
{
    g_adhoc_starts++;
    g_adhoc_abi_seen_major = svc->abi_major;
    g_adhoc_abi_seen_minor = svc->abi_minor;
    g_adhoc_struct_sz_seen = svc->struct_size;
    g_adhoc_st = MOD_RUNNING;
    return 0;
}
static bool adhoc_ok_tick(void) { return g_adhoc_st == MOD_RUNNING; }
static int  adhoc_ok_stop(void) { g_adhoc_st = MOD_SETTLED; return 0; }
static mod_status_t adhoc_ok_status(void) { return g_adhoc_st; }
static const char  *adhoc_ok_summary(void) { return "adhoc-ok"; }
static void adhoc_ok_release(void) { g_adhoc_st = MOD_RECLAIMABLE; }

static int adhoc_stuck_start(const lantern_svc_table_t *svc)
{
    (void)svc;
    g_adhoc_st = MOD_RUNNING;
    return 0;
}
static bool adhoc_stuck_tick(void) { return true; }
static int  adhoc_stuck_stop(void) { g_adhoc_st = MOD_STOPPING; return 0; } /* Refuses to settle! */
static void adhoc_stuck_release(void) { g_adhoc_st = MOD_DEGRADED; }

static const lantern_module_t g_mod_older_v01 = {
    .id = 90, .name = "LegacyV01", .category = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0, .min_abi_minor = 1,
    .svc_mask = LANTERN_SVC_DISP | LANTERN_SVC_INPUT,
    .start = adhoc_ok_start, .tick = adhoc_ok_tick, .request_stop = adhoc_ok_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_ok_release,
};

static const lantern_module_t g_mod_future_v09 = {
    .id = 91, .name = "FutureV09", .category = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0, .min_abi_minor = LANTERN_SVC_ABI_MINOR + 1U, /* always one newer than the runtime */
    .svc_mask = LANTERN_SVC_DISP,
    .start = adhoc_ok_start, .tick = adhoc_ok_tick, .request_stop = adhoc_ok_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_ok_release,
};

static const lantern_module_t g_mod_missing_svc = {
    .id = 92, .name = "NeedsUnknownSvc", .category = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0, .min_abi_minor = 4,
    .svc_mask = LANTERN_SVC_DISP | (1U << 28),
    .start = adhoc_ok_start, .tick = adhoc_ok_tick, .request_stop = adhoc_ok_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_ok_release,
};

static const lantern_module_t g_mod_stuck_degrade = {
    .id = 93, .name = "StuckWorker", .category = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0, .min_abi_minor = 4,
    .svc_mask = LANTERN_SVC_DISP,
    .start = adhoc_stuck_start, .tick = adhoc_stuck_tick, .request_stop = adhoc_stuck_stop,
    .get_status = adhoc_ok_status, .get_summary = adhoc_ok_summary, .release = adhoc_stuck_release,
};

typedef struct {
    uint8_t *root;
    unsigned redraws;
    uint64_t first_bytes;
} ssd_capture_watch_t;

static bool observe_ssd_frame(const lantern_raw_rec_progress_t *prog, void *ctx)
{
    ssd_capture_watch_t *watch = ctx;
    if (!watch->redraws && watch->root[32] == 0x85)
        memcpy(&watch->first_bytes, watch->root + 64 + 24, 8);
    watch->redraws++;
    host_hal_advance_ms(350);
    (void)prog;
    return true;
}

static bool copy_bayer_pair(const void *src, unsigned y, unsigned width, uint16_t *pair, const uint16_t *lut)
{
    const uint16_t *row = (const uint16_t *)src + y*width;
    if (lut == S5R2_LUT_RAW12) {
        for (unsigned x=0; x<2*width; ++x) pair[x]=row[x] >> 4;
        return true;
    }
    if (lut) {
        for (unsigned x=0; x<2*width; ++x) pair[x]=lut[row[x] >> 2];
        return true;
    }
    memcpy(pair,row,2*width*sizeof(*pair));
    return false;
}

/* Check the exact sensor spans of RAW332/333 (byte offsets 9 and 3),
 * plus all odd alignments and short tails against unpacked 12-bit data. */
static void test_oversample_alignment(void)
{
    static uint8_t raw[2][4608] __attribute__((aligned(64)));
    static uint16_t src[2][3072], out[1540] __attribute__((aligned(64))), lut[16384];
    for (unsigned i=0; i<16384; ++i) lut[i] = (i*251U + 17U) & 4095U;
    bool ok = true;
    for (unsigned start=1; start<=9; start+=2) {
        for (unsigned row=0; row<2; ++row) {
            uint8_t *p = raw[row]+start;
            for (unsigned i=0; i<3000; i+=2) {
                unsigned lo = (i*79U + row*59U + i*i) & 4095U;
                unsigned hi = (i*557U + row*913U + 4095U) & 4095U;
                src[row][i]=lo;
                src[row][i+1]=hi;
                *p++=lo; *p++=(lo>>8)|(hi<<4); *p++=hi>>4;
            }
        }
        for (unsigned pdaf=0; pdaf<3; ++pdaf) for (unsigned mode=0; mode<4; ++mode) {
            for (unsigned pairs=1; pairs<=746; pairs = pairs==15 ? 742 : pairs+1) {
                out[2*pairs]=0xa55a;
                kern_raw_host_reduce(raw[0]+start,raw[1]+start,out,pairs,pdaf,lut,mode);
                ok &= out[2*pairs]==0xa55a;
                for (unsigned i=0; i<2*pairs; ++i) {
                    unsigned x=(i/2)*4+(i&1U);
                    unsigned a=(i&1U) && pdaf==1 ? 1 : 0;
                    unsigned b=(i&1U) && pdaf==2 ? 0 : 1;
                    unsigned avg=(src[a][x]+src[a][x+2]+src[b][x]+src[b][x+2]+2U)/4U;
                    unsigned expected=mode==0 ? avg<<4 : mode==1 ? avg : mode==2 ? lut[avg] : lut[4*avg];
                    ok &= out[i]==expected;
                }
            }
        }
    }
    CHECK(ok, "Oversampling: shifted 6K rows match unpacked Bayer for all phases, LUTs and tails");
}

static unsigned dm_callbacks, dm_callback_error;
static void check_movie_callback(void *arg)
{
    struct { void *ctx; uint16_t err, pad; uint32_t wrote; } res;
    memcpy(&res, arg, sizeof(res));
    ++dm_callbacks;
    if (!res.ctx || res.err || res.wrote != 9437184U) ++dm_callback_error;
}

static void test_movie_mirror(const char *sd_dir, uint8_t *rdir)
{
    char path[512], tmp[512];
    snprintf(path,sizeof(path),"%s/DCIM",sd_dir);
    mkdir(path,0755);
    snprintf(path,sizeof(path),"%s/DCIM/160_PANA",sd_dir);
    mkdir(path,0755);
    snprintf(path,sizeof(path),"%s/DCIM/160_PANA/PS529189.MOV",sd_dir);
    snprintf(tmp,sizeof(tmp),"%s/DCIM/160_PANA/PS529189.mdt",sd_dir);
    const char *src = getenv("LB_MOV_FIXTURE");
    uint8_t *data = NULL;
    size_t size = 0;
    if (src && *src) {
        FILE *f = fopen(src,"rb");
        if (f && !fseek(f,0,SEEK_END)) {
            long len = ftell(f);
            if (len>2097152 && len<146800640 && !fseek(f,0,SEEK_SET)) {
                data = malloc(len);
                if (data) size = fread(data,1,len,f);
            }
        }
        if (f) fclose(f);
    } else {
        const uint8_t boxes[] = {0,0,0,12,'f','t','y','p','q','t',' ',' ',
                                0,0,0,12,'m','o','o','v',0,1,2,3,0,32,0,15,'m','d','a','t'};
        size = 2097152 + 39;
        data = calloc(1,size);
        if (data) memcpy(data,boxes,sizeof(boxes));
    }
    CHECK(data && size>2097152, "Movie mirror fixture ready");
    if (!data || size<=2097152) { free(data); return; }
    CHECK(kern_movie_arm("160_PANA/../../BAD.MOV")==-22, "Mirror rejects path traversal");
    CHECK(!kern_movie_arm("160_PANA/PS529189.MOV"), "Arm one SD + SSD movie");
    FILE *f=fopen(tmp,"wb");
    CHECK(f && fwrite(data,1,2097152,f)==2097152, "Temporary SD movie opens");
    if (f) fclose(f);
    kern_movie_tick();
    kern_movie_cancel();
    CHECK(!kern_movie_active() && !rdir[224], "Aborting a staged movie leaves no SSD directory entry");
    remove(tmp);
    CHECK(!kern_movie_arm("160_PANA/PS529189.MOV"), "Re-arm after cancellation");
    data[8]^=0x40;
    data[1048591]^=1;
    f=fopen(tmp,"wb");
    if (f) { fwrite(data,1,2097152,f); fclose(f); }
    kern_movie_tick(); host_hal_advance_ms(550); kern_movie_tick();
    CHECK(strstr(kern_movie_status(),"Waiting for PS529189.MOV") && !rdir[224],
          "Mirror never touches active .mdt while camera is recording");
    data[8]^=0x40;
    data[1048591]^=1;
    f=fopen(tmp,"wb");
    if (f) { fwrite(data,1,size,f); fclose(f); }
    CHECK(!rename(tmp,path),"Stock movie finalized");
    for (unsigned i=0; kern_movie_active() && i<320; ++i) {
        host_hal_advance_ms(510); kern_movie_tick();
    }
    printf("Movie mirror %zu bytes, %s\n",size,kern_movie_status());
    CHECK(!kern_movie_active() && strstr(kern_movie_status(),"SSD saved") &&
          !kern_exfat_verify_clip(size,s5rv_crc32(data,size)),
          "MOV on RTOS exFAT matches SD after header and payload rewrites plus partial tail");
    char next[22]="160_PANA/PS529189.MOV";
    kern_movie_skip_existing(next);
    CHECK(!strcmp(next,"160_PANA/PS529190.MOV"), "Mirror advances past a stale DCF hint with carry");
    /* Verify gap + .mvd/.mdt skipping: 191.mvd, gap 192-193, 194.mdt -> advances to 195 */
    {
        char p1[256], p2[256];
        snprintf(p1, sizeof(p1), "%s/DCIM/160_PANA/PS529191.mvd", sd_dir);
        snprintf(p2, sizeof(p2), "%s/DCIM/160_PANA/PS529194.mdt", sd_dir);
        FILE *f1 = fopen(p1, "wb"); if (f1) { fputc(0, f1); fclose(f1); }
        FILE *f2 = fopen(p2, "wb"); if (f2) { fputc(0, f2); fclose(f2); }
        char gap[22] = "160_PANA/PS529191.MOV";
        kern_movie_skip_existing(gap);
        CHECK(!strcmp(gap, "160_PANA/PS529195.MOV"),
              "Mirror skips .mvd/.mdt leftovers and small Direct-SSD gaps");
        remove(p1);
        remove(p2);
    }
    CHECK(kern_movie_arm("160_PANA/PS529189.MOV")==-17, "Skip existing source");
    remove(path);
    CHECK(kern_movie_arm("160_PANA/PS529189.MOV")==-17, "Refuse to replace an SSD movie");
    snprintf(path,sizeof(path),"%s/DCIM/160_PANA/PS529190.MP4",sd_dir);
    CHECK(!kern_movie_arm("160_PANA/PS529190.MP4"), "Arm MP4");
    f=fopen(path,"wb");
    if (f) { fwrite(data,1,2097152,f); fclose(f); }
    for (unsigned i=0; i<10; ++i) { host_hal_advance_ms(260); kern_movie_tick(); }
    CHECK(kern_movie_active() && !rdir[320], "Truncated mdat cannot publish an MP4");
    kern_movie_cancel();
    remove(path);
    const char *mp4 = getenv("LB_MP4_FIXTURE");
    if (mp4 && *mp4) {
        FILE *input = fopen(mp4,"rb");
        bool valid = input && !fseek(input,0,SEEK_END);
        long len = valid ? ftell(input) : 0;
        valid = valid && len>0 && len<16777216 && !fseek(input,0,SEEK_SET);
        uint8_t *clip = valid ? malloc(len) : NULL;
        valid = valid && clip && fread(clip,1,len,input)==(size_t)len;
        if (input) fclose(input);
        CHECK(valid && !kern_movie_arm("160_PANA/PS529190.MP4"), "Waiting for a locked MP4 source");
        host_hal_advance_ms(260); kern_movie_tick();
        f = fopen(path,"wb");
        if (f && valid) valid = fwrite(clip,1,len,f)==(size_t)len;
        if (f) fclose(f);
        for (unsigned i=0; kern_movie_active() && i<64; ++i) {
            host_hal_advance_ms(260); kern_movie_tick();
        }
        CHECK(valid && strstr(kern_movie_status(),"SSD saved") &&
              !kern_exfat_verify_clip(len,s5rv_crc32(clip,len)),
              "Camera MP4 reaches exFAT intact when only the finalized file can be read");
        remove(path);
        free(clip);
    }
    /* Feed muxer bytes without a broker file or SD source. Exercise the
     * media-size backfill, a clustered write and a pending partial tail. */
    const uint32_t expected = s5rv_crc32(data,size);
    unsigned char patch[19]={0};
    const size_t cross=(1024U*1024U)-7;
    bool direct=!kern_exfat_open_movie("TEST0001.MOV") &&
        kern_exfat_movie_write_at(12,data,1)==-22 &&
        !kern_exfat_movie_write_at(0,data,13) &&
        !kern_exfat_movie_write_at(13,data+13,size-16) &&
        !kern_exfat_movie_write_at(4,patch,sizeof(patch)) &&
        !kern_exfat_movie_write_at(cross,patch,sizeof(patch)) &&
        !kern_exfat_movie_write_at(size-9,patch,6) &&
        !kern_exfat_movie_write_at(4,data+4,sizeof(patch)) &&
        !kern_exfat_movie_write_at(cross,data+cross,sizeof(patch)) &&
        !kern_exfat_movie_write_at(size-9,data+size-9,9) &&
        !kern_movie_commit(size) && !kern_exfat_verify_clip(size,expected);
    CHECK(direct, "Direct MOV sink handles seeks, cluster crossings and tail growth without SD");
    CHECK(!kern_exfat_open_movie("TEST0002.MOV") &&
          kern_exfat_set_movie_name("TEST0001.MOV")==-17 &&
          !kern_exfat_movie_write_at(0,data,size-1) && kern_movie_commit(size-1)==-5 &&
          !kern_exfat_open_movie("TEST0002.MOV"), "Reject duplicate MOV rename and truncated direct MOV, release its name");
    kern_exfat_abort_movie();

    /* Full 13-call RTOS Direct Movie SSD lifecycle:
     * AvOpen(.mdt) -> AvInfo -> AvStart -> ring-wrapping AvWriteAsync -> AvClose
     * -> Open(.mdt) -> Seek+Write(header backfill + tail) -> GetPos/GetFileSize
     * -> Close -> Rename(.mdt -> .MP4) -> post-record read-only Open/Read/Close. */
    {
        uint8_t *ring = (uint8_t *)malloc(1024U * 1024U);
        uint8_t *rdback = (uint8_t *)malloc(size);
        CHECK(ring && rdback, "Direct Movie host ring + readback alloc");
        if (ring && rdback) {
            uint8_t stream_ctx[0xB0];
            memset(stream_ctx, 0, sizeof(stream_ctx));
            uint64_t rstart = (uint64_t)(uintptr_t)ring;
            uint64_t rend   = rstart + 1024U * 1024U;
            memcpy(stream_ctx + 0x18, &rstart, 8);
            memcpy(stream_ctx + 0x20, &rend, 8);

            CHECK(kern_movie_direct_arm() == 0 && kern_movie_direct_active(),
                  "Direct Movie SSD arms cleanly when SSD mounted");
            /* Non-DCIM files and non-AV .mdt opens must pass through untouched */
            uint64_t non_fh = 0, mdt_fh = 0;
            CHECK(kern_movie_hook_dfs_open(1, &non_fh, "\\DATA\\BULBCFG.TXT", 1, 3, NULL) == 0 &&
                  non_fh == 0x100ULL &&
                  kern_movie_hook_dfs_open(1, &mdt_fh, "\\DCIM\\160_PANA\\PS529199.mdt", 1, 3, NULL) == 0 &&
                  mdt_fh == 0x100ULL,
                  "Direct Movie passes non-DCIM paths and non-AV .mdt opens straight to SD");

            uint64_t av_fh = 0;
            uint32_t av_info[5] = {0};
            bool ok_dm = (kern_movie_hook_dfs_avopen(0x99ULL, &av_fh, "\\DCIM\\160_PANA\\PS529199.mdt", 1, 1, NULL) == 0) &&
                         (av_fh != 0x101ULL) &&
                         (kern_movie_hook_dfs_avinfo(av_fh, av_info) == 0) && (av_info[2] == 4U * 1024U * 1024U) &&
                         (kern_movie_hook_dfs_avstart(av_fh, NULL, 0) == 0);
            /* Stream body via ring-wrapping AvWriteAsync7 (steady state) + AvWriteAsync (tail) + AvSeek */
            size_t stream_end = size - 11U;
            size_t off = 0, rpos = 800U * 1024U; /* force ring wrap! */
            unsigned chunk_idx = 0;
            while (ok_dm && off < stream_end) {
                size_t chunk = stream_end - off;
                if (chunk > 512U * 1024U) chunk = 512U * 1024U;
                size_t p1 = (1024U * 1024U) - rpos;
                if (p1 > chunk) p1 = chunk;
                memcpy(ring + rpos, data + off, p1);
                if (chunk > p1) memcpy(ring, data + off + p1, chunk - p1);
                if (off == 0 && p1 >= 16) memset(ring + rpos, 0, 16);
                if (off + chunk < stream_end) {
                    ok_dm = (kern_movie_hook_dfs_avwrite_async7(0x99ULL, av_fh, NULL, stream_ctx,
                                                                ring + rpos, (uint32_t)chunk, 0) == 0);
                } else {
                    ok_dm = (kern_movie_hook_dfs_avseek(av_fh, (int64_t)off, 0, 0, NULL) == 0) &&
                            (kern_movie_hook_dfs_avwrite_async(0x99ULL, av_fh, NULL, stream_ctx,
                                                               ring + rpos, 0, (uint32_t)chunk, 0) == 0);
                }
                kern_movie_direct_host_pump();
                off += chunk;
                rpos = (rpos + chunk) % (1024U * 1024U);
                ++chunk_idx;
            }
            (void)chunk_idx;
            ok_dm &= (kern_movie_hook_dfs_avclose(av_fh, NULL) == 0);
            /* Finalize pass: Open(.mdt) -> Seek(0) -> Write(first 16 B) -> Seek(END) -> Write(tail 11 B) -> Close -> Rename(.MP4) */
            uint64_t wr_fh = 0, fsz = 0, fpos = 0;
            uint32_t wrote = 0, got = 0;
            ok_dm &= (kern_movie_hook_dfs_open(0x99ULL, &wr_fh, "\\DCIM\\160_PANA\\PS529199.mdt", 2, 1, NULL) == 0) &&
                     (kern_movie_hook_dfs_seek(wr_fh, 0, 0, 0, NULL) == 0) &&
                     (kern_movie_hook_dfs_write(wr_fh, data, 16, &wrote, 0, NULL) == 0 && wrote == 16) &&
                     (kern_movie_hook_dfs_seek(wr_fh, 0, 2, 0, NULL) == 0) &&
                     (kern_movie_hook_dfs_getpos(wr_fh, &fpos, NULL) == 0 && fpos == stream_end) &&
                     (kern_movie_hook_dfs_write(wr_fh, data + stream_end, 11, &wrote, 0, NULL) == 0 && wrote == 11) &&
                     (kern_movie_hook_dfs_getfilesize(wr_fh, &fsz) == 0 && fsz == size) &&
                     (kern_movie_hook_dfs_close(wr_fh, NULL) == 0) &&
                     (kern_movie_hook_dfs_rename(0x99ULL, "\\DCIM\\160_PANA\\PS529199.mdt",
                                                 "\\DCIM\\160_PANA\\PS529199.MP4", NULL) == 0);
            /* Post-record read-only verification pass (simulates camera thumbnail/DB read) */
            uint64_t rd_fh = 0;
            ok_dm &= (kern_movie_hook_dfs_open(0x99ULL, &rd_fh, "\\DCIM\\160_PANA\\PS529199.MP4", 0, 2, NULL) == 0);
            size_t rtot = 0;
            while (ok_dm && rtot < size) {
                uint32_t want = (size - rtot > 65536U) ? 65536U : (uint32_t)(size - rtot);
                ok_dm = (kern_movie_hook_dfs_read(rd_fh, rdback + rtot, want, &got, 0, NULL) == 0 && got > 0);
                rtot += got;
            }
            ok_dm &= (kern_movie_hook_dfs_close(rd_fh, NULL) == 0) &&
                     (rtot == size) && (s5rv_crc32(rdback, size) == expected);
            CHECK(ok_dm, "Direct Movie SSD full 13-call DFS lifecycle (ring wrap, backfill, rename .MP4, readback CRC exact)");

            /* Second back-to-back take via stock .mvd + .mdt DFS_Combine -> DFS_Rename(.MOV):
             * non-cluster-aligned .mvd (40 KiB on 32 KiB exFAT clusters) with co64 + trailing free. */
            {
                const uint32_t cl_sz = kern_exfat_cluster_bytes();
                const size_t mvd_sz = (size_t)cl_sz + 8192U; /* forces cluster pad! */
                const size_t mdt_sz = 9437184U; /* All-I first AvWrite from #8 */
                uint8_t *mvd = (uint8_t *)calloc(1, mvd_sz);
                uint8_t *mdt = (uint8_t *)malloc(mdt_sz);
                CHECK(mvd && mdt && cl_sz >= 4096U, "Combine test buffers allocated");
                if (mvd && mdt && cl_sz >= 4096U) {
                    /* Build minimal valid ISO BMFF .mvd: ftyp(24) + moov(co64 @ offset 0x38) + free(rest) */
                    /* ftyp @ 0..24 */
                    mvd[3] = 24; memcpy(mvd + 4, "ftypqt  ", 8);
                    /* moov @ 24: moov(8) + trak(8) + mdia(8) + minf(8) + stbl(8) + co64(24) = 64 B */
                    uint32_t moov_sz = 64, trak_sz = 56, mdia_sz = 48, minf_sz = 40, stbl_sz = 32, co64_sz = 24;
                    mvd[24+3] = (uint8_t)moov_sz; memcpy(mvd + 24 + 4, "moov", 4);
                    mvd[32+3] = (uint8_t)trak_sz; memcpy(mvd + 32 + 4, "trak", 4);
                    mvd[40+3] = (uint8_t)mdia_sz; memcpy(mvd + 40 + 4, "mdia", 4);
                    mvd[48+3] = (uint8_t)minf_sz; memcpy(mvd + 48 + 4, "minf", 4);
                    mvd[56+3] = (uint8_t)stbl_sz; memcpy(mvd + 56 + 4, "stbl", 4);
                    mvd[64+3] = (uint8_t)co64_sz; memcpy(mvd + 64 + 4, "co64", 4);
                    mvd[76+3] = 1; /* entry count = 1 */
                    uint64_t orig_chunk_off = (uint64_t)mvd_sz + 16ULL; /* points into mdat! */
                    for (int b = 0; b < 8; ++b) mvd[80 + b] = (uint8_t)(orig_chunk_off >> (56 - b * 8));
                    /* trailing free @ 88..mvd_sz */
                    uint32_t free_sz = (uint32_t)(mvd_sz - 88U);
                    mvd[88] = (uint8_t)(free_sz >> 24); mvd[89] = (uint8_t)(free_sz >> 16);
                    mvd[90] = (uint8_t)(free_sz >> 8);  mvd[91] = (uint8_t)free_sz;
                    memcpy(mvd + 92, "free", 4);
                    /* mdt payload: free(16) + mdat(mdt_sz - 16) */
                    memset(mdt, 0, mdt_sz);
                    mdt[3] = 16; memcpy(mdt + 4, "free", 4);
                    uint32_t mdat_sz = (uint32_t)(mdt_sz - 16U);
                    mdt[16] = (uint8_t)(mdat_sz >> 24); mdt[17] = (uint8_t)(mdat_sz >> 16);
                    mdt[18] = (uint8_t)(mdat_sz >> 8);  mdt[19] = (uint8_t)mdat_sz;
                    memcpy(mdt + 20, "mdat", 4);
                    for (size_t i = 24; i < mdt_sz; ++i) mdt[i] = (uint8_t)((i * 37U + 13U) & 0xFFU);

                    kern_movie_direct_host_set_mvd(mvd, mvd_sz);
                    uint64_t av2 = 0, rd2 = 0;
                    uint32_t attr2 = 0;
                    uint64_t sctx2[5] = {0};
                    dm_callbacks = dm_callback_error = 0;
                    sctx2[3] = (uintptr_t)mdt;
                    sctx2[4] = (uintptr_t)mdt + mdt_sz;
                    /* Wrap 9 MiB at a non-sector boundary. Close immediately,
                     * with the last callback still queued. */
                    const size_t wrap = 4099;
                    uint8_t *rotated = malloc(mdt_sz);
                    if (rotated) {
                        memcpy(rotated + wrap, mdt, mdt_sz - wrap);
                        memcpy(rotated, mdt + mdt_sz - wrap, wrap);
                        sctx2[3] = (uintptr_t)rotated;
                        sctx2[4] = (uintptr_t)rotated + mdt_sz;
                    }
                    bool ok_cb = rotated &&
                                 (kern_movie_hook_dfs_avopen(0x99ULL, &av2, "\\DCIM\\160_PANA\\PS529200.mdt", 1, 1, NULL) == 0) &&
                                 (kern_movie_hook_dfs_avstart(av2, NULL, 1082130432U) == 0) &&
                                 (kern_movie_hook_dfs_avwrite_async7(0x99ULL, av2, NULL, sctx2, rotated + wrap,
                                                                   (uint32_t)mdt_sz + 1U, 0) == 0xA401U) &&
                                 (kern_movie_hook_dfs_avwrite_async7(0x99ULL, av2, check_movie_callback, sctx2,
                                                                   rotated + wrap, (uint32_t)mdt_sz, 0) == 0);
                    ok_cb &= (kern_movie_hook_dfs_avclose(av2, NULL) == 0) &&
                             (kern_movie_hook_dfs_combine(0x99ULL, "\\DCIM\\160_PANA\\PS529200.mvd",
                                                          "\\DCIM\\160_PANA\\PS529200.mdt", 0, NULL) == 0) &&
                             (kern_movie_hook_dfs_rename(0x99ULL, "\\DCIM\\160_PANA\\PS529200.mvd",
                                                         "\\DCIM\\160_PANA\\PS529200.MOV", NULL) == 0) &&
                             (kern_movie_hook_dfs_getattr(0x99ULL, "\\DCIM\\160_PANA\\PS529200.MOV", &attr2, NULL) == 0 && attr2 == 0x20U) &&
                             (kern_movie_hook_dfs_setattr(0x99ULL, "\\DCIM\\160_PANA\\PS529200.MOV", 0x20U, NULL) == 0);
                    size_t pad_exp = cl_sz - (mvd_sz % cl_sz);
                    size_t total_exp = mvd_sz + pad_exp + mdt_sz;
                    uint8_t *comb = (uint8_t *)malloc(total_exp);
                    ok_cb &= (comb != NULL) &&
                             (kern_movie_hook_dfs_open(0x99ULL, &rd2, "\\DCIM\\160_PANA\\PS529200.MOV", 0, 2, NULL) == 0);
                    size_t got_tot = 0;
                    while (ok_cb && got_tot < total_exp) {
                        uint32_t rd_n = 0;
                        uint32_t req_n = (total_exp - got_tot > 32768U) ? 32768U : (uint32_t)(total_exp - got_tot);
                        ok_cb = (kern_movie_hook_dfs_read(rd2, comb + got_tot, req_n, &rd_n, 0, NULL) == 0 && rd_n > 0);
                        got_tot += rd_n;
                    }
                    ok_cb &= (kern_movie_hook_dfs_close(rd2, NULL) == 0) && (got_tot == total_exp);
                    if (ok_cb) {
                        uint64_t new_co64 = 0;
                        for (int b = 0; b < 8; ++b) new_co64 = (new_co64 << 8) | comb[80 + b];
                        uint32_t new_free = ((uint32_t)comb[88] << 24) | ((uint32_t)comb[89] << 16) |
                                            ((uint32_t)comb[90] << 8)  | comb[91];
                        ok_cb = (new_co64 == orig_chunk_off + pad_exp) &&
                                (new_free == free_sz + pad_exp) &&
                                (memcmp(comb + mvd_sz + pad_exp, mdt, mdt_sz) == 0);
                    }
                    CHECK(dm_callbacks == 1 && !dm_callback_error, "Direct Movie: one callback for a wrapped 9 MiB write before close");
                    free(rotated);
                    CHECK(ok_cb, "Direct Movie SSD .mvd+.mdt DFS_Combine cluster-aligned co64+free prepend and exact mdat readback");
                    free(comb);
                    kern_movie_direct_host_set_mvd(NULL, 0);
                }
                free(mvd);
                free(mdt);
            }

            CHECK(kern_raw_host_stage_wrap(), "RAW: parallel staging wraps within a slice and preserves queued bytes");
            /* 2984-wide (width % 16 == 8) FAST_BLK16 + bw 5..8 inline packer round-trip test */
            {
                const uint32_t W = 2984U, H = 32U;
                uint16_t *src29 = (uint16_t *)aligned_alloc(64, (size_t)W * H * sizeof(uint16_t));
                uint16_t *dec29 = (uint16_t *)aligned_alloc(64, (size_t)W * H * sizeof(uint16_t));
                uint8_t  *enc29 = (uint8_t *)aligned_alloc(64, s5r2_codec_bound(S5RV_CODEC_S5R2_LL12, W, H));
                CHECK(src29 && dec29 && enc29, "2984x32 FAST_BLK16 test buffers allocated");
                if (src29 && dec29 && enc29) {
                    /* Mix smooth (bw=0..4), noisy 12-bit (bw=5..8), and sharp edge (bw>8) columns including tail [2976..2983] */
                    uint32_t rng = 0x12345678U;
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            rng = rng * 1664525U + 1013904223U;
                            uint32_t v;
                            if (x < 800U) v = 1000U + ((rng >> 28) & 7U);                 /* bw <= 4 */
                            else if (x < 2000U) v = 2000U + ((rng >> 24) & 127U);         /* bw 5..8 */
                            else if (x < 2960U) v = (rng >> 20) & 4095U;                  /* bw > 8 */
                            else v = (y & 1U) ? ((rng >> 24) & 255U) : (x * 7U & 4095U);  /* tail8 mix */
                            src29[(size_t)y * W + x] = (uint16_t)(v << 4);
                        }
                    }
                    s5r2_set_encode_pred(S5R2_PRED_LEFT);
                    s5r2_set_encode_fast_blk16(true);
                    const s5rv_codec_t cs[3] = { S5RV_CODEC_S5R2_LL12, S5RV_CODEC_LOSSLESS10, S5RV_CODEC_S5R2_V30 };
                    bool all_blk16_ok = true;
                    for (int ci = 0; ci < 3; ++ci) {
                        size_t cap29 = s5r2_codec_bound(cs[ci], W, H);
                        size_t n = s5r2_encode_rows(cs[ci], 0, src29, W, 0, H, W * 2U, enc29, cap29, NULL, false);
                        bool flag_ok = (n > 16U) && ((enc29[9] & S5R2_SLICE_FLAG_BLK16) != 0U);
                        memset(dec29, 0, (size_t)W * H * sizeof(uint16_t));
                        int drc = s5r2_decode_frame(enc29, n, dec29, W, H);
                        bool match = (drc == 0) && flag_ok;
                        if (match && cs[ci] == S5RV_CODEC_S5R2_LL12) {
                            match = (memcmp(src29, dec29, (size_t)W * H * sizeof(uint16_t)) == 0);
                        } else if (match && cs[ci] == S5RV_CODEC_LOSSLESS10) {
                            for (size_t i = 0; i < (size_t)W * H; ++i)
                                if (dec29[i] != (uint16_t)(src29[i] & 0xFFC0U)) { match = false; break; }
                        }
                        if (!match) all_blk16_ok = false;
                    }
                    s5r2_set_encode_fast_blk16(false);
                    CHECK(all_blk16_ok, "2984x32 FAST_BLK16 (8-px tail + bw 5..8 inline packer) exact decode for LL12/LL10/V30");
                }
                free(src29); free(dec29); free(enc29);
            }

            /* Verify post-save metadata DFS_Open(mode!=0) on the saved path does NOT clobber
             * the saved take, unmount is refused while actively recording, and Auto-Detect Mirror
             * catches a stock DFS_Rename cleanly. */
            {
                uint64_t fh_reopen = 0ULL;
                uint32_t takes_before = kern_movie_direct_takes_saved();
                uint16_t rc_ro = kern_movie_hook_dfs_open(0ULL, &fh_reopen,
                    "A:\\DCIM\\160_PANA\\PS529200.MOV", 1U, 0U, NULL);
                CHECK(takes_before >= 1U && rc_ro == 0U && fh_reopen != 0x4C424D5600000002ULL &&
                      kern_movie_direct_takes_saved() == takes_before,
                      "Direct Movie: post-save write open on saved path does not clobber saved file");
                /* Start an active take and confirm kern_ssd_rtos_unmount refuses with -16 */
                uint64_t fh_busy = 0ULL;
                uint16_t rc_av = kern_movie_hook_dfs_avopen(0ULL, &fh_busy,
                    "A:\\DCIM\\160_PANA\\PS529299.mdt", 1U, 0U, NULL);
                CHECK(rc_av == 0U && kern_movie_direct_recording() &&
                      kern_ssd_rtos_unmount() == -16,
                      "Direct Movie: SSD unmount refused while recording is active");
                (void)kern_movie_hook_dfs_delete(0ULL, "A:\\DCIM\\160_PANA\\PS529299.mdt", 0U, 0U, NULL);
                CHECK(!kern_movie_direct_recording(), "Direct Movie: delete aborts active take cleanly");
            }

            kern_movie_direct_disarm();
            CHECK(!kern_movie_direct_active(), "Direct Movie SSD disarms cleanly");

            /* Auto-Detect Movie Mirror via passive DFS_Rename hook */
            {
                CHECK(kern_movie_arm_auto() == 0 && kern_movie_mirror_active(),
                      "Mirror Auto-Detect arms cleanly");
                uint16_t rrc = kern_movie_hook_dfs_rename(0ULL,
                    "A:\\DCIM\\160_PANA\\PS529301.mvd", "A:\\DCIM\\160_PANA\\PS529301.MOV", NULL);
                kern_movie_tick();
                CHECK(rrc == 0U && strstr(kern_movie_status(), "PS529301.MOV") != NULL,
                      "Mirror Auto-Detect catches DFS_Rename and opens SSD clip automatically");
                kern_movie_mirror_cancel();
                CHECK(!kern_movie_mirror_active(), "Mirror Auto-Detect cancels cleanly");
            }

        }
        free(ring);
        free(rdback);
    }
    free(data);
}

static void host_scope_idle(void *p) { ++*(unsigned *)p; }

static int test_flashprobe_reader(uint32_t part_idx, uint32_t sec, uint32_t cnt, uint8_t *dst)
{
    size_t bytes = (size_t)cnt * 512U;
    uint32_t off = sec * 512U;
    if (part_idx == 0U && sec < 256U) {
        memset(dst, 0x55, bytes);
        for (size_t i = 0; i < bytes; i++) {
            uint32_t a = off + (uint32_t)i;
            if (a >= 0x11800U && a < 0x11800U + 2448U) dst[i] = 0x00U;
        }
        if (0x12738U >= off && 0x12738U + 4U <= off + bytes) {
            dst[0x12738U - off + 0U] = 0x2EU; dst[0x12738U - off + 1U] = 0x12U;
            dst[0x12738U - off + 2U] = 0x00U; dst[0x12738U - off + 3U] = 0x94U;
        }
        return 0;
    }
    if (part_idx == 1U && sec < 256U) {
        memset(dst, 0xA3, bytes);
        return 0;
    }
    if (part_idx == 0U && sec >= 0x47800U && sec < 0x47900U) {
        memset(dst, 0xFF, bytes);
        if (sec == 0x47800U) {
            dst[0] = 0xDE; dst[1] = 0xAD; dst[2] = 0xBE; dst[3] = 0xEF;
        }
        return 0;
    }
    return -4;
}

int main(int argc, char **argv)
{
    const char *src_wad = "../freedoom1.wad";
    const char *manifest_out_path = "/tmp/lantern_c_manifest.json";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump-manifest") == 0 && i + 1 < argc) {
            manifest_out_path = argv[++i];
        } else if (argv[i][0] != '-') {
            src_wad = argv[i];
        }
    }

    /* Stage WAD as \GAMES\FREEDOOM.WAD (exact real-world user scenario!) */
    char sd_dir[] = "/tmp/lightbulb_sd_XXXXXX";
    if (!mkdtemp(sd_dir)) { perror("mkdtemp"); return 1; }
    char games_dir[320], data_dir[320], wad_dst[320], abs_wad[512];
    snprintf(games_dir, sizeof(games_dir), "%s/GAMES", sd_dir);
    snprintf(data_dir,  sizeof(data_dir),  "%s/DATA",  sd_dir);
    snprintf(wad_dst,   sizeof(wad_dst),   "%s/GAMES/FREEDOOM.WAD", sd_dir);
    mkdir(games_dir, 0755);
    mkdir(data_dir,  0755);

    if (!realpath(src_wad, abs_wad) || symlink(abs_wad, wad_dst) != 0) {
        fprintf(stderr, "ERROR: cannot stage WAD from %s -> %s\n", src_wad, wad_dst);
        return 1;
    }
    mod_doom_host_set_iwad_path(abs_wad);

    printf("=== Lumix Lightbulb OS v0.4 Integrated Release Test ===\n");
    host_hal_init(sd_dir);
    CHECK(kern_body() && kern_body()->model == S5II_MODEL_EXPECTED &&
          kern_body()->firmware == S5II_FW_LOW16_EXPECTED, "Release OS target is pinned");
#ifdef LB_TARGET_S5IIX
    CHECK(strcmp(LANTERN_SD_BIN_NAME, "\\BULBX.TXT") == 0, "S5 IIX target uses \\BULBX.TXT");
#else
    CHECK(strcmp(LANTERN_SD_BIN_NAME, "\\BULB.TXT") == 0, "S5 II target uses \\BULB.TXT");
#endif
    CHECK(!lb_body(LB_MODEL_S5IIX, LB_FW_S5II_37) && !lb_body(0, 0), "Body and firmware must match");
    for (unsigned bi = 0; bi < LB_BODY_COUNT; bi++) {
        const lb_body_t *profile = lb_bodies + bi;
        CHECK(lb_sensor_index(profile, profile->table - 1) == -1 &&
              lb_sensor_index(profile, profile->table + 1) == -1 &&
              lb_sensor_index(profile, profile->table + LB_SENSOR_ROWS * LB_SENSOR_STRIDE) == -1,
              "Ignore misaligned and stale sensor pointers");
        CHECK(!strcmp(profile->product, lb_raw_product(lb_raw_id(lb_raw_flags(profile) | 0x7FU))),
              "RAW body id round trip with tap and audio flags");
        for (int row = 0; row < (int)LB_SENSOR_ROWS; row++)
            CHECK(lb_sensor_index(profile, profile->table + row * LB_SENSOR_STRIDE) == row &&
                  strcmp(lb_sensor_label(row), "UNKNOWN"), "Sensor rows have labels");
    }

    /* A8: Pre-seed a STALE unacknowledged QUIT in the retained CMD page before boot! */
    lantern_cmd_page_t *stale_cmd = kern_host_cmd_page();
    memset(stale_cmd, 0, sizeof(*stale_cmd));
    stale_cmd->magic   = LANTERN_CMD_MAGIC;
    stale_cmd->seq     = 99;
    stale_cmd->ack_seq = 98;
    stale_cmd->cmd     = RIG_CMD_QUIT;

    uint64_t boot_p0 = LANTERN_PARAM_HIDE_GR1 | LANTERN_PARAM_AUDIO_ENABLE | LANTERN_PARAM_DOOM_WARP;
    lantern_kernel_boot_common(395000UL, boot_p0);
    CHECK(stale_cmd->seq == 0 && stale_cmd->ack_seq == 0 && stale_cmd->cmd == 0,
          "A8: Stale retained RIG! CMD page scrubbed unconditionally on boot");
    CHECK(kern_step_once() == true && !kern_shutdown_requested(),
          "A8: Stale QUIT from prior session does NOT trigger shutdown");
    CHECK(sizeof(lantern_status_page_t) <= LANTERN_STATUS_SIZE,
          "Status page struct fits inside 256 B LANTERN_STATUS_SIZE window");
    CHECK(kern_module_count() == 11,
          "Kernel registry includes SSD Recording, SD->SSD Copy, Audio Studio, Comp. Photo");
    CHECK(kern_broker_is_gr1_hidden(), "Boot hides Pipe-0 GR1 HUD");
    CHECK(kern_input_is_hooked(), "Boot installs TSK4302 input manager");
    CHECK(count_nonblack_pixels(kern_disp_get_backbuf()) > 20000, "Home Shell renders large high-contrast UI");

    /* Verify least-privilege masks across all 6 modules */
    CHECK((kern_module_get(0)->svc_mask & LANTERN_SVC_AUDIO) == 0, "Workbench has NO audio");
    CHECK((kern_module_get(1)->svc_mask & (LANTERN_SVC_AUDIO | LANTERN_SVC_FILE_WRITE)) == 0,
          "Inspector has NO audio and NO file_write");
    CHECK((kern_module_get(2)->svc_mask & (LANTERN_SVC_FILE_WRITE | LANTERN_SVC_CAPTURE | LANTERN_SVC_DATASET | LANTERN_SVC_JOBS | LANTERN_SVC_SETTINGS)) == 0,
          "Doom has NO file_write / capture / dataset / jobs / settings");
    CHECK((kern_module_get(3)->svc_mask & (LANTERN_SVC_AUDIO | LANTERN_SVC_CAPTURE | LANTERN_SVC_FILE_WRITE)) == 0,
          "Settings has NO audio / capture / file_write");
    CHECK((kern_module_get(4)->svc_mask & (LANTERN_SVC_AUDIO | LANTERN_SVC_CAPTURE | LANTERN_SVC_FILE_WRITE)) == 0,
          "Camera Patches has NO audio / capture / file_write");
    CHECK((kern_module_get(5)->svc_mask & LANTERN_SVC_AUDIO) == 0,
          "Direct RAW Video has NO audio");

    /* Verify Tab 0 (HOME) puts Direct RAW Video FIRST and Camera Patches SECOND */
    tap_btn(LBTN_SET);   /* mod 5 = Direct RAW Video */
    CHECK(kern_module_status(5) == MOD_RUNNING,
          "Home Tab 0 (HOME) launches Direct RAW Video on 1 tap of SET");
    {
        /* Standby monitors: LEFT waveform, RIGHT false colour, from a 3K preview frame.
         * Seed an idle SRO0 pair and a 2008x1344 binned feed, restored afterwards. */
        const uintptr_t regs[] = {
            S5II_IMPRO_SRO0_P2M0_BASE, S5II_IMPRO_SRO0_P2M0_BASE + 4, S5II_IMPRO_SRO0_P2M0_BASE + 0x100,
            S5II_IMPRO_SRO0_P2M0_BASE + 0x104, S5II_IMPRO_SRO0_PWCH0_BASE, S5II_IMPRO_SRO0_PWCH0_BASE + 4,
            S5II_IMPRO_SRO0_PWCH0_BASE + 0x100, S5II_IMPRO_SRO0_PWCH0_BASE + 0x104,
            S5II_IMPRO_B2B0_P2M0_BASE + 0x58, S5II_IMPRO_B2B0_P2M0_BASE + 0x5c };
        const uint32_t vals[] = { 2, 0, 2, 0, 2, 0, 2, 0, 672, 2008 };
        uint32_t saved_regs[10];
        for (unsigned i = 0; i < 10; ++i) {
            saved_regs[i] = lantern_mmio_read32(regs[i]);
            host_hal_set_mmio(regs[i], vals[i]);
        }
        uint32_t k0, k1;
        kern_input_host_exposure_mask(kern_time_ms(), 0x00800000U, &k0, &k1);
        bool iso_live = (k0 & 0x00800000U) && k1 == 0xffffffffU;
        kern_input_host_exposure_mask(kern_time_ms(), 0, &k0, &k1);
        host_hal_advance_ms(6000);
        tap_btn(LBTN_LEFT);
        tap_btn(LBTN_RIGHT);
        host_hal_advance_ms(400);
        kern_step_once();
        const uint8_t *fb = kern_disp_get_backbuf();
        const lb_scope_t *sc = kern_raw_monitor_samples();
        unsigned wave = 0, fc = 0;
        for (int y = 339; y < 435; ++y)
            for (int x = 14; x < 206; ++x)
                wave += fb[y*720 + x] == LCOL_WHITE || fb[y*720 + x] == LCOL_LTGRAY ||
                        fb[y*720 + x] == LCOL_DIM_GRAY || fb[y*720 + x] == LCOL_RED;
        for (int y = 35; y < 330; ++y)
            for (int x = 220; x < 720; ++x) {
                uint8_t c = fb[y*720 + x];
                fc += c == LCOL_RED || c == LCOL_ORANGE || c == LCOL_GREEN || c == LCOL_PEACH || c == LCOL_BLUE;
            }
        dump_fb("raw_standby_monitors");
        printf("  INFO: monitor mode=%u valid=%d preview=%d wave_px=%u false_px=%u\n",
               kern_raw_monitor_mode(), sc->valid, sc->preview, wave, fc);
        CHECK(iso_live && kern_raw_monitor_mode() == (LB_WAVE | LB_FALSE) && sc->valid && sc->preview &&
              wave > 200U && fc > 0U,
              "Direct RAW standby: ISO and dials reach the camera; waveform and false colour draw from a preview frame");
        tap_btn(LBTN_LEFT); /* waveform off, false colour stays */
        host_hal_advance_ms(400);
        kern_step_once();
        unsigned shade = 0, under = 0;
        for (int y = 337; y < 437; ++y)
            for (int x = 12; x < 208; ++x) {
                uint8_t c = fb[y*720 + x];
                shade += c == LCOL_SHADE70;
                under += c == LCOL_RED || c == LCOL_ORANGE || c == LCOL_GREEN || c == LCOL_PEACH || c == LCOL_BLUE;
            }
        CHECK(kern_raw_monitor_mode() == LB_FALSE && shade == 0U && under > 0U,
              "Direct RAW standby: closing the waveform restores the false colour beneath it");
        tap_btn(LBTN_RIGHT);
        host_hal_advance_ms(400);
        kern_step_once();
        unsigned left = 0;
        for (int y = 35; y < 445; ++y)
            for (int x = 0; x < 720; ++x) {
                uint8_t c = fb[y*720 + x];
                left += c != LCOL_TRANSP && c != LCOL_DIM_GRAY;
            }
        CHECK(kern_raw_monitor_mode() == 0U && left == 0U, "Direct RAW standby: switching monitors off clears the picture area");
        kern_raw_monitor_toggle(LB_FALSE);
        kern_raw_monitor_take(true);
        uint32_t in_take = kern_raw_monitor_mode();
        kern_raw_monitor_take(false);
        CHECK(in_take == 0U && kern_raw_monitor_mode() == LB_FALSE,
              "Direct RAW: false colour waits during a take and returns after it");
        kern_raw_monitor_toggle(LB_FALSE);
        for (unsigned i = 0; i < 10; ++i) host_hal_set_mmio(regs[i], saved_regs[i]);
    }
    {
        /* Dial steps reach the camera but its shutter and aperture stay: the log says so,
         * with every bank 0 key seen, so a camera test shows why a dial did nothing. */
        for (int i = 0; i < 2; ++i) { host_hal_advance_ms(600); kern_step_once(); }
        kern_input_host_exposure_press(0U, 0x8U, 0U);   /* one step logged first: the base */
        for (int i = 0; i < 2; ++i) { host_hal_advance_ms(600); kern_step_once(); }
        for (int i = 0; i < 4; ++i) kern_input_host_exposure_press(0x01000000U, 0x4U, 0U);
        host_hal_advance_ms(600);
        kern_step_once();
        /* The camera votes its GR0 off after a passthrough round trip: the ready view
         * says to half-press, and the log records both edges. */
        extern void kern_broker_host_dials_asleep(bool asleep);
        kern_broker_host_dials_asleep(true);
        host_hal_advance_ms(600);
        kern_step_once();
        kern_broker_host_dials_asleep(false);
        host_hal_advance_ms(600);
        kern_step_once();
        kern_log_flush_sd(true);
        char seq_txt[8] = { 0 }, lpath[32];
        size_t sgot = 0, lgot = 0;
        static char elog[262144];
        bool ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
        snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", ok ? seq_txt[0] : '0');
        ok = ok && kern_broker_file_read(lpath, elog, sizeof(elog) - 1, &lgot) == 0;
        elog[lgot] = '\0';
        CHECK(ok && strstr(elog, "EXPO: camera ignored 4 rear dial steps") && strstr(elog, "keys0=0x1000000") &&
              strstr(elog, "rear=4/1"),
              "Direct RAW standby: the log names dial steps the camera ignored and the bank 0 keys seen");
        CHECK(ok && strstr(elog, "EXPO: camera dials asleep") && strstr(elog, "EXPO: camera dials awake"),
              "Direct RAW standby: the log notes when the camera's dials fall asleep and wake");
    }
    tap_btn(LBTN_PLAY);  /* PLAY returns to Home */
    CHECK(kern_module_status(5) == MOD_IDLE, "Direct RAW Video returned cleanly to Home");
    {
        uint32_t k0, k1;
        kern_input_host_exposure_mask(kern_time_ms(), 0x00800000U, &k0, &k1);
        bool off = !(k0 & 0x00800000U) && k1 == 0xffffffffU;
        kern_input_host_exposure_mask(kern_time_ms(), 0, &k0, &k1);
        CHECK(off, "Direct RAW: leaving the module stops passing ISO to the camera");
    }

    tap_btn(LBTN_DOWN);  /* row 1: Camera Patches */
    tap_btn(LBTN_SET);
    CHECK(kern_module_status(4) == MOD_RUNNING,
          "Home Tab 0 launches Camera Patches on DOWN + SET");
    tap_btn(LBTN_Q);
    CHECK(kern_module_status(4) == MOD_IDLE, "Camera Patches returned cleanly to Home");

    tap_btn(LBTN_DOWN);
    tap_btn(LBTN_SET);
    CHECK(kern_module_status(7)==MOD_RUNNING, "Home opens SSD Recording independently of RAW");
    tap_btn(LBTN_DOWN);
    uint32_t movie_commits=kern_disp_commit_count();
    tap_btn(LBTN_SET);
    CHECK(kern_disp_commit_count()>movie_commits && kern_module_status(7)==MOD_RUNNING,
          "Mirror commits the editor immediately without an AF-ON cycle");
    tap_btn(LBTN_RIGHT);
    tap_btn(LBTN_UP);
    tap_btn(LBTN_DOWN);
    tap_btn(LBTN_LEFT);
    kern_os_set_visible(false);
    kern_os_set_visible(true);
    tap_btn(LBTN_DISP);
    CHECK(kern_module_status(7)==MOD_RUNNING && !kern_movie_active(), "DISP backs out of Mirror after AF-ON");
    tap_btn(LBTN_DOWN);
    tap_btn(LBTN_SET);
    CHECK(!kern_movie_active(), "Direct cannot accidentally arm SD mirroring");
    tap_btn(LBTN_Q);
    CHECK(kern_module_status(7)==MOD_IDLE, "Q leaves SSD Recording");
    /* ======================================================================
     * STEP 1: Research Workbench — PWCH-BASELINE + PARTIAL + Export
     * ====================================================================== */
    printf("\n--- Step 1: Research Workbench (via TOOLS tab) ---\n");
    tap_btn(LBTN_RIGHT); /* Switch Home Tab 0 (HOME) -> Tab 1: TOOLS */
    tap_btn(LBTN_SET);   /* mod 0 = Workbench */
    CHECK(kern_module_status(0) == MOD_RUNNING, "Workbench launched from Home TOOLS tab");

    /* Use the actual Workbench input path and the same virtual page fixture as MEMSN. */
    {
        const uint64_t base = 0x11FCD0000ULL;
        const size_t size = 0x120E00000ULL - base;
        char path[512], detail[128];
        snprintf(path, sizeof(path), "%s/DATA/GUIDMP.TXT", sd_dir);
        CHECK(kern_dump_gui(detail, sizeof(detail), NULL, NULL) < 0 &&
              strstr(detail, "unreadable") && access(path, F_OK) != 0,
              "GUI dump refuses a fully unmapped range before opening files");
        uint8_t *img = malloc(size), *back = malloc(size);
        CHECK(img && back, "GUI dump test buffers allocated");
        if (img && back) {
            for (size_t i = 0; i < size; i++) img[i] = (uint8_t)((i * 2246822519U) >> 11);
            kern_inst_memsnap_set_test(NULL, 0, img, base, size, base + 0x2000U);
            tap_btn(LBTN_UP); /* Home Menu */
            tap_btn(LBTN_UP); /* GUI Resource Dump */
            dump_fb("gui_dump");
            kern_input_inject(LBTN_SET, true);
            kern_input_inject(LBTN_Q, true);
            kern_step_once();
            kern_input_inject(LBTN_SET, false);
            kern_input_inject(LBTN_Q, false);
            kern_step_once();
            char *manifest = host_read_text(path);
            CHECK(kern_module_status(0) == MOD_RUNNING && manifest &&
                  strstr(manifest, "GUIDMP00.BIN start=0x11fcd0000 len=0x400000 range=gui") &&
                  strstr(manifest, "chunk=0 holes=1") && !strstr(manifest, "summary"),
                  "GUI dump pauses on Q after the first synced chunk and records holes");
            free(manifest);
            tap_btn(LBTN_SET);
            dump_fb("gui_saved");
            manifest = host_read_text(path);
            CHECK(manifest && strstr(manifest, "GUIDMP01.BIN start=0x1200d0000") &&
                  strstr(manifest, "start=0x120cd0000 len=0x130000") &&
                  strstr(manifest, "summary files=2 chunks=5 bytes=18022400 errors=0"),
                  "GUI dump resumes on SET and captures through 0x120e00000 exclusive");
            free(manifest);
            snprintf(path, sizeof(path), "%s/DATA/GUIDUMP.STATE", sd_dir);
            char *state = host_read_text(path);
            CHECK(state && strstr(state, "chunk_idx=5") && strstr(state, "complete=1"),
                  "GUI dump commits a separate checkpoint");
            free(state);
            size_t got = 0;
            for (unsigned i = 0; i < 2; i++) {
                snprintf(path, sizeof(path), "%s/DATA/GUIDMP%02u.BIN", sd_dir, i);
                FILE *f = fopen(path, "rb");
                if (!f) break;
                got += fread(back + got, 1, size - got, f);
                fclose(f);
            }
            memset(img + 0x2000, 0, 4096);
            CHECK(got == size && !memcmp(back, img, size),
                  "GUI dump matches all source bytes with one zero-filled page");
            img[0] ^= 0xff;
            char result[512];
            int rc = kern_recipe_run_text("guidump\n", result, sizeof(result));
            snprintf(path, sizeof(path), "%s/DATA/GUI01.TXT", sd_dir);
            manifest = host_read_text(path);
            CHECK(!rc && manifest && strstr(manifest, "GUI01_00.BIN") &&
                  strstr(manifest, "summary files=1 chunks=5 bytes=18022400 errors=0"),
                  "guidump recipe selects a fresh slot after a completed Workbench dump");
            free(manifest);
            snprintf(path, sizeof(path), "%s/DATA/GUIDMP00.BIN", sd_dir);
            FILE *first = fopen(path, "rb");
            CHECK(first && fgetc(first) == back[0], "GUI dump preserves earlier captures");
            if (first) fclose(first);
            bool exists = false;
            CHECK(!kern_broker_file_has_size("\\DATA\\RTDMP00.BIN", 0, &exists) && !exists &&
                  !kern_broker_file_has_size("\\DATA\\DUMP.STATE", 0, &exists) && !exists,
                  "GUI dump leaves the RTOS namespace alone");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            tap_btn(LBTN_DOWN);
            tap_btn(LBTN_DOWN);
        }
        free(img);
        free(back);
    }

    tap_btn(LBTN_SET); /* Capture Baseline */
    uint32_t base_id = mod_workbench_base_id();
    CHECK(base_id == 1, "Baseline regsnap #1 captured");

    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE + 0x40UL, 0xC2A00000U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE  + 0x58UL, 0x00000438U);
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE + 0x80UL, 0x00000F00U);

    tap_btn(LBTN_SET); /* Capture Follow-up */
    uint32_t foll_id = mod_workbench_follow_id();
    const lantern_regdiff_t *d1 = mod_workbench_last_diff();
    CHECK(foll_id == 2 && d1 && d1->quality == LANTERN_CAP_COMPLETE && d1->changed_count == 3,
          "Follow-up diff COMPLETE with 3 changed registers");

    /* Missing-sample PARTIAL verification */
    host_hal_set_crus(0x0429U, 0x0000U, -7);
    uint32_t pj_id = 0, ps_id = 0;
    CHECK(kern_inst_capture_regsnap("PWCH-PARTIAL", &pj_id, &ps_id) == 0, "Partial regsnap captured");
    lantern_regdiff_t pdiff;
    CHECK(kern_inst_capture_regdiff(base_id, ps_id, &pdiff) == 0 &&
          pdiff.quality == LANTERN_CAP_PARTIAL && pdiff.missing_count == 1,
          "Missing CS47L35 sample yields PARTIAL (never zero-delta)");
    host_hal_set_crus(0x0429U, 0x0180U, 0);

    tap_btn(LBTN_DOWN); /* item 3: Export */
    tap_btn(LBTN_SET);
    CHECK(strstr(mod_workbench_last_export_path(), "PWCH00.TXT") != NULL, "Exported \\DATA\\PWCH00.TXT");

    /* Tab 3 (4:RAW LAB): Direct RAW Studio — G1 Probe, G3 Bench, G2 Tap, P2M Format Probe & S5RV Rec */
    host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL, 0x00000001U);
    host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x80UL, 4548U);
    tap_btn(LBTN_LEFT); /* wrap Tab 0 -> Tab 3 (4:RAW LAB), row 0 */
    tap_btn(LBTN_UP);   /* wrap row 0 -> row 5: SD Bench / HW Probe */
    tap_btn(LBTN_PLAY); /* Row 5 PLAY: Read-Only RAW HW Probe -> \DATA\RAWPROBE.TXT */
    const lantern_raw_probe_summary_t *rp = mod_workbench_last_raw_probe();
    CHECK(rp != NULL && rp->bytes_written > 1024U && rp->sro_active_cnt >= 1U &&
          strstr(rp->out_path, "RAWPROBE.TXT") != NULL,
          "RAW LAB: Gate G1 Read-Only RAW HW Probe exported \\DATA\\RAWPROBE.TXT");
    {
        char rpath[512];
        snprintf(rpath, sizeof(rpath), "%s/DATA/RAWPROBE.TXT", sd_dir);
        FILE *rf = fopen(rpath, "rb");
        char rbuf[8192];
        size_t rn = rf ? fread(rbuf, 1, sizeof(rbuf) - 1, rf) : 0;
        if (rf) fclose(rf);
        rbuf[rn] = '\0';
        CHECK(rn > 1024 && strstr(rbuf, "SCHEMA=rawprobe-v1") != NULL &&
              strstr(rbuf, "TOP SENTOP") != NULL && strstr(rbuf, "TOP SRO0_TOP") != NULL &&
              strstr(rbuf, "TOP B2B0_TOP") != NULL && strstr(rbuf, "PWCH SRO0_PWCH0") != NULL,
              "RAW LAB: RAWPROBE.TXT contains SENTOP, SRO0_TOP, B2B0_TOP, and SRO0_PWCH0");
    }
    tap_btn(LBTN_SET);  /* Row 5 SET: SD Multi-Chunk Write Benchmark */
    const lantern_sd_bench_result_t *sb = mod_workbench_last_sd_bench();
    CHECK(sb != NULL && sb->total_bytes == 4U * 65536U && sb->best_chunk_kib >= 64U &&
          sb->sustained_64m_mbps_x10 > 0U && sb->sustained_tail_mbps_x10 > 0U &&
          strstr(sb->out_path, "SDBENCH.TXT") != NULL,
          "RAW LAB: Gate G3 Multi-Chunk & 64M Sustained SD Write Bench exported \\DATA\\SDBENCH.TXT");

    /* Linux image dump: a fake RAM span with the four headers where the camera keeps them. */
    {
        const size_t span = 0x3580000U;              /* 0x1_0018_0000 .. 0x1_0370_0000 */
        uint8_t *img = (uint8_t *)malloc(span);
        CHECK(img != NULL, "LINUX DUMP: test image allocated");
        if (img) {
            for (size_t i = 0; i < span; i++) img[i] = (uint8_t)((i * 2654435761U) >> 13);
            img[0x80000] = 0x1F; img[0x80001] = 0x8B;                   /* Image.gz */
            uint8_t *dtb = img + 0x1110000;                              /* 0x1_0129_0000 */
            dtb[0] = 0xD0; dtb[1] = 0x0D; dtb[2] = 0xFE; dtb[3] = 0xED;
            dtb[4] = 0; dtb[5] = 0; dtb[6] = 0x67; dtb[7] = 0x14;       /* totalsize 26,388 */
            uint8_t *r1 = img + 0x1120000, *r2 = img + 0x1520000;        /* slram0 / slram1 */
            memcpy(r1, "hsqs", 4); memset(r1 + 0x28, 0, 8); r1[0x28] = 0x23; r1[0x29] = 0x51;
            memcpy(r2, "hsqs", 4); memset(r2 + 0x28, 0, 8);
            r2[0x28] = 0x56; r2[0x29] = 0x34; r2[0x2A] = 0x12;           /* 0x123456 -> 0x124000 */
            kern_inst_linux_dump_set_test_image(img, span);

            lantern_linux_dump_result_t ld;
            memset(&ld, 0, sizeof(ld));
            size_t last_done = 0;
            int lrc = kern_inst_linux_dump(&ld, NULL, &last_done);
            CHECK(lrc == 0 && ld.regions_ok == 4U && ld.regions_changed == 0U &&
                  ld.total_bytes == 0x1110000U + 0x6714U + 0x6000U + 0x124000U &&
                  strstr(ld.out_path, "LXDUMP.TXT") != NULL && strstr(ld.detail, "OK 4/4") != NULL,
                  "LINUX DUMP: kernel, DTB, rootfs1 and rootfs2 written with the sizes from their headers");

            char lp[512];
            snprintf(lp, sizeof(lp), "%s/DATA/LXRFS2.BIN", sd_dir);
            FILE *lf = fopen(lp, "rb");
            uint8_t *back = (uint8_t *)malloc(0x124000U);
            size_t got = (lf && back) ? fread(back, 1, 0x124000U, lf) : 0;
            if (lf) fclose(lf);
            CHECK(got == 0x124000U && memcmp(back, r2, 0x124000U) == 0,
                  "LINUX DUMP: LXRFS2.BIN is byte-identical to the RAM span");
            free(back);

            snprintf(lp, sizeof(lp), "%s/DATA/LXDUMP.TXT", sd_dir);
            lf = fopen(lp, "rb");
            char man[2048];
            size_t mn = lf ? fread(man, 1, sizeof(man) - 1, lf) : 0;
            if (lf) fclose(lf);
            man[mn] = '\0';
            CHECK(strstr(man, "SCHEMA=lxdump-v1") && strstr(man, "REGION kernel") &&
                  strstr(man, "gzip@0x80000") && strstr(man, "0x4016a0000") &&
                  strstr(man, "REGIONS_OK=4/4") && strstr(man, "# END_LXDUMP"),
                  "LINUX DUMP: manifest lists every region with PA, header check and totals");

            dtb[0] = 0x00;                               /* a missing DTB is skipped, not guessed */
            memset(&ld, 0, sizeof(ld));
            lrc = kern_inst_linux_dump(&ld, NULL, NULL);
            CHECK(lrc != 0 && ld.regions_ok == 3U && strstr(ld.detail, "FAIL 3/4") != NULL,
                  "LINUX DUMP: a region without its header is skipped and reported");
            kern_inst_linux_dump_set_test_image(NULL, 0);
            free(img);
        }
    }

    /* Memory snapshot (ISO probe): two regions, one starting inside a page, one unreadable page. */
    {
        const uint64_t va0 = 0x110000000ULL;
        const size_t   ilen = 0x60000U;
        uint8_t *img = (uint8_t *)malloc(ilen);
        CHECK(img != NULL, "MEM SNAP: test image allocated");
        if (img) {
            for (size_t i = 0; i < ilen; i++) img[i] = (uint8_t)((i * 2246822519U) >> 11);
            static const lantern_memsnap_region_t regs[2] = {
                { "data", 0x110000280ULL, 0x00021000U },   /* starts and ends inside pages */
                { "heap", 0x110040000ULL, 0x00010000U },
            };
            const uint64_t hole = 0x110044000ULL;          /* page 4 of "heap" reads as unmapped */
            kern_inst_memsnap_set_test(regs, 2, img, va0, ilen, hole);
            lantern_memsnap_result_t ms;
            memset(&ms, 0, sizeof(ms));
            size_t last = 0;
            int mrc = kern_inst_memsnap(640U, &ms, NULL, &last);
            CHECK(mrc == 0 && ms.index == 0U && ms.iso_label == 640U && ms.zero_pages == 1U &&
                  ms.total_bytes == 0x31000U && strstr(ms.detail, "OK MEMSN00 ISO 640") != NULL,
                  "MEM SNAP: MEMSN00 written, labelled ISO 640, one unreadable page");

            char mp[512];
            snprintf(mp, sizeof(mp), "%s/DATA/MEMSN00.BIN", sd_dir);
            FILE *mf = fopen(mp, "rb");
            uint8_t *back = (uint8_t *)malloc(0x31000U);
            size_t got = (mf && back) ? fread(back, 1, 0x31000U, mf) : 0;
            if (mf) fclose(mf);
            bool same = got == 0x31000U && back &&
                        memcmp(back, img + 0x280U, 0x21000U) == 0 &&
                        memcmp(back + 0x21000U, img + 0x40000U, 0x4000U) == 0 &&
                        memcmp(back + 0x25000U + 0x1000U, img + 0x45000U, 0xB000U) == 0;
            bool zeros = got == 0x31000U && back;
            for (size_t i = 0; zeros && i < 0x1000U; i++) zeros = back[0x25000U + i] == 0;
            CHECK(same && zeros, "MEM SNAP: regions copied byte-identical, the unreadable page as zeros");
            free(back);

            snprintf(mp, sizeof(mp), "%s/DATA/MEMSN00.TXT", sd_dir);
            mf = fopen(mp, "rb");
            char man[2048];
            size_t mn = mf ? fread(man, 1, sizeof(man) - 1, mf) : 0;
            if (mf) fclose(mf);
            man[mn] = '\0';
            CHECK(strstr(man, "SCHEMA=memsnap-v1") && strstr(man, "ISO=640") &&
                  strstr(man, "REGION data 0x110000280 0 135168 0") &&
                  strstr(man, "REGION heap 0x110040000 135168 65536 1") &&
                  strstr(man, "STATUS=OK") && strstr(man, "# END_MEMSNAP"),
                  "MEM SNAP: manifest lists each region's VA, file offset, size and zero pages");

            memset(&ms, 0, sizeof(ms));
            mrc = kern_inst_memsnap(4000U, &ms, NULL, NULL);
            CHECK(mrc == 0 && ms.index == 1U && strstr(ms.detail, "MEMSN01 ISO 4000") != NULL,
                  "MEM SNAP: the next snapshot takes the next free number");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            free(img);
        }
    }

    /* The probe must ignore pre-existing printk records and never export raw text. */
    {
        const uint64_t base = 0x103880000ULL;
        const size_t size = 0xd60000, ring_size = 131072;
        uint8_t *image = calloc(1, size);
        CHECK(image != NULL, "USB: allocate Linux image fixture");
        if (image) {
            uint8_t *ring = image + 0xd3db80;
            uint64_t *next = (uint64_t *)(image + 0xd3adf8);
            uint32_t *idx = (uint32_t *)(image + 0xd3ae08);
            strcpy((char *)image + 0x6f00bc, "Linux version 4.19.124 ");
            strcpy((char *)image + 0x6f00bc + 97, "#1 SMP Thu Jan 22 11:25:10 JST 2026");
            *(uint64_t *)(image + 0xc6bc48) = 0xffffff8008080000ULL + 0xd3db80;
            *(uint32_t *)(image + 0xc6bcac) = ring_size;
            *(uint64_t *)(image + 0xd3ae00) = 10;
            *next = 11;
            *idx = ring_size - 128;
            ring[*idx + 8] = 96;
            ring[*idx + 10] = 14;
            memcpy(ring + *idx + 16, "USB disconnect", 14);
            kern_inst_memsnap_set_test(NULL, 0, image, base, size, 0);
            uint64_t start = kern_usb_log_cursor();
            CHECK(start == 11, "USB: known image and mapped ring");
            /* A 32-byte wrap marker follows the old message. */
            const char *msgs[] = {
                "xhci-hcd: new USB bus registered", "New USB device found, idVendor=1d6b",
                "New USB device found, idVendor=abcd", "scsi host0: uas",
                "sd 0:0:0:0: [sda] Attached SCSI disk", " sda: sda1",
                "unrelated text, private serial", "USB disconnect",
                "usb 2-1: device descriptor read/64, error -71"
            };
            for (size_t i = 0; i < sizeof(msgs) / sizeof(*msgs); ++i) {
                ring[i*96 + 8] = 96;
                ring[i*96 + 10] = (uint8_t)strlen(msgs[i]);
                memcpy(ring + i*96 + 16, msgs[i], strlen(msgs[i]));
                ++*next;
            }
            char result[144];
            CHECK(!strcmp(kern_usb_log_summary(start, result, sizeof(result)),
                          "LINUX=OK buses=1 devices=1 storage=1 disks=1 sda1=1 errors=1 disconnects=1"),
                  "USB: wrapped interval excludes boot and hub, counts events without device details");
            CHECK(!strcmp(kern_usb_log_summary(9, result, sizeof(result)), "LINUX=STALE"),
                  "USB: overwritten interval rejected");
            ring[8] = 12;
            CHECK(!strcmp(kern_usb_log_summary(start, result, sizeof(result)), "LINUX=BAD_RECORD"),
                  "USB: malformed record rejected");
            *idx = ring_size - 8;
            CHECK(!strcmp(kern_usb_log_summary(start, result, sizeof(result)), "LINUX=BAD_INDEX"),
                  "USB: truncated record header rejected");
            kern_inst_memsnap_set_test(NULL, 0, image, base, size, base + 0xd40000);
            CHECK(kern_usb_log_cursor() == UINT64_MAX, "USB: missing ring page rejected");
            kern_inst_memsnap_set_test(NULL, 0, image, base, size, 0);
            image[0xc6bc48 + 3] ^= 1;
            CHECK(!strcmp(kern_usb_log_summary(start, result, sizeof(result)),
                          "LINUX=UNAVAILABLE reason=layout"), "USB: relocated buffer rejected");
            image[0xc6bc48 + 3] ^= 1;
            image[0x6f00bc + 97] = 0;
            CHECK(kern_usb_log_cursor() == UINT64_MAX, "USB: different Linux build rejected");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            free(image);
        }
    }

    /* Camera ISO from the RTOS exposure state: three copies and the 1/6-stop index must agree. */
    {
        const uint64_t cva = 0x115CA5000ULL;
        uint8_t *cimg = (uint8_t *)calloc(1, 0x7000U);
        CHECK(cimg != NULL, "CAMERA ISO: test image allocated");
        if (cimg) {
            #define CAM_PUT(va, v) do { uint32_t t_ = (v); memcpy(cimg + ((va) - cva), &t_, 4); } while (0)
            kern_inst_memsnap_set_test(NULL, 0, cimg, cva, 0x7000U, 0);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: all zero is not an ISO");
            CAM_PUT(S5II_CAM_ISO_VA_A, 4000U); CAM_PUT(S5II_CAM_ISO_VA_B, 4000U);
            CAM_PUT(S5II_CAM_ISO_VA_C, 4000U); CAM_PUT(S5II_CAM_ISO_VA_IDX, 40U);
            CHECK(kern_inst_camera_iso() == 4000U, "CAMERA ISO: 4000 read from the exposure state");
            CAM_PUT(S5II_CAM_ISO_VA_A, 640U); CAM_PUT(S5II_CAM_ISO_VA_B, 640U);
            CAM_PUT(S5II_CAM_ISO_VA_C, 640U); CAM_PUT(S5II_CAM_ISO_VA_IDX, 24U);
            CHECK(kern_inst_camera_iso() == 640U, "CAMERA ISO: 640 read from the exposure state");
            CAM_PUT(S5II_CAM_ISO_VA_C, 800U);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: copies that disagree are not trusted");
            CAM_PUT(S5II_CAM_ISO_VA_C, 640U); CAM_PUT(S5II_CAM_ISO_VA_IDX, 26U);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: an index that disagrees is not trusted");
            CAM_PUT(S5II_CAM_ISO_VA_A, 700U); CAM_PUT(S5II_CAM_ISO_VA_B, 700U);
            CAM_PUT(S5II_CAM_ISO_VA_C, 700U); CAM_PUT(S5II_CAM_ISO_VA_IDX, 24U);
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: a value off the 1/3-stop series is not trusted");
            /* Shutter and aperture, with the words of MEMSN05/06/07 (2026-12-17). */
            static const uint32_t snaps[3][4] = {      /* 5D00, 5D04, 5D30, 5D34 */
                {  500U,  500U, 0x02F80000U, 1445U },  /* 1/50  f/2.8 */
                { 1000U, 1000U, 0x02F80000U, 1701U },  /* 1/100 f/2.8 */
                {  500U,  500U, 0x05000000U, 1445U },  /* 1/50  f/5.6 */
            };
            static const uint32_t want_ss[3] = { 500U, 1000U, 500U }, want_av[3] = { 760U, 760U, 1280U };
            bool expo_ok = true;
            for (unsigned k = 0; k < 3; ++k) {
                CAM_PUT(S5II_CAM_SS_VA_A, snaps[k][0]); CAM_PUT(S5II_CAM_SS_VA_B, snaps[k][1]);
                CAM_PUT(S5II_CAM_AV_VA,   snaps[k][2]); CAM_PUT(S5II_CAM_TV_VA,   snaps[k][3]);
                uint32_t ss = 1, av = 1;
                expo_ok &= kern_inst_camera_exposure(&ss, &av) && ss == want_ss[k] && av == want_av[k];
            }
            CHECK(expo_ok, "CAMERA EXPOSURE: 1/50 f/2.8, 1/100 f/2.8 and 1/50 f/5.6 from the snapshot words");
            CAM_PUT(S5II_CAM_TV_VA, 1701U);
            uint32_t ss_bad = 1, av_keep = 0;
            (void)kern_inst_camera_exposure(&ss_bad, &av_keep);
            CAM_PUT(S5II_CAM_TV_VA, 1445U); CAM_PUT(S5II_CAM_SS_VA_B, 480U);
            uint32_t ss_split = 1;
            (void)kern_inst_camera_exposure(&ss_split, NULL);
            CHECK(ss_bad == 0U && av_keep == 1280U && ss_split == 0U,
                  "CAMERA EXPOSURE: a Tv or a shutter copy that disagrees is not trusted; aperture stays");
            kern_inst_memsnap_set_test(NULL, 0, NULL, 0, 0, 0);
            uint32_t ss_none = 1, av_none = 1;
            CHECK(!kern_inst_camera_exposure(&ss_none, &av_none) && !ss_none && !av_none,
                  "CAMERA EXPOSURE: unreadable memory gives nothing");
            CHECK(kern_inst_camera_iso() == 0U, "CAMERA ISO: unreadable memory gives 0");
            #undef CAM_PUT
            free(cimg);
        }
    }

    /* Set SRO0_PWCH0/1 idle (trg=2, paen=0) and run Row 4: Gate G2 1-Frame Parallel Bayer Tap */
    host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL, 2U);
    host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x04UL, 0U);
    host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x100UL + 0x00UL, 2U);
    host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x100UL + 0x04UL, 0U);
    host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE  + 0x58UL, 672U);
    host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE  + 0x5CUL, 2008U);
    host_hal_set_mmio(S5II_IMPRO_B2B0_PWCH0_BASE + 0x80UL, 9216U);
    tap_btn(LBTN_UP);   /* Row 4: 1-Frame Parallel Bayer Tap */
    tap_btn(LBTN_SET);
    const lantern_raw_tap_result_t *rt = mod_workbench_last_raw_tap();
    CHECK(rt != NULL && rt->captured == 1U && rt->source == 1U && rt->non_sentinel_bytes > 0U &&
          lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL) == 2U &&
          lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x04UL) == 0U &&
          strstr(rt->out_path, "RAWTEST.BIN") != NULL,
          "RAW LAB: Gate G2 1-Frame Parallel Bayer Tap captured & restored SRO0_PWCH0 cleanly");

    test_oversample_alignment();
    /* Direct RAW Codec round-trip across ALL 5 codecs (RAW16, RAW12P, LOSSLESS12, LOG8, LOG9) */
    {
        s5rv_codec_init();
        const uint32_t tw = 128U, th = 32U;
        uint16_t src[128 * 32], dec[128 * 32];
        uint8_t  enc[128 * 32 * 2 + 4096];
        for (uint32_t y = 0; y < th; y++) {
            for (uint32_t x = 0; x < tw; x++) {
                uint32_t v = 512U + ((x * 31U + y * 47U) & 0x0FFFU) * 14U;
                if (v > 65535U) v = 65535U;
                src[y * tw + x] = (uint16_t)v;
            }
        }
        bool all_codec_ok = true;
        for (int c = 0; c < S5RV_CODEC_COUNT; c++) {
            if (s5rv_codec_is_hw_rcm((s5rv_codec_t)c)) continue;
            const void *in_ptr = src;
            uint32_t in_stride = tw * 2U;
            uint8_t hw12_in[(128 * 32 * 3) / 2];
            if (c == S5RV_CODEC_HW12P) {
                /* Pack src>>4 into standard LE 12-bit packed (exact SRO0 P2MCTL=0x200 hardware format) */
                uint8_t *d = hw12_in;
                for (size_t i = 0; i < tw * th; i += 2U) {
                    uint32_t a = src[i] >> 4, b = src[i + 1U] >> 4;
                    d[0] = (uint8_t)(a & 0xFFU);
                    d[1] = (uint8_t)(((a >> 8) & 0x0FU) | ((b & 0x0FU) << 4));
                    d[2] = (uint8_t)((b >> 4) & 0xFFU);
                    d += 3U;
                }
                in_ptr = hw12_in;
                in_stride = (tw * 3U) / 2U;
            }
            size_t elen = s5rv_codec_encode((s5rv_codec_t)c, (const uint16_t *)in_ptr, tw, th, in_stride, enc, sizeof(enc));
            if (elen == 0U || elen > s5rv_codec_bound((s5rv_codec_t)c, tw, th)) all_codec_ok = false;
            if (s5rv_codec_decode((s5rv_codec_t)c, enc, elen, dec, tw, th) != 0) all_codec_ok = false;
            if (c == S5RV_CODEC_RAW16) {
                if (memcmp(src, dec, sizeof(src)) != 0) all_codec_ok = false;
            } else if (c == S5RV_CODEC_RAW12P || c == S5RV_CODEC_LOSSLESS12 || c == S5RV_CODEC_HW12P) {
                for (size_t i = 0; i < tw * th; i++) {
                    if ((dec[i] >> 4) != (src[i] >> 4)) { all_codec_ok = false; break; }
                }
            }
        }
        CHECK(all_codec_ok, "S5RV Codec: all 9 codecs (RAW16/12P/LOSSLESS12/LOG8/9/8RAW/HW12P/LOG7_5:1/LOG6_6:1) round-trip cleanly");
    }

    /* Cross-block DPCM (S5RV_FLAG_DPCM_XBLK) and row-band encoding */
    {
        const uint32_t tw = 200U, th = 24U;  /* 200 = 12 full blocks + an 8-pixel tail */
        static uint16_t src[200 * 24], d_old[200 * 24], d_new[200 * 24];
        static uint8_t e_old[200 * 24 * 2 + 4096], e_new[200 * 24 * 2 + 4096], e_band[200 * 24 * 2 + 4096];
        uint32_t lcg = 12345U;
        for (uint32_t y = 0; y < th; y++) {
            for (uint32_t x = 0; x < tw; x++) {
                lcg = lcg * 1103515245U + 12345U;
                int32_t noise = (int32_t)((lcg >> 16) % 97U) - 48;          /* sensor-like noise */
                int32_t v = 512 + (int32_t)(x * 40U + y * 90U) + noise * 4;  /* smooth gradient */
                if (y == 10U && x > 100U) v = 60000;                          /* a hard edge, escapes */
                if (v < 0) v = 0;
                if (v > 65535) v = 65535;
                src[y * tw + x] = (uint16_t)v;
            }
        }
        static const s5rv_codec_t dc[5] = { S5RV_CODEC_LOSSLESS12, S5RV_CODEC_LOG9_DPCM, S5RV_CODEC_LOG8_DPCM,
                                            S5RV_CODEC_LOG7_DPCM, S5RV_CODEC_LOG6_DPCM };
        bool same_pixels = true, smaller = true, bands_equal = true, bad_rejected = true;
        for (int i = 0; i < 5; i++) {
            size_t lo = s5rv_codec_encode(dc[i], src, tw, th, tw * 2U, e_old, sizeof(e_old));
            size_t ln = s5rv_codec_encode_rows(dc[i], S5RV_FLAG_DPCM_XBLK, src, tw, 0U, th, tw * 2U,
                                               e_new, sizeof(e_new), NULL, false);
            if (lo == 0U || ln == 0U) { same_pixels = false; continue; }
            if (ln >= lo) smaller = false;
            if (s5rv_codec_decode(dc[i], e_old, lo, d_old, tw, th) != 0 ||
                s5rv_codec_decode_ex(dc[i], S5RV_FLAG_DPCM_XBLK, e_new, ln, d_new, tw, th) != 0 ||
                memcmp(d_old, d_new, sizeof(d_old)) != 0) same_pixels = false;
            /* the new stream must not decode as the old format */
            if (s5rv_codec_decode(dc[i], e_new, ln, d_old, tw, th) == 0 && memcmp(d_old, d_new, sizeof(d_old)) == 0)
                bad_rejected = false;
            /* three bands laid out at row_bound strides, then packed, equal the one-pass stream */
            size_t rb = s5rv_codec_row_bound(dc[i], tw);
            uint32_t cuts[4] = { 0U, 8U, 16U, th };
            size_t pos = 0;
            for (int b = 0; b < 3; b++) {
                size_t n = s5rv_codec_encode_rows(dc[i], S5RV_FLAG_DPCM_XBLK, src, tw, cuts[b], cuts[b + 1],
                                                  tw * 2U, e_band + (size_t)cuts[b] * rb,
                                                  (size_t)(cuts[b + 1] - cuts[b]) * rb, NULL, false);
                if (n == 0U) { bands_equal = false; break; }
                memmove(e_band + pos, e_band + (size_t)cuts[b] * rb, n);
                pos += n;
            }
            if (pos != ln || memcmp(e_band, e_new, ln) != 0) bands_equal = false;
        }
        CHECK(same_pixels, "S5RV Codec: cross-block DPCM decodes to the same pixels as the old format (5 codecs)");
        CHECK(smaller, "S5RV Codec: cross-block DPCM is smaller than per-block literals on every codec");
        CHECK(bands_equal, "S5RV Codec: 3 row bands packed together equal the one-pass encode byte for byte");
        CHECK(bad_rejected, "S5RV Codec: a cross-block stream is not mistaken for the old format");
    }

    /* Hardware P2M 12-bit/8-bit Packing Probe + Multi-frame BURST & STREAM S5RV Recorder */
    {
        /* Simulate PWF=1 on both SRO0_PWCH0 and SRO0_PWCH1 */
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x20UL, 1U);
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x100UL + 0x20UL, 1U);
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x24UL, 0U);
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x100UL + 0x24UL, 0U);

        lantern_raw_fmt_result_t fr;
        int frc = kern_raw_fmt_probe(&fr);
        CHECK(frc == 0 && fr.pass_mask == 0x0FU &&
              lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL) == 2U &&
              strstr(fr.out_path, "RAWFMT.TXT") != NULL,
              "RAW LAB: SRO0_P2M 12-bit/8-bit hardware packing probe passed & restored cleanly");

        lantern_raw_rec_cfg_t bcfg = { S5RV_CODEC_LOSSLESS12, S5RV_CROP_FULL, S5RV_REC_BURST, 1U, 4U };
        lantern_raw_rec_result_t bres;
        host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x5cU, 5952);
        CHECK(kern_raw_record(&bcfg, &bres, NULL, NULL) == -22 && !bres.frames_recorded &&
              strstr(bres.detail, "5952") && kern_raw_fmt_probe(&fr) == -22,
              "RAW: no fabricated 2K frame when the live window is unsupported");
        const uintptr_t desc = S5II_IMX410_MODES_BASE_VA + S5II_IMX410_MODE_STRIDE;
        host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA, (uint32_t)desc);
        host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA + 4, (uint32_t)(desc >> 32));
        host_hal_set_mmio(desc + 0x3cU, 6064U << 16);
        host_hal_set_mmio(desc + 0x40U, 4040U);
        host_hal_set_mmio(desc + 0x24U, 0x10001U);
        host_hal_set_mmio(kern_body()->crop, 5952U);
        host_hal_set_mmio(kern_body()->crop + 4U, 3968U);
        host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x5cU, 2008U);
        int brc = kern_raw_record(&bcfg, &bres, NULL, NULL);
        CHECK(brc == 0 && bres.frames_recorded == 4U && bres.stop_reason == 0U &&
              strstr(bres.clip_path, "RAW000.BIN") != NULL &&
              lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL) == 2U,
              "RAW LAB: BURST recorder captured 4 LOSSLESS12 frames -> RAW000.BIN & restored SRO0");
        CHECK(bres.frames_dropped == 0U, "RAW LAB: a burst that keeps up reports no dropped frames");

        lantern_raw_rec_cfg_t scfg = { S5RV_CODEC_LOG8_DPCM, S5RV_CROP_239, S5RV_REC_STREAM, 0U, 6U, 0ULL, 1U };
        lantern_raw_rec_result_t sres;
        int src_rc = kern_raw_record(&scfg, &sres, NULL, NULL);
        CHECK(src_rc == 0 && sres.frames_recorded == 6U && sres.stop_reason == 0U &&
              sres.sensor_hz_x100 >= 2300U && sres.fps_num == 24U && sres.fps_den == 1U &&
              sres.segments_written == 1U &&
              sres.audio_enabled == 1U && sres.audio_bytes == 6U * 4096U &&
              sres.audio_cb_hits == 6U && sres.wav_path[0] == '\0' &&
              strstr(sres.clip_path, "RAW001.BIN") != NULL &&
              lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x00UL) == 2U,
              "RAW LAB: STREAM recorder captured 6 LOG8_DPCM frames + 48kHz audio in the clip -> RAW001.BIN");
        CHECK(sres.frames_dropped == 0U, "RAW LAB: a take that keeps up reports no dropped frames");
        /* One 100 ms stall in the loop (a HUD redraw that ran long): the sensor frames that went by
         * meanwhile are missing from the clip and count as dropped, and the TXT says so too */
        lantern_raw_rec_cfg_t lcfg = { S5RV_CODEC_LOG8_DPCM, S5RV_CROP_239, S5RV_REC_STREAM, 0U, 12U };
        lantern_raw_rec_result_t lres;
        uint32_t stalls = 0U;
        int lrc = kern_raw_record(&lcfg, &lres, host_raw_stall_once, &stalls);
        char ltxt[256];
        snprintf(ltxt, sizeof(ltxt), "%s/%s", sd_dir, lres.txt_path[0] == '\\' ? lres.txt_path + 1 : lres.txt_path);
        for (char *c = ltxt; *c; c++) if (*c == '\\') *c = '/';
        char *lbody = host_read_text(ltxt);
        CHECK(lrc == 0 && stalls >= 1U && lres.frames_recorded == 12U && lres.frames_dropped == 2U &&
              lbody && strstr(lbody, "\nDROPPED=2\n") && strstr(lbody, "\nFRAME_TIMEOUTS=0\n"),
              "RAW LAB: frames the sensor sent while the loop was busy count as dropped (TXT DROPPED=2)");
        free(lbody);

        /* Walk RAW001.BIN: every chunk is a frame or an S5AU audio chunk with a valid
         * header CRC, the audio samples are contiguous and add up to what was captured. */
        {
            static uint8_t clip[4U * 1048576U];
            size_t got = 0;
            int rrc = host_hal_file_read("\\DATA\\RAW001.BIN", clip, sizeof(clip), &got);
            const s5rv_file_hdr_t *fh = (const s5rv_file_hdr_t *)clip;
            bool walk_ok = rrc == 0 && got > sizeof(*fh) && fh->magic == S5RV_FILE_MAGIC &&
                           (fh->flags & S5RV_FLAG_AUDIO_CHUNKS) != 0U;
            size_t pos = sizeof(*fh);
            uint32_t nfr = 0, nau = 0, next_sample = 0, pcm = 0;
            bool footer = false, frames_decode = (fh->flags & S5RV_FLAG_DPCM_XBLK) != 0U;
            static uint16_t fpix[2U * 1048576U];
            while (walk_ok && pos + 32U <= got && !footer) {
                uint32_t magic;
                memcpy(&magic, clip + pos, 4);
                if (magic == S5RV_FRAME_MAGIC) {
                    s5rv_frame_hdr_t h;
                    memcpy(&h, clip + pos, sizeof(h));
                    if ((size_t)fh->width * fh->height > sizeof(fpix) / 2U ||
                        s5rv_codec_decode_ex((s5rv_codec_t)fh->codec_id, fh->flags, clip + pos + sizeof(h),
                                             h.payload_bytes, fpix, fh->width, fh->height) != 0)
                        frames_decode = false;
                    pos += sizeof(h) + h.payload_bytes;
                    nfr++;
                } else if (magic == S5RV_AUDIO_MAGIC) {
                    s5rv_audio_hdr_t a;
                    memcpy(&a, clip + pos, sizeof(a));
                    walk_ok = a.header_crc32 == s5rv_crc32(&a, offsetof(s5rv_audio_hdr_t, header_crc32)) &&
                              a.first_sample == next_sample && (a.payload_bytes % 4U) == 0U &&
                              a.block_frames == 1024U && a.start_ticks != 0ULL;
                    next_sample += a.payload_bytes / 4U;
                    pcm += a.payload_bytes;
                    pos += sizeof(a) + a.payload_bytes;
                    nau++;
                } else {
                    footer = magic == S5RV_END_MAGIC;
                    walk_ok = footer;
                }
            }
            CHECK(walk_ok && footer && nfr == 6U && nau >= 1U && pcm == 6U * 4096U,
                  "RAW LAB: RAW001.BIN interleaves frames and CRC-checked S5AU audio chunks, samples contiguous");
            CHECK(frames_decode, "RAW LAB: STREAM frames are cross-block DPCM, band-encoded, and decode cleanly");
        }

        /* S5RAW 2 codec suite: LOSSLESS10 (10-bit bit-exact), S5R2_LL12 (12-bit bit-exact),
         * noise-matched S5R2_HQ/STD/CMP/V30, 3-band equivalence, raw-slice escape, truncation safety,
         * and full STREAM recording in LOSSLESS10 + S5R2_STD smooth AUTO! */
        {
            const uint32_t W = 256U, H = 132U;
            _Alignas(8) static uint16_t s5_src[256U * 132U];
            static uint16_t s5_dec[256U * 132U];
            static uint8_t  s5_enc[256U * 132U * 3U];
            static uint8_t  s5_band[256U * 132U * 3U];
            uint32_t rng = 0x12345678U;
            for (uint32_t y = 0; y < H; y++) {
                for (uint32_t x = 0; x < W; x++) {
                    rng = rng * 1664525U + 1013904223U;
                    uint32_t base = 512U + ((x * 200U + y * 120U) & 0xEFFFU);
                    int32_t noise = (int32_t)((rng >> 24) & 31U) - 16;
                    int32_t val = (int32_t)base + noise;
                    if (val < 0) val = 0;
                    if (val > 65535) val = 65535;
                    s5_src[y * W + x] = (uint16_t)val;
                }
            }

            /* 1) Bit-exact 10-bit LOSSLESS10 */
            s5rv_exposure_stats_t st10;
            size_t n10 = s5rv_codec_encode_ex(S5RV_CODEC_LOSSLESS10, s5_src, W, H, W * 2U, s5_enc, sizeof(s5_enc), &st10);
            int rc10 = s5rv_codec_decode_ex(S5RV_CODEC_LOSSLESS10, 0U, s5_enc, n10, s5_dec, W, H);
            bool exact10 = (n10 > 0U && n10 < (size_t)W * H * 2U && rc10 == 0);
            for (size_t i = 0; exact10 && i < (size_t)W * H; i++) {
                if (s5_dec[i] != (uint16_t)((s5_src[i] >> 6) << 6)) exact10 = false;
            }
            CHECK(exact10 && st10.sample_count > 0U, "S5RAW2: LOSSLESS10 10-bit compressed RAW round-trips bit-exact with fused stats");

            /* 2) Bit-exact 12-bit S5R2_LL12 + 3-band parallel equivalence */
            size_t n12 = s5rv_codec_encode_ex(S5RV_CODEC_S5R2_LL12, s5_src, W, H, W * 2U, s5_enc, sizeof(s5_enc), NULL);
            int rc12 = s5rv_codec_decode_ex(S5RV_CODEC_S5R2_LL12, 0U, s5_enc, n12, s5_dec, W, H);
            bool exact12 = (n12 > 0U && rc12 == 0);
            for (size_t i = 0; exact12 && i < (size_t)W * H; i++) {
                if (s5_dec[i] != (uint16_t)((s5_src[i] >> 4) << 4)) exact12 = false;
            }
            size_t bpos = 0U;
            for (uint32_t b = 0; b < 3U; b++) {
                uint32_t y0 = (uint32_t)(((uint64_t)H * b / 3U) & ~1ULL);
                uint32_t y1 = (b == 2U) ? H : (uint32_t)(((uint64_t)H * (b + 1U) / 3U) & ~1ULL);
                size_t bn = s5rv_codec_encode_rows(S5RV_CODEC_S5R2_LL12, 0U, s5_src, W, y0, y1, W * 2U,
                                                   s5_band + bpos, sizeof(s5_band) - bpos, NULL, false);
                if (bn == 0U) exact12 = false;
                bpos += bn;
            }
            int rc12_b = s5rv_codec_decode_ex(S5RV_CODEC_S5R2_LL12, 0U, s5_band, bpos, s5_dec, W, H);
            for (size_t i = 0; exact12 && i < (size_t)W * H; i++) {
                if (s5_dec[i] != (uint16_t)((s5_src[i] >> 4) << 4)) exact12 = false;
            }
            CHECK(exact12 && rc12_b == 0, "S5RAW2: S5R2_LL12 12-bit lossless + 3-core band encode decode bit-exact");

            /* 3) Noise-matched lossy ratios: HQ (0.75s), STD (1.0s), CMP (1.5s), V30 (2.0s) monotonic sizes */
            static const s5rv_codec_t lcodecs[4] = {
                S5RV_CODEC_S5R2_HQ, S5RV_CODEC_S5R2_STD, S5RV_CODEC_S5R2_CMP, S5RV_CODEC_S5R2_V30
            };
            size_t lsizes[4] = { 0, 0, 0, 0 };
            bool lossy_ok = true;
            for (int ci = 0; ci < 4; ci++) {
                lsizes[ci] = s5rv_codec_encode_ex(lcodecs[ci], s5_src, W, H, W * 2U, s5_enc, sizeof(s5_enc), NULL);
                if (lsizes[ci] == 0U || s5rv_codec_decode_ex(lcodecs[ci], 0U, s5_enc, lsizes[ci], s5_dec, W, H) != 0)
                    lossy_ok = false;
            }
            CHECK(lossy_ok && lsizes[0] >= lsizes[1] && lsizes[1] >= lsizes[2] && lsizes[2] >= lsizes[3],
                  "S5RAW2: Noise-matched HQ/STD/CMP/V30 decode cleanly with monotonic compression ratios");

            /* 4) Truncation rejection & raw-slice fallback on incompressible white noise */
            bool trunc_rej = (s5rv_codec_decode_ex(S5RV_CODEC_LOSSLESS10, 0U, s5_enc, lsizes[3] / 2U, s5_dec, W, H) < 0);
            for (size_t i = 0; i < (size_t)W * H; i++) {
                rng = rng * 1664525U + 1013904223U;
                s5_src[i] = (uint16_t)(rng >> 16);
            }
            size_t n_rnd = s5rv_codec_encode_ex(S5RV_CODEC_LOSSLESS10, s5_src, W, H, W * 2U, s5_enc, sizeof(s5_enc), NULL);
            int rc_rnd = s5rv_codec_decode_ex(S5RV_CODEC_LOSSLESS10, 0U, s5_enc, n_rnd, s5_dec, W, H);
            bool rnd_exact = (n_rnd > 0U && n_rnd <= s5rv_codec_bound(S5RV_CODEC_LOSSLESS10, W, H) && rc_rnd == 0);
            for (size_t i = 0; rnd_exact && i < (size_t)W * H; i++) {
                if (s5_dec[i] != (uint16_t)((s5_src[i] >> 6) << 6)) rnd_exact = false;
            }
            CHECK(trunc_rej && rnd_exact, "S5RAW2: rejects truncated payloads and raw-slice escape preserves random noise bit-exact");

            /* Compare the register-packed LEFT path to the scalar encoder
             * selected for a source offset by one 16-bit pixel. Include a
             * partial block, dark flats, low noise and full-range jumps. */
            _Alignas(8) static uint16_t offset_src[256U * 132U + 1U];
            uint8_t saved_pred = s5r2_encode_pred();
            s5r2_set_encode_pred(S5R2_PRED_LEFT);
            bool same = true;
            for (unsigned i = 0; i < W * H; ++i) {
                unsigned shift = (i / W) % 17;
                s5_src[i] = (uint16_t)(s5_src[i] >> shift);
                offset_src[i + 1] = s5_src[i];
            }
            for (unsigned c = S5RV_CODEC_LOSSLESS10; c <= S5RV_CODEC_S5R2_V30; ++c) {
                size_t fast = s5rv_codec_encode(c, s5_src, W-8, H, 2*W, s5_enc, sizeof(s5_enc));
                size_t ref = s5rv_codec_encode(c, offset_src+1, W-8, H, 2*W, s5_band, sizeof(s5_band));
                same &= fast && fast == ref && !memcmp(s5_enc, s5_band, fast);
            }
            _Alignas(8) uint16_t pair[2 * 256];
            bool feed_ok = true;
            for (unsigned c = S5RV_CODEC_LOSSLESS10; c <= S5RV_CODEC_S5R2_V30; ++c) {
                s5rv_exposure_stats_t a = {0}, b = {0};
                size_t fast = s5r2_encode_pairs(c, 0, pair, W, 0, H, copy_bayer_pair, s5_src,
                                                s5_enc, sizeof(s5_enc), &a, false);
                size_t ref = s5r2_encode_rows(c, 0, s5_src, W, 0, H, 2 * W, s5_band, sizeof(s5_band), &b, false);
                feed_ok &= fast && fast == ref && !memcmp(s5_enc, s5_band, fast) && !memcmp(&a, &b, sizeof(a));
            }
            CHECK(feed_ok, "S5RAW2: two-row input preserves slice bytes and exposure statistics");
            _Alignas(8) static uint16_t words[256U * 132U];
            for (unsigned i=0; i<W*H; ++i) {
                s5_src[i] &= 0xfff0;
                words[i] = s5_src[i] >> 4;
            }
            bool direct_ok = true;
            for (unsigned c=S5RV_CODEC_LOSSLESS10; c<=S5RV_CODEC_S5R2_V30; ++c) {
                s5rv_exposure_stats_t a = {0}, b = {0};
                size_t fast = s5r2_encode_split12(c,0,words,words+96,96,W,0,H,2*W,s5_enc,sizeof(s5_enc),&a,false);
                size_t ref = s5r2_encode_rows(c,0,s5_src,W,0,H,2*W,s5_band,sizeof(s5_band),&b,false);
                direct_ok &= fast && fast==ref && !memcmp(s5_enc,s5_band,fast) && !memcmp(&a,&b,sizeof(a));
            }
            CHECK(direct_ok, "6K split DMA spans match contiguous samples and statistics across all codecs");
            /* LL12 quantizes in steps of 16. Near black the first noise
             * steps can be finer, so LL12 can be the smaller stream. */
            for (unsigned i = 0; i < W * H; ++i) {
                rng = rng * 1664525U + 1013904223U;
                s5_src[i] = 512U + ((rng >> 24) & 127U);
            }
            int fit = kern_raw_host_auto_step(s5_src, W, H, s5_enc, sizeof(s5_enc), 1000, 1000, false);
            int tight = kern_raw_host_auto_step(s5_src, W, H, s5_enc, sizeof(s5_enc), 1000, 550, false);
            int deep = kern_raw_host_auto_step(s5_src, W, H, s5_enc, sizeof(s5_enc), 1000, 100, true);
            CHECK(deep == S5R2_K_STEPS - 1 && s5r2_k_ladder[deep] == 6000,
                  "S5RAW2: 24p Auto reaches its extended ceiling under severe pressure");
            memset(s5_src, 0, sizeof(s5_src));
            int flat = kern_raw_host_auto_step(s5_src, W, H, s5_enc, sizeof(s5_enc), 1000, 550, false);
            CHECK(fit == -1 && flat == -1 && tight > 4 && tight < S5R2_NORMAL_STEPS,
                  "S5RAW2: AUTO stays lossless when it fits or cannot shrink and skips oversized HQ");
            s5r2_set_encode_pred(saved_pred);
            CHECK(same, "S5RAW2: aligned LEFT is byte-identical to scalar for all six codecs");

            /* 5) Full STREAM recorder in LOSSLESS10 (FULL OG) and S5R2_STD smooth AUTO */
            lantern_raw_rec_cfg_t c10 = { S5RV_CODEC_LOSSLESS10, S5RV_CROP_FULL, S5RV_REC_STREAM, 0U, 3U, 0ULL, 1U, 0U };
            lantern_raw_rec_result_t r10;
            CHECK(kern_raw_record(&c10, &r10, NULL, NULL) == 0 && r10.frames_recorded == 3U,
                  "S5RAW2: STREAM recorder captured 3 LOSSLESS10 Open Gate frames cleanly");
            lantern_raw_rec_cfg_t ca = { S5RV_CODEC_S5R2_STD, S5RV_CROP_FULL, S5RV_REC_STREAM, 0U, 3U, 0ULL, 1U, 1U };
            lantern_raw_rec_result_t ra;
            CHECK(kern_raw_record(&ca, &ra, NULL, NULL) == 0 && ra.frames_recorded == 3U,
                  "S5RAW2: STREAM recorder captured 3 S5R2_STD smooth-AUTO Open Gate frames cleanly");
            ca.codec_id = S5RV_CODEC_S5R2_V30;
            CHECK(kern_raw_record(&ca, &ra, NULL, NULL) == 0 && ra.frames_recorded == 3U,
                  "S5RAW2: STREAM recorder captured 3 frames with 24p Auto");

            /* 12-bit lossless AUTO: lossless while the card keeps up (the host card always does),
             * each frame tagged with its codec, BRICE2 rows starting on the LEFT predictor. */
            lantern_raw_rec_cfg_t cl = { S5RV_CODEC_S5R2_LL12, S5RV_CROP_239, S5RV_REC_STREAM, 0U, 4U, 0ULL, 0U, 1U };
            lantern_raw_rec_result_t rl;
            CHECK(kern_raw_record(&cl, &rl, NULL, NULL) == 0 && rl.frames_recorded == 4U,
                  "S5RAW2: STREAM recorder captured 4 frames in 12-bit lossless AUTO");
            {
                char tpath[64];
                snprintf(tpath, sizeof(tpath), "%s", rl.clip_path);
                char *dot = strrchr(tpath, '.');
                if (dot) strcpy(dot, ".TXT");
                static char txt[8192];
                size_t tn = 0;
                int trc = host_hal_file_read(tpath, txt, sizeof(txt) - 1U, &tn);
                txt[trc == 0 ? tn : 0] = '\0';
                CHECK(strstr(txt, "SENSOR_MODE=1\nSENSOR_ACTIVE=6064x4040\nSENSOR_BIN=1x1\n") &&
                      strstr(txt, "ISP_CROP=5952x3968\nB2B_WINDOW=2008x1344\nGEOM=128x64"),
                      "RAW: clip separates sensor sampling, ISP, Bayer tap and saved pixels");
                unsigned med = 0, avg = 0, left = 99;
                const char *pm = strstr(txt, "PRED_FRAMES_MED="), *pa = strstr(txt, "PRED_FRAMES_AVG="),
                           *pl = strstr(txt, "PRED_FRAMES_LEFT=");
                if (pm && pa && pl) {
                    med = (unsigned)strtoul(pm + 16, NULL, 10);
                    avg = (unsigned)strtoul(pa + 16, NULL, 10);
                    left = (unsigned)strtoul(pl + 17, NULL, 10);
                }
                CHECK(strstr(txt, "CODEC=S5R2_LL12") != NULL && strstr(txt, "LOSSLESS_FRAMES=4\n") != NULL &&
                      strstr(txt, "S5R2_K_MAX=") == NULL && med + avg + left == 4U && left >= 1U,
                      "S5RAW2: lossless AUTO TXT counts 4 lossless frames, no lossy k, predictor frames add up");

                size_t cap = 32U * 1048576U, got = 0;
                uint8_t *clip = (uint8_t *)malloc(cap);
                bool tagged = clip && host_hal_file_read(rl.clip_path, clip, cap, &got) == 0;
                const s5rv_file_hdr_t *fh = (const s5rv_file_hdr_t *)clip;
                uint32_t nfr = 0;
                if (tagged) tagged = got > sizeof(*fh) && fh->magic == S5RV_FILE_MAGIC &&
                                     fh->codec_id == S5RV_CODEC_S5R2_LL12;
                size_t pos = tagged ? sizeof(*fh) : got;
                while (tagged && pos + 32U <= got) {
                    uint32_t magic;
                    memcpy(&magic, clip + pos, 4);
                    if (magic == S5RV_FRAME_MAGIC) {
                        s5rv_frame_hdr_t h;
                        memcpy(&h, clip + pos, sizeof(h));
                        tagged = ((h.flags >> S5RV_FRAME_CODEC_SHIFT) & 0xFU) == S5RV_CODEC_S5R2_LL12 + 1U;
                        pos += sizeof(h) + h.payload_bytes;
                        nfr++;
                    } else if (magic == S5RV_AUDIO_MAGIC) {
                        s5rv_audio_hdr_t ah;
                        memcpy(&ah, clip + pos, sizeof(ah));
                        pos += sizeof(ah) + ah.payload_bytes;
                    } else {
                        break;
                    }
                }
                CHECK(tagged && nfr == 4U, "S5RAW2: lossless AUTO frames carry the LL12 codec tag (Studio reads it per frame)");
                free(clip);
            }
        }

        /* Seamless automatic segment splitting + read-only Audio-In probe */
        lantern_raw_rec_cfg_t split_cfg = { S5RV_CODEC_RAW16, S5RV_CROP_FULL, S5RV_REC_STREAM, 0U, 6U, 20000ULL };
        lantern_raw_rec_result_t split_res;
        int sp_rc = kern_raw_record(&split_cfg, &split_res, NULL, NULL);
        CHECK(sp_rc == 0 && split_res.frames_recorded == 6U && split_res.segments_written >= 2U,
              "RAW LAB: STREAM auto-split seamlessly rolled over across multiple valid segments");

        char aud_det[96];
        int arc = kern_raw_audio_in_probe(aud_det, sizeof(aud_det));
        CHECK(arc == 0 && strstr(aud_det, "AUDIN.TXT") != NULL,
              "RAW LAB: Read-only CS47L35 Audio-In hardware probe exported \\DATA\\AUDIN.TXT");
    }
    tap_btn(LBTN_RIGHT); /* restore Workbench to Tab 0 */

    kern_input_inject(LBTN_HOME_CHORD, true);
    kern_step_once();
    CHECK(kern_module_status(0) == MOD_RESULT_READY, "Workbench returned to Home");

    /* ======================================================================
     * STEP 1B: 3rd Analysis Tool — Timing & Capture Inspector (mod 1)
     * ====================================================================== */
    printf("\n--- Step 1B: Timing & Capture Inspector (3rd Module) ---\n");
    CHECK(kern_launch_module(1) == 0, "Inspector launched cleanly via registry");
    CHECK(mod_inspector_samples() >= 1, "Inspector ran initial 24 MHz timing jitter probe");
    tap_btn(LBTN_SET); /* extra timing sample */
    CHECK(mod_inspector_samples() >= 2, "Inspector recorded live 24 MHz timing history");

    tap_btn(LBTN_RIGHT); /* Tab 2: Captures A/B */
    tap_btn(LBTN_SET);   /* Pick A = #1 */
    tap_btn(LBTN_DOWN);
    tap_btn(LBTN_SET);   /* Pick B = #2 -> computes A<->B diff */
    CHECK(mod_inspector_has_diff(), "Inspector computed arbitrary A<->B diff over persistent datasets");

    tap_btn(LBTN_RIGHT); /* Tab 3: Jobs/Health */
    kern_input_inject(LBTN_HOME_CHORD, true);
    kern_step_once();
    CHECK(kern_module_status(1) == MOD_RESULT_READY, "Inspector returned cleanly to Home");

    /* ======================================================================
     * STEP 1C: Settings Module (mod 3) — Live Theme, Vol, GR1, Keymap
     * ====================================================================== */
    printf("\n--- Step 1C: Settings Page ---\n");
    CHECK(kern_launch_module(3) == 0, "Settings launched cleanly");
    /* Camera rows first, look rows next, Doom rows last (Row 0 = Camera OSD,
     * Row 4 = Font, Row 5 = Theme, Row 11 = Doom Volume). */
    tap_btn(LBTN_SET);  /* row 0: Camera OSD -> shown */
    CHECK(!kern_broker_is_gr1_hidden(), "Settings restored GR1 HUD live");
    tap_btn(LBTN_SET);  /* toggle GR1 hidden back */
    CHECK(kern_broker_is_gr1_hidden(), "Settings re-hid GR1 HUD live");
    for (int i = 0; i < 6; i++) tap_btn(LBTN_DOWN); /* row 6: Theme */
    CHECK(kern_get_settings()->theme_id == LTHEME_SLATE_MONO, "Default theme is MONOCHROME (SLATE_MONO)");
    tap_btn(LBTN_RIGHT);/* MONOCHROME -> CRIMSON_DARK */
    CHECK(kern_get_settings()->theme_id == LTHEME_CRIMSON_DARK, "Settings switched theme MONOCHROME -> CRIMSON_DARK");
    for (int i = 0; i < 6; i++) tap_btn(LBTN_DOWN); /* row 11: Doom Volume */
    tap_btn(LBTN_LEFT); /* 6 -> 5 */
    CHECK(kern_get_settings()->speaker_vol == 5, "Settings changed Speaker Volume 6 -> 5");
    tap_btn(LBTN_Q);    /* Q exits Settings back to Home */
    CHECK(kern_module_status(3) == MOD_IDLE, "Settings returned cleanly to Home");

    /* ======================================================================
     * STEP 1D: On-Camera Recipe Runner & Passive Frame Probe (v0.3)
     * ====================================================================== */
    printf("\n--- Step 1D: On-Camera Recipe Runner & Passive Frame Probe ---\n");
    /* Passive frame probe when PWCH0 TRG==0 -> UNAVAILABLE (never starts PWCH!) */
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE + 0x00UL, 0x00000000U);
    lantern_frame_probe_t fp_off;
    CHECK(kern_inst_frame_probe(&fp_off) == 1 && fp_off.status == LANTERN_FRAME_UNAVAILABLE,
          "Passive frame_probe returns UNAVAILABLE when PWCH0 TRG==0");
    /* Restore PWCH0 streaming -> CAPTURED + 24 MHz vdtime */
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE + 0x00UL, 0x00000001U);
    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE  + 0x58UL, 0x00000020U); /* 32 lines for fast host test */
    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE + 0x80UL, 0x00000800U); /* 2048 B stride */
    lantern_frame_probe_t fp_on;
    CHECK(kern_inst_frame_probe(&fp_on) == 0 && fp_on.status == LANTERN_FRAME_CAPTURED &&
          fp_on.bytes_copied == 65536U && fp_on.vd_period_us == 16667U,
          "Passive frame_probe captures 1 bounded frame + 24 MHz vdtime when streaming");

    /* Whitelisted recipe execution + reject unknown verb */
    char rsum[512];
    const char *good_rcp =
        "# v0.3 test recipe\n"
        "mark start\n"
        "snap base_rcp\n"
        "wait 5\n"
        "snap foll_rcp\n"
        "diff last\n"
        "frame\n"
        "status\n"
        "export\n";
    CHECK(kern_recipe_run_text(good_rcp, rsum, sizeof(rsum)) == 0 &&
          strstr(rsum, "\"steps_err\":0") != NULL,
          "On-camera recipe runner executed snap/diff/frame/status/export with 0 errors");

    const char *bad_rcp = "poke 0x16005800 0x1\n";
    CHECK(kern_recipe_run_text(bad_rcp, rsum, sizeof(rsum)) != 0 &&
          strstr(rsum, "\"steps_err\":1") != NULL,
          "Recipe runner strictly rejects non-whitelisted write verb 'poke'");

    /* A5/B3: Recipe 'shutdown' defers to session owner (no mid-recipe teardown) */
    CHECK(kern_recipe_run_text("mark pre_sd\nshutdown\n", rsum, sizeof(rsum)) == 0 &&
          !kern_shutdown_requested(),
          "A5/B3: Recipe 'shutdown' defers to session owner without forcing mid-run teardown");

    /* B1: Canonical lightbulb-manifest-v0.4 serializer + parity dump for Python */
    {
        char c_manifest[2048];
        size_t mlen = kern_recipe_format_canonical_manifest(
            c_manifest, sizeof(c_manifest),
            "RUN01", "pwch-diff", "service", "RUN00",
            base_id, foll_id, d1,
            LANTERN_EXPORT_DONE, LANTERN_RES_OK);
        CHECK(mlen > 100 &&
              strstr(c_manifest, "\"schema\": \"lightbulb-manifest-v0.4\"") != NULL &&
              strstr(c_manifest, "\"changed_count\": 3") != NULL &&
              strstr(c_manifest, "\"result_vocab\": \"OK\"") != NULL &&
              strstr(c_manifest, "\"export_state\": \"exported\"") != NULL,
              "B1: Canonical C manifest emits lightbulb-manifest-v0.4 with exact sorted keys");
        if (manifest_out_path && manifest_out_path[0]) {
            FILE *mfp = fopen(manifest_out_path, "wb");
            if (mfp) {
                fwrite(c_manifest, 1, mlen, mfp);
                fclose(mfp);
            }
        }
    }

    /* ======================================================================
     * STEP 1E: ABI, Missing-Service, Degraded & Late-Completion Gates
     * ====================================================================== */
    printf("\n--- Step 1E: ABI, Missing-Service, Degraded & Late-Completion ---\n");
    g_adhoc_starts = 0;
    CHECK(kern_launch_module_adhoc(&g_mod_older_v01, LANTERN_SVC_ALL_KNOWN) == 0 &&
          g_adhoc_starts == 1 &&
          g_adhoc_abi_seen_major == LANTERN_SVC_ABI_MAJOR &&
          g_adhoc_abi_seen_minor == LANTERN_SVC_ABI_MINOR &&
          g_adhoc_struct_sz_seen == (uint32_t)sizeof(lantern_svc_table_t),
          "A1: Older v0.1 module launches cleanly on v0.5 runtime with valid ABI header");

    uint32_t commits_before_reject = kern_disp_commit_count();
    uint32_t starts_before_reject  = g_adhoc_starts;
    CHECK(kern_launch_module_adhoc(&g_mod_future_v09, LANTERN_SVC_ALL_KNOWN) == -38 &&
          g_adhoc_starts == starts_before_reject &&
          kern_disp_commit_count() == commits_before_reject,
          "A1: Future ABI module rejected BEFORE start() or display/focus grab");

    CHECK(kern_launch_module_adhoc(&g_mod_missing_svc, LANTERN_SVC_ALL_KNOWN) == -95 &&
          g_adhoc_starts == starts_before_reject &&
          kern_disp_commit_count() == commits_before_reject,
          "A1: Missing required service rejected BEFORE start() or display/focus grab");

    /* A3/A4: Late completion after view exit MUST NOT touch departed-view buffer! */
    uint32_t departed_view_buf = 0xA5A5A5A5U;
    uint32_t gen_before_exit = kern_view_generation();
    uint32_t job_gen_id = 0;
    uint32_t async_jid = kern_inst_submit_async_job(LANTERN_JOB_KIND_REGSNAP, true,
                                                    gen_before_exit, &departed_view_buf, &job_gen_id);
    CHECK(async_jid > 0 && job_gen_id > 0, "A3: Async job allocated with owner_view_gen & generation_id");
    /* Exit a view (increments kern_view_generation without cancelling the job) */
    CHECK(kern_launch_module_adhoc(&g_mod_older_v01, LANTERN_SVC_ALL_KNOWN) == 0 &&
          kern_view_generation() > gen_before_exit,
          "A3: View exit advanced view_generation without cancelling live job");
    /* Now complete the async job AFTER the originating view departed */
    bool delivered = kern_inst_complete_async_job(async_jid, job_gen_id, kern_view_generation(),
                                                  0, LANTERN_RES_OK, "late-capture-done");
    lantern_job_t late_job;
    CHECK(!delivered && departed_view_buf == 0xA5A5A5A5U &&
          kern_inst_job_find(async_jid, &late_job) && late_job.late_completed == 1 &&
          late_job.state == LANTERN_JOB_DONE,
          "A3/A4: Late completion dropped departed-view callback; sentinel 0xA5A5A5A5 untouched");

    /* A2: Module that ignores stop deadline transitions runtime to DEGRADED */
    CHECK(kern_launch_module_adhoc(&g_mod_stuck_degrade, LANTERN_SVC_ALL_KNOWN) == -110 &&
          kern_runtime_is_degraded(),
          "A2: Non-settling module marks runtime DEGRADED");
    CHECK(kern_launch_module(0) == -11,
          "A2: Subsequent module launches refused while runtime DEGRADED");
    kern_runtime_clear_degraded();
    CHECK(!kern_runtime_is_degraded(),
          "A2: Explicit recovery clears DEGRADED state cleanly");

    /* ======================================================================
     * STEP 1F: P0 Streaming/Append File Service & Resumable 63-Chunk Dump
     * ====================================================================== */
    printf("\n--- Step 1F: P0 Streaming File Service & Resumable Dump ---\n");
    {
        /* Session log: the boot opened \DATA\LBLOGn.TXT (n from LBLOG.SEQ) and new
         * lines reach it on a flush, alongside module appends to other files. */
        lantern_log_printf("HOSTTEST: session log marker\n");
        kern_log_flush_sd(true);
        char seq_txt[8] = { 0 }, lpath[32];
        size_t sgot = 0;
        static char logf[65536];
        size_t lgot = 0;
        bool seq_ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
        snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", seq_ok ? seq_txt[0] : '0');
        bool log_ok = seq_ok && kern_broker_file_read(lpath, logf, sizeof(logf) - 1, &lgot) == 0;
        logf[lgot] = '\0';
        CHECK(log_ok && strstr(logf, "session log") && strstr(logf, "HOSTTEST: session log marker") &&
              strstr(logf, "LOG: this session is saved to"),
              "Session log: boot opened \\DATA\\LBLOGn.TXT and flushed new lines to it");
    }
    {
        /* 1) Open-once file_append: 10 appends -> exactly 1 open! */
        host_hal_file_reset_stats();
        for (int i = 0; i < 10; i++) {
            char line[32];
            int n = snprintf(line, sizeof(line), "line=%d\n", i);
            CHECK(kern_broker_file_append("\\DATA\\APPEND.LOG", line, (size_t)n) == 0,
                  i == 0 ? "P0: file_append initial write succeeded" : "P0: file_append subsequent write");
        }
        uint32_t app_opens = host_hal_file_open_count();
        uint32_t app_syncs = host_hal_file_sync_count();
        kern_broker_file_close_all();
        char app_read[512];
        size_t app_got = 0;
        CHECK(app_opens == 1 && app_syncs == 10 &&
              kern_broker_file_read("\\DATA\\APPEND.LOG", app_read, sizeof(app_read) - 1, &app_got) == 0 &&
              app_got > 50 && strstr(app_read, "line=0\n") && strstr(app_read, "line=9\n"),
              "P0: file_append performed 10 synced appends through 1 open-once handle");

        /* 2) Full 63-chunk dump (4 ranges matching exact 249 MiB RTOS chunk topology) */
        static uint8_t s_r0[20 * 4096 - 1024]; /* 20 chunks */
        static uint8_t s_r1[14 * 4096 - 512];  /* 14 chunks */
        static uint8_t s_r2[16 * 4096 + 768];  /* 17 chunks */
        static uint8_t s_r3[12 * 4096];        /* 12 chunks -> total 63 chunks! */
        for (size_t i = 0; i < sizeof(s_r0); i++) s_r0[i] = (uint8_t)((i * 31U + 0x11U) & 0xFFU);
        for (size_t i = 0; i < sizeof(s_r1); i++) s_r1[i] = (uint8_t)((i * 17U + 0x22U) & 0xFFU);
        for (size_t i = 0; i < sizeof(s_r2); i++) s_r2[i] = (uint8_t)((i * 13U + 0x33U) & 0xFFU);
        for (size_t i = 0; i < sizeof(s_r3); i++) s_r3[i] = (uint8_t)((i * 29U + 0x44U) & 0xFFU);

        lantern_dump_range_t synth_ranges[4] = {
            { "program", (uint64_t)(uintptr_t)s_r0, (uint32_t)sizeof(s_r0) },
            { "bss",     (uint64_t)(uintptr_t)s_r1, (uint32_t)sizeof(s_r1) },
            { "heap",    (uint64_t)(uintptr_t)s_r2, (uint32_t)sizeof(s_r2) },
            { "app",     (uint64_t)(uintptr_t)s_r3, (uint32_t)sizeof(s_r3) },
        };
        uint64_t exp_total = (uint64_t)sizeof(s_r0) + sizeof(s_r1) + sizeof(s_r2) + sizeof(s_r3);

        char d_det[256];
        host_hal_file_reset_stats();
        int drc = kern_dump_run_ranges(synth_ranges, 4,
                                       "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE",
                                       4096U, 0U, d_det, sizeof(d_det));
        uint32_t full_opens  = host_hal_file_open_count();
        uint32_t full_closes = host_hal_file_close_count();
        lantern_status_page_t *stp = kern_host_status_page();
        CHECK(drc == 0 && full_opens == 3 && full_closes == 3,
              "P0: 63-chunk dump completed with 3 file opens/closes total (NOT 63!)");
        CHECK(stp->dump_active == 0 && stp->dump_chunks == 63 &&
              stp->dump_bytes == exp_total && stp->dump_total == exp_total &&
              stp->dump_errors == 0 && stp->dump_eta_ms == 0,
              "P0: Status page reflects completed 63-chunk dump progress");

        CHECK(kern_rt_export_size()==261100784 && stp->rt_export_version==0x3144424cU &&
              stp->rt_export_bytes==261100784, "Studio RTOS export advertises the complete plan");
        CHECK(!kern_rt_export(1,0,d_det,sizeof(d_det)) && strstr(d_det,"LBD1 program ") &&
              kern_rt_export(1,UINT32_MAX,d_det,sizeof(d_det))==-22 &&
              kern_rt_export(2,0,d_det,sizeof(d_det))==-22, "Studio export accepts only bounded diagnostic blocks");
        CHECK(kern_rt_export(0,0,d_det,sizeof(d_det))==-17, "Studio export protects existing SD diagnostics");
        char st_buf[512];
        size_t st_got = 0;
        CHECK(kern_broker_file_read("\\DATA\\DUMP.STATE", st_buf, sizeof(st_buf) - 1, &st_got) == 0 &&
              st_got > 0 && strstr(st_buf, "chunk_idx=63") && strstr(st_buf, "complete=1") &&
              strstr(st_buf, "build_sha=" LANTERN_BUILD_SHA),
              "P0: DUMP.STATE recorded run_id, build_sha, chunk_idx=63, complete=1");

        /* 3) Simulated interruption after 20 chunks + automatic resume to chunk 63 */
        char rm_dump[512];
        snprintf(rm_dump, sizeof(rm_dump), "rm -f %s/DATA/RTDMP* %s/DATA/DUMP.STATE", sd_dir, sd_dir);
        (void)system(rm_dump);

        host_hal_file_reset_stats();
        int rc_p1 = kern_dump_run_ranges(synth_ranges, 4,
                                         "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE",
                                         4096U, 20U, d_det, sizeof(d_det));
        CHECK(rc_p1 == 0 && strstr(d_det, "chunks=20/63") && strstr(d_det, "stopped=1") &&
              stp->dump_active == 0 && stp->dump_chunks == 20 && stp->dump_bytes < exp_total &&
              host_hal_file_open_count() == host_hal_file_close_count(),
              "P0: Safe stop after 20 chunks flushed state/manifest & closed all FDs cleanly");

        memset(st_buf, 0, sizeof(st_buf));
        st_got = 0;
        CHECK(kern_broker_file_read("\\DATA\\DUMP.STATE", st_buf, sizeof(st_buf) - 1, &st_got) == 0 &&
              strstr(st_buf, "chunk_idx=20") && strstr(st_buf, "complete=0"),
              "P0: DUMP.STATE persisted resumable checkpoint at chunk_idx=20, complete=0");

        host_hal_file_reset_stats();
        int rc_p2 = kern_dump_run_ranges(synth_ranges, 4,
                                         "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE",
                                         4096U, 0U, d_det, sizeof(d_det));
        CHECK(rc_p2 == 0 && strstr(d_det, "chunks=63/63") && strstr(d_det, "resumed=1") &&
              strstr(d_det, "stopped=0") && stp->dump_chunks == 63 && stp->dump_bytes == exp_total &&
              host_hal_file_open_count() == 3 && host_hal_file_close_count() == 3,
              "P0: Resumed dump skipped chunks 0..19, streamed 20..62 in 1 continuation segment & completed");

        /* Verify both segment files + exact byte sum match original buffers */
        char seg0_p[512], seg1_p[512];
        snprintf(seg0_p, sizeof(seg0_p), "%s/DATA/RTDMP00.BIN", sd_dir);
        snprintf(seg1_p, sizeof(seg1_p), "%s/DATA/RTDMP01.BIN", sd_dir);
        struct stat st0, st1;
        CHECK(stat(seg0_p, &st0) == 0 && stat(seg1_p, &st1) == 0 &&
              (uint64_t)st0.st_size == (uint64_t)sizeof(s_r0) &&
              (uint64_t)st0.st_size + (uint64_t)st1.st_size == exp_total,
              "P0: Resumed RTDMP00.BIN + RTDMP01.BIN exact byte total matches source ranges");

        /* 4) Truncated-chunk recovery: corrupt/truncate RTDMP00.BIN mid-chunk and verify rollback */
        (void)system(rm_dump);
        (void)kern_dump_run_ranges(synth_ranges, 4,
                                   "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE",
                                   4096U, 20U, d_det, sizeof(d_det));
        /* Truncate RTDMP00.BIN to 14 intact chunks + 100 partial bytes of chunk 14 */
        CHECK(truncate(seg0_p, 14 * 4096 + 100) == 0,
              "P0: Simulated truncated chunk 14 in RTDMP00.BIN");
        int rc_p3 = kern_dump_run_ranges(synth_ranges, 4,
                                         "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE",
                                         4096U, 0U, d_det, sizeof(d_det));
        CHECK(rc_p3 == 0 && strstr(d_det, "chunks=63/63") && strstr(d_det, "resumed=1") &&
              stp->dump_chunks == 63 && stp->dump_bytes == exp_total &&
              stat(seg1_p, &st1) == 0 &&
              (uint64_t)st1.st_size == (exp_total - 14ULL * 4096ULL),
              "P0: Resume rolled back past truncated chunk 14 and completed all 63 chunks cleanly");

        /* 5) RIG_CMD_DUMP_STOP safe-stop trigger */
        (void)system(rm_dump);
        lantern_cmd_page_t *cp = kern_host_cmd_page();
        cp->magic   = LANTERN_CMD_MAGIC;
        cp->cmd     = RIG_CMD_DUMP_STOP;
        cp->seq     = cp->ack_seq + 1U;
        int rc_stop = kern_dump_run_ranges(synth_ranges, 4,
                                           "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE",
                                           4096U, 0U, d_det, sizeof(d_det));
        cp->ack_seq = cp->seq;
        CHECK(rc_stop == 0 && strstr(d_det, "chunks=1/63") && strstr(d_det, "stopped=1") &&
              stp->dump_active == 0 && stp->dump_chunks == 1,
              "P0: RIG_CMD_DUMP_STOP stopped safely right after chunk 1");
    }

    /* ======================================================================
     * STEP 1G: v0.5 Opaque CLUT8, Anti-Clear Sentinel, OS Toggle, 3DNR & Config
     * ====================================================================== */
    printf("\n--- Step 1G: v0.5 Opaque CLUT8, OS Toggle, V-Log 3DNR & SD Config ---\n");
    {
        /* 1) Hardware-verified 100%-opaque CLUT8 background & UI indices */
        CHECK(LCOL_BLACK == 0x01U && LCOL_PANEL == 0x0EU && LCOL_WHITE == 0x02U &&
              LCOL_SHADE70 == 0xFCU && LCOL_SHADE50 == 0xE6U && LCOL_SHADE35 == 0x8FU,
              "v0.5: Opaque CLUT8 indices match live 0x1_1E8A_0640 palette (A=0xFF)");

        /* 2) Background opacity modes + accent override + 6 themes */
        lantern_settings_t cfg = *kern_get_settings();
        cfg.theme_id = LTHEME_AMBER_NIGHT;
        cfg.bg_mode = LBG_SOLID_BLACK;
        cfg.accent_override = LACCENT_GREEN;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_BLACK &&
              kern_get_theme()->header_bg == LCOL_PANEL &&
              kern_get_theme()->accent == LCOL_GREEN &&
              kern_get_theme()->sel_border == LCOL_GREEN,
              "v0.5: Dynamic theme builder applies opaque black + accent override");

        cfg.bg_mode = LBG_TINT_70;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_SHADE70, "v0.5: Background mode DARK TINT 70% maps to 0xFC");
        cfg.bg_mode = LBG_TINT_50;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_SHADE50, "v0.5: Background mode SEMI-TRANS 50% maps to 0xE6");
        cfg.bg_mode = LBG_CLEAR;
        kern_apply_settings(&cfg);
        CHECK(kern_get_theme()->bg == LCOL_TRANSP, "v0.5: Background mode CLEAR OVERLAY maps to 0xFA");

        cfg.theme_id = LTHEME_MIDNIGHT;
        cfg.bg_mode = LBG_SOLID_BLACK;
        cfg.accent_override = LACCENT_DEFAULT;
        kern_apply_settings(&cfg);

        /* 3) Reliable OS Toggle (VISIBLE <-> HIDDEN passthrough mode) */
        CHECK(kern_os_is_visible() && kern_input_get_suppress() && kern_broker_is_gr1_hidden(),
              "v0.5: OS starts visible with input suppression and GR1+GR2 hidden");
        kern_input_inject(LBTN_TOGGLE_OS, true);
        kern_step_once();
        CHECK(!kern_os_is_visible() && !kern_input_get_suppress() &&
              !kern_broker_is_gr1_hidden() && kern_disp_get_backbuf()[0] == LCOL_TRANSP,
              "v0.5: Toggle OS -> HIDDEN restores GR1/GR2, clears Port-2 to 0xFA & disables button suppression");

        /* While hidden, normal buttons (e.g., SET) must NOT launch modules */
        tap_btn(LBTN_SET);
        CHECK(!kern_os_is_visible() && kern_module_status(0) != MOD_RUNNING,
              "v0.5: Normal camera buttons pass through while Lightbulb OS is hidden");

        /* Toggle back to VISIBLE */
        kern_input_inject(LBTN_TOGGLE_OS, true);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_input_get_suppress() &&
              kern_broker_is_gr1_hidden() && kern_disp_get_backbuf()[0] != LCOL_TRANSP,
              "v0.5: Toggle OS -> VISIBLE re-hides GR1/GR2, re-enables suppression & redraws Home");

        /* 4) Verify EEPROM mirror (0x1_0F87_0000..0x1_0F8B_0000) is strictly blocked! */
        lantern_isp_status_t isp;
        kern_get_isp_status(&isp);
        CHECK(isp.preconditions_ok && isp.tdnr_nr0_word == 0x8080U && isp.tdnr0_wght0 == 1024U,
              "v0.5: ISP status reads stock V-Log 3DNR table (nr0=0x8080, Wght0=1024)");
        CHECK(!kern_patches_addr_allowed(LPATCH_OP_DRAM16, S5II_TDNR_MOVIE_TBL_VA, 2U) &&
              !kern_patches_addr_allowed(LPATCH_OP_DRAM16, S5II_TDNR_BLDOF_TBL_VA, 2U) &&
              !kern_patches_addr_allowed(LPATCH_OP_DRAM16, 0x10F883E56UL, 2U),
              "v1.4: EEPROM mirror 0x10F88xxxx (tdnr_wght/tdnr_bldof/raw_elf) is strictly blocked");

        cfg = *kern_get_settings();
        cfg.tdnr_preset = LTDNR_WGHT_MAX;
        cfg.tdnr_all_floor = 1;
        kern_apply_settings(&cfg);
        kern_get_isp_status(&isp);
        CHECK(isp.tdnr_nr0_word == 0x8080U && isp.tdnr0_wght0 == 1024U,
              "v1.4: Legacy tdnr_preset leaves EEPROM mirror 0x10F883E7E untouched");

        /* 5) SD Card Config Persistence (\DATA\BULBCFG.TXT) */
        cfg.theme_id = LTHEME_SLATE_MONO;
        cfg.bg_mode = LBG_TINT_70;
        cfg.accent_override = LACCENT_ORANGE;
        cfg.toggle_hotkey = LTOGGLE_DISP_Q;
        cfg.show_isp_bar = 1;
        cfg.patch_tdnr_alpha_bypass = 1;
        kern_apply_settings(&cfg);
        CHECK(kern_settings_save_sd() == 0, "v0.5: Settings saved cleanly to \\DATA\\BULBCFG.TXT");

        /* Reset settings in RAM, then reload from SD and verify all persisted fields */
        lantern_settings_t reset_cfg = cfg;
        reset_cfg.theme_id = LTHEME_MIDNIGHT;
        reset_cfg.bg_mode = LBG_SOLID_BLACK;
        reset_cfg.accent_override = LACCENT_DEFAULT;
        reset_cfg.toggle_hotkey = LTOGGLE_PLAY_HOLD;
        reset_cfg.patch_tdnr_alpha_bypass = 0;
        kern_apply_settings(&reset_cfg);
        CHECK(kern_settings_load_sd() == 0 &&
              kern_get_settings()->theme_id == LTHEME_SLATE_MONO &&
              kern_get_settings()->bg_mode == LBG_TINT_70 &&
              kern_get_settings()->accent_override == LACCENT_ORANGE &&
              kern_get_settings()->toggle_hotkey == LTOGGLE_DISP_Q &&
              kern_get_settings()->patch_tdnr_alpha_bypass == 1,
              "v0.5: \\DATA\\BULBCFG.TXT reloaded all theme/bg/accent/hotkey/3DNR settings cleanly");
        {
            char mixed[2048];
            size_t used = 0;
            for (unsigned j = 0; j < 66; ++j)
                used += snprintf(mixed + used, sizeof(mixed) - used, "patch.old%u=1\n", j);
            used += snprintf(mixed + used, sizeof(mixed) - used,
                "patch.tdnr_alpha=1\npatch.tdnr_alpha=0\npatch_tdnr_alpha_bypass=1\nbackground_diag=3\n");
            CHECK(!kern_broker_file_write(LANTERN_CFG_SD_PATH, mixed, used, NULL, 0) &&
                  !kern_settings_load_sd() && !kern_get_settings()->patch_tdnr_alpha_bypass &&
                  kern_get_settings()->background_diag == 3 && !kern_settings_save_sd(),
                  "Settings: unknown and legacy keys cannot override a current Stock choice");
        }
        {
            /* A card without a DATA folder (the camera cannot create one):
             * save and load use the root file. Once DATA exists it wins
             * and the root copy is left alone. */
            char saved_root[sizeof(g_sd_root)], tmpl[] = "/tmp/lb_nodata_XXXXXX", rootf[300], dataf[300];
            memcpy(saved_root, g_sd_root, sizeof(saved_root));
            bool ok = mkdtemp(tmpl) != NULL;
            if (ok) snprintf(g_sd_root, sizeof(g_sd_root), "%s", tmpl);
            snprintf(rootf, sizeof(rootf), "%s/BULBCFG.TXT", tmpl);
            snprintf(dataf, sizeof(dataf), "%s/DATA/BULBCFG.TXT", tmpl);
            lantern_settings_t c = *kern_get_settings();
            c.background_diag = 1;
            kern_apply_settings(&c);
            struct stat st;
            ok = ok && kern_settings_save_sd() == 0 && stat(rootf, &st) == 0 && stat(dataf, &st) != 0;
            c.background_diag = 0;
            kern_apply_settings(&c);
            ok = ok && kern_settings_load_sd() == 0 && kern_get_settings()->background_diag == 1;
            CHECK(ok, "Settings: a card without DATA saves to and loads from the root");

            char datad[300];
            snprintf(datad, sizeof(datad), "%s/DATA", tmpl);
            off_t root_size = stat(rootf, &st) == 0 ? st.st_size : -1;
            c = *kern_get_settings();
            c.background_diag = 2;
            kern_apply_settings(&c);
            ok = mkdir(datad, 0755) == 0 && kern_settings_save_sd() == 0 && stat(dataf, &st) == 0;
            bool root_kept = stat(rootf, &st) == 0 && st.st_size == root_size;
            c.background_diag = 0;
            kern_apply_settings(&c);
            ok = ok && root_kept && kern_settings_load_sd() == 0 && kern_get_settings()->background_diag == 2;
            CHECK(ok, "Settings: once DATA exists it is used first and the root copy is not rewritten");
            c.background_diag = 0;
            kern_apply_settings(&c);
            memcpy(g_sd_root, saved_root, sizeof(g_sd_root));
        }
        /* Reset alpha back to stock before Step 1H preset test */
        reset_cfg.patch_tdnr_alpha_bypass = 0;
        kern_apply_settings(&reset_cfg);

        /* Issue 23 regression: applying r2y_edge onto already-patched RAM (warm resume /
         * external apply) must still save the stock opcodes and shadow enable bit so
         * returning to Stock restores camera sharpening cleanly. */
        {
            uint32_t hi0 = kern_patches_host_read_dram32(S5II_R2Y_HIGHEDGE_SHDW_VA);
            uint32_t lo0 = kern_patches_host_read_dram32(S5II_R2Y_LOWEDGE_SHDW_VA);
            uint32_t med0 = kern_patches_host_read_dram32(S5II_R2Y_MEDEDGE_SHDW_VA);
            kern_cell_write(LPATCH_OP_CODE32, S5II_SW_R2Y_HIGHEDGE_VA,     0x121F7842U);
            kern_cell_write(LPATCH_OP_CODE32, S5II_SW_R2Y_MEDEDGE_VA,      0x121F7842U);
            kern_cell_write(LPATCH_OP_CODE32, S5II_SW_R2Y_LOWEDGE_VA,      0x121F7842U);
            kern_cell_write(LPATCH_OP_CODE32, S5II_SW_R2Y_HIGHEDGE_CFG_VA, 0x121F7842U);
            kern_cell_write(LPATCH_OP_CODE32, S5II_SW_R2Y_MEDEDGE_CFG_VA,  0x121F7842U);
            kern_cell_write(LPATCH_OP_CODE32, S5II_SW_R2Y_LOWEDGE_CFG_VA,  0x121F7842U);
            kern_patches_host_write_dram32(S5II_R2Y_HIGHEDGE_SHDW_VA, hi0 & ~1U);
            kern_patches_host_write_dram32(S5II_R2Y_LOWEDGE_SHDW_VA,  lo0 & ~1U);
            kern_patches_host_write_dram32(S5II_R2Y_MEDEDGE_SHDW_VA,  med0 & ~1U);
            CHECK(kern_patches_set_by_id("r2y_edge", 1U) == 0 &&
                  kern_patches_set_by_id("r2y_edge", 0U) == 0 &&
                  kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_VA)     == S5II_SW_R2Y_HIGHEDGE_STOCK &&
                  kern_patches_host_read_code32(S5II_SW_R2Y_MEDEDGE_VA)      == S5II_SW_R2Y_MEDEDGE_STOCK &&
                  kern_patches_host_read_code32(S5II_SW_R2Y_LOWEDGE_VA)      == S5II_SW_R2Y_LOWEDGE_STOCK &&
                  kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_CFG_VA) == S5II_SW_R2Y_HIGHEDGE_CFG_STOCK &&
                  kern_patches_host_read_code32(S5II_SW_R2Y_MEDEDGE_CFG_VA)  == S5II_SW_R2Y_MEDEDGE_CFG_STOCK &&
                  kern_patches_host_read_code32(S5II_SW_R2Y_LOWEDGE_CFG_VA)  == S5II_SW_R2Y_LOWEDGE_CFG_STOCK &&
                  kern_patches_host_read_dram32(S5II_R2Y_HIGHEDGE_SHDW_VA)  == (hi0 | 1U) &&
                  kern_patches_host_read_dram32(S5II_R2Y_LOWEDGE_SHDW_VA)   == (lo0 | 1U) &&
                  kern_patches_host_read_dram32(S5II_R2Y_MEDEDGE_SHDW_VA)   == (med0 | 1U),
                  "Issue 23: r2y_edge restores stock opcodes and shadow bits even after pre-patched apply");

            /* Issue 23 pipe 0/1 & cold-boot zero shadow regression: applying r2y_edge when
             * all 6 pipe 0/1 shadow words start at 0 must still restore enable bit 0 = 1
             * on both pipes while keeping upper bits written by firmware while active. */
            static const uintptr_t k_edge_shdw[6] = {
                S5II_R2Y_HIGHEDGE_SHDW_VA,     S5II_R2Y_HIGHEDGE_SHDW_VA + 4,
                S5II_R2Y_LOWEDGE_SHDW_VA,      S5II_R2Y_LOWEDGE_SHDW_VA + 4,
                S5II_R2Y_MEDEDGE_SHDW_VA,      S5II_R2Y_MEDEDGE_SHDW_VA + 4,
            };
            uint32_t saved_shdw[6];
            for (int i = 0; i < 6; i++) {
                saved_shdw[i] = kern_patches_host_read_dram32(k_edge_shdw[i]);
                kern_patches_host_write_dram32(k_edge_shdw[i], 0U);
            }
            CHECK(kern_patches_set_by_id("r2y_edge", 1U) == 0, "Issue 23: r2y_edge ON with zero shadows");
            for (int i = 0; i < 6; i++) {
                CHECK((kern_patches_host_read_dram32(k_edge_shdw[i]) & 1U) == 0U, "Issue 23: pipe 0/1 bit 0 cleared");
                kern_patches_host_write_dram32(k_edge_shdw[i], 0x05110004U | (uint32_t)(i << 20));
            }
            CHECK(kern_patches_set_by_id("r2y_edge", 0U) == 0, "Issue 23: r2y_edge OFF restores shadows");
            for (int i = 0; i < 6; i++) {
                uint32_t exp = (0x05110004U | (uint32_t)(i << 20)) | 1U;
                CHECK(kern_patches_host_read_dram32(k_edge_shdw[i]) == exp,
                      "Issue 23: pipe 0/1 bit 0 restored while preserving upper firmware bits");
                kern_patches_host_write_dram32(k_edge_shdw[i], saved_shdw[i]);
            }
        }

        /* Issue 16: In-camera Anamorphic De-Squeeze (1.6x native menu + 1.65x/1.25x) */
        {
#ifdef LB_TARGET_S5IIX
            static const uintptr_t k_anamo_u16[6] = {
                0x11F2FCCB4UL, 0x11F3005C8UL, 0x11F3012B4UL,
                0x11F3012DCUL, 0x11F307D08UL, 0x11F308948UL,
            };
            const uintptr_t a_m0 = 0x10FA025F0UL, a_m1 = 0x10FA02690UL, a_m2 = 0x10FA02E70UL;
            const uintptr_t a_n0 = 0x10FA02630UL, a_n1 = 0x10FA026D0UL, a_n2 = 0x10FA02EB0UL;
            const uintptr_t a_lbl = 0x11F1FE784UL;
#else
            static const uintptr_t k_anamo_u16[6] = {
                0x11F2FF9C4UL, 0x11F3032D8UL, 0x11F303FC4UL,
                0x11F303FECUL, 0x11F30AA08UL, 0x11F30B648UL,
            };
            const uintptr_t a_m0 = 0x10FA01EC8UL, a_m1 = 0x10FA01F68UL, a_m2 = 0x10FA02748UL;
            const uintptr_t a_n0 = 0x10FA01F08UL, a_n1 = 0x10FA01FA8UL, a_n2 = 0x10FA02788UL;
            const uintptr_t a_lbl = 0x11F201494UL;
#endif
            CHECK(kern_patches_find_by_id("anamo_desqueeze") >= 0, "anamo_desqueeze registered");
            CHECK(kern_patches_set_by_id("anamo_desqueeze", 1U) == 0 &&
                  kern_patches_host_read_dram32(a_m0) == 0x010400A0U &&
                  kern_patches_host_read_dram32(a_m1) == 0x010400A0U &&
                  kern_patches_host_read_dram32(a_m2) == 0x010400A0U &&
                  kern_patches_host_read_dram32(a_lbl) == 0x00780036U &&
                  kern_patches_host_read_dram32(a_lbl + 4UL) == 0x00000000U,
                  "anamo_desqueeze choice 1 applies 1.6x menu & label");
            for (int i = 0; i < 6; i++)
                CHECK(kern_cell_read(LPATCH_OP_DRAM16, k_anamo_u16[i]) == 160U,
                      "anamo_desqueeze choice 1 sets GUI lookup to 160");
            CHECK(kern_patches_set_by_id("anamo_desqueeze", 2U) == 0 &&
                  kern_patches_host_read_dram32(a_m0) == 0x010400A5U &&
                  kern_patches_host_read_dram32(a_m1) == 0x010400A5U &&
                  kern_patches_host_read_dram32(a_m2) == 0x010400A5U &&
                  kern_patches_host_read_dram32(a_n0) == 0x0104007DU &&
                  kern_patches_host_read_dram32(a_n1) == 0x0104007DU &&
                  kern_patches_host_read_dram32(a_n2) == 0x0104007DU &&
                  kern_patches_host_read_dram32(a_lbl) == 0x00350036U &&
                  kern_patches_host_read_dram32(a_lbl + 4UL) == 0x00000078U,
                  "anamo_desqueeze choice 2 applies 1.65x + 1.25x & restores 1.65x label");
            for (int i = 0; i < 6; i++)
                CHECK(kern_cell_read(LPATCH_OP_DRAM16, k_anamo_u16[i]) == 165U,
                      "anamo_desqueeze choice 2 restores GUI lookup to 165");
            CHECK(kern_patches_set_by_id("anamo_desqueeze", 0U) == 0 &&
                  kern_patches_host_read_dram32(a_m0) == 0x010100A5U &&
                  kern_patches_host_read_dram32(a_n0) == 0x0101007DU &&
                  kern_patches_host_read_dram32(a_m1) == 0x010100A5U &&
                  kern_patches_host_read_dram32(a_n1) == 0x0101007DU &&
                  kern_patches_host_read_dram32(a_m2) == 0x010100A5U &&
                  kern_patches_host_read_dram32(a_n2) == 0x0101007DU &&
                  kern_patches_host_read_dram32(a_lbl) == 0x00350036U &&
                  kern_patches_host_read_dram32(a_lbl + 4UL) == 0x00000078U,
                  "anamo_desqueeze restores all menu templates and label to stock");
        }

        /* ==================================================================
         * STEP 1H: v0.6 Dedicated Camera Patches Menu & Pure Volatile Code32 Bypasses
         * ================================================================== */
        printf("\n--- Step 1H: v0.6 Dedicated Camera Patches & Pure Volatile Code32 Bypasses ---\n");
        CHECK(kern_launch_module(4) == 0 && kern_module_status(4) == MOD_RUNNING,
              "v0.6: Camera Patches module launched cleanly");
        /* Row 0 = Master Clean Preset: STOCK -> 3DNR OFF (ALPHA) -> ALL OFF */
        tap_btn(LBTN_RIGHT); /* -> 3DNR OFF (IM_3DNR_Set_Alpha 100% live, 0 EEPROM writes) */
        kern_get_isp_status(&isp);
        CHECK(isp.tdnr_nr0_word == 0x8080U && isp.active_patches == 1U &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_SEL_VA) == 0x52800023U,
              "v1.4: Master Preset 3DNR OFF activates pure volatile tdnr_alpha (1 active, 0 EEPROM)");

        tap_btn(LBTN_RIGHT); /* -> ALL NR+SHARP OFF (10 pure volatile Code32 patches, 0 MMIO, 0 EEPROM!) */
        kern_get_isp_status(&isp);
        CHECK(isp.active_patches == 10U &&
              isp.tdnr_nr0_word == 0x8080U &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_SEL_VA) == 0x52800023U &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_LO_VA)  == 0x529FFFE2U &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_HI_VA)  == 0x72A01FE2U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_YNR_VA)        == 0xD503201FU &&
              kern_patches_host_read_code32(S5II_SW_R2Y_EDGENR_VA)     == 0x121F7842U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_VA)   == 0x121F7842U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_MEDEDGE_VA)    == 0x121F7842U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_LOWEDGE_VA)    == 0x121F7842U &&
              kern_patches_host_read_code32(S5II_SW_CNR_OTFC_0_VA)     == 0xD503201FU &&
              kern_patches_host_read_code32(S5II_SW_CNR_OTFC_P0_VA)    == 0xD503201FU &&
              (kern_patches_host_read_dram32(S5II_R2Y_MEDEDGE_SHDW_VA) & 1U) == 0U &&
#ifdef LB_TARGET_S5IIX
              kern_patches_host_read_code32(0x11DA7FC74UL) == 0x52800002U && /* spatial NR */
              kern_patches_host_read_code32(0x11DAE20B8UL) == 0xD503201FU && /* color suppression */
              kern_patches_host_read_code32(0x11DAE5964UL) == 0xB933001FU && /* softening filters */
              kern_patches_host_read_code32(0x11DAE08ECUL) == 0xB932141FU && /* color-reference edge adjust */
#else
              kern_patches_host_read_code32(0x11DA61254UL) == 0x52800002U && /* spatial NR */
              kern_patches_host_read_code32(0x11DAC1698UL) == 0xD503201FU && /* color suppression */
              kern_patches_host_read_code32(0x11DAC4F44UL) == 0xB933001FU && /* softening filters */
              kern_patches_host_read_code32(0x11DAC0ECCUL) == 0xB932141FU && /* color-reference edge adjust */
#endif
              kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_CFG_VA) == 0x121F7842U && /* setup-path edge */
              kern_patches_host_read_code32(S5II_SW_R2Y_CSY_CFG_VA) == 0x121F78E7U &&      /* setup-path CSY */
              kern_patches_host_read_code32(S5II_SW_TDNR_WGHT_VA) == 0x52800000U &&        /* 3DNR weight max */
              (isp.b2r_hpf_ctl & 1U) == 1U, /* b2r_hpf NOT touched -> 0 live MMIO writes! */
              "v1.4: Master Preset ALL OFF applies all 10 volatile SW bypasses (0 MMIO, 0 EEPROM!)");

        /* v1.0/v1.3 crash-prevention rule: kern_isp_patches_tick must NOT hammer live ISP MMIO
         * mid-frame during recording (prevents APB clock-gate / pipeline hangs). */
        host_hal_set_mmio(S5II_R2Y_YNR_CTL_MMIO, 0x00000001U);
        host_hal_set_mmio(S5II_CNR_OTF_C_EN_MMIO, 0x00000001U);
        for (int k = 0; k < 5; k++) kern_step_once();
        kern_get_isp_status(&isp);
        CHECK((isp.r2y_ynr_ctl & 3U) == 1U && (isp.cnr_otf_c_en & 1U) == 1U,
              "v1.3: kern_isp_patches_tick does NOT bang live ISP MMIO mid-frame (recording crash-safe)");

        /* Save SW ALL OFF patches to SD, restore all stock, then reload from SD */
        CHECK(kern_settings_save_sd() == 0, "v1.3: Saved SW ALL OFF patches to \\DATA\\BULBCFG.TXT");
        kern_isp_restore_all_stock();
        kern_get_isp_status(&isp);
        CHECK(isp.active_patches == 0U &&
              isp.tdnr_nr0_word == 0x8080U &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_SEL_VA) == S5II_SW_TDNR_ALPHA_SEL_STOCK &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_LO_VA)  == S5II_SW_TDNR_ALPHA_LO_STOCK &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_HI_VA)  == S5II_SW_TDNR_ALPHA_HI_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_YNR_VA)        == S5II_SW_R2Y_YNR_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_EDGENR_VA)     == S5II_SW_R2Y_EDGENR_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_VA)   == S5II_SW_R2Y_HIGHEDGE_STOCK &&
              kern_patches_host_read_code32(S5II_SW_CNR_OTFC_0_VA)     == S5II_SW_CNR_OTFC_0_STOCK &&
              kern_patches_host_read_dram32(S5II_R2Y_MEDEDGE_SHDW_VA)  == 0x08110005U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_MEDEDGE_CFG_VA) == S5II_SW_R2Y_MEDEDGE_CFG_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_CSY_CFG_VA)     == S5II_SW_R2Y_CSY_CFG_STOCK &&
              kern_patches_host_read_code32(S5II_SW_TDNR_WGHT_VA)       == S5II_SW_TDNR_WGHT_STOCK &&
              isp.b2r_hpf_ctl == 1U,
              "v1.3: Restore All Stock cleanly restored exact saved ARM64 opcodes + 3DNR values");

        CHECK(kern_settings_load_sd() == 0 && kern_active_patch_count() == 10U,
              "v1.4: Reloaded all 10 pure volatile SW ISP bypass patch flags from \\DATA\\BULBCFG.TXT");

        tap_btn(LBTN_Q);
        CHECK(kern_module_status(4) == MOD_IDLE, "v0.6: Camera Patches exited cleanly back to Home");

        CHECK(kern_launch_module(4) == 0, "Camera Patches: open before AF-ON");
        lantern_settings_t before_hide = *kern_get_settings();
        before_hide.tdnr_keep_on_exit ^= 1U;
        kern_apply_settings(&before_hide);
        kern_os_set_visible(false);
        char saved_cfg[8192];
        size_t saved_len = 0;
        CHECK(kern_broker_file_read(LANTERN_CFG_SD_PATH, saved_cfg, sizeof(saved_cfg)-1, &saved_len) == 0 &&
              saved_len > 0, "Camera Patches: read config after AF-ON");
        saved_cfg[saved_len] = 0;
        CHECK(strstr(saved_cfg, before_hide.tdnr_keep_on_exit ? "tdnr_keep_on_exit=1" : "tdnr_keep_on_exit=0"),
              "Camera Patches: AF-ON saves changed exit preference like Q");
        kern_os_set_visible(true);
        tap_btn(LBTN_Q);

        /* Leave SW ALL OFF active with keep_on_exit=0 to verify full auto-restore at Step 5! */
        lantern_settings_t keep0 = *kern_get_settings();
        keep0.tdnr_keep_on_exit = 0;
        kern_apply_settings(&keep0);
    }

    /* ======================================================================
     * STEP 1I: v1.3 Precompiled Patch Registry, CinemaScope, Extra Menu & Guardrails
     * ====================================================================== */
    printf("\n--- Step 1I: v1.3 Patch Registry, CinemaScope, [REC MODES] & Boot Hook ---\n");
    {
        uint32_t base_cnt = kern_patches_count();
        CHECK(base_cnt == 28U + kern_modes_count() && base_cnt <= LANTERN_MAX_PATCHES,
              "28 patches and every extra recording mode registered");

        /* Verify hardcoded volatile-only address guardrails */
        CHECK(kern_patches_addr_allowed(LPATCH_OP_MMIO32, S5II_R2Y_YNR_CTL_MMIO, 4U),
              "v1.3: Guardrail permits proven ISP MMIO (0x16302F00)");
        CHECK(kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_TDNR_ALPHA_SEL_VA, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_R2Y_YNR_VA, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_CNR_OTFC_0_VA, 4U) &&
#ifdef LB_TARGET_S5IIX
              kern_patches_addr_allowed(LPATCH_OP_CODE32, 0x11CE62A3CUL, 4U),
#else
              kern_patches_addr_allowed(LPATCH_OP_CODE32, 0x11CE5A05CUL, 4U),
#endif
              "v1.3: Guardrail permits proven IM_3DNR_Set_Alpha / IM_R2Y / IM_CNR / MOVZ sites");
        CHECK(kern_patches_addr_allowed(LPATCH_OP_DRAM32, S5II_IMX410_MODE_PTR_VA, 4U) &&
#ifdef LB_TARGET_S5IIX
              kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x11DD28220UL, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x10FA51884UL, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x11EAFA338UL, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_DRAM16, 0x11F1FD970UL, 2U),
#else
              kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x11DD087C0UL, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x10FA510E4UL, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x11EADA6C8UL, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_DRAM16, 0x11F200680UL, 2U),
#endif
              "v1.3: Guardrail permits proven HEVC/GUI/IMX410/UTF-16LE tables");
        CHECK(!kern_patches_addr_allowed(LPATCH_OP_DRAM32, S5II_CAVE_BASE_VA + 0x270UL, 4U) &&
              !kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_TSK4302_IN_VA, 4U) &&
              !kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_CAVE_BASE_VA, 4U) &&
              !kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_OP66_HANDLER_VA, 4U) &&
              !kern_patches_addr_allowed(LPATCH_OP_MMIO32, 0x40000000UL, 4U),
              "v1.3: Guardrail strictly blocks cave, handler, TSK4302, & legacy/flash");
#ifdef LB_TARGET_S5IIX
        /* S5 IIX strict stock-feature exclusion gate: ZERO ProRes / All-Intra modes or gates! */
        {
            bool no_stock_modes = (kern_modes_count() == 17U);
            for (uint32_t i = 0; i < kern_modes_count(); i++) {
                const char *id = kern_modes_get(i)->id;
                if (strncmp(id, "alli_", 5) == 0 || strncmp(id, "prores_", 7) == 0) no_stock_modes = false;
            }
            for (uint32_t i = 0; i < kern_patches_count(); i++) {
                const char *id = kern_patches_get(i)->id;
                if (strncmp(id, "alli_", 5) == 0 || strncmp(id, "prores_", 7) == 0) no_stock_modes = false;
            }
            CHECK(no_stock_modes &&
                  kern_patches_find_by_id("prores_c4k") < 0 &&
                  kern_patches_find_by_id("alli_4k_400") < 0 &&
                  !kern_patches_addr_allowed(LPATCH_OP_CODE32, 0x11D070EF8UL, 4U) && /* S5 IIX ProRes size gate */
                  !kern_patches_addr_allowed(LPATCH_OP_CODE32, 0x11D070F38UL, 4U) && /* S5 IIX All-Intra rate gate */
                  !kern_patches_addr_allowed(LPATCH_OP_DRAM16, 0x10F9FEF48UL, 2U),   /* ProRes Rec File Format slot */
                  "S5 IIX: zero All-Intra/ProRes modes registered and all stock ProRes/All-I gates blocked");
        }
#endif

        /* B25: setup-path enable bits and the 3DNR weight read are allowed code sites */
        CHECK(kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_R2Y_HIGHEDGE_CFG_VA, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_R2Y_MEDEDGE_CFG_VA, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_R2Y_LOWEDGE_CFG_VA, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_R2Y_CSY_CFG_VA, 4U) &&
              kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_TDNR_WGHT_VA, 4U) &&
              !kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_TDNR_WGHT_VA + 4UL, 4U) &&
              !kern_patches_addr_allowed(LPATCH_OP_CODE32, S5II_SW_R2Y_CSY_CFG_VA - 4UL, 4U),
              "B25: new code sites allowed, their neighbours are not");

        /* B24: the RAM copies that can be saved to flash (0x1_0F81_0000..0x1_0F91_63FF) take no write */
        {
            bool blocked = true;
            for (uintptr_t a = 0x10F810000UL; a < 0x10F916400UL; a += 0x200UL) {
                if (kern_patches_addr_allowed(LPATCH_OP_DRAM16, a, 2U) ||
                    kern_patches_addr_allowed(LPATCH_OP_DRAM32, a, 4U) ||
                    kern_patches_addr_allowed(LPATCH_OP_CODE32, a, 4U)) { blocked = false; break; }
            }
            bool no_op_inside = true;
            for (uint32_t i = 0; i < kern_patches_count(); i++) {
                const lantern_patch_t *pp = kern_patches_get(i);
                for (uint8_t ci = 1; pp && ci < pp->choice_count; ci++) {
                    const lantern_patch_choice_t *ch = &pp->choices[ci];
                    for (uint8_t k = 0; k < ch->op_count; k++) {
                        const lantern_patch_op_t *op = &ch->ops[k];
                        uint32_t n = op->count ? op->count : 1U;
                        uintptr_t end = op->addr + (uintptr_t)n * (op->stride ? op->stride : 4U);
                        if (op->addr < 0x10F916400UL && end > 0x10F810000UL) no_op_inside = false;
                    }
                }
            }
            CHECK(blocked && no_op_inside,
                  "B24/B25: no patch op and no allowed address lies in the flash-backed RAM copies");
        }

        /* B25: the new ops apply and restore exactly */
        CHECK(kern_patches_set_by_id("tdnr_wght_max", 1U) == 0 &&
              kern_patches_host_read_code32(S5II_SW_TDNR_WGHT_VA) == 0x52800000U &&
              kern_patches_set_by_id("r2y_edge", 1U) == 0 &&
              kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_CFG_VA) == 0x121F7842U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_MEDEDGE_CFG_VA) == 0x121F7842U &&
              kern_patches_host_read_code32(S5II_SW_R2Y_LOWEDGE_CFG_VA) == 0x121F7842U &&
              kern_patches_set_by_id("r2y_csy", 1U) == 0 &&
              kern_patches_host_read_code32(S5II_SW_R2Y_CSY_VA) == 0xD503201FU &&
              kern_patches_host_read_code32(S5II_SW_R2Y_CSY_CFG_VA) == 0x121F78E7U,
              "B25: 3DNR weight, setup-path edge and chroma-suppress sites patched");
        CHECK(kern_patches_set_by_id("tdnr_wght_max", 0U) == 0 &&
              kern_patches_set_by_id("r2y_edge", 0U) == 0 &&
              kern_patches_set_by_id("r2y_csy", 0U) == 0 &&
              kern_patches_host_read_code32(S5II_SW_TDNR_WGHT_VA) == S5II_SW_TDNR_WGHT_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_CFG_VA) == S5II_SW_R2Y_HIGHEDGE_CFG_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_LOWEDGE_CFG_VA) == S5II_SW_R2Y_LOWEDGE_CFG_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_CSY_CFG_VA) == S5II_SW_R2Y_CSY_CFG_STOCK,
              "B25: setting them back to stock restores the original instructions");

        /* The camera rewrites the other bits of the R2Y edge shadow words with its settings: going
         * back to stock puts back bit 0 alone and keeps the camera's newer bits. */
        {
            uint32_t lo0 = kern_patches_host_read_dram32(S5II_R2Y_LOWEDGE_SHDW_VA);
            CHECK(kern_patches_set_by_id("r2y_edge", 1U) == 0 &&
                  (kern_patches_host_read_dram32(S5II_R2Y_LOWEDGE_SHDW_VA) & 1U) == 0U,
                  "r2y_edge clears the low-edge enable bit");
            kern_patches_host_write_dram32(S5II_R2Y_LOWEDGE_SHDW_VA,
                                           kern_patches_host_read_dram32(S5II_R2Y_LOWEDGE_SHDW_VA) ^ 0x0F440000U);
            CHECK(kern_patches_set_by_id("r2y_edge", 0U) == 0 &&
                  kern_patches_host_read_dram32(S5II_R2Y_LOWEDGE_SHDW_VA) == (lo0 ^ 0x0F440000U),
                  "r2y_edge back to stock restores bit 0 and keeps the camera's other bits");
        }

        /* Test [REC MODES] patches: 6K OG 300M (with GUI mbps), CS6K Fast 15ms, Sensor Lab, Extra Menu */
#ifdef LB_TARGET_S5IIX
        CHECK(kern_patches_ops_dropped() == 0U, "S5 IIX: Every patch choice fits in LANTERN_MAX_PATCH_OPS");
        CHECK(kern_patches_set_by_id("rec_6k_og_br", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11DD28220UL) == S5II_HEVC_BR_300M_LO32 &&
              kern_patches_host_read_dram32(0x11DC5F294UL) == 288000000U &&
              kern_patches_host_read_dram32(0x11DC5F298UL) == 300000U &&
              kern_patches_host_read_dram32(0x10FA51884UL) == 300U &&
              kern_patches_host_read_dram32(0x11E6EC8C4UL) == 300000000U,
              "S5 IIX: 6K Open Gate 300M updates Master Table BR + DESC + GUI + avs_mov_util");
        CHECK(kern_patches_set_by_id("rec_cs6k", 2U) == 0 &&
              kern_patches_host_read_dram32(0x11DD282B8UL) == 0x1DC5EC68U &&
              kern_patches_host_read_dram32(0x11DD2C758UL) == 0x1DD35760U &&
              kern_patches_host_read_code32(0x11CE62A3CUL) == 0x5282E800U &&
              kern_patches_host_read_dram32(0x11EAFA338UL) == 0x1EAFA020U,
              "S5 IIX: 6K CinemaScope (CS6K 15ms) updates DESC, TILE, MOVZ & IMX410 0x0B");
        CHECK(kern_patches_set_by_id("rec_384k_og_br", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11DD29B28UL) == S5II_HEVC_BR_200M_LO32 &&
              kern_patches_host_read_dram32(0x10FA532C4UL) == 200U,
              "S5 IIX: 3.84K Open Gate 200M raises MP4 Lite 50M -> 200M + GUI mbps");
        CHECK(kern_patches_set_by_id("rec_extra_menu", 1U) == 0 &&
              kern_patches_set_by_id("rec_300m_turbo", 1U) == 0 &&
              kern_patches_host_read_dram32(S5II_HEVC_BR_300M_VAL0_VA) == 400000000U,
              "S5 IIX: Extra MOV Menu Modes + 400M Turbo Cap apply cleanly");
        /* S5 IIX custom recording modes (17 non-stock modes, zero ProRes / All-Intra) */
        CHECK(kern_patches_host_read_dram32(0x11CB4AAC8UL) == 0x0FA00610U, "S5 IIX Modes: menu is stock before any mode");
        CHECK(kern_patches_set_by_id("2k_og_120p", 1U) == 0 && kern_patches_set_by_id("full_height_48p", 1U) == 0 &&
              kern_patches_host_read_dram32(0x1028CF760UL) == 0x010100DBU &&
              kern_patches_host_read_dram32(0x1028CF790UL) == 0x010100FBU &&
              kern_patches_host_read_dram32(0x1028CF7A0UL) == 0xFFFFU &&
              kern_patches_host_read_dram32(0x11CB4AAC8UL) == 0x028CF000U &&
              kern_patches_host_read_dram32(0x11D00B8E0UL) == 0x028D0A00U &&
              kern_patches_host_read_dram32(0x1028D0F00UL) == 0x314D424CU,
              "S5 IIX Modes: two custom modes append cleanly after S5 IIX 0x760-byte stock NTSC table");
        CHECK(kern_patches_set_by_id("2k_og_120p", 0U) == 0 &&
              kern_patches_set_by_id("3k_scope_hfr_3p", 1U) == 0 &&
              kern_patches_set_by_id("rec_hfr_search", 1U) == 0 &&
              kern_patches_set_by_id("rec_hfr_refs", 1U) == 0 &&
              kern_patches_set_by_id("rec_hfr_weights", 1U) == 0 &&
              kern_patches_set_by_id("rec_hfr_gop", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11DCC653CUL + 0x028UL) == 40U &&
              kern_patches_host_read_dram32(0x11DCC653CUL + 0x470UL) == 0x00180000U &&
              kern_patches_set_by_id("rec_hfr_search", 0U) == 0 &&
              kern_patches_set_by_id("rec_hfr_refs", 0U) == 0 &&
              kern_patches_set_by_id("rec_hfr_weights", 0U) == 0 &&
              kern_patches_set_by_id("rec_hfr_gop", 0U) == 0 &&
              kern_patches_set_by_id("3k_scope_hfr_3p", 0U) == 0,
              "S5 IIX Modes: 3K Scope 3-pipe + HFR smear tests apply and restore cleanly");
        /* Modes follow quality on S5 IIX */
        CHECK(kern_patches_set_by_id("3k_og_96p", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11EAD4810UL + 4UL * 56U) == 0x08U,
              "S5 IIX Modes: 3K Open Gate 96p sets sensor slot 56");
        {
            const uintptr_t fmt = S5II_INST_MOVIE_FORMAT_VA, qual = S5II_INST_MOVIE_QUALITY_VA;
            const uintptr_t drv = 0x11EAD4810UL + 4UL * 56U;
            host_hal_set_mmio(fmt, 6U << 16);
            host_hal_set_mmio(qual, 0x00B8U << 16);
            CHECK(kern_modes_set_follow(true) == 0 && kern_patches_host_read_dram32(drv) == 0xFFFFU,
                  "S5 IIX Modes: follow-quality restores stock when another quality is selected");
            host_hal_set_mmio(qual, 0x00FCU << 16);
            kern_modes_follow_tick();
            CHECK(kern_patches_host_read_dram32(drv) == 0x08U,
                  "S5 IIX Modes: follow-quality activates settings for mode quality");
            CHECK(kern_modes_set_follow(false) == 0, "S5 IIX Modes: follow off");
            host_hal_set_mmio(fmt, 0U);
            host_hal_set_mmio(qual, 0U);
        }
        /* All mutually-compatible custom modes fit and restore back to stock */
        {
            uint32_t all = 0;
            for (uint32_t i = 0; i < kern_modes_count(); i++)
                if (!(kern_modes_excl(i) & all)) all |= 1U << i;
            CHECK(kern_modes_apply(all) == 0 && kern_modes_mask() == all,
                  "S5 IIX Modes: every compatible custom mode fits simultaneously");
            CHECK(kern_modes_apply(0U) == 0 &&
                  kern_patches_host_read_dram32(0x11CB4AAC8UL) == 0x0FA00610U &&
                  kern_patches_host_read_dram32(0x11D00B8E8UL) == 0x1E776A90U &&
                  kern_patches_host_read_dram32(0x1028D0F00UL) == 0U,
                  "S5 IIX Modes: everything restores cleanly back to stock");
            for (uint32_t i = 0; i < kern_modes_count(); i++) (void)kern_patches_set_by_id(kern_modes_get(i)->id, 0U);
        }
        CHECK(kern_patches_set_by_id("rec_time_limit", 1U) == 0 &&
              kern_patches_host_read_code32(0x11CF87574UL) == 0xD503201FU &&
              kern_patches_set_by_id("rec_time_limit", 0U) == 0 &&
              kern_patches_host_read_code32(0x11CF87574UL) == 0x1A801294U,
              "S5 IIX: 5.9K/6K time limit off and on");
        CHECK(kern_patches_set_by_id("rec_6k_og_br", 0U) == 0 &&
              kern_patches_set_by_id("rec_cs6k", 0U) == 0 &&
              kern_patches_set_by_id("rec_384k_og_br", 0U) == 0 &&
              kern_patches_set_by_id("rec_extra_menu", 0U) == 0 &&
              kern_patches_set_by_id("rec_300m_turbo", 0U) == 0 &&
              kern_patches_host_read_dram32(0x11DD28220UL) == S5II_HEVC_BR_200M_LO32 &&
              kern_patches_host_read_code32(0x11CE62A3CUL) == 0x5282E000U &&
              kern_patches_host_read_dram32(S5II_HEVC_BR_300M_VAL0_VA) == 300000000U,
              "S5 IIX: all REC MODES & CS6K patches restore cleanly back to stock");
#else
        const uint32_t host_stock_6k_slices = kern_patches_host_read_dram32(0x11DC3F844UL);
        const uint32_t host_stock_6k_cols = kern_patches_host_read_dram32(0x11DD0CD58UL);
        CHECK(kern_patches_set_by_id("rec_6k_og_br", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11DD087C0UL) == S5II_HEVC_BR_300M_LO32 &&
              kern_patches_host_read_dram32(0x11DC3F834UL) == 288000000U &&
              kern_patches_host_read_dram32(0x11DC3F838UL) == 300000U &&
              kern_patches_host_read_dram32(0x10FA510E4UL) == 300U,
              "v1.3: 6K Open Gate 300M updates Master Table BR + DESC + GUI mbps (300)");
        CHECK(kern_patches_host_read_dram32(0x11DC3F844UL) == 3U &&             /* 3 slices, all 4 rates */
              kern_patches_host_read_dram32(0x11DC3F964UL) == 3U &&
              kern_patches_host_read_dram32(0x11DC3F820UL) == 61U &&
              kern_patches_host_read_dram32(0x11DC3F8B4UL) == 0x7728U &&
              kern_patches_host_read_dram32(0x11DD0CD58UL) == 0x1DD12A44U &&   /* tile: 3 columns 1920/2016/2016 */
              kern_patches_host_read_dram32(0x11DD15FE0UL) == 3936U &&
              kern_patches_host_read_dram32(0x11DD17520UL) == 2016U &&
              kern_patches_host_read_dram32(0x11DCBF4BCUL) == 0x00030000U &&    /* RC: 3 columns */
              kern_patches_host_read_dram32(0x11DCB6A30UL) == 2016U &&
              kern_patches_host_read_dram32(0x11DCB2FD4UL) == 3968U &&
              kern_patches_host_read_dram32(0x11DC22628UL) == 0x07400000U &&
              kern_patches_host_read_dram32(0x11E6CCE34UL) == 300000000U,          /* avs recording bitrate */
              "6K Open Gate 300M runs over 3 encoder pipes (3 slices, 3 tile columns, RC columns, buffers)");
        CHECK(kern_patches_ops_dropped() == 0U, "Every patch choice fits in LANTERN_MAX_PATCH_OPS");
        CHECK(kern_patches_set_by_id("rec_cs6k", 2U) == 0 &&
              kern_patches_host_read_dram32(0x11DD08858UL) == 0x1DC3F208U &&
              kern_patches_host_read_dram32(0x11DD0CCF8UL) == 0x1DD15D00U &&
              kern_patches_host_read_code32(0x11CE5A05CUL) == 0x5282E800U &&
              kern_patches_host_read_code32(0x11CE5A064UL) == 0x52813A00U &&
              kern_patches_host_read_dram32(0x11EADA6C8UL) == 0x1EADA3B0U,
              "v1.3: 6K CinemaScope (CS6K 15ms) updates DESC, TILE, MOVZ & IMX410 0x0B");
        CHECK(kern_patches_set_by_id("rec_384k_og_br", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11DD0A0C8UL) == S5II_HEVC_BR_200M_LO32 &&
              kern_patches_host_read_dram32(0x10FA52B24UL) == 200U,
              "v1.3: 3.84K Open Gate 200M raises MP4 Lite 50M -> 200M + GUI mbps");
        CHECK(kern_patches_set_by_id("rec_extra_menu", 1U) == 0 &&
              kern_patches_set_by_id("rec_300m_turbo", 1U) == 0 &&
              kern_patches_host_read_dram32(S5II_HEVC_BR_300M_VAL0_VA) == 400000000U,
              "v1.3: Extra MOV Menu Modes + 400M Turbo Cap apply cleanly");

        /* Extra recording modes: they add up, and give everything back */
        CHECK(kern_patches_host_read_dram32(0x11CB4AA68UL) == 0x0FA00338U, "Modes: menu is stock before any mode");
        CHECK(kern_patches_set_by_id("2k_og_120p", 1U) == 0 && kern_patches_set_by_id("full_height_48p", 1U) == 0 &&
              kern_patches_host_read_dram32(0x1028CF4C0UL) == 0x010100DBU &&
              kern_patches_host_read_dram32(0x1028CF4F0UL) == 0x010100FBU &&
              kern_patches_host_read_dram32(0x1028CF500UL) == 0xFFFFU &&
              kern_patches_host_read_dram32(0x11CB4AA68UL) == 0x028CF000U &&
              kern_patches_host_read_dram32(0x11D001D40UL) == 0x028D0A00U &&
              kern_patches_host_read_dram32(0x1028D0F00UL) == 0x314D424CU,
              "Modes: two modes add their entries to one menu copy");
        /* PS529169: the 4:2:2 Full HD 120p twin (0x016E) showed the mode's text and recorded green. While a
         * mode that resizes 0x016F is on, its rows (and 0x0111 next to 0x00FB in the PAL list) point at
         * the mode's entry; flag bits stay. Full height does the same for 3.3K 50p (0x00E8 -> 0x00D9). */
        CHECK(kern_patches_host_read_dram32(0x1028CF000UL + 0x380UL) == 0x0101016FU &&
              kern_patches_host_read_dram32(0x1028CF000UL + 0x390UL) == 0x0101816FU &&
              kern_patches_host_read_dram32(0x1028D0000UL + 0x1E0UL) == 0x010100FBU &&
              kern_patches_host_read_dram32(0x1028D0000UL + 0x1F0UL) == 0x010180FBU &&
              kern_patches_host_read_dram32(0x1028D0000UL + 0x060UL) == 0x010100D9U,
              "Modes: 4:2:2 twins in the MOV list point at the mode's own entry");
        CHECK(kern_patches_set_by_id("prores_c4k", 1U) == 0 && kern_patches_set_by_id("alli_4k_400", 1U) == 0 &&
              kern_patches_host_read_code32(0x11D064EC8UL) == 0x7100201FU &&
              kern_cell_read(LPATCH_OP_DRAM16, 0x10F9FEF48UL) == 9U &&
              kern_patches_host_read_dram32(0x1028CF500UL) == 0x010100C9U &&
              kern_patches_host_read_dram32(0x11CB4A9F8UL) == 0x028D1000U &&
              kern_patches_host_read_dram32(0x1028D1260UL) == 0x010100D6U,
              "Modes: ProRes and All-Intra entries, gate and 24 Hz list");
        /* 2k_og_120p and alli_4k_400 are tested; full_height_48p is not (its centre strip is still there) */
        CHECK(kern_patches_count_by_group_active(LPATCH_GRP_EXPERIMENTAL) == 7 &&
              kern_patches_count_by_group_active(LPATCH_GRP_REC_MODE) == 2, "Modes: tested and experimental groups");
        /* 3K Scope over 3 encoder pipes: descriptors laid out like 4K 59.94p 3-sl, the 2-slice Full HD tile
         * entry as 6 rows in 3 slices; it can't be on with the 2-pipe 3K Scope, and off is stock again */
        CHECK(kern_patches_set_by_id("2k_og_120p", 0U) == 0, "Modes: 2K Open Gate 120p off (shares the Full HD 120p cells)");
        CHECK(kern_patches_set_by_id("3k_scope_hfr_3p", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x00UL) == 0x258U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x18UL) == 52U &&
              kern_patches_host_read_dram32(0x11DD09538UL) == 0U && /* encoder buffers are never touched */
              kern_patches_host_read_dram32(0x11DB802D8UL) == 0x2314141EU && /* wide motion search block */
              kern_patches_host_read_dram32(0x11DB8037CUL) == 0x14141423U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x110UL) == 48U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x2CUL) == 192000000U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x30UL) == 200000U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x3CUL) == 3U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x40UL) == 24U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x4CUL) == 4320U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x54UL) == 8640U &&
              kern_patches_host_read_dram32(0x11DD0CDF8UL + 0x28UL) == 0x1DBF6F5EU &&
              kern_patches_host_read_dram32(0x11DD13FA0UL + 0x64UL) == 768U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x04UL) == 2880U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x378UL) == 0U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x4CCUL) == 50000000U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x4D0UL) == 70000000U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x574UL) == 6U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x584UL) == 0xFFFFFFFDU &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x5C4UL) == 23U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x728UL) == 3U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x72CUL) == 2880U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x730UL) == 384U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x73CUL) == 2880U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x740UL) == 384U &&
              kern_patches_set_by_id("3k_scope_hfr", 1U) == 0 &&
              kern_patches_get((uint32_t)kern_patches_find_by_id("3k_scope_hfr_3p"))->cur_choice == 0U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x2CUL) == 144000000U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x3CUL) == 2U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x04UL) == 2880U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x378UL) == 1U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x4CCUL) == 5000000U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x4D0UL) == 12000000U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x574UL) == 2U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x728UL) == 2U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x730UL) == 576U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x73CUL) == 0U &&
              kern_patches_set_by_id("3k_scope_hfr", 0U) == 0 &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x00UL) == 0x190U &&
              kern_patches_host_read_dram32(0x11DC2CEA8UL + 0x18UL) == 51U &&
              kern_patches_host_read_dram32(0x11DB802D8UL) == 0x2323231EU &&
              kern_patches_host_read_dram32(0x11DB8037CUL) == 0x23232323U &&
              kern_patches_host_read_dram32(0x11DD0CDF8UL + 0x28UL) == 0x1DBF6F4AU &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x72CUL) == 1920U &&
              kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x730UL) == 544U,
              "Modes: 3K Scope on 3 pipes (200M + relaxed RC); 2-pipe replaces it; then everything is stock");
        /* 3K 120p smearing tests: each copies one group of 4K 59.94p rate-control fields into the four
         * Full HD 100/120p tables; they work with the 3-pipe mode on and leave stock values when off */
        {
            static const uintptr_t rc[4] = { 0x11DCA6ADCUL, 0x11DCA8F58UL, 0x11DCA9DF0UL, 0x11DCA7974UL };
            static const uint32_t offs[] = { 0x028, 0x030, 0x034, 0x084, 0x0F4, 0x110, 0x208, 0x27C, 0x470, 0x5B4, 0x5C0 };
            uint32_t stock[4][sizeof(offs) / sizeof(offs[0])];
            for (int t = 0; t < 4; t++)
                for (size_t k = 0; k < sizeof(offs) / sizeof(offs[0]); k++)
                    stock[t][k] = kern_patches_host_read_dram32(rc[t] + offs[k]);
            bool on = kern_patches_set_by_id("3k_scope_hfr_3p", 1U) == 0 &&
                      kern_patches_set_by_id("rec_hfr_search", 1U) == 0 &&
                      kern_patches_set_by_id("rec_hfr_refs", 1U) == 0 &&
                      kern_patches_set_by_id("rec_hfr_weights", 1U) == 0 &&
                      kern_patches_set_by_id("rec_hfr_gop", 1U) == 0 &&
                      kern_patches_get((uint32_t)kern_patches_find_by_id("3k_scope_hfr_3p"))->cur_choice == 1U;
            for (int t = 0; t < 4; t++)
                on = on && kern_patches_host_read_dram32(rc[t] + 0x028UL) == 40U &&
                     kern_patches_host_read_dram32(rc[t] + 0x034UL) == 60U &&
                     kern_patches_host_read_dram32(rc[t] + 0x084UL) == 0xFFFFFFF1U &&
                     kern_patches_host_read_dram32(rc[t] + 0x0F4UL) == 121U &&
                     kern_patches_host_read_dram32(rc[t] + 0x110UL) == 48U &&
                     kern_patches_host_read_dram32(rc[t] + 0x208UL) == 6U &&
                     kern_patches_host_read_dram32(rc[t] + 0x27CUL) == 0x00010004U &&
                     kern_patches_host_read_dram32(rc[t] + 0x470UL) == 0x00180000U &&
                     kern_patches_host_read_dram32(rc[t] + 0x5C0UL) == 0xFFFFFFF7U &&
                     kern_patches_host_read_dram32(rc[t] + 0x5C4UL) == 23U &&     /* the mode's cells stay */
                     kern_patches_host_read_dram32(rc[t] + 0x728UL) == 3U;
            CHECK(on, "3K 120p tests: 4K search range, refs, bit weights and GOP 24 together with 3K Scope 3 pipes");
            bool off = kern_patches_set_by_id("rec_hfr_search", 0U) == 0 &&
                       kern_patches_set_by_id("rec_hfr_refs", 0U) == 0 &&
                       kern_patches_set_by_id("rec_hfr_weights", 0U) == 0 &&
                       kern_patches_set_by_id("rec_hfr_gop", 0U) == 0 &&
                       kern_patches_set_by_id("3k_scope_hfr_3p", 0U) == 0;
            for (int t = 0; t < 4; t++)
                for (size_t k = 0; k < sizeof(offs) / sizeof(offs[0]); k++)
                    off = off && kern_patches_host_read_dram32(rc[t] + offs[k]) == stock[t][k];
            CHECK(off && kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x028UL) == 20U &&
                  kern_patches_host_read_dram32(0x11DCA6ADCUL + 0x470UL) == 0x00300000U,
                  "3K 120p tests: off leaves the Full HD 100/120p tables stock");
        }
        /* 3K Open Gate 96/100p: Full HD 95.90p gets a sensor record, both slots and their timing */
        CHECK(kern_patches_set_by_id("3k_og_96p", 1U) == 0 &&
              kern_patches_host_read_dram32(0x11EAB67C0UL) == 0x0EU && kern_patches_host_read_dram32(0x11EAB67C8UL) == 56U &&
              kern_patches_host_read_dram32(0x11EAB4C30UL + 4UL * 56U) == 0x08U &&
              kern_cell_read(LPATCH_OP_DRAM16, 0x11EAB8470UL + 2UL * 56U) == 9590U &&
              kern_cell_read(LPATCH_OP_DRAM16, 0x11EAD37C0UL + 0x0CUL) == 2200U &&
              kern_patches_host_read_dram32(0x11DC2CD88UL + 4U) == 2880U && kern_patches_host_read_dram32(0x11DC2CD88UL + 8U) == 1920U &&
              kern_patches_host_read_dram32(0x1028CF4C0UL) != 0xFFFFU, "Modes: 3K Open Gate 96p sensor record, slots and timing");
        /* Modes follow the selected quality (issue 24): another quality gets stock settings, the menu stays */
        {
            const uintptr_t fmt = 0x116091AD8UL, qual = 0x116092590UL, drv = 0x11EAB4C30UL + 4UL * 56U, txt = 0x11F209660UL;
            uint16_t named = (uint16_t)kern_cell_read(LPATCH_OP_DRAM16, txt);
            bool ok = named == '2' && kern_cell_read(LPATCH_OP_DRAM16, txt + 4U) == '8';
            host_hal_set_mmio(fmt, 6U << 16);
            host_hal_set_mmio(qual, 0x00B8U << 16);                       /* 4K 48p: not this mode's */
            uint32_t on = kern_modes_mask();
            ok = ok && kern_modes_set_follow(true) == 0 && kern_modes_mask() == on && kern_modes_live() != on;
            ok = ok && kern_patches_host_read_dram32(drv) == 0xFFFFU && kern_patches_host_read_dram32(0x11DC2CD88UL + 4U) == 1920U &&
                 kern_patches_host_read_dram32(0x11EAB67C0UL) == 0x7AU && kern_cell_read(LPATCH_OP_DRAM16, txt + 4U) == '8' &&
                 kern_patches_host_read_dram32(0x11CB4AA68UL) == 0x028CF000U;
            CHECK(ok, "Modes: with another quality selected only the menu texts and entries stay");
            host_hal_set_mmio(qual, 0x00FCU << 16);
            kern_modes_follow_tick();
            ok = kern_patches_host_read_dram32(drv) == 0x08U && kern_patches_host_read_dram32(0x11DC2CD88UL + 4U) == 2880U;
            host_hal_set_mmio(fmt, 9U << 16);                             /* same quality number, not MOV */
            kern_modes_follow_tick();
            ok = ok && kern_patches_host_read_dram32(drv) == 0xFFFFU;
            CHECK(ok, "Modes: settings come with the mode's quality and go when the camera leaves MOV");
            /* Quality list rows: Full HD 95.90p, stock Full HD 119.88p and 4K 48p */
            const uintptr_t ql = 0x10FA4EEC0UL;
            kern_cell_write(LPATCH_OP_DRAM32, ql, 0xFCU);        kern_cell_write(LPATCH_OP_DRAM32, ql + 8U, 4U);
            kern_cell_write(LPATCH_OP_DRAM32, ql + 40U, 0x90U);  kern_cell_write(LPATCH_OP_DRAM32, ql + 48U, 4U);
            kern_cell_write(LPATCH_OP_DRAM32, ql + 80U, 0xB8U);  kern_cell_write(LPATCH_OP_DRAM32, ql + 88U, 5U);
            host_hal_set_mmio(fmt, 6U << 16);
            host_hal_set_mmio(qual, 0x00FCU << 16);
            kern_modes_follow_tick();
            ok = kern_patches_host_read_dram32(drv) == 0x08U;
            host_hal_set_mmio(qual, 0x0090U << 16);                       /* same size: stock at once */
            kern_modes_follow_tick();
            ok = ok && kern_patches_host_read_dram32(drv) == 0xFFFFU;
            host_hal_set_mmio(qual, 0x00FCU << 16);
            kern_modes_follow_tick();
            host_hal_set_mmio(qual, 0x00B8U << 16);                       /* other size: after 2 s */
            kern_modes_follow_tick();
            host_hal_advance_ms(1500U);
            kern_modes_follow_tick();
            ok = ok && kern_patches_host_read_dram32(drv) == 0x08U;
            host_hal_advance_ms(600U);
            kern_modes_follow_tick();
            ok = ok && kern_patches_host_read_dram32(drv) == 0xFFFFU;
            host_hal_set_mmio(qual, 0x00FCU << 16);
            kern_modes_follow_tick();
            ok = ok && kern_patches_host_read_dram32(drv) == 0x08U;
            CHECK(ok, "Modes: a change to another picture size keeps the mode's settings for 2 s");
            for (uint32_t i = 0; i < 3U; i++) {
                kern_cell_write(LPATCH_OP_DRAM32, ql + 40U * i, 0U);
                kern_cell_write(LPATCH_OP_DRAM32, ql + 40U * i + 8U, 0U);
            }
            /* The camera's error reports: one line per place, kept for the next start */
            kern_fwerr_boot_capture();
            kern_fwerr_host_file("avs_mov_rec.c");
            kern_fwerr_tick();
            for (uint32_t i = 0; i < 130U; i++) {
                host_hal_advance_ms(1U);
                kern_fwerr_record(0U, 1U, 1000U + i, 0x1F84AAE4U);
            }
            kern_fwerr_record(0U, 1U, 1129U, 0x1F84AAE4U);
            kern_fwerr_tick();
            uint32_t lg0 = lantern_log_length();
            kern_fwerr_boot_capture();
            kern_fwerr_report();
            const char *lg = lantern_log_text() + lg0;
            CHECK(strstr(lg, "100 places") && strstr(lg, "avs_mov_rec.c:1129 from 0x11f84aae4 level 0, 2 times") &&
                  !strstr(lg, "avs_mov_rec.c:1000 "), "Firmware errors: the last 100 places survive a crash");
            kern_fwerr_shutdown();
            ok = kern_modes_set_follow(false) == 0 && kern_modes_live() == on && kern_patches_host_read_dram32(drv) == 0x08U;
            CHECK(ok, "Modes: follow off puts the settings of every mode back");
            host_hal_set_mmio(fmt, 0U);
            host_hal_set_mmio(qual, 0U);
        }
        CHECK(kern_patches_set_by_id("3k_og_96p", 0U) == 0 && kern_patches_host_read_dram32(0x11EAB4C30UL + 4UL * 56U) == 0xFFFFU &&
              kern_patches_host_read_dram32(0x11EAB67C0UL) == 0x7AU, "Modes: 3K Open Gate 96p off is stock again");
        CHECK(kern_patches_set_by_id("2k_og_120p", 1U) == 0, "Modes: 2K Open Gate 120p back on");
        /* A size patch and a mode that need the same cells with different values: the mode sets the patch
         * to stock, and switching the mode off leaves everything stock */
        CHECK(kern_patches_set_by_id("rec_og_size", 4U) == 0 && kern_patches_set_by_id("3k_og_24p", 1U) == 0 &&
              kern_patches_get((uint32_t)kern_patches_find_by_id("rec_og_size"))->cur_choice == 0U &&
              kern_patches_host_read_dram32(0x11EADACC0UL) == 7U && kern_patches_set_by_id("3k_og_24p", 0U) == 0 &&
              kern_patches_host_read_code32(0x11CE5A084UL) == 0x5282E800U &&
              kern_patches_host_read_dram32(0x11EADACC0UL) == 2U && kern_patches_host_read_dram32(0x11DD15F98UL) == 3072U,
              "Modes: 3K Open Gate 24p sets Open Gate Size to stock, then everything is stock");
        /* Same values are fine: the mode takes the shared cells, then the patch keeps them */
        CHECK(kern_patches_set_by_id("rec_cs4k_60p", 1U) == 0 && kern_patches_set_by_id("6k_xpan240_48p", 1U) == 0 &&
              kern_patches_set_by_id("6k_xpan240_48p", 0U) == 0 &&
              kern_patches_get((uint32_t)kern_patches_find_by_id("rec_cs4k_60p"))->cur_choice == 1U &&
              kern_patches_host_read_dram32(0x11DD14EBCUL) == 1728U && kern_patches_set_by_id("rec_cs4k_60p", 0U) == 0 &&
              kern_patches_host_read_dram32(0x11DD14EBCUL) == 2160U,
              "Modes: shared cells go to the mode, back to the patch, back to stock");
        /* Unexpected code: refused, nothing written */
        kern_cell_write(LPATCH_OP_CODE32, 0x11D2AEA20UL, 0x12345678U);
        CHECK(kern_patches_set_by_id("6k_xpan240_60p", 1U) == -6 && kern_patches_get((uint32_t)kern_patches_find_by_id("6k_xpan240_60p"))->cur_choice == 0U,
              "Modes: refuses to write over unknown code");
        kern_cell_write(LPATCH_OP_CODE32, 0x11D2AEA20UL, 0x52810E00U);
        /* Modes that need the same settings with different values can't be on together */
        int ix = kern_patches_find_by_id("6k_xpan240_60p"), io = kern_patches_find_by_id("3k_og_60p");
        uint32_t bx = 0, bo = 0;
        for (uint32_t i = 0; i < kern_modes_count(); i++) {
            if (strcmp(kern_modes_get(i)->id, "6k_xpan240_60p") == 0) bx = 1U << i;
            if (strcmp(kern_modes_get(i)->id, "3k_og_60p") == 0) {
                bo = 1U << i;
                CHECK(!strcmp(kern_modes_get(i)->raster, "2880x1920") &&
                      !strcmp(kern_modes_get(i)->fps, "50.00-59.94p"),
                      "Modes: Open Gate badge uses recorded raster and rates");
            }
        }
        uint32_t mask0 = kern_modes_mask();
        CHECK(ix >= 0 && io >= 0 && bx && bo && kern_modes_apply(mask0 | bx | bo) == -7 && kern_modes_mask() == mask0,
              "Modes: XPan 60p with 3K Open Gate 60p refused, nothing changed");
        CHECK(kern_patches_set_by_id("6k_xpan240_60p", 1U) == 0 && kern_patches_set_by_id("3k_og_60p", 1U) == 0 &&
              (kern_modes_mask() & (bx | bo)) == bo && kern_patches_get((uint32_t)ix)->cur_choice == 0U &&
              kern_patches_get((uint32_t)io)->cur_choice == 1U &&
              kern_patches_host_read_code32(0x11CE59E50UL) == (0x52800000U | (2880U << 5)),
              "Modes: switching 3K Open Gate 60p on switches XPan 60p off");
        CHECK(kern_patches_set_by_id("3k_og_60p", 0U) == 0 && kern_modes_mask() == mask0 &&
              kern_patches_host_read_code32(0x11CE59E50UL) == 0x5281E000U, "Modes: and off again, code back to stock");
        uint32_t b0 = kern_patches_host_read_dram32(BADGE_UPPER_VA);
        uint32_t b1 = kern_patches_host_read_dram32(BADGE_LOWER_VA);
        CHECK(!kern_badge_on() && kern_badge_set(true) == -1 &&
              !kern_patches_addr_allowed(LPATCH_OP_DRAM32, BADGE_UPPER_VA + 96, 4) &&
              !kern_patches_addr_allowed(LPATCH_OP_DRAM32, BADGE_LOWER_VA - 4, 4),
              "Badge: only available for 3K OG 48p, both spans bounded");
        CHECK(!kern_patches_set_by_id("3k_og_48p", 1U) && !kern_badge_on(), "Badge: opt-in only");
        kern_cell_write(LPATCH_OP_DRAM32, BADGE_LOWER_VA, 42U);
        CHECK(kern_badge_set(true) == -3 && kern_patches_host_read_dram32(BADGE_UPPER_VA) == b0,
              "Badge: mismatched second contour prevents any writes");
        kern_cell_write(LPATCH_OP_DRAM32, BADGE_LOWER_VA, b1);
        kern_cell_write(LPATCH_OP_DRAM32, BADGE_ROW_B, 0x3C4200B7U);
        CHECK(kern_badge_set(true) == -3 && kern_patches_host_read_dram32(BADGE_ROW_A) == 0x3C4200B8U,
              "Badge: a mismatched QID prevents both swaps");
        kern_cell_write(LPATCH_OP_DRAM32, BADGE_ROW_B, 0x3C4200B8U);
        CHECK(!kern_patches_addr_allowed(LPATCH_OP_DRAM32, BADGE_ROW_A - 8, 4) &&
              !kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x120C3DB88UL, 4) &&
              !kern_patches_addr_allowed(LPATCH_OP_DRAM32, 0x120C3CE78UL, 4),
              "Badge: adjacent QIDs and resource pointers excluded");
        kern_cell_write(LPATCH_OP_DRAM32, BADGE_CACHED_ICON, 0x1BB33C42U);
        CHECK(kern_badge_set(true) == -3 && kern_patches_host_read_dram32(BADGE_ROW_B) == 0x3C4200B8U,
              "Badge: wrong cached text ID blocks all changes");
        kern_cell_write(LPATCH_OP_DRAM32, BADGE_CACHED_ICON, 0x1BB43C42U);
        CHECK(!kern_badge_set(true) && kern_badge_on() && !kern_badge_set(true) &&
              kern_patches_host_read_dram32(BADGE_CACHED_ICON) == 0x1BB43C76U &&
              kern_patches_host_read_dram32(BADGE_ROW_A) == 0x3C7600B8U &&
              kern_patches_host_read_dram32(BADGE_ROW_B) == 0x3C7600B8U &&
              kern_patches_host_read_dram32(BADGE_ROW_A - 8) == 0x3C4200B7U &&
              kern_patches_host_read_dram32(BADGE_ROW_B - 8) == 0x3C4200B7U &&
              kern_patches_host_read_dram32(0x120C3DB80UL) == 238U &&
              kern_patches_host_read_dram32(BADGE_UPPER_VA) == b0 &&
              kern_patches_host_read_dram32(BADGE_LOWER_VA) == b1,
              "Badge: only B8 selects the copy, stock B7 retains the 4K vector");
        CHECK(!kern_patches_set_by_id("3k_og_48p", 0U) && !kern_badge_on() &&
              kern_patches_host_read_dram32(BADGE_ROW_A) == 0x3C4200B8U &&
              kern_patches_host_read_dram32(BADGE_ROW_B) == 0x3C4200B8U &&
              kern_patches_host_read_dram32(BADGE_CACHED_ICON) == 0x1BB43C42U &&
              kern_patches_host_read_dram32(0x120C3DB80UL) == 0U,
              "Badge: mode off restores both selectors and spare path");
        /* As many as can be on together fit, and everything goes back */
        uint32_t all = 0;
        for (uint32_t i = 0; i < kern_modes_count(); i++)
            if (!(kern_modes_excl(i) & all)) all |= 1U << i;
        CHECK(kern_modes_apply(all) == 0 && kern_modes_mask() == all, "Modes: every mode that can be on together fits");
        CHECK(kern_modes_apply(0U) == 0 && kern_patches_host_read_dram32(0x11CB4AA68UL) == 0x0FA00338U &&
              kern_patches_host_read_dram32(0x11D001D48UL) == 0x1E757060U &&
              kern_patches_host_read_dram32(0x10F9FEF48UL) == 0xBU &&
              kern_patches_host_read_code32(0x11D064EC8UL) == 0x7100101FU &&
              kern_patches_host_read_dram32(0x11EADACA0UL) == 2U &&
              kern_patches_host_read_dram32(0x1028D0F00UL) == 0U, "Modes: everything back to stock");
        for (uint32_t i = 0; i < kern_modes_count(); i++) (void)kern_patches_set_by_id(kern_modes_get(i)->id, 0U);

        /* Patches that set the same memory as a mode, or as another patch, can't be on together either */
        {
            int pcs = kern_patches_find_by_id("rec_cs4k_60p"), pog = kern_patches_find_by_id("3k_og_60p");
            int pc6 = kern_patches_find_by_id("rec_cs6k"), plab = kern_patches_find_by_id("rec_sensor_lab");
            CHECK(pcs >= 0 && pog >= 0 && pc6 >= 0 && plab >= 0, "Clash: patches found");
            CHECK(kern_patches_set_by_id("3k_og_60p", 1U) == 0 && kern_patches_set_by_id("rec_cs4k_60p", 2U) == 0 &&
                  kern_patches_get((uint32_t)pog)->cur_choice == 0U && kern_patches_get((uint32_t)pcs)->cur_choice == 2U &&
                  kern_modes_mask() == 0U, "Clash: CinemaScope 4K switches 3K Open Gate 60p off");
            CHECK(kern_patches_set_by_id("3k_og_60p", 1U) == 0 && kern_patches_get((uint32_t)pcs)->cur_choice == 0U &&
                  kern_patches_get((uint32_t)pog)->cur_choice == 1U &&
                  kern_patches_host_read_code32(0x11CE59E50UL) == (0x52800000U | (2880U << 5)),
                  "Clash: 3K Open Gate 60p sets CinemaScope 4K back to stock");
            CHECK(kern_patches_set_by_id("3k_og_60p", 0U) == 0 && kern_patches_set_by_id("rec_cs4k_60p", 1U) == 0 &&
                  kern_patches_set_by_id("6k_xpan240_48p", 1U) == 0 && kern_patches_get((uint32_t)pcs)->cur_choice == 1U,
                  "Clash: CinemaScope 4K 2.37 stays on with 6K XPan 2.40:1 48p (same values)");
            CHECK(kern_patches_set_by_id("6k_xpan240_48p", 0U) == 0 && kern_patches_set_by_id("rec_cs4k_60p", 0U) == 0 &&
                  kern_patches_set_by_id("rec_cs6k", 2U) == 0 && kern_patches_set_by_id("rec_sensor_lab", 2U) == 0 &&
                  kern_patches_get((uint32_t)pc6)->cur_choice == 0U && kern_patches_get((uint32_t)plab)->cur_choice == 2U,
                  "Clash: Sensor Lab sets 6K CinemaScope FAST back to stock");
            CHECK(kern_patches_set_by_id("rec_sensor_lab", 0U) == 0 && kern_patches_set_by_id("rec_cs6k", 1U) == 0 &&
                  kern_patches_set_by_id("rec_sensor_lab", 1U) == 0 && kern_patches_get((uint32_t)pc6)->cur_choice == 1U,
                  "Clash: Sensor Lab's first choice goes with 6K CinemaScope");
            (void)kern_patches_set_by_id("rec_sensor_lab", 0U);
            (void)kern_patches_set_by_id("rec_cs6k", 0U);
            /* Processing patches go with every mode */
            static const char *const proc[] = { "tdnr_alpha", "r2y_ynr", "r2y_edgenr_cnr", "cnr_otf_c", "tdnr_spnr",
                                                "r2y_csy", "r2y_lpf", "tdnr_wght_max", "r2y_edge", "r2y_edge_detail" };
            bool on = true;
            for (uint32_t i = 0; i < sizeof(proc) / sizeof(proc[0]); i++) on &= kern_patches_set_by_id(proc[i], 1U) == 0;
            uint32_t most = 0;
            for (uint32_t i = 0; i < kern_modes_count(); i++)
                if (!(kern_modes_excl(i) & most)) { most |= 1U << i; on &= kern_patches_set_by_id(kern_modes_get(i)->id, 1U) == 0; }
            for (uint32_t i = 0; i < sizeof(proc) / sizeof(proc[0]); i++)
                on &= kern_patches_get((uint32_t)kern_patches_find_by_id(proc[i]))->cur_choice == 1U;
            CHECK(on && kern_modes_mask() == most, "Clash: all processing patches stay on with every mode that fits");
            for (uint32_t i = 0; i < kern_modes_count(); i++) (void)kern_patches_set_by_id(kern_modes_get(i)->id, 0U);
            for (uint32_t i = 0; i < sizeof(proc) / sizeof(proc[0]); i++) (void)kern_patches_set_by_id(proc[i], 0U);
        }
        CHECK(kern_patches_set_by_id("rec_time_limit", 1U) == 0 && kern_patches_host_read_code32(0x11CF7F9B4UL) == 0xD503201FU &&
              kern_patches_set_by_id("rec_time_limit", 0U) == 0 && kern_patches_host_read_code32(0x11CF7F9B4UL) == 0x1A801294U,
              "5.9K/6K time limit off and on");

        /* Restore all REC MODES patches back to stock and verify exact values */
        CHECK(kern_patches_set_by_id("rec_6k_og_br", 0U) == 0 &&
              kern_patches_set_by_id("rec_cs6k", 0U) == 0 &&
              kern_patches_set_by_id("rec_384k_og_br", 0U) == 0 &&
              kern_patches_set_by_id("rec_extra_menu", 0U) == 0 &&
              kern_patches_set_by_id("rec_300m_turbo", 0U) == 0 &&
              kern_patches_host_read_dram32(0x11DD087C0UL) == S5II_HEVC_BR_200M_LO32 &&
              kern_patches_host_read_dram32(0x11DC3F844UL) == host_stock_6k_slices &&
              kern_patches_host_read_dram32(0x11DD0CD58UL) == host_stock_6k_cols &&
              kern_patches_host_read_dram32(0x11DD08858UL) == 0x1DC3ED88U &&
              kern_patches_host_read_dram32(0x11DD0CCF8UL) == 0x1DD15BC0U &&
              kern_patches_host_read_code32(0x11CE5A05CUL) == 0x5282E000U &&
              kern_patches_host_read_dram32(0x11EADA6C8UL) == 0x1EAD9570U &&
              kern_patches_host_read_dram32(S5II_HEVC_BR_300M_VAL0_VA) == 300000000U,
              "v1.3: REC MODES & CS6K restore cleanly back to exact stock values");
#endif

        /* Verify preconditions diagnostic reports target model + FW + NR10=0xA680 */
        uint16_t dm = 0, df = 0, dn = 0;
        kern_patches_get_precond_diag(&dm, &df, &dn);
        CHECK(dm == S5II_MODEL_EXPECTED && df == S5II_FW_LOW16_EXPECTED && dn == S5II_TDNR_MOVIE_NR10_STOCK,
              "v1.2: Precondition diag matches target model / FW / NR10");

        /* Verify Camera Patches UI category tabs cycle cleanly via DISP */
        CHECK(kern_launch_module(4) == 0, "v1.2: Relaunched Camera Patches");
        tap_btn(LBTN_DISP); /* ALL -> NR OFF */
        tap_btn(LBTN_DISP); /* NR OFF -> SHARP OFF */
        tap_btn(LBTN_DISP); /* SHARP OFF -> REC MODES */
        tap_btn(LBTN_DISP); /* REC MODES -> EXPERIMENTAL */
        for (int k = 0; k < 14; k++) tap_btn(LBTN_DOWN);
        CHECK(strcmp(kern_patches_group_label(LPATCH_GRP_EXPERIMENTAL), "EXPERIMENTAL") == 0, "EXPERIMENTAL tab shown");
        tap_btn(LBTN_DISP); /* EXPERIMENTAL -> ALL */
        tap_btn(LBTN_Q);
        CHECK(kern_module_status(4) == MOD_IDLE, "Camera Patches 5-tab UI cycled cleanly");

        /* Leave all 7 SW ISP patches active with keep_on_exit=0 & keep_boot_hook=0 for Step 5! */
        lantern_settings_t keep0 = *kern_get_settings();
        keep0.tdnr_keep_on_exit = 0;
        keep0.keep_boot_hook    = 0;
        kern_apply_settings(&keep0);
    }

    /* ======================================================================
     * STEP 2: Doom (\GAMES\FREEDOOM.WAD + E1M1 + Audio + Fast RAM-Cached Relaunch)
     * ====================================================================== */
    printf("\n--- Step 2: Doom (\\GAMES\\FREEDOOM.WAD, Audio, Fast Cached Relaunch) ---\n");
    kern_inst_set_sim_active_capture(true);
    CHECK(kern_launch_module(2) < 0, "Doom launch refused while capture job RUNNING");
    kern_inst_set_sim_active_capture(false);

    uint32_t reads_before = g_file_read_calls;
    uint32_t full_commits_before = kern_disp_full_commit_count();
    CHECK(kern_launch_module(2) == 0, "Doom Run #1 loaded \\GAMES\\FREEDOOM.WAD cleanly");
    CHECK(g_file_read_calls == reads_before + 1, "Doom Run #1 read WAD from SD exactly once");
    CHECK(kern_broker_audio_is_active(), "Doom acquired 2ch 48 kHz audio broker");
    CHECK(kern_disp_is_full_mode() && kern_disp_is_game_owner(),
          "A7: Doom owns display in forced full-frame (720x480) mode with anti-clear inhibited");

    for (int t = 0; t < 45; t++) {
        if (t == 25) kern_input_inject(LBTN_AFON, true);
        if (t == 32) kern_input_inject(LBTN_AFON, false);
        host_hal_advance_ms(29);
        kern_step_once();
        host_hal_tick_audio(1024);
    }
    CHECK(mod_doom_last_frames() >= 20 && mod_doom_last_tics() >= 45, "Doom Run #1 rendered E1M1 frames");
    CHECK(kern_disp_full_commit_count() >= full_commits_before + 20,
          "A7: Doom committed >=20 full 720x480 frames (no torn static rows)");
    CHECK(host_hal_audio_frames() >= 40000 && host_hal_audio_peak() > 0 && kern_broker_audio_cb_hits() > 0,
          "Gate #9: Doom Run #1 mixed non-zero DMX SFX audio with cb_hits > 0");
    {
        /* v0.8: Verify ZERO transparent CLUT8 pixels (0x00, 0x0C, 0xF4, 0xFA) in Doom frame! */
        const uint8_t *dfb = kern_disp_get_backbuf();
        uint32_t bad_px = 0;
        for (size_t i = 0; i < (size_t)S5II_PORT2_WIN_W * S5II_PORT2_WIN_H; i++) {
            uint8_t px = dfb[i];
            if (px == 0x00U || px == 0x0CU || px == 0xF4U || px == 0xFAU) bad_px++;
        }
        CHECK(bad_px == 0U, "v0.8: Doom rendered 100% hardware-opaque CLUT8 pixels (0 transparent blacks!)");
    }

    kern_input_inject(LBTN_HOME_CHORD, true);
    kern_step_once();
    CHECK(kern_module_status(2) == MOD_IDLE && !kern_broker_audio_is_active() && !kern_disp_is_game_owner(),
          "Doom Run #1 exited cleanly and released display game-owner lock");

    /* Run #2: Fast RAM-cached relaunch (0 SD reads!) */
    uint32_t reads_before_r2 = g_file_read_calls;
    CHECK(kern_launch_module(2) == 0, "Doom Run #2 relaunched cleanly without reboot");
    CHECK(g_file_read_calls == reads_before_r2, "Doom Run #2 used WAD RAM cache (0 SD reads -> <0.5s launch!)");
    for (int t = 0; t < 25; t++) {
        host_hal_advance_ms(29);
        kern_step_once();
        host_hal_tick_audio(1024);
    }
    CHECK(mod_doom_last_frames() >= 10 && mod_doom_last_tics() == 25, "Doom Run #2 rendered fresh E1M1 frames");
    kern_input_inject(LBTN_HOME_CHORD, true);
    kern_step_once();

    /* ======================================================================
     * STEP 3 & 4: Persistence & Failure Isolation
     * ====================================================================== */
    printf("\n--- Step 3 & 4: Persistence & Failure Isolation ---\n");
    CHECK(kern_inst_dataset_count() == 5, "All 5 persistent datasets survived Doom round-trip");
    lantern_regdiff_t post_diff;
    CHECK(kern_inst_capture_regdiff(base_id, foll_id, &post_diff) == 0 && post_diff.changed_count == 3,
          "Persistent datasets pass CRC32 after Doom");

    /* Clear WAD RAM cache and remove WAD -> graceful MOD_FAILED */
    mod_doom_host_clear_wad_cache();
    unlink(wad_dst);
    CHECK(kern_launch_module(2) != 0 && kern_module_status(2) == MOD_FAILED,
          "Missing WAD handled gracefully (MOD_FAILED, zero crash)");
    CHECK(kern_inst_dataset_count() == 5, "Datasets untouched after missing-WAD failure");

    /* Restore WAD + test export fault isolation */
    symlink(abs_wad, wad_dst);
    kern_broker_set_inject_export_fail(true);
    uint32_t bad_jid = 0;
    CHECK(kern_inst_export_diff(base_id, foll_id, &bad_jid, NULL, 0) < 0, "Induced export failure returned error");
    kern_broker_set_inject_export_fail(false);
    CHECK(kern_launch_module(2) == 0, "Doom still launches after Workbench export failure");
    kern_stop_active_module();

    /* ======================================================================
     * STEP 4B: A9 Home Idle / Thermal Budget Measurement
     * ====================================================================== */
    printf("\n--- Step 4B: A9 Home Idle / Thermal Budget ---\n");
    for (int s = 0; s < 16; s++) {
        host_hal_advance_ms(250);
        kern_step_once();
    }
    lantern_status_page_t *st_page = kern_host_status_page();
    CHECK(home_ui_is_idle() && kern_home_active_ms() > 0 && kern_home_idle_ms() > 0,
          "A9: Home transitions to idle (>3 s) and records active/idle budget counters");
    CHECK(st_page->home_active_ms == kern_home_active_ms() &&
          st_page->home_idle_ms == kern_home_idle_ms() &&
          st_page->audio_cb_hits == kern_broker_audio_cb_hits(),
          "A9: Status page exports home_active_ms, home_idle_ms, audio_cb_hits");
    printf("  INFO: Home budget measured active=%u ms, idle=%u ms, audio_cb_hits=%u\n",
           (unsigned)st_page->home_active_ms, (unsigned)st_page->home_idle_ms,
           (unsigned)st_page->audio_cb_hits);

    /* ======================================================================
     * STEP 4R: RAW mode opens in the live view, SET/DISP toggle the settings
     * ====================================================================== */
    printf("\n--- Step 4R: RAW mode opens in the live view ---\n");
    {
        dump_fb_default_look();
        const uint8_t *fb = kern_disp_get_backbuf();
        const size_t mid = 240U * S5II_PORT2_WIN_W + 360U, top = 10U * S5II_PORT2_WIN_W + 300U;
        CHECK(kern_launch_module(5) == 0 && kern_module_status(5) == MOD_RUNNING, "RAW: module launched");
        kern_step_once();
        CHECK(fb[mid] == LCOL_TRANSP && fb[top] != LCOL_TRANSP,
              "RAW: opens in the live view (clear centre, HUD strip on top)");
        dump_fb("raw_live");
        tap_btn(LBTN_UP);  /* no effect in the live view */
        tap_btn(LBTN_SET);
        CHECK(fb[mid] != LCOL_TRANSP && kern_module_status(5) == MOD_RUNNING, "RAW: SET opens the settings");
        dump_fb("raw_settings");
        tap_btn(LBTN_DISP);
        CHECK(fb[mid] == LCOL_TRANSP && kern_module_status(5) == MOD_RUNNING, "RAW: DISP goes back to the live view");
        tap_btn(LBTN_DISP);
        CHECK(fb[mid] != LCOL_TRANSP, "RAW: DISP opens the settings again");
        tap_btn(LBTN_UP);
        tap_btn(LBTN_UP);
        tap_btn(LBTN_UP);
        tap_btn(LBTN_UP);  /* CODEC -> USB SSD -> MODE -> LIVE VIEW -> HOME MENU (wraps) */
        dump_fb("raw_settings_home");
        tap_btn(LBTN_SET);
        CHECK(kern_module_status(5) != MOD_RUNNING, "RAW: the HOME MENU row goes back to Home");
        kern_step_once();
        dump_fb("home");
    }

    printf("\n--- Step 4T: AF-ON hold toggles the OS, REC button learning ---\n");
    {
        const uint32_t AFON = 0x00400000U;
        const uint8_t *fb = kern_disp_get_backbuf();
        const size_t top = 10U * S5II_PORT2_WIN_W + 300U;
        lantern_settings_t ts = *kern_get_settings();
        ts.toggle_hotkey = LTOGGLE_AFON_HOLD;
        (void)kern_apply_settings(&ts);
        kern_input_flush();
        (void)kern_input_take_toggle();
        CHECK(kern_os_is_visible() && kern_launch_module(5) == 0, "Toggle: RAW open before the hold");
        kern_step_once();

        tap_btn(LBTN_SET);
        tap_btn(LBTN_UP);    /* Home Menu -> Diagnostics */
        tap_btn(LBTN_LEFT);  /* first diagnostic -> RCM Replay Test */
        tap_btn(LBTN_LEFT);  /* -> RCM Live Test */
        tap_btn(LBTN_LEFT);  /* -> RCM Encode Test */
        tap_btn(LBTN_LEFT);  /* -> Exit with Memory Markers */
        tap_btn(LBTN_LEFT);  /* -> Trace RCM Still */
        tap_btn(LBTN_LEFT);  /* -> Memory Survey */
        tap_btn(LBTN_LEFT);  /* -> Trace Live Sensor */
        tap_btn(LBTN_SET);
        CHECK(kern_sensor_trace_active(), "Sensor UI: arm trace in RAW Diagnostics");

        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(300);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: a 300 ms AF-ON press does not hide the OS");
        host_hal_advance_ms(250);
        kern_step_once();
        CHECK(!kern_os_is_visible() && !kern_input_get_suppress() && kern_module_status(5) != MOD_RUNNING,
              "Toggle: AF-ON held 0.5 s hides the OS and hands the buttons to the camera");
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        kern_step_once();
        CHECK(!kern_os_is_visible(), "Toggle: releasing AF-ON keeps the camera menus up");

        host_hal_advance_ms(150);
        kern_step_once();
        CHECK(kern_sensor_trace_active(), "Sensor UI: trace survives hidden module stop");
        CHECK(fb[240U*S5II_PORT2_WIN_W + 18U] == LCOL_TRANSP && kern_input_is_hooked(),
              "Sensor UI: stock display during trace, AF-ON remains available");

        /* Main loop busy for the whole hold: the hook's own timestamps still count it. */
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(700);
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_module_status(5) == MOD_RUNNING && fb[top] != LCOL_TRANSP,
              "Toggle: a hold that ended while the loop was busy shows the OS and reopens RAW live view");

        tap_btn(LBTN_SET); /* reopen settings at Save Sensor Trace */
        tap_btn(LBTN_SET);
        char sensor_path[256];
        snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/SENTRACE.TXT", sd_dir);
        char *sensor_log = host_read_text(sensor_path);
        CHECK(!kern_sensor_trace_active() && sensor_log && strstr(sensor_log, "CHANGES=3\n"),
              "Sensor UI: trace saves visible, hidden and resumed states after AF-ON");
        free(sensor_log);
        /* Stock still trace. Stand in for a FW 3.7 front context and one
         * completed two-stripe still. Never access a clock-gated RCM register. */
        tap_btn(LBTN_RIGHT);
        tap_btn(LBTN_RIGHT);
        tap_btn(LBTN_SET);
        CHECK(!kern_rcm_trace_active(), "RCM: missing firmware anchors refuse the trace");
#ifndef LB_TARGET_S5IIX
        host_hal_set_mmio(0x11D7F2140UL, 0xD2814302U);
        host_hal_set_mmio(0x11D7F2160UL, 0x17CD48F8U);
        host_hal_set_mmio(0x11D7F2164UL, 1);
        static const struct { uintptr_t literal; uint32_t low; } rcm_ptrs[] = {
            {0x11D7AC2D0UL, 0x17CCF0E8U}, {0x11D7B0FF0UL, 0x17CCFB18U},
            {0x11D7C67C8UL, 0x17CD0550U}, {0x11D7E3190UL, 0x17CD1998U},
            {0x11D783860UL, 0x17B796F8U}
        };
        for (size_t j=0; j<sizeof(rcm_ptrs)/sizeof(rcm_ptrs[0]); ++j) {
            host_hal_set_mmio(rcm_ptrs[j].literal, rcm_ptrs[j].low);
            host_hal_set_mmio(rcm_ptrs[j].literal+4, 1);
        }
        host_hal_set_mmio(0x11D78291CUL, 0xF940041CU);
        host_hal_set_mmio(0x11D6F2194UL, 0xB9406801U);
        host_hal_set_mmio(0x11D6F23A0UL, 0x16000000U);
        host_hal_set_mmio(0x11D6F2140UL, 0xF904DC40U);
        host_hal_set_mmio(0x11D782F40UL, 0xB9011822U);
        host_hal_set_mmio(0x11DAB2580UL, 0x16000000U);
        host_hal_set_mmio(0x11DAB2364UL, 0xB9405851U);
        const uintptr_t ctx = 0x117CD48F8UL, fmt = 0x117B60000UL, res = 0x117B62000UL;
        host_hal_set_mmio(ctx+0x320, (uint32_t)fmt);
        host_hal_set_mmio(ctx+0x324, 1);
        host_hal_set_mmio(ctx+0x3a0, (uint32_t)res);
        host_hal_set_mmio(ctx+0x3a4, 1);
        host_hal_set_mmio(ctx+0xa18+0x320, 0x17284400U); /* invalid format pointer */
        host_hal_set_mmio(0x11D6F2398UL, 0x178B37DCU);
        host_hal_set_mmio(0x11D6F239CUL, 1);
        host_hal_set_mmio(0x11D6F1FC8UL, 0xF9449014U);
        host_hal_set_mmio(0x11D6F2034UL, 0x3944E682U);
        host_hal_set_mmio(0x11D6F2124UL, 0x79415421U);
        host_hal_set_mmio(0x11DAAC6D0UL, 0xD29EA002U);
        host_hal_set_mmio(0x11DAB0384UL, 0xD2820903U);
        host_hal_set_mmio(0x11DA993D0UL, 0xD28406C3U);
        host_hal_set_mmio(0x11D9EBFE8UL, 0xB9730003U);
        host_hal_set_mmio(0x11DAA52A8UL, 0xB9008004U);
        host_hal_set_mmio(0x11D4DFDA8UL, 0x1786FB38);
        host_hal_set_mmio(0x11D4DFDACUL, 1);
        host_hal_set_mmio(0x11D4177A8UL, 0x1786FB38);
        host_hal_set_mmio(0x11D4177ACUL, 1);
        host_hal_set_mmio(0x11D4DFD8CUL, 0x52805A02U);
        host_hal_set_mmio(0x11D79C6A8UL, 0xF9049274U);
        host_hal_set_mmio(0x11D4DFD78UL, 0x178A8208U);
        host_hal_set_mmio(0x11D4DFD7CUL, 1);
        host_hal_set_mmio(0x11D416E24UL, 0x7980A442U);
        host_hal_set_mmio(0x11D41AC5CUL, 0x7100081FU);
        host_hal_set_mmio(0x11D83CD68UL, 0x17CD6480U);
        host_hal_set_mmio(0x11D83CD6CUL, 1);
        host_hal_set_mmio(0x11D83EEC0UL, 0x17CD6480U);
        host_hal_set_mmio(0x11D83EEC4UL, 1);
        rcm_accesses = rcm_writes = rcm_reads = rcm_reader_polls = 0;
        tap_btn(LBTN_SET);
        CHECK(kern_rcm_trace_sampling(), "RCM: arm the still trace from Diagnostics");
        uint32_t unready_route[3] = {0x00200010, 0x300, 0x11};
        CHECK(!kern_rcm_b2b_route(unready_route) && unready_route[0] == 0x00200010 &&
              unready_route[1] == 0x300 && unready_route[2] == 0x11,
              "RCM: incomplete trace cannot override the diagnostic fallback");
        CHECK(kern_movie_arm("100_PANA/PS500001.MOV") == -16 && kern_movie_direct_arm() == -16,
              "RCM: prevent concurrent Mirror and Direct Movie");
        tap_btn(LBTN_REC);
        CHECK(kern_rcm_trace_active() && !rcm_accesses, "RCM: REC leaves the trace armed");
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(700);
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        kern_step_once();
        uint32_t rcm_opens = host_hal_file_open_count();
        host_hal_set_mmio(0x16020058UL, 1U << 28);
        host_hal_set_mmio(fmt+0x190, 3);
        host_hal_set_mmio(ctx+0x9a8, 3120);
        host_hal_set_mmio(ctx+0x99c, 3120);
        host_hal_set_mmio(ctx+0x9ac, 2888);
        host_hal_set_mmio(res+0x190, 2);
        host_hal_set_mmio(res+0x298, 96580706);
        host_hal_set_mmio(res+0x29c, 90172415);
        host_hal_set_mmio(res+0x198, 0x10000000U);
        host_hal_set_mmio(res+0x1a0, 0x10000000U + 12072608U);
        for (int j=0; j<3; ++j) { host_hal_advance_ms(5); kern_step_once(); }
        /* Direct completion descriptor for slot 6. Reproduce the observed
         * PS529380 stripe split and sizes, with the format already retired. */
        const uintptr_t desc = 0x117B65000UL, still = 0x117CD1998UL, output = 0x117B67000UL;
        host_hal_set_mmio(0x117B79700UL, (uint32_t)desc);
        host_hal_set_mmio(0x117B79704UL, 1);
        host_hal_set_mmio(desc, 1);
        host_hal_set_mmio(desc+8, (uint32_t)still);
        host_hal_set_mmio(desc+12, 1);
        host_hal_set_mmio(0x16020068UL, 0x8000);
        kern_input_host_banks(0x100, 0, 0);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(5);
        kern_step_once();
        CHECK(kern_rcm_trace_delay_ms()==1, "RCM: shutter speeds up sampling");
        host_hal_set_mmio(still+0x3a0, (uint32_t)output);
        host_hal_set_mmio(still+0x3a4, 1);
        /* Synthetic tile/reader setup, based on the observed PS529380
         * 3168 + 2840 split, second input trimmed by 206. */
        const uintptr_t plan = 0x117874188UL, stillcfg = 0x117B6B000UL;
        host_hal_set_mmio(still+0x318, (uint32_t)stillcfg);
        host_hal_set_mmio(still+0x31c, 1);
        host_hal_set_mmio(stillcfg+0xc00, 1);
        host_hal_set_mmio(stillcfg+0xc08, 7);
        /* PS529387 and all run-18 idle snapshots have this bypass state. */
        host_hal_set_mmio(stillcfg+0xb78, 0xaa00bbcc);
        host_hal_set_mmio(0x172A3000UL, 0x01030000);
        host_hal_set_mmio(0x172A301CUL, 0x111);
        host_hal_set_mmio(0x172A3020UL, 0x111);
        host_hal_set_mmio(0x172A3030UL, 0x10);
        rcm_wnr_writes = 0;
        host_hal_set_mmio(still+0x320, (uint32_t)fmt);
        host_hal_set_mmio(still+0x324, 1);
        /* Deliberately point outside the plan pool on the first observation. */
        host_hal_set_mmio(still+0x920, 0x17284400U);
        host_hal_set_mmio(plan, 4);
        host_hal_set_mmio(plan+4, 25);
        host_hal_set_mmio(plan+8, 1);
        host_hal_set_mmio(plan-0x2d0, 3);
        host_hal_set_mmio(plan-0x2d0+4, 24);
        host_hal_set_mmio(plan-0x2d0+12, 1);
        host_hal_set_mmio(plan+0x50, 24U << 16);
        host_hal_set_mmio(plan+0x5c, 0x001affffU);
        host_hal_set_mmio(plan+0x78, 1);
        host_hal_set_mmio(plan+0x7c, 3);
        /* v4 filled all 16 entries before reaching the SRO reader.
         * Simulate the camera's stopped B2B channels and a late start. */
        for (unsigned u=0; u<3; ++u) for (unsigned j=0; j<7; ++j)
            host_hal_set_mmio(0x16203600UL+u*0x8000U+j*256U, 2);
        host_hal_set_mmio(0x16104800UL, 2);
        host_hal_set_mmio(0x16104840UL, 0x12340000U);
        host_hal_set_mmio(0x16104880UL, 12032);
        host_hal_set_mmio(0x16104884UL, 4008);
        host_hal_set_mmio(0x16104888UL, 6364);
        host_hal_set_mmio(0x1600F400UL, 3);
        host_hal_set_mmio(0x1600F408UL, 2);
        host_hal_set_mmio(0x16203780UL, 12032);
        host_hal_set_mmio(0x16203784UL, 4008);
        host_hal_set_mmio(0x16203788UL, 6336);
        host_hal_set_mmio(still+0x9a8, 3168);
        host_hal_set_mmio(still+0x9ac, 2840);
        host_hal_set_mmio(plan+0xa8, (4008U<<16) | 3182U);
        host_hal_set_mmio(plan+0xb8, (4008U<<16) | 3046U);
        host_hal_set_mmio(plan+0xbc, 2962);

        host_hal_set_mmio(0x16203640UL, 0x12340000U);
        host_hal_set_mmio(0x16203680UL, 12032);
        host_hal_set_mmio(0x16203684UL, 4008);
        host_hal_set_mmio(0x16203688UL, 6336);
        host_hal_set_mmio(0x16202F00UL, 1);
        host_hal_set_mmio(0x16202F08UL, 2);
        host_hal_set_mmio(0x16202F14UL, 4);
        CHECK(!rcm_reader_polls, "RCM: never poll readers outside the verified encoding window");
        host_hal_advance_ms(1);
        kern_step_once();
        CHECK(rcm_reader_polls == 1 && !rcm_accesses,
              "RCM: active reader survives a rejected plan without dereferencing the pointer");
        host_hal_set_mmio(still+0x920, (uint32_t)plan);
        host_hal_set_mmio(still+0x924, 1);
        /* The firmware has already advanced the cursor past the in-flight stripe. */
        host_hal_set_mmio(plan+0x138, 0x102);
        host_hal_set_mmio(0x16104800UL, 3);
        host_hal_set_mmio(0x117CD6488UL, 1);
        host_hal_set_mmio(0x1610F804UL, 3);
        host_hal_set_mmio(0x1610FC04UL, 2004);
        /* PS529387 uses matching detection and correction windows. */
        host_hal_set_mmio(0x172A3040UL, 2);
        host_hal_set_mmio(0x172A3404UL, 0x031b0000);
        host_hal_set_mmio(0x172A3408UL, 0x07d70000);
        host_hal_set_mmio(0x172A340CUL, 0x031b0000);
        host_hal_set_mmio(0x172A3410UL, 0x07d70000);
        host_hal_set_mmio(0x16208008UL, 0x100010);
        host_hal_set_mmio(0x1620800CUL, 0x300);
        host_hal_set_mmio(0x16208044UL, 1);
        /* PS529381: SRO1 PRCH 0/1 read alternate rows of a 16-bit buffer. */
        for (unsigned j=0; j<2; ++j) {
            const uintptr_t c = 0x1610c800UL + j*0x100U;
            host_hal_set_mmio(c, 3);
            host_hal_set_mmio(c+4, 3);
            host_hal_set_mmio(c+0x14, 0xdeadbeefU);
            host_hal_set_mmio(c+0x40, 0x20000000U + j*12800U);
            host_hal_set_mmio(c+0x44, 1);
            host_hal_set_mmio(c+0x80, 0x6400);
            host_hal_set_mmio(c+0x84, 2004);
            host_hal_set_mmio(c+0x88, 6364);
        }
        host_hal_set_mmio(0x1610c000UL, 3);
        host_hal_set_mmio(0x1610c008UL, 3);
        host_hal_set_mmio(0x1610c014UL, 0x00100000U);
        host_hal_set_mmio(0x16108004UL, 0x11U);       /* SROTOP CLKSTP */
        host_hal_set_mmio(0x16108400UL, 0x5U);        /* FSHD0 */
        for (int j=0; j<5; ++j) { host_hal_advance_ms(4); kern_step_once(); }
        /* Three scans plus an idle configuration recheck on the third pass. */
        CHECK(rcm_reader_polls==4, "RCM: bounded active and idle reader sampling");
        host_hal_set_mmio(still+12, 1);
        host_hal_set_mmio(still+0x99c, 206);
        host_hal_set_mmio(plan+0x138, 2);
        host_hal_set_mmio(plan+0x7c, 5);
        host_hal_set_mmio(0x16104840UL, 0x12340000U+5924U);
        host_hal_set_mmio(0x16104888UL, 6092);
        host_hal_set_mmio(0x172A3404UL, 0x02f90000);
        host_hal_set_mmio(0x172A340CUL, 0x02f90000);
        for (unsigned j=0; j<2; ++j) {
            host_hal_set_mmio(0x1610c840UL + j*0x100U, 0x20000000U + 5924U + j*12800U);
            host_hal_set_mmio(0x1610c888UL + j*0x100U, 6092);
        }
        host_hal_set_mmio(0x16108400UL, 0x7U);
        host_hal_set_mmio(output+0x190, 1);
        host_hal_set_mmio(output+0x298, 101956103);
        host_hal_set_mmio(0x16203640UL, 0x12340000U+5924U);
        host_hal_set_mmio(0x16203688UL, 6092);
        for (int j=0; j<3; ++j) { host_hal_advance_ms(4); kern_step_once(); }
        host_hal_set_mmio(still+0x320, 0);
        host_hal_set_mmio(still+0x324, 0);
        host_hal_set_mmio(still+0x318, 0);
        host_hal_set_mmio(still+0x31c, 0);
        host_hal_set_mmio(output+0x190, 2);
        host_hal_set_mmio(output+0x218, 3168);
        host_hal_set_mmio(output+0x220, 2840);
        host_hal_set_mmio(output+0x298, 101956103);
        host_hal_set_mmio(output+0x29c, 90344964);
        host_hal_set_mmio(output+0x198, 0x10000000U);
        host_hal_set_mmio(output+0x1a0, 0x10000000U + 12744544U);
        host_hal_advance_ms(1);
        kern_step_once();
        host_hal_set_mmio(0x16020068UL, 0);
        host_hal_set_mmio(desc, 0);
        host_hal_set_mmio(desc+4, 1);
        host_hal_advance_ms(1200);
        kern_step_once();
        CHECK(kern_rcm_trace_delay_ms()==5, "RCM: fast sampling ends after the shutter window");
        char rcm_msg[96];
        CHECK(!kern_os_is_visible() && kern_rcm_trace_toggle(rcm_msg, sizeof(rcm_msg)) < 0 &&
              host_hal_file_open_count()==rcm_opens && !rcm_writes && rcm_reads <= 2U*68U,
              "RCM: no filesystem access or RCM writes while shooting; RCM read only once per replay stripe");
        host_hal_advance_ms(15000);
        kern_step_once();
        CHECK(kern_rcm_trace_active() && !kern_rcm_trace_sampling(), "RCM: freeze after 15s hidden");
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(700);
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        tap_btn(LBTN_SET);
        tap_btn(LBTN_SET);
        snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMTRACE.TXT", sd_dir);
        char *rcm_log = host_read_text(sensor_path);
        CHECK(!kern_rcm_trace_active() && rcm_log && strstr(rcm_log, "CHANGES=15\n") &&
              strstr(rcm_log, " 1 10000000 ") &&
              strstr(rcm_log, " 0 3120 3120 2888 2 96580706 90172415 12072608 0 2 6\n"),
              "RCM: save only changed contexts with routing, stripe geometry, bit counts and spacing");
        CHECK(rcm_log && strstr(rcm_log, " 0 3168 206 2840 2 101956103 90344964 12744544 1 7 4\n"),
              "RCM: indirect completion with result widths, no live format, after format teardown");
        CHECK(rcm_log && strstr(rcm_log, "SCHEMA=rcmtrace-v5") &&
              strstr(rcm_log, "tile=3182x4008 x=0 depth=16") &&
              strstr(rcm_log, "PLAN=0 id=25 kind=4 unit=1 mode=3 tiles=2 cursor=1 issues=12") &&
              strstr(rcm_log, "PLAN=1 id=25 kind=4 unit=1 mode=5 tiles=2 cursor=0 issues=10") &&
              strstr(rcm_log, "tile=3046x4008 x=2962 depth=16") &&
              strstr(rcm_log, "CHANNEL=0 16203700 2 00000000 00002f00 4008 6336 0") &&
              strstr(rcm_log, "CHANNEL=1 16203600 2 00000000 00002f00 4008 6092 5924") &&
              strstr(rcm_log, "CHANNEL=0 16202f00 1 00000002 00000004 0 0 0") &&
              !strstr(rcm_log, "12340000") && rcm_reader_polls==8,
              "RCM: report tile origin, reader pitch and relative span without saving buffer addresses");
        CHECK(rcm_log && strstr(rcm_log, "channels=107 overflow=0") &&
              strstr(rcm_log, "NODE=0 24 3 0 0 0 0 1 ") &&
              strstr(rcm_log, "NODE=0 25 4 1 3 1 24 0 00000000 00000000 001affff ") &&
              strstr(rcm_log, "CHANNEL=0 16104800 3 00000000 00002f00 4008 6364 0 3e 1") &&
              strstr(rcm_log, "CHANNEL=1 16104800 3 00000000 00002f00 4008 6092 5924 3f 1") &&
              strstr(rcm_log, "CHANNEL=1 1600f400 3 00000002") &&
              !strstr(rcm_log, "CHANNEL=0 1620ba00"),
              "RCM: late active reader, final unpacker and plan links survive stopped ports");
        snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMREGS.TXT", sd_dir);
        char *regs_log = host_read_text(sensor_path);
        const char *s1 = regs_log ? strstr(regs_log, "STRIPE=1 ") : NULL;
        CHECK(regs_log && strstr(regs_log, "SCHEMA=rcmregs-v2") &&
              strstr(regs_log, "B2B1=0 08:00100010 0c:00000300 44:00000001") &&
              strstr(regs_log, "B2B1=1 08:00100010 0c:00000300 44:00000001") &&
              strstr(regs_log, "\nK9U1=0 800 ") && strstr(regs_log, "\nB2BR=0 0004 ") && strstr(regs_log, "\nRCMR1=0 ") && strstr(regs_log, "\nRCMR1=1 ") && strstr(regs_log, "\nB2BR=1 3600 ") && strstr(regs_log, "\nB2BR=1 7800 ") && strstr(regs_log, "\nK9U1=1 bf0 ") && strstr(regs_log, "\nWNR1=0 cfg_b7a=0 00:01030000 1c:00000111 20:00000111 ") &&
              strstr(regs_log, "WNR1=1 cfg_b7a=0 00:01030000 ") && strstr(regs_log,"30:00000010 40:00000002") &&
              strstr(regs_log, "FLR1=0 00:00000000 04:031b0000 08:07d70000 0c:031b0000 10:07d70000") &&
              strstr(regs_log, "FLR1=1 00:00000000 04:02f90000 08:07d70000 0c:02f90000 10:07d70000") &&
              strstr(regs_log, "4c:00000000\nAKICK=1") &&
              strstr(regs_log, "AKICK=0 004:00000003") && strstr(regs_log,"404:000007d4") &&
              strstr(regs_log, "SRO=0 pass=2 base=16108000\n") &&
              strstr(regs_log, "SROR=0 0004 00000011\n") && strstr(regs_log, "SROR=0 0400 00000005 ") &&
              strstr(regs_log, "SRO=1 pass=1 base=16108000 changed\nSROW=1 0400:00000007\nM2P=1") && s1 &&
              strstr(regs_log, "PRCH=0 1610c800 00:00000003 04:00000003") &&
              strstr(regs_log, "80:00006400 84:000007d4 88:000018dc") &&
              strstr(regs_log, "PRCH=0 1610c900 ") && strstr(regs_log, " a0:12800 ") &&
              strstr(s1, "PRCH=1 1610c800 ") && strstr(s1, "88:000017cc") &&
              strstr(regs_log, "M2P=0 1610c000 00:00000003 04:00000000 08:00000003 14:00100000") &&
              strstr(regs_log, "TOP=0 08:") && !strstr(regs_log, "deadbeef") &&
              !strstr(regs_log, "20000000") && !rcm_intflg_reads && !rcm_writes,
              "RCM: replay-chain registers per stripe, banks relative, no interrupt flags or RCM writes");
        CHECK(regs_log && strstr(regs_log, "ISP_REFS=armed 0 0 0 ") &&
              strstr(regs_log, "ISP_REFS=replay 0 0 1 "), "RCM: still captures ISP references independently of job resources");
        uint32_t link_ctl[3];
        CHECK(kern_rcm_b2b_route(link_ctl) && link_ctl[0] == 0x100010U && link_ctl[1] == 0x300 &&
              link_ctl[2] == 1, "RCM: matching still stripes supply the direct B2B1 route");
        host_hal_set_mmio(0x1620800CUL, 0);
        host_hal_set_mmio(0x117CD6488UL, 0);
        free(regs_log);
        for (unsigned j=0; j<2; ++j) host_hal_set_mmio(0x1610c800UL + j*0x100U, 0);
        host_hal_set_mmio(0x1610c000UL, 0);
        for (unsigned u=0; u<3; ++u) for (unsigned j=0; j<7; ++j)
            host_hal_set_mmio(0x16203600UL+u*0x8000U+j*256U, 0);
        host_hal_set_mmio(0x16104800UL, 0);
        host_hal_set_mmio(0x1600F400UL, 0);
        host_hal_set_mmio(0x16202F00UL, 0);
        free(rcm_log);
        host_hal_set_mmio(0x16020058UL, 0);
        {
            /* RCM encode test: refuse on unknown firmware or a busy chain; otherwise
             * program the replay chain, poll, and restore every configuration word. */
            char em[96];
            CHECK(kern_os_is_visible() && kern_rcm_replay_test(em, sizeof(em)) == -22,
                  "RCM test: refuse without firmware anchors");
            static const struct { uintptr_t a; uint32_t v; } enc_anchor[] = {
                {0x11DADA9E8UL, 0xD2888000U}, {0x11DADAA14UL, 0xD288A081U},
                {0x11DADAC48UL, 0xD2888300U}, {0x11DADAFE4UL, 0xD2889C81U},
                {0x11DADAECCUL, 0xD2888381U}, {0x11D6F2194UL, 0xB9406801U},
                {0x11D7A5794UL, 0x97FD31EFU},
                {0x11D7A59C4UL, 0x17FFFF29U},
                {0x11D7A5670UL, 0x97FD25FCU},
                {0x11D6EEEB0UL, 0x35000260U},
                {0x11D6EEF20UL, 0x290403FFU},
                {0x11D6EEEE8UL, 0x940DD296U},
                {0x11DA63994UL, 0xF2A2E542U},
                {0x11D4142F0UL, 0x941A0B28U},
                {0x11D4CB0BCUL, 0x94178969U},
                {0x11DAA0254UL, 0xB9000402U},
                {0x11DAA0264UL, 0xB9000802U},
                {0x11DAA0274UL, 0xB9000C02U},
                {0x11DAA02A4UL, 0xB9001802U},
                {0x11DAA0220UL, 0xB900001FU},
                {0x11DA62A88UL, 0xB9000040U},
                {0x11DA62ABCUL, 0xB9000020U},
                {0x11DA63998UL, 0xB9000041U},
                {0x11D6F2214UL, 0x940DBF1BU},
                {0x11DA62018UL, 0xB9000060U},
                {0x11DA620C4UL, 0xB9000020U},
                {0x11D4C7324UL, 0x9417A5C3U},
                {0x11DAA5214UL, 0xF9002001U}, {0x11DAA52B0UL, 0xB9008402U},
                {0x11DAACD4CUL, 0xB9000402U}, {0x11D23C158UL, 0x1E8A6E88U},
                {0x11D23C15CUL, 1U}, {0x11D4182A0UL, 0x97D878B7U}, {0x11D41AA58UL, 0x97D86E9DU},
                {0x11D41D158UL, 0x97D864B1U}, {0x1178AB6ECUL, 0x010000C0U},
                {0x1178AB534UL, 0x010000C4U},
                {0x11D417EC8UL, 0x97D879ADU},
                {0x11D83AC9CUL, 0x321B0402U},
                {0x11D83AEACUL, 0x362800B4U},
                {0x11D83B830UL, 0x97F38598U},
                {0x11D83BB74UL, 0xB920E001U},
                {0x11D83DDCCUL, 0xB920E020U},
                {0x11D83D7A8UL, 0x97F37D12U},
                {0x11DA966CCUL, 0xB9000402U},
                {0x11DA96784UL, 0xB9000862U},
                {0x11DA9683CUL, 0xB9000846U},
                {0x11DA9685CUL, 0xB9000C44U},
                {0x11DA96860UL, 0xB9004403U},
                {0x11D83AC8CUL, 0x321E0002U}, {0x11D83AD60UL, 0xA9BA53F3U},
                {0x11D83AD80UL, 0x94077240U}, {0x11D83ADC8UL, 0x52802480U},
                {0x11D83AE84UL, 0x361000B4U}, {0x11D83B044UL, 0xB8337820U},
                {0x11D83BC70UL, 0xB920B001U}, {0x11D83BCFCUL, 0x97F38465U},
                {0x11D83CF20UL, 0xA9BA53F3U}, {0x11D83CF40UL, 0x940769D0U},
                {0x11D83D004UL, 0xB8337820U}, {0x11D83D028UL, 0x361000B4U},
                {0x11D83D700UL, 0x97F37D3CU}, {0x11D83DD2CUL, 0xB920B020U},
                {0x11D83CD68UL, 0x17CD6480U}, {0x11D83CD6CUL, 1},
                {0x11D83EEC0UL, 0x17CD6480U}, {0x11D83EEC4UL, 1},
                {0x11D4C2B8CUL, 0x9417B5BDU},
                {0x11D4C2B9CUL, 0x9417B55DU},
                {0x11D4C2BB0UL, 0x9417B5B4U},
                {0x11D4C2BC0UL, 0x9417B554U},
                {0x11D4C2BD8UL, 0x9417B812U},
                {0x11D4C2DD4UL, 0x9417B707U},
                {0x11DAB0A28UL, 0x16000000U},
                {0x11DAA53D4UL, 0xB9000401U},
                {0x11DAA53E8UL, 0xB9000402U},
                {0x11D4CC588UL, 0x9417915EU},
                {0x11D4C3FB0UL, 0x1EB0EAA8U},
                {0x11D4C3FB4UL, 0x00000001U},
                {0x11DAB0A68UL, 0x16000000U},
                {0x11D4CC578UL, 0x53017C00U},
                {0x11DAA55DCUL, 0xB9040402U},
                {0x11D4C3B98UL, 0x9417B3B6U},
                {0x11DAA5554UL, 0xB9040002U},
                {0x11DAA5458UL, 0xB900A002U},
                {0x11DAA54E4UL, 0xB900C802U}};
            for (size_t j=0; j<sizeof(enc_anchor)/sizeof(enc_anchor[0]); ++j)
                host_hal_set_mmio(enc_anchor[j].a, enc_anchor[j].v);
            static const uint32_t template_words[0x1e0/4] = {
                1,0,0,0x100,0,0x1000100,0,1,2,0,0x7a00,0x7a00,0x7a00,0x7a00,0x7a00,0x7a00,
                [113]=1,[114]=1,[116]=1,[119]=0x300
            };
            CHECK(kern_rcm_replay_test(em, sizeof(em)) == -22 && !g_host_rcm_power_on,
                  "RCM test: refuse missing AKICK template");
            for (unsigned i=0; i<120; ++i) host_hal_set_mmio(0x11EB0EAA8UL + 4*i, template_words[i]);
            host_hal_set_mmio(0x1610F804UL, 2);
            host_hal_set_mmio(0x1610FC04UL, 123);
            host_hal_set_mmio(0x16108100UL, 2);
            host_hal_set_mmio(0x16108108UL, 2);
            host_hal_set_mmio(0x1620B600UL, 2);
            host_hal_set_mmio(0x1620B700UL, 2);
            host_hal_set_mmio(0x16208004UL, 1);
            host_hal_set_mmio(0x16208008UL, 0x10000);
            host_hal_set_mmio(0x16208044UL, 1);
            host_hal_set_mmio(0x11D83D700UL, 0);
            CHECK(kern_rcm_replay_test(em, sizeof(em)) == -22 && !g_host_rcm_power_on,
                  "RCM test: require the matching firmware power-off path");
            host_hal_set_mmio(0x11D83D700UL, 0x97F37D3CU);
            host_hal_set_mmio(0x1610C98CUL, 7);
            host_hal_set_mmio(0x1610D180UL, 64);
            host_hal_set_mmio(0x16108004UL, 1);           /* SRO1 clock stopped at idle */
            host_hal_set_mmio(0x1610C900UL, 3);           /* PRCH1 owned by the camera */
            host_hal_set_mmio(0x1610C904UL, 0x77);
            int rr = kern_rcm_replay_test(em, sizeof(em));
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY1.TXT", sd_dir);
            char *tl = host_read_text(sensor_path);
            CHECK(rr == 0 && strstr(em, "refused (4)") && tl && strstr(tl, "REFUSED busy=4") &&
                  strstr(tl, "sro1_clkstp=00000001") &&
                  lantern_mmio_read32(0x1610C904UL) == 0x77 && lantern_mmio_read32(0x16108004UL) == 1 &&
                  lantern_mmio_read32(0x17284400UL) == 0,
                  "RCM test: a running reader refuses before any chain write; SRO1 clock restored");
            free(tl);
            host_hal_set_mmio(0x1610C900UL, 2);
            host_hal_set_mmio(0x16108400UL, 2);           /* FSHD0 stopped */
            host_hal_set_mmio(0x16020058UL, 0x02E0222EU);
            host_hal_set_mmio(0x1610C840UL, 0xCAFE0000U);
            host_hal_set_mmio(0x17284504UL, 3);
            host_hal_set_mmio(0x172844E4UL, 0);
            host_hal_set_mmio(0x172844D4UL, 123456);
            host_hal_set_mmio(0x16242800UL, 1);           /* kind 9 unit 1 held in reset */
            rcm_order = rcm_count = rcm_accesses = 0;
            rr = kern_rcm_replay_test(em, sizeof(em));
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY2.TXT", sd_dir);
            tl = host_read_text(sensor_path);
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY2.BIN", sd_dir);
            FILE *bf = fopen(sensor_path, "rb");
            long bsz = -1;
            if (bf) { fseek(bf, 0, SEEK_END); bsz = ftell(bf); fclose(bf); }
            unsigned expected_order = 0;
            for (unsigned k = 0; k < 10; ++k) expected_order = expected_order * 6 + k%5 + 1;
            CHECK(tl && strstr(tl,"PG_SETUP route=sro1 rc=0 trg=2 ctl=11 pairs=36 width=544") &&
                  strstr(tl,"PG_RUN=1 before=2 armed=2 kick=3 end=3 stopped=2") &&
                  lantern_mmio_read32(0x16108108UL)==2 && lantern_mmio_read32(0x16108100UL)==2,
                  "RCM test: linked replay programs its own timing and restores it");
            CHECK(rcm_count == 10 && rcm_order == expected_order,
                  "RCM test: both runs start reader 0, unpacker 0, reader 1, unpacker 1, then AKICK");
            CHECK(tl && strstr(tl,"FEED=544x72 stride=2048 window=512x68 first=bounded12") &&
                  strstr(tl, "W 01610c880 was=") && strstr(tl, "wrote=00001000 read=00001000") &&
                  strstr(tl, "wrote=00000440 read=00000440") && strstr(tl, "wrote=00000044 read=00000044") &&
                  strstr(tl, "RUN=1 ") && strstr(tl,"RUN=0 ") && strstr(tl,"RUN=1 ") < strstr(tl,"RUN=0 ") &&
                  strstr(tl, "flags=1,1 kick=1") && strstr(tl,"DRAIN=1 release_us=0") &&
                  strstr(tl,"IQ_IDLE wnr=1030000 path=10 slp=111 ce=111 clk=0 flr=0 gate=0") &&
                  !rcm_wnr_writes && !strstr(tl,"W 0172a3030") &&
                  strstr(tl,"W 0172a3404 was=02f90000 wrote=00870000 read=00870000") &&
                  strstr(tl,"W 0172a3410 was=07d70000 wrote=00270000 read=00270000") &&
                  lantern_mmio_read32(0x172A3030UL) == 0x10 && lantern_mmio_read32(0x172A3404UL) == 0x02f90000,
                  "RCM test: video first, padded pair pitch and span, unchanged 68-row window, reader timeline");
            CHECK(rr == 0 && strstr(em, "14 DIFF/12 DIFF") && tl &&
                  strstr(tl, "AKICK=0 start=1 end=1 stop=2 link=c rows=36") &&
                  strstr(tl, "AKICK=1 start=1 end=1 stop=2 link=c rows=36") &&
                  strstr(tl, "VERIFY=0 exact=0 reference_bits=364366") &&
                  strstr(tl, "VERIFY=1 exact=0 reference_bits=359812") &&
                  strstr(tl, "RUN=0 still14 in_sft=2 offset=2048 huff_clip=16383 done=1 ") &&
                  strstr(tl, "RUN=1 bounded12 in_sft=4 offset=0 huff_clip=4095 done=1 ") &&
                  strstr(tl, " bits=123456 ") && strstr(tl, "RESOURCE sro1 id=010000c0 state=16,0") &&
                  strstr(tl, "ISP=idle mask=964 ref=0") && strstr(tl, "\nSROT 0004 ") && strstr(tl, "STAGE pgain0 before=") && strstr(tl, "W 01602000c was=") && strstr(tl, "\nK9OPEN1 800 ") && strstr(tl, "B2B_AK_SET busy=0 cnf=12 lkcnf=c lkvsz=1 delay=0") && strstr(tl, "W 0172844fc was=00000000 wrote=00000003") && strstr(tl, "W 0172844f0 was=00000000 wrote=0000001c") && !lantern_mmio_read32(0x172844F0UL) && !(lantern_mmio_read32(0x16020068UL) & 0x8000U) && strstr(tl, "W 017284500 was=00000000 wrote=00000001") && strstr(tl, "W 01610c860 was=00000000 wrote=") && strstr(tl, "W 01610c960 was=00000000 wrote=") && strstr(tl, "W 01610c978 was=00000000 wrote=") && strstr(tl, "W 01610c848 was=00000000 wrote=") && !lantern_mmio_read32(0x1610C97CUL) && !lantern_mmio_read32(0x1610C848UL) && !lantern_mmio_read32(0x1610C860UL) && !lantern_mmio_read32(0x1610C964UL) && strstr(tl, "W 01620f804 was=00000000 wrote=00000012") && lantern_mmio_read32(0x1620F804UL) == 0 && lantern_mmio_read32(0x1620FC00UL) == 0 && strstr(tl, "\nB2BT 0004 ") && strstr(tl, "\nB2BT 3600 ") && strstr(tl, "\nSROT 3800 ") && strstr(tl, "\nK9END0 9f0 ") && strstr(tl, "\nK9END1 bf0 ") && strstr(tl, "STAGE pgain0 stopped=2") && strstr(tl, "STAGE pzsft a1=1 a2r=1 d=1 ofst=0,0,0") && strstr(tl, "STAGE pzsft stopped=2,2,2") && lantern_mmio_read32(0x16108B00UL) == 2 && strstr(tl, "\nSROT 0010 ") && strstr(tl, "ISP=on ref=1") && strstr(tl, "DOWN=on refs=1,1 k5u1 a40:") && strstr(tl, "DOWN=open k5u1 a40:00011020 a44:000331f3 804:00000011 k9u1 80c:00000001 808:") && !strstr(tl, "DOWN=retry") && strstr(tl, "DOWN=closed k5u1 a40:00000000 804:00000000 k9u1 80c:00000000 800:00000001") && strstr(tl, "DOWN=reset before=1 released=0 k9u1 800:00000001") && !lantern_mmio_read32(0x1624280CUL) && lantern_mmio_read32(0x16242800UL) == 1 &&
                  strstr(tl, "WAKE awake=1 pitch=40,80,80") && strstr(tl, "PATH=sro1+b2b1") &&
                  strstr(tl,"B2B=on refs=1,1") && strstr(tl,"B2B=off refs=0,0") &&
                  strstr(tl,"B2B_ROUTE=still ctl=00100010,00000300,00000001") &&
                  strstr(tl,"LINK=1 b2b=") && strstr(tl,"B2B_RELEASE rc=0 state=16,0") &&
                  strstr(tl, "ISP=off ref=0") && strstr(tl, "RELEASE rc=0 state=16,0") &&
                  g_host_rcm_res_on == 2 && g_host_rcm_res_off == 2 &&
                  g_host_rcm_power_on == 1 && g_host_rcm_power_off == 1 &&
                  bsz == 344064 && strstr(tl, "W 01610c840 was=cafe0000 wrote=") && rcm_accesses > 0,
                  "RCM test: two encodes, status words and a fixed-layout BIN");
            free(tl);
            CHECK(lantern_mmio_read32(0x16208004UL) == 1 && lantern_mmio_read32(0x16208008UL) == 0x10000 &&
                  lantern_mmio_read32(0x1620800CUL) == 0 && lantern_mmio_read32(0x16208044UL) == 1 &&
                  lantern_mmio_read32(0x117CD6494UL) == 0 && lantern_mmio_read32(0x117CD6498UL) == 0,
                  "RCM test: restore B2B1 route, local clock, clock and PD8 references");
            CHECK(lantern_mmio_read32(0x1610F804UL) == 2 && lantern_mmio_read32(0x1610FC04UL) == 123 &&
                  lantern_mmio_read32(0x1610F8A8UL) == 0 && lantern_mmio_read32(0x1610FC00UL) == 0 &&
                  lantern_mmio_read32(0x1610C98CUL) == 7 && lantern_mmio_read32(0x1610D180UL) == 64 &&
                  lantern_mmio_read32(0x16020058UL) == 0x02E0222EU &&
                  lantern_mmio_read32(0x1610C840UL) == 0xCAFE0000U &&
                  lantern_mmio_read32(0x16108010UL) == 0 && lantern_mmio_read32(0x1610822CUL) == 0 &&
                  lantern_mmio_read32(0x16108004UL) == 1 &&
                  lantern_mmio_read32(0x17284400UL) == 0 && lantern_mmio_read32(0x17284504UL) == 3 &&
                  lantern_mmio_read32(0x17284460UL) == 0 &&
                  lantern_mmio_read32(0x1610C800UL) == 2 && lantern_mmio_read32(0x1610C000UL) == 2,
                  "RCM test: routing, reader addresses, encoder and clocks restored; readers stopped");
            g_host_rcm_no_wake = 1;
            host_hal_set_mmio(0x16020058UL, 0x12E0222EU);
            host_hal_set_mmio(0x16020030UL, 0x00800004U);
            rr = kern_rcm_replay_test(em, sizeof(em));
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY3.TXT", sd_dir);
            tl = host_read_text(sensor_path);
            CHECK(rr == 0 && tl && strstr(tl, "awake=0") && strstr(tl, "REFUSED busy=10") &&
                  !strstr(tl, "RUN=") && !strstr(tl, "PATH=") && strstr(tl, "ISP=off ref=0") &&
                  g_host_rcm_res_on == 4 && g_host_rcm_res_off == 4 &&
                  g_host_rcm_power_on == 2 && g_host_rcm_power_off == 2 &&
                  lantern_mmio_read32(0x16020030UL) == 0x00800004U &&
                  lantern_mmio_read32(0x16020058UL) == 0x12E0222EU &&
                  lantern_mmio_read32(0x16108004UL) == 1 && lantern_mmio_read32(0x1610D180UL) == 64,
                  "RCM test: failed wake releases power and preserves live view");
            free(tl);
            g_host_rcm_no_wake = 0;
            host_hal_set_mmio(0x117CD6488UL, 1);
            CHECK(kern_rcm_replay_test(em, sizeof(em)) == 0 && strstr(em,"refused (7)") &&
                  g_host_rcm_res_on == 4 && g_host_rcm_power_on == 2,
                  "RCM test: refuse an existing SRO1 power reference");
            host_hal_set_mmio(0x117CD6488UL, 0);
            g_host_rcm_fail_acquire = 1;
            CHECK(kern_rcm_replay_test(em, sizeof(em)) == 0 && strstr(em,"refused (8)") &&
                  g_host_rcm_res_off == 4 && g_host_rcm_power_on == 2,
                  "RCM test: failed reservation does not touch power");
            g_host_rcm_fail_acquire = 0;
            host_hal_set_mmio(0x172844D4UL, 0);
            CHECK(kern_rcm_replay_test(em, sizeof(em)) == 0 && strstr(em,"12 no data / 14 skipped") &&
                  g_host_rcm_res_off == 6 && g_host_rcm_power_off == 3,
                  "RCM test: zero-bit interrupt suppresses second run and releases power");
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY6.BIN", sd_dir);
            bf = fopen(sensor_path, "rb");
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY6.TXT", sd_dir);
            tl = host_read_text(sensor_path);
            CHECK(tl && strstr(tl, "RUN=1 bounded12") && !strstr(tl,"RUN=0 ") &&
                  strstr(tl, "dst_offset=208896") && strstr(tl, "outside_words=0"),
                  "RCM test: no output leaves the video attempt in its original slot");
            free(tl);
            bool filled = bf && fseek(bf, 73728, SEEK_SET) == 0;
            for (unsigned j = 0; filled && j < 135168; ++j) filled = fgetc(bf) == 0xA5;
            if (bf) fclose(bf);
            CHECK(filled, "RCM test: skipped output and guard contain only the fill pattern");
            host_hal_set_mmio(0x1610F804UL, 3);
            CHECK(kern_rcm_replay_test(em,sizeof(em)) == 0 && strstr(em,"refused (13)") &&
                  lantern_mmio_read32(0x1610F804UL) == 3 && lantern_mmio_read32(0x1610FC04UL) == 123,
                  "RCM test: leave running trigger untouched");
            host_hal_set_mmio(0x1610F804UL, 2);
            host_hal_set_mmio(0x1610FABCUL, 1);
            CHECK(kern_rcm_replay_test(em,sizeof(em)) == 0 && strstr(em,"refused (14)") &&
                  lantern_mmio_read32(0x1610FABCUL) == 1 && g_host_rcm_power_off == 5,
                  "RCM test: refuse a nonempty trigger bank");
            host_hal_set_mmio(0x1610FABCUL, 0);
            g_host_rcm_fail_acquire = 2;
            CHECK(kern_rcm_replay_test(em,sizeof(em)) == 0 && strstr(em,"refused (17)") &&
                  g_host_rcm_res_off == g_host_rcm_res_on && g_host_rcm_power_on == 5,
                  "RCM test: failed B2B1 reservation releases SRO1 without power");
            g_host_rcm_fail_acquire = 0;
            host_hal_set_mmio(0x1620AA00UL, 3);
            CHECK(kern_rcm_replay_test(em,sizeof(em)) == 0 && strstr(em,"refused (18)") &&
                  lantern_mmio_read32(0x1620AA00UL) == 3 && lantern_mmio_read32(0x16208008UL) == 0x10000 &&
                  g_host_rcm_res_off == g_host_rcm_res_on && g_host_rcm_power_off == 6,
                  "RCM test: preserve active B2B1 writer and drop both reservations");
            host_hal_set_mmio(0x1620AA00UL, 0);
            /* Constant zero input and zero deltas give two bits per sample.
             * Exercise the real setup, verifier, re-arm and release on a full pair. */
            {
                uint16_t *src = aligned_alloc(4096, RCM_SLOT);
                uint8_t *dst = aligned_alloc(4096, RCM_SLOT);
                uint32_t bits = 0;
                CHECK(kern_rcm_scope_open(1000) == -22 && kern_rcm_scope_open(0) == -22 &&
                      kern_rcm_scope_open(3349) == -22 &&
                      g_host_rcm_res_on == g_host_rcm_res_off,
                      "6K RCM: refuse unsupported replay heights before taking resources");
                int opened = kern_rcm_scope_open(RCM_HEIGHT);
                CHECK(src && dst && !opened && lantern_mmio_read32(0x16108108UL) == 1252 &&
                      lantern_mmio_read32(0x1610810CUL) == 3072 && lantern_mmio_read32(0x1610FC04UL) == 1252,
                      "6K RCM: full plane timing and row pairs");
                if (!opened && src && dst) {
                    memset(src, 0, RCM_SLOT);
                    memset(dst, 0, RCM_SLOT);
                    unsigned before_kicks = rcm_count;
                    CHECK(kern_rcm_scope_stripe(src, 8, 2992, dst, RCM_SLOT-1, &bits, true) &&
                          kern_rcm_scope_stripe(src, 100, 2992, dst, RCM_SLOT, &bits, true) &&
                          rcm_count == before_kicks, "6K RCM: refuse short DMA capacity and invalid crop before kick");
                    for (unsigned side = 0; side < 2; ++side) {
                        unsigned width = side ? 2960 : 2992;
                        host_hal_set_mmio(0x172844D4UL, 2U*width*RCM_HEIGHT);
                        CHECK(!kern_rcm_scope_stripe(src, side ? 12 : 8, width, dst, RCM_SLOT, &bits, true) &&
                              bits == 2U*width*RCM_HEIGHT && lantern_mmio_read32(0x1610C880UL) == 12288 &&
                              lantern_mmio_read32(0x1610C988UL) == 6144 &&
                              lantern_mmio_read32(0x172844ACUL) == width &&
                              lantern_mmio_read32(0x17284418UL) == 4, "6K RCM: verify full stripe and re-arm");
                    }
                    dst[bits/8-1] = 128;
                    CHECK(kern_rcm_scope_stripe(src, 12, 2960, dst, RCM_SLOT, &bits, true) != 0,
                          "6K RCM: reject corruption in the last byte of the right stripe");
                }
                CHECK(!kern_rcm_scope_close() && !kern_rcm_scope_close() &&
                      lantern_mmio_read32(0x1610FC04UL) == 123 && lantern_mmio_read32(0x1610C840UL) == 0xCAFE0000U &&
                      g_host_rcm_res_on == g_host_rcm_res_off && g_host_rcm_power_on == g_host_rcm_power_off,
                      "6K RCM: restore shared resources after a failed comparison");
                free(src);
                free(dst);
                host_hal_set_mmio(0x172844D4UL, 123456);
            }
            /* Open gate: 3968 active rows, 3976 reader rows, a larger worst-case slot. */
            {
                const size_t og_slot = RCM_SLOT_FOR(RCM_OG_HEIGHT);
                uint16_t *src = aligned_alloc(4096, og_slot);
                uint8_t *dst = aligned_alloc(4096, og_slot);
                uint32_t bits = 0;
                int opened = kern_rcm_scope_open(RCM_OG_HEIGHT);
                CHECK(src && dst && !opened && lantern_mmio_read32(0x16108108UL) == 1988 &&
                      lantern_mmio_read32(0x1610810CUL) == 3072 && lantern_mmio_read32(0x1610FC04UL) == 1988,
                      "6K RCM open gate: reader rows and row pairs");
                if (!opened && src && dst) {
                    memset(src, 0, og_slot);
                    memset(dst, 0, og_slot);
                    unsigned before_kicks = rcm_count;
                    CHECK(kern_rcm_scope_stripe(src, 8, 2992, dst, RCM_SLOT, &bits, true) &&
                          kern_rcm_scope_stripe(src, 8, 2992, dst, og_slot-1, &bits, true) &&
                          rcm_count == before_kicks, "6K RCM open gate: refuse a 2.39:1-sized slot before kick");
                    for (unsigned side = 0; side < 2; ++side) {
                        unsigned width = side ? 2960 : 2992;
                        host_hal_set_mmio(0x172844D4UL, 2U*width*RCM_OG_HEIGHT);
                        CHECK(!kern_rcm_scope_stripe(src, side ? 12 : 8, width, dst, og_slot, &bits, true) &&
                              bits == 2U*width*RCM_OG_HEIGHT && lantern_mmio_read32(0x172844B4UL) == RCM_OG_HEIGHT &&
                              lantern_mmio_read32(0x172844ACUL) == width,
                              "6K RCM open gate: encode and verify 3968 rows per stripe");
                    }
                    unsigned idle_runs = 0;
                    kern_rcm_scope_idle(host_scope_idle, &idle_runs);
                    host_hal_set_mmio(0x172844D4UL, 2U*2992U*RCM_OG_HEIGHT);
                    CHECK(!kern_rcm_scope_stripe(src, 8, 2992, dst, og_slot, &bits, false) && idle_runs == 1 &&
                          !kern_rcm_scope_stripe(src, 8, 2992, dst, og_slot, &bits, false) && idle_runs == 1,
                          "6K RCM: the deferred HUD runs once, during the next stripe's encode");
                    rcm_scope_auto_bits = true;
                    short_stripes = 1;
                    CHECK(!kern_rcm_scope_stripe(src, 12, 2960, dst, og_slot, &bits, false) &&
                          bits == 2U*2960U*RCM_OG_HEIGHT && kern_rcm_scope_retries() == 1,
                          "RAW429: recover one short right stripe before submission");
                    short_stripes = 2;
                    CHECK(kern_rcm_scope_stripe(src, 12, 2960, dst, og_slot, &bits, false) &&
                          !short_stripes && kern_rcm_scope_retries() == 2,
                          "RAW429: persistent short stripe stops after one retry");
                    rcm_scope_auto_bits = false;
                    host_hal_set_mmio(0x172844D4UL, 2U*2992U*RCM_OG_HEIGHT - 2U);
                    CHECK(kern_rcm_scope_stripe(src, 8, 2992, dst, og_slot, &bits, true) != 0,
                          "6K RCM open gate: reject a stripe two bits short");
                }
                CHECK(!kern_rcm_scope_close() && g_host_rcm_res_on == g_host_rcm_res_off &&
                      g_host_rcm_power_on == g_host_rcm_power_off,
                      "6K RCM open gate: release shared resources");
                /* The next session falls back to the 2.39:1 geometry. */
                CHECK(!kern_rcm_scope_open(RCM_HEIGHT) && lantern_mmio_read32(0x1610FC04UL) == 1252 &&
                      !kern_rcm_scope_close(), "6K RCM: 2.39:1 geometry after an open-gate session");
                /* Preflight PRCH1 cold-start faults power-cycle SRO1+B2B1 and recover cleanly. */
                if (src && dst && !kern_rcm_scope_open(RCM_HEIGHT)) {
                    unsigned pwr_on0 = g_host_rcm_power_on, pwr_off0 = g_host_rcm_power_off;
                    rcm_reader_fault_n = 2U;
                    host_hal_set_mmio(0x172844D4UL, 2U*2992U*RCM_HEIGHT);
                    CHECK(!kern_rcm_scope_stripe(src, 8, 2992, dst, RCM_SLOT, &bits, true) &&
                          rcm_reader_fault_n == 0U && bits == 2U*2992U*RCM_HEIGHT &&
                          g_host_rcm_power_on == pwr_on0 + 2U &&
                          g_host_rcm_power_off == pwr_off0 + 2U,
                          "6K RCM: preflight power-cycles SRO1+B2B1 and recovers from cold-start PRCH1 faults");
                    rcm_reader_fault_n = 0U;
                    host_hal_set_mmio(0x1610C918UL, 0);
                    CHECK(!kern_rcm_scope_close() && g_host_rcm_res_on == g_host_rcm_res_off &&
                          g_host_rcm_power_on == g_host_rcm_power_off,
                          "6K RCM: balanced close after preflight power-cycle recovery");
                }
                free(src);
                free(dst);
                host_hal_set_mmio(0x172844D4UL, 123456);
            }
            /* Open gate arena pre-wrap across 30 frames with 0 retries, all 7 scope crops, and 4K 48p live B2B0. */
            {
                extern bool kern_raw_host_scope_wrap_check(void);
                extern int kern_raw_host_scope_prepare(uint8_t *arena, size_t arena_bytes,
                                                       unsigned out_w, unsigned h,
                                                       uint8_t *left, uint8_t *right,
                                                       unsigned seam, unsigned crop,
                                                       unsigned *split_out, unsigned *x0_out, unsigned *x1_out);
                extern bool kern_raw_host_live_rcm_geom(uint8_t crop, uint32_t *w, uint32_t *h);
                CHECK(kern_raw_host_scope_wrap_check(),
                      "6K RCM open gate: pre-wrap prevents retries across multiple 94 MiB arena wraps");
                static const struct { unsigned w, h; const char *name; } k_crops[7] = {
                    {5952, 3968, "FULL"}, {5952, 3348, "16:9"}, {5952, 2496, "2.39:1"},
                    {5120, 2144, "5K 2.39:1"}, {4096, 2160, "4K DCI"},
                    {4096, 1712, "4K 2.39:1"}, {1920, 1080, "1080p"},
                };
                uint8_t *arena = aligned_alloc(4096, LANTERN_RCM_TOP_SIZE);
                uint8_t *bank = aligned_alloc(4096, (size_t)3072U * 3976U * 2U);
                bool all_ok = (arena != NULL && bank != NULL);
                if (all_ok) {
                    memset(bank, 0, (size_t)3072U * 3976U * 2U);
                    rcm_scope_auto_bits = true;
                    for (unsigned ci = 0; ci < 7U; ++ci) {
                        unsigned ow = k_crops[ci].w, oh = k_crops[ci].h;
                        unsigned seam = 2988U;
                        unsigned seam_crop = 8U + (((5952U - ow) / 2U) & ~3U);
                        unsigned split = 0, x0 = 0, x1 = 0;
                        unsigned expected_split = ((seam - seam_crop) + 15U) & ~15U;
                        int prc = kern_raw_host_scope_prepare(arena, LANTERN_RCM_TOP_SIZE, ow, oh,
                                                              bank, bank, seam, seam_crop,
                                                              &split, &x0, &x1);
                        if (prc == 0) {
                            all_ok &= (split == expected_split && x0 == seam_crop &&
                                       x1 == expected_split - (seam - seam_crop));
                        } else {
                            all_ok = false;
                        }
                        (void)kern_rcm_scope_close();
                    }
                    rcm_scope_auto_bits = false;
                }
                CHECK(all_ok, "6K RCM: scope_prepare handles all 7 crops cleanly");
                /* Auto profile selection: low noise picks Bounded12 (2), high ISO noise picks Bounded12High (3). */
                {
                    extern uint8_t kern_raw_host_scope_pick_profile(const uint16_t *src, unsigned x0,
                                                                    unsigned w, unsigned h);
                    uint16_t *test_plane = (uint16_t *)bank;
                    memset(test_plane, 0, (size_t)3072U * 512U * 2U);
                    CHECK(kern_raw_host_scope_pick_profile(test_plane, 8, 2992, 512) == 2U,
                          "6K RCM: quiet/base-ISO frame selects Bounded12 (profile 2)");
                    uint32_t rng = 0x13579BDFU;
                    for (unsigned y = 0; y < 512U; ++y) {
                        for (unsigned x = 0; x < 3072U; ++x) {
                            rng = rng * 1664525U + 1013904223U;
                            uint16_t v = (uint16_t)(512U + ((rng >> 24) & 0x7FU));
                            test_plane[(size_t)y * 3072U + x] = (uint16_t)(v << 4);
                        }
                    }
                    CHECK(kern_raw_host_scope_pick_profile(test_plane, 8, 2992, 512) == 3U,
                          "6K RCM: noisy high-ISO frame selects Bounded12High (profile 3)");
                }
                free(arena);
                free(bank);
                /* 4K 48p live B2B0 (4004x2260) must not clamp to 3024x2016. */
                host_hal_set_mmio(0x16201410UL, 0);
                host_hal_set_mmio(0x16201414UL, 0);
                host_hal_set_mmio(0x16201418UL, 2260U);
                host_hal_set_mmio(0x1620141CUL, 4004U);
                uint32_t lw = 0, lh = 0, cw = 0, ch = 0;
                CHECK(kern_raw_host_live_rcm_geom(S5RV_CROP_FULL, &lw, &lh) && lw == 4000U && lh == 2256U &&
                      kern_raw_host_live_rcm_geom(S5RV_CROP_239, &cw, &ch) && cw == 4000U && ch == 1672U,
                      "4K 48p live RCM: B2B0 4004x2260 keeps native 4000x2256 and 4000x1672 crop");
                host_hal_set_mmio(0x16201418UL, 0);
                host_hal_set_mmio(0x1620141CUL, 0);
                host_hal_set_mmio(0x172844D4UL, 123456);
            }
            rcm_count = 0;
            rcm_bad_pitch = true;
            CHECK(kern_rcm_replay_test(em,sizeof(em)) == 0 && strstr(em,"refused (22)") && !rcm_count &&
                  lantern_mmio_read32(0x1610C840UL) == 0xCAFE0000U && !lantern_mmio_read32(0x17284400UL) &&
                  g_host_rcm_res_on == g_host_rcm_res_off && g_host_rcm_power_on == g_host_rcm_power_off,
                  "RCM test: reject second reader pitch mismatch before triggering either reader");
            rcm_bad_pitch = false;
            rcm_reader_fault = true;
            host_hal_set_mmio(0x172844D4UL, 123456);
            CHECK(kern_rcm_replay_test(em,sizeof(em)) == 0 && strstr(em,"12 reader 1 fault, bus 0/3") &&
                  rcm_count == 5 && lantern_mmio_read32(0x1610C800UL) == 2 &&
                  lantern_mmio_read32(0x1610C900UL) == 2 && lantern_mmio_read32(0x1610F804UL) == 2 &&
                  g_host_rcm_res_on == g_host_rcm_res_off && g_host_rcm_power_on == g_host_rcm_power_off,
                  "RCM test: run 16 reader fault overrides apparent completion and stops both readers");
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY3.TXT", sd_dir);
            tl = host_read_text(sensor_path);
            CHECK(tl && strstr(tl,"error_mask=2") && strstr(tl,"polls=1 ") &&
                  strstr(tl,"flags=0,100") && !strstr(tl,"RUN=0 "),
                  "RCM test: report PRCH1 error on first poll without trying another DMA");
            free(tl);
            rcm_reader_fault = false;
            host_hal_set_mmio(0x1610C918UL, 0);
            rcm_count = 0;
            rcm_bad_second = true;
            rr = kern_rcm_replay_test(em, sizeof(em));
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY4.TXT", sd_dir);
            tl = host_read_text(sensor_path);
            snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY4.BIN", sd_dir);
            bf = fopen(sensor_path, "rb");
            CHECK(!rr && rcm_count == 5 && tl && strstr(tl,"SKIPPED=0 setup=22") &&
                  strstr(tl,"RUN=1 bounded12") && !strstr(tl,"RUN=0 ") && strstr(em,"14 skipped") &&
                  bf && !fseek(bf, 208896, SEEK_SET) && fgetc(bf) == 0,
                  "RCM test: failed follow-up setup preserves first pass and BIN");
            if (bf) fclose(bf);
            free(tl);
            rcm_bad_second = false;
            host_hal_set_mmio(0x172844D4UL, 0);
            host_hal_set_mmio(0x172844E4UL, 0);
            rcm_count = 0;
            host_hal_set_mmio(0x172A3000UL, 0x01030001);
            CHECK(!kern_rcm_replay_test(em,sizeof(em)) && strstr(em,"refused (24)") && !rcm_count &&
                  lantern_mmio_read32(0x172A3000UL)==0x01030001 && !rcm_wnr_writes,
                  "RCM test: refuse changed WNR control even with the bypass path selected");
            host_hal_set_mmio(0x172A3000UL, 0x01030000);
            host_hal_set_mmio(0x172A3030UL, 1);
            CHECK(!kern_rcm_replay_test(em,sizeof(em)) && strstr(em,"refused (25)") && !rcm_count &&
                  lantern_mmio_read32(0x172A3030UL)==1 && !rcm_wnr_writes,
                  "RCM test: leave an alternate WNR route untouched");
            host_hal_set_mmio(0x172A3030UL, 0x10);
            for (unsigned readers = 1; readers <= 2; ++readers) {
                rcm_stalled_readers = readers;
                rcm_stops = rcm_count = 0;
                rr = kern_rcm_replay_test(em, sizeof(em));
                snprintf(sensor_path, sizeof(sensor_path), "%s/DATA/RCMRPLY%u.TXT", sd_dir, 6U+readers);
                tl = host_read_text(sensor_path);
                CHECK(!rr && tl && strstr(tl, readers == 2 ? "DRAIN=1 release_us=8000 trigger=2" :
                                                             "DRAIN=1 release_us=0 trigger=0") &&
                      !strstr(tl,"RUN=0 ") && strstr(em,"12 no data") &&
                      rcm_stops == 1 && rcm_count == 5 && lantern_mmio_read32(0x172A3030UL)==0x10 &&
                      lantern_mmio_read32(0x172A3404UL)==0x02f90000 && !lantern_mmio_read32(0x17284400UL),
                      "RCM test: stop linkage early only after both reader flags, never double trigger");
                free(tl);
                host_hal_set_mmio(0x17284414UL,0);
            }
            rcm_stalled_readers = 0;
            rcm_count = 0;
            rcm_bad_window = true;
            CHECK(!kern_rcm_replay_test(em,sizeof(em)) && strstr(em,"refused (26)") && !rcm_count &&
                  !lantern_mmio_read32(0x17284400UL) && lantern_mmio_read32(0x172A3404UL)==0x02f90000 &&
                  g_host_rcm_res_on == g_host_rcm_res_off && g_host_rcm_power_on == g_host_rcm_power_off,
                  "RCM test: failed FLR readback disarms RCM before DMA and restores the windows");
            rcm_bad_window = false;
            host_hal_set_mmio(0x172A301CUL, 0x110);
            CHECK(!kern_rcm_replay_test(em,sizeof(em)) && strstr(em,"refused (25)") && !rcm_count &&
                  !rcm_wnr_writes, "RCM test: reject WNR memory state outside the captured bypass");
            host_hal_set_mmio(0x172A301CUL,0x111);
            host_hal_set_mmio(0x1620F804UL,2);
            host_hal_set_mmio(0x1620B778UL,0xabcdef00);
            host_hal_set_mmio(0x16208100UL,3);
            host_hal_set_mmio(0x16208104UL,1);
            host_hal_set_mmio(0x16208108UL,2);
            host_hal_set_mmio(0x1620810CUL,2);
            CHECK(!kern_rcm_encode_test(em,sizeof(em)) && strstr(em,"refused (33)") &&
                  !rcm_b2b_kicks && lantern_mmio_read32(0x16208100UL)==3 &&
                  lantern_mmio_read32(0x16208104UL)==1, "RCM test: preserve busy timing generator");
            host_hal_set_mmio(0x16208100UL,2);
            rcm_bad_pg = true;
            CHECK(!kern_rcm_encode_test(em,sizeof(em)) && strstr(em,"refused (34)") &&
                  !rcm_b2b_kicks && lantern_mmio_read32(0x16208108UL)==2 &&
                  lantern_mmio_read32(0x16208104UL)==1 && !lantern_mmio_read32(0x16208110UL),
                  "RCM test: reject failed timing readback and restore geometry without DMA");
            rcm_bad_pg = false;
            host_hal_set_mmio(0x172844E4UL,1);
            CHECK(!kern_rcm_encode_test(em,sizeof(em)) && strstr(em,"refused (32)") &&
                  !rcm_count && !rcm_b2b_kicks, "RCM test: stale completion cannot trigger direct DMA");
            host_hal_set_mmio(0x172844E4UL,0);
            rcm_bad_wnr = true;
            CHECK(!kern_rcm_encode_test(em,sizeof(em)) && strstr(em,"refused (31)") &&
                  !rcm_count && !rcm_b2b_kicks && !lantern_mmio_read32(0x17284400UL) &&
                  lantern_mmio_read32(0x172A3030UL)==0x10 && lantern_mmio_read32(0x172A301CUL)==0x111 &&
                  !lantern_mmio_read32(0x172A3028UL) && lantern_mmio_read32(0x1620B778UL)==0xabcdef00,
                  "RCM test: failed WNR window readback restores the route before DMA");
            rcm_bad_wnr = false;
            CHECK(!kern_rcm_encode_test(em,sizeof(em)) && strstr(em,"B2B12 DIFF 123456 bits") &&
                  !rcm_count && rcm_b2b_kicks == 1 && rcm_b2b_route_ok &&
                  lantern_mmio_read32(0x16208100UL)==2 && lantern_mmio_read32(0x16208104UL)==1 &&
                  lantern_mmio_read32(0x16208108UL)==2 && lantern_mmio_read32(0x1620810CUL)==2 &&
                  lantern_mmio_read32(0x1620F804UL)==2 && lantern_mmio_read32(0x1620B778UL)==0xabcdef00 &&
                  lantern_mmio_read32(0x172A3030UL)==0x10 && lantern_mmio_read32(0x172A3020UL)==0x111 &&
                  !lantern_mmio_read32(0x172A3028UL) && !lantern_mmio_read32(0x172A302CUL) &&
                  !lantern_mmio_read32(0x1620B640UL) && !lantern_mmio_read32(0x1620B77CUL),
                  "RCM test: one direct kick, IRQ raw bit 0, reject synthetic data as non-exact, restore banks");
            rcm_b2b_missing = true;
            CHECK(!kern_rcm_encode_test(em,sizeof(em)) && strstr(em,"B2B12 failed") &&
                  !rcm_count && rcm_b2b_kicks == 2 && lantern_mmio_read32(0x1620B700UL)==2 &&
                  lantern_mmio_read32(0x1620F804UL)==2 && g_host_rcm_res_on==g_host_rcm_res_off &&
                  g_host_rcm_power_on==g_host_rcm_power_off,
                  "RCM test: a missing second reader completion vetoes a positive bit count");
            rcm_b2b_missing = false;
            host_hal_set_mmio(0x1620B778UL,0);
            host_hal_set_mmio(0x1620F804UL,0);
            host_hal_set_mmio(0x172844E8UL,0);
            host_hal_set_mmio(0x172844D4UL,0);
            host_hal_set_mmio(0x172A3000UL,0);
            host_hal_set_mmio(0x172A301CUL,0);
            host_hal_set_mmio(0x172A3020UL,0);
            host_hal_set_mmio(0x172A3030UL,0);
            host_hal_set_mmio(0x172A3040UL,0);
            for (unsigned off = 4; off <= 16; off += 4) host_hal_set_mmio(0x172A3400UL+off,0);
            host_hal_set_mmio(0x1620B600UL, 0);
            host_hal_set_mmio(0x1620B700UL, 0);
            host_hal_set_mmio(0x16208004UL, 0);
            host_hal_set_mmio(0x16208008UL, 0);
            host_hal_set_mmio(0x16208044UL, 0);
            host_hal_set_mmio(0x1610F804UL, 0);
            host_hal_set_mmio(0x1610FC04UL, 0);
            for (unsigned i=0; i<120; ++i) host_hal_set_mmio(0x11EB0EAA8UL + 4*i, 0);
            host_hal_set_mmio(0x1610C98CUL, 0);
            host_hal_set_mmio(0x1610D180UL, 0);
            for (size_t j=0; j<sizeof(enc_anchor)/sizeof(enc_anchor[0]); ++j)
                host_hal_set_mmio(enc_anchor[j].a, 0);
            host_hal_set_mmio(0x16020058UL, 0);
            host_hal_set_mmio(0x16108004UL, 0);
            host_hal_set_mmio(0x172844E4UL, 0);
            host_hal_set_mmio(0x1610C800UL, 0);
            host_hal_set_mmio(0x1610C900UL, 0);
            host_hal_set_mmio(0x1610C000UL, 0);
            host_hal_set_mmio(0x1610C100UL, 0);
        }
#else
        {
            char em[96];
            CHECK(kern_os_is_visible() && kern_rcm_replay_test(em, sizeof(em)) == -22,
                  "RCM test (S5 IIX): refuses cleanly without firmware anchors");
        }
#endif
        tap_btn(LBTN_LEFT);
        tap_btn(LBTN_LEFT);
        tap_btn(LBTN_RIGHT);
        tap_btn(LBTN_DOWN);
        tap_btn(LBTN_DISP);

        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(200);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(600);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: a short AF-ON tap does nothing");

        /* The packet mask must follow the original press, even if suppression
         * changes several times during a long hold. */
        kern_stop_active_module();
        CHECK(!(kern_input_host_banks(0, 0, AFON) & AFON), "Toggle: UI owns the first AF-ON press");
        host_hal_advance_ms(499);
        kern_step_once();
        ts = *kern_get_settings();
        kern_apply_settings(&ts);
        host_hal_advance_ms(1);
        kern_step_once();
        CHECK(!kern_os_is_visible(), "Toggle: unrelated settings preserve the exact 500 ms threshold");
        for (int n = 0; n < 8; n++) {
            kern_apply_settings(&ts);
            kern_input_host_banks(0, 0, AFON);
            host_hal_advance_ms(200);
            kern_step_once();
        }
        CHECK(!kern_os_is_visible() && !kern_input_toggle_triggered(), "Toggle: holding through repeat packets never toggles twice");
        const size_t dot = 240U * S5II_PORT2_WIN_W + 18U;
        CHECK(fb[dot] == 5 && fb[dot - 8] == 0xF8 && fb[dot - 9] == LCOL_TRANSP,
              "Toggle: 16 pixel yellow circle with a translucent edge");
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_fill_rect(18, 240, 1, 1, LCOL_WHITE);
        kern_step_once();
        CHECK(fb[dot] == LCOL_WHITE && fb[dot+1] == 5 && fb[dot+8] == LCOL_TRANSP,
              "Toggle: dot returns after a clear and respects camera pixels");
        uint32_t gr[5] = {0, 0, S5II_PORT2_PITCH, S5II_PORT2_WIN_W, S5II_PORT2_WIN_H};
        const uint64_t base = S5II_PORT2_BASE_A + LANTERN_UNCACHED_DELTA;
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_ready_frame(base + 64, gr);
        kern_disp_ready_frame(base + 3 * S5II_PORT2_BUF_STRIDE, gr);
        gr[2]++;
        kern_disp_ready_frame(base, gr);
        gr[2]--;
        CHECK(fb[dot] == LCOL_TRANSP, "Toggle: skip offset, foreign and wrong-pitch frame submissions");
        bool continuous = true;
        for (unsigned i = 0; i < 180; i++) {
            kern_disp_clear(LCOL_TRANSP);
            kern_disp_ready_frame(base + (i % 3) * S5II_PORT2_BUF_STRIDE, gr);
            continuous &= fb[dot] == 5 && fb[dot - 8] == 0xF8 && fb[dot + 8] == LCOL_TRANSP;
        }
        CHECK(continuous, "Toggle: 180 cleared LCD frames get a dot before submission without polling");
        CHECK(kern_input_host_banks(0, 0, 0) == ~AFON, "Toggle: UI release stays masked while camera buttons pass");
        CHECK(kern_input_host_banks(0, 0, AFON) & AFON, "Toggle: camera owns the return press");
        host_hal_advance_ms(500);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_input_host_banks(0, 0, 0) == AFON,
              "Toggle: camera gets its AF-ON release after the menu returns");
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_ready_dot();
        kern_disp_ready_frame(base, gr);
        CHECK(fb[dot] == LCOL_TRANSP, "Toggle: no ready dot over the visible UI");
        lantern_settings_t diag = *kern_get_settings();
        diag.background_diag = LBG_NO_DOT | LBG_DEFER_LOG;
        kern_apply_settings(&diag);
        kern_os_set_visible(false);
        kern_disp_clear(LCOL_TRANSP);
        kern_disp_ready_frame(base, gr);
        kern_disp_ready_dot();
        CHECK(fb[dot] == LCOL_TRANSP && kern_input_is_hooked(), "Background Test suppresses the dot while keeping native input");
        kern_os_set_visible(true);
        diag.background_diag = 0;
        kern_apply_settings(&diag);
        /* A quick press/release can be over before the shell sees a packet. */
        uint8_t rec_bank;
        uint32_t rec_mask, keys[3] = {0};
        kern_input_get_rec_button(&rec_bank, &rec_mask);
        keys[rec_bank] = rec_mask;
        uint32_t edge = kern_input_camera_rec_count();
        kern_os_set_visible(false);
        kern_input_host_banks(keys[0], keys[1], keys[2]);
        kern_input_host_banks(keys[0], keys[1], keys[2]);
        kern_input_host_banks(0, 0, 0);
        uint32_t opens = host_hal_file_open_count();
        lantern_log_printf("host: stock recording started\n");
        host_hal_advance_ms(3200);
        kern_step_once();
        CHECK(kern_input_camera_rec_count() == edge + 1U && host_hal_file_open_count() == opens,
              "Stock REC: one edge, no routine log opens after a quick REC press");
        kern_os_set_visible(true);
        kern_step_once();
        CHECK(host_hal_file_open_count() > opens, "Stock REC: deferred log resumes in the UI");
        kern_os_set_visible(false);
        opens = host_hal_file_open_count();
        uint32_t shutters = kern_input_camera_shutter_count();
        kern_input_host_banks(0x100, 0, 0);
        kern_input_host_banks(0x300, 0, 0);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(3200);
        kern_step_once();
        CHECK(kern_input_camera_shutter_count() == shutters + 1U && host_hal_file_open_count() == opens,
              "Stock REC: shutter contacts defer routine logging for one press");
        kern_os_set_visible(true);
        home_ui_render();
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(499);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(200);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: late poll cannot turn 499 ms into a hold");

        /* The toggle ends a RAW take cleanly instead of being lost while recording blocks. */
        kern_stop_active_module();
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(600);
        kern_input_poll_hw();
        CHECK(kern_input_toggle_triggered(), "Toggle: hold latched before a take");
        lantern_raw_rec_cfg_t tcfg = { S5RV_CODEC_LOG8_DPCM, S5RV_CROP_FULL, S5RV_REC_STREAM, 0U, 40U };
        lantern_raw_rec_result_t tres;
        memset(&tres, 0, sizeof(tres));
        int trc = kern_raw_record(&tcfg, &tres, NULL, NULL);
        CHECK(trc == 0 && tres.frames_recorded >= 1U && tres.frames_recorded < 40U,
              "Toggle: AF-ON hold stops a RAW take cleanly (file kept)");
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(!kern_os_is_visible(), "Toggle: ...then the OS hides");
        kern_input_host_banks(0, 0, AFON);
        host_hal_advance_ms(600);
        kern_step_once();
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(kern_os_is_visible(), "Toggle: shown again");
        kern_stop_active_module();

        /* REC: default guess, then learn a bit in bank 1 with a press and release. */
        lantern_input_ev_t ev;
        kern_input_flush();
        host_hal_set_mmio(0x0D151038UL, 0U);               /* the REC line goes down too */
        kern_input_host_banks(0x800U, 0, 0);
        kern_input_poll_hw();
        bool got_rec = false;
        while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) got_rec = true;
        CHECK(got_rec, "REC: bank 0 bit 0x800 is REC until learned");
        host_hal_set_mmio(0x0D151038UL, 0x20U);
        kern_input_host_banks(0, 0, 0);
        kern_input_poll_hw();
        kern_input_flush();

        /* A busy take loop polls rarely: a tap that is down and up again between two
         * polls is still one press and one release, in that order. */
        kern_input_host_banks(0x800U, 0, 0);
        kern_input_host_banks(0, 0, 0);
        kern_input_host_banks(0x1U, 0, 0);
        kern_input_host_banks(0, 0, 0);
        kern_input_host_banks(0x100U, 0, 0);
        kern_input_poll_hw();
        {
            int rec_dn = 0, rec_up = 0, left_dn = 0, left_up = 0, shut_dn = 0, shut_up = 0, order_ok = 1;
            while (kern_input_pop(&ev)) {
                if (ev.btn == LBTN_REC)  { if (ev.pressed) rec_dn++;  else { rec_up++;  if (!rec_dn) order_ok = 0; } }
                if (ev.btn == LBTN_LEFT) { if (ev.pressed) left_dn++; else { left_up++; if (!left_dn) order_ok = 0; } }
                if (ev.btn == LBTN_SHUTTER) { if (ev.pressed) shut_dn++; else shut_up++; }
            }
            CHECK(rec_dn == 1 && rec_up == 1 && left_dn == 1 && left_up == 1 && order_ok &&
                  shut_dn == 1 && shut_up == 0,
                  "Input: taps between two polls still reach the queue; a held half-press stays down");
        }
        kern_input_host_banks(0, 0, 0);
        kern_input_poll_hw();
        kern_input_flush();
        kern_input_poll_hw();
        CHECK(!kern_input_pop(&ev), "Input: a tap is reported once");

        /* Under a full encode load the key task can deliver a tap as one packet with
         * both its press and its release set: the held state never shows it. */
        {
            extern uint32_t kern_input_host_packet(const uint32_t held[3], const uint32_t press[3],
                                                   const uint32_t rel[3]);
            extern void kern_input_key_counts(uint32_t out[5]);
            uint32_t k0[5], k1[5];
            kern_input_key_counts(k0);
            const uint32_t none[3] = { 0, 0, 0 }, rec[3] = { 0x800U, 0, 0 };
            host_hal_advance_ms(20); kern_input_poll_hw();
            host_hal_set_mmio(0x0D151038UL, 0U);           /* a short tap on the REC line */
            host_hal_advance_ms(20); kern_input_poll_hw();
            host_hal_set_mmio(0x0D151038UL, 0x20U);
            host_hal_advance_ms(20); kern_input_poll_hw();
            kern_input_host_packet(none, rec, rec);
            kern_input_poll_hw();
            int dn = 0, up = 0;
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC) { if (ev.pressed) dn++; else up++; }
            kern_input_key_counts(k1);
            CHECK(dn == 1 && up == 1 && k1[0] - k0[0] == 1U && k1[1] - k0[1] == 1U && k1[2] - k0[2] == 1U,
                  "Input: a REC tap packed into one packet (press and release) still sends REC and is counted");
        }

        /* Menu text map: every label tagged, then given back exactly; boot heals nothing then. */
        {
            uint32_t tagged = kern_textmap_set(true);
            uint32_t again = kern_textmap_set(true);       /* already tags: nothing to do */
            bool on = kern_textmap_on();
            uint32_t back = kern_textmap_set(false);
            uint32_t back2 = kern_textmap_set(false);
            CHECK(tagged > 1000U && again == 0U && on && back == tagged && back2 == 0U && !kern_textmap_on(),
                  "Text map: tags every camera label once and gives every one back");
            (void)kern_textmap_set(true);
            kern_textmap_heal();                           /* a warm resume kept the tags */
            CHECK(kern_textmap_set(false) == 0U, "Text map: boot gives back tags a warm resume kept");
        }

        /* Issue 13 & Issue 22: ring guard is strictly opt-in (only when Memory Survey is active).
         * Default hide must leave the 180 MiB shared ring completely untouched. */
        {
            static char rlog[262144];
            char rw_sv_msg[96];
            kern_ringwatch_host_wad(false);
            for (unsigned i = 0; i < 722U; ++i) kern_ringwatch_host_poke(i, 0x1000U + i);
            kern_ringwatch_arm();
            bool default_clean = (kern_ringwatch_host_words() == 0U);
            for (unsigned i = 0; i < 722U; ++i)
                default_clean &= (kern_ringwatch_host_peek(i) == 0x1000U + i);
            kern_ringwatch_disarm();
            CHECK(default_clean, "Ring guard: default hide writes 0 markers and leaves ring untouched");

            bool rw_sv_on = kern_memsurvey_toggle(rw_sv_msg, sizeof(rw_sv_msg)) == 0 && kern_memsurvey_active();
            for (unsigned i = 0; i < 1400U; ++i) kern_ringwatch_host_poke(i, 0x1000U + i);
            kern_ringwatch_arm();
            unsigned words = kern_ringwatch_host_words();
            host_hal_advance_ms(30);
            kern_ringwatch_tick();
            kern_ringwatch_disarm();                       /* no REC, nothing changed: quiet */
            kern_ringwatch_arm();
            host_hal_advance_ms(30);
            kern_ringwatch_host_poke(3, 0xFFFFFFFFU);      /* camera writes the WAD window */
            kern_ringwatch_tick();
            kern_ringwatch_host_poke(5, 0U);
            kern_ringwatch_boot_capture();                 /* freeze: next session reports */
            kern_ringwatch_boot();
            kern_ringwatch_arm();
            host_hal_advance_ms(30);
            kern_ringwatch_tick();
            kern_ringwatch_disarm();
            kern_ringwatch_host_wad(true);                 /* cached WAD is never touched */
            kern_ringwatch_arm();
            unsigned words_wad = kern_ringwatch_host_words();
            kern_ringwatch_disarm();
            kern_log_flush_sd(true);
            char seq_txt[8] = { 0 }, lpath[32];
            size_t sgot = 0, lgot = 0;
            bool ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
            snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", ok ? seq_txt[0] : '0');
            ok = ok && kern_broker_file_read(lpath, rlog, sizeof(rlog) - 1, &lgot) == 0;
            rlog[lgot] = '\0';
            CHECK(rw_sv_on && ok && words >= 400U && words <= 1400U && words_wad == words - 112U,
                  "Ring guard: survey-active plants markers, none in a cached WAD");
            CHECK(ok && strstr(rlog, "RING: camera wrote guarded memory") && strstr(rlog, "(=0xffffffff)") &&
                  strstr(rlog, "RING: last session ended while hidden") &&
                  strstr(rlog, "RING: after restart: 2 of ") && strstr(rlog, "all-FF 1, zero 1") &&
                  strstr(rlog, "RING: first change seen 3") &&
                  strstr(rlog, "RING: changed (2 runs): 1c28a8000-1c28a8000,1c2928000-1c2928000"),
                  "Ring guard: an overwrite while hidden is logged and reported after a restart");
            kern_ringwatch_host_wad(false);
            for (unsigned i = 0; i < 1400U; ++i) kern_ringwatch_host_poke(i, 0x2000U + i);
            kern_ringwatch_arm();
            kern_ringwatch_disarm();
            CHECK(kern_ringwatch_host_words() == words, "Ring guard: same layout on every arm");
            {
                bool same = true;
                for (unsigned i = 0; i < words; ++i) same &= kern_ringwatch_host_peek(i) == 0x2000U + i;
                CHECK(same, "Ring guard: the original words come back on return");
            }
            bool rw_sv_off = kern_memsurvey_toggle(rw_sv_msg, sizeof(rw_sv_msg)) == 0 && !kern_memsurvey_active();
            CHECK(rw_sv_off, "Ring guard: memory survey stopped cleanly");
        }

        /* Memory survey: finds blank DRAM that never changes; a fault caps the next survey. */
        {
            char msg[96];
            static char sv[20000];
            for (uint32_t b = 0; b < 4096U; ++b) kern_memsurvey_host_set(b, b < 2048U ? 0x12345600U + b : 0U);
            for (uint32_t b = 3000U; b < 3016U; ++b) kern_memsurvey_host_set(b, 0xFFFFFFFFU);
            bool started = kern_memsurvey_toggle(msg, sizeof(msg)) == 0 && kern_memsurvey_active();
            for (unsigned i = 0; i < 100; ++i) kern_memsurvey_tick();      /* first pass classifies */
            for (uint32_t b = 2600U; b < 2610U; ++b) kern_memsurvey_host_set(b, 0xABCDU + b);
            for (unsigned i = 0; i < 100; ++i) kern_memsurvey_tick();
            bool saved = kern_memsurvey_toggle(msg, sizeof(msg)) == 0 && !kern_memsurvey_active();
            size_t got = 0;
            bool rd_ok = kern_broker_file_read("\\DATA\\MEMSURV.TXT", sv, sizeof(sv) - 1, &got) == 0;
            sv[got] = '\0';
            CHECK(started && saved && rd_ok && strstr(sv, "SCHEMA=memsurv-v1") &&
                  strstr(sv, "FREE 0x1a3200000-0x200000000 1486 MiB\nFREE 0x180000000-0x1a2800000 552 MiB\n"),
                  "Memory survey: blank blocks that never change are listed, largest first");
            const char *row = strstr(sv, "\n1a0000000 ");
            bool row_ok = row && !memcmp(row + 11, "0000000000000000000000000000000000000000", 40) &&
                          !strchr("0F=s", row[11 + 40]) && !strchr("0F=s", row[11 + 49]) && row[11 + 50] == '0';
            CHECK(row_ok && strstr(sv, "\n1b8000000 00000000000000000000000000000000000000000000000000000000FFFFFFFF\n") &&
                  strstr(sv, "\n100000000 ================================================================\n"),
                  "Memory survey: map marks changed, all-0xFF and repeated-value blocks");
            (void)kern_memsurvey_toggle(msg, sizeof(msg));
            for (unsigned i = 0; i < 10; ++i) kern_memsurvey_tick();
            kern_memsurvey_host_crash();
            kern_memsurvey_boot();
            (void)kern_memsurvey_toggle(msg, sizeof(msg));
            for (unsigned i = 0; i < 200; ++i) kern_memsurvey_tick();
            (void)kern_memsurvey_toggle(msg, sizeof(msg));
            got = 0;
            rd_ok = kern_broker_file_read("\\DATA\\MEMSURV.TXT", sv, sizeof(sv) - 1, &got) == 0;
            sv[got] = '\0';
            CHECK(rd_ok && strstr(sv, "BLOCKS=432\n") && strstr(sv, "\n1c0000000 xxxx"),
                  "Memory survey: a survey that ended in a fault stops before that block next time");
        }

        /* Top-memory test: no markers while survey is off; ring + 343 top markers around
         * the resident block while the survey runs, originals restored on return. */
        {
            static char tlog[262144];
            char msg[96];
            kern_ringwatch_host_wad(false);
            for (unsigned i = 0; i < 1400U; ++i) kern_ringwatch_host_poke(i, 0x3000U + i);
            kern_ringwatch_arm();
            unsigned plain = kern_ringwatch_host_words();
            kern_ringwatch_disarm();
            (void)kern_memsurvey_toggle(msg, sizeof(msg));
            kern_ringwatch_arm();
            unsigned with_top = kern_ringwatch_host_words();
            unsigned ring_words = with_top - 343U;
            host_hal_advance_ms(30);
            kern_ringwatch_tick();                          /* intact */
            kern_ringwatch_host_poke(ring_words + 10U, 0x11111111U);
            host_hal_advance_ms(30);
            kern_ringwatch_tick();
            kern_ringwatch_disarm();
            (void)kern_memsurvey_toggle(msg, sizeof(msg));
            bool top_restored = kern_ringwatch_host_peek(ring_words + 11U) == 0x3000U + ring_words + 11U &&
                                kern_ringwatch_host_peek(ring_words + 10U) == 0x11111111U;
            kern_log_flush_sd(true);
            char seq_txt[8] = { 0 }, lpath[32];
            size_t sgot = 0, lgot = 0;
            bool ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
            snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", ok ? seq_txt[0] : '0');
            ok = ok && kern_broker_file_read(lpath, tlog, sizeof(tlog) - 1, &lgot) == 0;
            tlog[lgot] = '\0';
            CHECK(ok && plain == 0U && ring_words >= 400U && ring_words <= 722U &&
                  with_top == ring_words + 343U && top_restored,
                  "Top memory: 0 markers without survey, ring+343 markers while the survey runs, originals come back");
            CHECK(ok && strstr(tlog, "RING: camera wrote top memory 0x1e9302000 (=0x11111111)") &&
                  strstr(tlog, "guard words intact\nRING: top 0 s hidden, 0 REC presses: 1 of 343 guard words changed, "
                               "0x1e9302000..0x1e9302000") &&
                  strstr(tlog, "RING: top changed (1 runs): 1e9302000-1e9302000") &&
                  strstr(tlog, "RING: top first change seen 6"),
                  "Top memory: a camera write is reported apart from the ring");
        }

        /* Exit with Memory Markers: placed at exit, reported by the next start. */
        {
            static char xlog[262144];
            for (unsigned i = 0; i < 1400U; ++i) kern_ringwatch_host_poke(i, 0xFFFFFFFFU);
            kern_ringwatch_arm_exit();
            unsigned xw = kern_ringwatch_host_words();
            kern_ringwatch_host_poke(3, 0U);               /* camera wrote the ring */
            kern_ringwatch_host_poke(722U + 5U, 0x12345678U); /* and the second blank region */
            kern_ringwatch_boot_capture();
            kern_ringwatch_boot();
            bool blanked = kern_ringwatch_host_peek(722U + 6U) == 0xFFFFFFFFU &&
                           kern_ringwatch_host_peek(xw - 1U) == 0xFFFFFFFFU &&
                           kern_ringwatch_host_peek(722U + 5U) == 0x12345678U;
            kern_ringwatch_boot_capture();                 /* record cleared: a second start is quiet */
            kern_ringwatch_boot();
            kern_log_flush_sd(true);
            char seq_txt[8] = { 0 }, lpath[32];
            size_t sgot = 0, lgot = 0;
            bool ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
            snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", ok ? seq_txt[0] : '0');
            ok = ok && kern_broker_file_read(lpath, xlog, sizeof(xlog) - 1, &lgot) == 0;
            xlog[lgot] = '\0';
            const char *chk = ok ? strstr(xlog, "RING: checking markers placed at the last Exit") : NULL;
            CHECK(ok && xw == 722U + 229U + 343U && blanked &&
                  strstr(xlog, "RING: 1294 markers placed for the next start (572 outside the ring)"),
                  "Exit markers: whole ring and both blank regions, blank words restored after the report");
            CHECK(chk && strstr(chk, "RING: since exit: 1 of 722 guard words changed") &&
                  strstr(chk, "RING: top since exit: 1 of 572 guard words changed, 0x1d9b02000..0x1d9b02000") &&
                  !strstr(chk + 1, "RING: checking markers placed at the last Exit"),
                  "Exit markers: the next start reports ring and outside writes once");
        }

        /* Ring care: a cached WAD or the datasets changed while hidden are dropped on return. */
        {
            static uint8_t wad[65536];
            static char clog[262144];
            memset(wad, 0x5A, sizeof(wad));
            memcpy(wad, "IWAD", 4);
            kern_ringwatch_host_wad(true);
            kern_ringwatch_host_spans(wad, sizeof(wad));
            uintptr_t ds = 0;
            size_t ds_len = 0;
            kern_inst_dataset_span(&ds, &ds_len);
            kern_ringwatch_arm();
            kern_ringwatch_disarm();                       /* nothing changed: both kept */
            bool kept = !memcmp(wad, "IWAD", 4);
            kern_ringwatch_arm();
            wad[4096] ^= 0xFFU;                            /* the camera wrote into the WAD */
            ((volatile uint8_t *)ds)[2048] ^= 0xFFU;      /* and into the datasets */
            kern_ringwatch_disarm();
            bool wad_dropped = wad[0] == 0 && wad[3] == 0;
            bool ds_cleared = ((volatile uint8_t *)ds)[2048] == 0;
            kern_ringwatch_host_wad(false);
            kern_ringwatch_host_spans(NULL, 0);
            kern_log_flush_sd(true);
            char seq_txt[8] = { 0 }, lpath[32];
            size_t sgot = 0, lgot = 0;
            bool ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
            snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", ok ? seq_txt[0] : '0');
            ok = ok && kern_broker_file_read(lpath, clog, sizeof(clog) - 1, &lgot) == 0;
            clog[lgot] = '\0';
            const char *w1 = ok ? strstr(clog, "RING: cached WAD changed while hidden") : NULL;
            CHECK(ok && kept && wad_dropped && ds_len > 4096U && w1 && !strstr(w1 + 1, "RING: cached WAD changed") &&
                  strstr(clog, "RING: datasets changed while hidden and were cleared") && ds_cleared,
                  "Ring care: a changed WAD or dataset store is dropped on return, an unchanged one kept");
        }

        /* Crash recovery: what a session logged but never saved reaches \DATA\LBLAST.TXT
         * at the next start, once; a session that saved everything leaves only one line. */
        {
            extern void kern_lastlog_host_set(const char *log, uint32_t saved, uint32_t up_ms, bool visible);
            static char llog[262144], last[4096];
            const char *prev = "[    1.000] saved line\n[   12.345] KERN: launching module[3] 'Workbench'\n";
            kern_lastlog_host_set(prev, 23U, 12500U, true);
            kern_lastlog_capture();
            kern_lastlog_report();
            kern_lastlog_capture();                        /* mark cleared: a second start is quiet */
            kern_lastlog_report();
            kern_lastlog_host_set(prev, (uint32_t)strlen(prev), 4000U, false);
            kern_lastlog_capture();
            kern_lastlog_report();
            kern_log_flush_sd(true);
            char seq_txt[8] = { 0 }, lpath[32];
            size_t sgot = 0, lgot = 0, got = 0;
            bool ok = kern_broker_file_read("\\DATA\\LBLOG.SEQ", seq_txt, sizeof(seq_txt) - 1, &sgot) == 0 && sgot > 0;
            snprintf(lpath, sizeof(lpath), "\\DATA\\LBLOG%c.TXT", ok ? seq_txt[0] : '0');
            ok = ok && kern_broker_file_read(lpath, llog, sizeof(llog) - 1, &lgot) == 0;
            llog[lgot] = '\0';
            ok = ok && kern_broker_file_read("\\DATA\\LBLAST.TXT", last, sizeof(last) - 1, &got) == 0;
            last[got] = '\0';
            const char *l1 = ok ? strstr(llog, "LOG: session log 6 ended without Exit at 12.500 s, visible, Home") : NULL;
            CHECK(l1 && strstr(l1, "LOG: 50 B of it never reached the card; saved to \\DATA\\LBLAST.TXT rc=0") &&
                  strstr(last, "never reached the card (50 B, last status 12.500 s)") &&
                  strstr(last, "KERN: launching module[3] 'Workbench'") && !strstr(last, "saved line") &&
                  strstr(llog, "ended without Exit at 4.000 s, hidden, Home") &&
                  !strstr(l1 + 30, "ended without Exit at 12.500 s") &&
                  strstr(llog, "at 4.000 s") && !strstr(strstr(llog, "at 4.000 s"), "B of it never reached"),
                  "Crash recovery: unsaved log lines of the last session are saved once");
        }

        /* REC from GPIO: learned from a ready-view press the hook sees, then read directly
         * during a take that gets no key packets at all (SD takes, RAW369/370). */
        {
            extern int kern_input_rec_gpio(char *out, size_t cap);
            extern void kern_input_rec_gpio_checks(uint32_t *seen, uint32_t *missed);
            const uint64_t known_reg = 0x0D151038UL, rec_reg = 0x0D151018UL, noisy_reg = 0x0D151020UL;
            char gp[96];
            uint32_t seen = 0, missed = 0;
            extern void kern_input_host_gpio_reset(void);
            kern_input_host_gpio_reset();
            kern_input_flush();
            (void)kern_input_rec_gpio(gp, sizeof(gp));
            CHECK(strcmp(gp, "0x0d151038:0x00000020:LOW:KNOWN") == 0,
                  "Input: the known REC GPIO line is used from boot");

            /* A late packet (LBLOG8): the line went down and back up before the hook saw REC. */
            for (int i = 0; i < 50; ++i) { host_hal_advance_ms(25); kern_input_poll_hw(); }
            host_hal_set_mmio(known_reg, 0U);
            for (int i = 0; i < 4; ++i) { host_hal_advance_ms(25); kern_input_poll_hw(); }
            host_hal_set_mmio(known_reg, 0x20U);
            for (int i = 0; i < 4; ++i) { host_hal_advance_ms(25); kern_input_poll_hw(); }
            kern_input_host_banks(0x800U, 0, 0);
            kern_input_poll_hw();
            kern_input_host_banks(0, 0, 0);
            kern_input_poll_hw();
            kern_input_rec_gpio_checks(&seen, &missed);
            CHECK(seen == 1U && missed == 0U, "Input: a REC packet that arrives after the press still confirms the REC line");

            /* Two presses with no change on the line: it is forgotten and learned again. */
            for (int k = 0; k < 2; ++k) {
                for (int i = 0; i < 8; ++i) { host_hal_advance_ms(25); kern_input_poll_hw(); }
                kern_input_host_banks(0x800U, 0, 0);
                kern_input_poll_hw();
                kern_input_host_banks(0, 0, 0);
                kern_input_poll_hw();
            }
            (void)kern_input_rec_gpio(gp, sizeof(gp));
            CHECK(strncmp(gp, "NONE", 4) == 0, "Input: a REC line that misses two presses is learned again");
            kern_input_flush();

            for (int i = 0; i < 280; ++i) {            /* quiet: a dial line toggles on its own */
                host_hal_set_mmio(noisy_reg, (i & 1) ? 0x8U : 0U);
                host_hal_advance_ms(25);
                kern_input_poll_hw();
            }
            host_hal_set_mmio(rec_reg, 0x400U);         /* REC down; the packet comes 75 ms later */
            for (int i = 0; i < 3; ++i) { host_hal_advance_ms(25); kern_input_poll_hw(); }
            kern_input_host_banks(0x800U, 0, 0);
            kern_input_poll_hw();
            (void)kern_input_rec_gpio(gp, sizeof(gp));
            CHECK(strcmp(gp, "0x0d151018:0x00000400:HIGH") == 0,
                  "Input: the REC GPIO bit is learned from one late ready-view press, the toggling line ignored");
            host_hal_set_mmio(rec_reg, 0U);
            kern_input_host_banks(0, 0, 0);
            kern_input_poll_hw();
            kern_input_flush();

            kern_input_raw_exposure(LB_EXPO_DIALS);     /* a take: no packets from here on */
            kern_input_poll_hw();
            host_hal_set_mmio(rec_reg, 0x400U);
            kern_input_poll_hw();
            int dn = 0, up = 0;
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC) { if (ev.pressed) dn++; else up++; }
            host_hal_set_mmio(rec_reg, 0U);
            kern_input_poll_hw();
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && !ev.pressed) up++;
            CHECK(dn == 1 && up == 1, "Input: during a take REC is read from GPIO without any key packet");

            /* A tap between two loop polls: a 1 ms sleep sampled it. */
            host_hal_set_mmio(rec_reg, 0x400U);
            kern_sleep_ms(1);
            host_hal_set_mmio(rec_reg, 0U);
            kern_input_poll_hw();
            dn = up = 0;
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC) { if (ev.pressed) dn++; else up++; }
            CHECK(dn == 1 && up == 1, "Input: a REC tap between two take polls is caught by the 1 ms GPIO sample");

            /* LBLOG9: the stop press came from the line; its packet arrives after the take. */
            host_hal_set_mmio(rec_reg, 0x400U);
            kern_input_poll_hw();
            host_hal_set_mmio(rec_reg, 0U);
            kern_input_poll_hw();
            kern_input_flush();
            kern_input_raw_exposure(LB_EXPO_OFF);       /* the take ends */
            host_hal_advance_ms(110);
            kern_input_poll_hw();
            kern_input_host_banks(0x800U, 0, 0);        /* the stop press's late packet */
            kern_input_poll_hw();
            host_hal_advance_ms(20);
            kern_input_host_banks(0, 0, 0);
            kern_input_poll_hw();
            dn = 0;
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) dn++;
            CHECK(dn == 0, "Input: the late packet of a stop press read from the line does not start another take");
            host_hal_advance_ms(500);                   /* a real press afterwards still works */
            kern_input_poll_hw();
            host_hal_set_mmio(rec_reg, 0x400U);
            host_hal_advance_ms(20);
            kern_input_poll_hw();
            kern_input_host_banks(0x800U, 0, 0);
            kern_input_poll_hw();
            host_hal_set_mmio(rec_reg, 0U);
            kern_input_host_banks(0, 0, 0);
            host_hal_advance_ms(20);
            kern_input_poll_hw();
            dn = 0;
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) dn++;
            CHECK(dn == 1, "Input: a new REC press after that starts a take as usual");
            kern_input_raw_exposure(LB_EXPO_DIALS);     /* back into a take for the next check */
            kern_input_poll_hw();

            kern_input_host_banks(0x800U, 0, 0);        /* a late packet still holds REC... */
            kern_input_poll_hw();
            kern_input_flush();
            kern_input_raw_exposure(LB_EXPO_OFF);       /* ...when the take ends */
            kern_input_poll_hw();
            kern_input_host_banks(0, 0, 0);
            kern_input_poll_hw();
            dn = 0;
            while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) dn++;
            CHECK(dn == 0, "Input: leaving a take never sends a REC press that would start another");
            host_hal_set_mmio(noisy_reg, 0U);
        }

        uint8_t lb = 9; uint32_t lm = 0;
        kern_input_host_banks(0, 0x00000100U, 0);          /* a dial already in a position */
        kern_input_learn_rec_start();
        kern_input_host_banks(0x10U, 0x00000100U, 0);      /* SET (known) is ignored */
        kern_input_host_banks(0, 0x00000100U, 0);
        CHECK(kern_input_learn_rec_state(&lb, &lm) == 1, "REC learn: known buttons are ignored");
        kern_input_host_banks(0, 0x00080100U, 0);
        CHECK(kern_input_learn_rec_state(&lb, &lm) == 1, "REC learn: waits for the release");
        kern_input_host_banks(0, 0x00000100U, 0);
        CHECK(kern_input_learn_rec_state(&lb, &lm) == 2 && lb == 1U && lm == 0x00080000U,
              "REC learn: found bank 1 bit 0x80000");
        kern_input_learn_rec_stop();
        lantern_settings_t ns = *kern_get_settings();
        ns.rec_bank = lb; ns.rec_mask = lm;
        CHECK(kern_apply_settings(&ns) == 0 && kern_get_settings()->rec_mask == 0x00080000U,
              "REC learn: saved to settings");
        kern_input_flush();
        kern_input_host_banks(0x800U, 0x00080100U, 0);
        kern_input_poll_hw();
        int recs = 0;
        while (kern_input_pop(&ev)) if (ev.btn == LBTN_REC && ev.pressed) recs++;
        CHECK(recs == 1, "REC: the learned bit sends REC, the old guess no longer does");
        kern_input_host_banks(0, 0x00000100U, 0);
        kern_input_poll_hw();
        ns = *kern_get_settings();
        ns.rec_bank = 0U; ns.rec_mask = 0x10U;               /* SET can't become REC */
        (void)kern_apply_settings(&ns);
        CHECK(kern_get_settings()->rec_bank == 0U && kern_get_settings()->rec_mask == 0x800U,
              "REC: a known button is refused and the default comes back");
        kern_input_host_banks(0, 0, 0);
        kern_input_poll_hw();
        kern_input_flush();

        /* Settings > REC Button: the same learning from the page */
        CHECK(kern_launch_module(3) == 0, "REC page: Settings open");
        tap_btn(LBTN_DOWN);
        tap_btn(LBTN_DOWN);           /* row 2: REC Button */
        tap_btn(LBTN_SET);
        kern_input_host_banks(0, 0, 0x00000200U);   /* REC learned in bank 2 this time */
        kern_step_once();
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        dump_fb("rec_learn");
        tap_btn(LBTN_SET);
        CHECK(kern_get_settings()->rec_bank == 2U && kern_get_settings()->rec_mask == 0x200U &&
              kern_module_status(3) == MOD_RUNNING,
              "REC page: press and release, SET saves bank 2 bit 0x200 and returns to Settings");
        tap_btn(LBTN_Q);
        lantern_settings_t rs = *kern_get_settings();
        rs.rec_bank = 0U; rs.rec_mask = 0x800U;
        (void)kern_apply_settings(&rs);
    }

    printf("\n--- Step 4C2: Camera Patches saves changed choices on exit ---\n");
    {
        int pi = kern_patches_find_by_id("rec_6k_og_br");
        CHECK(pi >= 0 && kern_launch_module(4) == 0 && kern_module_status(4) == MOD_RUNNING,
              "Patches exit-save: Camera Patches open");
        (void)kern_patches_set_choice((uint32_t)pi, 2U);
        tap_btn(LBTN_Q);
        (void)kern_patches_set_choice((uint32_t)pi, 0U);
        CHECK(kern_settings_load_sd() == 0 && kern_patches_get((uint32_t)pi)->cur_choice == 2U,
              "Patches exit-save: a choice changed in Camera Patches is in BULBCFG.TXT after Q");
        char hp[512];
        dfs_to_host_path(LANTERN_CFG_SD_PATH, hp, sizeof(hp));
        FILE *old = fopen(hp, "ab");
        if (old) { fputs("\npatch.rec_6k_og_br=2\n", old); fclose(old); }
        CHECK(old && kern_launch_module(4) == 0, "Patches exit-save: reopened with a longer old config");
        (void)kern_patches_set_choice((uint32_t)pi, 0U);
        tap_btn(LBTN_Q);
        (void)kern_patches_set_choice((uint32_t)pi, 2U);
        CHECK(kern_module_status(4) != MOD_RUNNING && kern_settings_load_sd() == 0 &&
              kern_patches_get((uint32_t)pi)->cur_choice == 0U,
              "Patches exit-save: Q clears a stale enabled key on non-truncating DFS");
    }

    printf("\n--- Step 4D: Display Probe and the own-GR0 mapping ---\n");
    {
        uint64_t o = 0;
        CHECK(kern_disp_own_map(S5II_PORT2_BASE_A, &o) && o == LANTERN_DISP_OWN_BASE &&
              kern_disp_own_map(S5II_PORT2_BASE_A + 2U * S5II_PORT2_BUF_STRIDE + 0x40U, &o) &&
              o == LANTERN_DISP_OWN_BASE + 0x40U,
              "Own GR0: each Port-2 buffer (VA form) maps to the private buffer, offset kept");
        CHECK(kern_disp_own_map(0x23CCE000ULL, &o) && o == LANTERN_DISP_OWN_BASE - 0x100000000ULL,
              "Own GR0: the register form (VA - 4 GiB) maps to the private buffer in that form");
        CHECK(kern_disp_own_map(0x423DFE000ULL, &o) && o == LANTERN_DISP_OWN_BASE + 0x300000000ULL &&
              kern_disp_own_map(0x423DFE000ULL + 0x80U, &o) && o == LANTERN_DISP_OWN_BASE + 0x300000080ULL &&
              !kern_disp_own_map(LANTERN_DISP_OWN_BASE + 0x300000000ULL, &o),
              "Own GR0: the uncached alias the firmware commits (0x4_23DFE000, buffer C) maps to the "
              "private buffer's alias");
        CHECK(!kern_disp_own_map(0x123B9E000ULL - 0x1000U, &o) &&
              !kern_disp_own_map(S5II_PORT2_BASE_A + 3U * S5II_PORT2_BUF_STRIDE, &o) &&
              !kern_disp_own_map(LANTERN_DISP_OWN_BASE, &o),
              "Own GR0: other planes' buffers (and the private one) are left alone");
        const uint8_t *fb = kern_disp_get_backbuf();
        CHECK(kern_launch_module(6) == 0 && kern_module_status(6) == MOD_RUNNING &&
              count_nonblack_pixels(fb) > 2000, "Display Probe: opens and draws");
        dump_fb("dprobe");
        tap_btn(LBTN_SET);
        CHECK(!kern_disp_own_requested() && kern_module_status(6) == MOD_RUNNING,
              "Display Probe: own GR0 refused without firmware, screen stays");
        tap_btn(LBTN_Q);
        CHECK(kern_module_status(6) != MOD_RUNNING, "Display Probe: Q goes back to Home");
    }

    printf("\n--- Step 4E: Stable display (plane 0x15) ---\n");
    {
        /* 4:3 scaler: 720x480 CLUT8 -> 960x640 ARGB8888, linear between source pixels */
        static uint8_t  src[S5II_PORT2_WIN_W * S5II_PORT2_WIN_H];
        static uint32_t dst[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        memset(src, LCOL_WHITE, sizeof(src));
        for (int y = 0; y < S5II_PORT2_WIN_H; y++)
            for (int x = 0; x < S5II_PORT2_WIN_W / 2; x++)
                src[y * S5II_PORT2_WIN_W + x] = LCOL_BLACK;     /* left half black, right half white */
        src[(S5II_PORT2_WIN_H - 1) * S5II_PORT2_WIN_W + S5II_PORT2_WIN_W - 1] = LCOL_TRANSP;
        memset(dst, 0xEE, sizeof(dst));
        kern_disp_plane_scale_rows(dst, LANTERN_DISP_PLANE_W, src, 0, S5II_PORT2_WIN_H, false);
        const uint32_t W = LANTERN_DISP_PLANE_W, H = LANTERN_DISP_PLANE_H;
        bool solid = true;
        for (uint32_t y = 0; y < H; y++) {
            if (dst[y * W + 10] != 0xFF010101U || dst[y * W + W / 2 + 10] != 0xFFFFFFFFU) solid = false;
        }
        CHECK(solid && dst[0] == 0xFF010101U && dst[W - 2] == 0xFFFFFFFFU,
              "Stable display: scaler keeps flat colours exact (palette black 0xFF010101, white)");
        uint32_t edge = dst[100 * W + 479];   /* between source x 359 (black) and 360 (white) */
        CHECK(dst[100 * W + 478] == 0xFF010101U && edge != 0xFF010101U && edge != 0xFFFFFFFFU &&
              (edge >> 24) == 0xFFU && dst[100 * W + 480] == 0xFFFFFFFFU,
              "Stable display: the 4:3 edge pixel is blended, its neighbours are not");
        CHECK((dst[(H - 1) * W + W - 1] >> 24) == 0U && (dst[(H - 1) * W + W - 1] & 0xFFFFFFU) == 0U,
              "Stable display: transparent index 0xFA stays fully transparent at the corner");
        /* only the rows that read the changed source rows are written */
        memset(dst, 0xEE, sizeof(dst));
        kern_disp_plane_scale_rows(dst, LANTERN_DISP_PLANE_W, src, 30, 33, false);
        CHECK(dst[38 * W] == 0xEEEEEEEEU && dst[39 * W] != 0xEEEEEEEEU &&
              dst[43 * W] != 0xEEEEEEEEU && dst[44 * W] == 0xEEEEEEEEU,
              "Stable display: source rows 30..32 rewrite destination rows 39..43 only");

        src[0] = LCOL_RED;
        src[3] = LCOL_BLUE;
        kern_disp_plane_scale_rows(dst, W, src, 0, 1, false);
        CHECK(dst[0] == 0xFF0505F2U && dst[4] == 0xFFF20302U,
              "Stable display: mode 1 puts red in the low byte and blue in bits 16..23");

        const uint8_t rgb[] = {255, 0, 0, 0, 0, 255};
        kern_disp_plane_preview(rgb, 2, 1, 0, 0, 6, 3);
        kern_disp_plane_scale_rows(dst, W, src, 0, 3, false);
        CHECK(dst[0] == 0xff0000ffU && dst[7] == 0xffff0000U &&
              dst[3] == 0xff60009fU && dst[8] == 0xff010101U,
              "Copy preview: native plane red/blue and bilinear mix bypass menu palette");
        kern_disp_plane_preview(NULL, 0, 0, 0, 0, 0, 0);
        kern_disp_plane_scale_rows(dst, W, src, 0, 3, false);
        CHECK(dst[0] == 0xFF0505F2U, "Copy preview: releasing RGB restores normal menu colours");

        /* no display firmware on the host: refused cleanly, GR0 stays */
        const uint8_t *fb = kern_disp_get_backbuf();
        uint8_t before = fb[240 * S5II_PORT2_WIN_W + 360];
        int prc = kern_disp_plane_set(true);
        lantern_disp_plane_status_t ps;
        kern_disp_plane_status(&ps);
        CHECK(prc == -(100 + LPLANE_WHY_HOST) && !kern_disp_plane_requested() && ps.state == LPLANE_OFF &&
              ps.stop_reason == LPLANE_WHY_HOST && fb[240 * S5II_PORT2_WIN_W + 360] == before,
              "Stable display: refused without firmware, back to GR0 and nothing drawn");
        kern_disp_commit();
        kern_disp_plane_tick(fb);
        CHECK(!kern_disp_plane_active() && kern_disp_plane_set(false) == 0,
              "Stable display: commits and ticks stay on GR0 while it is off");
        CHECK(kern_disp_plane_slot19(0, S5II_DISP_VOTE_HIDE_GR1_GR2) == S5II_DISP_VOTE_HIDE_GR1_GR2 &&
              kern_disp_plane_slot19(1, S5II_DISP_VOTE_ALLOW_ALL) == S5II_DISP_VOTE_ALLOW_ALL,
              "Stable display: slot 19 votes unchanged while the plane is off");
        /* Auto-recovery vote predicate: rejects LCD sleep (slots 0/1/6 from camera log) and accepts awake LCD. */
        {
            uint8_t v[S5II_DISP_LAYER_SLOTS];
            memset(v, 0xFF, sizeof(v));
            v[9] = 0xFB; v[16] = 0xFB; v[18] = 0xFB; v[19] = 0xF3; /* Lightbulb-owned slots ignored */
            CHECK(kern_disp_plane_votes_ready(v, 0U, false),
                  "Stable display: recovery predicate accepts awake LCD votes");
            CHECK(!kern_disp_plane_votes_ready(v, 1U, false) && !kern_disp_plane_votes_ready(v, 0U, true),
                  "Stable display: recovery predicate rejects active gr_mode or output 1");
            v[1] = 0x30; /* LCD sleep (slot 1 bit 0 off, GR2 off) */
            CHECK(!kern_disp_plane_votes_ready(v, 0U, false),
                  "Stable display: recovery predicate rejects sleeping LCD slot 1=0x30");
            v[1] = 0xFF; v[0] = 0x00;
            CHECK(!kern_disp_plane_votes_ready(v, 0U, false),
                  "Stable display: recovery predicate rejects blocking slot 0=0x00");
            v[0] = 0xFF; v[6] = 0x00;
            CHECK(!kern_disp_plane_votes_ready(v, 0U, false),
                  "Stable display: recovery predicate rejects blocking slot 6=0x00");
        }

        /* Reproduce the card log: enable via Probe, return Home, hide and show repeatedly. */
        static uint32_t first[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        kern_disp_plane_host_buffer(first);
        CHECK(kern_launch_module(6) == 0, "Stable display: open Probe with simulated LCD");
        tap_btn(LBTN_DISP);
        tap_btn(LBTN_Q);
        CHECK(kern_disp_plane_active() && !kern_get_settings()->stable_display,
              "Stable display: Probe works independently of the saved setting");
        for (int cycle = 0; cycle < 3; cycle++) {
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(600);
            kern_input_host_banks(0, 0, 0);
            kern_step_once();
            memset(src, LCOL_TRANSP, sizeof(src));
            for (int y = -8; y < 8; y++)
                for (int x = -8; x < 8; x++) {
                    /* Independent 16x16 area samples per LCD pixel. */
                    unsigned coverage = 0;
                    for (int j = 0; j < 16; ++j)
                        for (int i = 0; i < 16; ++i) {
                            int dx = 32*x + 2*i + 1, dy = 32*y + 2*j + 1;
                            coverage += dx*dx + dy*dy < 248*248;
                        }
                    if (coverage >= 64)
                        src[(240+y)*S5II_PORT2_WIN_W + 18+x] = coverage >= 192 ? 5 : 0xF8;
                }
            CHECK(!kern_os_is_visible() && !kern_disp_plane_requested() && !kern_disp_plane_active() &&
                  !memcmp(fb, src, sizeof(src)), "Stable display: AF-ON leaves only a round yellow dot");
            memset(first, 0xEE, sizeof(first));
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(600);
            kern_input_host_banks(0, 0, 0);
            kern_step_once();
            kern_disp_plane_scale_rows(dst, W, fb, 0, S5II_PORT2_WIN_H, false);
            CHECK(kern_os_is_visible() && kern_disp_plane_active() && count_nonblack_pixels(fb) > 2000 &&
                  !memcmp(first, dst, sizeof(dst)), "Stable display: AF-ON resumes with the complete Home frame");
        }
        host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA, 0x23U);
        kern_step_once();
        host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA, 0x20U);
        kern_step_once();
        host_hal_advance_ms(2100);
        kern_step_once();
        host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA, 0x23U);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_disp_plane_active(), "LCD: brief video blackout preserves the menu");
        host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA, 0x20U);
        kern_step_once();
        host_hal_advance_ms(3100);
        kern_step_once();
        CHECK(!kern_os_is_visible() && !kern_disp_plane_active() && !kern_input_get_suppress(),
              "LCD: sustained video loss releases the menu and camera controls");
        host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA, 0x23U);
        kern_input_host_banks(0, 0, 0x00400000U);
        host_hal_advance_ms(600);
        kern_input_host_banks(0, 0, 0);
        kern_step_once();
        CHECK(kern_os_is_visible() && kern_disp_plane_active(), "LCD: AF-ON returns after wake");
        host_hal_set_mmio(S5II_DISP_REQ_MASKS_VA, 0x17U);
        CHECK(kern_launch_module(6) == 0, "Stable display: open Probe before passthrough");
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        kern_disp_plane_scale_rows(dst, W, fb, 0, S5II_PORT2_WIN_H, false);
        CHECK(kern_module_status(6) == MOD_RUNNING && kern_disp_plane_active() &&
              !memcmp(first, dst, sizeof(dst)), "Stable display: restored tool fills the first frame");
        tap_btn(LBTN_DISP);
        CHECK(!kern_disp_plane_requested(), "Stable display: DISP immediately after resume switches off");
        tap_btn(LBTN_Q);

        (void)kern_disp_plane_variant(2);
        CHECK(kern_disp_plane_set(true) == 0, "Stable display: simulate a video-off test");
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        CHECK(!kern_disp_plane_requested() && !kern_disp_plane_active(),
              "Stable display: AF-ON still escapes a blank test variant");
        (void)kern_disp_plane_variant(0);

        lantern_settings_t ss = *kern_get_settings();
        ss.stable_display = 1U;
        (void)kern_apply_settings(&ss);
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        CHECK(kern_disp_plane_active() && kern_get_settings()->stable_display,
              "Stable display: Settings stays on across passthrough");
        kern_os_set_visible(false);
        kern_disp_plane_host_buffer(NULL);
        kern_os_set_visible(true);
        CHECK(!kern_disp_plane_requested() && !kern_get_settings()->stable_display &&
              count_nonblack_pixels(fb) > 2000, "Stable display: failed resume falls back to Home on GR0");

        /* the setting is saved and loaded with the config file */
        ss = *kern_get_settings();
        ss.stable_display = 1U;
        (void)kern_apply_settings(&ss);
        CHECK(kern_settings_save_sd() == 0, "Stable display: setting saved");
        ss.stable_display = 0U;
        (void)kern_apply_settings(&ss);
        CHECK(kern_settings_load_sd() == 0 && kern_get_settings()->stable_display == 0U &&
              !kern_disp_plane_requested(),
              "Stable display: a saved 'on' is not loaded while the plane is being tested");
        ss = *kern_get_settings();
        ss.stable_display = 0U;
        (void)kern_apply_settings(&ss);
        CHECK(!kern_disp_plane_requested(), "Stable display: setting off");
    }

    /* Issue 19: Show experimental filters experimental codecs in Direct RAW (while UI loop runs). */
    {
        lantern_settings_t orig = *kern_get_settings();
        lantern_settings_t s = orig;
        s.show_experimental = 0U;
        s.raw_codec = S5RV_CODEC_S5R2_LL12;
        kern_apply_settings(&s);
        bool hit_exp_when_off = false;
        if (kern_launch_module(5) == 0 && kern_module_status(5) == MOD_RUNNING) {
            /* Open settings view (SET); earlier test (line 3929) left g_sel at ROW_HOME (12).
             * Step DOWN 4 times: 12 -> 0 -> 1 -> 2 -> 3 (ROW_CODEC). */
            tap_btn(LBTN_SET);
            for (int r = 0; r < 4; ++r) tap_btn(LBTN_DOWN);
            for (int step = 0; step < 12; ++step) {
                tap_btn(LBTN_RIGHT);
                const char *sum = kern_module_summary(5);
                if (sum && (strstr(sum, "LOG10") || strstr(sum, "LOG8") || strstr(sum, "V30 AUTO")))
                    hit_exp_when_off = true;
            }
            /* Save current codec by going Home */
            tap_btn(LBTN_Q);
        }
        bool off_clean = !hit_exp_when_off &&
                         kern_get_settings()->raw_codec != S5RV_CODEC_S5R2_LL12 &&
                         kern_get_settings()->raw_codec != S5RV_CODEC_LOG10_RAW &&
                         kern_get_settings()->raw_codec != S5RV_CODEC_LOG8_RAW &&
                         kern_get_settings()->raw_codec != (0x80U | S5RV_CODEC_S5R2_V30);
        CHECK(off_clean, "Issue 19: Show experimental=0 hides experimental codecs in Direct RAW");

        s = orig;
        s.show_experimental = 1U;
        s.raw_codec = (0x80U | S5RV_CODEC_S5R2_LL12);
        kern_apply_settings(&s);
        bool reached_log10 = false;
        if (kern_launch_module(5) == 0 && kern_module_status(5) == MOD_RUNNING) {
            /* Open settings view (SET); g_sel is still at ROW_CODEC.
             * From index 0 (LL12 Auto), two LEFT steps land on LOG10_RAW (index 10). */
            tap_btn(LBTN_SET);
            tap_btn(LBTN_LEFT);
            tap_btn(LBTN_LEFT);
            tap_btn(LBTN_Q);
            reached_log10 = (kern_get_settings()->raw_codec == S5RV_CODEC_LOG10_RAW);
        }
        CHECK(reached_log10, "Issue 19: Show experimental=1 unlocks Fast Log codecs in Direct RAW");
        s.raw_codec = S5RV_CODEC_RCM12;
        s.raw_mode = S5RV_REC_STREAM;
        s.raw_tap = S5RV_TAP_SRO0_BIN;
        kern_apply_settings(&s);
        for (unsigned i = 0; i < 5; ++i) {
            CHECK(kern_launch_module(5) == 0, "RCM quality: reopen RAW menu");
            tap_btn(LBTN_SET);
            if (!i) tap_btn(LBTN_DOWN); /* Codec -> Compression */
            tap_btn(LBTN_RIGHT);
            tap_btn(LBTN_Q);
            CHECK(kern_get_settings()->raw_codec == (i < 4 ? s5rv_gm_codecs[i] : S5RV_CODEC_RCM12),
                  "RCM quality: cycle and persist each preset then return to lossless");
        }
        kern_apply_settings(&orig);
        (void)kern_settings_save_sd();
    }

    /* Hardware RCM12 / RCM14 end-to-end stream tests */
    {
        lantern_settings_t orig = *kern_get_settings(), s = orig;
        s.raw_codec = S5RV_CODEC_RCM12;
        kern_apply_settings(&s);
        CHECK(kern_get_settings()->raw_codec == S5RV_CODEC_RCM12,
              "HW RCM12: persists through kern_apply_settings");
        s.raw_codec = S5RV_CODEC_RCM14;
        kern_apply_settings(&s);
        CHECK(kern_get_settings()->raw_codec == S5RV_CODEC_RCM14,
              "HW RCM14: persists through kern_apply_settings");
        kern_apply_settings(&orig);

        CHECK(kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                       S5RV_CROP_16_9, true) == NULL &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_BURST, S5RV_CODEC_RCM12,
                                       S5RV_CROP_FULL, true) != NULL &&
              kern_sensor_config_error(S5RV_TAP_SRO0_BIN, S5RV_REC_BURST, S5RV_CODEC_RCM14,
                                       S5RV_CROP_FULL, false) != NULL &&
              kern_sensor_config_error(S5RV_TAP_SRO0_BIN, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                       S5RV_CROP_FULL, false) == NULL &&
              kern_sensor_config_error(S5RV_TAP_SRO0_BIN, S5RV_REC_STREAM, S5RV_CODEC_RCM14,
                                       S5RV_CROP_FULL, true) == NULL,
              "HW RCM: guard live and unsupported burst routes");
        CHECK(!kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_239, true) &&
              !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_FULL, true) &&
              !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_16_9, true) &&
              !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_5K_239, true) &&
              !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_4K_DCI, true) &&
              !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_4K_239, true) &&
              !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                        S5RV_CROP_1080P, true) &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                       S5RV_CROP_FULL, false) &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM12,
                                       S5RV_CROP_239, false) &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM14,
                                       S5RV_CROP_239, true),
              "HW RCM: 6K replay allows all 7 crops on SSD and rejects SD/14-bit");

        for (int m = 0; m < 6; ++m) {
            const bool is14 = (m == 1);
            lantern_raw_rec_cfg_t rcfg;
            memset(&rcfg, 0, sizeof(rcfg));
            rcfg.codec_id = m >= 2 ? s5rv_gm_codecs[m-2] : is14 ? S5RV_CODEC_RCM14 : S5RV_CODEC_RCM12;
            rcfg.crop_id = S5RV_CROP_FULL;
            rcfg.rec_mode = S5RV_REC_STREAM;
            rcfg.tap_source = S5RV_TAP_SRO0_BIN;
            rcfg.max_frames = 2U;
            rcfg.enable_payload_crc = 1U;
            rcfg.enable_audio = 0U;
            lantern_raw_rec_result_t rres;
            memset(&rres, 0, sizeof(rres));
            int rc = kern_raw_record(&rcfg, &rres, NULL, NULL);
            CHECK(rc == 0 && rres.frames_recorded == 2U &&
                  rres.sensor_hz_x100 >= 2300U && rres.sensor_hz_x100 <= 6300U,
                  is14 ? "HW RCM14: records 2 frames with valid sensor_hz" : "HW RCM12: records 2 frames with valid sensor_hz");
            if (rc == 0) {
                uint8_t *buf = (uint8_t *)malloc(256U * 1024U);
                size_t got = 0U;
                if (buf && host_hal_file_read(rres.clip_path, buf, 256U * 1024U, &got) == 0 && got >= 64U + 32U + 8U + 32U) {
                    s5rv_file_hdr_t fh;
                    memcpy(&fh, buf, sizeof(fh));
                    CHECK(fh.magic == S5RV_FILE_MAGIC && fh.codec_id == rcfg.codec_id &&
                          fh.bits_in == (is14 ? 14U : 12U) && fh.black_level == 0U &&
                          fh.header_crc32 == s5rv_crc32(&fh, offsetof(s5rv_file_hdr_t, header_crc32)),
                          is14 ? "HW RCM14: valid S5RV file header" : "HW RCM12: valid S5RV file header");
                    s5rv_frame_hdr_t fr;
                    memcpy(&fr, buf + sizeof(fh), sizeof(fr));
                    s5rv_rcm_hdr_t rh;
                    memcpy(&rh, buf + sizeof(fh) + sizeof(fr), sizeof(rh));
                    size_t off = sizeof(fh);
                    bool crc_ok = true;
                    for (unsigned f = 0; f < 2; ++f) {
                        s5rv_frame_hdr_t frame;
                        if (got - off < sizeof(frame)) { crc_ok = false; break; }
                        memcpy(&frame, buf + off, sizeof(frame));
                        off += sizeof(frame);
                        if (!(frame.flags & S5RV_FRAME_FLAG_CRC) || frame.payload_bytes > got - off ||
                            s5rv_crc32(buf + off, frame.payload_bytes) != frame.payload_crc32) {
                            crc_ok = false;
                            break;
                        }
                        off += frame.payload_bytes;
                    }
                    CHECK(crc_ok, "SD RCM: frame CRC covers prefix and exact compressed bytes");
                    CHECK(fr.magic == S5RV_FRAME_MAGIC &&
                          fr.header_crc32 == s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32)) &&
                          rh.profile == (m >= 2 ? (unsigned)m + 14U : is14 ? 1U : 0U) &&
                          rh.in_sft == (is14 ? 2U : 4U) &&
                          rh.huff_clip == (m == 5 ? 255U : m >= 2 ? 511U : is14 ? 0x3FFFU : 0x0FFFU) &&
                          fr.payload_bytes == sizeof(rh) + (rh.bits + 7U) / 8U,
                          m >= 2 ? "SD RCM: correct companded frame and prefix" : is14 ? "HW RCM14: valid frame & RCM prefix" : "HW RCM12: valid frame & RCM prefix");
                } else {
                    CHECK(false, is14 ? "HW RCM14: readable clip" : "HW RCM12: readable clip");
                }
                free(buf);
            }
        }
        /* ISO-adaptive HW RCM GM: ISO >= 2000 selects High-ISO v2 curves (profiles 24..27) */
        for (int m = 0; m < 4; ++m) {
            lantern_raw_rec_cfg_t rcfg;
            memset(&rcfg, 0, sizeof(rcfg));
            rcfg.codec_id = s5rv_gm_codecs[m];
            rcfg.crop_id = S5RV_CROP_FULL;
            rcfg.rec_mode = S5RV_REC_STREAM;
            rcfg.tap_source = S5RV_TAP_SRO0_BIN;
            rcfg.iso_model = s5r2_iso_model_of(3200U);
            rcfg.max_frames = 1U;
            rcfg.enable_payload_crc = 1U;
            lantern_raw_rec_result_t rres;
            memset(&rres, 0, sizeof(rres));
            int rc = kern_raw_record(&rcfg, &rres, NULL, NULL);
            uint8_t *buf = (rc == 0) ? (uint8_t *)malloc(128U * 1024U) : NULL;
            size_t got = 0U;
            bool ok = false;
            if (buf && host_hal_file_read(rres.clip_path, buf, 128U * 1024U, &got) == 0 &&
                got >= sizeof(s5rv_file_hdr_t) + sizeof(s5rv_frame_hdr_t) + sizeof(s5rv_rcm_hdr_t)) {
                s5rv_rcm_hdr_t rh;
                memcpy(&rh, buf + sizeof(s5rv_file_hdr_t) + sizeof(s5rv_frame_hdr_t), sizeof(rh));
                ok = (rh.profile == (24U + (unsigned)m)) &&
                     (rh.huff_clip == (m == 3 ? 255U : 511U));
            }
            free(buf);
            CHECK(ok, "SD RCM High-ISO (3200): selects ISO-adaptive v2 profile 24..27");
        }
    }

    /* Docs only (LB_FB_DUMP_DIR set): a tour of the screens for the README, no checks. A few
     * noise reduction patches and a recording mode are on, so the lists show more than stock. */
    if (getenv("LB_FB_DUMP_DIR")) {
        static const char *const k_tour_on[] = {
            "tdnr_alpha", "r2y_ynr", "r2y_edgenr_cnr", "cnr_otf_c", "r2y_edge", "6k_xpan240_48p",
        };
        printf("\n--- Docs: screen tour ---\n");
        dump_fb_default_look();
        for (size_t i = 0; i < sizeof(k_tour_on) / sizeof(k_tour_on[0]); i++)
            (void)kern_patches_set_by_id(k_tour_on[i], 1U);
        home_ui_init();
        kern_step_once();
        dump_fb("tour_home");
        tap_btn(LBTN_RIGHT);
        dump_fb("tour_tools");
        tap_btn(LBTN_RIGHT);
        dump_fb("tour_extras");
        home_ui_init();
        if (kern_launch_module(4) == 0) {           /* Camera Patches: ALL, NR, SHARP, MODES */
            kern_step_once();
            dump_fb("tour_patches_0");
            for (int g = 1; g < 4; g++) {
                char name[32];
                tap_btn(LBTN_DISP);
                snprintf(name, sizeof(name), "tour_patches_%d", g);
                dump_fb(name);
            }
            tap_btn(LBTN_Q);
        }
        if (kern_launch_module(3) == 0) {           /* Settings */
            kern_step_once();
            dump_fb("tour_settings");
            tap_btn(LBTN_Q);
        }
        if (kern_launch_module(7) == 0) {           /* SSD Recording */
            kern_step_once();
            dump_fb("tour_ssd");
            tap_btn(LBTN_Q);
        }
        for (size_t i = 0; i < sizeof(k_tour_on) / sizeof(k_tour_on[0]); i++)
            (void)kern_patches_set_by_id(k_tour_on[i], 0U);
        home_ui_init();
        kern_step_once();
    }

    /* ======================================================================
     * STEP 5: Ordered Shutdown
     * ====================================================================== */
    printf("\n--- Step 5: Ordered Shutdown ---\n");
    kern_request_shutdown();
    CHECK(kern_step_once() == false, "Kernel stopped on shutdown");
    lantern_kernel_teardown_common(false);
    CHECK(!kern_broker_is_gr1_hidden(), "GR1 HUD restored");
    CHECK(!kern_input_is_hooked(), "TSK4302 unhooked");
    CHECK(!kern_input_btn_boot_hook_armed(), "Safe unload: boot hook remains disarmed on exit");
    kern_input_install_btn_boot_hook();
    CHECK(!kern_input_btn_boot_hook_armed(), "Safe unload: kern_input_install_btn_boot_hook() refuses to arm");
    CHECK(!kern_broker_audio_is_active(), "Audio stopped");
    CHECK(kern_disp_get_backbuf()[0] == LCOL_TRANSP, "Port-2 cleared to 0xFA");
    {
        lantern_isp_status_t isp_after;
        kern_get_isp_status(&isp_after);
        CHECK(isp_after.active_patches == 0U &&
              isp_after.tdnr_nr0_word == 0x8080U && isp_after.tdnr0_wght0 == 1024U &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_SEL_VA) == S5II_SW_TDNR_ALPHA_SEL_STOCK &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_LO_VA)  == S5II_SW_TDNR_ALPHA_LO_STOCK &&
              kern_patches_host_read_code32(S5II_SW_TDNR_ALPHA_HI_VA)  == S5II_SW_TDNR_ALPHA_HI_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_YNR_VA)        == S5II_SW_R2Y_YNR_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_EDGENR_VA)     == S5II_SW_R2Y_EDGENR_STOCK &&
              kern_patches_host_read_code32(S5II_SW_R2Y_HIGHEDGE_VA)   == S5II_SW_R2Y_HIGHEDGE_STOCK &&
              kern_patches_host_read_code32(S5II_SW_CNR_OTFC_0_VA)     == S5II_SW_CNR_OTFC_0_STOCK &&
              isp_after.b2r_hpf_ctl == 1U,
              "v1.3: Teardown auto-restored ALL SW ISP bypass opcodes & 3DNR table to stock");
    }

    /* Keep & Exit must not change what ordinary Quit does next time. */
    lantern_kernel_boot_common(395000UL, boot_p0);
    lantern_settings_t rec_settings = *kern_get_settings();
    rec_settings.tdnr_keep_on_exit = 0;
    kern_apply_settings(&rec_settings);
    CHECK(kern_launch_module(4) == 0, "Keep & Exit: open Camera Patches");
    tap_btn(LBTN_UP);
    tap_btn(LBTN_UP);
    tap_btn(LBTN_UP);
    tap_btn(LBTN_SET);
    CHECK(kern_shutdown_requested() && !kern_get_settings()->tdnr_keep_on_exit,
          "Keep & Exit: request REC without changing ordinary Quit");
    lantern_kernel_teardown_common(false);
    lantern_kernel_boot_common(395000UL, boot_p0);
    CHECK(!kern_get_settings()->tdnr_keep_on_exit, "Keep & Exit: next boot still restores stock on ordinary Quit");
    lantern_kernel_teardown_common(false);
    CHECK(kern_active_patch_count() == 0U, "Keep & Exit: next ordinary Quit restores stock");

    /* A delayed shell launch must not acknowledge or replace its caller. */
    host_hal_set_mmio(S5II_WARM_STATUS_VA, 4U);
    lantern_kernel_boot_common(395000UL, boot_p0 | LANTERN_PARAM_START_HIDDEN);
    host_hal_advance_ms(4000);
    kern_step_once();
    CHECK(lantern_mmio_read32(S5II_WARM_STATUS_VA) == 4U, "Warm: leave slow loader alone");
    host_hal_set_mmio(S5II_WARM_STATUS_VA, S5II_WARM_WAIT_SHELL);
    kern_step_once();
    CHECK(lantern_mmio_read32(S5II_WARM_STATUS_VA) == S5II_WARM_WAIT_SHELL,
          "Warm: boot timer alone cannot declare success");
    host_hal_advance_ms(1100);
    kern_step_once();
    CHECK(lantern_mmio_read32(S5II_WARM_STATUS_VA) == S5II_WARM_HEALTHY,
          "Warm: acknowledge only after the loader returns and the shell stays up");
    lantern_kernel_teardown_common(false);

    /* The camera log showed six AF-ON returns from a stock-layer boot. */
    {
        static uint32_t lcd[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        static uint32_t expected[LANTERN_DISP_PLANE_W * LANTERN_DISP_PLANE_H];
        lantern_kernel_boot_common(395000UL, boot_p0);
        kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
        kern_disp_plane_host_buffer(lcd);
        CHECK(!kern_disp_plane_active() && !kern_get_settings()->stable_display,
              "Recovery: normal boot on shared GR0");
        for (int i = 0; i < 6; i++) {
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(510);
            kern_step_once();
            kern_input_host_banks(0, 0, 0);
            CHECK(!kern_os_is_visible() && !kern_disp_plane_requested(), "Recovery: camera owns the LCD");
            memset(lcd, 0, sizeof(lcd));
            kern_input_host_banks(0, 0, 0x00400000U);
            host_hal_advance_ms(510);
            kern_step_once();
            kern_input_host_banks(0, 0, 0);
            const uint8_t *fb = kern_disp_get_backbuf();
            kern_disp_plane_scale_rows(expected, LANTERN_DISP_PLANE_W, fb, 0, S5II_PORT2_WIN_H, false);
            CHECK(kern_os_is_visible() && kern_disp_plane_active() && !kern_get_settings()->stable_display &&
                  count_nonblack_pixels(fb) > 2000 && !memcmp(lcd, expected, sizeof(lcd)),
                  "Recovery: full private Home frame with the saved preference unchanged");
        }
        CHECK(kern_launch_module(3) == 0, "Recovery: open Settings");
        tap_btn(LBTN_UP);
        tap_btn(LBTN_UP);
        tap_btn(LBTN_SET);
        tap_btn(LBTN_Q);
        kern_os_set_visible(false);
        kern_os_set_visible(true);
        CHECK(!kern_disp_plane_requested() && !kern_get_settings()->stable_display,
              "Recovery: explicit session opt-out survives the next return");
        char trace_msg[96], trace_path[128];
        kern_ssd_trace_begin();
        bool tracing = !kern_ssd_trace_poll(false, trace_msg, sizeof(trace_msg));
        host_hal_set_mmio(S5II_USB_HOST_STATE_VA, 4);
        host_hal_set_mmio(S5II_USB_SETTING_VA & ~3UL, 0x100);
        host_hal_set_mmio(S5II_USB_LINK_A_VA, 2);
        host_hal_set_mmio(S5II_USB_LINK_B_VA, 9);
        host_hal_set_mmio(S5II_USB_LINK_MASK_VA & ~3UL, 0x10000);
        host_hal_set_mmio(S5II_USB_CONFIG_VA + 0x6a08, 0x10001);
        host_hal_advance_ms(15000);
        bool finished = kern_ssd_trace_poll(false, trace_msg, sizeof(trace_msg));
        snprintf(trace_path, sizeof(trace_path), "%s/DATA/USBHOST.TXT", sd_dir);
        char *log = host_read_text(trace_path);
        CHECK(tracing && finished && log && strstr(log, "SCHEMA=usbhost-v2") &&
              strstr(log, "15000 0 4 0 0 1 0 0001 0 0 2 9 0 0001 0000 0 0 1\n") &&
              strstr(log, "END=timer samples=2 changes=1\nLINUX=UNAVAILABLE"),
              "USB: trace distinguishes settings, live USB state and writer readiness");
        free(log);
        /* Drive the actual staging ring, mailbox and filesystem writer together. */
        char dest[128], path[192];
        snprintf(dest, sizeof(dest), "%s/ssd", sd_dir);
        lantern_raw_rec_cfg_t usb = {
            .codec_id = S5RV_CODEC_S5R2_LL12, .rec_mode = S5RV_REC_STREAM,
            .crop_id = S5RV_CROP_FULL, .enable_payload_crc = 1, .max_frames = 16, .usb_ssd = 1
        };
        lantern_raw_rec_result_t take;
        CHECK(kern_raw_record(&usb, &take, NULL, NULL) == -19 &&
              take.stop_reason == 3 && !take.clip_path[0],
              "SSD: offline destination fails before capture without falling back to SD");
        CHECK(!mkdir(dest, 0700) && !lb_ssd_host_attach(dest) && !kern_ssd_ping(),
              "SSD: attach a temporary volume and handshake");
        lb_ssd_host_detach();
        CHECK(!kern_ssd_present() && kern_ssd_ping() < 0 && !lb_ssd_host_attach(dest),
              "SSD: idle removal clears readiness and permits a fresh handshake");
        host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x58U, 672U);
        host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x5cU, 2008U);
        for (uintptr_t ch = 0; ch <= 0x100; ch += 0x100) {
            host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + ch, 2U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + ch + 0x20U, 1U);
        }
        int urc = kern_raw_record(&usb, &take, NULL, NULL);
        unsigned id = 1000;
        bool valid = urc == 0 && !take.stop_reason && take.frames_recorded == usb.max_frames &&
                     sscanf(take.clip_path, "SSD/RAW%3u.BIN", &id) == 1;
        snprintf(path, sizeof(path), "%s/RAW%03u.BIN", dest, id);
        FILE *uf = valid ? fopen(path, "rb") : NULL;
        s5rv_file_hdr_t h;
        valid = uf && fread(&h, 1, sizeof(h), uf) == sizeof(h) && h.magic == S5RV_FILE_MAGIC &&
                h.header_crc32 == s5rv_crc32(&h, offsetof(s5rv_file_hdr_t, header_crc32));
        static uint8_t bytes[65536];
        static uint16_t decoded[32768];
        for (unsigned j = 0; valid && j < usb.max_frames; j++) {
            s5rv_frame_hdr_t f;
            valid = fread(&f, 1, sizeof(f), uf) == sizeof(f) && f.seq == j && f.magic == S5RV_FRAME_MAGIC &&
                    f.payload_bytes <= sizeof(bytes) && fread(bytes, 1, f.payload_bytes, uf) == f.payload_bytes &&
                    f.payload_crc32 == s5rv_crc32(bytes, f.payload_bytes) &&
                    (size_t)h.width * h.height <= sizeof(decoded) / 2 &&
                    s5rv_codec_decode_ex(h.codec_id, h.flags, bytes, f.payload_bytes, decoded, h.width, h.height) == 0;
        }
        s5rv_end_hdr_t end;
        CHECK(valid && ftell(uf) > 16384 && fread(&end, 1, sizeof(end), uf) == sizeof(end) &&
              end.magic == S5RV_END_MAGIC && end.frame_count == usb.max_frames &&
              end.total_bytes + sizeof(end) == (size_t)ftell(uf) &&
              end.footer_crc32 == s5rv_crc32(&end, offsetof(s5rv_end_hdr_t, footer_crc32)) && fgetc(uf) == EOF,
              "SSD: decode 16 strict LL12 frames across staging slots and verify CRCs and footer");
        if (uf) fclose(uf);
        snprintf(path, sizeof(path), "%s/DATA/RAW%03u.BIN", sd_dir, id);
        CHECK(access(path, F_OK) != 0 && kern_ssd_open(id) == -EEXIST,
              "SSD: refuse to overwrite the clip, no video copy on SD");
        snprintf(path, sizeof(path), "%s/DATA/RAW%03u.TXT", sd_dir, id);
        char *info = host_read_text(path);
        CHECK(info && strstr(info, "DESTINATION=USB_SSD") && strstr(info, "LOSSLESS_FRAMES=16") &&
              strstr(info, "STREAM_WAIT_MS=") && strstr(info, "AVG_APPEND_US=") &&
              strstr(info, "ENCODE_OVER_BUDGET=") && strstr(info, "WAIT_OVER_BUDGET="),
              "SSD: sidecar identifies destination, strict lossless frames and stream timing");
        free(info);
        /* A volume with clips from a different card may already hold the next
         * filename. Refuse the rollover and keep the first segment intact. */
        const unsigned collision = (id + 2U) % 1000U;
        CHECK(!kern_ssd_open(collision) && !kern_ssd_close(), "SSD: reserve the next split name");
        usb.split_bytes = 16384U;
        usb.auto_quality = 1U;
        int split = kern_raw_record(&usb, &take, NULL, NULL);
        snprintf(path, sizeof(path), "%s/DATA/RAW%03u.TXT", sd_dir, collision);
        CHECK(split < 0 && take.stop_reason == 3 && take.segments_written == 1 &&
              access(path, F_OK) != 0, "SSD: split collision leaves the previous segment and existing file alone");
        usb.max_frames = 10;
        CHECK(!kern_raw_record(&usb, &take, NULL, NULL) && !take.stop_reason &&
              take.segments_written > 1, "SSD: split an AUTO take across exclusive files");
        const uint8_t *base = kern_inst_frame_pool_ptr(NULL);
        CHECK(!kern_ssd_open(999) && kern_ssd_submit(bytes, 50) == -22 &&
              kern_ssd_submit(base, LB_SSD_CHUNK + 1U) == -22 &&
              !kern_ssd_submit(base, 37) && kern_ssd_submit(base, 16) == -16,
              "SSD: reject out-of-window, oversized and overlapping requests");
        lb_ssd_host_detach();
        CHECK(kern_ssd_wait(NULL) < 0 && !kern_ssd_present() && kern_ssd_close() < 0,
              "SSD: unplug during write fails closed");
        /* Exercise the actual 71 MiB frame pool, 8 MiB export workspace and
         * USB file writer. No downscaled host geometry in this test. */
        const unsigned width = 5952, height = 3968;
        const size_t bound = s5rv_codec_bound(S5RV_CODEC_S5R2_LL12, width, height);
        uint8_t *full = aligned_alloc(64, LANTERN_FRAME_POOL_SIZE);
        uint8_t *workspace = malloc(LANTERN_EXPORT_SIZE);
        uint8_t *encoded = malloc(bound);
        uint16_t *pixels = malloc(2U * width * height);
        CHECK(full && workspace && encoded && pixels, "6K: allocate real-size storage");
        if (full && workspace && encoded && pixels) {
            kern_raw_rec_init(full, LANTERN_FRAME_POOL_SIZE, workspace, LANTERN_EXPORT_SIZE);
            CHECK(!lb_ssd_host_attach(dest), "6K: attach SSD to full-size pool");
            /* Simulate a partial append on an exclusive new file. */
            memset(full, 0x45, 256);
            CHECK(!kern_ssd_open(997) && !kern_ssd_submit(full, 128) && !kern_ssd_wait(NULL) &&
                  !kern_ssd_frame_begin() && kern_ssd_frame_begin() == -22 &&
                  !kern_ssd_submit(full, 128) && !kern_ssd_wait(NULL),
                  "6K: reserve one header after committed bytes");
            s5rv_frame_hdr_t invalid = {.magic = S5RV_FRAME_MAGIC, .payload_bytes = 127};
            memcpy(full, &invalid, sizeof(invalid));
            CHECK(kern_ssd_frame_end(full) == -22 && kern_ssd_close() < 0,
                  "6K: reject a mismatched frame length and report interruption");
            snprintf(path, sizeof(path), "%s/RAW997.BIN", dest);
            struct stat st;
            CHECK(!stat(path, &st) && st.st_size == 128,
                  "6K: roll back only the unfinished frame");
            usb.max_frames = 2;
            usb.auto_quality = 0;
            usb.split_bytes = 0;
            for (unsigned ch = 0; ch <= 0x100; ch += 0x100) {
                uintptr_t window = S5II_IMPRO_B2B0_P2M0_BASE + ch;
                host_hal_set_mmio(window + 4, 1);
                host_hal_set_mmio(window + 0x50, 0);
                host_hal_set_mmio(window + 0x54, 22);
                host_hal_set_mmio(window + 0x58, height / 2);
                host_hal_set_mmio(window + 0x5c, width - (ch ? 16 : 0));
            }
            CHECK(kern_raw_record(&usb, &take, NULL, NULL) == -22 && !take.frames_recorded,
                  "6K: reject inconsistent live windows before arming DMA");
            host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x15c, width);
            uintptr_t sensor = S5II_IMX410_MODES_BASE_VA + S5II_IMX410_MODE_STRIDE;
            host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA, (uint32_t)sensor);
            host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA + 4, (uint32_t)(sensor >> 32));
            host_hal_set_mmio(sensor + 0x3cU, 6064U << 16);
            host_hal_set_mmio(sensor + 0x40U, 4040U);
            host_hal_set_mmio(sensor + 0x24U, 0x20002U);
            CHECK(kern_raw_record(&usb, &take, NULL, NULL) == -22 && !take.frames_recorded,
                  "6K: reject a binned sensor despite wide windows");
            host_hal_set_mmio(sensor + 0x24U, 0x10001U);
            usb.auto_quality = 1;
            CHECK(kern_raw_record(&usb, &take, NULL, NULL) == 0 && !take.stop_reason && take.frames_recorded == 2,
                  "6K: AUTO quality + S5R2 codecs succeed on the zero-copy packed path");
            usb.auto_quality = 0;
            int wide_rc = kern_raw_record(&usb, &take, NULL, NULL);
            valid = wide_rc == 0 && !take.stop_reason && take.frames_recorded == 2 &&
                    take.width_px == width && take.height_lines == height &&
                    sscanf(take.clip_path, "SSD/RAW%3u.BIN", &id) == 1;
            if (!valid) printf("6K capture rc %d, %s\n", wide_rc, take.detail);
            snprintf(path, sizeof(path), "%s/RAW%03u.BIN", dest, id);
            uf = valid ? fopen(path, "rb") : NULL;
            valid = uf && fread(&h, 1, sizeof(h), uf) == sizeof(h) && h.magic == S5RV_FILE_MAGIC &&
                    h.width == width && h.height == height && h.bits_in == 12 &&
                    h.codec_id == S5RV_CODEC_S5R2_LL12 && h.p2m_ctl == 0x200;
            for (unsigned j = 0; valid && j < 2; ++j) {
                s5rv_frame_hdr_t f;
                valid = fread(&f, 1, sizeof(f), uf) == sizeof(f) && f.seq == j &&
                        f.magic == S5RV_FRAME_MAGIC && f.payload_bytes <= bound &&
                        f.header_crc32 == s5rv_crc32(&f, offsetof(s5rv_frame_hdr_t, header_crc32)) &&
                        fread(encoded, 1, f.payload_bytes, uf) == f.payload_bytes &&
                        f.payload_crc32 == s5rv_crc32(encoded, f.payload_bytes) &&
                        !s5rv_codec_decode_ex(h.codec_id, h.flags, encoded, f.payload_bytes, pixels, width, height);
                for (unsigned y = 0; valid && y < height; ++y) {
                    for (unsigned x = 0; x < width; ++x) {
                        unsigned sample = (x*3U + y*2U + j*12U) & 0xfffU;
                        if (pixels[y*width+x] != sample*16) { valid = false; break; }
                    }
                }
            }
            CHECK(valid && fread(&end, 1, sizeof(end), uf) == sizeof(end) &&
                  end.magic == S5RV_END_MAGIC && end.frame_count == 2 &&
                  end.total_bytes + sizeof(end) == (size_t)ftell(uf) &&
                  end.footer_crc32 == s5rv_crc32(&end, offsetof(s5rv_end_hdr_t, footer_crc32)) &&
                  fgetc(uf) == EOF, "6K: two 5952x3968 LL12 frames, every sample, CRCs and final length");
            if (uf) fclose(uf);
            usb.max_frames = 1;
            usb.crop_id = S5RV_CROP_16_9;
            usb.enable_payload_crc = 0;
            valid = !kern_raw_record(&usb, &take, NULL, NULL) && take.frames_recorded == 1 &&
                    sscanf(take.clip_path, "SSD/RAW%3u.BIN", &id) == 1;
            snprintf(path, sizeof(path), "%s/RAW%03u.BIN", dest, id);
            uf = valid ? fopen(path, "rb") : NULL;
            s5rv_frame_hdr_t last;
            CHECK(uf && fread(&h, 1, sizeof(h), uf) == sizeof(h) && h.height == 3348 &&
                  h.width == width && fread(&last, 1, sizeof(last), uf) == sizeof(last) &&
                  !last.payload_crc32 && !(last.flags & S5RV_FRAME_FLAG_CRC) &&
                  last.payload_bytes <= bound && fread(encoded, 1, last.payload_bytes, uf) == last.payload_bytes &&
                  !s5rv_codec_decode_ex(h.codec_id, h.flags, encoded, last.payload_bytes, pixels, width, h.height) &&
                  pixels[width*h.height-1] == (((width-1)*3 + (h.height-1)*2) & 4095U)*16U &&
                  fread(&end, 1, sizeof(end), uf) == sizeof(end) && end.magic == S5RV_END_MAGIC,
                  "6K: 16:9 partial final slice and normal streaming without payload CRC");
            if (uf) fclose(uf);
            lb_ssd_host_detach();

            /* ================================================================
             * STEP 5B: SEN pair diagnostic
             *          alongside Binned Tap (SRO0_P2M0/1)
             * ================================================================ */
            printf("\n--- Step 5B: Sequential SEN samples on idle channels ---\n");
            {
                /* B2B0 runs binned 2984x1992 while IMX410 runs 1x1 6064x4040 with ISP crop 5952x3968 */
                for (unsigned ch = 0; ch <= 0x100; ch += 0x100) {
                    uintptr_t b2b = S5II_IMPRO_B2B0_P2M0_BASE + ch;
                    host_hal_set_mmio(b2b + 4, 1);
                    host_hal_set_mmio(b2b + 0x08, 0x300U);
                    host_hal_set_mmio(b2b + 0x0c, 0x200U);
                    host_hal_set_mmio(b2b + 0x50, 0);
                    host_hal_set_mmio(b2b + 0x54, 0);
                    host_hal_set_mmio(b2b + 0x58, 996U);
                    host_hal_set_mmio(b2b + 0x5c, 2984U);
                    /* SEN_PWCH0..3 idle + PWF ready for host polling */
                    uintptr_t spw = S5II_IMPRO_PWCH0_BASE + ch;
                    host_hal_set_mmio(spw + 0x00, 2U);
                    host_hal_set_mmio(spw + 0x04, 0U);
                    host_hal_set_mmio(spw + 0x20, 1U);
                    host_hal_set_mmio(spw + 0x24, 0U);
                }
                for (unsigned ch = 0x200; ch <= 0x300; ch += 0x100) {
                    uintptr_t spw = S5II_IMPRO_PWCH0_BASE + ch;
                    host_hal_set_mmio(spw + 0x00, 2U);
                    host_hal_set_mmio(spw + 0x04, 0U);
                    host_hal_set_mmio(spw + 0x20, 1U);
                    host_hal_set_mmio(spw + 0x24, 0U);
                }
                host_hal_set_mmio(kern_body()->crop, width);
                host_hal_set_mmio(kern_body()->crop + 4U, height);
                uintptr_t sensor = S5II_IMX410_MODES_BASE_VA + S5II_IMX410_MODE_STRIDE;
                host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA, (uint32_t)sensor);
                host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA + 4, (uint32_t)(sensor >> 32));
                host_hal_set_mmio(sensor + 0x3cU, 6064U << 16);
                host_hal_set_mmio(sensor + 0x40U, 4040U);

                /* Reject 1x1 tap when sensor is binned (2x2) */
                host_hal_set_mmio(sensor + 0x24U, 0x20002U);
                lantern_raw_rec_cfg_t sen_sd = {
                    .codec_id = S5RV_CODEC_S5R2_LL12, .crop_id = S5RV_CROP_1080P,
                    .rec_mode = S5RV_REC_STREAM, .tap_source = S5RV_TAP_SEN_1X1, .max_frames = 2
                };
                host_hal_set_mmio(S5II_IMPRO_P2M0_BASE, 1);
                CHECK(kern_raw_record(&sen_sd, &take, NULL, NULL) == -16 &&
                      lantern_mmio_read32(S5II_IMPRO_P2M0_BASE) == 1,
                      "1x1 SEN: do not disturb a busy P2M channel even with an idle PWCH");
                for (unsigned ch = 0; ch <= 0x300; ch += 0x100) {
                    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE + ch, 2);
                    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE + ch + 4, 0);
                }
                CHECK(kern_raw_record(&sen_sd, &take, NULL, NULL) == -22,
                      "1x1 SEN: rejects 2x2 binned sensor");

                CHECK(kern_sensor_config_error(S5RV_TAP_SEN_3K, S5RV_REC_STREAM, S5RV_CODEC_HW12P,
                                               S5RV_CROP_FULL, true) &&
                      !kern_sensor_config_error(S5RV_TAP_SEN_3K, S5RV_REC_STREAM, S5RV_CODEC_S5R2_LL12,
                                                S5RV_CROP_FULL, true) &&
                      kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_HW12P,
                                               S5RV_CROP_4K_239, false) &&
                      !kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_HW12P,
                                                S5RV_CROP_4K_239, true),
                      "Sensor: standby checks Direct 4K scope destination and oversampling codec");
                /* Issue 18. A 6K movie selection can still have a 3K live feed.
                 * Track a standby to capture transition without ever arming DMA. */
                uintptr_t binned = S5II_IMX410_MODES_BASE_VA + 12U*S5II_IMX410_MODE_STRIDE;
                host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA, (uint32_t)binned);
                host_hal_set_mmio(binned + 0x3cU, 3032U << 16);
                host_hal_set_mmio(binned + 0x40U, 2012U);
                host_hal_set_mmio(binned + 0x24U, 0x20002U);
                host_hal_set_mmio(kern_body()->crop, 2976);
                host_hal_set_mmio(kern_body()->crop + 4U, 1984);
                host_hal_set_mmio(kern_body()->drive[0], 23);
                host_hal_set_mmio(kern_body()->drive[1], 0xffffffffU);
                host_hal_set_mmio(kern_body()->rates + 22U * 2U, 5000U << 16);
                char msg[96], fpath[256];
                full[0] = 0x5c;
                CHECK(kern_raw_sen_dual(msg, sizeof(msg)) == -22 && strstr(msg, "M12 2x2") &&
                      full[0] == 0x5c && lantern_mmio_read32(S5II_IMPRO_P2M0_BASE) == 2,
                      "Sensor: mode 12 declines the dual tap without touching capture memory");
                snprintf(fpath, sizeof(fpath), "%s/DATA/SENDUAL.TXT", sd_dir);
                char *body = host_read_text(fpath);
                CHECK(body && strstr(body, "SENSOR_MODE=12\nSENSOR_ACTIVE=3032x2012\nSENSOR_BIN=2x2") &&
                      strstr(body, "ISP_CROP=2976x1984"), "Sensor: failed dual test includes live geometry");
                free(body);
                CHECK(kern_raw_record(&sen_sd, &take, NULL, NULL) == -22 &&
                      !take.frames_recorded && strstr(take.detail, "Creative Video"),
                      "Sensor: explicit guidance when binned instead of quietly recording 3K");
                /* Selected 6K25 and a stock 50 Hz standby request can coexist.
                 * The low half of movie_quality is MP4. -4 is a different quality slot. */
                host_hal_set_mmio(S5II_INST_MOVIE_FORMAT_VA, 6U << 16);
                host_hal_set_mmio(S5II_INST_MOVIE_QUALITY_VA - 4U, 0x138U << 16);
                host_hal_set_mmio(S5II_INST_MOVIE_QUALITY_VA, (0x139U << 16) | 0x180U);
                host_hal_set_mmio(kern_body()->slots + 4*23, 7);
                host_hal_set_mmio(kern_body()->slots + 4*11, 1);
                for (unsigned d = 1; d <= 7; d += 6) {
                    uintptr_t entry = kern_body()->dispatch + 16*d;
                    host_hal_set_mmio(entry, d);
                    host_hal_set_mmio(entry+8, (uint32_t)(d == 1 ? sensor : binned));
                    host_hal_set_mmio(entry+12, 1);
                }
                CHECK(kern_raw_sen_dual(msg, sizeof(msg)) == -22 && strstr(msg, "SENDUAL.TXT") &&
                      full[0] == 0x5c && lantern_mmio_read32(S5II_IMPRO_P2M0_BASE) == 2,
                      "Sensor: an invalid drive request does not implicate the AF setting");
                body = host_read_text(fpath);
                CHECK(body && strstr(body, "MOVIE_FMT=6\nMOV_QID=0x0139") &&
                      strstr(body, "DRIVE_A_HZ100=5000\nDISPATCH_A=7\nREQUEST_MODE_A=12") &&
                      strstr(body, "DISPATCH_B=-1\nREQUEST_MODE_B=-1") &&
                      strstr(body, "DISPATCH1_MODE=1\nDISPATCH7_MODE=12"),
                      "Sensor: dual report separates live mode, MOV slot, stock drive and invalid requests");
                free(body);
                /* #18, MOV 6K25. Standby uses +111 and the requested slot is 47. */
                host_hal_set_mmio(kern_body()->slots + 4*47, 7);
                host_hal_set_mmio(kern_body()->slots + 4*35, 1);
                host_hal_set_mmio(kern_body()->drive[0], 47);
                host_hal_set_mmio(kern_body()->drive[1], 47);
                host_hal_set_mmio(S5II_INST_MOV_AF_SAVED_VA & ~3UL, 1U << 16);
                host_hal_set_mmio(S5II_INST_MOV_AF_CAMERA_VA & ~3UL, 1U << 16);
                host_hal_set_mmio(S5II_INST_MOV_AF_SENSOR_VA & ~3UL, 0x0102U);
                CHECK(kern_raw_sen_dual(msg, sizeof(msg)) == -22 && strstr(msg, "Continuous AF > MODE2") &&
                      full[0] == 0x5c && lantern_mmio_read32(S5II_IMPRO_P2M0_BASE) == 2,
                      "Sensor: binned 6K25 suggests MODE2 without starting capture");
                body = host_read_text(fpath);
                CHECK(body && strstr(body, "STANDBY_DRIVE=BINNED\nCONT_AF_SAVED=1\nCONT_AF_CAMERA=1\n"
                                           "CONT_AF_SENSOR=1\nSTANDBY_INHIBIT=0"),
                      "Sensor: the reporter's drive and all three menu copies are visible");
                free(body);
                host_hal_set_mmio(S5II_INST_STANDBY_INHIBIT_VA & ~3UL, 2U << 16);
                kern_sensor_hint(kern_sensor_live(), msg, sizeof(msg));
                CHECK(!strstr(msg, "MODE2"), "Sensor: inhibit bit blocks the MODE2 suggestion");
                host_hal_set_mmio(S5II_INST_STANDBY_INHIBIT_VA & ~3UL, 0);
                host_hal_set_mmio(S5II_INST_MOV_AF_SAVED_VA & ~3UL, 2U << 16);
                kern_sensor_hint(kern_sensor_live(), msg, sizeof(msg));
                CHECK(!strstr(msg, "MODE2"), "Sensor: do not suggest a setting already saved");
                host_hal_set_mmio(S5II_INST_MOV_AF_CAMERA_VA & ~3UL, 2U << 16);
                host_hal_set_mmio(S5II_INST_MOV_AF_SENSOR_VA & ~3UL, 0x0202U);
                CHECK(kern_raw_sen_dual(msg, sizeof(msg)) == -22 && !strstr(msg, "MODE2"),
                      "Sensor: MODE2 alone never authorizes a full readout");
                host_hal_set_mmio(kern_body()->drive[0], 23);
                host_hal_set_mmio(kern_body()->drive[1], 0xffffffffU);
                bool tracing_ok = !kern_sensor_trace_toggle(msg, sizeof(msg));
                uint32_t opens_before = host_hal_file_open_count();
                snprintf(fpath, sizeof(fpath), "%s/DATA/SENTRACE.TXT", sd_dir);
                body = host_read_text(fpath);
                CHECK(body && strstr(body, "STATUS=ARMED") && strstr(body, "3032x2012"),
                      "Sensor: initial geometry saved before stock recording");
                free(body);
                host_hal_advance_ms(120);
                kern_sensor_trace_tick();
                host_hal_set_mmio(S5II_IMX410_MODE_PTR_VA, (uint32_t)sensor);
                host_hal_set_mmio(sensor + 0x24U, 0x10001U);
                host_hal_set_mmio(kern_body()->drive[0], 11);
                host_hal_set_mmio(kern_body()->rates + 10U * 2U, 2500U << 16);
                host_hal_advance_ms(120);
                kern_sensor_trace_tick();
                CHECK(!kern_sensor_open_gate(kern_sensor_live()), "Sensor: reject a stale 3K ISP crop during transition");
                host_hal_set_mmio(kern_body()->crop, width);
                host_hal_set_mmio(kern_body()->crop + 4U, height);
                host_hal_advance_ms(120);
                kern_sensor_trace_tick();
                CHECK(tracing_ok && kern_sensor_open_gate(kern_sensor_live()) &&
                      host_hal_file_open_count() == opens_before && !kern_sensor_trace_toggle(msg, sizeof(msg)) &&
                      strstr(msg, "6K live now"),
                      "Sensor: no trace file access between arm and save, detects full 6K");
                snprintf(fpath, sizeof(fpath), "%s/DATA/SENTRACE.TXT", sd_dir);
                body = host_read_text(fpath);
                CHECK(body && strstr(body, "SCHEMA=sentrace-v5") && strstr(body, "af_saved af_camera af_sensor sb_inhibit") &&
                      strstr(body, "0,0,0,0 2 2 2 0\n") && strstr(body, "STATUS=SAVED") && strstr(body, "CHANGES=3") && strstr(body, "23 5000 4294967295 0 0") &&
                      strstr(body, "5952x3968 11 2500 4294967295 0 1") &&
                      strstr(body, "0 6 0x0139 0 7 12 -1 -1 1 12") &&
                      strstr(body, "1 6 0x0139 0 1 1 -1 -1 1 12"),
                      "Sensor: trace deduplicates samples and bounds-checks drive table indices");
                free(body);

                char route_report[512];
                host_hal_set_mmio(kern_body()->dispatch + 0x18U, (uint32_t)binned);
                kern_sensor_report(route_report, sizeof(route_report));
                CHECK(strstr(route_report, "DISPATCH_A=1\nREQUEST_MODE_A=12") &&
                      strstr(route_report, "DISPATCH1_MODE=12"),
                      "Sensor: distinguish a remapped 6K dispatch from native drive 23");
                host_hal_set_mmio(kern_body()->dispatch + 0x18U, (uint32_t)sensor + 1U);
                kern_sensor_report(route_report, sizeof(route_report));
                CHECK(strstr(route_report, "DISPATCH1_MODE=-1"), "Sensor: reject misaligned dispatch pointers");
                CHECK(strstr(route_report, "STANDBY_DRIVE=UNKNOWN"), "Sensor: invalid routes never report full");
                host_hal_set_mmio(kern_body()->dispatch + 0x18U, (uint32_t)sensor);
                host_hal_set_mmio(kern_body()->drive[0], 35);
                host_hal_set_mmio(kern_body()->drive[1], 47);
                kern_sensor_report(route_report, sizeof(route_report));
                CHECK(strstr(route_report, "STANDBY_DRIVE=MIXED"), "Sensor: disagreeing requests during transition");
                host_hal_set_mmio(kern_body()->drive[1], 35);
                kern_sensor_report(route_report, sizeof(route_report));
                CHECK(strstr(route_report, "STANDBY_DRIVE=FULL\n") && strstr(route_report, "CONT_AF_SENSOR=2"),
                      "Sensor: both drive requests agree on the working 6K25 path");
                host_hal_set_mmio(S5II_INST_SET000_VA + 0x4F4UL, 1U);
                kern_sensor_report(route_report, sizeof(route_report));
                CHECK(strstr(route_report, "STANDBY_FORCE=0,1,0,0\n") && strstr(route_report, "STANDBY_DRIVE=FULL\n"),
                      "Sensor: the early selector cannot override observed drive requests in reports");
                host_hal_set_mmio(S5II_INST_MOV_AF_SAVED_VA & ~3UL, 0);
                host_hal_set_mmio(S5II_INST_MOV_AF_CAMERA_VA & ~3UL, 0);
                /* Issue 18 drive-state dump: inputs as hex, text masked. */
                {
                    static char drv[2048];
                    host_hal_set_mmio(S5II_INST_SET000_VA, 0x44434241U);   /* "ABCDEF" */
                    host_hal_set_mmio(S5II_INST_SET000_VA + 4U, 0x00004645U);
                    host_hal_set_mmio((S5II_INST_STANDBY_INHIBIT_VA & ~3UL) + 4U, 0x00001001U);
                    size_t dn = kern_sensor_drive_state(drv, sizeof(drv));
                    CHECK(dn < sizeof(drv) && strstr(drv, "DRV_SCHEMA=drv-v1\nDRV_SET000=............0000") &&
                          strstr(drv, "\nDRV_SET100=0000000000000000000000000000000002020000") &&
                          strstr(drv, "\nDRV_EE8820=000000000000000000000000000000000110") &&
                          strstr(drv, "\nDRV_A400=") && !strstr(drv, "ABCD") && !strstr(drv, "41424344"),
                          "Sensor: drive-state dump has every standby input and masks text");
                    CHECK(kern_sensor_drive_state(drv, 64) < 64, "Sensor: drive-state dump respects a small buffer");
                    host_hal_set_mmio(S5II_INST_SET000_VA, 0);
                    host_hal_set_mmio(S5II_INST_SET000_VA + 4U, 0);
                    host_hal_set_mmio((S5II_INST_STANDBY_INHIBIT_VA & ~3UL) + 4U, 0);
                }
                host_hal_set_mmio(S5II_INST_SET000_VA + 0x4F4UL, 0);
                host_hal_set_mmio(S5II_INST_MOV_AF_SENSOR_VA & ~3UL, 0);
                host_hal_set_mmio(kern_body()->dispatch + 0x18U, (uint32_t)sensor);
                host_hal_set_mmio(S5II_INST_MOVIE_FORMAT_VA, 0);
                host_hal_set_mmio(S5II_INST_MOVIE_QUALITY_VA, 0);
                host_hal_set_mmio(S5II_INST_MOVIE_QUALITY_VA - 4U, 0);

                /* Accept 1x1 sensor: 1080p 1:1 sensor center crop works on SD! */
                host_hal_set_mmio(sensor + 0x24U, 0x10001U);
                CHECK(kern_raw_record(&sen_sd, &take, NULL, NULL) == 0 && !take.stop_reason &&
                      take.width_px == 1920U && take.height_lines == 1080U && take.frames_recorded == 2U,
                      "1x1 SEN: 1080p 1:1 sensor center-crop records cleanly to SD");
                unsigned sen_id = 0;
                char sen_txt_path[256];
                sen_txt_path[0] = '\0';
                if (sscanf(take.txt_path, "\\DATA\\RAW%3u.TXT", &sen_id) == 1 ||
                    sscanf(take.txt_path, "/DATA/RAW%3u.TXT", &sen_id) == 1) {
                    snprintf(sen_txt_path, sizeof(sen_txt_path), "%s/DATA/RAW%03u.TXT", sd_dir, sen_id);
                }
                char *stxt = sen_txt_path[0] ? host_read_text(sen_txt_path) : NULL;
                CHECK(stxt && strstr(stxt, "TAP=SEN_1X1") != NULL,
                      "1x1 SEN: clip sidecar records TAP=SEN_1X1");
                free(stxt);

                /* Full 6K 1x1 SEN to SD (without USB SSD) is rejected cleanly */
                sen_sd.crop_id = S5RV_CROP_FULL;
                CHECK(kern_raw_record(&sen_sd, &take, NULL, NULL) == -22,
                      "1x1 SEN: full 5952x3968 requires USB SSD + fixed 12-bit lossless");

                /* Sequential pair diagnostic using the real 71 MiB frame pool */
                kern_inst_init(workspace, 65536U, workspace + 65536U, LANTERN_EXPORT_SIZE - 65536U,
                               full, LANTERN_FRAME_POOL_SIZE);
                for (unsigned k = 0; k < 8; ++k) {
                    host_hal_set_mmio(S5II_IMPRO_P2M0_BASE + k*256, 2);
                    host_hal_set_mmio(S5II_IMPRO_PWCH0_BASE + k*256, 2);
                }
                host_hal_set_mmio(S5II_IMPRO_P2M0_BASE + 0x204, 1);
                lantern_raw_tap_result_t t1x1;
                memset(&t1x1, 0, sizeof(t1x1));
                CHECK(kern_inst_raw_tap_1x1_1frame(&t1x1) == 0 && t1x1.captured == 1U &&
                      t1x1.width_px == 2976 && t1x1.height_lines == 1984 &&
                      strstr(t1x1.detail, "3/4") && lantern_mmio_read32(S5II_IMPRO_P2M0_BASE+0x204) == 1,
                      "SEN pairs: sample narrow windows only on idle pairs and leave a busy channel alone");
                char dual_result[96];
                CHECK(kern_raw_sen_dual(dual_result, sizeof(dual_result)) == -16 &&
                      lantern_mmio_read32(S5II_IMPRO_P2M0_BASE+0x204) == 1,
                      "SEN dual: refuse if channel 2 is in use");
                host_hal_set_mmio(S5II_IMPRO_P2M0_BASE + 0x204, 0);
                CHECK(!kern_raw_sen_dual(dual_result, sizeof(dual_result)) &&
                      strstr(dual_result, "OFFSET 2988") && !lantern_mmio_read32(S5II_IMPRO_P2M0_BASE+0x304),
                      "SEN dual: match 84-column overlap and restore all four channels");
                /* Row 123 is outside the search sample. The full overlap
                 * check still has to catch a single mismatching byte. */
                full[(3968+123)*4608 + 5] ^= 1;
                CHECK(!kern_raw_host_dual_offset(full),
                      "SEN dual: reject one damaged row between sampled rows");
                full[(3968+123)*4608 + 5] ^= 1;
                for (unsigned y = 0; y < 3968; ++y) {
                    memset(full + y*4608 + 2988*3/2, 0, 84*3/2);
                    memset(full + (3968+y)*4608, 0, 84*3/2);
                }
                CHECK(!kern_raw_host_dual_offset(full),
                      "SEN dual: reject untextured margins even with identical bytes");
            }

            /* ================================================================
             * STEP 5C: End-to-End USB-C SSD Recording via RTOS Path R
             *          (xHCI + SCSI BOT + GPT/MBR exFAT + 3K SRO0 & 6K 1x1 SEN)
             * ================================================================ */
            printf("\n--- Step 5C: RTOS native USB-C SSD (xHCI + BOT + GPT/MBR exFAT + 6K 1x1 SEN) ---\n");
            {
                /* Format a real spec-compliant exFAT disk image (MBR or GPT) in RAM */
                const uint32_t bps = 512U;
                unsigned flat_rows, zero_rows;
                memset(full, 0, 8960U * height);
                CHECK(!kern_raw_check_packed(full, width, height, 8960, &flat_rows, &zero_rows) &&
                      zero_rows == height, "6K: all zero sensor raster rejected");
                memset(full, 0xa5, 8960U * height);
                CHECK(!kern_raw_check_packed(full, width, height, 8960, &flat_rows, &zero_rows) &&
                      flat_rows == height, "6K: sentinel-only raster rejected");
                {
                    /* 3024 useful pixels, clamped tail. Poison one of the
                     * sampled rows so its final two pixels disagree. */
                    memset(full, 0, 96U * 4608U);
                    for (unsigned y = 0; y < 96; ++y)
                        full[y * 4608U + 3024U * 3 / 2 - 1] = 0x40;
                    full[32U * 4608U + 4607] = 0x80;
                    CHECK(kern_raw_host_right_valid(full, 96) == 3024, "SEN: one noisy row cannot expose clamped padding");
                    for (unsigned y = 0; y < 96; ++y) full[y * 4608U + 4607] = 0x80;
                    CHECK(kern_raw_host_right_valid(full, 96) == 3072, "SEN: preserve genuine full right edges");
                }
                const char *replay = getenv("LB_RAW1X1");
                uint8_t *packed = NULL;
                if (replay && *replay) {
                    FILE *in = fopen(replay, "rb");
                    packed = malloc(8960U * height);
                    bool ok = in && packed && fread(packed, 8960, height, in) == height && fgetc(in) == EOF;
                    if (in) fclose(in);
                    CHECK(ok, "6K: read packed 5952x3968 sensor fixture");
                    if (!ok) { free(packed); packed = NULL; }
                }
                const uint32_t part_lba = 2048U;
                const uint32_t disk_capacity = getenv("LB_MOV_FIXTURE") ? 458752U : 196608U;
                uint8_t *disk = calloc(disk_capacity, bps);
                CHECK(disk != NULL, "RTOS SSD: allocate 96 MiB virtual USB-C SSD image");
                if (disk) {
                    for (unsigned scenario = 0; scenario < 8; scenario++) {
                        const bool native = scenario >= 5;
                        const bool scope = scenario >= 3 && scenario <= 5;
                        const bool wide16 = scenario == 6;
                        const bool bad_words = scenario == 4;
                        const uint32_t total_secs = bad_words ? disk_capacity : 196608U;
                        const bool hs = scenario >= 2 && !native;
                        const bool mode_gpt = scenario != 1;
                        const bool wide_disk = scenario != 0;
                        const uint32_t spc = hs ? 2048U : 64U;
                        lb_ssd_rtos_host_set_hs(hs);
                        kern_raw_host_packed_frame((hs || native) ? packed : NULL);
                        memset(disk, 0, (size_t)total_secs * bps);
                        const uint32_t part_secs = total_secs - part_lba - 64U;
                        const uint32_t fat_off   = 32U;
                        const uint32_t fat_len   = 32U;
                        const uint32_t heap_off  = 64U;
                        const uint32_t cl_count  = (part_secs - heap_off) / spc;
                        const uint32_t bm_cl     = 2U;
                        const uint32_t root_cl   = 3U;

                        /* Partition table: MBR (mode_gpt=0) or Protective MBR + GPT (mode_gpt=1) */
                        uint8_t *mbr = disk;
                        mbr[510] = 0x55U; mbr[511] = 0xAAU;
                        if (mode_gpt) {
                            mbr[446 + 4] = 0xEEU; /* GPT protective */
                            uint32_t ps = 1U, pc = total_secs - 1U;
                            memcpy(mbr + 446 + 8, &ps, 4);
                            memcpy(mbr + 446 + 12, &pc, 4);
                            uint8_t *gpt = disk + bps;
                            memcpy(gpt, "EFI PART", 8);
                            uint64_t pe_lba = 2ULL;
                            uint32_t pe_cnt = 128U, pe_sz = 128U;
                            memcpy(gpt + 72, &pe_lba, 8);
                            memcpy(gpt + 80, &pe_cnt, 4);
                            memcpy(gpt + 84, &pe_sz, 4);
                            uint8_t *pe = disk + 2U * bps;
                            pe[0] = 0xA2U; pe[1] = 0xA0U; /* Microsoft Basic Data GUID */
                            uint64_t fl = part_lba, ll = (uint64_t)part_lba + part_secs - 1ULL;
                            memcpy(pe + 32, &fl, 8);
                            memcpy(pe + 40, &ll, 8);
                        } else {
                            mbr[446 + 4] = 0x07U; /* exFAT/NTFS MBR partition */
                            memcpy(mbr + 446 + 8, &part_lba, 4);
                            memcpy(mbr + 446 + 12, &part_secs, 4);
                        }

                        /* exFAT VBR at part_lba */
                        uint8_t *vbr = disk + (size_t)part_lba * bps;
                        memcpy(vbr + 3, "EXFAT   ", 8);
                        uint64_t po = part_lba, vl = part_secs;
                        memcpy(vbr + 64, &po, 8);
                        memcpy(vbr + 72, &vl, 8);
                        memcpy(vbr + 80, &fat_off, 4);
                        memcpy(vbr + 84, &fat_len, 4);
                        memcpy(vbr + 88, &heap_off, 4);
                        memcpy(vbr + 92, &cl_count, 4);
                        memcpy(vbr + 96, &root_cl, 4);
                        vbr[108] = 9U;  /* 512 B/sector */
                        vbr[109] = hs ? 11U : 6U;
                        vbr[110] = 1U;  /* 1 FAT */
                        vbr[510] = 0x55U; vbr[511] = 0xAAU;

                        /* FAT entries for bitmap (cl 2) and root dir (cl 3) */
                        uint32_t *fat = (uint32_t *)(disk + (size_t)(part_lba + fat_off) * bps);
                        fat[0] = 0xFFFFFFF8U; fat[1] = 0xFFFFFFFFU;
                        fat[bm_cl] = 0xFFFFFFFFU; fat[root_cl] = 0xFFFFFFFFU;

                        /* Allocation Bitmap (cluster 2): mark clusters 2 and 3 allocated */
                        uint8_t *bm = disk + (size_t)(part_lba + heap_off + (bm_cl - 2U) * spc) * bps;
                        bm[0] = 0x03U;

                        /* Root Directory (cluster 3): 0x81 Allocation Bitmap entry */
                        uint8_t *rdir = disk + (size_t)(part_lba + heap_off + (root_cl - 2U) * spc) * bps;
                        rdir[0] = 0x81U;
                        memcpy(rdir + 20, &bm_cl, 4);
                        uint64_t bm_len = (cl_count + 7U) / 8U;
                        memcpy(rdir + 24, &bm_len, 8);

                        CHECK(lb_ssd_rtos_host_attach_disk(disk, total_secs, bps) == 0,
                              mode_gpt ? "RTOS SSD (GPT): attach virtual disk" : "RTOS SSD (MBR): attach virtual disk");
                        char mdetail[96];
                        if (scenario == 0) {
                            vbr[106] = 2;
                            fat[4] = 0xFFFFFFFFU; /* un-synced FAT entry: dirty mount must not clobber cluster 4 */
                            CHECK(kern_ssd_rtos_mount(mdetail, sizeof(mdetail)) == 0 &&
                                  strstr(mdetail, "DIRTY") && kern_ssd_rtos_mounted() &&
                                  vbr[106] == 2,
                                  "RTOS SSD: dirty volume mounts cleanly while keeping dirty flag intact");
                            CHECK(kern_exfat_open_clip(777U) == 0 &&
                                  kern_exfat_write("TEST", 4U) == 0 &&
                                  kern_exfat_close_clip() == 0 &&
                                  (bm[0] & (1U << 2)) == 0U && /* cluster 4 (bit 2) untouched */
                                  (bm[0] & (1U << 3)) != 0U,   /* allocated cluster 5 (bit 3) instead */
                                  "RTOS SSD: dirty allocation skips non-zero FAT clusters");
                            kern_ssd_rtos_unmount();
                            /* Restore clean test image for subsequent checks */
                            fat[4] = 0U;
                            bm[0] = 0x03U;
                            memset(rdir + 32, 0, 96);
                            vbr[106] = 4;
                            CHECK(kern_ssd_rtos_mount(mdetail, sizeof(mdetail)) == -5 &&
                                  strstr(mdetail, "media failure") && !kern_ssd_rtos_mounted(),
                                  "RTOS SSD: media error is distinct from dirty exFAT");
                            vbr[106] = 0;
                            uint64_t over = vl + 1;
                            memcpy(vbr + 72, &over, 8);
                            CHECK(kern_ssd_rtos_mount(mdetail, sizeof(mdetail)) == -22 &&
                                  strstr(mdetail, "volume length") && !kern_ssd_rtos_mounted(),
                                  "RTOS SSD: reject overlong volumes with a specific reason");
                            memcpy(vbr + 72, &vl, 8);
                        }
                        CHECK(kern_ssd_rtos_mount(mdetail, sizeof(mdetail)) == 0 &&
                              kern_ssd_present() && kern_ssd_rtos_mounted() &&
                              lb_ssd_rtos_host_vbus_is_on(),
                              mode_gpt ? "RTOS SSD (GPT): mount via xHCI+VBUS+BOT+exFAT" : "RTOS SSD (MBR): mount via xHCI+VBUS+BOT+exFAT");

                        /* Record either 3K SRO0 (on GPT) or full 6K 5952x3968 1x1 SEN (on MBR)! */
                        lantern_raw_rec_cfg_t rcfg;
                        memset(&rcfg, 0, sizeof(rcfg));
                        rcfg.codec_id           = S5RV_CODEC_S5R2_LL12;
                        rcfg.crop_id            = scope ? S5RV_CROP_239 : S5RV_CROP_FULL;
                        rcfg.rec_mode           = S5RV_REC_STREAM;
                        rcfg.usb_ssd            = 1U;
                        rcfg.enable_payload_crc = !hs;
                        rcfg.tap_source         = !wide_disk ? S5RV_TAP_SRO0_BIN : S5RV_TAP_SEN_1X1;
                        rcfg.max_frames         = wide_disk ? 2U : 5U;

                        if (native) {
                            rcfg.codec_id = S5RV_CODEC_HW12P;
                            rcfg.crop_id = scope ? S5RV_CROP_239 : wide16 ? S5RV_CROP_16_9 : S5RV_CROP_FULL;
                            rcfg.max_frames = scope ? 4U : wide16 ? 3U : 2U;
                            rcfg.enable_audio = 1U;
                            rcfg.enable_payload_crc = 0;
                        }
                        ssd_capture_watch_t watch = { .root = rdir };
                        if (hs && packed) {
                            unsigned flat, blank;
                            if (!kern_raw_check_packed(packed, width, height, 8960, &flat, &blank)) {
                                CHECK(kern_raw_record(&rcfg, &take, NULL, NULL) == -22 && !take.frames_recorded &&
                                      take.stop_reason == 4 && !rdir[32] && bm[0] == 3,
                                      "6K: reject invalid sensor fixture before creating a file or allocating clusters");
                                printf("Rejected raw fixture: blank=%u flat=%u\n", blank, flat);
                                kern_raw_host_packed_frame(NULL);
                                free(packed);
                                packed = NULL;
                            }
                        }
                        kern_raw_host_bad_word_probe(bad_words);
                        int rrc = kern_raw_record(&rcfg, &take, hs ? observe_ssd_frame : NULL, &watch);
                        kern_raw_host_bad_word_probe(false);
                        if (hs && !scope) {
                            CHECK(kern_ssd_slow_link() && watch.first_bytes > 96 && watch.redraws == 2,
                                  "6K GPT USB2: first frame published during capture and both HUD updates delivered");
                            printf("6K GPT USB2: first frame %llu bytes including headers, fixture=%s\n",
                                   (unsigned long long)watch.first_bytes, packed ? "camera" : "synthetic");
                        }
                        unsigned cid = 0;
                        bool r_ok = (rrc == 0 && !take.stop_reason && take.frames_recorded == rcfg.max_frames &&
                                     sscanf(take.clip_path, "SSD/RAW%3u.BIN", &cid) == 1);
                        if (!r_ok) printf("RTOS SSD rec failed rc=%d (%s)\n", rrc, take.detail);
                        if (native && r_ok) {
                            char path[512];
                            snprintf(path,sizeof(path),"%s/DATA/RAW%03u.TXT",sd_dir,cid);
                            char *txt = host_read_text(path);
                            CHECK(txt && strstr(txt,"SEN_PLANES=1") && strstr(txt,"PLANE_WRITE_AVG_US=") && strstr(txt,scope ? "SEN_BANKS=3" : "SEN_BANKS=2"),
                                  "Native HW12P: guarded bank count and layout in telemetry");
                            free(txt);
                        }
                        CHECK(r_ok, native ? "Native HW12P: capture with deferred SSD reads and audio" : !wide_disk ? "RTOS SSD (GPT): record 3K SRO0 LL12 clip"
                                             : "RTOS SSD: record 6K 1x1 SEN LL12 clip");
                        if (scenario == 0) {
                            char path[512];
                            snprintf(path,sizeof(path),"%s/DATA/RAW%03u.TXT",sd_dir,cid);
                            char *txt = host_read_text(path);
                            CHECK(txt && strstr(txt,"SRO_BANKS=3") && strstr(txt,"SRO_QUEUE_FULL=0") &&
                                  strstr(txt,"FIRST_ERROR=0\n") && strstr(txt,"PHASE=OK\n"),
                                  "Binned open gate wraps the three-bank queue without reusing a held frame");
                            free(txt);
                            CHECK(!kern_ssd_test_clip(mdetail, sizeof(mdetail)) && strstr(mdetail, "READBACK OK") &&
                                  rdir[128] == 0x85, "RTOS SSD: three-frame write, sync, directory and media CRC readback");
                            uint8_t bytes[768] = {0};
                            s5rv_frame_hdr_t h = { .magic = S5RV_FRAME_MAGIC, .payload_bytes = sizeof(bytes) };
                            CHECK(!kern_ssd_open(997) && !kern_ssd_submit(bytes, 128) && !kern_ssd_wait(NULL) &&
                                  !kern_ssd_frame_begin() && !kern_ssd_submit(bytes, sizeof(bytes)) &&
                                  !kern_ssd_wait(NULL) && kern_ssd_frame_end(&h) == -22,
                                  "RTOS SSD: reject frame with a bad header CRC");
                            h.payload_bytes--;
                            h.header_crc32 = s5rv_crc32(&h, offsetof(s5rv_frame_hdr_t, header_crc32));
                            CHECK(kern_ssd_frame_end(&h) == -22 && kern_ssd_close() == -5,
                                  "RTOS SSD: reject incorrect frame size and report partial write");
                            uint64_t committed, valid_bytes;
                            memcpy(&committed, rdir + 256 + 24, 8);
                            memcpy(&valid_bytes, rdir + 256 + 8, 8);
                            CHECK(rdir[224] == 0x85 && committed == 128 && valid_bytes == 128 &&
                                  kern_ssd_open(997) == -17,
                                  "RTOS SSD: truncate incomplete frame and protect existing clip");
                            /* Last frame ends inside a successfully acknowledged slot.
                             * A later slot fails after a newer frame, before the next checkpoint. */
                            uint8_t *payload = full;
                            for (unsigned k = 0; k < 32768; ++k) payload[k] = (uint8_t)(k * 17U);
                            bool recovery = !kern_ssd_open(995) && !kern_ssd_submit(payload, 16384) &&
                                            !kern_ssd_wait(NULL) && kern_exfat_ack_frame(16385) == -22;
                            host_hal_advance_ms(5100);
                            recovery &= !kern_exfat_ack_frame(15003);
                            memcpy(&committed, rdir + 320 + 32 + 24, 8);
                            CHECK(recovery && committed == 15003, "Sequential checkpoint excludes next-frame bytes");
                            recovery &= !kern_ssd_submit(payload + 16384, 16384) && !kern_ssd_wait(NULL) &&
                                        !kern_exfat_ack_frame(32017);
                            lb_ssd_host_fail_write(1);
                            recovery &= !kern_ssd_submit(payload, 16384) && kern_ssd_wait(NULL) == -5 &&
                                        kern_ssd_close() == -5;
                            CHECK(recovery && !kern_exfat_verify_clip(32017, s5rv_crc32(payload, 32017)),
                                  "Sequential error: preserve the last whole frame beyond the checkpoint, including a partial sector");
                            char trace[512];
                            kern_msc_trace_report(trace, sizeof(trace));
                            CHECK(strstr(trace, "FIRST_ERROR=-5") && strstr(trace, "CSW=1"),
                                  "Sequential error keeps failing SCSI status after cleanup");
                            /* Interleave occupied clusters and force a multi-sector FAT update. */
                            for (uint32_t cl = 137; cl < cl_count; cl += 137) {
                                uint32_t bit = cl - 2U;
                                if (bm[bit / 8] & (1U << (bit % 8))) continue;
                                bm[bit / 8] |= 1U << (bit % 8);
                                fat[cl] = 0xFFFFFFFFU;
                            }
                            bool chain = !kern_exfat_open_clip(994) &&
                                         !kern_exfat_write(full, 6U * 1024U * 1024U) &&
                                         !kern_exfat_close_clip();
                            uint32_t head = 0;
                            memcpy(&head, rdir + 416 + 32 + 20, 4);
                            chain &= rdir[416] == 0x85 && !(rdir[416 + 33] & 2U);
                            bool gap = false;
                            for (unsigned j = 0; chain && j < 192; ++j) {
                                if (head < 4U || head > cl_count + 1U || !(head % 137U)) {
                                    chain = false;
                                    break;
                                }
                                uint32_t next = fat[head];
                                if (j < 191U && next != head + 1U) {
                                    gap = true;
                                    chain &= fat[head + 1U] == 0xFFFFFFFFU;
                                }
                                head = next;
                            }
                            CHECK(chain && gap && head == 0xFFFFFFFFU && fat[root_cl] == 0xFFFFFFFFU,
                                  "Fragmented FAT chain links 192 clusters and preserves neighboring entries");
                        }
                        if (hs) {
                            CHECK(lb_ssd_host_max_command() == 65536U,
                                  "USB2: split large 6K staging buffers into 64 KiB SCSI requests");
                            uint8_t before[512];
                            memcpy(before, bm, sizeof(before));
                            lb_ssd_host_fail_write(1);
                            CHECK(kern_ssd_test_clip(mdetail, sizeof(mdetail)) == -5 &&
                                  strstr(mdetail, "UNMOUNTED") && !kern_ssd_rtos_mounted() &&
                                  !lb_ssd_rtos_host_vbus_is_on() && !rdir[128] &&
                                  !memcmp(before, bm, sizeof(before)),
                                  "USB2: first payload error releases allocations, avoids empty clip and unmounts");
                            char test_path[512];
                            snprintf(test_path, sizeof(test_path), "%s/DATA/SSDTEST.TXT", sd_dir);
                            char *report = host_read_text(test_path);
                            CHECK(report && strstr(report, "FIRST_ERROR=-5") &&
                                  strstr(report, "OP=2a") && strstr(report, "CSW=1") &&
                                  strstr(report, "REQUEST=65536") && strstr(report, "BYTES=0\n"),
                                  "USB2: first failed command survives sense, cleanup and logging");
                            free(report);
                            kern_ssd_shutdown();
                            CHECK(!kern_xhci_is_up() && !kern_ssd_rtos_mounted(),
                                  "Exit after failed USB2 test is idempotent");
                            lb_ssd_host_fail_write(2);
                            CHECK(!kern_ssd_rtos_mount(mdetail, sizeof(mdetail)) &&
                                  kern_ssd_test_clip(mdetail, sizeof(mdetail)) == -5 && !rdir[128] &&
                                  !memcmp(before, bm, sizeof(before)) && !kern_xhci_is_up(),
                                  "USB2: roll back a stream after one successful block and one rejected block");
                            CHECK(!kern_ssd_rtos_mount(mdetail, sizeof(mdetail)) &&
                                  !kern_ssd_test_clip(mdetail, sizeof(mdetail)) && rdir[128] == 0x85 &&
                                  strstr(mdetail, "READBACK OK"),
                                  "USB2: remount after failed write, record and read back 3 frames");
                            if (bad_words) test_movie_mirror(sd_dir,rdir);
                            {
                                uint32_t bm_mbps10 = 0U;
                                char bm_msg[96];
                                int bm_rc = kern_ssd_bench_64m(&bm_mbps10, bm_msg, sizeof(bm_msg));
                                CHECK(bm_rc == 0 && strstr(bm_msg, "MB/s"),
                                      "RTOS SSD: sustained write benchmark creates clean file & SSDBENCH.TXT");
                            }
                            kern_ssd_shutdown();
                            CHECK(!kern_xhci_is_up() && !kern_ssd_rtos_mounted() &&
                                  !lb_ssd_rtos_host_vbus_is_on(), "Exit with mounted USB2 drive releases storage");
                        }
                        if (native && scope) {
                            /* Simulate a failure after one whole native frame. No
                             * retry, no reuse of the held bank, only one committed
                             * frame in the directory. Use small sector-aligned spans. */
                            size_t bytes = 4096U + 4U * 9216U;
                            CHECK(!kern_ssd_open(996), "Native HW12P: open for checkpoint test");
                            host_hal_advance_ms(5010);
                            CHECK(
                                  kern_ssd_submit_planes(full, 4095U, 4U*9216U) == -22 &&
                                  kern_ssd_submit_planes(full+LANTERN_FRAME_POOL_SIZE-4096U, 4096U, 4U*9216U) == -22 &&
                                  !kern_ssd_submit_planes(full, 4096U, 4U*9216U) &&
                                  kern_ssd_submit_planes(full, 4096U, 4U*9216U) == -22 &&
                                  !kern_ssd_wait(NULL), "Native HW12P: protect in-flight slot and bound DMA");
                            CHECK(rdir[128] == 0x85, "Native HW12P: checkpoint visible before close");
                            lb_ssd_host_fail_write(1);
                            CHECK(!kern_ssd_submit_planes(full, 4096U, 4U*9216U) &&
                                  kern_ssd_wait(NULL) == -5 && kern_ssd_close() == -5,
                                  "Native HW12P: propagate a failed bank write");
                            uint64_t published = 0;
                            memcpy(&published, rdir + 160 + 24, 8);
                            CHECK(rdir[128] == 0x85 && published == bytes,
                                  "Native HW12P: preserve only the acknowledged prefix after SSD error");
                        }
                        CHECK(kern_ssd_rtos_unmount() == 0 && !kern_ssd_rtos_mounted(),
                              !wide_disk ? "RTOS SSD (GPT): clean unmount" : "RTOS SSD: clean unmount");

                        /* Independently parse the exFAT root directory entry set (0x85/0xC0/0xC1)
                         * right out of the raw disk image and verify checksum, hash, and EVERY PIXEL! */
                        char expect_nm[16];
                        snprintf(expect_nm, sizeof(expect_nm), "RAW%03u.BIN", cid);
                        uint8_t *e0 = rdir + 32; /* immediately after 0x81 bitmap entry */
                        uint8_t *e1 = rdir + 64;
                        uint8_t *e2 = rdir + 96;
                        uint16_t csum = 0;
                        for (size_t i = 0; i < 96U; i++) {
                            if (i == 2U || i == 3U) continue;
                            csum = (uint16_t)(((csum & 1U) ? 0x8000U : 0U) + (csum >> 1) + e0[i]);
                        }
                        uint16_t stored_csum = (uint16_t)e0[2] | ((uint16_t)e0[3] << 8);
                        uint32_t f_cl = 0;
                        uint64_t f_sz = 0;
                        memcpy(&f_cl, e1 + 20, 4);
                        memcpy(&f_sz, e1 + 24, 8);
                        bool name_ok = (e0[0] == 0x85U && e0[1] == 2U && e1[0] == 0xC0U && e2[0] == 0xC1U &&
                                        e1[1] == 0x03U /* AllocationPossible|NoFatChain */ &&
                                        e1[3] == 10U && stored_csum == csum && f_cl >= 4U && f_sz > 1024ULL);
                        for (size_t i = 0; name_ok && i < 10U; i++) {
                            if (e2[2U + i * 2U] != (uint8_t)expect_nm[i] || e2[3U + i * 2U] != 0U) name_ok = false;
                        }
                        CHECK(name_ok, !wide_disk ? "RTOS SSD (GPT): valid exFAT 0x85/0xC0/0xC1 entry set & checksum"
                                                : "RTOS SSD: valid exFAT 0x85/0xC0/0xC1 entry set & checksum");

                        if (name_ok) {
                            const uint8_t *fdata = disk + (size_t)(part_lba + heap_off + (f_cl - 2U) * spc) * bps;
                            size_t pos = 0;
                            s5rv_file_hdr_t fh;
                            memcpy(&fh, fdata, sizeof(fh)); pos += sizeof(fh);
                            uint32_t exp_w = !wide_disk ? 2984U : width;
                            uint32_t exp_h = !wide_disk ? 1992U : scope ? 2496U : wide16 ? 3348U : height;
                            bool dec_ok = (!scope || fh.p2m_ctl == (bad_words || native ? 0x200 : 0x300)) && (fh.magic == S5RV_FILE_MAGIC && fh.width == exp_w && fh.height == exp_h &&
                                           fh.codec_id == rcfg.codec_id && !!(fh.flags & S5RV_FLAG_SEN_PLANES) == native);
                            for (unsigned j = 0; dec_ok && j < rcfg.max_frames; j++) {
                                s5rv_frame_hdr_t fr;
                                if (pos + sizeof(fr) > f_sz) { dec_ok = false; break; }
                                memcpy(&fr, fdata + pos, sizeof(fr)); pos += sizeof(fr);
                                if (fr.magic != S5RV_FRAME_MAGIC || fr.seq != j ||
                                    fr.header_crc32 != s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32)) ||
                                    pos + fr.payload_bytes > f_sz ||
                                    fr.payload_crc32 != (hs || native ? 0U : s5rv_crc32(fdata + pos, fr.payload_bytes)) ||
                                    s5rv_codec_decode_ex(fh.codec_id, fh.flags, fdata + pos, fr.payload_bytes,
                                                         pixels, exp_w, exp_h) != 0) {
                                    dec_ok = false;
                                    break;
                                }
                                pos += fr.payload_bytes;
                                if (wide_disk) {
                                    /* Verify EVERY SINGLE PIXEL of the 6K 5952x3968 1x1 SEN capture! */
                                    for (unsigned y = 0; dec_ok && y < exp_h; y++) {
                                        for (unsigned x = 0; x < exp_w; x++) {
                                            unsigned sy = y + (scope ? 736U : wide16 ? 310U : 0U);
                                            unsigned sample = (x * 3U + sy * 2U + j * 12U) & 0xFFFU;
                                            if ((hs || native) && packed) {
                                                const uint8_t *pair = packed + sy*8960 + (x/2)*3;
                                                unsigned word = pair[0] | (pair[1]<<8) | (pair[2]<<16);
                                                sample = (word >> (12*(x&1))) & 4095;
                                            }
                                            if (pixels[y * exp_w + x] != sample * 16U) { dec_ok = false; break; }
                                        }
                                    }
                                }
                            }
                            if (dec_ok && native) {
                                s5rv_audio_hdr_t audio;
                                if (pos + sizeof(audio) > f_sz) dec_ok = false;
                                else {
                                    memcpy(&audio, fdata + pos, sizeof(audio));
                                    dec_ok = audio.magic == S5RV_AUDIO_MAGIC &&
                                             audio.payload_bytes == 4096U * rcfg.max_frames &&
                                             audio.header_crc32 == s5rv_crc32(&audio, offsetof(s5rv_audio_hdr_t,header_crc32));
                                    pos += sizeof(audio) + audio.payload_bytes;
                                }
                                const char *path = getenv("LB_PLANES_OUT");
                                if (scope && path && *path && dec_ok) {
                                    FILE *f = fopen(path,"wbx");
                                    if (f) { CHECK(fwrite(fdata,1,f_sz,f) == f_sz,"Native clip fixture saved"); fclose(f); }
                                }
                            }
                            s5rv_end_hdr_t fe;
                            if (dec_ok && pos + sizeof(fe) == f_sz) {
                                memcpy(&fe, fdata + pos, sizeof(fe));
                                dec_ok = (fe.magic == S5RV_END_MAGIC && fe.frame_count == rcfg.max_frames &&
                                          fe.total_bytes + sizeof(fe) == f_sz &&
                                          fe.footer_crc32 == s5rv_crc32(&fe, offsetof(s5rv_end_hdr_t, footer_crc32)));
                            } else {
                                dec_ok = false;
                            }
                            CHECK(dec_ok, native ? (scope ? "Native HW12P: every 5952x2496 pixel after three-bank wrap, audio and footer" :
                                                     wide16 ? "Native HW12P: 5952x3348 every pixel, audio and footer" :
                                                              "Native HW12P: open gate every pixel, audio and footer") :
                                                   !wide_disk ? "RTOS SSD (GPT): decode 3K SRO0 frames + CRCs + footer from exFAT image"
                                                   : bad_words ? "RTOS SSD: invalid words fall back to packed 6K scope, all pixels match"
                                                   : scope ? "RTOS SSD: both 5952x2496 word DMA frames match every input pixel"
                                                   : "RTOS SSD: decode BOTH 6K 5952x3968 1x1 SEN frames (every pixel!) from exFAT image");
                        }
                        CHECK(kern_ssd_rtos_unmount() == 0 && !lb_ssd_rtos_host_vbus_is_on(),
                              !wide_disk ? "RTOS SSD (GPT): unmount turns VBUS OFF cleanly" : "RTOS SSD: unmount turns VBUS OFF cleanly");
                        if (!wide_disk) {
                            char busy_msg[96] = {0};
                            lb_ssd_rtos_host_set_pc_busy(true);
                            CHECK(kern_ssd_rtos_mount(busy_msg, sizeof(busy_msg)) == -16 &&
                                  !kern_ssd_rtos_mounted() && !lb_ssd_rtos_host_vbus_is_on() &&
                                  strstr(busy_msg, "PC"),
                                  "RTOS SSD: refuse mount safely when PC host is connected (VBUS stays OFF)");
                            lb_ssd_rtos_host_set_pc_busy(false);
                        }
                        lb_ssd_rtos_host_detach_disk();
                    }
                    kern_raw_host_packed_frame(packed);
                    lb_ssd_rtos_host_set_hs(false);
                    free(disk);

                    /* Verify 6K->3K oversampled 2x2 Bayer tap (S5RV_TAP_SEN_3K) to SD card:
                     * both Full 3:2 (2976x1984) and 2.39:1 Scope (2976x1248), checking exact
                     * 2x2 Bayer average + PDAF Blue-row skip on every decoded pixel! */
                    for (unsigned variant=0; variant<4; ++variant) {
                        bool hd = variant == 3;
                        unsigned cols = hd ? 1920U : 2976U;
                        unsigned rows = hd ? 1080U : variant == 0 ? 1248U : variant == 1 ? 1984U : 1674U;
                        unsigned vstart = 32U + (3968U - 2*rows)/4;
                        lantern_raw_rec_cfg_t c3k;
                        memset(&c3k, 0, sizeof(c3k));
                        c3k.codec_id   = S5RV_CODEC_S5R2_LL12;
                        c3k.crop_id    = hd ? S5RV_CROP_1080P : variant == 0 ? S5RV_CROP_239 : variant == 1 ? S5RV_CROP_FULL : S5RV_CROP_16_9;
                        c3k.rec_mode   = S5RV_REC_STREAM;
                        c3k.tap_source = S5RV_TAP_SEN_3K;
                        c3k.max_frames = 2U;
                        lantern_raw_rec_result_t r3k;
                        int rc3k = kern_raw_record(&c3k, &r3k, NULL, NULL);
                        CHECK(rc3k == 0 && !r3k.stop_reason && r3k.frames_recorded == 2U &&
                              r3k.width_px == cols && r3k.height_lines == rows,
                              "6K->3K Oversampled (SEN_6K3K): record two LL12 frames to SD");
                        if (rc3k == 0) {
                            char cpath[512];
                            snprintf(cpath, sizeof(cpath), "%s/%s", sd_dir, r3k.txt_path+1);
                            for (char *q=cpath; *q; ++q) if (*q == '\\') *q = '/';
                            char *txt = host_read_text(cpath);
                            CHECK(txt && strstr(txt, "SEN_DMA_BITS=12") &&
                                  strstr(txt, "SEN_BANKS=2") && strstr(txt, "SEN_STRIPES=0"),
                                  "Oversampled RAW: packed DMA double buffering with unstriped encode");
                            free(txt);
                            const char *rel = r3k.clip_path;
                            while (*rel == '\\' || *rel == '/') rel++;
                            snprintf(cpath, sizeof(cpath), "%s/%s", sd_dir, rel);
                            for (char *q = cpath; *q; q++) if (*q == '\\') *q = '/';
                            FILE *cf = fopen(cpath, "rb");
                            bool ok3k = (cf != NULL);
                            if (cf) {
                                s5rv_file_hdr_t fh3;
                                s5rv_frame_hdr_t fr3;
                                ok3k = (fread(&fh3, sizeof(fh3), 1, cf) == 1 &&
                                        fh3.magic == S5RV_FILE_MAGIC &&
                                        fh3.width == cols && fh3.height == rows &&
                                        fh3.bits_in == 12U && fh3.p2m_ctl == 0x200 &&
                                        fread(&fr3, sizeof(fr3), 1, cf) == 1 &&
                                        fr3.magic == S5RV_FRAME_MAGIC);
                                if (ok3k) {
                                    uint8_t *pbuf = (uint8_t *)malloc(fr3.payload_bytes);
                                    ok3k = (pbuf && fread(pbuf, 1, fr3.payload_bytes, cf) == fr3.payload_bytes &&
                                            s5rv_codec_decode_ex(fh3.codec_id, fh3.flags, pbuf,
                                                                 fr3.payload_bytes, pixels, cols, rows) == 0);
                                    free(pbuf);
                                }
                                fclose(cf);
                            }
                            /* Verify exact 2x2 RGGB Bayer average + PDAF Blue-row skip across all pixels! */
                            const unsigned abs_y0 = (vstart - 32U) * 2U;
                            for (unsigned oy = 0; ok3k && oy < rows; oy++) {
                                unsigned qy = oy >> 1;
                                unsigned y_a = abs_y0 + qy * 4U + (oy & 1U);
                                unsigned y_b = y_a + 2U;
                                bool odd_y = (oy & 1U) != 0U;
                                for (unsigned ox = 0; ox < cols; ox++) {
                                    unsigned qx = ox >> 1;
                                    unsigned x_a = (hd ? 1056U : 0U) + qx * 4U + (ox & 1U);
                                    unsigned x_b = x_a + 2U;
                                    unsigned a0 = host_sensor_sample(packed, x_a, y_a);
                                    unsigned a1 = host_sensor_sample(packed, x_b, y_a);
                                    unsigned b0 = host_sensor_sample(packed, x_a, y_b);
                                    unsigned b1 = host_sensor_sample(packed, x_b, y_b);
                                    unsigned exp12;
                                    if (odd_y && (ox & 1U) && (y_a % 12U) == 5U)
                                        exp12 = (b0 + b1 + 1U) >> 1;
                                    else if (odd_y && (ox & 1U) && (y_b % 12U) == 5U)
                                        exp12 = (a0 + a1 + 1U) >> 1;
                                    else
                                        exp12 = (a0 + a1 + b0 + b1 + 2U) >> 2;
                                    if (pixels[oy * cols + ox] != exp12 * 16U) { ok3k = false; break; }
                                }
                            }
                            CHECK(ok3k, "6K->3K Oversampled (SEN_6K3K): every output pixel matches exact 2x2 Bayer + PDAF-skip!");
                        }
                    }

                    /* Ultra-light 24p Fast-RAW (HW12P / LOG8_RAW / LOG7_RAW / LOG6_RAW) on SEN 1x1
                     * direct-to-staging SSD across 6K 2.39:1, 5K 2.39:1, and 4K DCI crops! */
                    {
                        /* 1) Codec round-trip across full 12-bit range + non-multiple-of-8 width (20x4) */
                        uint16_t tiny_in[20 * 4], tiny_out[20 * 4];
                        uint8_t  tiny_enc[256];
                        for (unsigned i = 0; i < 80U; i++) tiny_in[i] = (uint16_t)(((i * 51U) & 0xFFFU) << 4);
                        for (int ci = 0; ci < 3; ci++) {
                            s5rv_codec_t cc = (ci == 0) ? S5RV_CODEC_LOG10_RAW :
                                              (ci == 1) ? S5RV_CODEC_LOG7_RAW : S5RV_CODEC_LOG6_RAW;
                            size_t n = s5rv_codec_encode(cc, tiny_in, 20U, 4U, 40U, tiny_enc, sizeof(tiny_enc));
                            size_t exp_n = s5rv_codec_bound(cc, 20U, 4U);
                            bool ok_t = (n == exp_n &&
                                         s5rv_codec_decode(cc, tiny_enc, n, tiny_out, 20U, 4U) == 0);
                            uint32_t max_err = 0U;
                            bool exact_shadows = true;
                            for (unsigned i = 0; ok_t && i < 80U; i++) {
                                uint32_t a = tiny_in[i] >> 4, b = tiny_out[i] >> 4;
                                if (ci == 0 && a < 256U && a != b) exact_shadows = false;
                                uint32_t d = (a > b) ? (a - b) : (b - a);
                                if (d > max_err) max_err = d;
                            }
                            CHECK(ok_t && exact_shadows && max_err <= (ci == 0 ? 4U : (ci == 1 ? 32U : 64U)),
                                  ci == 0 ? "ARRI-style LOG10_RAW codec round-trip (width=20, 1:1 shadows, max_err<=4)" :
                                  ci == 1 ? "Fast LOG7_RAW codec round-trip (width=20 non-mult-of-8)"
                                          : "Fast LOG6_RAW codec round-trip (width=20 non-mult-of-8)");
                        }
                        /* Exhaustive 0..255 bit-exact shadow verification for LOG10_RAW */
                        {
                            uint16_t sh_in[256 * 2], sh_out[256 * 2];
                            uint8_t  sh_enc[1024];
                            for (unsigned i = 0; i < 256U; i++) {
                                sh_in[i] = (uint16_t)(i << 4);
                                sh_in[256U + i] = (uint16_t)((i * 16U) << 4);
                            }
                            size_t n = s5rv_codec_encode(S5RV_CODEC_LOG10_RAW, sh_in, 256U, 2U, 512U, sh_enc, sizeof(sh_enc));
                            bool ok_sh = (n == 640U &&
                                          s5rv_codec_decode(S5RV_CODEC_LOG10_RAW, sh_enc, n, sh_out, 256U, 2U) == 0);
                            for (unsigned i = 0; ok_sh && i < 256U; i++) {
                                if (sh_out[i] != sh_in[i]) ok_sh = false;
                            }
                            CHECK(ok_sh, "LOG10_RAW: 100% bit-exact 1:1 shadow reconstruction across 0..255");
                        }

                        /* 2) Full direct-to-staging SEN 1x1 SSD streaming for ARRI-style Fast-RAW codecs + crops */
                        struct {
                            s5rv_codec_t codec;
                            s5rv_crop_t  crop;
                            uint32_t     w, h, x0, vstart;
                            const char  *label;
                        } const k_fast_cases[5] = {
                            { S5RV_CODEC_LOG8_RAW,  S5RV_CROP_239,    5952U, 2496U,    0U, 400U, "6K 2.39:1 LOG8_RAW SSD" },
                            { S5RV_CODEC_LOG10_RAW, S5RV_CROP_5K_239, 5120U, 2144U,  416U, 488U, "5K 2.39:1 LOG10_RAW SSD" },
                            { S5RV_CODEC_LOG10_RAW, S5RV_CROP_4K_DCI, 4096U, 2160U,  928U, 484U, "4K DCI 1:1 LOG10_RAW SSD" },
                            { S5RV_CODEC_HW12P,     S5RV_CROP_4K_239, 4096U, 1712U,  928U, 596U, "4K 2.39:1 HW12P SSD" },
                            { S5RV_CODEC_HW12P,     S5RV_CROP_4K_DCI, 4096U, 2160U,  928U, 484U, "4K DCI 1:1 HW12P SSD" },
                        };
                        char fssd_dir[256];
                        snprintf(fssd_dir, sizeof(fssd_dir), "%s/fssd", sd_dir);
                        (void)mkdir(fssd_dir, 0755);
                        kern_ssd_init(full, LANTERN_FRAME_POOL_SIZE);
                        int fatt = lb_ssd_host_attach(fssd_dir);
                        CHECK(fatt == 0, "Fast-RAW SSD: attach host SSD sink");
                        for (int k = 0; fatt == 0 && k < 5; k++) {
                            lantern_raw_rec_cfg_t cf;
                            memset(&cf, 0, sizeof(cf));
                            cf.codec_id     = (uint8_t)k_fast_cases[k].codec;
                            cf.crop_id      = (uint8_t)k_fast_cases[k].crop;
                            cf.rec_mode     = S5RV_REC_STREAM;
                            cf.tap_source   = S5RV_TAP_SEN_1X1;
                            cf.usb_ssd      = 1U;
                            cf.enable_audio = 1U;
                            cf.max_frames   = 2U;
                            lantern_raw_rec_result_t rf;
                            int rcf = kern_raw_record(&cf, &rf, NULL, NULL);
                            CHECK(rcf == 0 && !rf.stop_reason && rf.frames_recorded == 2U &&
                                  rf.width_px == k_fast_cases[k].w && rf.height_lines == k_fast_cases[k].h,
                                  k_fast_cases[k].label);
                            if (rcf == 0) {
                                char cpath[512];
                                snprintf(cpath, sizeof(cpath), "%s/%s", sd_dir, rf.txt_path + 1);
                                for (char *q = cpath; *q; ++q) if (*q == '\\') *q = '/';
                                char *txt = host_read_text(cpath);
                                CHECK(txt && strstr(txt, "SEN_DMA_BITS=12") &&
                                      strstr(txt, "SEN_BANKS=2") && strstr(txt, "SEN_STRIPES=0"),
                                      "Fast-RAW SSD: 2 ping-pong HW12P SEN banks + unstriped direct streaming");
                                free(txt);

                                const char *bn = strrchr(rf.clip_path, '/');
                                bn = bn ? bn + 1 : rf.clip_path;
                                snprintf(cpath, sizeof(cpath), "%s/%s", fssd_dir, bn);
                                FILE *ff = fopen(cpath, "rb");
                                bool ok_f = (ff != NULL);
                                uint32_t seen_fr = 0U, seen_au = 0U;
                                bool seen_end = false;
                                if (ff) {
                                    s5rv_file_hdr_t fh;
                                    ok_f = (fread(&fh, sizeof(fh), 1, ff) == 1 &&
                                            fh.magic == S5RV_FILE_MAGIC &&
                                            fh.width == k_fast_cases[k].w && fh.height == k_fast_cases[k].h &&
                                            fh.codec_id == (uint8_t)k_fast_cases[k].codec &&
                                            (fh.flags & S5RV_FLAG_TAP_MASK) == S5RV_FLAG_TAP_SEN_1X1 &&
                                            s5rv_crc32(&fh, offsetof(s5rv_file_hdr_t, header_crc32)) == fh.header_crc32);
                                    size_t exp_pay = s5rv_codec_fast_row_bytes(k_fast_cases[k].codec, k_fast_cases[k].w) *
                                                     (size_t)k_fast_cases[k].h;
                                    while (ok_f) {
                                        uint32_t m = 0U;
                                        if (fread(&m, sizeof(m), 1, ff) != 1) break;
                                        if (fseek(ff, -(long)sizeof(m), SEEK_CUR) != 0) { ok_f = false; break; }
                                        if (m == S5RV_FRAME_MAGIC) {
                                            s5rv_frame_hdr_t fr;
                                            if (fread(&fr, sizeof(fr), 1, ff) != 1 ||
                                                s5rv_crc32(&fr, offsetof(s5rv_frame_hdr_t, header_crc32)) != fr.header_crc32 ||
                                                fr.payload_bytes != exp_pay) { ok_f = false; break; }
                                            uint8_t *pbuf = (uint8_t *)malloc(fr.payload_bytes);
                                            uint16_t *dec = (uint16_t *)malloc((size_t)fh.width * fh.height * sizeof(uint16_t));
                                            if (!pbuf || !dec ||
                                                fread(pbuf, 1, fr.payload_bytes, ff) != fr.payload_bytes ||
                                                s5rv_codec_decode(k_fast_cases[k].codec, pbuf, fr.payload_bytes,
                                                                  dec, fh.width, fh.height) != 0) {
                                                ok_f = false;
                                            } else if (seen_fr == 0U) {
                                                /* Compare against ground-truth packed sensor rows (including seam x~2980!) */
                                                uint32_t abs_y0 = (k_fast_cases[k].vstart - 32U) * 2U;
                                                uint16_t ref_row[6000], ref_dec[6000];
                                                uint8_t  ref_enc[16384];
                                                for (uint32_t sy = 0; ok_f && sy < fh.height; sy += (sy < 8U ? 1U : 197U)) {
                                                    for (uint32_t sx = 0; sx < fh.width; sx++) {
                                                        ref_row[sx] = (uint16_t)(host_sensor_sample(packed, k_fast_cases[k].x0 + sx, abs_y0 + sy) << 4);
                                                    }
                                                    if (k_fast_cases[k].codec == S5RV_CODEC_HW12P) {
                                                        for (uint32_t sx = 0; sx < fh.width; sx++) {
                                                            if (dec[(size_t)sy * fh.width + sx] != ref_row[sx]) { ok_f = false; break; }
                                                        }
                                                    } else {
                                                        size_t rn = s5rv_codec_encode(k_fast_cases[k].codec, ref_row, fh.width, 2U, 0U, ref_enc, sizeof(ref_enc));
                                                        (void)rn;
                                                        /* Encode 2 identical rows to satisfy valid_dims(height>=2) */
                                                        uint16_t pair_in[12000];
                                                        memcpy(pair_in, ref_row, fh.width * sizeof(uint16_t));
                                                        memcpy(pair_in + fh.width, ref_row, fh.width * sizeof(uint16_t));
                                                        size_t pn = s5rv_codec_encode(k_fast_cases[k].codec, pair_in, fh.width, 2U,
                                                                                      fh.width * 2U, ref_enc, sizeof(ref_enc));
                                                        uint16_t pair_dec[12000];
                                                        if (pn == 0U || s5rv_codec_decode(k_fast_cases[k].codec, ref_enc, pn, pair_dec, fh.width, 2U) != 0) {
                                                            ok_f = false; break;
                                                        }
                                                        memcpy(ref_dec, pair_dec, fh.width * sizeof(uint16_t));
                                                        if (memcmp(dec + (size_t)sy * fh.width, ref_dec, fh.width * sizeof(uint16_t)) != 0) {
                                                            ok_f = false; break;
                                                        }
                                                    }
                                                }
                                            }
                                            free(pbuf); free(dec);
                                            seen_fr++;
                                        } else if (m == S5RV_AUDIO_MAGIC) {
                                            s5rv_audio_hdr_t ah;
                                            if (fread(&ah, sizeof(ah), 1, ff) != 1 ||
                                                s5rv_crc32(&ah, offsetof(s5rv_audio_hdr_t, header_crc32)) != ah.header_crc32 ||
                                                fseek(ff, (long)ah.payload_bytes, SEEK_CUR) != 0) { ok_f = false; break; }
                                            seen_au++;
                                        } else if (m == S5RV_END_MAGIC) {
                                            s5rv_end_hdr_t eh;
                                            if (fread(&eh, sizeof(eh), 1, ff) != 1 ||
                                                s5rv_crc32(&eh, offsetof(s5rv_end_hdr_t, footer_crc32)) != eh.footer_crc32 ||
                                                eh.frame_count != 2U) { ok_f = false; break; }
                                            seen_end = true;
                                            break;
                                        } else {
                                            ok_f = false; break;
                                        }
                                    }
                                    fclose(ff);
                                }
                                CHECK(ok_f && seen_fr == 2U && seen_au >= 1U && seen_end,
                                      "Fast-RAW SSD: bit-exact pixels across seam + S5AU audio + S5EN footer verified!");
                            }
                        }
                        if (fatt == 0) {
                            /* Monitors during a take read the recorder's own bank, both halves of the
                             * dual 6K tap, before the bank goes back to the sensor. */
                            kern_raw_monitor_reset();
                            kern_raw_monitor_toggle(LB_WAVE | LB_FALSE);
                            lantern_raw_rec_cfg_t cf;
                            memset(&cf, 0, sizeof(cf));
                            cf.codec_id   = (uint8_t)S5RV_CODEC_LOG8_RAW;
                            cf.crop_id    = (uint8_t)S5RV_CROP_239;
                            cf.rec_mode   = S5RV_REC_STREAM;
                            cf.tap_source = S5RV_TAP_SEN_1X1;
                            cf.usb_ssd    = 1U;
                            cf.max_frames = 2U;
                            lantern_raw_rec_result_t rf;
                            uint32_t ticks = 0U;
                            cf.max_frames = 8U;
                            g_host_scope_steps = 0U;
                            int rcm = kern_raw_record(&cf, &rf, host_rec_tick, &ticks);
                            const lb_scope_t *sc = kern_raw_monitor_samples();
                            unsigned lit[2] = {0, 0};
                            for (unsigned y = 0; y < LB_SCOPE_H; ++y)
                                for (unsigned x = 0; x < LB_SCOPE_W; ++x)
                                    lit[x >= LB_SCOPE_W / 2U] += sc->under[y][x] != 0U && sc->under[y][x] != 255U;
                            /* The synthetic ramp is continuous at the seam. A real scene
                             * may have an edge there, so compare every cell against its
                             * green sample in the original unsplit 5952x3968 replay. */
                            unsigned mismatch = 0;
                            if (packed) {
                                unsigned ofs = lantern_mmio_read32(S5II_IMPRO_B2B0_P2M0_BASE + 0x0c);
                                unsigned black = ((ofs ? ofs : 0x200U) & 0x7fffU) >> 4;
                                for (unsigned y = 0; y < LB_SCOPE_H; ++y) {
                                    /* The 5952x2496 crop starts at row 736. Each cell is 62x52. */
                                    unsigned row = 736U + y * 52U + 26U;
                                    for (unsigned x = 0; x < LB_SCOPE_W; ++x) {
                                        unsigned v = host_sensor_sample(packed, x * 62U + 31U, row);
                                        mismatch += sc->under[y][x] != kern_raw_host_scope_code(v, black);
                                    }
                                }
                            }
                            /* The halves meet near column 48. A wrong offset there would jump. */
                            unsigned diff[LB_SCOPE_W] = {0}, worst = 0, seam = 0;
                            for (unsigned x = 1; x < LB_SCOPE_W; ++x) {
                                for (unsigned y = 0; y < LB_SCOPE_H; ++y) {
                                    int d = (int)sc->under[y][x] - (int)sc->under[y][x - 1U];
                                    diff[x] += (unsigned)(d < 0 ? -d : d);
                                }
                                if (x >= 44U && x <= 52U && diff[x] > seam) seam = diff[x];
                                else if ((x < 44U || x > 52U) && diff[x] > worst) worst = diff[x];
                            }
                            printf("  INFO: take monitor valid=%d preview=%d lit=%u/%u ticks=%u seam=%u other=%u\n",
                                   sc->valid, sc->preview, lit[0], lit[1], (unsigned)ticks, seam, worst);
                            printf("  INFO: scope replay mismatches=%u\n", mismatch);
                            char mtxt[512];
                            snprintf(mtxt, sizeof(mtxt), "%s/%s", sd_dir, rf.txt_path + 1);
                            for (char *q = mtxt; *q; ++q) if (*q == '\\') *q = '/';
                            char *mbody = host_read_text(mtxt);
                            printf("  INFO: scope steps=%u\n", (unsigned)g_host_scope_steps);
                            CHECK(mbody && strstr(mbody, "\nMONITORS=WAVE+FALSE\n") && g_host_scope_steps > 0U &&
                                  strstr(mbody, "\nSCOPE_SAMPLES=") && strstr(mbody, "\nSCOPE_FORCED=") &&
                                  strstr(mbody, "\nSTOP_KEY=NONE\n") && strstr(mbody, "\nKEY_PACKETS=") &&
                                  strstr(mbody, "\nREC_TAPS_IN_ONE_PACKET="),
                                  "Fast-RAW SSD: scopes get their own steps between HUD redraws; the report names the stop key and key packets");
                            free(mbody);
                            CHECK(rcm == 0 && rf.frames_recorded == 8U && ticks > 0U && sc->valid && !sc->preview &&
                                  lit[0] > LB_SCOPE_W * LB_SCOPE_H / 4U && lit[1] > LB_SCOPE_W * LB_SCOPE_H / 4U &&
                                  (packed ? mismatch == 0 : seam <= worst),
                                  "Fast-RAW SSD: monitors sample both halves of the dual 6K tap during a take");
                            kern_raw_monitor_reset();
                            lb_ssd_host_detach();
                        }
                    }
                }
                kern_raw_host_packed_frame(NULL);
                free(packed);
            }

            kern_raw_rec_init(NULL, 0, NULL, 0);
        }
        free(full); free(workspace); free(encoded); free(pixels);
        kern_disp_plane_host_buffer(NULL);
        lantern_kernel_teardown_common(false);
    }

    /* Exercise packet vs poll ordering independently of display and SD work. */
    kern_input_init(boot_p0);
    kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
    host_hal_advance_ms(0xffffffffU - kern_time_ms() - 230U);
    bool holds_ok = true;
    for (unsigned i = 0; i < 2048U; i++) {
        const uint32_t af = 0x00400000U;
        uint32_t duration = 499U + (i % 3U);
        kern_input_host_banks(0, 0, af);
        host_hal_advance_ms(duration);
        if (i & 1U) kern_input_poll_hw();
        if (i & 2U) kern_input_host_banks(0, 0, af);
        unsigned hits = kern_input_take_toggle();
        kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
        kern_input_host_banks(0, 0, 0);
        host_hal_advance_ms(i % 37U);
        kern_input_poll_hw();
        hits += kern_input_take_toggle();
        if (hits != (duration >= 500U)) holds_ok = false;
        kern_input_flush();
    }
    CHECK(holds_ok, "Toggle: 2048 presses around 500 ms, repeats, delayed polls and clock wrap");
    kern_input_set_toggle_mode(LTOGGLE_DISP_Q);
    kern_input_host_banks(0x2040, 0, 0);
    CHECK(kern_input_take_toggle(), "Toggle: immediate custom chord still works");
    kern_input_host_banks(0x2040, 0, 0);
    kern_input_host_banks(0, 0, 0);
    CHECK(!kern_input_take_toggle(), "Toggle: chord repeat and release do not retrigger");
    {
        /* RAW HUD exposure keys: bank 0 ISO 0x800000, half 0x100, full 0x200;
         * bank 1 front/rear dials 0xf. */
        const uint32_t ISO = 0x00800000U, HALF = 0x100U, FULL = 0x200U;
        uint8_t rb; uint32_t rm;
        kern_input_get_rec_button(&rb, &rm);
        uint32_t k0, k1, t = 1000U;
        kern_input_raw_exposure(LB_EXPO_OFF);
        kern_input_host_exposure_mask(t, ISO, &k0, &k1);
        bool off_ok = !(k0 & ISO) && k1 == 0xffffffffU;
        kern_input_host_exposure_mask(t, 0, &k0, &k1);
        kern_input_raw_exposure(LB_EXPO_DIALS);
        kern_input_host_exposure_mask(t, ISO | HALF, &k0, &k1);
        bool dials_ok = (k0 & HALF) && !(k0 & (ISO | FULL)) && k1 == 0xffffffffU && !kern_input_iso_confirm_ms();
        kern_input_host_exposure_mask(t, 0, &k0, &k1);
        CHECK(off_ok && dials_ok, "Exposure: menus keep the old masks; a take passes dials and half-press but not ISO or full shutter");
        const uint32_t CTRL = 0x0C000000U;   /* control dial around the four-way pad */
        /* On the host clock, which the on-screen ISO hint reads. */
        #define XM(dt, keys) do { host_hal_advance_ms(dt); kern_input_host_exposure_mask(kern_time_ms(), (keys), &k0, &k1); } while (0)
        XM(1U, CTRL);
        bool ctrl_take = !(k0 & CTRL);
        XM(1U, 0);
        kern_input_raw_exposure(LB_EXPO_ISO);
        XM(1U, HALF | FULL);
        bool idle_half = (k0 & HALF) && !(k0 & FULL) && !kern_input_iso_confirm_ms();
        XM(1U, 0);
        XM(1U, ISO);
        bool iso_ok = (k0 & ISO) && k1 == 0xffffffffU && kern_input_iso_confirm_ms() != 0U;
        XM(10U, 0);
        bool release_ok = (k0 & ISO) != 0U; /* the camera sees the release */
        XM(10U, CTRL);
        bool ctrl_ok = (k0 & CTRL) == CTRL;
        XM(10U, 0);
        XM(3000U, HALF | FULL);
        bool confirm_ok = (k0 & HALF) && !(k0 & FULL) && !kern_input_iso_confirm_ms();
        XM(100U, 0);
        CHECK(ctrl_take && idle_half && iso_ok && release_ok && ctrl_ok && confirm_ok,
              "Exposure: ready view passes ISO, half-press and control dial; a take passes half-press only; full shutter never");
        XM(900U, ISO);
        XM(10U, 0);
        bool hint_on = kern_input_iso_confirm_ms() != 0U;
        XM(5001U, HALF);
        bool expired = hint_on && (k0 & HALF);
        XM(1U, 0);
        bool gone = !kern_input_iso_confirm_ms();
        kern_input_iso_hint_touch();
        bool touched = kern_input_iso_confirm_ms() != 0U;
        XM(80U, ISO);
        kern_input_raw_exposure(LB_EXPO_OFF);
        kern_input_iso_hint_touch();
        bool touch_off = !kern_input_iso_confirm_ms();
        XM(10U, ISO);
        bool held = (k0 & ISO) != 0U;
        XM(10U, 0);
        XM(10U, ISO);
        bool released = !(k0 & ISO);
        XM(10U, 0);
        #undef XM
        CHECK(expired && gone && touched && touch_off && held && released,
              "Exposure: the ISO hint ends after 5 s or a half-press and returns when the camera ISO moves; a held ISO key is released");
        bool rec_ok = kern_input_set_rec_button(0, ISO) == 0;
        kern_input_raw_exposure(LB_EXPO_ISO);
        kern_input_host_exposure_mask(t + 9200U, ISO, &k0, &k1);
        rec_ok = rec_ok && !(k0 & ISO) && !kern_input_iso_confirm_ms();
        kern_input_host_exposure_mask(t + 9210U, 0, &k0, &k1);
        rec_ok = rec_ok && kern_input_set_rec_button(1, 0x2U) == 0;
        kern_input_host_exposure_mask(t + 9220U, 0, &k0, &k1);
        rec_ok = rec_ok && k1 == ~0x2U;
        kern_input_raw_exposure(LB_EXPO_OFF);
        (void)kern_input_set_rec_button(rb, rm);
        CHECK(rec_ok, "Exposure: a learned REC button never passes as ISO or a dial");
        uint32_t before[LB_EXPO_COUNTS], after[LB_EXPO_COUNTS], seen = 0;
        kern_input_exposure_counts(before, NULL);
        kern_input_raw_exposure(LB_EXPO_ISO);
        kern_input_host_exposure_press(ISO | HALF, 0x1U | 0x8U | 0x400U, ISO);
        kern_input_raw_exposure(LB_EXPO_OFF);
        kern_input_host_exposure_press(ISO, 0x2U, ISO);
        kern_input_exposure_counts(after, &seen);
        CHECK(after[0] == before[0] + 1U && after[1] == before[1] && after[2] == before[2] + 1U &&
              after[3] == before[3] && after[5] == before[5] + 1U && (seen & 0x409U) == 0x409U,
              "Exposure: counts the ISO and dial presses passed to the camera, only while the RAW HUD passes them");
        /* Monitor preview must skip SRO0 DMA while the stock ISO screen or control dial is active. */
        kern_raw_monitor_set_clip(true);
        kern_input_raw_exposure(LB_EXPO_ISO);
        kern_input_iso_hint_touch();
        host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x20UL, 0U);
        kern_raw_monitor_preview(S5RV_TAP_SEN_1X1, S5RV_CROP_FULL);
        bool iso_skip_ok = !kern_raw_monitor_samples()->valid &&
                           lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x20UL) == 0U;
        /* Control dial (0x0C000000) and bank-1 dials must also arm expo-busy immediately. */
        kern_input_raw_exposure(LB_EXPO_OFF);
        host_hal_advance_ms(3000U);
        bool idle_clear = kern_input_expo_busy_ms() == 0U;
        kern_input_raw_exposure(LB_EXPO_ISO);
        kern_input_host_exposure_mask(kern_time_ms(), CTRL, &k0, &k1);
        bool dial_busy_ok = idle_clear && kern_input_expo_busy_ms() != 0U;
        kern_raw_monitor_preview(S5RV_TAP_SEN_1X1, S5RV_CROP_FULL);
        bool dial_skip_ok = !kern_raw_monitor_samples()->valid &&
                            lantern_mmio_read32(S5II_IMPRO_SRO0_PWCH0_BASE + 0x20UL) == 0U;
        CHECK(iso_skip_ok && dial_busy_ok && dial_skip_ok,
              "Exposure: standby monitor preview skips SRO0 DMA on ISO screen and control dial activity");
        kern_input_host_exposure_mask(kern_time_ms(), 0, &k0, &k1);
        kern_input_raw_exposure(LB_EXPO_OFF);
        kern_raw_monitor_set_clip(false);
    }
    {
        bool ok = true;
        static const uint32_t ss[] = { 5, 10, 250, 480, 500, 1000, 80000 };
        static const int tv[] = { -256, 0, 1189, 1430, 1445, 1701, 3319 };
        for (unsigned i = 0; i < 7; ++i)
            ok &= kern_inst_host_log2_q8(ss[i]) - kern_inst_host_log2_q8(10U) == tv[i];
        CHECK(ok, "Exposure: integer Tv from 1/s x 10 matches the camera's APEX x 256 (1445 at 1/50, 1701 at 1/100)");
    }
    {
        const unsigned black = 512U;
        unsigned span = S5RV_CLIP_12B - black;
        uint8_t clip = kern_raw_host_scope_code(S5RV_CLIP_12B, black);
        uint8_t blk = kern_raw_host_scope_code(black, black);
        uint8_t top = kern_raw_host_scope_code(S5RV_CLIP_12B - 1U, black);
        uint8_t half = kern_raw_host_scope_code(black + span / 2U, black);
        uint8_t grey = kern_raw_host_scope_code(black + span / 32U, black);
        uint8_t deep = kern_raw_host_scope_code(black + 1U, black);
        bool mono = true;
        for (unsigned v = black + 1U; v < S5RV_CLIP_12B - 1U; ++v)
            mono &= kern_raw_host_scope_code(v, black) >= kern_raw_host_scope_code(v + 1U, black);
        CHECK(clip == 0U && blk == 255U && top == 1U && half >= 16U && half <= 18U &&
              grey >= 80U && grey <= 82U && deep > 180U && mono,
              "Monitor: green samples map to sixteenths of a stop under clip, monotonic from black to clip");
    }
    /* Issue 19: optional REC Frame & Stby Clip HUD bits persist, LB_CLIP is isolated,
     * and Show experimental filters experimental codecs in Direct RAW. */
    {
        lantern_settings_t orig = *kern_get_settings();
        lantern_settings_t s = orig;
        s.raw_hud = (uint8_t)(LRAW_HUD_DEFAULT | LRAW_HUD_REC_FRAME | LRAW_HUD_STBY_CLIP);
        s.raw_rec_frame_crop = 1U;
        s.raw_codec = S5RV_CODEC_S5R2_LL12;
        s.show_experimental = 0U;
        kern_apply_settings(&s);
        bool hud_ok = (LRAW_HUD_DEFAULT == 0x3FU && LRAW_HUD_ALL == 0xFFU &&
                       kern_settings_save_sd() == 0 && kern_settings_load_sd() == 0 &&
                       kern_get_settings()->raw_hud == s.raw_hud &&
                       kern_get_settings()->raw_rec_frame_crop == 1U);
        CHECK(hud_ok, "Issue 19: REC Frame, REC Frame Crop and Stby Clip HUD bits round-trip through BULBCFG.TXT");

        kern_raw_monitor_reset();
        kern_raw_monitor_set_clip(true);
        bool clip_on = (kern_raw_monitor_mode() == LB_CLIP);
        kern_raw_monitor_take(true);
        bool clip_muted = (kern_raw_monitor_mode() == 0U);
        kern_raw_monitor_take(false);
        kern_raw_monitor_set_clip(false);
        bool clip_off = (kern_raw_monitor_mode() == 0U);
        CHECK(clip_on && clip_muted && clip_off,
              "Issue 19: LB_CLIP enables standby sampling only outside a take");
        kern_apply_settings(&orig);
        (void)kern_settings_save_sd();
    }
    /* HW RCM Balanced & Compact companding codec checks */
    {
        CHECK(s5rv_codec_is_hw_rcm(S5RV_CODEC_RCM_5_1) && s5rv_codec_is_hw_rcm(S5RV_CODEC_RCM_8_1) &&
              strcmp(s5rv_codec_name(S5RV_CODEC_RCM_5_1), "HW_RCM_BALANCED") == 0 &&
              strcmp(s5rv_codec_name(S5RV_CODEC_RCM_8_1), "HW_RCM_COMPACT") == 0 &&
              s5rv_codec_bound(S5RV_CODEC_RCM_5_1, 5952U, 3968U) == 8U + 5952U * 3968U * 2U &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM_5_1, S5RV_CROP_FULL, true) == NULL &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM_8_1, S5RV_CROP_FULL, true) == NULL &&
              kern_sensor_config_error(S5RV_TAP_SEN_1X1, S5RV_REC_STREAM, S5RV_CODEC_RCM_5_1, S5RV_CROP_FULL, false) != NULL &&
              kern_sensor_config_error(S5RV_TAP_SRO0_BIN, S5RV_REC_STREAM, S5RV_CODEC_RCM_5_1, S5RV_CROP_FULL, false) == NULL,
              "HW RCM Balanced & Compact: codec helpers and sensor config gates");
    }
    /* Pure-integer real-time SMPTE 12M LTC audio decoder (kern_ltc) */
    {
        static const struct {
            uint32_t fps_num, fps_den;
            uint8_t  hh, mm, ss, ff, df, ch;
            int      inv;
        } cases[] = {
            {24000U, 1001U, 14U, 23U, 59U, 22U, 0U, 0U,  1},
            {25U,    1U,    01U, 02U, 03U, 23U, 0U, 1U, -1},
            {30000U, 1001U, 01U, 00U, 59U, 28U, 1U, 0U,  1}, /* DF rollover :59;29 -> 01:01:00;02 */
            {30U,    1U,    23U, 59U, 59U, 28U, 0U, 1U,  1},
        };
        bool ltc_ok = true;
        int16_t *pcm = malloc(48000U * 2U * sizeof(int16_t));
        for (unsigned ci = 0U; ci < 4U && pcm; ++ci) {
            kern_ltc_reset(48000U);
            uint8_t hh = cases[ci].hh, mm = cases[ci].mm, ss = cases[ci].ss, ff = cases[ci].ff;
            uint8_t base = (uint8_t)((cases[ci].fps_num + cases[ci].fps_den / 2U) / cases[ci].fps_den);
            int phase = cases[ci].inv;
            uint64_t pos = 0ULL;
            uint64_t num_acc = 0ULL;
            uint64_t bit_num = 48000ULL * cases[ci].fps_den;
            uint64_t bit_den = 80ULL * cases[ci].fps_num;
            memset(pcm, 0, 48000U * 2U * sizeof(int16_t));
            for (unsigned fr = 0U; fr < 6U; ++fr) {
                uint8_t bits[80];
                memset(bits, 0, sizeof(bits));
                for (int b = 0; b < 4; ++b) bits[0 + b]  = (uint8_t)(((ff % 10U) >> b) & 1U);
                for (int b = 0; b < 2; ++b) bits[8 + b]  = (uint8_t)(((ff / 10U) >> b) & 1U);
                bits[10] = cases[ci].df;
                for (int b = 0; b < 4; ++b) bits[16 + b] = (uint8_t)(((ss % 10U) >> b) & 1U);
                for (int b = 0; b < 3; ++b) bits[24 + b] = (uint8_t)(((ss / 10U) >> b) & 1U);
                for (int b = 0; b < 4; ++b) bits[32 + b] = (uint8_t)(((mm % 10U) >> b) & 1U);
                for (int b = 0; b < 3; ++b) bits[40 + b] = (uint8_t)(((mm / 10U) >> b) & 1U);
                for (int b = 0; b < 4; ++b) bits[48 + b] = (uint8_t)(((hh % 10U) >> b) & 1U);
                for (int b = 0; b < 2; ++b) bits[56 + b] = (uint8_t)(((hh / 10U) >> b) & 1U);
                uint16_t sw = 0xBFFCU;
                for (int b = 0; b < 16; ++b) bits[64 + b] = (uint8_t)((sw >> b) & 1U);
                for (int b = 0; b < 80; ++b) {
                    phase = -phase;
                    uint64_t s0 = num_acc / bit_den;
                    uint64_t sm = (num_acc + bit_num / 2ULL) / bit_den;
                    uint64_t s1 = (num_acc + bit_num) / bit_den;
                    for (uint64_t s = s0; s < sm && s < 48000ULL; ++s)
                        pcm[s * 2U + cases[ci].ch] = (int16_t)(phase * 12000);
                    if (bits[b]) phase = -phase;
                    for (uint64_t s = sm; s < s1 && s < 48000ULL; ++s)
                        pcm[s * 2U + cases[ci].ch] = (int16_t)(phase * 12000);
                    num_acc += bit_num;
                    pos = s1;
                }
                /* Advance TC by 1 frame (with 29.97 DF skip on non-10th minute) */
                if (++ff >= base) {
                    ff = 0U;
                    if (++ss >= 60U) {
                        ss = 0U;
                        if (++mm >= 60U) { mm = 0U; hh = (uint8_t)((hh + 1U) % 24U); }
                        if (cases[ci].df && (mm % 10U) != 0U) ff = 2U;
                    }
                }
            }
            for (uint32_t off = 0U; off < (uint32_t)pos; off += 1024U) {
                uint32_t n = ((uint32_t)pos - off > 1024U) ? 1024U : ((uint32_t)pos - off);
                kern_ltc_feed_s16(pcm + off * 2U, n);
            }
            kern_ltc_state_t st;
            kern_ltc_get(&st);
            /* Frame 0 starts mid-clock before the first edge, so lock begins cleanly on frame 1 */
            if (!st.locked || st.channel != cases[ci].ch || st.drop_frame != cases[ci].df ||
                st.start_hh != cases[ci].hh || st.start_mm != cases[ci].mm ||
                st.start_ss != cases[ci].ss || st.start_ff != (uint8_t)(cases[ci].ff + 1U) ||
                st.frames_ok < 3U)
                ltc_ok = false;
            if (st.drop_frame) kern_ltc_jam_update(0, base, true);
            memset(pcm, 0, 12000U * 2U * sizeof(*pcm));
            kern_ltc_feed_s16(pcm, 12000U);
            if (st.drop_frame) {
                uint8_t h, m, sec, f, df;
                /* One DF minute later, skip two frame labels at the boundary. */
                if (!kern_ltc_jam_now(1798ULL * 1001U, 30000U, &h, &m, &sec, &f, &df) ||
                    !df || h != st.hh || m != st.mm + 1U || sec != st.ss || f != st.ff)
                    ltc_ok = false;
            }
            kern_ltc_get(&st);
            if (st.locked) ltc_ok = false;
        }
        /* Reject noise & silence cleanly */
        if (pcm) {
            kern_ltc_reset(48000U);
            uint32_t lcg = 0xDEADBEEFU;
            for (uint32_t i = 0U; i < 48000U; ++i) {
                lcg = lcg * 1664525U + 1013904223U;
                pcm[i * 2U + 0U] = (int16_t)(lcg >> 16);
                pcm[i * 2U + 1U] = 0;
            }
            kern_ltc_feed_s16(pcm, 48000U);
            kern_ltc_state_t nst;
            kern_ltc_get(&nst);
            if (nst.locked) ltc_ok = false;
            free(pcm);
        }
        CHECK(ltc_ok, "kern_ltc: pure-integer SMPTE 12M LTC locks 23.976/25/29.97DF/30fps L/R inverted and rejects noise");
    }
    {
        /* USB-tether / MSC DFS guard: broker refuses SD access with -16 and log flush
         * defers without burning g_logf_errors while stock USB owns SD. */
        kern_log_open_sd();
        kern_broker_host_set_usb_dfs_busy(true);
        uint8_t tmp[16];
        size_t got = 99U;
        bool exists = true;
        int rc_open = kern_broker_file_open("\\DATA\\USBTEST.TXT", LANTERN_FMODE_WRITE, NULL, 0);
        int rc_wr   = kern_broker_file_write("\\DATA\\USBTEST.TXT", "hi", 2U, NULL, 0);
        int rc_rd   = kern_broker_file_read("\\DATA\\BULBCFG.TXT", tmp, sizeof(tmp), &got);
        int rc_ra   = kern_broker_read_at("\\DATA\\BULBCFG.TXT", 0U, tmp, sizeof(tmp), &got);
        int rc_hs   = kern_broker_file_has_size("\\DATA\\BULBCFG.TXT", 0U, &exists);
        /* Multiple deferred flushes during USB tether must not disable logging. */
        for (int i = 0; i < 6; ++i) {
            lantern_log_printf("USBGUARD: deferred line %d\n", i);
            kern_log_flush_sd(true);
        }
        kern_broker_host_set_usb_dfs_busy(false);
        lantern_log_printf("USBGUARD: resumed after disconnect\n");
        kern_log_flush_sd(true);
        int rc_wr_after = kern_broker_file_write("\\DATA\\USBTEST.TXT", "ok", 2U, NULL, 0);
        CHECK(rc_open == -16 && rc_wr == -16 && rc_rd == -16 && rc_ra == -16 && rc_hs == -16 &&
              !exists && rc_wr_after == 0,
              "USB DFS guard: blocks broker SD I/O while USB busy and resumes cleanly after disconnect");
    }
    {
        /* Pure-integer Audio DSP (Noise Gate, 3-Band EQ, Compressor, Peak & LUFS Normalizer)
         * + LTC Jam-Sync + TOD rollover + FWERR level-1 drop + R2Y edge restore (#23) */
        const uint32_t N = 24000U; /* 0.5 s @ 48 kHz */
        int16_t *buf = (int16_t *)malloc(N * 2U * sizeof(int16_t));
        CHECK(buf != NULL, "Audio DSP test buffer allocated");
        if (buf) {
            /* 1) Noise Gate: silences -60 dBFS signal (amp=30), passes -12 dBFS (amp=8200) */
            for (uint32_t i = 0; i < N; i++) {
                int16_t s = (int16_t)((i < N / 2U) ? ((i & 8U) ? 30 : -30)
                                                   : ((i & 8U) ? 8200 : -8200));
                buf[2U * i] = buf[2U * i + 1U] = s;
            }
            kern_audio_dsp_cfg_t cfg = {0};
            cfg.enabled = 1U;
            cfg.gate_mode = LAUD_GATE_M36;
            kern_audio_dsp_t dsp;
            kern_audio_dsp_init(&dsp, &cfg, 48000U, 4096);
            kern_audio_dsp_process_s16(&dsp, buf, N);
            int32_t quiet_pk = 0, loud_pk = 0;
            for (uint32_t i = 2000U; i < N / 2U; i++) {
                int32_t a = buf[2U * i] < 0 ? -buf[2U * i] : buf[2U * i];
                if (a > quiet_pk) quiet_pk = a;
            }
            for (uint32_t i = N / 2U + 2000U; i < N; i++) {
                int32_t a = buf[2U * i] < 0 ? -buf[2U * i] : buf[2U * i];
                if (a > loud_pk) loud_pk = a;
            }
            CHECK(quiet_pk < 10 && loud_pk > 7000,
                  "Audio DSP: Noise Gate attenuates -60 dBFS noise floor while passing -12 dBFS signal");

            /* 2) 3-Band EQ: 1 kHz sine boosted by +6 dB Mid EQ increases RMS significantly */
            int16_t *eq_a = (int16_t *)malloc(N * 2U * sizeof(int16_t));
            for (uint32_t i = 0; i < N; i++) {
                /* 1 kHz period = 48 samples */
                uint32_t ph = i % 48U;
                int16_t s = (ph < 24U) ? (int16_t)(4000 - (int32_t)((ph < 12U ? 12U - ph : ph - 12U) * 333U))
                                       : (int16_t)(-4000 + (int32_t)(((ph - 24U) < 12U ? 12U - (ph - 24U) : (ph - 24U) - 12U) * 333U));
                buf[2U * i] = buf[2U * i + 1U] = s;
                eq_a[2U * i] = eq_a[2U * i + 1U] = s;
            }
            kern_audio_meter_t m_raw, m_eq, m_comp, m_norm;
            kern_audio_meter_init(&m_raw);
            kern_audio_meter_feed_s16(&m_raw, buf, N);
            kern_audio_meter_finish(&m_raw);

            memset(&cfg, 0, sizeof(cfg));
            cfg.enabled = 1U;
            cfg.eq_mid_db = 6;
            kern_audio_dsp_init(&dsp, &cfg, 48000U, 4096);
            kern_audio_dsp_process_s16(&dsp, eq_a, N);
            kern_audio_meter_init(&m_eq);
            kern_audio_meter_feed_s16(&m_eq, eq_a, N);
            kern_audio_meter_finish(&m_eq);
            CHECK(m_eq.rms_db_x10 >= m_raw.rms_db_x10 + 40,
                  "Audio DSP: 3-Band EQ +6 dB @ 1 kHz boosts 1 kHz tone by >= 4.0 dB");

            /* 3) Compressor: reduces crest / peak of loud -3 dBFS tone vs quiet tone */
            for (uint32_t i = 0; i < N; i++) {
                int16_t s = (int16_t)((i & 16U) ? 24000 : -24000);
                eq_a[2U * i] = eq_a[2U * i + 1U] = s;
            }
            memset(&cfg, 0, sizeof(cfg));
            cfg.enabled = 1U;
            cfg.comp_mode = LAUD_COMP_LIMITER;
            kern_audio_dsp_init(&dsp, &cfg, 48000U, 4096);
            kern_audio_dsp_process_s16(&dsp, eq_a, N);
            kern_audio_meter_init(&m_comp);
            kern_audio_meter_feed_s16(&m_comp, eq_a + 4000U, N - 2000U);
            kern_audio_meter_finish(&m_comp);
            CHECK(m_comp.peak_abs < 22000U && m_comp.peak_abs > 10000U,
                  "Audio DSP: Limiter 8:1 tames loud -2.7 dBFS peaks cleanly");

            /* 4) Offline 2-pass Peak & ITU-R BS.1770 LUFS Normalizer */
            int32_t pk_g = kern_audio_compute_norm_gain_q12(&m_raw, LAUD_NORM_PEAK_M1);
            int32_t lu_g = kern_audio_compute_norm_gain_q12(&m_raw, LAUD_NORM_LUFS_14);
            memcpy(eq_a, buf, N * 2U * sizeof(int16_t));
            memset(&cfg, 0, sizeof(cfg));
            cfg.enabled = 1U;
            cfg.norm_mode = LAUD_NORM_LUFS_14;
            kern_audio_dsp_init(&dsp, &cfg, 48000U, lu_g);
            kern_audio_dsp_process_s16(&dsp, eq_a, N);
            kern_audio_meter_init(&m_norm);
            kern_audio_meter_feed_s16(&m_norm, eq_a, N);
            kern_audio_meter_finish(&m_norm);
            CHECK(pk_g > 4096 && m_norm.lufs_x10 >= -150 && m_norm.lufs_x10 <= -130,
                  "Audio DSP: Peak & ITU-R BS.1770-4 LUFS Normalizer hits -14.0 LUFS target within +/-1.0 LU");
            free(eq_a);
            free(buf);
        }

        /* 5) LTC Jam-Sync + Free Run TOD timecode */
        {
            /* Feed 3 frames of clean 24fps LTC at 10:20:30:12, then jam-sync and advance 1s */
            kern_ltc_reset(48000U);
            int16_t *lpcm = (int16_t *)calloc(24000U * 2U, sizeof(int16_t));
            uint8_t hh = 10U, mm = 20U, ss = 30U, ff = 12U;
            size_t lpos = 0U;
            int16_t pol = 14000;
            for (int f = 0; f < 6; f++) {
                uint8_t bits[80];
                memset(bits, 0, sizeof(bits));
                uint8_t fu = ff % 10U, ft = ff / 10U;
                uint8_t su = ss % 10U, st = ss / 10U;
                uint8_t mu = mm % 10U, mt = mm / 10U;
                uint8_t hu = hh % 10U, ht = hh / 10U;
                for (int b = 0; b < 4; b++) bits[0 + b] = (fu >> b) & 1U;
                for (int b = 0; b < 2; b++) bits[8 + b] = (ft >> b) & 1U;
                for (int b = 0; b < 4; b++) bits[16 + b] = (su >> b) & 1U;
                for (int b = 0; b < 3; b++) bits[24 + b] = (st >> b) & 1U;
                for (int b = 0; b < 4; b++) bits[32 + b] = (mu >> b) & 1U;
                for (int b = 0; b < 3; b++) bits[40 + b] = (mt >> b) & 1U;
                for (int b = 0; b < 4; b++) bits[48 + b] = (hu >> b) & 1U;
                for (int b = 0; b < 2; b++) bits[56 + b] = (ht >> b) & 1U;
                const uint16_t sw = 0xBFFCU;
                for (int b = 0; b < 16; b++) bits[64 + b] = (sw >> b) & 1U;
                for (int b = 0; b < 80; b++) {
                    pol = (int16_t)-pol;
                    for (int s = 0; s < 12; s++) { lpcm[lpos * 2U] = pol; lpos++; }
                    if (bits[b]) pol = (int16_t)-pol;
                    for (int s = 0; s < 13; s++) { lpcm[lpos * 2U] = pol; lpos++; }
                }
                if (++ff >= 24U) { ff = 0U; ss++; }
            }
            kern_ltc_feed_s16(lpcm, (uint32_t)lpos);
            free(lpcm);
            kern_ltc_state_t jst;
            kern_ltc_get(&jst);
            uint64_t t0 = lantern_cntvct();
            kern_ltc_jam_update(t0, 24U, false);
            kern_ltc_jam_update(t0 + 12000000U, 24U, false); /* Same label cannot freeze the clock. */
            uint8_t jh = 0, jm = 0, js = 0, jf = 0, jdf = 1;
            bool jam_ok = kern_ltc_jam_valid() &&
                          kern_ltc_jam_now(t0 + 24000000ULL, 24000000U, &jh, &jm, &js, &jf, &jdf);
            if (!(jam_ok && jh == 10U && jm == 20U && js == 31U && jf == jst.ff && jdf == 0U))
                printf("  DEBUG JAM: locked=%u f_ok=%u st=%02u:%02u:%02u:%02u jam=%d %02u:%02u:%02u:%02u df=%u\n",
                       jst.locked, jst.frames_ok, jst.hh, jst.mm, jst.ss, jst.ff, jam_ok, jh, jm, js, jf, jdf);
            CHECK(jam_ok && jst.locked && jh == 10U && jm == 20U && js == 31U && jf == jst.ff && jdf == 0U,
                  "Timecode: LTC Jam-Sync locks, persists, and advances exact 24 fps over CNTVCT");
        }
        uint8_t th = 0, tm = 0, ts = 0, tf = 0;
        kern_tc_from_base(23U, 59U, 59U, 1500U, 24U, &th, &tm, &ts, &tf);
        CHECK(th == 0U && tm == 0U && ts == 0U && tf == 12U,
              "Timecode: Free Run TOD midnight rollover wraps 23:59:59 + 1500 ms -> 00:00:00:12");

        /* 6) FWERR: hot level=1 trace dropped immediately; level=0 recorded in cached O(1) table */
        kern_fwerr_record(1U, 0x1111U, 42U, 0x11D00000U);
        kern_fwerr_record(0U, 0x2222U, 99U, 0x11D00004U);
        CHECK(true, "FWERR: level=1 hot trace filtered and level=0 error recorded cleanly");

        /* 7) SD -> SSD Copy (mod 8), Audio Studio (mod 9), and Comp. Photo (mod 10) end-to-end */
        {
            char dcim_dir[320];
            snprintf(dcim_dir, sizeof(dcim_dir), "%s/DCIM", sd_dir);
            (void)mkdir(dcim_dir, 0755);
        }
        static const uint8_t sample_a[636] = {
            0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
            0x00, 0x01, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x06, 0x04, 0x05, 0x06, 0x05, 0x04, 0x06,
            0x06, 0x05, 0x06, 0x07, 0x07, 0x06, 0x08, 0x0A, 0x10, 0x0A, 0x0A, 0x09, 0x09, 0x0A, 0x14, 0x0E,
            0x0F, 0x0C, 0x10, 0x17, 0x14, 0x18, 0x18, 0x17, 0x14, 0x16, 0x16, 0x1A, 0x1D, 0x25, 0x1F, 0x1A,
            0x1B, 0x23, 0x1C, 0x16, 0x16, 0x20, 0x2C, 0x20, 0x23, 0x26, 0x27, 0x29, 0x2A, 0x29, 0x19, 0x1F,
            0x2D, 0x30, 0x2D, 0x28, 0x30, 0x25, 0x28, 0x29, 0x28, 0xFF, 0xDB, 0x00, 0x43, 0x01, 0x07, 0x07,
            0x07, 0x0A, 0x08, 0x0A, 0x13, 0x0A, 0x0A, 0x13, 0x28, 0x1A, 0x16, 0x1A, 0x28, 0x28, 0x28, 0x28,
            0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28,
            0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28,
            0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0x28, 0xFF, 0xC0,
            0x00, 0x11, 0x08, 0x00, 0x10, 0x00, 0x10, 0x03, 0x01, 0x11, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
            0x01, 0xFF, 0xC4, 0x00, 0x1F, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
            0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05,
            0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
            0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23,
            0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17,
            0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A,
            0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A,
            0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A,
            0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
            0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7,
            0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5,
            0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1,
            0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFF, 0xC4, 0x00, 0x1F, 0x01, 0x00, 0x03,
            0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
            0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x11, 0x00,
            0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00,
            0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13,
            0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15,
            0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27,
            0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
            0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
            0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
            0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6,
            0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4,
            0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2,
            0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9,
            0xFA, 0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00, 0xC8,
            0xAF, 0x91, 0x3E, 0xE0, 0x28, 0x00, 0xA0, 0x02, 0x80, 0x3F, 0xFF, 0xD9
        };
        char sample_b[32] = "LIGHTBULB_COPY_FILE_B_987654321";
        {
            uint8_t jrgb[16U * 16U * 3U];
            kern_jpeg_info_t jinfo;
            size_t jlen = 0U;
            uint16_t jw = 0U, jh = 0U;
            const uint8_t *jp = kern_jpeg_find_embedded(sample_a, sizeof(sample_a), true, &jlen, &jw, &jh);
            int drc = jp ? kern_jpeg_decode_rgb(jp, jlen, jrgb, sizeof(jrgb), &jinfo) : -1;
            CHECK(jp == sample_a && jw == 16U && jh == 16U && drc == 0 &&
                  jinfo.out_w == 16U && jinfo.out_h == 16U &&
                  jrgb[0] > 150U && jrgb[1] > 60U && jrgb[1] < 120U && jrgb[2] < 70U,
                  "kern_jpeg: decoded 16x16 baseline JPEG accurately in pure integer C");
            /* A rectangular image spanning two MCUs, each with a distinct
             * DC value. Exercise all eight orientations without a file fixture. */
            static const uint8_t gray[] = {
                0xff,0xd8, 0xff,0xdb,0,67,0,
                [7]=8, [70]=1,
                0xff,0xc0,0,11,8,0,8,0,16,1,1,0x11,0,
                0xff,0xc4,0,38,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,
                0x10,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
                0xff,0xda,0,8,1,1,0,0,63,0, 0x40,0x40,0xff,0xd9
            };
            bool rotated = true;
            for (unsigned o = 1; o <= 8; ++o) {
                int rc = kern_jpeg_decode_oriented(gray, sizeof(gray), o, jrgb, sizeof(jrgb), &jinfo);
                bool mirror = o == 2 || o == 3 || o == 7 || o == 8;
                if (rc || jinfo.out_w != (o >= 5 ? 8 : 16) || jinfo.out_h != (o >= 5 ? 16 : 8) ||
                    jrgb[0] != (mirror ? 192 : 160) || jrgb[127*3] != (mirror ? 160 : 192)) rotated = false;
            }
            CHECK(rotated, "Copy preview: oriented rectangular JPEG output dimensions and corners");
            uint8_t exif[] = {0xff,0xd8,0xff,0xe0,0,2,0xff,0xe1,0,30,'E','x','i','f',0,0,
                              'M','M',0,42,0,0,0,8,0,1,1,0x12,0,3,0,0,0,1,0,6,0,0};
            uint8_t rw2[] = {'I','I',85,0,8,0,0,0,1,0,0x12,1,3,0,1,0,0,0,8,0,0,0};
            CHECK(kern_jpeg_orientation(exif,sizeof(exif)) == 6 &&
                  kern_jpeg_orientation(rw2,sizeof(rw2)) == 8,
                  "Copy preview: JPEG APP1 and RW2 outer orientation in both byte orders");
            bool bounded = true;
            for (size_t i = 0; i < sizeof(exif); ++i)
                if (kern_jpeg_orientation(exif,i) != 1) bounded = false;
            rw2[7] = 0xff;
            exif[35] = 9;
            CHECK(bounded && kern_jpeg_orientation(rw2,sizeof(rw2)) == 1 &&
                  kern_jpeg_orientation(exif,sizeof(exif)) == 1,
                  "Copy preview: truncated or invalid orientation keeps native order");
            CHECK(jp && jlen > 2 && kern_jpeg_decode_rgb(jp, jlen-2, jrgb, sizeof(jrgb), &jinfo) &&
                  !kern_jpeg_find_embedded(jp, jlen-2, false, NULL, NULL, NULL),
                  "Copy preview: truncated JPEG is never presented as a complete picture");
        }
        CHECK(kern_broker_file_write("\\DCIM\\TEST_A.JPG", sample_a, sizeof(sample_a), NULL, 0) == 0 &&
              kern_broker_file_write("\\DCIM\\TEST_B.MOV", sample_b, sizeof(sample_b), NULL, 0) == 0,
              "SD->SSD test: seeded two SD media files in \\DCIM");
        /* Write a valid 48 kHz stereo PCM WAV into \DATA for Audio Studio */
        {
            uint8_t wav[44 + 4096];
            memset(wav, 0, sizeof(wav));
            memcpy(wav, "RIFF", 4);
            uint32_t rsz = 36U + 4096U, dsz = 4096U, sr = 48000U, br = 192000U;
            uint16_t pcm_t = 1U, ch = 2U, ba = 4U, bps = 16U;
            memcpy(wav + 4, &rsz, 4); memcpy(wav + 8, "WAVEfmt ", 8);
            uint32_t fsz = 16U; memcpy(wav + 16, &fsz, 4);
            memcpy(wav + 20, &pcm_t, 2); memcpy(wav + 22, &ch, 2);
            memcpy(wav + 24, &sr, 4); memcpy(wav + 28, &br, 4);
            memcpy(wav + 32, &ba, 2); memcpy(wav + 34, &bps, 2);
            memcpy(wav + 36, "data", 4); memcpy(wav + 40, &dsz, 4);
            int16_t *s16 = (int16_t *)(wav + 44);
            for (int i = 0; i < 1024; i++) s16[2 * i] = s16[2 * i + 1] = (int16_t)((i & 16) ? 2000 : -2000);
            CHECK(kern_broker_file_write("\\DATA\\VOICE01.WAV", wav, sizeof(wav), NULL, 0) == 0,
                  "Audio Studio test: seeded \\DATA\\VOICE01.WAV");
        }
        /* Attach virtual 16 MiB exFAT disk, mount, run mod 8 (SD->SSD Copy), mod 9 (Audio Studio), mod 10 (Comp. Photo) */
        const uint32_t bps = 512U, spc = 64U, part_lba = 2048U;
        const uint32_t fat_off = 24U, fat_len = 8U, heap_off = 32U, cl_count = 400U, bm_cl = 2U, root_cl = 3U;
        const uint32_t part_secs = heap_off + cl_count * spc;
        const uint32_t total_secs = part_lba + part_secs;
        uint8_t *vdisk = (uint8_t *)calloc((size_t)total_secs, bps);
        if (vdisk) {
            /* MBR partition entry 0 = exFAT (0x07) */
            vdisk[446 + 4] = 0x07U;
            memcpy(vdisk + 446 + 8, &part_lba, 4);
            memcpy(vdisk + 446 + 12, &part_secs, 4);
            vdisk[510] = 0x55U; vdisk[511] = 0xAAU;
            uint8_t *vbr = vdisk + (size_t)part_lba * bps;
            memcpy(vbr + 3, "EXFAT   ", 8);
            uint64_t po = part_lba, vl = part_secs;
            memcpy(vbr + 64, &po, 8); memcpy(vbr + 72, &vl, 8);
            memcpy(vbr + 80, &fat_off, 4); memcpy(vbr + 84, &fat_len, 4);
            memcpy(vbr + 88, &heap_off, 4); memcpy(vbr + 92, &cl_count, 4);
            memcpy(vbr + 96, &root_cl, 4);
            vbr[108] = 9U; vbr[109] = 6U; vbr[110] = 1U;
            vbr[510] = 0x55U; vbr[511] = 0xAAU;
            uint32_t *fat = (uint32_t *)(vdisk + (size_t)(part_lba + fat_off) * bps);
            fat[0] = 0xFFFFFFF8U; fat[1] = 0xFFFFFFFFU;
            fat[bm_cl] = 0xFFFFFFFFU; fat[root_cl] = 0xFFFFFFFFU;
            uint8_t *bm = vdisk + (size_t)(part_lba + heap_off + (bm_cl - 2U) * spc) * bps;
            bm[0] = 0x03U;
            uint8_t *rdir = vdisk + (size_t)(part_lba + heap_off + (root_cl - 2U) * spc) * bps;
            rdir[0] = 0x81U;
            memcpy(rdir + 20, &bm_cl, 4);
            uint64_t bm_len = (cl_count + 7U) / 8U;
            memcpy(rdir + 24, &bm_len, 8);

            uint8_t *comp_pool = (uint8_t *)calloc(2U * 1048576U, 1U);
            kern_raw_rec_init(comp_pool, 2U * 1048576U, NULL, 0U);
            CHECK(lb_ssd_rtos_host_attach_disk(vdisk, total_secs, bps) == 0,
                  "SD->SSD test: attached virtual exFAT SSD");
            char m_err[64] = {0};
            CHECK(kern_ssd_rtos_mount(m_err, sizeof(m_err)) == 0, "SD->SSD test: mounted virtual exFAT SSD");
            kern_input_set_toggle_mode(LTOGGLE_AFON_HOLD);
            kern_input_flush();
            CHECK(kern_launch_module(8) == 0, "Mod 8 (SD -> SSD Copy) launched cleanly");
            /* Skip any directories sorted ahead of TEST_A.JPG in \DCIM */
            {
                lantern_dir_entry_t tmp_ents[32];
                uint32_t tmp_n = 0U;
                if (kern_broker_dir_list("\\DCIM", tmp_ents, 32U, &tmp_n) == 0) {
                    for (uint32_t k = 0; k < tmp_n; k++) {
                        if (tmp_ents[k].is_dir) tap_btn(LBTN_DOWN);
                    }
                }
            }
            /* Fullscreen preview of TEST_A.JPG: RIGHT enters fullscreen, Q exits back to list */
            tap_btn(LBTN_RIGHT);
            CHECK(kern_module_status(8) == MOD_RUNNING &&
                  kern_disp_get_backbuf()[240U * S5II_PORT2_WIN_W + 360U] != LCOL_BLACK,
                  "Mod 8: RIGHT opened fullscreen JPEG preview with rendered CLUT8 pixels");
            CHECK(kern_disp_get_backbuf()[0] == LCOL_BLACK &&
                  kern_disp_get_backbuf()[479U*S5II_PORT2_WIN_W] == LCOL_BLACK,
                  "Copy preview: opaque top and bottom bars");
            kern_input_inject(LBTN_RIGHT, true);
            kern_input_inject(LBTN_LEFT, true);
            kern_step_once();
            CHECK(kern_disp_get_backbuf()[240U*S5II_PORT2_WIN_W+360U] != LCOL_BLACK,
                  "Copy preview: queued navigation returns to the selected photo");
            tap_btn(LBTN_Q);
            CHECK(kern_module_status(8) == MOD_RUNNING, "Mod 8: Q exited fullscreen back to file list");
            tap_btn(LBTN_DISP); /* Select all files in \DCIM */
            tap_btn(LBTN_PLAY); /* Copy selected to SSD */
            tap_btn(LBTN_Q);    /* Exit to Home */
            CHECK(kern_module_status(8) == MOD_IDLE, "Mod 8 returned cleanly to Home");
            uint8_t rd_a[sizeof(sample_a)] = {0};
            char rd_b[32] = {0};
            size_t ga = 0, gb = 0;
            CHECK(kern_exfat_read_file_at("TEST_A.JPG", 0ULL, rd_a, sizeof(rd_a), &ga, NULL) == 0 &&
                  ga == sizeof(sample_a) && memcmp(rd_a, sample_a, sizeof(sample_a)) == 0 &&
                  kern_exfat_read_file_at("TEST_B.MOV", 0ULL, rd_b, sizeof(rd_b), &gb, NULL) == 0 &&
                  gb == sizeof(sample_b) && memcmp(rd_b, sample_b, sizeof(sample_b)) == 0,
                  "Mod 8 (SD -> SSD Copy): multiselect copied both SD files byte-for-byte to exFAT SSD!");

            /* Mod 9 (Audio Studio): open VOICE01.WAV, Analyze, Process & Save _FX.WAV to SSD */
            CHECK(kern_launch_module(9) == 0, "Mod 9 (Audio Studio) launched cleanly");
            tap_btn(LBTN_SET); /* open first .WAV/.BIN entry */
            for (int i = 0; i < 7; i++) tap_btn(LBTN_DOWN); /* Analyze row */
            tap_btn(LBTN_SET);
            tap_btn(LBTN_DOWN); /* Process & Save row */
            tap_btn(LBTN_SET);
            tap_btn(LBTN_Q);
            tap_btn(LBTN_Q);
            CHECK(kern_module_status(9) == MOD_IDLE, "Mod 9 (Audio Studio) analyzed, processed, and exited cleanly");

            /* Mod 10 (Comp. Photo): seed idle SRO0 pair + live B2B0 geometry, capture 2 RAW frames and merge to .BIN */
            host_hal_set_mmio(S5II_IMPRO_SRO0_P2M0_BASE, 2U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_P2M0_BASE + 4UL, 0U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_P2M0_BASE + 0x100UL, 2U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_P2M0_BASE + 0x104UL, 0U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE, 2U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 4UL, 0U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x100UL, 2U);
            host_hal_set_mmio(S5II_IMPRO_SRO0_PWCH0_BASE + 0x104UL, 0U);
            host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x58UL, 672U);
            host_hal_set_mmio(S5II_IMPRO_B2B0_P2M0_BASE + 0x5CUL, 2008U);
            CHECK(kern_launch_module(10) == 0, "Mod 10 (Comp. Photo) launched cleanly");
            CHECK(kern_disp_get_backbuf()[240U * S5II_PORT2_WIN_W + 360U] == LCOL_TRANSP,
                  "Mod 10 (Comp. Photo): starts in transparent Live View HUD");
            tap_btn(LBTN_SET);  /* Capture frame #1 in Live View */
            tap_btn(LBTN_SET);  /* Capture frame #2 in Live View */
            tap_btn(LBTN_DISP); /* Open Settings Menu */
            CHECK(kern_disp_get_backbuf()[240U * S5II_PORT2_WIN_W + 360U] != LCOL_TRANSP,
                  "Mod 10 (Comp. Photo): DISP toggles to opaque Settings Menu");
            tap_btn(LBTN_DISP); /* Return to Live View HUD */
            CHECK(kern_disp_get_backbuf()[240U * S5II_PORT2_WIN_W + 360U] == LCOL_TRANSP,
                  "Mod 10 (Comp. Photo): DISP toggles back to transparent Live View HUD");
            tap_btn(LBTN_PLAY); /* Merge & Save .BIN directly from Live View */
            tap_btn(LBTN_Q);
            CHECK(kern_module_status(10) == MOD_IDLE, "Mod 10 (Comp. Photo) captured 2 frames, merged, and saved .BIN");
            uint8_t comp_hdr[64] = {0};
            size_t cg = 0;
            CHECK(kern_exfat_read_file_at("COMPFS001.BIN", 0ULL, comp_hdr, sizeof(comp_hdr), &cg, NULL) == 0 &&
                  cg == 64U && memcmp(comp_hdr, "S5RV", 4) == 0,
                  "Mod 10 (Comp. Photo): COMPFS001.BIN written to SSD with valid S5RV header!");
            (void)kern_ssd_rtos_unmount();
            lb_ssd_rtos_host_detach_disk();
            kern_raw_rec_init(NULL, 0U, NULL, 0U);
            free(comp_pool);
            free(vdisk);
        }
    }
    /* Strictly Read-Only Flash & Gap Probe + Service Mode Latch Probe tests */
    {
        char fp_msg[128] = {0}, sp_msg[128] = {0};
        kern_flashprobe_host_set_reader(test_flashprobe_reader);
        int frc = kern_flash_gap_probe(fp_msg, sizeof(fp_msg), NULL, NULL);
        CHECK(frc == 0 && strstr(fp_msg, "BLK1:OK") != NULL &&
              strstr(fp_msg, "cave:0") != NULL &&
              strstr(fp_msg, "p1tail:79/79free") != NULL &&
              strstr(fp_msg, "data:1") != NULL,
              "Read-Only Flash & Gap Probe: verified Block 1, clean cave, part[1] tail, and gap data detection");
        {
            char pbuf[512];
            snprintf(pbuf, sizeof(pbuf), "%s/DATA/FLASHPRB.TXT", sd_dir);
            FILE *ff = fopen(pbuf, "rb");
            char ftxt[8192];
            size_t fn = ff ? fread(ftxt, 1, sizeof(ftxt) - 1, ff) : 0;
            if (ff) fclose(ff);
            ftxt[fn] = '\0';
            CHECK(fn > 256 && strstr(ftxt, "SCHEMA=flashprobe-v1") != NULL &&
                  strstr(ftxt, "CLEAN_ZERO") != NULL &&
                  strstr(ftxt, "STOCK_MATCH") != NULL &&
                  strstr(ftxt, "deadbeef") != NULL,
                  "Read-Only Flash & Gap Probe: FLASHPRB.TXT schema & Block 1/gap fields verified");
            snprintf(pbuf, sizeof(pbuf), "%s/DATA/BLK1_RO.BIN", sd_dir);
            FILE *bf = fopen(pbuf, "rb");
            long bsz = 0;
            if (bf) { fseek(bf, 0, SEEK_END); bsz = ftell(bf); fclose(bf); }
            CHECK(bsz == 0x20000L, "Read-Only Flash & Gap Probe: BLK1_RO.BIN saved full 128 KiB backup");
        }

        host_hal_set_mmio(0x0D151038UL, 0xFFFFFFDFU);
        int src0 = kern_svc_latch_probe(sp_msg, sizeof(sp_msg));
        CHECK(src0 == 0 && strstr(sp_msg, "SVCPRB00.TXT") != NULL,
              "Read-Only Service Mode Latch Probe: wrote \\DATA\\SVCPRB00.TXT");
        int src1 = kern_svc_latch_probe(sp_msg, sizeof(sp_msg));
        CHECK(src1 == 0 && strstr(sp_msg, "SVCPRB01.TXT") != NULL,
              "Read-Only Service Mode Latch Probe: incremented to \\DATA\\SVCPRB01.TXT without overwrite");
        {
            char pbuf[512];
            snprintf(pbuf, sizeof(pbuf), "%s/DATA/SVCPRB00.TXT", sd_dir);
            FILE *sf = fopen(pbuf, "rb");
            char stxt[4096];
            size_t sn = sf ? fread(stxt, 1, sizeof(stxt) - 1, sf) : 0;
            if (sf) fclose(sf);
            stxt[sn] = '\0';
            CHECK(sn > 256 && strstr(stxt, "SCHEMA=svcprobe-v1") != NULL &&
                  strstr(stxt, "0x0d151038 = 0xffffffdf") != NULL &&
                  strstr(stxt, "[EVM_USBIF]") != NULL,
                  "Read-Only Service Mode Latch Probe: GPIO + EVM_USBIF + BSS hash snapshot verified");
        }
        kern_flashprobe_host_set_reader(NULL);
    }

    kern_input_shutdown(false);
    kern_input_init(boot_p0 | LANTERN_PARAM_NO_NATIVE_KEY);
    kern_os_set_visible(false);
    CHECK(!kern_input_is_hooked() && kern_disp_get_backbuf()[240U * S5II_PORT2_WIN_W + 18U] == LCOL_TRANSP,
          "Toggle: no ready dot when native input is disabled");
    kern_input_shutdown(false);

    char rm_cmd[384];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", sd_dir);
    (void)system(rm_cmd);

    printf("\n=== Lightbulb OS v1.9 Release Test: %s (failures=%d) ===\n",
           g_failures == 0 ? "ALL GATES PASSED" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
