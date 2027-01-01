/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * music.c - Music
 *
 * Lists the songs in ~/Music and in the SD card's folder Music, with the
 * folders in them, and plays one after the other.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "music.h"
#include "audio_controls.h"
#include "bridge.h"
#include "tiku_dialog.h"
#include "tiku_font.h"
#include "tiku_model.h"
#include "tiku_scrollview.h"
#include "tiku_scrollview_paint.h"
#include "tiku_text_layout_paint.h"
#include "tiku_work.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define MAX_SONGS 500
#define MAX_FOLDERS 64
#define PATH_BYTES 224
#define ROW_H 26
#define PAD 10
#define BARS_W 104
#define HEAD_H 72
#define STEP_MS 10000u          /* an arrow key's step */
#define AGAIN_MS 3000u          /* later in a song, "previous" starts it over */
#define PAST 64                 /* songs "previous" finds again in shuffled order */
#define FAILED_US 2000000       /* a song that does not play is shown so long */
#define KEPT_NAME ".player"
#ifndef CARD_ROOT
#define CARD_ROOT "/Card"
#endif

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { MUS_PREVIOUS = 1, MUS_PLAY, MUS_NEXT, MUS_SHUFFLE, MUS_REPEAT };
enum { UNREAD, READ, UNPLAYABLE };

/** @brief One song of the list. */
typedef struct {
    char path[PATH_BYTES];
    char title[96], artist[64];     /* title: the file's name until it is read */
    uint32_t duration;
    uint8_t state, heard;           /* heard: played since the shuffle began */
} song_t;

/** @brief The songs found on a worker, and the settings with the first list. */
typedef struct {
    song_t *song;
    int songs, settings;
    char kept[64];
} listing_t;

/** @brief Music's state; only the desktop's loop touches it. */
typedef struct {
    tiku_workspace_t *workspace;
    tiku_window_t *window;
    int *dirty;
    void (*damage)(tiku_window_t *window, tiku_rect_t rect);
    tiku_dialog_t dialog;
    tiku_slider_t track, volume;
    tiku_scrollview_t list;
    tiku_rect_t bars, text, line, at, of, loud, loud_line, well;
    song_t *song;
    int songs, listing, settled;
    unsigned card;                  /* the card's changes when the list was asked for */
    surface_audio_player_t *player, *reader;
    surface_audio_status_t st;
    song_t now;                     /* what plays */
    int current;                    /* its place in the list, or -1 */
    int shuffle, repeat;
    int past[PAST], pasts;
    int failures;                   /* songs in a row that did not play */
    int64_t failed, drawn;
    uint32_t shown_second;
    unsigned random;
} music_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static music_t *mus;                    /* from the first opening on */

/*---------------------------------------------------------------------------*/
/* THE FOLDERS                                                               */
/*---------------------------------------------------------------------------*/

static int is_song(const char *name)
{
    static const char *const ends[] = {"mp3", "ogg", "oga", "opus", "flac", "wav"};
    const char *dot = strrchr(name, '.');

    for (unsigned i = 0; dot && i < sizeof ends / sizeof *ends; i++)
        if (!strcasecmp(dot + 1, ends[i])) return 1;
    return 0;
}

/** @brief The file's name without its folder and its ending. */
static void name_of(char *out, size_t max, const char *path)
{
    const char *name = strrchr(path, '/'), *dot;

    name = name ? name + 1 : path;
    dot = strrchr(name, '.');
    surface_audio_text(out, max, name, dot && dot > name ? (size_t)(dot - name) : strlen(name));
}

/* The path comes first in a song. */
static int by_path(const void *a, const void *b) { return strcasecmp(a, b); }

/** @brief On a worker: every song under the two folders, one folder open at
 *         a time. */
