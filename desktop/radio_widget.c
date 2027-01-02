/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_widget.c - Radio widget
 *
 * Shows the station and what it plays, with buttons for the station before
 * and the next, Play and the volume, or in their place the list: the stations
 * of one group, and from its title back to the groups.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio_widget.h"
#include "audio_controls.h"
#include "radio_tuner.h"
#include "tiku_dialog.h"
#include "tiku_scrollview.h"
#include "tiku_scrollview_paint.h"
#include "tiku_text_layout_paint.h"
#include "widgets_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define RWG_W 320
#define RWG_H 196
#define RWG_PAD 12
#define RWG_HEAD 64             /* the bars and the text beside them */
#define RWG_LIST 40             /* the button that shows the list */
#define RWG_PLAY_D 52
#define RWG_SIDE_W 60           /* the buttons beside Play */
#define RWG_SIDE_H 44
#define RWG_ROW_H 32
#define RWG_LIT_US 200000       /* a button stays lit after its tap */

enum { RWG_PREVIOUS = 1, RWG_PLAY, RWG_NEXT, RWG_STATIONS, RWG_GROUPS };

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

/** @brief The widget's state; only the desktop's loop touches it. */
typedef struct {
    tiku_workspace_t *workspace;
    tiku_window_t *window;
    int *dirty;
    const surface_tuner_t *radio;
    uint32_t seen, titles;      /* its changes and titles at the last drawing */
    tiku_dialog_t dialog;
    tiku_slider_t volume;
    tiku_scrollview_t list;
    wmore_drag_t drag;
    tiku_rect_t bars, text, loud, loud_line, title, well;
    int choosing;               /* the list stands in the controls' place */
    int group;                  /* whose stations it has, or -1 for the groups */
    int lit;                    /* the button tapped last, or 0 */
    int64_t lit_until;          /* 0 until the next turn */
    int64_t drawn;
} rwg_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static rwg_t *rwg;                      /* from the first opening on */

/*---------------------------------------------------------------------------*/
/* LAYOUT AND DRAWING                                                        */
/*---------------------------------------------------------------------------*/

static void rwg_redraw(void) { wmore_redraw(rwg->window, rwg->dirty); }

/** @brief How many rows the list has. */
static int rwg_rows(void)
{
    int n = 0;

    if (rwg->group >= 0) return surface_tuner_group(rwg->group).count;
    while (surface_tuner_listed(n) >= 0) n++;
    return n;
}

static void rwg_layout(tiku_rect_t r)
{
    int x = r.x + RWG_PAD, right = r.x + r.w - RWG_PAD, y = r.y + RWG_PAD, middle = r.x + r.w / 2;
    int side = y + RWG_HEAD + 8 + (RWG_PLAY_D - RWG_SIDE_H) / 2;

    rwg->bars = (tiku_rect_t){x, y, RWG_HEAD, RWG_HEAD};
    rwg->text = (tiku_rect_t){x + RWG_HEAD + 10, y, right - RWG_LIST - x - RWG_HEAD - 10, RWG_HEAD};
    rwg->title = (tiku_rect_t){x - 4, y - 4, right - RWG_LIST - 4 - x, RWG_LIST};
    tiku_dialog_begin(&rwg->dialog, TIKU_DIALOG_NONE, TIKU_DIALOG_NONE);
    (void)tiku_dialog_add(&rwg->dialog, RWG_STATIONS, (tiku_rect_t){right - RWG_LIST, y - 4, RWG_LIST, RWG_LIST},
                          TIKU_DIALOG_BUTTON, 1);
    y += RWG_HEAD + 8;
    rwg->loud = (tiku_rect_t){x, r.y + r.h - RWG_PAD - 28, 32, 28};
    rwg->loud_line = (tiku_rect_t){x + 36, rwg->loud.y, right - x - 36, 28};
    rwg->well = (tiku_rect_t){x, r.y + RWG_PAD + RWG_LIST, right - x, r.h - 2 * RWG_PAD - RWG_LIST};
    if (rwg->choosing) {
        if (rwg->group >= 0 && surface_tuner_listed(1) >= 0)
            (void)tiku_dialog_add(&rwg->dialog, RWG_GROUPS, rwg->title, TIKU_DIALOG_BUTTON, 1);
    } else {
        (void)tiku_dialog_add(&rwg->dialog, RWG_PREVIOUS,
                              (tiku_rect_t){middle - RWG_PLAY_D / 2 - 14 - RWG_SIDE_W, side, RWG_SIDE_W, RWG_SIDE_H},
                              TIKU_DIALOG_BUTTON, 1);
        (void)tiku_dialog_add(&rwg->dialog, RWG_PLAY,
                              (tiku_rect_t){middle - RWG_PLAY_D / 2, y, RWG_PLAY_D, RWG_PLAY_D},
                              TIKU_DIALOG_BUTTON, 1);
        (void)tiku_dialog_add(&rwg->dialog, RWG_NEXT,
                              (tiku_rect_t){middle + RWG_PLAY_D / 2 + 14, side, RWG_SIDE_W, RWG_SIDE_H},
                              TIKU_DIALOG_BUTTON, 1);
    }
    tiku_dialog_end(&rwg->dialog);
}

