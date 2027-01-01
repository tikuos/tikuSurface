/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_time.c - Clocks and timers
 *
 * Tracks elapsed time and handles input for Pomodoro, World Clock, Timers and
 * Stopwatch.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_more.h"
#include "widgets_util.h"
#include "tiku_sound.h"
#include <ctype.h>
#include <stdio.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_workspace_t *time_ws;

/*---------------------------------------------------------------------------*/
/* POMODORO / FOCUS TIMER                                                    */
/*---------------------------------------------------------------------------*/

#define POMO_W 256
#define POMO_H 240

static const int pomo_durations[3] = { 25 * 60, 5 * 60, 15 * 60 };
static const char *const pomo_names[3] = { "Focus", "Short", "Long" };

static tiku_window_t *pomo_win;
static int *pomo_dirty;
static wmore_drag_t pomo_drag;
static int pomo_mode;             /* 0=focus, 1=short, 2=long */
static int pomo_state;            /* 0=idle, 1=running, 2=paused, 3=done */
static int pomo_rem_sec = 25 * 60;
static int pomo_tot_sec = 25 * 60;
static int pomo_completed;
static int64_t pomo_last_us = -1;
static int64_t pomo_acc_us;

/** @brief Choose a colour for the current work or break interval. */
static tiku_rgb_t pomo_accent(void)
{
    if (pomo_mode == 1) return TIKU_RGB(0x2f, 0xa8, 0x6b);
    if (pomo_mode == 2) return TIKU_RGB(0x34, 0x82, 0xd8);
    return TIKU_RGB(0xd9, 0x53, 0x4f);
}

/** @brief Place the interval choices, countdown and controls. */
static void pomo_layout(tiku_rect_t r, tiku_rect_t modes[3],
                        tiku_rect_t *btn_main, tiku_rect_t *btn_rst,
                        tiku_rect_t *btn_plus)
{
    int pad = 10;
    int gap = 6;
    int mw = (r.w - 2 * pad - 2 * gap) / 3;
    int by = r.y + r.h - pad - 30;
    int bw_main = 94;
    int bw_rst = 64;
    int bw_plus = r.w - 2 * pad - bw_main - bw_rst - 2 * gap;

    for (int i = 0; i < 3; i++) {
        modes[i] = (tiku_rect_t){ r.x + pad + i * (mw + gap), r.y + pad, mw, 26 };
    }
    *btn_main = (tiku_rect_t){ r.x + pad, by, bw_main, 30 };
    *btn_rst = (tiku_rect_t){ btn_main->x + bw_main + gap, by, bw_rst, 30 };
    *btn_plus = (tiku_rect_t){ btn_rst->x + bw_rst + gap, by, bw_plus, 30 };
}

/** @brief Draw the remaining interval and number of completed sessions. */
static void pomo_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                       void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wmore_big_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t acc = pomo_accent();
    tiku_rgb_t track = wmore_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.30f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t modes[3], btn_main, btn_rst, btn_plus;
    int cx = r.x + r.w / 2;
    int cy = r.y + 100;
    float frac = pomo_tot_sec > 0
                     ? (float)pomo_rem_sec / (float)pomo_tot_sec
                     : 0.0f;
    char ts[16], sub[24], done_s[24];
    int cycle_dots;

    (void)w;
    (void)ctx;
    wmore_paint_bg(s, r);
    pomo_layout(r, modes, &btn_main, &btn_rst, &btn_plus);

    for (int i = 0; i < 3; i++) {
        wmore_pill(s, modes[i], pomo_names[i], pomo_mode == i, acc);
    }

    wmore_ring_arc(s, cx, cy, 58, 51, frac, track, acc);
    snprintf(ts, sizeof ts, "%02d:%02d", pomo_rem_sec / 60, pomo_rem_sec % 60);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ cx - 44, cy - big->height / 2 - 6,
                                      88, big->height },
                       ts, TIKU_C_TEXT);
    snprintf(sub, sizeof sub, "%s",
             pomo_state == 1 ? "Running"
           : pomo_state == 2 ? "Paused"
           : pomo_state == 3 ? "Done!"
                             : pomo_names[pomo_mode]);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ cx - 40, cy + big->height / 2 - 4,
                                      80, sf->height + 2 },
                       sub, pomo_state == 3 ? wmore_color(acc) : quiet);

    /* Session progress dots and completed count. */
    cycle_dots = pomo_completed % 4;
    if (pomo_completed > 0 && cycle_dots == 0) cycle_dots = 4;
    for (int i = 0; i < 4; i++) {
        int dx = r.x + 18 + i * 16;
        int dy = r.y + 174;
        tiku_rgb_t dc = (i < cycle_dots) ? wmore_color(acc) : track;
        wmore_fill_circle(s, dx, dy, 4, dc);
    }
    snprintf(done_s, sizeof done_s, "%d session%s",
             pomo_completed, pomo_completed == 1 ? "" : "s");
    wmore_text_right(s, sf,
                     (tiku_rect_t){ r.x + 90, r.y + 166, r.w - 102, bf->height },
                     done_s, quiet);

    wmore_button(s, btn_main,
                 pomo_state == 1 ? "Pause"
               : pomo_state == 3 ? "Again"
                                 : "Start",
                 1, acc);
    wmore_button(s, btn_rst, "Reset", 0, acc);
    wmore_button(s, btn_plus, "+1m", 0, acc);
}

