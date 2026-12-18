/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * touch_keyboard.c - Touch keyboard
 *
 * Tracks the active text field and the user's keyboard preference. Draws the
 * input panel and translates touches into keys.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "touch_keyboard.h"
#include "tiku_ui.h"
#include "tiku_atomic_file.h"
#include <fcntl.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#ifndef SURFACE_KEYBOARD_PREFERENCE
#define SURFACE_KEYBOARD_PREFERENCE "/home/.config/TouchKeyboard"
#endif
#ifndef SURFACE_KEYBOARD_BOND
#define SURFACE_KEYBOARD_BOND "/sys/keyboard-paired"
#endif
static unsigned modifiers;
static int visible_height;
static int initialized, hidden, paired, manual, editing, captured, repaint;
static int64_t next_check;

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

/* Each row spans 58 quarter-key units. Key edges are computed from the
 * accumulated units so painting and hit testing agree at both panel sizes. */
enum { ROW_UNITS = 58, ROWS = 5, KEY_HIDE = 128, KEY_CAPS };
typedef struct {
    unsigned char code, shifted, units;
    const char *label;
} panel_key_t;

/* Keep a quick tap visible for a frame before starting its release timer. */
static const panel_key_t *pressed;
static tiku_rect_t pressed_cell, key_damage;
static int pressed_painted;
static int64_t release_after;
enum { PRESS_FEEDBACK_US = 110000 };

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static void show_press(const panel_key_t *key, tiku_rect_t bounds)
{
    key_damage = tiku_rect_union(key_damage, tiku_rect_union(pressed_cell, bounds));
    pressed = key;
    pressed_cell = bounds;
    pressed_painted = 0;
    release_after = 0;
}

#define LETTER(c) {c, (c) - 'a' + 'A', 4, NULL}
#define PAIR(c, s) {c, s, 4, NULL}
#define ACTION(code, label, units) {code, 0, units, label}

static const panel_key_t number_row[] = {
    PAIR('`','~'), PAIR('1','!'), PAIR('2','@'), PAIR('3','#'), PAIR('4','$'),
    PAIR('5','%'), PAIR('6','^'), PAIR('7','&'), PAIR('8','*'), PAIR('9','('),
    PAIR('0',')'), PAIR('-','_'), PAIR('=','+'), ACTION(TIKU_KEY_BACKSPACE,"Delete",6)
};
static const panel_key_t upper_row[] = {
    ACTION(TIKU_KEY_TAB,"Tab",6), LETTER('q'), LETTER('w'), LETTER('e'), LETTER('r'),
    LETTER('t'), LETTER('y'), LETTER('u'), LETTER('i'), LETTER('o'), LETTER('p'),
    PAIR('[','{'), PAIR(']','}'), PAIR('\\','|')
};
static const panel_key_t home_row[] = {
    ACTION(KEY_CAPS,"Caps Lock",7), LETTER('a'), LETTER('s'), LETTER('d'),
    LETTER('f'), LETTER('g'), LETTER('h'), LETTER('j'), LETTER('k'), LETTER('l'),
    PAIR(';',':'), PAIR('\'','"'), ACTION(TIKU_KEY_RETURN,"Return",7)
};
static const panel_key_t lower_row[] = {
    ACTION(TIKU_KEY_SHIFT,"Shift",9), LETTER('z'), LETTER('x'), LETTER('c'), LETTER('v'),
    LETTER('b'), LETTER('n'), LETTER('m'), PAIR(',','<'), PAIR('.','>'), PAIR('/','?'),
    ACTION(TIKU_KEY_SHIFT,"Shift",9)
};
static const panel_key_t space_row[] = {
    ACTION(TIKU_KEY_ESCAPE,"Esc",6), ACTION(TIKU_KEY_CMD,"Ctrl",6), ACTION(TIKU_KEY_OPTION,"Alt",6),
    ACTION(' '," ",26), ACTION(TIKU_KEY_LEFT,"Left",4), ACTION(TIKU_KEY_RIGHT,"Right",5),
    ACTION(KEY_HIDE,"Hide",5)
};
#undef LETTER
#undef PAIR
#undef ACTION

typedef struct { const panel_key_t *keys; unsigned count, bottom; } key_row_t;
#define ROW(keys, bottom) {keys, sizeof(keys) / sizeof((keys)[0]), bottom}
static const key_row_t rows[ROWS] = {
    ROW(number_row,18), ROW(upper_row,39), ROW(home_row,60), ROW(lower_row,81), ROW(space_row,100)
};
#undef ROW

static int panel_height(int height) { return height / 3; }

static tiku_rect_t cell(int width, int height, unsigned row, unsigned start, unsigned units)
{
    int panel = panel_height(height);
    int y = row ? panel * (int)rows[row - 1].bottom / 100 : 0;
    int x = width * (int)start / ROW_UNITS;
    return (tiku_rect_t){x, height - panel + y, width * (int)(start + units) / ROW_UNITS - x,
                         panel * (int)rows[row].bottom / 100 - y};
}

