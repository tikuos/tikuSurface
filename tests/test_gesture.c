/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_gesture.c - Gesture tests
 *
 * Checks movement tolerance, release positions, the positions of successive
 * taps and the distance of two fingers.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "gesture.h"
#include <assert.h>
#include <stdio.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static surface_gesture_t g;
static int x, y;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

/** @brief A contact report at (@p cx, @p cy) at @p now; return the event. */
static int at(int cx, int cy, uint64_t now) { return surface_gesture_contact(&g, cx, cy, now, &x, &y); }
/** @brief A lift at @p now; return the event. */
static int lift(uint64_t now) { return surface_gesture_lift(&g, now, &x, &y); }

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

/** @brief Two fingers: their middle and distance, the reports that change
 *  nothing, and a second finger that comes again. */
static void pinch(void)
{
    static const int side[][3] = {
        {3, 4, 5}, {-30, 40, 50}, {0, -7, 7}, {1023, 599, 1185}, {10, 10, 14}, {0, 0, 1} };
    surface_pinch_t p = {0};

    assert(surface_pinch_lift(&p) == SURFACE_PINCH_NONE);
    assert(surface_pinch_contacts(&p, 100, 200, 400, 200) == SURFACE_PINCH_MOVE);
    assert(p.on && p.x == 250 && p.y == 200 && p.apart == 300 && p.landed == 300);
    assert(surface_pinch_contacts(&p, 100, 200, 400, 200) == SURFACE_PINCH_NONE);
    /* One finger alone moves the middle and the distance, both together
     * only the middle. */
    assert(surface_pinch_contacts(&p, 160, 200, 400, 200) == SURFACE_PINCH_MOVE);
    assert(p.x == 280 && p.apart == 240 && p.landed == 300);
    assert(surface_pinch_contacts(&p, 160, 230, 400, 230) == SURFACE_PINCH_MOVE);
    assert(p.y == 230 && p.apart == 240 && p.landed == 300);
    assert(surface_pinch_contacts(&p, 170, 230, 390, 230) == SURFACE_PINCH_MOVE);
    assert(p.x == 280 && p.y == 230 && p.apart == 220);
    assert(surface_pinch_lift(&p) == SURFACE_PINCH_END);
    assert(!p.on && p.x == 280 && p.y == 230 && p.apart == 220 && p.landed == 300);
    assert(surface_pinch_lift(&p) == SURFACE_PINCH_NONE);
    assert(surface_pinch_contacts(&p, 170, 230, 390, 230) == SURFACE_PINCH_MOVE);
    assert(p.landed == 220);
    for (unsigned i = 0; i < sizeof side / sizeof side[0]; i++) {
        surface_pinch_t q = {0};

        assert(surface_pinch_contacts(&q, 1100, 700, 1100 + side[i][0], 700 + side[i][1]) ==
               SURFACE_PINCH_MOVE);
        assert(q.apart == side[i][2] && q.landed == side[i][2]);
    }
}

int main(void)
{
    pinch();
    /* A finger that wanders inside the slop is a tap at its press point. */
    assert(lift(1) == SURFACE_GESTURE_NONE);
    assert(at(100, 100, 1000) == SURFACE_GESTURE_DOWN && x == 100 && y == 100);
    assert(at(104, 97, 2000) == SURFACE_GESTURE_NONE);
    assert(at(110, 90, 3000) == SURFACE_GESTURE_NONE);
    assert(lift(4000) == SURFACE_GESTURE_UP && x == 100 && y == 100);

    /* A press soon after a tap and near it lands on the tap's point. */
    assert(at(118, 80, 4000 + SURFACE_TOUCH_TAP_US) == SURFACE_GESTURE_DOWN && x == 100 && y == 100);
    assert(lift(500000) == SURFACE_GESTURE_UP && x == 100 && y == 100);

    /* Leaving the slop moves the pointer from there on, and the release
     * lands where the pointer is; a press after a drag lands where it is. */
    assert(at(200, 200, 600000) == SURFACE_GESTURE_DOWN && x == 200 && y == 200);
    assert(at(211, 200, 610000) == SURFACE_GESTURE_MOVE && x == 211 && y == 200);
    assert(at(211, 200, 620000) == SURFACE_GESTURE_NONE);
    assert(at(203, 202, 630000) == SURFACE_GESTURE_MOVE && x == 203 && y == 202);
    assert(lift(640000) == SURFACE_GESTURE_UP && x == 203 && y == 202);
    assert(at(205, 204, 650000) == SURFACE_GESTURE_DOWN && x == 205 && y == 204);
    assert(lift(660000) == SURFACE_GESTURE_UP);

    /* Too late or too far from the last tap, a press lands where it is. */
    assert(at(200, 200, 660000 + SURFACE_TOUCH_TAP_US + 1) == SURFACE_GESTURE_DOWN && x == 200 && y == 200);
    assert(lift(1100000) == SURFACE_GESTURE_UP);
    assert(at(225, 200, 1200000) == SURFACE_GESTURE_DOWN && x == 225 && y == 200);
    assert(lift(1300000) == SURFACE_GESTURE_UP);
    puts("Gesture: touch slop, release point, double-tap landing and two fingers passed");
    return 0;
}
