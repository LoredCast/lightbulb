#ifndef LANTERN_INTERNAL_H
#define LANTERN_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "lantern_mem.h"
#include "lb_sensor.h"
#include "lantern_svc.h"
#include "lantern_mod.h"
#include "lantern_patch.h"

/* Current build target. The OS entry point checks this pair before using
 * any model-specific services. Additional read-only profiles live in lb_body.h. */
static inline const lb_body_t *kern_body(void)
{
    return lb_body(S5II_MODEL_EXPECTED, S5II_FW_LOW16_EXPECTED);
}

/* ---------- Assembly / low-level hardware helpers (runtime/crt0.S) ---------- */
#ifndef LANTERN_HOST_TEST
typedef uint64_t lantern_jmp_buf[14];
extern int      lantern_setjmp(lantern_jmp_buf env);
extern void     lantern_longjmp(lantern_jmp_buf env, int val);
extern uint64_t lantern_cntvct(void);
extern void     lantern_dc_ivac_range(uintptr_t addr, size_t len);
extern void     lantern_dc_cvac_range(uintptr_t addr, size_t len);
extern void     lantern_dc_civac_range(uintptr_t addr, size_t len);
extern void     lantern_flush_code_smp(uintptr_t addr, size_t len);
extern uint32_t lantern_mmio_read32(uintptr_t addr);
extern void     lantern_mmio_write32(uintptr_t addr, uint32_t val);
#else
#include <setjmp.h>
typedef jmp_buf lantern_jmp_buf;
#define lantern_setjmp(env)      setjmp(env)
#define lantern_longjmp(env, v)  longjmp((env), (v))
uint64_t lantern_cntvct(void);
uint32_t lantern_mmio_read32(uintptr_t addr);
void     lantern_mmio_write32(uintptr_t addr, uint32_t val);
#endif

/* ---------- Dual-allocator & libc hooks (runtime/lantern_libc.c) ---------- */
void     lantern_libc_init(uintptr_t kheap_base, size_t kheap_size,
                           uintptr_t doom_arena_base, size_t doom_arena_size,
                           uintptr_t log_base, size_t log_size);
void    *lantern_kalloc(size_t size);
void     lantern_kfree(void *ptr);
uint32_t lantern_kheap_used(void);
void     lantern_doom_arena_reset(void);
uint32_t lantern_doom_arena_peak(void);
uint32_t lantern_log_length(void);
const char *lantern_log_text(void);   /* the kernel log so far (lantern_log_length bytes) */
uint64_t lantern_log_total(void);     /* bytes logged since boot; RAM keeps only the newest */
/* Copies log text starting at byte `from` (counted since boot). *skipped = bytes
 * that already left RAM. Returns the bytes copied (0 = nothing new). */
size_t   lantern_log_copy_since(uint64_t from, char *dst, size_t cap, uint64_t *skipped);
/* The libc keeps *saved_pos (bytes of the log ring already on the card) in step
 * when it drops the older half of the ring. */
void     lantern_log_attach_mark(volatile uint32_t *saved_pos);
void     kern_log_open_sd(void);          /* start \DATA\LBLOGn.TXT for this session */
void     kern_lastlog_capture(void);      /* before libc init: keep what the last session did not save */
void     kern_lastlog_report(void);       /* after kern_log_open_sd */
void     kern_log_flush_sd(bool force);   /* save current log snapshot (rate-limited unless force) */
void     lantern_set_exit_jmp(lantern_jmp_buf *env);
int      lantern_last_exit_code(void);
void     lantern_log_printf(const char *fmt, ...);

void     lantern_doom_sections_capture_init(void);
void     lantern_doom_sections_reset(void);

extern uint8_t *g_lantern_wad_base;
extern size_t   g_lantern_wad_size;
void     lantern_wad_window_reclaim(void);

