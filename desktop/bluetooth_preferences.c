/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * bluetooth_preferences.c - Bluetooth preferences
 *
 * Lists nearby and paired input devices and sends connection and pairing
 * choices to the board.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#include "bluetooth.h"
#include "bridge_os.h"
#include "tiku_dialog.h"
#include "tiku_font.h"
#include "tiku_iconpaint.h"
#include "tiku_scrollview.h"
#include "tiku_scrollview_paint.h"
#include "tiku_text_layout_paint.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { DEVICES, SCAN, ACTION, SECONDARY };
enum { ROW_H = 32 };

typedef struct {
    tiku_rect_t header, scan, well, rows, bar, action, secondary, status;
} layout_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_window_t *window;
static tiku_dialog_t dialog;
static tiku_scrollview_t sv;
static surface_bt_view_t view;
static surface_bt_peer_t pressed_peer;
static int discovery, show_action_status, error;
static int64_t refreshed, arrow_tick;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static int same_device(const surface_bt_peer_t *a, const surface_bt_peer_t *b)
{
    return (a->bond >= 0 && a->bond == b->bond) ||
           (a->type == b->type && !memcmp(a->address, b->address, sizeof a->address));
}

static const surface_bt_peer_t *selected(void)
{
    int i = tiku_scrollview_chosen(&sv);
    return (i >= 0 && (unsigned)i < view.count) ? &view.peers[i] : NULL;
}

static void damage(void)
{
    if (window)
        tiku_trk_builtin_damage(window, tiku_window_content(window));
}

static const char *notice(void)
{
    if (error)
        return "Could not complete the Bluetooth action.";
    if (!show_action_status || !strcmp(view.status, "Ready to scan") ||
        !strcmp(view.status, "Input connected") || !strcmp(view.status, "Scanning") ||
        !strcmp(view.status, "Scan complete"))
        return "";
    return view.status;
}

static void refresh(int op)
{
    const surface_bt_peer_t *peer = selected();
    surface_bt_view_t next = {.op = op};
    if (peer)
        next.selected = *peer;
    int rc = surface_os_desktop_call(surface_os_bt_view, &next);
    if (op != SURFACE_BT_VIEW) {
        error = rc != 0;
        show_action_status = op != SURFACE_BT_SCAN;
    }
    if (!strcmp(next.status, "Input connected"))
        show_action_status = 0;
    if (op == SURFACE_BT_SCAN && !rc)
        discovery = 1;

    if (!discovery) {
        unsigned n = 0;
        for (unsigned i = 0; i < next.count; i++)
            if (next.peers[i].bond >= 0 || next.peers[i].handle >= 0)
                next.peers[n++] = next.peers[i];
        memset(next.peers + n, 0, (next.count - n) * sizeof next.peers[0]);
        next.count = n;
    }
    if (op == SURFACE_BT_VIEW && !memcmp(&view, &next, sizeof view))
        return;
    int chosen = -1;
    for (unsigned i = 0; peer && i < next.count; i++)
        if (same_device(peer, &next.peers[i])) {
            chosen = (int)i;
            break;
        }
    if ((peer && (chosen < 0 || peer->handle != next.peers[chosen].handle ||
                  peer->bond != next.peers[chosen].bond)) ||
        view.auth != next.auth || view.passkey != next.passkey) {
        if (dialog.capture == ACTION || dialog.capture == SECONDARY)
            dialog.capture = TIKU_DIALOG_NONE;
    }
    if (view.auth != next.auth) {
        sv.drag_mode = 0;
        sv.drag_press_row = -1;
        tiku_scroll_release(&sv.scroll);
    } else if (sv.drag_mode == 1 && sv.drag_press_row >= 0) {
        if ((unsigned)sv.drag_press_row >= next.count ||
            !same_device(&pressed_peer, &next.peers[sv.drag_press_row])) {
            sv.drag_press_row = -1;
        }
    }
    view = next;
    tiku_list_set_count(&sv.list, (int)view.count);
    if (chosen >= 0)
        tiku_list_select_only(&sv.list, chosen);
    else
        tiku_list_select_none(&sv.list);
    damage();
}

