/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * telemetry.c - standalone loadable Telemetry Sparkline desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define TELE_W          284
#define TELE_H          232
#define TELE_SAMPLES    32
#define TELE_STORE_PATH "/data/ts/telemetry"
#define TELE_POLL_US    500000

typedef struct {
    int  data[TELE_SAMPLES];
    int  count;
    int  head;
    char label[24];
    char unit[12];
} tele_series_t;

typedef struct {
    wsdk_win_t    win;
    int           channel;    /* 0=cadence, 1=custom */
    int64_t       last_sample_us;
    int64_t       prev_tick_us;
    int64_t       last_poll_us;
    uint32_t      cfg_stamp;
    tele_series_t live;
    tele_series_t custom;
} tele_app_t;

static void tele_ring_push(tele_series_t *ts, int v)
{
    ts->data[ts->head % TELE_SAMPLES] = v;
    ts->head = (ts->head + 1) % TELE_SAMPLES;
    if (ts->count < TELE_SAMPLES) ts->count++;
}

static int tele_ring_at(const tele_series_t *ts, int idx)
{
    int start = (ts->count < TELE_SAMPLES) ? 0 : ts->head;
    return ts->data[(start + idx) % TELE_SAMPLES];
}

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

static void tele_seed_default(tele_app_t *st)
{
    static const int live_init[8] = { 16, 17, 16, 18, 17, 16, 17, 16 };
    static const int custom_init[12] = {
        42, 46, 45, 51, 58, 55, 62, 60, 64, 59, 67, 71
    };
    snprintf(st->live.label, sizeof st->live.label, "UI Cadence");
    snprintf(st->live.unit, sizeof st->live.unit, "ms");
    for (int i = 0; i < 8; i++) tele_ring_push(&st->live, live_init[i]);

    snprintf(st->custom.label, sizeof st->custom.label, "Power Draw");
    snprintf(st->custom.unit, sizeof st->custom.unit, "W");
    for (int i = 0; i < 12; i++) tele_ring_push(&st->custom, custom_init[i]);
}

static int tele_load_store(tele_app_t *st)
{
    char val[256];
    int changed = 0;

    st->cfg_stamp = wsdk_file_stamp(TELE_STORE_PATH);
    if (wsdk_kv_read(TELE_STORE_PATH, "label", val, sizeof val) && val[0]) {
        if (strcmp(st->custom.label, val) != 0) {
            wsdk_copy(st->custom.label, sizeof st->custom.label, val);
            changed = 1;
        }
    }
    if (wsdk_kv_read(TELE_STORE_PATH, "unit", val, sizeof val) && val[0]) {
        if (strcmp(st->custom.unit, val) != 0) {
            wsdk_copy(st->custom.unit, sizeof st->custom.unit, val);
            changed = 1;
        }
    }
    if (wsdk_kv_read(TELE_STORE_PATH, "samples", val, sizeof val) && val[0]) {
        st->custom.count = 0;
        st->custom.head = 0;
        const char *p = val;
        while (*p) {
            while (*p == ' ' || *p == ',') p++;
            if (!*p) break;
            char *end = NULL;
            long v = strtol(p, &end, 10);
            if (end == p) break;
            if (v < -99999) v = -99999;
            if (v > 99999) v = 99999;
            tele_ring_push(&st->custom, (int)v);
            p = end;
        }
        changed = 1;
    }
    return changed;
}

static void tele_pills(tiku_rect_t r, tiku_rect_t *p_live, tiku_rect_t *p_cust,
                       tiku_rect_t *p_clr)
{
    *p_cust = (tiku_rect_t){ r.x + r.w - 64, r.y + 6, 54, 25 };
    *p_live = (tiku_rect_t){ p_cust->x - 58, r.y + 6, 52, 25 };
    *p_clr = (tiku_rect_t){ r.x + r.w - 54, r.y + r.h - 30, 44, 24 };
}

