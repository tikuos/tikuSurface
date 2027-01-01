/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio.c - TikuRadio
 *
 * Plays stations of the Internet: a list that comes with the program, and
 * those the user adds, which are kept in ~/Music/Stations.txt.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio.h"
#include "audio_controls.h"
#include "browser_http.h"
#include "radio_stream.h"
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_scrollview.h"
#include "tiku_scrollview_paint.h"
#include "tiku_text_layout_paint.h"
#include "tiku_work.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define MAX_OWN 40              /* stations the user adds */
#define ROW_H 26
#define PAD 10
#define BARS_W 104
#define HEAD_H 72
#define KEPT_NAME ".radio"
#define LIST_NAME "Stations.txt"
#define LIST_TEXT (MAX_OWN * (SURFACE_BROWSER_URL_MAX + 50u))

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { RAD_PLAY = 1, RAD_ADD, RAD_REMOVE, RAD_NAME, RAD_ADDRESS, RAD_SAVE, RAD_CANCEL };

typedef struct {
    char name[48];
    char url[TIKU_FIELD_MAX];
} station_t;

/** @brief The user's stations and the settings, read on a worker. */
typedef struct {
    char stations[LIST_TEXT];
    char kept[TIKU_FIELD_MAX + 8];
} listing_t;

/** @brief TikuRadio's state; only the desktop's loop touches it. */
typedef struct {
    tiku_workspace_t *workspace;
    tiku_window_t *window;
    int *dirty;
    void (*damage)(tiku_window_t *window, tiku_rect_t rect);
    tiku_dialog_t dialog;
    tiku_slider_t volume;
    tiku_scrollview_t list;
    tiku_rect_t bars, text, loud, loud_line, well, foot;
    tiku_rect_t field[2];
    station_t own[MAX_OWN];
    char *others;               /* the lines of the file that are no stations */
    int owns, read, listing;    /* read: the user's stations are known */
    int whole;                  /* all of the file was read: it may be written */
    int adding;                 /* the form stands in the list's place */
    tiku_field_t name, address;
    tiku_field_input_t name_input, address_input;
    char refused[96];           /* why the form was not taken */
    surface_audio_player_t *player;
    surface_audio_status_t st;
    uint32_t stream;            /* its number, for what it says of itself */
    surface_radio_status_t air;
    station_t now;              /* what plays, or played last */
    char why[96];               /* why it did not begin */
    int64_t drawn;
} radio_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

#define WORLD "http://playerservices.streamtheworld.com/api/livestream-redirect/"

/* Each offers MP3 over plain HTTP to any player. */
static const struct { const char *name, *note, *url; } stations[] = {
    {"Kiss92", "Singapore, pop", WORLD "KISS_92.mp3"},
    {"ONE FM 91.3", "Singapore, classic hits", WORLD "ONE_FM_913.mp3"},
    {"Money FM 89.3", "Singapore, business talk", WORLD "MONEY_893.mp3"},
    {"BBC World Service", "News", "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service"},
    {"NPR", "News from the United States", "http://npr-ice.streamguys1.com/live.mp3"},
    {"WNYC", "New York, talk", "http://fm939.wnyc.org/wnycfm"},
    {"Deutschlandfunk", "News in German", "http://st01.sslstream.dlf.de/dlf/01/128/mp3/stream.mp3"},
    {"Radio Paradise", "Rock and more", "http://stream.radioparadise.com/mp3-128"},
    {"FIP", "Paris, every kind of music", "http://icecast.radiofrance.fr/fip-midfi.mp3"},
    {"FIP Jazz", "Jazz", "http://icecast.radiofrance.fr/fipjazz-midfi.mp3"},
    {"Radio Swiss Jazz", "Jazz", "http://stream.srg-ssr.ch/m/rsj/mp3_128"},
    {"Radio Swiss Classic", "Classical", "http://stream.srg-ssr.ch/m/rsc_de/mp3_128"},
    {"France Musique", "Classical", "http://icecast.radiofrance.fr/francemusique-midfi.mp3"},
    {"Classic FM", "Classical", "http://media-ice.musicradio.com/ClassicFMMP3"},
    {"WQXR", "New York, classical", "http://stream.wqxr.org/wqxr"},
    {"SomaFM Groove Salad", "Ambient", "http://ice1.somafm.com/groovesalad-128-mp3"},
    {"SomaFM Drone Zone", "Ambient space", "http://ice1.somafm.com/dronezone-128-mp3"},
    {"SomaFM Secret Agent", "Lounge", "http://ice1.somafm.com/secretagent-128-mp3"},
};
#define GIVEN ((int)(sizeof stations / sizeof *stations))

