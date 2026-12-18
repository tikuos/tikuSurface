/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_desk.c - Checklist, counter and sketchpad
 *
 * Handles task selection, tally changes and drawing with the pointer in the
 * three desktop widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_more.h"
#include "widgets_util.h"
#include <ctype.h>
#include <stdio.h>

static tiku_workspace_t *desk_ws;

/*---------------------------------------------------------------------------*/
/* CHECKLIST / TO-DO                                                         */
/*---------------------------------------------------------------------------*/

#define TODO_W        264
#define TODO_H        284
#define TODO_MAX      7
#define TODO_TEXT_MAX 28

typedef struct {
    int  done;
    char text[TODO_TEXT_MAX];
} todo_item_t;

static tiku_window_t *todo_win;
static int *todo_dirty;
static wmore_drag_t todo_drag;
static int todo_count = 5;
static todo_item_t todo_items[TODO_MAX] = {
    { 1, "Check board telemetry" },
    { 0, "Review pull requests"  },
    { 1, "Calibrate touch panel" },
    { 0, "Water desk plants"     },
    { 0, "Prepare live demo"     }
};

/** @brief Return the drawing and touch bounds for one task. */
static tiku_rect_t todo_row_rect(tiku_rect_t r, int idx)
{
    return (tiku_rect_t){ r.x + 10, r.y + 42 + idx * 29, r.w - 20, 26 };
}

/** @brief Place the controls for unchecking and removing completed tasks. */
static void todo_footer_rects(tiku_rect_t r, tiku_rect_t *btn_uncheck,
                              tiku_rect_t *btn_clear)
{
    int y = r.y + r.h - 34;
    int bw = (r.w - 26) / 2;

    *btn_uncheck = (tiku_rect_t){ r.x + 10, y, bw, 26 };
    *btn_clear = (tiku_rect_t){ r.x + 16 + bw, y, bw, 26 };
}

/** @brief Draw the tasks with completed items crossed out. */
static void todo_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                       void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *pf = tiku_font_plain();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t ok_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t track = wmore_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.30f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rect_t b_uncheck, b_clear;
    int done = 0;
    char hdr[24];

    (void)w;
    (void)ctx;
    for (int i = 0; i < todo_count; i++) {
        if (todo_items[i].done) done++;
    }
    wmore_paint_bg(s, r);
    wmore_text(s, bf, r.x + 12, r.y + 10, "Checklist", TIKU_C_TEXT);
    snprintf(hdr, sizeof hdr, "%d/%d done", done, todo_count);
    wmore_text_right(s, sf,
                    (tiku_rect_t){ r.x + 110, r.y + 11, r.w - 122, sf->height },
                    hdr, done == todo_count && todo_count > 0
                             ? wmore_color(ok_c) : quiet);
    wmore_bar(s, (tiku_rect_t){ r.x + 10, r.y + 30, r.w - 20, 5 },
              todo_count > 0 ? (float)done / (float)todo_count : 0.0f,
              track, ok_c);

    if (todo_count == 0) {
        tiku_text_centered(s, sf,
                           (tiku_rect_t){ r.x + 10, r.y + 80, r.w - 20, 60 },
                           "All clear - add via VFS", quiet);
    }
    for (int i = 0; i < todo_count && i < TODO_MAX; i++) {
        tiku_rect_t row = todo_row_rect(r, i);
        tiku_rect_t cb = { row.x + 6, row.y + 4, 18, 18 };
        tiku_rgb_t ink = todo_items[i].done ? quiet : TIKU_C_TEXT;
        int tx = cb.x + cb.w + 8;
        int ty = row.y + (row.h - pf->height) / 2;

        tiku_fill_round(s, row, 5, TIKU_CORNER_ALL, card);
        tiku_frame_round(s, row, 5, TIKU_CORNER_ALL, bd);
        if (todo_items[i].done) {
            tiku_rgb_t fill = wmore_color(ok_c);
            tiku_fill_round(s, cb, 4, TIKU_CORNER_ALL, fill);
            wmore_line(s, cb.x + 4, cb.y + 9, cb.x + 7, cb.y + 13, 2,
                       TIKU_C_SELTEXT);
            wmore_line(s, cb.x + 7, cb.y + 13, cb.x + 14, cb.y + 5, 2,
                       TIKU_C_SELTEXT);
        } else {
            tiku_frame_round(s, cb, 4, TIKU_CORNER_ALL, bd);
        }
        tiku_clip_set(s, (tiku_rect_t){ tx, row.y, row.x + row.w - tx - 6, row.h });
        wmore_text(s, pf, tx, ty, todo_items[i].text, ink);
        if (todo_items[i].done) {
            int tw = tiku_text_width(pf, todo_items[i].text);
            int max_w = row.x + row.w - tx - 8;
            if (tw > max_w) tw = max_w;
            if (tw > 2) {
                tiku_hline(s, tx, ty + pf->ascent - 4, tw, quiet);
            }
        }
        tiku_clip_reset(s);
    }

    todo_footer_rects(r, &b_uncheck, &b_clear);
    wmore_button(s, b_uncheck, "Uncheck all", 0, TIKU_C_SELECT);
    wmore_button(s, b_clear, "Clear done", done > 0, TIKU_C_SELECT);
}