static void list_run(void *ctx)
{
    listing_t *job = ctx;
    char (*folder)[PATH_BYTES] = calloc(MAX_FOLDERS, sizeof *folder);
    int folders = 2;

    if (job->settings) (void)surface_audio_kept(KEPT_NAME, job->kept, sizeof job->kept);
    job->song = malloc(MAX_SONGS * sizeof *job->song);
    if (!folder || !job->song) {
        free(folder);
        return;
    }
    surface_audio_home(folder[0], sizeof *folder, "");
    snprintf(folder[1], sizeof *folder, "%s/Music", CARD_ROOT);
    for (int i = 0; i < folders; i++) {
        DIR *dp = opendir(folder[i]);
        struct dirent *d;

        while (dp && (d = readdir(dp)) != NULL && job->songs < MAX_SONGS) {
            char path[PATH_BYTES];
            struct stat st;
            int n = snprintf(path, sizeof path, "%s/%s", folder[i], d->d_name);

            if (d->d_name[0] == '.' || n < 0 || n >= (int)sizeof path) continue;
            if (is_song(d->d_name)) {
                song_t *s = &job->song[job->songs++];

                memset(s, 0, sizeof *s);
                memcpy(s->path, path, (size_t)n + 1u);
                name_of(s->title, sizeof s->title, path);
            } else if (folders < MAX_FOLDERS && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
                memcpy(folder[folders++], path, (size_t)n + 1u);
            }
        }
        if (dp) (void)closedir(dp);
    }
    free(folder);
    qsort(job->song, (size_t)job->songs, sizeof *job->song, by_path);
}

static int find(const char *path)
{
    const song_t *s = mus->songs ? bsearch(path, mus->song, (size_t)mus->songs, sizeof *s, by_path) : NULL;

    return s ? (int)(s - mus->song) : -1;
}

/** @brief Take the settings: volume, shuffle and repeat. */
static void settle(const char *text)
{
    int volume, shuffle, repeat;

    if (mus->settled) return;
    mus->settled = 1;
    if (sscanf(text, "%d %d %d", &volume, &shuffle, &repeat) != 3) return;
    (void)tiku_slider_set(&mus->volume, volume);
    mus->shuffle = shuffle == 1;
    mus->repeat = repeat == 1;
    if (mus->player) surface_audio_player_volume(mus->player, (unsigned)mus->volume.value);
}

/** @brief On the loop: the new list, with what is known of its songs. */
static void list_done(void *ctx)
{
    listing_t *job = ctx;
    song_t *old = mus->song;
    int count = mus->songs, chosen = tiku_scrollview_chosen(&mus->list);
    char path[PATH_BYTES] = "";

    if (!mus->window || !job->song) return;
    if (chosen >= 0 && chosen < count) memcpy(path, old[chosen].path, sizeof path);
    mus->song = job->song;
    mus->songs = job->songs;
    job->song = NULL;
    for (int i = 0; i < count; i++) {
        int k = find(old[i].path);

        if (k >= 0) mus->song[k] = old[i];
    }
    free(old);
    mus->pasts = 0;              /* they are places in the old list */
    mus->current = mus->player ? find(mus->now.path) : -1;
    tiku_scrollview_set_count(&mus->list, mus->songs, mus->well);
    if (path[0] && (chosen = find(path)) >= 0) tiku_scrollview_select(&mus->list, chosen, mus->well);
    if (job->settings) settle(job->kept);
    *mus->dirty = 1;
}

static void list_free(void *ctx)
{
    free(((listing_t *)ctx)->song);
    free(ctx);
    mus->listing = 0;
}

static void stop_reading(void)
{
    surface_audio_player_close(mus->reader);
    mus->reader = NULL;
}

static void refresh(void)
{
    const unsigned card = surface_desktop_card_foreign();   /* before the folders are read */
    listing_t *job;
    tiku_work_job_t work = {list_run, list_done, list_free, NULL, "music"};

    if (mus->listing || (job = calloc(1, sizeof *job)) == NULL) return;
    job->settings = !mus->settled;
    work.ctx = job;
    if (tiku_work_post(&work) != 0) {
        free(job);
        return;
    }
    stop_reading();             /* its place in the list may change */
    mus->listing = 1;
    mus->card = card;
}

static void keep(void)
{
    char text[32];

    mus->settled = 1;
    snprintf(text, sizeof text, "%d %d %d\n", mus->volume.value, mus->shuffle, mus->repeat);
    surface_audio_keep(KEPT_NAME, text);
}

/*---------------------------------------------------------------------------*/
/* PLAYING                                                                   */
/*---------------------------------------------------------------------------*/

static void stop(void)
{
    surface_audio_player_close(mus->player);
    mus->player = NULL;
    memset(&mus->st, 0, sizeof mus->st);
}

