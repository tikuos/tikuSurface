/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets.c - Clock, calendar, photos and data widgets
 *
 * Draws the floating widgets and handles input and updates for Clock,
 * Calendar, Slideshow, Weather and Stocks.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets.h"
#if SURFACE_NET_PREFS
#include "data_sources.h"
#include "browser.h"
#include "weather_radar.h"
#endif
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_image.h"
#include "tiku_text_layout.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include "tiku_work.h"
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

extern int tiku_posix_open(const char *path, int flags) __attribute__((weak));
extern ssize_t tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int tiku_posix_close(int fd) __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define RECORD_MAX       576          /* characters of a record */
#define RECORD_REST_US   500000       /* from the first change to the write */
#define RECORD_EVERY_US  3600000000LL /* between two writes of readings */
#define CLOCK_W          228
#define CLOCK_H          146
#define CAL_W            246
#define CAL_H            244
#define SLIDE_W          256
#define SLIDE_H          196
#define SLIDE_MIN_W      180
#define SLIDE_MIN_H      132
#define SLIDE_MAX        64
#define SLIDE_PATH_MAX   256
#define SLIDE_STEP_US    5000000
#define WEATHER_W        286
#define WEATHER_H        252
#define WEATHER_H_HOURLY 344
#define WEATHER_SLOTS    3
#define WEATHER_HSLOTS   4
#define STOCKS_W         296
#define STOCKS_H         288
#define STOCKS_INDEX_MAX 3
#define STOCKS_WATCH_MAX 8
#define STOCKS_ROW_H     28
#define WIDGET_PI        3.14159265f
#define DRAG_SLOP        5

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    int down;
    int dragging;
    int start_x;
    int start_y;
} widget_drag_t;

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static tiku_workspace_t *widget_ws;

static const char clock_store_path[] = "/data/ts/clock";
static tiku_window_t *clock_win;
static int *clock_dirty;
static widget_drag_t clock_drag;
static int clock_loaded;
static int clock_analog;
static int clock_seconds = 1;
static time_t clock_shown = (time_t)-1;

static tiku_window_t *cal_win;
static int *cal_dirty;
static widget_drag_t cal_drag;
static int cal_year;
static int cal_month;
static int cal_day;
static int cal_today_year;
static int cal_today_month;
static int cal_today_day;
static int cal_today_yday = -1;

#if !SURFACE_EXTERNAL_WIDGETS
static tiku_window_t *slide_win;
static int *slide_dirty;
static widget_drag_t slide_drag;
static char (*slide_paths)[SLIDE_PATH_MAX];
static int slide_count;
static int slide_index;
static int slide_playing = 1;
static int64_t slide_last_step = -1;
static tiku_image_t slide_img;
static int slide_fit_w;
static int slide_fit_h;
static int slide_fit_hit;
static char slide_caption[64];
#endif

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Smaller plain face one rung below the current UI size. */
static const tiku_font_t *small_font(void)
{
    return tiku_font_small();
}

/** @brief Large bold face for the digital clock readout. */
static const tiku_font_t *clock_big_font(void)
{
    const tiku_font_t *base = tiku_font_at(14);
    const tiku_font_t *bold = base ? tiku_font_styled(base, TIKU_FONT_BOLD) : NULL;

    if (bold && bold->hi) return bold->hi;
    if (base && base->hi) return base->hi;
    return tiku_font_bold();
}

/** @brief Whether point (@p x, @p y) lies inside @p r. */
static int pt_in(tiku_rect_t r, int x, int y)
{
    return tiku_rect_contains(r, x, y);
}

/** @brief Cancel any in-flight body drag on widget @p w. */
static void widget_drag_cancel(widget_drag_t *d, tiku_window_t *w)
{
    if (d->dragging && widget_ws && tiku_workspace_moving(widget_ws) == w) {
        tiku_workspace_end_track(widget_ws);
    }
    d->down = 0;
    d->dragging = 0;
}

/** @brief Track body-drag moves on @p w; return 1 on a tap release without drag. */
static int widget_drag_step(widget_drag_t *d, tiku_window_t *w,
                            const tiku_event_t *ev, int *dirty)
{
    (void)dirty;
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u) {
        d->down = 1;
        d->dragging = 0;
        d->start_x = ev->x;
        d->start_y = ev->y;
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && d->down) {
        if (!d->dragging && widget_ws &&
            (abs(ev->x - d->start_x) >= DRAG_SLOP ||
             abs(ev->y - d->start_y) >= DRAG_SLOP)) {
            tiku_workspace_begin_track(widget_ws, w, TIKU_HIT_TAB,
                                       d->start_x, d->start_y);
            d->dragging = 1;
        }
        if (d->dragging && widget_ws) {
            (void)tiku_workspace_track(widget_ws, ev->x, ev->y);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && d->down) {
        int was_drag = d->dragging;

        widget_drag_cancel(d, w);
        return was_drag ? 0 : 1;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        widget_drag_cancel(d, w);
    }
    return 0;
}

/** @brief Return TIKU_S_PRESSED while pointer press @p d holds inside @p r. */
static unsigned widget_btn_pressed(const widget_drag_t *d, tiku_rect_t r)
{
    return (d->down && !d->dragging && pt_in(r, d->start_x, d->start_y))
               ? TIKU_S_PRESSED : 0u;
}

/** @brief Draw a line segment from (@p x0,@p y0) to (@p x1,@p y1). */
static void draw_line_seg(tiku_surface_t *s, int x0, int y0, int x1, int y1,
                          int thick, tiku_rgb_t color)
{
    tiku_line(s, x0, y0, x1, y1, thick, color);
}

/** @brief A widget's values as a file of the store. They change one at a
 *         time, so the widget's tick writes them together, on a worker: a
 *         write erases flash and waits for it. */
typedef struct {
    const char *path;
    int (*format)(char *text, size_t max);  /* the length, as snprintf() */
    uint8_t changed;                        /* RECORD_ bits since the last tick */
    uint8_t wanted;                         /* and those not written yet */
    uint8_t writing;
    int64_t due;
    int64_t next;                           /* the earliest for readings alone */
} record_t;

enum { RECORD_READING = 1, RECORD_CHOICE = 2 };    /* what a feed gives, what the user sets */

typedef struct {
    record_t *record;
    size_t length;
    char text[RECORD_MAX];
} record_job_t;

static void record_write(void *ctx)
{
    const record_job_t *job = ctx;
    int fd = tiku_posix_open(job->record->path, O_WRONLY | O_CREAT | O_TRUNC);

    if (fd < 0) return;
    (void)tiku_posix_write(fd, job->text, job->length);
    (void)tiku_posix_close(fd);
}

static void record_written(void *ctx) { ((record_job_t *)ctx)->record->writing = 0; }

/** @brief Write @p r when it is time: a choice soon after it was made,
 *         readings at most once in RECORD_EVERY_US. */
static void record_tick(record_t *r, int64_t now)
{
    tiku_work_job_t work = {record_write, record_written, free, NULL, "widget-record"};
    record_job_t *job;
    int n;

    if (r->changed && !r->wanted) r->due = now + RECORD_REST_US;
    r->wanted |= r->changed;
    r->changed = 0;
    if (!r->wanted || r->writing || now < r->due) return;
    if (!(r->wanted & RECORD_CHOICE) && now < r->next) return;
    if ((uintptr_t)tiku_posix_open == 0u || (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    r->due = now + RECORD_REST_US;
    if ((job = malloc(sizeof *job)) == NULL) return;
    n = r->format(job->text, sizeof job->text);
    job->record = r;
    job->length = (size_t)n;
    work.ctx = job;
    if (n <= 0 || (size_t)n >= sizeof job->text || tiku_work_post(&work) != 0) {
        free(job);
        return;
    }
    r->writing = 1;
    r->wanted = 0;
    r->next = now + RECORD_EVERY_US;
}

/** @brief Persist Clock mode and seconds preference to /data/ts/clock. */
static void clock_save(void)
{
    char buf[48];
    int n, fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    n = snprintf(buf, sizeof buf, "analog=%d\nseconds=%d\n",
                 clock_analog ? 1 : 0, clock_seconds ? 1 : 0);
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    fd = tiku_posix_open(clock_store_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, (size_t)n);
    (void)tiku_posix_close(fd);
}

/** @brief Load persisted Clock mode and seconds preference once. */
static void clock_ensure_loaded(void)
{
    char buf[64];
    ssize_t got;
    int fd;
    char *line;

    if (clock_loaded) return;
    clock_loaded = 1;
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(clock_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';
    line = buf;
    while (*line != '\0') {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        if (strncmp(line, "analog=", 7u) == 0) {
            clock_analog = (atoi(line + 7) != 0);
        } else if (strncmp(line, "seconds=", 8u) == 0) {
            clock_seconds = (atoi(line + 8) != 0);
        }
        if (!nl) break;
        line = nl + 1;
    }
}

/** @brief Clock widget toggle button rectangles inside content rect @p r. */
static void clock_pills(tiku_rect_t r, tiku_rect_t *mode_pill,
                        tiku_rect_t *sec_pill)
{
    int ph = 26;
    int py = r.y + r.h - 8 - ph;

    if (clock_analog) {
        *mode_pill = (tiku_rect_t){ r.x + r.w - 88, py, 78, ph };
        *sec_pill = (tiku_rect_t){ 0, 0, 0, 0 };
    } else {
        *mode_pill = (tiku_rect_t){ r.x + 10, py, 78, ph };
        *sec_pill = (tiku_rect_t){ r.x + r.w - 68, py, 58, ph };
    }
}

/** @brief Paint the Clock widget in either Digital or Analog mode. */
static void clock_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                        void *ctx)
{
    const tiku_font_t *sf = small_font();
    const tiku_font_t *bold = tiku_font_bold();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    time_t now = time(NULL);
    struct tm tmv;
    tiku_rect_t mode_pill, sec_pill;
    char hm[16], date_s[32], day_s[24];

    (void)w;
    (void)ctx;
    (void)localtime_r(&now, &tmv);
    clock_pills(r, &mode_pill, &sec_pill);

    tiku_ui_panel(s, r);
    if (clock_analog) {
        int rad = 42;
        int cx = r.x + 12 + rad;
        int cy = r.y + r.h / 2;
        tiku_rect_t dial = { cx - rad, cy - rad, rad * 2 + 1, rad * 2 + 1 };
        float sec_a = ((float)tmv.tm_sec / 60.0f) * 2.0f * WIDGET_PI - WIDGET_PI * 0.5f;
        float min_a = (((float)tmv.tm_min + (float)tmv.tm_sec / 60.0f) / 60.0f) *
                      2.0f * WIDGET_PI - WIDGET_PI * 0.5f;
        float hr_a = (((float)(tmv.tm_hour % 12) + (float)tmv.tm_min / 60.0f) / 12.0f) *
                     2.0f * WIDGET_PI - WIDGET_PI * 0.5f;
        int rx = cx + rad + 12;

        tiku_fill_round(s, dial, rad, TIKU_CORNER_ALL, TIKU_C_DOC);
        tiku_frame_round(s, dial, rad, TIKU_CORNER_ALL, border);
        for (int i = 0; i < 12; i++) {
            float a = ((float)i / 12.0f) * 2.0f * WIDGET_PI;
            int inner = (i % 3 == 0) ? rad - 7 : rad - 4;
            int x0 = cx + (int)(cosf(a) * (float)inner);
            int y0 = cy + (int)(sinf(a) * (float)inner);
            int x1 = cx + (int)(cosf(a) * (float)(rad - 2));
            int y1 = cy + (int)(sinf(a) * (float)(rad - 2));

            draw_line_seg(s, x0, y0, x1, y1, (i % 3 == 0) ? 2 : 1, quiet);
        }
        draw_line_seg(s, cx, cy,
                      cx + (int)(cosf(hr_a) * (float)(rad - 18)),
                      cy + (int)(sinf(hr_a) * (float)(rad - 18)), 2, TIKU_C_TEXT);
        draw_line_seg(s, cx, cy,
                      cx + (int)(cosf(min_a) * (float)(rad - 10)),
                      cy + (int)(sinf(min_a) * (float)(rad - 10)), 2, TIKU_C_TEXT);
        draw_line_seg(s, cx, cy,
                      cx + (int)(cosf(sec_a) * (float)(rad - 8)),
                      cy + (int)(sinf(sec_a) * (float)(rad - 8)), 1, 0xd44638);
        tiku_fill_round(s, (tiku_rect_t){ cx - 2, cy - 2, 5, 5 },
                        2, TIKU_CORNER_ALL, TIKU_C_SELECT);

        if (strftime(hm, sizeof hm, "%H:%M", &tmv) == 0) {
            snprintf(hm, sizeof hm, "--:--");
        }
        if (strftime(day_s, sizeof day_s, "%a", &tmv) == 0) day_s[0] = '\0';
        if (strftime(date_s, sizeof date_s, "%e %b", &tmv) == 0) date_s[0] = '\0';
        tiku_text(s, bold, rx, r.y + 18 + bold->ascent, hm, TIKU_C_TEXT);
        tiku_text(s, sf, rx, r.y + 38 + sf->ascent, day_s, quiet);
        tiku_text(s, sf, rx, r.y + 54 + sf->ascent, date_s, quiet);
        tiku_ui_button(s, mode_pill, "Digital",
                       widget_btn_pressed(&clock_drag, mode_pill));
    } else {
        const tiku_font_t *big = clock_big_font();
        int card_h = r.h - 48;
        tiku_rect_t card = { r.x + 8, r.y + 8, r.w - 16, card_h };

        if (strftime(hm, sizeof hm, clock_seconds ? "%H:%M:%S" : "%H:%M", &tmv) == 0) {
            snprintf(hm, sizeof hm, "--:--");
        }
        if (strftime(date_s, sizeof date_s, "%a, %e %b %Y", &tmv) == 0) {
            date_s[0] = '\0';
        }
        tiku_fill_round(s, card, 5, TIKU_CORNER_ALL, TIKU_C_DOC);
        tiku_frame_round(s, card, 5, TIKU_CORNER_ALL, border);
        tiku_text_centered(s, big,
                           (tiku_rect_t){ card.x, card.y + 10, card.w, big->height },
                           hm, TIKU_C_TEXT);
        tiku_text_centered(s, sf,
                           (tiku_rect_t){ card.x, card.y + card.h - sf->height - 8,
                                          card.w, sf->height },
                           date_s, tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
        tiku_ui_button(s, mode_pill, "Analog",
                       widget_btn_pressed(&clock_drag, mode_pill));
        tiku_ui_button(s, sec_pill, "Sec",
                       (clock_seconds ? TIKU_S_ON : 0u) |
                       widget_btn_pressed(&clock_drag, sec_pill));
    }
}

/** @brief Handle Clock widget body dragging and mode/seconds button taps. */
static int clock_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t mode_pill, sec_pill;
    int had_press;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    clock_pills(r, &mode_pill, &sec_pill);
    had_press = widget_btn_pressed(&clock_drag, mode_pill) ||
                (!clock_analog && widget_btn_pressed(&clock_drag, sec_pill));
    if (!widget_drag_step(&clock_drag, w, ev, clock_dirty)) {
        int now_press = widget_btn_pressed(&clock_drag, mode_pill) ||
                        (!clock_analog && widget_btn_pressed(&clock_drag, sec_pill));
        if (had_press != now_press) {
            tiku_trk_builtin_damage(w, w->frame);
        }
        return 0;
    }
    if (pt_in(mode_pill, clock_drag.start_x, clock_drag.start_y) &&
        pt_in(mode_pill, ev->x, ev->y)) {
        clock_analog = !clock_analog;
        clock_shown = (time_t)-1;
        clock_save();
        tiku_trk_builtin_damage(w, w->frame);
        return 0;
    }
    if (!clock_analog &&
        pt_in(sec_pill, clock_drag.start_x, clock_drag.start_y) &&
        pt_in(sec_pill, ev->x, ev->y)) {
        clock_seconds = !clock_seconds;
        clock_shown = (time_t)-1;
        clock_save();
        tiku_trk_builtin_damage(w, w->frame);
        return 0;
    }
    if (had_press) {
        tiku_trk_builtin_damage(w, w->frame);
    }
    return 0;
}

/** @brief Clear the cached Clock widget handle on destroy. */
static void clock_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    widget_drag_cancel(&clock_drag, w);
    clock_win = NULL;
    clock_shown = (time_t)-1;
}

tiku_window_t *surface_clock_widget_open(tiku_workspace_t *workspace,
                                         tiku_rect_t area, int *dirty,
                                         const char *path)
{
    (void)path;
    widget_ws = workspace;
    clock_dirty = dirty;
    clock_ensure_loaded();
    if (!clock_win || !clock_win->open) {
        int x = area.x + area.w - CLOCK_W - 24;
        int y = area.y + 20;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        frame = (tiku_rect_t){ x, y, CLOCK_W, CLOCK_H };
        clock_shown = (time_t)-1;
        clock_win = tiku_workspace_open(workspace, "Clock", frame,
                                        clock_paint, NULL, NULL);
        if (!clock_win) return NULL;
        tiku_window_set_opaque(clock_win, 1);
        tiku_window_set_size_controls(clock_win, 0, 0);
        tiku_window_set_tab_auto_hide(clock_win, 1);
        tiku_window_set_handlers(clock_win, clock_event, NULL, clock_destroy);
    }
    tiku_workspace_activate(workspace, clock_win);
    if (dirty) *dirty = 1;
    return clock_win;
}

void surface_clock_widget_tick(int64_t now)
{
    time_t cur;
    time_t bucket;

    (void)now;
    if (!clock_win || !clock_win->open || clock_win->minimized || clock_win->hidden) {
        return;
    }
    cur = time(NULL);
    bucket = (clock_analog || clock_seconds) ? cur : (cur / 60);
    if (bucket != clock_shown) {
        clock_shown = bucket;
        tiku_trk_builtin_damage(clock_win, tiku_window_content(clock_win));
    }
}

void surface_clock_widget_status(int *open, int *analog, int *seconds)
{
    clock_ensure_loaded();
    if (open) *open = (clock_win != NULL && clock_win->open);
    if (analog) *analog = clock_analog;
    if (seconds) *seconds = clock_seconds;
}

void surface_clock_widget_set_mode(int analog)
{
    clock_ensure_loaded();
    clock_analog = analog != 0;
    clock_shown = (time_t)-1;
    clock_save();
    if (clock_win && clock_win->open) {
        tiku_trk_builtin_damage(clock_win, clock_win->frame);
    }
}

void surface_clock_widget_set_seconds(int seconds)
{
    clock_ensure_loaded();
    clock_seconds = seconds != 0;
    clock_shown = (time_t)-1;
    clock_save();
    if (clock_win && clock_win->open) {
        tiku_trk_builtin_damage(clock_win, clock_win->frame);
    }
}

void surface_clock_widget_close(void)
{
    if (clock_win && clock_win->open && widget_ws) {
        tiku_workspace_close(widget_ws, clock_win);
        if (clock_dirty) *clock_dirty = 1;
    }
}

/** @brief Number of days in Gregorian month @p month (1..12) of @p year. */
static int cal_days_in_month(int year, int month)
{
    static const int days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };

    if (month < 1 || month > 12) return 30;
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) {
        return 29;
    }
    return days[month - 1];
}

