/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * counter.c - standalone loadable Tally & Habit Counter desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define CNT_W          276
#define CNT_H          254
#define CNT_SLOTS      4
#define CNT_STORE_PATH "/data/ts/counter"
#define CNT_POLL_US    500000

typedef struct {
    char name[16];
    int  value;
    int  goal;
} cnt_slot_t;

static const int cnt_steps[3] = { 1, 5, 10 };

typedef struct {
    wsdk_win_t win;
    int        active;
    int        step_idx;
    cnt_slot_t slots[CNT_SLOTS];
    uint32_t   cfg_stamp;
    int64_t    last_poll_us;
} counter_app_t;

static void cnt_seed_default(counter_app_t *st)
{
    static const cnt_slot_t defaults[CNT_SLOTS] = {
        { "Water",   5,  8 },
        { "Coffee",  2,  3 },
        { "Breaks",  3,  6 },
        { "Builds", 12, 20 }
    };
    memcpy(st->slots, defaults, sizeof defaults);
}

static int cnt_parse_tok(const char *s, size_t n, cnt_slot_t *out)
{
    const char *c1 = memchr(s, ':', n);
    const char *end = s + n;
    const char *c2;
    size_t nlen;
    int sign = 1, val = 0, goal = 0;

    if (!c1) return 0;
    nlen = (size_t)(c1 - s);
    if (nlen == 0u || nlen >= sizeof out->name) return 0;
    c2 = memchr(c1 + 1, ':', (size_t)(end - (c1 + 1)));
    if (!c2 || c2 == c1 + 1 || c2 + 1 >= end) return 0;
    const char *p = c1 + 1;
    if (*p == '-') { sign = -1; p++; }
    if (p >= c2) return 0;
    while (p < c2) {
        if (!isdigit((unsigned char)*p)) return 0;
        val = val * 10 + (*p++ - '0');
        if (val > 99999) return 0;
    }
    val *= sign;
    if (val < -9999) return 0;
    p = c2 + 1;
    while (p < end) {
        if (!isdigit((unsigned char)*p)) return 0;
        goal = goal * 10 + (*p++ - '0');
        if (goal > 99999) return 0;
    }
    if (out) {
        memcpy(out->name, s, nlen);
        out->name[nlen] = '\0';
        out->value = val;
        out->goal = goal;
    }
    return 1;
}

static int cnt_parse_spec(counter_app_t *st, const char *spec)
{
    cnt_slot_t parsed[CNT_SLOTS];
    int count = 0;
    const char *p = spec;

    if (!spec) return 0;
    memcpy(parsed, st->slots, sizeof parsed);
    while (*p && count < CNT_SLOTS) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ') p++;
        if (!cnt_parse_tok(tok, (size_t)(p - tok), &parsed[count])) return 0;
        count++;
    }
    if (count == 0) return 0;
    memcpy(st->slots, parsed, sizeof st->slots);
    return 1;
}

static void cnt_save(counter_app_t *st)
{
    char buf[256];
    size_t pos = (size_t)snprintf(buf, sizeof buf, "slots=");

    for (int i = 0; i < CNT_SLOTS && pos + 24u < sizeof buf; i++) {
        pos += (size_t)snprintf(buf + pos, sizeof buf - pos, "%s%s:%d:%d",
                                i ? " " : "",
                                st->slots[i].name, st->slots[i].value,
                                st->slots[i].goal);
    }
    if (pos + 2u < sizeof buf) {
        buf[pos++] = '\n';
        buf[pos] = '\0';
    }
    (void)wsdk_write_file(CNT_STORE_PATH, buf, pos);
    st->cfg_stamp = wsdk_file_stamp(CNT_STORE_PATH);
}

static int cnt_load(counter_app_t *st)
{
    char val[224];

    st->cfg_stamp = wsdk_file_stamp(CNT_STORE_PATH);
    if (wsdk_kv_read(CNT_STORE_PATH, "slots", val, sizeof val) && val[0]) {
        return cnt_parse_spec(st, val);
    }
    return 0;
}

static void cnt_layout(tiku_rect_t r, tiku_rect_t tabs[4],
                       tiku_rect_t *b_minus, tiku_rect_t *b_plus,
                       tiku_rect_t steps[3], tiku_rect_t *b_rst)
{
    int pad = 10, gap = 5;
    int tw = (r.w - 2 * pad - 3 * gap) / 4;
    int by = r.y + 150;
    int sy = r.y + r.h - 34;

    for (int i = 0; i < 4; i++) {
        tabs[i] = (tiku_rect_t){ r.x + pad + i * (tw + gap), r.y + 8, tw, 26 };
    }
    *b_minus = (tiku_rect_t){ r.x + pad, by, 76, 46 };
    *b_plus = (tiku_rect_t){ b_minus->x + 76 + 8, by, r.w - 2 * pad - 84, 46 };
    for (int i = 0; i < 3; i++) {
        steps[i] = (tiku_rect_t){ r.x + pad + i * 48, sy, 44, 26 };
    }
    *b_rst = (tiku_rect_t){ r.x + r.w - pad - 64, sy, 64, 26 };
}