static radio_t *rad;                    /* from the first opening on */

/*---------------------------------------------------------------------------*/
/* THE STATIONS                                                              */
/*---------------------------------------------------------------------------*/

/** @brief The list has the user's stations first, then the given ones. */
static int count(void) { return rad->owns + GIVEN; }

static const char *name_at(int i) { return i < rad->owns ? rad->own[i].name : stations[i - rad->owns].name; }
static const char *url_at(int i) { return i < rad->owns ? rad->own[i].url : stations[i - rad->owns].url; }

static int find(const char *url)
{
    for (int i = 0; i < count(); i++)
        if (!strcmp(url_at(i), url)) return i;
    return -1;
}

/** @brief Add a station of the user's. @return 0 when there is no room, or
 *         the address is none. */
static int add(const char *name, const char *url)
{
    surface_browser_url_t parsed;
    station_t *to = &rad->own[rad->owns];

    if (rad->owns >= MAX_OWN || !surface_browser_url_parse(url, &parsed) ||
        parsed.scheme != SURFACE_BROWSER_SCHEME_HTTP) return 0;
    snprintf(to->url, sizeof to->url, "%s", url);
    surface_audio_text(to->name, sizeof to->name, name[0] ? name : parsed.host,
                       strlen(name[0] ? name : parsed.host));
    rad->owns++;
    return 1;
}

/** @brief Take the file's lines: an address, a space and a name. Other
 *         lines are put aside, for when the file is written again. */
static void take(char *text)
{
    size_t length = strlen(text), n = 0;
    char *line = text, *end;

    rad->owns = 0;
    rad->others = malloc(length + 2u);
    rad->whole = rad->others && length < LIST_TEXT - 1u;
    if (rad->others) rad->others[0] = '\0';
    while (line && *line) {
        char url[TIKU_FIELD_MAX];
        size_t run;

        if ((end = strchr(line, '\n')) != NULL) *end++ = '\0';
        line[strcspn(line, "\r")] = '\0';
        run = strcspn(line, " \t");
        snprintf(url, sizeof url, "%.*s", (int)run, line);
        if ((run >= sizeof url || !add(line + run + strspn(line + run, " \t"), url)) && rad->others)
            n += (size_t)sprintf(rad->others + n, "%s\n", line);
        line = end;
    }
}

static void keep_stations(void)
{
    size_t max = LIST_TEXT + strlen(rad->others), n = 0;
    char *text = malloc(max);

    if (!text) return;
    text[0] = '\0';
    for (int i = 0; i < rad->owns; i++)
        n += (size_t)snprintf(text + n, max - n, "%s %s\n", rad->own[i].url, rad->own[i].name);
    snprintf(text + n, max - n, "%s", rad->others);
    surface_audio_keep(LIST_NAME, text);
    free(text);
}

static void keep(void)
{
    char text[sizeof rad->now.url + 16];

    snprintf(text, sizeof text, "%d %s\n", rad->volume.value, rad->now.url);
    surface_audio_keep(KEPT_NAME, text);
}

static void list_run(void *ctx)
{
    listing_t *job = ctx;

    (void)surface_audio_kept(LIST_NAME, job->stations, sizeof job->stations);
    (void)surface_audio_kept(KEPT_NAME, job->kept, sizeof job->kept);
}

static void list_done(void *ctx)
{
    listing_t *job = ctx;
    char *url;
    long volume;
    int i;

    if (!rad->window || rad->read) return;
    rad->read = 1;
    take(job->stations);
    tiku_scrollview_set_count(&rad->list, count(), rad->well);
    volume = strtol(job->kept, &url, 10);
    if (url != job->kept) {
        (void)tiku_slider_set(&rad->volume, (int)volume);
        if (rad->player) surface_audio_player_volume(rad->player, (unsigned)rad->volume.value);
        url += strspn(url, " ");
        url[strcspn(url, "\n")] = '\0';
        if (!rad->player && (i = find(url)) >= 0) tiku_scrollview_select(&rad->list, i, rad->well);
    }
    *rad->dirty = 1;
}

static void list_free(void *ctx)
{
    free(ctx);
    rad->listing = 0;
}

static void read_list(void)
{
    listing_t *job;
    tiku_work_job_t work = {list_run, list_done, list_free, NULL, "radio"};

    if (rad->listing || rad->read || (job = calloc(1, sizeof *job)) == NULL) return;
    work.ctx = job;
    if (tiku_work_post(&work) != 0) {
        free(job);
        return;
    }
    rad->listing = 1;
}

