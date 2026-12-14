/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * ui_vfs.h - thread-safe snapshot and command bridge exposing desktop UI
 * state through the kernel VFS under /surface.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_UI_VFS_H_
#define SURFACE_UI_VFS_H_

#include <stddef.h>
#include <stdint.h>

/** @brief Status codes returned by desktop UI VFS handlers. */
typedef enum {
    SURFACE_UI_OK = 0,
    SURFACE_UI_ENOENT = -2,
    SURFACE_UI_EACCES = -3,
    SURFACE_UI_EINVAL = -4,
    SURFACE_UI_EIO = -7,
    SURFACE_UI_EBUSY = -11
} surface_ui_err_t;

/** @brief Per-entry callback for dynamic /surface/windows listings. */
typedef void (*surface_ui_list_cb)(const char *name, void *ctx);

/** @brief Nonzero when queued UI VFS commands await desktop-thread execution. */
int surface_ui_vfs_pending(void);

/** @brief Wake the desktop thread after queueing a UI VFS command. */
void surface_ui_vfs_wake(void);

/** @brief Drain queued commands and publish a fresh snapshot on the desktop thread. */
void surface_ui_vfs_poll(void);

/** @brief Reset snapshot and command queue state (for host tests). */
void surface_ui_vfs_reset(void);

/** @brief Read active theme ("light", "dark" or "mono"). */
int surface_ui_read_theme(char *buf, size_t cap);
/** @brief Queue a theme switch ("light", "dark" or "mono"). */
int surface_ui_write_theme(const char *buf, size_t len);
/** @brief Read whether Widgets-only mode is active ("0" or "1"). */
int surface_ui_read_widget_mode(char *buf, size_t cap);
/** @brief Enter ("1"), exit ("0") or toggle ("t") Widgets-only mode. */
int surface_ui_write_widget_mode(const char *buf, size_t len);

/** @brief Read active wallpaper path or "none". */
int surface_ui_read_wallpaper(char *buf, size_t cap);
/** @brief Queue a wallpaper path or "none"/"solid" backdrop change. */
int surface_ui_write_wallpaper(const char *buf, size_t len);
/** @brief Read newline-separated list of available stock wallpapers. */
int surface_ui_read_wallpapers(char *buf, size_t cap);

/** @brief Read panel geometry and hardware acceleration summary. */
int surface_ui_read_screen(char *buf, size_t cap);
/** @brief Read desktop memory breakdown across PSRAM, heap, frames and stacks. */
int surface_ui_read_memory(char *buf, size_t cap);

/** @brief Read touch magnifier enabled state ("0" or "1"). */
int surface_ui_read_touch_magnifier(char *buf, size_t cap);
/** @brief Enable ("1"), disable ("0") or toggle ("t") touch magnifier. */
int surface_ui_write_touch_magnifier(const char *buf, size_t len);
/** @brief Read whether the on-screen touch keyboard is raised ("0" or "1"). */
int surface_ui_read_keyboard(char *buf, size_t cap);

/** @brief Read desktop clipboard text. */
int surface_ui_read_clipboard(char *buf, size_t cap);
/** @brief Queue replacement of the desktop clipboard text. */
int surface_ui_write_clipboard(const char *buf, size_t len);

/** @brief Queue an informational desktop notification alert. */
int surface_ui_write_notify(const char *buf, size_t len);

/** @brief Read the list of launchable built-in application and widget ids. */
int surface_ui_read_launch(char *buf, size_t cap);
/** @brief Queue launching a built-in application or widget by id. */
int surface_ui_write_launch(const char *buf, size_t len);

/** @brief Queue opening a file or folder path in the desktop shell. */
int surface_ui_write_open(const char *buf, size_t len);
/** @brief Queue saving the live framebuffer as a PNG at @p path. */
int surface_ui_write_screenshot(const char *buf, size_t len);

