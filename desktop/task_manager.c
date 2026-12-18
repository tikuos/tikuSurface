/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * task_manager.c - Task Manager
 *
 * Displays process activity and memory usage from the kernel's accounting
 * records.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "task_manager.h"
#include "task_snapshot.h"
#include "tiku_list.h"
#include "tiku_scroll.h"
#include "tiku_text_layout_paint.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <stdio.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { ROW_HEIGHT = 26, BAR = 14, SHARED = SURFACE_TASK_SLOTS };

static tiku_window_t *window;
static tiku_list_t list;
static tiku_scroll_t row_scroll, detail_scroll;
static tiku_scroll_t *drag;
static surface_task_snapshot_t snapshot;
static int available, paused, pressed;
static int64_t last_read;

typedef struct {
    tiku_rect_t button, rows, detail, row_bar, detail_bar;
} layout_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static tiku_rect_t fit_scroll(tiku_rect_t *r, tiku_scroll_t *scroll, int count, int unit)
{
    int visible = r->h > 0 ? r->h / unit : 0;
    tiku_scroll_set_range(scroll, count, visible);
    if (tiku_scroll_max(scroll) <= 0 || r->h < 2 * BAR || r->w < 2 * BAR) return (tiku_rect_t){0};
    r->w -= BAR + 2;
    return (tiku_rect_t){r->x + r->w + 2, r->y, BAR, r->h};
}

static layout_t layout(tiku_rect_t r)
{
    layout_t l;
    l.button = (tiku_rect_t){r.x + r.w - 80, r.y + 6, 70, 26};
    l.rows = (tiku_rect_t){r.x + 12, r.y + 61, r.w - 24, r.h - 78};
    if (r.w >= 520) {
        int left = r.w * 2 / 5;
        l.rows.w = left - 16;
        l.detail = (tiku_rect_t){r.x + left + 10, r.y + 39, r.w - left - 22, r.h - 54};
    } else {
        int visible = r.h >= 250 ? 3 : 2;
        if (l.rows.h > visible * ROW_HEIGHT) l.rows.h = visible * ROW_HEIGHT;
        if (l.rows.h < 0) l.rows.h = 0;
        int y = l.rows.y + l.rows.h + 8;
        l.detail = (tiku_rect_t){r.x + 12, y, r.w - 24, r.y + r.h - y - 12};
    }
    int height = 136;
    if (list.cursor >= 0 && (unsigned)list.cursor < snapshot.count)
        height = snapshot.rows[list.cursor].has_worker ? 260 : 210;
    l.row_bar = fit_scroll(&l.rows, &row_scroll, list.count, ROW_HEIGHT);
    l.detail_bar = fit_scroll(&l.detail, &detail_scroll, available ? height : 0, 1);
    tiku_list_scroll_to(&list, list.top, l.rows);
    tiku_scroll_to(&row_scroll, list.top);
    return l;
}

static unsigned selected_pid(void)
{
    if (list.cursor >= 0 && (unsigned)list.cursor < snapshot.count)
        return snapshot.rows[list.cursor].pid;
    return list.cursor >= 0 ? SHARED : SHARED + 1;
}

void surface_task_manager_tick(int64_t now)
{
    if (!window || window->minimized || window->hidden) {
        last_read = -1;
        return;
    }
    if (paused || (last_read >= 0 && now >= last_read && now - last_read < 1000000)) return;
    unsigned pid = selected_pid();
    last_read = now;
    available = surface_task_snapshot(&snapshot) == 0;
    if (!available) snapshot.count = 0;
    int shared_row = 1;
#if SURFACE_APP_PROCESSES
    shared_row = snapshot.total.flash || snapshot.total.psram || snapshot.total.sram;
#endif
    tiku_list_set_count(&list, available ? (int)snapshot.count + shared_row : 0);
    if (available) {
        unsigned index = 0;
        if (pid == SHARED && shared_row) index = snapshot.count;
        for (unsigned i = 0; i < snapshot.count; ++i)
            if (snapshot.rows[i].pid == pid) index = i;
        int moved = (int)index != list.cursor;
        tiku_list_select_only(&list, (int)index);
        if (moved) tiku_list_reveal(&list, layout(tiku_window_content(window)).rows);
    }
    tiku_trk_builtin_damage(window, tiku_window_content(window));
}

