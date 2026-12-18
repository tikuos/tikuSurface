/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_worker.c - Application workers
 *
 * Associates each scheduled application with a process record and queues input
 * for its window session.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_worker.h"
#include "../../foundation/kits/editor/tiku_editdoc_owner.h"
#include <compat/posix/tiku_posix_app_heap.h>
#include <reent.h>
#include <errno.h>
#include <stdlib.h>
#include "../../desktop/bridge_os.h"
#include <kernel/process/tiku_process_resources.h>
#include <services/link/tiku_link_local.h>
#include <hal/tiku_cpu.h>
#include <kernel/timers/tiku_clock.h>
#include <stdatomic.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    tiku_process_t process;
    tiku_thread_t worker;
    tiku_arena_t stack, heap_arena;
    tiku_posix_app_heap_t heap;
    tiku_ed_owner_t editor;
    surface_app_sizes_t sizes;
    tiku_process_resources_t resources;
    tiku_process_reservation_t reservations[3];
    tiku_waitq_t wait;
    tiku_link_local_t input;
    uint8_t storage[12][SURFACE_APP_INPUT_BYTES + sizeof(uint16_t)];
    char name[64];
    void (*entry)(void *);
    int (*stopping)(void *);
    void *ctx;
    const void *detached_descriptor;
    atomic_int active, started;
} app_worker_t;

static app_worker_t owners[SURFACE_APP_WORKERS];

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

/* The catalog runs on the kernel thread and releases the image lease. */
void surface_app_package_retire(const void *descriptor);

TIKU_PROCESS_THREAD(app_owner, ev, data)
{
    app_worker_t *owner = TIKU_LOCAL(app_worker_t);
    (void)ev;
    (void)data;
    TIKU_PROCESS_BEGIN();
    atomic_store(&owner->started,
                 tiku_thread_start(&owner->worker, owner->entry, owner->ctx) ? -1 : 1);
    tiku_thread_wake_all(&owner->wait);
    if (atomic_load(&owner->started) > 0) {
        TIKU_WAIT_WORKER(&owner->worker);
        if (tiku_thread_forget(&owner->worker)) TIKU_PROCESS_EXIT();
    }
#if SURFACE_EXTERNAL_TERMINAL
    surface_app_terminal_retire((unsigned)(owner - owners) + 1);
#endif
#if SURFACE_APP_JOBS
    surface_app_basic_retire((unsigned)(owner - owners) + 1);
#endif
    owner->process.resources = NULL;
    owner->heap = (tiku_posix_app_heap_t){0};
    if (tiku_arena_destroy(&owner->heap_arena) || tiku_arena_destroy(&owner->stack)) TIKU_PROCESS_EXIT();
    if (owner->detached_descriptor) {
        surface_app_package_retire(owner->detached_descriptor);
        owner->detached_descriptor = NULL;
    }
    atomic_store(&owner->active, 0);
    surface_os_desktop_wake();
    TIKU_PROCESS_END();
}

struct start_request {
    unsigned slot;
    const char *name;
    const void *descriptor;
    void (*entry)(void *);
    int (*stopping)(void *);
    void *ctx;
};

/** The catalog owner holds the image arena until the desktop observes retirement. */
const tiku_arena_t *surface_app_package_arena(const void *descriptor, surface_app_sizes_t *sizes);

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

unsigned surface_app_worker_id(void)
{
    tiku_thread_t *current = tiku_thread_self();
    for (unsigned i = 0; i < SURFACE_APP_WORKERS; ++i)
        if (current == &owners[i].worker) return i + 1;
    return 0;
}

/* The desktop and kernel can also enter a kit outside a package worker. */
tiku_ed_owner_t *tiku_ed_active_owner(void)
{
    static tiku_ed_owner_t service[TIKU_THREADS_MAX + 1];
    unsigned id = surface_app_worker_id();
    tiku_thread_t *thread = tiku_thread_self();
    tiku_ed_owner_t *state = id ? &owners[id - 1].editor : &service[thread ? 1 + thread->slot : 0];
    if (!state->allocator.alloc_fn)
        state->allocator = (tiku_ed_allocator_t){surface_app_malloc, surface_app_realloc, free};
    return state;
}

