/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * worldclock.c - standalone loadable World Clock desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"
#include <time.h>

#define WCLK_W          272
#define WCLK_H          246
#define WCLK_MAX        4
#define WCLK_STORE_PATH "/data/ts/worldclock"

typedef struct {
    char label[16];
    int  offset_min;
} wclk_city_t;

typedef struct {
    wsdk_win_t  win;
    int         use_24h;
    int         count;
    int         shown_min;
    int64_t     last_poll_us;
    uint32_t    cfg_stamp;
    wclk_city_t cities[WCLK_MAX];
} wclk_app_t;

static int wclk_parse_tok(const char *s, size_t n, wclk_city_t *out)
{
    const char *colon = memchr(s, ':', n);
    size_t llen, rlen, i = 0u;
    int sign = 1, h = 0, m = 0;

    if (!colon) return 0;
    llen = (size_t)(colon - s);
    rlen = n - llen - 1u;
    if (llen == 0u || llen >= sizeof out->label || rlen == 0u) return 0;
    const char *p = colon + 1;
    if (p[0] == '+') i = 1u;
    else if (p[0] == '-') { sign = -1; i = 1u; }
    if (i >= rlen || !isdigit((unsigned char)p[i])) return 0;
    while (i < rlen && isdigit((unsigned char)p[i])) {
        h = h * 10 + (p[i++] - '0');
        if (h > 14) return 0;
    }
    if (i < rlen) {
        if (p[i++] != ':' || i + 2u != rlen ||
            !isdigit((unsigned char)p[i]) || !isdigit((unsigned char)p[i + 1u])) {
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

static void wclk_apply_cities(wclk_app_t *st, const char *spec)
{
    wclk_city_t parsed[WCLK_MAX];
    int count = 0;
    const char *p = spec;

    if (!spec || !spec[0]) return;
    while (*p && count < WCLK_MAX) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ' && *p != ',') p++;
        if (wclk_parse_tok(tok, (size_t)(p - tok), &parsed[count])) {
            count++;
        }
    }
    if (count > 0) {
        memcpy(st->cities, parsed, (size_t)count * sizeof parsed[0]);
        st->count = count;
    }
}

static void wclk_load_cfg(wclk_app_t *st)
{
    char val[160];
    if (wsdk_kv_read(WCLK_STORE_PATH, "cities", val, sizeof val) && val[0]) {
        wclk_apply_cities(st, val);
    }
    st->cfg_stamp = wsdk_file_stamp(WCLK_STORE_PATH);
}

static tiku_rect_t wclk_fmt_pill(tiku_rect_t r)
{
    return (tiku_rect_t){ r.x + r.w - 64, r.y + 6, 54, 24 };
}

static void wclk_draw_daynight(tiku_surface_t *s, int cx, int cy, int is_day)
{
    if (is_day) {
        tiku_rgb_t sun = wsdk_color(TIKU_RGB(0xf2, 0xb0, 0x2c));
        tiku_fill_circle(s, cx, cy, 6, sun);
        for (int a = 0; a < 8; a++) {
            float rad = (float)a * (WSDK_PI / 4.0f);
            int x0 = cx + (int)(cosf(rad) * 8.0f);
            int y0 = cy + (int)(sinf(rad) * 8.0f);
            int x1 = cx + (int)(cosf(rad) * 10.5f);
            int y1 = cy + (int)(sinf(rad) * 10.5f);
            tiku_line(s, x0, y0, x1, y1, 1, sun);
        }
    } else {
        tiku_rgb_t moon = wsdk_color(TIKU_RGB(0x6e, 0x9b, 0xf2));
        tiku_rgb_t cut = wsdk_card_bg();
        tiku_fill_circle(s, cx, cy, 8, moon);
        tiku_fill_circle(s, cx + 4, cy - 2, 7, cut);
    }
}

static void wclk_format_offset(int off_min, char *buf, size_t cap)
{
    int abs_m = off_min < 0 ? -off_min : off_min;
    int h = abs_m / 60, m = abs_m % 60;
    if (m != 0) snprintf(buf, cap, "UTC%c%d:%02d", off_min < 0 ? '-' : '+', h, m);
    else snprintf(buf, cap, "UTC%c%d", off_min < 0 ? '-' : '+', h);
}

static void wclk_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    wclk_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *mf = wsdk_med_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    time_t now = time(NULL);
    int y = r.y + 34;

    (void)id;
    wsdk_paint_bg(s, r);
    wsdk_text(s, bf, r.x + 12, r.y + 11, "World Clock", TIKU_C_TEXT);
    wsdk_pill(s, wclk_fmt_pill(r), st->use_24h ? "24h" : "12h", 0);

    for (int i = 0; i < st->count && i < WCLK_MAX; i++) {
        tiku_rect_t row = { r.x + 10, y, r.w - 20, 46 };
        time_t city_t = now + (time_t)st->cities[i].offset_min * 60;
        struct tm ctm;
        char tbuf[16], obuf[24];
        int is_day;

        (void)gmtime_r(&city_t, &ctm);
        is_day = ctm.tm_hour >= 6 && ctm.tm_hour < 18;
        tiku_fill_round(s, row, 6, TIKU_CORNER_ALL, card);
        tiku_frame_round(s, row, 6, TIKU_CORNER_ALL, bd);
        wclk_draw_daynight(s, row.x + 20, row.y + row.h / 2, is_day);

        wsdk_text(s, bf, row.x + 38, row.y + 7, st->cities[i].label, TIKU_C_TEXT);
        wclk_format_offset(st->cities[i].offset_min, obuf, sizeof obuf);
        wsdk_text(s, sf, row.x + 38, row.y + 25, obuf, quiet);

        if (st->use_24h) {
            snprintf(tbuf, sizeof tbuf, "%02d:%02d", ctm.tm_hour, ctm.tm_min);
        } else {
            int h12 = ctm.tm_hour % 12;
            if (h12 == 0) h12 = 12;
            snprintf(tbuf, sizeof tbuf, "%d:%02d %s", h12, ctm.tm_min,
                     ctm.tm_hour >= 12 ? "PM" : "AM");
        }
        wsdk_text_right(s, mf,
                        (tiku_rect_t){ row.x + 120, row.y + (row.h - mf->height) / 2,
                                       row.w - 130, mf->height },
                        tbuf, TIKU_C_TEXT);
        y += 52;
    }
}

static int wclk_event(void *state, const tiku_event_t *ev)
{
    wclk_app_t *st = state;
    tiku_rect_t fp = wclk_fmt_pill((tiku_rect_t){ 0, 0, st->win.w, st->win.h });

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        wsdk_pt_in(fp, ev->x, ev->y)) {
        st->use_24h = !st->use_24h;
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void wclk_tick(void *state, int64_t now_us)
{
    wclk_app_t *st = state;
    time_t now;
    struct tm tmv;
    int cur_min;

    if (now_us - st->last_poll_us < 500000 && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;

    uint32_t stamp = wsdk_file_stamp(WCLK_STORE_PATH);
    if (stamp != st->cfg_stamp) {
        wclk_load_cfg(st);
        wsdk_redraw(&st->win);
        return;
    }
    now = time(NULL);
    if (gmtime_r(&now, &tmv) != NULL) {
        cur_min = tmv.tm_yday * 1440 + tmv.tm_hour * 60 + tmv.tm_min;
        if (cur_min != st->shown_min) {
            st->shown_min = cur_min;
            wsdk_redraw(&st->win);
        }
    }
}

static void wclk_stop(void *state)
{
    wclk_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int wclk_start(void **state, const tiku_app_services_t *services)
{
    static const wclk_city_t def_cities[WCLK_MAX] = {
        { "Singapore",  480 },
        { "London",       0 },
        { "New York",  -300 },
        { "Tokyo",      540 }
    };
    wclk_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->use_24h = 1;
    st->count = WCLK_MAX;
    st->shown_min = -1;
    memcpy(st->cities, def_cities, sizeof def_cities);
    wclk_load_cfg(st);
    if (wsdk_open(&st->win, services, "World Clock", WCLK_W, WCLK_H, 0,
                  wclk_paint, st) != 0) {
        wclk_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t worldclock_desc = {
    .id    = "org.tikuos.widget.worldclock",
    .name  = "World Clock",
    .start = wclk_start,
    .stop  = wclk_stop,
    .event = wclk_event,
    .tick  = wclk_tick
};

WSDK_EXPORT_APP(widget_worldclock_app, worldclock_desc);
