/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * touch.h - Touch tracking interface
 *
 * Describes the active contact and the mapping from sensor values to screen
 * coordinates.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_TOUCH_H
#define SURFACE_TOUCH_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "surface.h"
#include "touch_report.h"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Caller-owned tracking state; after a cancellation an empty report rearms it, or
 *  100 ms without a report. */
typedef struct {
    surface_touch_map_t map;
    uint64_t last_report;
    int x, y;
    unsigned id, active, blocked;
} surface_touch_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Validate mapping bounds and boolean flags. */
int surface_touch_map_valid(const surface_touch_map_t *);
/** @brief Initialize tracking; invalid mapping refuses initialization. */
int surface_touch_init(surface_touch_t *, const surface_touch_map_t *);
/** @brief Cancel without activation and wait for complete contact release. */
void surface_touch_cancel(surface_touch_t *, surface_t *);
/** @brief Deliver one complete report; malformed coordinates/IDs cancel the gesture. */
void surface_touch_report(surface_touch_t *, surface_t *, const surface_touch_report_t *, uint64_t);
/** @brief After 100 ms without a report, or a clock rollback, cancel an active contact;
 *  with none active, rearm after a cancellation. */
void surface_touch_expire(surface_touch_t *, surface_t *, uint64_t);
#endif
