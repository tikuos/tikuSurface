/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * services.h - Device information records
 *
 * Provides read access to the radio and transfer state collected for the
 * desktop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_SERVICES_H
#define SURFACE_SERVICES_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#if SURFACE_TRANSFERS
#include "../../shell/transfer_contract.h"
/** @brief Return the typed provisioned-transfer provider; configuration and credentials stay in TikuOS. */
surface_transfer_provider_t surface_os_transfers(void);
#endif
/** @brief Write a terminated Wi-Fi/transfer label from typed snapshots; foreground owner only. */
void surface_os_services(char *, size_t);
#endif
