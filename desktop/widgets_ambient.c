/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_ambient.c - Media, home and telemetry widgets
 *
 * Draws playback controls, device tiles and a history of measurements in
 * floating desktop windows.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_more.h"
#include "widgets_util.h"
#include "bridge.h"
#include <ctype.h>
#include <stdio.h>

extern void surface_desktop_memory(surface_desktop_memory_t *m)
    __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_workspace_t *amb_ws;

/*---------------------------------------------------------------------------*/
/* NOW PLAYING / MEDIA CONTROLLER                                            */
/*---------------------------------------------------------------------------*/

#define MEDIA_W 284
#define MEDIA_H 208

static tiku_window_t *media_win;
static int *media_dirty;
static wmore_drag_t media_drag;
static int media_state = 1;       /* 0=stopped, 1=playing, 2=paused */
static int media_pos_sec = 102;
static int media_dur_sec = 238;
static int media_volume = 72;
static unsigned media_eq_phase;
static int64_t media_last_us = -1;
static int64_t media_acc_us;
static char media_title[40] = "Midnight Groove";
static char media_artist[40] = "Tiku Radio - Lo-Fi";
static char media_cmd[24] = "none";

/** @brief Compute playback and volume control rectangles for a given window. */
static void media_layout(tiku_rect_t r, tiku_rect_t *prog_bar,
                         tiku_rect_t *b_prev, tiku_rect_t *b_play,
                         tiku_rect_t *b_next, tiku_rect_t *vol_bar)
{
    int pad = 10, gap = 6;
    int bw_side = 64;
    int bw_mid = r.w - 2 * pad - 2 * bw_side - 2 * gap;

    *prog_bar = (tiku_rect_t){ r.x + pad, r.y + 94, r.w - 2 * pad, 14 };
    *b_prev = (tiku_rect_t){ r.x + pad, r.y + 124, bw_side, 34 };
    *b_play = (tiku_rect_t){ b_prev->x + bw_side + gap, r.y + 124, bw_mid, 34 };
    *b_next = (tiku_rect_t){ b_play->x + bw_mid + gap, r.y + 124, bw_side, 34 };
    *vol_bar = (tiku_rect_t){ r.x + 48, r.y + 170, r.w - 102, 18 };
}

/** @brief Draw the artwork for the selected track. */
static void media_draw_art(tiku_surface_t *s, tiku_rect_t box)
{
    tiku_rgb_t bg = wmore_color(TIKU_RGB(0x22, 0x2c, 0x42));
    tiku_rgb_t disc = wmore_color(TIKU_RGB(0x12, 0x16, 0x1f));
    tiku_rgb_t acc = wmore_color(TIKU_RGB(0x3a, 0x8e, 0xe8));
    tiku_rgb_t ring = wmore_color(TIKU_RGB(0x38, 0x42, 0x56));
    int cx = box.x + box.w / 2;
    int cy = box.y + box.h / 2;

    tiku_fill_round(s, box, 7, TIKU_CORNER_ALL, bg);
    wmore_fill_circle(s, cx, cy, 21, disc);
    wmore_ring_arc(s, cx, cy, 17, 15, 1.0f, ring, ring);
    wmore_fill_circle(s, cx, cy, 8, acc);
    wmore_fill_circle(s, cx, cy, 2, TIKU_RGB(0xf0, 0xf2, 0xf5));

    /* Live equalizer bars in bottom-right corner of artwork. */
    static const int eq_h[4][4] = {
        { 6, 12, 9, 14 }, { 11, 7, 14, 8 },
        { 8, 14, 6, 11 }, { 13, 9, 12, 6 }
    };
    const int *bars = eq_h[media_eq_phase & 3u];
    for (int i = 0; i < 4; i++) {
        int bh = (media_state == 1) ? bars[i] : 3;
        tiku_fill(s, (tiku_rect_t){ box.x + box.w - 19 + i * 4,
                                    box.y + box.h - 4 - bh, 3, bh },
                  wmore_color(TIKU_RGB(0x52, 0xd1, 0x8c)));
    }
}

