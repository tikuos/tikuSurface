/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_worker.h - Worker ownership and input
 *
 * Declares the process, worker and input queue operations for applications
 * running on TikuOS.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_WORKER_H
#define SURFACE_APP_WORKER_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define SURFACE_APP_WORKERS 2
#define SURFACE_APP_INPUT_BYTES 640

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** One-based application slot on its worker, zero in other contexts. */
unsigned surface_app_worker_id(void);
#if SURFACE_EXTERNAL_TERMINAL
/** Release a retired worker's Terminal shell claim on the kernel thread. */
void surface_app_terminal_retire(unsigned worker);
#endif
#if SURFACE_APP_JOBS
/** Release a retired worker's interpreter job on the kernel thread before slot reuse. */
void surface_app_basic_retire(unsigned worker);
#endif
void *surface_app_malloc(size_t size);
void *surface_app_calloc(size_t count, size_t size);
void *surface_app_realloc(void *ptr, size_t size);
void *surface_app_reallocf(void *ptr, size_t size);

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t code_bytes, data_bytes, package_bytes, heap_bytes;
} surface_app_sizes_t;

/** Start from the desktop worker. The kernel reads stopping(ctx) until
 * retirement. The descriptor's lease spans the same interval. */
int surface_app_worker_start(unsigned slot, const char *name, const void *descriptor,
                             void (*entry)(void *), int (*stopping)(void *), void *ctx);
/** Transfer the last image lease to the kernel when its desktop session shuts down. */
void surface_app_worker_detach(unsigned slot, const void *descriptor);
/** Set after newlib cleanup, thread retirement and release of the stack. */
int surface_app_worker_done(unsigned slot);
/** Copy one whole Stomme message to the worker's queue. */
int surface_app_worker_send(unsigned slot, uint32_t type, const void *data, size_t bytes);
int surface_app_worker_read(unsigned slot, void *out, size_t bytes);
void surface_app_worker_wake(unsigned slot);
/** Sleep until the predicate or a queued input becomes ready, or the timeout expires. Zero waits indefinitely. */
void surface_app_worker_wait(unsigned slot, int (*ready)(void *), void *ctx, int input, unsigned timeout_us);
#endif
