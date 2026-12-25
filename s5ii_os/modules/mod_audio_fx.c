/*
 * Lumix Lightbulb OS — Standalone Audio Studio (modules/mod_audio_fx.c)
 *
 * On-camera offline audio metering and mastering processor for recorded files
 * on SD card (\DATA, \DCIM) or mounted USB-C SSD (\):
 *   - Supports standard 16-bit PCM .WAV files (mono/stereo) AND Lightbulb
 *     S5RV .BIN RAW clips containing interleaved S5AU 48 kHz 16-bit stereo audio.
 *   - DSP chain (pure-integer kern_audio_dsp.c, 0 FP/NEON, 0 malloc):
 *       1. Noise Gate       (Off / -50 / -42 / -36 / -30 dBFS)
 *       2. 3-Band Equalizer (Low 100 Hz / Mid 1 kHz / High 8 kHz, -6..+6 dB)
 *       3. Compressor       (Off / Gentle 2:1 / Broadcast 4:1 / Limiter 8:1)
 *       4. Normalizer       (Off / Peak -1,-3 dBFS / ITU-R BS.1770 LUFS -14,-16,-23)
 *   - Writes mastered 48 kHz 16-bit stereo <STEM>_FX.WAV to SD (\DATA) or SSD.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "lantern_internal.h"
#include "lantern_raw.h"
#include "kern_audio_dsp.h"
#include "lb_ssd.h"

#define AFX_MAX_ENTRIES   64U
#define AFX_VIS_ROWS      6U
#define AFX_PCM_CHUNK     1024U /* stereo frames per chunk (4 KiB) */

enum {
    AFX_SRC_SD_DATA = 0,
    AFX_SRC_SD_DCIM = 1,
    AFX_SRC_SSD     = 2,
    AFX_SRC_COUNT   = 3,
};

enum {
    AFX_VIEW_BROWSE = 0,
    AFX_VIEW_DSP    = 1,
};

enum {
    AFX_ROW_GATE = 0,
    AFX_ROW_EQ_LO,
    AFX_ROW_EQ_MID,
    AFX_ROW_EQ_HI,
    AFX_ROW_COMP,
    AFX_ROW_NORM,
    AFX_ROW_DEST,
    AFX_ROW_ANALYZE,
    AFX_ROW_PROCESS,
    AFX_ROW_COUNT,
};

typedef struct {
    bool     is_s5rv;
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits;
    uint64_t data_off;
    uint64_t data_bytes;
} afx_media_info_t;

static const lantern_svc_table_t *g_svc = NULL;
static mod_status_t               g_status = MOD_IDLE;

static uint32_t            g_view = AFX_VIEW_BROWSE;
static uint32_t            g_src_mode = AFX_SRC_SD_DATA;
static char                g_cur_dir[128] = "\\DATA";
static lantern_dir_entry_t g_entries[AFX_MAX_ENTRIES];
static uint32_t            g_entry_count = 0U;
static uint32_t            g_browse_cur = 0U;
static uint32_t            g_browse_scr = 0U;

static char                g_sel_name[64] = {0};
static char                g_sel_path[192] = {0};
static bool                g_sel_on_ssd = false;
static uint64_t            g_sel_size = 0ULL;
static afx_media_info_t    g_media;
static bool                g_media_ok = false;

static kern_audio_dsp_cfg_t   g_dsp_cfg;
static uint8_t                g_save_to_ssd = 0U;
static uint32_t               g_dsp_row = 0U;
static uint32_t               g_dsp_scr = 0U;
static kern_audio_meter_t     g_meter_res;
static bool                   g_has_meter = false;

static char     g_msg[96] = {0};
static uint8_t  g_msg_col = LCOL_OFFWHITE;