/** @brief Draw track details, progress and playback controls. */
static void media_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                        void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t acc = TIKU_RGB(0x3a, 0x8e, 0xe8);
    tiku_rgb_t track = wmore_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.32f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t hero = { r.x + 10, r.y + 10, r.w - 20, 74 };
    tiku_rect_t art = { hero.x + 9, hero.y + 9, 56, 56 };
    tiku_rect_t prog_bar, b_prev, b_play, b_next, vol_bar;
    char pstr[16], dstr[16], vstr[12];
    float pfrac = media_dur_sec > 0
                      ? (float)media_pos_sec / (float)media_dur_sec
                      : 0.0f;

    (void)w;
    (void)ctx;
    wmore_paint_bg(s, r);
    media_layout(r, &prog_bar, &b_prev, &b_play, &b_next, &vol_bar);

    tiku_fill_round(s, hero, 8, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, hero, 8, TIKU_CORNER_ALL, bd);
    media_draw_art(s, art);

    tiku_clip_set(s, (tiku_rect_t){ art.x + art.w + 10, hero.y + 8,
                                    hero.w - art.w - 26, hero.h - 14 });
    wmore_text(s, bf, art.x + art.w + 10, hero.y + 12, media_title, TIKU_C_TEXT);
    wmore_text(s, sf, art.x + art.w + 10, hero.y + 32, media_artist, quiet);
    wmore_text(s, sf, art.x + art.w + 10, hero.y + 50,
              media_state == 1 ? "Playing"
            : media_state == 2 ? "Paused" : "Stopped",
              media_state == 1 ? wmore_color(acc) : quiet);
    tiku_clip_reset(s);

    /* Progress bar + timestamps. */
    wmore_bar(s, (tiku_rect_t){ prog_bar.x, prog_bar.y + 4, prog_bar.w, 6 },
              pfrac, track, acc);
    snprintf(pstr, sizeof pstr, "%d:%02d", media_pos_sec / 60, media_pos_sec % 60);
    snprintf(dstr, sizeof dstr, "%d:%02d", media_dur_sec / 60, media_dur_sec % 60);
    wmore_text(s, sf, prog_bar.x, prog_bar.y + 13, pstr, quiet);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ prog_bar.x + prog_bar.w / 2, prog_bar.y + 13,
                                   prog_bar.w / 2, sf->height },
                    dstr, quiet);

    wmore_button(s, b_prev, "<<", 0, acc);
    wmore_button(s, b_play, media_state == 1 ? "Pause" : "Play", 1, acc);
    wmore_button(s, b_next, ">>", 0, acc);

    /* Volume bar + label. */
    wmore_text(s, sf, r.x + 12, vol_bar.y + 3, "Vol", quiet);
    wmore_bar(s, (tiku_rect_t){ vol_bar.x, vol_bar.y + 6, vol_bar.w, 6 },
              (float)media_volume / 100.0f, track, TIKU_RGB(0x2f, 0xa8, 0x6b));
    snprintf(vstr, sizeof vstr, "%d%%", media_volume);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ vol_bar.x + vol_bar.w + 4, vol_bar.y + 3,
                                   38, sf->height },
                    vstr, TIKU_C_TEXT);
}

/** @brief Handle track selection, playback and volume changes. */
static int media_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t prog_bar, b_prev, b_play, b_next, vol_bar;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(amb_ws, &media_drag, w, ev, media_dirty)) return 0;
    media_layout(r, &prog_bar, &b_prev, &b_play, &b_next, &vol_bar);

    if (wmore_pt_in(b_play, media_drag.start_x, media_drag.start_y) &&
        wmore_pt_in(b_play, ev->x, ev->y)) {
        surface_media_widget_command(media_state == 1 ? "pause" : "play");
    } else if (wmore_pt_in(b_prev, media_drag.start_x, media_drag.start_y) &&
               wmore_pt_in(b_prev, ev->x, ev->y)) {
        surface_media_widget_command("prev");
    } else if (wmore_pt_in(b_next, media_drag.start_x, media_drag.start_y) &&
               wmore_pt_in(b_next, ev->x, ev->y)) {
        surface_media_widget_command("next");
    } else if (wmore_pt_in(vol_bar, media_drag.start_x, media_drag.start_y) &&
               wmore_pt_in(vol_bar, ev->x, ev->y)) {
        int v = ((ev->x - vol_bar.x) * 100) / (vol_bar.w > 1 ? vol_bar.w : 1);
        surface_media_widget_set_volume(v);
    } else if (wmore_pt_in(prog_bar, media_drag.start_x, media_drag.start_y) &&
               wmore_pt_in(prog_bar, ev->x, ev->y) && media_dur_sec > 0) {
        int p = ((ev->x - prog_bar.x) * media_dur_sec) /
                (prog_bar.w > 1 ? prog_bar.w : 1);
        surface_media_widget_set_progress(p, media_dur_sec);
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void media_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(amb_ws, &media_drag, w);
    media_win = NULL;
}

tiku_window_t *surface_media_widget_open(tiku_workspace_t *workspace,
                                         tiku_rect_t area, int *dirty,
                                         const char *path)
{
    (void)path;
    amb_ws = workspace;
    media_dirty = dirty;
    if (!media_win || !media_win->open) {
        media_win = wmore_open_win(workspace, "Now Playing",
                                   wmore_place(area, MEDIA_W, MEDIA_H, 7),
                                   media_paint, media_event, media_destroy);
        if (!media_win) return NULL;
    }
    tiku_workspace_activate(workspace, media_win);
    if (dirty) *dirty = 1;
    return media_win;
}

