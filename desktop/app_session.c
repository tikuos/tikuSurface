/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_session.c - Installed application sessions
 *
 * Runs installed descriptors on workers and carries window messages through
 * Stomme sessions.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_session.h"
#include "app_files.h"
#include "bridge_os.h"
#include "tiku_trk_package.h"
#include "tiku_window.h"
#include "tiku_clipboard.h"
#include "tiku_dl.h"
#include "../platform/tikuos/app_worker.h"
#include "../platform/tikuos/runtime.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

struct session;
struct request {
    int (*dispatch)(struct session *, void *);
    void *arg;
    int result;
};

typedef struct session {
    tiku_remote_session_t *remote;
    const tiku_app_descriptor_t *app;
    unsigned slot;
    int detached;
    int widget;             /**< The package is in the "widgets" category */
    int full_damage;
    atomic_int stopping;
    _Atomic(struct request *) pending;
    char document[512];
    unsigned next_id, windows;
    char *clipboard;
    size_t clip_capacity;
    unsigned clip_stamp;
} session_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_remote_listener_t *listener;
static struct request claimed;
static session_t sessions[SURFACE_APP_WORKERS];

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Test whether the desktop has answered the worker's request. */
static int answered(void *ctx)
{
    session_t *s = ctx;
    return !atomic_load(&s->pending);
}

/** @brief Test whether the session is shutting down. */
static int stopping(void *ctx)
{
    session_t *s = ctx;
    return atomic_load(&s->stopping);
}

/* The worker retains its arguments until the desktop has copied the request. */
static int call(session_t *s, int (*dispatch)(session_t *, void *), void *arg)
{
    struct request request = {dispatch, arg, 0};
    if (stopping(s)) return 0;
    atomic_store(&s->pending, &request);
    if (stopping(s)) {
        struct request *queued = &request;
        atomic_compare_exchange_strong(&s->pending, &queued, NULL);
    }
    surface_os_desktop_wake();
    while (!answered(s)) surface_app_worker_wait(s->slot, answered, s, 0, 0);
    return request.result;
}

/** @brief Resolve a window identifier in this session. */
static tiku_remote_window_t *published_window(session_t *s, uint32_t id)
{
    for (unsigned i = 0; i < TIKU_REMOTE_WINDOWS; ++i) {
        tiku_remote_window_t *win = &s->remote->win[i];
        if (win->opened && win->win_id == id) return win;
    }
    return NULL;
}

/* Window reconciliation clips the accumulated damage to the content bounds. */
static void damage_window(session_t *s, tiku_remote_window_t *win, tiku_rect_t rect)
{
    if (!win || !win->window) return;
    tiku_window_set_opaque(win->window, 1);
    s->full_damage = 0;
    win->damage = tiku_rect_union(win->damage, rect);
}

struct packet { void *data; size_t bytes; };
/** @brief Dispatch an incoming window packet on the desktop thread. */
static int receive(session_t *s, void *arg)
{
    struct packet *p = arg;
    int accepted = tiku_remote_receive(s->remote, p->data, p->bytes) == 1;
    if (accepted && p->bytes >= 20) {
        uint32_t header[5];
        memcpy(header, p->data, sizeof header);
        if (header[0] == TIKU_RMSG_DRAW || header[0] == TIKU_RMSG_FRAME)
            damage_window(s, published_window(s, header[2]),
                          (tiku_rect_t){0, 0, TIKU_REMOTE_MAX_DIM, TIKU_REMOTE_MAX_DIM});
        /* The widget's own PLACE follows in a later turn.  The Desktop would
         * show the window as a program's, without content, until then. */
        if (header[0] == TIKU_RMSG_OPEN && header[2] == 1 && s->widget) {
            tiku_remote_window_t *win = published_window(s, 1);
            if (win) win->wants_place = TIKU_APP_PLACE_NOTE;
        }
    }
    return accepted;
}

/** @brief Submit a packet from the application worker to the desktop. */
static int send_packet(session_t *s, void *data, size_t size)
{
    struct packet packet = {data, size};
    return call(s, receive, &packet);
}

/** @brief Request a window and return its session identifier. */
static uint32_t open_window(void *ctx, const char *title, int w, int h)
{
    session_t *s = ctx;
    if (s->next_id == UINT32_MAX) return 0;
    struct { uint32_t type, bytes, id; int32_t w, h; char title[TIKU_REMOTE_TITLE]; }
        packet = {TIKU_RMSG_OPEN, 12 + TIKU_REMOTE_TITLE, ++s->next_id, w, h, {0}};
    snprintf(packet.title, sizeof packet.title, "%s", title);
    if (!send_packet(s, &packet, sizeof packet)) return 0;
    ++s->windows;
    return packet.id;
}