static int16_t  g_pcm_buf[AFX_PCM_CHUNK * 2U];
static uint8_t  g_io_buf[4096U] __attribute__((aligned(64)));

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static bool has_ext_ci(const char *name, const char *ext)
{
    size_t nl = strlen(name), el = strlen(ext);
    if (nl < el) return false;
    const char *p = name + nl - el;
    for (size_t i = 0; i < el; i++) {
        char a = p[i], b = ext[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return false;
    }
    return true;
}

static int read_src_at(uint64_t off, void *buf, size_t cap, size_t *got)
{
    if (g_sel_on_ssd) {
        return kern_exfat_read_file_at(g_sel_name, off, buf, cap, got, NULL);
    }
    return kern_broker_read_at(g_sel_path, off, buf, cap, got);
}

static bool probe_selected_media(void)
{
    memset(&g_media, 0, sizeof(g_media));
    g_media_ok = false;
    g_has_meter = false;

    uint8_t hdr[256];
    size_t got = 0U;
    if (read_src_at(0ULL, hdr, sizeof(hdr), &got) != 0 || got < 44U) {
        snprintf(g_msg, sizeof(g_msg), "Cannot read header of %s", g_sel_name);
        g_msg_col = LCOL_CRIMSON;
        return false;
    }

    if (rd_le32(hdr) == S5RV_FILE_MAGIC && got >= sizeof(s5rv_file_hdr_t)) {
        s5rv_file_hdr_t file_header;
        memcpy(&file_header, hdr, sizeof(file_header));
        const s5rv_file_hdr_t *fh = &file_header;
        if (fh->header_bytes != sizeof(*fh) || s5rv_crc32(hdr, 60) != fh->header_crc32) {
            snprintf(g_msg, sizeof(g_msg), "Invalid RAW header.");
            g_msg_col = LCOL_CRIMSON;
            return false;
        }
        if ((fh->flags & S5RV_FLAG_AUDIO_CHUNKS) == 0U) {
            snprintf(g_msg, sizeof(g_msg), "%s has no embedded S5AU audio track.", g_sel_name);
            g_msg_col = LCOL_SAND;
            return false;
        }
        g_media.is_s5rv     = true;
        g_media.sample_rate = S5RV_AUDIO_RATE_HZ;
        g_media.channels    = 2U;
        g_media.bits        = 16U;
        g_media.data_off    = fh->header_bytes ? fh->header_bytes : 64U;
        g_media.data_bytes  = g_sel_size;
        g_media_ok = true;
        snprintf(g_msg, sizeof(g_msg), "S5RV RAW clip audio ready (48 kHz 16-bit stereo).");
        g_msg_col = LCOL_MINT;
        return true;
    }

    if (memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "WAVE", 4) == 0) {
        uint64_t pos = 12ULL;
        bool got_fmt = false, got_data = false;
        while (pos + 8ULL <= g_sel_size && pos < 65536ULL) {
            uint8_t ch[8];
            size_t cg = 0U;
            if (read_src_at(pos, ch, 8U, &cg) != 0 || cg < 8U) break;
            uint32_t csz = rd_le32(ch + 4);
            if (memcmp(ch, "fmt ", 4) == 0 && csz >= 16U) {
                uint8_t fmt[24];
                size_t fg = 0U;
                if (read_src_at(pos + 8ULL, fmt, 16U, &fg) == 0 && fg >= 16U) {
                    uint16_t tag = rd_le16(fmt + 0);
                    g_media.channels    = rd_le16(fmt + 2);
                    g_media.sample_rate = rd_le32(fmt + 4);
                    g_media.bits        = rd_le16(fmt + 14);
                    got_fmt = (tag == 1U && g_media.bits == 16U && g_media.sample_rate >= 8000U &&
                               g_media.sample_rate <= 192000U &&
                               (g_media.channels == 1U || g_media.channels == 2U));
                }
            } else if (memcmp(ch, "data", 4) == 0) {
                g_media.data_off   = pos + 8ULL;
                g_media.data_bytes = csz;
                if (g_media.data_off + g_media.data_bytes > g_sel_size)
                    g_media.data_bytes = g_sel_size - g_media.data_off;
                got_data = true;
                break;
            }
            pos += 8ULL + (uint64_t)csz + (csz & 1U);
        }
        if (got_fmt && got_data && g_media.data_bytes > 0ULL) {
            g_media_ok = true;
            snprintf(g_msg, sizeof(g_msg), "WAV %u Hz %u-bit %uch ready.",
                     (unsigned)g_media.sample_rate, (unsigned)g_media.bits, (unsigned)g_media.channels);
            g_msg_col = LCOL_MINT;
            return true;
        }
        snprintf(g_msg, sizeof(g_msg), "Unsupported WAV format (need 16-bit PCM).");
        g_msg_col = LCOL_CRIMSON;
        return false;
    }

    snprintf(g_msg, sizeof(g_msg), "Unsupported file (select 16-bit .WAV or S5RV .BIN).");
    g_msg_col = LCOL_SAND;
    return false;
}

typedef int (*afx_pcm_sink_fn)(int16_t *stereo_s16, uint32_t frames, void *ctx);

