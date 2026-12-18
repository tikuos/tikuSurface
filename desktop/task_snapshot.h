/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * task_snapshot.h - Process accounting snapshot
 *
 * Copies a bounded list of process records for display outside the kernel.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_TASK_SNAPSHOT_H
#define SURFACE_TASK_SNAPSHOT_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../shell/process_contract.h"

#define SURFACE_TASK_SLOTS 8

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t sram, psram, flash;
} surface_task_bytes_t;

typedef struct {
    surface_process_info_t info;
    unsigned pid;
    int has_image, has_reservation, has_worker;
    surface_task_bytes_t image;
    uint32_t reserved, stack_bytes, switches;
    uint64_t cycles;
#if SURFACE_APP_PROCESSES
    uint32_t code, data, package, heap_used, heap_peak, heap_capacity;
#endif
} surface_task_row_t;

typedef struct {
    unsigned count, queued, queue_capacity;
    surface_task_bytes_t total, shared;
    surface_task_row_t rows[SURFACE_TASK_SLOTS];
} surface_task_snapshot_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Copy one scheduler observation. Return zero on success. */
int surface_task_snapshot(surface_task_snapshot_t *out);
#endif
