/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_app_asset.h - Installed application assets
 *
 * Declares the SDK calls for reading a named resource from the active
 * application package.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TIKU_APP_ASSET_H
#define TIKU_APP_ASSET_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
/** Copy an asset from an open application into caller-owned memory.
 * Return zero on success. A short buffer receives the required size in size. */
int tiku_app_asset_read(const char *id, const char *name, void *out, size_t capacity, size_t *size);
#endif
