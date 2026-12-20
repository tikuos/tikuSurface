/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets.h - Desktop widget interfaces
 *
 * Declares the window operations and state shared by the clock, calendar,
 * photo and data widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WIDGETS_H_
#define SURFACE_WIDGETS_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include "weather_radar.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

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

#if !SURFACE_EXTERNAL_WIDGETS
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
#endif

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Weather widget state for VFS inspection. */
typedef struct {
    int  open;
    int  hourly_open;
    int  temp_c;
    int  feels_c;
    int  high_c;
    int  low_c;
    int  humidity;
    int  wind_kmh;
    int  fahrenheit;
    char city[32];
    char condition[20];
    char updated[24];
    char forecast[96];
    char hourly[128];
    uint8_t radar_view;              /**< 1 while the open window shows Radar */
    weather_radar_status_t radar;    /**< zero in a build with SURFACE_NET_PREFS off */
} surface_weather_status_t;

/** @brief Open or raise the floating Weather desktop widget. */
tiku_window_t *surface_weather_widget_open(tiku_workspace_t *workspace,
                                           tiku_rect_t area, int *dirty,
                                           const char *path);

#if SURFACE_NET_PREFS
/** @brief Return the forecast frame for session storage while Radar is open. */
tiku_rect_t surface_weather_widget_layout_frame(uint32_t id, tiku_rect_t frame);
#endif

/** @brief Periodic desktop turn hook for the Weather widget. */
void surface_weather_widget_tick(int64_t now);

/** @brief Copy live Weather widget state on the desktop thread. */
void surface_weather_widget_status(surface_weather_status_t *out);

/** @brief Normalize @p raw condition name or alias into canonical @p out.
 *  @return 1 if recognized, 0 otherwise. */
int surface_weather_normalize_condition(const char *raw, size_t len,
                                        char *out, size_t cap);

/** @brief Validate a 3-slot forecast string "Day:cond:hi/lo ...".
 *  @return 1 if valid, 0 otherwise. */
int surface_weather_validate_forecast(const char *raw, size_t len);

/** @brief Validate an up-to-4-slot hourly string "HH:MM:cond:temp ...".
 *  @return 1 if valid, 0 otherwise. */
int surface_weather_validate_hourly(const char *raw, size_t len);

/** @brief Update Weather city name on the desktop thread. */
void surface_weather_widget_set_city(const char *city);
/** @brief Update current temperature in degrees Celsius (-60..60). */
void surface_weather_widget_set_temp(int temp_c);
/** @brief Update feels-like temperature in degrees Celsius (-60..60). */
void surface_weather_widget_set_feels(int feels_c);
/** @brief Update daily high temperature in degrees Celsius (-60..60). */
void surface_weather_widget_set_high(int high_c);
/** @brief Update daily low temperature in degrees Celsius (-60..60). */
void surface_weather_widget_set_low(int low_c);
/** @brief Update weather condition key (canonical or recognized alias). */
int surface_weather_widget_set_condition(const char *cond);
/** @brief Update relative humidity percentage (0..100). */
void surface_weather_widget_set_humidity(int humidity);
/** @brief Update wind speed in km/h (0..300). */
void surface_weather_widget_set_wind(int wind_kmh);
/** @brief Select display unit: 0 for Celsius, 1 for Fahrenheit. */
void surface_weather_widget_set_fahrenheit(int fahrenheit);
/** @brief Update timestamp or data-source caption shown on the Weather header. */
void surface_weather_widget_set_updated(const char *updated);
/** @brief Update 3-day forecast string ("Day:cond:hi/lo ..."). */
int surface_weather_widget_set_forecast(const char *forecast);
/** @brief Expand (1) or collapse (0) the hour-by-hour forecast section. */
void surface_weather_widget_set_hourly_open(int open);
/** @brief Update hour-by-hour forecast string ("HH:MM:cond:temp ..."). */
int surface_weather_widget_set_hourly(const char *hourly);
/** @brief Close the Weather widget if open. */
void surface_weather_widget_close(void);

/** @brief Snapshot of the floating Stock Market widget state for VFS inspection. */
typedef struct {
    int  open;
    int  expanded;
    int  show_points;
    int  index_count;
    int  watch_count;
    char title[24];
    char status[24];
    char indices[128];
    char watchlist[224];
    char summary_indices[128];
} surface_stocks_status_t;

/** @brief Open or raise the floating Stock Market desktop widget. */
tiku_window_t *surface_stocks_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path);

/** @brief Periodic desktop turn hook for the Stock Market widget. */
void surface_stocks_widget_tick(int64_t now);

/** @brief Copy live Stock Market widget state on the desktop thread. */
void surface_stocks_widget_status(surface_stocks_status_t *out);

/** @brief Validate a space-separated list of up to @p max_items stock/index entries.
 *  @return 1 if valid, 0 otherwise. */
int surface_stocks_validate_list(const char *raw, size_t len, int max_items);

/** @brief Validate a single-ticker upsert or drop command for /stocks/quote.
 *  @return 1 if valid, 0 otherwise. */
int surface_stocks_validate_quote(const char *raw, size_t len);

/** @brief Update Stock Market header title on the desktop thread. */
void surface_stocks_widget_set_title(const char *title);
/** @brief Update Stock Market status/updated caption on the desktop thread. */
void surface_stocks_widget_set_status(const char *status);
/** @brief Select change display: 0 for percent ("pct"), 1 for points ("pts"). */
void surface_stocks_widget_set_points(int show_points);
/** @brief Expand (1) or collapse (0) the extended watchlist view. */
void surface_stocks_widget_set_expanded(int expanded);
/** @brief Replace up to 3 market indices ("SYM:PRICE[:CHG]:PCT ..."). */
int surface_stocks_widget_set_indices(const char *indices);
/** @brief Replace up to 8 watchlist stocks ("SYM:PRICE[:CHG]:PCT ..."). */
int surface_stocks_widget_set_watchlist(const char *watchlist);
/** @brief Upsert one stock/index ("SYM:...", "index:SYM:...") or drop ("drop:SYM"). */
int surface_stocks_widget_apply_quote(const char *cmd);
/** @brief Close the Stock Market widget if open. */
void surface_stocks_widget_close(void);

/** @brief Refresh time-bearing desktop widgets after a timezone change. */
void surface_widgets_on_timezone_changed(void);

#endif /* SURFACE_WIDGETS_H_ */