void surface_media_widget_tick(int64_t now)
{
    if (media_state != 1) {
        media_last_us = -1;
        return;
    }
    if (media_last_us < 0 || now < media_last_us) {
        media_last_us = now;
        return;
    }
    media_acc_us += now - media_last_us;
    media_last_us = now;
    if (media_acc_us < 1000000) return;

    int sec = (int)(media_acc_us / 1000000);
    media_acc_us %= 1000000;
    media_eq_phase++;
    if (media_dur_sec > 0) {
        media_pos_sec += sec;
        if (media_pos_sec >= media_dur_sec) {
            media_pos_sec = media_dur_sec;
            media_state = 2;
        }
    }
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_status(surface_media_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = media_win != NULL && media_win->open;
    out->state = media_state;
    out->pos_sec = media_pos_sec;
    out->dur_sec = media_dur_sec;
    out->volume = media_volume;
    snprintf(out->title, sizeof out->title, "%s", media_title);
    snprintf(out->artist, sizeof out->artist, "%s", media_artist);
    snprintf(out->command, sizeof out->command, "%s", media_cmd);
}

int surface_media_validate_progress(const char *raw, size_t len,
                                    int *pos_out, int *dur_out)
{
    const char *sl = raw ? memchr(raw, '/', len) : NULL;
    const char *p, *end = raw + len;
    int pos = 0, dur = 0;

    if (!sl || sl == raw || sl + 1 >= end) return 0;
    for (p = raw; p < sl; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        pos = pos * 10 + (*p - '0');
        if (pos > 86400) return 0;
    }
    for (p = sl + 1; p < end; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        dur = dur * 10 + (*p - '0');
        if (dur > 86400) return 0;
    }
    if (dur < 1 || pos > dur) return 0;
    if (pos_out) *pos_out = pos;
    if (dur_out) *dur_out = dur;
    return 1;
}

void surface_media_widget_set_title(const char *title)
{
    if (!title || !title[0]) return;
    snprintf(media_title, sizeof media_title, "%s", title);
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_set_artist(const char *artist)
{
    if (!artist || !artist[0]) return;
    snprintf(media_artist, sizeof media_artist, "%s", artist);
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_set_state(int state)
{
    if (state == 3) state = (media_state == 1) ? 2 : 1;
    if (state < 0 || state > 2) return;
    media_state = state;
    if (state == 0) media_pos_sec = 0;
    media_last_us = -1;
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_set_progress(int pos_sec, int dur_sec)
{
    if (dur_sec < 1) dur_sec = 1;
    if (dur_sec > 86400) dur_sec = 86400;
    if (pos_sec < 0) pos_sec = 0;
    if (pos_sec > dur_sec) pos_sec = dur_sec;
    media_pos_sec = pos_sec;
    media_dur_sec = dur_sec;
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_set_volume(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    media_volume = vol;
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_command(const char *cmd)
{
    if (!cmd || !cmd[0]) return;
    if (strcmp(cmd, "clear") == 0) {
        snprintf(media_cmd, sizeof media_cmd, "none");
    } else if (strcmp(cmd, "play") == 0) {
        media_state = 1;
        media_last_us = -1;
        snprintf(media_cmd, sizeof media_cmd, "play");
    } else if (strcmp(cmd, "pause") == 0) {
        media_state = 2;
        media_last_us = -1;
        snprintf(media_cmd, sizeof media_cmd, "pause");
    } else if (strcmp(cmd, "prev") == 0 || strcmp(cmd, "next") == 0) {
        media_pos_sec = 0;
        snprintf(media_cmd, sizeof media_cmd, "%s", cmd);
    }
    wmore_redraw(media_win, media_dirty);
}

void surface_media_widget_close(void)
{
    if (media_win && media_win->open && amb_ws) {
        tiku_workspace_close(amb_ws, media_win);
        if (media_dirty) *media_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* SMART HOME / ENVIRONMENT CONTROL                                          */
/*---------------------------------------------------------------------------*/

#define HOME_W    284
#define HOME_H    276
#define HOME_DEVS 4

typedef struct {
    char name[16];
    int  on;
    int  level;   /**< 0..100 */
} home_dev_t;

static tiku_window_t *home_win;
static int *home_dirty;
static wmore_drag_t home_drag;
static char home_room[24] = "Studio";
static int home_temp_c = 23;
static int home_hum = 48;
static int home_co2 = 510;
static home_dev_t home_devs[HOME_DEVS] = {
    { "Desk Lamp", 1,  80 },
    { "Ceiling",   0,   0 },
    { "Air Con",   1,  65 },
    { "Desk Fan",  0,   0 }
};

/** @brief Return the drawing and touch bounds for one device. */
static tiku_rect_t home_tile_rect(tiku_rect_t r, int idx)
{
    int pad = 10, gap = 8;
    int tw = (r.w - 2 * pad - gap) / 2;
    int col = idx & 1;
    int row = idx >> 1;

    return (tiku_rect_t){ r.x + pad + col * (tw + gap),
                          r.y + 78 + row * (74 + gap), tw, 74 };
}

/** @brief Divide the footer between the group controls. */
static void home_footer_rects(tiku_rect_t r, tiku_rect_t *b_on,
                              tiku_rect_t *b_off)
{
    int pad = 10, gap = 8;
    int bw = (r.w - 2 * pad - gap) / 2;
    int y = r.y + r.h - 34;

    *b_on = (tiku_rect_t){ r.x + pad, y, bw, 26 };
    *b_off = (tiku_rect_t){ r.x + pad + bw + gap, y, bw, 26 };
}

/** @brief Draw room readings and the state of each device. */
static void home_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                       void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t on_c = TIKU_RGB(0xe6, 0x9d, 0x24);
    tiku_rgb_t ok_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t track = wmore_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.32f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t clim = { r.x + 10, r.y + 32, r.w - 20, 38 };
    tiku_rect_t b_on, b_off;
    int active = 0;
    char hdr[20], tstr[16], hstr[16], cstr[20];
    tiku_rgb_t co2_c = home_co2 > 1200 ? TIKU_C_DANGER
                     : home_co2 > 800  ? on_c : ok_c;

    (void)w;
    (void)ctx;
    for (int i = 0; i < HOME_DEVS; i++) {
        if (home_devs[i].on) active++;
    }
    wmore_paint_bg(s, r);
    wmore_text(s, bf, r.x + 12, r.y + 10, home_room, TIKU_C_TEXT);
    snprintf(hdr, sizeof hdr, "%d/%d active", active, HOME_DEVS);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ r.x + 110, r.y + 11, r.w - 122, sf->height },
                    hdr, active > 0 ? wmore_color(on_c) : quiet);

    /* Room climate telemetry strip. */
    tiku_fill_round(s, clim, 6, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, clim, 6, TIKU_CORNER_ALL, bd);
    int cw = clim.w / 3;
    snprintf(tstr, sizeof tstr, "%d\xC2\xB0""C", home_temp_c);
    snprintf(hstr, sizeof hstr, "%d%% RH", home_hum);
    snprintf(cstr, sizeof cstr, "%d ppm", home_co2);
    tiku_text_centered(s, bf, (tiku_rect_t){ clim.x, clim.y + 4, cw, 16 },
                       tstr, TIKU_C_TEXT);
    tiku_text_centered(s, sf, (tiku_rect_t){ clim.x, clim.y + 20, cw, 14 },
                       "Temp", quiet);
    tiku_text_centered(s, bf, (tiku_rect_t){ clim.x + cw, clim.y + 4, cw, 16 },
                       hstr, TIKU_C_TEXT);
    tiku_text_centered(s, sf, (tiku_rect_t){ clim.x + cw, clim.y + 20, cw, 14 },
                       "Humid", quiet);
    tiku_text_centered(s, bf,
                       (tiku_rect_t){ clim.x + 2 * cw, clim.y + 4, cw, 16 },
                       cstr, wmore_color(co2_c));
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ clim.x + 2 * cw, clim.y + 20, cw, 14 },
                       "CO2", quiet);

    /* 2x2 device toggle tiles. */
    for (int i = 0; i < HOME_DEVS; i++) {
        tiku_rect_t tile = home_tile_rect(r, i);
        home_dev_t *d = &home_devs[i];
        tiku_rgb_t tbg = d->on
                             ? (wmore_is_dark()
                                    ? wmore_color(TIKU_RGB(0x2c, 0x34, 0x26))
                                    : wmore_color(TIKU_RGB(0xf7, 0xf1, 0xe1)))
                             : card;
        tiku_rgb_t tbd = d->on ? wmore_color(on_c) : bd;
        char lvl_s[16];

        tiku_fill_round(s, tile, 7, TIKU_CORNER_ALL, tbg);
        tiku_frame_round(s, tile, 7, TIKU_CORNER_ALL, tbd);
        wmore_fill_circle(s, tile.x + 14, tile.y + 15, 5,
                          d->on ? wmore_color(on_c) : track);
        wmore_text_right(s, sf,
                        (tiku_rect_t){ tile.x + 40, tile.y + 9,
                                       tile.w - 48, sf->height },
                        d->on ? "ON" : "OFF",
                        d->on ? wmore_color(on_c) : quiet);
        wmore_text(s, bf, tile.x + 10, tile.y + 28, d->name, TIKU_C_TEXT);
        if (d->on && d->level > 0) {
            snprintf(lvl_s, sizeof lvl_s, "%d%%", d->level);
            wmore_text(s, sf, tile.x + 10, tile.y + 46, lvl_s, quiet);
        } else {
            wmore_text(s, sf, tile.x + 10, tile.y + 46,
                      d->on ? "Active" : "Standby", quiet);
        }
        wmore_bar(s, (tiku_rect_t){ tile.x + 10, tile.y + tile.h - 10,
                                    tile.w - 20, 4 },
                  d->on ? (d->level > 0 ? (float)d->level / 100.0f : 1.0f) : 0.0f,
                  track, on_c);
    }

    home_footer_rects(r, &b_on, &b_off);
    wmore_button(s, b_on, "All On", 0, on_c);
    wmore_button(s, b_off, "All Off", active > 0, TIKU_C_SELECT);
}

/** @brief Apply a device or group command and save the resulting settings. */
static int home_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t b_on, b_off;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(amb_ws, &home_drag, w, ev, home_dirty)) return 0;

    for (int i = 0; i < HOME_DEVS; i++) {
        tiku_rect_t tile = home_tile_rect(r, i);
        if (wmore_pt_in(tile, home_drag.start_x, home_drag.start_y) &&
            wmore_pt_in(tile, ev->x, ev->y)) {
            home_devs[i].on = !home_devs[i].on;
            if (home_devs[i].on && home_devs[i].level == 0) {
                home_devs[i].level = 75;
            }
            wmore_redraw(home_win, home_dirty);
            return 0;
        }
    }
    home_footer_rects(r, &b_on, &b_off);
    if (wmore_pt_in(b_on, home_drag.start_x, home_drag.start_y) &&
        wmore_pt_in(b_on, ev->x, ev->y)) {
        (void)surface_smarthome_widget_toggle("all_on");
    } else if (wmore_pt_in(b_off, home_drag.start_x, home_drag.start_y) &&
               wmore_pt_in(b_off, ev->x, ev->y)) {
        (void)surface_smarthome_widget_toggle("all_off");
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void home_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(amb_ws, &home_drag, w);
    home_win = NULL;
}

tiku_window_t *surface_smarthome_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path)
{
    (void)path;
    amb_ws = workspace;
    home_dirty = dirty;
    if (!home_win || !home_win->open) {
        home_win = wmore_open_win(workspace, "Smart Home",
                                  wmore_place(area, HOME_W, HOME_H, 8),
                                  home_paint, home_event, home_destroy);
        if (!home_win) return NULL;
    }
    tiku_workspace_activate(workspace, home_win);
    if (dirty) *dirty = 1;
    return home_win;
}

void surface_smarthome_widget_tick(int64_t now) { (void)now; }

void surface_smarthome_widget_status(surface_smarthome_status_t *out)
{
    size_t pos = 0u;

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = home_win != NULL && home_win->open;
    out->temp_c = home_temp_c;
    out->humidity = home_hum;
    out->co2_ppm = home_co2;
    snprintf(out->room, sizeof out->room, "%s", home_room);
    for (int i = 0; i < HOME_DEVS; i++) {
        char nbuf[16];
        if (home_devs[i].on) out->active_count++;
        snprintf(nbuf, sizeof nbuf, "%s", home_devs[i].name);
        for (char *q = nbuf; *q; q++) {
            if (*q == ' ') *q = '_';
        }
        pos += (size_t)snprintf(out->devices + pos, sizeof out->devices - pos,
                                "%s%s:%d:%d", i ? " " : "",
                                nbuf, home_devs[i].on, home_devs[i].level);
    }
}

int surface_smarthome_validate_climate(const char *raw, size_t len,
                                       int *temp_out, int *hum_out,
                                       int *co2_out)
{
    const char *c1 = raw ? memchr(raw, ':', len) : NULL;
    const char *end = raw + len;
    const char *c2, *p;
    int sign = 1, temp = 0, hum = 0, co2 = home_co2;

    if (!c1 || c1 == raw || c1 + 1 >= end) return 0;
    c2 = memchr(c1 + 1, ':', (size_t)(end - (c1 + 1)));
    p = raw;
    if (*p == '-') { sign = -1; p++; }
    if (p >= c1) return 0;
    while (p < c1) {
        if (!isdigit((unsigned char)*p)) return 0;
        temp = temp * 10 + (*p++ - '0');
        if (temp > 60) return 0;
    }
    temp *= sign;
    const char *hend = c2 ? c2 : end;
    if (c1 + 1 >= hend) return 0;
    for (p = c1 + 1; p < hend; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        hum = hum * 10 + (*p - '0');
        if (hum > 100) return 0;
    }
    if (c2) {
        if (c2 + 1 >= end) return 0;
        co2 = 0;
        for (p = c2 + 1; p < end; p++) {
            if (!isdigit((unsigned char)*p)) return 0;
            co2 = co2 * 10 + (*p - '0');
            if (co2 > 5000) return 0;
        }
    }
    if (temp_out) *temp_out = temp;
    if (hum_out) *hum_out = hum;
    if (co2_out) *co2_out = co2;
    return 1;
}

/** @brief Decode a device name, binary switch and level from zero to 100. */
static int home_parse_dev(const char *s, size_t n, home_dev_t *out)
{
    const char *c1 = memchr(s, ':', n);
    const char *end = s + n;
    const char *c2;
    size_t nlen;
    int on, lvl = 0;

    if (!c1) return 0;
    nlen = (size_t)(c1 - s);
    if (nlen == 0u || nlen >= sizeof out->name) return 0;
    c2 = memchr(c1 + 1, ':', (size_t)(end - (c1 + 1)));
    if (!c2 || c2 != c1 + 2 || (c1[1] != '0' && c1[1] != '1') || c2 + 1 >= end) {
        return 0;
    }
    on = c1[1] - '0';
    for (const char *p = c2 + 1; p < end; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        lvl = lvl * 10 + (*p - '0');
        if (lvl > 100) return 0;
    }
    if (out) {
        memcpy(out->name, s, nlen);
        out->name[nlen] = '\0';
        for (size_t i = 0u; i < nlen; i++) {
            if (out->name[i] == '_') out->name[i] = ' ';
        }
        out->on = on;
        out->level = lvl;
    }
    return 1;
}

int surface_smarthome_validate_devices(const char *raw, size_t len)
{
    int count = 0;
    const char *p = raw, *end = raw + len;

    if (!raw || len == 0u) return 0;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ') p++;
        if (count >= HOME_DEVS || !home_parse_dev(tok, (size_t)(p - tok), NULL)) {
            return 0;
        }
        count++;
    }
    return count > 0;
}

