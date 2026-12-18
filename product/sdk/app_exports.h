/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_exports.h - Desktop exports
 *
 * Describes the sorted table that maps imported function names to desktop
 * addresses.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_EXPORTS_H
#define SURFACE_APP_EXPORTS_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    const char *name;
    uintptr_t address;
    uint32_t function;
} surface_app_symbol_t;

typedef struct {
    uint8_t fingerprint[32];
    uint32_t count;
    const surface_app_symbol_t *symbols;
} surface_app_exports_t;

extern const surface_app_exports_t tiku_surface_app_exports;
/** @brief Resolve an SDK import of the requested kind, returning zero if absent. */
static inline uintptr_t surface_app_resolve(const surface_app_exports_t *exports,
                                            const char *name, uint32_t function)
{
    uint32_t lo = 0, hi = exports->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const surface_app_symbol_t *symbol = &exports->symbols[mid];
        int order = strcmp(name, symbol->name);
        if (!order) return symbol->function == function ? symbol->address : 0;
        if (order < 0) hi = mid;
        else lo = mid + 1;
    }
    return 0;
}
#endif
