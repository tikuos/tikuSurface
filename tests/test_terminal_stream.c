/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_terminal_stream.c - Terminal stream tests
 *
 * Tracks ownership of buffered input as the shell consumes it over successive
 * calls.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "terminal.h"
#include "bridge_os.h"
#include "tiku_term_stream.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#if SURFACE_APP_PROCESSES
#include "../platform/tikuos/app_worker.h"

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static unsigned caller;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

unsigned surface_app_worker_id(void) { return caller; }
#endif

static int active, generation, writable;
static char accepted[16];
static size_t count;

int surface_os_desktop_call(int (*operation)(void *), void *argument)
{
#if SURFACE_APP_PROCESSES
    unsigned prior = caller;
    caller = 0;
    int rc = operation(argument);
    caller = prior;
    return rc;
#else
    return operation(argument);
#endif
}

int surface_terminal_claim(void *storage)
{
    assert(storage);
    if (active) return -1;
    return active = ++generation;
}

int surface_terminal_write(int handle, const void *bytes, size_t size)
{
    if (handle != active) return -1;
    if (!writable) return 0;
    assert(size <= sizeof accepted - count);
    memcpy(accepted + count, bytes, size);
    count += size;
    return (int)size;
}

int surface_terminal_read(int handle, void *out, size_t capacity, unsigned *lost)
{
    (void)out;
    (void)capacity;
    *lost = 0;
    return handle == active ? 0 : -1;
}

int surface_terminal_interrupt(int handle) { return handle == active; }
void surface_terminal_release(int handle) { if (handle == active) active = 0; }

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    char scratch[128];
    int first = tiku_term_stream_open();
    assert(first > 0);
    tiku_term_stream_write(first, "first", 5);
    assert(tiku_term_stream_open() < 0);
    writable = 1;
    assert(tiku_term_stream_read(first, scratch, sizeof scratch) == -1 && errno == EAGAIN);
    assert(count == 5 && !memcmp(accepted, "first", count));
    tiku_term_stream_close(first);

    writable = 0;
    int next = tiku_term_stream_open();
    assert(next > first);
    tiku_term_stream_write(next, "next", 4);
    tiku_term_stream_close(first);
    tiku_term_stream_write(first, "old", 3);
    assert(tiku_term_stream_read(first, scratch, sizeof scratch) == -1 && errno == EBADF);
    writable = 1;
    assert(tiku_term_stream_read(next, scratch, sizeof scratch) == -1 && errno == EAGAIN);
    assert(count == 9 && !memcmp(accepted, "firstnext", count));
#if SURFACE_APP_PROCESSES
    caller = 1;
    tiku_term_stream_write(next, "x", 1);
    assert(count == 9);
    assert(tiku_term_stream_read(next, scratch, sizeof scratch) == -1 && errno == EBADF);
    tiku_term_stream_close(next);
    assert(active == next);
    caller = 0;
#endif
    tiku_term_stream_close(next);
    assert(!active);
#if SURFACE_APP_PROCESSES
    caller = 1;
    int abandoned = tiku_term_stream_open();
    assert(abandoned > next);
    writable = 0;
    tiku_term_stream_write(abandoned, "drop", 4);
    caller = 2;
    assert(tiku_term_stream_open() < 0);
    caller = 0;
    surface_app_terminal_retire(2);
    assert(active == abandoned);
    surface_app_terminal_retire(1);
    assert(!active);
    caller = 2;
    int fresh = tiku_term_stream_open();
    writable = 1;
    assert(fresh > abandoned);
    tiku_term_stream_close(abandoned);
    assert(tiku_term_stream_read(fresh, scratch, sizeof scratch) == -1 && errno == EAGAIN);
    assert(count == 9 && active == fresh);
    tiku_term_stream_close(fresh);
    assert(!active);
#endif
    puts("PASS Terminal queued input across refused opens, stale operations and a new shell claim");
}
