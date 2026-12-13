/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets.h - floating Clock, Calendar and Slideshow desktop widgets.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_WIDGETS_H_
#define SURFACE_WIDGETS_H_

#include "tiku_window.h"
#include <stdint.h>

/** @brief Open or raise the floating Clock desktop widget. */
tiku_window_t *surface_clock_widget_open(tiku_workspace_t *workspace,
                                         tiku_rect_t area, int *dirty,
                                         const char *path);

/** @brief Advance the Clock widget once per displayed second. */
void surface_clock_widget_tick(int64_t now);

/** @brief Open or raise the floating Calendar desktop widget. */
tiku_window_t *surface_calendar_widget_open(tiku_workspace_t *workspace,
                                            tiku_rect_t area, int *dirty,
                                            const char *path);

/** @brief Refresh the Calendar widget when the local date rolls over. */
void surface_calendar_widget_tick(int64_t now);

/** @brief Open or raise the floating Slideshow desktop widget. */
tiku_window_t *surface_slideshow_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path);

/** @brief Advance the Slideshow widget on its playback interval. */
void surface_slideshow_widget_tick(int64_t now);

#endif /* SURFACE_WIDGETS_H_ */
