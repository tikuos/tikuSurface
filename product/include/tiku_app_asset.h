/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * tiku_app_asset.h - read named assets from an installed application package.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef TIKU_APP_ASSET_H
#define TIKU_APP_ASSET_H
#include <stddef.h>
/** Copy an asset from an open application into caller-owned memory.
 * Return zero on success. A short buffer receives the required size in size. */
int tiku_app_asset_read(const char *id, const char *name, void *out, size_t capacity, size_t *size);
#endif