/* Streams stereo 16-bit PCM frames from either WAV or S5RV .BIN S5AU chunks */
static int stream_media_pcm(afx_pcm_sink_fn sink, void *ctx, uint64_t *frames_total_out)
{
    uint64_t total_frames = 0ULL;
    if (!g_media.is_s5rv) {
        uint64_t rem = g_media.data_bytes;
        uint64_t off = g_media.data_off;
        uint32_t frame_bytes = (uint32_t)g_media.channels * 2U;
        if (!sink) { *frames_total_out = rem/frame_bytes; return 0; }
        while (rem >= frame_bytes) {
            uint32_t want_frames = AFX_PCM_CHUNK;
            uint64_t max_frames = rem / frame_bytes;
            if ((uint64_t)want_frames > max_frames) want_frames = (uint32_t)max_frames;
            size_t want_bytes = (size_t)want_frames * frame_bytes;
            size_t got = 0U;
            int rc = read_src_at(off, g_io_buf, want_bytes, &got);
            if (rc != 0 || got < frame_bytes) return rc ? rc : -5;
            uint32_t got_frames = (uint32_t)(got / frame_bytes);
            if (g_media.channels == 2U) {
                memcpy(g_pcm_buf, g_io_buf, (size_t)got_frames * 4U);
            } else {
                const int16_t *mono = (const int16_t *)g_io_buf;
                for (uint32_t i = 0; i < got_frames; i++) {
                    g_pcm_buf[2U * i + 0U] = mono[i];
                    g_pcm_buf[2U * i + 1U] = mono[i];
                }
            }
            rc = sink(g_pcm_buf, got_frames, ctx);
            if (rc != 0) return rc;
            off += (uint64_t)got_frames * frame_bytes;
            rem -= (uint64_t)got_frames * frame_bytes;
            total_frames += got_frames;
        }
        if (frames_total_out) *frames_total_out = total_frames;
        return 0;
    }

    /* S5RV .BIN: walk S5FR / S5AU / S5EN headers */
    uint64_t pos = g_media.data_off;
    while (pos + 32ULL <= g_sel_size) {
        uint8_t h32[32];
        size_t got = 0U;
        if (read_src_at(pos, h32, 32U, &got) != 0 || got < 32U ||
            s5rv_crc32(h32, 28U) != rd_le32(h32+28)) return -5;
        uint32_t magic = rd_le32(h32);
        if (magic == S5RV_END_MAGIC) break;
        uint32_t bytes = rd_le32(h32+16);
        if (!bytes || bytes > g_sel_size - pos - 32ULL) return -5;
        if (magic == S5RV_FRAME_MAGIC) {
            pos += 32ULL + bytes;
            continue;
        }
        if (magic == S5RV_AUDIO_MAGIC) {
            if (bytes & 3U) return -5;
            if (!sink) {
                total_frames += bytes / 4U;
                pos += 32ULL + bytes;
                continue;
            }
            uint64_t aoff = pos + 32ULL;
            uint64_t arem = bytes;
            while (arem >= 4ULL) {
                uint32_t wf = AFX_PCM_CHUNK;
                if ((uint64_t)wf > arem / 4ULL) wf = (uint32_t)(arem / 4ULL);
                size_t bg = 0U;
                int rc = read_src_at(aoff, g_pcm_buf, (size_t)wf * 4U, &bg);
                if (rc != 0 || bg < 4U) return rc ? rc : -5;
                uint32_t gf = (uint32_t)(bg / 4U);
                rc = sink(g_pcm_buf, gf, ctx);
                if (rc != 0) return rc;
                aoff += (uint64_t)gf * 4ULL;
                arem -= (uint64_t)gf * 4ULL;
                total_frames += gf;
            }
            pos += 32ULL + bytes;
            continue;
        }
        return -5;
    }
    if (frames_total_out) *frames_total_out = total_frames;
    return 0;
}

static int meter_sink(int16_t *pcm, uint32_t frames, void *ctx)
{
    kern_audio_meter_t *ms = (kern_audio_meter_t *)ctx;
    kern_audio_meter_feed_s16(ms, pcm, frames);
    return 0;
}

typedef struct {
    kern_audio_dsp_t   *dsp;
    kern_audio_meter_t *post_meter;
    bool                to_ssd;
    int                 sd_fd;
    uint64_t            written_pcm_bytes;
} afx_write_ctx_t;

static int process_write_sink(int16_t *pcm, uint32_t frames, void *vctx)
{
    afx_write_ctx_t *ctx = (afx_write_ctx_t *)vctx;
    kern_audio_dsp_process_s16(ctx->dsp, pcm, frames);
    if (ctx->post_meter) kern_audio_meter_feed_s16(ctx->post_meter, pcm, frames);
    if (ctx->sd_fd < 0 && !ctx->to_ssd) return 0; /* metering pass */
    size_t bytes = (size_t)frames * 4U;
    int rc;
    if (ctx->to_ssd) {
        rc = kern_exfat_write(pcm, bytes);
    } else {
        size_t w = 0U;
        rc = kern_broker_file_write_fd(ctx->sd_fd, pcm, bytes, &w);
        if (rc == 0 && w != bytes) rc = -5;
    }
    if (rc == 0) ctx->written_pcm_bytes += bytes;
    return rc;
}

static void build_wav_hdr(uint8_t hdr[44], uint32_t sample_rate, uint32_t pcm_bytes)
{
    memcpy(hdr + 0, "RIFF", 4);
    wr_le32(hdr + 4, 36U + pcm_bytes);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    wr_le32(hdr + 16, 16U);
    wr_le16(hdr + 20, 1U);  /* PCM */
    wr_le16(hdr + 22, 2U);  /* Stereo */
    wr_le32(hdr + 24, sample_rate);
    wr_le32(hdr + 28, sample_rate * 4U);
    wr_le16(hdr + 32, 4U);
    wr_le16(hdr + 34, 16U);
    memcpy(hdr + 36, "data", 4);
    wr_le32(hdr + 40, pcm_bytes);
}

static void fmt_db10(int32_t db10, char *out, size_t cap)
{
    if (db10 <= -900) {
        snprintf(out, cap, "-inf");
        return;
    }
    int32_t a = db10 < 0 ? -db10 : db10;
    snprintf(out, cap, "%s%d.%d", db10 < 0 ? "-" : "+", (int)(a / 10), (int)(a % 10));
}