/* ---------- Kernel Display Owner (kernel/kern_disp.c) ---------- */
void     kern_disp_init(uint8_t *backbuf);
uint8_t *kern_disp_acquire(uint32_t *out_w, uint32_t *out_h);
void     kern_disp_commit(void);
void     kern_disp_release(void);
void     kern_disp_clear(uint8_t color);
void     kern_disp_clear_port2_transparent(void);
void     kern_disp_stage_frame(bool staging);
void     kern_disp_ready_start(void);
void     kern_disp_ready_stop(void);
void     kern_disp_ready_frame(uint64_t addr, const volatile uint32_t *layout);
void     kern_disp_ready_dot(void);
void     kern_disp_invalidate(void);
void     kern_disp_own_prime(void);
/* Display commit probe and the own-GR0 experiment (kernel/kern_disp_own.c) */
bool     kern_disp_own_map(uint64_t addr, uint64_t *out);
int      kern_disp_watch_commits(void);
bool     kern_disp_own_requested(void);
bool     kern_disp_own_effective(void);
void     kern_disp_own_refresh(void);
uint8_t *kern_disp_own_buffer(void);
int      kern_disp_own_probe(lantern_disp_probe_t *out);
int      kern_disp_own_set(bool on);
void     kern_disp_own_shutdown(void);
void     kern_disp_own_log(void);
/* Stable display on plane 0x15 (kernel/kern_disp_plane.c) */
int      kern_disp_plane_set(bool on);
bool     kern_disp_plane_requested(void);
bool     kern_disp_plane_active(void);
bool     kern_disp_plane_owns(uint32_t disp);
bool     kern_disp_plane_votes_ready(const uint8_t *votes, uint32_t gr_mode, bool out_is1);
uint8_t  kern_disp_plane_slot19(uint32_t disp, uint8_t base);
void     kern_disp_plane_commit(const uint8_t *fb, int s0, int s1);
void     kern_disp_plane_commit_rows(const uint8_t *fb, const uint8_t *dirty_rows);
void     kern_disp_plane_set_nonblock(bool nb);
void     kern_disp_plane_tick(const uint8_t *fb);
void     kern_disp_plane_osal_service(void);
void     kern_disp_plane_status(lantern_disp_plane_status_t *out);
int      kern_disp_plane_variant(int v);
void     kern_disp_plane_log(void);
void     kern_disp_plane_shutdown(void);
/* RGB preview data is borrowed until clear/release, on the shell thread. */
void     kern_disp_plane_preview(const uint8_t *rgb, unsigned width, unsigned height,
                                 int x, int y, int w, int h);
void     kern_disp_plane_scale_rows(uint32_t *dst, size_t pitch_words, const uint8_t *fb, int s0, int s1,
                                    bool clean);
void     kern_disp_repaint_port2_all(void);
void     kern_disp_fill_rect(int x, int y, int w, int h, uint8_t color);
void     kern_disp_draw_rect(int x, int y, int w, int h, uint8_t color);
void     kern_disp_draw_text(int x, int y, const char *s, uint8_t fg, uint8_t bg, int scale);
void     kern_disp_draw_text_ex(int x, int y, const char *s, uint8_t fg, uint8_t bg, int sx, int sy);
int      kern_disp_ui_measure(const char *s, uint8_t font_id);
void     kern_disp_ui_text(int x, int y, const char *s, uint8_t fg, uint8_t font_id);
void     kern_disp_ui_text_right(int rx, int y, const char *s, uint8_t fg, uint8_t font_id);
void     kern_disp_ui_icon(int x, int y, uint8_t icon_id, uint8_t fg);
void     kern_disp_anti_clear_tick(void);
void     kern_disp_anti_clear_rec_hud(void);
void     kern_disp_anti_clear_rec_idle(void);
bool     kern_disp_is_full_mode(void);
void     kern_disp_set_game_owner(bool active);
void     kern_disp_set_force_full(bool full);
bool     kern_disp_is_game_owner(void);
const uint8_t *kern_disp_get_backbuf(void);
uint32_t kern_disp_last_commit_us(void);
uint32_t kern_disp_commit_count(void);
uint32_t kern_disp_full_commit_count(void);

/* ---------- Kernel Input Manager (kernel/kern_input.c) ---------- */
void     kern_input_init(uint64_t param0);
void     kern_input_shutdown(bool is_bg_task);
void     kern_input_poll_hw(void);
void     kern_input_inject(lantern_btn_t btn, bool pressed);
int      kern_input_pop(lantern_input_ev_t *ev_out);
uint32_t kern_input_held_mask(void);
void     kern_input_flush(void);
uint32_t kern_input_last_press_ms(void);
bool     kern_input_home_chord_triggered(void);
void     kern_input_clear_home_chord(void);
bool     kern_input_toggle_triggered(void);
bool     kern_input_take_toggle(void);
bool     kern_input_is_hooked(void);
void     kern_input_set_chord_mode(uint8_t mode);
void     kern_input_set_toggle_mode(uint8_t mode);
void     kern_input_set_suppress(bool suppress);
bool     kern_input_get_suppress(void);
void     kern_input_install_btn_boot_hook(void);
bool     kern_input_btn_boot_hook_armed(void);
/* Raw k19 button banks (0 = keys, 1 = dials/switches, 2 = joystick/AF-ON) and the REC button. */
void     kern_input_raw_banks(uint32_t out[3]);
int      kern_input_set_rec_button(uint8_t bank, uint32_t mask);
uint32_t kern_input_camera_rec_count(void);
uint32_t kern_input_camera_shutter_count(void);
void     kern_input_get_rec_button(uint8_t *bank, uint32_t *mask);
void     kern_input_learn_rec_start(void);
int      kern_input_learn_rec_state(uint8_t *bank, uint32_t *mask); /* 0 off, 1 waiting, 2 found */
void     kern_input_learn_rec_stop(void);
uint32_t kern_input_census(lantern_input_census_t *out, uint32_t cap);
#ifdef LANTERN_HOST_TEST
uint32_t kern_input_host_banks(uint32_t b0, uint32_t b1, uint32_t b2);
#endif