static void rwg_button(tiku_surface_t *s, int id, int glyph, const char *label, unsigned look)
{
    surface_audio_button(s, &rwg->dialog, id, glyph, label, look | (rwg->lit == id ? SURFACE_BUTTON_HELD : 0u));
}

static void rwg_row(tiku_surface_t *s, tiku_rect_t r, int i, int selected, void *ctx)
{
    tiku_rgb_t ink = selected ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    tiku_rect_t name = {r.x + 30, r.y, r.w - 34, r.h}, many = {r.x + r.w - 40, r.y, 36, r.h};
    surface_tuner_station_t station;
    char count[12];
    int on;

    (void)ctx;
    if (rwg->group < 0) {
        surface_tuner_group_t group = surface_tuner_group(surface_tuner_listed(i));

        snprintf(count, sizeof count, "%d", group.count);
        name.w -= many.w;
        tiku_text_line_draw(s, name, 0, group.name, ink);
        tiku_text_line_draw(s, many, 0, count, tiku_dim(ink, selected ? TIKU_C_SELECT : TIKU_C_DOC));
        return;
    }
    station = surface_tuner_station(surface_tuner_group(rwg->group).first + i);
    on = surface_tuner_plays() && !strcmp(station.url, rwg->radio->url);
    if (on) surface_audio_glyph(s, (tiku_rect_t){r.x + 2, r.y + 4, 24, r.h - 8}, SURFACE_GLYPH_PLAY, ink);
    tiku_text_line_draw(s, name, on ? TIKU_FONT_BOLD : 0, station.name, ink);
}

/** @brief What the list has; with a way back to the groups, a button. */
static void rwg_draw_title(tiku_surface_t *s)
{
    int back = rwg->group >= 0 && surface_tuner_listed(1) >= 0;
    tiku_rect_t t = rwg->title;

    if (back) {
        rwg_button(s, RWG_GROUPS, SURFACE_GLYPH_NONE, "Groups", 0);
        surface_audio_glyph(s, (tiku_rect_t){t.x + 2, t.y, 28, t.h}, SURFACE_GLYPH_BACK, TIKU_C_TEXT);
    }
    t.w -= back ? 34 : 4;
    t.x += back ? 32 : 4;
    tiku_text_line_draw(s, t, TIKU_FONT_BOLD, rwg->group < 0 ? "Stations" : surface_tuner_group(rwg->group).name,
                        TIKU_C_TEXT);
}

/** @brief The station, bold where that fits, and under it what it plays,
 *         what the radio does, or why it is silent. */