static void refresh_browser(void)
{
    g_entry_count = 0U;
    g_browse_cur = 0U;
    g_browse_scr = 0U;
    lantern_dir_entry_t raw[AFX_MAX_ENTRIES];
    uint32_t n = 0U;
    int rc = 0;

    if (g_src_mode == AFX_SRC_SSD) {
        if (!kern_ssd_rtos_mounted()) {
            snprintf(g_msg, sizeof(g_msg), "USB SSD not mounted (press DISP to mount).");
            g_msg_col = LCOL_SAND;
            return;
        }
        rc = kern_exfat_list_root(raw, AFX_MAX_ENTRIES, &n);
    } else {
        rc = kern_broker_dir_list(g_cur_dir, raw, AFX_MAX_ENTRIES, &n);
    }
    if (rc != 0) {
        snprintf(g_msg, sizeof(g_msg), "Cannot list files (rc=%d)", rc);
        g_msg_col = LCOL_CRIMSON;
        return;
    }
    for (uint32_t i = 0; i < n && g_entry_count < AFX_MAX_ENTRIES; i++) {
        if (raw[i].is_dir || has_ext_ci(raw[i].name, ".WAV") || has_ext_ci(raw[i].name, ".BIN")) {
            g_entries[g_entry_count++] = raw[i];
        }
    }
    snprintf(g_msg, sizeof(g_msg), "%u audio/clip entries found.", (unsigned)g_entry_count);
    g_msg_col = LCOL_DIM_GRAY;
}

static void draw_ui(const char *busy_banner)
{
    const lantern_theme_t *th = g_svc->get_theme();
    g_svc->disp_clear(th->bg);
    g_svc->disp_fill_rect(0, 0, 720, 48, th->header_bg);
    g_svc->disp_fill_rect(0, 48, 720, 1, th->border);
    g_svc->disp_ui_text(22, 12, g_view == AFX_VIEW_BROWSE ? "AUDIO STUDIO" : "AUDIO DSP & MASTER",
                        LCOL_WHITE, LUI_FONT_LG);

    if (g_view == AFX_VIEW_BROWSE) {
        const char *src_lbl = g_src_mode == AFX_SRC_SD_DATA ? "SD \\DATA"
                            : g_src_mode == AFX_SRC_SD_DCIM ? "SD \\DCIM" : "USB SSD \\";
        g_svc->disp_ui_text_right(696, 15, src_lbl, th->accent, LUI_FONT_SM);
        g_svc->disp_ui_text(22, 58, "Select .WAV or S5RV .BIN clip (LEFT/RIGHT switches drive)",
                            th->fg_dim, LUI_FONT_SM);
        g_svc->disp_fill_rect(0, 84, 720, 1, th->border);

        if (g_entry_count == 0U) {
            g_svc->disp_ui_text(28, 130, "No .WAV or .BIN clips in this location.", th->fg_dim, LUI_FONT_SM);
        } else {
            if (g_browse_cur >= g_entry_count) g_browse_cur = g_entry_count - 1U;
            if (g_browse_cur < g_browse_scr) g_browse_scr = g_browse_cur;
            if (g_browse_cur >= g_browse_scr + AFX_VIS_ROWS)
                g_browse_scr = g_browse_cur - AFX_VIS_ROWS + 1U;
            int y = 94;
            for (uint32_t v = 0; v < AFX_VIS_ROWS && (g_browse_scr + v) < g_entry_count; v++) {
                uint32_t idx = g_browse_scr + v;
                bool sel = (idx == g_browse_cur);
                if (sel) {
                    g_svc->disp_fill_rect(18, y, 684, 40, th->sel_bg);
                    g_svc->disp_draw_rect(18, y, 684, 40, th->sel_border);
                    g_svc->disp_ui_icon(30, y + 15, LUI_ICON_PTR, LCOL_WHITE);
                }
                const lantern_dir_entry_t *e = &g_entries[idx];
                char line[72];
                snprintf(line, sizeof(line), "%s%s", e->is_dir ? "[DIR] " : "", e->name);
                g_svc->disp_ui_text(48, y + 9, line,
                                    sel ? th->sel_fg : (e->is_dir ? th->accent : th->fg), LUI_FONT_SM);
                char sz[24];
                if (e->is_dir) snprintf(sz, sizeof(sz), "Folder");
                else if (e->size >= 1048576ULL) snprintf(sz, sizeof(sz), "%u MB", (unsigned)(e->size / 1048576ULL));
                else snprintf(sz, sizeof(sz), "%u KB", (unsigned)((e->size + 1023ULL) / 1024ULL));
                g_svc->disp_ui_text_right(684, y + 9, sz, th->fg_dim, LUI_FONT_SM);
                y += 44;
            }
        }
    } else {
        g_svc->disp_ui_text_right(696, 15, g_sel_name, th->accent, LUI_FONT_SM);
        char meter_line[96];
        if (g_has_meter) {
            char pk[12], rms[12], lufs[12];
            fmt_db10(g_meter_res.peak_db_x10, pk, sizeof(pk));
            fmt_db10(g_meter_res.rms_db_x10, rms, sizeof(rms));
            fmt_db10(g_meter_res.lufs_x10, lufs, sizeof(lufs));
            snprintf(meter_line, sizeof(meter_line), "Peak: %s dBFS   RMS: %s dBFS   LUFS: %s",
                     pk, rms, lufs);
        } else {
            snprintf(meter_line, sizeof(meter_line), "Source: %s (%u Hz %uch) - press Analyze to meter",
                     g_media.is_s5rv ? "S5RV Audio" : "WAV PCM",
                     (unsigned)g_media.sample_rate, (unsigned)g_media.channels);
        }
        g_svc->disp_ui_text(22, 58, meter_line, g_has_meter ? th->ok : th->fg_dim, LUI_FONT_SM);
        g_svc->disp_fill_rect(0, 84, 720, 1, th->border);

        if (g_dsp_row < g_dsp_scr) g_dsp_scr = g_dsp_row;
        if (g_dsp_row >= g_dsp_scr + AFX_VIS_ROWS) g_dsp_scr = g_dsp_row - AFX_VIS_ROWS + 1U;

        static const char *const k_lbl[AFX_ROW_COUNT] = {
            "Noise Gate",
            "EQ Low (100 Hz)",
            "EQ Mid (1 kHz)",
            "EQ High (8 kHz)",
            "Compressor",
            "Normalizer",
            "Save Target",
            "Analyze Levels",
            "Process & Save _FX.WAV",
        };
        int y = 94;
        for (uint32_t v = 0; v < AFX_VIS_ROWS && (g_dsp_scr + v) < AFX_ROW_COUNT; v++) {
            uint32_t r = g_dsp_scr + v;
            bool sel = (r == g_dsp_row);
            if (sel) {
                g_svc->disp_fill_rect(18, y, 684, 40, th->sel_bg);
                g_svc->disp_draw_rect(18, y, 684, 40, th->sel_border);
                g_svc->disp_ui_icon(30, y + 15, LUI_ICON_PTR, LCOL_WHITE);
            }
            g_svc->disp_ui_text(48, y + 9, k_lbl[r],
                                (r == AFX_ROW_PROCESS) ? th->ok : (sel ? th->sel_fg : th->fg),
                                LUI_FONT_SM);
            char val[32] = {0};
            uint8_t vc = th->fg;
            switch (r) {
                case AFX_ROW_GATE:
                    snprintf(val, sizeof(val), "%s", kern_audio_gate_label(g_dsp_cfg.gate_mode));
                    vc = g_dsp_cfg.gate_mode ? th->ok : th->fg_dim;
                    break;
                case AFX_ROW_EQ_LO:
                    snprintf(val, sizeof(val), "%+d dB", (int)g_dsp_cfg.eq_lo_db);
                    vc = g_dsp_cfg.eq_lo_db ? th->ok : th->fg_dim;
                    break;
                case AFX_ROW_EQ_MID:
                    snprintf(val, sizeof(val), "%+d dB", (int)g_dsp_cfg.eq_mid_db);
                    vc = g_dsp_cfg.eq_mid_db ? th->ok : th->fg_dim;
                    break;
                case AFX_ROW_EQ_HI:
                    snprintf(val, sizeof(val), "%+d dB", (int)g_dsp_cfg.eq_hi_db);
                    vc = g_dsp_cfg.eq_hi_db ? th->ok : th->fg_dim;
                    break;
                case AFX_ROW_COMP:
                    snprintf(val, sizeof(val), "%s", kern_audio_comp_label(g_dsp_cfg.comp_mode));
                    vc = g_dsp_cfg.comp_mode ? th->ok : th->fg_dim;
                    break;
                case AFX_ROW_NORM:
                    snprintf(val, sizeof(val), "%s", kern_audio_norm_label(g_dsp_cfg.norm_mode));
                    vc = g_dsp_cfg.norm_mode ? th->ok : th->fg_dim;
                    break;
                case AFX_ROW_DEST:
                    snprintf(val, sizeof(val), "%s", g_save_to_ssd ? "USB SSD (\\)" : "SD Card (\\DATA)");
                    vc = g_save_to_ssd ? th->accent : th->fg;
                    break;
                case AFX_ROW_ANALYZE:
                    snprintf(val, sizeof(val), "SET (Peak / LUFS)");
                    vc = th->accent;
                    break;
                case AFX_ROW_PROCESS:
                    snprintf(val, sizeof(val), "SET (Render WAV)");
                    vc = th->ok;
                    break;
            }
            g_svc->disp_ui_text_right(684, y + 9, val, vc, LUI_FONT_SM);
            y += 44;
        }
    }

    g_svc->disp_fill_rect(0, 368, 720, 1, th->border);
    g_svc->disp_ui_text(22, 384, busy_banner ? busy_banner : g_msg,
                        busy_banner ? th->warn : g_msg_col, LUI_FONT_SM);

    g_svc->disp_fill_rect(0, 424, 720, 56, th->header_bg);
    g_svc->disp_fill_rect(0, 424, 720, 1, th->border);
    const char *help = g_view == AFX_VIEW_BROWSE
        ? "UP/DOWN Select   LEFT/RIGHT Drive   SET Open   DISP Mount SSD   Q Home"
        : "UP/DOWN Select   LEFT/RIGHT Adjust   SET Run   Q Back";
    g_svc->disp_ui_text(22, 444, help, th->fg_dim, LUI_FONT_SM);
    g_svc->disp_commit();
}