/* ---------- OSAL Broker (kernel/kern_broker.c) ---------- */
void     kern_broker_init(bool bg_mode, bool audio_allowed);
void     kern_broker_osal_poll_once(void);
void     kern_broker_osal_enforce_gr1_fast(void);
void     kern_broker_set_audio_allowed(bool allowed);
void     kern_broker_set_speaker_vol(uint8_t vol);
int      kern_broker_disp_hide_gr1(void);
int      kern_broker_disp_restore_gr1(void);
void     kern_broker_disp_keep_gr1_hidden(void);
uint8_t  kern_broker_gr1_slot19_base(void);
void     kern_broker_log_votes(const char *tag);
/* Removes the 2026-12-18 layer-vote probe if a warm resume kept it in RAM. */
bool     kern_vote_probe_heal(void);
/* Menu text map (test): tag the camera's GUI label strings, or give them back. */
uint32_t kern_textmap_set(bool on);
bool     kern_textmap_on(void);
void     kern_textmap_heal(void);
/* The camera's own error reports, kept across a shutdown (kernel/kern_fwerr.c) */
void     kern_fwerr_boot_capture(void);
void     kern_fwerr_report(void);
void     kern_fwerr_tick(void);
void     kern_fwerr_shutdown(void);
void     kern_fwerr_record(uint32_t level, uint32_t file, uint32_t line, uint32_t lr);
#ifdef LANTERN_HOST_TEST
void     kern_fwerr_host_file(const char *name);
#endif
void     kern_ringwatch_boot_capture(void);
void     kern_ringwatch_boot(void);
void     kern_ringwatch_arm_exit(void);
void     kern_ring_release_cache(void);
void     kern_inst_dataset_span(uintptr_t *base, size_t *len);
void     kern_inst_datasets_reset(void);
void     kern_request_marker_exit(void);
void     kern_memsurvey_boot(void);
void     kern_memsurvey_tick(void);
bool     kern_memsurvey_active(void);
int      kern_memsurvey_toggle(char *detail, size_t cap);
#ifdef LANTERN_HOST_TEST
void     kern_memsurvey_host_set(uint32_t block, uint32_t v);
void     kern_memsurvey_host_crash(void);
void     kern_ringwatch_host_spans(void *wad, size_t wad_len);
#endif
void     kern_ringwatch_arm(void);
void     kern_ringwatch_tick(void);
void     kern_ringwatch_disarm(void);
#ifdef LANTERN_HOST_TEST
void     kern_ringwatch_host_poke(unsigned i, uint32_t v);
void     kern_ringwatch_host_wad(bool cached);
unsigned kern_ringwatch_host_words(void);
uint32_t kern_ringwatch_host_peek(unsigned i);
#endif
/* During a take: samples the learned REC GPIO bit (called from every sleep). */
void     kern_input_gpio_sample(void);
/* True while the camera votes GR0 off on the LCD (slot 1 bit 0): it then ignores the
 * dials until a half-press. */
bool     kern_broker_lcd_dials_asleep(void);
bool     kern_broker_req_pending(void);
void     kern_broker_osal_kick(void);
bool     kern_broker_is_gr1_hidden(void);
int      kern_broker_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got);
int      kern_broker_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes);
int      kern_broker_file_read_prog(const char *path, void *dst, size_t max_bytes, size_t *out_bytes,
                                    lantern_progress_cb_t cb, void *ctx);
int      kern_broker_file_write(const char *path, const void *src, size_t bytes,
                                char *actual_path_out, size_t actual_path_cap);
