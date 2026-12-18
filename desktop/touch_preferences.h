/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * touch_preferences.h - Touch settings window
 *
 * Declares the desktop controls for selecting touch behaviour and adjusting
 * panel calibration.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_TOUCH_PREFERENCES_H
#define SURFACE_TOUCH_PREFERENCES_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"

/** @brief Read the desktop thread's magnifier choice. Defaults to enabled. */
void surface_touch_preferences_load(void);
int surface_touch_magnifier(void);
/** @brief Enable or disable touch magnification and persist it to /data/ts/touch. */
int surface_touch_set_magnifier(int enabled);
/** @brief Start the shell's calibration page on the desktop thread. */
void surface_desktop_calibrate_touch(void);
tiku_window_t *surface_touch_preferences_open(tiku_workspace_t *workspace,
                                              tiku_rect_t area, int *dirty,
                                              const char *path);
#endif