static void tele_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    tele_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wsdk_big_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t line_c = st->channel == 0
                            ? TIKU_RGB(0x2e, 0x9b, 0xde)
                            : TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t grid_c = wsdk_is_dark()
                            ? tiku_tint(card, 1.25f)
                            : tiku_tint(card, TIKU_DARKEN_1);
    tele_series_t *ts = st->channel == 0 ? &st->live : &st->custom;
    tiku_rect_t p_live, p_cust, p_clr;
    tiku_rect_t chart = { r.x + 10, r.y + 78, r.w - 20, 114 };
    int latest = 0, mn = 0, mx = 0;
    char vbuf[28], mbuf[28], xbuf[28], fbuf[28];

    (void)id;
    wsdk_paint_bg(s, r);
    tele_pills(r, &p_live, &p_cust, &p_clr);
    tele_stats(ts, &latest, &mn, &mx);

    wsdk_text(s, bf, r.x + 12, r.y + 11, ts->label, TIKU_C_TEXT);
    wsdk_pill(s, p_live, "Live", st->channel == 0);
    wsdk_pill(s, p_cust, "Custom", st->channel == 1);

    snprintf(vbuf, sizeof vbuf, "%d %s", latest, ts->unit);
    wsdk_text(s, big, r.x + 12, r.y + 38, vbuf, TIKU_C_TEXT);
    snprintf(xbuf, sizeof xbuf, "Max %d", mx);
    snprintf(mbuf, sizeof mbuf, "Min %d", mn);
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ r.x + 150, r.y + 39, r.w - 162, sf->height },
                    xbuf, quiet);
    wsdk_text_right(s, sf,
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
                          wsdk_color(line_c), 40u, card);
        last_y = plot.y + plot.h - 2 -
                 (((vals[ts->count - 1] - mn) * (plot.h - 3)) / span);
        if (last_y < plot.y) last_y = plot.y;
        if (last_y >= plot.y + plot.h) last_y = plot.y + plot.h - 1;
        tiku_fill_circle(s, plot.x + plot.w - 1, last_y, 4,
                         wsdk_color(line_c));
    } else {
        tiku_text_centered(s, sf, chart, "Waiting for samples...", quiet);
    }

    snprintf(fbuf, sizeof fbuf, "%d/%d pts - %s", ts->count, TELE_SAMPLES,
             st->channel == 0 ? "1 Hz tick" : "custom");
    wsdk_text(s, sf, r.x + 12, r.y + r.h - 24, fbuf, quiet);
    if (st->channel == 1) {
        wsdk_pill(s, p_clr, "Clr", 0);
    }
}

static int tele_event(void *state, const tiku_event_t *ev)
{
    tele_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t p_live, p_cust, p_clr;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;
    tele_pills(r, &p_live, &p_cust, &p_clr);

    if (wsdk_pt_in(p_live, ev->x, ev->y)) {
        st->channel = 0;
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(p_cust, ev->x, ev->y)) {
        st->channel = 1;
        wsdk_redraw(&st->win);
    } else if (st->channel == 1 && wsdk_pt_in(p_clr, ev->x, ev->y)) {
        st->custom.count = 0;
        st->custom.head = 0;
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void tele_tick(void *state, int64_t now_us)
{
    tele_app_t *st = state;
    int64_t tick_dt = 0;

    if (st->prev_tick_us >= 0 && now_us > st->prev_tick_us) {
        tick_dt = now_us - st->prev_tick_us;
    }
    st->prev_tick_us = now_us;

    if (now_us - st->last_poll_us >= TELE_POLL_US || now_us < st->last_poll_us) {
        st->last_poll_us = now_us;
        uint32_t stamp = wsdk_file_stamp(TELE_STORE_PATH);
        if (stamp != st->cfg_stamp) {
            if (tele_load_store(st)) wsdk_redraw(&st->win);
        }
    }

    if (st->channel != 0) return;
    if (st->last_sample_us >= 0 && now_us >= st->last_sample_us &&
        now_us - st->last_sample_us < 1000000) {
        return;
    }
    st->last_sample_us = now_us;
    if (tick_dt > 0) {
        if (tick_dt > 9999000) tick_dt = 9999000;
        int ms = (int)(((uint32_t)tick_dt + 500u) / 1000u);
        if (ms < 1) ms = 1;
        if (ms > 9999) ms = 9999;
        tele_ring_push(&st->live, ms);
        wsdk_redraw(&st->win);
    }
}

static void tele_stop(void *state)
{
    tele_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int tele_start(void **state, const tiku_app_services_t *services)
{
    tele_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->last_sample_us = -1;
    st->prev_tick_us = -1;
    tele_seed_default(st);
    (void)tele_load_store(st);
    if (wsdk_open(&st->win, services, "Telemetry", TELE_W, TELE_H, 0,
                  tele_paint, st) != 0) {
        tele_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t telemetry_desc = {
    .id    = "org.tikuos.widget.telemetry",
    .name  = "Telemetry",
    .start = tele_start,
    .stop  = tele_stop,
    .event = tele_event,
    .tick  = tele_tick
};

WSDK_EXPORT_APP(widget_telemetry_app, telemetry_desc);