void surface_smarthome_widget_set_room(const char *room)
{
    if (!room || !room[0]) return;
    snprintf(home_room, sizeof home_room, "%s", room);
    wmore_redraw(home_win, home_dirty);
}

void surface_smarthome_widget_set_climate(int temp_c, int hum, int co2)
{
    if (temp_c < -60) temp_c = -60;
    if (temp_c > 60) temp_c = 60;
    if (hum < 0) hum = 0;
    if (hum > 100) hum = 100;
    if (co2 < 0) co2 = 0;
    if (co2 > 5000) co2 = 5000;
    home_temp_c = temp_c;
    home_hum = hum;
    home_co2 = co2;
    wmore_redraw(home_win, home_dirty);
}

int surface_smarthome_widget_set_devices(const char *spec)
{
    home_dev_t parsed[HOME_DEVS];
    int count = 0;
    const char *p = spec;

    if (!spec || !surface_smarthome_validate_devices(spec, strlen(spec))) {
        return 0;
    }
    memcpy(parsed, home_devs, sizeof parsed);
    while (*p && count < HOME_DEVS) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ') p++;
        if (!home_parse_dev(tok, (size_t)(p - tok), &parsed[count])) return 0;
        count++;
    }
    memcpy(home_devs, parsed, sizeof home_devs);
    wmore_redraw(home_win, home_dirty);
    return 1;
}

