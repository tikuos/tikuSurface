/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * weather_radar.h - Rain radar view for Weather
 *
 * The Weather window owns the view and advances transfers on its tick.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WEATHER_RADAR_H
#define SURFACE_WEATHER_RADAR_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Advance the visible view on the desktop thread at monotonic @p now. */
void weather_radar_tick(tiku_window_t *window, int64_t now);

/** @brief Cancel pending work and release the image when Radar leaves the screen. */
void weather_radar_stop(void);

/** @brief Paint the cached view and its return button. */
void weather_radar_paint(tiku_surface_t *s, tiku_rect_t r, unsigned pressed);

/** @brief Return the shared Radar and Forecast button bounds. */
tiku_rect_t weather_radar_button(tiku_rect_t r);

/** @brief Return the RainViewer credit link bounds in the content rectangle. */
tiku_rect_t weather_radar_credit(tiku_rect_t r);

#endif /* SURFACE_WEATHER_RADAR_H */
