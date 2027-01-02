/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio.c - Radio
 *
 * The window with the stations of one group, a strip that changes the group,
 * the station that plays, and a form for the user's own.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio.h"
#include "audio_controls.h"
#include "radio_tuner.h"
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_scrollview.h"
#include "tiku_scrollview_paint.h"
#include "tiku_text_layout_paint.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define ROW_H 26
#define PAD 10
#define BARS_W 104
#define HEAD_H 72
#define GROUPS_H 30

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { RAD_PLAY = 1, RAD_ADD, RAD_REMOVE, RAD_NAME, RAD_ADDRESS, RAD_SAVE, RAD_CANCEL,
       RAD_GROUP /* and one for each group after it */ };

/** @brief The window's state; only the desktop's loop touches it. */
typedef struct {
    tiku_workspace_t *workspace;
    tiku_window_t *window;
    int *dirty;
    void (*damage)(tiku_window_t *window, tiku_rect_t rect);
    const surface_tuner_t *radio;
    uint32_t seen, titles;      /* its changes and titles at the last drawing */
    char at[SURFACE_TUNER_URL_MAX];     /* the station it was set to */
    int group;                  /* the one that is listed, or -1 */
    tiku_dialog_t dialog;
    tiku_slider_t volume;
    tiku_scrollview_t list;
    tiku_rect_t bars, text, loud, loud_line, groups, well, foot;
    tiku_rect_t field[2];
    int adding;                 /* the form stands in the list's place */
    tiku_field_t name, address;
    tiku_field_input_t name_input, address_input;
    char refused[96];           /* why the form was not taken */
    int64_t drawn;
} radio_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static radio_t *rad;                    /* from the first opening on */

_Static_assert(SURFACE_TUNER_URL_MAX == TIKU_FIELD_MAX, "the form takes an address the radio takes");

static void layout(tiku_rect_t r);

/** @brief The stations that are listed. */
static surface_tuner_group_t listed(void)
{
    return rad->group < 0 ? (surface_tuner_group_t){0} : surface_tuner_group(rad->group);
}

/** @brief The chosen station, or -1. */
static int chosen(void)
{
    int row = tiku_scrollview_chosen(&rad->list);

    return row < 0 ? -1 : listed().first + row;
}

/** @brief List the group @p g, with the radio's station chosen when it is
 *         one of them. */
static void list(int g)
{
    int i = surface_tuner_find(rad->radio->url);

    rad->group = g;
    tiku_scrollview_init(&rad->list, ROW_H, 1);
    layout(tiku_window_content(rad->window));
    tiku_scrollview_set_count(&rad->list, listed().count, rad->well);
    if (g >= 0 && surface_tuner_group_of(i) == g) tiku_scrollview_select(&rad->list, i - listed().first, rad->well);
}

/** @brief Show the stations as they are now, and the group of the radio's
 *         own when it was set to another. */
static void sync(void)
{
    if (strcmp(rad->at, rad->radio->url) != 0) {
        int g = surface_tuner_group_of(surface_tuner_find(rad->radio->url));

        snprintf(rad->at, sizeof rad->at, "%s", rad->radio->url);
        list(g >= 0 && surface_tuner_group(g).shown ? g : rad->group);
    }
    if (rad->group < 0 || !listed().shown) list(surface_tuner_at());
    layout(tiku_window_content(rad->window));
    tiku_scrollview_set_count(&rad->list, listed().count, rad->well);
    if (!rad->volume.tracking) (void)tiku_slider_set(&rad->volume, rad->radio->volume);
}

static void toggle(void)
{
    if (surface_tuner_plays()) surface_tuner_stop();
    else if (chosen() >= 0) surface_tuner_play(chosen(), SURFACE_TUNER_WINDOW);
    else surface_tuner_start(SURFACE_TUNER_WINDOW);
}

/*---------------------------------------------------------------------------*/
/* LAYOUT                                                                    */
/*---------------------------------------------------------------------------*/

