/*
 * Lumix Lightbulb OS — SSD Recording Module (modules/mod_ssd.c)
 *
 * Dedicated Home menu for USB-C SSD storage and standard movie (MOV / MP4)
 * recording:
 *   - Mount / Unmount USB SSD (RTOS DWC3 + xHCI + SCSI BOT + exFAT)
 *   - Movie Mirror (SD + SSD): read-only broker mirrors one SD take to SSD
 *   - Direct Movie (SSD Only): temporary, reversible RTOS DFS hook writes a
 *     stock MOV / MP4 take straight to the USB SSD without SD movie writes
 *   - SSD 3-Frame Test, USB Host Trace, Slot 2 Probe
 *
 * Only AF-ON passthrough keeps an armed take alive. Returning Home disarms
 * cleanly and relinquishes the shared frame pool.
 */
#include "lantern_internal.h"
#include "lb_ssd.h"
#include <stdio.h>
#include <string.h>

extern int kern_inst_probe_sdd1(char *detail, size_t cap);
static const lantern_svc_table_t *svc;
static mod_status_t state;
enum { MOUNT, MIRROR, DIRECT, TEST, TRACE, PROBE, HOME, ROWS };
enum { VIEW_MENU, VIEW_MIRROR, VIEW_DIRECT };
static unsigned row, view, cursor = 16;
static bool tracing, named, manual_edit, resumed, was_active;
static char name[22] = "100_PANA/P1000001.MOV";
static char message[96], last_status[96];
static uint32_t last_draw;