static void run_analyze(void)
{
    draw_ui("Analyzing Peak / RMS / ITU-R BS.1770 LUFS...");
    kern_audio_meter_t ms;
    kern_audio_meter_init(&ms);
    uint64_t frames = 0ULL;
    int rc = stream_media_pcm(meter_sink, &ms, &frames);
    if (rc != 0 || frames == 0ULL) {
        snprintf(g_msg, sizeof(g_msg), "Analysis failed (rc=%d, frames=%u).", rc, (unsigned)frames);
        g_msg_col = LCOL_CRIMSON;
        return;
    }
    kern_audio_meter_finish(&ms);
    g_meter_res = ms;
    g_has_meter = true;
    char pk[12], lufs[12];
    fmt_db10(g_meter_res.peak_db_x10, pk, sizeof(pk));
    fmt_db10(g_meter_res.lufs_x10, lufs, sizeof(lufs));
    snprintf(g_msg, sizeof(g_msg), "Measured %u.%us: Peak %s dB, LUFS %s",
             (unsigned)(frames / g_media.sample_rate), (unsigned)(((frames % g_media.sample_rate) * 10ULL) / g_media.sample_rate),
             pk, lufs);
    g_msg_col = LCOL_MINT;
}

static void make_fx_out_name(char *stem_wav, size_t cap)
{
    const char *dot = strrchr(g_sel_name, '.');
    char stem[44];
    size_t slen = dot ? (size_t)(dot - g_sel_name) : strlen(g_sel_name);
    if (slen >= sizeof(stem)) slen = sizeof(stem) - 1U;
    memcpy(stem, g_sel_name, slen);
    stem[slen] = '\0';
    snprintf(stem_wav, cap, "%s_FX.WAV", stem);
}