/** @brief Select an interval or change the countdown state. */
static int pomo_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t modes[3], btn_main, btn_rst, btn_plus;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(time_ws, &pomo_drag, w, ev, pomo_dirty)) return 0;
    pomo_layout(r, modes, &btn_main, &btn_rst, &btn_plus);

    for (int i = 0; i < 3; i++) {
        if (wmore_pt_in(modes[i], pomo_drag.start_x, pomo_drag.start_y) &&
            wmore_pt_in(modes[i], ev->x, ev->y)) {
            surface_pomodoro_widget_set_mode(i);
            return 0;
        }
    }
    if (wmore_pt_in(btn_main, pomo_drag.start_x, pomo_drag.start_y) &&
        wmore_pt_in(btn_main, ev->x, ev->y)) {
        surface_pomodoro_widget_action(3);
        return 0;
    }
    if (wmore_pt_in(btn_rst, pomo_drag.start_x, pomo_drag.start_y) &&
        wmore_pt_in(btn_rst, ev->x, ev->y)) {
        surface_pomodoro_widget_action(2);
        return 0;
    }
    if (wmore_pt_in(btn_plus, pomo_drag.start_x, pomo_drag.start_y) &&
        wmore_pt_in(btn_plus, ev->x, ev->y)) {
        int next = pomo_rem_sec + 60;
        if (next > 7200) next = 7200;
        pomo_rem_sec = next;
        if (pomo_rem_sec > pomo_tot_sec) pomo_tot_sec = pomo_rem_sec;
        if (pomo_state == 3) pomo_state = 2;
        wmore_redraw(pomo_win, pomo_dirty);
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void pomo_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(time_ws, &pomo_drag, w);
    pomo_win = NULL;
}

tiku_window_t *surface_pomodoro_widget_open(tiku_workspace_t *workspace,
                                            tiku_rect_t area, int *dirty,
                                            const char *path)
{
    (void)path;
    time_ws = workspace;
    pomo_dirty = dirty;
    if (!pomo_win || !pomo_win->open) {
        pomo_win = wmore_open_win(workspace, "Pomodoro",
                                  wmore_place(area, POMO_W, POMO_H, 0),
                                  pomo_paint, pomo_event, pomo_destroy);
        if (!pomo_win) return NULL;
    }
    tiku_workspace_activate(workspace, pomo_win);
    if (dirty) *dirty = 1;
    return pomo_win;
}

void surface_pomodoro_widget_tick(int64_t now)
{
    if (pomo_state != 1) {
        pomo_last_us = -1;
        return;
    }
    if (pomo_last_us < 0 || now < pomo_last_us) {
        pomo_last_us = now;
        return;
    }
    pomo_acc_us += now - pomo_last_us;
    pomo_last_us = now;
    if (pomo_acc_us < 1000000) return;

    int elapsed = (int)(pomo_acc_us / 1000000);
    pomo_acc_us %= 1000000;
    if (elapsed >= pomo_rem_sec) {
        pomo_rem_sec = 0;
        pomo_state = 3;
        tiku_sound_play(TIKU_SOUND_TIMER);
        if (pomo_mode == 0 && pomo_completed < 999) {
            pomo_completed++;
        }
    } else {
        pomo_rem_sec -= elapsed;
    }
    wmore_redraw(pomo_win, pomo_dirty);
}

void surface_pomodoro_widget_status(surface_pomodoro_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = pomo_win != NULL && pomo_win->open;
    out->mode = pomo_mode;
    out->state = pomo_state;
    out->remaining_sec = pomo_rem_sec;
    out->total_sec = pomo_tot_sec;
    out->completed = pomo_completed;
}

void surface_pomodoro_widget_set_mode(int mode)
{
    if (mode < 0 || mode > 2) return;
    pomo_mode = mode;
    pomo_state = 0;
    pomo_tot_sec = pomo_durations[mode];
    pomo_rem_sec = pomo_tot_sec;
    pomo_last_us = -1;
    pomo_acc_us = 0;
    wmore_redraw(pomo_win, pomo_dirty);
}

void surface_pomodoro_widget_action(int act)
{
    if (act == 3) {
        act = (pomo_state == 1) ? 0 : 1;
    }
    if (act == 1) {
        if (pomo_rem_sec <= 0 || pomo_state == 3) {
            pomo_tot_sec = pomo_durations[pomo_mode];
            pomo_rem_sec = pomo_tot_sec;
        }
        pomo_state = 1;
        pomo_last_us = -1;
        pomo_acc_us = 0;
    } else if (act == 0) {
        if (pomo_state == 1) pomo_state = 2;
        pomo_last_us = -1;
    } else if (act == 2) {
        pomo_state = 0;
        pomo_tot_sec = pomo_durations[pomo_mode];
        pomo_rem_sec = pomo_tot_sec;
        pomo_last_us = -1;
        pomo_acc_us = 0;
    }
    wmore_redraw(pomo_win, pomo_dirty);
}

void surface_pomodoro_widget_set_remaining(int sec)
{
    if (sec < 1) sec = 1;
    if (sec > 7200) sec = 7200;
    pomo_rem_sec = sec;
    if (sec > pomo_tot_sec) pomo_tot_sec = sec;
    if (pomo_state == 3) pomo_state = 2;
    wmore_redraw(pomo_win, pomo_dirty);
}

void surface_pomodoro_widget_set_completed(int count)
{
    if (count < 0) count = 0;
    if (count > 999) count = 999;
    pomo_completed = count;
    wmore_redraw(pomo_win, pomo_dirty);
}

