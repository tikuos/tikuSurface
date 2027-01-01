/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * lookup.h - A server's address from the kernel's resolver
 *
 * The resolver answers one query at a time. Each that needs it asks here
 * with a surface_lookup_t of its own, and waits while another's is answered.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_LOOKUP_H_
#define SURFACE_LOOKUP_H_

#include <tiku.h>
#include <kernel/timers/tiku_clock.h>
#include <stdint.h>

/** @brief A question, zeroed before the first. */
typedef struct {
    uint8_t asked;                  /**< the resolver works on it */
    tiku_clock_time_t polled;
} surface_lookup_t;

/** @brief Ask for the address of @p host; called again until it gives
 *         something else than 0.
 *  @return 1 with the address in @p ip, 0 not yet, -1 when there is none. */
int surface_lookup(surface_lookup_t *q, const char *host, uint8_t ip[4]);

/** @brief Ask no more. Another's query is left alone. */
void surface_lookup_abort(surface_lookup_t *q);

#endif /* SURFACE_LOOKUP_H_ */
