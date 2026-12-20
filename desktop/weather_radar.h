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
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief What the Radar view is doing. */
typedef enum {
    WEATHER_RADAR_IDLE = 0,    /**< not shown, or waiting to make a request */
    WEATHER_RADAR_FETCHING,    /**< a request is in flight */
    WEATHER_RADAR_DECODING,    /**< a worker decodes the tile */
    WEATHER_RADAR_READY,       /**< the latest frame is shown */
    WEATHER_RADAR_CACHED,      /**< an earlier frame is shown after a failed update */
    WEATHER_RADAR_ERROR        /**< no frame, and the last attempt or the settings failed */
} weather_radar_state_t;

/** @brief The Radar view's state and the decoded tiles its work holds. */
typedef struct {
    uint8_t state;         /**< a weather_radar_state_t */
    uint8_t live_images;   /**< tiles decoded and not freed: shown, or held by a job */
    uint8_t jobs;          /**< decode jobs posted and not yet freed */
} weather_radar_status_t;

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

/** @brief Fill @p out on the desktop thread; counts above 255 read 255. */
void weather_radar_status(weather_radar_status_t *out);

#endif /* SURFACE_WEATHER_RADAR_H */