bool     kern_usb_dfs_busy(void);
#ifdef LANTERN_HOST_TEST
void     kern_broker_host_set_usb_dfs_busy(bool busy);
#endif
int      kern_broker_file_open(const char *path, uint32_t mode,
                               char *actual_path_out, size_t actual_path_cap);
int      kern_broker_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written);
int      kern_broker_file_write_fd_chunk(int fd, const void *src, size_t bytes,
                                         uint32_t dfs_chunk_bytes, size_t *out_written);
int      kern_broker_file_write_fd_async_start(int fd, const void *src, size_t bytes,
                                               uint32_t dfs_chunk_bytes);
bool     kern_broker_file_write_fd_async_busy(void);
int      kern_broker_file_write_fd_async_wait(size_t *out_written);
int      kern_broker_file_seek(int fd, uint64_t offset);
int      kern_broker_file_sync(int fd);
int      kern_broker_file_close(int fd);
int      kern_broker_file_append(const char *path, const void *src, size_t bytes);
int      kern_broker_dir_list(const char *dir_path, lantern_dir_entry_t *out, uint32_t cap, uint32_t *count_out);
int      kern_broker_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok);
void     kern_broker_file_close_all(void);
int      kern_broker_crus_read(uint32_t reg, uint32_t *val_out);
typedef void (*lantern_audrec_cb_t)(const int16_t *pcm_s16, uint32_t frames, uint32_t sample_rate);

int      kern_broker_audio_start(lantern_audio_mix_cb_t cb);
void     kern_broker_audio_stop(void);
bool     kern_broker_audio_is_active(void);
uint32_t kern_broker_audio_cb_hits(void);
int      kern_broker_audrec_start(lantern_audrec_cb_t cb);
void     kern_broker_audrec_stop(void);
bool     kern_broker_audrec_is_active(void);
uint32_t kern_broker_audrec_cb_hits(void);
void     kern_broker_set_inject_export_fail(bool enable);
bool     kern_broker_get_inject_export_fail(void);

/* ---------- Kernel Instruments, Dataset Store & Jobs (kernel/kern_instruments.c) ---------- */
void     kern_inst_init(void *dataset_mem, size_t dataset_bytes,
                        void *export_mem, size_t export_bytes,
                        void *frame_pool, size_t frame_pool_bytes);
const lantern_reg_desc_t *kern_inst_reg_table(size_t *out_count);
void     kern_inst_set_inject_missing(uint32_t reg_idx);
int      kern_inst_capture_regsnap(const char *label, uint32_t *out_job_id, uint32_t *out_snap_id);
int      kern_inst_capture_regdiff(uint32_t base_id, uint32_t follow_id, lantern_regdiff_t *out_diff);
void     kern_inst_timing_sample(lantern_timing_sample_t *out);
int      kern_inst_frame_probe(lantern_frame_probe_t *out);
uint64_t kern_usb_log_cursor(void);
const char *kern_usb_log_summary(uint64_t start, char *out, size_t cap);
int      kern_raw_sensor_info(uint32_t *width, uint32_t *height, uint32_t *binning);
bool     kern_raw_sensor_covers(unsigned w, unsigned h);
size_t   kern_raw_readout(char *buf, size_t cap);
int kern_raw_sen_dual(char *detail, size_t cap);
bool kern_raw_check_packed(const uint8_t *base, unsigned width, unsigned height,
                           unsigned stride, unsigned *flat, unsigned *blank);
int      kern_inst_raw_tap_1x1_1frame(lantern_raw_tap_result_t *out);
int      kern_inst_raw_probe_export(lantern_raw_probe_summary_t *out);
int      kern_inst_sd_bench(uint32_t total_mib, lantern_sd_bench_result_t *out);
int      kern_inst_linux_dump(lantern_linux_dump_result_t *out, lantern_progress_cb_t cb, void *ctx);
typedef struct { const char *name; uint64_t va; uint32_t len; } lantern_memsnap_region_t;
int      kern_inst_memsnap(uint32_t iso_label, lantern_memsnap_result_t *out, lantern_progress_cb_t cb, void *ctx);
uint32_t kern_inst_camera_iso(void);   /* the camera's ISO from RTOS state, 0 = not readable */
/* Shutter (1/s x 10) and aperture (APEX Av x 256) from RTOS state; each 0 when not readable. */
bool     kern_inst_camera_exposure(uint32_t *shutter_x10, uint32_t *av_q8);
#ifdef LANTERN_HOST_TEST
int      kern_inst_host_log2_q8(uint32_t x);
#endif
#ifdef LANTERN_HOST_TEST
/* regions NULL: the camera's table again. hole_page_va: one page that reads as unmapped. */
void     kern_inst_memsnap_set_test(const lantern_memsnap_region_t *regions, size_t count,
                                    const uint8_t *img, uint64_t img_va, size_t img_len, uint64_t hole_page_va);