/** @brief Weekday index (0=Sun..6=Sat) for @p year-@p month-@p day. */
static int cal_weekday(int year, int month, int day)
{
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y = year - (month < 3);

    return (y + y / 4 - y / 100 + y / 400 + t[month - 1] + day) % 7;
}

/** @brief Refresh cached today fields from wall time, returning 1 on change. */
static int cal_sync_today(int reset_view)
{
    time_t now = time(NULL);
    struct tm tmv;
    int changed;

    (void)localtime_r(&now, &tmv);
    changed = (tmv.tm_year + 1900 != cal_today_year) ||
              (tmv.tm_yday != cal_today_yday);
    cal_today_year = tmv.tm_year + 1900;
    cal_today_month = tmv.tm_mon + 1;
    cal_today_day = tmv.tm_mday;
    cal_today_yday = tmv.tm_yday;
    if (reset_view || cal_year == 0) {
        cal_year = cal_today_year;
        cal_month = cal_today_month;
        cal_day = cal_today_day;
    }
    return changed;
}

/** @brief Shift displayed calendar month by @p delta, clamping the day. */
static void cal_shift_month(int delta)
{
    int m = cal_month + delta;
    int maxd;

    while (m < 1) {
        m += 12;
        cal_year--;
    }
    while (m > 12) {
        m -= 12;
        cal_year++;
    }
    cal_month = m;
    maxd = cal_days_in_month(cal_year, cal_month);
    if (cal_day > maxd) cal_day = maxd;
}

/** @brief Calendar widget geometry inside content rectangle @p r. */
typedef struct {
    tiku_rect_t prev_btn;
    tiku_rect_t next_btn;
    tiku_rect_t title;
    tiku_rect_t card;
    tiku_rect_t today_btn;
    int cell_w;
    int cell_h;
    int grid_x;
    int grid_y;
} cal_layout_t;

/** @brief Compute button and day-grid rectangles for Calendar content @p r. */
static cal_layout_t cal_layout(tiku_rect_t r)
{
    cal_layout_t l;
    int pad = 8;
    int card_w = r.w - 2 * pad;

    l.prev_btn = (tiku_rect_t){ r.x + pad, r.y + pad, 30, 26 };
    l.next_btn = (tiku_rect_t){ r.x + r.w - pad - 30, r.y + pad, 30, 26 };
    l.title = (tiku_rect_t){ l.prev_btn.x + l.prev_btn.w + 4, r.y + pad,
                             l.next_btn.x - (l.prev_btn.x + l.prev_btn.w + 8), 26 };
    l.card = (tiku_rect_t){ r.x + pad, r.y + 40, card_w, 136 };
    l.cell_w = card_w / 7;
    l.cell_h = 18;
    l.grid_x = l.card.x + (card_w - l.cell_w * 7) / 2;
    l.grid_y = l.card.y + 22;
    l.today_btn = (tiku_rect_t){ r.x + r.w - pad - 72, r.y + r.h - pad - 26,
                                 72, 26 };
    return l;
}

/** @brief Paint the floating Calendar desktop widget. */
static void cal_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                      void *ctx)
{
    static const char *const months[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    static const char *const short_months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static const char *const wdays[7] = {
        "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"
    };
    static const char *const short_wdays[7] = {
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
    };
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = small_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t faint = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t sel_tint = tiku_tint(TIKU_C_DOC, TIKU_DARKEN_1);
    cal_layout_t l = cal_layout(r);
    char hdr[32], foot[32];
    int first, days, prev_y, prev_m, prev_days;
    int on_today;

    (void)w;
    (void)ctx;
    tiku_ui_panel(s, r);

    tiku_ui_button(s, l.prev_btn, "<", widget_btn_pressed(&cal_drag, l.prev_btn));
    tiku_ui_button(s, l.next_btn, ">", widget_btn_pressed(&cal_drag, l.next_btn));
    snprintf(hdr, sizeof hdr, "%s %d", months[cal_month - 1], cal_year);
    tiku_text_centered(s, bold, l.title, hdr, TIKU_C_TEXT);

    tiku_fill_round(s, l.card, 5, TIKU_CORNER_ALL, TIKU_C_DOC);
    for (int col = 0; col < 7; col++) {
        tiku_rect_t cell = { l.grid_x + col * l.cell_w, l.card.y + 2,
                             l.cell_w, 18 };

        tiku_text_centered(s, sf, cell, wdays[col], faint);
    }
    tiku_hline(s, l.card.x + 6, l.card.y + 20, l.card.w - 12,
               tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1));

    first = cal_weekday(cal_year, cal_month, 1);
    days = cal_days_in_month(cal_year, cal_month);
    prev_m = cal_month == 1 ? 12 : cal_month - 1;
    prev_y = cal_month == 1 ? cal_year - 1 : cal_year;
    prev_days = cal_days_in_month(prev_y, prev_m);

    for (int row = 0; row < 6; row++) {
        for (int col = 0; col < 7; col++) {
            int offset = row * 7 + col - first + 1;
            int in_month = (offset >= 1 && offset <= days);
            int d = in_month ? offset
                             : (offset < 1 ? prev_days + offset : offset - days);
            tiku_rect_t cell = { l.grid_x + col * l.cell_w + 2,
                                 l.grid_y + row * l.cell_h + 1,
                                 l.cell_w - 4, l.cell_h - 2 };
            int is_today = in_month && cal_year == cal_today_year &&
                           cal_month == cal_today_month && d == cal_today_day;
            int is_sel = in_month && d == cal_day;
            char num[12];

            snprintf(num, sizeof num, "%d", d);
            if (is_today) {
                tiku_fill_round(s, cell, 4, TIKU_CORNER_ALL, TIKU_C_SELECT);
                tiku_text_centered(s, sf, cell, num, TIKU_C_SELTEXT);
            } else if (is_sel) {
                tiku_fill_round(s, cell, 4, TIKU_CORNER_ALL, sel_tint);
                tiku_frame_round(s, cell, 4, TIKU_CORNER_ALL, TIKU_C_SELECT);
                tiku_text_centered(s, sf, cell, num, TIKU_C_TEXT);
            } else {
                tiku_text_centered(s, sf, cell, num,
                                   in_month ? TIKU_C_TEXT : faint);
            }
        }
    }
    tiku_frame_round(s, l.card, 5, TIKU_CORNER_ALL, border);

    {
        int wd = cal_weekday(cal_year, cal_month, cal_day);

        snprintf(foot, sizeof foot, "%s, %d %s %d", short_wdays[wd],
                 cal_day, short_months[cal_month - 1], cal_year);
    }
    tiku_text(s, sf, r.x + 10, l.today_btn.y + (l.today_btn.h - sf->height) / 2 +
              sf->ascent, foot, quiet);
    on_today = (cal_year == cal_today_year && cal_month == cal_today_month &&
                cal_day == cal_today_day);
    tiku_ui_button(s, l.today_btn, "Today",
                   (!on_today ? TIKU_S_ON : 0u) |
                   widget_btn_pressed(&cal_drag, l.today_btn));
}

/** @brief Handle Calendar body dragging, month navigation and day selection. */
static int cal_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    cal_layout_t l = cal_layout(r);
    int had_press;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_ESCAPE) return 1;
        if (ev->key == TIKU_KEY_LEFT) {
            cal_shift_month(-1);
            tiku_trk_builtin_damage(w, w->frame);
        } else if (ev->key == TIKU_KEY_RIGHT) {
            cal_shift_month(1);
            tiku_trk_builtin_damage(w, w->frame);
        }
        return 0;
    }
    had_press = widget_btn_pressed(&cal_drag, l.prev_btn) ||
                widget_btn_pressed(&cal_drag, l.next_btn) ||
                widget_btn_pressed(&cal_drag, l.today_btn);
    if (!widget_drag_step(&cal_drag, w, ev, cal_dirty)) {
        int now_press = widget_btn_pressed(&cal_drag, l.prev_btn) ||
                        widget_btn_pressed(&cal_drag, l.next_btn) ||
                        widget_btn_pressed(&cal_drag, l.today_btn);
        if (had_press != now_press) {
            tiku_trk_builtin_damage(w, w->frame);
        }
        return 0;
    }
    if (pt_in(l.prev_btn, cal_drag.start_x, cal_drag.start_y) &&
        pt_in(l.prev_btn, ev->x, ev->y)) {
        cal_shift_month(-1);
        tiku_trk_builtin_damage(w, w->frame);
        return 0;
    }
    if (pt_in(l.next_btn, cal_drag.start_x, cal_drag.start_y) &&
        pt_in(l.next_btn, ev->x, ev->y)) {
        cal_shift_month(1);
        tiku_trk_builtin_damage(w, w->frame);
        return 0;
    }
    if (pt_in(l.today_btn, cal_drag.start_x, cal_drag.start_y) &&
        pt_in(l.today_btn, ev->x, ev->y)) {
        (void)cal_sync_today(1);
        tiku_trk_builtin_damage(w, w->frame);
        return 0;
    }
    if (ev->x >= l.grid_x && ev->x < l.grid_x + 7 * l.cell_w &&
        ev->y >= l.grid_y && ev->y < l.grid_y + 6 * l.cell_h) {
        int col = (ev->x - l.grid_x) / l.cell_w;
        int row = (ev->y - l.grid_y) / l.cell_h;
        int first = cal_weekday(cal_year, cal_month, 1);
        int days = cal_days_in_month(cal_year, cal_month);
        int offset = row * 7 + col - first + 1;

        if (offset < 1) {
            int prev_m = cal_month == 1 ? 12 : cal_month - 1;
            int prev_y = cal_month == 1 ? cal_year - 1 : cal_year;
            int prev_days = cal_days_in_month(prev_y, prev_m);

            cal_shift_month(-1);
            cal_day = prev_days + offset;
        } else if (offset > days) {
            cal_shift_month(1);
            cal_day = offset - days;
        } else {
            cal_day = offset;
        }
        tiku_trk_builtin_damage(w, w->frame);
    } else if (had_press) {
        tiku_trk_builtin_damage(w, w->frame);
    }
    return 0;
}

/** @brief Clear the cached Calendar widget handle on destroy. */
static void cal_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    widget_drag_cancel(&cal_drag, w);
    cal_win = NULL;
}

tiku_window_t *surface_calendar_widget_open(tiku_workspace_t *workspace,
                                            tiku_rect_t area, int *dirty,
                                            const char *path)
{
    (void)path;
    widget_ws = workspace;
    cal_dirty = dirty;
    if (!cal_win || !cal_win->open) {
        int x = area.x + area.w - CAL_W - CLOCK_W - 40;
        int y = area.y + 20;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        frame = (tiku_rect_t){ x, y, CAL_W, CAL_H };
        (void)cal_sync_today(1);
        cal_win = tiku_workspace_open(workspace, "Calendar", frame,
                                      cal_paint, NULL, NULL);
        if (!cal_win) return NULL;
        tiku_window_set_opaque(cal_win, 1);
        tiku_window_set_size_controls(cal_win, 0, 0);
        tiku_window_set_tab_auto_hide(cal_win, 1);
        tiku_window_set_handlers(cal_win, cal_event, NULL, cal_destroy);
    }
    tiku_workspace_activate(workspace, cal_win);
    if (dirty) *dirty = 1;
    return cal_win;
}

void surface_calendar_widget_tick(int64_t now)
{
    int was_today;

    (void)now;
    if (!cal_win || !cal_win->open || cal_win->minimized || cal_win->hidden) {
        return;
    }
    was_today = (cal_year == cal_today_year && cal_month == cal_today_month &&
                 cal_day == cal_today_day);
    if (cal_sync_today(was_today)) {
        tiku_trk_builtin_damage(cal_win, tiku_window_content(cal_win));
    }
}

void surface_calendar_widget_status(int *open, int *year, int *month, int *day)
{
    int is_open = (cal_win != NULL && cal_win->open);

    if (open) *open = is_open;
    if (cal_year == 0) (void)cal_sync_today(1);
    if (year) *year = cal_year;
    if (month) *month = cal_month;
    if (day) *day = cal_day;
}

int surface_calendar_widget_set_date(int year, int month, int day)
{
    if (year == 0) {
        (void)cal_sync_today(1);
    } else {
        if (year < 1970 || year > 2199 || month < 1 || month > 12 ||
            day < 1 || day > cal_days_in_month(year, month)) {
            return 0;
        }
        cal_year = year;
        cal_month = month;
        cal_day = day;
    }
    if (cal_win && cal_win->open) {
        tiku_trk_builtin_damage(cal_win, tiku_window_content(cal_win));
    }
    return 1;
}

void surface_calendar_widget_close(void)
{
    if (cal_win && cal_win->open && widget_ws) {
        tiku_workspace_close(widget_ws, cal_win);
        if (cal_dirty) *cal_dirty = 1;
    }
}

