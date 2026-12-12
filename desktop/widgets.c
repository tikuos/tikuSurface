/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets.c - floating Clock, Calendar and System Monitor desktop widgets.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widgets.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_posix.h"
#include "tiku_sys.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CLOCK_W          212
#define CLOCK_H          136
#define CAL_W            228
#define CAL_H            228
#define SYSMON_W         240
#define SYSMON_H         172
#define WIDGET_PI        3.14159265f
#define LED_MAX          3
#define SYSMON_POLL_US   1000000
#define DRAG_SLOP        5

typedef struct {
    int down;
    int dragging;
    int start_x;
    int start_y;
} widget_drag_t;

static tiku_workspace_t *widget_ws;

static tiku_window_t *clock_win;
static int *clock_dirty;
static widget_drag_t clock_drag;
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

static tiku_window_t *sysmon_win;
static int *sysmon_dirty;
static widget_drag_t sysmon_drag;
static int64_t sysmon_last_poll = -1;
static char sysmon_mcu[32];
static unsigned long sysmon_hz;
static long sysmon_total_kb;
static long sysmon_used_kb;
static unsigned long sysmon_uptime;
static unsigned long sysmon_boots;
static char sysmon_version[40];
static int sysmon_led_count;
static int sysmon_led_state[LED_MAX];

/** @brief Smaller plain face one rung below the current UI size. */
static const tiku_font_t *small_font(void)
{
    int px = tiku_font_size() - 2;
    const tiku_font_t *f = tiku_font_at(px < 10 ? 10 : px);

    return f ? f : tiku_font_plain();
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
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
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
        if (d->dragging && widget_ws &&
            tiku_workspace_track(widget_ws, ev->x, ev->y)) {
            if (dirty) *dirty = 1;
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && d->down) {
        int was_drag = d->dragging;

        widget_drag_cancel(d, w);
        if (was_drag) {
            if (dirty) *dirty = 1;
            return 0;
        }
        return 1;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        widget_drag_cancel(d, w);
    }
    return 0;
}

/** @brief Paint a compact clickable pill button inside a widget. */
static void paint_pill(tiku_surface_t *s, tiku_rect_t r, const char *label,
                       int active, tiku_rgb_t accent)
{
    const tiku_font_t *sf = small_font();
    tiku_rgb_t bg = active ? accent : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1);
    tiku_rgb_t border = active ? accent : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t ink = active ? TIKU_C_SELTEXT : TIKU_C_TEXT;

    tiku_fill_round(s, r, 4, TIKU_CORNER_ALL, bg);
    tiku_frame_round(s, r, 4, TIKU_CORNER_ALL, border);
    tiku_text_centered(s, sf, r, label, ink);
}