static layout_t layout(tiku_rect_t r)
{
    int x = r.x + 12, width = r.w - 24, bottom = r.y + r.h - 10;
    layout_t l = {0};
    l.header = (tiku_rect_t){x, r.y + 6, width, 34};
    l.scan = (tiku_rect_t){x + width - 102, l.header.y, 102, 34};
    l.action = (tiku_rect_t){x + width - 102, bottom - 34, 102, 34};
    l.secondary = (tiku_rect_t){l.action.x - 102, l.action.y, 96, 34};
    l.status = (tiku_rect_t){x, l.action.y - 26, width, 24};
    int list_bottom = (!view.auth && notice()[0]) ? l.status.y - 4 : l.action.y - 8;
    l.well = (tiku_rect_t){x, l.header.y + l.header.h + 7, width,
                           list_bottom - (l.header.y + l.header.h + 7)};
    if (view.auth) {
        l.rows = tiku_inset(l.well, 2);
    } else {
        tiku_scrollview_sync(&sv, l.well);
        tiku_scrollview_layout(&sv, l.well, &l.rows, &l.bar);
    }

    const surface_bt_peer_t *p = selected();
    tiku_dialog_begin(&dialog, TIKU_DIALOG_NONE, view.auth ? SECONDARY : TIKU_DIALOG_NONE);
    tiku_dialog_add(&dialog, DEVICES, l.rows, TIKU_DIALOG_INPUT, !view.auth && sv.list.count);
    tiku_dialog_add(&dialog, SCAN, l.scan, TIKU_DIALOG_BUTTON,
                    !view.auth && !(discovery && view.scanning));
    tiku_dialog_add(&dialog, ACTION, l.action, TIKU_DIALOG_BUTTON,
                    view.auth == 3 || (!view.auth && p));
    if (view.auth && view.auth != 3)
        l.secondary = l.action;
    tiku_dialog_add(&dialog, SECONDARY, l.secondary, TIKU_DIALOG_BUTTON,
                    view.auth || (p && p->bond >= 0));
    tiku_dialog_end(&dialog);
    return l;
}

static void button(tiku_surface_t *s, int id, const char *label)
{
    const tiku_dialog_control_t *control = &dialog.control[id];
    tiku_ui_dialog_button(s, &dialog, id, control->rect, label, control->enabled);
}

static void draw_bt_row(tiku_surface_t *s, tiku_rect_t row, int i, int chosen, void *ctx)
{
    const surface_bt_peer_t *p = &view.peers[i];
    tiku_rgb_t color = chosen ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    tiku_rect_t name = {row.x + 8, row.y, row.w - 112, row.h};
    tiku_rect_t state = {row.x + row.w - 96, row.y, 90, row.h};
    char address[24];
    (void)ctx;
    if (!p->name[0])
        snprintf(address, sizeof address, "%02X:%02X:%02X:%02X:%02X:%02X", p->address[0],
                 p->address[1], p->address[2], p->address[3], p->address[4], p->address[5]);
    tiku_text_line_draw(s, name, 0, p->name[0] ? p->name : address, color);
    tiku_text_line_draw(s, state, 0,
                        p->handle >= 0 ? "Connected"
                        : p->bond >= 0 ? "Paired"
                                       : "Nearby",
                        color);
}

static void paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r, void *ctx)
{
    (void)w;
    (void)ctx;
    layout_t l = layout(r);
    tiku_ui_panel(s, r);
    tiku_icon_paint(s, "section_radio", l.header.x, l.header.y + 1, 32);
    const tiku_font_t *bold = tiku_font_bold();
    tiku_text(s, bold, l.header.x + 42, l.header.y + (l.header.h - bold->height) / 2 + bold->ascent,
              view.auth ? "Pair device" : "Devices", TIKU_C_TEXT);
    if (view.auth) {
        char number[8];
        tiku_ui_sunken(s, l.well, TIKU_C_DOC);
        snprintf(number, sizeof number, "%06u", view.passkey % 1000000u);
        tiku_rect_t line = tiku_inset(l.rows, 10);
        line.h = 32;
        tiku_text_line_draw(s, line, 0,
                            view.auth == 3 ? "Do both devices show this number?"
                                           : "Type this number and press Enter.",
                            TIKU_C_TEXT);
        tiku_text(s, bold, line.x, line.y + line.h + bold->ascent, number, TIKU_C_TEXT);
        if (view.auth == 3)
            button(s, ACTION, "Confirm");
        button(s, SECONDARY, "Cancel");
        return;
    }
    button(s, SCAN, discovery && view.scanning ? "Scanning…" : "Scan");
    const char *empty = discovery && view.scanning ? "Looking for nearby devices…"
                        : discovery ? "No devices found. Try scanning again."
                                    : "Put the device in pairing mode, then scan.";
    tiku_scrollview_draw(&sv, s, l.well, tiku_dialog_focused(&dialog, DEVICES),
                         draw_bt_row, NULL, empty);
    const surface_bt_peer_t *p = selected();
    if (p) {
        if (p->bond >= 0)
            button(s, SECONDARY, "Forget");
        button(s, ACTION, p->handle >= 0 ? "Disconnect" : p->bond >= 0 ? "Connect" : "Pair");
    }
    if (notice()[0])
        tiku_text_line_draw(s, l.status, 0, notice(), TIKU_C_TEXT);
}

