/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * terminal.c - Local Terminal session
 *
 * Connects a Stomme Terminal window to a shell session on the board.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "terminal.h"
#include "bridge_os.h"
#if !SURFACE_EXTERNAL_TERMINAL
#include "../platform/tikuos/runtime.h"
#include "tiku_app.h"
#include "tiku_ui.h"
#include "tiku_remote.h"
#endif
#include "../platform/tikuos/console_io.h"
#include "tiku_term_stream.h"
#if SURFACE_EXTERNAL_TERMINAL && SURFACE_APP_PROCESSES
#include "../platform/tikuos/app_worker.h"
#endif
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if !SURFACE_EXTERNAL_TERMINAL
extern const tiku_app_descriptor_t tiku_term_app;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_remote_listener_t *listener;
static tiku_remote_session_t *session;
static void *app;
static int closing, changed;
static int stream_handle = -1;
#endif
static _Alignas(16) unsigned char capture[SURFACE_CONSOLE_BRIDGE_BYTES];
static unsigned char input[2048];
static size_t queued;
static int refused;
static unsigned lost_output;
#if !SURFACE_EXTERNAL_TERMINAL
static int width, height;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int tiku_term_stream_open(void)
{
    queued = 0;
    refused = 0;
    lost_output = 0;
    stream_handle = surface_terminal_claim(capture);
    return stream_handle;
}
#endif

static void flush_input(int handle)
{
    if (!queued) return;
    size_t offered = queued < 256 ? queued : 256;
    int n = surface_terminal_write(handle, input, offered);
    if (n > 0) {
        queued -= (size_t)n;
        memmove(input, input + n, queued);
    }
}

#if SURFACE_EXTERNAL_TERMINAL
static void write_input(int handle, const char *bytes, size_t length)
#else
void tiku_term_stream_write(int handle, const char *bytes, size_t length)
#endif
{
    if (length == 1 && bytes[0] == 3) {
        queued = 0;
        refused = !surface_terminal_interrupt(handle);
        return;
    }
    if (length > sizeof input - queued) {
        refused = 1;
        return;
    }
    memcpy(input + queued, bytes, length);
    queued += length;
    flush_input(handle);
}

#if SURFACE_EXTERNAL_TERMINAL
static int read_output(int handle, char *bytes, size_t size)
#else
int tiku_term_stream_read(int handle, char *bytes, size_t size)
#endif
{
    flush_input(handle);
    if (size >= 96 && (refused || lost_output)) {
        int n = snprintf(bytes, size, "\r\n[Terminal: %s%u output bytes lost]\r\n",
                         refused ? "input queue full, " : "", lost_output);
        refused = 0;
        lost_output = 0;
        return n;
    }
    int n = surface_terminal_read(handle, bytes, size < 256 ? size : 256, &lost_output);
    if (n < 0) {
#if !SURFACE_EXTERNAL_TERMINAL
        closing = 1;
#endif
        return 0;
    }
    if (n) return n;
#if SURFACE_EXTERNAL_TERMINAL
    return -EAGAIN;
#else
    errno = EAGAIN;
    return -1;
#endif
}

#if SURFACE_EXTERNAL_TERMINAL
struct stream_transfer {
#if SURFACE_APP_PROCESSES
    unsigned worker;
#endif
    int handle;
    const char *input;
    char *output;
    size_t size;
};
static int active_handle;
#if SURFACE_APP_PROCESSES
static unsigned active_worker;
#endif

static int dispatch_stream(int (*operation)(void *), struct stream_transfer *request)
{
#if SURFACE_APP_PROCESSES
    request->worker = surface_app_worker_id();
#endif
    return surface_os_desktop_call(operation, request);
}

static int owns_stream(const struct stream_transfer *request)
{
#if SURFACE_APP_PROCESSES
    if (active_worker != request->worker) return 0;
#endif
    return active_handle && request->handle == active_handle;
}