/** @brief Draw a line segment from (@p x0,@p y0) to (@p x1,@p y1). */
static void draw_line_seg(tiku_surface_t *s, int x0, int y0, int x1, int y1,
                          int thick, tiku_rgb_t color)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        tiku_pixel(s, x0, y0, color);
        if (thick > 1) {
            tiku_pixel(s, x0 + 1, y0, color);
            tiku_pixel(s, x0, y0 + 1, color);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/** @brief Clock widget toggle pill rectangles inside content rect @p r. */
static void clock_pills(tiku_rect_t r, tiku_rect_t *mode_pill,
                        tiku_rect_t *sec_pill)
{
    int ph = 18;
    int py = r.y + r.h - 8 - ph;

    if (clock_analog) {
        *mode_pill = (tiku_rect_t){ r.x + r.w - 64, py, 54, ph };
        *sec_pill = (tiku_rect_t){ 0, 0, 0, 0 };
    } else {
        *mode_pill = (tiku_rect_t){ r.x + 10, py, 56, ph };
        *sec_pill = (tiku_rect_t){ r.x + r.w - 62, py, 52, ph };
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
        paint_pill(s, mode_pill, "Digital", 0, TIKU_C_SELECT);
    } else {
        const tiku_font_t *big = clock_big_font();
        int card_h = r.h - 38;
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
        paint_pill(s, mode_pill, "Analog", 0, TIKU_C_SELECT);
        paint_pill(s, sec_pill, "Sec", clock_seconds, TIKU_C_SELECT);
    }
}

/** @brief Handle Clock widget body dragging and mode/seconds pill taps. */
static int clock_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t mode_pill, sec_pill;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!widget_drag_step(&clock_drag, w, ev, clock_dirty)) return 0;
    clock_pills(r, &mode_pill, &sec_pill);
    if (pt_in(mode_pill, clock_drag.start_x, clock_drag.start_y) &&
        pt_in(mode_pill, ev->x, ev->y)) {
        clock_analog = !clock_analog;
        clock_shown = (time_t)-1;
        tiku_trk_builtin_damage(w, w->frame);
        if (clock_dirty) *clock_dirty = 1;
        return 0;
    }
    if (!clock_analog &&
        pt_in(sec_pill, clock_drag.start_x, clock_drag.start_y) &&
        pt_in(sec_pill, ev->x, ev->y)) {
        clock_seconds = !clock_seconds;
        clock_shown = (time_t)-1;
        tiku_trk_builtin_damage(w, w->frame);
        if (clock_dirty) *clock_dirty = 1;
        return 0;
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

    l.prev_btn = (tiku_rect_t){ r.x + pad, r.y + pad, 22, 20 };
    l.next_btn = (tiku_rect_t){ r.x + r.w - pad - 22, r.y + pad, 22, 20 };
    l.title = (tiku_rect_t){ l.prev_btn.x + l.prev_btn.w + 4, r.y + pad,
                             l.next_btn.x - (l.prev_btn.x + l.prev_btn.w + 8), 20 };
    l.card = (tiku_rect_t){ r.x + pad, r.y + 34, card_w, 136 };
    l.cell_w = card_w / 7;
    l.cell_h = 18;
    l.grid_x = l.card.x + (card_w - l.cell_w * 7) / 2;
    l.grid_y = l.card.y + 22;
    l.today_btn = (tiku_rect_t){ r.x + r.w - pad - 48, r.y + r.h - pad - 18,
                                 48, 18 };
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

    paint_pill(s, l.prev_btn, "<", 0, TIKU_C_SELECT);
    paint_pill(s, l.next_btn, ">", 0, TIKU_C_SELECT);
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
    paint_pill(s, l.today_btn, "Today", !on_today, TIKU_C_SELECT);
}

/** @brief Handle Calendar body dragging, month navigation and day selection. */
static int cal_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    cal_layout_t l = cal_layout(r);

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_ESCAPE) return 1;
        if (ev->key == TIKU_KEY_LEFT) {
            cal_shift_month(-1);
            tiku_trk_builtin_damage(w, w->frame);
            if (cal_dirty) *cal_dirty = 1;
        } else if (ev->key == TIKU_KEY_RIGHT) {
            cal_shift_month(1);
            tiku_trk_builtin_damage(w, w->frame);
            if (cal_dirty) *cal_dirty = 1;
        }
        return 0;
    }
    if (!widget_drag_step(&cal_drag, w, ev, cal_dirty)) return 0;
    if (pt_in(l.prev_btn, cal_drag.start_x, cal_drag.start_y) &&
        pt_in(l.prev_btn, ev->x, ev->y)) {
        cal_shift_month(-1);
        tiku_trk_builtin_damage(w, w->frame);
        if (cal_dirty) *cal_dirty = 1;
        return 0;
    }
    if (pt_in(l.next_btn, cal_drag.start_x, cal_drag.start_y) &&
        pt_in(l.next_btn, ev->x, ev->y)) {
        cal_shift_month(1);
        tiku_trk_builtin_damage(w, w->frame);
        if (cal_dirty) *cal_dirty = 1;
        return 0;
    }
    if (pt_in(l.today_btn, cal_drag.start_x, cal_drag.start_y) &&
        pt_in(l.today_btn, ev->x, ev->y)) {
        (void)cal_sync_today(1);
        tiku_trk_builtin_damage(w, w->frame);
        if (cal_dirty) *cal_dirty = 1;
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
        if (cal_dirty) *cal_dirty = 1;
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
        if (cal_dirty) *cal_dirty = 1;
    }
}