/*---------------------------------------------------------------------------*/
/* PLAYING                                                                   */
/*---------------------------------------------------------------------------*/

static int32_t air_read(void *ctx, void *out, uint32_t max)
{
    return surface_radio_read(*(const uint32_t *)ctx, out, max);    /* -1 is SURFACE_AUDIO_WAIT */
}

static void air_starved(void *ctx) { surface_radio_starved(*(const uint32_t *)ctx); }

static int air_open(void *ctx, surface_audio_source_t *source, char *why, size_t max)
{
    (void)why; (void)max;
    *source = (surface_audio_source_t){air_read, NULL, ctx, 0, air_starved};
    return 0;
}

static void air_close(void *ctx)
{
    surface_radio_stop(*(const uint32_t *)ctx);
    free(ctx);
}

static void stop(void)
{
    surface_radio_stop(rad->stream);
    surface_audio_player_close(rad->player);
    rad->player = NULL;
    rad->stream = 0;
    memset(&rad->st, 0, sizeof rad->st);
    memset(&rad->air, 0, sizeof rad->air);
    rad->why[0] = '\0';
}

static void play(int i)
{
    uint32_t *id = malloc(sizeof *id);
    surface_audio_input_t input = {air_open, air_close, id};

    stop();
    *rad->dirty = 1;
    if (!id) return;
    snprintf(rad->now.name, sizeof rad->now.name, "%s", name_at(i));
    snprintf(rad->now.url, sizeof rad->now.url, "%s", url_at(i));
    tiku_scrollview_select(&rad->list, i, rad->well);
    *id = rad->stream = surface_radio_start(rad->now.url, rad->why, sizeof rad->why);
    if (!*id) {
        free(id);
        return;
    }
    rad->player = surface_audio_player_open(&input, 1, (unsigned)rad->volume.value);
    if (!rad->player) snprintf(rad->why, sizeof rad->why, "There is not enough memory for the radio.");
    keep();
}

/** @brief Nothing more will come of what was started. */
static int failed(void)
{
    return rad->player && (rad->st.state == SURFACE_AUDIO_BROKEN || rad->st.state == SURFACE_AUDIO_ENDED);
}

static void toggle(void)
{
    int chosen = tiku_scrollview_chosen(&rad->list);

    if (rad->player && !failed()) stop();
    else play(chosen >= 0 ? chosen : 0);
}

/*---------------------------------------------------------------------------*/
/* LAYOUT                                                                    */
/*---------------------------------------------------------------------------*/

static void layout(tiku_rect_t r)
{
    int bh = tiku_ui_button_h(), big = bh + 10, x = r.x + PAD, right = r.x + r.w - PAD, y = r.y + PAD;
    int wide = tiku_ui_button_w("Add station...", 100), side = tiku_ui_button_w("Remove", 80);
    int chosen = tiku_scrollview_chosen(&rad->list);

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
                              TIKU_DIALOG_BUTTON, rad->whole && rad->owns < MAX_OWN);
        (void)tiku_dialog_add(&rad->dialog, RAD_REMOVE, (tiku_rect_t){x + wide + 8, rad->foot.y, side, bh},
                              TIKU_DIALOG_BUTTON, rad->whole && chosen >= 0 && chosen < rad->owns);
    }
    tiku_dialog_end(&rad->dialog);
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

static void draw_row(tiku_surface_t *s, tiku_rect_t r, int i, int selected, void *ctx)
{
    tiku_rgb_t ink = selected ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    int half = (r.w - 32) / 2, on = rad->player && !failed() && !strcmp(url_at(i), rad->now.url);

    (void)ctx;
    if (on) surface_audio_glyph(s, (tiku_rect_t){r.x + 2, r.y, r.h, r.h}, SURFACE_GLYPH_PLAY, ink);
    tiku_text_line_draw(s, (tiku_rect_t){r.x + 28, r.y, half - 8, r.h}, on ? TIKU_FONT_BOLD : 0, name_at(i), ink);
    tiku_text_line_draw(s, (tiku_rect_t){r.x + 28 + half, r.y, half, r.h}, 0,
                        i < rad->owns ? "Added by you" : stations[i - rad->owns].note,
                        tiku_dim(ink, selected ? TIKU_C_SELECT : TIKU_C_DOC));
}

/** @brief What the radio does, in a few words, or why it does not play.
 *  @return nonzero for a reason. */