int surface_smarthome_widget_toggle(const char *target)
{
    if (!target || !target[0]) return 0;
    if (strcmp(target, "all_off") == 0) {
        for (int i = 0; i < HOME_DEVS; i++) home_devs[i].on = 0;
        wmore_redraw(home_win, home_dirty);
        return 1;
    }
    if (strcmp(target, "all_on") == 0) {
        for (int i = 0; i < HOME_DEVS; i++) {
            home_devs[i].on = 1;
            if (home_devs[i].level == 0) home_devs[i].level = 75;
        }
        wmore_redraw(home_win, home_dirty);
        return 1;
    }
    if (target[0] >= '1' && target[0] <= '4' && target[1] == '\0') {
        int idx = target[0] - '1';
        home_devs[idx].on = !home_devs[idx].on;
        if (home_devs[idx].on && home_devs[idx].level == 0) {
            home_devs[idx].level = 75;
        }
        wmore_redraw(home_win, home_dirty);
        return 1;
    }
    for (int i = 0; i < HOME_DEVS; i++) {
        if (strcmp(home_devs[i].name, target) == 0) {
            home_devs[i].on = !home_devs[i].on;
            if (home_devs[i].on && home_devs[i].level == 0) {
                home_devs[i].level = 75;
            }
            wmore_redraw(home_win, home_dirty);
            return 1;
        }
    }
    return 0;
}

