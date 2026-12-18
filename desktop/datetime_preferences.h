/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * datetime_preferences.h - Date and time window
 *
 * Declares the Settings window that selects a zone through
 * /surface/settings/timezone and requests time from /sys/net/ntp.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DESKTOP_DATETIME_PREFERENCES_H
#define SURFACE_DESKTOP_DATETIME_PREFERENCES_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app.h"

extern const tiku_app_descriptor_t surface_datetime_prefs_app;

#endif