static void layout(tiku_rect_t r)
{
    int bh = tiku_ui_button_h(), big = bh + 10, x = r.x + PAD, right = r.x + r.w - PAD, y = r.y + PAD;
    int wide = tiku_ui_button_w("Add station...", 100), side = tiku_ui_button_w("Remove", 80);

    rad->bars = (tiku_rect_t){x, y, BARS_W, HEAD_H};
    rad->text = (tiku_rect_t){x + BARS_W + PAD, y, right - x - BARS_W - PAD, HEAD_H};
    y += HEAD_H + 8;
    tiku_dialog_begin(&rad->dialog, rad->adding ? RAD_SAVE : TIKU_DIALOG_NONE,
                      rad->adding ? RAD_CANCEL : TIKU_DIALOG_NONE);
    (void)tiku_dialog_add(&rad->dialog, RAD_PLAY, (tiku_rect_t){x, y, big, big}, TIKU_DIALOG_BUTTON, 1);
    rad->loud = (tiku_rect_t){x + big + 12, y + 5, bh, bh};
    rad->loud_line = (tiku_rect_t){rad->loud.x + bh, y + 8, right - rad->loud.x - bh, bh - 6};
    if (rad->loud_line.w > 180) rad->loud_line.w = 180;
    y += big + 8;
    rad->groups = (tiku_rect_t){x, y, right - x, 0};
    if (!rad->adding && surface_tuner_listed(1) >= 0) {
        int n = 1;

        while (surface_tuner_listed(n) >= 0) n++;
        rad->groups.h = GROUPS_H;
        for (int i = 0; i < n; i++) {
            int from = i * rad->groups.w / n, to = (i + 1) * rad->groups.w / n;

            (void)tiku_dialog_add(&rad->dialog, RAD_GROUP + surface_tuner_listed(i),
                                  (tiku_rect_t){x + from, y, to - from, GROUPS_H}, TIKU_DIALOG_BUTTON, 1);
        }
        y += GROUPS_H + 8;
    }
    rad->foot = (tiku_rect_t){r.x, r.y + r.h - PAD - bh, r.w, bh};
    rad->well = (tiku_rect_t){r.x + PAD, y, r.w - 2 * PAD, rad->foot.y - 8 - y};
    if (rad->well.h < 0) rad->well.h = 0;
    if (rad->adding) {
        int label = 70;

        rad->field[0] = (tiku_rect_t){x + label, y + 4, right - x - label, bh};
        rad->field[1] = (tiku_rect_t){x + label, y + 12 + bh, right - x - label, bh};
        (void)tiku_dialog_add(&rad->dialog, RAD_NAME, rad->field[0], TIKU_DIALOG_INPUT, 1);
        (void)tiku_dialog_add(&rad->dialog, RAD_ADDRESS, rad->field[1], TIKU_DIALOG_INPUT, 1);
        (void)tiku_dialog_add(&rad->dialog, RAD_SAVE, (tiku_rect_t){x, rad->foot.y, side, bh},
                              TIKU_DIALOG_BUTTON, rad->address.len > 0);
        (void)tiku_dialog_add(&rad->dialog, RAD_CANCEL, (tiku_rect_t){x + side + 8, rad->foot.y, side, bh},
                              TIKU_DIALOG_BUTTON, 1);
    } else {
        (void)tiku_dialog_add(&rad->dialog, RAD_ADD, (tiku_rect_t){x, rad->foot.y, wide, bh},
                              TIKU_DIALOG_BUTTON, surface_tuner_room());
        (void)tiku_dialog_add(&rad->dialog, RAD_REMOVE, (tiku_rect_t){x + wide + 8, rad->foot.y, side, bh},
                              TIKU_DIALOG_BUTTON, surface_tuner_edits() && chosen() >= 0 && chosen() < surface_tuner_own());
    }
    tiku_dialog_end(&rad->dialog);
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

static void draw_row(tiku_surface_t *s, tiku_rect_t r, int i, int selected, void *ctx)
{
    tiku_rgb_t ink = selected ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    surface_tuner_station_t station = surface_tuner_station(listed().first + i);
    int half = (r.w - 32) / 2, on = surface_tuner_plays() && !strcmp(station.url, rad->radio->url);

    (void)ctx;
    if (on) surface_audio_glyph(s, (tiku_rect_t){r.x + 2, r.y, r.h, r.h}, SURFACE_GLYPH_PLAY, ink);
    tiku_text_line_draw(s, (tiku_rect_t){r.x + 28, r.y, half - 8, r.h}, on ? TIKU_FONT_BOLD : 0, station.name, ink);
    tiku_text_line_draw(s, (tiku_rect_t){r.x + 28 + half, r.y, half, r.h}, 0,
                        station.note, tiku_dim(ink, selected ? TIKU_C_SELECT : TIKU_C_DOC));
}

static void draw_head(tiku_surface_t *s)
{
    int h = HEAD_H / 3, bad;
    tiku_rect_t t = {rad->text.x, rad->text.y, rad->text.w, h};
    char line[128];

    bad = surface_tuner_says(line, sizeof line);
    surface_audio_bars(s, rad->bars, rad->radio->player);
    if (!surface_tuner_plays() && !bad) {
        tiku_text_line_draw(s, t, TIKU_FONT_BOLD, "Radio", TIKU_C_TEXT);
        t.y += h;
        tiku_text_line_draw(s, t, 0, "Choose a station.", TIKU_C_TEXT);
        return;
    }
    tiku_text_line_draw(s, t, TIKU_FONT_BOLD, rad->radio->name, TIKU_C_TEXT);
    t.y += h;
    if (bad) {
        t.h = 2 * h;
        tiku_text_block_draw(s, t, 0, line, TIKU_C_DANGER, 2);
        return;
    }
    tiku_text_line_draw(s, t, 0, rad->radio->air.title, TIKU_C_TEXT);
    t.y += h;
    tiku_text_line_draw(s, t, 0, line, tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL));
}