void surface_smarthome_widget_close(void)
{
    if (home_win && home_win->open && amb_ws) {
        tiku_workspace_close(amb_ws, home_win);
        if (home_dirty) *home_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* LIVE TELEMETRY SPARKLINE / SENSOR MONITOR                                 */
/*---------------------------------------------------------------------------*/

#define TELE_W       284
#define TELE_H       232
#define TELE_SAMPLES 32

typedef struct {
    int  data[TELE_SAMPLES];
    int  count;
    int  head;
    char label[24];
    char unit[12];
} tele_series_t;

static tiku_window_t *tele_win;
static int *tele_dirty;
static wmore_drag_t tele_drag;
static int tele_channel;       /* 0=heap, 1=custom */
static int64_t tele_last_us = -1;
static tele_series_t tele_heap = {
    .data = { 6200, 6240, 6310, 6280, 6350, 6420, 6480, 6510 },
    .count = 8,
    .head = 8,
    .label = "Heap Used",
    .unit = "KB"
};
static tele_series_t tele_custom = {
    .data = { 42, 46, 45, 51, 58, 55, 62, 60, 64, 59, 67, 71 },
    .count = 12,
    .head = 12,
    .label = "Power Draw",
    .unit = "W"
};

/** @brief Select either the heap history or the configured sample series. */
static tele_series_t *tele_active(void)
{
    return tele_channel == 0 ? &tele_heap : &tele_custom;
}

/** @brief Append a reading, replacing the oldest when the ring is full. */
static void tele_ring_push(tele_series_t *ts, int v)
{
    ts->data[ts->head % TELE_SAMPLES] = v;
    ts->head = (ts->head + 1) % TELE_SAMPLES;
    if (ts->count < TELE_SAMPLES) ts->count++;
}

/** @brief Read a sample by position from oldest to newest. */
static int tele_ring_at(const tele_series_t *ts, int idx)
{
    int start = (ts->count < TELE_SAMPLES) ? 0 : ts->head;
    return ts->data[(start + idx) % TELE_SAMPLES];
}

/** @brief Calculate summary values over the populated part of the ring. */
static void tele_stats(const tele_series_t *ts, int *latest, int *mn, int *mx)
{
    if (ts->count <= 0) {
        *latest = *mn = *mx = 0;
        return;
    }
    int lo = tele_ring_at(ts, 0), hi = lo, last = lo;
    for (int i = 1; i < ts->count; i++) {
        int v = tele_ring_at(ts, i);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        last = v;
    }
    *latest = last;
    *mn = lo;
    *mx = hi;
}

/** @brief Place the controls for selecting the displayed series. */
static void tele_pills(tiku_rect_t r, tiku_rect_t *p_heap, tiku_rect_t *p_vfs,
                       tiku_rect_t *p_clr)
{
    *p_vfs = (tiku_rect_t){ r.x + r.w - 58, r.y + 6, 48, 25 };
    *p_heap = (tiku_rect_t){ p_vfs->x - 62, r.y + 6, 56, 25 };
    *p_clr = (tiku_rect_t){ r.x + r.w - 54, r.y + r.h - 30, 44, 24 };
}

/** @brief Plot the selected history with its units and summary values. */
static void tele_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                       void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wmore_big_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t line_c = tele_channel == 0
                            ? TIKU_RGB(0x2e, 0x9b, 0xde)
                            : TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t grid_c = wmore_is_dark()
                            ? tiku_tint(card, 1.25f)
                            : tiku_tint(card, TIKU_DARKEN_1);
    tele_series_t *ts = tele_active();
    tiku_rect_t p_heap, p_vfs, p_clr;
    tiku_rect_t chart = { r.x + 10, r.y + 78, r.w - 20, 114 };
    int latest = 0, mn = 0, mx = 0;
    char vbuf[28], mbuf[28], xbuf[28], fbuf[28];

    (void)w;
    (void)ctx;
    wmore_paint_bg(s, r);
    tele_pills(r, &p_heap, &p_vfs, &p_clr);
    tele_stats(ts, &latest, &mn, &mx);

    wmore_text(s, bf, r.x + 12, r.y + 11, ts->label, TIKU_C_TEXT);
    wmore_pill(s, p_heap, "Heap", tele_channel == 0, line_c);
    wmore_pill(s, p_vfs, "VFS", tele_channel == 1, line_c);

    snprintf(vbuf, sizeof vbuf, "%d %s", latest, ts->unit);
    wmore_text(s, big, r.x + 12, r.y + 38, vbuf, TIKU_C_TEXT);
    snprintf(xbuf, sizeof xbuf, "Max %d", mx);
    snprintf(mbuf, sizeof mbuf, "Min %d", mn);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ r.x + 150, r.y + 39, r.w - 162, sf->height },
                    xbuf, quiet);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ r.x + 150, r.y + 55, r.w - 162, sf->height },
                    mbuf, quiet);

    tiku_fill_round(s, chart, 6, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, chart, 6, TIKU_CORNER_ALL, bd);
    for (int g = 1; g <= 3; g++) {
        int gy = chart.y + (chart.h * g) / 4;
        tiku_hline(s, chart.x + 4, gy, chart.w - 8, grid_c);
    }

    if (ts->count >= 2) {
        int vals[TELE_SAMPLES];
        tiku_rect_t plot = {
            chart.x + 10, chart.y + 10, chart.w - 20, chart.h - 15
        };
        int span = mx - mn;
        int last_y;

        if (span <= 0) span = 1;
        for (int i = 0; i < ts->count; i++) {
            vals[i] = tele_ring_at(ts, i);
        }
        tiku_ui_sparkline(s, plot, vals, ts->count, card,
                          wmore_color(line_c), 40u, card);
        last_y = plot.y + plot.h - 2 -
                 (((vals[ts->count - 1] - mn) * (plot.h - 3)) / span);
        if (last_y < plot.y) last_y = plot.y;
        if (last_y >= plot.y + plot.h) last_y = plot.y + plot.h - 1;
        wmore_fill_circle(s, plot.x + plot.w - 1, last_y, 4,
                          wmore_color(line_c));
    } else {
        tiku_text_centered(s, sf, chart, "Waiting for samples...", quiet);
    }

    snprintf(fbuf, sizeof fbuf, "%d/%d pts - %s", ts->count, TELE_SAMPLES,
             tele_channel == 0 ? "1 Hz board" : "VFS stream");
    wmore_text(s, sf, r.x + 12, r.y + r.h - 24, fbuf, quiet);
    if (tele_channel == 1) {
        wmore_pill(s, p_clr, "Clr", 0, TIKU_C_SELECT);
    }
}

