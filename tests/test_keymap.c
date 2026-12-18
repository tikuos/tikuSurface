/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_keymap.c - Key mapping tests
 *
 * Checks editing and navigation keys and the effect of Shift on command input.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "keymap.h"
#include "../desktop/hid_keyboard.h"
#include "tiku_event.h"
#include <X11/keysym.h>
#include <assert.h>
#include <stdio.h>
/** @brief Keep byte-control keys separate from page movement and tab navigation. */
int main(void)
{
    tiku_input_event_t event;
    assert(surface_hid_key(4, 1, 2, 0, &event));
    assert(event.type == TIKU_EVENT_KEY_DOWN && event.key == 'a' && event.text[0] == 'A');
    assert(event.modifiers == TIKU_MOD_SHIFT);
    assert(surface_hid_key(4, 1, 2, 1, &event) && event.text[0] == 'a');
    assert(surface_hid_key(6, 1, 1, 0, &event) && event.modifiers == TIKU_MOD_CMD && !event.text[0]);
    assert(surface_hid_key(40, 0, 0, 0, &event) && event.type == TIKU_EVENT_KEY_UP);
    assert(event.key == TIKU_KEY_RETURN && !event.text[0]);
    assert(surface_hid_key(80, 1, 0, 0, &event) && event.key == TIKU_KEY_LEFT);
    assert(!surface_hid_key(255, 1, 0, 0, &event));
    assert(surface_host_key(XK_Page_Down,0)==TIKU_KEY_PAGE_DOWN);
    assert(surface_host_key(XK_BackSpace,0)==TIKU_KEY_BACKSPACE);
    assert(surface_host_key(XK_Tab,0)==TIKU_KEY_TAB);
    assert(surface_host_key(XK_Return,0)==TIKU_KEY_RETURN);
    assert(surface_host_key(XK_Escape,0)==TIKU_KEY_ESCAPE);
    assert(surface_host_key(XK_Up,0)==TIKU_KEY_UP&&surface_host_key(XK_Down,0)==TIKU_KEY_DOWN);
    assert(surface_host_key(XK_Page_Up,0)==TIKU_KEY_PAGE_UP);
    assert(surface_host_key(XK_S,TIKU_MOD_CMD|TIKU_MOD_SHIFT)=='s');
    assert(surface_host_key(XK_S,TIKU_MOD_SHIFT)=='S');assert(!surface_host_key(XK_F12,0));
    puts("Host keymap: logical navigation/edit keys and shifted commands passed");return 0;
}