/** @brief Toggle a task, uncheck the list or remove completed entries. */
static int todo_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t b_uncheck, b_clear;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(desk_ws, &todo_drag, w, ev, todo_dirty)) return 0;

    for (int i = 0; i < todo_count && i < TODO_MAX; i++) {
        tiku_rect_t row = todo_row_rect(r, i);
        if (wmore_pt_in(row, todo_drag.start_x, todo_drag.start_y) &&
            wmore_pt_in(row, ev->x, ev->y)) {
            todo_items[i].done = !todo_items[i].done;
            wmore_redraw(todo_win, todo_dirty);
            return 0;
        }
    }
    todo_footer_rects(r, &b_uncheck, &b_clear);
    if (wmore_pt_in(b_uncheck, todo_drag.start_x, todo_drag.start_y) &&
        wmore_pt_in(b_uncheck, ev->x, ev->y)) {
        for (int i = 0; i < todo_count; i++) todo_items[i].done = 0;
        wmore_redraw(todo_win, todo_dirty);
    } else if (wmore_pt_in(b_clear, todo_drag.start_x, todo_drag.start_y) &&
               wmore_pt_in(b_clear, ev->x, ev->y)) {
        surface_todo_widget_clear_done();
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void todo_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(desk_ws, &todo_drag, w);
    todo_win = NULL;
}

tiku_window_t *surface_todo_widget_open(tiku_workspace_t *workspace,
                                        tiku_rect_t area, int *dirty,
                                        const char *path)
{
    (void)path;
    desk_ws = workspace;
    todo_dirty = dirty;
    if (!todo_win || !todo_win->open) {
        todo_win = wmore_open_win(workspace, "Checklist",
                                  wmore_place(area, TODO_W, TODO_H, 4),
                                  todo_paint, todo_event, todo_destroy);
        if (!todo_win) return NULL;
    }
    tiku_workspace_activate(workspace, todo_win);
    if (dirty) *dirty = 1;
    return todo_win;
}

void surface_todo_widget_tick(int64_t now) { (void)now; }

void surface_todo_widget_status(surface_todo_status_t *out)
{
    size_t pos = 0u;

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = todo_win != NULL && todo_win->open;
    out->count = todo_count;
    for (int i = 0; i < todo_count; i++) {
        if (todo_items[i].done) out->done_count++;
        pos += (size_t)snprintf(out->items + pos, sizeof out->items - pos,
                                "%s[%c] %s", i ? "; " : "",
                                todo_items[i].done ? 'x' : ' ',
                                todo_items[i].text);
    }
}

int surface_todo_widget_set_items(const char *spec)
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
    memcpy(todo_items, next, (size_t)count * sizeof next[0]);
    todo_count = count;
    wmore_redraw(todo_win, todo_dirty);
    return 1;
}

int surface_todo_widget_add(const char *text)
{
    size_t len;

    if (!text || !text[0] || todo_count >= TODO_MAX) return 0;
    len = strlen(text);
    if (len >= TODO_TEXT_MAX) len = TODO_TEXT_MAX - 1u;
    todo_items[todo_count].done = 0;
    memcpy(todo_items[todo_count].text, text, len);
    todo_items[todo_count].text[len] = '\0';
    todo_count++;
    wmore_redraw(todo_win, todo_dirty);
    return 1;
}

int surface_todo_widget_toggle(int idx)
{
    if (idx < 1 || idx > todo_count) return 0;
    todo_items[idx - 1].done = !todo_items[idx - 1].done;
    wmore_redraw(todo_win, todo_dirty);
    return 1;
}

