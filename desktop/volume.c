/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * volume.c - System volume
 *
 * Sets the speaker's master volume, which scales the volume of each program
 * and of the system sounds, from a panel at an icon in the Deskbar's tray.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "volume.h"
#include "audio_controls.h"
#include "speaker.h"
#include "tiku_dialog.h"
#include "tiku_iconpaint.h"
#include "tiku_icons.h"
#include "tiku_posix.h"
#include "tiku_text_layout_paint.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include "tiku_work.h"
#include "volume_icons.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define VOL_FILE "/data/ts/volume"
#define VOL_TEXT 16             /* of that file: the volume, and 1 for a mute */
#define VOL_LOOK_US 1000000     /* between two readings of the speaker's */
#define VOL_REST_US 1000000     /* a volume that stays this long is saved */
#define VOL_AGAIN 30            /* a mute of volume 0 ends with this one */
#define VOL_LOW 50              /* the icon has one wave below it */
#define VOL_PAD 8
#define VOL_H 44                /* of the button and the track */
#define VOL_TRACK_W 200
#define VOL_ICON 24

enum { VOL_MUTE = 1 };

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static struct {
    int percent;                /* the user's, kept through a mute */
    int muted;
    int present;                /* the speaker has a master volume */
    int unsaved;
    int64_t looked;
    int64_t rests;              /* since when, or 0 for from the next turn on */
} vol = {.percent = 100};

/* Allocated while the panel is open, NULL while it is closed. */
static struct {
    tiku_window_t *window;
    tiku_dialog_t dialog;
    tiku_slider_t slider;
    tiku_rect_t track, number;
} *panel;

/*---------------------------------------------------------------------------*/
/* THE VOLUME                                                                */
/*---------------------------------------------------------------------------*/

/** @brief What the speaker is given. */
static int level(void) { return vol.muted ? 0 : vol.percent; }

static void show(void)
{
    if (!panel) return;
    if (!panel->slider.tracking) (void)tiku_slider_set(&panel->slider, level());
    tiku_trk_builtin_damage(panel->window, tiku_window_content(panel->window));
}

/** @brief The volume is another now: show it, and save it when it rests. */
static void changed(void)
{
    vol.unsaved = 1;
    vol.rests = 0;
    show();
}

void surface_volume_set(int percent)
{
    vol.percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    vol.muted = 0;
    (void)surface_speaker_set_master((unsigned)level());
    changed();
}

void surface_volume_mute(int on)
{
    vol.muted = on != 0;
    if (!on && vol.percent == 0) vol.percent = VOL_AGAIN;
    (void)surface_speaker_set_master((unsigned)level());
    changed();
}

/** @brief Read the speaker's, which the shell or a program may have set. */
static void look(void)
{
    int says = surface_speaker_master();

    vol.present = says >= 0;
    if (says < 0 || says == level()) return;
    vol.muted = says == 0;
    if (says > 0) vol.percent = says;
    changed();
}

static void save_run(void *ctx)
{
    const char *text = ctx;
    int fd = tiku_posix_open(VOL_FILE, O_WRONLY | O_CREAT | O_TRUNC);

    if (fd < 0) return;
    (void)tiku_posix_write(fd, text, strlen(text));
    (void)tiku_posix_close(fd);
}

/** @brief Write the volume on a worker, since the write waits for flash. */
static void save(void)
{
    tiku_work_job_t work = {save_run, NULL, free, malloc(VOL_TEXT), "volume"};

    if (!work.ctx) return;
    snprintf(work.ctx, VOL_TEXT, "%d %d\n", vol.percent, vol.muted);
    if (tiku_work_post(&work) != 0) free(work.ctx);
    else vol.unsaved = 0;
}

void surface_volume_load(void)
{
    char text[VOL_TEXT];
    int fd = tiku_posix_open(VOL_FILE, O_RDONLY), percent, muted;
    ssize_t n = 0;

    if (fd >= 0) {
        n = tiku_posix_read(fd, text, sizeof text - 1u);
        (void)tiku_posix_close(fd);
    }
    text[n > 0 ? n : 0] = '\0';
    if (sscanf(text, "%d %d", &percent, &muted) == 2 && percent >= 0 && percent <= 100) {
        vol.percent = percent;
        vol.muted = muted != 0;
        (void)surface_speaker_set_master((unsigned)level());
    }
    look();
}

void surface_volume_tick(int64_t now)
{
    if (now - vol.looked >= VOL_LOOK_US) {
        vol.looked = now;
        look();
    }
    if (!vol.unsaved) return;
    if (!vol.rests) vol.rests = now;
    else if (now - vol.rests >= VOL_REST_US) save();
}

/*---------------------------------------------------------------------------*/
/* THE ICON                                                                  */
/*---------------------------------------------------------------------------*/