/** @brief Read active Deskbar dock edge name. */
int surface_ui_read_deskbar_edge(char *buf, size_t cap);
/** @brief Queue a Deskbar dock edge change. */
int surface_ui_write_deskbar_edge(const char *buf, size_t len);
/** @brief Read Deskbar frame as "x,y,w,h". */
int surface_ui_read_deskbar_frame(char *buf, size_t cap);
/** @brief Read Deskbar clock visibility ("0" or "1"). */
int surface_ui_read_deskbar_clock(char *buf, size_t cap);
/** @brief Show ("1"), hide ("0") or toggle ("t") the Deskbar clock. */
int surface_ui_write_deskbar_clock(const char *buf, size_t len);
/** @brief Read pinned Deskbar tray replicants. */
int surface_ui_read_deskbar_tray(char *buf, size_t cap);
/** @brief Add ("add:<label>:<path>" or "add <label> <path>") or remove
 *         ("drop:<id>" or "drop <id>") a tray replicant. */
int surface_ui_write_deskbar_tray(const char *buf, size_t len);

/** @brief Read active UI font size in pixels. */
int surface_ui_read_font_size(char *buf, size_t cap);
/** @brief Set UI font size (10, 12, 14 or 16 px). */
int surface_ui_write_font_size(const char *buf, size_t len);
/** @brief Read active UI font family and comma-separated offered families. */
int surface_ui_read_font_family(char *buf, size_t cap);
/** @brief Set UI font family by offered name. */
int surface_ui_write_font_family(const char *buf, size_t len);

/** @brief Read mouse tracking speed (50..400). */
int surface_ui_read_mouse_speed(char *buf, size_t cap);
/** @brief Set mouse tracking speed (50..400). */
int surface_ui_write_mouse_speed(const char *buf, size_t len);
/** @brief Read mouse cursor size in pixels (12, 16, 20, 24 or 32). */
int surface_ui_read_mouse_cursor_size(char *buf, size_t cap);
/** @brief Set mouse cursor size in pixels (12, 16, 20, 24 or 32). */
int surface_ui_write_mouse_cursor_size(const char *buf, size_t len);

/** @brief Read GlobalMenuBar preference ("0" or "1"). */
int surface_ui_read_pref_menubar(char *buf, size_t cap);
/** @brief Set or toggle GlobalMenuBar preference. */
int surface_ui_write_pref_menubar(const char *buf, size_t len);
/** @brief Read ReduceMotion preference ("0" or "1"). */
int surface_ui_read_pref_motion(char *buf, size_t cap);
/** @brief Set or toggle ReduceMotion preference. */
int surface_ui_write_pref_motion(const char *buf, size_t len);
/** @brief Read Desktop icon size in pixels. */
int surface_ui_read_pref_icon_size(char *buf, size_t cap);
/** @brief Set Desktop icon size (32, 40, 48, 64, 96 or 128 px). */
int surface_ui_write_pref_icon_size(const char *buf, size_t len);

/** @brief Read count of open desktop windows. */
int surface_ui_read_windows_count(char *buf, size_t cap);
/** @brief Read focused window id (0 when none). */
int surface_ui_read_windows_focused(char *buf, size_t cap);
/** @brief Queue focusing window @p id. */
int surface_ui_write_windows_focused(const char *buf, size_t len);
/** @brief Read tab-separated table of open windows. */
int surface_ui_read_windows_list(char *buf, size_t cap);

/** @brief Enumerate dynamic children under /surface/windows/@p prefix. */
void surface_ui_windows_list_dir(const char *prefix, surface_ui_list_cb cb,
                                 void *ctx);
/** @brief Return 1 for a window directory, 0 for a window file, or ENOENT. */
int surface_ui_windows_is_dir(const char *name);
/** @brief Read dynamic /surface/windows/@p name field. */
int surface_ui_windows_read(const char *name, char *buf, size_t cap);
/** @brief Write dynamic /surface/windows/@p name field. */
int surface_ui_windows_write(const char *name, const char *buf, size_t len);

/** @brief Read whether the Clock widget is open ("0" or "1"). */
int surface_ui_read_clock_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Clock widget. */
int surface_ui_write_clock_open(const char *buf, size_t len);
/** @brief Read Clock display mode ("digital" or "analog"). */
int surface_ui_read_clock_mode(char *buf, size_t cap);
/** @brief Switch Clock display mode ("digital" or "analog"). */
int surface_ui_write_clock_mode(const char *buf, size_t len);
/** @brief Read whether the Clock shows seconds ("0" or "1"). */
int surface_ui_read_clock_seconds(char *buf, size_t cap);
/** @brief Enable ("1"), disable ("0") or toggle ("t") Clock seconds. */
int surface_ui_write_clock_seconds(const char *buf, size_t len);