static void start(const song_t *song, int index)
{
    stop();
    mus->now = *song;
    mus->current = index;
    mus->failed = 0;
    mus->shown_second = 0;
    tiku_slider_init(&mus->track, 0, 1, 0, 1);
    mus->player = surface_audio_player_file(song->path, 1, (unsigned)mus->volume.value);
    if (index >= 0) {
        mus->song[index].heard = 1;
        tiku_scrollview_select(&mus->list, index, mus->well);
    }
    *mus->dirty = 1;
}

/** @brief Play song @p i, and remember the one before it. */
static void play(int i)
{
    if (i < 0 || i >= mus->songs) return;
    if (mus->current >= 0 && mus->current != i) {
        if (mus->pasts == PAST) memmove(mus->past, mus->past + 1, sizeof mus->past - sizeof *mus->past);
        else mus->pasts++;
        mus->past[mus->pasts - 1] = mus->current;
    }
    start(&mus->song[i], i);
}

/** @brief A song not heard since the shuffle began, or -1. */
static int drawn_song(void)
{
    int left = 0, pick;

    for (int i = 0; i < mus->songs; i++) left += !mus->song[i].heard;
    if (!left) return -1;
    mus->random = mus->random * 1103515245u + 12345u;
    pick = (int)((mus->random >> 16) % (unsigned)left);
    for (int i = 0; i < mus->songs; i++)
        if (!mus->song[i].heard && pick-- == 0) return i;
    return -1;
}

/** @brief The song after this one, or -1 after the last; @p wanted when the
 *         user asks for it, who gets the first one again. */
static int following(int wanted)
{
    int i;

    if (!mus->songs) return -1;
    if (!mus->shuffle) {
        i = mus->current + 1;
        return i < mus->songs ? i : mus->repeat || wanted ? 0 : -1;
    }
    if ((i = drawn_song()) >= 0 || (!mus->repeat && !wanted)) return i;
    for (i = 0; i < mus->songs; i++) mus->song[i].heard = i == mus->current && mus->songs > 1;
    return drawn_song();
}

static void previous(void)
{
    if (mus->player && (mus->st.position >= AGAIN_MS || (!mus->pasts && mus->current <= 0))) {
        surface_audio_player_seek(mus->player, 0);
    } else if (mus->pasts) {
        int i = mus->past[--mus->pasts];

        start(&mus->song[i], i);
    } else if (mus->current > 0) {
        start(&mus->song[mus->current - 1], mus->current - 1);
    }
}

static int is_playing(void)
{
    return mus->player && mus->st.state != SURFACE_AUDIO_PAUSED && mus->st.state != SURFACE_AUDIO_ENDED &&
           mus->st.state != SURFACE_AUDIO_BROKEN;
}

static void toggle(void)
{
    int chosen = tiku_scrollview_chosen(&mus->list);

    mus->failures = 0;
    if (mus->player && mus->st.state != SURFACE_AUDIO_BROKEN) surface_audio_player_play(mus->player, !is_playing());
    else play(chosen >= 0 ? chosen : 0);
}

/** @brief Read what one song is that was not read yet. */
static void read_next(int64_t now)
{
    surface_audio_status_t st;
    song_t *s = NULL;

    if (mus->listing) return;
    for (int i = 0; i < mus->songs && !s; i++)
        if (mus->song[i].state == UNREAD) s = &mus->song[i];
    if (!s) return;
    if (!mus->reader) {
        mus->reader = surface_audio_player_file(s->path, 0, 0);
        return;
    }
    surface_audio_player_tick(mus->reader, now);
    surface_audio_player_status(mus->reader, &st);
    if (!st.known && st.state != SURFACE_AUDIO_BROKEN) return;
    s->state = st.known ? READ : UNPLAYABLE;
    if (st.known) {
        if (st.info.title[0]) snprintf(s->title, sizeof s->title, "%.*s", (int)sizeof s->title - 1, st.info.title);
        snprintf(s->artist, sizeof s->artist, "%.*s", (int)sizeof s->artist - 1, st.info.artist);
        s->duration = st.info.duration;
    }
    stop_reading();
    if (mus->damage) mus->damage(mus->window, mus->well);
}

/*---------------------------------------------------------------------------*/
/* LAYOUT                                                                    */
/*---------------------------------------------------------------------------*/