static void rwg_draw_text(tiku_surface_t *s)
{
    const surface_tuner_t *radio = rwg->radio;
    tiku_rect_t t = {rwg->text.x, rwg->text.y, rwg->text.w, 22};
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    const char *name = radio->name[0] ? radio->name : "Radio";
    char line[128];
    int bad = surface_tuner_says(line, sizeof line);

    tiku_text_line_draw(s, t, tiku_text_width(tiku_font_bold(), name) <= t.w ? TIKU_FONT_BOLD : 0, name,
                        TIKU_C_TEXT);
    t.y += t.h;
    t.h = rwg->text.h - t.h;
    if (bad) tiku_text_block_draw(s, t, 0, line, TIKU_C_DANGER, 2);
    else if (!surface_tuner_plays()) tiku_text_block_draw(s, t, 0, radio->note, quiet, 2);
    else if (radio->sound.state != SURFACE_AUDIO_PLAYING) tiku_text_block_draw(s, t, 0, line, quiet, 2);
    else if (radio->air.title[0]) tiku_text_block_draw(s, t, 0, radio->air.title, TIKU_C_TEXT, 2);
    else tiku_text_block_draw(s, t, 0, radio->note, TIKU_C_TEXT, 2);
}

static void rwg_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    tiku_rect_t clip = s->clip;
    int plays = surface_tuner_plays();

    (void)w; (void)ctx;
    rwg_layout(r);
    wmore_paint_bg(s, r);
    tiku_clip_set(s, r);
    rwg_button(s, RWG_STATIONS, rwg->choosing ? SURFACE_GLYPH_CLOSE : SURFACE_GLYPH_LIST,
               rwg->choosing ? "Close" : "Stations", 0);
    if (rwg->choosing) {
        rwg_draw_title(s);
        tiku_scrollview_draw(&rwg->list, s, rwg->well, 0, rwg_row, NULL, SURFACE_TUNER_NONE);
    } else {
        surface_audio_bars(s, rwg->bars, rwg->radio->player);
        rwg_draw_text(s);
        rwg_button(s, RWG_PREVIOUS, SURFACE_GLYPH_PREVIOUS, "Previous station", 0);
        rwg_button(s, RWG_PLAY, plays ? SURFACE_GLYPH_STOP : SURFACE_GLYPH_PLAY, plays ? "Stop" : "Play",
                   SURFACE_BUTTON_MAIN);
        rwg_button(s, RWG_NEXT, SURFACE_GLYPH_NEXT, "Next station", 0);
        surface_audio_glyph(s, rwg->loud, SURFACE_GLYPH_SPEAKER, TIKU_C_TEXT);
        surface_audio_track(s, rwg->loud_line, &rwg->volume, 1);
    }
    s->clip = clip;
}

/*---------------------------------------------------------------------------*/
/* INPUT                                                                     */
/*---------------------------------------------------------------------------*/

static void rwg_toggle(void)
{
    if (surface_tuner_plays()) surface_tuner_stop();
    else surface_tuner_start(SURFACE_TUNER_WIDGET);
}

/** @brief List the stations of the group @p g, or the groups with -1, with
 *         the radio's station or its group chosen. */
static void rwg_list(int g)
{
    int i = surface_tuner_find(rwg->radio->url), of = surface_tuner_group_of(i), row = -1;

    rwg->group = g;
    if (g >= 0 && of == g) row = i - surface_tuner_group(g).first;
    for (int n = 0; g < 0 && surface_tuner_listed(n) >= 0; n++)
        if (surface_tuner_listed(n) == of) row = n;
    tiku_scrollview_init(&rwg->list, RWG_ROW_H, 1);
    tiku_scrollview_set_count(&rwg->list, rwg_rows(), rwg->well);
    if (row >= 0) tiku_scrollview_select(&rwg->list, row, rwg->well);
}

/** @brief Show the list with the radio's station in it, or the controls. */
static void rwg_choose(int on)
{
    rwg->choosing = on;
    if (on) rwg_list(surface_tuner_at());
}

static void rwg_activate(int id)
{
    if (id == RWG_PREVIOUS) surface_tuner_move(-1, SURFACE_TUNER_WIDGET);
    else if (id == RWG_NEXT) surface_tuner_move(1, SURFACE_TUNER_WIDGET);
    else if (id == RWG_PLAY) rwg_toggle();
    else if (id == RWG_GROUPS) rwg_list(-1);
    else rwg_choose(!rwg->choosing);
    rwg->lit = id;
    rwg->lit_until = 0;
}

