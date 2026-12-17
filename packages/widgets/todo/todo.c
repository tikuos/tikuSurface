/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * todo.c - standalone loadable Checklist desktop widget (.tsp).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_sdk_util.h"

#define TODO_W          264
#define TODO_H          284
#define TODO_MAX        7
#define TODO_TEXT_MAX   28
#define TODO_STORE_PATH "/data/ts/todo"
#define TODO_POLL_US    500000

typedef struct {
    int  done;
    char text[TODO_TEXT_MAX];
} todo_item_t;

typedef struct {
    wsdk_win_t  win;
    int         count;
    todo_item_t items[TODO_MAX];
    uint32_t    cfg_stamp;
    int64_t     last_poll_us;
} todo_app_t;

static void todo_seed_default(todo_app_t *st)
{
    static const todo_item_t defaults[5] = {
        { 1, "Check board telemetry" },
        { 0, "Review pull requests"  },
        { 1, "Calibrate touch panel" },
        { 0, "Water desk plants"     },
        { 0, "Prepare live demo"     }
    };
    st->count = 5;
    memcpy(st->items, defaults, sizeof defaults);
}

static int todo_parse_spec(todo_app_t *st, const char *spec)
{
    todo_item_t next[TODO_MAX];
    int count = 0;
    const char *p = spec;

    if (!spec) return 0;
    while (*p && count < TODO_MAX) {
        while (*p == ';' || *p == '\n' || *p == '\r' || *p == ' ') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ';' && *p != '\n' && *p != '\r') p++;
        const char *end = p;
        while (end > start && end[-1] == ' ') end--;
        int done = 0;
        if (end - start >= 3 && start[0] == '[' && start[2] == ']') {
            done = (start[1] == 'x' || start[1] == 'X');
            start += 3;
            while (start < end && *start == ' ') start++;
        }
        size_t len = (size_t)(end - start);
        if (len == 0u) continue;
        if (len >= TODO_TEXT_MAX) len = TODO_TEXT_MAX - 1u;
        next[count].done = done;
        memcpy(next[count].text, start, len);
        next[count].text[len] = '\0';
        count++;
    }
    if (count == 0) return 0;
    memcpy(st->items, next, (size_t)count * sizeof next[0]);
    st->count = count;
    return 1;
}

static void todo_save(todo_app_t *st)
{
    char buf[384];
    size_t pos = (size_t)snprintf(buf, sizeof buf, "items=");

    for (int i = 0; i < st->count && pos + 8u < sizeof buf; i++) {
        pos += (size_t)snprintf(buf + pos, sizeof buf - pos, "%s[%c] %s",
                                i ? "; " : "",
                                st->items[i].done ? 'x' : ' ',
                                st->items[i].text);
    }
    if (pos + 2u < sizeof buf) {
        buf[pos++] = '\n';
        buf[pos] = '\0';
    }
    (void)wsdk_write_file(TODO_STORE_PATH, buf, pos);
    st->cfg_stamp = wsdk_file_stamp(TODO_STORE_PATH);
}

static int todo_load(todo_app_t *st)
{
    char val[320];

    st->cfg_stamp = wsdk_file_stamp(TODO_STORE_PATH);
    if (wsdk_kv_read(TODO_STORE_PATH, "items", val, sizeof val) && val[0]) {
        return todo_parse_spec(st, val);
    }
    return 0;
}

static tiku_rect_t todo_row_rect(tiku_rect_t r, int idx)
{
    return (tiku_rect_t){ r.x + 10, r.y + 42 + idx * 29, r.w - 20, 26 };
}

static void todo_footer_rects(tiku_rect_t r, tiku_rect_t *btn_uncheck,
                              tiku_rect_t *btn_clear)
{
    int y = r.y + r.h - 34;
    int bw = (r.w - 26) / 2;

    *btn_uncheck = (tiku_rect_t){ r.x + 10, y, bw, 26 };
    *btn_clear = (tiku_rect_t){ r.x + 16 + bw, y, bw, 26 };
}