void surface_todo_widget_clear_done(void)
{
    int keep = 0;

    for (int i = 0; i < todo_count; i++) {
        if (!todo_items[i].done) {
            if (keep != i) todo_items[keep] = todo_items[i];
            keep++;
        }
    }
    todo_count = keep;
    wmore_redraw(todo_win, todo_dirty);
}

void surface_todo_widget_close(void)
{
    if (todo_win && todo_win->open && desk_ws) {
        tiku_workspace_close(desk_ws, todo_win);
        if (todo_dirty) *todo_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* TALLY AND HABIT COUNTER                                                   */
/*---------------------------------------------------------------------------*/

#define CNT_W     276
#define CNT_H     254
#define CNT_SLOTS 4

typedef struct {
    char name[16];
    int  value;
    int  goal;
} cnt_slot_t;

static const int cnt_steps[3] = { 1, 5, 10 };

static tiku_window_t *cnt_win;
static int *cnt_dirty;
static wmore_drag_t cnt_drag;
static int cnt_active;
static int cnt_step_idx;
static cnt_slot_t cnt_slots[CNT_SLOTS] = {
    { "Water",   5,  8 },
    { "Coffee",  2,  3 },
    { "Breaks",  3,  6 },
    { "Builds", 12, 20 }
};

/** @brief Place the tabs, tally and step controls for drawing and hit tests. */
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

/** @brief Draw the active tally, its goal and the selected increment. */
static void cnt_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                      void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *big = wmore_big_font();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t card = wmore_card_bg();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t ok_c = TIKU_RGB(0x2f, 0xa8, 0x6b);
    tiku_rgb_t track = wmore_is_dark()
                           ? tiku_tint(TIKU_C_PANEL, 1.30f)
                           : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    cnt_slot_t *sl = &cnt_slots[cnt_active];
    int reached = sl->goal > 0 && sl->value >= sl->goal;
    tiku_rgb_t accent = reached ? ok_c : TIKU_C_SELECT;
    tiku_rect_t tabs[4], b_minus, b_plus, steps[3], b_rst;
    tiku_rect_t hero = { r.x + 10, r.y + 38, r.w - 20, 104 };
    char val_s[16], goal_s[28], step_lbl[8], plus_lbl[12];
    float frac = sl->goal > 0 ? (float)sl->value / (float)sl->goal : 0.0f;

    (void)w;
    (void)ctx;
    wmore_paint_bg(s, r);
    cnt_layout(r, tabs, &b_minus, &b_plus, steps, &b_rst);

    for (int i = 0; i < 4; i++) {
        wmore_pill(s, tabs[i], cnt_slots[i].name, i == cnt_active, accent);
    }

    tiku_fill_round(s, hero, 8, TIKU_CORNER_ALL, card);
    tiku_frame_round(s, hero, 8, TIKU_CORNER_ALL, bd);
    wmore_text(s, bf, hero.x + 12, hero.y + 10, sl->name, TIKU_C_TEXT);
    if (sl->goal > 0) {
        if (reached) {
            snprintf(goal_s, sizeof goal_s, "Goal %d reached!", sl->goal);
        } else {
            snprintf(goal_s, sizeof goal_s, "Goal %d", sl->goal);
        }
    } else {
        snprintf(goal_s, sizeof goal_s, "No goal");
    }
    wmore_text_right(s, sf,
                    (tiku_rect_t){ hero.x + 80, hero.y + 11, hero.w - 92, sf->height },
                    goal_s, reached ? wmore_color(ok_c) : quiet);

    snprintf(val_s, sizeof val_s, "%d", sl->value);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ hero.x, hero.y + 32, hero.w, 46 },
                       val_s, TIKU_C_TEXT);

    if (sl->goal > 0) {
        wmore_bar(s, (tiku_rect_t){ hero.x + 12, hero.y + hero.h - 20,
                                    hero.w - 24, 8 },
                  frac, track, accent);
    }

    snprintf(step_lbl, sizeof step_lbl, "-%d", cnt_steps[cnt_step_idx]);
    snprintf(plus_lbl, sizeof plus_lbl, "+%d", cnt_steps[cnt_step_idx]);
    wmore_button(s, b_minus, step_lbl, 0, accent);
    wmore_button(s, b_plus, plus_lbl, 1, accent);

    for (int i = 0; i < 3; i++) {
        char st[8];
        snprintf(st, sizeof st, "+%d", cnt_steps[i]);
        wmore_pill(s, steps[i], st, i == cnt_step_idx, TIKU_C_SELECT);
    }
    wmore_pill(s, b_rst, "Reset", 0, TIKU_C_SELECT);
}

