/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_media.h - Versioned package storage
 *
 * Describes the operations for reading and replacing application packages on a
 * media volume.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_APP_MEDIA_H
#define SURFACE_APP_MEDIA_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_package.h"
#include <compat/posix/tiku_posix_media.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    tiku_posix_media_dir_t directory;
    uint8_t prefix[SURFACE_PACKAGE_PREFIX_MAX];
} surface_app_media_scan_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** Begin a listing with worker-owned cursor and manifest scratch storage. */
int surface_app_media_scan_begin(surface_app_media_scan_t *scan);
/** Return one manifest with its versioned entry, zero at end or -1 on a media error.
 * On ESTALE restart the listing before publishing its rows. */
int surface_app_media_next(const tiku_posix_media_t *volume, surface_app_media_scan_t *scan,
                           tiku_posix_media_entry_t *entry, tiku_manifest_t *manifest);
/** Unlink the enumerated version of a package. */
int surface_app_media_remove(const tiku_posix_media_t *volume, const tiku_posix_media_entry_t *entry);
/** Read an enumerated apps/ entry on a worker. A stale object ID fails.
 * The decoded package borrows the caller's buffer after its reader closes. */
int surface_app_media_read(const tiku_posix_media_t *volume, const tiku_posix_media_entry_t *entry,
                           void *buffer, size_t capacity, surface_app_package_t *out);
/** Check an immutable bundle with the target validator before publication. The caller owns install
 * admission for its ID. Expected is the visible object ID, or zero for creation. */
int surface_app_media_publish(const tiku_posix_media_t *volume, const char *id, uint64_t expected,
                              const void *bytes, size_t length,
                              int (*validate)(void *context, const surface_app_package_t *package),
                              void *context);
/** Recover the reserved upload after a restart, before admitting installers. */
int surface_app_media_recover(const tiku_posix_media_t *volume);
#endif