static int state_text(char *out, size_t max)
{
    if (rad->why[0]) {
        snprintf(out, max, "%s", rad->why);
        return 1;
    }
    if (rad->air.state == SURFACE_RADIO_ERROR && rad->st.state != SURFACE_AUDIO_PLAYING) {
        snprintf(out, max, "%s", rad->air.why);
        return 1;
    }
    if (rad->st.state == SURFACE_AUDIO_BROKEN) {
        snprintf(out, max, "%s", rad->st.why);
        return 1;
    }
    if (rad->st.state == SURFACE_AUDIO_PLAYING) surface_audio_kind(out, max, &rad->st.info);
    else if (rad->air.state == SURFACE_RADIO_ON) snprintf(out, max, "Buffering...");
    else if (rad->air.state == SURFACE_RADIO_LOST) snprintf(out, max, "Connection lost, trying again...");
    else snprintf(out, max, "Connecting...");
    return 0;
}

static void draw_head(tiku_surface_t *s)
{
    int h = HEAD_H / 3, bad;
    tiku_rect_t t = {rad->text.x, rad->text.y, rad->text.w, h};
    char line[128];

    surface_audio_bars(s, rad->bars, rad->player);
    if (!rad->player && !rad->why[0]) {
        tiku_text_line_draw(s, t, TIKU_FONT_BOLD, "TikuRadio", TIKU_C_TEXT);
        t.y += h;
        tiku_text_line_draw(s, t, 0, "Choose a station.", TIKU_C_TEXT);
        return;
    }
    tiku_text_line_draw(s, t, TIKU_FONT_BOLD, rad->now.name, TIKU_C_TEXT);
    t.y += h;
    bad = state_text(line, sizeof line);
    if (bad) {
        t.h = 2 * h;
        tiku_text_block_draw(s, t, 0, line, TIKU_C_DANGER, 2);
        return;
    }
    tiku_text_line_draw(s, t, 0, rad->air.title, TIKU_C_TEXT);
    t.y += h;
    tiku_text_line_draw(s, t, 0, line, tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL));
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
    int plays = rad->player && !failed();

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
    if (rad->adding) draw_form(s);
    else tiku_scrollview_draw(&rad->list, s, rad->well, 0, draw_row, NULL, "");
    s->clip = clip;
}

/*---------------------------------------------------------------------------*/
/* INPUT                                                                     */
/*---------------------------------------------------------------------------*/

static void set_volume(int value)
{
    (void)tiku_slider_set(&rad->volume, value);
    if (rad->player) surface_audio_player_volume(rad->player, (unsigned)rad->volume.value);
}

static int drag(const tiku_event_t *ev)
{
    if (ev->type == TIKU_EVENT_POINTER_DOWN && tiku_rect_contains(rad->loud_line, ev->x, ev->y)) {
        (void)tiku_slider_press(&rad->volume, rad->loud_line, ev->x);
        set_volume(rad->volume.value);
        return 1;
    }
    if (!rad->volume.tracking || (ev->type != TIKU_EVENT_POINTER_MOVE && ev->type != TIKU_EVENT_POINTER_UP))
        return 0;
    (void)tiku_slider_drag(&rad->volume, rad->loud_line, ev->x);
    set_volume(rad->volume.value);
    if (ev->type == TIKU_EVENT_POINTER_UP) {
        tiku_slider_release(&rad->volume);
        keep();
    }
    return 1;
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

    snprintf(clean, sizeof clean, "%s", url);
    clean[strcspn(clean, " \t")] = '\0';
    if (!strncmp(clean, "https:", 6)) {
        snprintf(rad->refused, sizeof rad->refused, "The radio plays addresses that begin with http://, not https://.");
    } else if (find(clean) >= 0) {
        snprintf(rad->refused, sizeof rad->refused, "This station is in the list already.");
    } else if (!add(rad->name.text, clean)) {
        snprintf(rad->refused, sizeof rad->refused, "This is no address of a station.");
    } else {
        rad->adding = 0;
        keep_stations();
        tiku_scrollview_set_count(&rad->list, count(), rad->well);
        tiku_scrollview_select(&rad->list, rad->owns - 1, rad->well);
    }
}

