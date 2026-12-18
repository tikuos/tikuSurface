/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * touch_keyboard.h - Touch keyboard interface
 *
 * Reports changes to the keyboard area and delivers input to the focused
 * field.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_TOUCH_KEYBOARD_H
#define SURFACE_TOUCH_KEYBOARD_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app.h"
/** Return the screen band whose visibility or labels have changed. */
tiku_rect_t surface_keyboard_focus(int editing, int width, int height, int64_t now);
int surface_keyboard_height(void);
void surface_keyboard_paint(tiku_surface_t *surface);
/** Consume a panel touch or translate it into a key for the focused field. */
int surface_keyboard_event(tiku_event_t *event, int width, int height);
#endif