static void cnt_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    counter_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wsdk_big_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t ok_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t track = wsdk_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.30f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    cnt_slot_t *sl = &st->slots[st->active];
    int reached = sl->goal > 0 && sl->value >= sl->goal;
    tiku_rgb_t accent = reached ? ok_c : TIKU_C_SELECT;
    tiku_rect_t tabs[4], b_minus, b_plus, steps[3], b_rst;
    tiku_rect_t hero = { r.x + 10, r.y + 38, r.w - 20, 104 };
    char val_s[16], goal_s[28], step_lbl[8], plus_lbl[12];
    float frac = sl->goal > 0 ? (float)sl->value / (float)sl->goal : 0.0f;

    (void)id;
    wsdk_paint_bg(s, r);
    cnt_layout(r, tabs, &b_minus, &b_plus, steps, &b_rst);

    for (int i = 0; i < 4; i++) {
        wsdk_pill(s, tabs[i], st->slots[i].name, i == st->active);
    }

    tiku_fill_round(s, hero, 8, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, hero, 8, TIKU_CORNER_ALL, bd);
    wsdk_text(s, bf, hero.x + 12, hero.y + 10, sl->name, TIKU_C_TEXT);
    if (sl->goal > 0) {
        if (reached) {
            snprintf(goal_s, sizeof goal_s, "Goal %d reached!", sl->goal);
        } else {
            snprintf(goal_s, sizeof goal_s, "Goal %d", sl->goal);
        }
    } else {
        snprintf(goal_s, sizeof goal_s, "No goal");
    }
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ hero.x + 80, hero.y + 11, hero.w - 92, sf->height },
                    goal_s, reached ? wsdk_color(ok_c) : quiet);

    snprintf(val_s, sizeof val_s, "%d", sl->value);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ hero.x, hero.y + 32, hero.w, 46 },
                       val_s, TIKU_C_TEXT);

    if (sl->goal > 0) {
        wsdk_bar(s, (tiku_rect_t){ hero.x + 12, hero.y + hero.h - 20,
                                   hero.w - 24, 8 },
                 frac, track, accent);
    }

    snprintf(step_lbl, sizeof step_lbl, "-%d", cnt_steps[st->step_idx]);
    snprintf(plus_lbl, sizeof plus_lbl, "+%d", cnt_steps[st->step_idx]);
    wsdk_button(s, b_minus, step_lbl, 0);
    wsdk_button(s, b_plus, plus_lbl, 1);

    for (int i = 0; i < 3; i++) {
        char st_lbl[8];
        snprintf(st_lbl, sizeof st_lbl, "+%d", cnt_steps[i]);
        wsdk_pill(s, steps[i], st_lbl, i == st->step_idx);
    }
    wsdk_pill(s, b_rst, "Reset", 0);
}

static int cnt_event(void *state, const tiku_event_t *ev)
{
    counter_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t tabs[4], b_minus, b_plus, steps[3], b_rst;
    int delta = cnt_steps[st->step_idx];

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;
    cnt_layout(r, tabs, &b_minus, &b_plus, steps, &b_rst);

    for (int i = 0; i < 4; i++) {
        if (wsdk_pt_in(tabs[i], ev->x, ev->y)) {
            st->active = i;
            wsdk_redraw(&st->win);
            return 0;
        }
    }
    if (wsdk_pt_in(b_plus, ev->x, ev->y)) {
        int next = st->slots[st->active].value + delta;
        if (next > 99999) next = 99999;
        st->slots[st->active].value = next;
        cnt_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_minus, ev->x, ev->y)) {
        int next = st->slots[st->active].value - delta;
        if (next < -9999) next = -9999;
        st->slots[st->active].value = next;
        cnt_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_rst, ev->x, ev->y)) {
        st->slots[st->active].value = 0;
        cnt_save(st);
        wsdk_redraw(&st->win);
    } else {
        for (int i = 0; i < 3; i++) {
            if (wsdk_pt_in(steps[i], ev->x, ev->y)) {
                st->step_idx = i;
                wsdk_redraw(&st->win);
                break;
            }
        }
    }
    return 0;
}

static void cnt_tick(void *state, int64_t now_us)
{
    counter_app_t *st = state;
    if (now_us - st->last_poll_us < CNT_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    uint32_t stamp = wsdk_file_stamp(CNT_STORE_PATH);
    if (stamp != st->cfg_stamp) {
        if (cnt_load(st)) wsdk_redraw(&st->win);
    }
}

static void cnt_stop(void *state)
{
    counter_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int cnt_start(void **state, const tiku_app_services_t *services)
{
    counter_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    cnt_seed_default(st);
    (void)cnt_load(st);
    if (wsdk_open(&st->win, services, "Tally", CNT_W, CNT_H, 0,
                  cnt_paint, st) != 0) {
        cnt_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t counter_desc = {
    .id    = "org.tikuos.widget.counter",
    .name  = "Tally",
    .start = cnt_start,
    .stop  = cnt_stop,
    .event = cnt_event,
    .tick  = cnt_tick
};

WSDK_EXPORT_APP(widget_counter_app, counter_desc);