static void draw_groups(tiku_surface_t *s)
{
    const char *name[SURFACE_TUNER_GROUPS];
    int n = 0, on = -1, held = -1, g;
    unsigned look = 0;

    if (!rad->groups.h) return;
    for (; (g = surface_tuner_listed(n)) >= 0; n++) {
        name[n] = surface_tuner_group(g).name;
        if (g == rad->group) on = n;
        if (tiku_dialog_pressed(&rad->dialog, RAD_GROUP + g)) held = n;
        if (tiku_dialog_focused(&rad->dialog, RAD_GROUP + g)) look = TIKU_S_FOCUS;
    }
    tiku_ui_segmented(s, rad->groups, name, n, on, held, look);
}

static void draw_form(tiku_surface_t *s)
{
    int focus = rad->dialog.focus;
    tiku_rect_t t = {rad->well.x, rad->field[0].y, 66, rad->field[0].h};

    tiku_ui_panel(s, rad->well);
    tiku_text_line_draw(s, t, 0, "Name:", TIKU_C_TEXT);
    t.y = rad->field[1].y;
    tiku_text_line_draw(s, t, 0, "Address:", TIKU_C_TEXT);
    tiku_ui_textfield_field(s, rad->field[0], &rad->name, &rad->name_input, focus == RAD_NAME ? TIKU_S_FOCUS : 0u);
    tiku_ui_textfield_field(s, rad->field[1], &rad->address, &rad->address_input,
                            focus == RAD_ADDRESS ? TIKU_S_FOCUS : 0u);
    t = (tiku_rect_t){rad->field[1].x, rad->field[1].y + rad->field[1].h + 8, rad->field[1].w, 0};
    t.h = rad->well.y + rad->well.h - t.y;
    if (t.h > 0)
        tiku_text_block_draw(s, t, 0, rad->refused[0] ? rad->refused :
                             "The address of the sound itself, which begins with http:// and sends MP3 or Ogg. "
                             "Stations can also be typed into Music/Stations.txt, one on a line: the address, "
                             "a space and the name.", rad->refused[0] ? TIKU_C_DANGER : TIKU_C_TEXT, 3);
}