static int open_stream(void *arg)
{
    (void)arg;
    int handle = surface_terminal_claim(capture);
    if (handle > 0) {
        active_handle = handle;
#if SURFACE_APP_PROCESSES
        active_worker = ((const struct stream_transfer *)arg)->worker;
#endif
        queued = 0;
        refused = 0;
        lost_output = 0;
    }
    return handle;
}

static void release_stream(void)
{
    surface_terminal_release(active_handle);
    active_handle = 0;
    queued = 0;
}

#if SURFACE_APP_PROCESSES
void surface_app_terminal_retire(unsigned worker)
{
    if (worker && active_handle && worker == active_worker)
        release_stream();
}
#endif

static int close_stream(void *arg)
{
    if (owns_stream(arg)) release_stream();
    return 0;
}

static int read_stream(void *arg)
{
    struct stream_transfer *t = arg;
    if (!owns_stream(t)) return -EBADF;
    return read_output(t->handle, t->output, t->size);
}

static int write_stream(void *arg)
{
    struct stream_transfer *t = arg;
    if (owns_stream(t))
        write_input(t->handle, t->input, t->size);
    return 0;
}

int tiku_term_stream_open(void)
{
    struct stream_transfer request = {0};
    return dispatch_stream(open_stream, &request);
}

void tiku_term_stream_close(int handle)
{
    struct stream_transfer request = {.handle = handle};
    (void)dispatch_stream(close_stream, &request);
}

void tiku_term_stream_write(int handle, const char *bytes, size_t length)
{
    struct stream_transfer transfer = {.handle = handle, .input = bytes, .size = length};
    (void)dispatch_stream(write_stream, &transfer);
}

int tiku_term_stream_read(int handle, char *bytes, size_t size)
{
    struct stream_transfer transfer = {.handle = handle, .output = bytes, .size = size};
    int n = dispatch_stream(read_stream, &transfer);
    if (n >= 0) return n;
    errno = -n;
    return -1;
}

#else
void tiku_term_stream_close(int handle)
{
    if (handle == stream_handle) stream_handle = -1;
    queued = 0;
    surface_terminal_release(handle);
}

static uint32_t open_window(void *ctx, const char *title, int w, int h)
{
    struct {
        uint32_t type, length, id;
        int32_t w, h;
        char title[TIKU_REMOTE_TITLE];
    } packet = {TIKU_RMSG_OPEN, 12 + TIKU_REMOTE_TITLE, 1, w, h, {0}};
    (void)ctx;
    snprintf(packet.title, sizeof packet.title, "%s", title);
    return tiku_remote_receive(session, (unsigned char *)&packet, sizeof packet) == 1 ? 1 : 0;
}

static void damage_rows(tiku_remote_window_t *window, int top, int end)
{
    if (top < 0) top = 0;
    if (end > height) end = height;
    if (end <= top) return;
    tiku_rect_t band = {0, top, width, end - top};
    window->damage = window->damage.w ? tiku_rect_union(window->damage, band) : band;
    changed |= TIKU_REMOTE_REGION;
}

static int frame(void *ctx, uint32_t id, const uint32_t *px, int w, int h)
{
    tiku_remote_window_t *window = &session->win[0];
    (void)ctx;
    if (app && window->local_pixels == px && w == width && h == height) {
        int top, end;
        tiku_term_frame_band(app, &top, &end);
        damage_rows(window, top, end);
        return 0;
    }
    if (!tiku_remote_frame_borrow(session, id, w, h, px, NULL)) return -1;
    window->text_input = 1;
    width = w;
    height = h;
    window->damage = (tiku_rect_t){0, 0, w, h};
    changed = 1;
    return 0;
}

static int sizeable(void *ctx, uint32_t id)
{
    uint32_t packet[] = {TIKU_RMSG_SIZEABLE, 4, id};
    (void)ctx;
    int ok = tiku_remote_receive(session, (unsigned char *)packet, sizeof packet) == 1;
    changed |= ok;
    return ok ? 0 : -1;
}