static tiku_posix_app_heap_t *current_heap(void)
{
    unsigned id = surface_app_worker_id();
    return id ? &owners[id-1].heap : NULL;
}

static tiku_posix_app_heap_t *pointer_heap(const void *p)
{
    for (unsigned i = 0; i < SURFACE_APP_WORKERS; ++i)
        if (tiku_posix_app_heap_contains(&owners[i].heap, p)) return &owners[i].heap;
    return NULL;
}

void *surface_app_malloc(size_t size)
{
    tiku_posix_app_heap_t *heap = current_heap();
    if (!heap) return malloc(size);
    void *p = tiku_posix_app_malloc(heap, size);
    if (!p && size) errno = ENOMEM;
    return p;
}

void *surface_app_calloc(size_t n, size_t size)
{
    tiku_posix_app_heap_t *heap = current_heap();
    if (!heap) return calloc(n, size);
    void *p = tiku_posix_app_calloc(heap, n, size);
    if (!p && n && size) errno = ENOMEM;
    return p;
}

/* Free and resize select the allocator that supplied the block. Kit and
 * C library results may have been allocated by a resident service. */
void __real__free_r(struct _reent *, void *);
void *__real__realloc_r(struct _reent *, void *, size_t);
size_t __real__malloc_usable_size_r(struct _reent *, void *);
size_t __wrap__malloc_usable_size_r(struct _reent *r, void *p)
{
    if (pointer_heap(p)) return tiku_posix_app_block_size(p);
    return __real__malloc_usable_size_r(r, p);
}

void __wrap__free_r(struct _reent *r, void *p)
{
    tiku_posix_app_heap_t *heap = pointer_heap(p);
    if (heap) tiku_posix_app_free(heap, p);
    else __real__free_r(r, p);
}

void *__wrap__realloc_r(struct _reent *r, void *p, size_t size)
{
    tiku_posix_app_heap_t *heap = pointer_heap(p);
    if (!heap) return __real__realloc_r(r, p, size);
    void *next = tiku_posix_app_realloc(heap, p, size);
    if (!next && size) r->_errno = ENOMEM;
    return next;
}

void *surface_app_realloc(void *p, size_t size)
{
    return p ? realloc(p, size) : surface_app_malloc(size);
}

void *surface_app_reallocf(void *p, size_t size)
{
    void *next = surface_app_realloc(p, size);
    if (!next && size) free(p);
    return next;
}

static void module_stats(const tiku_process_t *p, tiku_process_module_stats_t *m)
{
    const app_worker_t *o = p->local;
    *m = (tiku_process_module_stats_t){o->sizes.code_bytes, o->sizes.data_bytes, o->sizes.package_bytes,
                                      o->heap.capacity, o->heap.used, o->heap.peak, o->stopping(o->ctx)};
}

