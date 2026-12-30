/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video.c - TikuVideo
 *
 * Shows the videos in ~/Videos and in the SD card's folder Videos with a
 * picture, length and size of each, and plays one in the same window. Where
 * a video was left is kept in ~/Videos.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "video.h"
#include "bridge.h"
#include "video_file.h"
#include "video_decoder.h"
#include "video_player.h"
#include "tiku_dialog.h"
#include "tiku_font.h"
#include "tiku_model.h"
#include "tiku_slider.h"
#include "tiku_text_layout_paint.h"
#include "tiku_ui.h"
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

#define MAX_FILES 48
#define NAME_MAX_BYTES 96
#define THUMB_W 160
#define THUMB_H 90
#define CARD_W (THUMB_W + 16)
#define CARD_H (THUMB_H + 52)
#define GAP 8
#define ROW_H 18
#define STEP_MS 10000u          /* an arrow key's step */
#define STRIP_H 40              /* the shell's strip at the screen's foot */
#define EDGE_MS 5000u           /* nearer to an end, a video starts over */
#define BLACK 0xFF000000u
#define REST_US 300000          /* a window stands uncovered this long before the scanout buffers take its picture */
#define REST_MAX_US 19200000    /* the longest wait after pixels that are no window's: REST_US doubled six times */
#ifndef CARD_ROOT
#define CARD_ROOT "/Card"
#endif

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { VID_BACK = 1, VID_PLAY, VID_LOOP, VID_FULL };

/** @brief The folders that hold videos. */
enum { AT_HOME, AT_CARD, FOLDERS };

/** @brief One file in a folder of videos. */
typedef struct {
    char name[NAME_MAX_BYTES], why[128];
    int folder;
    int state;                  /* SURFACE_VIDEO_OPENING until it was read */
    uint32_t width, height, duration, resume;
    uint16_t *thumb;
    uint32_t thumb_w, thumb_h;
} entry_t;

/** @brief TikuVideo's state; only the desktop's loop touches it. */
typedef struct {
    tiku_workspace_t *workspace;
    tiku_window_t *window;
    int *dirty;
    void (*damage)(tiku_window_t *window, tiku_rect_t rect);
    tiku_dialog_t dialog;
    tiku_slider_t slider;
    tiku_rect_t view, bar, track, clock;
    tiku_rect_t before;         /* the frame that the largest one replaced */
    surface_video_player_t *player, *reader;    /* reader: the library's */
    int reader_sought;
    int playing_entry;          /* the entry playing, or -1 for another file */
    char title[NAME_MAX_BYTES];
    int looping, resume_play;   /* resume_play: it played before the drag */
    uint32_t shown_second;
    int shown_state, shown_playing;
    tiku_rect_t place;          /* where the window's content stood at the last tick */
    int held;                   /* it moved or was covered with the picture in the scanout buffers */
    int64_t rests;              /* when a held window gives the buffers its picture again */
    int64_t again;              /* the wait after pixels that are no window's lay above it */
    entry_t file[MAX_FILES];
    int files, listing, first, pressed;
    unsigned card;              /* the card's changes when the list was asked for */
} video_t;

/** @brief The folders' files and places, read on a worker. */
typedef struct {
    struct {
        char name[NAME_MAX_BYTES];
        int folder;
        uint32_t resume;
    } file[MAX_FILES];
    int files;
} listing_t;

/** @brief The places' file on its way to storage. */
typedef struct { char text[MAX_FILES * (NAME_MAX_BYTES + 32)]; } places_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static video_t vid;

/*---------------------------------------------------------------------------*/
/* THE FOLDERS                                                               */
/*---------------------------------------------------------------------------*/

/** @brief @p name in @p folder, or the folder itself when it is empty. */
static void in_folder(char *out, size_t max, int folder, const char *name)
{
    const char *home = getenv("HOME");

    snprintf(out, max, "%s/Videos%s%s", folder == AT_CARD ? CARD_ROOT : home && home[0] ? home : "/home",
             name[0] ? "/" : "", name);
}

static int is_video(const char *name)
{
    static const char *const ends[] = {".mp4", ".m4v", ".mov", ".avi"};
    size_t len = strlen(name);

    if (name[0] == '.' || len < 5 || len >= NAME_MAX_BYTES) return 0;
    for (unsigned i = 0; i < sizeof ends / sizeof ends[0]; i++)
        if (!strcasecmp(name + len - 4, ends[i])) return 1;
    return 0;
}

/* The name comes first in an entry of the list. */
static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

/** @brief The entry of @p job that a line of the places' file names: the
 *  name, after the folder and a slash for a file on the card. */