void surface_pomodoro_widget_close(void)
{
    if (pomo_win && pomo_win->open && time_ws) {
        tiku_workspace_close(time_ws, pomo_win);
        if (pomo_dirty) *pomo_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* WORLD CLOCK                                                               */
/*---------------------------------------------------------------------------*/

#define WCLK_W   272
#define WCLK_H   246
#define WCLK_MAX 4

typedef struct {
    char label[16];
    int  offset_min;
} wclk_city_t;

static tiku_window_t *wclk_win;
static int *wclk_dirty;
static wmore_drag_t wclk_drag;
static int wclk_24h = 1;
static int wclk_count = 4;
static time_t wclk_shown_min = (time_t)-1;
static wclk_city_t wclk_cities[WCLK_MAX] = {
    { "Singapore",  480 },
    { "London",       0 },
    { "New York",  -300 },
    { "Tokyo",      540 }
};

/** @brief Parse one "Label:+H[:MM]" city token. */
static int wclk_parse_tok(const char *s, size_t n, wclk_city_t *out)
{
    const char *colon = memchr(s, ':', n);
    size_t llen, rlen;
    int sign = 1, h = 0, m = 0;
    size_t i = 0u;

    if (!colon) return 0;
    llen = (size_t)(colon - s);
    rlen = n - llen - 1u;
    if (llen == 0u || llen >= sizeof out->label || rlen == 0u) return 0;
    for (size_t k = 0u; k < llen; k++) {
        unsigned char c = (unsigned char)s[k];
        if (c < 0x21u || c == 0x7fu || c == ':') return 0;
    }
    const char *p = colon + 1;
    if (p[0] == '+') {
        i = 1u;
    } else if (p[0] == '-') {
        sign = -1;
        i = 1u;
    }
    if (i >= rlen || !isdigit((unsigned char)p[i])) return 0;
    while (i < rlen && isdigit((unsigned char)p[i])) {
        h = h * 10 + (p[i++] - '0');
        if (h > 14) return 0;
    }
    if (i < rlen) {
        if (p[i++] != ':' || i + 2u != rlen ||
            !isdigit((unsigned char)p[i]) ||
            !isdigit((unsigned char)p[i + 1u])) {
            return 0;
        }
        m = (p[i] - '0') * 10 + (p[i + 1u] - '0');
        if (m >= 60) return 0;
    }
    int total = sign * (h * 60 + m);
    if (total < -12 * 60 || total > 14 * 60) return 0;
    if (out) {
        memcpy(out->label, s, llen);
        out->label[llen] = '\0';
        for (size_t k = 0u; k < llen; k++) {
            if (out->label[k] == '_') out->label[k] = ' ';
        }
        out->offset_min = total;
    }
    return 1;
}

int surface_worldclock_validate_cities(const char *raw, size_t len)
{
    int count = 0;
    const char *p = raw;
    const char *end = raw + len;

    if (!raw || len == 0u) return 0;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ') p++;
        if (count >= WCLK_MAX || !wclk_parse_tok(tok, (size_t)(p - tok), NULL)) {
            return 0;
        }
        count++;
    }
    return count > 0;
}

/** @brief Place the time format selector in the window. */
static tiku_rect_t wclk_fmt_pill(tiku_rect_t r)
{
    return (tiku_rect_t){ r.x + r.w - 64, r.y + 6, 54, 24 };
}

/** @brief Draw the day or night indicator for a city's local time. */
static void wclk_draw_daynight(tiku_surface_t *s, int cx, int cy, int is_day)
{
    if (is_day) {
        tiku_rgb_t sun = wmore_color(TIKU_RGB(0xf2, 0xb0, 0x2c));
        wmore_fill_circle(s, cx, cy, 6, sun);
        for (int a = 0; a < 8; a++) {
            float rad = (float)a * (WMORE_PI / 4.0f);
            int x0 = cx + (int)(cosf(rad) * 8.0f);
            int y0 = cy + (int)(sinf(rad) * 8.0f);
            int x1 = cx + (int)(cosf(rad) * 10.5f);
            int y1 = cy + (int)(sinf(rad) * 10.5f);
            wmore_line(s, x0, y0, x1, y1, 1, sun);
        }
    } else {
        tiku_rgb_t moon = wmore_color(TIKU_RGB(0x6e, 0x9b, 0xf2));
        tiku_rgb_t cut = wmore_card_bg();
        wmore_fill_circle(s, cx, cy, 8, moon);
        wmore_fill_circle(s, cx + 4, cy - 2, 7, cut);
    }
}

/** @brief Format a signed offset from UTC for the city label. */
static void wclk_format_offset(int off_min, char *buf, size_t cap)
{
    int abs_m = off_min < 0 ? -off_min : off_min;
    int h = abs_m / 60;
    int m = abs_m % 60;

    if (m != 0) {
        snprintf(buf, cap, "UTC%c%d:%02d", off_min < 0 ? '-' : '+', h, m);
    } else {
        snprintf(buf, cap, "UTC%c%d", off_min < 0 ? '-' : '+', h);
    }
}

/** @brief Display the current time at each configured offset. */
static void wclk_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                       void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *mf = wmore_med_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    time_t now = time(NULL);
    struct tm utc_tm;
    int y = r.y + 34;

    (void)w;
    (void)ctx;
    (void)gmtime_r(&now, &utc_tm);
    wmore_paint_bg(s, r);
    wmore_text(s, bf, r.x + 12, r.y + 11, "World Clock", TIKU_C_TEXT);
    wmore_pill(s, wclk_fmt_pill(r), wclk_24h ? "24h" : "12h",
               0, TIKU_C_SELECT);

    for (int i = 0; i < wclk_count && i < WCLK_MAX; i++) {
        tiku_rect_t row = { r.x + 10, y, r.w - 20, 46 };
        time_t city_t = now + (time_t)wclk_cities[i].offset_min * 60;
        struct tm ctm;
        char tbuf[16], obuf[24];
        int is_day;

        (void)gmtime_r(&city_t, &ctm);
        is_day = ctm.tm_hour >= 6 && ctm.tm_hour < 18;
        tiku_fill_round(s, row, 6, TIKU_CORNER_ALL, card);
        tiku_frame_round(s, row, 6, TIKU_CORNER_ALL, bd);
        wclk_draw_daynight(s, row.x + 20, row.y + row.h / 2, is_day);

        wmore_text(s, bf, row.x + 38, row.y + 7, wclk_cities[i].label,
                  TIKU_C_TEXT);
        wclk_format_offset(wclk_cities[i].offset_min, obuf, sizeof obuf);
        wmore_text(s, sf, row.x + 38, row.y + 25, obuf, quiet);

        if (wclk_24h) {
            snprintf(tbuf, sizeof tbuf, "%02d:%02d", ctm.tm_hour, ctm.tm_min);
        } else {
            int h12 = ctm.tm_hour % 12;
            if (h12 == 0) h12 = 12;
            snprintf(tbuf, sizeof tbuf, "%d:%02d %s", h12, ctm.tm_min,
                     ctm.tm_hour >= 12 ? "PM" : "AM");
        }
        wmore_text_right(s, mf,
                        (tiku_rect_t){ row.x + 120, row.y + (row.h - mf->height) / 2,
                                       row.w - 130, mf->height },
                        tbuf, TIKU_C_TEXT);
        y += 52;
    }
}

