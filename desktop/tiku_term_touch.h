/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * tiku_term_touch.h - Terminal keyboard layout, drawing and pointer translation.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef TIKU_TERM_TOUCH_H
#define TIKU_TERM_TOUCH_H

#include "tiku_app.h"
#include "tiku_ui.h"
#include "../shell/touch_key.h"
#include <stdio.h>

typedef struct { int visible, shift, symbols; } term_keys_t;
enum { KEYBOARD_COMMAND = 0x7070, CHARACTER_KEYS = 40, EXTRA_KEYS = 7,
       KEY_ROWS = 5, KEY_HEIGHT = 28 };

static inline void term_keys_menu(tiku_menuset_t *set)
{
    int i = set->menu[0].nitem;
    if (i < (int)(sizeof set->menu[0].item / sizeof set->menu[0].item[0])) {
        snprintf(set->menu[0].item[i].label, sizeof set->menu[0].item[i].label,
                 "Touch keyboard");
        set->menu[0].item[i].command = KEYBOARD_COMMAND;
        set->menu[0].item[i].enabled = 1;
        set->menu[0].nitem++;
    }
}

static inline void term_key_cell(int key, int *row, int *col, int *columns)
{
    *row = key < CHARACTER_KEYS ? key / 10 : 4;
    *columns = *row == 4 ? EXTRA_KEYS : 10;
    *col = *row == 4 ? key - CHARACTER_KEYS : key % 10;
}

static inline tiku_rect_t term_key_rect(int key, int width, int height)
{
    int row, col, columns;
    term_key_cell(key, &row, &col, &columns);
    int left = col * width / columns;
    return (tiku_rect_t){left, height - (KEY_ROWS - row) * KEY_HEIGHT,
                         (col + 1) * width / columns - left, KEY_HEIGHT};
}

static inline void term_keys_paint(const term_keys_t *keys, tiku_surface_t *surface, tiku_rect_t content)
{
    static const char *const labels[] = {"Shift", "Symbols", "Space", "Erase", "Enter", "^C", "Hide"};
    if (!keys->visible) return;
    for (int i = 0; i < CHARACTER_KEYS + EXTRA_KEYS; i++) {
        char label[2] = {0};
        const char *text;
        if (i < CHARACTER_KEYS) {
            label[0] = surface_touch_key(i, keys->symbols, keys->shift);
            text = label;
        } else text = labels[i - CHARACTER_KEYS];
        tiku_rect_t key = term_key_rect(i, content.w, content.h);
        key.x += content.x;
        key.y += content.y;
        tiku_ui_button(surface, key, text,
                       ((i == 40 && keys->shift) || (i == 41 && keys->symbols)) ? TIKU_S_PRESSED : 0);
    }
}

static inline int term_keys_hit(term_keys_t *keys, const tiku_event_t *event,
                                int width, int height, tiku_event_t *out)
{
    if (!keys->visible || event->type != TIKU_EVENT_POINTER_DOWN) return 0;
    for (int i = 0; i < CHARACTER_KEYS + EXTRA_KEYS; i++) {
        tiku_rect_t r = term_key_rect(i, width, height);
        if (event->x < r.x || event->x >= r.x + r.w ||
            event->y < r.y || event->y >= r.y + r.h) continue;
        tiku_event_t key = {.type = TIKU_EVENT_KEY_DOWN};
        switch (i) {
        case 40: keys->shift = !keys->shift; break;
        case 41: keys->symbols = !keys->symbols; break;
        case 42: key.key = ' '; break;
        case 43: key.key = TIKU_KEY_BACKSPACE; break;
        case 44: key.key = TIKU_KEY_RETURN; break;
        case 45: key.key = 'c'; key.modifiers = TIKU_MOD_CMD; break;
        case 46: keys->visible = 0; break;
        default:
            key.key = (unsigned char)surface_touch_key(i, keys->symbols, keys->shift);
            key.text[0] = (char)key.key;
            break;
        }
        *out = key;
        return 1;
    }
    return 0;
}

#endif
