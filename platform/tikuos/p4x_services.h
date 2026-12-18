/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x_services.h - P4X service interface
 *
 * Declares the desktop worker and the entry point that starts the board
 * services.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_P4X_SERVICES_H
#define SURFACE_P4X_SERVICES_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <kernel/threads/tiku_thread.h>
extern tiku_thread_t surface_desktop_worker;
/** @brief Mount desktop storage and start the P4X board services. */
int surface_p4x_services_start(void);
#endif