static void draw(void)
{
    const lantern_theme_t *t = svc->get_theme();
    const lantern_settings_t *cfg = svc->get_settings();
    bool mounted = kern_ssd_rtos_mounted();
    bool mirror_on = kern_movie_active() && !kern_movie_direct_active();
    bool direct_on = kern_movie_direct_active();
    char drive[40];
    kern_ssd_status_str(drive, sizeof(drive));

    svc->disp_clear(t->bg);
    svc->disp_fill_rect(0, 0, 720, 48, t->header_bg);
    svc->disp_fill_rect(0, 48, 720, 1, t->border);
    const char *title = (view == VIEW_MIRROR) ? "MOVIE MIRROR"
                      : (view == VIEW_DIRECT) ? "DIRECT MOVIE (SSD)"
                                              : "SSD RECORDING";
    svc->disp_ui_text(22, 12, title, t->fg, LUI_FONT_LG);
    svc->disp_ui_text_right(696, 15, drive, mounted ? t->ok : t->fg_dim, LUI_FONT_SM);

    if (view == VIEW_MIRROR) {
        svc->disp_ui_text(22, 64,
                          manual_edit ? "Manual SD movie in DCIM (SD + SSD mirror)"
                                      : "Auto-Detect SD movie (or press arrows for manual)",
                          t->fg_dim, LUI_FONT_SM);
        svc->disp_ui_text_right(696, 64, mirror_on ? "ARMED" : (manual_edit ? "MANUAL (SET)" : "AUTO (SET)"),
                                mirror_on ? t->ok : t->warn, LUI_FONT_SM);
        for (unsigned i = 0; i < 21; ++i) {
            char c[2] = { name[i], 0 };
            bool on = !mirror_on && manual_edit && (i == cursor || (cursor == 18 && i > 18));
            int x = 26 + 30 * (int)i;
            if (on) {
                svc->disp_fill_rect(x - 5, 102, 29, 38, t->sel_bg);
                svc->disp_draw_rect(x - 5, 102, 29, 38, t->sel_border);
            }
            svc->disp_ui_text(x, 108, c, on ? t->sel_fg : (manual_edit ? t->fg : t->fg_dim), LUI_FONT_LG);
        }
        char instructions[80];
        snprintf(instructions, sizeof(instructions), "1. Press SET to arm, then %s to return to camera.",
                 kern_toggle_hotkey_short_label(cfg->toggle_hotkey));
        svc->disp_ui_text(22, 182, instructions, t->fg, LUI_FONT_SM);
        svc->disp_ui_text(22, 218, "2. Record any movie on SD, stop, then return here.", t->fg, LUI_FONT_SM);
        svc->disp_ui_text(22, 254, "Keep both drives connected until SSD saved.", t->fg, LUI_FONT_SM);
        svc->disp_ui_text(22, 290, "Original stays on SD; copy starts after REC stops.", t->fg_dim, LUI_FONT_SM);
    } else if (view == VIEW_DIRECT) {
        svc->disp_fill_rect(20, 70, 680, 52, t->sel_bg);
        svc->disp_draw_rect(20, 70, 680, 52, t->sel_border);
        svc->disp_ui_text(38, 84, "Direct SSD Movie Sink", t->sel_fg, LUI_FONT_LG);
        svc->disp_ui_text_right(680, 87,
                                kern_movie_direct_recording() ? "RECORDING" : (direct_on ? "ARMED" : "IDLE"),
                                kern_movie_direct_recording() ? t->err : (direct_on ? t->ok : t->fg_dim),
                                LUI_FONT_SM);

        char instructions[88];
        snprintf(instructions, sizeof(instructions), "1. %s (or Q -> Home) to return to Live View.",
                 kern_toggle_hotkey_short_label(cfg->toggle_hotkey));
        svc->disp_ui_text(22, 152, instructions, t->fg, LUI_FONT_SM);
        svc->disp_ui_text(22, 188, "2. Press camera REC to write MOV / MP4 straight to SSD.", t->fg, LUI_FONT_SM);
        svc->disp_ui_text(22, 224, "3. Stays armed for multiple takes (green dot on Live View).", t->fg, LUI_FONT_SM);
        svc->disp_ui_text(22, 266, "Keep SD card inserted for metadata. Unmount SSD before unplug.", t->fg_dim, LUI_FONT_SM);
        svc->disp_ui_text(22, 298, "2 MiB DMA staging active for HEVC, All-I 400/800M & 48p.", t->fg_dim, LUI_FONT_SM);
    } else {
        const char *labels[ROWS] = {
            mounted ? "Unmount USB SSD" : "Mount USB SSD",
            "Movie Mirror",
            "Direct Movie",
            "SSD 3-Frame Test",
            "USB Host Trace",
            "Slot 2 Probe",
            "Home"
        };
        for (unsigned i = 0; i < ROWS; ++i) {
            int y = 60 + 44 * (int)i;
            bool sel = (row == i);
            uint8_t fg = sel ? t->sel_fg : t->fg;
            if (sel) {
                svc->disp_fill_rect(20, y, 680, 40, t->sel_bg);
                svc->disp_draw_rect(20, y, 680, 40, t->sel_border);
                svc->disp_ui_icon(34, y + 15, LUI_ICON_PTR, LCOL_WHITE);
            }
            svc->disp_ui_text(52, y + 8, labels[i], fg, LUI_FONT_LG);
            if (i == MOUNT) {
                svc->disp_ui_text_right(680, y + 11, mounted ? "Mounted" : "Disconnected",
                                        mounted ? t->ok : t->fg_dim, LUI_FONT_SM);
            } else if (i == MIRROR) {
                svc->disp_ui_text_right(680, y + 11, mirror_on ? "ARMED (SD + SSD)" : "SD + SSD",
                                        mirror_on ? t->ok : t->fg_dim, LUI_FONT_SM);
            } else if (i == DIRECT) {
                svc->disp_ui_text_right(680, y + 11,
                                        direct_on ? "ARMED (SSD Only)" : (mounted ? "SSD Only" : "Auto-Mount + Arm"),
                                        direct_on ? t->ok : (mounted ? t->fg : t->fg_dim), LUI_FONT_SM);
            }
        }
    }

    const char *status = message;
    if (view == VIEW_MIRROR && !message[0]) {
        status = (mirror_on || was_active) ? kern_movie_status()
               : (manual_edit ? "Confirm folder, filename and extension, then SET."
                              : "Press SET for Auto-Detect, or arrows to edit filename.");
    } else if (view == VIEW_DIRECT && !message[0]) {
        status = direct_on ? kern_movie_direct_status() : "Press SET to arm Direct SSD movie recording.";
    }
    snprintf(last_status, sizeof(last_status), "%s", status);
    svc->disp_fill_rect(0, 368, 720, 1, t->border);
    svc->disp_ui_text(22, 384, last_status,
                      (strstr(last_status, "saved") || strstr(last_status, "Saved") ||
                       strstr(last_status, "ARMED") || strstr(last_status, "armed"))
                          ? t->ok : (strstr(last_status, "failed") || strstr(last_status, "Cannot")) ? t->err : t->fg,
                      LUI_FONT_SM);

    svc->disp_fill_rect(0, 424, 720, 56, t->header_bg);
    svc->disp_fill_rect(0, 424, 720, 1, t->border);
    const char *help = tracing ? "SET / Q  Stop trace"
        : (view == VIEW_MENU)   ? "UP/DOWN  Select     SET  Open     Q  Home"
        : (view == VIEW_DIRECT) ? (direct_on ? "SET  Disarm     Q  Keep Armed & Back" : "SET  Arm Direct SSD     Q  Back")
        : (mirror_on            ? "Q  Cancel & Back"
                                : "SET  Arm Auto     LEFT/RIGHT/UP/DOWN  Manual Name     Q  Back");
    svc->disp_ui_text(22, 444, help, t->fg_dim, LUI_FONT_SM);
    svc->disp_commit();
    last_draw = svc->time_ms();
}