static int placed(const listing_t *job, const char *name)
{
    const int folder = !strncmp(name, CARD_ROOT "/", sizeof CARD_ROOT) ? AT_CARD : AT_HOME;

    if (folder == AT_CARD) name += sizeof CARD_ROOT;
    for (int i = 0; i < job->files; i++)
        if (job->file[i].folder == folder && !strcmp(job->file[i].name, name)) return i;
    return -1;
}

/** @brief On a worker: the names in order, and where each was left. A line
 *  of the places' file is milliseconds, a space and a name. */
static void list_run(void *ctx)
{
    listing_t *job = ctx;
    char path[TIKU_PATH_MAX], line[NAME_MAX_BYTES + 32];
    struct dirent *d;
    DIR *dp;
    FILE *f;

    for (int folder = 0; folder < FOLDERS; folder++) {
        in_folder(path, sizeof path, folder, "");
        if ((dp = opendir(path)) == NULL) continue;
        while ((d = readdir(dp)) != NULL && job->files < MAX_FILES)
            if (is_video(d->d_name)) {
                snprintf(job->file[job->files].name, NAME_MAX_BYTES, "%.*s", NAME_MAX_BYTES - 1, d->d_name);
                job->file[job->files++].folder = folder;
            }
        (void)closedir(dp);
    }
    qsort(job->file, (size_t)job->files, sizeof job->file[0], by_name);
    in_folder(path, sizeof path, AT_HOME, ".places");
    if ((f = fopen(path, "r")) == NULL) return;
    while (fgets(line, sizeof line, f) != NULL) {
        char *name;
        unsigned long at = strtoul(line, &name, 10);
        int i;

        if (*name++ != ' ') continue;
        name[strcspn(name, "\n")] = 0;
        if ((i = placed(job, name)) >= 0) job->file[i].resume = (uint32_t)at;
    }
    (void)fclose(f);
}

static void forget(entry_t *e)
{
    free(e->thumb);
    memset(e, 0, sizeof *e);
}

/** @brief On the loop: the new list, keeping what is known of a file that
 *  was in the old one. */
static void list_done(void *ctx)
{
    const listing_t *job = ctx;
    entry_t *old = malloc(sizeof vid.file);
    int count = vid.files;

    if (!old || vid.player || !vid.window) {
        free(old);
        return;
    }
    memcpy(old, vid.file, sizeof vid.file);
    memset(vid.file, 0, sizeof vid.file);
    vid.files = job->files;
    for (int i = 0; i < vid.files; i++) {
        entry_t *e = &vid.file[i];

        for (int k = 0; k < count; k++)
            if (old[k].folder == job->file[i].folder && !strcmp(old[k].name, job->file[i].name)) {
                *e = old[k];
                memset(&old[k], 0, sizeof old[k]);
                break;
            }
        memcpy(e->name, job->file[i].name, sizeof e->name);
        e->folder = job->file[i].folder;
        e->resume = job->file[i].resume;
    }
    for (int k = 0; k < count; k++) forget(&old[k]);
    free(old);
    if (vid.dirty) *vid.dirty = 1;
}

static void list_free(void *ctx)
{
    free(ctx);
    vid.listing = 0;
}

static void refresh(void)
{
    const unsigned card = surface_desktop_card_foreign();   /* before the folders are read */
    listing_t *job;
    tiku_work_job_t work = {list_run, list_done, list_free, NULL, "video"};

    if (vid.listing || (job = calloc(1, sizeof *job)) == NULL) return;
    work.ctx = job;
    if (tiku_work_post(&work) != 0) {
        free(job);
        return;
    }
    vid.listing = 1;
    vid.card = card;
}

/** @brief On a worker: write the places, with ~/Videos made for them. */
static void places_run(void *ctx)
{
    const places_t *job = ctx;
    char path[TIKU_PATH_MAX];
    FILE *f;

    in_folder(path, sizeof path, AT_HOME, "");
    (void)mkdir(path, 0755);
    in_folder(path, sizeof path, AT_HOME, ".places");
    if ((f = fopen(path, "w")) == NULL) return;
    (void)fputs(job->text, f);
    (void)fclose(f);
}

/** @brief Keep where the playing video is, unless it is near an end. */
static void remember(void)
{
    surface_video_status_t st;
    places_t *job;
    tiku_work_job_t work = {places_run, NULL, free, NULL, "video"};
    size_t used = 0;

    if (!vid.player || vid.playing_entry < 0) return;
    surface_video_player_status(vid.player, &st);
    if (st.state != SURFACE_VIDEO_READY) return;
    vid.file[vid.playing_entry].resume = st.ended || st.position < EDGE_MS ||
        st.position + EDGE_MS > st.duration ? 0u : st.position;
    if ((job = calloc(1, sizeof *job)) == NULL) return;
    for (int i = 0; i < vid.files; i++)
        if (vid.file[i].resume)
            used += (size_t)snprintf(job->text + used, sizeof job->text - used, "%lu %s%s\n",
                                     (unsigned long)vid.file[i].resume,
                                     vid.file[i].folder == AT_CARD ? CARD_ROOT "/" : "", vid.file[i].name);
    work.ctx = job;
    if (tiku_work_post(&work) != 0) free(job);
}