static void line(tiku_surface_t *s, tiku_rect_t r, int y, const char *text, int bold)
{
    if (y >= 0 && y + 18 <= r.h)
        tiku_text_line_draw(s, (tiku_rect_t){r.x, r.y + y, r.w, 18}, bold, text, TIKU_C_TEXT);
}

static void meter(tiku_surface_t *s, tiku_rect_t d, int y, const char *name,
                  uint32_t bytes, uint32_t total, int reported)
{
    char text[64];
    if (reported)
        snprintf(text, sizeof text, "%s   %lu / %lu B", name, (unsigned long)bytes, (unsigned long)total);
    else
        snprintf(text, sizeof text, "%s   Unreported", name);
    line(s, d, y, text, 0);
    if (y + 19 < 0 || y + 25 > d.h || d.w <= 0) return;
    tiku_rect_t track = {d.x, d.y + y + 19, d.w, 6};
    float frac = (reported && total && bytes)
               ? (float)(bytes < total ? bytes : total) / (float)total : 0.0f;
    tiku_ui_bar(s, track, frac,
                tiku_theme_is_dark()
                    ? tiku_rgb_mix(TIKU_C_PANEL, TIKU_C_DOC, 140u)
                    : TIKU_C_DOC,
                TIKU_C_FOCUS);
}

static void details(tiku_surface_t *s, tiku_rect_t d)
{
    if (!available || list.cursor < 0 || d.h < 18) return;
    int shared = (unsigned)list.cursor == snapshot.count;
    const surface_task_row_t *row = shared ? NULL : &snapshot.rows[list.cursor];
    surface_task_bytes_t bytes = row ? row->image : snapshot.shared;
    int reported = !row || row->has_image;
    char text[96];
    int offset = detail_scroll.value;
    line(s, d, -offset, row ? row->info.name : "Shared / other", 1);
#if SURFACE_APP_PROCESSES
    if (row && row->package) {
        snprintf(text, sizeof text, "Code %lu B   ·   Data %lu B",
                 (unsigned long)row->code, (unsigned long)row->data);
        line(s, d, 22 - offset, text, 0);
        meter(s, d, 44 - offset, "Heap", row->heap_used, row->heap_capacity, 1);
        snprintf(text, sizeof text, "Peak heap   %lu B", (unsigned long)row->heap_peak);
        line(s, d, 82 - offset, text, 0);
        snprintf(text, sizeof text, "Installed package   %lu B", (unsigned long)row->package);
        line(s, d, 110 - offset, text, 0);
    } else
#endif
    {
        line(s, d, 22 - offset, "Linked footprint / image total", 0);
        meter(s, d, 44 - offset, "SRAM", bytes.sram, snapshot.total.sram, reported);
        meter(s, d, 77 - offset, "PSRAM", bytes.psram, snapshot.total.psram, reported);
        meter(s, d, 110 - offset, "Flash", bytes.flash, snapshot.total.flash, reported);
    }
    if (!row) return;
    if (row->has_reservation)
        snprintf(text, sizeof text, "Reserved PSRAM   %lu B", (unsigned long)row->reserved);
    else
        snprintf(text, sizeof text, "Reserved PSRAM   Unreported");
    line(s, d, 144 - offset, text, 0);
    snprintf(text, sizeof text, "%s   ·   %lu wakes   ·   %lu queued", row->info.state,
             (unsigned long)row->info.wakes, (unsigned long)row->info.events);
    line(s, d, 169 - offset, text, 0);
    snprintf(text, sizeof text, "Uptime   %lu s   ·   Restarts   %lu",
             (unsigned long)row->info.uptime, (unsigned long)row->info.restarts);
    line(s, d, 191 - offset, text, 0);
    if (row->has_worker) {
        snprintf(text, sizeof text, "Worker stack   %lu B", (unsigned long)row->stack_bytes);
        line(s, d, 219 - offset, text, 0);
        snprintf(text, sizeof text, "Switches   %lu   ·   Cycles   %llu",
                 (unsigned long)row->switches, (unsigned long long)row->cycles);
        line(s, d, 241 - offset, text, 0);
    }
}