/** @brief Select a tally or step and store changes to the count. */
static int cnt_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t tabs[4], b_minus, b_plus, steps[3], b_rst;
    int delta = cnt_steps[cnt_step_idx];

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    if (!wmore_drag_step(desk_ws, &cnt_drag, w, ev, cnt_dirty)) return 0;
    cnt_layout(r, tabs, &b_minus, &b_plus, steps, &b_rst);

    for (int i = 0; i < 4; i++) {
        if (wmore_pt_in(tabs[i], cnt_drag.start_x, cnt_drag.start_y) &&
            wmore_pt_in(tabs[i], ev->x, ev->y)) {
            cnt_active = i;
            wmore_redraw(cnt_win, cnt_dirty);
            return 0;
        }
    }
    if (wmore_pt_in(b_plus, cnt_drag.start_x, cnt_drag.start_y) &&
        wmore_pt_in(b_plus, ev->x, ev->y)) {
        int next = cnt_slots[cnt_active].value + delta;
        if (next > 99999) next = 99999;
        cnt_slots[cnt_active].value = next;
        wmore_redraw(cnt_win, cnt_dirty);
    } else if (wmore_pt_in(b_minus, cnt_drag.start_x, cnt_drag.start_y) &&
               wmore_pt_in(b_minus, ev->x, ev->y)) {
        int next = cnt_slots[cnt_active].value - delta;
        if (next < -9999) next = -9999;
        cnt_slots[cnt_active].value = next;
        wmore_redraw(cnt_win, cnt_dirty);
    } else if (wmore_pt_in(b_rst, cnt_drag.start_x, cnt_drag.start_y) &&
               wmore_pt_in(b_rst, ev->x, ev->y)) {
        cnt_slots[cnt_active].value = 0;
        wmore_redraw(cnt_win, cnt_dirty);
    } else {
        for (int i = 0; i < 3; i++) {
            if (wmore_pt_in(steps[i], cnt_drag.start_x, cnt_drag.start_y) &&
                wmore_pt_in(steps[i], ev->x, ev->y)) {
                cnt_step_idx = i;
                wmore_redraw(cnt_win, cnt_dirty);
                break;
            }
        }
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void cnt_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(desk_ws, &cnt_drag, w);
    cnt_win = NULL;
}

tiku_window_t *surface_counter_widget_open(tiku_workspace_t *workspace,
                                           tiku_rect_t area, int *dirty,
                                           const char *path)
{
    (void)path;
    desk_ws = workspace;
    cnt_dirty = dirty;
    if (!cnt_win || !cnt_win->open) {
        cnt_win = wmore_open_win(workspace, "Tally",
                                 wmore_place(area, CNT_W, CNT_H, 5),
                                 cnt_paint, cnt_event, cnt_destroy);
        if (!cnt_win) return NULL;
    }
    tiku_workspace_activate(workspace, cnt_win);
    if (dirty) *dirty = 1;
    return cnt_win;
}

void surface_counter_widget_tick(int64_t now) { (void)now; }

void surface_counter_widget_status(surface_counter_status_t *out)
{
    size_t pos = 0u;

    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = cnt_win != NULL && cnt_win->open;
    out->active = cnt_active + 1;
    out->step = cnt_steps[cnt_step_idx];
    out->value = cnt_slots[cnt_active].value;
    out->goal = cnt_slots[cnt_active].goal;
    snprintf(out->name, sizeof out->name, "%s", cnt_slots[cnt_active].name);
    for (int i = 0; i < CNT_SLOTS; i++) {
        pos += (size_t)snprintf(out->slots + pos, sizeof out->slots - pos,
                                "%s%s:%d:%d", i ? " " : "",
                                cnt_slots[i].name, cnt_slots[i].value,
                                cnt_slots[i].goal);
    }
}

/** @brief Decode one counter name, value and goal from a settings token. */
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

int surface_counter_validate_slots(const char *raw, size_t len)
{
    int count = 0;
    const char *p = raw, *end = raw + len;

    if (!raw || len == 0u) return 0;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ') p++;
        if (count >= CNT_SLOTS || !cnt_parse_tok(tok, (size_t)(p - tok), NULL)) {
            return 0;
        }
        count++;
    }
    return count > 0;
}

