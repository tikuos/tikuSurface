/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x_store.h - P4X storage interface
 *
 * Declares the operations that provide onboard storage for the standalone P4X
 * desktop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_P4X_STORE_H
#define SURFACE_P4X_STORE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <kernel/fs/tiku_tfs.h>

/** Mount the onboard store using the caller's PSRAM for its read mapping. */
int surface_p4x_store_mount(tiku_tfs_t *fs, void *memory, size_t capacity);
/** Mount the P4X package volume in caller-owned PSRAM on the kernel thread. */
int surface_p4x_packages_mount(tiku_tfs_t *fs, void *memory, size_t capacity);
/** Mount the package catalog and register the USB installer on the kernel thread. */
void surface_p4x_packages_start(void);
#endif
