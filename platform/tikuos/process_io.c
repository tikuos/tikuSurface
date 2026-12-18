/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * process_io.c - Process observations
 *
 * Collects process information in the owning context through the kernel's
 * accounting interfaces.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "device_io.h"
#include "runtime.h"
#include <kernel/process/tiku_process.h>
#include <kernel/timers/tiku_clock.h>
#include <string.h>
#if TIKU_PROCESS_IMAGE_ENABLE || TIKU_PROCESS_MODULE_STATS || \
    (SURFACE_TASK_MANAGER && TIKU_PROCESS_RESOURCES_ENABLE)
#include "../../desktop/task_snapshot.h"
#include <kernel/process/tiku_process_resources.h>
#endif

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Copy a terminated label within its presentation bound. */
static void label(char *out, size_t capacity, const char *text)
{
    size_t n = 0;
    while (text && n + 1 < capacity && text[n]) {
        out[n] = text[n];
        ++n;
    }
    out[n] = 0;
}

static void copy_process(const tiku_process_t *p, surface_process_info_t *out)
{
    label(out->name, sizeof out->name, p->name ? p->name : "(unnamed)");
    label(out->state, sizeof out->state, tiku_process_reported_state(p));
    out->sram = tiku_process_sram_used(p);
    out->nvm = tiku_process_fram_used(p);
    out->uptime = (tiku_clock_time_t)(tiku_clock_time() - p->start_time) / TIKU_CLOCK_SECOND;
    out->wakes = p->wake_count;
    out->restarts = tiku_process_restarts(p);
}

static uint32_t pending_events(const tiku_process_t *p)
{
    uint32_t pending = 0;
    uint8_t count = tiku_process_queue_length();
    for (uint8_t i = 0; i < count; ++i) {
        struct tiku_process *target = NULL;
        if (!tiku_process_queue_peek(i, NULL, &target) && target == p) ++pending;
    }
    return pending;
}

int surface_os_process_read(void *context, unsigned index, surface_process_info_t *out)
{
    (void)context;
    if (!surface_os_in_owner() || !out || index >= TIKU_PROCESS_MAX) return -1;
    memset(out, 0, sizeof *out);
    const tiku_process_t *p = tiku_process_get((int8_t)index);
    if (!p) return 0;
    copy_process(p, out);
    out->events = pending_events(p);
    return 1;
}

#if TIKU_PROCESS_IMAGE_ENABLE || TIKU_PROCESS_MODULE_STATS || \
    (SURFACE_TASK_MANAGER && TIKU_PROCESS_RESOURCES_ENABLE)
_Static_assert(TIKU_PROCESS_MAX <= SURFACE_TASK_SLOTS, "process snapshot capacity");

#if TIKU_PROCESS_IMAGE_ENABLE
static surface_task_bytes_t image_bytes(tiku_process_image_bytes_t bytes)
{
    return (surface_task_bytes_t){bytes.sram, bytes.psram, bytes.flash};
}
#endif

static int copy_snapshot(void *arg)
{
    surface_task_snapshot_t *s = arg;
    if (!surface_os_in_owner()) return -1;
    memset(s, 0, sizeof *s);
#if TIKU_PROCESS_IMAGE_ENABLE
    s->total = s->shared = image_bytes(tiku_process_image.total);
#endif
    s->queued = tiku_process_queue_length();
    s->queue_capacity = TIKU_QUEUE_SIZE;
    for (unsigned pid = 0; pid < TIKU_PROCESS_MAX; ++pid) {
        const tiku_process_t *p = tiku_process_get((int8_t)pid);
        if (!p) continue;
        surface_task_row_t *row = &s->rows[s->count];
        copy_process(p, &row->info);
        row->info.events = pending_events(p);
        ++s->count;
        row->pid = pid;
#if TIKU_PROCESS_IMAGE_ENABLE
        const tiku_process_image_bytes_t *bytes = tiku_process_image_bytes(p);
        if (bytes) {
            row->has_image = 1;
            row->image = image_bytes(*bytes);
            s->shared.sram -= bytes->sram;
            s->shared.psram -= bytes->psram;
            s->shared.flash -= bytes->flash;
        }
#endif
        if (!p->resources) continue;
        row->has_reservation = 1;
        row->reserved = tiku_process_psram_reserved(p);
#if TIKU_PROCESS_MODULE_STATS
        if (p->resources->module_stats) {
            tiku_process_module_stats_t m;
            p->resources->module_stats(p, &m);
            row->code = m.code;
            row->data = m.data;
            row->package = m.package;
            row->heap_used = m.heap_used;
            row->heap_peak = m.heap_peak;
            row->heap_capacity = m.heap_capacity;
        }
#endif
        const tiku_thread_t *worker = p->resources->worker;
        if (!worker) continue;
        for (unsigned i = 0; i < tiku_thread_count(); ++i) {
            if (tiku_thread_get(i) != worker) continue;
            row->has_worker = 1;
            row->stack_bytes = worker->stack_size;
            row->switches = tiku_thread_switches(worker);
            row->cycles = tiku_thread_cycles(worker);
            break;
        }
    }
    return 0;
}

int surface_task_snapshot(surface_task_snapshot_t *out)
{
    return out ? tiku_thread_call(copy_snapshot, out) : -1;
}
#endif