/** @brief Read whether the Calendar widget is open ("0" or "1"). */
int surface_ui_read_cal_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Calendar widget. */
int surface_ui_write_cal_open(const char *buf, size_t len);
/** @brief Read selected Calendar date as "YYYY-MM-DD". */
int surface_ui_read_cal_date(char *buf, size_t cap);
/** @brief Set Calendar date ("YYYY-MM-DD" or "today"). */
int surface_ui_write_cal_date(const char *buf, size_t len);

/** @brief Read whether Sticky Notes has any open note ("0" or "1"). */
int surface_ui_read_notes_open(char *buf, size_t cap);
/** @brief Open ("1"), close all ("0") or toggle ("t") Sticky Notes. */
int surface_ui_write_notes_open(const char *buf, size_t len);
/** @brief Read number of open Sticky Notes windows. */
int surface_ui_read_notes_count(char *buf, size_t cap);
/** @brief Post a new Sticky Note containing the written text. */
int surface_ui_write_notes_new(const char *buf, size_t len);

/** @brief Read whether the Slideshow widget is open ("0" or "1"). */
int surface_ui_read_slide_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Slideshow widget. */
int surface_ui_write_slide_open(const char *buf, size_t len);
/** @brief Read whether Slideshow auto-advance is running ("0" or "1"). */
int surface_ui_read_slide_playing(char *buf, size_t cap);
/** @brief Pause ("0"), resume ("1") or toggle ("t") Slideshow playback. */
int surface_ui_write_slide_playing(const char *buf, size_t len);
/** @brief Read number of slides loaded in the Slideshow widget. */
int surface_ui_read_slide_count(char *buf, size_t cap);
/** @brief Read active Slideshow slide ("index/count path" or "0/0"). */
int surface_ui_read_slide_current(char *buf, size_t cap);
/** @brief Step ("next"/"prev"), jump (1-based index), or set image/folder path. */
int surface_ui_write_slide_current(const char *buf, size_t len);

/** @brief Read whether the Weather widget is open ("0" or "1"). */
int surface_ui_read_weather_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Weather widget. */
int surface_ui_write_weather_open(const char *buf, size_t len);
/** @brief Read Weather city name. */
int surface_ui_read_weather_city(char *buf, size_t cap);
/** @brief Set Weather city name (1..31 printable bytes). */
int surface_ui_write_weather_city(const char *buf, size_t len);
/** @brief Read Weather current temperature in integer degrees Celsius. */
int surface_ui_read_weather_temp(char *buf, size_t cap);
/** @brief Set Weather current temperature in integer degrees Celsius (-60..60). */
int surface_ui_write_weather_temp(const char *buf, size_t len);
/** @brief Read Weather feels-like temperature in integer degrees Celsius. */
int surface_ui_read_weather_feels(char *buf, size_t cap);
/** @brief Set Weather feels-like temperature in integer degrees Celsius (-60..60). */
int surface_ui_write_weather_feels(const char *buf, size_t len);
/** @brief Read Weather daily high temperature in integer degrees Celsius. */
int surface_ui_read_weather_high(char *buf, size_t cap);
/** @brief Set Weather daily high temperature in integer degrees Celsius (-60..60). */
int surface_ui_write_weather_high(const char *buf, size_t len);
/** @brief Read Weather daily low temperature in integer degrees Celsius. */
int surface_ui_read_weather_low(char *buf, size_t cap);
/** @brief Set Weather daily low temperature in integer degrees Celsius (-60..60). */
int surface_ui_write_weather_low(const char *buf, size_t len);
/** @brief Read Weather canonical condition key. */
int surface_ui_read_weather_condition(char *buf, size_t cap);
/** @brief Set Weather condition key or recognized alias. */
int surface_ui_write_weather_condition(const char *buf, size_t len);
/** @brief Read Weather relative humidity percentage (0..100). */
int surface_ui_read_weather_humidity(char *buf, size_t cap);
/** @brief Set Weather relative humidity percentage (0..100). */
int surface_ui_write_weather_humidity(const char *buf, size_t len);
/** @brief Read Weather wind speed in km/h (0..300). */
int surface_ui_read_weather_wind(char *buf, size_t cap);
/** @brief Set Weather wind speed in km/h (0..300). */
int surface_ui_write_weather_wind(const char *buf, size_t len);
/** @brief Read Weather display temperature unit ("C" or "F"). */
int surface_ui_read_weather_unit(char *buf, size_t cap);
/** @brief Set Weather display unit ("C", "F" or "t" to toggle). */
int surface_ui_write_weather_unit(const char *buf, size_t len);
/** @brief Read Weather updated timestamp or data-source caption. */
int surface_ui_read_weather_updated(char *buf, size_t cap);
/** @brief Set Weather updated caption (1..23 printable bytes). */
int surface_ui_write_weather_updated(const char *buf, size_t len);
/** @brief Read Weather 3-day forecast string ("Day:cond:hi/lo ..."). */
int surface_ui_read_weather_forecast(char *buf, size_t cap);
/** @brief Set Weather 3-day forecast string ("Day:cond:hi/lo ..."). */
int surface_ui_write_weather_forecast(const char *buf, size_t len);
/** @brief Read whether the Weather hour-by-hour forecast is expanded ("0" or "1"). */
int surface_ui_read_weather_hourly_open(char *buf, size_t cap);
/** @brief Expand ("1"), collapse ("0") or toggle ("t") the hourly forecast. */
int surface_ui_write_weather_hourly_open(const char *buf, size_t len);
/** @brief Read Weather hour-by-hour forecast string ("HH:MM:cond:temp ..."). */
int surface_ui_read_weather_hourly(char *buf, size_t cap);
/** @brief Set Weather hour-by-hour forecast string ("HH:MM:cond:temp ..."). */
int surface_ui_write_weather_hourly(const char *buf, size_t len);
/** @brief Read single-line Weather summary across all current fields. */
int surface_ui_read_weather_summary(char *buf, size_t cap);