/** @brief Intersect two rectangles, returning an empty rectangle if disjoint. */
static tiku_rect_t clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);

    if (x1 <= x0 || y1 <= y0) return (tiku_rect_t){ 0, 0, 0, 0 };
    return (tiku_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

#if !SURFACE_EXTERNAL_WIDGETS
/** @brief Case-insensitive suffix comparison for image filenames. */
static int has_ext_ci(const char *name, const char *ext)
{
    size_t nlen = strlen(name);
    size_t elen = strlen(ext);

    if (nlen <= elen) return 0;
    name += nlen - elen;
    for (size_t i = 0u; i < elen; i++) {
        if (tolower((unsigned char)name[i]) != tolower((unsigned char)ext[i])) {
            return 0;
        }
    }
    return 1;
}

/** @brief Whether @p name carries a supported PNG, JPEG or BMP extension. */
static int is_image_name(const char *name)
{
    if (!name || name[0] == '.') return 0;
    return has_ext_ci(name, ".jpg") || has_ext_ci(name, ".jpeg") ||
           has_ext_ci(name, ".png") || has_ext_ci(name, ".bmp");
}

/** @brief Append all regular image files in @p dir_path into slide_paths. */
static void slide_scan_dir(const char *dir_path)
{
    DIR *dir;
    struct dirent *de;

    if (!dir_path || !dir_path[0] || !slide_paths || slide_count >= SLIDE_MAX) {
        return;
    }
    dir = opendir(dir_path);
    if (!dir) return;
    while ((de = readdir(dir)) != NULL && slide_count < SLIDE_MAX) {
        char full[SLIDE_PATH_MAX];
        struct stat st;
        int n;
        int dup = 0;

        if (!is_image_name(de->d_name)) continue;
        n = snprintf(full, sizeof full, "%s/%s", dir_path, de->d_name);
        if (n < 0 || (size_t)n >= sizeof full) continue;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        for (int i = 0; i < slide_count; i++) {
            if (strcmp(slide_paths[i], full) == 0) {
                dup = 1;
                break;
            }
        }
        if (dup) continue;
        snprintf(slide_paths[slide_count], SLIDE_PATH_MAX, "%s", full);
        slide_count++;
    }
    closedir(dir);
}

/** @brief Sort collected slideshow paths lexicographically. */
static void slide_sort_paths(void)
{
    for (int i = 0; i < slide_count; i++) {
        for (int j = i + 1; j < slide_count; j++) {
            if (strcmp(slide_paths[i], slide_paths[j]) > 0) {
                char tmp[SLIDE_PATH_MAX];

                memcpy(tmp, slide_paths[i], sizeof tmp);
                memcpy(slide_paths[i], slide_paths[j], sizeof tmp);
                memcpy(slide_paths[j], tmp, sizeof tmp);
            }
        }
    }
}

/** @brief Extract a clean stem name from @p path into @p out. */
static void slide_stem(const char *path, char *out, size_t cap)
{
    const char *leaf = strrchr(path, '/');
    const char *dot;
    size_t len;

    leaf = leaf ? leaf + 1 : path;
    dot = strrchr(leaf, '.');
    len = (dot && dot > leaf) ? (size_t)(dot - leaf) : strlen(leaf);
    if (len >= cap) len = cap - 1u;
    memcpy(out, leaf, len);
    out[len] = '\0';
}

/** @brief Slideshow canvas and bottom control rectangles inside @p r. */
typedef struct {
    tiku_rect_t canvas;
    tiku_rect_t prev_btn;
    tiku_rect_t play_btn;
    tiku_rect_t next_btn;
    tiku_rect_t label;
    tiku_rect_t pick_btn;
} slide_layout_t;

/** @brief Compute photo canvas and control strip geometry for content @p r. */
static slide_layout_t slide_layout(tiku_rect_t r)
{
    slide_layout_t l;
    int bh = 18;
    int by = r.y + r.h - bh;
    int x = r.x;
    int grip_w = 14;

    l.canvas = (tiku_rect_t){ r.x, r.y, r.w, by - 2 - r.y };
    if (l.canvas.w < 16) l.canvas.w = 16;
    if (l.canvas.h < 24) l.canvas.h = 24;
    l.prev_btn = (tiku_rect_t){ x, by, 20, bh };
    x += 22;
    l.play_btn = (tiku_rect_t){ x, by, 22, bh };
    x += 24;
    l.next_btn = (tiku_rect_t){ x, by, 20, bh };
    x += 23;
    l.pick_btn = (tiku_rect_t){ r.x + r.w - grip_w - 22, by, 22, bh };
    l.label = (tiku_rect_t){ x, by, l.pick_btn.x - 3 - x, bh };
    return l;
}

/** @brief Convert decoded ARGB pixels to opaque 0x00RRGGBB over matte @p bg. */
static void slide_flatten_alpha(tiku_image_t *im, tiku_rgb_t bg)
{
    unsigned br = (bg >> 16) & 0xffu;
    unsigned bgc = (bg >> 8) & 0xffu;
    unsigned bb = bg & 0xffu;
    size_t n = (size_t)im->w * (size_t)im->h;

    for (size_t i = 0u; i < n; i++) {
        uint32_t p = im->px[i];
        unsigned a = (p >> 24) & 0xffu;

        if (a == 0xffu) {
            im->px[i] = p & 0x00ffffffu;
            continue;
        }
        unsigned r = ((((p >> 16) & 0xffu) * a) + (br * (255u - a))) / 255u;
        unsigned g = ((((p >> 8) & 0xffu) * a) + (bgc * (255u - a))) / 255u;
        unsigned b = (((p & 0xffu) * a) + (bb * (255u - a))) / 255u;
        im->px[i] = (r << 16) | (g << 8) | b;
    }
}

/** @brief Draw one Slideshow transport or folder pill button with a glyph. */
static void paint_slide_btn(tiku_surface_t *s, tiku_rect_t b, int kind,
                            int active)
{
    tiku_rgb_t fg = active ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    int cx = b.x + b.w / 2;
    int cy = b.y + b.h / 2;

    tiku_ui_button(s, b, "", active ? TIKU_S_DEFAULT : 0u);
    if (kind == 0) {
        tiku_vline(s, cx - 3, cy - 3, 7, fg);
        for (int i = 0; i < 4; i++) {
            tiku_vline(s, cx - 1 + i, cy - i, 2 * i + 1, fg);
        }
    } else if (kind == 1) {
        if (active) {
            tiku_fill(s, (tiku_rect_t){ cx - 3, cy - 4, 2, 8 }, fg);
            tiku_fill(s, (tiku_rect_t){ cx + 1, cy - 4, 2, 8 }, fg);
        } else {
            for (int i = 0; i < 4; i++) {
                tiku_vline(s, cx + 2 - i, cy - i, 2 * i + 1, fg);
            }
        }
    } else if (kind == 2) {
        for (int i = 0; i < 4; i++) {
            tiku_vline(s, cx + 1 - i, cy - i, 2 * i + 1, fg);
        }
        tiku_vline(s, cx + 3, cy - 3, 7, fg);
    } else {
        tiku_fill(s, (tiku_rect_t){ cx - 5, cy - 4, 4, 2 }, fg);
        tiku_frame(s, (tiku_rect_t){ cx - 5, cy - 2, 10, 6 }, fg);
        tiku_hline(s, cx - 4, cy - 1, 8, fg);
    }
}

/** @brief Decode the active slide bounded to the photo canvas dimensions. */
static void slide_load_current(void)
{
    tiku_image_t next = { 0 };
    int max_w = SLIDE_W - 12;
    int max_h = SLIDE_H - 52;

    if (slide_win && slide_win->open) {
        slide_layout_t l = slide_layout(tiku_window_content(slide_win));

        if (l.canvas.w > 4) max_w = l.canvas.w - 2;
        if (l.canvas.h > 4) max_h = l.canvas.h - 2;
    }
    tiku_image_free(&slide_img);
    slide_fit_w = max_w;
    slide_fit_h = max_h;
    slide_fit_hit = 0;
    slide_caption[0] = '\0';
    if (slide_count <= 0 || !slide_paths) return;
    if (slide_index < 0 || slide_index >= slide_count) slide_index = 0;

    for (int attempt = 0; attempt < slide_count; attempt++) {
        int idx = (slide_index + attempt) % slide_count;

        if (tiku_image_load_fit(slide_paths[idx], max_w, max_h, &next) ==
            TIKU_IMG_OK) {
            char stem[40];

            slide_flatten_alpha(&next, 0x16191e);
            slide_img = next;
            slide_fit_hit = (next.w >= max_w - 2 || next.h >= max_h - 2);
            slide_index = idx;
            slide_stem(slide_paths[idx], stem, sizeof stem);
            snprintf(slide_caption, sizeof slide_caption, "%s (%d/%d)",
                     stem, slide_index + 1, slide_count);
            return;
        }
    }
    snprintf(slide_caption, sizeof slide_caption, "Unreadable image");
}

/** @brief Populate slide_paths from user image folders or bundled wallpapers. */
static void slide_discover_default(void)
{
    const char *env_dir = getenv("TIKU_SLIDESHOW_DIR");
    const char *home = getenv("HOME");
    char dir[SLIDE_PATH_MAX];

    if (!slide_paths) {
        slide_paths = calloc(SLIDE_MAX, sizeof *slide_paths);
        if (!slide_paths) return;
    }
    slide_count = 0;
    slide_index = 0;
    if (env_dir && env_dir[0]) {
        slide_scan_dir(env_dir);
    } else {
        if (home && home[0]) {
            snprintf(dir, sizeof dir, "%s/Pictures", home);
            slide_scan_dir(dir);
            snprintf(dir, sizeof dir, "%s/Documents", home);
            slide_scan_dir(dir);
        }
        slide_scan_dir("/Card");
        if (slide_count == 0) slide_scan_dir("/system/wallpapers");
    }
    slide_sort_paths();
}

/** @brief Load all images from @p path's folder and start on @p path. */
static void slide_load_from_file(const char *path)
{
    char dir[SLIDE_PATH_MAX];
    const char *slash;

    if (!path || !path[0]) return;
    if (!slide_paths) {
        slide_paths = calloc(SLIDE_MAX, sizeof *slide_paths);
        if (!slide_paths) return;
    }
    slide_count = 0;
    slide_index = 0;
    slash = strrchr(path, '/');
    if (slash && slash > path) {
        size_t len = (size_t)(slash - path);

        if (len >= sizeof dir) len = sizeof dir - 1u;
        memcpy(dir, path, len);
        dir[len] = '\0';
        slide_scan_dir(dir);
    }
    slide_sort_paths();
    if (slide_count == 0) {
        snprintf(slide_paths[0], SLIDE_PATH_MAX, "%s", path);
        slide_count = 1;
    }
    for (int i = 0; i < slide_count; i++) {
        if (strcmp(slide_paths[i], path) == 0) {
            slide_index = i;
            break;
        }
    }
    slide_load_current();
    slide_last_step = -1;
}

/** @brief Step the active slide by @p delta and repaint the widget. */
static void slide_step(int delta)
{
    if (slide_count <= 0) return;
    slide_index = (slide_index + delta) % slide_count;
    if (slide_index < 0) slide_index += slide_count;
    slide_load_current();
    slide_last_step = -1;
    if (slide_win && slide_win->open) {
        tiku_trk_builtin_damage(slide_win, tiku_window_content(slide_win));
    }
}

/** @brief File-picker callback switching the Slideshow to @p path's folder. */
static void slide_picked(void *ctx, const char *path)
{
    (void)ctx;
    if (!slide_win || !slide_win->open || !path || !path[0]) return;
    slide_load_from_file(path);
    tiku_trk_builtin_damage(slide_win, slide_win->frame);
}

/** @brief Paint the floating Slideshow desktop widget. */
static void slide_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                        void *ctx)
{
    const tiku_font_t *sf = small_font();
    int sf_px = tiku_font_size() - 2;
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    slide_layout_t l = slide_layout(r);
    tiku_rect_t saved;
    char elided[64];

    (void)w;
    (void)ctx;
    if (sf_px < 10) sf_px = 10;
    tiku_ui_panel(s, r);

    tiku_fill(s, l.canvas, 0x16191e);
    saved = s->clip;
    tiku_clip_set(s, clip_intersect(saved, (tiku_rect_t){ l.canvas.x + 1,
                                                          l.canvas.y + 1,
                                                          l.canvas.w - 2,
                                                          l.canvas.h - 2 }));
    if (slide_img.px && slide_img.w > 0 && slide_img.h > 0) {
        int avail_w = l.canvas.w - 2;
        int avail_h = l.canvas.h - 2;
        tiku_surface_t src = {
            .px = slide_img.px,
            .w = slide_img.w,
            .h = slide_img.h,
            .scale = 1,
            .stride = slide_img.w
        };
        int need_scale = (avail_w > 0 && avail_h > 0) &&
                         (slide_img.w > avail_w || slide_img.h > avail_h ||
                          (slide_fit_hit &&
                           (avail_w != slide_fit_w || avail_h != slide_fit_h)));

        if (need_scale) {
            int dw = avail_w;
            int dh = (int)((int64_t)slide_img.h * avail_w / slide_img.w);
            tiku_rect_t dst;

            if (dh > avail_h) {
                dh = avail_h;
                dw = (int)((int64_t)slide_img.w * avail_h / slide_img.h);
            }
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            dst = (tiku_rect_t){
                l.canvas.x + 1 + (avail_w - dw) / 2,
                l.canvas.y + 1 + (avail_h - dh) / 2,
                dw, dh
            };
            tiku_blend_scaled(s, dst, &src, 1.0f);
        } else {
            int px = l.canvas.x + (l.canvas.w - slide_img.w) / 2;
            int py = l.canvas.y + (l.canvas.h - slide_img.h) / 2;

            tiku_blit(s, px, py, &src);
        }
    } else {
        tiku_text_centered(s, sf, l.canvas, "No images found", 0x9aa2b1);
    }
    tiku_clip_set(s, saved);
    tiku_frame(s, l.canvas, border);

    paint_slide_btn(s, l.prev_btn, 0, 0);
    paint_slide_btn(s, l.play_btn, 1, slide_playing);
    paint_slide_btn(s, l.next_btn, 2, 0);
    paint_slide_btn(s, l.pick_btn, 3, 0);

    if (l.label.w > 12) {
        tiku_text_elide(sf_px, slide_caption[0] ? slide_caption : "Slideshow",
                        l.label.w, elided, sizeof elided);
        tiku_text_centered(s, sf, l.label, elided, quiet);
    }
}

/** @brief Handle Slideshow body dragging, playback controls and folder pick. */
static int slide_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    slide_layout_t l = slide_layout(r);

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_ESCAPE) return 1;
        if (ev->key == TIKU_KEY_LEFT) slide_step(-1);
        else if (ev->key == TIKU_KEY_RIGHT) slide_step(1);
        else if (ev->key == ' ') {
            slide_playing = !slide_playing;
            slide_last_step = -1;
            tiku_trk_builtin_damage(w, w->frame);
        }
        return 0;
    }
    if (!widget_drag_step(&slide_drag, w, ev, slide_dirty)) return 0;
    if (pt_in(l.prev_btn, slide_drag.start_x, slide_drag.start_y) &&
        pt_in(l.prev_btn, ev->x, ev->y)) {
        slide_step(-1);
        return 0;
    }
    if (pt_in(l.next_btn, slide_drag.start_x, slide_drag.start_y) &&
        pt_in(l.next_btn, ev->x, ev->y)) {
        slide_step(1);
        return 0;
    }
    if (pt_in(l.play_btn, slide_drag.start_x, slide_drag.start_y) &&
        pt_in(l.play_btn, ev->x, ev->y)) {
        slide_playing = !slide_playing;
        slide_last_step = -1;
        tiku_trk_builtin_damage(w, w->frame);
        return 0;
    }
    if (pt_in(l.pick_btn, slide_drag.start_x, slide_drag.start_y) &&
        pt_in(l.pick_btn, ev->x, ev->y)) {
        tiku_trk_builtin_pick_file(NULL, slide_picked, NULL);
        return 0;
    }
    return 0;
}

/** @brief Release decoded slide pixels and path table when Slideshow closes. */
static void slide_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    widget_drag_cancel(&slide_drag, w);
    tiku_image_free(&slide_img);
    free(slide_paths);
    slide_paths = NULL;
    slide_count = 0;
    slide_fit_w = 0;
    slide_fit_h = 0;
    slide_fit_hit = 0;
    slide_win = NULL;
    slide_last_step = -1;
}

tiku_window_t *surface_slideshow_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path)
{
    widget_ws = workspace;
    slide_dirty = dirty;
    if (!slide_win || !slide_win->open) {
        int x = area.x + area.w - SLIDE_W - 24;
        int y = area.y + CLOCK_H + 36;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        if (y + SLIDE_H > area.y + area.h - 8) y = area.y + 20;
        frame = (tiku_rect_t){ x, y, SLIDE_W, SLIDE_H };
        slide_win = tiku_workspace_open(workspace, "Slideshow", frame,
                                        slide_paint, NULL, NULL);
        if (!slide_win) return NULL;
        tiku_window_set_opaque(slide_win, 1);
        tiku_window_set_size_controls(slide_win, 1, 0);
        tiku_window_set_tab_auto_hide(slide_win, 1);
        tiku_window_set_handlers(slide_win, slide_event, NULL, slide_destroy);
        if (path && path[0]) {
            slide_load_from_file(path);
        } else {
            slide_discover_default();
            slide_load_current();
        }
        slide_last_step = -1;
    } else if (path && path[0]) {
        slide_load_from_file(path);
    }
    tiku_workspace_activate(workspace, slide_win);
    if (dirty) *dirty = 1;
    return slide_win;
}

void surface_slideshow_widget_tick(int64_t now)
{
    if (!slide_win || !slide_win->open || slide_win->minimized ||
        slide_win->hidden) {
        return;
    }
    if (slide_count > 0 && !tiku_workspace_tracking(widget_ws)) {
        slide_layout_t l = slide_layout(tiku_window_content(slide_win));
        int avail_w = l.canvas.w > 4 ? l.canvas.w - 2 : 2;
        int avail_h = l.canvas.h > 4 ? l.canvas.h - 2 : 2;

        if (avail_w != slide_fit_w || avail_h != slide_fit_h) {
            if (slide_fit_hit || !slide_img.px ||
                slide_img.w > avail_w || slide_img.h > avail_h) {
                slide_load_current();
                tiku_trk_builtin_damage(slide_win,
                                        tiku_window_content(slide_win));
            } else {
                slide_fit_w = avail_w;
                slide_fit_h = avail_h;
            }
        }
    }
    if (!slide_playing || slide_count <= 1) return;
    if (slide_last_step < 0 || now < slide_last_step) {
        slide_last_step = now;
        return;
    }
    if (now - slide_last_step >= SLIDE_STEP_US) {
        slide_step(1);
        slide_last_step = now;
    }
}

void surface_slideshow_widget_status(int *open, int *playing, int *index,
                                     int *count, char *path, size_t cap)
{
    int is_open = (slide_win != NULL && slide_win->open);

    if (open) *open = is_open;
    if (playing) *playing = slide_playing;
    if (index) *index = is_open ? slide_index : 0;
    if (count) *count = is_open ? slide_count : 0;
    if (path && cap > 0u) {
        if (is_open && slide_paths && slide_count > 0 &&
            slide_index >= 0 && slide_index < slide_count) {
            snprintf(path, cap, "%s", slide_paths[slide_index]);
        } else {
            path[0] = '\0';
        }
    }
}

void surface_slideshow_widget_set_playing(int playing)
{
    slide_playing = playing != 0;
    slide_last_step = -1;
    if (slide_win && slide_win->open) {
        tiku_trk_builtin_damage(slide_win, slide_win->frame);
    }
}

