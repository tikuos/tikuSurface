/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * timezone.h - Time zone catalog and selection
 *
 * Declares the zone lookup and persistence calls for displaying board time in
 * the selected zone.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DESKTOP_TIMEZONE_H
#define SURFACE_DESKTOP_TIMEZONE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    const char *id;   /**< Canonical IANA-style name, e.g. "Asia/Singapore" */
    const char *label;        /**< Display label, e.g. "Singapore (UTC+8)" */
    const char *abbr;         /**< Standard abbreviation, e.g. "SGT" */
    const char *posix_tz;     /**< POSIX TZ rule, e.g. "SGT-8" */
    int         offset_min;   /**< Standard offset from UTC in minutes */
    int16_t     lat_deg10;   /**< Latitude in tenths of a degree (-900..+900) */
    int16_t     lon_deg10;   /**< Longitude in tenths of a degree (-1800..+1800) */
} surface_tz_entry_t;

typedef struct {
    int  (*persist_save)(const char *id, size_t len);
    int  (*persist_load)(char *out, size_t cap);
    void (*notify_vfs)(void);
} surface_tz_hooks_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

void surface_tz_init(const surface_tz_hooks_t *hooks);
void surface_tz_reset(void);
int  surface_tz_is_inited(void);

size_t surface_tz_count(void);
const surface_tz_entry_t *surface_tz_at(size_t index);
size_t surface_tz_current_index(void);
const surface_tz_entry_t *surface_tz_current(void);
uint32_t surface_tz_generation(void);

/* Match by IANA id, city suffix, abbreviation, or "UTC[+/-]H[:MM]". */
int surface_tz_find(const char *spec);

/* Find the catalog entry nearest to a geographic coordinate (tenths of deg). */
size_t surface_tz_nearest_geo(int lat_deg10, int lon_deg10);

/* Select timezone by index or spec; persists and notifies VFS on change. */
int surface_tz_set_index(size_t index);
int surface_tz_set(const char *spec);

/* Pure integer HH:MM formatting in the selected timezone (zero heap). */
void surface_tz_format_hm(uint32_t epoch_utc, char *out, size_t cap);

/* Apply pending timezone change to desktop TZ/tzset(); returns 1 if updated. */
int surface_tz_sync_desktop(void);

#endif
