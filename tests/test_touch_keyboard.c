/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_touch_keyboard.c - Touch keyboard tests
 *
 * Sends taps to the panel and checks which touches produce keys, text and
 * modifiers.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "touch_keyboard.h"
#include "tiku_ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int width, height;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static void press(int x, int y, unsigned key, char text, unsigned mods)
{
    tiku_event_t tap = {.type = TIKU_EVENT_POINTER_DOWN, .x = x, .y = y};
    int consumed = surface_keyboard_event(&tap, width, height);
    if (key) {
        assert(!consumed && tap.type == TIKU_EVENT_KEY_DOWN && tap.key == key);
        assert(tap.text[0] == text && tap.modifiers == mods);
    } else assert(consumed);
    tap.type = TIKU_EVENT_POINTER_MOVE;
    assert(surface_keyboard_event(&tap, width, height));
    tap.type = TIKU_EVENT_POINTER_UP;
    assert(surface_keyboard_event(&tap, width, height));
}

/* Horizontal positions in quarter-key units and vertical positions in
 * percent of the input panel, measured at the centre of each row. */
static void key_at(int x, int y, unsigned key, char text, unsigned mods)
{
    int panel = surface_keyboard_height();
    press(width * x / 58, height - panel + panel * y / 100, key, text, mods);
}

static void type_row(int x, int y, const char *row)
{
    for (; *row; row++, x += 4)
        key_at(x, y, (unsigned char)*row, *row, 0);
}

static void bond(int present)
{
    FILE *file = fopen("paired", "w");
    assert(file && fputc(present ? '1' : '0', file) != EOF && !fclose(file));
}

static void focus(int editing, int64_t now)
{
    (void)surface_keyboard_focus(editing, width, height, now);
}

/* A quick tap may have released before the compositor gets its first frame. */
static void key_feedback(void)
{
    focus(1, 0);
    tiku_surface_t *s = tiku_surface_new(width, height, 0);
    assert(s);
    int panel = surface_keyboard_height();
    int x = width * 8 / 58, y = height - panel + panel * 28 / 100;
    long pixel = y * tiku_surface_stride(s) + x - 8;
    surface_keyboard_paint(s);
    tiku_rgb_t idle = s->px[pixel];
    press(x, y, 'q', 'q', 0);
    tiku_rect_t damage = surface_keyboard_focus(1, width, height, 1000);
    assert(damage.x <= x && x < damage.x + damage.w && damage.w < width / 6);
    focus(1, 250000);
    surface_keyboard_paint(s);
    assert(s->px[pixel] != idle);
    focus(1, 250001);
    assert(!surface_keyboard_focus(1, width, height, 290000).w);
    assert(surface_keyboard_focus(1, width, height, 500000).w > 0);
    surface_keyboard_paint(s);
    assert(s->px[pixel] == idle);

    tiku_event_t e = {.type = TIKU_EVENT_POINTER_DOWN, .x = x, .y = y};
    assert(!surface_keyboard_event(&e, width, height) && e.key == 'q');
    focus(1, 510000);
    surface_keyboard_paint(s);
    focus(1, 510001);
    focus(1, 1510000);
    surface_keyboard_paint(s);
    assert(s->px[pixel] != idle);
    e.type = TIKU_EVENT_POINTER_UP;
    assert(surface_keyboard_event(&e, width, height));
    assert(surface_keyboard_focus(1, width, height, 1510100).w > 0);
    surface_keyboard_paint(s);
    assert(s->px[pixel] == idle);
    tiku_surface_free(s);
}

static void hide_arrow(void)
{
    tiku_surface_t *s = tiku_surface_new(width, height, 0x00b56432u);
    assert(s);
    int panel = surface_keyboard_height();
    int left = width * 53 / 58;
    int top = height - panel + panel * 81 / 100;
    int center = left + (width - left) / 2;
    int y = top + (height - top) / 2;
    int label = tiku_text_width(tiku_font_plain(), "Hide");
    int x = center - (label + 14) / 2 + label + 9;
    surface_keyboard_paint(s);
    size_t stride = tiku_surface_stride(s);
    assert(s->px[(y - 4) * stride + x] == TIKU_C_TEXT);
    assert(s->px[(y + 4) * stride + x] == TIKU_C_TEXT);
    tiku_surface_free(s);
}

static void first_session(void)
{
    focus(0, 0);
    assert(!surface_keyboard_height());
    focus(1, 0);
    assert(surface_keyboard_height() > 0);
    type_row(2, 9, "`1234567890-=");
    type_row(8, 28, "qwertyuiop[]\\");
    type_row(9, 49, "asdfghjkl;'");
    type_row(11, 70, "zxcvbnm,./");
    key_at(55, 9, TIKU_KEY_BACKSPACE, 0, 0);
    key_at(3, 28, TIKU_KEY_TAB, 0, 0);
    key_at(54, 49, TIKU_KEY_RETURN, 0, 0);
    key_at(28, 90, ' ', ' ', 0);
    key_at(3, 70, 0, 0, 0);
    key_at(8, 28, 'q', 'Q', TIKU_MOD_SHIFT);
    key_at(8, 28, 'q', 'q', 0);
    key_at(54, 70, 0, 0, 0);
    key_at(6, 9, '1', '!', TIKU_MOD_SHIFT);
    key_at(3, 49, 0, 0, 0);
    key_at(9, 49, 'a', 'A', TIKU_MOD_CAPS);
    key_at(11, 70, 'z', 'Z', TIKU_MOD_CAPS);
    key_at(3, 49, 0, 0, 0);
    key_at(9, 90, 0, 0, 0);
    key_at(19, 70, 'c', 0, TIKU_MOD_CMD);
    key_at(3, 90, TIKU_KEY_ESCAPE, 0, 0);
    key_at(46, 90, TIKU_KEY_LEFT, 0, 0);
    key_at(51, 90, TIKU_KEY_RIGHT, 0, 0);
    focus(0, 5);
    assert(!surface_keyboard_height());
    bond(1);
    focus(1, 6);
    assert(!surface_keyboard_height());
    bond(0);
    focus(1, 1000007);
    assert(surface_keyboard_height());
    hide_arrow();
    press(width - 2, height - 2, 0, 0, 0);
    assert(!surface_keyboard_height());
}

static void after_restart(void)
{
    focus(1, 0);
    assert(!surface_keyboard_height());
    tiku_surface_t *s = tiku_surface_new(width, height, 0x00b56432u);
    assert(s);
    surface_keyboard_paint(s);
    size_t line = (size_t)tiku_surface_stride(s);
    assert(s->px[(height - 36) * line + width - 32] == TIKU_C_TEXT);
    tiku_surface_free(s);
    press(width - 32, height - 36, 0, 0, 0);
    assert(surface_keyboard_height());
    focus(0, 1);
    focus(1, 2);
    assert(surface_keyboard_height());
    bond(1);
    focus(1, 1000003);
    assert(!surface_keyboard_height());
}

static void run(void (*session)(void))
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) { session(); _exit(0); }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    char dir[] = "/tmp/tiku-touch-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    width = 800; height = 480;
    run(key_feedback);
    run(first_session);
    run(after_restart);
    bond(0);
    width = 1024; height = 600;
    run(key_feedback);
    run(first_session);
    run(after_restart);
    assert(!unlink("paired") && !unlink("hidden") && !chdir("/") && !rmdir(dir));
    puts("PASS desktop keyboard focus, key routing, pairing and persistent Hide");
}
