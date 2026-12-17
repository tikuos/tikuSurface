/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * timer.c - standalone loadable multi-slot countdown Timers widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define TIMERS_W     276
#define TIMERS_H     268
#define TIMERS_SLOTS 3

typedef struct {
    char    label[16];
    int     dur_sec;
    int     rem_sec;
    int     state; /* 0=idle, 1=running, 2=paused, 3=done */
    int64_t acc_us;
} timer_slot_t;

static const int timer_presets[5] = { 60, 180, 300, 600, 900 };
static const char *const timer_preset_lbl[5] = { "1m", "3m", "5m", "10m", "15m" };

typedef struct {
    wsdk_win_t   win;
    int          selected;
    int64_t      last_us;
    timer_slot_t slots[TIMERS_SLOTS];
} timer_app_t;

static void tmr_slot_rects(tiku_rect_t r, int idx, tiku_rect_t *card,
                           tiku_rect_t *btn_go, tiku_rect_t *btn_rst)
{
    int y = r.y + 34 + idx * 64;
    *card = (tiku_rect_t){ r.x + 10, y, r.w - 20, 58 };
    *btn_rst = (tiku_rect_t){ card->x + card->w - 52, card->y + 10, 46, 28 };
    *btn_go = (tiku_rect_t){ btn_rst->x - 52, card->y + 10, 46, 28 };
}

static tiku_rect_t tmr_preset_rect(tiku_rect_t r, int i)
{
    int pad = 10, gap = 5;
    int pw = (r.w - 2 * pad - 4 * gap) / 5;
    return (tiku_rect_t){ r.x + pad + i * (pw + gap), r.y + r.h - 36, pw, 26 };
}

static void tmr_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    timer_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *mf = wsdk_med_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card_bg = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t track = wsdk_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.32f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    int running = 0, done = 0;
    char hdr[28];

    (void)id;
    for (int i = 0; i < TIMERS_SLOTS; i++) {
        if (st->slots[i].state == 1) running++;
        if (st->slots[i].state == 3) done++;
    }
    wsdk_paint_bg(s, r);
    wsdk_text(s, bf, r.x + 12, r.y + 10, "Timers", TIKU_C_TEXT);
    if (done > 0) snprintf(hdr, sizeof hdr, "%d DONE!", done);
    else if (running > 0) snprintf(hdr, sizeof hdr, "%d running", running);
    else snprintf(hdr, sizeof hdr, "Tap preset");
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ r.x + 90, r.y + 11, r.w - 102, sf->height },
                    hdr, done > 0 ? wsdk_color(TIKU_C_DANGER) : quiet);

    for (int i = 0; i < TIMERS_SLOTS; i++) {
        tiku_rect_t card, bgo, brst;
        timer_slot_t *sl = &st->slots[i];
        tiku_rgb_t accent = sl->state == 3 ? TIKU_C_DANGER
                          : sl->state == 1 ? TIKU_RGB(0x2f, 0xa8, 0x6b)
                                           : TIKU_C_SELECT;
        tiku_rgb_t ring = (i == st->selected) ? wsdk_color(TIKU_C_SELECT) : bd;
        char tbuf[16];
        float frac = sl->dur_sec > 0 ? (float)sl->rem_sec / (float)sl->dur_sec : 0.0f;

        tmr_slot_rects(r, i, &card, &bgo, &brst);
        tiku_fill_round(s, card, 6, TIKU_CORNER_ALL, card_bg);
        tiku_frame_round(s, card, 6, TIKU_CORNER_ALL, ring);
        wsdk_text(s, sf, card.x + 10, card.y + 6, sl->label, quiet);
        if (sl->state == 3) snprintf(tbuf, sizeof tbuf, "DONE!");
        else snprintf(tbuf, sizeof tbuf, "%02d:%02d", sl->rem_sec / 60, sl->rem_sec % 60);
        wsdk_text(s, mf, card.x + 10, card.y + 22, tbuf,
                  sl->state == 3 ? wsdk_color(TIKU_C_DANGER) : TIKU_C_TEXT);
        wsdk_pill(s, bgo, sl->state == 1 ? "||" : "Go",
                  sl->state == 1 || sl->state == 3);
        wsdk_pill(s, brst, "Rst", 0);
        wsdk_bar(s, (tiku_rect_t){ card.x + 8, card.y + card.h - 9, card.w - 16, 4 },
                 sl->state == 3 ? 1.0f : frac, track, accent);
    }

    for (int i = 0; i < 5; i++) {
        tiku_rect_t pr = tmr_preset_rect(r, i);
        wsdk_pill(s, pr, timer_preset_lbl[i],
                  st->slots[st->selected].dur_sec == timer_presets[i]);
    }
}