void surface_slideshow_widget_step(int delta)
{
    if (!slide_win || !slide_win->open || slide_count <= 0) return;
    slide_step(delta);
}

void surface_slideshow_widget_goto(int index)
{
    if (!slide_win || !slide_win->open || index < 0 || index >= slide_count) {
        return;
    }
    slide_index = index;
    slide_load_current();
    slide_last_step = -1;
    tiku_trk_builtin_damage(slide_win, tiku_window_content(slide_win));
}

void surface_slideshow_widget_set_path(const char *path)
{
    struct stat st;

    if (!slide_win || !slide_win->open || !path || !path[0]) return;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        if (!slide_paths) {
            slide_paths = calloc(SLIDE_MAX, sizeof *slide_paths);
            if (!slide_paths) return;
        }
        slide_count = 0;
        slide_index = 0;
        slide_scan_dir(path);
        slide_sort_paths();
        slide_load_current();
        slide_last_step = -1;
    } else {
        slide_load_from_file(path);
    }
    tiku_trk_builtin_damage(slide_win, slide_win->frame);
}

void surface_slideshow_widget_close(void)
{
    if (slide_win && slide_win->open && widget_ws) {
        tiku_workspace_close(widget_ws, slide_win);
        if (slide_dirty) *slide_dirty = 1;
    }
}
#endif /* !SURFACE_EXTERNAL_WIDGETS */

/*---------------------------------------------------------------------------*/
/* WEATHER WIDGET                                                            */
/*---------------------------------------------------------------------------*/

typedef enum {
    WCOND_CLEAR = 0,
    WCOND_PARTLY_CLOUDY,
    WCOND_CLOUDY,
    WCOND_DRIZZLE,
    WCOND_LIGHT_RAIN,
    WCOND_MODERATE_RAIN,
    WCOND_RAIN,
    WCOND_HEAVY_RAIN,
    WCOND_STORM,
    WCOND_SNOW,
    WCOND_FOG,
    WCOND_NIGHT
} weather_cond_t;

typedef struct {
    char           day[10];
    weather_cond_t cond;
    int            high_c;
    int            low_c;
} weather_day_t;

typedef struct {
    char           label[10];
    weather_cond_t cond;
    int            temp_c;
} weather_hour_t;

static const char weather_store_path[] = "/data/ts/weather";
static tiku_window_t *weather_win;
static int *weather_dirty;
static widget_drag_t weather_drag;
static int weather_loaded;
static int weather_hourly_open = 1;
#if SURFACE_NET_PREFS
static int weather_show_radar;
static int weather_area_top;
static tiku_rect_t weather_forecast_frame;
static tiku_rect_t weather_radar_frame;
#endif
static int weather_temp_c = 30;
static int weather_feels_c = 34;
static int weather_high_c = 32;
static int weather_low_c = 26;
static int weather_humidity = 74;
static int weather_wind_kmh = 12;
static int weather_fahrenheit = 0;
static weather_cond_t weather_cond = WCOND_PARTLY_CLOUDY;
static char weather_city[32] = "Singapore";
static char weather_updated[24] = "VFS";
static char weather_forecast[96] =
    "Tue:rain:31/25 Wed:partly_cloudy:32/26 Thu:clear:33/26";
static char weather_hourly[128] =
    "12:00:partly_cloudy:30 15:00:rain:29 18:00:storm:27 21:00:night:26";
static weather_day_t weather_days[WEATHER_SLOTS];
static int weather_day_count;
static weather_hour_t weather_hours[WEATHER_HSLOTS];
static int weather_hour_count;

/** @brief Canonical VFS condition key for @p c. */
static const char *weather_cond_key(weather_cond_t c)
{
    static const char *const keys[] = {
        "clear", "partly_cloudy", "cloudy",
        "drizzle", "light_rain", "moderate_rain", "rain", "heavy_rain",
        "storm", "snow", "fog", "night"
    };
    return (c >= WCOND_CLEAR && c <= WCOND_NIGHT) ? keys[c] : "partly_cloudy";
}

/** @brief Human-readable label for weather condition @p c. */
static const char *weather_cond_label(weather_cond_t c)
{
    static const char *const labels[] = {
        "Clear", "Partly Cloudy", "Cloudy",
        "Drizzle", "Light Rain", "Moderate Rain", "Rain", "Heavy Rain",
        "Thunderstorm", "Snow", "Fog", "Clear Night"
    };
    return (c >= WCOND_CLEAR && c <= WCOND_NIGHT) ? labels[c] : "Partly Cloudy";
}

/** @brief Case-insensitive comparison of @p s (length @p n) to literal @p lit. */
static int weather_eq_ci(const char *s, size_t n, const char *lit)
{
    size_t i;

    for (i = 0u; i < n && lit[i] != '\0'; i++) {
        unsigned char a = (unsigned char)s[i];
        unsigned char b = (unsigned char)lit[i];
        if (a == '-' || a == ' ') a = '_';
        if (tolower(a) != tolower(b)) return 0;
    }
    return i == n && lit[i] == '\0';
}

/** @brief Map a condition name or alias to @p out enum. */
static int weather_parse_cond_enum(const char *s, size_t n, weather_cond_t *out)
{
    static const struct {
        const char    *name;
        weather_cond_t cond;
    } map[] = {
        { "clear",         WCOND_CLEAR },
        { "sunny",         WCOND_CLEAR },
        { "sun",           WCOND_CLEAR },
        { "partly_cloudy", WCOND_PARTLY_CLOUDY },
        { "partly",        WCOND_PARTLY_CLOUDY },
        { "scattered",     WCOND_PARTLY_CLOUDY },
        { "cloudy",        WCOND_CLOUDY },
        { "clouds",        WCOND_CLOUDY },
        { "overcast",      WCOND_CLOUDY },
        { "drizzle",           WCOND_DRIZZLE },
        { "light_drizzle",     WCOND_DRIZZLE },
        { "moderate_drizzle",  WCOND_DRIZZLE },
        { "dense_drizzle",     WCOND_DRIZZLE },
        { "freezing_drizzle",  WCOND_DRIZZLE },
        { "light_rain",        WCOND_LIGHT_RAIN },
        { "slight_rain",       WCOND_LIGHT_RAIN },
        { "light_showers",     WCOND_LIGHT_RAIN },
        { "slight_showers",    WCOND_LIGHT_RAIN },
        { "sprinkle",          WCOND_LIGHT_RAIN },
        { "light_rainfall",    WCOND_LIGHT_RAIN },
        { "moderate_rain",     WCOND_MODERATE_RAIN },
        { "medium_rain",       WCOND_MODERATE_RAIN },
        { "moderate_showers",  WCOND_MODERATE_RAIN },
        { "medium_showers",    WCOND_MODERATE_RAIN },
        { "moderate_rainfall", WCOND_MODERATE_RAIN },
        { "medium_rainfall",   WCOND_MODERATE_RAIN },
        { "rain",              WCOND_RAIN },
        { "rainy",             WCOND_RAIN },
        { "showers",           WCOND_RAIN },
        { "heavy_rain",        WCOND_HEAVY_RAIN },
        { "heavy_showers",     WCOND_HEAVY_RAIN },
        { "violent_rain",      WCOND_HEAVY_RAIN },
        { "violent_showers",   WCOND_HEAVY_RAIN },
        { "downpour",          WCOND_HEAVY_RAIN },
        { "torrential",        WCOND_HEAVY_RAIN },
        { "heavy_rainfall",    WCOND_HEAVY_RAIN },
        { "storm",         WCOND_STORM },
        { "thunderstorm",  WCOND_STORM },
        { "thunder",       WCOND_STORM },
        { "snow",          WCOND_SNOW },
        { "snowy",         WCOND_SNOW },
        { "sleet",         WCOND_SNOW },
        { "fog",           WCOND_FOG },
        { "foggy",         WCOND_FOG },
        { "mist",          WCOND_FOG },
        { "haze",          WCOND_FOG },
        { "night",         WCOND_NIGHT },
        { "clear_night",   WCOND_NIGHT },
        { "moon",          WCOND_NIGHT }
    };

    if (!s || n == 0u) return 0;
    for (size_t i = 0u; i < sizeof map / sizeof map[0]; i++) {
        if (weather_eq_ci(s, n, map[i].name)) {
            if (out) *out = map[i].cond;
            return 1;
        }
    }
    return 0;
}

int surface_weather_normalize_condition(const char *raw, size_t len,
                                        char *out, size_t cap)
{
    weather_cond_t c = WCOND_PARTLY_CLOUDY;

    if (!weather_parse_cond_enum(raw, len, &c)) return 0;
    if (out && cap > 0u) {
        snprintf(out, cap, "%s", weather_cond_key(c));
    }
    return 1;
}

/** @brief Parse unsigned integer within [0, @p hi] from [@p p, @p end). */
static int weather_parse_uint(const char *p, const char *end, int hi, int *out)
{
    int val = 0;

    if (p >= end) return 0;
    while (p < end) {
        if (*p < '0' || *p > '9') return 0;
        val = val * 10 + (*p - '0');
        if (val > hi) return 0;
        p++;
    }
    *out = val;
    return 1;
}

/** @brief Nonzero when @p s contains printable single-line text of length @p len. */
static int weather_valid_text(const char *s, size_t len)
{
    if (!s || len == 0u) return 0;
    for (size_t i = 0u; i < len; i++) {
        if ((unsigned char)s[i] < 0x20u || s[i] == 0x7f) return 0;
    }
    return 1;
}

/** @brief Parse signed integer within [-60, 60] from [@p p, @p end). */
static int weather_parse_temp(const char *p, const char *end, int *out)
{
    int neg = 0;
    int val = 0;

    if (p >= end) return 0;
    if (*p == '-') {
        neg = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }
    if (p >= end) return 0;
    while (p < end) {
        if (*p < '0' || *p > '9') return 0;
        val = val * 10 + (*p - '0');
        if (val > 60) return 0;
        p++;
    }
    *out = neg ? -val : val;
    return 1;
}

/** @brief Parse up to 3 whitespace-separated "Day:cond:hi/lo" forecast entries. */
static int weather_parse_forecast_str(const char *raw, size_t len,
                                      weather_day_t *out, int *out_count)
{
    const char *p = raw;
    const char *end = raw + len;
    int count = 0;

    if (!raw) return 0;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == ',')) p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ' && *p != '\t' && *p != ',') p++;
        if (count >= WEATHER_SLOTS) return 0;

        const char *c1 = memchr(tok, ':', (size_t)(p - tok));
        if (!c1 || c1 == tok) return 0;
        const char *c2 = memchr(c1 + 1, ':', (size_t)(p - (c1 + 1)));
        if (!c2 || c2 == c1 + 1) return 0;
        const char *sl = memchr(c2 + 1, '/', (size_t)(p - (c2 + 1)));
        if (!sl || sl == c2 + 1 || sl + 1 >= p) return 0;

        size_t dlen = (size_t)(c1 - tok);
        if (dlen >= sizeof out[0].day) dlen = sizeof out[0].day - 1u;
        weather_cond_t cond = WCOND_PARTLY_CLOUDY;
        int hi = 0, lo = 0;

        if (!weather_parse_cond_enum(c1 + 1, (size_t)(c2 - (c1 + 1)), &cond)) {
            return 0;
        }
        if (!weather_parse_temp(c2 + 1, sl, &hi) ||
            !weather_parse_temp(sl + 1, p, &lo)) {
            return 0;
        }
        if (out) {
            memcpy(out[count].day, tok, dlen);
            out[count].day[dlen] = '\0';
            out[count].cond = cond;
            out[count].high_c = hi;
            out[count].low_c = lo;
        }
        count++;
    }
    if (out_count) *out_count = count;
    return count > 0;
}

int surface_weather_validate_forecast(const char *raw, size_t len)
{
    return weather_parse_forecast_str(raw, len, NULL, NULL);
}

/** @brief Locate the last ':' inside [@p start, @p end), or NULL. */
static const char *weather_rchr_colon(const char *start, const char *end)
{
    while (end > start) {
        end--;
        if (*end == ':') return end;
    }
    return NULL;
}

/** @brief Parse up to 4 whitespace-separated "Label:cond:temp" hourly entries. */
static int weather_parse_hourly_str(const char *raw, size_t len,
                                    weather_hour_t *out, int *out_count)
{
    const char *p = raw;
    const char *end = raw + len;
    int count = 0;

    if (!raw) return 0;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == ',')) p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ' && *p != '\t' && *p != ',') p++;
        if (count >= WEATHER_HSLOTS) return 0;

        /* Split from the right so time labels like "12:00" keep their colon. */
        const char *c2 = weather_rchr_colon(tok, p);
        if (!c2 || c2 == tok || c2 + 1 >= p) return 0;
        const char *c1 = weather_rchr_colon(tok, c2);
        if (!c1 || c1 == tok || c1 + 1 >= c2) return 0;

        size_t llen = (size_t)(c1 - tok);
        if (!weather_valid_text(tok, llen)) return 0;
        if (llen >= sizeof out[0].label) llen = sizeof out[0].label - 1u;
        weather_cond_t cond = WCOND_PARTLY_CLOUDY;
        int temp = 0;

        if (!weather_parse_cond_enum(c1 + 1, (size_t)(c2 - (c1 + 1)), &cond)) {
            return 0;
        }
        if (!weather_parse_temp(c2 + 1, p, &temp)) return 0;
        if (out) {
            memcpy(out[count].label, tok, llen);
            out[count].label[llen] = '\0';
            out[count].cond = cond;
            out[count].temp_c = temp;
        }
        count++;
    }
    if (out_count) *out_count = count;
    return count > 0;
}

int surface_weather_validate_hourly(const char *raw, size_t len)
{
    return weather_parse_hourly_str(raw, len, NULL, NULL);
}

