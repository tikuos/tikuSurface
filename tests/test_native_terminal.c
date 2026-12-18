/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_native_terminal.c - Native Terminal tests
 *
 * Runs the Stomme terminal and window session against a simulated shell
 * connection.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "terminal.h"
#include "local_programs.h"
#include "bridge_os.h"
#include "tiku_remote.h"
#include "tiku_event.h"
#include "touch_keyboard.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static tiku_remote_listener_t listener;
static int live, busy, quota, closed, interrupted;
static const char *output;
static uint64_t now_us;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

uint64_t surface_os_time(void)
{
    return now_us;
}
static char accepted[48];
static size_t count;
/* A local Terminal must still publish when the desktop cannot afford a second frame. */
int __wrap_tiku_remote_frame_copy(tiku_remote_session_t *session, uint32_t id, int w, int h,
                                 const void *pixels)
{
    (void)session; (void)id; (void)w; (void)h; (void)pixels;
    return 0;
}
static int program_available, attached;

int surface_program_attach(surface_program_buffers_t *buffers)
{
    assert(buffers && !attached);
    if (!program_available) return -1;
    attached = 1;
    return 23;
}
void surface_program_detach(int generation) { assert(attached && generation == 23); attached = 0; }
int surface_program_ready(void *ctx) { (void)ctx; return 0; }
int surface_program_read(int generation, void *buf, size_t n) { abort(); }
int surface_program_send(int generation, uint32_t type, const void *buf, uint32_t n)
{
    assert(attached && generation == 23 && type == TIKU_RMSG_WELCOME && buf && n == 8);
    return 0;
}
void surface_os_desktop_wake(void) {}
void surface_os_desktop_wait(int (*ready)(void *), void *ctx, uint64_t us) { abort(); }