static void layout(tiku_rect_t r)
{
    int bh = tiku_ui_button_h(), big = bh + 10, x = r.x + PAD, right = r.x + r.w - PAD, y = r.y + PAD;
    int shuffle = tiku_ui_button_w("Shuffle", 64), again = tiku_ui_button_w("Repeat", 64), any = mus->songs > 0;
    int known = mus->player && mus->st.known && mus->st.info.duration;

    mus->bars = (tiku_rect_t){x, y, BARS_W, HEAD_H};
    mus->text = (tiku_rect_t){x + BARS_W + PAD, y, right - x - BARS_W - PAD, HEAD_H};
    y += HEAD_H + 6;
    mus->at = (tiku_rect_t){x, y, 48, bh};
    mus->of = (tiku_rect_t){right - 48, y, 48, bh};
    mus->line = (tiku_rect_t){x + 52, y + 3, right - x - 104, bh - 6};
    y += bh + 4;
    tiku_dialog_begin(&mus->dialog, TIKU_DIALOG_NONE, TIKU_DIALOG_NONE);
    (void)tiku_dialog_add(&mus->dialog, MUS_PREVIOUS, (tiku_rect_t){x, y, big, big}, TIKU_DIALOG_BUTTON,
                          mus->player != NULL);
    x += big + 4;
    (void)tiku_dialog_add(&mus->dialog, MUS_PLAY, (tiku_rect_t){x, y, big, big}, TIKU_DIALOG_BUTTON,
                          any || mus->player);
    x += big + 4;
    (void)tiku_dialog_add(&mus->dialog, MUS_NEXT, (tiku_rect_t){x, y, big, big}, TIKU_DIALOG_BUTTON, any);
    x += big + 12;
    (void)tiku_dialog_add(&mus->dialog, MUS_SHUFFLE, (tiku_rect_t){x, y + 5, shuffle, bh}, TIKU_DIALOG_TOGGLE, 1);
    x += shuffle + 6;
    (void)tiku_dialog_add(&mus->dialog, MUS_REPEAT, (tiku_rect_t){x, y + 5, again, bh}, TIKU_DIALOG_TOGGLE, 1);
    x += again + 12;
    tiku_dialog_end(&mus->dialog);
    mus->loud = (tiku_rect_t){x, y + 5, bh, bh};
    mus->loud_line = (tiku_rect_t){x + bh, y + 8, right - x - bh, bh - 6};
    if (mus->loud_line.w > 140) {
        mus->loud_line.x = right - 140;
        mus->loud_line.w = 140;
        mus->loud.x = mus->loud_line.x - bh;
    }
    y += big + 8;
    mus->well = (tiku_rect_t){r.x + PAD, y, r.w - 2 * PAD, r.y + r.h - PAD - y};
    if (mus->well.h < 0) mus->well.h = 0;
    if (!known) mus->track.tracking = 0;
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

static void draw_row(tiku_surface_t *s, tiku_rect_t r, int i, int selected, void *ctx)
{
    const song_t *e = &mus->song[i];
    tiku_rgb_t ink = selected ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    tiku_rgb_t dim = tiku_dim(ink, selected ? TIKU_C_SELECT : TIKU_C_DOC);
    int third = (r.w - 100) / 3;
    tiku_rect_t at = {r.x + 28, r.y, third * 2 - 8, r.h};
    char text[24] = "";

    (void)ctx;
    if (i == mus->current && mus->player)
        surface_audio_glyph(s, (tiku_rect_t){r.x + 2, r.y, r.h, r.h},
                            is_playing() ? SURFACE_GLYPH_PLAY : SURFACE_GLYPH_PAUSE, ink);
    tiku_text_line_draw(s, at, i == mus->current ? TIKU_FONT_BOLD : 0, e->title,
                        e->state == UNPLAYABLE ? dim : ink);
    at.x += third * 2;
    at.w = third - 8;
    tiku_text_line_draw(s, at, 0, e->state == UNPLAYABLE ? "Does not play" : e->artist, dim);
    if (e->duration) surface_audio_timecode(text, sizeof text, e->duration);
    tiku_text_line_draw(s, (tiku_rect_t){r.x + r.w - 62, r.y, 58, r.h}, 0, text, dim);
}

static void draw_head(tiku_surface_t *s)
{
    const surface_audio_info_t *info = &mus->st.info;
    tiku_rgb_t dim = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    int h = HEAD_H / 3;
    tiku_rect_t t = {mus->text.x, mus->text.y, mus->text.w, h};
    char line[sizeof info->artist + sizeof info->album + 4] = "";

    surface_audio_bars(s, mus->bars, mus->player);
    if (!mus->player) {
        tiku_text_block_draw(s, mus->text, 0, mus->listing ? "Looking for songs..." : mus->songs ?
                             "Choose a song." : "No songs yet. Put MP3, Ogg, Opus, FLAC or WAV files in a folder "
                             "named Music on an SD card formatted as FAT32, or in ~/Music.", TIKU_C_TEXT, 3);
        return;
    }
    tiku_text_line_draw(s, t, TIKU_FONT_BOLD, info->title[0] ? info->title : mus->now.title, TIKU_C_TEXT);
    t.y += h;
    if (mus->st.state == SURFACE_AUDIO_BROKEN) {
        t.h = 2 * h;
        tiku_text_block_draw(s, t, 0, mus->st.why, TIKU_C_DANGER, 2);
        return;
    }
    snprintf(line, sizeof line, "%s%s%s", info->artist, info->artist[0] && info->album[0] ? " - " : "", info->album);
    tiku_text_line_draw(s, t, 0, line, TIKU_C_TEXT);
    t.y += h;
    if (mus->st.known) surface_audio_kind(line, sizeof line, info);
    else snprintf(line, sizeof line, "Opening...");
    tiku_text_line_draw(s, t, 0, line, dim);
}

static void draw_toggle(tiku_surface_t *s, int id, const char *label, int on)
{
    for (int i = 0; i < mus->dialog.count; i++)
        if (mus->dialog.control[i].id == id)
            tiku_ui_button(s, mus->dialog.control[i].rect, label,
                           tiku_ui_dialog_flags(&mus->dialog, id, 1) | (on ? TIKU_S_PRESSED : 0u));
}

static void draw(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    tiku_rect_t clip = s->clip;
    char text[16];

    (void)w; (void)ctx;
    tiku_clip_set(s, r);
    layout(r);
    tiku_ui_panel(s, (tiku_rect_t){r.x, r.y, r.w, mus->well.y - r.y});
    tiku_ui_panel(s, (tiku_rect_t){r.x, mus->well.y, PAD, mus->well.h + PAD});
    tiku_ui_panel(s, (tiku_rect_t){r.x + r.w - PAD, mus->well.y, PAD, mus->well.h + PAD});
    tiku_ui_panel(s, (tiku_rect_t){r.x, mus->well.y + mus->well.h, r.w, PAD});
    draw_head(s);
    surface_audio_timecode(text, sizeof text, mus->track.tracking ? (uint32_t)mus->track.value : mus->st.position);
    tiku_text_line_draw(s, mus->at, 0, text, TIKU_C_TEXT);
    if (mus->st.info.duration) {
        surface_audio_timecode(text, sizeof text, mus->st.info.duration);
        tiku_text_line_draw(s, mus->of, 0, text, TIKU_C_TEXT);
    }
    surface_audio_track(s, mus->line, &mus->track, mus->player && mus->st.info.duration);
    surface_audio_button(s, &mus->dialog, MUS_PREVIOUS, SURFACE_GLYPH_PREVIOUS, "Previous", 0);
    surface_audio_button(s, &mus->dialog, MUS_PLAY, is_playing() ? SURFACE_GLYPH_PAUSE : SURFACE_GLYPH_PLAY,
                         is_playing() ? "Pause" : "Play", 1);
    surface_audio_button(s, &mus->dialog, MUS_NEXT, SURFACE_GLYPH_NEXT, "Next", 0);
    draw_toggle(s, MUS_SHUFFLE, "Shuffle", mus->shuffle);
    draw_toggle(s, MUS_REPEAT, "Repeat", mus->repeat);
    surface_audio_glyph(s, mus->loud, SURFACE_GLYPH_SPEAKER, TIKU_C_TEXT);
    surface_audio_track(s, mus->loud_line, &mus->volume, 1);
    tiku_scrollview_draw(&mus->list, s, mus->well, 0, draw_row, NULL, mus->listing ? "Looking for songs..." : "");
    s->clip = clip;
}

/*---------------------------------------------------------------------------*/
/* INPUT                                                                     */
/*---------------------------------------------------------------------------*/

static void set_volume(int value)
{
    if (tiku_slider_set(&mus->volume, value) >= 0 && mus->player)
        surface_audio_player_volume(mus->player, (unsigned)mus->volume.value);
}

/** @brief The two sliders: a song moves where its knob is let go, the
 *         volume at once. */
static int drag(const tiku_event_t *ev)
{
    if (ev->type == TIKU_EVENT_POINTER_DOWN) {
        if (tiku_rect_contains(mus->line, ev->x, ev->y) && mus->player && mus->st.info.duration) {
            (void)tiku_slider_press(&mus->track, mus->line, ev->x);
            return 1;
        }
        if (!tiku_rect_contains(mus->loud_line, ev->x, ev->y)) return 0;
        (void)tiku_slider_press(&mus->volume, mus->loud_line, ev->x);
        set_volume(mus->volume.value);
        return 1;
    }
    if (ev->type != TIKU_EVENT_POINTER_MOVE && ev->type != TIKU_EVENT_POINTER_UP) return 0;
    if (mus->track.tracking) {
        (void)tiku_slider_drag(&mus->track, mus->line, ev->x);
        if (ev->type == TIKU_EVENT_POINTER_UP) {
            tiku_slider_release(&mus->track);
            surface_audio_player_seek(mus->player, (uint32_t)mus->track.value);
        }
        return 1;
    }
    if (!mus->volume.tracking) return 0;
    (void)tiku_slider_drag(&mus->volume, mus->loud_line, ev->x);
    set_volume(mus->volume.value);
    if (ev->type == TIKU_EVENT_POINTER_UP) {
        tiku_slider_release(&mus->volume);
        keep();
    }
    return 1;
}

static int key(const tiku_event_t *ev)
{
    uint32_t at = mus->st.position, end = mus->st.info.duration;

    if (ev->modifiers & TIKU_MOD_CMD) return 0;
    switch (ev->key) {
    case ' ':
        toggle();
        return 1;
    case TIKU_KEY_LEFT:
    case TIKU_KEY_RIGHT:
        if (!mus->player || !end) return 1;
        if (ev->key == TIKU_KEY_LEFT) at = at > STEP_MS ? at - STEP_MS : 0u;
        else at = at + STEP_MS < end ? at + STEP_MS : end;
        surface_audio_player_seek(mus->player, at);
        return 1;
    case 'n':
        play(following(1));
        return 1;
    case 'p':
        previous();
        return 1;
    case '+':
    case '=':
    case '-':
        set_volume(mus->volume.value + (ev->key == '-' ? -5 : 5));
        keep();
        return 1;
    default:
        return 0;
    }
}

static int list_event(const tiku_event_t *ev)
{
    /* A press that ends on its row without moving the list plays the song. */
    int tapped = ev->type == TIKU_EVENT_POINTER_UP && mus->list.drag_mode == 1 ? mus->list.drag_press_row : -1;
    tiku_scrollview_result_t res = tiku_scrollview_event(&mus->list, ev, mus->well, 1);
    tiku_rect_t rows, bar;

    tiku_scrollview_layout(&mus->list, mus->well, &rows, &bar);
    if (tapped >= 0 && tiku_list_at(&mus->list.list, rows, ev->x, ev->y) != tapped) tapped = -1;
    if (ev->type == TIKU_EVENT_KEY_DOWN && res.activated >= 0) tapped = res.activated;
    if (tapped >= 0) {
        mus->failures = 0;
        play(tapped);
    }
    return res.handled;
}

static int event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_dialog_result_t res;
    int taken;

    (void)ctx;
    mus->random ^= (unsigned)ev->time_us;
    layout(tiku_window_content(w));
    taken = drag(ev) || (ev->type == TIKU_EVENT_KEY_DOWN && key(ev));
    if (!taken) {
        res = tiku_dialog_event(&mus->dialog, ev);
        taken = res.taken;
        mus->failures = res.activated >= 0 ? 0 : mus->failures;
        if (res.activated == MUS_PREVIOUS) previous();
        else if (res.activated == MUS_PLAY) toggle();
        else if (res.activated == MUS_NEXT) play(following(1));
        else if (res.activated == MUS_SHUFFLE) mus->shuffle = !mus->shuffle;
        else if (res.activated == MUS_REPEAT) mus->repeat = !mus->repeat;
        if (res.activated == MUS_SHUFFLE || res.activated == MUS_REPEAT) {
            for (int i = 0; i < mus->songs; i++) mus->song[i].heard = i == mus->current;
            keep();
        }
    }
    if (!taken) taken = list_event(ev);
    if (taken) *mus->dirty = 1;
    return taken;
}