static int tmr_event(void *state, const tiku_event_t *ev)
{
    timer_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;

    for (int i = 0; i < TIMERS_SLOTS; i++) {
        tiku_rect_t card, bgo, brst;
        tmr_slot_rects(r, i, &card, &bgo, &brst);
        if (wsdk_pt_in(bgo, ev->x, ev->y)) {
            timer_slot_t *sl = &st->slots[i];
            st->selected = i;
            if (sl->state == 1) {
                sl->state = 2;
            } else {
                if (sl->rem_sec <= 0 || sl->state == 3) sl->rem_sec = sl->dur_sec;
                sl->state = 1;
                sl->acc_us = 0;
                st->last_us = -1;
            }
            wsdk_redraw(&st->win);
            return 0;
        }
        if (wsdk_pt_in(brst, ev->x, ev->y)) {
            st->selected = i;
            st->slots[i].state = 0;
            st->slots[i].rem_sec = st->slots[i].dur_sec;
            st->slots[i].acc_us = 0;
            wsdk_redraw(&st->win);
            return 0;
        }
        if (wsdk_pt_in(card, ev->x, ev->y)) {
            st->selected = i;
            wsdk_redraw(&st->win);
            return 0;
        }
    }
    for (int i = 0; i < 5; i++) {
        if (wsdk_pt_in(tmr_preset_rect(r, i), ev->x, ev->y)) {
            timer_slot_t *sl = &st->slots[st->selected];
            sl->dur_sec = timer_presets[i];
            sl->rem_sec = timer_presets[i];
            sl->state = 0;
            sl->acc_us = 0;
            wsdk_redraw(&st->win);
            return 0;
        }
    }
    return 0;
}

static void tmr_tick(void *state, int64_t now_us)
{
    timer_app_t *st = state;
    int any = 0, changed = 0;
    for (int i = 0; i < TIMERS_SLOTS; i++) {
        if (st->slots[i].state == 1) any = 1;
    }
    if (!any) { st->last_us = -1; return; }
    if (st->last_us < 0 || now_us < st->last_us) { st->last_us = now_us; return; }
    int64_t dt = now_us - st->last_us;
    st->last_us = now_us;
    for (int i = 0; i < TIMERS_SLOTS; i++) {
        timer_slot_t *sl = &st->slots[i];
        if (sl->state != 1) continue;
        sl->acc_us += dt;
        if (sl->acc_us < 1000000) continue;
        int sec = 0;
        while (sl->acc_us >= 1000000 && sec < 3600) {
            sl->acc_us -= 1000000;
            sec++;
        }
        if (sl->acc_us >= 1000000) sl->acc_us = 0;
        if (sec >= sl->rem_sec) { sl->rem_sec = 0; sl->state = 3; }
        else sl->rem_sec -= sec;
        changed = 1;
    }
    if (changed) wsdk_redraw(&st->win);
}

static void tmr_stop(void *state)
{
    timer_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int tmr_start(void **state, const tiku_app_services_t *services)
{
    static const timer_slot_t def[TIMERS_SLOTS] = {
        { "Tea",   180, 180, 0, 0 },
        { "Break", 300, 300, 0, 0 },
        { "Bench", 600, 600, 0, 0 }
    };
    timer_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    st->last_us = -1;
    memcpy(st->slots, def, sizeof def);
    if (wsdk_open(&st->win, services, "Timers", TIMERS_W, TIMERS_H, 0,
                  tmr_paint, st) != 0) {
        tmr_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t timer_desc = {
    .id    = "org.tikuos.widget.timer",
    .name  = "Timers",
    .start = tmr_start,
    .stop  = tmr_stop,
    .event = tmr_event,
    .tick  = tmr_tick
};

WSDK_EXPORT_APP(widget_timer_app, timer_desc);