/** @brief Switch between the heap history and the configured sample series. */
static int tele_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t p_heap, p_vfs, p_clr;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(amb_ws, &tele_drag, w, ev, tele_dirty)) return 0;
    tele_pills(r, &p_heap, &p_vfs, &p_clr);

    if (wmore_pt_in(p_heap, tele_drag.start_x, tele_drag.start_y) &&
        wmore_pt_in(p_heap, ev->x, ev->y)) {
        surface_telemetry_widget_set_channel(0);
    } else if (wmore_pt_in(p_vfs, tele_drag.start_x, tele_drag.start_y) &&
               wmore_pt_in(p_vfs, ev->x, ev->y)) {
        surface_telemetry_widget_set_channel(1);
    } else if (tele_channel == 1 &&
               wmore_pt_in(p_clr, tele_drag.start_x, tele_drag.start_y) &&
               wmore_pt_in(p_clr, ev->x, ev->y)) {
        surface_telemetry_widget_clear();
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void tele_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(amb_ws, &tele_drag, w);
    tele_win = NULL;
}

tiku_window_t *surface_telemetry_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path)
{
    (void)path;
    amb_ws = workspace;
    tele_dirty = dirty;
    if (!tele_win || !tele_win->open) {
        tele_win = wmore_open_win(workspace, "Telemetry",
                                  wmore_place(area, TELE_W, TELE_H, 9),
                                  tele_paint, tele_event, tele_destroy);
        if (!tele_win) return NULL;
    }
    tiku_workspace_activate(workspace, tele_win);
    if (dirty) *dirty = 1;
    return tele_win;
}

