/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_basic_jobs.c - Native BASIC job tests
 *
 * Supplies controlled interpreter mode events to the native BASIC job service.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <assert.h>
#include <basic/tiku_basic.h>
#include <shell/tiku_shell_io.h>
#include <string.h>
#include <tiku_app_basic.h>

extern int basic_consumer_check(void);

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static tiku_basic_job_t *job;
static const tiku_shell_io_t *stream;
static int depth, busy_loop;
#if SURFACE_APP_PROCESSES
#include "../../platform/tikuos/app_worker.h"
static unsigned worker;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

unsigned surface_app_worker_id(void)
{
    assert(!depth);
    return worker;
}
#endif

int tiku_thread_call(int (*fn)(void *), void *arg)
{
    ++depth;
    int result = fn(arg);
    --depth;
    return result;
}

int tiku_basic_job_start_owned(const char *source, const tiku_shell_io_t *io,
                              tiku_basic_job_t *requested)
{
    assert(depth > 0 && !job);
    if (!strcmp(source, "invalid")) {
        io->putc('?');
        return -1;
    }
    job = requested;
    job->state = TIKU_BASIC_JOB_RUNNING;
    stream = io;
    busy_loop = !strcmp(source, "10 GOTO 10");
    return 0;
}

void tiku_basic_mode_tick(void)
{
    assert(depth > 0 && job);
    if (busy_loop) return;
    for (const char *p = "42\n"; *p; ++p) stream->putc(*p);
    job->state = TIKU_BASIC_JOB_DONE;
    job = NULL;
}

void tiku_basic_job_stop_owned(tiku_basic_job_t *requested)
{
    assert(depth > 0);
    if (job == requested) {
        job->state = TIKU_BASIC_JOB_STOPPED;
        job = NULL;
    }
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    const tiku_app_basic_service_t *api = tiku_app_basic_v1();
    assert(basic_consumer_check() == 0);
    char long_source[8194];
    memset(long_source, ' ', sizeof long_source - 1);
    long_source[sizeof long_source - 1] = 0;
    assert(api->submit(long_source, NULL, 0) == 0);
    int a = api->submit("10 GOTO 10", NULL, 0);
    assert(a > 0 && api->read(a, NULL, 1) == TIKU_APP_BASIC_BAD_READ);
    assert(api->read(a, long_source, 0) == TIKU_APP_BASIC_BAD_READ);
    assert(api->read(a, long_source, 1) == TIKU_APP_BASIC_AGAIN);
    api->close(a);
#if SURFACE_APP_PROCESSES
    worker = 1;
    int first = api->submit("10 GOTO 10", NULL, 0);
    assert(first > 0);
    worker = 2;
    assert(api->status(first) == TIKU_APP_BASIC_INVALID);
    assert(api->read(first, long_source, 1) == TIKU_APP_BASIC_BAD_READ);
    api->close(first);
    worker = 1;
    assert(api->status(first) == TIKU_APP_BASIC_RUNNING);
    surface_app_basic_retire(2);
    assert(api->status(first) == TIKU_APP_BASIC_RUNNING);
    surface_app_basic_retire(1);
    assert(api->status(first) == TIKU_APP_BASIC_INVALID);
    int second = api->submit("PRINT 6*7", NULL, 0);
    assert(second > first);
    api->close(first);
    assert(api->read(second, long_source, 3) == 3);
    assert(!memcmp(long_source, "42\n", 3));
    surface_app_basic_retire(1);
    worker = 2;
    assert(api->submit("10 GOTO 10", NULL, 0) > second);
    surface_app_basic_retire(2);
#endif
    return 0;
}
