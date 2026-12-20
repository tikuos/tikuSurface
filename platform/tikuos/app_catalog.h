/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_catalog.h - Installed package interface
 *
 * Shares the list of installed applications between the desktop and the USB
 * package service.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_CATALOG_H
#define SURFACE_APP_CATALOG_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_descriptor.h"
#include "app_module.h"
#include "app_package.h"
#include <kernel/fs/tiku_tfs.h>

#define SURFACE_PACKAGE_SLOTS 24

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    tiku_tfs_t *fs;
    tiku_tfs_wr_t writer;
    char incoming[64];
    uint32_t received, expected, generation;
    int (*reserved)(const char *id);
    struct {
        char id[64];
        uint32_t heap_bytes, package_bytes;
        const tiku_app_descriptor_t *descriptor;
        surface_app_module_t module;
        surface_app_lease_t lease;
    } active[SURFACE_PACKAGE_SLOTS];
} surface_app_catalog_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** Kernel-thread operations. Bind the catalog to a mounted package TFS. */
int surface_catalog_bind(surface_app_catalog_t *catalog, tiku_tfs_t *fs, int (*reserved)(const char *id));
/** Read the indexed manifest; return TFS_ERR_NOTFOUND at the end. */
int surface_catalog_manifest(surface_app_catalog_t *catalog, unsigned index, tiku_manifest_t *out);
/** Start a staged upload. An ID admits one live instance and one closed replacement. */
int surface_catalog_begin(surface_app_catalog_t *catalog, const char *id, uint32_t length);
int surface_catalog_chunk(surface_app_catalog_t *catalog, uint32_t offset, const void *bytes, size_t size);
int surface_catalog_commit(surface_app_catalog_t *catalog, const uint8_t digest[32]);
void surface_catalog_abort(surface_app_catalog_t *catalog);
int surface_catalog_remove(surface_app_catalog_t *catalog, const char *id);
/** Acquire the descriptor and pin its image until the owning window session ends. */
const tiku_app_descriptor_t *surface_catalog_open(surface_app_catalog_t *catalog, const char *id);
void surface_catalog_close(surface_app_catalog_t *catalog, const tiku_app_descriptor_t *descriptor);
/** Copy the resource while the package's instance holds its installed generation. */
int surface_catalog_resource(surface_app_catalog_t *catalog, const char *id, const char *name,
                             void *out, size_t capacity, size_t *size);
/** Copy at most capacity bytes of an open package's resource from offset.
 * Set total to the resource length and copied to the bytes copied, zero at
 * or past the end. The open package cannot be replaced or removed between calls. */
int surface_catalog_resource_range(surface_app_catalog_t *catalog, const char *id, const char *name,
                                   size_t offset, void *out, size_t capacity, size_t *copied,
                                   size_t *total);
/** Copy a named resource from any installed package without opening its module. */
int surface_catalog_installed_resource(surface_app_catalog_t *catalog, const char *id,
                                       const char *name, void *out, size_t capacity,
                                       size_t *size);
/** Print one line per package in surface_catalog_manifest()'s order: its ID, its
 * file's bytes, the first 16 hex digits of the file's SHA-256 and those of its
 * module's SDK fingerprint, or "-" when the module carries none, tab-separated.
 * Return the length of the whole text, as snprintf() does, or a TFS error. */
int surface_catalog_print_packages(surface_app_catalog_t *catalog, char *out, size_t capacity);
/** Print schema=1, the files that hold package slots (every file with a valid
 * ID), SURFACE_PACKAGE_SLOTS, and the bytes of the store's free and of all its
 * data slots. A file needs a run of free slots four bytes longer than itself. */
int surface_catalog_print_store(surface_app_catalog_t *catalog, char *out, size_t capacity);
#endif