static int list_input(const tiku_event_t *e, layout_t l)
{
    if (e->type == TIKU_EVENT_POINTER_DOWN && e->button == 1 &&
        tiku_rect_contains(l.well, e->x, e->y)) {
        dialog.focus = DEVICES;
        dialog.keyboard = 0;
        if (tiku_rect_contains(l.bar, e->x, e->y)) {
            arrow_tick = e->time_us;
        } else {
            int row = tiku_list_at(&sv.list, l.rows, e->x, e->y);
            if (row >= 0 && (unsigned)row < view.count)
                pressed_peer = view.peers[row];
        }
    }
    tiku_scrollview_result_t r = tiku_scrollview_event(&sv, e, l.well,
                                                       dialog.focus == DEVICES);
    if (!r.handled)
        return 0;
    if (e->type == TIKU_EVENT_KEY_DOWN && r.changed)
        dialog.keyboard = 1;
    if (e->type == TIKU_EVENT_POINTER_UP && r.changed)
        error = 0;
    if (r.activated >= 0 && selected() && selected()->handle < 0)
        refresh(SURFACE_BT_CONNECT);
    return 1;
}

static int event(tiku_window_t *w, const tiku_event_t *e, void *ctx)
{
    layout_t l = layout(tiku_window_content(w));
    int taken = !view.auth && list_input(e, l);
    if (!taken) {
        tiku_dialog_result_t result = tiku_dialog_event(&dialog, e);
        taken = result.taken;
        const surface_bt_peer_t *p = selected();
        if (result.activated == SCAN)
            refresh(SURFACE_BT_SCAN);
        else if (result.activated == ACTION && view.auth == 3)
            refresh(SURFACE_BT_ACCEPT);
        else if (result.activated == ACTION && p)
            refresh(p->handle >= 0 ? SURFACE_BT_DISCONNECT : SURFACE_BT_CONNECT);
        else if (result.activated == SECONDARY)
            refresh(view.auth ? SURFACE_BT_REJECT : SURFACE_BT_FORGET);
    }
    if (taken && ctx)
        *(int *)ctx = 1;
    return taken;
}

void surface_bluetooth_tick(int64_t now)
{
    if (!window || window->hidden || window->minimized)
        return;
    if (sv.scroll.arrow_dir && now - arrow_tick >= 40000) {
        arrow_tick = now;
        layout_t l = layout(tiku_window_content(window));
        if (tiku_scrollview_tick(&sv, l.well))
            damage();
    }
    if (now - refreshed >= 250000) {
        refreshed = now;
        refresh(SURFACE_BT_VIEW);
    }
}

static void closed(tiku_window_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    window = NULL;
}

tiku_window_t *surface_bluetooth_open(tiku_workspace_t *ws, tiku_rect_t area, int *dirty,
                                      const char *path)
{
    (void)path;
    if (!window) {
        tiku_rect_t frame = {area.x + (area.w - 432) / 2, area.y + (area.h - 312) / 2, 432, 312};
        tiku_dialog_init(&dialog);
        tiku_scrollview_init(&sv, ROW_H, 1);
        discovery = show_action_status = error = 0;
        memset(&view, 0, sizeof view);
        window = tiku_workspace_open(ws, "Bluetooth", frame, paint, dirty, NULL);
        if (!window)
            return NULL;
        tiku_window_set_handlers(window, event, NULL, closed);
        window->min_width = 306;
        window->min_height = 234;
        refresh(SURFACE_BT_VIEW);
        if (sv.list.count == 1)
            tiku_list_select_only(&sv.list, 0);
    }
    tiku_workspace_activate(ws, window);
    if (dirty)
        *dirty = 1;
    return window;
}
#endif