static void draw(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    tiku_rect_t clip = s->clip;
    int plays = surface_tuner_plays();

    (void)w; (void)ctx;
    tiku_clip_set(s, r);
    layout(r);
    tiku_ui_panel(s, (tiku_rect_t){r.x, r.y, r.w, rad->well.y - r.y});
    tiku_ui_panel(s, (tiku_rect_t){r.x, rad->well.y, PAD, rad->well.h});
    tiku_ui_panel(s, (tiku_rect_t){r.x + r.w - PAD, rad->well.y, PAD, rad->well.h});
    tiku_ui_panel(s, (tiku_rect_t){r.x, rad->well.y + rad->well.h, r.w, r.y + r.h - rad->well.y - rad->well.h});
    draw_head(s);
    surface_audio_button(s, &rad->dialog, RAD_PLAY, plays ? SURFACE_GLYPH_STOP : SURFACE_GLYPH_PLAY,
                         plays ? "Stop" : "Play", 1);
    surface_audio_glyph(s, rad->loud, SURFACE_GLYPH_SPEAKER, TIKU_C_TEXT);
    surface_audio_track(s, rad->loud_line, &rad->volume, 1);
    for (int i = 0; i < rad->dialog.count; i++) {
        const tiku_dialog_control_t *c = &rad->dialog.control[i];
        const char *label = c->id == RAD_ADD ? "Add station..." : c->id == RAD_REMOVE ? "Remove" :
                            c->id == RAD_SAVE ? "Add" : c->id == RAD_CANCEL ? "Cancel" : NULL;

        if (label) tiku_ui_dialog_button(s, &rad->dialog, c->id, c->rect, label, c->enabled);
    }
    draw_groups(s);
    if (rad->adding) draw_form(s);
    else tiku_scrollview_draw(&rad->list, s, rad->well, 0, draw_row, NULL, SURFACE_TUNER_NONE);
    s->clip = clip;
}

/*---------------------------------------------------------------------------*/
/* INPUT                                                                     */
/*---------------------------------------------------------------------------*/

static void loud(int percent)
{
    surface_tuner_volume(tiku_slider_set(&rad->volume, percent));
}

static void open_form(void)
{
    rad->adding = 1;
    rad->refused[0] = '\0';
    tiku_field_start(&rad->name, "");
    tiku_field_start(&rad->address, "http://");
    rad->address.sel_a = rad->address.sel_b = rad->address.caret = rad->address.len;
    tiku_field_input_init(&rad->name_input);
    tiku_field_input_init(&rad->address_input);
    layout(tiku_window_content(rad->window));
    (void)tiku_dialog_focus(&rad->dialog, RAD_NAME);
}

static void save(void)
{
    const char *url = rad->address.text + strspn(rad->address.text, " ");
    char clean[TIKU_FIELD_MAX];
    int there;

    snprintf(clean, sizeof clean, "%s", url);
    clean[strcspn(clean, " \t")] = '\0';
    if (!strncmp(clean, "https:", 6)) {
        snprintf(rad->refused, sizeof rad->refused, "The radio plays addresses that begin with http://, not https://.");
    } else if ((there = surface_tuner_find(clean)) >= 0) {
        snprintf(rad->refused, sizeof rad->refused, "This station is in the list already, under %s.",
                 surface_tuner_group(surface_tuner_group_of(there)).name);
    } else if (!surface_tuner_add(rad->name.text, clean)) {
        snprintf(rad->refused, sizeof rad->refused, "This is no address of a station.");
    } else {
        rad->adding = 0;
        list(SURFACE_TUNER_YOURS);
        tiku_scrollview_select(&rad->list, surface_tuner_own() - 1, rad->well);
    }
}

/** @brief An event for one of the form's fields. */
static int form_event(const tiku_event_t *ev)
{
    int key = ev->type == TIKU_EVENT_KEY_DOWN, where = rad->dialog.focus;
    tiku_field_result_t res;

    if (key && (ev->key == TIKU_KEY_TAB || ev->key == TIKU_KEY_RETURN || ev->key == TIKU_KEY_ESCAPE)) return 0;
    if (ev->type == TIKU_EVENT_POINTER_DOWN)
        for (int i = 0; i < 2; i++)
            if (tiku_rect_contains(rad->field[i], ev->x, ev->y)) {
                where = i ? RAD_ADDRESS : RAD_NAME;
                (void)tiku_dialog_focus(&rad->dialog, where);
            }
    if (where != RAD_NAME && where != RAD_ADDRESS) return 0;
    res = where == RAD_NAME ? tiku_field_event(&rad->name, &rad->name_input, ev, rad->field[0], 1)
                            : tiku_field_event(&rad->address, &rad->address_input, ev, rad->field[1], 1);
    if (res == TIKU_FIELD_HANDLED && (key || ev->type == TIKU_EVENT_TEXT_INPUT)) rad->refused[0] = '\0';
    return res != TIKU_FIELD_IGNORED;
}