const char *surface_volume_icon(char *tip, size_t max)
{
    static int ready;

    if (!vol.present) return NULL;
    if (!ready) {
        ready = 1;
        (void)tiku_icons_add("volume_high", surface_icon_volume_high, sizeof surface_icon_volume_high);
        (void)tiku_icons_add("volume_low", surface_icon_volume_low, sizeof surface_icon_volume_low);
        (void)tiku_icons_add("volume_off", surface_icon_volume_off, sizeof surface_icon_volume_off);
    }
    if (level() == 0) snprintf(tip, max, "Volume off");
    else snprintf(tip, max, "Volume %d%%", level());
    return level() == 0 ? "volume_off" : level() < VOL_LOW ? "volume_low" : "volume_high";
}

/*---------------------------------------------------------------------------*/
/* THE PANEL                                                                 */
/*---------------------------------------------------------------------------*/

static int number_w(void)
{
    int percent = tiku_text_width(tiku_font_plain(), "100%"), off = tiku_text_width(tiku_font_plain(), "Off");

    return percent > off ? percent : off;
}

static void vol_layout(tiku_rect_t r)
{
    int x = r.x + VOL_PAD, y = r.y + VOL_PAD;

    tiku_dialog_begin(&panel->dialog, TIKU_DIALOG_NONE, TIKU_DIALOG_NONE);
    (void)tiku_dialog_add(&panel->dialog, VOL_MUTE, (tiku_rect_t){x, y, VOL_H, VOL_H}, TIKU_DIALOG_BUTTON, 1);
    tiku_dialog_end(&panel->dialog);
    panel->track = (tiku_rect_t){x + VOL_H + VOL_PAD, y, VOL_TRACK_W, VOL_H};
    panel->number = (tiku_rect_t){panel->track.x + VOL_TRACK_W + VOL_PAD, y, number_w(), VOL_H};
}

static void vol_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t content, void *ctx)
{
    char text[24];
    const char *icon = surface_volume_icon(text, sizeof text);
    tiku_rect_t b = {content.x + VOL_PAD, content.y + VOL_PAD, VOL_H, VOL_H};

    (void)w;
    (void)ctx;
    vol_layout(content);
    tiku_ui_button(s, b, level() ? "Mute" : "Sound on",
                   tiku_ui_dialog_flags(&panel->dialog, VOL_MUTE, 1) | TIKU_S_ICON);
    if (icon)
        (void)tiku_icon_paint(s, icon, b.x + (VOL_H - VOL_ICON) / 2, b.y + (VOL_H - VOL_ICON) / 2, VOL_ICON);
    if (level()) snprintf(text, sizeof text, "%d%%", level());
    else snprintf(text, sizeof text, "Off");
    surface_audio_track(s, panel->track, &panel->slider, 1);
    tiku_text_line_draw(s, panel->number, 0, text, TIKU_C_TEXT);
}

static int vol_key(const tiku_event_t *ev)
{
    if (ev->modifiers & TIKU_MOD_CMD) return 0;
    switch (ev->key) {
    case TIKU_KEY_LEFT: case TIKU_KEY_DOWN: case '-':
        surface_volume_set(level() - 5);
        return 1;
    case TIKU_KEY_RIGHT: case TIKU_KEY_UP: case '+': case '=':
        surface_volume_set(level() + 5);
        return 1;
    case ' ': case 'm':
        surface_volume_mute(level() != 0);
        return 1;
    default:
        return 0;
    }
}

static int vol_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_dialog_result_t res;

    (void)ctx;
    vol_layout(tiku_window_content(w));
    if (surface_audio_track_event(&panel->slider, panel->track, ev)) {
        surface_volume_set(panel->slider.value);
        return 1;
    }
    if (ev->type == TIKU_EVENT_KEY_DOWN && vol_key(ev)) return 1;
    res = tiku_dialog_event(&panel->dialog, ev);
    if (res.activated == VOL_MUTE) surface_volume_mute(level() != 0);
    else if (res.taken) show();
    return res.taken;
}

static void vol_gone(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    free(panel);
    panel = NULL;
}

tiku_window_t *surface_volume_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                   const char *path)
{
    int w = 4 * VOL_PAD + VOL_H + VOL_TRACK_W + number_w(), h = 2 * VOL_PAD + VOL_H;

    (void)area;
    (void)dirty;
    (void)path;
    if (panel) return panel->window;
    look();
    if (!vol.present || !(panel = calloc(1, sizeof *panel))) return NULL;
    panel->window = tiku_workspace_open(workspace, "Volume",
        (tiku_rect_t){0, 0, w + 2 * TIKU_WINDOW_BORDER, h + tiku_window_tab_h() + 2 * TIKU_WINDOW_BORDER},
        vol_paint, NULL, NULL);
    if (!panel->window) {
        vol_gone(NULL, NULL);
        return NULL;
    }
    tiku_window_set_handlers(panel->window, vol_event, NULL, vol_gone);
    tiku_slider_init(&panel->slider, 0, 100, level(), 5);
    tiku_dialog_init(&panel->dialog);
    if (!tiku_trk_builtin_shell_tray_panel(panel->window, "volume"))
        tiku_workspace_close(workspace, panel->window);
    return panel ? panel->window : NULL;
}