static int rwg_list_event(const tiku_event_t *ev)
{
    int chosen, taken = surface_audio_list_event(&rwg->list, rwg->well, ev, &chosen);

    if (chosen >= 0 && rwg->group < 0) {
        rwg_list(surface_tuner_listed(chosen));
    } else if (chosen >= 0) {
        surface_tuner_play(surface_tuner_group(rwg->group).first + chosen, SURFACE_TUNER_WIDGET);
        rwg_choose(0);
    }
    return taken;
}

static int rwg_key(const tiku_event_t *ev)
{
    if (ev->modifiers & TIKU_MOD_CMD) return 0;
    if (ev->key == ' ') rwg_toggle();
    else if (ev->key == 'n') surface_tuner_move(1, SURFACE_TUNER_WIDGET);
    else if (ev->key == 'p') surface_tuner_move(-1, SURFACE_TUNER_WIDGET);
    else if (ev->key == '+' || ev->key == '=') surface_tuner_volume(rwg->radio->volume + 5);
    else if (ev->key == '-') surface_tuner_volume(rwg->radio->volume - 5);
    else if (!rwg->choosing) return 0;
    else if (ev->key == TIKU_KEY_ESCAPE) rwg_choose(0);
    else return rwg_list_event(ev);             /* the arrows, and Return */
    return 1;
}

/** @brief Offer @p ev to the widget's controls. @return nonzero when one
 *         took it. */
static int rwg_controls(const tiku_event_t *ev)
{
    tiku_dialog_result_t res;

    if (!rwg->choosing && surface_audio_track_event(&rwg->volume, rwg->loud_line, ev)) {
        surface_tuner_volume(rwg->volume.value);
        return 1;
    }
    if (ev->type == TIKU_EVENT_KEY_DOWN && rwg_key(ev)) return 1;
    res = tiku_dialog_event(&rwg->dialog, ev);
    if (res.activated != TIKU_DIALOG_NONE) rwg_activate(res.activated);
    return res.taken || (rwg->choosing && rwg_list_event(ev));
}

static int rwg_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    (void)ctx;
    rwg_layout(tiku_window_content(w));
    if (rwg_controls(ev)) {
        rwg_redraw();
        return 1;
    }
    /* What is left moves the widget, and a tap on the station shows the list. */
    if (wmore_drag_step(rwg->workspace, &rwg->drag, w, ev, rwg->dirty) && !rwg->choosing &&
        (wmore_pt_in(rwg->text, ev->x, ev->y) || wmore_pt_in(rwg->bars, ev->x, ev->y))) {
        rwg_choose(1);
        rwg_redraw();
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* THE WIDGET                                                                */
/*---------------------------------------------------------------------------*/

/** @brief The widget closes, and what was started in it ends. */
static void rwg_gone(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(rwg->workspace, &rwg->drag, w);
    surface_tuner_left(SURFACE_TUNER_WIDGET);
    rwg->window = NULL;
}

tiku_window_t *surface_radio_widget_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                         const char *path)
{
    const surface_tuner_t *radio = surface_tuner_use();

    (void)path;
    if (!radio || (!rwg && (rwg = calloc(1, sizeof *rwg)) == NULL)) return NULL;
    rwg->workspace = workspace;
    rwg->dirty = dirty;
    rwg->radio = radio;
    if (rwg->window) {
        tiku_workspace_activate(workspace, rwg->window);
        return rwg->window;
    }
    rwg->window = wmore_open_win(workspace, "Radio", wmore_place(area, RWG_W, RWG_H, 6),
                                 rwg_paint, rwg_event, rwg_gone);
    if (!rwg->window) return NULL;
    tiku_dialog_init(&rwg->dialog);
    tiku_slider_init(&rwg->volume, 0, 100, radio->volume, 5);
    rwg->choosing = rwg->lit = 0;
    rwg->group = -1;
    rwg->seen = radio->changes;
    rwg_redraw();
    return rwg->window;
}