struct pixels { uint32_t id; int w, h; const uint32_t *px; };
/** @brief Copy the submitted pixel buffer into the desktop window. */
static int copy_frame(session_t *s, void *arg)
{
    const struct pixels *f = arg;
    tiku_remote_window_t *win = published_window(s, f->id);
    if (win && win->frame && !win->local_pixels && !win->description[0] &&
        f->px && f->w > 0 && f->h > 0 && f->w == win->fw && f->h == win->fh) {
        size_t stride = (size_t)f->w;
        size_t row_bytes = stride * sizeof *f->px;
        int first = 0, end = f->h;
        while (first < end && !memcmp(win->frame + first * stride, f->px + first * stride, row_bytes))
            ++first;
        while (end > first && !memcmp(win->frame + (end-1)*stride, f->px + (end-1)*stride, row_bytes))
            --end;
        int left = f->w, right = 0;
        for (int y = first; y < end && (left || right < f->w); ++y) {
            const uint32_t *saved = win->frame + y * stride, *next = f->px + y * stride;
            int x = 0;
            while (x < left && saved[x] == next[x]) ++x;
            left = x;
            x = f->w;
            while (x > right && saved[x - 1] == next[x - 1]) --x;
            right = x;
        }
        if (end > first)
            memcpy(win->frame + first * stride, f->px + first * stride, (end - first) * row_bytes);
        win->list_fresh = 1;
        tiku_dl_free(win->list);
        win->list = NULL;
        damage_window(s, win, (tiku_rect_t){left, first, right > left ? right-left : 0, end-first});
        return 1;
    }
    int accepted = tiku_remote_frame_copy(s->remote, f->id, f->w, f->h, f->px);
    if (accepted) damage_window(s, win, (tiku_rect_t){0, 0, TIKU_REMOTE_MAX_DIM, TIKU_REMOTE_MAX_DIM});
    return accepted;
}

/** @brief Submit a complete pixel buffer from the worker. */
static int frame(void *ctx, uint32_t id, const uint32_t *px, int w, int h)
{
    struct pixels f = {id, w, h, px};
    return call(ctx, copy_frame, &f) ? 0 : -1;
}

struct drawing { struct pixels frame; const tiku_dl_t *list; };

/* The worker supplies the pixels it rendered and the list that describes them.
 * Retain desktop-owned copies before the worker can draw its next frame. */
static int copy_drawing(session_t *s, void *arg)
{
    const struct drawing *drawing = arg;
    struct pixels pixels = drawing->frame;
    tiku_dl_t *owned = tiku_dl_new();
    if (owned && !tiku_dl_append(owned, drawing->list)) {
        tiku_dl_free(owned);
        owned = NULL;
    }
    if (!copy_frame(s, &pixels)) {
        tiku_dl_free(owned);
        return 0;
    }
    tiku_remote_window_t *win = published_window(s, pixels.id);
    if (win) win->list = owned;
    else tiku_dl_free(owned);
    return 1;
}

/** @brief Send drawing commands and their backing pixels to the desktop. */
static int present(void *ctx, uint32_t id, const tiku_dl_t *dl, const uint32_t *px, int w, int h)
{
    if (w < 1 || h < 1 || w > TIKU_REMOTE_MAX_DIM || h > TIKU_REMOTE_MAX_DIM) return 0;
    if (dl && !tiku_dl_misses(dl)) {
        size_t n = tiku_dl_flat_size(dl);
        if (n && n < 2u * (size_t)w * h) {
            if (px) {
                struct drawing drawing = {{id, w, h, px}, dl};
                return call(ctx, copy_drawing, &drawing);
            }
            uint32_t *packet = malloc(20+n);
            if (packet) {
                uint32_t header[] = {TIKU_RMSG_DRAW, 12+n, id, w, h};
                memcpy(packet, header, sizeof header);
                int sent = tiku_dl_flatten(dl, packet+5, n, NULL) && send_packet(ctx, packet, 20+n);
                free(packet);
                if (sent) return 1;
            }
        }
    }
    return frame(ctx, id, px, w, h) == 0;
}