static void todo_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    todo_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *pf = tiku_font_plain();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wsdk_card_bg();
    tiku_rgb_t bd = wsdk_border();
    tiku_rgb_t ok_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t track = wsdk_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.30f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t b_uncheck, b_clear;
    tiku_rect_t saved = s->clip;
    int done = 0;
    char hdr[24];

    (void)id;
    for (int i = 0; i < st->count; i++) {
        if (st->items[i].done) done++;
    }
    wsdk_paint_bg(s, r);
    wsdk_text(s, bf, r.x + 12, r.y + 10, "Checklist", TIKU_C_TEXT);
    snprintf(hdr, sizeof hdr, "%d/%d done", done, st->count);
    wsdk_text_right(s, sf,
                    (tiku_rect_t){ r.x + 110, r.y + 11, r.w - 122, sf->height },
                    hdr, done == st->count && st->count > 0
                             ? wsdk_color(ok_c) : quiet);
    wsdk_bar(s, (tiku_rect_t){ r.x + 10, r.y + 30, r.w - 20, 5 },
             st->count > 0 ? (float)done / (float)st->count : 0.0f,
             track, ok_c);

    if (st->count == 0) {
        tiku_text_centered(s, sf,
                           (tiku_rect_t){ r.x + 10, r.y + 80, r.w - 20, 60 },
                           "All clear - edit in Settings", quiet);
    }
    for (int i = 0; i < st->count && i < TODO_MAX; i++) {
        tiku_rect_t row = todo_row_rect(r, i);
        tiku_rect_t cb = { row.x + 6, row.y + 4, 18, 18 };
        tiku_rgb_t ink = st->items[i].done ? quiet : TIKU_C_TEXT;
        int tx = cb.x + cb.w + 8;
        int ty = row.y + (row.h - pf->height) / 2;

        tiku_fill_round(s, row, 5, TIKU_CORNER_ALL, card);
        tiku_frame_round(s, row, 5, TIKU_CORNER_ALL, bd);
        if (st->items[i].done) {
            tiku_rgb_t fill = wsdk_color(ok_c);
            tiku_fill_round(s, cb, 4, TIKU_CORNER_ALL, fill);
            tiku_line(s, cb.x + 4, cb.y + 9, cb.x + 7, cb.y + 13, 2,
                      TIKU_C_SELTEXT);
            tiku_line(s, cb.x + 7, cb.y + 13, cb.x + 14, cb.y + 5, 2,
                      TIKU_C_SELTEXT);
        } else {
            tiku_frame_round(s, cb, 4, TIKU_CORNER_ALL, bd);
        }
        tiku_clip_set(s, wsdk_clip_intersect(saved,
            (tiku_rect_t){ tx, row.y, row.x + row.w - tx - 6, row.h }));
        wsdk_text(s, pf, tx, ty, st->items[i].text, ink);
        if (st->items[i].done) {
            int tw = tiku_text_width(pf, st->items[i].text);
            int max_w = row.x + row.w - tx - 8;
            if (tw > max_w) tw = max_w;
            if (tw > 2) {
                tiku_hline(s, tx, ty + pf->ascent - 4, tw, quiet);
            }
        }
        tiku_clip_set(s, saved);
    }

    todo_footer_rects(r, &b_uncheck, &b_clear);
    wsdk_button(s, b_uncheck, "Uncheck all", 0);
    wsdk_button(s, b_clear, "Clear done", done > 0);
}

static int todo_event(void *state, const tiku_event_t *ev)
{
    todo_app_t *st = state;
    tiku_rect_t r = { 0, 0, st->win.w, st->win.h };
    tiku_rect_t b_uncheck, b_clear;

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type != TIKU_EVENT_POINTER_DOWN || ev->button != 1u) return 0;

    for (int i = 0; i < st->count && i < TODO_MAX; i++) {
        tiku_rect_t row = todo_row_rect(r, i);
        if (wsdk_pt_in(row, ev->x, ev->y)) {
            st->items[i].done = !st->items[i].done;
            todo_save(st);
            wsdk_redraw(&st->win);
            return 0;
        }
    }
    todo_footer_rects(r, &b_uncheck, &b_clear);
    if (wsdk_pt_in(b_uncheck, ev->x, ev->y)) {
        for (int i = 0; i < st->count; i++) st->items[i].done = 0;
        todo_save(st);
        wsdk_redraw(&st->win);
    } else if (wsdk_pt_in(b_clear, ev->x, ev->y)) {
        int keep = 0;
        for (int i = 0; i < st->count; i++) {
            if (!st->items[i].done) {
                if (keep != i) st->items[keep] = st->items[i];
                keep++;
            }
        }
        st->count = keep;
        todo_save(st);
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void todo_tick(void *state, int64_t now_us)
{
    todo_app_t *st = state;
    if (now_us - st->last_poll_us < TODO_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    uint32_t stamp = wsdk_file_stamp(TODO_STORE_PATH);
    if (stamp != st->cfg_stamp) {
        if (todo_load(st)) wsdk_redraw(&st->win);
    }
}

static void todo_stop(void *state)
{
    todo_app_t *st = state;
    if (!st) return;
    wsdk_close(&st->win);
    free(st);
}

static int todo_start(void **state, const tiku_app_services_t *services)
{
    todo_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    todo_seed_default(st);
    (void)todo_load(st);
    if (wsdk_open(&st->win, services, "Checklist", TODO_W, TODO_H, 0,
                  todo_paint, st) != 0) {
        todo_stop(st);
        return -1;
    }
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t todo_desc = {
    .id    = "org.tikuos.widget.todo",
    .name  = "Checklist",
    .start = todo_start,
    .stop  = todo_stop,
    .event = todo_event,
    .tick  = todo_tick
};

WSDK_EXPORT_APP(widget_todo_app, todo_desc);
