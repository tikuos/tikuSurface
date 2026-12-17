/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * pomodoro.c - standalone loadable Pomodoro focus timer widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define POMO_W 256
#define POMO_H 240

static const int pomo_durations[3] = { 25 * 60, 5 * 60, 15 * 60 };
static const char *const pomo_names[3] = { "Focus", "Short", "Long" };

typedef struct {
    wsdk_win_t win;
    int        mode;      /* 0=focus, 1=short, 2=long */
    int        state;     /* 0=idle, 1=running, 2=paused, 3=done */
    int        rem_sec;
    int        tot_sec;
    int        completed;
    int64_t    last_us;
    int64_t    acc_us;
} pomo_app_t;

static tiku_rgb_t pomo_accent(int mode)
{
    if (mode == 1) return TIKU_RGB(0x2f, 0xa8, 0x6b);
    if (mode == 2) return TIKU_RGB(0x34, 0x82, 0xd8);
    return TIKU_RGB(0xd9, 0x53, 0x4f);
}

static void pomo_layout(tiku_rect_t r, tiku_rect_t modes[3],
                        tiku_rect_t *btn_main, tiku_rect_t *btn_rst,
                        tiku_rect_t *btn_plus)
{
    int pad = 10, gap = 6;
    int mw = (r.w - 2 * pad - 2 * gap) / 3;
    int by = r.y + r.h - pad - 30;
    int bw_main = 94, bw_rst = 64;
    int bw_plus = r.w - 2 * pad - bw_main - bw_rst - 2 * gap;

    for (int i = 0; i < 3; i++) {
        modes[i] = (tiku_rect_t){ r.x + pad + i * (mw + gap), r.y + pad, mw, 26 };
    }
    *btn_main = (tiku_rect_t){ r.x + pad, by, bw_main, 30 };
    *btn_rst = (tiku_rect_t){ btn_main->x + bw_main + gap, by, bw_rst, 30 };
    *btn_plus = (tiku_rect_t){ btn_rst->x + bw_rst + gap, by, bw_plus, 30 };
}

static void pomo_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    pomo_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wsdk_big_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t acc = pomo_accent(st->mode);
    tiku_rgb_t track = wsdk_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.30f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t modes[3], btn_main, btn_rst, btn_plus;
    int cx = r.x + r.w / 2, cy = r.y + 100;
    float frac = st->tot_sec > 0 ? (float)st->rem_sec / (float)st->tot_sec : 0.0f;
    char ts[16], sub[24], done_s[24];
    int cycle_dots;

    (void)id;
    wsdk_paint_bg(s, r);
    pomo_layout(r, modes, &btn_main, &btn_rst, &btn_plus);

    for (int i = 0; i < 3; i++) {
        wsdk_pill(s, modes[i], pomo_names[i], st->mode == i);
    }

    wsdk_ring_arc(s, cx, cy, 58, 51, frac, track, acc);
    snprintf(ts, sizeof ts, "%02d:%02d", st->rem_sec / 60, st->rem_sec % 60);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ cx - 44, cy - big->height / 2 - 6, 88, big->height },
                       ts, TIKU_C_TEXT);
    snprintf(sub, sizeof sub, "%s",
             st->state == 1 ? "Running"
           : st->state == 2 ? "Paused"
           : st->state == 3 ? "Done!" : pomo_names[st->mode]);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ cx - 40, cy + big->height / 2 - 4, 80, sf->height + 2 },
                       sub, st->state == 3 ? wsdk_color(acc) : quiet);

    cycle_dots = st->completed % 4;
    if (st->completed > 0 && cycle_dots == 0) cycle_dots = 4;
    for (int i = 0; i < 4; i++) {
        tiku_fill_circle(s, r.x + 18 + i * 16, r.y + 174, 4,
                         i < cycle_dots ? wsdk_color(acc) : track);
    }
    snprintf(done_s, sizeof done_s, "%d session%s",
             st->completed, st->completed == 1 ? "" : "s");
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ r.x + 90, r.y + 166, r.w - 102, bf->height },
                    done_s, quiet);

    wsdk_button(s, btn_main,
                st->state == 1 ? "Pause" : st->state == 3 ? "Again" : "Start", 1);
    wsdk_button(s, btn_rst, "Reset", 0);
    wsdk_button(s, btn_plus, "+1m", 0);
}

static int pomo_event(void *state, const tiku_event_t *ev)
{
    pomo_app_t *st = state;
    tiku_rect_t modes[3], btn_main, btn_rst, btn_plus;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;

    pomo_layout((tiku_rect_t){ 0, 0, st->win.w, st->win.h },
                modes, &btn_main, &btn_rst, &btn_plus);
    for (int i = 0; i < 3; i++) {
        if (wsdk_pt_in(modes[i], ev->x, ev->y)) {
            st->mode = i;
            st->state = 0;
            st->tot_sec = pomo_durations[i];
            st->rem_sec = st->tot_sec;
            st->last_us = -1;
            st->acc_us = 0;
            wsdk_redraw(&st->win);
            return 0;
        }
    }
    if (wsdk_pt_in(btn_main, ev->x, ev->y)) {
        if (st->state == 1) {
            st->state = 2;
            st->last_us = -1;
        } else {
            if (st->rem_sec <= 0 || st->state == 3) {
                st->tot_sec = pomo_durations[st->mode];
                st->rem_sec = st->tot_sec;
            }
            st->state = 1;
            st->last_us = -1;
            st->acc_us = 0;
        }
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(btn_rst, ev->x, ev->y)) {
        st->state = 0;
        st->tot_sec = pomo_durations[st->mode];
        st->rem_sec = st->tot_sec;
        st->last_us = -1;
        st->acc_us = 0;
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(btn_plus, ev->x, ev->y)) {
        int next = st->rem_sec + 60;
        if (next > 7200) next = 7200;
        st->rem_sec = next;
        if (st->rem_sec > st->tot_sec) st->tot_sec = st->rem_sec;
        if (st->state == 3) st->state = 2;
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void pomo_tick(void *state, int64_t now_us)
{
    pomo_app_t *st = state;
    if (st->state != 1) {
        st->last_us = -1;
        return;
    }
    if (st->last_us < 0 || now_us < st->last_us) {
        st->last_us = now_us;
        return;
    }
    st->acc_us += now_us - st->last_us;
    st->last_us = now_us;
    if (st->acc_us < 1000000) return;
    int elapsed = 0;
    while (st->acc_us >= 1000000 && elapsed < 3600) {
        st->acc_us -= 1000000;
        elapsed++;
    }
    if (st->acc_us >= 1000000) st->acc_us = 0;
    if (elapsed >= st->rem_sec) {
        st->rem_sec = 0;
        st->state = 3;
        if (st->mode == 0 && st->completed < 999) st->completed++;
    } else {
        st->rem_sec -= elapsed;
    }
    wsdk_redraw(&st->win);
}

static void pomo_stop(void *state)
{
    pomo_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int pomo_start(void **state, const tiku_app_services_t *services)
{
    pomo_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->rem_sec = pomo_durations[0];
    st->tot_sec = pomo_durations[0];
    st->last_us = -1;
    if (wsdk_open(&st->win, services, "Pomodoro", POMO_W, POMO_H, 0,
                  pomo_paint, st) != 0) {
        pomo_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t pomodoro_desc = {
    .id    = "org.tikuos.widget.pomodoro",
    .name  = "Pomodoro",
    .start = pomo_start,
    .stop  = pomo_stop,
    .event = pomo_event,
    .tick  = pomo_tick
};

WSDK_EXPORT_APP(widget_pomodoro_app, pomodoro_desc);
