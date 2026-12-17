/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * stopwatch.c - standalone loadable Stopwatch & Lap Timer widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define SW_W       256
#define SW_H       240
#define SW_LAP_MAX 16

typedef struct {
    wsdk_win_t win;
    int        state; /* 0=idle, 1=running, 2=paused */
    uint32_t   elapsed_ms;
    uint32_t   rem_us;
    int64_t    last_us;
    int64_t    last_paint_us;
    uint32_t   laps_ms[SW_LAP_MAX];
    int        lap_count;
} sw_app_t;

static void sw_format_ms(uint32_t ms, char *buf, size_t cap)
{
    uint32_t cs = (ms / 10u) % 100u;
    uint32_t sec = (ms / 1000u) % 60u;
    uint32_t min = ms / 60000u;
    snprintf(buf, cap, "%02u:%02u.%02u", (unsigned)min, (unsigned)sec, (unsigned)cs);
}

static void sw_buttons(tiku_rect_t r, tiku_rect_t *b_main, tiku_rect_t *b_lap,
                       tiku_rect_t *b_rst)
{
    int pad = 10, gap = 6, y = r.y + 100, h = 32;
    int w_main = 94, w_lap = 66;
    int w_rst = r.w - 2 * pad - w_main - w_lap - 2 * gap;
    *b_main = (tiku_rect_t){ r.x + pad, y, w_main, h };
    *b_lap = (tiku_rect_t){ b_main->x + w_main + gap, y, w_lap, h };
    *b_rst = (tiku_rect_t){ b_lap->x + w_lap + gap, y, w_rst, h };
}

static void sw_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    sw_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wsdk_big_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t run_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rect_t hero = { r.x + 10, r.y + 32, r.w - 20, 60 };
    tiku_rect_t lap_box = { r.x + 10, r.y + 140, r.w - 20, r.h - 150 };
    tiku_rect_t b_main, b_lap, b_rst;
    char tbuf[20];
    uint32_t ms = st->elapsed_ms;

    (void)id;
    wsdk_paint_bg(s, r);
    wsdk_text(s, bf, r.x + 12, r.y + 10, "Stopwatch", TIKU_C_TEXT);
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ r.x + 100, r.y + 11, r.w - 112, sf->height },
                    st->state == 1 ? "Running" : st->state == 2 ? "Paused" : "Ready",
                    st->state == 1 ? wsdk_color(run_c) : quiet);

    tiku_fill_round(s, hero, 7, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, hero, 7, TIKU_CORNER_ALL, bd);
    sw_format_ms(ms, tbuf, sizeof tbuf);
    tiku_text_centered(s, big, hero, tbuf, TIKU_C_TEXT);

    sw_buttons(r, &b_main, &b_lap, &b_rst);
    wsdk_button(s, b_main, st->state == 1 ? "Stop" : "Start", 1);
    wsdk_button(s, b_lap, "Lap", 0);
    wsdk_button(s, b_rst, "Reset", 0);

    tiku_fill_round(s, lap_box, 6, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, lap_box, 6, TIKU_CORNER_ALL, bd);
    if (st->lap_count == 0) {
        tiku_text_centered(s, sf, lap_box, "Tap Lap to record splits", quiet);
    } else {
        int show = st->lap_count > 4 ? 4 : st->lap_count;
        int ly = lap_box.y + 6;
        for (int k = 0; k < show; k++) {
            int idx = st->lap_count - 1 - k;
            uint32_t cur = st->laps_ms[idx];
            uint32_t prev = idx > 0 ? st->laps_ms[idx - 1] : 0u;
            uint32_t delta = cur >= prev ? cur - prev : 0u;
            char lnum[12], lcur[16], ldel[18];

            snprintf(lnum, sizeof lnum, "Lap %d", idx + 1);
            sw_format_ms(cur, lcur, sizeof lcur);
            snprintf(ldel, sizeof ldel, "+%02u:%02u.%02u",
                     (unsigned)(delta / 60000u),
                     (unsigned)((delta / 1000u) % 60u),
                     (unsigned)((delta / 10u) % 100u));
            wsdk_text(s, bf, lap_box.x + 8, ly, lnum, TIKU_C_TEXT);
            tiku_text_centered(s, sf,
                               (tiku_rect_t){ lap_box.x + 56, ly, 86, sf->height + 2 },
                               ldel, quiet);
            wsdk_text_right(s, sf,
                            (tiku_rect_t){ lap_box.x + 144, ly,
                                           lap_box.w - 152, sf->height + 2 },
                            lcur, TIKU_C_TEXT);
            ly += 20;
        }
    }
}

static int sw_event(void *state, const tiku_event_t *ev)
{
    sw_app_t *st = state;
    tiku_rect_t b_main, b_lap, b_rst;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;

    sw_buttons((tiku_rect_t){ 0, 0, st->win.w, st->win.h }, &b_main, &b_lap, &b_rst);
    if (wsdk_pt_in(b_main, ev->x, ev->y)) {
        st->state = (st->state == 1) ? 2 : 1;
        st->last_us = -1;
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_lap, ev->x, ev->y)) {
        if ((st->elapsed_ms > 0u || st->rem_us > 0u) && st->lap_count < SW_LAP_MAX) {
            st->laps_ms[st->lap_count++] = st->elapsed_ms;
            wsdk_redraw(&st->win);
        }
    } else if (wsdk_pt_in(b_rst, ev->x, ev->y)) {
        st->state = 0;
        st->elapsed_ms = 0u;
        st->rem_us = 0u;
        st->lap_count = 0;
        st->last_us = -1;
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void sw_tick(void *state, int64_t now_us)
{
    sw_app_t *st = state;
    if (st->state != 1) { st->last_us = -1; return; }
    if (st->last_us < 0 || now_us < st->last_us) {
        st->last_us = now_us;
        st->last_paint_us = now_us;
        return;
    }
    int64_t dt = now_us - st->last_us;
    st->last_us = now_us;
    if (dt > 60000000) dt = 60000000;
    st->rem_us += (uint32_t)dt;
    st->elapsed_ms += st->rem_us / 1000u;
    st->rem_us %= 1000u;
    if (now_us - st->last_paint_us >= 100000) {
        st->last_paint_us = now_us;
        wsdk_redraw(&st->win);
    }
}

static void sw_stop(void *state)
{
    sw_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int sw_start(void **state, const tiku_app_services_t *services)
{
    sw_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->last_us = -1;
    st->last_paint_us = -1;
    if (wsdk_open(&st->win, services, "Stopwatch", SW_W, SW_H, 0,
                  sw_paint, st) != 0) {
        sw_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t stopwatch_desc = {
    .id    = "org.tikuos.widget.stopwatch",
    .name  = "Stopwatch",
    .start = sw_start,
    .stop  = sw_stop,
    .event = sw_event,
    .tick  = sw_tick
};

WSDK_EXPORT_APP(widget_stopwatch_app, stopwatch_desc);