static int send_message(void *ctx, const tiku_msg_t *message)
{
    unsigned char packet[256];
    size_t n = message ? tiku_msg_flat_size(message) : 0;
    uint32_t header[2];

    (void)ctx;
    if (!session || !n || n > sizeof packet - sizeof header) return 0;
    header[0] = TIKU_RMSG_SAY;
    header[1] = (uint32_t)n;
    memcpy(packet, header, sizeof header);
    if (!tiku_msg_flatten(message, packet + sizeof header, n, NULL)) return 0;
    int r = tiku_remote_receive(session, packet, sizeof header + n) == 1;
    changed |= r;
    return r;
}

static int menus(void *ctx, uint32_t id, const tiku_menuset_t *set)
{
    struct {
        uint32_t type, length, id;
        tiku_menuset_t set;
    } packet = {TIKU_RMSG_MENUS, 4 + sizeof *set, id, *set};
    (void)ctx;
    return tiku_remote_receive(session, (unsigned char *)&packet, sizeof packet) == 1;
}

static int dispatch(void *ctx, uint32_t type, const void *bytes, uint32_t length)
{
    uint32_t id;
    (void)ctx;
    if (!app || !bytes || length < sizeof id || closing) return 0;
    memcpy(&id, bytes, sizeof id);
    if (id != 1) return 0;
    const unsigned char *payload = (const unsigned char *)bytes + sizeof id;
    if (type == TIKU_RMSG_EVENT && length == 4 + sizeof(tiku_event_t)) {
        tiku_event_t e;
        memcpy(&e, payload, sizeof e);
        closing = tiku_term_app.event(app, &e);
    } else if (type == TIKU_RMSG_PICK && length == 8) {
        int32_t command;
        memcpy(&command, payload, 4);
        closing = tiku_term_app.pick(app, id, command);
    } else if (type == TIKU_RMSG_CLOSED && length == 4) {
        closing = 1;
    } else return 0;
    return 1;
}

void surface_terminal_bind(tiku_remote_listener_t *owner) { listener = owner; }

int surface_terminal_start(void)
{
    static const tiku_app_services_t services = {
        .open = open_window, .frame = frame, .menus = menus,
        .sizeable = sizeable, .send_message = send_message
    };
    if (!listener) return 0;
    if (app && !closing) {
        uint32_t raise[] = {TIKU_RMSG_RAISE, 4, 1};
        changed |= tiku_remote_receive(session, (unsigned char *)raise, sizeof raise) == 1;
        return 1;
    }
    if (session) return 0;
    session = tiku_remote_attach(listener, dispatch, NULL);
    if (!session) return 0;
    snprintf(session->name, sizeof session->name, "Terminal");
    session->features = TIKU_FEAT_TEXT_V2;
    if (tiku_term_app.start(&app, &services) != 0 || !session->win[0].local_pixels) {
        surface_terminal_stop();
        return 0;
    }
    changed = 1;
    return 1;
}

/** @brief Open or raise Terminal and submit @p command to its shell stream. */
int surface_terminal_run(const char *command)
{
    if (!command || !command[0]) return 0;
    if (!surface_terminal_start() || stream_handle < 0) return 0;
    tiku_term_stream_write(stream_handle, command, strlen(command));
    changed = 1;
    return 1;
}

void surface_terminal_stop(void)
{
    if (session) tiku_remote_detach(session);
    if (app) tiku_term_app.stop(app);
    app = NULL;
    session = NULL;
    stream_handle = -1;
    closing = 0;
    width = height = 0;
    changed = 1;
}

int surface_terminal_poll(void)
{
    if (closing) surface_terminal_stop();
    else if (app) tiku_term_app.tick(app, surface_os_time());
    int result = changed;
    changed = 0;
    return result;
}
#endif