/** @brief Send a window operation that takes an identifier and no payload. */
static int window_op(session_t *s, uint32_t type, uint32_t id)
{
    uint32_t p[] = {type, 4, id};
    return send_packet(s, p, sizeof p);
}

/** @brief Request closure of a session window. */
static void close_window(void *ctx, uint32_t id)
{
    session_t *s = ctx;
    if (window_op(s, TIKU_RMSG_CLOSE, id) && s->windows) --s->windows;
}

/** @brief Enable interactive resizing for the specified window. */
static int sizeable(void *ctx, uint32_t id)
{
    return window_op(ctx, TIKU_RMSG_SIZEABLE, id) ? 0 : -1;
}

/** @brief Apply the application's window title and geometry. */
static int configure(void *ctx, uint32_t id, const char *title, int w, int h, int resize, int zoom)
{
    if (!id || w < 0 || h < 0 || w > TIKU_REMOTE_MAX_DIM || h > TIKU_REMOTE_MAX_DIM ||
        (!w != !h)) return 0;
    struct {
        uint32_t type, bytes, id;
        int32_t width, height, resize, zoom;
        char title[TIKU_REMOTE_TITLE];
    } packet = {TIKU_RMSG_CONFIGURE, 20 + TIKU_REMOTE_TITLE, id, w, h, !!resize, !!zoom, {0}};
    snprintf(packet.title, sizeof packet.title, "%s", title ? title : "");
    return send_packet(ctx, &packet, sizeof packet);
}

/** @brief Request that the window move to the front. */
static int raise_window(void *ctx, uint32_t id)
{
    return window_op(ctx, TIKU_RMSG_RAISE, id);
}

/** @brief Request placement according to the application's window role. */
static int place(void *ctx, uint32_t id, int role)
{
    uint32_t p[] = {TIKU_RMSG_PLACE, 8, id, role};
    return send_packet(ctx, p, sizeof p) ? 0 : -1;
}

/** @brief Publish application menus for a session window. */
static int menus(void *ctx, uint32_t id, const tiku_menuset_t *set)
{
    struct { uint32_t type, bytes, id; tiku_menuset_t set; } *p = malloc(sizeof *p);
    if (!p) return -1;
    p->type = TIKU_RMSG_MENUS;
    p->bytes = 4 + sizeof *set;
    p->id = id;
    p->set = *set;
    int ok = send_packet(ctx, p, sizeof *p);
    free(p);
    return ok ? 0 : -1;
}

/** @brief Forward an application message to the desktop. */
static int say(void *ctx, const tiku_msg_t *message)
{
    size_t n = tiku_msg_flat_size(message);
    if (!n || n > UINT32_MAX-8) return 0;
    uint32_t *p = malloc(8+n);
    if (!p) return 0;
    p[0] = TIKU_RMSG_SAY;
    p[1] = n;
    int ok = tiku_msg_flatten(message, p+2, n, NULL) && send_packet(ctx, p, 8+n);
    free(p);
    return ok;
}

/** @brief Ask the desktop to display a file selection panel. */
static int pick(void *ctx, uint32_t id, int mode, const char *start, const char *name)
{
    tiku_msg_t *m = tiku_msg_new(TIKU_MSG_PICK);
    int ok = m && tiku_msg_add_int32(m, "window", id) && tiku_msg_add_int32(m, "mode", mode) &&
             (!start || tiku_msg_add_string(m, "start", start)) &&
             (!name || tiku_msg_add_string(m, "name", name)) && say(ctx, m);
    tiku_msg_free(m);
    return ok;
}

/** @brief Update the desktop clipboard on behalf of the application. */
static int set_clip(session_t *s, void *arg)
{
    (void)s;
    return tiku_clipboard_import(arg, strlen(arg));
}

/** @brief Submit text to the clipboard from the worker. */
static int clip_set(void *ctx, const char *text)
{
    return call(ctx, set_clip, (void *)(text ? text : ""));
}

/** @brief Copy the current desktop clipboard contents into the session. */
static int get_clip(session_t *s, void *arg)
{
    s->full_damage = 0;
    size_t *needed = arg;
    *needed = tiku_clipboard_length()+1;
    if (*needed > s->clip_capacity) return 0;
    memcpy(s->clipboard, tiku_clipboard_text(), *needed);
    s->clip_stamp = tiku_clipboard_stamp();
    return 1;
}