void surface_radio_widget_close(void)
{
    if (rwg && rwg->window) tiku_workspace_close(rwg->workspace, rwg->window);
}

void surface_radio_widget_tick(int64_t now)
{
    const surface_tuner_t *radio;
    int again = 0;

    if (!rwg || !rwg->window) return;
    radio = rwg->radio;
    if (rwg->lit) {
        if (!rwg->lit_until) rwg->lit_until = now + RWG_LIT_US;
        again = now >= rwg->lit_until;
        if (again) rwg->lit = 0;
    }
    if (radio->changes != rwg->seen) {
        rwg->seen = radio->changes;
        if (!rwg->volume.tracking) (void)tiku_slider_set(&rwg->volume, radio->volume);
        if (rwg->group >= 0 && !surface_tuner_group(rwg->group).shown) rwg_list(surface_tuner_at());
        if (rwg->choosing) tiku_scrollview_set_count(&rwg->list, rwg_rows(), rwg->well);
        again = 1;
    }
    if (again) {
        rwg_redraw();
    } else if (!rwg->choosing) {
        if (radio->air.titles != rwg->titles) tiku_trk_builtin_damage(rwg->window, rwg->text);
        if (!rwg->window->hidden && radio->sound.state == SURFACE_AUDIO_PLAYING &&
            now - rwg->drawn >= SURFACE_AUDIO_BARS_US) {
            rwg->drawn = now;
            tiku_trk_builtin_damage(rwg->window, rwg->bars);
        }
    }
    rwg->titles = radio->air.titles;
}

/*---------------------------------------------------------------------------*/
/* THE WIDGET'S FILES                                                        */
/*---------------------------------------------------------------------------*/

void surface_radio_widget_status(surface_radio_widget_status_t *out)
{
    const surface_tuner_t *radio = surface_tuner_there();

    memset(out, 0, sizeof *out);
    out->open = rwg && rwg->window;
    out->volume = radio ? radio->volume : -1;
    if (!radio) return;
    for (int g = 1; radio->ready && g < SURFACE_TUNER_GROUPS; g++) {
        surface_tuner_group_t group = surface_tuner_group(g);
        size_t n = strlen(out->countries);

        snprintf(out->countries + n, sizeof out->countries - n, "%s%s=%d", n ? " " : "", group.name, group.shown);
    }
    out->playing = surface_tuner_plays();
    snprintf(out->station, sizeof out->station, "%s", radio->name);
    snprintf(out->title, sizeof out->title, "%s", radio->air.title);
    (void)surface_tuner_says(out->status, sizeof out->status);
}

void surface_radio_widget_play(int on)
{
    if (!surface_tuner_use() || !on == !surface_tuner_plays()) return;
    if (on) surface_tuner_start(SURFACE_TUNER_WIDGET);
    else surface_tuner_stop();
}

void surface_radio_widget_station(const char *name)
{
    char *end;
    long number = strtol(name, &end, 10);

    if (!surface_tuner_use()) return;
    if (end != name && !*end) {
        surface_tuner_tune(number > 0 && number <= surface_tuner_count() ? (int)number - 1 : -1,
                           SURFACE_TUNER_WIDGET);
        return;
    }
    for (int i = 0; i < surface_tuner_count(); i++)
        if (!strcasecmp(surface_tuner_station(i).name, name)) {
            surface_tuner_tune(i, SURFACE_TUNER_WIDGET);
            return;
        }
}

void surface_radio_widget_ready(void) { (void)surface_tuner_use(); }

void surface_radio_widget_country(const char *text)
{
    size_t n = strcspn(text, "=");

    if (!surface_tuner_use() || !text[n]) return;
    for (int g = 1; g < SURFACE_TUNER_GROUPS; g++) {
        const char *name = surface_tuner_group(g).name;

        if (strlen(name) == n && !strncasecmp(name, text, n)) surface_tuner_show(g, text[n + 1] == '1');
    }
}

void surface_radio_widget_volume(int percent)
{
    if (surface_tuner_use()) surface_tuner_volume(percent);
}
