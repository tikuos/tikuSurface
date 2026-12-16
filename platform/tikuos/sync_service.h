/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * sync_service.h - Cooperative HTTPS widget sync service for Data Sources.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_SYNC_SERVICE_H_
#define SURFACE_SYNC_SERVICE_H_

/** @brief Ensure /surface/sync policy and VFS hooks are initialized. */
void surface_sync_vfs_ensure_init(void);

/** @brief Start the cooperative Weather and Stocks HTTPS sync process. */
void surface_sync_service_start(void);

#endif /* SURFACE_SYNC_SERVICE_H_ */