static int overlaps(tiku_rect_t a, tiku_rect_t b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static unsigned modifier(unsigned code)
{
    switch (code) {
    case TIKU_KEY_SHIFT: return TIKU_MOD_SHIFT;
    case KEY_CAPS: return TIKU_MOD_CAPS;
    case TIKU_KEY_CMD: return TIKU_MOD_CMD;
    case TIKU_KEY_OPTION: return TIKU_MOD_OPTION;
    default: return 0;
    }
}

static char legend(const panel_key_t *key)
{
    int upper = !!(modifiers & TIKU_MOD_SHIFT);
    if (key->code >= 'a' && key->code <= 'z' && (modifiers & TIKU_MOD_CAPS)) upper = !upper;
    return (char)(upper && key->shifted ? key->shifted : key->code);
}

static void centered_text(tiku_surface_t *s, const tiku_font_t *font, int cx, int cy,
                          const char *label, tiku_rgb_t ink)
{
    tiku_text(s, font, cx - tiku_text_width(font, label) / 2,
              cy - font->height / 2 + font->ascent, label, ink);
}

static void paint_key(tiku_surface_t *s, const panel_key_t *key, tiku_rect_t r)
{
    int accent = key->code == TIKU_KEY_RETURN || (modifier(key->code) & modifiers);
    int action = key->label && key->code != ' ';
    tiku_rgb_t face = accent ? TIKU_C_SELECT : action ? TIKU_C_PANEL : TIKU_C_DOC;
    tiku_rgb_t ink = accent ? TIKU_C_SELTEXT : TIKU_C_TEXT;
    if (key == pressed) {
        face = TIKU_C_TEXT;
        ink = TIKU_C_DOC;
        pressed_painted = 1;
    }
    r = tiku_inset(r, 2);
    tiku_rect_t shadow = r;
    shadow.y++;
    tiku_fill_round(s, shadow, 4, TIKU_CORNER_ALL, tiku_tint(TIKU_C_PANEL, 1.32f));
    if (key == pressed) r.y++;
    tiku_fill_round(s, r, 4, TIKU_CORNER_ALL, face);
    int x = r.x + r.w / 2, y = r.y + r.h / 2;
    if (key->code == ' ') return;
    if (key->code == KEY_HIDE) {
        const tiku_font_t *font = tiku_font_plain();
        int label_width = tiku_text_width(font, key->label);
        int start = x - (label_width + 5 + 9) / 2;
        int arrow_x = start + label_width + 5 + 4;
        centered_text(s, font, start + label_width / 2, y, key->label, ink);
        tiku_fill(s, (tiku_rect_t){arrow_x - 1, y - 5, 3, 6}, ink);
        for (int row = 0; row < 5; ++row)
            tiku_hline(s, arrow_x - 4 + row, y + row, 9 - 2 * row, ink);
    } else if (action) {
        centered_text(s, tiku_font_plain(), x, y, key->label, ink);
    } else if (key->code >= 'a' && key->code <= 'z') {
        char label[] = {legend(key), 0};
        centered_text(s, tiku_font_at(18), x, y, label, ink);
    } else {
        const tiku_font_t *font = tiku_font_at(11);
        char upper[] = {(char)key->shifted, 0}, lower[] = {(char)key->code, 0};
        centered_text(s, font, x, y - font->height / 2, upper, ink);
        centered_text(s, font, x, y + (font->height + 1) / 2, lower, ink);
    }
}

static const panel_key_t *key_at(int x, int y, int width, int height, tiku_rect_t *bounds)
{
    if (x < 0 || x >= width || y < height - panel_height(height) || y >= height) return NULL;
    for (unsigned row = 0; row < ROWS; row++) {
        tiku_rect_t band = cell(width, height, row, 0, ROW_UNITS);
        if (y >= band.y + band.h) continue;
        unsigned offset = 0;
        for (unsigned i = 0; i < rows[row].count; i++) {
            const panel_key_t *key = &rows[row].keys[i];
            tiku_rect_t r = cell(width, height, row, offset, key->units);
            if (x < r.x + r.w) {
                *bounds = r;
                return key;
            }
            offset += key->units;
        }
        break;
    }
    return NULL;
}

static int read_flag(const char *path)
{
    char flag;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int set = read(fd, &flag, 1) == 1 && flag == '1';
    close(fd);
    return set;
}

static int write_flag(FILE *stream, void *context)
{
    return fputc(*(char *)context, stream) == EOF ? -1 : 0;
}

static void remember(int hide)
{
    hidden = hide;
    char flag = hide ? '1' : '0';
    (void)tiku_atomic_file(SURFACE_KEYBOARD_PREFERENCE, write_flag, &flag);
}

static tiku_rect_t reopen_button(int width, int height)
{
    return (tiku_rect_t){width - 64, height - 48, 64, 48};
}

static void paint_reopen_button(tiku_surface_t *surface, tiku_rect_t bounds)
{
    tiku_rect_t icon = {bounds.x + (bounds.w - 34) / 2,
                        bounds.y + (bounds.h - 24) / 2, 34, 24};
    tiku_ui_button(surface, bounds, "", 0);
    tiku_fill_round(surface, icon, 3, TIKU_CORNER_ALL, TIKU_C_TEXT);
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 5; ++column)
            tiku_fill(surface, (tiku_rect_t){icon.x + 3 + column * 6,
                      icon.y + 5 + row * 5, 4, 3}, TIKU_C_PANEL);
    tiku_fill(surface, (tiku_rect_t){icon.x + 8, icon.y + 16, 18, 3}, TIKU_C_PANEL);
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

tiku_rect_t surface_keyboard_focus(int active, int width, int height, int64_t now)
{
    if (!initialized) {
        hidden = read_flag(SURFACE_KEYBOARD_PREFERENCE);
        initialized = 1;
    }
    if (active && (!editing || now >= next_check)) {
        int current = read_flag(SURFACE_KEYBOARD_BOND);
        if (current != paired) manual = 0;
        paired = current;
        next_check = now + 1000000;
    }
    if (!active) {
        manual = 0;
        modifiers = 0;
    }
    int visible = active && !hidden && (!paired || manual);
    int size = visible ? panel_height(height) : 0;
    int changed = repaint || size != visible_height || active != editing;
    if (pressed) {
        if (pressed_painted && !release_after) release_after = now + PRESS_FEEDBACK_US;
        if (!size || (!captured && release_after && now >= release_after))
            show_press(NULL, (tiku_rect_t){0});
    }
    tiku_rect_t damage = key_damage;
    key_damage = (tiku_rect_t){0};
    visible_height = size;
    editing = active;
    repaint = 0;
    return changed ? (tiku_rect_t){0, height - panel_height(height), width, panel_height(height)}
                   : damage;
}

int surface_keyboard_height(void)
{
    return visible_height;
}

void surface_keyboard_paint(tiku_surface_t *surface)
{
    if (!editing) return;
    if (!visible_height) {
        paint_reopen_button(surface, reopen_button(surface->w, surface->h));
        return;
    }
    tiku_rect_t panel = {0, surface->h - visible_height, surface->w, visible_height};
    if (!overlaps(surface->clip, panel)) return;
    tiku_fill(surface, panel, tiku_tint(TIKU_C_PANEL, 1.12f));
    for (unsigned row = 0; row < ROWS; row++) {
        unsigned offset = 0;
        for (unsigned i = 0; i < rows[row].count; i++) {
            const panel_key_t *key = &rows[row].keys[i];
            tiku_rect_t bounds = cell(surface->w, surface->h, row, offset, key->units);
            if (overlaps(surface->clip, bounds)) paint_key(surface, key, bounds);
            offset += key->units;
        }
    }
}

int surface_keyboard_event(tiku_event_t *event, int width, int height)
{
    if (captured && event->type == TIKU_EVENT_POINTER_UP) {
        captured = 0;
        return 1;
    }
    if (captured && event->type == TIKU_EVENT_POINTER_MOVE) return 1;
    if (event->type == TIKU_EVENT_DEACTIVATED) {
        captured = 0;
        if (pressed) show_press(NULL, (tiku_rect_t){0});
    }
    if (!editing || event->type != TIKU_EVENT_POINTER_DOWN) return 0;
    if (!visible_height) {
        tiku_rect_t r = reopen_button(width, height);
        if (event->x < r.x || event->y < r.y || event->x >= width || event->y >= height) return 0;
        remember(0);
        manual = captured = repaint = 1;
        visible_height = panel_height(height);
        return 1;
    }
    tiku_rect_t bounds;
    const panel_key_t *key = key_at(event->x, event->y, width, height, &bounds);
    if (!key) return 0;
    captured = 1;
    show_press(key, bounds);
    unsigned mod = modifier(key->code);
    if (mod) {
        modifiers ^= mod;
        repaint = 1;
        return 1;
    }
    if (key->code == KEY_HIDE) {
        remember(1);
        visible_height = manual = 0;
        modifiers = 0;
        repaint = 1;
        return 1;
    }
    *event = (tiku_event_t){.type = TIKU_EVENT_KEY_DOWN, .key = key->code, .modifiers = modifiers};
    if (key->code >= ' ' && !(modifiers & (TIKU_MOD_CMD | TIKU_MOD_OPTION)))
        event->text[0] = legend(key);
    if (modifiers & ~TIKU_MOD_CAPS) repaint = 1;
    modifiers &= TIKU_MOD_CAPS;
    return 0;
}