/** @brief Clamp integer @p v into [@p lo, @p hi]. */
static int weather_clamp(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/** @brief Convert Celsius @p c to display unit (C or F). */
static int weather_disp_temp(int c)
{
    if (!weather_fahrenheit) return c;
    return (c * 9 + (c >= 0 ? 2 : -2)) / 5 + 32;
}

/** @brief The Weather fields as the text of /data/ts/weather. */
static int weather_format(char *text, size_t max)
{
    return snprintf(text, max,
                    "city=%s\ntemp=%d\nfeels=%d\nhigh=%d\nlow=%d\n"
                    "condition=%s\nhumidity=%d\nwind=%d\nunit=%s\n"
                    "updated=%s\nforecast=%s\nhourly_open=%d\nhourly=%s\n",
                    weather_city, weather_temp_c, weather_feels_c,
                    weather_high_c, weather_low_c,
                    weather_cond_key(weather_cond), weather_humidity,
                    weather_wind_kmh, weather_fahrenheit ? "F" : "C",
                    weather_updated, weather_forecast,
                    weather_hourly_open ? 1 : 0, weather_hourly);
}

static record_t weather_record = {.path = weather_store_path, .format = weather_format};

/** @brief Load persisted Weather fields from /data/ts/weather once. */
static void weather_ensure_loaded(void)
{
    char buf[576];
    ssize_t got;
    int fd;

    if (weather_loaded) return;
    weather_loaded = 1;
    (void)weather_parse_forecast_str(weather_forecast, strlen(weather_forecast),
                                     weather_days, &weather_day_count);
    (void)weather_parse_hourly_str(weather_hourly, strlen(weather_hourly),
                                   weather_hours, &weather_hour_count);
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(weather_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';

    char *line = buf;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (eq && eq > line) {
            *eq = '\0';
            const char *val = eq + 1;
            size_t vlen = strlen(val);
            if (vlen > 0u && val[vlen - 1u] == '\r') vlen--;

            if (strcmp(line, "city") == 0 && weather_valid_text(val, vlen)) {
                snprintf(weather_city, sizeof weather_city, "%.*s",
                         (int)vlen, val);
            } else if (strcmp(line, "temp") == 0) {
                int v = 0;
                if (weather_parse_temp(val, val + vlen, &v)) weather_temp_c = v;
            } else if (strcmp(line, "feels") == 0) {
                int v = 0;
                if (weather_parse_temp(val, val + vlen, &v)) weather_feels_c = v;
            } else if (strcmp(line, "high") == 0) {
                int v = 0;
                if (weather_parse_temp(val, val + vlen, &v)) weather_high_c = v;
            } else if (strcmp(line, "low") == 0) {
                int v = 0;
                if (weather_parse_temp(val, val + vlen, &v)) weather_low_c = v;
            } else if (strcmp(line, "condition") == 0) {
                weather_cond_t c = weather_cond;
                if (weather_parse_cond_enum(val, vlen, &c)) weather_cond = c;
            } else if (strcmp(line, "humidity") == 0) {
                int v = 0;
                if (weather_parse_uint(val, val + vlen, 100, &v)) {
                    weather_humidity = v;
                }
            } else if (strcmp(line, "wind") == 0) {
                int v = 0;
                if (weather_parse_uint(val, val + vlen, 300, &v)) {
                    weather_wind_kmh = v;
                }
            } else if (strcmp(line, "unit") == 0 && vlen == 1u) {
                if (val[0] == 'F' || val[0] == 'f') weather_fahrenheit = 1;
                else if (val[0] == 'C' || val[0] == 'c') weather_fahrenheit = 0;
            } else if (strcmp(line, "updated") == 0 &&
                       weather_valid_text(val, vlen)) {
                snprintf(weather_updated, sizeof weather_updated, "%.*s",
                         (int)vlen, val);
            } else if (strcmp(line, "forecast") == 0 &&
                       vlen > 0u && vlen < sizeof weather_forecast) {
                weather_day_t parsed[WEATHER_SLOTS];
                int n = 0;
                if (weather_parse_forecast_str(val, vlen, parsed, &n)) {
                    snprintf(weather_forecast, sizeof weather_forecast, "%.*s",
                             (int)vlen, val);
                    memcpy(weather_days, parsed, sizeof parsed);
                    weather_day_count = n;
                }
            } else if (strcmp(line, "hourly_open") == 0 && vlen == 1u) {
                if (val[0] == '0') weather_hourly_open = 0;
                else if (val[0] == '1') weather_hourly_open = 1;
            } else if (strcmp(line, "hourly") == 0 &&
                       vlen > 0u && vlen < sizeof weather_hourly) {
                weather_hour_t parsed[WEATHER_HSLOTS];
                int n = 0;
                if (weather_parse_hourly_str(val, vlen, parsed, &n)) {
                    snprintf(weather_hourly, sizeof weather_hourly, "%.*s",
                             (int)vlen, val);
                    memcpy(weather_hours, parsed, sizeof parsed);
                    weather_hour_count = n;
                }
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
}

/** @brief Mark the Weather widget damaged when open. */
static void weather_redraw(void)
{
    if (weather_win && weather_win->open) {
        tiku_trk_builtin_damage(weather_win, weather_win->frame);
    }
}

/** @brief Map pictorial color @p c through greyscale when the theme is mono. */
static tiku_rgb_t w_col(tiku_rgb_t c)
{
    return tiku_theme_color(c);
}

/** @brief Blend @p fg over @p bg by alpha @p a in 0..255. */
static tiku_rgb_t w_mix(tiku_rgb_t bg, tiku_rgb_t fg, unsigned a)
{
    return tiku_rgb_mix(bg, fg, a);
}

/** @brief Draw a filled circle centered at (@p cx, @p cy) with radius @p rad. */
static void w_disc(tiku_surface_t *s, int cx, int cy, int rad, tiku_rgb_t c)
{
    tiku_fill_circle(s, cx, cy, rad, c);
}

/** @brief Draw a stylized sun centered at (@p cx, @p cy). */
static void w_draw_sun(tiku_surface_t *s, int cx, int cy, int rad, int rays)
{
    tiku_rgb_t glow = w_col(0xf8cf58);
    tiku_rgb_t core = w_col(0xf2a61c);

    if (rays) {
        int r0 = rad + 3;
        int r1 = rad + (rad >= 10 ? 7 : 4);
        for (int i = 0; i < 8; i++) {
            float a = ((float)i / 8.0f) * 2.0f * WIDGET_PI;
            int x0 = cx + (int)(cosf(a) * (float)r0);
            int y0 = cy + (int)(sinf(a) * (float)r0);
            int x1 = cx + (int)(cosf(a) * (float)r1);
            int y1 = cy + (int)(sinf(a) * (float)r1);
            draw_line_seg(s, x0, y0, x1, y1, rad >= 10 ? 2 : 1, core);
        }
    }
    w_disc(s, cx, cy, rad + 1, glow);
    w_disc(s, cx, cy, rad - 1, core);
}

/** @brief Draw a layered cloud anchored around (@p cx, @p cy) at @p scale (1=mini, 2=hero). */
static void w_draw_cloud(tiku_surface_t *s, int cx, int cy, int scale,
                         tiku_rgb_t body, tiku_rgb_t shade)
{
    int u = scale;
    tiku_rect_t base = { cx - 10 * u, cy, 20 * u, 7 * u };
    tiku_rect_t bottom = { cx - 9 * u, cy + 4 * u, 18 * u, 3 * u };

    w_disc(s, cx - 5 * u, cy, 5 * u, body);
    w_disc(s, cx + 1 * u, cy - 3 * u, 6 * u, body);
    w_disc(s, cx + 6 * u, cy + 1 * u, 4 * u, body);
    tiku_fill_round(s, base, 3 * u, TIKU_CORNER_ALL, body);
    tiku_fill_round(s, bottom, 2 * u, TIKU_CORNER_ALL, shade);
}

/** @brief Paint condition icon @p c inside @p box (hero when @p mini is 0). */
static void w_draw_icon(tiku_surface_t *s, tiku_rect_t box,
                        weather_cond_t c, int mini, tiku_rgb_t bg)
{
    int cx = box.x + box.w / 2;
    int cy = box.y + box.h / 2;
    int sc = mini ? 1 : 2;
    int light_bg = (((bg >> 16) & 0xffu) + ((bg >> 8) & 0xffu) + (bg & 0xffu)) > 480u;
    tiku_rgb_t light_cloud = w_col(light_bg ? 0xdbe3ee : 0xf1f5f9);
    tiku_rgb_t cloud_shade = w_col(light_bg ? 0x94a3b8 : 0xcbd5e1);
    tiku_rgb_t mid_cloud = w_col(light_bg ? 0xc0ccd9 : 0xd8e0ea);
    tiku_rgb_t dark_cloud = w_col(0x64748b);
    tiku_rgb_t dark_shade = w_col(0x475569);
    tiku_rgb_t rain_c = w_col(0x3b82f6);
    tiku_rgb_t bolt_c = w_col(0xfacc15);
    tiku_rgb_t snow_c = w_col(light_bg ? 0x3b82f6 : 0x93c5fd);

    switch (c) {
    case WCOND_CLEAR:
        w_draw_sun(s, cx, cy, mini ? 5 : 12, 1);
        break;
    case WCOND_PARTLY_CLOUDY:
        w_draw_sun(s, cx + 5 * sc, cy - 4 * sc, mini ? 4 : 9, 1);
        w_draw_cloud(s, cx - 2 * sc, cy + 2 * sc, sc, light_cloud, cloud_shade);
        break;
    case WCOND_CLOUDY:
        w_draw_cloud(s, cx + 3 * sc, cy - 2 * sc, sc, mid_cloud, cloud_shade);
        w_draw_cloud(s, cx - 2 * sc, cy + 2 * sc, sc, light_cloud, cloud_shade);
        break;
    case WCOND_DRIZZLE: {
        tiku_rgb_t driz_c = w_col(light_bg ? 0x0ea5e9 : 0x7dd3fc);
        w_draw_cloud(s, cx, cy - 3 * sc, sc, light_cloud, cloud_shade);
        for (int i = -1; i <= 1; i++) {
            int rx = cx + i * 5 * sc;
            int ry = cy + 6 * sc + (i == 0 ? 2 * sc : 0);
            if (mini) {
                w_disc(s, rx, ry + 1, 1, driz_c);
            } else {
                draw_line_seg(s, rx + 1, ry, rx, ry + 4, 1, driz_c);
                w_disc(s, rx - 1, ry + 8, 1, driz_c);
            }
        }
        break;
    }
    case WCOND_LIGHT_RAIN: {
        tiku_rgb_t light_rain_c = w_col(light_bg ? 0x0284c7 : 0x60a5fa);
        w_draw_cloud(s, cx, cy - 3 * sc, sc, light_cloud, mid_cloud);
        for (int i = -1; i <= 1; i += 2) {
            int rx = cx + i * 4 * sc;
            int ry = cy + 6 * sc;
            draw_line_seg(s, rx + sc, ry, rx - sc, ry + 3 * sc,
                          mini ? 1 : 2, light_rain_c);
        }
        break;
    }
    case WCOND_MODERATE_RAIN:
    case WCOND_RAIN:
        w_draw_cloud(s, cx, cy - 3 * sc, sc, mid_cloud, dark_cloud);
        for (int i = -1; i <= 1; i++) {
            int rx = cx + i * 5 * sc;
            int ry = cy + 6 * sc;
            draw_line_seg(s, rx + sc, ry, rx - sc, ry + 4 * sc,
                          mini ? 1 : 2, rain_c);
        }
        break;
    case WCOND_HEAVY_RAIN: {
        tiku_rgb_t heavy_c = w_col(light_bg ? 0x1d4ed8 : 0x60a5fa);
        w_draw_cloud(s, cx, cy - 3 * sc, sc, dark_cloud, dark_shade);
        if (mini) {
            for (int i = 0; i < 4; i++) {
                int rx = cx - 7 + i * 5;
                draw_line_seg(s, rx + 1, cy + 5, rx - 1, cy + 11, 1, heavy_c);
            }
        } else {
            for (int i = 0; i < 4; i++) {
                int rx = cx - 15 + i * 10;
                draw_line_seg(s, rx + 2, cy + 11, rx - 3, cy + 21, 2, heavy_c);
            }
            for (int i = 0; i < 3; i++) {
                int rx = cx - 10 + i * 10;
                draw_line_seg(s, rx + 1, cy + 16, rx - 3, cy + 25, 2, heavy_c);
            }
        }
        break;
    }
    case WCOND_STORM:
        w_draw_cloud(s, cx, cy - 3 * sc, sc, dark_cloud, dark_shade);
        draw_line_seg(s, cx + sc, cy + 4 * sc, cx - 2 * sc, cy + 8 * sc,
                      mini ? 1 : 2, bolt_c);
        draw_line_seg(s, cx - 2 * sc, cy + 8 * sc, cx + 2 * sc, cy + 8 * sc,
                      mini ? 1 : 2, bolt_c);
        draw_line_seg(s, cx + 2 * sc, cy + 8 * sc, cx - sc, cy + 12 * sc,
                      mini ? 1 : 2, bolt_c);
        if (!mini) {
            draw_line_seg(s, cx - 10, cy + 12, cx - 13, cy + 20, 2, rain_c);
            draw_line_seg(s, cx + 12, cy + 12, cx + 9, cy + 20, 2, rain_c);
        }
        break;
    case WCOND_SNOW:
        w_draw_cloud(s, cx, cy - 3 * sc, sc, light_cloud, cloud_shade);
        for (int i = -1; i <= 1; i++) {
            int sx = cx + i * 6 * sc;
            int sy = cy + 8 * sc + (i == 0 ? sc : 0);
            w_disc(s, sx, sy, mini ? 1 : 2, snow_c);
        }
        break;
    case WCOND_FOG:
        w_draw_cloud(s, cx, cy - 4 * sc, sc, mid_cloud, cloud_shade);
        for (int i = 0; i < 3; i++) {
            int fy = cy + 5 * sc + i * (mini ? 3 : 5);
            int fw = (mini ? 16 : 34) - (i == 1 ? (mini ? 4 : 8) : 0);
            tiku_fill_round(s, (tiku_rect_t){ cx - fw / 2, fy, fw, mini ? 2 : 3 },
                            1, TIKU_CORNER_ALL, cloud_shade);
        }
        break;
    case WCOND_NIGHT:
        w_disc(s, cx - sc, cy, mini ? 6 : 13, w_col(0xfde047));
        w_disc(s, cx + 2 * sc, cy - 2 * sc, mini ? 5 : 11, bg);
        tiku_pixel(s, cx + 6 * sc, cy - 5 * sc, w_col(0xfef08a));
        tiku_pixel(s, cx + 8 * sc, cy + 2 * sc, w_col(0xfef08a));
        tiku_pixel(s, cx - 8 * sc, cy - 6 * sc, w_col(0xfef08a));
        if (!mini) {
            w_disc(s, cx + 13, cy - 11, 1, w_col(0xfef08a));
            w_disc(s, cx + 16, cy + 5, 1, w_col(0xfef08a));
        }
        break;
    }
}

/** @brief Sky accent hue for condition @p c. */
static tiku_rgb_t weather_accent(weather_cond_t c)
{
    switch (c) {
    case WCOND_CLEAR:         return w_col(0xd97706);
    case WCOND_PARTLY_CLOUDY: return w_col(0x2563eb);
    case WCOND_CLOUDY:        return w_col(0x64748b);
    case WCOND_DRIZZLE:       return w_col(0x0e7490);
    case WCOND_LIGHT_RAIN:    return w_col(0x0369a1);
    case WCOND_MODERATE_RAIN: return w_col(0x1d4ed8);
    case WCOND_RAIN:          return w_col(0x1d4ed8);
    case WCOND_HEAVY_RAIN:    return w_col(0x1e40af);
    case WCOND_STORM:         return w_col(0x4338ca);
    case WCOND_SNOW:          return w_col(0x0284c7);
    case WCOND_FOG:           return w_col(0x64748b);
    case WCOND_NIGHT:         return w_col(0x312e81);
    }
    return w_col(0x2563eb);
}

#if SURFACE_NET_PREFS
tiku_rect_t surface_weather_widget_layout_frame(uint32_t id, tiku_rect_t frame)
{
    if (!weather_show_radar || !weather_win || id != (uint32_t)weather_win->generation)
        return frame;

    /* Undo edge adjustments on axes where the user left Radar in place. */
    if (frame.x == weather_radar_frame.x) frame.x = weather_forecast_frame.x;
    if (frame.y == weather_radar_frame.y) frame.y = weather_forecast_frame.y;
    frame.w = weather_forecast_frame.w;
    frame.h = weather_forecast_frame.h;
    return frame;
}
#endif

/** @brief Fit the selected view on screen and invalidate both rectangles. */
static void weather_apply_size(int radar)
{
    if (!weather_win || !weather_win->open) return;
    tiku_rect_t frame = weather_win->frame;
    tiku_surface_t *s = tiku_workspace_surface(widget_ws);
    uint32_t id = (uint32_t)weather_win->generation;

#if SURFACE_NET_PREFS
    frame = surface_weather_widget_layout_frame(id, frame);
#else
    (void)radar;
#endif
    frame.w = WEATHER_W;
    frame.h = weather_hourly_open ? WEATHER_H_HOURLY : WEATHER_H;
    if (s && frame.y + frame.h > s->h) {
        frame.y = s->h > frame.h + 8 ? s->h - frame.h - 8 : 0;
    }
#if SURFACE_NET_PREFS
    weather_show_radar = radar;
    if (radar) {
        weather_forecast_frame = frame;
        frame.w += frame.w / 2;
        frame.h += frame.h / 2;
        if (s) {
            int top = weather_area_top < s->h ? weather_area_top : 0;
            if (frame.w > s->w) frame.w = s->w;
            if (frame.h > s->h - top) frame.h = s->h - top;
            if (frame.x + frame.w > s->w) frame.x = s->w - frame.w;
            if (frame.y + frame.h > s->h) frame.y = s->h - frame.h;
            if (frame.x < 0) frame.x = 0;
            if (frame.y < top) frame.y = top;
        }
        weather_radar_frame = frame;
    }
#endif
    if (frame.w == weather_win->frame.w && frame.h == weather_win->frame.h) {
        weather_redraw();
        return;
    }
    tiku_trk_builtin_damage(weather_win, weather_win->frame);
    weather_win->frame = frame;
    tiku_workspace_cache_forget(widget_ws, weather_win);
    (void)tiku_trk_builtin_shell_window_frame(id, frame);
    if (weather_dirty) *weather_dirty = 1;
    weather_redraw();
}

/** @brief Paint the floating Weather widget card, optional hourly strip, and 3-day row. */
static void weather_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                          void *ctx)
{
    const tiku_font_t *sf = small_font();
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *big = clock_big_font();
    const tiku_font_t *unit_f = tiku_font_styled(tiku_font_at(16), TIKU_FONT_BOLD);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t accent = weather_accent(weather_cond);
    tiku_rgb_t card_bg = TIKU_C_DOC;
    int dark_card = ((((card_bg >> 16) & 0xffu) + ((card_bg >> 8) & 0xffu) +
                      (card_bg & 0xffu)) < 384u);
    tiku_rgb_t accent_text = dark_card ? w_mix(accent, 0xffffff, 110u) : accent;
    tiku_rgb_t hero_bg = w_mix(card_bg, accent, 30u);
    tiku_rgb_t banner_bg = w_mix(card_bg, accent, 52u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, card_bg);
    tiku_rect_t hero = { r.x + 8, r.y + 7, r.w - 16, 136 };
    tiku_rect_t banner = { hero.x, hero.y, hero.w, 38 };
    int city_right = banner.x + banner.w;
#if SURFACE_NET_PREFS
    tiku_rect_t radar_btn = weather_radar_button(r);
    city_right = radar_btn.x;
#endif
    tiku_rect_t icon_box = { hero.x + 10, hero.y + 44, 64, 58 };
    char num_s[12], unit_s[8], hl_s[40], hum_s[24], wind_s[24], upd_badge[32];
    int wind_val = weather_fahrenheit
                       ? (weather_wind_kmh * 62 + 50) / 100
                       : weather_wind_kmh;
    int rx = icon_box.x + icon_box.w + 10;
    tiku_rect_t saved = s->clip;
    uint32_t w_epoch = 0u;
    int num_w, unit_w, temp_end, upd_right, upd_avail;

    (void)w;
    (void)ctx;
    if (!unit_f) unit_f = bold;
    weather_ensure_loaded();

#if SURFACE_NET_PREFS
    if (weather_show_radar) {
        weather_radar_paint(s, r, widget_btn_pressed(&weather_drag, radar_btn));
        return;
    }
#endif

    /* Main weather card with condition-tinted sky banner. */
    tiku_ui_panel(s, r);
    tiku_fill_round(s, hero, 6, TIKU_CORNER_ALL, hero_bg);
    tiku_fill_round(s, banner, 6, TIKU_CORNER_TOP, banner_bg);
    tiku_hline(s, hero.x + 1, banner.y + banner.h, hero.w - 2,
               w_mix(border, accent, 60u));
    tiku_frame_round(s, hero, 6, TIKU_CORNER_ALL, border);

    tiku_clip_set(s, clip_intersect(saved,
        (tiku_rect_t){ hero.x + 8, banner.y,
                       city_right - hero.x - 16, banner.h }));
    tiku_text(s, bold, hero.x + 10,
              banner.y + (banner.h - bold->height) / 2 + bold->ascent,
              weather_city, TIKU_C_TEXT);
    tiku_clip_set(s, saved);
#if SURFACE_NET_PREFS
    tiku_ui_button(s, radar_btn, "Radar", widget_btn_pressed(&weather_drag, radar_btn));
#endif

    if (saved.y + saved.h <= banner.y + banner.h) return;
    w_draw_icon(s, icon_box, weather_cond, 0, hero_bg);
    snprintf(num_s, sizeof num_s, "%d", weather_disp_temp(weather_temp_c));
    snprintf(unit_s, sizeof unit_s, "\xC2\xB0%s",
             weather_fahrenheit ? "F" : "C");
    num_w = tiku_text_width(big, num_s);
    tiku_text(s, big, rx, hero.y + 43 + big->ascent, num_s, TIKU_C_TEXT);
    tiku_text(s, unit_f, rx + num_w + 2, hero.y + 45 + unit_f->ascent,
              unit_s, quiet);

#if SURFACE_NET_PREFS
    surface_sync_feed_status_t fst;
    surface_sync_get_feed_status(SURFACE_SYNC_FEED_WEATHER, &fst);
    w_epoch = fst.last_success_epoch;
#endif
    unit_w = tiku_text_width(unit_f, unit_s);
    temp_end = rx + num_w + 2 + unit_w;
    upd_right = hero.x + hero.w - 10;
    upd_avail = upd_right - (temp_end + 8);
    if (w_epoch != 0u) {
        time_t t = (time_t)w_epoch;
        struct tm tmv;
        if (!localtime_r(&t, &tmv) ||
            !strftime(upd_badge, sizeof upd_badge, "%H:%M", &tmv))
            upd_badge[0] = '\0';
    } else {
        snprintf(upd_badge, sizeof upd_badge, "%s", weather_updated);
    }
    if (upd_avail >= 16) {
        char text[44];
        snprintf(text, sizeof text, "Updated %s", upd_badge);
        const char *label = strlen(upd_badge) == 5 && upd_badge[2] == ':' &&
            tiku_text_width(sf, text) <= upd_avail ? text : upd_badge;
        int ux = upd_right - tiku_text_width(sf, label);
        if (ux < temp_end + 6) ux = temp_end + 6;
        tiku_clip_set(s, clip_intersect(saved,
            (tiku_rect_t){ temp_end + 6, hero.y + 40,
                           upd_right - (temp_end + 6), 24 }));
        tiku_text(s, sf, ux, hero.y + 46 + sf->ascent, label, quiet);
    }
    tiku_clip_set(s, saved);

    tiku_text(s, bold, rx, hero.y + 75 + bold->ascent,
              weather_cond_label(weather_cond), accent_text);
    snprintf(hl_s, sizeof hl_s, "H:%d\xC2\xB0 L:%d\xC2\xB0  Feels %d\xC2\xB0",
             weather_disp_temp(weather_high_c),
             weather_disp_temp(weather_low_c),
             weather_disp_temp(weather_feels_c));
    if (tiku_text_width(sf, hl_s) > hero.x + hero.w - 8 - rx) {
        snprintf(hl_s, sizeof hl_s, "H:%d\xC2\xB0 L:%d\xC2\xB0",
                 weather_disp_temp(weather_high_c),
                 weather_disp_temp(weather_low_c));
    }
    tiku_text(s, sf, rx, hero.y + 93 + sf->ascent, hl_s, quiet);

    /* Metrics footer strip inside the hero card. */
    tiku_hline(s, hero.x + 10, hero.y + 111, hero.w - 20, border);
    snprintf(hum_s, sizeof hum_s, "Humidity %d%%", weather_humidity);
    snprintf(wind_s, sizeof wind_s, "Wind %d %s",
             wind_val, weather_fahrenheit ? "mph" : "km/h");
    tiku_text(s, sf, hero.x + 10, hero.y + 117 + sf->ascent, hum_s, TIKU_C_TEXT);
    int ww = tiku_text_width(sf, wind_s);
    tiku_text(s, sf, hero.x + hero.w - 10 - ww, hero.y + 117 + sf->ascent,
              wind_s, TIKU_C_TEXT);

    /* Optional hour-by-hour forecast card when expanded. */
    int gap = 6;
    int fy = hero.y + hero.h + 7;
    if (weather_hourly_open && r.h >= 280) {
        tiku_rect_t hcard = { hero.x, fy, hero.w, 86 };
        tiku_rgb_t sep = w_mix(card_bg, border, 130u);
        int slots = weather_hour_count > 0 ? weather_hour_count : WEATHER_HSLOTS;
        int col_w = hcard.w / slots;
        int col_top = hcard.y + 17;
        int col_h = hcard.h - 17;

        tiku_fill_round(s, hcard, 5, TIKU_CORNER_ALL, card_bg);
        tiku_frame_round(s, hcard, 5, TIKU_CORNER_ALL, border);
        tiku_text(s, sf, hcard.x + 8, hcard.y + 2 + sf->ascent,
                  "Hourly Forecast", quiet);
        tiku_hline(s, hcard.x + 1, hcard.y + 16, hcard.w - 2, sep);

        for (int i = 0; i < slots; i++) {
            int cx0 = hcard.x + i * col_w;
            int cw_i = (i == slots - 1) ? (hcard.x + hcard.w - cx0) : col_w;

            if (i > 0) {
                tiku_vline(s, cx0, col_top + 4, col_h - 8, sep);
            }
            if (i < weather_hour_count) {
                char ht_s[12];
                int icon_y = col_top + sf->height + 4;
                int icon_b = hcard.y + hcard.h - bold->height - 4;
                tiku_rect_t mb = { cx0 + (cw_i - 28) / 2, icon_y,
                                   28, icon_b - icon_y };

                tiku_text_centered(s, sf,
                                   (tiku_rect_t){ cx0, col_top + 3, cw_i, sf->height },
                                   weather_hours[i].label, quiet);
                if (mb.h >= 16) {
                    w_draw_icon(s, mb, weather_hours[i].cond, 1, card_bg);
                }
                snprintf(ht_s, sizeof ht_s, "%d\xC2\xB0",
                         weather_disp_temp(weather_hours[i].temp_c));
                tiku_text_centered(s, bold,
                                   (tiku_rect_t){ cx0, hcard.y + hcard.h - bold->height - 3,
                                                  cw_i, bold->height },
                                   ht_s, TIKU_C_TEXT);
            }
        }
        fy = hcard.y + hcard.h + 7;
    }

    /* Bottom 3-day forecast cards. */
    int fh = r.y + r.h - 7 - fy;
    int fw = (hero.w - (WEATHER_SLOTS - 1) * gap) / WEATHER_SLOTS;

    for (int i = 0; i < WEATHER_SLOTS; i++) {
        tiku_rect_t fc = { hero.x + i * (fw + gap), fy, fw, fh };
        int row_h = fc.h - sf->height - 5;
        int label_w = fc.w - 36;
        tiku_rect_t label = { fc.x + 3, fc.y + 2, label_w, row_h };
        tiku_rect_t icon = { fc.x + fc.w - 33, label.y, 28, row_h };
        char range_s[20];

        tiku_fill_round(s, fc, 5, TIKU_CORNER_ALL, card_bg);
        tiku_frame_round(s, fc, 5, TIKU_CORNER_ALL, border);
        if (i < weather_day_count) {
            const char *day = weather_days[i].day;
            const tiku_font_t *face = tiku_text_width(bold, day) <= label_w ? bold : sf;

            tiku_clip_set(s, clip_intersect(saved, label));
            tiku_text_centered(s, face, label, day, TIKU_C_TEXT);
            tiku_clip_set(s, saved);
            w_draw_icon(s, icon, weather_days[i].cond, 1, card_bg);
            snprintf(range_s, sizeof range_s, "%d\xC2\xB0/%d\xC2\xB0",
                     weather_disp_temp(weather_days[i].high_c),
                     weather_disp_temp(weather_days[i].low_c));
            tiku_text_centered(s, sf,
                               (tiku_rect_t){ fc.x, fc.y + fc.h - sf->height - 5,
                                              fc.w, sf->height },
                               range_s, quiet);
        }
    }
}

/** @brief Toggle views on a tap and let a drag move the widget. */
static int weather_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
#if SURFACE_NET_PREFS
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t button = weather_radar_button(r);
    unsigned pressed = widget_btn_pressed(&weather_drag, button);
#endif
    int tapped = widget_drag_step(&weather_drag, w, ev, weather_dirty);
#if SURFACE_NET_PREFS
    if (tapped && pressed && pt_in(button, ev->x, ev->y)) {
        if (weather_show_radar) weather_radar_stop();
        weather_apply_size(!weather_show_radar);
        return 0;
    } else if (tapped && weather_show_radar) {
        tiku_rect_t link = weather_radar_credit(r);
        if (pt_in(link, weather_drag.start_x, weather_drag.start_y) &&
            pt_in(link, ev->x, ev->y)) surface_browser_open_url("https://www.rainviewer.com/");
    }
    if (pressed != widget_btn_pressed(&weather_drag, button))
        tiku_trk_builtin_damage(w, button);
#else
    (void)tapped;
#endif
    return 0;
}

/** @brief Clear the cached Weather widget handle on destroy. */
static void weather_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    widget_drag_cancel(&weather_drag, w);
#if SURFACE_NET_PREFS
    weather_radar_stop();
    weather_show_radar = 0;
#endif
    weather_win = NULL;
}

tiku_window_t *surface_weather_widget_open(tiku_workspace_t *workspace,
                                           tiku_rect_t area, int *dirty,
                                           const char *path)
{
    (void)path;
    widget_ws = workspace;
    weather_dirty = dirty;
#if SURFACE_NET_PREFS
    weather_area_top = area.y;
#endif
    weather_ensure_loaded();
    if (!weather_win || !weather_win->open) {
        int wh = weather_hourly_open ? WEATHER_H_HOURLY : WEATHER_H;
        int x = area.x + area.w - WEATHER_W - 24;
        int y = area.y + CLOCK_H + 34;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        if (y + wh > area.y + area.h - 8) y = area.y + 20;
        frame = (tiku_rect_t){ x, y, WEATHER_W, wh };
        weather_win = tiku_workspace_open(workspace, "Weather", frame,
                                          weather_paint, NULL, NULL);
        if (!weather_win) return NULL;
        tiku_window_set_opaque(weather_win, 1);
        tiku_window_set_size_controls(weather_win, 0, 0);
        tiku_window_set_tab_auto_hide(weather_win, 1);
        tiku_window_set_handlers(weather_win, weather_event, NULL,
                                 weather_destroy);
    }
    tiku_workspace_activate(workspace, weather_win);
    if (dirty) *dirty = 1;
    return weather_win;
}

void surface_weather_widget_tick(int64_t now)
{
    record_tick(&weather_record, now);
#if SURFACE_NET_PREFS
    if (weather_show_radar && weather_win && weather_win->open) {
        if (weather_win->hidden || weather_win->minimized) {
            weather_radar_stop();
        } else {
            weather_radar_tick(weather_win, now);
        }
    }
#endif
}

void surface_weather_widget_status(surface_weather_status_t *out)
{
    if (!out) return;
    weather_ensure_loaded();
    memset(out, 0, sizeof *out);
    out->open = (weather_win != NULL && weather_win->open);
    out->hourly_open = weather_hourly_open;
    out->temp_c = weather_temp_c;
    out->feels_c = weather_feels_c;
    out->high_c = weather_high_c;
    out->low_c = weather_low_c;
    out->humidity = weather_humidity;
    out->wind_kmh = weather_wind_kmh;
    out->fahrenheit = weather_fahrenheit;
    snprintf(out->city, sizeof out->city, "%s", weather_city);
    snprintf(out->condition, sizeof out->condition, "%s",
             weather_cond_key(weather_cond));
    snprintf(out->updated, sizeof out->updated, "%s", weather_updated);
    snprintf(out->forecast, sizeof out->forecast, "%s", weather_forecast);
    snprintf(out->hourly, sizeof out->hourly, "%s", weather_hourly);
#if SURFACE_NET_PREFS
    out->radar_view = (uint8_t)(weather_show_radar && out->open);
    weather_radar_status(&out->radar);
#endif
}

/** @brief Keep forecast updates off the screen while Radar is visible. */
static void weather_forecast_redraw(void)
{
#if SURFACE_NET_PREFS
    if (weather_show_radar) return;
#endif
    weather_redraw();
}

void surface_weather_widget_set_city(const char *city)
{
    if (!city || !weather_valid_text(city, strlen(city))) return;
    weather_ensure_loaded();
    snprintf(weather_city, sizeof weather_city, "%s", city);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

void surface_weather_widget_set_temp(int temp_c)
{
    weather_ensure_loaded();
    weather_temp_c = weather_clamp(temp_c, -60, 60);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

void surface_weather_widget_set_feels(int feels_c)
{
    weather_ensure_loaded();
    weather_feels_c = weather_clamp(feels_c, -60, 60);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

void surface_weather_widget_set_high(int high_c)
{
    weather_ensure_loaded();
    weather_high_c = weather_clamp(high_c, -60, 60);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

void surface_weather_widget_set_low(int low_c)
{
    weather_ensure_loaded();
    weather_low_c = weather_clamp(low_c, -60, 60);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

int surface_weather_widget_set_condition(const char *cond)
{
    weather_cond_t c = WCOND_PARTLY_CLOUDY;

    if (!cond || !weather_parse_cond_enum(cond, strlen(cond), &c)) return 0;
    weather_ensure_loaded();
    weather_cond = c;
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
    return 1;
}

void surface_weather_widget_set_humidity(int humidity)
{
    weather_ensure_loaded();
    weather_humidity = weather_clamp(humidity, 0, 100);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

void surface_weather_widget_set_wind(int wind_kmh)
{
    weather_ensure_loaded();
    weather_wind_kmh = weather_clamp(wind_kmh, 0, 300);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

void surface_weather_widget_set_fahrenheit(int fahrenheit)
{
    weather_ensure_loaded();
    weather_fahrenheit = fahrenheit != 0;
    weather_record.changed |= RECORD_CHOICE;
    weather_forecast_redraw();
}

void surface_weather_widget_set_updated(const char *updated)
{
    if (!updated || !weather_valid_text(updated, strlen(updated))) return;
    weather_ensure_loaded();
    snprintf(weather_updated, sizeof weather_updated, "%s", updated);
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
}

int surface_weather_widget_set_forecast(const char *forecast)
{
    weather_day_t parsed[WEATHER_SLOTS];
    size_t len;
    int n = 0;

    if (!forecast) return 0;
    len = strlen(forecast);
    if (len == 0u || len >= sizeof weather_forecast ||
        !weather_parse_forecast_str(forecast, len, parsed, &n)) {
        return 0;
    }
    weather_ensure_loaded();
    snprintf(weather_forecast, sizeof weather_forecast, "%s", forecast);
    memcpy(weather_days, parsed, sizeof parsed);
    weather_day_count = n;
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
    return 1;
}

void surface_weather_widget_set_hourly_open(int open)
{
    weather_ensure_loaded();
    weather_hourly_open = open != 0;
    weather_record.changed |= RECORD_CHOICE;
#if SURFACE_NET_PREFS
    weather_apply_size(weather_show_radar);
#else
    weather_apply_size(0);
#endif
}

int surface_weather_widget_set_hourly(const char *hourly)
{
    weather_hour_t parsed[WEATHER_HSLOTS];
    size_t len;
    int n = 0;

    if (!hourly) return 0;
    len = strlen(hourly);
    if (len == 0u || len >= sizeof weather_hourly ||
        !weather_parse_hourly_str(hourly, len, parsed, &n)) {
        return 0;
    }
    weather_ensure_loaded();
    snprintf(weather_hourly, sizeof weather_hourly, "%s", hourly);
    memcpy(weather_hours, parsed, sizeof parsed);
    weather_hour_count = n;
    weather_record.changed |= RECORD_READING;
    weather_forecast_redraw();
    return 1;
}

void surface_weather_widget_close(void)
{
    if (weather_win && weather_win->open && widget_ws) {
        tiku_workspace_close(widget_ws, weather_win);
        if (weather_dirty) *weather_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* STOCK MARKET WIDGET                                                       */
/*---------------------------------------------------------------------------*/

typedef struct {
    char   symbol[12];
    char   price[14];
    char   chg[12];
    char   pct[12];
    int8_t dir;
    uint8_t mag;
} stock_entry_t;

static const char stocks_store_path[] = "/data/ts/stocks";
static tiku_window_t *stocks_win;
static int *stocks_dirty;
static widget_drag_t stocks_drag;
static int stocks_loaded;
static int stocks_expanded;
static int stocks_show_points;
static char stocks_title[24] = "Markets";
static char stocks_status_text[24] = "VFS";
static char stocks_indices_str[128] =
    "SPX:6052.8:+38.4:+0.64 NDX:21480:+192.5:+0.90 STI:3812.4:-11.2:-0.29";
static char stocks_watch_str[224] =
    "AAPL:246.80:+3.10:+1.27 NVDA:138.45:+4.25:+3.17 MSFT:442.10:-1.80:-0.41 "
    "GOOGL:192.30:+2.60:+1.37 AMZN:224.50:+1.95:+0.88 TSLA:389.20:-6.40:-1.62";
static stock_entry_t stocks_indices[STOCKS_INDEX_MAX];
static int stocks_index_count;
static stock_entry_t stocks_watch[STOCKS_WATCH_MAX];
static int stocks_watch_count;

/** @brief Validate a decimal number token; optional sign and trailing '%'. */
static int stocks_valid_decimal(const char *s, size_t len, int allow_sign,
                                int allow_pct)
{
    size_t i = 0u;
    int digits = 0;
    int dots = 0;

    if (!s || len == 0u) return 0;
    if (allow_pct && len > 1u && s[len - 1u] == '%') len--;
    if (allow_sign && (s[0] == '+' || s[0] == '-')) i = 1u;
    if (i >= len) return 0;
    for (; i < len; i++) {
        if (s[i] >= '0' && s[i] <= '9') {
            digits++;
        } else if (s[i] == '.') {
            if (++dots > 1) return 0;
        } else {
            return 0;
        }
    }
    return digits > 0;
}

/** @brief Derive sign (-1, 0, +1) and integer magnitude bucket (0..3) from @p s. */
static void stocks_classify_delta(const char *s, int8_t *dir, uint8_t *mag)
{
    int neg = 0;
    int nonzero = 0;
    int whole = 0;
    int seen_dot = 0;

    if (!s || !s[0]) {
        if (dir) *dir = 0;
        if (mag) *mag = 0u;
        return;
    }
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    for (; *s; s++) {
        if (*s == '.') {
            seen_dot = 1;
        } else if (*s >= '0' && *s <= '9') {
            if (*s != '0') nonzero = 1;
            if (!seen_dot && whole < 10) whole = whole * 10 + (*s - '0');
        }
    }
    if (dir) *dir = nonzero ? (neg ? -1 : 1) : 0;
    if (mag) *mag = !nonzero ? 0u : (whole >= 3 ? 3u : (whole >= 1 ? 2u : 1u));
}

/** @brief Parse one "SYM:PRICE[:CHG]:PCT" token into @p out. */
static int stocks_parse_entry(const char *tok, size_t len, stock_entry_t *out)
{
    const char *p = tok;
    const char *end = tok + len;
    const char *parts[4];
    size_t plens[4];
    int nparts = 0;
    stock_entry_t e;

    if (!tok || len == 0u) return 0;
    while (p <= end && nparts < 4) {
        const char *col = memchr(p, ':', (size_t)(end - p));
        if (!col) {
            parts[nparts] = p;
            plens[nparts] = (size_t)(end - p);
            nparts++;
            p = end + 1;
            break;
        }
        parts[nparts] = p;
        plens[nparts] = (size_t)(col - p);
        nparts++;
        p = col + 1;
    }
    if (p <= end || (nparts != 3 && nparts != 4)) return 0;
    if (plens[0] == 0u || plens[0] >= sizeof e.symbol ||
        !weather_valid_text(parts[0], plens[0])) {
        return 0;
    }
    if (plens[1] == 0u || plens[1] >= sizeof e.price ||
        !stocks_valid_decimal(parts[1], plens[1], 0, 0)) {
        return 0;
    }
    memset(&e, 0, sizeof e);
    memcpy(e.symbol, parts[0], plens[0]);
    memcpy(e.price, parts[1], plens[1]);
    if (nparts == 4) {
        size_t plen = plens[3];
        if (plens[2] == 0u || plens[2] >= sizeof e.chg ||
            !stocks_valid_decimal(parts[2], plens[2], 1, 0)) {
            return 0;
        }
        if (plen > 1u && parts[3][plen - 1u] == '%') plen--;
        if (plen == 0u || plen >= sizeof e.pct ||
            !stocks_valid_decimal(parts[3], plen, 1, 0)) {
            return 0;
        }
        memcpy(e.chg, parts[2], plens[2]);
        memcpy(e.pct, parts[3], plen);
    } else {
        size_t plen = plens[2];
        if (plen > 1u && parts[2][plen - 1u] == '%') plen--;
        if (plen == 0u || plen >= sizeof e.pct ||
            !stocks_valid_decimal(parts[2], plen, 1, 0)) {
            return 0;
        }
        memcpy(e.pct, parts[2], plen);
    }
    stocks_classify_delta(e.pct, &e.dir, &e.mag);
    if (e.dir == 0 && e.chg[0]) stocks_classify_delta(e.chg, &e.dir, &e.mag);
    if (out) *out = e;
    return 1;
}

/** @brief Parse up to @p max_items space-separated stock entries. */
static int stocks_parse_list(const char *raw, size_t len,
                             stock_entry_t *out, int max_items, int *out_count)
{
    const char *p = raw;
    const char *end = raw + len;
    int count = 0;

    if (!raw || max_items <= 0) return 0;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == ',')) p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ' && *p != '\t' && *p != ',') p++;
        if (count >= max_items) return 0;
        stock_entry_t item;
        if (!stocks_parse_entry(tok, (size_t)(p - tok), &item)) return 0;
        if (out) out[count] = item;
        count++;
    }
    if (out_count) *out_count = count;
    return count > 0;
}

/** @brief Serialize @p count stock entries back into @p dst (@p cap bytes). */
static void stocks_format_list(const stock_entry_t *items, int count,
                               char *dst, size_t cap)
{
    size_t pos = 0u;

    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    for (int i = 0; i < count && pos + 1u < cap; i++) {
        int n;
        if (items[i].chg[0]) {
            n = snprintf(dst + pos, cap - pos, "%s%s:%s:%s:%s",
                         i > 0 ? " " : "", items[i].symbol, items[i].price,
                         items[i].chg, items[i].pct);
        } else {
            n = snprintf(dst + pos, cap - pos, "%s%s:%s:%s",
                         i > 0 ? " " : "", items[i].symbol, items[i].price,
                         items[i].pct);
        }
        if (n <= 0 || pos + (size_t)n >= cap) break;
        pos += (size_t)n;
    }
}

int surface_stocks_validate_list(const char *raw, size_t len, int max_items)
{
    return stocks_parse_list(raw, len, NULL, max_items, NULL);
}

int surface_stocks_validate_quote(const char *raw, size_t len)
{
    if (!raw || len == 0u) return 0;
    if (len > 5u && memcmp(raw, "drop:", 5u) == 0) {
        size_t slen = len - 5u;
        return slen > 0u && slen < sizeof stocks_watch[0].symbol &&
               memchr(raw + 5u, ' ', slen) == NULL &&
               memchr(raw + 5u, ':', slen) == NULL &&
               weather_valid_text(raw + 5u, slen);
    }
    if (len > 6u && memcmp(raw, "index:", 6u) == 0) {
        return stocks_parse_entry(raw + 6u, len - 6u, NULL);
    }
    return stocks_parse_entry(raw, len, NULL);
}

/** @brief Compute Stock Market window height for current expansion and row count. */
static int stocks_target_height(void)
{
    int vis = stocks_expanded ? (stocks_watch_count > 4 ? stocks_watch_count : 4) : 4;

    return STOCKS_H + (vis - 4) * STOCKS_ROW_H;
}

/** @brief Mark the Stock Market widget damaged when open. */
static void stocks_redraw(void)
{
    if (stocks_win && stocks_win->open) {
        tiku_trk_builtin_damage(stocks_win, stocks_win->frame);
    }
}

/** @brief Resize the open Stock Market window to match visible watchlist rows. */
static void stocks_apply_height(void)
{
    int target_h;
    tiku_surface_t *ws_s;

    if (!stocks_win || !stocks_win->open) return;
    target_h = stocks_target_height();
    if (stocks_win->frame.h != target_h) {
        tiku_trk_builtin_damage(stocks_win, stocks_win->frame);
        stocks_win->frame.h = target_h;
        ws_s = widget_ws ? tiku_workspace_surface(widget_ws) : NULL;
        if (ws_s && stocks_win->frame.y + target_h > ws_s->h - 8) {
            int ny = ws_s->h - 8 - target_h;
            stocks_win->frame.y = ny < 20 ? 20 : ny;
        }
        if (widget_ws) tiku_workspace_cache_forget(widget_ws, stocks_win);
        (void)tiku_trk_builtin_shell_window_frame(
            (uint32_t)stocks_win->generation, stocks_win->frame);
        if (stocks_dirty) *stocks_dirty = 1;
    }
    stocks_redraw();
}

/** @brief The Stock Market fields as the text of /data/ts/stocks. */
static int stocks_format(char *text, size_t max)
{
    return snprintf(text, max,
                    "title=%s\nstatus=%s\nmode=%s\nexpanded=%d\n"
                    "indices=%s\nwatchlist=%s\n",
                    stocks_title, stocks_status_text,
                    stocks_show_points ? "pts" : "pct",
                    stocks_expanded ? 1 : 0,
                    stocks_indices_str, stocks_watch_str);
}

static record_t stocks_record = {.path = stocks_store_path, .format = stocks_format};

/** @brief Load persisted Stock Market state from /data/ts/stocks once. */
static void stocks_ensure_loaded(void)
{
    char buf[512];
    ssize_t got;
    int fd;

    if (stocks_loaded) return;
    stocks_loaded = 1;
    (void)stocks_parse_list(stocks_indices_str, strlen(stocks_indices_str),
                            stocks_indices, STOCKS_INDEX_MAX, &stocks_index_count);
    (void)stocks_parse_list(stocks_watch_str, strlen(stocks_watch_str),
                            stocks_watch, STOCKS_WATCH_MAX, &stocks_watch_count);
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(stocks_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';

    char *line = buf;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (eq && eq > line) {
            *eq = '\0';
            const char *val = eq + 1;
            size_t vlen = strlen(val);
            if (vlen > 0u && val[vlen - 1u] == '\r') vlen--;

            if (strcmp(line, "title") == 0 && weather_valid_text(val, vlen)) {
                snprintf(stocks_title, sizeof stocks_title, "%.*s", (int)vlen, val);
            } else if (strcmp(line, "status") == 0 && weather_valid_text(val, vlen)) {
                snprintf(stocks_status_text, sizeof stocks_status_text, "%.*s",
                         (int)vlen, val);
            } else if (strcmp(line, "mode") == 0) {
                if (vlen == 3u && memcmp(val, "pts", 3u) == 0) stocks_show_points = 1;
                else if (vlen == 3u && memcmp(val, "pct", 3u) == 0) stocks_show_points = 0;
            } else if (strcmp(line, "expanded") == 0 && vlen == 1u) {
                if (val[0] == '1') stocks_expanded = 1;
                else if (val[0] == '0') stocks_expanded = 0;
            } else if (strcmp(line, "indices") == 0 &&
                       vlen > 0u && vlen < sizeof stocks_indices_str) {
                stock_entry_t tmp[STOCKS_INDEX_MAX];
                int n = 0;
                if (stocks_parse_list(val, vlen, tmp, STOCKS_INDEX_MAX, &n)) {
                    memcpy(stocks_indices, tmp, sizeof tmp);
                    stocks_index_count = n;
                    stocks_format_list(stocks_indices, stocks_index_count,
                                       stocks_indices_str, sizeof stocks_indices_str);
                }
            } else if (strcmp(line, "watchlist") == 0 &&
                       vlen > 0u && vlen < sizeof stocks_watch_str) {
                stock_entry_t tmp[STOCKS_WATCH_MAX];
                int n = 0;
                if (stocks_parse_list(val, vlen, tmp, STOCKS_WATCH_MAX, &n)) {
                    memcpy(stocks_watch, tmp, sizeof tmp);
                    stocks_watch_count = n;
                    stocks_format_list(stocks_watch, stocks_watch_count,
                                       stocks_watch_str, sizeof stocks_watch_str);
                }
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
}

/** @brief Draw a compact up/down/flat trend triangle centered at (@p cx, @p cy). */
static void stocks_draw_arrow(tiku_surface_t *s, int cx, int cy, int8_t dir,
                              tiku_rgb_t col)
{
    if (dir > 0) {
        tiku_hline(s, cx,     cy - 2, 1, col);
        tiku_hline(s, cx - 1, cy - 1, 3, col);
        tiku_hline(s, cx - 2, cy,     5, col);
        tiku_hline(s, cx - 3, cy + 1, 7, col);
    } else if (dir < 0) {
        tiku_hline(s, cx - 3, cy - 1, 7, col);
        tiku_hline(s, cx - 2, cy,     5, col);
        tiku_hline(s, cx - 1, cy + 1, 3, col);
        tiku_hline(s, cx,     cy + 2, 1, col);
    } else {
        tiku_hline(s, cx - 3, cy, 7, col);
    }
}

/** @brief Draw a stylized 4-segment micro-sparkline inside @p box. */
static void stocks_draw_spark(tiku_surface_t *s, tiku_rect_t box,
                              int8_t dir, uint8_t mag, tiku_rgb_t col,
                              tiku_rgb_t base)
{
    static const int8_t up_pts[4][5] = {
        { 0,  0,  0,  0,  0 },
        { 3,  1,  2,  0, -2 },
        { 4,  2,  3, -1, -4 },
        { 5,  3,  1, -2, -5 }
    };
    int my = box.y + box.h / 2;
    int m = mag > 3u ? 3 : (int)mag;

    tiku_hline(s, box.x, my, box.w, base);
    for (int i = 0; i < 4; i++) {
        int x0 = box.x + (i * (box.w - 1)) / 4;
        int x1 = box.x + ((i + 1) * (box.w - 1)) / 4;
        int o0 = dir > 0 ? up_pts[m][i] : (dir < 0 ? -up_pts[m][i] : 0);
        int o1 = dir > 0 ? up_pts[m][i + 1] : (dir < 0 ? -up_pts[m][i + 1] : 0);
        draw_line_seg(s, x0, my + o0, x1, my + o1, 1, col);
    }
}

/** @brief Format displayed change badge text for @p e into @p out. */
static void stocks_delta_text(const stock_entry_t *e, char *out, size_t cap)
{
    if (stocks_show_points && e->chg[0]) {
        snprintf(out, cap, "%s", e->chg);
    } else {
        snprintf(out, cap, "%s%%", e->pct);
    }
}

/** @brief Return the clickable More toggle button rectangle inside @p r. */
static tiku_rect_t stocks_more_btn(tiku_rect_t r)
{
    return (tiku_rect_t){ r.x + r.w - 134, r.y + 13, 68, 26 };
}

/** @brief Return the clickable %/Pts mode button rectangle inside @p r. */
static tiku_rect_t stocks_mode_btn(tiku_rect_t r)
{
    return (tiku_rect_t){ r.x + r.w - 60, r.y + 13, 46, 26 };
}

/** @brief Paint the floating Stock Market widget: banner, 3 index cards, watchlist. */
static void stocks_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                         void *ctx)
{
    const tiku_font_t *sf = small_font();
    const tiku_font_t *bold = tiku_font_bold();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t card_bg = TIKU_C_DOC;
    int dark_card = ((((card_bg >> 16) & 0xffu) + ((card_bg >> 8) & 0xffu) +
                      (card_bg & 0xffu)) < 384u);
    tiku_rgb_t accent = w_col(0x1d4ed8);
    tiku_rgb_t banner_bg = w_mix(card_bg, accent, 44u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, card_bg);
    tiku_rgb_t sep = w_mix(card_bg, border, 120u);
    tiku_rgb_t up_ink = w_col(dark_card ? 0x4ade80 : 0x15803d);
    tiku_rgb_t dn_ink = w_col(dark_card ? 0xf87171 : 0xb91c1c);
    tiku_rgb_t up_bar = w_col(dark_card ? 0x22c55e : 0x16a34a);
    tiku_rgb_t dn_bar = w_col(dark_card ? 0xef4444 : 0xdc2626);
    tiku_rgb_t up_bg = dark_card ? w_mix(card_bg, up_bar, 58u) : w_col(0xdcfce7);
    tiku_rgb_t dn_bg = dark_card ? w_mix(card_bg, dn_bar, 58u) : w_col(0xfee2e2);
    tiku_rgb_t flat_bg = w_mix(card_bg, border, 55u);
    tiku_rect_t banner = { r.x + 8, r.y + 7, r.w - 16, 38 };
    tiku_rect_t more_btn = stocks_more_btn(r);
    tiku_rect_t mode_btn = stocks_mode_btn(r);

    (void)w;
    (void)ctx;
    stocks_ensure_loaded();
    tiku_ui_panel(s, r);

    /* Top header banner with Markets title, updated timestamp, and BeOS buttons. */
    tiku_fill_round(s, banner, 5, TIKU_CORNER_ALL, banner_bg);
    tiku_frame_round(s, banner, 5, TIKU_CORNER_ALL, border);
    tiku_rect_t saved = s->clip;
    int tw = tiku_text_width(bold, stocks_title);
    int st_x = banner.x + 16 + tw;
    int st_avail = more_btn.x - st_x - 8;
    char st_badge[32];
    uint32_t s_epoch = 0u;
#if SURFACE_NET_PREFS
    {
        surface_sync_feed_status_t fst;
        surface_sync_get_feed_status(SURFACE_SYNC_FEED_STOCKS, &fst);
        if (fst.last_success_epoch != 0u) s_epoch = fst.last_success_epoch;
    }
#endif
    if (s_epoch != 0u) {
        time_t t = (time_t)s_epoch;
        struct tm tmv;
        char hm[8];
        (void)localtime_r(&t, &tmv);
        snprintf(hm, sizeof hm, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
        snprintf(st_badge, sizeof st_badge, "Updated %s", hm);
        if (tiku_text_width(sf, st_badge) > st_avail) {
            snprintf(st_badge, sizeof st_badge, "Upd %s", hm);
        }
        if (tiku_text_width(sf, st_badge) > st_avail) {
            snprintf(st_badge, sizeof st_badge, "%s", hm);
        }
    } else if (strlen(stocks_status_text) == 5u && stocks_status_text[2] == ':') {
        snprintf(st_badge, sizeof st_badge, "Updated %s", stocks_status_text);
        if (tiku_text_width(sf, st_badge) > st_avail) {
            snprintf(st_badge, sizeof st_badge, "Upd %s", stocks_status_text);
        }
        if (tiku_text_width(sf, st_badge) > st_avail) {
            snprintf(st_badge, sizeof st_badge, "%s", stocks_status_text);
        }
    } else {
        snprintf(st_badge, sizeof st_badge, "%s", stocks_status_text);
    }
    tiku_clip_set(s, clip_intersect(saved,
        (tiku_rect_t){ banner.x + 8, banner.y,
                       more_btn.x - banner.x - 14, banner.h }));
    tiku_text(s, bold, banner.x + 10,
              banner.y + (banner.h - bold->height) / 2 + bold->ascent,
              stocks_title, TIKU_C_TEXT);
    if (st_avail >= 16) {
        tiku_text(s, sf, st_x,
                  banner.y + (banner.h - sf->height) / 2 + sf->ascent,
                  st_badge, quiet);
    }
    tiku_clip_set(s, saved);
    tiku_ui_button(s, more_btn, "More",
                   (stocks_expanded ? TIKU_S_ON : 0u) |
                   widget_btn_pressed(&stocks_drag, more_btn));
    tiku_ui_button(s, mode_btn, stocks_show_points ? "Pts" : "%",
                   widget_btn_pressed(&stocks_drag, mode_btn));

    /* 3 market index summary cards. */
    int iy = banner.y + banner.h + 6;
    int ih = 62;
    int gap = 7;
    int iw = (banner.w - (STOCKS_INDEX_MAX - 1) * gap) / STOCKS_INDEX_MAX;

    for (int i = 0; i < STOCKS_INDEX_MAX; i++) {
        tiku_rect_t ic = { banner.x + i * (iw + gap), iy, iw, ih };
        tiku_fill_round(s, ic, 5, TIKU_CORNER_ALL, card_bg);
        if (i < stocks_index_count) {
            const stock_entry_t *e = &stocks_indices[i];
            tiku_rgb_t ink = e->dir > 0 ? up_ink : (e->dir < 0 ? dn_ink : quiet);
            tiku_rgb_t bar = e->dir > 0 ? up_bar : (e->dir < 0 ? dn_bar : quiet);
            tiku_rgb_t pbg = e->dir > 0 ? up_bg : (e->dir < 0 ? dn_bg : flat_bg);
            char d_s[16];

            tiku_fill_round(s, (tiku_rect_t){ ic.x + 1, ic.y + 1, ic.w - 2, 3 },
                            2, TIKU_CORNER_TOP, bar);
            tiku_text(s, bold, ic.x + 7, ic.y + 7 + bold->ascent,
                      e->symbol, TIKU_C_TEXT);
            stocks_draw_arrow(s, ic.x + ic.w - 11, ic.y + 13, e->dir, ink);
            tiku_text(s, sf, ic.x + 7, ic.y + 24 + sf->ascent, e->price, quiet);
            stocks_delta_text(e, d_s, sizeof d_s);
            tiku_rect_t badge = { ic.x + 5, ic.y + ic.h - 20, ic.w - 10, 15 };
            tiku_fill_round(s, badge, 3, TIKU_CORNER_ALL, pbg);
            tiku_text_centered(s, sf, badge, d_s, ink);
        }
        tiku_frame_round(s, ic, 5, TIKU_CORNER_ALL, border);
    }

    /* Watchlist card with individual stocks. */
    int wy = iy + ih + 7;
    int wh = r.y + r.h - 7 - wy;
    tiku_rect_t wcard = { banner.x, wy, banner.w, wh };
    int max_vis = stocks_expanded ? stocks_watch_count : 4;
    if (max_vis > stocks_watch_count) max_vis = stocks_watch_count;

    tiku_fill_round(s, wcard, 5, TIKU_CORNER_ALL, card_bg);
    tiku_frame_round(s, wcard, 5, TIKU_CORNER_ALL, border);
    tiku_text(s, sf, wcard.x + 8, wcard.y + 2 + sf->ascent, "Watchlist", quiet);
    const char *hdr_r = stocks_show_points ? "Price / Pts" : "Price / Chg";
    tiku_text(s, sf, wcard.x + wcard.w - 8 - tiku_text_width(sf, hdr_r),
              wcard.y + 2 + sf->ascent, hdr_r, quiet);
    tiku_hline(s, wcard.x + 1, wcard.y + 16, wcard.w - 2, sep);

    for (int i = 0; i < max_vis; i++) {
        int ry = wcard.y + 17 + i * STOCKS_ROW_H;
        if (ry + STOCKS_ROW_H > wcard.y + wcard.h + 1) break;
        const stock_entry_t *e = &stocks_watch[i];
        tiku_rgb_t ink = e->dir > 0 ? up_ink : (e->dir < 0 ? dn_ink : quiet);
        tiku_rgb_t bar = e->dir > 0 ? up_bar : (e->dir < 0 ? dn_bar : quiet);
        tiku_rgb_t pbg = e->dir > 0 ? up_bg : (e->dir < 0 ? dn_bg : flat_bg);
        tiku_rect_t spark = { wcard.x + 82, ry + 7, 36, 14 };
        tiku_rect_t pill = { wcard.x + wcard.w - 62, ry + 5, 56, 18 };
        char d_s[16];

        if (i > 0) {
            tiku_hline(s, wcard.x + 6, ry, wcard.w - 12, sep);
        }
        tiku_fill_round(s, (tiku_rect_t){ wcard.x + 6, ry + 6, 3, 16 },
                        1, TIKU_CORNER_ALL, bar);
        tiku_text(s, bold, wcard.x + 14,
                  ry + (STOCKS_ROW_H - bold->height) / 2 + bold->ascent,
                  e->symbol, TIKU_C_TEXT);
        stocks_draw_spark(s, spark, e->dir, e->mag, ink, sep);
        int pw = tiku_text_width(bold, e->price);
        tiku_text(s, bold, pill.x - 8 - pw,
                  ry + (STOCKS_ROW_H - bold->height) / 2 + bold->ascent,
                  e->price, TIKU_C_TEXT);
        stocks_delta_text(e, d_s, sizeof d_s);
        tiku_fill_round(s, pill, 4, TIKU_CORNER_ALL, pbg);
        tiku_text_centered(s, sf, pill, d_s, ink);
    }
}

/** @brief Handle Stock Market body dragging, More expand, and %/Pts mode tap. */
static int stocks_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t mp = stocks_more_btn(r);
    tiku_rect_t mode = stocks_mode_btn(r);
    int had_press;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    had_press = widget_btn_pressed(&stocks_drag, mp) ||
                widget_btn_pressed(&stocks_drag, mode);
    if (!widget_drag_step(&stocks_drag, w, ev, stocks_dirty)) {
        int now_press = widget_btn_pressed(&stocks_drag, mp) ||
                        widget_btn_pressed(&stocks_drag, mode);
        if (had_press != now_press) stocks_redraw();
        return 0;
    }
    if (pt_in(mp, stocks_drag.start_x, stocks_drag.start_y) &&
        pt_in(mp, ev->x, ev->y)) {
        stocks_expanded = !stocks_expanded;
        stocks_record.changed |= RECORD_CHOICE;
        stocks_apply_height();
        return 0;
    }
    if (pt_in(mode, stocks_drag.start_x, stocks_drag.start_y) &&
        pt_in(mode, ev->x, ev->y)) {
        stocks_show_points = !stocks_show_points;
        stocks_record.changed |= RECORD_CHOICE;
        stocks_redraw();
        return 0;
    }
    if (had_press) stocks_redraw();
    return 0;
}

/** @brief Clear the cached Stock Market widget handle on destroy. */
static void stocks_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    widget_drag_cancel(&stocks_drag, w);
    stocks_win = NULL;
}

tiku_window_t *surface_stocks_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path)
{
    (void)path;
    widget_ws = workspace;
    stocks_dirty = dirty;
    stocks_ensure_loaded();
    if (!stocks_win || !stocks_win->open) {
        int sh = stocks_target_height();
        int x = area.x + area.w - STOCKS_W - 24;
        int y = area.y + CLOCK_H + 34;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        if (y + sh > area.y + area.h - 8) y = area.y + 20;
        frame = (tiku_rect_t){ x, y, STOCKS_W, sh };
        stocks_win = tiku_workspace_open(workspace, "Stocks", frame,
                                         stocks_paint, NULL, NULL);
        if (!stocks_win) return NULL;
        tiku_window_set_opaque(stocks_win, 1);
        tiku_window_set_size_controls(stocks_win, 0, 0);
        tiku_window_set_tab_auto_hide(stocks_win, 1);
        tiku_window_set_handlers(stocks_win, stocks_event, NULL, stocks_destroy);
    }
    tiku_workspace_activate(workspace, stocks_win);
    if (dirty) *dirty = 1;
    return stocks_win;
}

void surface_stocks_widget_tick(int64_t now)
{
    record_tick(&stocks_record, now);
}

void surface_stocks_widget_status(surface_stocks_status_t *out)
{
    size_t pos = 0u;

    if (!out) return;
    stocks_ensure_loaded();
    memset(out, 0, sizeof *out);
    out->open = (stocks_win != NULL && stocks_win->open);
    out->expanded = stocks_expanded;
    out->show_points = stocks_show_points;
    out->index_count = stocks_index_count;
    out->watch_count = stocks_watch_count;
    snprintf(out->title, sizeof out->title, "%s", stocks_title);
    snprintf(out->status, sizeof out->status, "%s", stocks_status_text);
    snprintf(out->indices, sizeof out->indices, "%s", stocks_indices_str);
    snprintf(out->watchlist, sizeof out->watchlist, "%s", stocks_watch_str);
    for (int i = 0; i < stocks_index_count && pos + 1u < sizeof out->summary_indices; i++) {
        int n = snprintf(out->summary_indices + pos, sizeof out->summary_indices - pos,
                         "%s%s=%s(%s%%)", i > 0 ? " " : "",
                         stocks_indices[i].symbol, stocks_indices[i].price,
                         stocks_indices[i].pct);
        if (n <= 0 || pos + (size_t)n >= sizeof out->summary_indices) break;
        pos += (size_t)n;
    }
}

void surface_stocks_widget_set_title(const char *title)
{
    if (!title || !weather_valid_text(title, strlen(title))) return;
    stocks_ensure_loaded();
    snprintf(stocks_title, sizeof stocks_title, "%s", title);
    stocks_record.changed |= RECORD_READING;
    stocks_redraw();
}

void surface_stocks_widget_set_status(const char *status)
{
    if (!status || !weather_valid_text(status, strlen(status))) return;
    stocks_ensure_loaded();
    snprintf(stocks_status_text, sizeof stocks_status_text, "%s", status);
    stocks_record.changed |= RECORD_READING;
    stocks_redraw();
}

void surface_stocks_widget_set_points(int show_points)
{
    stocks_ensure_loaded();
    stocks_show_points = show_points != 0;
    stocks_record.changed |= RECORD_CHOICE;
    stocks_redraw();
}

void surface_stocks_widget_set_expanded(int expanded)
{
    stocks_ensure_loaded();
    stocks_expanded = expanded != 0;
    stocks_record.changed |= RECORD_CHOICE;
    stocks_apply_height();
}

int surface_stocks_widget_set_indices(const char *indices)
{
    stock_entry_t tmp[STOCKS_INDEX_MAX];
    size_t len;
    int n = 0;

    if (!indices) return 0;
    len = strlen(indices);
    if (len == 0u || len >= sizeof stocks_indices_str ||
        !stocks_parse_list(indices, len, tmp, STOCKS_INDEX_MAX, &n)) {
        return 0;
    }
    stocks_ensure_loaded();
    memcpy(stocks_indices, tmp, sizeof tmp);
    stocks_index_count = n;
    stocks_format_list(stocks_indices, stocks_index_count,
                       stocks_indices_str, sizeof stocks_indices_str);
    stocks_record.changed |= RECORD_READING;
    stocks_redraw();
    return 1;
}

int surface_stocks_widget_set_watchlist(const char *watchlist)
{
    stock_entry_t tmp[STOCKS_WATCH_MAX];
    size_t len;
    int n = 0;

    if (!watchlist) return 0;
    len = strlen(watchlist);
    if (len == 0u || len >= sizeof stocks_watch_str ||
        !stocks_parse_list(watchlist, len, tmp, STOCKS_WATCH_MAX, &n)) {
        return 0;
    }
    stocks_ensure_loaded();
    memcpy(stocks_watch, tmp, sizeof tmp);
    stocks_watch_count = n;
    stocks_format_list(stocks_watch, stocks_watch_count,
                       stocks_watch_str, sizeof stocks_watch_str);
    stocks_record.changed |= RECORD_READING;
    stocks_apply_height();
    return 1;
}

/** @brief Upsert @p e into @p list (length *@p count, cap @p max_items). */
static int stocks_upsert(stock_entry_t *list, int *count, int max_items,
                         const stock_entry_t *e)
{
    for (int i = 0; i < *count; i++) {
        if (strcmp(list[i].symbol, e->symbol) == 0) {
            list[i] = *e;
            return 1;
        }
    }
    if (*count >= max_items) return 0;
    list[(*count)++] = *e;
    return 1;
}

int surface_stocks_widget_apply_quote(const char *cmd)
{
    size_t len;

    if (!cmd) return 0;
    len = strlen(cmd);
    if (len == 0u) return 0;
    stocks_ensure_loaded();
    if (len > 5u && memcmp(cmd, "drop:", 5u) == 0) {
        const char *sym = cmd + 5u;
        for (int i = 0; i < stocks_watch_count; i++) {
            if (strcmp(stocks_watch[i].symbol, sym) == 0) {
                for (int j = i + 1; j < stocks_watch_count; j++) {
                    stocks_watch[j - 1] = stocks_watch[j];
                }
                stocks_watch_count--;
                stocks_format_list(stocks_watch, stocks_watch_count,
                                   stocks_watch_str, sizeof stocks_watch_str);
                stocks_record.changed |= RECORD_CHOICE;
                stocks_apply_height();
                return 1;
            }
        }
        return 0;
    }
    if (len > 6u && memcmp(cmd, "index:", 6u) == 0) {
        stock_entry_t e;
        if (!stocks_parse_entry(cmd + 6u, len - 6u, &e)) return 0;
        if (!stocks_upsert(stocks_indices, &stocks_index_count,
                           STOCKS_INDEX_MAX, &e)) {
            return 0;
        }
        stocks_format_list(stocks_indices, stocks_index_count,
                           stocks_indices_str, sizeof stocks_indices_str);
        stocks_record.changed |= RECORD_CHOICE;
        stocks_redraw();
        return 1;
    }
    {
        stock_entry_t e;
        if (!stocks_parse_entry(cmd, len, &e)) return 0;
        if (!stocks_upsert(stocks_watch, &stocks_watch_count,
                           STOCKS_WATCH_MAX, &e)) {
            return 0;
        }
        stocks_format_list(stocks_watch, stocks_watch_count,
                           stocks_watch_str, sizeof stocks_watch_str);
        stocks_record.changed |= RECORD_CHOICE;
        stocks_apply_height();
        return 1;
    }
}

void surface_stocks_widget_close(void)
{
    if (stocks_win && stocks_win->open && widget_ws) {
        tiku_workspace_close(widget_ws, stocks_win);
        if (stocks_dirty) *stocks_dirty = 1;
    }
}

void surface_widgets_on_timezone_changed(void)
{
    if (clock_win && clock_win->open) {
        tiku_trk_builtin_damage(clock_win, tiku_window_content(clock_win));
    }
    if (cal_win && cal_win->open) {
        (void)cal_sync_today(1);
        tiku_trk_builtin_damage(cal_win, tiku_window_content(cal_win));
    }
    weather_redraw();
    stocks_redraw();
}