/** @brief Toggle the clock between 12-hour and 24-hour display. */
static int wclk_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t fp = wclk_fmt_pill(r);

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(time_ws, &wclk_drag, w, ev, wclk_dirty)) return 0;
    if (wmore_pt_in(fp, wclk_drag.start_x, wclk_drag.start_y) &&
        wmore_pt_in(fp, ev->x, ev->y)) {
        wclk_24h = !wclk_24h;
        wmore_redraw(wclk_win, wclk_dirty);
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void wclk_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(time_ws, &wclk_drag, w);
    wclk_win = NULL;
}

tiku_window_t *surface_worldclock_widget_open(tiku_workspace_t *workspace,
                                              tiku_rect_t area, int *dirty,
                                              const char *path)
{
    (void)path;
    time_ws = workspace;
    wclk_dirty = dirty;
    if (!wclk_win || !wclk_win->open) {
        wclk_win = wmore_open_win(workspace, "World Clock",
                                  wmore_place(area, WCLK_W, WCLK_H, 1),
                                  wclk_paint, wclk_event, wclk_destroy);
        if (!wclk_win) return NULL;
    }
    tiku_workspace_activate(workspace, wclk_win);
    if (dirty) *dirty = 1;
    return wclk_win;
}

void surface_worldclock_widget_tick(int64_t now)
{
    time_t cur_min = time(NULL) / 60;

    (void)now;
    if (!wclk_win || !wclk_win->open) return;
    if (cur_min != wclk_shown_min) {
        wclk_shown_min = cur_min;
        wmore_redraw(wclk_win, wclk_dirty);
    }
}

void surface_worldclock_widget_status(surface_worldclock_status_t *out)
{
    size_t pos = 0u, spos = 0u;
    time_t now = time(NULL);

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = wclk_win != NULL && wclk_win->open;
    out->use_24h = wclk_24h;
    out->count = wclk_count;
    for (int i = 0; i < wclk_count && i < WCLK_MAX; i++) {
        char lbl[16];
        int abs_m = wclk_cities[i].offset_min < 0
                        ? -wclk_cities[i].offset_min
                        : wclk_cities[i].offset_min;
        time_t ct = now + (time_t)wclk_cities[i].offset_min * 60;
        struct tm ctm;

        snprintf(lbl, sizeof lbl, "%s", wclk_cities[i].label);
        for (char *q = lbl; *q; q++) {
            if (*q == ' ') *q = '_';
        }
        pos += (size_t)snprintf(out->cities + pos, sizeof out->cities - pos,
                                "%s%s:%c%d:%02d", i ? " " : "", lbl,
                                wclk_cities[i].offset_min < 0 ? '-' : '+',
                                abs_m / 60, abs_m % 60);
        (void)gmtime_r(&ct, &ctm);
        spos += (size_t)snprintf(out->summary + spos, sizeof out->summary - spos,
                                 "%s%s=%02d:%02d", i ? " " : "", lbl,
                                 ctm.tm_hour, ctm.tm_min);
    }
}

void surface_worldclock_widget_set_24h(int use_24h)
{
    wclk_24h = use_24h != 0;
    wmore_redraw(wclk_win, wclk_dirty);
}

int surface_worldclock_widget_set_cities(const char *spec)
{
    wclk_city_t parsed[WCLK_MAX];
    int count = 0;
    const char *p = spec;

    if (!spec || !surface_worldclock_validate_cities(spec, strlen(spec))) {
        return 0;
    }
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ') p++;
        if (!wclk_parse_tok(tok, (size_t)(p - tok), &parsed[count])) return 0;
        count++;
    }
    memcpy(wclk_cities, parsed, (size_t)count * sizeof parsed[0]);
    wclk_count = count;
    wmore_redraw(wclk_win, wclk_dirty);
    return 1;
}

