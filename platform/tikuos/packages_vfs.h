/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * packages_vfs.h - Package list nodes
 *
 * Declares the readers behind /surface/packages and /surface/package_store.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_PACKAGES_VFS_H
#define SURFACE_PACKAGES_VFS_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** Print surface_catalog_print_packages() for the board's catalog on the
 * kernel thread; a TFS error becomes TIKU_VFS_EIO. */
int surface_packages_read(char *out, size_t capacity);
/** Print surface_catalog_print_store() for the board's catalog on the kernel
 * thread; a TFS error becomes TIKU_VFS_EIO. */
int surface_package_store_read(char *out, size_t capacity);
#endif