/*---------------------------------------------------------------------------*/
/* THE LIBRARY'S PICTURES                                                    */
/*---------------------------------------------------------------------------*/

/** @brief Read the first file not read yet: its size and length, or why it
 *  is refused, and the key picture a tenth of the way in. */
static void read_next(int64_t now)
{
    char path[TIKU_PATH_MAX];
    surface_video_status_t st;
    const uint16_t *px;
    uint32_t w, h, pitch;
    entry_t *e = NULL;

    if (vid.listing) return;    /* the entries are about to move */
    for (int i = 0; i < vid.files && !e; i++)
        if (vid.file[i].state == SURFACE_VIDEO_OPENING) e = &vid.file[i];
    if (!e) return;
    if (!vid.reader) {
        in_folder(path, sizeof path, e->folder, e->name);
        vid.reader = surface_video_player_open(path, THUMB_W, THUMB_H, 0);
        vid.reader_sought = 0;
        return;
    }
    (void)surface_video_player_tick(vid.reader, now);
    surface_video_player_status(vid.reader, &st);
    if (st.state == SURFACE_VIDEO_OPENING) return;
    if (st.state == SURFACE_VIDEO_READY && !vid.reader_sought) {
        vid.reader_sought = 1;
        surface_video_player_seek(vid.reader, st.duration / 10u, 0);
        return;
    }
    if (st.state == SURFACE_VIDEO_READY && st.seeking) return;
    e->state = st.state;
    e->width = st.width;
    e->height = st.height;
    e->duration = st.duration;
    memcpy(e->why, st.why, sizeof e->why);
    px = surface_video_player_picture(vid.reader, &w, &h, &pitch);
    if (px && st.state == SURFACE_VIDEO_READY && (e->thumb = malloc((size_t)w * h * sizeof *px)) != NULL) {
        for (uint32_t y = 0; y < h; y++)
            memcpy(e->thumb + (size_t)y * w, px + (size_t)y * pitch, w * sizeof *px);
        e->thumb_w = w;
        e->thumb_h = h;
    }
    surface_video_player_close(vid.reader);
    vid.reader = NULL;
    if (vid.dirty) *vid.dirty = 1;
}

static void stop_reading(void)
{
    surface_video_player_close(vid.reader);
    vid.reader = NULL;
}

/*---------------------------------------------------------------------------*/
/* PLAYING                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Close the player once the scanout buffers read none of its pictures. */
static void end_player(void)
{
    if (vid.window) surface_desktop_plane_end(vid.window);
    surface_video_player_close(vid.player);
    vid.player = NULL;
}

/** @brief Play @p path, entry @p index of the library or -1. */
static void start(const char *path, int index, uint32_t at)
{
    const tiku_surface_t *screen = tiku_workspace_surface(vid.workspace);
    const char *name = strrchr(path, '/');

    stop_reading();
    if (vid.player) remember();
    end_player();
    vid.player = surface_video_player_open(path, (uint32_t)screen->w, (uint32_t)screen->h, at);
    if (!vid.player) return;
    vid.playing_entry = index;
    snprintf(vid.title, sizeof vid.title, "%.*s", NAME_MAX_BYTES - 1, name ? name + 1 : path);
    tiku_slider_init(&vid.slider, 0, 1, 0, 1);
    vid.shown_second = 0;
    vid.shown_state = vid.shown_playing = 0;
    surface_video_player_loop(vid.player, vid.looping);
    surface_video_player_play(vid.player, 1, 0);
    if (vid.dirty) *vid.dirty = 1;
}

/** @brief Back to the library. */
static void leave(void)
{
    remember();
    end_player();
    vid.playing_entry = -1;
    refresh();
    if (vid.dirty) *vid.dirty = 1;
}

/** @brief The frame of the largest window: the screen without the strip at
 *  its foot, where the shell keeps its own buttons. */
static tiku_rect_t full_frame(void)
{
    const tiku_surface_t *s = tiku_workspace_surface(vid.workspace);

    return (tiku_rect_t){0, 0, s->w, s->h - STRIP_H};
}

static int is_full(void)
{
    tiku_rect_t f = full_frame(), w = vid.window->frame;

    return f.x == w.x && f.y == w.y && f.w == w.w && f.h == w.h;
}

/** @brief The largest window, or the one before it again. */
static void full(void)
{
    if (is_full()) {
        vid.window->frame = vid.before;
    } else {
        vid.before = vid.window->frame;
        vid.window->frame = full_frame();
    }
    if (vid.dirty) *vid.dirty = 1;
}