void surface_worldclock_widget_close(void)
{
    if (wclk_win && wclk_win->open && time_ws) {
        tiku_workspace_close(time_ws, wclk_win);
        if (wclk_dirty) *wclk_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* KITCHEN / LAB COUNTDOWN TIMERS                                            */
/*---------------------------------------------------------------------------*/

#define TIMERS_W     276
#define TIMERS_H     268
#define TIMERS_SLOTS 3

typedef struct {
    char    label[16];
    int     dur_sec;
    int     rem_sec;
    int     state;   /**< 0 idle, 1 running, 2 paused, 3 done */
    int64_t acc_us;
} timer_slot_t;

static const int timer_presets[5] = { 60, 180, 300, 600, 900 };
static const char *const timer_preset_lbl[5] = { "1m", "3m", "5m", "10m", "15m" };

static tiku_window_t *tmr_win;
static int *tmr_dirty;
static wmore_drag_t tmr_drag;
static int tmr_selected;
static int64_t tmr_last_us = -1;
static timer_slot_t tmr_slots[TIMERS_SLOTS] = {
    { "Tea",    180, 180, 0, 0 },
    { "Break",  300, 300, 0, 0 },
    { "Bench",  600, 600, 0, 0 }
};

/** @brief Lay out the countdown and controls for one timer. */
static void tmr_slot_rects(tiku_rect_t r, int idx, tiku_rect_t *card,
                           tiku_rect_t *btn_go, tiku_rect_t *btn_rst)
{
    int y = r.y + 34 + idx * 64;

    *card = (tiku_rect_t){ r.x + 10, y, r.w - 20, 58 };
    *btn_rst = (tiku_rect_t){ card->x + card->w - 52, card->y + 10, 46, 28 };
    *btn_go = (tiku_rect_t){ btn_rst->x - 52, card->y + 10, 46, 28 };
}

/** @brief Return the touch bounds of a duration preset. */
static tiku_rect_t tmr_preset_rect(tiku_rect_t r, int i)
{
    int pad = 10, gap = 5;
    int pw = (r.w - 2 * pad - 4 * gap) / 5;

    return (tiku_rect_t){ r.x + pad + i * (pw + gap), r.y + r.h - 36, pw, 26 };
}

/** @brief Draw timer states and the presets for the selected slot. */
static void tmr_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                      void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *mf = wmore_med_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card_bg = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t track = wmore_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.32f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    int running = 0, done = 0;
    char hdr[28];

    (void)w;
    (void)ctx;
    for (int i = 0; i < TIMERS_SLOTS; i++) {
        if (tmr_slots[i].state == 1) running++;
        if (tmr_slots[i].state == 3) done++;
    }
    wmore_paint_bg(s, r);
    wmore_text(s, bf, r.x + 12, r.y + 10, "Timers", TIKU_C_TEXT);
    if (done > 0) {
        snprintf(hdr, sizeof hdr, "%d DONE!", done);
    } else if (running > 0) {
        snprintf(hdr, sizeof hdr, "%d running", running);
    } else {
        snprintf(hdr, sizeof hdr, "Tap preset");
    }
    wmore_text_right(s, sf,
                    (tiku_rect_t){ r.x + 90, r.y + 11, r.w - 102, sf->height },
                    hdr,
                    done > 0 ? wmore_color(TIKU_C_DANGER) : quiet);

    for (int i = 0; i < TIMERS_SLOTS; i++) {
        tiku_rect_t card, bgo, brst;
        timer_slot_t *sl = &tmr_slots[i];
        tiku_rgb_t accent = sl->state == 3 ? TIKU_C_DANGER
                          : sl->state == 1 ? TIKU_RGB(0x2f, 0xa8, 0x6b)
                                           : TIKU_C_SELECT;
        tiku_rgb_t ring = (i == tmr_selected) ? wmore_color(TIKU_C_SELECT) : bd;
        char tbuf[16];
        float frac = sl->dur_sec > 0
                         ? (float)sl->rem_sec / (float)sl->dur_sec
                         : 0.0f;

        tmr_slot_rects(r, i, &card, &bgo, &brst);
        tiku_fill_round(s, card, 6, TIKU_CORNER_ALL, card_bg);
        tiku_frame_round(s, card, 6, TIKU_CORNER_ALL, ring);
        wmore_text(s, sf, card.x + 10, card.y + 6, sl->label, quiet);
        if (sl->state == 3) {
            snprintf(tbuf, sizeof tbuf, "DONE!");
        } else {
            snprintf(tbuf, sizeof tbuf, "%02d:%02d",
                     sl->rem_sec / 60, sl->rem_sec % 60);
        }
        wmore_text(s, mf, card.x + 10, card.y + 22, tbuf,
                  sl->state == 3 ? wmore_color(TIKU_C_DANGER) : TIKU_C_TEXT);
        wmore_pill(s, bgo, sl->state == 1 ? "||" : "Go",
                   sl->state == 1 || sl->state == 3, accent);
        wmore_pill(s, brst, "Rst", 0, TIKU_C_SELECT);
        wmore_bar(s, (tiku_rect_t){ card.x + 8, card.y + card.h - 9,
                                    card.w - 16, 4 },
                  sl->state == 3 ? 1.0f : frac, track, accent);
    }

    for (int i = 0; i < 5; i++) {
        tiku_rect_t pr = tmr_preset_rect(r, i);
        int active = tmr_slots[tmr_selected].dur_sec == timer_presets[i];
        wmore_pill(s, pr, timer_preset_lbl[i], active, TIKU_C_SELECT);
    }
}

/** @brief Start or pause the countdown in one slot. */
static void tmr_toggle_slot(int idx)
{
    timer_slot_t *sl = &tmr_slots[idx];

    if (sl->state == 1) {
        sl->state = 2;
    } else {
        if (sl->rem_sec <= 0 || sl->state == 3) {
            sl->rem_sec = sl->dur_sec;
        }
        sl->state = 1;
        sl->acc_us = 0;
        tmr_last_us = -1;
    }
    wmore_redraw(tmr_win, tmr_dirty);
}

/** @brief Restore the selected countdown to its configured duration. */
static void tmr_reset_slot(int idx)
{
    timer_slot_t *sl = &tmr_slots[idx];

    sl->state = 0;
    sl->rem_sec = sl->dur_sec;
    sl->acc_us = 0;
    wmore_redraw(tmr_win, tmr_dirty);
}

/** @brief Apply a timer action or assign a preset to the selected slot. */
static int tmr_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(time_ws, &tmr_drag, w, ev, tmr_dirty)) return 0;

    for (int i = 0; i < TIMERS_SLOTS; i++) {
        tiku_rect_t card, bgo, brst;
        tmr_slot_rects(r, i, &card, &bgo, &brst);
        if (wmore_pt_in(bgo, tmr_drag.start_x, tmr_drag.start_y) &&
            wmore_pt_in(bgo, ev->x, ev->y)) {
            tmr_selected = i;
            tmr_toggle_slot(i);
            return 0;
        }
        if (wmore_pt_in(brst, tmr_drag.start_x, tmr_drag.start_y) &&
            wmore_pt_in(brst, ev->x, ev->y)) {
            tmr_selected = i;
            tmr_reset_slot(i);
            return 0;
        }
        if (wmore_pt_in(card, tmr_drag.start_x, tmr_drag.start_y) &&
            wmore_pt_in(card, ev->x, ev->y)) {
            tmr_selected = i;
            wmore_redraw(tmr_win, tmr_dirty);
            return 0;
        }
    }
    for (int i = 0; i < 5; i++) {
        tiku_rect_t pr = tmr_preset_rect(r, i);
        if (wmore_pt_in(pr, tmr_drag.start_x, tmr_drag.start_y) &&
            wmore_pt_in(pr, ev->x, ev->y)) {
            timer_slot_t *sl = &tmr_slots[tmr_selected];
            sl->dur_sec = timer_presets[i];
            sl->rem_sec = timer_presets[i];
            sl->state = 0;
            sl->acc_us = 0;
            wmore_redraw(tmr_win, tmr_dirty);
            return 0;
        }
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void tmr_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(time_ws, &tmr_drag, w);
    tmr_win = NULL;
}