/** @brief Read whether the Stock Market widget is open ("0" or "1"). */
int surface_ui_read_stocks_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Stock Market widget. */
int surface_ui_write_stocks_open(const char *buf, size_t len);
/** @brief Read Stock Market header title. */
int surface_ui_read_stocks_title(char *buf, size_t cap);
/** @brief Set Stock Market header title (1..23 printable bytes). */
int surface_ui_write_stocks_title(const char *buf, size_t len);
/** @brief Read Stock Market status/updated badge. */
int surface_ui_read_stocks_status(char *buf, size_t cap);
/** @brief Set Stock Market status/updated badge (1..23 printable bytes). */
int surface_ui_write_stocks_status(const char *buf, size_t len);
/** @brief Read Stock Market change display mode ("pct" or "pts"). */
int surface_ui_read_stocks_mode(char *buf, size_t cap);
/** @brief Set Stock Market change mode ("pct", "pts"/"chg", or "t" to toggle). */
int surface_ui_write_stocks_mode(const char *buf, size_t len);
/** @brief Read whether Stock Market extended watchlist is expanded ("0" or "1"). */
int surface_ui_read_stocks_expanded(char *buf, size_t cap);
/** @brief Expand ("1"), collapse ("0") or toggle ("t") the watchlist. */
int surface_ui_write_stocks_expanded(const char *buf, size_t len);
/** @brief Read Stock Market indices ("SYM:PRICE[:CHG]:PCT ..."). */
int surface_ui_read_stocks_indices(char *buf, size_t cap);
/** @brief Replace up to 3 Stock Market indices. */
int surface_ui_write_stocks_indices(const char *buf, size_t len);
/** @brief Read Stock Market individual stocks watchlist. */
int surface_ui_read_stocks_watchlist(char *buf, size_t cap);
/** @brief Replace up to 8 Stock Market watchlist stocks. */
int surface_ui_write_stocks_watchlist(const char *buf, size_t len);
/** @brief Upsert one stock ("SYM:...") / index ("index:SYM:...") or drop ("drop:SYM"). */
int surface_ui_write_stocks_quote(const char *buf, size_t len);
/** @brief Read single-line Stock Market summary across indices and state. */
int surface_ui_read_stocks_summary(char *buf, size_t cap);

#endif /* SURFACE_UI_VFS_H_ */