int surface_terminal_claim(void *storage)
{
    assert(storage);
    if (busy) return -1;
    live = 1;
    return 17;
}
int surface_terminal_read(int handle, void *buf, size_t size, unsigned *lost)
{
    assert(handle == 17 && lost);
    *lost = 0;
    if (!live) return -1;
    size_t n = output ? strlen(output) : 0;
    if (n > size) n = size;
    if (n) { memcpy(buf, output, n); output += n; }
    return (int)n;
}
int surface_terminal_write(int handle, const void *buf, size_t size)
{
    assert(handle == 17 && live);
    if (size > (size_t)quota) size = (size_t)quota;
    assert(count + size < sizeof accepted);
    memcpy(accepted + count, buf, size);
    count += size;
    return (int)size;
}
int surface_terminal_interrupt(int handle)
{
    assert(handle == 17);
    interrupted++;
    return 1;
}
void surface_terminal_release(int handle)
{
    assert(handle == 17);
    live = 0;
    closed++;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    static unsigned char tag;
    assert(tiku_remote_listen(&listener) == 0);
    assert(surface_terminal_start());
    tiku_remote_window_t *w = &listener.session[0].win[0];
    assert(w->opened && tiku_remote_pixels(w) && w->has_menus && !strcmp(w->title, "Terminal"));
    w->window = (void *)&tag;
    assert(w->wants_size && !w->frame && !w->overlay && w->text_input);
    int initial_w = w->fw, initial_h = w->fh;
    tiku_event_t resize = {.type = TIKU_EVENT_RESIZE, .width = 997, .height = 537};
    tiku_remote_event(&listener, w->window, &resize);
    assert(w->fw == resize.width && w->fh == resize.height);
    resize.width = initial_w;
    resize.height = initial_h;
    tiku_remote_event(&listener, w->window, &resize);
    assert(w->fw == initial_w && w->fh == initial_h);
    size_t bytes = (size_t)w->fw * w->fh * 4;
    void *snapshot = malloc(bytes);
    assert(snapshot);
    memcpy(snapshot, tiku_remote_pixels(w), bytes);
    output = "tikuOS:/> hello\r\n";
    assert(surface_terminal_poll() && memcmp(snapshot, tiku_remote_pixels(w), bytes));
    /* Isolate one echo after opening, then erase it before the desktop paints. */
    memcpy(snapshot, tiku_remote_pixels(w), bytes);
    w->damage = (tiku_rect_t){0};
    output = "x";
    assert(surface_terminal_poll() == TIKU_REMOTE_REGION);
    tiku_rect_t band = w->damage;
    assert(band.w == w->fw && band.h > 0 && band.h < w->fh / 10);
    size_t row = (size_t)w->fw * sizeof *w->frame;
    size_t start = row * (size_t)band.y, end = start + row * (size_t)band.h;
    assert(end <= bytes);
    assert(!memcmp(snapshot, tiku_remote_pixels(w), start));
    assert(memcmp((char *)snapshot + start, (const char *)tiku_remote_pixels(w) + start, end - start));
    assert(!memcmp((char *)snapshot + end, (const char *)tiku_remote_pixels(w) + end, bytes - end));
    output = "\b \b";
    assert(surface_terminal_poll() == TIKU_REMOTE_REGION);
    assert(!memcmp(snapshot, tiku_remote_pixels(w), bytes));
    now_us = 499999;
    assert(!surface_terminal_poll());
    now_us++;
    assert(surface_terminal_poll() == TIKU_REMOTE_REGION);
    assert(memcmp(snapshot, tiku_remote_pixels(w), bytes));
    assert(w->damage.h == band.h);
    quota = 1;
    tiku_event_t letter = {.type = TIKU_EVENT_KEY_DOWN, .key = 'a'};
    tiku_remote_event(&listener, w->window, &letter);
    assert(surface_terminal_poll() && !memcmp(snapshot, tiku_remote_pixels(w), bytes));
    assert(count == 1 && accepted[0] == 'a');
    quota = 0;
    count = 0;
    now_us += 499999;
    assert(!surface_terminal_poll());
    now_us++;
    assert(surface_terminal_poll() && memcmp(snapshot, tiku_remote_pixels(w), bytes));
    tiku_event_t focus = {.type = TIKU_EVENT_DEACTIVATED};
    tiku_remote_event(&listener, w->window, &focus);
    surface_terminal_poll();
    now_us += 1000000;
    assert(!surface_terminal_poll() && memcmp(snapshot, tiku_remote_pixels(w), bytes));
    focus.type = TIKU_EVENT_ACTIVATED;
    tiku_remote_event(&listener, w->window, &focus);
    assert(surface_terminal_poll() && !memcmp(snapshot, tiku_remote_pixels(w), bytes));
    output = "\x1b[?25l";
    surface_terminal_poll();
    now_us += 1000000;
    assert(!surface_terminal_poll() && memcmp(snapshot, tiku_remote_pixels(w), bytes));
    output = "\x1b[?25h";
    assert(surface_terminal_poll() && !memcmp(snapshot, tiku_remote_pixels(w), bytes));
    assert(surface_keyboard_focus(w->text_input, w->fw, w->fh, now_us).h > 0);
    tiku_surface_t *with_keys = tiku_surface_new(w->fw, w->fh, 0);
    assert(with_keys);
    memcpy(with_keys->px, tiku_remote_pixels(w), bytes);
    surface_keyboard_paint(with_keys);
    size_t above = (size_t)(w->fh - surface_keyboard_height()) * row;
    assert(!memcmp(with_keys->px, snapshot, above));
    assert(memcmp((char *)with_keys->px + above, (char *)snapshot + above, bytes - above));
    assert(!memcmp(tiku_remote_pixels(w), snapshot, bytes));
    tiku_surface_free(with_keys);
    tiku_event_t tap = {.type = TIKU_EVENT_POINTER_DOWN, .x = 6 * w->fw / 58,
                        .y = w->fh - surface_keyboard_height() + 4};
    assert(!surface_keyboard_event(&tap, w->fw, w->fh) && tap.key == '1');
    tiku_remote_event(&listener, w->window, &tap);
    assert(count == 0);
    quota = 1;
    surface_terminal_poll();
    assert(count == 1 && accepted[0] == '1');
    tiku_event_t enter = {.type = TIKU_EVENT_KEY_DOWN, .key = TIKU_KEY_RETURN};
    tiku_remote_event(&listener, w->window, &enter);
    assert(count == 2 && accepted[1] == '\r');
    tiku_event_t cancel = {.type = TIKU_EVENT_KEY_DOWN, .key = 'c', .modifiers = TIKU_MOD_CMD};
    tiku_remote_event(&listener, w->window, &cancel);
    assert(interrupted == 1);
    tiku_remote_window_closed(&listener, w->window);
    surface_terminal_poll();
    assert(!live && closed == 1 && !w->opened);
    assert(surface_terminal_start());
    live = 0;
    surface_terminal_poll();
    surface_terminal_poll();
    assert(closed == 2 && !w->opened);
    busy = 1;
    assert(surface_terminal_start() && w->opened && !live);
    tiku_remote_shutdown(&listener);
    assert(closed == 2);
    busy = 0;
    program_available = 1;
    assert(tiku_remote_listen(&listener) == 0 && attached);
    assert(surface_terminal_start() && listener.session[1].win[0].opened);
    surface_program_reconnect();
    assert(tiku_remote_poll(&listener) && tiku_remote_poll(&listener));
    assert(live && attached && listener.session[1].win[0].opened);
    tiku_remote_shutdown(&listener);
    assert(!live && !attached && closed == 3);
    assert(tiku_remote_listen(&listener) == 0);
    assert(surface_terminal_start() && tiku_remote_pixels(&listener.session[1].win[0]));
    tiku_remote_shutdown(&listener);
    free(snapshot);
    puts("PASS Terminal pixels, caret timing and focus, touch key, input retry, Return, interrupt, close, competing backend and owner exit");
}