static void paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    (void)w;
    (void)ctx;
    layout_t l = layout(r);
    char text[80];
    tiku_ui_panel(s, r);
    if (available)
        snprintf(text, sizeof text, "%u processes   ·   Event queue %u/%u", snapshot.count,
                 snapshot.queued, snapshot.queue_capacity);
    else
        snprintf(text, sizeof text, "Process data unavailable");
    tiku_text_line_draw(s, (tiku_rect_t){r.x + 10, r.y + 6, r.w - 100, 26}, 0, text, TIKU_C_TEXT);
    tiku_ui_button(s, l.button, paused ? "Resume" : "Pause", pressed ? TIKU_S_PRESSED : TIKU_S_NORMAL);
    int state_width = l.rows.w >= 208 ? 70 : 0;
    int state_x = l.rows.x + l.rows.w - state_width;
    line(s, (tiku_rect_t){l.rows.x + 5, r.y + 39, 28, 20}, 0, "PID", 1);
    line(s, (tiku_rect_t){l.rows.x + 34, r.y + 39, l.rows.w - state_width - 38, 20}, 0, "Process", 1);
    if (state_width)
        line(s, (tiku_rect_t){state_x, r.y + 39, state_width, 20}, 0, "State", 1);
    if (l.rows.h > 0) {
        tiku_rect_t box = {l.rows.x - 2, l.rows.y - 2, l.rows.w + 4, l.rows.h + 4};
        tiku_ui_sunken(s, box, TIKU_C_DOC);
    }
    for (int i = list.top; i < list.count; ++i) {
        tiku_rect_t cell = tiku_list_row_rect(&list, l.rows, i);
        if (cell.y + cell.h > l.rows.y + l.rows.h) break;
        int selected = tiku_list_selected(&list, i);
        if (selected) tiku_fill(s, cell, TIKU_C_SELECT);
        tiku_rgb_t ink = selected ? TIKU_C_SELTEXT : TIKU_C_TEXT;
        if ((unsigned)i == snapshot.count) {
            tiku_text_line_draw(s, (tiku_rect_t){cell.x + 5, cell.y, cell.w - 10, cell.h},
                                0, "Shared / other", ink);
        } else {
            const surface_task_row_t *row = &snapshot.rows[i];
            snprintf(text, sizeof text, "%u", row->pid);
            tiku_text_line_draw(s, (tiku_rect_t){cell.x + 5, cell.y, 26, cell.h}, 0, text, ink);
            tiku_text_line_draw(s, (tiku_rect_t){cell.x + 34, cell.y, cell.w - state_width - 38, cell.h},
                                0, row->info.name, ink);
            if (state_width)
                tiku_text_line_draw(s, (tiku_rect_t){state_x, cell.y, state_width - 2, cell.h},
                                    0, row->info.state, ink);
        }
    }
    details(s, l.detail);
    if (l.row_bar.w)
        tiku_ui_scrollbar(s, l.row_bar, (float)list.top / tiku_scroll_max(&row_scroll),
                          (float)row_scroll.visible / row_scroll.total, 0);
    if (l.detail_bar.w)
        tiku_ui_scrollbar(s, l.detail_bar, (float)detail_scroll.value / tiku_scroll_max(&detail_scroll),
                          (float)detail_scroll.visible / detail_scroll.total, 0);
}

static void bar_press(tiku_scroll_t *scroll, tiku_rect_t bar, int y)
{
    int at = y - bar.y;
    drag = scroll;
    if (at < BAR || at >= bar.h - BAR)
        tiku_scroll_to(scroll, scroll->value + (at < BAR ? -scroll->step : scroll->step));
    else
        tiku_scroll_press(scroll, bar.h - 2 * BAR, at - BAR);
}