/*---------------------------------------------------------------------------*/
/* THE WINDOW                                                                */
/*---------------------------------------------------------------------------*/

/** @brief The song ended, or does not play: the one after it. */
static void advance(int64_t now)
{
    int next;

    if (mus->st.state == SURFACE_AUDIO_BROKEN) {
        if (mus->st.known) return;       /* the speaker failed, not the song */
        if (mus->current >= 0) mus->song[mus->current].state = UNPLAYABLE;
        if (!mus->failed) mus->failed = now;
        if (now - mus->failed < FAILED_US || ++mus->failures >= mus->songs) return;
    } else if (mus->st.state == SURFACE_AUDIO_ENDED) {
        mus->failures = 0;
    } else {
        return;
    }
    if ((next = following(0)) >= 0) play(next);
}

void surface_music_tick(int64_t now)
{
    surface_audio_status_t before;

    if (!mus || !mus->window) return;
    before = mus->st;
    if (!mus->listing && mus->card != surface_desktop_card_foreign()) refresh();
    if (!mus->window->minimized) read_next(now);
    if (!mus->player) return;
    surface_audio_player_tick(mus->player, now);
    surface_audio_player_status(mus->player, &mus->st);
    if (mus->st.known && !mus->track.tracking) {
        mus->track.max = mus->st.info.duration > 0 ? (int)mus->st.info.duration : 1;
        (void)tiku_slider_set(&mus->track, (int)mus->st.position);
    }
    if (mus->st.state != before.state || mus->st.known != before.known) {
        *mus->dirty = 1;
    } else if (mus->damage && !mus->window->minimized) {
        if (mus->st.position / 1000u != mus->shown_second) {
            mus->shown_second = mus->st.position / 1000u;
            mus->damage(mus->window, tiku_rect_union(mus->at, mus->line));
        }
        if (mus->st.state == SURFACE_AUDIO_PLAYING && now - mus->drawn >= SURFACE_AUDIO_BARS_US) {
            mus->drawn = now;
            mus->damage(mus->window, mus->bars);
        }
    }
    advance(now);
}