void     kern_inst_linux_dump_set_test_image(const uint8_t *base, size_t len);
#endif
int      kern_inst_sd_bench_prog(uint32_t total_mib, lantern_sd_bench_result_t *out,
                                 lantern_sd_bench_cb_t cb, void *cb_ctx);
int      kern_inst_raw_tap_1frame(lantern_raw_tap_result_t *out);
#ifdef LANTERN_HOST_TEST
bool kern_raw_host_stage_wrap(void);
int kern_raw_host_auto_step(const uint16_t *src, unsigned w, unsigned h, uint8_t *scratch,
                            size_t cap, size_t payload, size_t budget, bool target24);
unsigned kern_raw_host_dual_offset(const uint8_t *raw);
void kern_raw_host_packed_frame(const uint8_t *p);
void kern_raw_host_bad_word_probe(bool bad);
#endif
void     kern_raw_rec_init(void *frame_pool, size_t frame_pool_bytes,
                           void *export_mem, size_t export_bytes);
int      kern_raw_fmt_probe(lantern_raw_fmt_result_t *out);
void     kern_raw_pool_info(uint8_t **base_out, size_t *cap_out);
int      kern_raw_capture_single_bayer(uint8_t *dst_buf, size_t dst_cap,
                                       uint32_t *w_out, uint32_t *h_out,
                                       uint32_t *stride_out, uint16_t *black_out);
int      kern_raw_record(const lantern_raw_rec_cfg_t *cfg, lantern_raw_rec_result_t *out,
                         lantern_raw_rec_cb_t cb, void *cb_ctx);
int      kern_raw_audio_in_probe(char *detail_out, size_t detail_cap);
void     kern_raw_keepalive_tick(void);
bool     kern_os_is_visible(void);
const uint8_t *kern_inst_frame_pool_ptr(size_t *out_bytes);
size_t   kern_inst_format_regs_csv(char *buf, size_t cap, uint32_t snap_a, uint32_t snap_b);
/* A3/A4: Async job generation & late-completion isolation */
uint32_t kern_inst_submit_async_job(lantern_job_kind_t kind, bool is_capture,
                                    uint32_t owner_view_gen, void *view_cb_buf,
                                    uint32_t *out_gen_id);
bool     kern_inst_complete_async_job(uint32_t job_id, uint32_t gen_id,
                                      uint32_t current_view_gen, int32_t rc,
                                      lantern_result_vocab_t vocab, const char *detail);
/* B1: Canonical experiment engine & byte-identical manifest serializer */
size_t   kern_recipe_format_canonical_manifest(char *buf, size_t cap,
                                               const char *run_id, const char *recipe_name,
                                               const char *mode_tag, const char *control_run_id,
                                               uint32_t snap_a, uint32_t snap_b,
                                               const lantern_regdiff_t *diff,
                                               lantern_export_state_t export_state,
                                               lantern_result_vocab_t result_vocab);
int      kern_recipe_run_text(const char *recipe_text, char *summary_out, size_t summary_cap);
int      kern_recipe_run_sd(const char *path, char *summary_out, size_t summary_cap);
uint32_t kern_recipe_run_count(void);
/* App-region scan instrument (kernel/kern_scan.c) */
int      kern_scan_run(uint64_t start, uint64_t len, const char *out_path,
                       char *detail, size_t detail_cap);
/* P0: Full resumable RTOS code/data dump instrument (kernel/kern_scan.c) */
typedef struct {
    const char *name;
    uint64_t    start;
    uint32_t    len;
} lantern_dump_range_t;

typedef struct {
    uint32_t active;
    uint32_t chunks;
    uint64_t bytes;
    uint64_t total;
    uint32_t errors;
    uint32_t eta_ms;
} lantern_dump_progress_t;

