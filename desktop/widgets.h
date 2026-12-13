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

/** @brief Copy live Clock widget state on the desktop thread. */
void surface_clock_widget_status(int *open, int *analog, int *seconds);

/** @brief Switch the Clock widget between digital (0) and analog (1). */
void surface_clock_widget_set_mode(int analog);

/** @brief Show (1) or hide (0) seconds on the Clock widget. */
void surface_clock_widget_set_seconds(int seconds);

/** @brief Close the Clock widget if open. */
void surface_clock_widget_close(void);

/** @brief Open or raise the floating Calendar desktop widget. */
tiku_window_t *surface_calendar_widget_open(tiku_workspace_t *workspace,
                                            tiku_rect_t area, int *dirty,
                                            const char *path);

/** @brief Refresh the Calendar widget when the local date rolls over. */
void surface_calendar_widget_tick(int64_t now);

/** @brief Copy live Calendar widget state on the desktop thread. */
void surface_calendar_widget_status(int *open, int *year, int *month, int *day);

/** @brief Select @p year-@p month-@p day in Calendar, or today when @p year is 0. */
int surface_calendar_widget_set_date(int year, int month, int day);

/** @brief Close the Calendar widget if open. */
void surface_calendar_widget_close(void);

/** @brief Open or raise the floating Slideshow desktop widget. */
tiku_window_t *surface_slideshow_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path);

/** @brief Advance the Slideshow widget on its playback interval. */
void surface_slideshow_widget_tick(int64_t now);

/** @brief Copy live Slideshow state on the desktop thread for VFS inspection. */
void surface_slideshow_widget_status(int *open, int *playing, int *index,
                                     int *count, char *path, size_t cap);

/** @brief Set Slideshow auto-advance playback on the desktop thread. */
void surface_slideshow_widget_set_playing(int playing);

/** @brief Step the Slideshow by @p delta slides on the desktop thread. */
void surface_slideshow_widget_step(int delta);

/** @brief Jump to zero-based slide @p index on the desktop thread. */
void surface_slideshow_widget_goto(int index);

/** @brief Switch Slideshow to an image file or directory @p path. */
void surface_slideshow_widget_set_path(const char *path);

/** @brief Close the Slideshow widget if open. */
void surface_slideshow_widget_close(void);

#endif /* SURFACE_WIDGETS_H_ */
