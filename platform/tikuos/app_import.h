/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_import.h - Module symbol resolution
 *
 * Declares the lookup of imported module symbols in the desktop's exported
 * functions.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_IMPORT_H
#define SURFACE_APP_IMPORT_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_exports.h"
#if SURFACE_APP_PROCESSES
#include "app_worker.h"
#include "../../desktop/app_files.h"
#endif

static inline uint32_t surface_app_import(void *ctx, const char *name, int callable)
{
    (void)ctx;
    uintptr_t fn = surface_app_resolve(&tiku_surface_app_exports,name,1);
#if SURFACE_APP_PROCESSES
    if (fn) {
        if (!strcmp(name, "fopen")) return (uintptr_t)surface_app_fopen;
        if (!strcmp(name, "fdopen")) return (uintptr_t)surface_app_fdopen;
        if (!strcmp(name, "fclose")) return (uintptr_t)surface_app_fclose;
        if (!strcmp(name, "malloc")) return (uintptr_t)surface_app_malloc;
        if (!strcmp(name, "calloc")) return (uintptr_t)surface_app_calloc;
        if (!strcmp(name, "realloc")) return (uintptr_t)surface_app_realloc;
    }
#endif
    return fn || callable ? fn : surface_app_resolve(&tiku_surface_app_exports,name,0);
}

#endif
