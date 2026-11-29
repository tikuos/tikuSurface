/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_P4X_SERVICES_H
#define SURFACE_P4X_SERVICES_H
#include <kernel/threads/tiku_thread.h>
extern tiku_thread_t surface_desktop_worker;
/** @brief Mount desktop storage and start the P4X board services. */
int surface_p4x_services_start(void);
#endif