/** @brief Read the first line of kernel VFS node @p path into @p out. */
static int vfs_read_line(const char *path, char *out, size_t cap)
{
    int fd = tiku_posix_open(path, O_RDONLY);
    ssize_t n;

    if (fd < 0 || !out || cap < 2u) return -1;
    n = tiku_posix_read(fd, out, cap - 1u);
    (void)tiku_posix_close(fd);
    if (n <= 0) return -1;
    out[n] = '\0';
    out[strcspn(out, "\r\n")] = '\0';
    return (int)strlen(out);
}

/** @brief Write @p val ("0" or "1") to kernel VFS node @p path. */
static int vfs_write_str(const char *path, const char *val)
{
    int fd = tiku_posix_open(path, O_WRONLY);
    size_t len;
    ssize_t n;

    if (fd < 0 || !val) return -1;
    len = strlen(val);
    n = tiku_posix_write(fd, val, len);
    (void)tiku_posix_close(fd);
    return n == (ssize_t)len ? 0 : -1;
}

/** @brief Sample live processor, memory, uptime, boot count and LED states. */
static void sysmon_sample(void)
{
    char buf[48];
    long total_kb = 0, avail_kb = 0;

    if (tiku_sys_processor(sysmon_mcu, sizeof sysmon_mcu, &sysmon_hz) != 0 ||
        !sysmon_mcu[0]) {
        snprintf(sysmon_mcu, sizeof sysmon_mcu, "TikuOS");
    }
    tiku_sys_memory(&total_kb, &avail_kb);
    sysmon_total_kb = total_kb;
    sysmon_used_kb = total_kb > avail_kb ? total_kb - avail_kb : 0;

    if (vfs_read_line("/sys/uptime", buf, sizeof buf) > 0) {
        sysmon_uptime = strtoul(buf, NULL, 10);
    }
    if (vfs_read_line("/sys/boot/count", buf, sizeof buf) > 0 ||
        vfs_read_line("/sys/boot_count", buf, sizeof buf) > 0) {
        sysmon_boots = strtoul(buf, NULL, 10);
    }
    if (vfs_read_line("/sys/version", sysmon_version, sizeof sysmon_version) <= 0) {
        snprintf(sysmon_version, sizeof sysmon_version, "TikuOS");
    }
    sysmon_led_count = 0;
    for (int i = 0; i < LED_MAX; i++) {
        char path[24];

        snprintf(path, sizeof path, "/dev/led%d", i);
        if (vfs_read_line(path, buf, sizeof buf) >= 0) {
            sysmon_led_state[sysmon_led_count] = (buf[0] != '0' && buf[0] != '\0');
            sysmon_led_count++;
        } else {
            break;
        }
    }
}

/** @brief Format uptime @p secs into compact human text in @p out. */
static void format_uptime(unsigned long secs, char *out, size_t cap)
{
    unsigned long h = secs / 3600ul;
    unsigned long m = (secs % 3600ul) / 60ul;
    unsigned long s = secs % 60ul;

    if (h > 0ul) snprintf(out, cap, "%luh %02lum", h, m);
    else if (m > 0ul) snprintf(out, cap, "%lum %02lus", m, s);
    else snprintf(out, cap, "%lus", s);
}

/** @brief Format KiB quantity @p kb as MB or KB into @p out. */
static void format_kb(long kb, char *out, size_t cap)
{
    if (kb >= 1024l) {
        long tenths = (kb * 10l + 512l) / 1024l;

        snprintf(out, cap, "%ld.%ld MB", tenths / 10l, tenths % 10l);
    } else {
        snprintf(out, cap, "%ld KB", kb);
    }
}

/** @brief Compute interactive LED pill rectangle for LED index @p idx. */
static tiku_rect_t sysmon_led_rect(tiku_rect_t r, int idx, int count)
{
    int gap = 6;
    int inner_w = r.w - 20;
    int pw = (inner_w - (count - 1) * gap) / count;

    return (tiku_rect_t){ r.x + 10 + idx * (pw + gap), r.y + r.h - 30, pw, 22 };
}