void surface_counter_widget_set_active(int slot1)
{
    if (slot1 < 1 || slot1 > CNT_SLOTS) return;
    cnt_active = slot1 - 1;
    wmore_redraw(cnt_win, cnt_dirty);
}

void surface_counter_widget_set_value(int value)
{
    if (value < -9999) value = -9999;
    if (value > 99999) value = 99999;
    cnt_slots[cnt_active].value = value;
    wmore_redraw(cnt_win, cnt_dirty);
}

void surface_counter_widget_set_goal(int goal)
{
    if (goal < 0) goal = 0;
    if (goal > 99999) goal = 99999;
    cnt_slots[cnt_active].goal = goal;
    wmore_redraw(cnt_win, cnt_dirty);
}

int surface_counter_widget_set_slots(const char *spec)
{
    cnt_slot_t parsed[CNT_SLOTS];
    int count = 0;
    const char *p = spec;

    if (!spec || !surface_counter_validate_slots(spec, strlen(spec))) return 0;
    memcpy(parsed, cnt_slots, sizeof parsed);
    while (*p && count < CNT_SLOTS) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ') p++;
        if (!cnt_parse_tok(tok, (size_t)(p - tok), &parsed[count])) return 0;
        count++;
    }
    memcpy(cnt_slots, parsed, sizeof cnt_slots);
    wmore_redraw(cnt_win, cnt_dirty);
    return 1;
}

void surface_counter_widget_close(void)
{
    if (cnt_win && cnt_win->open && desk_ws) {
        tiku_workspace_close(desk_ws, cnt_win);
        if (cnt_dirty) *cnt_dirty = 1;
    }
}

/*---------------------------------------------------------------------------*/
/* TOUCH SKETCHPAD                                                           */
/*---------------------------------------------------------------------------*/

#define SKETCH_W       292
#define SKETCH_H       254
#define SKETCH_CW      272
#define SKETCH_CH      200
#define SKETCH_COLORS  6

/* Compact 4-bit indexed canvas (two pixels per byte = 27.2 KiB static BSS). */
static uint8_t sketch_buf[(SKETCH_CW * SKETCH_CH) / 2];
static tiku_window_t *sketch_win;
static int *sketch_dirty;
static wmore_drag_t sketch_drag;
static int sketch_color;        /* 0=ink, 1=blue, 2=red, 3=green, 4=amber, 5=eraser */
static int sketch_brush = 1;    /* 1=thin (r=1), 2=thick (r=3) */
static uint32_t sketch_strokes;
static int sketch_drawing;
static int sketch_prev_x;
static int sketch_prev_y;

/** @brief Select the canvas background for the current theme. */
static tiku_rgb_t sketch_paper_color(void)
{
    if (tiku_theme_achromatic()) return TIKU_RGB(0xf4, 0xf4, 0xf4);
    return wmore_is_dark()
               ? TIKU_RGB(0x1b, 0x20, 0x28)
               : TIKU_RGB(0xfc, 0xfb, 0xf6);
}

/** @brief Resolve a pen or eraser selection to a drawing colour. */
static tiku_rgb_t sketch_palette(int idx)
{
    tiku_rgb_t c;

    switch (idx) {
    case 0:  c = wmore_is_dark() ? TIKU_RGB(0xf0, 0xf2, 0xf5) : TIKU_RGB(0x1c, 0x1f, 0x24); break;
    case 1:  c = TIKU_RGB(0x28, 0x76, 0xd8); break;
    case 2:  c = TIKU_RGB(0xd9, 0x43, 0x3d); break;
    case 3:  c = TIKU_RGB(0x28, 0x9e, 0x61); break;
    case 4:  c = TIKU_RGB(0xe8, 0x9a, 0x1e); break;
    default: return sketch_paper_color();
    }
    return wmore_color(c);
}

/** @brief Store a pen mark within the canvas bounds. */
static void sketch_set_px(int x, int y, uint8_t code)
{
    if (x < 0 || y < 0 || x >= SKETCH_CW || y >= SKETCH_CH) return;
    int pos = y * SKETCH_CW + x;
    uint8_t *slot = &sketch_buf[pos >> 1];
    if (pos & 1) {
        *slot = (uint8_t)((*slot & 0x0fu) | ((code & 0x0fu) << 4));
    } else {
        *slot = (uint8_t)((*slot & 0xf0u) | (code & 0x0fu));
    }
}