void surface_telemetry_widget_tick(int64_t now)
{
    if (!tele_win || !tele_win->open || tele_channel != 0) return;
    if (tele_last_us >= 0 && now >= tele_last_us &&
        now - tele_last_us < 1000000) {
        return;
    }
    tele_last_us = now;
    if ((uintptr_t)surface_desktop_memory != 0u) {
        surface_desktop_memory_t m;
        surface_desktop_memory(&m);
        tele_ring_push(&tele_heap, (int)(m.heap / 1024u));
        wmore_redraw(tele_win, tele_dirty);
    }
}

void surface_telemetry_widget_status(surface_telemetry_status_t *out)
{
    tele_series_t *ts = tele_active();

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = tele_win != NULL && tele_win->open;
    out->channel = tele_channel;
    out->count = ts->count;
    tele_stats(ts, &out->latest, &out->min_val, &out->max_val);
    snprintf(out->label, sizeof out->label, "%s", ts->label);
    snprintf(out->unit, sizeof out->unit, "%s", ts->unit);
}

void surface_telemetry_widget_set_channel(int channel)
{
    tele_channel = channel != 0;
    tele_last_us = -1;
    wmore_redraw(tele_win, tele_dirty);
}

void surface_telemetry_widget_set_label(const char *label)
{
    if (!label || !label[0]) return;
    snprintf(tele_custom.label, sizeof tele_custom.label, "%s", label);
    wmore_redraw(tele_win, tele_dirty);
}

void surface_telemetry_widget_set_unit(const char *unit)
{
    if (!unit) return;
    snprintf(tele_custom.unit, sizeof tele_custom.unit, "%s", unit);
    wmore_redraw(tele_win, tele_dirty);
}

void surface_telemetry_widget_push(int sample)
{
    tele_ring_push(&tele_custom, sample);
    wmore_redraw(tele_win, tele_dirty);
}

void surface_telemetry_widget_clear(void)
{
    tele_custom.count = 0;
    tele_custom.head = 0;
    wmore_redraw(tele_win, tele_dirty);
}

void surface_telemetry_widget_close(void)
{
    if (tele_win && tele_win->open && amb_ws) {
        tiku_workspace_close(amb_ws, tele_win);
        if (tele_dirty) *tele_dirty = 1;
    }
}