uint32_t kern_rt_export_size(void);
int      kern_rt_export(uint32_t destination, uint32_t index, char *out, size_t cap);
void     kern_dump_get_progress(lantern_dump_progress_t *out);
void     kern_dump_request_stop(void);
void     kern_dump_clear_stop(void);
uint32_t kern_inst_copy_mapped(uint8_t *dst, uint64_t va, size_t len);
int      kern_dump_gui(char *detail, size_t cap, lantern_progress_cb_t cb, void *ctx);
/* Strictly read-only NAND gap/Block-1 & Service Mode latch probes (kernel/kern_flashprobe.c). */
int      kern_flash_gap_probe(char *detail, size_t cap, lantern_progress_cb_t cb, void *ctx);
int      kern_svc_latch_probe(char *detail, size_t cap);
#ifdef LANTERN_HOST_TEST
typedef int (*kern_flashprobe_host_read_fn)(uint32_t part_idx, uint32_t sec, uint32_t cnt, uint8_t *dst);
void     kern_flashprobe_host_set_reader(kern_flashprobe_host_read_fn fn);
#endif
int      kern_dump_run_ranges(const lantern_dump_range_t *ranges, size_t range_count,
                              const char *manifest_path, const char *state_path,
                              uint32_t chunk_size, uint32_t stop_after_chunks,
                              char *detail, size_t detail_cap);
int      kern_dump_run(const char *manifest_path, char *detail, size_t detail_cap);
int      kern_dump_run_limited(const char *manifest_path, uint32_t stop_after_chunks,
                               char *detail, size_t detail_cap);
void     kern_status_refresh(void);
bool     kern_poll_dump_stop_cmd(void);

/* A1/A2/A9: ABI validation, view generation, degraded runtime & idle budget */
int      kern_validate_module_contract(const lantern_module_t *m, uint32_t runtime_caps,
                                       char *err_buf, size_t err_cap);
int      kern_launch_module_adhoc(const lantern_module_t *m, uint32_t runtime_caps);
uint32_t kern_view_generation(void);
bool     kern_runtime_is_degraded(void);
void     kern_runtime_clear_degraded(void);
void     kern_home_record_budget(uint32_t dt_ms, bool is_idle);
uint32_t kern_home_active_ms(void);
uint32_t kern_home_idle_ms(void);
uint32_t kern_inst_dataset_count(void);
const lantern_regsnap_t *kern_inst_dataset_get(uint32_t index);
const lantern_regsnap_t *kern_inst_dataset_find_by_id(uint32_t snap_id);
int      kern_inst_export_diff(uint32_t base_id, uint32_t follow_id, uint32_t *out_job_id,
                               char *out_path, size_t out_path_cap);
uint32_t kern_inst_job_count(void);
bool     kern_inst_job_get(uint32_t index, lantern_job_t *out);
bool     kern_inst_job_find(uint32_t job_id, lantern_job_t *out);
bool     kern_inst_has_active_capture_job(void);
uint32_t kern_inst_active_job_count(void);
void     kern_inst_cancel_pending_jobs(void);
void     kern_inst_set_sim_active_capture(bool active);

/* ---------- Kernel Main / Settings / Lifecycle (kernel/kern_main.c) ---------- */
uint32_t kern_time_ms(void);
void     kern_sleep_ms(uint32_t ms);
void     kern_get_health(lantern_health_t *out);
const lantern_settings_t *kern_get_settings(void);
const lantern_theme_t    *kern_get_theme(void);
int      kern_apply_settings(const lantern_settings_t *next);
void     kern_get_isp_status(lantern_isp_status_t *out);
void     kern_isp_restore_all_stock(void);
void     kern_isp_patches_tick(void);
uint8_t  kern_active_patch_count(void);
int      kern_settings_save_sd(void);
int      kern_settings_load_sd(void);
bool     kern_os_is_visible(void);
void     kern_os_set_visible(bool visible);
const char *kern_toggle_hotkey_label(uint8_t mode);
const char *kern_toggle_hotkey_short_label(uint8_t mode);
const char *kern_tdnr_preset_label(uint8_t preset);
uint32_t kern_module_count(void);
const lantern_module_t *kern_module_get(uint32_t idx);
mod_status_t kern_module_status(uint32_t idx);
const char  *kern_module_summary(uint32_t idx);
const char  *kern_module_last_error(uint32_t idx);
int      kern_launch_module(uint32_t idx);
int      kern_stop_active_module(void);
void     kern_request_shutdown(void);
void     kern_request_rec_exit(void);
bool     kern_shutdown_requested(void);
bool     kern_step_once(void);
uint32_t kern_get_doom_launches(void);
uint32_t kern_get_wb_exports(void);
void     kern_inc_wb_exports(void);

