/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * editor_basic.c - Editor interpreter service
 *
 * Runs BASIC jobs on the kernel thread and makes interpreter output available
 * to Editor.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "editor_basic.h"
#include <kernel/threads/tiku_thread.h>
#include <stdio.h>
#include <string.h>
#include <basic/tiku_basic.h>
#include <shell/tiku_shell_io.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static void *owner;
static tiku_basic_job_t job;
static char output[2048];
static size_t used, consumed;
static int advanced, overflow;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static void capture(char ch)
{
    if (used < sizeof output) output[used++] = ch;
    else overflow = 1;
}

static const tiku_shell_io_t stream = {.putc = capture};

static int start_job(void *source)
{
    return tiku_basic_job_start_owned(source, &stream, &job);
}

static int advance_job(void *arg)
{
    (void)arg;
    tiku_basic_mode_tick();
    return 0;
}

static int stop_job(void *arg)
{
    tiku_basic_job_stop_owned(arg);
    return 0;
}

int surface_editor_basic_start(void *st, const char *source, char *note, size_t cap)
{
    if (owner) { snprintf(note, cap, "BASIC is running another document."); return 0; }
    consumed = used = 0;
    advanced = overflow = 0;
    job = (tiku_basic_job_t){0};
    if (tiku_thread_call(start_job, (void *)source) != 0) {
        snprintf(note, cap, "%.*s", (int)used, output);
        if (cap && !note[0]) snprintf(note, cap, "BASIC could not start.");
        return 0;
    }
    owner = st;
    return 1;
}

ssize_t surface_editor_basic_read(void *st, char *out, size_t cap)
{
    if (st != owner) return 0;
    if (used == consumed) {
        used = consumed = 0;
        if (overflow) {
            static const char notice[] = "[output truncated]\n";
            used = sizeof notice - 1;
            memcpy(output, notice, used);
            overflow = 0;
        } else if (job.state != TIKU_BASIC_JOB_RUNNING) return 0;
        else if (advanced) {
            advanced = 0;
            return -1;
        } else {
            advanced = 1;
            if (tiku_thread_call(advance_job, NULL) < 0) return -1;
        }
    }
    size_t n = used - consumed;
    if (n > cap) n = cap;
    memcpy(out, output + consumed, n);
    consumed += n;
    if (!n && job.state == TIKU_BASIC_JOB_RUNNING) {
        advanced = 0;
        return -1;
    }
    return (ssize_t)n;
}

int surface_editor_basic_result(void *st)
{
    if (owner != st) return -1;
    owner = NULL;
    return job.state == TIKU_BASIC_JOB_DONE ? 1 : -1;
}

void surface_editor_basic_close(void *st)
{
    if (owner == st) {
        (void)tiku_thread_call(stop_job, &job);
        owner = NULL;
    }
}

#if SURFACE_APP_JOBS
#include <tiku_app_basic.h>

static tiku_app_basic_job_t generation;
#if SURFACE_APP_PROCESSES
#include "app_worker.h"
static unsigned job_worker;
#endif

typedef struct {
    const char *source;
    char *buffer;
    uint32_t cap;
    tiku_app_basic_job_t token;
#if SURFACE_APP_PROCESSES
    unsigned worker;
#endif
} basic_request_t;

static int dispatch(int (*fn)(void *), basic_request_t *request)
{
#if SURFACE_APP_PROCESSES
    request->worker = surface_app_worker_id();
#endif
    return tiku_thread_call(fn, request);
}

/* The kernel serializes admission, captured output and the interpreter tick. */
static int submit_request(void *arg)
{
    basic_request_t *r = arg;
    if (!r->source || !*r->source || strnlen(r->source, 8193) > 8192 ||
        generation == INT32_MAX) {
        if (r->cap) snprintf(r->buffer, r->cap, "BASIC job cannot be admitted.");
        return 0;
    }
    if (!surface_editor_basic_start(&generation, r->source, r->buffer, r->cap))
        return 0;
#if SURFACE_APP_PROCESSES
    job_worker = r->worker;
#endif
    return ++generation;
}

static int owns_job(const basic_request_t *request)
{
#if SURFACE_APP_PROCESSES
    if (job_worker != request->worker) return 0;
#endif
    return owner == &generation && request->token == generation;
}

static int read_request(void *arg)
{
    basic_request_t *r = arg;
    if (!owns_job(r) || !r->buffer || !r->cap) return TIKU_APP_BASIC_BAD_READ;
    return (int)surface_editor_basic_read(&generation, r->buffer, r->cap);
}

static int status_request(void *arg)
{
    if (!owns_job(arg)) return TIKU_APP_BASIC_INVALID;
    switch (job.state) {
    case TIKU_BASIC_JOB_RUNNING: return TIKU_APP_BASIC_RUNNING;
    case TIKU_BASIC_JOB_DONE: return TIKU_APP_BASIC_DONE;
    case TIKU_BASIC_JOB_STOPPED: return TIKU_APP_BASIC_STOPPED;
    default: return TIKU_APP_BASIC_FAILED;
    }
}

static int close_request(void *arg)
{
    if (owns_job(arg))
        surface_editor_basic_close(&generation);
    return 0;
}

static tiku_app_basic_job_t submit(const char *source, char *note, uint32_t cap)
{
    basic_request_t r = {.source = source, .buffer = note, .cap = note ? cap : 0};
    return dispatch(submit_request, &r);
}

static int32_t read_output(tiku_app_basic_job_t token, char *out, uint32_t cap)
{
    basic_request_t r = {.token = token, .buffer = out, .cap = cap};
    return dispatch(read_request, &r);
}

static int32_t status(tiku_app_basic_job_t token)
{
    basic_request_t r = {.token = token};
    return dispatch(status_request, &r);
}

static void close_job(tiku_app_basic_job_t token)
{
    basic_request_t r = {.token = token};
    (void)dispatch(close_request, &r);
}

#if SURFACE_APP_PROCESSES
void surface_app_basic_retire(unsigned worker)
{
    if (worker && owner == &generation && job_worker == worker)
        surface_editor_basic_close(&generation);
}
#endif

const tiku_app_basic_service_t *tiku_app_basic_v1(void)
{
    static const tiku_app_basic_service_t service = {
        sizeof service, submit, read_output, status, close_job
    };
    return &service;
}
#endif