tiku_window_t *surface_timer_widget_open(tiku_workspace_t *workspace,
                                         tiku_rect_t area, int *dirty,
                                         const char *path)
{
    (void)path;
    time_ws = workspace;
    tmr_dirty = dirty;
    if (!tmr_win || !tmr_win->open) {
        tmr_win = wmore_open_win(workspace, "Timers",
                                 wmore_place(area, TIMERS_W, TIMERS_H, 2),
                                 tmr_paint, tmr_event, tmr_destroy);
        if (!tmr_win) return NULL;
    }
    tiku_workspace_activate(workspace, tmr_win);
    if (dirty) *dirty = 1;
    return tmr_win;
}

void surface_timer_widget_tick(int64_t now)
{
    int any_running = 0, changed = 0;

    for (int i = 0; i < TIMERS_SLOTS; i++) {
        if (tmr_slots[i].state == 1) any_running = 1;
    }
    if (!any_running) {
        tmr_last_us = -1;
        return;
    }
    if (tmr_last_us < 0 || now < tmr_last_us) {
        tmr_last_us = now;
        return;
    }
    int64_t dt = now - tmr_last_us;
    tmr_last_us = now;
    for (int i = 0; i < TIMERS_SLOTS; i++) {
        timer_slot_t *sl = &tmr_slots[i];
        if (sl->state != 1) continue;
        sl->acc_us += dt;
        if (sl->acc_us < 1000000) continue;
        int sec = (int)(sl->acc_us / 1000000);
        sl->acc_us %= 1000000;
        if (sec >= sl->rem_sec) {
            sl->rem_sec = 0;
            sl->state = 3;
            tiku_sound_play(TIKU_SOUND_TIMER);
        } else {
            sl->rem_sec -= sec;
        }
        changed = 1;
    }
    if (changed) wmore_redraw(tmr_win, tmr_dirty);
}

void surface_timer_widget_status(surface_timer_status_t *out)
{
    static const char *const st_names[4] = { "idle", "run", "pause", "done" };
    size_t pos = 0u;

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = tmr_win != NULL && tmr_win->open;
    for (int i = 0; i < TIMERS_SLOTS; i++) {
        timer_slot_t *sl = &tmr_slots[i];
        if (sl->state == 1) out->running_count++;
        if (sl->state == 3) out->done_count++;
        pos += (size_t)snprintf(out->slots + pos, sizeof out->slots - pos,
                                "%s%s:%d/%d:%s", i ? " " : "",
                                sl->label, sl->rem_sec, sl->dur_sec,
                                st_names[sl->state & 3]);
    }
}

/** @brief Validate a timer setting from the control interface. */
static int tmr_parse_set(const char *raw, size_t len, int *slot_out,
                         int *sec_out, char *lbl_out, size_t lbl_cap)
{
    const char *c1 = memchr(raw, ':', len);
    int slot, sec = 0;

    if (!raw || !c1 || c1 != raw + 1 || raw[0] < '1' || raw[0] > '3') return 0;
    slot = raw[0] - '1';
    const char *p = c1 + 1;
    const char *end = raw + len;
    const char *c2 = memchr(p, ':', (size_t)(end - p));
    const char *num_end = c2 ? c2 : end;

    if (num_end == p) return 0;
    while (p < num_end) {
        if (!isdigit((unsigned char)*p)) return 0;
        sec = sec * 10 + (*p++ - '0');
        if (sec > 35999) return 0;
    }
    if (sec < 1) return 0;
    if (c2) {
        size_t llen = (size_t)(end - (c2 + 1));
        if (llen == 0u || llen >= lbl_cap) return 0;
        for (size_t i = 0u; i < llen; i++) {
            unsigned char ch = (unsigned char)c2[1 + i];
            if (ch < 0x20u || ch == 0x7fu || ch == ':') return 0;
        }
        if (lbl_out) {
            memcpy(lbl_out, c2 + 1, llen);
            lbl_out[llen] = '\0';
        }
    } else if (lbl_out) {
        lbl_out[0] = '\0';
    }
    if (slot_out) *slot_out = slot;
    if (sec_out) *sec_out = sec;
    return 1;
}

int surface_timer_validate_set(const char *raw, size_t len)
{
    return tmr_parse_set(raw, len, NULL, NULL, NULL, 16u);
}

