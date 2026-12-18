/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * process_contract.h - Process information records
 *
 * Carries copies of process observations across the shell interface without
 * exposing kernel addresses.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_PROCESS_CONTRACT_H
#define SURFACE_PROCESS_CONTRACT_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>
/** @brief One registry slot; counters are observations and may wrap independently. */
typedef struct {
    char name[32],state[16];
    uint32_t sram,nvm,uptime,wakes,events,restarts;
} surface_process_info_t;
#endif
