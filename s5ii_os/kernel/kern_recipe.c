/*
 * Lumix Lightbulb OS v0.3 — On-Camera Whitelisted Recipe Runner & Run Manager
 * (kernel/kern_recipe.c)
 *
 * Strictly whitelisted read-only verbs (ZERO arbitrary code, ZERO HW writes):
 *   wait <ms>        - cooperative sleep (clamped 1..10000 ms)
 *   mark <label>     - log timestamped 24 MHz marker
 *   snap <label>     - capture 60-register regsnap into persistent dataset store
 *   diff             - diff last two snapshots (or diff <a> <b>)
 *   frame            - passive read-only PWCH0 frame_probe + 24 MHz vdtime
 *   status           - record health/anchor/GR1/audio snapshot
 *   scan [full|start len] - read-only app-region scan to \DATA\APPSCAN.TXT
 *   rtdump [chunks]  - read-only RTOS code/data dump to \DATA\RTDMP*.BIN
 *                      (rtdump smoke = stop after 4 chunks)
 *   guidump          - read-only dump of the GUI resource region 0x1_1FCD_0000..0x1_20E0_0000
 *   export           - write manifest.json, regs.csv, status.txt, checksums.txt
 *   shutdown         - request ordered shutdown after recipe completes
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "lantern_internal.h"

static uint32_t g_recipe_runs = 0;
static char     g_sd_recipe_buf[4096];
static char     g_run_manifest_buf[8192];
static char     g_run_csv_buf[16384];

uint32_t kern_recipe_run_count(void) { return g_recipe_runs; }

static uint32_t fnv1a_32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261U;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619U;
    }
    return h;
}

static const char *export_state_str(lantern_export_state_t s)
{
    switch (s) {
        case LANTERN_EXPORT_CAPTURED_NOT_EXPORTED: return "captured-not-exported";
        case LANTERN_EXPORT_DONE:                  return "exported";
        case LANTERN_EXPORT_FAILED:                return "export-failed";
        default:                                   return "not-applicable";
    }
}

static const char *result_vocab_str(lantern_result_vocab_t v)
{
    switch (v) {
        case LANTERN_RES_OK:                     return "OK";
        case LANTERN_RES_UNAVAILABLE:            return "UNAVAILABLE";
        case LANTERN_RES_SENSOR_REJECT:          return "sensor-reject";
        case LANTERN_RES_PIPELINE_ERROR:         return "pipeline-error";
        case LANTERN_RES_UNSUPPORTED_TRANSITION: return "unsupported-transition";
        default:                                 return "indeterminate";
    }
}

static const char *cap_quality_str(uint8_t q)
{
    if (q == LANTERN_CAP_COMPLETE) return "COMPLETE";
    if (q == LANTERN_CAP_PARTIAL)  return "PARTIAL";
    return "INVALID";
}

/* B1: Canonical deterministic manifest serializer shared between Workbench
 * (on-camera) and rigctl/experiment_engine.py (host) — byte-for-byte identical
 * JSON output (exact key order, 2-space indent, trailing newline)! */
size_t kern_recipe_format_canonical_manifest(char *buf, size_t cap,
                                             const char *run_id, const char *recipe_name,
                                             const char *mode_tag, const char *control_run_id,
                                             uint32_t snap_a, uint32_t snap_b,
                                             const lantern_regdiff_t *diff,
                                             lantern_export_state_t export_state,
                                             lantern_result_vocab_t result_vocab)
{
    if (!buf || cap < 256) return 0;
    const lantern_regsnap_t *sa = snap_a ? kern_inst_dataset_find_by_id(snap_a) : NULL;
    const lantern_regsnap_t *sb = snap_b ? kern_inst_dataset_find_by_id(snap_b) : NULL;
    uint64_t miss_lo = (sa ? sa->missing_bitmap[0] : 0ULL) | (sb ? sb->missing_bitmap[0] : 0ULL);
    uint64_t miss_hi = (sa ? sa->missing_bitmap[1] : 0ULL) | (sb ? sb->missing_bitmap[1] : 0ULL);
    const char *cap_st = diff ? cap_quality_str(diff->quality) : "INVALID";
    uint32_t chg = diff ? (uint32_t)diff->changed_count : 0U;
    uint32_t mis = diff ? (uint32_t)diff->missing_count : 0U;
    uint32_t regs = diff ? (uint32_t)diff->reg_count : 0U;

    return (size_t)snprintf(buf, cap,
        "{\n"
        "  \"body\": \"DC-S5M2 (MC8223)\",\n"
        "  \"capture_status\": \"%s\",\n"
        "  \"changed_count\": %u,\n"
        "  \"cntvct_hz\": %u,\n"
        "  \"control_run_id\": \"%s\",\n"
        "  \"export_state\": \"%s\",\n"
        "  \"fw_id\": \"%s\",\n"
        "  \"missing_bitmap\": \"0x%016lx%016lx\",\n"
        "  \"missing_count\": %u,\n"
        "  \"mode_tag\": \"%s\",\n"
        "  \"os\": \"%s\",\n"
        "  \"overrun_flags\": 0,\n"
        "  \"recipe\": \"%s\",\n"
        "  \"reg_count\": %u,\n"
        "  \"result_vocab\": \"%s\",\n"
        "  \"run_id\": \"%s\",\n"
        "  \"schema\": \"lightbulb-manifest-v0.4\",\n"
        "  \"snap_base_id\": %u,\n"
        "  \"snap_follow_id\": %u\n"
        "}\n",
        cap_st, (unsigned)chg, (unsigned)S5II_CNTVCT_HZ,
        control_run_id ? control_run_id : "none",
        export_state_str(export_state),
        LANTERN_FW_ID_STR,
        (unsigned long)miss_hi, (unsigned long)miss_lo,
        (unsigned)mis,
        mode_tag ? mode_tag : "service",
        LANTERN_VERSION_STR,
        recipe_name ? recipe_name : "pwch-baseline",
        (unsigned)regs,
        result_vocab_str(result_vocab),
        run_id ? run_id : "RUN000",
        (unsigned)snap_a, (unsigned)snap_b);
}