/* ---------- RTOS USB 3.1 DWC3 + xHCI + SCSI BOT + exFAT (Path R) ---------- */
typedef struct {
    uint8_t  speed;          /* xHCI PSIV: 1=FS, 2=LS, 3=HS, 4=SS, 5=SSP */
    uint8_t  port;           /* 1-based root hub port */
    uint8_t  slot_id;
    uint8_t  config_val;
    uint8_t  iface_num;
    uint8_t  bulk_in_ep;     /* endpoint number 1..15 */
    uint8_t  bulk_out_ep;    /* endpoint number 1..15 */
    uint8_t  nports;
    uint16_t vid;
    uint16_t pid;
    uint16_t bulk_in_mps;
    uint16_t bulk_out_mps;
    uint8_t  bulk_in_burst;  /* USB 3 SS Endpoint Companion bMaxBurst (0..15) */
    uint8_t  bulk_out_burst; /* USB 3 SS Endpoint Companion bMaxBurst (0..15) */
    uint16_t bulk_burst_pad;
    uint32_t gctl;
    uint32_t gsts;
    uint32_t caplength;
    uint32_t hcsparams1;
    uint32_t hccparams1;
    uint32_t usbcmd;
    uint32_t usbsts;
    uint32_t portsc[4];
    uint32_t vbus_pdr_pre;
    uint32_t vbus_pdr_post;
    uint32_t vbus_ddr;
    uint32_t vbus_epcr;
    uint8_t  submicon_anchor_ok;
    uint8_t  submicon_host_pre;
    uint8_t  submicon_host_post;
    uint8_t  submicon_pad;
    uint32_t glue_rst32;
    uint32_t glue_ctl32;
    uint64_t glue_rst64;
} lb_usb_dev_info_t;

typedef struct {
    char     vendor[9];
    char     product[17];
    char     rev[5];
    uint32_t block_size;
    uint64_t block_count;
    uint8_t  use_rw16;
    uint8_t  max_lun;
    uint8_t  lun;
} lb_msc_info_t;

typedef struct {
    uint8_t  part_type;            /* 0=VBR/superfloppy, 1=MBR, 2=GPT */
    uint64_t part_lba;
    uint64_t part_sectors;
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_bytes;
    uint32_t cluster_count;
    uint32_t free_clusters;
    uint64_t fat_lba;
    uint32_t fat_sectors;
    uint8_t  num_fats;
    uint64_t heap_lba;
    uint32_t root_cluster;
    uint32_t bitmap_cluster;
    uint64_t bitmap_len;
    uint64_t volume_sectors;
    uint16_t volume_flags;
    const char *check;           /* last mount check, also available on failure */
} lb_exfat_info_t;

int      kern_xhci_start_and_enum(lb_usb_dev_info_t *info, char *err, size_t err_cap);
void     kern_xhci_stop(void);
bool     kern_xhci_is_up(void);
int      kern_xhci_control_xfer(uint8_t bmReqType, uint8_t bReq, uint16_t wVal, uint16_t wIdx,
                                void *buf, uint16_t wLen, bool dir_in);
int      kern_xhci_bulk_xfer(bool dir_in, void *buf, size_t len, size_t *actual_out, uint32_t timeout_ms);
int      kern_xhci_reset_endpoint(bool dir_in);
void    *kern_xhci_bounce_buf(size_t *cap_out);

int      kern_msc_init(const lb_usb_dev_info_t *usb, lb_msc_info_t *out);
int      kern_msc_read(uint64_t lba, uint32_t count, void *buf);
int      kern_msc_write(uint64_t lba, uint32_t count, const void *buf);
int      kern_msc_sync_cache(void);
void     kern_msc_reset_state(void);

void     kern_msc_trace_reset(void);
void     kern_msc_timing_reset(void);
int      kern_msc_timing_report(char *out, size_t cap);
int      kern_msc_trace_report(char *out, size_t cap);
unsigned kern_xhci_bulk_cc(void);
int      kern_exfat_mount(const lb_msc_info_t *msc, lb_exfat_info_t *out);
void     kern_exfat_unmount(void);
bool     kern_exfat_is_mounted(void);
int      kern_exfat_open_movie(const char *name);
int      kern_exfat_open_file(const char *name);
int      kern_exfat_list_root(lantern_dir_entry_t *out, uint32_t cap, uint32_t *count_out);
int      kern_exfat_read_file_at(const char *name, uint64_t off, void *buf, size_t cap, size_t *got, uint64_t *size_out);
void     kern_exfat_read_cache_clear(void);
int      kern_exfat_open_bench(char *name_out, size_t cap);
int      kern_exfat_set_movie_name(const char *name);
uint32_t kern_exfat_cluster_bytes(void);
uint64_t kern_exfat_free_bytes(void);
/* Logs the camera's power/temperature value block once (battery level search). */
void     kern_inst_log_power_block(const char *tag);
uint64_t kern_exfat_movie_size(void);
int      kern_exfat_movie_write_at(uint64_t off, const void *buf, size_t bytes);
int      kern_exfat_movie_prepend_clusters(const void *hdr_data, size_t hdr_bytes, size_t padded_bytes);
int      kern_exfat_movie_read_at(uint64_t off, void *buf, size_t cap, size_t *got);
int      kern_exfat_last_movie_read_at(uint64_t off, void *buf, size_t cap, size_t *got);
int      kern_movie_commit(uint64_t expected_bytes);
void     kern_exfat_abort_movie(void);
int      kern_exfat_open_clip(uint32_t clip_idx);
int      kern_exfat_write(const void *buf, size_t len);
void     kern_exfat_fail_raw(int rc);
int      kern_exfat_ack_frame(uint64_t end);
#ifdef LANTERN_HOST_TEST
void kern_raw_host_reduce(const uint8_t *a, const uint8_t *b, uint16_t *dst, unsigned pairs,
                          int pdaf, const uint16_t *lut, int mode);
