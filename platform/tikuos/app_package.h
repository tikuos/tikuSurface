/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_package.h - Application package layout
 *
 * Describes the regions of a package occupied by the manifest, native module
 * and named resources.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_PACKAGE_H
#define SURFACE_APP_PACKAGE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_manifest.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    tiku_manifest_t manifest;
    const uint8_t *elf, *resources;
    uint32_t elf_bytes, resource_bytes, file_bytes, heap_bytes;
} surface_app_package_t;

#define SURFACE_PACKAGE_PREFIX_MAX (16u + 4096u + 4u)

/** Decode the manifest and ELF bounds using the first bytes of a package file. */
int surface_app_package_manifest(const void *prefix, size_t prefix_bytes, size_t file_bytes,
                                 tiku_manifest_t *manifest, uint32_t *elf_offset, uint32_t *elf_bytes);
/** Decode a package from a stable file mapping. Pointers borrow that mapping. */
int surface_app_package_read(const void *data, size_t size, surface_app_package_t *out);
/** Find one named resource in a decoded package. Its bytes borrow the mapping. */
int surface_app_package_resource(const surface_app_package_t *package, const char *name,
                                 const void **bytes, size_t *size);
#endif