/** @brief Return the session copy and report the clipboard revision. */
static const char *clip_text(void *ctx, unsigned *stamp)
{
    session_t *s = ctx;
    size_t needed = 0;
    for (;;) {
        if (call(s, get_clip, &needed)) {
            if (stamp) *stamp = s->clip_stamp;
            return s->clipboard;
        }
        if (needed <= s->clip_capacity) return "";
        char *p = realloc(s->clipboard, needed);
        if (!p) return "";
        s->clipboard = p;
        s->clip_capacity = needed;
    }
}

/** @brief Dispatch a session packet to the matching application callback. */
static int event(session_t *s, void *state, unsigned char *p, size_t n)
{
    uint32_t type, id;
    if (n < 8) return 0;
    memcpy(&type, p, 4);
    if (type == TIKU_RMSG_TELL) {
        tiku_msg_t *m = tiku_msg_unflatten(p+4, n-4, NULL);
        if (!m) return 0;
        if (tiku_msg_what(m) == TIKU_MSG_PICKED && s->app->picked) {
            const char *path = tiku_msg_find_string(m, "path", 0);
            int32_t win;
            if (path && tiku_msg_find_int32(m, "window", 0, &win)) s->app->picked(state, win, path);
        }
        if (s->app->message) s->app->message(state, m);
        tiku_msg_free(m);
        return 0;
    }
    memcpy(&id, p+4, 4);
    if (type == TIKU_RMSG_EVENT && n == 8+sizeof(tiku_event_t)) {
        tiku_event_t e;
        memcpy(&e, p+8, sizeof e);
        return tiku_app_deliver_event(s->app, state, id, &e);
    }
    if (type == TIKU_RMSG_PICK && n == 12 && s->app->pick) {
        int32_t choice;
        memcpy(&choice, p+8, 4);
        return s->app->pick(state, id, choice);
    }
    if (type == TIKU_RMSG_CLOSED && n == 8) {
        if (s->app->closed) s->app->closed(state, id);
        if (s->windows) --s->windows;
    }
    return 0;
}

/** @brief Execute the application lifecycle on its worker thread. */
static void run(void *ctx)
{
    session_t *s = ctx;
    tiku_app_services_t services = {.ctx=s, .open=open_window, .close=close_window,
        .frame=frame, .present=present, .menus=menus, .pick=pick, .place=place,
        .sizeable=sizeable, .configure=configure, .raise_window=raise_window, .send_message=say,
        .clip_set=clip_set, .clip_text=clip_text, .startup_document=*s->document ? s->document : NULL};
    void *state = NULL;
    if (s->app->start && s->app->start(&state, &services) == 0) {
        uint64_t next_tick = 0;
        while (s->windows && !stopping(s)) {
            unsigned char input[SURFACE_APP_INPUT_BYTES];
            int n = surface_app_worker_read(s->slot, input, sizeof input);
            if (n > 0 && event(s, state, input, n)) break;
            unsigned timeout_us = 0;
            if (s->app->tick) {
                uint64_t now = surface_os_time();
                if (now >= next_tick) {
                    next_tick = now + 75000;
                    s->app->tick(state, now);
                    now = surface_os_time();
                }
                if (now >= next_tick) continue;
                timeout_us = (unsigned)(next_tick - now);
            }
            if (!n && s->windows)
                surface_app_worker_wait(s->slot, stopping, s, 1, timeout_us);
        }
        if (s->app->stop) s->app->stop(state);
    } else if (!s->app->start && s->app->run) {
        char *argv[] = {(char *)s->app->id, s->document, NULL};
        (void)s->app->run(*s->document ? 2 : 1, argv);
    }
    surface_app_retire_files();
    free(s->clipboard);
    s->clipboard = NULL;
    s->clip_capacity = 0;
}

/* Shutdown and dispatch run on the desktop worker. A nested shutdown during
 * dispatch leaves the claimed request with its caller until dispatch returns. */
static void stop_session(session_t *s)
{
    atomic_store(&s->stopping, 1);
    struct request *queued = atomic_load(&s->pending);
    if (queued && queued != &claimed)
        atomic_compare_exchange_strong(&s->pending, &queued, NULL);
    surface_app_worker_wake(s->slot);
}