static int list_event(const tiku_event_t *ev)
{
    int row, taken = surface_audio_list_event(&rad->list, rad->well, ev, &row);

    if (row >= 0) surface_tuner_play(listed().first + row, SURFACE_TUNER_WINDOW);
    return taken;
}

static int key(const tiku_event_t *ev)
{
    if (ev->modifiers & TIKU_MOD_CMD) return 0;
    if (ev->key == ' ') toggle();
    else if (ev->key == '+' || ev->key == '=') loud(rad->radio->volume + 5);
    else if (ev->key == '-') loud(rad->radio->volume - 5);
    else return 0;
    return 1;
}

static int event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_dialog_result_t res;
    int taken;

    (void)ctx;
    layout(tiku_window_content(w));
    taken = surface_audio_track_event(&rad->volume, rad->loud_line, ev);
    if (taken) surface_tuner_volume(rad->volume.value);
    taken = taken || (rad->adding ? form_event(ev) : ev->type == TIKU_EVENT_KEY_DOWN && key(ev));
    if (!taken) {
        res = tiku_dialog_event(&rad->dialog, ev);
        taken = res.taken;
        if (res.activated == RAD_PLAY) toggle();
        else if (res.activated == RAD_ADD) open_form();
        else if (res.activated == RAD_REMOVE) surface_tuner_remove(chosen());
        else if (res.activated == RAD_SAVE) save();
        else if (res.activated == RAD_CANCEL) rad->adding = 0;
        else if (res.activated >= RAD_GROUP) list(res.activated - RAD_GROUP);
    }
    if (!taken && !rad->adding) taken = list_event(ev);
    if (taken) *rad->dirty = 1;
    return taken;
}

/*---------------------------------------------------------------------------*/
/* THE WINDOW                                                                */
/*---------------------------------------------------------------------------*/

void surface_radio_tick(int64_t now)
{
    const surface_tuner_t *radio;

    surface_tuner_tick(now);
    if (!rad || !rad->window) return;
    radio = rad->radio;
    if (radio->changes != rad->seen) {
        rad->seen = radio->changes;
        sync();
        rad->damage(rad->window, tiku_window_content(rad->window));
    } else if (!rad->window->minimized) {
        if (radio->air.titles != rad->titles) rad->damage(rad->window, rad->text);
        if (radio->sound.state == SURFACE_AUDIO_PLAYING && now - rad->drawn >= SURFACE_AUDIO_BARS_US) {
            rad->drawn = now;
            rad->damage(rad->window, rad->bars);
        }
    }
    rad->titles = radio->air.titles;
}

/** @brief The window closes, and what was started in it ends. */
static void gone(tiku_window_t *w, void *ctx)
{
    (void)w; (void)ctx;
    surface_tuner_left(SURFACE_TUNER_WINDOW);
    rad->adding = 0;
    rad->window = NULL;
}

tiku_window_t *surface_radio_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                  void (*damage)(tiku_window_t *window, tiku_rect_t rect))
{
    if (!surface_tuner_use() || (!rad && (rad = calloc(1, sizeof *rad)) == NULL)) return NULL;
    rad->workspace = workspace;
    rad->dirty = dirty;
    rad->damage = damage;
    rad->radio = surface_tuner_use();
    if (!rad->window) {
        tiku_rect_t frame = tiku_inset(area, 2);

        if (frame.w > 500) frame.w = 500;
        if (frame.h > 460) frame.h = 460;
        rad->window = tiku_workspace_open(workspace, "Radio", frame, draw, rad, rad);
        if (!rad->window) return NULL;
        tiku_window_set_handlers(rad->window, event, NULL, gone);
        tiku_window_set_opaque(rad->window, 1);
        tiku_dialog_init(&rad->dialog);
        tiku_scrollview_init(&rad->list, ROW_H, 1);
        tiku_slider_init(&rad->volume, 0, 100, rad->radio->volume, 5);
        rad->at[0] = '\0';
        rad->group = -1;
        rad->seen = rad->radio->changes;
        sync();
    }
    tiku_workspace_activate(workspace, rad->window);
    *dirty = 1;
    return rad->window;
}