/** @brief Read the stored mark at a canvas position. */
static uint8_t sketch_get_px(int x, int y)
{
    int pos = y * SKETCH_CW + x;
    uint8_t v = sketch_buf[pos >> 1];
    return (uint8_t)((pos & 1) ? (v >> 4) : (v & 0x0fu));
}

/** @brief Apply the current brush around one canvas point. */
static void sketch_stamp(int cx, int cy, int rad, uint8_t code)
{
    int r2 = rad * rad;

    for (int dy = -rad; dy <= rad; dy++) {
        for (int dx = -rad; dx <= rad; dx++) {
            if (dx * dx + dy * dy <= r2) {
                sketch_set_px(cx + dx, cy + dy, code);
            }
        }
    }
}

/** @brief Join successive pointer samples with overlapping brush marks. */
static void sketch_stroke(int x0, int y0, int x1, int y1)
{
    uint8_t code = (sketch_color == 5) ? 0u : (uint8_t)(sketch_color + 1);
    int rad = (sketch_color == 5) ? 5 : (sketch_brush == 2 ? 3 : 1);
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        sketch_stamp(x0, y0, rad, code);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/** @brief Place the drawing area and tool controls. */
static void sketch_layout(tiku_rect_t r, tiku_rect_t swatches[SKETCH_COLORS],
                          tiku_rect_t *b_brush, tiku_rect_t *b_clear,
                          tiku_rect_t *canvas)
{
    for (int i = 0; i < SKETCH_COLORS; i++) {
        swatches[i] = (tiku_rect_t){ r.x + 10 + i * 26, r.y + 8, 22, 22 };
    }
    *b_clear = (tiku_rect_t){ r.x + r.w - 54, r.y + 6, 44, 26 };
    *b_brush = (tiku_rect_t){ b_clear->x - 52, r.y + 6, 46, 26 };
    *canvas = (tiku_rect_t){ r.x + (r.w - SKETCH_CW) / 2, r.y + 38,
                             SKETCH_CW, SKETCH_CH };
}

/** @brief Render the stored canvas and highlight the current tools. */
static void sketch_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                         void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    tiku_rgb_t paper = sketch_paper_color();
    tiku_rgb_t bd = wmore_border();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, paper);
    tiku_rect_t swatches[SKETCH_COLORS], b_brush, b_clear, canvas;
    tiku_rgb_t lut[6];

    (void)w;
    (void)ctx;
    wmore_paint_bg(s, r);
    sketch_layout(r, swatches, &b_brush, &b_clear, &canvas);

    for (int i = 0; i < SKETCH_COLORS; i++) {
        tiku_rect_t sw = swatches[i];
        int cx = sw.x + sw.w / 2;
        int cy = sw.y + sw.h / 2;
        if (i == sketch_color) {
            wmore_fill_circle(s, cx, cy, 10, wmore_color(TIKU_C_SELECT));
            wmore_fill_circle(s, cx, cy, 8, TIKU_C_PANEL);
        }
        wmore_fill_circle(s, cx, cy, 7, sketch_palette(i));
        if (i == 5) {
            wmore_line(s, cx - 4, cy + 4, cx + 4, cy - 4, 1,
                       wmore_color(TIKU_C_DANGER));
        }
    }
    wmore_pill(s, b_brush, sketch_brush == 2 ? "5px" : "2px",
               sketch_brush == 2, TIKU_C_SELECT);
    wmore_pill(s, b_clear, "Clr", 0, TIKU_C_SELECT);

    tiku_fill(s, canvas, paper);
    for (int i = 0; i < 5; i++) lut[i + 1] = sketch_palette(i);
    for (int y = 0; y < SKETCH_CH; y++) {
        for (int x = 0; x < SKETCH_CW; x++) {
            uint8_t code = sketch_get_px(x, y);
            if (code >= 1u && code <= 5u) {
                tiku_pixel(s, canvas.x + x, canvas.y + y, lut[code]);
            }
        }
    }
    if (sketch_strokes == 0u) {
        tiku_text_centered(s, sf, canvas, "Draw here with finger", quiet);
    }
    tiku_frame(s, canvas, bd);
}