/** @brief Paint the System Monitor desktop widget. */
static void sysmon_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                         void *ctx)
{
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *sf = small_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t track = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1);
    char freq_s[24], used_s[20], total_s[20], mem_s[44], up_s[24], boot_s[24];
    int y = r.y + 10;

    (void)w;
    (void)ctx;
    tiku_ui_panel(s, r);

    /* Header: MCU name + clock frequency. */
    tiku_text(s, bold, r.x + 10, y + bold->ascent, sysmon_mcu, TIKU_C_TEXT);
    if (sysmon_hz >= 1000000ul) {
        snprintf(freq_s, sizeof freq_s, "%lu MHz",
                 (sysmon_hz + 500000ul) / 1000000ul);
    } else if (sysmon_hz > 0ul) {
        snprintf(freq_s, sizeof freq_s, "%lu kHz", sysmon_hz / 1000ul);
    } else {
        freq_s[0] = '\0';
    }
    if (freq_s[0]) {
        tiku_text(s, sf, r.x + r.w - 10 - tiku_text_width(sf, freq_s),
                  y + bold->ascent, freq_s, quiet);
    }
    y += bold->height + 8;

    /* RAM usage card with gauge bar. */
    format_kb(sysmon_used_kb, used_s, sizeof used_s);
    format_kb(sysmon_total_kb, total_s, sizeof total_s);
    snprintf(mem_s, sizeof mem_s, "%s / %s", used_s, total_s);
    tiku_text(s, sf, r.x + 10, y + sf->ascent, "Memory", quiet);
    tiku_text(s, sf, r.x + r.w - 10 - tiku_text_width(sf, mem_s),
              y + sf->ascent, mem_s, TIKU_C_TEXT);
    y += sf->height + 4;
    {
        tiku_rect_t bar = { r.x + 10, y, r.w - 20, 10 };
        int fill_w = 0;

        tiku_fill_round(s, bar, 4, TIKU_CORNER_ALL, track);
        if (sysmon_total_kb > 0) {
            fill_w = (int)((long long)(bar.w - 2) * sysmon_used_kb / sysmon_total_kb);
            if (fill_w > bar.w - 2) fill_w = bar.w - 2;
            if (fill_w > 0 && fill_w < 6) fill_w = 6;
        }
        if (fill_w > 0) {
            tiku_fill_round(s, (tiku_rect_t){ bar.x + 1, bar.y + 1,
                                              fill_w, bar.h - 2 },
                            3, TIKU_CORNER_ALL, TIKU_C_SELECT);
        }
        tiku_frame_round(s, bar, 4, TIKU_CORNER_ALL, border);
    }
    y += 18;

    /* Uptime and Boots tiles. */
    {
        int tile_w = (r.w - 26) / 2;
        int tile_h = sf->height + bold->height + 10;
        tiku_rect_t left = { r.x + 10, y, tile_w, tile_h };
        tiku_rect_t right = { r.x + 16 + tile_w, y, tile_w, tile_h };

        format_uptime(sysmon_uptime, up_s, sizeof up_s);
        snprintf(boot_s, sizeof boot_s, "#%lu", sysmon_boots);

        tiku_fill_round(s, left, 4, TIKU_CORNER_ALL, TIKU_C_DOC);
        tiku_frame_round(s, left, 4, TIKU_CORNER_ALL, border);
        tiku_text(s, sf, left.x + 7, left.y + 4 + sf->ascent, "Uptime",
                  tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
        tiku_text(s, bold, left.x + 7, left.y + 6 + sf->height + bold->ascent,
                  up_s, TIKU_C_TEXT);

        tiku_fill_round(s, right, 4, TIKU_CORNER_ALL, TIKU_C_DOC);
        tiku_frame_round(s, right, 4, TIKU_CORNER_ALL, border);
        tiku_text(s, sf, right.x + 7, right.y + 4 + sf->ascent, "Boots",
                  tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
        tiku_text(s, bold, right.x + 7, right.y + 6 + sf->height + bold->ascent,
                  boot_s, TIKU_C_TEXT);
    }

    /* Interactive board LED strip (or kernel version when absent). */
    if (sysmon_led_count > 0) {
        static const tiku_rgb_t led_colors[LED_MAX] = {
            0x2ea043, 0x2f81f7, 0xd44638
        };
        int nleds = sysmon_led_count < LED_MAX ? sysmon_led_count : LED_MAX;

        for (int i = 0; i < nleds; i++) {
            tiku_rect_t pr = sysmon_led_rect(r, i, nleds);
            int on = sysmon_led_state[i];
            char lbl[16];
            tiku_rgb_t dot = on ? led_colors[i % LED_MAX] : border;

            tiku_fill_round(s, pr, 4, TIKU_CORNER_ALL,
                            on ? tiku_tint(TIKU_C_DOC, TIKU_DARKEN_1) : track);
            tiku_frame_round(s, pr, 4, TIKU_CORNER_ALL, on ? dot : border);
            tiku_fill_round(s, (tiku_rect_t){ pr.x + 6, pr.y + (pr.h - 8) / 2,
                                              8, 8 }, 4, TIKU_CORNER_ALL, dot);
            snprintf(lbl, sizeof lbl, "LED %d", i);
            tiku_text(s, sf, pr.x + 18, pr.y + (pr.h - sf->height) / 2 + sf->ascent,
                      lbl, TIKU_C_TEXT);
        }
    } else {
        tiku_text(s, sf, r.x + 10, r.y + r.h - 10, sysmon_version, quiet);
    }
}

/** @brief Handle System Monitor body dragging and /dev/led<N> pill taps. */
static int sysmon_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!widget_drag_step(&sysmon_drag, w, ev, sysmon_dirty)) return 0;
    for (int i = 0; i < sysmon_led_count; i++) {
        tiku_rect_t pr = sysmon_led_rect(r, i, sysmon_led_count);

        if (pt_in(pr, sysmon_drag.start_x, sysmon_drag.start_y) &&
            pt_in(pr, ev->x, ev->y)) {
            char path[24];
            int next = !sysmon_led_state[i];

            snprintf(path, sizeof path, "/dev/led%d", i);
            if (vfs_write_str(path, next ? "1" : "0") == 0) {
                sysmon_led_state[i] = next;
                tiku_trk_builtin_damage(w, tiku_window_content(w));
                if (sysmon_dirty) *sysmon_dirty = 1;
            }
            return 0;
        }
    }
    return 0;
}

