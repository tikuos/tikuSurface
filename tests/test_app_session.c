/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_app_session.c - Installed application session tests
 *
 * Runs a scripted package through the session of an installed application
 * and checks what the desktop knows of its windows after each poll.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_session.h"
#include "app_files.h"
#include "bridge_os.h"
#include "tiku_alert.h"
#include "tiku_font.h"
#include "tiku_trk_package.h"
#include "../platform/tikuos/app_worker.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

#define WINDOWS 3

/** @brief The state of the session's first windows after one poll. */
typedef struct { int opened[WINDOWS], place[WINDOWS]; } seen_t;

static tiku_remote_listener_t remote;
static seen_t seen[16];
static unsigned polls;
static void (*worker_entry)(void *);
static void *worker_ctx;
static int worker_ended;

/* The script of the package under test. */
static int asks_place;

/** @brief Poll the sessions once and take the places asked for, as a turn
 *         of the desktop does. */
static void turn(void)
{
    (void)surface_app_sessions_poll();
    assert(polls < sizeof seen / sizeof seen[0]);
    for (unsigned i = 0; i < WINDOWS; i++) {
        tiku_remote_window_t *win = &remote.session[0].win[i];
        seen[polls].opened[i] = win->opened;
        seen[polls].place[i] = win->wants_place;
        win->wants_place = 0;
    }
    polls++;
}

unsigned surface_app_worker_id(void) { return 1; }
void surface_app_retire_files(void) { }
void surface_app_worker_wake(unsigned slot) { (void)slot; }
void surface_app_worker_detach(unsigned slot, const void *app) { (void)slot; (void)app; }
int surface_app_worker_done(unsigned slot) { (void)slot; return worker_ended; }
void surface_os_desktop_wake(void) { }
uint64_t surface_os_time(void) { return 0; }

int surface_app_worker_start(unsigned slot, const char *name, const void *descriptor,
                             void (*entry)(void *), int (*stopping)(void *), void *ctx)
{
    (void)name; (void)descriptor; (void)stopping;
    worker_entry = entry;
    worker_ctx = ctx;
    worker_ended = 0;
    return (int)slot;
}

int surface_app_worker_send(unsigned slot, uint32_t type, const void *data, size_t bytes)
{ (void)slot; (void)type; (void)data; (void)bytes; return 1; }
int surface_app_worker_read(unsigned slot, void *out, size_t bytes)
{ (void)slot; (void)out; (void)bytes; return 0; }

/* What a display list draws with; the scripted package sends none. */
const tiku_font_t *tiku_font_styled(const tiku_font_t *f, unsigned style)
{ (void)f; (void)style; assert(0); return NULL; }
const tiku_font_t *tiku_font_mono_stream(unsigned id) { (void)id; assert(0); return NULL; }
void tiku_alert_icon_draw(tiku_surface_t *s, int cx, int cy, tiku_alert_kind_t kind)
{ (void)s; (void)cx; (void)cy; (void)kind; assert(0); }

/** @brief The worker waits for an answer: the desktop has its turns. */
void surface_app_worker_wait(unsigned slot, int (*ready)(void *), void *ctx, int input,
                             unsigned timeout_us)
{
    (void)slot; (void)input; (void)timeout_us;
    while (!ready(ctx)) turn();
}

/** @brief Open two windows, and place the first as a widget when asked to. */
static int start(void **state, const tiku_app_services_t *services)
{
    uint32_t first = services->open(services->ctx, "First", 200, 100), second;

    *state = NULL;
    assert(first == 1);
    if (asks_place)
        assert(services->place(services->ctx, first, TIKU_APP_PLACE_NOTE) == 0);
    second = services->open(services->ctx, "Second", 100, 50);
    assert(second == 2);
    services->close(services->ctx, second);
    services->close(services->ctx, first);
    return 0;
}

static const tiku_app_descriptor_t packages[] = {
    { .id = "org.test.program", .name = "Program", .start = start },
    { .id = "org.test.widget", .name = "Widget", .start = start },
};
static const char *const categories[] = { "utilities", "widgets" };

int tiku_trk_package_manifest(unsigned index, tiku_manifest_t *out)
{
    if (index >= 2) return 0;
    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", packages[index].id);
    snprintf(out->category, sizeof out->category, "%s", categories[index]);
    return 1;
}

const tiku_app_descriptor_t *tiku_trk_package_open(const char *id)
{
    for (unsigned i = 0; i < 2; i++)
        if (!strcmp(id, packages[i].id)) return &packages[i];
    return NULL;
}

void tiku_trk_package_close(const tiku_app_descriptor_t *app) { (void)app; }

/** @brief Run package @p id from its launch to its end. */
static void run_package(const char *id, int place)
{
    asks_place = place;
    polls = 0;
    memset(seen, 0, sizeof seen);
    assert(tiku_trk_package_launch(id, NULL) == 1);
    worker_entry(worker_ctx);
    worker_ended = 1;
    (void)surface_app_sessions_poll();
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief A widget package's first window is a widget's from the poll it
 *         opens in; its second and a program's are not. */
static void widget_from_the_first_poll(void)
{
    run_package("org.test.widget", 1);
    assert(seen[0].opened[0] && seen[0].place[0] == TIKU_APP_PLACE_NOTE);
    assert(!seen[1].opened[1]);
    assert(seen[2].opened[1] && seen[2].place[1] == 0);
    assert(seen[2].place[0] == 0);

    run_package("org.test.program", 0);
    assert(seen[0].opened[0] && seen[0].place[0] == 0);
    assert(seen[1].opened[1] && seen[1].place[1] == 0);

    /* A program may still ask for a widget's window. */
    run_package("org.test.program", 1);
    assert(seen[0].opened[0] && seen[0].place[0] == 0);
    assert(seen[1].place[0] == TIKU_APP_PLACE_NOTE);
}

int main(void)
{
    surface_app_sessions_bind(&remote);
    widget_from_the_first_poll();
    surface_app_sessions_bind(NULL);
    puts("PASS app sessions: a widget package's window is a widget's as it opens");
    return 0;
}