static int write_run_artifact(uint32_t run_idx, const char *subdir_name, const char *flat_name,
                              const void *data, size_t len, char *out_path, size_t out_cap)
{
    char p1[64], p2[64];
    snprintf(p1, sizeof(p1), "\\DATA\\RUN%02u\\%s", (unsigned)(run_idx % 100U), subdir_name);
    int rc = kern_broker_file_write(p1, data, len, out_path, out_cap);
    if (rc != 0) {
        snprintf(p2, sizeof(p2), "\\DATA\\R%02u_%s", (unsigned)(run_idx % 100U), flat_name);
        rc = kern_broker_file_write(p2, data, len, out_path, out_cap);
    }
    return rc;
}

int kern_recipe_run_text(const char *recipe_text, char *summary_out, size_t summary_cap)
{
    if (!recipe_text) return -1;

    uint32_t run_id  = g_recipe_runs++;
    uint64_t t_start = lantern_cntvct();
    uint32_t snaps[16];
    uint32_t snap_n  = 0;
    uint32_t steps_ok = 0;
    uint32_t steps_err = 0;
    bool     has_diff = false;
    lantern_regdiff_t last_diff;
    bool     has_frame = false;
    lantern_frame_probe_t last_frame;
    memset(&last_diff, 0, sizeof(last_diff));
    memset(&last_frame, 0, sizeof(last_frame));

    size_t mpos = (size_t)snprintf(g_run_manifest_buf, sizeof(g_run_manifest_buf),
        "{\n"
        "  \"run_id\": %u,\n"
        "  \"os\": \"%s\",\n"
        "  \"fw_id\": \"%s\",\n"
        "  \"cntvct_hz\": %u,\n"
        "  \"start_ticks\": %lu,\n"
        "  \"steps\": [\n",
        (unsigned)run_id, LANTERN_VERSION_STR, LANTERN_FW_ID_STR,
        (unsigned)S5II_CNTVCT_HZ, (unsigned long)t_start);

    const char *p = recipe_text;
    while (*p) {
        /* Extract one line */
        char line[128];
        size_t li = 0;
        while (*p && *p != '\n' && *p != '\r') {
            if (li + 1 < sizeof(line)) line[li++] = *p;
            p++;
        }
        line[li] = '\0';
        while (*p == '\n' || *p == '\r') p++;

        /* Trim leading whitespace and skip comments/blank lines */
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '\0' || *s == '#') continue;

        char verb[24], arg1[48], arg2[48];
        verb[0] = arg1[0] = arg2[0] = '\0';
        int ntok = sscanf(s, "%23s %47s %47s", verb, arg1, arg2);
        if (ntok < 1) continue;

        uint64_t step_t = lantern_cntvct();
        int step_rc = 0;
        char detail[96];
        detail[0] = '\0';

        if (strcmp(verb, "wait") == 0) {
            int ms = atoi(arg1);
            if (ms < 1) ms = 1;
            if (ms > 10000) ms = 10000;
            kern_sleep_ms((uint32_t)ms);
            snprintf(detail, sizeof(detail), "waited %dms", ms);
        } else if (strcmp(verb, "mark") == 0) {
            lantern_log_printf("RECIPE[%u] MARK %s @%lu\n",
                               (unsigned)run_id, arg1[0] ? arg1 : "M", (unsigned long)step_t);
            snprintf(detail, sizeof(detail), "mark=%s", arg1[0] ? arg1 : "M");
        } else if (strcmp(verb, "snap") == 0) {
            uint32_t jid = 0, sid = 0;
            step_rc = kern_inst_capture_regsnap(arg1[0] ? arg1 : "RCP", &jid, &sid);
            if (step_rc == 0 && snap_n < 16) snaps[snap_n++] = sid;
            snprintf(detail, sizeof(detail), "snap_id=%u job=%u", (unsigned)sid, (unsigned)jid);
        } else if (strcmp(verb, "diff") == 0) {
            uint32_t sa = 0, sb = 0;
            if (ntok >= 3 && strcmp(arg1, "last") != 0) {
                sa = (uint32_t)atoi(arg1);
                sb = (uint32_t)atoi(arg2);
            } else if (snap_n >= 2) {
                sa = snaps[snap_n - 2];
                sb = snaps[snap_n - 1];
            }
            if (sa && sb) {
                step_rc = kern_inst_capture_regdiff(sa, sb, &last_diff);
                has_diff = (step_rc == 0);
                snprintf(detail, sizeof(detail), "a=%u b=%u chg=%u miss=%u q=%u",
                         (unsigned)sa, (unsigned)sb,
                         (unsigned)last_diff.changed_count, (unsigned)last_diff.missing_count,
                         (unsigned)last_diff.quality);
            } else {
                step_rc = -2;
                snprintf(detail, sizeof(detail), "need >=2 snaps");
            }
        } else if (strcmp(verb, "frame") == 0) {
            step_rc = kern_inst_frame_probe(&last_frame);
            has_frame = true;
            /* Passive UNAVAILABLE (rc=1) is a valid non-fatal observation */
            if (step_rc == 1) step_rc = 0;
            snprintf(detail, sizeof(detail), "%s", last_frame.detail);
        } else if (strcmp(verb, "status") == 0) {
            lantern_health_t h;
            kern_get_health(&h);
            snprintf(detail, sizeof(detail), "up=%ums ds=%u jobs=%u gr1=%u aud=%u anc=%u",
                     (unsigned)h.uptime_ms, (unsigned)h.dataset_count,
                     (unsigned)h.active_jobs, (unsigned)h.gr1_hidden,
                     (unsigned)h.audio_active, (unsigned)h.anchor_ok);
        } else if (strcmp(verb, "rtdump") == 0) {
            uint32_t limit = 0U;
            if (strcmp(arg1, "smoke") == 0) limit = 4U;
            else if (arg1[0]) limit = (uint32_t)strtoul(arg1, NULL, 0);
            step_rc = kern_dump_run_limited("\\DATA\\RTDMP.TXT", limit,
                                            detail, sizeof(detail));
        } else if (strcmp(verb, "guidump") == 0) {
            step_rc = kern_dump_gui(detail, sizeof(detail), NULL, NULL);
            if (step_rc == 1) step_rc = 0; /* Pause or unreadable pages, recorded in detail. */
        } else if (strcmp(verb, "scan") == 0) {
            uint64_t scan_start = 0x11CA39000ULL;
            uint64_t scan_len = 0x00100000ULL;
            if (strcmp(arg1, "full") == 0) {
                scan_len = 0x010E0000ULL;
            } else if (arg1[0]) {
                scan_start = (uint64_t)strtoul(arg1, NULL, 0);
                if (arg2[0]) scan_len = (uint64_t)strtoul(arg2, NULL, 0);
            }
            step_rc = kern_scan_run(scan_start, scan_len, "\\DATA\\APPSCAN.TXT",
                                    detail, sizeof(detail));
        } else if (strcmp(verb, "export") == 0) {
            char p_csv[64], p_st[64], p_ck[64];
            p_csv[0] = p_st[0] = p_ck[0] = '\0';
            size_t csv_len = 0;
            if (has_diff) {
                csv_len = kern_inst_format_regs_csv(g_run_csv_buf, sizeof(g_run_csv_buf),
                                                    last_diff.base_id, last_diff.follow_id);
                if (csv_len > 0) {
                    (void)write_run_artifact(run_id, "regs.csv", "REGS.TXT",
                                             g_run_csv_buf, csv_len, p_csv, sizeof(p_csv));
                }
            }
            char st_buf[256];
            lantern_health_t h;
            kern_get_health(&h);
            size_t st_len = (size_t)snprintf(st_buf, sizeof(st_buf),
                "os=%s\nfw_id=%s\nuptime_ms=%u\ndatasets=%u\nanchor_ok=%u\ngr1_hidden=%u\naudio=%u\n",
                LANTERN_VERSION_STR, h.fw_id, (unsigned)h.uptime_ms,
                (unsigned)h.dataset_count, (unsigned)h.anchor_ok,
                (unsigned)h.gr1_hidden, (unsigned)h.audio_active);
            int wrc = write_run_artifact(run_id, "status.txt", "STAT.TXT",
                                         st_buf, st_len, p_st, sizeof(p_st));
            char ck_buf[256];
            size_t ck_len = (size_t)snprintf(ck_buf, sizeof(ck_buf),
                "regs_csv_fnv32=0x%08x bytes=%u\nstatus_txt_fnv32=0x%08x bytes=%u\nframe_crc32=0x%08x bytes=%u\n",
                (unsigned)fnv1a_32(g_run_csv_buf, csv_len), (unsigned)csv_len,
                (unsigned)fnv1a_32(st_buf, st_len), (unsigned)st_len,
                (unsigned)last_frame.crc32, (unsigned)last_frame.bytes_copied);
            (void)write_run_artifact(run_id, "checksums.txt", "CKSM.TXT",
                                     ck_buf, ck_len, p_ck, sizeof(p_ck));
            step_rc = wrc;
            snprintf(detail, sizeof(detail), "exported csv=%uB st=%s", (unsigned)csv_len, p_st);
        } else if (strcmp(verb, "shutdown") == 0) {
            /* A5/B3: Recipes separate measurement from cleanup; shutdown belongs to
             * the session owner (never tears down mid-measurement). */
            snprintf(detail, sizeof(detail), "deferred-to-session-owner");
        } else {
            /* Strictly reject non-whitelisted commands! */
            step_rc = -22;
            snprintf(detail, sizeof(detail), "rejected unknown verb '%s'", verb);
        }

        if (step_rc == 0) steps_ok++; else steps_err++;

        if (mpos + 200 < sizeof(g_run_manifest_buf)) {
            mpos += (size_t)snprintf(g_run_manifest_buf + mpos, sizeof(g_run_manifest_buf) - mpos,
                "%s    {\"verb\": \"%s\", \"ticks\": %lu, \"rc\": %d, \"detail\": \"%s\"}\n",
                (steps_ok + steps_err > 1) ? "," : "", verb, (unsigned long)step_t, step_rc, detail);
        }
    }

    uint64_t t_end = lantern_cntvct();
    if (mpos + 160 < sizeof(g_run_manifest_buf)) {
        mpos += (size_t)snprintf(g_run_manifest_buf + mpos, sizeof(g_run_manifest_buf) - mpos,
            "  ],\n"
            "  \"end_ticks\": %lu,\n"
            "  \"steps_ok\": %u,\n"
            "  \"steps_err\": %u,\n"
            "  \"frame_status\": %u\n"
            "}\n",
            (unsigned long)t_end, (unsigned)steps_ok, (unsigned)steps_err,
            (unsigned)last_frame.status);
    }

    char p_man[64];
    p_man[0] = '\0';
    (void)write_run_artifact(run_id, "manifest.json", "MANF.TXT",
                             g_run_manifest_buf, mpos, p_man, sizeof(p_man));

    if (summary_out && summary_cap > 0) {
        snprintf(summary_out, summary_cap,
                 "{\"run_id\":%u,\"steps_ok\":%u,\"steps_err\":%u,\"snaps\":%u,\"frame_status\":%u,\"manifest\":\"%s\"}",
                 (unsigned)run_id, (unsigned)steps_ok, (unsigned)steps_err,
                 (unsigned)snap_n, (unsigned)last_frame.status, p_man);
    }
    lantern_log_printf("RECIPE[%u]: done ok=%u err=%u manifest=%s\n",
                       (unsigned)run_id, (unsigned)steps_ok, (unsigned)steps_err, p_man);
    return (steps_err == 0) ? 0 : -1;
}

int kern_recipe_run_sd(const char *path, char *summary_out, size_t summary_cap)
{
    const char *p = (path && path[0]) ? path : "\\DATA\\RECIPE.TXT";
    size_t got = 0;
    int rc = kern_broker_file_read(p, g_sd_recipe_buf, sizeof(g_sd_recipe_buf) - 1, &got);
    if (rc != 0 || got == 0) {
        if (summary_out && summary_cap > 0)
            snprintf(summary_out, summary_cap, "{\"error\":\"recipe not found\",\"path\":\"%s\",\"rc\":%d}", p, rc);
        return rc ? rc : -2;
    }
    g_sd_recipe_buf[got] = '\0';
    return kern_recipe_run_text(g_sd_recipe_buf, summary_out, summary_cap);
}
