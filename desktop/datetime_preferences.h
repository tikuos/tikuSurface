/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * datetime_preferences.h - Settings -> Date & Time preferences window.
 *
 * Provides a scrollable system timezone picker, live local/UTC clock preview,
 * and on-demand NTP sync backed by /surface/settings/timezone and /sys/net/ntp.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_DESKTOP_DATETIME_PREFERENCES_H
#define SURFACE_DESKTOP_DATETIME_PREFERENCES_H

#include "tiku_app.h"

extern const tiku_app_descriptor_t surface_datetime_prefs_app;

#endif
