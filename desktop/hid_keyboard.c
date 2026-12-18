/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * hid_keyboard.c - HID keyboard input
 *
 * Translates key usages, physical modifiers and Caps Lock into desktop key
 * events.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "hid_keyboard.h"
int surface_hid_key(unsigned u, int down, unsigned physical, int caps, tiku_input_event_t *e)
{
    static const unsigned char plain[] = "1234567890", shifted[] = "!@#$%^&*()";
    static const unsigned char punct[] = "-=[]\\#;'\x60,./", upper[] = "_+{}|~:\"~<>?";
    static const unsigned special[] = {
        [40] = TIKU_KEY_RETURN,    [41] = TIKU_KEY_ESCAPE, [42] = TIKU_KEY_BACKSPACE,
        [43] = TIKU_KEY_TAB,       [58] = TIKU_KEY_F1,     [59] = TIKU_KEY_F2,
        [62] = TIKU_KEY_F5,        [65] = TIKU_KEY_F8,     [74] = TIKU_KEY_HOME,
        [75] = TIKU_KEY_PAGE_UP,   [76] = TIKU_KEY_DELETE, [77] = TIKU_KEY_END,
        [78] = TIKU_KEY_PAGE_DOWN, [79] = TIKU_KEY_RIGHT,  [80] = TIKU_KEY_LEFT,
        [81] = TIKU_KEY_DOWN,      [82] = TIKU_KEY_UP,     [88] = TIKU_KEY_RETURN,
        [101] = TIKU_KEY_MENU};
    unsigned shift = !!(physical & 0x22),
             mods = (shift ? TIKU_MOD_SHIFT : 0) | ((physical & 0x99) ? TIKU_MOD_CMD : 0) |
                    ((physical & 0x44) ? TIKU_MOD_OPTION : 0) | (caps ? TIKU_MOD_CAPS : 0);
    unsigned key = 0, text = 0;
    if (u >= 4 && u <= 29) {
        key = 'a' + u - 4;
        text = (shift ^ !!caps) ? key - 'a' + 'A' : key;
    } else if (u >= 30 && u <= 39) {
        key = plain[u - 30];
        text = shift ? shifted[u - 30] : key;
    } else if (u == 44)
        key = text = ' ';
    else if (u >= 45 && u <= 56) {
        key = punct[u - 45];
        text = shift ? upper[u - 45] : key;
    } else if (u >= 224 && u <= 231) {
        static const unsigned mod_key[] = {TIKU_KEY_CMD, TIKU_KEY_SHIFT, TIKU_KEY_OPTION,
                                           TIKU_KEY_CMD};
        key = mod_key[u % 4];
    } else if (u < sizeof special / sizeof *special)
        key = special[u];
    if (!key)
        return 0;
    *e = (tiku_input_event_t){
        .type = down ? TIKU_EVENT_KEY_DOWN : TIKU_EVENT_KEY_UP, .key = key, .modifiers = mods};
    if (down && !(mods & (TIKU_MOD_CMD | TIKU_MOD_OPTION)))
        e->text[0] = text;
    return 1;
}