static int input(tiku_window_t *w, const tiku_event_t *e, void *ctx)
{
    (void)ctx;
    tiku_rect_t r = tiku_window_content(w);
    layout_t l = layout(r);
    if (e->type == TIKU_EVENT_POINTER_DOWN && e->button == 1) {
        if (tiku_rect_contains(l.button, e->x, e->y)) pressed = 1;
        else if (tiku_rect_contains(l.row_bar, e->x, e->y)) bar_press(&row_scroll, l.row_bar, e->y);
        else if (tiku_rect_contains(l.detail_bar, e->x, e->y)) bar_press(&detail_scroll, l.detail_bar, e->y);
        else {
            int row = tiku_list_at(&list, l.rows, e->x, e->y);
            if (row < 0) return 0;
            tiku_list_select_only(&list, row);
            tiku_scroll_to(&detail_scroll, 0);
        }
        if (drag == &row_scroll) tiku_list_scroll_to(&list, row_scroll.value, l.rows);
    } else if (drag && e->type == TIKU_EVENT_POINTER_MOVE) {
        tiku_rect_t bar = drag == &row_scroll ? l.row_bar : l.detail_bar;
        if (drag->tracking && bar.h > 2 * BAR)
            tiku_scroll_drag(drag, bar.h - 2 * BAR, e->y - bar.y - BAR);
        if (drag == &row_scroll) tiku_list_scroll_to(&list, row_scroll.value, l.rows);
    } else if (drag && e->type == TIKU_EVENT_POINTER_UP) {
        tiku_scroll_release(drag);
        drag = NULL;
    } else if (e->type == TIKU_EVENT_POINTER_UP && pressed) {
        pressed = 0;
        if (tiku_rect_contains(l.button, e->x, e->y)) {
            paused = !paused;
            last_read = -1;
        }
    } else if (e->type == TIKU_EVENT_KEY_DOWN && e->key == ' ') {
        paused = !paused;
        last_read = -1;
    } else if (e->type == TIKU_EVENT_KEY_DOWN) {
        if (!tiku_list_key(&list, e->key, e->modifiers, l.rows)) return 0;
        tiku_scroll_to(&detail_scroll, 0);
    } else if (e->type == TIKU_EVENT_WHEEL && tiku_rect_contains(l.rows, e->x, e->y)) {
        tiku_list_scroll_to(&list, list.top + e->dy, l.rows);
    } else if (e->type == TIKU_EVENT_WHEEL && tiku_rect_contains(l.detail, e->x, e->y)) {
        tiku_scroll_to(&detail_scroll, detail_scroll.value + e->dy * detail_scroll.step);
    } else return 0;
    tiku_trk_builtin_damage(window, r);
    return 1;
}

static void closed(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    window = NULL;
}

tiku_window_t *surface_task_manager_open(tiku_workspace_t *workspace, tiku_rect_t area,
                                         int *dirty, const char *path)
{
    (void)path;
    if (!window) {
        int width = area.w < 620 ? area.w : 620, height = area.h < 368 ? area.h : 368;
        tiku_rect_t frame = {area.x + (area.w - width) / 2, area.y + (area.h - height) / 2,
                             width, height};
        window = tiku_workspace_open(workspace, "Task Manager", frame, paint, NULL, NULL);
        if (!window) return NULL;
        tiku_list_init(&list, 1);
        tiku_scroll_init(&row_scroll, 1);
        tiku_scroll_init(&detail_scroll, 18);
        drag = NULL;
        tiku_list_set_row_h(&list, ROW_HEIGHT);
        paused = pressed = available = 0;
        last_read = -1;
        tiku_window_set_opaque(window, 1);
        tiku_window_set_size_controls(window, 1, 1);
        tiku_window_set_handlers(window, input, NULL, closed);
    }
    tiku_workspace_activate(workspace, window);
    if (dirty) *dirty = 1;
    return window;
}