static void drop(int i)
{
    if (i < 0 || i >= rad->owns) return;
    memmove(&rad->own[i], &rad->own[i + 1], (size_t)(rad->owns - i - 1) * sizeof rad->own[0]);
    rad->owns--;
    keep_stations();
    tiku_scrollview_set_count(&rad->list, count(), rad->well);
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
    /* A press that ends on its row without moving the list plays it. */
    int tapped = ev->type == TIKU_EVENT_POINTER_UP && rad->list.drag_mode == 1 ? rad->list.drag_press_row : -1;
    tiku_scrollview_result_t res = tiku_scrollview_event(&rad->list, ev, rad->well, 1);
    tiku_rect_t rows, bar;

    tiku_scrollview_layout(&rad->list, rad->well, &rows, &bar);
    if (tapped >= 0 && tiku_list_at(&rad->list.list, rows, ev->x, ev->y) != tapped) tapped = -1;
    if (ev->type == TIKU_EVENT_KEY_DOWN && res.activated >= 0) tapped = res.activated;
    if (tapped >= 0) play(tapped);
    return res.handled;
}

static int key(const tiku_event_t *ev)
{
    if (ev->modifiers & TIKU_MOD_CMD) return 0;
    if (ev->key == ' ') toggle();
    else if (ev->key == '+' || ev->key == '=') set_volume(rad->volume.value + 5);
    else if (ev->key == '-') set_volume(rad->volume.value - 5);
    else return 0;
    if (ev->key != ' ') keep();
    return 1;
}

static int event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_dialog_result_t res;
    int taken;

    (void)ctx;
    layout(tiku_window_content(w));
    taken = drag(ev) || (rad->adding ? form_event(ev) : ev->type == TIKU_EVENT_KEY_DOWN && key(ev));
    if (!taken) {
        res = tiku_dialog_event(&rad->dialog, ev);
        taken = res.taken;
        if (res.activated == RAD_PLAY) toggle();
        else if (res.activated == RAD_ADD) open_form();
        else if (res.activated == RAD_REMOVE) drop(tiku_scrollview_chosen(&rad->list));
        else if (res.activated == RAD_SAVE) save();
        else if (res.activated == RAD_CANCEL) rad->adding = 0;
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
    int state, air;
    uint32_t titles;

    if (!rad || !rad->window || !rad->player) return;
    state = rad->st.state;
    air = rad->air.state;
    titles = rad->air.titles;
    surface_audio_player_tick(rad->player, now);
    surface_audio_player_status(rad->player, &rad->st);
    if (rad->stream) surface_radio_status(rad->stream, rad->st.ahead, &rad->air);
    if (failed()) {             /* what the stream said last stays on show */
        surface_radio_stop(rad->stream);
        rad->stream = 0;
    }
    if (rad->st.state == SURFACE_AUDIO_PAUSED) {     /* another player took the speaker */
        stop();
        *rad->dirty = 1;
        return;
    }
    if (rad->st.state != state || rad->air.state != air) {
        *rad->dirty = 1;
    } else if (rad->damage && !rad->window->minimized) {
        if (rad->air.titles != titles) rad->damage(rad->window, rad->text);
        if (rad->st.state == SURFACE_AUDIO_PLAYING && now - rad->drawn >= SURFACE_AUDIO_BARS_US) {
            rad->drawn = now;
            rad->damage(rad->window, rad->bars);
        }
    }
}

/** @brief The window closes: silence, and the connection ends. */
static void gone(tiku_window_t *w, void *ctx)
{
    (void)w; (void)ctx;
    stop();
    rad->adding = 0;
    rad->window = NULL;
}

tiku_window_t *surface_radio_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                  void (*damage)(tiku_window_t *window, tiku_rect_t rect))
{
    if (!rad && (rad = calloc(1, sizeof *rad)) == NULL) return NULL;
    rad->workspace = workspace;
    rad->dirty = dirty;
    rad->damage = damage;
    if (!rad->window) {
        tiku_rect_t frame = tiku_inset(area, 2);

        if (frame.w > 500) frame.w = 500;
        if (frame.h > 460) frame.h = 460;
        rad->window = tiku_workspace_open(workspace, "TikuRadio", frame, draw, rad, rad);
        if (!rad->window) return NULL;
        tiku_window_set_handlers(rad->window, event, NULL, gone);
        tiku_window_set_opaque(rad->window, 1);
        tiku_dialog_init(&rad->dialog);
        tiku_scrollview_init(&rad->list, ROW_H, 1);
        if (!rad->read) tiku_slider_init(&rad->volume, 0, 100, SURFACE_AUDIO_VOLUME, 5);
        layout(tiku_window_content(rad->window));
        tiku_scrollview_set_count(&rad->list, count(), rad->well);
        read_list();
    }
    tiku_workspace_activate(workspace, rad->window);
    *dirty = 1;
    return rad->window;
}
