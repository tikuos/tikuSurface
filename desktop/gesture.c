/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * gesture.c - Touch gestures
 *
 * Converts contact position and duration into pointer events for the desktop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "gesture.h"

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Whether (@p x, @p y) lies within @p slop pixels of (@p ax, @p ay) on both axes. */
static int near(int x, int y, int ax, int ay, int slop)
{
    return x - ax <= slop && ax - x <= slop && y - ay <= slop && ay - y <= slop;
}

int surface_gesture_contact(surface_gesture_t *g, int x, int y, uint64_t now,
    int *px, int *py)
{
    if (!g->down) {
        g->down = 1;
        g->travelled = 0;
        if (g->tap_at && now - g->tap_at <= SURFACE_TOUCH_TAP_US &&
            near(x, y, g->tap_x, g->tap_y, SURFACE_TOUCH_TAP_SLOP)) {
            x = g->tap_x;
            y = g->tap_y;
        }
        g->tap_at = 0;
        g->x0 = g->x = x;
        g->y0 = g->y = y;
        *px = x; *py = y;
        return SURFACE_GESTURE_DOWN;
    }
    if (!g->travelled) {
        if (near(x, y, g->x0, g->y0, SURFACE_TOUCH_SLOP)) return SURFACE_GESTURE_NONE;
        g->travelled = 1;
    }
    if (x == g->x && y == g->y) return SURFACE_GESTURE_NONE;
    g->x = x; g->y = y;
    *px = x; *py = y;
    return SURFACE_GESTURE_MOVE;
}

int surface_gesture_lift(surface_gesture_t *g, uint64_t now, int *px, int *py)
{
    if (!g->down) return SURFACE_GESTURE_NONE;
    g->down = 0;
    if (!g->travelled) {
        g->tap_x = g->x0; g->tap_y = g->y0;
        g->tap_at = now ? now : 1u;
    }
    *px = g->x; *py = g->y;
    return SURFACE_GESTURE_UP;
}

/** @brief The whole part of the square root of @p v. */
static int root(unsigned v)
{
    unsigned r = 0;

    for (unsigned bit = 1u << 15; bit; bit >>= 1)
        if ((r | bit) * (r | bit) <= v) r |= bit;
    return (int)r;
}

int surface_pinch_contacts(surface_pinch_t *p, int x0, int y0, int x1, int y1)
{
    int x = (x0 + x1) / 2, y = (y0 + y1) / 2, dx = x1 - x0, dy = y1 - y0;
    int apart = root((unsigned)(dx * dx + dy * dy));

    if (apart < 1) apart = 1;
    if (p->on && p->x == x && p->y == y && p->apart == apart) return SURFACE_PINCH_NONE;
    if (!p->on) p->landed = apart;
    p->on = 1;
    p->x = x; p->y = y;
    p->apart = apart;
    return SURFACE_PINCH_MOVE;
}

int surface_pinch_lift(surface_pinch_t *p)
{
    if (!p->on) return SURFACE_PINCH_NONE;
    p->on = 0;
    return SURFACE_PINCH_END;
}