unsigned kern_raw_host_right_valid(const uint8_t *right, unsigned height);
#endif
int      kern_exfat_write_planes(const void *buf, size_t len);
int      kern_exfat_frame_begin(void);
int      kern_exfat_frame_end(const void *hdr32);
int      kern_exfat_close_clip(void);
int      kern_exfat_verify_clip(uint64_t bytes, uint32_t crc);

/* ---------- Home Shell UI (shell/home_ui.c) ---------- */
void     home_ui_init(void);
void     home_ui_set_banner(const char *msg, uint8_t color);
void     home_ui_tick(void);
void     home_ui_render(void);
bool     home_ui_is_idle(void);

/* ---------- Host-Test HAL ---------- */
/* Real wall-clock DOS timestamp (exFAT directory entries) & ISO string */
uint32_t kern_rtc_dos_timestamp(uint8_t *out_10ms, char *iso_buf, size_t iso_cap);
/* Read-only thermal sensors (tenths of deg C) & fan state; optional fan boost (FAST/NORMAL). */
bool     kern_thermal_read(uint16_t *body_dc, uint16_t *soc_dc, uint32_t *fan_state);
bool     kern_fan_boost_set(bool fast);

#ifdef LANTERN_HOST_TEST
void     kern_disp_plane_host_buffer(uint32_t *first_frame);
uint16_t kern_patches_host_read_tdnr0(void);
uint32_t kern_patches_host_read_code32(uintptr_t addr);
uint32_t kern_patches_host_read_dram32(uintptr_t addr);
void     kern_patches_host_write_dram32(uintptr_t addr, uint32_t val);
lantern_cmd_page_t    *kern_host_cmd_page(void);
lantern_status_page_t *kern_host_status_page(void);
void     host_hal_init(const char *sd_root_dir);
void     host_hal_set_mmio(uint64_t addr, uint32_t val);
void     host_hal_set_crus(uint32_t reg, uint32_t val, int rc);
void     host_hal_advance_ms(uint32_t ms);
void     host_hal_tick_audio(uint32_t frames);
uint32_t host_hal_audio_peak(void);
uint32_t host_hal_audio_frames(void);
int      host_hal_read_at(const char *path, uint64_t off, void *dst, size_t cap, size_t *got);
int      host_hal_file_read(const char *path, void *dst, size_t max_bytes, size_t *out_bytes);
int      host_hal_file_write(const char *path, const void *src, size_t bytes,
                             char *actual_path_out, size_t actual_path_cap);
int      host_hal_file_open(const char *path, uint32_t mode,
                            char *actual_path_out, size_t actual_path_cap);
int      host_hal_file_write_fd(int fd, const void *src, size_t bytes, size_t *out_written);
int      host_hal_file_seek(int fd, uint64_t offset);
int      host_hal_file_sync(int fd);
int      host_hal_file_close(int fd);
int      host_hal_file_has_size(const char *path, uint64_t min_bytes, bool *exists_ok);
int      host_hal_dir_list(const char *dir_path, lantern_dir_entry_t *out, uint32_t cap, uint32_t *count_out);
void     host_hal_file_close_all(void);
void     host_hal_file_reset_stats(void);
uint32_t host_hal_file_open_count(void);
uint32_t host_hal_file_close_count(void);
uint32_t host_hal_file_sync_count(void);
int      host_hal_crus_read(uint32_t reg, uint32_t *val_out);
#endif

#endif /* LANTERN_INTERNAL_H */