static int start(const lantern_svc_table_t *s)
{
    svc = s;
    svc->disp_acquire(NULL, NULL);
    state = MOD_RUNNING;
    if (!resumed) {
        row = kern_ssd_rtos_mounted() ? MIRROR : MOUNT;
        message[0] = 0;
        view = VIEW_MENU;
    }
    resumed = false;
    draw();
    return 0;
}

static void edit_mirror(unsigned btn)
{
    message[0] = 0;
    if (btn == LBTN_SET || btn == LBTN_JOY_PRESS) {
        if (!kern_ssd_rtos_mounted()) {
            snprintf(message, sizeof(message), "Mounting SSD...");
            draw();
            if (kern_ssd_rtos_mount(message, sizeof(message)) != 0) return;
            message[0] = 0;
        }
        int rc = manual_edit ? kern_movie_arm(name) : kern_movie_arm_auto();
        if (!rc) was_active = true;
        else snprintf(message, sizeof(message), "%s",
                      rc == -17 ? "Name already used. Select the next file." :
                      rc == -19 ? "Mount USB SSD first." :
                      rc == -16 ? "Disarm Direct Movie first." :
                                  "Cannot arm. Check the name and SSD.");
        return;
    }
    if (btn == LBTN_LEFT || btn == LBTN_RIGHT) {
        manual_edit = true;
        do cursor = (cursor + (btn == LBTN_RIGHT ? 1U : 18U)) % 19U;
        while (cursor == 8 || cursor == 17);
    } else if (btn == LBTN_UP || btn == LBTN_DOWN) {
        manual_edit = true;
        if (cursor == 18) memcpy(name + 18, name[19] == 'O' ? "MP4" : "MOV", 3);
        else {
            const char *chars = (cursor < 3 || cursor >= 13) ? "0123456789"
                                                             : "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_";
            const char *at = strchr(chars, name[cursor]);
            if (!at) return;
            unsigned len = (unsigned)strlen(chars);
            name[cursor] = chars[((unsigned)(at - chars) + (btn == LBTN_UP ? 1U : len - 1U)) % len];
        }
        named = true;
        was_active = false;
    }
}

static void select_row(void)
{
    message[0] = 0;
    switch (row) {
    case MOUNT:
        if (kern_ssd_rtos_mounted()) {
            int rc = kern_ssd_rtos_unmount();
            snprintf(message, sizeof(message), "%s",
                     rc == -16 ? "Cannot unmount while SSD recording is active." :
                     rc ? "SSD close failed" : "USB SSD unmounted safely");
        } else {
            snprintf(message, sizeof(message), "Mounting SSD...");
            draw();
            if (!kern_ssd_rtos_mount(message, sizeof(message))) row = DIRECT;
        }
        break;
    case MIRROR:
        view = VIEW_MIRROR;
        was_active = false;
        manual_edit = false;
        if (!kern_movie_active()) {
            if (!named) named = kern_movie_hint(name);
            if (named) kern_movie_skip_existing(name);
        }
        break;
    case DIRECT:
        if (!kern_ssd_rtos_mounted()) {
            snprintf(message, sizeof(message), "Mounting SSD...");
            draw();
            if (kern_ssd_rtos_mount(message, sizeof(message)) != 0) break;
            message[0] = 0;
        }
        view = VIEW_DIRECT;
        if (!kern_movie_direct_active()) {
            int rc = kern_movie_direct_arm();
            if (rc) snprintf(message, sizeof(message), "%s", kern_movie_direct_status());
        }
        break;
    case TEST:
        snprintf(message, sizeof(message), "Writing three RAW frames...");
        draw();
        (void)kern_ssd_test_clip(message, sizeof(message));
        break;
    case TRACE:
        kern_ssd_trace_begin();
        tracing = !kern_ssd_trace_poll(false, message, sizeof(message));
        break;
    case PROBE:
        if (kern_ssd_rtos_mounted()) snprintf(message, sizeof(message), "Unmount the SSD before probing Slot 2.");
        else (void)kern_inst_probe_sdd1(message, sizeof(message));
        break;
    case HOME:
        state = MOD_IDLE;
        break;
    }
}