/** @brief The window closes: silence, and the memory back. */
static void gone(tiku_window_t *w, void *ctx)
{
    (void)w; (void)ctx;
    stop();
    stop_reading();
    free(mus->song);
    mus->song = NULL;
    mus->songs = mus->pasts = 0;
    mus->window = NULL;
}

tiku_window_t *surface_music_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                  void (*damage)(tiku_window_t *window, tiku_rect_t rect),
                                  const char *path)
{
    if (!mus && (mus = calloc(1, sizeof *mus)) == NULL) return NULL;
    mus->workspace = workspace;
    mus->dirty = dirty;
    mus->damage = damage;
    if (!mus->window) {
        tiku_rect_t frame = tiku_inset(area, 2);

        if (frame.w > 600) frame.w = 600;
        if (frame.h > 460) frame.h = 460;
        mus->window = tiku_workspace_open(workspace, "Music", frame, draw, mus, mus);
        if (!mus->window) return NULL;
        tiku_window_set_handlers(mus->window, event, NULL, gone);
        tiku_window_set_opaque(mus->window, 1);
        tiku_dialog_init(&mus->dialog);
        tiku_scrollview_init(&mus->list, ROW_H, 1);
        if (!mus->settled) tiku_slider_init(&mus->volume, 0, 100, SURFACE_AUDIO_VOLUME, 5);
        mus->current = -1;
        layout(tiku_window_content(mus->window));
        refresh();
    }
    if (path && path[0]) {
        song_t one = {0};
        int i = find(path);

        snprintf(one.path, sizeof one.path, "%s", path);
        name_of(one.title, sizeof one.title, path);
        start(i >= 0 ? &mus->song[i] : &one, i);
    }
    tiku_workspace_activate(workspace, mus->window);
    *dirty = 1;
    return mus->window;
}