/*---------------------------------------------------------------------------*/
/* LAYOUT                                                                    */
/*---------------------------------------------------------------------------*/

static const char *label(int id)
{
    return id == VID_BACK ? "Videos" : id == VID_LOOP ? "Loop" :
           id == VID_FULL ? (is_full() ? "Window" : "Full size") : vid.shown_playing ? "Pause" : "Play";
}

/** @brief The player's parts in the content @p r: the picture's place, and
 *  under it the buttons with the track and the time between them. */
static void layout(tiku_rect_t r)
{
    int bh = tiku_ui_button_h(), bar = bh + 12, x = r.x + 6, y, right = r.x + r.w - 6;
    int back = tiku_ui_button_w("Videos", 64), play = tiku_ui_button_w("Pause", 64);
    int loop = tiku_ui_button_w("Loop", 52), size = tiku_ui_button_w("Full size", 72);
    int ready = vid.shown_state == SURFACE_VIDEO_READY;

    if (bar > r.h) bar = r.h;
    vid.view = (tiku_rect_t){r.x, r.y, r.w, r.h - bar};
    vid.bar = (tiku_rect_t){r.x, r.y + r.h - bar, r.w, bar};
    y = vid.bar.y + 6;
    tiku_dialog_begin(&vid.dialog, -1, -1);
    (void)tiku_dialog_add(&vid.dialog, VID_BACK, (tiku_rect_t){x, y, back, bh}, TIKU_DIALOG_BUTTON, 1);
    x += back + 6;
    (void)tiku_dialog_add(&vid.dialog, VID_PLAY, (tiku_rect_t){x, y, play, bh}, TIKU_DIALOG_BUTTON, ready);
    x += play + 10;
    right -= size;
    (void)tiku_dialog_add(&vid.dialog, VID_FULL, (tiku_rect_t){right, y, size, bh}, TIKU_DIALOG_BUTTON, 1);
    right -= loop + 6;
    (void)tiku_dialog_add(&vid.dialog, VID_LOOP, (tiku_rect_t){right, y, loop, bh}, TIKU_DIALOG_TOGGLE, 1);
    tiku_dialog_end(&vid.dialog);
    right -= 104;
    vid.clock = (tiku_rect_t){right, y, 100, bh};
    vid.track = (tiku_rect_t){x, y, right - 10 - x, bh};
    if (vid.track.w < 0) vid.track.w = 0;
}

/** @brief Card @p i's place in the library drawn in @p r. */
static tiku_rect_t card(tiku_rect_t r, int i)
{
    int across = (r.w - GAP) / (CARD_W + GAP), row;

    if (across < 1) across = 1;
    row = i / across - vid.first;
    return (tiku_rect_t){r.x + GAP + i % across * (CARD_W + GAP), r.y + GAP + row * (CARD_H + GAP),
                         CARD_W, CARD_H};
}