static void run_process_and_save(void)
{
    g_dsp_cfg.enabled = 1U;

    /* Pass 1: if Peak or LUFS Normalizer is active, compute exact offline gain
     * after running Gate + EQ + Compressor on a metering pass! */
    uint64_t est_frames = 0;
    int32_t fixed_gain_q12 = 4096;
    if (g_dsp_cfg.norm_mode != LAUD_NORM_OFF) {
        draw_ui("Pass 1/2: Metering post-FX Peak & LUFS for exact normalization...");
        kern_audio_dsp_cfg_t p1_cfg = g_dsp_cfg;
        p1_cfg.norm_mode = LAUD_NORM_OFF;
        kern_audio_dsp_t p1_dsp;
        kern_audio_dsp_init(&p1_dsp, &p1_cfg, g_media.sample_rate ? g_media.sample_rate : 48000U, 4096);
        kern_audio_meter_t p1_ms;
        kern_audio_meter_init(&p1_ms);

        /* Re-use sink struct without writing */
        afx_write_ctx_t p1_ctx;
        memset(&p1_ctx, 0, sizeof(p1_ctx));
        p1_ctx.dsp = &p1_dsp;
        p1_ctx.post_meter = &p1_ms;

        p1_ctx.sd_fd = -1;
        if (stream_media_pcm(process_write_sink, &p1_ctx, &est_frames) || !est_frames) {
            snprintf(g_msg, sizeof(g_msg), "Cannot meter source audio.");
            g_msg_col = LCOL_CRIMSON;
            return;
        }
        kern_audio_meter_finish(&p1_ms);
        fixed_gain_q12 = kern_audio_compute_norm_gain_q12(&p1_ms, g_dsp_cfg.norm_mode);
    }

    char out_name[64];
    make_fx_out_name(out_name, sizeof(out_name));
    char sd_out_path[128] = {0};

    bool to_ssd = (g_save_to_ssd != 0U);
    if (to_ssd && !kern_ssd_rtos_mounted()) {
        snprintf(g_msg, sizeof(g_msg), "USB SSD not mounted - switch Save Target or mount SSD.");
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    if ((!est_frames && stream_media_pcm(NULL, NULL, &est_frames)) ||
        !est_frames || est_frames > (UINT32_MAX - 36U)/4U) {
        snprintf(g_msg, sizeof(g_msg), "Invalid audio or WAV exceeds 4 GiB.");
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    draw_ui("Pass 2/2: Rendering processed _FX.WAV...");
    uint8_t wav_hdr[44];
    build_wav_hdr(wav_hdr, g_media.sample_rate ? g_media.sample_rate : 48000U,
                  (uint32_t)(est_frames * 4ULL));

    int sd_fd = -1;
    /* Both targets use the same bounded, collision-free output names.
     * Creating a new derivative must never truncate the selected WAV. */
    char original[64];
    snprintf(original, sizeof(original), "%s", out_name);
    int orc = -17;
    for (unsigned n = 1; n <= 99; ++n) {
        if (n > 1 || strlen(original) > 15U)
            snprintf(out_name, sizeof(out_name), "%.6s_FX%02u.WAV", original, n);
        if (to_ssd) {
            orc = kern_exfat_open_file(out_name);
            if (orc != -17) break;
        } else {
            snprintf(sd_out_path, sizeof(sd_out_path), "\\DATA\\%s", out_name);
            bool exists = false;
            orc = kern_broker_file_has_size(sd_out_path, 0, &exists);
            if (orc || !exists) break;
            orc = -17;
        }
    }
    if (orc) {
        snprintf(g_msg, sizeof(g_msg), "Cannot create audio output (rc=%d).", orc);
        g_msg_col = LCOL_CRIMSON;
        return;
    }
    if (to_ssd) {
        if (kern_exfat_write(wav_hdr, sizeof(wav_hdr)) != 0) {
            (void)kern_exfat_close_clip();
            snprintf(g_msg, sizeof(g_msg), "SSD WAV header write failed.");
            g_msg_col = LCOL_CRIMSON;
            return;
        }
    } else {
        snprintf(sd_out_path, sizeof(sd_out_path), "\\DATA\\%s", out_name);
        sd_fd = kern_broker_file_open(sd_out_path, LANTERN_FMODE_WRITE, NULL, 0);
        if (sd_fd < 1) {
            snprintf(g_msg, sizeof(g_msg), "Cannot create %s on SD (rc=%d).", sd_out_path, sd_fd);
            g_msg_col = LCOL_CRIMSON;
            return;
        }
        size_t w = 0U;
        if (kern_broker_file_write_fd(sd_fd, wav_hdr, sizeof(wav_hdr), &w) != 0 || w != 44U) {
            (void)kern_broker_file_close(sd_fd);
            snprintf(g_msg, sizeof(g_msg), "SD WAV header write failed.");
            g_msg_col = LCOL_CRIMSON;
            return;
        }
    }

    kern_audio_dsp_t dsp;
    kern_audio_dsp_init(&dsp, &g_dsp_cfg, g_media.sample_rate ? g_media.sample_rate : 48000U, fixed_gain_q12);
    kern_audio_meter_t post_ms;
    kern_audio_meter_init(&post_ms);

    afx_write_ctx_t wctx;
    wctx.dsp               = &dsp;
    wctx.post_meter        = &post_ms;
    wctx.to_ssd            = to_ssd;
    wctx.sd_fd             = sd_fd;
    wctx.written_pcm_bytes = 0ULL;

    uint64_t out_frames = 0ULL;
    int prc = stream_media_pcm(process_write_sink, &wctx, &out_frames);

    if (!prc && (out_frames != est_frames || wctx.written_pcm_bytes != est_frames * 4ULL)) prc = -5;
    if (to_ssd) {
        if (prc) kern_exfat_fail_raw(prc);
        int crc = kern_exfat_close_clip();
        if (!prc) prc = crc;
    } else {
        if (!prc) prc = kern_broker_file_sync(sd_fd);
        int crc = kern_broker_file_close(sd_fd);
        if (!prc) prc = crc;
    }

    if (prc != 0) {
        snprintf(g_msg, sizeof(g_msg), "Processing failed (rc=%d).", prc);
        g_msg_col = LCOL_CRIMSON;
        return;
    }

    kern_audio_meter_finish(&post_ms);
    g_meter_res = post_ms;
    g_has_meter = true;
    char pk[12], lufs[12];
    fmt_db10(g_meter_res.peak_db_x10, pk, sizeof(pk));
    fmt_db10(g_meter_res.lufs_x10, lufs, sizeof(lufs));
    snprintf(g_msg, sizeof(g_msg), "Saved %s (%s): Pk %s, LUFS %s",
             out_name, to_ssd ? "SSD" : "SD", pk, lufs);
    g_msg_col = LCOL_MINT;
    lantern_log_printf("AUDIOFX: %s\n", g_msg);
}

static int afx_start(const lantern_svc_table_t *svc)
{
    g_svc = svc;
    g_svc->disp_acquire(NULL, NULL);
    g_status = MOD_RUNNING;
    g_view = AFX_VIEW_BROWSE;

    /* Seed DSP controls from current persistent Audio DSP settings */
    const lantern_settings_t *cfg = g_svc->get_settings();
    memset(&g_dsp_cfg, 0, sizeof(g_dsp_cfg));
    g_dsp_cfg.enabled    = 1U;
    g_dsp_cfg.gate_mode  = cfg->raw_aud_gate;
    g_dsp_cfg.eq_lo_db   = cfg->raw_aud_eq_lo;
    g_dsp_cfg.eq_mid_db  = cfg->raw_aud_eq_mid;
    g_dsp_cfg.eq_hi_db   = cfg->raw_aud_eq_hi;
    g_dsp_cfg.comp_mode  = cfg->raw_aud_comp;
    g_dsp_cfg.norm_mode  = cfg->raw_aud_norm;
    g_save_to_ssd        = kern_ssd_rtos_mounted() ? 1U : 0U;

    refresh_browser();
    draw_ui(NULL);
    return 0;
}

static int8_t step_eq_db(int8_t cur, int delta)
{
    int v = (int)cur + delta * 2;
    if (v < -6) v = 6;
    if (v > 6)  v = -6;
    return (int8_t)v;
}

static bool afx_tick(void)
{
    lantern_input_ev_t ev;
    bool dirty = false;
    while (g_svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        unsigned btn = ev.btn;
        dirty = true;

        if (g_view == AFX_VIEW_BROWSE) {
            if (btn == LBTN_Q) {
                g_status = MOD_IDLE;
                return false;
            }
            if (btn == LBTN_LEFT || btn == LBTN_RIGHT) {
                if (btn == LBTN_RIGHT) g_src_mode = (g_src_mode + 1U) % AFX_SRC_COUNT;
                else                   g_src_mode = (g_src_mode + AFX_SRC_COUNT - 1U) % AFX_SRC_COUNT;
                if (g_src_mode == AFX_SRC_SD_DATA) snprintf(g_cur_dir, sizeof(g_cur_dir), "\\DATA");
                else if (g_src_mode == AFX_SRC_SD_DCIM) snprintf(g_cur_dir, sizeof(g_cur_dir), "\\DCIM");
                refresh_browser();
            } else if (btn == LBTN_UP && g_entry_count > 0U) {
                g_browse_cur = (g_browse_cur == 0U) ? (g_entry_count - 1U) : (g_browse_cur - 1U);
            } else if (btn == LBTN_DOWN && g_entry_count > 0U) {
                g_browse_cur = (g_browse_cur + 1U) % g_entry_count;
            } else if (btn == LBTN_DISP) {
                if (!kern_ssd_rtos_mounted()) {
                    char err[64] = {0};
                    if (kern_ssd_rtos_mount(err, sizeof(err)) == 0) {
                        g_src_mode = AFX_SRC_SSD;
                        refresh_browser();
                    } else {
                        snprintf(g_msg, sizeof(g_msg), "SSD mount failed: %s", err[0] ? err : "check cable");
                        g_msg_col = LCOL_CRIMSON;
                    }
                }
            } else if ((btn == LBTN_SET || btn == LBTN_JOY_PRESS) && g_entry_count > 0U) {
                const lantern_dir_entry_t *e = &g_entries[g_browse_cur];
                if (e->is_dir && g_src_mode != AFX_SRC_SSD) {
                    size_t len = strlen(g_cur_dir);
                    char sub[128];
                    snprintf(sub, sizeof(sub), "%s%s%s", g_cur_dir,
                             (len > 0U && g_cur_dir[len - 1U] == '\\') ? "" : "\\", e->name);
                    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", sub);
                    refresh_browser();
                } else if (!e->is_dir) {
                    snprintf(g_sel_name, sizeof(g_sel_name), "%s", e->name);
                    g_sel_on_ssd = (g_src_mode == AFX_SRC_SSD);
                    g_sel_size   = e->size;
                    if (!g_sel_on_ssd) {
                        size_t len = strlen(g_cur_dir);
                        snprintf(g_sel_path, sizeof(g_sel_path), "%s%s%s", g_cur_dir,
                                 (len > 0U && g_cur_dir[len - 1U] == '\\') ? "" : "\\", e->name);
                    }
                    if (probe_selected_media()) {
                        g_view = AFX_VIEW_DSP;
                        g_dsp_row = 0U;
                        g_dsp_scr = 0U;
                    }
                }
            }
        } else {
            if (btn == LBTN_Q) {
                g_view = AFX_VIEW_BROWSE;
                draw_ui(NULL);
                return true;
            }
            if (btn == LBTN_UP) {
                g_dsp_row = (g_dsp_row == 0U) ? (AFX_ROW_COUNT - 1U) : (g_dsp_row - 1U);
            } else if (btn == LBTN_DOWN) {
                g_dsp_row = (g_dsp_row + 1U) % AFX_ROW_COUNT;
            } else if (btn == LBTN_LEFT || btn == LBTN_RIGHT) {
                int dir = (btn == LBTN_RIGHT) ? 1 : -1;
                switch (g_dsp_row) {
                    case AFX_ROW_GATE:
                        g_dsp_cfg.gate_mode = (uint8_t)((g_dsp_cfg.gate_mode + LAUD_GATE_COUNT + dir) % LAUD_GATE_COUNT);
                        break;
                    case AFX_ROW_EQ_LO:
                        g_dsp_cfg.eq_lo_db = step_eq_db(g_dsp_cfg.eq_lo_db, dir);
                        break;
                    case AFX_ROW_EQ_MID:
                        g_dsp_cfg.eq_mid_db = step_eq_db(g_dsp_cfg.eq_mid_db, dir);
                        break;
                    case AFX_ROW_EQ_HI:
                        g_dsp_cfg.eq_hi_db = step_eq_db(g_dsp_cfg.eq_hi_db, dir);
                        break;
                    case AFX_ROW_COMP:
                        g_dsp_cfg.comp_mode = (uint8_t)((g_dsp_cfg.comp_mode + LAUD_COMP_COUNT + dir) % LAUD_COMP_COUNT);
                        break;
                    case AFX_ROW_NORM:
                        g_dsp_cfg.norm_mode = (uint8_t)((g_dsp_cfg.norm_mode + LAUD_NORM_COUNT + dir) % LAUD_NORM_COUNT);
                        break;
                    case AFX_ROW_DEST:
                        g_save_to_ssd ^= 1U;
                        break;
                    default:
                        break;
                }
            } else if (btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
                if (g_dsp_row == AFX_ROW_ANALYZE) {
                    run_analyze();
                } else if (g_dsp_row == AFX_ROW_PROCESS) {
                    run_process_and_save();
                } else if (g_dsp_row == AFX_ROW_DEST) {
                    g_save_to_ssd ^= 1U;
                }
            }
        }
    }

    if (dirty) draw_ui(NULL);
    return true;
}

static int afx_request_stop(void)
{
    g_status = MOD_IDLE;
    return 0;
}

static mod_status_t afx_get_status(void) { return g_status; }
static const char  *afx_get_summary(void) { return "Standalone Audio DSP"; }

static void afx_release(void)
{
    if (g_svc) g_svc->disp_release();
    g_status = MOD_IDLE;
}

const lantern_module_t g_mod_audio_fx = {
    .id            = 9U,
    .name          = "Audio Studio",
    .category      = LANTERN_MOD_CAT_RESEARCH,
    .min_abi_major = 0U,
    .min_abi_minor = 1U,
    .svc_mask      = LANTERN_SVC_DISP | LANTERN_SVC_INPUT |
                     LANTERN_SVC_FILE_READ | LANTERN_SVC_FILE_WRITE | LANTERN_SVC_SETTINGS,
    .start         = afx_start,
    .tick          = afx_tick,
    .request_stop  = afx_request_stop,
    .get_status    = afx_get_status,
    .get_summary   = afx_get_summary,
    .release       = afx_release,
};