/** @brief Queue a desktop message for the application worker. */
static int deliver(void *ctx, uint32_t type, const void *data, uint32_t n)
{
    session_t *s = ctx;
    if (stopping(s)) return 0;
    if (type == TIKU_RMSG_SHUTDOWN) {
        stop_session(s);
        return 1;
    }
    int ok = surface_app_worker_send(s->slot, type, data, n);
    if (!ok && type == TIKU_RMSG_CLOSED) {
        stop_session(s);
    }
    return ok;
}

/** @brief Whether the installed package @p id is in the "widgets" category. */
static int widget_package(const char *id)
{
    tiku_manifest_t manifest;

    for (unsigned i = 0; tiku_trk_package_manifest(i, &manifest); ++i)
        if (!strcmp(manifest.id, id)) return !strcmp(manifest.category, "widgets");
    return 0;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int tiku_trk_package_launch(const char *id, const char *path)
{
    if (!listener || (path && strlen(path) >= sizeof sessions[0].document)) return 0;
    session_t *free_slot = NULL;
    for (unsigned i=0; i<SURFACE_APP_WORKERS; ++i) {
        session_t *s = &sessions[i];
        if (!s->app) {
            if (!free_slot) free_slot = s;
        } else if (!s->detached && !strcmp(id, s->app->id)) {
            for (unsigned j=0; s->remote && !path && j<TIKU_REMOTE_WINDOWS; ++j) {
                if (s->remote->win[j].opened) {
                    uint32_t p[] = {TIKU_RMSG_RAISE, 4, s->remote->win[j].win_id};
                    return tiku_remote_receive(s->remote, (void *)p, sizeof p) == 1;
                }
            }
            return 0;
        }
    }
    session_t *s = free_slot;
    if (!s) return 0;
    const tiku_app_descriptor_t *app = tiku_trk_package_open(id);
    if (!app) return 0;
    s->slot = (unsigned)(s - sessions);
    atomic_store(&s->stopping, 0);
    s->next_id = s->windows = 0;
    strcpy(s->document, path ? path : "");
    s->app = app;
    s->widget = widget_package(id);
    s->remote = tiku_remote_attach(listener, deliver, s);
    if (s->remote) {
        snprintf(s->remote->name, sizeof s->remote->name, "%s", app->name);
        s->remote->features = TIKU_FEAT_TEXT_V2;
        if (surface_app_worker_start(s->slot, id, app, run, stopping, s) >= 0) return 1;
        tiku_remote_detach(s->remote);
        s->remote = NULL;
    }
    tiku_trk_package_close(app);
    s->app = NULL;
    return 0;
}

int surface_app_sessions_poll(void)
{
    int changed = 0;
    for (unsigned i=0; i<SURFACE_APP_WORKERS; ++i) {
        session_t *s=&sessions[i];
        if (!s->app) continue;
        if (s->detached) {
            if (surface_app_worker_done(i)) {
                s->app = NULL;
                s->detached = 0;
                changed = 1;
            }
            continue;
        }
        struct request *request = atomic_load(&s->pending);
        if (request && request != &claimed && atomic_compare_exchange_strong(&s->pending, &request, &claimed)) {
            s->full_damage = 1;
            request->result = stopping(s) ? 0 : request->dispatch(s, request->arg);
            atomic_store(&s->pending, NULL);
            surface_app_worker_wake(i);
            changed |= s->full_damage;
        }
        if (!surface_app_worker_done(i)) continue;
        int mapped = 0;
        for (unsigned j=0; s->remote && j<TIKU_REMOTE_WINDOWS; ++j) {
            tiku_remote_window_t *w = &s->remote->win[j];
            if (w->opened) {
                uint32_t p[] = {TIKU_RMSG_CLOSE, 4, w->win_id};
                (void)tiku_remote_receive(s->remote, (void *)p, sizeof p);
            }
            if (w->window || w->reap) mapped = 1;
        }
        changed = 1;
        if (mapped) continue;
        if (s->remote) tiku_remote_detach(s->remote);
        tiku_trk_package_close(s->app);
        s->app = NULL;
        s->remote = NULL;
    }
    return changed;
}

void surface_app_sessions_bind(tiku_remote_listener_t *owner)
{
    listener = owner;
    if (!owner) {
        for (unsigned i=0; i<SURFACE_APP_WORKERS; ++i) {
            session_t *s = &sessions[i];
            if (!s->app || s->detached) continue;
            stop_session(s);
            if (s->remote) {
                tiku_remote_detach(s->remote);
                s->remote = NULL;
            }
            s->detached = 1;
            surface_app_worker_detach(i, s->app);
        }
    }
}