/** @brief Route pointer input to the tools or the active stroke. */
static int sketch_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t swatches[SKETCH_COLORS], b_brush, b_clear, canvas;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN && ev->key == TIKU_KEY_ESCAPE) return 1;
    sketch_layout(r, swatches, &b_brush, &b_clear, &canvas);

    /* Drawing strokes inside the paper canvas never drag the window. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        wmore_pt_in(canvas, ev->x, ev->y)) {
        sketch_drawing = 1;
        sketch_prev_x = ev->x - canvas.x;
        sketch_prev_y = ev->y - canvas.y;
        sketch_stroke(sketch_prev_x, sketch_prev_y, sketch_prev_x, sketch_prev_y);
        if (sketch_color != 5) sketch_strokes++;
        wmore_redraw(sketch_win, sketch_dirty);
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && sketch_drawing) {
        int nx = ev->x - canvas.x;
        int ny = ev->y - canvas.y;
        if (nx < 0) nx = 0;
        if (ny < 0) ny = 0;
        if (nx >= SKETCH_CW) nx = SKETCH_CW - 1;
        if (ny >= SKETCH_CH) ny = SKETCH_CH - 1;
        sketch_stroke(sketch_prev_x, sketch_prev_y, nx, ny);
        sketch_prev_x = nx;
        sketch_prev_y = ny;
        wmore_redraw(sketch_win, sketch_dirty);
        return 0;
    }
    if ((ev->type == TIKU_EVENT_POINTER_UP ||
         ev->type == TIKU_EVENT_DEACTIVATED) && sketch_drawing) {
        sketch_drawing = 0;
        return 0;
    }

    /* Toolbar taps and top-bar window dragging. */
    if (!wmore_drag_step(desk_ws, &sketch_drag, w, ev, sketch_dirty)) return 0;
    for (int i = 0; i < SKETCH_COLORS; i++) {
        if (wmore_pt_in(swatches[i], sketch_drag.start_x, sketch_drag.start_y) &&
            wmore_pt_in(swatches[i], ev->x, ev->y)) {
            sketch_color = i;
            wmore_redraw(sketch_win, sketch_dirty);
            return 0;
        }
    }
    if (wmore_pt_in(b_brush, sketch_drag.start_x, sketch_drag.start_y) &&
        wmore_pt_in(b_brush, ev->x, ev->y)) {
        sketch_brush = (sketch_brush == 1) ? 2 : 1;
        wmore_redraw(sketch_win, sketch_dirty);
    } else if (wmore_pt_in(b_clear, sketch_drag.start_x, sketch_drag.start_y) &&
               wmore_pt_in(b_clear, ev->x, ev->y)) {
        surface_sketch_widget_clear();
    }
    return 0;
}

/** @brief Cancel a pending drag and clear the window reference. */
static void sketch_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    sketch_drawing = 0;
    wmore_drag_cancel(desk_ws, &sketch_drag, w);
    sketch_win = NULL;
}

tiku_window_t *surface_sketch_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path)
{
    (void)path;
    desk_ws = workspace;
    sketch_dirty = dirty;
    if (!sketch_win || !sketch_win->open) {
        sketch_win = wmore_open_win(workspace, "Sketchpad",
                                    wmore_place(area, SKETCH_W, SKETCH_H, 6),
                                    sketch_paint, sketch_event, sketch_destroy);
        if (!sketch_win) return NULL;
    }
    tiku_workspace_activate(workspace, sketch_win);
    if (dirty) *dirty = 1;
    return sketch_win;
}

void surface_sketch_widget_tick(int64_t now) { (void)now; }

void surface_sketch_widget_status(surface_sketch_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open = sketch_win != NULL && sketch_win->open;
    out->color = sketch_color;
    out->brush = sketch_brush;
    out->strokes = sketch_strokes;
}

void surface_sketch_widget_set_color(int color)
{
    if (color < 0 || color >= SKETCH_COLORS) return;
    sketch_color = color;
    wmore_redraw(sketch_win, sketch_dirty);
}

void surface_sketch_widget_set_brush(int brush)
{
    sketch_brush = (brush >= 2) ? 2 : 1;
    wmore_redraw(sketch_win, sketch_dirty);
}

void surface_sketch_widget_clear(void)
{
    memset(sketch_buf, 0, sizeof sketch_buf);
    sketch_strokes = 0u;
    wmore_redraw(sketch_win, sketch_dirty);
}

void surface_sketch_widget_close(void)
{
    if (sketch_win && sketch_win->open && desk_ws) {
        tiku_workspace_close(desk_ws, sketch_win);
        if (sketch_dirty) *sketch_dirty = 1;
    }
}