static bool tick(void)
{
    lantern_input_ev_t ev;
    bool dirty = false;
    while (svc->input_poll(&ev)) {
        if (!ev.pressed) continue;
        unsigned btn = ev.btn;
        bool back = (btn == LBTN_Q || btn == LBTN_PLAY || btn == LBTN_DISP);
        bool set  = (btn == LBTN_SET || btn == LBTN_JOY_PRESS);
        if (tracing) {
            if (back || set) {
                kern_ssd_trace_poll(true, message, sizeof(message));
                tracing = false;
                dirty = true;
                break;
            }
            continue;
        }
        if (back) {
            if (view == VIEW_MENU) { state = MOD_IDLE; return false; }
            /* Back from Mirror cancels Mirror; Back from Direct keeps Direct Movie armed! */
            if (view == VIEW_MIRROR) kern_movie_mirror_cancel();
            view = VIEW_MENU;
            message[0] = 0;
            dirty = true;
            break;
        }
        if (view == VIEW_MIRROR) {
            if (kern_movie_active()) continue;
            edit_mirror(btn);
        } else if (view == VIEW_DIRECT) {
            if (set) {
                message[0] = 0;
                if (kern_movie_direct_active()) {
                    if (kern_movie_direct_recording()) {
                        snprintf(message, sizeof(message), "Cannot disarm while recording.");
                    } else {
                        kern_movie_direct_disarm();
                        snprintf(message, sizeof(message), "Direct SSD disarmed.");
                    }
                } else {
                    int rc = kern_movie_direct_arm();
                    if (rc) snprintf(message, sizeof(message), "%s", kern_movie_direct_status());
                }
            } else {
                continue;
            }
        } else if (btn == LBTN_UP || btn == LBTN_DOWN) {
            row = (row + (btn == LBTN_UP ? ROWS - 1U : 1U)) % ROWS;
            message[0] = 0;
        } else if (set) {
            select_row();
        } else {
            continue;
        }
        dirty = true;
        if (set) break;
    }
    if (state != MOD_RUNNING) return false;
    if (tracing) {
        tracing = !kern_ssd_trace_poll(false, message, sizeof(message));
        dirty |= (strcmp(message, last_status) != 0);
    }
    if (view == VIEW_MIRROR && was_active && svc->time_ms() - last_draw >= 250U) {
        dirty |= (strcmp(kern_movie_status(), last_status) != 0);
        if (!kern_movie_active()) {
            snprintf(message, sizeof(message), "%s", kern_movie_status());
            was_active = false;
            dirty = true;
        }
    }
    if (view == VIEW_DIRECT && svc->time_ms() - last_draw >= 250U) {
        const char *st = kern_movie_direct_status();
        if (st && strcmp(st, last_status) != 0) dirty = true;
    }
    if (dirty) draw();
    return true;
}

static int stop(void)
{
    if (tracing) kern_ssd_trace_poll(true, message, sizeof(message));
    tracing = false;
    resumed = !kern_os_is_visible();
    /* Keep Direct Movie persistently armed across Home / Live View; only cancel Mirror on menu exit. */
    if (!resumed) kern_movie_mirror_cancel();
    state = MOD_IDLE;
    return 0;
}

static void release(void)
{
    svc->disp_release();
    svc = NULL;
}

static mod_status_t status(void) { return state; }
static const char *summary(void) { return "USB SSD, Movie Mirror & Direct Movie"; }
const lantern_module_t g_mod_ssd = {
    .id = 7, .name = "SSD Recording", .category = LANTERN_MOD_CAT_STORAGE,
    .min_abi_major = 0, .min_abi_minor = 14,
    .svc_mask = LANTERN_SVC_DISP | LANTERN_SVC_INPUT | LANTERN_SVC_FILE_WRITE | LANTERN_SVC_CAPTURE,
    .start = start, .tick = tick, .request_stop = stop, .get_status = status, .get_summary = summary, .release = release
};
