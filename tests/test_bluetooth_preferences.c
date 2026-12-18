/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_bluetooth_preferences.c - Bluetooth preferences tests
 *
 * Exercises device list navigation and the controls for Bluetooth input
 * devices.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "bluetooth.h"
#include "tiku_window.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_bluetooth_open(tiku_workspace_t *, tiku_rect_t, int *, const char *);
void surface_bluetooth_tick(int64_t now);

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static surface_bt_view_t radio;
static int last_action, requests, target;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int surface_os_desktop_call(int (*fn)(void *), void *ctx)
{
    return fn(ctx);
}
int surface_os_bt_view(void *ctx)
{
    surface_bt_view_t *q = ctx;
    if (q->op != SURFACE_BT_VIEW) {
        last_action = q->op;
        target = q->selected.address[5];
        requests++;
    }
    *q = radio;
    return 0;
}
int tiku_icon_paint(tiku_surface_t *s, const char *name, int x, int y, int size)
{
    (void)s;
    (void)name;
    (void)x;
    (void)y;
    (void)size;
    return 1;
}
void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t rect)
{
    (void)w;
    (void)rect;
}

static int send(tiku_window_t *w, tiku_event_type_t kind, int x, int y, int dy, unsigned key)
{
    tiku_event_t event = {.type = kind, .x = x, .y = y, .dy = dy, .key = key, .button = 1};
    return tiku_window_send(w, &event);
}
static void click(tiku_window_t *w, int x, int y)
{
    assert(send(w, TIKU_EVENT_POINTER_DOWN, x, y, 0, 0));
    assert(send(w, TIKU_EVENT_POINTER_UP, x, y, 0, 0));
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    void *memory = calloc(1, tiku_workspace_size());
    assert(memory);
    tiku_workspace_t *ws = tiku_workspace_init(memory, tiku_workspace_size(), NULL, NULL);
    radio.count = 14;
    for (unsigned i = 0; i < radio.count; i++) {
        surface_bt_peer_t *p = &radio.peers[i];
        snprintf(p->name, sizeof p->name, "Peripheral %u", i);
        p->bond = -1;
        p->handle = -1;
        p->address[5] = i + 1;
    }
    radio.peers[0].input = 1;
    radio.peers[4].bond = 0;
    int dirty = 0;
    tiku_window_t *w = surface_bluetooth_open(ws, (tiku_rect_t){0, 0, 1024, 600}, &dirty, NULL);
    assert(w && dirty);
    tiku_rect_t r = tiku_window_content(w);
    int x = r.x + 48, y = r.y + 66;
    click(w, r.x + r.w - 62, r.y + r.h - 24);
    assert(requests == 1 && last_action == SURFACE_BT_CONNECT && target == 5);
    click(w, x, y);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_END));
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_RETURN));
    assert(target == 5);
    click(w, r.x + r.w - 48, r.y + 22);
    assert(last_action == SURFACE_BT_SCAN);
    int bar_x = r.x + r.w - 23;
    assert(send(w, TIKU_EVENT_POINTER_DOWN, bar_x, r.y + 81, 0, 0));
    assert(send(w, TIKU_EVENT_POINTER_MOVE, bar_x, r.y + r.h - 80, 0, 0));
    assert(send(w, TIKU_EVENT_POINTER_UP, bar_x, r.y + r.h - 80, 0, 0));
    click(w, x, y);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_RETURN));
    assert(last_action == SURFACE_BT_CONNECT && target > 6);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_HOME));
    int before_drag = requests;
    assert(send(w, TIKU_EVENT_POINTER_DOWN, x, y + 70, 0, 0));
    assert(send(w, TIKU_EVENT_POINTER_MOVE, x, y, 0, 0));
    assert(send(w, TIKU_EVENT_POINTER_UP, x, y, 0, 0));
    assert(requests == before_drag);
    click(w, x, y);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_RETURN));
    assert(target == 3);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_HOME));
    assert(send(w, TIKU_EVENT_WHEEL, x, y, 2, 0));
    click(w, x, y);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_RETURN));
    assert(last_action == SURFACE_BT_CONNECT && target == 3);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_END));
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_RETURN));
    assert(target == 14);
    surface_bt_peer_t selected = radio.peers[13];
    radio.peers[13] = radio.peers[2];
    radio.peers[2] = selected;
    surface_bluetooth_tick(1000000);
    assert(send(w, TIKU_EVENT_KEY_DOWN, 0, 0, 0, TIKU_KEY_RETURN));
    assert(target == 14);
    radio.auth = 3;
    radio.passkey = 3572;
    surface_bluetooth_tick(2000000);
    int before = requests;
    click(w, r.x + r.w - 62, r.y + r.h - 24);
    assert(requests == before + 1 && last_action == SURFACE_BT_ACCEPT);
    free(memory);
    puts("Bluetooth preferences: discovery, scrolling, identity and pairing controls passed");
}
