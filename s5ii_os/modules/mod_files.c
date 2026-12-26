/*
 * Lumix Lightbulb OS — SD to USB-C SSD File Copier (modules/mod_files.c)
 *
 * Interactive on-camera browser for copying photos (RW2/JPG), movies (MOV/MP4),
 * RAW clips (.BIN/.TXT), and audio (.WAV) directly from the SD card to a
 * mounted USB-C SSD with:
 *   - Instant zero-seek DFS folder listing + immediate loading feedback
 *   - Live debounced full-color thumbnail preview for JPG, RW2, MOV & MP4
 *     (plus S5RV metadata card for .BIN RAW clips)
 *   - Fullscreen preview mode (RIGHT) with Prev/Next navigation and inline
 *     SET multiselect so you can visually pick keepers before copying
 *   - Auto-dedup naming and cancellable chunked transfer progress bar
 *
 * Pure integer ARM64 (-mgeneral-regs-only, 0 FP/NEON, 0 dynamic allocation).
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_raw.h"
#include "kern_jpeg.h"
#include "lb_ssd.h"

#define FILES_MAX_ENTRIES   256U
#define FILES_VIS_ROWS      6U
#define FILES_FALLBACK_BUF  4096U
#define FILES_PREV_DEBOUNCE 180U   /* refine only after navigation settles */
#define FILES_PREV_HEAD (64U*1024U)
#define FILES_PREV_SLOTS 3U
#define FILES_THUMB_OFFSET (512U*1024U) /* above the copy I/O buffer */
/* Camera JPEGs carry a display preview near EOF. RW2/MOV put it up front.
 * Keep the full JPEG fallback bounded on third-party or damaged files. */
#define FILES_PREV_WINDOW (1024U*1024U)
#define FILES_PREV_MAX_READ (16U*1024U*1024U)

typedef enum {
    FTYPE_OTHER = 0,
    FTYPE_JPG   = 1,
    FTYPE_RW2   = 2,
    FTYPE_MOV   = 3,
    FTYPE_BIN   = 4,
} file_kind_t;

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t               g_status = MOD_IDLE;

static char                g_cur_dir[128] = "\\DCIM";
static lantern_dir_entry_t g_entries[FILES_MAX_ENTRIES];
static uint8_t             g_selected_mask[FILES_MAX_ENTRIES];
static uint32_t            g_entry_count = 0U;
static uint32_t            g_cursor = 0U;
static uint32_t            g_scroll = 0U;
static char                g_msg[96] = {0};
static uint8_t             g_msg_col = LCOL_OFFWHITE;
static uint32_t            g_last_copied_files = 0U;
static uint64_t            g_last_copied_bytes = 0ULL;

static uint8_t             g_fallback_buf[FILES_FALLBACK_BUF] __attribute__((aligned(64)));

/* Preview state (shared by inline thumbnail pane and Fullscreen Preview) */
static bool                g_fullscreen = false;
static bool                g_prev_loaded = false;
static bool                g_prev_has_img = false;
static bool                g_prev_pending = false;
static uint32_t            g_prev_arm_ms = 0U;
static int32_t             g_prev_entry_idx = -1;
static kern_jpeg_info_t    g_prev_info;
static unsigned            g_prev_orientation;
static bool                g_prev_quick;
static unsigned            g_next_slot;
/* Directory-local full previews. Only metadata lives in BSS. */
static struct {
    uint8_t *rgb;
    int32_t entry;
    kern_jpeg_info_t info;
} g_cached[FILES_PREV_SLOTS];
static char                g_prev_meta[64] = {0};
static char                g_prev_sub[64]  = {0};
static uint8_t            *g_prev_rgb = NULL;
#define FILES_PREV_RGB_BYTES (KERN_JPEG_MAX_W * KERN_JPEG_MAX_H * 3U)

static const char *const k_roots[3] = { "\\DCIM", "\\DATA", "\\" };
static uint32_t g_root_idx = 0U;

static void fmt_bytes(uint64_t b, char *out, size_t cap)
{
    if (b >= 1073741824ULL) {
        uint64_t g10 = (b * 10ULL) / 1073741824ULL;
        snprintf(out, cap, "%u.%u GB", (unsigned)(g10 / 10ULL), (unsigned)(g10 % 10ULL));
    } else if (b >= 1048576ULL) {
        uint64_t m10 = (b * 10ULL) / 1048576ULL;
        snprintf(out, cap, "%u.%u MB", (unsigned)(m10 / 10ULL), (unsigned)(m10 % 10ULL));
    } else if (b >= 1024ULL) {
        snprintf(out, cap, "%u KB", (unsigned)(b / 1024ULL));
    } else {
        snprintf(out, cap, "%u B", (unsigned)b);
    }
}