/** @brief Clear the cached System Monitor handle on destroy. */
static void sysmon_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    widget_drag_cancel(&sysmon_drag, w);
    sysmon_win = NULL;
    sysmon_last_poll = -1;
}

tiku_window_t *surface_sysmon_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path)
{
    (void)path;
    widget_ws = workspace;
    sysmon_dirty = dirty;
    if (!sysmon_win || !sysmon_win->open) {
        int x = area.x + area.w - SYSMON_W - 24;
        int y = area.y + CLOCK_H + 36;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        if (y + SYSMON_H > area.y + area.h - 8) y = area.y + 20;
        frame = (tiku_rect_t){ x, y, SYSMON_W, SYSMON_H };
        sysmon_last_poll = -1;
        sysmon_sample();
        sysmon_win = tiku_workspace_open(workspace, "System Monitor", frame,
                                         sysmon_paint, NULL, NULL);
        if (!sysmon_win) return NULL;
        tiku_window_set_opaque(sysmon_win, 1);
        tiku_window_set_size_controls(sysmon_win, 0, 0);
        tiku_window_set_tab_auto_hide(sysmon_win, 1);
        tiku_window_set_handlers(sysmon_win, sysmon_event, NULL, sysmon_destroy);
    }
    tiku_workspace_activate(workspace, sysmon_win);
    if (dirty) *dirty = 1;
    return sysmon_win;
}

void surface_sysmon_widget_tick(int64_t now)
{
    if (!sysmon_win || !sysmon_win->open || sysmon_win->minimized ||
        sysmon_win->hidden) {
        return;
    }
    if (sysmon_last_poll >= 0 && now >= sysmon_last_poll &&
        now - sysmon_last_poll < SYSMON_POLL_US) {
        return;
    }
    sysmon_last_poll = now;
    sysmon_sample();
    tiku_trk_builtin_damage(sysmon_win, tiku_window_content(sysmon_win));
    if (sysmon_dirty) *sysmon_dirty = 1;
}