/** @brief Scroll the library by @p rows, within its rows. */
static void scroll(tiku_rect_t r, int rows)
{
    int across = (r.w - GAP) / (CARD_W + GAP), fit = (r.h - GAP) / (CARD_H + GAP), last;

    if (across < 1) across = 1;
    if (fit < 1) fit = 1;
    last = (vid.files + across - 1) / across - fit;
    vid.first += rows;
    if (vid.first > last) vid.first = last;
    if (vid.first < 0) vid.first = 0;
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief @p ms as minutes and seconds, with hours when there are any. */
static void timecode(char *out, size_t max, uint32_t ms)
{
    unsigned long s = ms / 1000u;

    if (s >= 3600u) snprintf(out, max, "%lu:%02lu:%02lu", s / 3600u, s / 60u % 60u, s % 60u);
    else snprintf(out, max, "%lu:%02lu", s / 60u, s % 60u);
}

/** @brief The screen's pixel for the RGB565 pixel @p c. */
static inline uint32_t wide(uint32_t c)
{
    uint32_t r = c >> 11, g = c >> 5 & 63u, b = c & 31u;

    return 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/** @brief Draw the @p w by @p h RGB565 pixels at @p px, @p pitch apart from
 *  row to row, in the rectangle @p r by taking the nearest one. */
static void put(tiku_surface_t *s, tiku_rect_t r, const uint16_t *px, uint32_t w, uint32_t h,
                uint32_t pitch)
{
    tiku_rect_t c = tiku_rect_intersect(r, s->clip);
    uint32_t across, down, line[64];
    int direct = !s->record && s->scale <= 1;
    long stride = tiku_surface_stride(s);

    if (c.w <= 0 || c.h <= 0) return;
    across = (w << 16) / (uint32_t)r.w;
    down = (h << 16) / (uint32_t)r.h;
    for (int row = c.y; row < c.y + c.h; row++) {
        const uint16_t *from = px + (size_t)((((uint64_t)(row - r.y) * down) + down / 2u) >> 16) * pitch;

        for (int col = c.x, n; col < c.x + c.w; col += n) {
            uint32_t *to = direct ? s->px + row * stride + col : line;
            uint32_t at = (uint32_t)(col - r.x) * across + across / 2u;

            n = c.x + c.w - col;
            if (!direct && n > (int)(sizeof line / sizeof *line)) n = sizeof line / sizeof *line;
            if (across == 65536u)
                for (int i = 0; i < n; i++) to[i] = wide(from[col - r.x + i]);
            else
                for (int i = 0; i < n; i++, at += across) to[i] = wide(from[at >> 16]);
            if (!direct) tiku_picture(s, col, row, n, 1, line);
        }
    }
}

static void draw_card(tiku_surface_t *s, tiku_rect_t r, const entry_t *e, int pressed)
{
    tiku_rect_t t = {r.x + 8, r.y + 8, THUMB_W, THUMB_H};
    char text[96], length[16];

    tiku_ui_card(s, r, 6, pressed ? TIKU_C_SELECT : TIKU_C_DOC);
    tiku_fill(s, t, BLACK);
    if (e->thumb)
        put(s, (tiku_rect_t){t.x + (THUMB_W - (int)e->thumb_w) / 2, t.y + (THUMB_H - (int)e->thumb_h) / 2,
                             (int)e->thumb_w, (int)e->thumb_h}, e->thumb, e->thumb_w, e->thumb_h, e->thumb_w);
    if (e->state == SURFACE_VIDEO_FAILED)
        tiku_text_block_draw(s, tiku_inset(t, 5), 0, e->why, 0xFFD0D0D0u, 1);
    if (e->resume && e->duration)
        tiku_ui_bar(s, (tiku_rect_t){t.x + 4, t.y + t.h - 7, t.w - 8, 4},
                    (float)e->resume / (float)e->duration, 0xFF606060u, 0xFFF0F0F0u);
    if (e->state == SURFACE_VIDEO_READY) {
        timecode(length, sizeof length, e->duration);
        snprintf(text, sizeof text, "%s   %lu x %lu", length, (unsigned long)e->width,
                 (unsigned long)e->height);
    } else {
        snprintf(text, sizeof text, "%s", e->state == SURFACE_VIDEO_FAILED ? "Does not play" : "Reading...");
    }
    tiku_text_line_draw(s, (tiku_rect_t){t.x, t.y + t.h + 2, t.w, ROW_H}, TIKU_FONT_BOLD, e->name,
                        pressed ? TIKU_C_SELTEXT : TIKU_C_TEXT);
    tiku_text_line_draw(s, (tiku_rect_t){t.x, t.y + t.h + 2 + ROW_H, t.w, ROW_H}, 0, text,
                        pressed ? TIKU_C_SELTEXT : TIKU_C_TEXT);
}

static void draw_library(tiku_surface_t *s, tiku_rect_t r)
{
    tiku_ui_panel(s, r);
    if (vid.files == 0) {
        tiku_text_block_draw(s, tiku_inset(r, 16), 0, vid.listing ? "Reading the videos..." :
                             "No videos yet. Put MP4, MOV or AVI files in a folder named Videos on an SD card "
                             "formatted as FAT32, or in ~/Videos.", TIKU_C_TEXT, 4);
        return;
    }
    for (int i = 0; i < vid.files; i++) {
        tiku_rect_t c = card(r, i);

        if (tiku_rect_overlaps(c, s->clip)) draw_card(s, c, &vid.file[i], i == vid.pressed);
    }
}

/** @brief The track with the part played, and the knob. */
static void draw_track(tiku_surface_t *s)
{
    tiku_rect_t t = vid.track, knob;

    if (t.w < t.h) return;
    knob = tiku_slider_knob(&vid.slider, t);
    tiku_ui_bar(s, (tiku_rect_t){t.x, t.y + t.h / 2 - 3, t.w, 6}, tiku_slider_fraction(&vid.slider),
                tiku_theme_color(0xFFA0A0A0u), TIKU_C_SELECT);
    tiku_fill_circle(s, knob.x + knob.w / 2, t.y + t.h / 2, 8, TIKU_C_SELECT);
}

static int covers(tiku_rect_t a, tiku_rect_t b)
{
    return b.x >= a.x && b.y >= a.y && b.x + b.w <= a.x + a.w && b.y + b.h <= a.y + a.h;
}

/** @brief How large a @p w by @p h picture shows in @p v, in sixteenths of
 *  its size, which are the steps of the pixel engine. */
static uint32_t sixteenths(tiku_rect_t v, uint32_t w, uint32_t h)
{
    uint32_t across = v.w > 0 ? (uint32_t)v.w * 16u / w : 0u;
    uint32_t down = v.h > 0 ? (uint32_t)v.h * 16u / h : 0u;

    return across < down ? across : down;
}

/** @brief Whether a window above this one, or its shadow, reaches the view. */
static int covered(void)
{
    int above = 0;

    for (int i = 0; i < tiku_workspace_count(vid.workspace); i++) {
        const tiku_window_t *w = tiku_workspace_at(vid.workspace, i);
        tiku_rect_t f;

        if (w == vid.window) above = 1;
        else if (above && w && w->open && !w->minimized && !w->hidden) {
            f = (tiku_rect_t){w->frame.x - TIKU_WINDOW_SHADOW, w->frame.y - TIKU_WINDOW_SHADOW,
                              w->frame.w + 2 * TIKU_WINDOW_SHADOW, w->frame.h + 2 * TIKU_WINDOW_SHADOW};
            if (tiku_rect_overlaps(f, vid.view)) return 1;
        }
    }
    return 0;
}

static void draw_player(tiku_surface_t *s)
{
    surface_video_status_t st;
    char text[40], at[16], of[16];
    uint32_t w = 1, h = 1, pitch = 0, size, key = 0;
    const uint16_t *px = surface_video_player_picture(vid.player, &w, &h, &pitch);
    tiku_rect_t v = vid.view, p, clip = s->clip, content = tiku_window_content(vid.window);

    surface_video_player_status(vid.player, &st);
    if (st.state == SURFACE_VIDEO_FAILED) px = NULL;
    size = sixteenths(v, w, h);
    p = (tiku_rect_t){0, 0, (int)(w * size / 16u), (int)(h * size / 16u)};
    p.x = v.x + (v.w - p.w) / 2;
    p.y = v.y + (v.h - p.h) / 2;
    s->clip = tiku_rect_intersect(clip, v);
    if (s->clip.w > 0 && s->clip.h > 0) {
        if (!px) {
            surface_desktop_plane_end(vid.window);
            tiku_fill(s, v, BLACK);
            tiku_text_block_draw(s, tiku_inset(v, 16), 0, st.state == SURFACE_VIDEO_FAILED ? st.why :
                                 "Opening...", 0xFFD0D0D0u, 4);
        } else {
            /* The four bands around the picture, then the picture. */
            tiku_fill(s, (tiku_rect_t){v.x, v.y, v.w, p.y - v.y}, BLACK);
            tiku_fill(s, (tiku_rect_t){v.x, p.y + p.h, v.w, v.y + v.h - p.y - p.h}, BLACK);
            tiku_fill(s, (tiku_rect_t){v.x, p.y, p.x - v.x, p.h}, BLACK);
            tiku_fill(s, (tiku_rect_t){p.x + p.w, p.y, v.x + v.w - p.x - p.w, p.h}, BLACK);
            /* The scanout buffers take the picture of a window that stands
             * uncovered where this leaves their colour; else the pixel
             * engine or the CPU draws it here. */
            if (!vid.held && !covered() &&
                surface_desktop_plane(s, vid.window, p.x - content.x, p.y - content.y, px, w, h, pitch,
                                      size, surface_video_player_serial(vid.player), &key))
                tiku_fill(s, p, key);
            else if (!covers(s->clip, p) ||
                     !surface_desktop_picture(s, p.x, p.y, px, w, h, pitch, size))
                put(s, p, px, w, h, pitch);
        }
    }
    s->clip = clip;
    if (!tiku_rect_overlaps(clip, vid.bar)) return;
    tiku_ui_panel(s, vid.bar);
    for (int i = 0; i < vid.dialog.count; i++) {
        const tiku_dialog_control_t *d = &vid.dialog.control[i];

        if (d->id == VID_LOOP && vid.looping)
            tiku_ui_button(s, d->rect, label(d->id),
                           tiku_ui_dialog_flags(&vid.dialog, d->id, d->enabled) | TIKU_S_PRESSED);
        else
            tiku_ui_dialog_button(s, &vid.dialog, d->id, d->rect, label(d->id), d->enabled);
    }
    draw_track(s);
    timecode(at, sizeof at, vid.slider.tracking ? (uint32_t)vid.slider.value : st.position);
    timecode(of, sizeof of, st.duration);
    snprintf(text, sizeof text, "%s / %s", at, of);
    tiku_text_line_draw(s, vid.clock, 0, text, TIKU_C_TEXT);
}

static void draw(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    tiku_rect_t clip = s->clip;

    (void)w; (void)ctx;
    tiku_clip_set(s, r);
    if (vid.player) {
        layout(r);
        draw_player(s);
    } else {
        draw_library(s, r);
    }
    s->clip = clip;
}

/*---------------------------------------------------------------------------*/
/* INPUT                                                                     */
/*---------------------------------------------------------------------------*/

static void toggle_play(int64_t now)
{
    surface_video_status_t st;

    surface_video_player_status(vid.player, &st);
    surface_video_player_play(vid.player, !st.playing, now);
    if (st.playing) remember();
}

/** @brief A press, a drag and a release on the track: key pictures while it
 *  moves, the exact picture where it ends. */
static int drag(const tiku_event_t *ev)
{
    surface_video_status_t st;

    surface_video_player_status(vid.player, &st);
    if (ev->type == TIKU_EVENT_POINTER_DOWN && st.state == SURFACE_VIDEO_READY &&
        tiku_rect_contains(vid.track, ev->x, ev->y)) {
        vid.resume_play = st.playing;
        surface_video_player_play(vid.player, 0, ev->time_us);
        (void)tiku_slider_press(&vid.slider, vid.track, ev->x);
        surface_video_player_seek(vid.player, (uint32_t)vid.slider.value, 0);
        return 1;
    }
    if (!vid.slider.tracking) return 0;
    if (ev->type == TIKU_EVENT_POINTER_MOVE) {
        (void)tiku_slider_drag(&vid.slider, vid.track, ev->x);
        if (!st.seeking) surface_video_player_seek(vid.player, (uint32_t)vid.slider.value, 0);
        return 1;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP) {
        (void)tiku_slider_drag(&vid.slider, vid.track, ev->x);
        tiku_slider_release(&vid.slider);
        surface_video_player_seek(vid.player, (uint32_t)vid.slider.value, 1);
        if (vid.resume_play) surface_video_player_play(vid.player, 1, ev->time_us);
        return 1;
    }
    return 0;
}

static int player_key(const tiku_event_t *ev)
{
    surface_video_status_t st;

    surface_video_player_status(vid.player, &st);
    switch (ev->key) {
    case ' ':
        toggle_play(ev->time_us);
        return 1;
    case TIKU_KEY_LEFT:
        surface_video_player_seek(vid.player, st.position > STEP_MS ? st.position - STEP_MS : 0u, 1);
        return 1;
    case TIKU_KEY_RIGHT:
        surface_video_player_seek(vid.player, st.position + STEP_MS, 1);
        return 1;
    case 'f':
        full();
        return 1;
    case TIKU_KEY_ESCAPE:
        leave();
        return 1;
    default:
        return 0;
    }
}

static int player_event(const tiku_event_t *ev)
{
    tiku_dialog_result_t res;

    if (drag(ev)) return 1;
    if (ev->type == TIKU_EVENT_KEY_DOWN && player_key(ev)) return 1;
    res = tiku_dialog_event(&vid.dialog, ev);
    if (res.activated == VID_BACK) {
        leave();
    } else if (res.activated == VID_PLAY) {
        toggle_play(ev->time_us);
    } else if (res.activated == VID_LOOP) {
        vid.looping = !vid.looping;
        surface_video_player_loop(vid.player, vid.looping);
    } else if (res.activated == VID_FULL) {
        full();
    }
    if (res.taken) return 1;
    if (ev->type == TIKU_EVENT_POINTER_DOWN && tiku_rect_contains(vid.view, ev->x, ev->y)) {
        vid.pressed = 0;
        return 1;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && vid.pressed == 0) {
        vid.pressed = -1;
        if (tiku_rect_contains(vid.view, ev->x, ev->y)) full();
        return 1;
    }
    return 0;
}

static int library_event(tiku_rect_t r, const tiku_event_t *ev)
{
    char path[TIKU_PATH_MAX];
    int hit = -1;

    if (ev->type == TIKU_EVENT_WHEEL && ev->dy) {
        scroll(r, ev->dy > 0 ? 1 : -1);
        return 1;
    }
    if (ev->type != TIKU_EVENT_POINTER_DOWN && ev->type != TIKU_EVENT_POINTER_UP) return 0;
    for (int i = 0; i < vid.files; i++)
        if (tiku_rect_contains(card(r, i), ev->x, ev->y)) hit = i;
    if (ev->type == TIKU_EVENT_POINTER_DOWN) {
        vid.pressed = hit;
        return hit >= 0;
    }
    if (vid.pressed < 0) return 0;
    if (hit == vid.pressed) {
        in_folder(path, sizeof path, vid.file[hit].folder, vid.file[hit].name);
        layout(r);
        start(path, hit, vid.file[hit].resume);
    }
    vid.pressed = -1;
    return 1;
}

static int event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    int taken;

    (void)ctx;
    if (vid.player) layout(r);
    taken = vid.player ? player_event(ev) : library_event(r, ev);
    if (taken && vid.dirty) *vid.dirty = 1;
    return taken;
}

/*---------------------------------------------------------------------------*/
/* THE WINDOW                                                                */
/*---------------------------------------------------------------------------*/

/**
 * @brief Note where the window's content stands and what covers its view.
 * @note A window that moves, changes size or is covered with its picture in
 * the scanout buffers takes the picture back into its frames: each of them
 * moves it anyway, and a shadow that falls on the picture is drawn onto it
 * there. The buffers get the picture again once the window has stood
 * uncovered for REST_US. Pixels above the picture that belong to no window
 * hold it for a wait that doubles each time they are found again.
 */
static void rest(tiku_rect_t content, int64_t now)
{
    uint32_t held;

    if (!vid.place.w) vid.place = content;
    if (!vid.again) vid.again = REST_US;
    if (memcmp(&content, &vid.place, sizeof content) || covered()) {
        vid.place = content;
        vid.rests = now + REST_US;
    } else if (surface_desktop_plane_above()) {
        vid.rests = now + vid.again;
        if (vid.again < REST_MAX_US) vid.again *= 2;
    } else if (vid.held && now >= vid.rests) {
        vid.held = 0;
        if (vid.damage) vid.damage(vid.window, vid.view);
        return;
    } else {
        return;
    }
    if (vid.held || !surface_desktop_plane_serial(&held)) return;
    vid.held = 1;
    surface_desktop_plane_end(vid.window);
    if (vid.damage) vid.damage(vid.window, vid.view);
}

void surface_video_app_tick(int64_t now)
{
    surface_video_status_t st;
    const uint16_t *px;
    tiku_rect_t content;
    uint32_t w, h, pitch, held;
    int changed;

    if (!vid.window) return;
    if (!vid.player) {
        if (vid.window->minimized) return;
        if (!vid.listing && vid.card != surface_desktop_card_foreign()) {
            stop_reading();
            refresh();
        }
        read_next(now);
        return;
    }
    content = tiku_window_content(vid.window);
    layout(content);
    rest(content, now);
    /* The pictures the scanout buffers may read stay as they are in the player. */
    surface_video_player_keep(vid.player, surface_desktop_plane_serial(&held) ? held : UINT32_MAX);
    changed = surface_video_player_tick(vid.player, now);
    surface_video_player_status(vid.player, &st);
    if (st.state != vid.shown_state || st.playing != vid.shown_playing) {
        vid.shown_state = st.state;
        vid.shown_playing = st.playing;
        if (st.state == SURFACE_VIDEO_READY && vid.slider.max != (int)st.duration)
            tiku_slider_init(&vid.slider, 0, st.duration ? (int)st.duration : 1, (int)st.position, 1000);
        if (vid.dirty) *vid.dirty = 1;
    }
    if (!vid.slider.tracking) (void)tiku_slider_set(&vid.slider, (int)st.position);
    if (vid.window->minimized || !vid.damage) return;
    /* A picture the scanout buffers take needs no frame. */
    px = changed ? surface_video_player_picture(vid.player, &w, &h, &pitch) : NULL;
    if (px && surface_desktop_plane_picture(px, w, h, pitch, surface_video_player_serial(vid.player)))
        vid.again = REST_US;
    else if (changed)
        vid.damage(vid.window, vid.view);
    if (st.position / 1000u != vid.shown_second) {
        vid.shown_second = st.position / 1000u;
        vid.damage(vid.window, vid.bar);
    }
}

/** @brief The window went away: keep the place and end the players. */
static void gone(tiku_window_t *w, void *ctx)
{
    (void)w; (void)ctx;
    remember();
    end_player();
    stop_reading();
    vid.window = NULL;
    vid.playing_entry = vid.pressed = -1;
    for (int i = 0; i < vid.files; i++) forget(&vid.file[i]);
    vid.files = vid.first = 0;
}

tiku_window_t *surface_video_app_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                      void (*damage)(tiku_window_t *window, tiku_rect_t rect),
                                      const char *path)
{
    vid.workspace = workspace;
    vid.dirty = dirty;
    vid.damage = damage;
    if (!vid.window) {
        vid.window = tiku_workspace_open(workspace, "TikuVideo",
                                         tiku_rect_intersect(tiku_inset(area, 2), full_frame()),
                                         draw, &vid, &vid);
        if (!vid.window) return NULL;
        tiku_window_set_handlers(vid.window, event, NULL, gone);
        tiku_window_set_opaque(vid.window, 1);
        tiku_dialog_init(&vid.dialog);
        vid.playing_entry = vid.pressed = -1;
        refresh();
    }
    if (path && path[0]) {
        layout(tiku_window_content(vid.window));
        start(path, -1, 0);
    }
    tiku_workspace_activate(workspace, vid.window);
    if (dirty) *dirty = 1;
    return vid.window;
}