static bool ends_with_ci(const char *s, const char *ext)
{
    size_t sl = strlen(s), el = strlen(ext);
    if (sl < el) return false;
    const char *p = s + (sl - el);
    for (size_t i = 0; i < el; i++) {
        char a = p[i], b = ext[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return false;
    }
    return true;
}

static file_kind_t classify_name(const char *name)
{
    if (!name) return FTYPE_OTHER;
    if (ends_with_ci(name, ".JPG") || ends_with_ci(name, ".JPEG")) return FTYPE_JPG;
    if (ends_with_ci(name, ".RW2")) return FTYPE_RW2;
    if (ends_with_ci(name, ".MOV") || ends_with_ci(name, ".MP4")) return FTYPE_MOV;
    if (ends_with_ci(name, ".BIN")) return FTYPE_BIN;
    return FTYPE_OTHER;
}

static const char *kind_tag(file_kind_t k)
{
    switch (k) {
        case FTYPE_JPG: return "JPG";
        case FTYPE_RW2: return "RW2";
        case FTYPE_MOV: return "MOV";
        case FTYPE_BIN: return "RAW";
        default:        return "FILE";
    }
}

static void sort_entries(void)
{
    /* Insertion sort: directories first, then alphabetical by name */
    for (uint32_t i = 1U; i < g_entry_count; i++) {
        lantern_dir_entry_t key = g_entries[i];
        uint32_t j = i;
        while (j > 0U) {
            const lantern_dir_entry_t *prev = &g_entries[j - 1U];
            bool swap = false;
            if (key.is_dir != prev->is_dir) {
                swap = (key.is_dir > prev->is_dir);
            } else {
                swap = (strcmp(key.name, prev->name) < 0);
            }
            if (!swap) break;
            g_entries[j] = g_entries[j - 1U];
            j--;
        }
        g_entries[j] = key;
    }
}

static void make_full_sd_path(const char *name, char *out, size_t cap)
{
    size_t len = strlen(g_cur_dir);
    bool trail = (len > 0U && g_cur_dir[len - 1U] == '\\');
    snprintf(out, cap, "%s%s%s", g_cur_dir, trail ? "" : "\\", name);
}

static void clear_preview(void)
{
    g_prev_loaded    = false;
    g_prev_has_img   = false;
    g_prev_pending   = false;
    g_prev_entry_idx = -1;
    g_prev_quick = false;
    g_prev_orientation = 0;
    memset(g_cached, 0, sizeof(g_cached));
    g_next_slot = 0;
    g_prev_meta[0]   = '\0';
    g_prev_sub[0]    = '\0';
    memset(&g_prev_info, 0, sizeof(g_prev_info));
}

static void arm_preview_for_cursor(void)
{
    int32_t ei = (g_cursor > 0U && g_cursor <= g_entry_count) ? (int32_t)(g_cursor - 1U) : -1;
    if (ei == g_prev_entry_idx && g_prev_loaded) return;
    g_prev_entry_idx = ei;
    g_prev_quick = false;
    g_prev_orientation = 0;
    g_prev_loaded    = false;
    g_prev_has_img   = false;
    g_prev_meta[0]   = '\0';
    g_prev_sub[0]    = '\0';
    if (ei >= 0 && !g_entries[ei].is_dir) {
        g_prev_pending = true;
        file_kind_t kind = classify_name(g_entries[ei].name);
        g_prev_quick = kind == FTYPE_JPG || kind == FTYPE_RW2;
        g_prev_arm_ms  = g_svc ? g_svc->time_ms() : 0U;
    } else {
        g_prev_pending = false;
        g_prev_loaded  = true;
    }
}

static void show_preview(file_kind_t kind)
{
    g_prev_has_img = true;
    snprintf(g_prev_meta, sizeof(g_prev_meta), "%s  %ux%u", kind_tag(kind),
             (unsigned)g_prev_info.src_w, (unsigned)g_prev_info.src_h);
    snprintf(g_prev_sub, sizeof(g_prev_sub), "RIGHT Fullscreen");
}

static void load_preview_now(bool quick)
{
    kern_disp_plane_preview(NULL, 0, 0, 0, 0, 0, 0);
    g_prev_quick = false;
    g_prev_pending = false;
    g_prev_loaded  = true;
    g_prev_has_img = false;
    g_prev_meta[0] = '\0';
    g_prev_sub[0]  = '\0';

    if (g_prev_entry_idx < 0 || (uint32_t)g_prev_entry_idx >= g_entry_count) return;
    const lantern_dir_entry_t *e = &g_entries[g_prev_entry_idx];
    if (e->is_dir) return;

    file_kind_t kind = classify_name(e->name);
    char sd_path[192];
    make_full_sd_path(e->name, sd_path, sizeof(sd_path));

    if (kind == FTYPE_BIN) {
        s5rv_file_hdr_t hdr __attribute__((aligned(64)));
        size_t got = 0U;
        if (kern_broker_read_at(sd_path, 0ULL, &hdr, sizeof(hdr), &got) == 0 &&
            got == sizeof(hdr) && hdr.magic == S5RV_FILE_MAGIC) {
            snprintf(g_prev_meta, sizeof(g_prev_meta), "S5RV %ux%u",
                     (unsigned)hdr.width, (unsigned)hdr.height);
            snprintf(g_prev_sub, sizeof(g_prev_sub), "%s",
                     s5rv_codec_name((s5rv_codec_t)hdr.codec_id));
        } else {
            snprintf(g_prev_meta, sizeof(g_prev_meta), "Binary File");
        }
        return;
    }

    if (kind != FTYPE_JPG && kind != FTYPE_RW2 && kind != FTYPE_MOV) {
        snprintf(g_prev_meta, sizeof(g_prev_meta), "No preview");
        return;
    }

    uint8_t *pool = NULL;
    size_t   pool_cap = 0U;
    kern_raw_pool_info(&pool, &pool_cap);
    if (!pool || pool_cap <= FILES_PREV_WINDOW ||
        kern_movie_active() || kern_ssd_busy()) {
        snprintf(g_prev_meta, sizeof(g_prev_meta), "%s (pool busy)", kind_tag(kind));
        return;
    }
    /* The input window remains disjoint from all cached RGB slots. A small
     * pool just gets fewer slots or the original single-buffer fallback. */
    size_t rd_cap = pool_cap > FILES_PREV_WINDOW + FILES_PREV_RGB_BYTES ?
                    pool_cap - FILES_PREV_RGB_BYTES : FILES_PREV_WINDOW;
    if (rd_cap > FILES_PREV_MAX_READ) rd_cap = FILES_PREV_MAX_READ;
    unsigned slots = (unsigned)((pool_cap - rd_cap) / FILES_PREV_RGB_BYTES);
    if (slots > FILES_PREV_SLOTS) slots = FILES_PREV_SLOTS;
    for (unsigned i = 0; i < slots; ++i) {
        if (g_cached[i].rgb == pool + rd_cap + i*FILES_PREV_RGB_BYTES &&
            g_cached[i].entry == g_prev_entry_idx) {
            g_prev_rgb = g_cached[i].rgb;
            g_prev_info = g_cached[i].info;
            show_preview(kind);
            return;
        }
    }

    /* Read the outer image's orientation even when the display JPEG is
     * at EOF. Both camera formats put a tiny EXIF image in the first 64 KiB. */
    if (quick || (kind == FTYPE_JPG && !g_prev_orientation)) {
        size_t got = 0, want = quick ? FILES_PREV_HEAD : 4096U;
        if (e->size && e->size < want) want = (size_t)e->size;
        if (!kern_broker_read_at(sd_path, 0, pool, want, &got)) {
            g_prev_orientation = kern_jpeg_orientation(pool, got);
            if (quick) {
                size_t len = 0;
                uint16_t w = 0, h = 0;
                const uint8_t *jp = kern_jpeg_find_embedded(pool, got, true, &len, &w, &h);
                g_prev_rgb = pool + FILES_THUMB_OFFSET;
                if (jp && w <= 320 && h <= 240 &&
                    !kern_jpeg_decode_oriented(jp, len, g_prev_orientation, g_prev_rgb,
                                               FILES_PREV_WINDOW-FILES_THUMB_OFFSET, &g_prev_info)) {
                    show_preview(kind);
                    snprintf(g_prev_meta, sizeof(g_prev_meta), "%s", kind_tag(kind));
                }
            }
        }
        if (quick) {
            g_prev_pending = true;
            g_prev_loaded = false;
            return;
        }
    }

    unsigned slot = slots ? g_next_slot++ % slots : 0;
    g_cached[slot].rgb = NULL;
    g_prev_rgb = pool + rd_cap + slot*FILES_PREV_RGB_BYTES;
    size_t rgb_cap = slots ? FILES_PREV_RGB_BYTES : pool_cap-rd_cap;
    /* Try a wider tail for unusually large embedded JPEGs before reading
     * the entire original. Each aligned broker request accepts up to 1 MiB. */
    for (unsigned pass = 0; pass < 3; ++pass) {
        if (pass == 1 && (kind != FTYPE_JPG || e->size <= FILES_PREV_WINDOW || rd_cap < 2*FILES_PREV_WINDOW)) continue;
        size_t want = pass == 2 ? rd_cap : FILES_PREV_WINDOW * (pass + 1U);
        if (e->size && e->size < want) want = (size_t)e->size;
        if (pass == 2 && (want <= FILES_PREV_WINDOW || kind == FTYPE_MOV ||
                          (kind == FTYPE_JPG && e->size && e->size <= 2*FILES_PREV_WINDOW && rd_cap >= 2*FILES_PREV_WINDOW))) break;
        uint64_t start = pass != 2 && kind == FTYPE_JPG && e->size > want ? e->size-want : 0;
        size_t got = 0;
        while (got < want) {
            size_t chunk = want-got, n = 0;
            if (chunk > FILES_PREV_WINDOW) chunk = FILES_PREV_WINDOW;
            if (kern_broker_read_at(sd_path, start+got, pool+got, chunk, &n) || !n) break;
            got += n;
            if (n < chunk) break;
        }
        if (!start && kind != FTYPE_MOV) g_prev_orientation = kern_jpeg_orientation(pool, got);
        size_t bytes = 0;
        const uint8_t *jp = kern_jpeg_find_embedded(pool, got, false, &bytes, NULL, NULL);
        if (!jp || kern_jpeg_decode_oriented(jp, bytes, g_prev_orientation,
                                             g_prev_rgb, rgb_cap, &g_prev_info)) continue;
        if (slots) {
            g_cached[slot].entry = g_prev_entry_idx;
            g_cached[slot].info = g_prev_info;
            g_cached[slot].rgb = g_prev_rgb;
        }
        show_preview(kind);
        return;
    }
    snprintf(g_prev_meta, sizeof(g_prev_meta), "%s (no preview)", kind_tag(kind));
}

static void draw_loading_banner(const char *title, const char *detail)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(22, 12, "SD -> SSD COPY", LCOL_WHITE, LUI_FONT_LG);
    g_svc->disp_draw_rect(120, 180, 480, 112, th->border);
    g_svc->disp_fill_rect(121, 181, 478, 110, th->header_bg);
    g_svc->disp_ui_text(146, 204, title ? title : "Loading...", LCOL_WHITE, LUI_FONT_LG);
    if (detail && detail[0])
        g_svc->disp_ui_text(146, 248, detail, th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void refresh_dir(const char *dir)
{
    if (dir && dir[0] && dir != g_cur_dir) {
        snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", dir);
    }
    memset(g_selected_mask, 0, sizeof(g_selected_mask));
    g_entry_count = 0U;
    g_cursor = 0U;
    g_scroll = 0U;
    g_fullscreen = false;
    clear_preview();

    /* Immediately paint a non-blocking loading screen before touching DFS */
    draw_loading_banner("Reading SD folder...", g_cur_dir);

    uint32_t n = 0U;
    int rc = kern_broker_dir_list(g_cur_dir, g_entries, FILES_MAX_ENTRIES, &n);
    if (rc != 0) {
        snprintf(g_msg, sizeof(g_msg), "Cannot list %s (rc=%d)", g_cur_dir, rc);
        g_msg_col = LCOL_CRIMSON;
        return;
    }
    g_entry_count = n;
    sort_entries();
    if (g_entry_count > 0U) g_cursor = 1U;
    arm_preview_for_cursor();
    snprintf(g_msg, sizeof(g_msg), "%u items in %s", (unsigned)g_entry_count, g_cur_dir);
    g_msg_col = LCOL_DIM_GRAY;
}

static uint32_t count_selected(uint64_t *bytes_out)
{
    uint32_t cnt = 0U;
    uint64_t tot = 0ULL;
    for (uint32_t i = 0; i < g_entry_count; i++) {
        if (!g_entries[i].is_dir && g_selected_mask[i]) {
            cnt++;
            tot += g_entries[i].size;
        }
    }
    if (bytes_out) *bytes_out = tot;
    return cnt;
}

static void draw_photo(int x, int y, int w, int h)
{
    if (kern_disp_plane_requested() && kern_disp_plane_active()) {
        kern_disp_plane_preview(g_prev_rgb, g_prev_info.out_w, g_prev_info.out_h, x, y, w, h);
    } else {
        kern_jpeg_blit_clut8((uint8_t *)kern_disp_get_backbuf(), S5II_PORT2_WIN_W,
                             S5II_PORT2_WIN_H, x, y, w, h, g_prev_rgb,
                             g_prev_info.out_w, g_prev_info.out_h);
    }
}

static void draw_fullscreen_preview(void)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(LCOL_BLACK);

    if (g_prev_has_img && g_prev_rgb) {
        draw_photo(0, 37, 720, 406);
    } else {
        const char *msg = g_prev_meta[0] ? g_prev_meta : "No visual preview available";
        g_svc->disp_ui_text(210, 224, msg, th->fg_dim, LUI_FONT_LG);
        if (g_prev_sub[0])
            g_svc->disp_ui_text(210, 262, g_prev_sub, th->fg_dim, LUI_FONT_SM);
    }

    /* Top HUD strip */
    g_svc->disp_fill_rect(0, 0, 720, 36, LCOL_BLACK);
    g_svc->disp_fill_rect(0, 36, 720, 1, th->border);
    if (g_prev_entry_idx >= 0 && (uint32_t)g_prev_entry_idx < g_entry_count) {
        const lantern_dir_entry_t *e = &g_entries[g_prev_entry_idx];
        bool chk = (g_selected_mask[g_prev_entry_idx] != 0U);
        char left[80], sz[20], right[64];
        fmt_bytes(e->size, sz, sizeof(sz));
        snprintf(left, sizeof(left), "%s  %s", chk ? "[x]" : "[ ]", e->name);
        snprintf(right, sizeof(right), "%s  %s  (%u/%u)",
                 g_prev_meta[0] ? g_prev_meta : kind_tag(classify_name(e->name)),
                 sz, (unsigned)(g_prev_entry_idx + 1), (unsigned)g_entry_count);
        g_svc->disp_ui_text(16, 8, left, chk ? th->ok : LCOL_WHITE, LUI_FONT_SM);
        g_svc->disp_ui_text_right(704, 8, right, LCOL_OFFWHITE, LUI_FONT_SM);
    }

    /* Bottom HUD strip */
    g_svc->disp_fill_rect(0, 444, 720, 36, LCOL_BLACK);
    g_svc->disp_fill_rect(0, 444, 720, 1, th->border);
    g_svc->disp_ui_text(16, 453, "SET Select   L/R Prev/Next   PLAY Copy   DISP/Q Back",
                        th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void draw_screen(bool copying, uint32_t cur_file_idx, uint32_t total_files,
                        const char *cur_name, uint64_t done_bytes, uint64_t total_bytes,
                        uint32_t mbps_x10)
{
    if (!copying && g_fullscreen) {
        draw_fullscreen_preview();
        return;
    }

    const lantern_theme_t *th = g_svc->get_theme();
    bool mounted = kern_ssd_rtos_mounted();

    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(22, 12, "SD -> SSD COPY", LCOL_WHITE, LUI_FONT_LG);

    char ssd_hdr[44];
    if (mounted) {
        char free_s[20];
        fmt_bytes(kern_exfat_free_bytes(), free_s, sizeof(free_s));
        snprintf(ssd_hdr, sizeof(ssd_hdr), "SSD %s free", free_s);
    } else {
        snprintf(ssd_hdr, sizeof(ssd_hdr), "SSD Disconnected");
    }
    g_svc->disp_ui_text_right(696, 15, ssd_hdr, mounted ? th->ok : th->warn, LUI_FONT_SM);

    uint64_t sel_bytes = 0ULL;
    uint32_t sel_cnt   = count_selected(&sel_bytes);
    char sub_left[64], sub_right[44];
    snprintf(sub_left, sizeof(sub_left), "SD: %s", g_cur_dir);
    if (sel_cnt > 0U) {
        char sb[20];
        fmt_bytes(sel_bytes, sb, sizeof(sb));
        snprintf(sub_right, sizeof(sub_right), "%u sel (%s)", (unsigned)sel_cnt, sb);
    } else {
        snprintf(sub_right, sizeof(sub_right), "%u items", (unsigned)g_entry_count);
    }
    g_svc->disp_ui_text(22, 58, sub_left, th->fg, LUI_FONT_SM);
    g_svc->disp_ui_text_right(696, 58, sub_right, sel_cnt ? th->ok : th->fg_dim, LUI_FONT_SM);
    g_svc->disp_fill_rect(0, 84, 720, 1, th->border);

    if (copying) {
        g_svc->disp_ui_text(28, 124, "Copying selected files to USB-C SSD...", LCOL_WHITE, LUI_FONT_LG);
        char line1[80];
        snprintf(line1, sizeof(line1), "File %u / %u: %s",
                 (unsigned)(cur_file_idx + 1U), (unsigned)total_files, cur_name ? cur_name : "");
        g_svc->disp_ui_text(28, 174, line1, th->fg, LUI_FONT_SM);

        uint32_t pct = (total_bytes > 0ULL) ? (uint32_t)((done_bytes * 100ULL) / total_bytes) : 100U;
        if (pct > 100U) pct = 100U;
        g_svc->disp_draw_rect(28, 214, 664, 28, th->border);
        uint32_t fill_w = (660U * pct) / 100U;
        if (fill_w > 0U)
            g_svc->disp_fill_rect(30, 216, (int)fill_w, 24, th->ok);

        char done_s[20], tot_s[20], stats[80];
        fmt_bytes(done_bytes, done_s, sizeof(done_s));
        fmt_bytes(total_bytes, tot_s, sizeof(tot_s));
        snprintf(stats, sizeof(stats), "%u%%   %s / %s   %u.%u MB/s",
                 (unsigned)pct, done_s, tot_s,
                 (unsigned)(mbps_x10 / 10U), (unsigned)(mbps_x10 % 10U));
        g_svc->disp_ui_text(28, 260, stats, th->fg_dim, LUI_FONT_SM);
        g_svc->disp_ui_text(28, 316, "Keep SD card and USB-C SSD connected.", th->warn, LUI_FONT_SM);
    } else {
        /* Split-pane layout: Left list (x=18..434), Right preview card (x=446..702) */
        const int list_x = 18;
        const int list_w = 416;
        uint32_t total_rows = g_entry_count + 1U;
        if (g_cursor >= total_rows) g_cursor = total_rows ? (total_rows - 1U) : 0U;
        if (g_cursor < g_scroll) g_scroll = g_cursor;
        if (g_cursor >= g_scroll + FILES_VIS_ROWS) g_scroll = g_cursor - FILES_VIS_ROWS + 1U;

        int row_y = 94;
        for (uint32_t v = 0; v < FILES_VIS_ROWS && (g_scroll + v) < total_rows; v++) {
            uint32_t idx = g_scroll + v;
            bool sel = (idx == g_cursor);
            if (sel) {
                g_svc->disp_fill_rect(list_x, row_y, list_w, 40, th->sel_bg);
                g_svc->disp_draw_rect(list_x, row_y, list_w, 40, th->sel_border);
                g_svc->disp_ui_icon(list_x + 10, row_y + 15, LUI_ICON_PTR, LCOL_WHITE);
            }
            if (idx == 0U) {
                char act[48];
                uint8_t col = sel ? th->sel_fg : th->fg;
                if (!mounted) {
                    snprintf(act, sizeof(act), "Mount USB-C SSD");
                    col = th->warn;
                } else if (sel_cnt > 0U) {
                    char sb[16];
                    fmt_bytes(sel_bytes, sb, sizeof(sb));
                    snprintf(act, sizeof(act), "Copy %u (%s) -> SSD", (unsigned)sel_cnt, sb);
                    col = th->ok;
                } else if (strcmp(g_cur_dir, "\\") != 0) {
                    snprintf(act, sizeof(act), ".. (Parent Folder)");
                } else {
                    snprintf(act, sizeof(act), "Refresh Folder");
                }
                g_svc->disp_ui_text(list_x + 26, row_y + 9, act, col, LUI_FONT_SM);
            } else {
                const lantern_dir_entry_t *e = &g_entries[idx - 1U];
                bool chk = (g_selected_mask[idx - 1U] != 0U);
                char line[40];
                if (e->is_dir) {
                    snprintf(line, sizeof(line), "[DIR] %.22s", e->name);
                    g_svc->disp_ui_text(list_x + 26, row_y + 9, line,
                                        sel ? th->sel_fg : th->accent, LUI_FONT_SM);
                } else {
                    snprintf(line, sizeof(line), "%s %.16s", chk ? "[x]" : "[ ]", e->name);
                    g_svc->disp_ui_text(list_x + 26, row_y + 9, line,
                                        chk ? th->ok : (sel ? th->sel_fg : th->fg), LUI_FONT_SM);
                    char sz[16];
                    fmt_bytes(e->size, sz, sizeof(sz));
                    g_svc->disp_ui_text_right(list_x + list_w - 10, row_y + 9, sz, th->fg_dim, LUI_FONT_SM);
                }
            }
            row_y += 44;
        }

        /* Right Thumbnail Preview Card (x=446..702, y=94..358) */
        const int px = 446, py = 94, pw = 256, ph = 264;
        g_svc->disp_draw_rect(px, py, pw, ph, th->border);
        g_svc->disp_fill_rect(px + 1, py + 1, pw - 2, 174, LCOL_BLACK);
        g_svc->disp_fill_rect(px + 1, py + 175, pw - 2, 1, th->border);

        if (g_cursor == 0U) {
            g_svc->disp_ui_text(px + 48, py + 78, "Folder Action", th->fg_dim, LUI_FONT_SM);
            g_svc->disp_ui_text(px + 12, py + 190, mounted ? "SSD Ready" : "SSD Not Mounted",
                                mounted ? th->ok : th->warn, LUI_FONT_SM);
            g_svc->disp_ui_text(px + 12, py + 216, "LEFT: Switch Root", th->fg_dim, LUI_FONT_SM);
        } else if (g_cursor <= g_entry_count) {
            const lantern_dir_entry_t *e = &g_entries[g_cursor - 1U];
            if (e->is_dir) {
                g_svc->disp_ui_text(px + 84, py + 76, "[ FOLDER ]", th->accent, LUI_FONT_SM);
                g_svc->disp_ui_text(px + 12, py + 190, e->name, LCOL_WHITE, LUI_FONT_SM);
                g_svc->disp_ui_text(px + 12, py + 218, "Press SET to open", th->fg_dim, LUI_FONT_SM);
            } else {
                if (g_prev_has_img && g_prev_rgb) {
                    draw_photo(px + 3, py + 3, pw - 6, 170);
                } else if (g_prev_pending) {
                    g_svc->disp_ui_text(px + 66, py + 78, "Preview...", th->fg_dim, LUI_FONT_SM);
                } else {
                    g_svc->disp_ui_text(px + 74, py + 78, kind_tag(classify_name(e->name)),
                                        th->fg_dim, LUI_FONT_LG);
                }
                char sz[20];
                fmt_bytes(e->size, sz, sizeof(sz));
                g_svc->disp_ui_text(px + 10, py + 184, e->name, LCOL_WHITE, LUI_FONT_SM);
                g_svc->disp_ui_text(px + 10, py + 208,
                                    g_prev_meta[0] ? g_prev_meta : sz,
                                    g_prev_has_img ? th->fg : th->fg_dim, LUI_FONT_SM);
                g_svc->disp_ui_text(px + 10, py + 232,
                                    g_prev_sub[0] ? g_prev_sub : "SET Select  RIGHT View",
                                    th->fg_dim, LUI_FONT_SM);
            }
        }
    }

    g_svc->disp_fill_rect(0, 368, 720, 1, th->border);
    g_svc->disp_ui_text(22, 384, g_msg[0] ? g_msg : "SET Select/Open   RIGHT Fullscreen Preview   PLAY Copy",
                        g_msg_col, LUI_FONT_SM);

    g_svc->disp_fill_rect(0, 424, 720, 56, th->header_bg);
    g_svc->disp_fill_rect(0, 424, 720, 1, th->border);
    const char *help = copying
        ? "Q  Cancel after current chunk"
        : "SET Select  RIGHT Preview  DISP All  LEFT Root  PLAY Copy  Q Home";
    g_svc->disp_ui_text(22, 444, help, th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static int open_ssd_unique(const char *orig_name, char *used_name, size_t used_cap)
{
    int rc = kern_exfat_open_file(orig_name);
    if (rc == 0) {
        if (used_name) snprintf(used_name, used_cap, "%s", orig_name);
        return 0;
    }
    if (rc != -17) return rc;

    /* Split stem and extension to append _1 .. _99 */
    const char *dot = strrchr(orig_name, '.');
    char stem[48], ext[16];
    if (dot && dot > orig_name) {
        size_t slen = (size_t)(dot - orig_name);
        if (slen >= sizeof(stem)) slen = sizeof(stem) - 1U;
        memcpy(stem, orig_name, slen);
        stem[slen] = '\0';
        snprintf(ext, sizeof(ext), "%s", dot);
    } else {
        snprintf(stem, sizeof(stem), "%s", orig_name);
        ext[0] = '\0';
    }
    for (uint32_t n = 1U; n <= 99U; n++) {
        char cand[64];
        snprintf(cand, sizeof(cand), "%s_%u%s", stem, (unsigned)n, ext);
        rc = kern_exfat_open_file(cand);
        if (rc == 0) {
            if (used_name) snprintf(used_name, used_cap, "%s", cand);
            return 0;
        }
        if (rc != -17) return rc;
    }
    return -17;
}

static void run_copy_selected(void)
{
    g_fullscreen = false;
    if (!kern_ssd_rtos_mounted()) {
        char err[64] = {0};
        snprintf(g_msg, sizeof(g_msg), "Mounting USB-C SSD...");
        g_msg_col = LCOL_SAND;
        draw_screen(false, 0, 0, NULL, 0, 0, 0);
        if (kern_ssd_rtos_mount(err, sizeof(err)) != 0) {
            snprintf(g_msg, sizeof(g_msg), "SSD mount failed: %s", err[0] ? err : "check cable");
            g_msg_col = LCOL_CRIMSON;
            return;
        }
    }

    uint64_t total_bytes = 0ULL;
    uint32_t total_files = count_selected(&total_bytes);
    if (total_files == 0U) {
        snprintf(g_msg, sizeof(g_msg), "No files selected (use SET or DISP Select All).");
        g_msg_col = LCOL_SAND;
        lantern_log_printf("FILES: copy skipped (0 selected, entries=%u dir=%s)\n",
                           (unsigned)g_entry_count, g_cur_dir);
        return;
    }
    if (total_bytes > kern_exfat_free_bytes()) {
        snprintf(g_msg, sizeof(g_msg), "Not enough free space on USB-C SSD.");
        g_msg_col = LCOL_CRIMSON;
        lantern_log_printf("FILES: insufficient SSD space (%llu > %llu)\n",
                           (unsigned long long)total_bytes,
                           (unsigned long long)kern_exfat_free_bytes());
        return;
    }

    uint8_t *buf = g_fallback_buf;
    size_t   buf_cap = sizeof(g_fallback_buf);
    uint8_t *pool = NULL;
    size_t   pool_cap = 0U;
    kern_raw_pool_info(&pool, &pool_cap);
    if (pool && pool_cap >= 1048576U && !kern_movie_active() && !kern_ssd_busy()) {
        buf     = pool;
        buf_cap = 524288U; /* 512 KiB chunks: fast exFAT/DFS throughput + responsive Q cancel */
    }

    uint32_t t0 = g_svc->time_ms();
    uint64_t done_bytes = 0ULL;
    uint32_t copied_files = 0U;
    uint32_t file_ordinal = 0U;
    bool cancelled = false;
    int  last_err  = 0;

    for (uint32_t i = 0; i < g_entry_count && !cancelled; i++) {
        if (g_entries[i].is_dir || !g_selected_mask[i]) continue;

        /* exFAT writer publishes only nonempty files. Never report a
         * missing size or a zero-byte copy as successful. */
        if (!g_entries[i].size) { last_err = -22; break; }
        char sd_path[192];
        make_full_sd_path(g_entries[i].name, sd_path, sizeof(sd_path));
        char ssd_name[64] = {0};
        int orc = open_ssd_unique(g_entries[i].name, ssd_name, sizeof(ssd_name));
        if (orc != 0) {
            last_err = orc;
            lantern_log_printf("FILES: open SSD '%s' failed (%d)\n", g_entries[i].name, orc);
            break;
        }

        uint64_t off = 0ULL;
        uint64_t fsz = g_entries[i].size;
        bool file_ok = true;
        uint32_t last_ui_ms = 0U;

        while (off < fsz) {
            uint32_t now = g_svc->time_ms();
            if (last_ui_ms == 0U || (now - last_ui_ms) >= 120U) {
                uint32_t dt = now > t0 ? (now - t0) : 1U;
                uint32_t mbps_x10 = (uint32_t)((done_bytes * 10000ULL) / ((uint64_t)dt * 1048576ULL));
                draw_screen(true, file_ordinal, total_files, ssd_name, done_bytes, total_bytes, mbps_x10);
                last_ui_ms = now;
            }

            size_t want = buf_cap;
            if (fsz - off < (uint64_t)want) want = (size_t)(fsz - off);
            size_t got = 0U;
            int rrc = kern_broker_read_at(sd_path, off, buf, want, &got);
            if (rrc != 0 || got == 0U) {
                last_err = rrc ? rrc : -5;
                file_ok = false;
                break;
            }
            int wrc = kern_exfat_write(buf, got);
            if (wrc != 0) {
                last_err = wrc;
                file_ok = false;
                break;
            }
            off += (uint64_t)got;
            done_bytes += (uint64_t)got;

            lantern_input_ev_t ev;
            while (g_svc->input_poll(&ev)) {
                if (ev.pressed && ev.btn == LBTN_Q) {
                    cancelled = true;
                    break;
                }
            }
            if (cancelled) break;
        }

        /* Unacknowledged files roll back to zero on error. Do not leave
         * a plausible-looking truncated original in the destination. */
        if (cancelled || !file_ok) kern_exfat_fail_raw(last_err ? last_err : -5);
        int crc = kern_exfat_close_clip();
        if (crc != 0 && !cancelled && last_err == 0) {
            last_err = crc;
            file_ok = false;
        }
        if (file_ok && !cancelled) {
            g_selected_mask[i] = 0U;
            copied_files++;
        } else {
            done_bytes -= off;
        }
        file_ordinal++;
        if (!file_ok) break;
    }

    uint32_t dt = g_svc->time_ms() - t0;
    if (dt == 0U) dt = 1U;
    uint32_t mbps_x10 = (uint32_t)((done_bytes * 10000ULL) / ((uint64_t)dt * 1048576ULL));
    char sz_s[20];
    fmt_bytes(done_bytes, sz_s, sizeof(sz_s));
    g_last_copied_files = copied_files;
    g_last_copied_bytes = done_bytes;

    if (cancelled) {
        snprintf(g_msg, sizeof(g_msg), "Cancelled after %u/%u files (%s).",
                 (unsigned)copied_files, (unsigned)total_files, sz_s);
        g_msg_col = LCOL_SAND;
    } else if (last_err != 0) {
        snprintf(g_msg, sizeof(g_msg), "Copy error (%d) after %u/%u files.",
                 last_err, (unsigned)copied_files, (unsigned)total_files);
        g_msg_col = LCOL_CRIMSON;
    } else {
        snprintf(g_msg, sizeof(g_msg), "Copied %u file%s (%s) @ %u.%u MB/s!",
                 (unsigned)copied_files, copied_files == 1U ? "" : "s", sz_s,
                 (unsigned)(mbps_x10 / 10U), (unsigned)(mbps_x10 % 10U));
        g_msg_col = LCOL_MINT;
    }
    lantern_log_printf("FILES: %s\n", g_msg);
}

static void go_parent_dir(void)
{
    if (strcmp(g_cur_dir, "\\") == 0) {
        g_root_idx = (g_root_idx + 1U) % 3U;
        refresh_dir(k_roots[g_root_idx]);
        return;
    }
    char *slash = strrchr(g_cur_dir, '\\');
    if (!slash || slash == g_cur_dir) {
        refresh_dir("\\");
    } else {
        *slash = '\0';
        refresh_dir(g_cur_dir);
    }
}

static void step_fullscreen_file(int dir)
{
    if (g_entry_count == 0U) return;
    int32_t cur = (g_cursor > 0U && g_cursor <= g_entry_count) ? (int32_t)(g_cursor - 1U) : 0;
    for (uint32_t tries = 0; tries < g_entry_count; tries++) {
        cur += dir;
        if (cur < 0) cur = (int32_t)g_entry_count - 1;
        else if ((uint32_t)cur >= g_entry_count) cur = 0;
        if (!g_entries[cur].is_dir) {
            g_cursor = (uint32_t)cur + 1U;
            arm_preview_for_cursor();
            return;
        }
    }
}

static int files_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    g_msg[0] = '\0';
    g_msg_col = LCOL_OFFWHITE;
    refresh_dir(g_cur_dir);
    draw_screen(false, 0, 0, NULL, 0, 0, 0);
    return 0;
}

static bool files_tick(void)
{
    lantern_input_ev_t ev;
    bool dirty = false;
    while (g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        unsigned btn = ev.btn;
        dirty = true;

        if (g_fullscreen) {
            if (btn == LBTN_Q || btn == LBTN_DISP) {
                g_fullscreen = false;
            } else if (btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
                if (g_prev_entry_idx >= 0 && (uint32_t)g_prev_entry_idx < g_entry_count &&
                    !g_entries[g_prev_entry_idx].is_dir) {
                    g_selected_mask[g_prev_entry_idx] ^= 1U;
                }
            } else if (btn == LBTN_LEFT || btn == LBTN_UP) {
                step_fullscreen_file(-1);
            } else if (btn == LBTN_RIGHT || btn == LBTN_DOWN) {
                step_fullscreen_file(+1);
            } else if (btn == LBTN_PLAY) {
                run_copy_selected();
            }
            continue;
        }

        if (btn == LBTN_Q) {
            g_status = MOD_IDLE;
            return false;
        }

        uint32_t total_rows = g_entry_count + 1U;
        if (btn == LBTN_UP && total_rows > 0U) {
            g_cursor = (g_cursor == 0U) ? (total_rows - 1U) : (g_cursor - 1U);
            arm_preview_for_cursor();
        } else if (btn == LBTN_DOWN && total_rows > 0U) {
            g_cursor = (g_cursor + 1U) % total_rows;
            arm_preview_for_cursor();
        } else if (btn == LBTN_LEFT) {
            g_root_idx = (g_root_idx + 1U) % 3U;
            refresh_dir(k_roots[g_root_idx]);
        } else if (btn == LBTN_DISP) {
            uint32_t sel_cnt = count_selected(NULL);
            uint8_t new_val = (sel_cnt > 0U) ? 0U : 1U;
            uint32_t marked = 0U;
            for (uint32_t i = 0; i < g_entry_count; i++) {
                if (!g_entries[i].is_dir) {
                    g_selected_mask[i] = new_val;
                    if (new_val) marked++;
                }
            }
            snprintf(g_msg, sizeof(g_msg), new_val ? "Selected all %u files." : "Cleared selection.",
                     (unsigned)marked);
            g_msg_col = LCOL_OFFWHITE;
        } else if (btn == LBTN_PLAY) {
            run_copy_selected();
        } else if (btn == LBTN_RIGHT) {
            if (g_cursor > 0U && g_cursor <= g_entry_count) {
                uint32_t ei = g_cursor - 1U;
                if (g_entries[ei].is_dir) {
                    char sub[128];
                    make_full_sd_path(g_entries[ei].name, sub, sizeof(sub));
                    refresh_dir(sub);
                } else {
                    g_fullscreen = true;
                }
            }
        } else if (btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
            if (g_cursor == 0U) {
                if (!kern_ssd_rtos_mounted()) {
                    char err[64] = {0};
                    draw_loading_banner("Mounting USB-C SSD...", "Keep SSD connected");
                    if (kern_ssd_rtos_mount(err, sizeof(err)) == 0) {
                        snprintf(g_msg, sizeof(g_msg), "USB-C SSD mounted and ready.");
                        g_msg_col = LCOL_MINT;
                    } else {
                        snprintf(g_msg, sizeof(g_msg), "SSD mount failed: %s", err[0] ? err : "check cable");
                        g_msg_col = LCOL_CRIMSON;
                    }
                } else if (count_selected(NULL) > 0U) {
                    run_copy_selected();
                } else if (strcmp(g_cur_dir, "\\") != 0) {
                    go_parent_dir();
                } else {
                    refresh_dir(g_cur_dir);
                }
            } else if (g_cursor <= g_entry_count) {
                uint32_t ei = g_cursor - 1U;
                if (g_entries[ei].is_dir) {
                    char sub[128];
                    make_full_sd_path(g_entries[ei].name, sub, sizeof(sub));
                    refresh_dir(sub);
                } else {
                    g_selected_mask[ei] ^= 1U;
                    if (g_cursor + 1U < total_rows) g_cursor++;
                    arm_preview_for_cursor();
                }
            }
        }
    }

    /* Drain every queued direction before touching the card. Only the last
     * cursor position needs a decode, including in fullscreen. */
    if (g_prev_pending) {
        bool quick = !g_fullscreen && g_prev_quick;
        if (quick || g_fullscreen ||
            (!dirty && g_svc->time_ms() - g_prev_arm_ms >= FILES_PREV_DEBOUNCE)) {
            load_preview_now(quick);
            dirty = true;
        }
    }

    if (dirty) draw_screen(false, 0, 0, NULL, 0, 0, 0);
    return true;
}

static int files_request_stop(void)
{
    kern_disp_plane_preview(NULL, 0, 0, 0, 0, 0, 0);
    g_fullscreen = false;
    g_status = MOD_IDLE;
    return 0;
}

static mod_status_t files_get_status(void) { return g_status; }

static const char *files_get_summary(void)
{
    return "SD to SSD file copy";
}

static void files_release(void)
{
    kern_disp_plane_preview(NULL, 0, 0, 0, 0, 0, 0);
    g_fullscreen = false;
    if (g_svc) g_svc->disp_release();
    g_status = MOD_IDLE;
}

const lantern_module_t g_mod_files = {
    .id            = 8U,
    .name          = "SD -> SSD Copy",
    .category      = LANTERN_MOD_CAT_STORAGE,
    .min_abi_major = 0U,
    .min_abi_minor = 1U,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT |
                     LANTERN_SVC_FILE_READ | LANTERN_SVC_SETTINGS,
    .start         = files_start,
    .tick          = files_tick,
    .request_stop  = files_request_stop,
    .get_status    = files_get_status,
    .get_summary   = files_get_summary,
    .release       = files_release,
};
