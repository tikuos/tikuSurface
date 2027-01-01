/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * sync_service.h - Widget synchronization interface
 *
 * Declares the cooperative service that fetches readings and publishes them to
 * desktop data sources.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_SYNC_SERVICE_H_
#define SURFACE_SYNC_SERVICE_H_

#include <stdint.h>

/** @brief Ensure /surface/sync policy and VFS hooks are initialized. */
void surface_sync_vfs_ensure_init(void);

/** @brief Start the cooperative Weather and Stocks HTTPS sync process. */
void surface_sync_service_start(void);

/* For the other connections of the desktop; called by processes only. */

/** @brief Advance the timers of all TCP connections, at their own pace
 *         however often and by however many it is called. */
void surface_sync_tcp_timers(void);

/** @brief The next local port for a connection. */
uint16_t surface_sync_local_port(void);

#endif /* SURFACE_SYNC_SERVICE_H_ */