int surface_timer_validate_action(const char *raw, size_t len)
{
    const char *c = raw ? memchr(raw, ':', len) : NULL;
    size_t alen;

    if (!c || c + 2 != raw + len || c[1] < '1' || c[1] > '3') return 0;
    alen = (size_t)(c - raw);
    return (alen == 5u && memcmp(raw, "start", 5u) == 0) ||
           (alen == 5u && memcmp(raw, "pause", 5u) == 0) ||
           (alen == 5u && memcmp(raw, "reset", 5u) == 0) ||
           (alen == 6u && memcmp(raw, "toggle", 6u) == 0);
}

int surface_timer_widget_apply_set(const char *spec)
{
    int slot = 0, sec = 0;
    char lbl[16];

    if (!spec || !tmr_parse_set(spec, strlen(spec), &slot, &sec,
                                lbl, sizeof lbl)) {
        return 0;
    }
    tmr_slots[slot].dur_sec = sec;
    tmr_slots[slot].rem_sec = sec;
    tmr_slots[slot].state = 0;
    tmr_slots[slot].acc_us = 0;
    if (lbl[0]) snprintf(tmr_slots[slot].label, sizeof tmr_slots[slot].label,
                         "%s", lbl);
    tmr_selected = slot;
    wmore_redraw(tmr_win, tmr_dirty);
    return 1;
}

int surface_timer_widget_apply_action(const char *cmd)
{
    if (!cmd || !surface_timer_validate_action(cmd, strlen(cmd))) return 0;
    const char *c = strchr(cmd, ':');
    int slot = c[1] - '1';

    if (strncmp(cmd, "start:", 6u) == 0) {
        if (tmr_slots[slot].rem_sec <= 0 || tmr_slots[slot].state == 3) {
            tmr_slots[slot].rem_sec = tmr_slots[slot].dur_sec;
        }
        tmr_slots[slot].state = 1;
        tmr_slots[slot].acc_us = 0;
        tmr_last_us = -1;
        wmore_redraw(tmr_win, tmr_dirty);
    } else if (strncmp(cmd, "pause:", 6u) == 0) {
        if (tmr_slots[slot].state == 1) tmr_slots[slot].state = 2;
        wmore_redraw(tmr_win, tmr_dirty);
    } else if (strncmp(cmd, "reset:", 6u) == 0) {
        tmr_reset_slot(slot);
    } else {
        tmr_toggle_slot(slot);
    }
    return 1;
}

void surface_timer_widget_close(void)
{
    if (tmr_win && tmr_win->open && time_ws) {
        tiku_workspace_close(time_ws, tmr_win);
        if (tmr_dirty) *tmr_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* STOPWATCH AND LAP TIMER                                                   */
/*---------------------------------------------------------------------------*/

#define SW_W        256
#define SW_H        240
#define SW_LAP_MAX  16

static tiku_window_t *sw_win;
static int *sw_dirty;
static wmore_drag_t sw_drag;
static int sw_state;              /* 0=idle, 1=running, 2=paused */
static uint64_t sw_elapsed_us;
static int64_t sw_last_us = -1;
static int64_t sw_last_paint_us = -1;
static uint32_t sw_laps_ms[SW_LAP_MAX];
static int sw_lap_count;

/** @brief Format an elapsed millisecond count for the stopwatch display. */
static void sw_format_ms(uint32_t ms, char *buf, size_t cap)
{
    uint32_t cs = (ms / 10u) % 100u;
    uint32_t sec = (ms / 1000u) % 60u;
    uint32_t min = ms / 60000u;

    snprintf(buf, cap, "%02u:%02u.%02u", (unsigned)min, (unsigned)sec,
             (unsigned)cs);
}

/** @brief Place the stopwatch controls according to the window bounds. */
static void sw_buttons(tiku_rect_t r, tiku_rect_t *b_main, tiku_rect_t *b_lap,
                       tiku_rect_t *b_rst)
{
    int pad = 10, gap = 6, y = r.y + 100, h = 32;
    int w_main = 94;
    int w_lap = 66;
    int w_rst = r.w - 2 * pad - w_main - w_lap - 2 * gap;

    *b_main = (tiku_rect_t){ r.x + pad, y, w_main, h };
    *b_lap = (tiku_rect_t){ b_main->x + w_main + gap, y, w_lap, h };
    *b_rst = (tiku_rect_t){ b_lap->x + w_lap + gap, y, w_rst, h };
}

/** @brief Draw elapsed time and the recorded laps. */
static void sw_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                     void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wmore_big_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t run_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t stop_c = TIKU_RGB(0xd9, 0x53, 0x4f);
    tiku_rect_t hero = { r.x + 10, r.y + 32, r.w - 20, 60 };
    tiku_rect_t lap_box = { r.x + 10, r.y + 140, r.w - 20, r.h - 150 };
    tiku_rect_t b_main, b_lap, b_rst;
    char tbuf[20];
    uint32_t ms = (uint32_t)(sw_elapsed_us / 1000u);

    (void)w;
    (void)ctx;
    wmore_paint_bg(s, r);
    wmore_text(s, bf, r.x + 12, r.y + 10, "Stopwatch", TIKU_C_TEXT);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ r.x + 100, r.y + 11, r.w - 112, sf->height },
                    sw_state == 1 ? "Running"
                  : sw_state == 2 ? "Paused" : "Ready",
                    sw_state == 1 ? wmore_color(run_c) : quiet);

    tiku_fill_round(s, hero, 7, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, hero, 7, TIKU_CORNER_ALL, bd);
    sw_format_ms(ms, tbuf, sizeof tbuf);
    tiku_text_centered(s, big, hero, tbuf, TIKU_C_TEXT);

    sw_buttons(r, &b_main, &b_lap, &b_rst);
    wmore_button(s, b_main, sw_state == 1 ? "Stop" : "Start",
                 1, sw_state == 1 ? stop_c : run_c);
    wmore_button(s, b_lap, "Lap", 0, TIKU_C_SELECT);
    wmore_button(s, b_rst, "Reset", 0, TIKU_C_SELECT);

    tiku_fill_round(s, lap_box, 6, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, lap_box, 6, TIKU_CORNER_ALL, bd);
    if (sw_lap_count == 0) {
        tiku_text_centered(s, sf, lap_box, "Tap Lap to record splits", quiet);
    } else {
        int show = sw_lap_count > 4 ? 4 : sw_lap_count;
        int ly = lap_box.y + 6;
        for (int k = 0; k < show; k++) {
            int idx = sw_lap_count - 1 - k;
            uint32_t cur = sw_laps_ms[idx];
            uint32_t prev = idx > 0 ? sw_laps_ms[idx - 1] : 0u;
            uint32_t delta = cur >= prev ? cur - prev : 0u;
            char lnum[12], lcur[16], ldel[18];

            snprintf(lnum, sizeof lnum, "Lap %d", idx + 1);
            sw_format_ms(cur, lcur, sizeof lcur);
            snprintf(ldel, sizeof ldel, "+%02u:%02u.%02u",
                     (unsigned)(delta / 60000u),
                     (unsigned)((delta / 1000u) % 60u),
                     (unsigned)((delta / 10u) % 100u));
            wmore_text(s, bf, lap_box.x + 8, ly, lnum, TIKU_C_TEXT);
            tiku_text_centered(s, sf,
                               (tiku_rect_t){ lap_box.x + 56, ly, 86, sf->height + 2 },
                               ldel, quiet);
            wmore_text_right(s, sf,
                            (tiku_rect_t){ lap_box.x + 144, ly,
                                           lap_box.w - 152, sf->height + 2 },
                            lcur, TIKU_C_TEXT);
            ly += 20;
        }
    }
}