static int start(void *arg)
{
    const struct start_request *r = arg;
    app_worker_t *o = &owners[r->slot];
    if (atomic_load(&o->active) || o->process.is_running) return -1;
    const tiku_arena_t *image = surface_app_package_arena(r->descriptor, &o->sizes);
    if (!image) return -1;
    uint32_t heap_bytes = o->sizes.heap_bytes;
    if (!o->process.thread) {
        o->process = (tiku_process_t){.pid = -1, .thread = tiku_process_thread_app_owner,
            .name = o->name, .local = o, .state = TIKU_PROCESS_STATE_STOPPED};
    }
    if (o->process.instance == UINT32_MAX ||
        (o->process.pid < 0 && tiku_process_count() == TIKU_PROCESS_MAX)) return -1;
    if (tiku_tier_arena_create_span(&o->stack, TIKU_MEM_PSRAM, 0, 65536, 64, 0xd8+r->slot)) return -1;
    if (!heap_bytes) heap_bytes = 1048576;
    if (heap_bytes > PTRDIFF_MAX ||
        tiku_tier_arena_create_span(&o->heap_arena, TIKU_MEM_PSRAM, 0, heap_bytes, 64, 0xda+r->slot) ||
        tiku_posix_app_heap_init(&o->heap, o->heap_arena.buf, o->heap_arena.capacity)) {
        if (o->heap_arena.active) (void)tiku_arena_destroy(&o->heap_arena);
        (void)tiku_arena_destroy(&o->stack);
        return -1;
    }
    strcpy(o->name, r->name);
    o->worker = (tiku_thread_t){.name=o->name, .stack_base=(uint32_t *)o->stack.buf,
                               .stack_size=o->stack.capacity};
    (void)tiku_link_local_open(&o->input, o->storage[0], 12, sizeof o->storage[0]);
    o->editor = (tiku_ed_owner_t){0};
    o->entry = r->entry;
    o->stopping = r->stopping;
    o->ctx = r->ctx;
    o->reservations[0] = (tiku_process_reservation_t){"worker stack", &o->stack};
    o->reservations[1] = (tiku_process_reservation_t){"loaded image", image};
    o->reservations[2] = (tiku_process_reservation_t){"app heap", &o->heap_arena};
    o->resources = (tiku_process_resources_t){o->reservations, 3, &o->worker, module_stats};
    o->process.resources = &o->resources;
    atomic_store(&o->started, 0);
    atomic_store(&o->active, 1);
    if (o->process.pid < 0) (void)tiku_process_register(o->name, &o->process);
    else tiku_process_start(&o->process, NULL);
    if (!o->process.is_running) {
        o->process.resources = NULL;
        o->heap = (tiku_posix_app_heap_t){0};
        if (o->heap_arena.active) (void)tiku_arena_destroy(&o->heap_arena);
        if (o->stack.active) (void)tiku_arena_destroy(&o->stack);
        atomic_store(&o->active, 0);
        return -1;
    }
    return o->process.pid;
}

int surface_app_worker_start(unsigned slot, const char *name, const void *descriptor,
                             void (*entry)(void *), int (*stopping)(void *), void *ctx)
{
    if (slot >= SURFACE_APP_WORKERS || !name || strlen(name) >= sizeof owners[0].name ||
        !descriptor || !entry || !stopping) return -1;
    struct start_request r = {slot, name, descriptor, entry, stopping, ctx};
    int pid = tiku_thread_call(start, &r);
    if (pid < 0) return -1;
    app_worker_t *owner = &owners[slot];
    tiku_atomic_enter();
    while (!atomic_load(&owner->started)) (void)tiku_thread_wait(&owner->wait, 0);
    int ok = atomic_load(&owner->started) > 0;
    tiku_atomic_exit();
    return ok ? pid : -1;
}

struct detach_request {
    unsigned slot;
    const void *descriptor;
};

static int release_on_exit(void *arg)
{
    const struct detach_request *r = arg;
    app_worker_t *o = &owners[r->slot];
    if (atomic_load(&o->active)) o->detached_descriptor = r->descriptor;
    else surface_app_package_retire(r->descriptor);
    return 0;
}

void surface_app_worker_detach(unsigned slot, const void *descriptor)
{
    struct detach_request r = {slot, descriptor};
    (void)tiku_thread_call(release_on_exit, &r);
}

int surface_app_worker_done(unsigned slot)
{
    return !atomic_load(&owners[slot].active);
}

int surface_app_worker_send(unsigned slot, uint32_t type, const void *data, size_t bytes)
{
    app_worker_t *o = &owners[slot];
    tiku_atomic_enter();
    int rc = tiku_link_send2(&o->input.link, &type, sizeof type, data, bytes);
    if (!rc) tiku_thread_wake_all(&o->wait);
    tiku_atomic_exit();
    return rc == 0;
}

int surface_app_worker_read(unsigned slot, void *out, size_t bytes)
{
    tiku_atomic_enter();
    int rc = tiku_link_local_read(&owners[slot].input, out, bytes);
    tiku_atomic_exit();
    return rc;
}

void surface_app_worker_wake(unsigned slot)
{
    tiku_thread_wake_all(&owners[slot].wait);
}

void surface_app_worker_wait(unsigned slot, int (*ready)(void *), void *ctx, int input, unsigned timeout_us)
{
    app_worker_t *o = &owners[slot];
    unsigned long ticks = ((uint64_t)timeout_us * TIKU_CLOCK_SECOND + 999999u) / 1000000u;
    tiku_atomic_enter();
    if (!ready(ctx) && !(input && o->input.count)) (void)tiku_thread_wait(&o->wait, ticks);
    tiku_atomic_exit();
}