/** @brief Handle start, pause, lap and reset commands. */
static int sw_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t b_main, b_lap, b_rst;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(time_ws, &sw_drag, w, ev, sw_dirty)) return 0;
    sw_buttons(r, &b_main, &b_lap, &b_rst);

    if (wmore_pt_in(b_main, sw_drag.start_x, sw_drag.start_y) &&
        wmore_pt_in(b_main, ev->x, ev->y)) {
        surface_stopwatch_widget_action(3);
    } else if (wmore_pt_in(b_lap, sw_drag.start_x, sw_drag.start_y) &&
               wmore_pt_in(b_lap, ev->x, ev->y)) {
        surface_stopwatch_widget_action(4);
    } else if (wmore_pt_in(b_rst, sw_drag.start_x, sw_drag.start_y) &&
               wmore_pt_in(b_rst, ev->x, ev->y)) {
        surface_stopwatch_widget_action(2);
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void sw_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(time_ws, &sw_drag, w);
    sw_win = NULL;
}

tiku_window_t *surface_stopwatch_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path)
{
    (void)path;
    time_ws = workspace;
    sw_dirty = dirty;
    if (!sw_win || !sw_win->open) {
        sw_win = wmore_open_win(workspace, "Stopwatch",
                                wmore_place(area, SW_W, SW_H, 3),
                                sw_paint, sw_event, sw_destroy);
        if (!sw_win) return NULL;
    }
    tiku_workspace_activate(workspace, sw_win);
    if (dirty) *dirty = 1;
    return sw_win;
}

void surface_stopwatch_widget_tick(int64_t now)
{
    if (sw_state != 1) {
        sw_last_us = -1;
        return;
    }
    if (sw_last_us < 0 || now < sw_last_us) {
        sw_last_us = now;
        sw_last_paint_us = now;
        return;
    }
    sw_elapsed_us += (uint64_t)(now - sw_last_us);
    sw_last_us = now;
    if (sw_last_paint_us < 0 || now - sw_last_paint_us >= 50000) {
        sw_last_paint_us = now;
        wmore_redraw(sw_win, sw_dirty);
    }
}

void surface_stopwatch_widget_status(surface_stopwatch_status_t *out)
{
    size_t pos = 0u;

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = sw_win != NULL && sw_win->open;
    out->state = sw_state;
    out->lap_count = sw_lap_count;
    out->elapsed_ms = (uint32_t)(sw_elapsed_us / 1000u);
    for (int i = 0; i < sw_lap_count && i < SW_LAP_MAX; i++) {
        char tb[16];
        sw_format_ms(sw_laps_ms[i], tb, sizeof tb);
        pos += (size_t)snprintf(out->laps + pos, sizeof out->laps - pos,
                                "%s%d:%s", i ? " " : "", i + 1, tb);
    }
}

void surface_stopwatch_widget_action(int act)
{
    if (act == 3) {
        act = (sw_state == 1) ? 0 : 1;
    }
    if (act == 1) {
        sw_state = 1;
        sw_last_us = -1;
    } else if (act == 0) {
        if (sw_state == 1) sw_state = 2;
        sw_last_us = -1;
    } else if (act == 2) {
        sw_state = 0;
        sw_elapsed_us = 0u;
        sw_lap_count = 0;
        sw_last_us = -1;
    } else if (act == 4) {
        if (sw_elapsed_us > 0u || sw_state == 1) {
            uint32_t ms = (uint32_t)(sw_elapsed_us / 1000u);
            if (sw_lap_count < SW_LAP_MAX) {
                sw_laps_ms[sw_lap_count++] = ms;
            } else {
                memmove(&sw_laps_ms[0], &sw_laps_ms[1],
                        (SW_LAP_MAX - 1) * sizeof sw_laps_ms[0]);
                sw_laps_ms[SW_LAP_MAX - 1] = ms;
            }
        }
    }
    wmore_redraw(sw_win, sw_dirty);
}

void surface_stopwatch_widget_close(void)
{
    if (sw_win && sw_win->open && time_ws) {
        tiku_workspace_close(time_ws, sw_win);
        if (sw_dirty) *sw_dirty = 1;
    }
}
