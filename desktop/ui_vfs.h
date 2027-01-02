/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ui_vfs.h - Desktop snapshots and commands
 *
 * Defines the records passed between the kernel VFS and the desktop through
 * the snapshot and command queues.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_UI_VFS_H_
#define SURFACE_UI_VFS_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#if !SURFACE_EXTERNAL_WIDGETS
#include "../packages/widgets/dengue/dengue_sg.h"
#endif
#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief A story photo's progress in the News reader. */
typedef enum {
    SURFACE_NEWS_PHOTO_IDLE = 0,   /**< the story has no photo, or no story is selected */
    SURFACE_NEWS_PHOTO_LOADING,    /**< queued, in transfer or decoding */
    SURFACE_NEWS_PHOTO_READY,
    SURFACE_NEWS_PHOTO_ERROR
} surface_news_photo_t;

/** @brief The News reader's position in its selected story. */
typedef struct {
    int32_t article;       /**< selected story, -1 without a session or a story */
    int32_t scroll_y;      /**< pixels of the story scrolled above the view */
    int32_t anchor_line;   /**< first laid-out line not wholly above the view, or -1 */
    int32_t anchor_y;      /**< that line's top less the view's top, in pixels */
    int32_t photo_h;       /**< height of the photo laid out in the story, 0 without one */
    uint8_t photo_state;   /**< a surface_news_photo_t for the selected story */
} surface_news_reading_t;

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

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Fill @p out with the active News session's position on the desktop
 *  thread; news.c provides it in a build with SURFACE_NET_PREFS=1. */
void surface_news_reading(surface_news_reading_t *out);
/** @brief Read the News record: schema=1 and the fields of
 *  surface_news_reading_t, the photo's state by name. */
int surface_ui_read_news_state(char *buf, size_t cap);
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
/** @brief Snap all open desktop widgets into optimal non-overlapping placement. */
int surface_ui_write_widgets_snap(const char *buf, size_t len);
/** @brief Read whether a dropped widget aligns with nearby edges and centers. */
int surface_ui_read_widgets_snap_on_release(char *buf, size_t cap);
/** @brief Enable ("1"), disable ("0") or toggle ("t") alignment on release. */
int surface_ui_write_widgets_snap_on_release(const char *buf, size_t len);
/** @brief Read whether the desktop arranges widgets automatically. */
int surface_ui_read_widgets_auto_snap(char *buf, size_t cap);
/** @brief Enable ("1"), disable ("0") or toggle ("t") automatic layout. */
int surface_ui_write_widgets_auto_snap(const char *buf, size_t len);
/** @brief Read whether entering Widgets mode arranges the open widgets. */
int surface_ui_read_widgets_snap_on_enter(char *buf, size_t cap);
/** @brief Enable ("1"), disable ("0") or toggle ("t") arranging the open
 *         widgets on entering Widgets mode. */
int surface_ui_write_widgets_snap_on_enter(const char *buf, size_t len);
/** @brief Read whether the Desktop shows the widgets behind the programs. */
int surface_ui_read_widgets_on_desktop(char *buf, size_t cap);
/** @brief Show ("1"), hide ("0") or toggle ("t") the widgets on the Desktop. */
int surface_ui_write_widgets_on_desktop(const char *buf, size_t len);
/** @brief Read the screen of widgets that Widgets mode shows, from 1. */
int surface_ui_read_widgets_screen(char *buf, size_t cap);
/** @brief Show another screen of widgets, from 1, in Widgets mode.  A number
 *         without widgets, and any on the Desktop, changes nothing. */
int surface_ui_write_widgets_screen(const char *buf, size_t len);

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
/**
 * @brief Copy up to @p cap bytes of the launch list from byte @p offset on,
 *        with no NUL; @p total receives the list's length. Return the bytes
 *        copied.
 */
int surface_ui_read_launch_at(uint32_t offset, char *buf, size_t cap, uint32_t *total);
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
/** @brief Read the open windows, one tab-separated row each: ID, focused,
 *         minimized, frame as x,y,w,h, hidden, widget, and the title last. */
int surface_ui_read_windows_list(char *buf, size_t cap);
/**
 * @brief Copy up to @p cap bytes of the window list from byte @p offset on,
 *        with no NUL; @p total receives the list's length. Return the bytes
 *        copied or SURFACE_UI_EIO.
 */
int surface_ui_read_windows_list_at(uint32_t offset, char *buf, size_t cap,
                                    uint32_t *total);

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
/** @brief Read the Radar record: schema=1, the view, Radar's state, the
 *  decoded tiles held, the decode jobs not yet freed and the armed fixture
 *  package, or "none". */
int surface_ui_read_weather_radar(char *buf, size_t cap);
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

/** @brief Read whether Pomodoro widget is open ("0" or "1"). */
int surface_ui_read_pomodoro_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Pomodoro widget. */
int surface_ui_write_pomodoro_open(const char *buf, size_t len);
/** @brief Read Pomodoro mode ("focus", "short" or "long"). */
int surface_ui_read_pomodoro_mode(char *buf, size_t cap);
/** @brief Set Pomodoro mode ("focus", "short" or "long"). */
int surface_ui_write_pomodoro_mode(const char *buf, size_t len);
/** @brief Read Pomodoro state ("idle", "running", "paused" or "done"). */
int surface_ui_read_pomodoro_state(char *buf, size_t cap);
/** @brief Control Pomodoro ("start", "pause", "reset" or "toggle"/"t"). */
int surface_ui_write_pomodoro_state(const char *buf, size_t len);
/** @brief Read remaining Pomodoro countdown seconds. */
int surface_ui_read_pomodoro_remaining(char *buf, size_t cap);
/** @brief Override remaining Pomodoro countdown seconds (1..7200). */
int surface_ui_write_pomodoro_remaining(const char *buf, size_t len);
/** @brief Read completed Pomodoro session count. */
int surface_ui_read_pomodoro_completed(char *buf, size_t cap);
/** @brief Set completed Pomodoro session count (0..999). */
int surface_ui_write_pomodoro_completed(const char *buf, size_t len);
/** @brief Read single-line Pomodoro summary. */
int surface_ui_read_pomodoro_summary(char *buf, size_t cap);

/** @brief Read whether World Clock widget is open ("0" or "1"). */
int surface_ui_read_worldclock_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") World Clock widget. */
int surface_ui_write_worldclock_open(const char *buf, size_t len);
/** @brief Read World Clock hour format ("24h" or "12h"). */
int surface_ui_read_worldclock_format(char *buf, size_t cap);
/** @brief Set World Clock format ("24h", "12h" or "t"). */
int surface_ui_write_worldclock_format(const char *buf, size_t len);
/** @brief Read World Clock cities ("Label:+H:MM ..."). */
int surface_ui_read_worldclock_cities(char *buf, size_t cap);
/** @brief Replace World Clock cities (1..4 "Label:+H[:MM]" tokens). */
int surface_ui_write_worldclock_cities(const char *buf, size_t len);
/** @brief Read live World Clock summary. */
int surface_ui_read_worldclock_summary(char *buf, size_t cap);

/** @brief Read whether Timers widget is open ("0" or "1"). */
int surface_ui_read_timer_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Timers widget. */
int surface_ui_write_timer_open(const char *buf, size_t len);
/** @brief Read all three countdown timer slots. */
int surface_ui_read_timer_slots(char *buf, size_t cap);
/** @brief Configure one timer slot ("<1..3>:<sec>[:<label>]"). */
int surface_ui_write_timer_set(const char *buf, size_t len);
/** @brief Act on one timer slot ("start:1", "pause:2", "reset:3", "toggle:1"). */
int surface_ui_write_timer_action(const char *buf, size_t len);
/** @brief Read single-line Timers summary. */
int surface_ui_read_timer_summary(char *buf, size_t cap);

/** @brief Read whether Stopwatch widget is open ("0" or "1"). */
int surface_ui_read_stopwatch_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Stopwatch widget. */
int surface_ui_write_stopwatch_open(const char *buf, size_t len);
/** @brief Read Stopwatch state ("idle", "running" or "paused"). */
int surface_ui_read_stopwatch_state(char *buf, size_t cap);
/** @brief Control Stopwatch ("start", "stop", "lap", "reset" or "toggle"/"t"). */
int surface_ui_write_stopwatch_state(const char *buf, size_t len);
/** @brief Read Stopwatch elapsed milliseconds. */
int surface_ui_read_stopwatch_elapsed(char *buf, size_t cap);
/** @brief Read recorded Stopwatch lap split times. */
int surface_ui_read_stopwatch_laps(char *buf, size_t cap);
/** @brief Read single-line Stopwatch summary. */
int surface_ui_read_stopwatch_summary(char *buf, size_t cap);

/** @brief Read whether Checklist widget is open ("0" or "1"). */
int surface_ui_read_todo_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Checklist widget. */
int surface_ui_write_todo_open(const char *buf, size_t len);
/** @brief Read Checklist items ("[x] ...; [ ] ..."). */
int surface_ui_read_todo_items(char *buf, size_t cap);
/** @brief Replace Checklist items from semicolon or newline-separated text. */
int surface_ui_write_todo_items(const char *buf, size_t len);
/** @brief Append one new unchecked Checklist item. */
int surface_ui_write_todo_add(const char *buf, size_t len);
/** @brief Toggle Checklist item by 1-based index (1..7). */
int surface_ui_write_todo_toggle(const char *buf, size_t len);
/** @brief Remove checked items from the Checklist. */
int surface_ui_write_todo_clear_done(const char *buf, size_t len);
/** @brief Read single-line Checklist summary. */
int surface_ui_read_todo_summary(char *buf, size_t cap);

/** @brief Read whether Tally Counter widget is open ("0" or "1"). */
int surface_ui_read_counter_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Tally Counter widget. */
int surface_ui_write_counter_open(const char *buf, size_t len);
/** @brief Read active Tally slot index (1..4). */
int surface_ui_read_counter_active(char *buf, size_t cap);
/** @brief Select active Tally slot (1..4). */
int surface_ui_write_counter_active(const char *buf, size_t len);
/** @brief Read active Tally slot value. */
int surface_ui_read_counter_value(char *buf, size_t cap);
/** @brief Set active Tally slot value (-9999..99999). */
int surface_ui_write_counter_value(const char *buf, size_t len);
/** @brief Read active Tally slot goal. */
int surface_ui_read_counter_goal(char *buf, size_t cap);
/** @brief Set active Tally slot goal (0..99999). */
int surface_ui_write_counter_goal(const char *buf, size_t len);
/** @brief Read all four Tally slots ("Name:Val:Goal ..."). */
int surface_ui_read_counter_slots(char *buf, size_t cap);
/** @brief Replace Tally slots ("Name:Val:Goal ..."). */
int surface_ui_write_counter_slots(const char *buf, size_t len);
/** @brief Read single-line Tally summary. */
int surface_ui_read_counter_summary(char *buf, size_t cap);

/** @brief Read whether Sketchpad widget is open ("0" or "1"). */
int surface_ui_read_sketch_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Sketchpad widget. */
int surface_ui_write_sketch_open(const char *buf, size_t len);
/** @brief Read Sketchpad active pen color name. */
int surface_ui_read_sketch_color(char *buf, size_t cap);
/** @brief Set Sketchpad pen color ("ink", "blue", "red", "green", "amber", "eraser" or 0..5). */
int surface_ui_write_sketch_color(const char *buf, size_t len);
/** @brief Read Sketchpad brush size ("thin" or "thick"). */
int surface_ui_read_sketch_brush(char *buf, size_t cap);
/** @brief Set Sketchpad brush size ("thin"/"1", "thick"/"2" or "t"). */
int surface_ui_write_sketch_brush(const char *buf, size_t len);
/** @brief Read Sketchpad stroke count. */
int surface_ui_read_sketch_strokes(char *buf, size_t cap);
/** @brief Clear the Sketchpad canvas. */
int surface_ui_write_sketch_clear(const char *buf, size_t len);

/** @brief Read whether Now Playing widget is open ("0" or "1"). */
int surface_ui_read_media_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Now Playing widget. */
int surface_ui_write_media_open(const char *buf, size_t len);
/** @brief Read Now Playing track title. */
int surface_ui_read_media_title(char *buf, size_t cap);
/** @brief Set Now Playing track title. */
int surface_ui_write_media_title(const char *buf, size_t len);
/** @brief Read Now Playing artist subtitle. */
int surface_ui_read_media_artist(char *buf, size_t cap);
/** @brief Set Now Playing artist subtitle. */
int surface_ui_write_media_artist(const char *buf, size_t len);
/** @brief Read Now Playing playback state ("stopped", "playing" or "paused"). */
int surface_ui_read_media_state(char *buf, size_t cap);
/** @brief Set Now Playing playback state ("stopped", "playing", "paused" or "t"). */
int surface_ui_write_media_state(const char *buf, size_t len);
/** @brief Read Now Playing progress ("pos/dur" in seconds). */
int surface_ui_read_media_progress(char *buf, size_t cap);
/** @brief Set Now Playing progress ("pos/dur" in seconds). */
int surface_ui_write_media_progress(const char *buf, size_t len);
/** @brief Read Now Playing volume (0..100). */
int surface_ui_read_media_volume(char *buf, size_t cap);
/** @brief Set Now Playing volume (0..100). */
int surface_ui_write_media_volume(const char *buf, size_t len);
/** @brief Read last Now Playing transport command triggered on touch or VFS. */
int surface_ui_read_media_command(char *buf, size_t cap);
/** @brief Send or clear a Now Playing command ("play", "pause", "next", "prev", "clear"). */
int surface_ui_write_media_command(const char *buf, size_t len);
/** @brief Read single-line Now Playing summary. */
int surface_ui_read_media_summary(char *buf, size_t cap);

/** @brief Read whether Smart Home widget is open ("0" or "1"). */
int surface_ui_read_smarthome_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Smart Home widget. */
int surface_ui_write_smarthome_open(const char *buf, size_t len);
/** @brief Read Smart Home room header name. */
int surface_ui_read_smarthome_room(char *buf, size_t cap);
/** @brief Set Smart Home room header name. */
int surface_ui_write_smarthome_room(const char *buf, size_t len);
/** @brief Read Smart Home climate ("tempC:hum%:co2ppm"). */
int surface_ui_read_smarthome_climate(char *buf, size_t cap);
/** @brief Set Smart Home climate ("tempC:hum%[:co2ppm]"). */
int surface_ui_write_smarthome_climate(const char *buf, size_t len);
/** @brief Read Smart Home device tiles ("Name:0|1:pct ..."). */
int surface_ui_read_smarthome_devices(char *buf, size_t cap);
/** @brief Replace Smart Home device tiles (1..4 "Name:0|1:pct" tokens). */
int surface_ui_write_smarthome_devices(const char *buf, size_t len);
/** @brief Toggle a Smart Home device ("1".."4", name, "all_on", "all_off"). */
int surface_ui_write_smarthome_toggle(const char *buf, size_t len);
/** @brief Read single-line Smart Home summary. */
int surface_ui_read_smarthome_summary(char *buf, size_t cap);

/** @brief Read whether Telemetry widget is open ("0" or "1"). */
int surface_ui_read_telemetry_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") Telemetry widget. */
int surface_ui_write_telemetry_open(const char *buf, size_t len);
/** @brief Read active Telemetry channel ("heap" or "custom"). */
int surface_ui_read_telemetry_channel(char *buf, size_t cap);
/** @brief Select Telemetry channel ("heap", "custom" or "t"). */
int surface_ui_write_telemetry_channel(const char *buf, size_t len);
/** @brief Read active Telemetry label. */
int surface_ui_read_telemetry_label(char *buf, size_t cap);
/** @brief Set custom Telemetry channel label. */
int surface_ui_write_telemetry_label(const char *buf, size_t len);
/** @brief Read active Telemetry unit. */
int surface_ui_read_telemetry_unit(char *buf, size_t cap);
/** @brief Set custom Telemetry channel unit. */
int surface_ui_write_telemetry_unit(const char *buf, size_t len);
/** @brief Read latest sample on the active Telemetry channel. */
int surface_ui_read_telemetry_value(char *buf, size_t cap);
/** @brief Push a numeric sample into the custom Telemetry sparkline ring. */
int surface_ui_write_telemetry_push(const char *buf, size_t len);
/** @brief Clear all samples on the custom Telemetry channel. */
int surface_ui_write_telemetry_clear(const char *buf, size_t len);
/** @brief Read single-line Telemetry summary. */
int surface_ui_read_telemetry_summary(char *buf, size_t cap);

#if !SURFACE_EXTERNAL_WIDGETS
/** @brief Queue a full Singapore Dengue snapshot for the desktop thread. */
int surface_ui_apply_dengue_snapshot(const surface_dengue_snapshot_t *snap);
#endif
/** @brief Read whether the Dengue (Singapore) widget is open ("0" or "1"). */
int surface_ui_read_dengue_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Dengue (Singapore) widget. */
int surface_ui_write_dengue_open(const char *buf, size_t len);
/** @brief Read configured 6-digit Singapore postal code. */
int surface_ui_read_dengue_postal(char *buf, size_t cap);
/** @brief Set 6-digit Singapore postal code and recompute cluster distances. */
int surface_ui_write_dengue_postal(const char *buf, size_t len);
/** @brief Read resolved Singapore planning area / neighborhood. */
int surface_ui_read_dengue_area(char *buf, size_t cap);
/** @brief Read nearest active dengue cluster locality. */
int surface_ui_read_dengue_nearest_name(char *buf, size_t cap);
/** @brief Read distance in meters to the nearest active dengue cluster. */
int surface_ui_read_dengue_nearest_dist_m(char *buf, size_t cap);
/** @brief Read case count of the nearest active dengue cluster. */
int surface_ui_read_dengue_nearest_cases(char *buf, size_t cap);
/** @brief Read total active dengue cluster count across Singapore. */
int surface_ui_read_dengue_active_clusters(char *buf, size_t cap);
/** @brief Read red-alert (>=10 cases) dengue cluster count across Singapore. */
int surface_ui_read_dengue_red_clusters(char *buf, size_t cap);
/** @brief Read Singapore current-week dengue cases. */
int surface_ui_read_dengue_cases_now(char *buf, size_t cap);
/** @brief Set Singapore current-week dengue cases (0..65535). */
int surface_ui_write_dengue_cases_now(const char *buf, size_t len);
/** @brief Read Singapore previous-week dengue cases. */
int surface_ui_read_dengue_cases_prev_week(char *buf, size_t cap);
/** @brief Set Singapore previous-week dengue cases (0..65535). */
int surface_ui_write_dengue_cases_prev_week(const char *buf, size_t len);
/** @brief Read Singapore cumulative year-to-date dengue cases. */
int surface_ui_read_dengue_cases_year(char *buf, size_t cap);
/** @brief Set Singapore cumulative year-to-date dengue cases (0..999999). */
int surface_ui_write_dengue_cases_year(const char *buf, size_t len);
/** @brief Read Dengue updated timestamp or data-source caption. */
int surface_ui_read_dengue_updated(char *buf, size_t cap);
/** @brief Set Dengue updated caption (1..15 printable bytes). */
int surface_ui_write_dengue_updated(const char *buf, size_t len);
/** @brief Replace clusters from "lat_e5:lon_e5:cases:locality;..." text. */
int surface_ui_write_dengue_clusters(const char *buf, size_t len);
/** @brief Read single-line Dengue (Singapore) summary across all fields. */
int surface_ui_read_dengue_summary(char *buf, size_t cap);

#if SURFACE_NET_PREFS
/** @brief Read whether the Web Page widget is open ("0" or "1"). */
int surface_ui_read_web_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Web Page widget. */
int surface_ui_write_web_open(const char *buf, size_t len);
/** @brief Read configured Web Page widget URL. */
int surface_ui_read_web_url(char *buf, size_t cap);
/** @brief Set and persist configured Web Page widget URL. */
int surface_ui_write_web_url(const char *buf, size_t len);
/** @brief Read Web Page widget auto-refresh cadence in minutes (0, 5, 15). */
int surface_ui_read_web_refresh_min(char *buf, size_t cap);
/** @brief Set Web Page widget auto-refresh cadence in minutes (0, 5, 15). */
int surface_ui_write_web_refresh_min(const char *buf, size_t len);
/** @brief Trigger an immediate reload of the Web Page widget. */
int surface_ui_write_web_reload(const char *buf, size_t len);
/** @brief Open or raise TikuBrowser on the Web Page widget's configured URL. */
int surface_ui_write_web_launch(const char *buf, size_t len);
/** @brief Read latest Web Page widget fetch status string. */
int surface_ui_read_web_status(char *buf, size_t cap);
/** @brief Read single-line Web Page widget summary. */
int surface_ui_read_web_summary(char *buf, size_t cap);

/** @brief Read whether the News widget is open ("0" or "1"). */
int surface_ui_read_news_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the News widget. */
int surface_ui_write_news_open(const char *buf, size_t len);
/** @brief Read configured News widget RSS/Atom feed URL. */
int surface_ui_read_news_url(char *buf, size_t cap);
/** @brief Set and persist configured News widget RSS/Atom feed URL. */
int surface_ui_write_news_url(const char *buf, size_t len);
/** @brief Read active News widget source display label. */
int surface_ui_read_news_source(char *buf, size_t cap);
/** @brief Select a built-in/custom TikuNews source index for the News widget. */
int surface_ui_write_news_source(const char *buf, size_t len);
/** @brief Read News widget auto-refresh cadence in minutes (0, 15, 30). */
int surface_ui_read_news_refresh_min(char *buf, size_t cap);
/** @brief Set News widget auto-refresh cadence in minutes (0, 15, 30). */
int surface_ui_write_news_refresh_min(const char *buf, size_t len);
/** @brief Read whether the News widget uses Large screen-height view ("0" or "1"). */
int surface_ui_read_news_large(char *buf, size_t cap);
/** @brief Set News widget layout to Compact ("0") or Large ("1"). */
int surface_ui_write_news_large(const char *buf, size_t len);
/** @brief Read whether a tapped headline of the News widget opens TikuNews ("0" or "1"). */
int surface_ui_read_news_open_news(char *buf, size_t cap);
/** @brief Set whether a tapped headline of the News widget opens TikuNews ("0" or "1"). */
int surface_ui_write_news_open_news(const char *buf, size_t len);
/** @brief Trigger an immediate feed reload in the News widget. */
int surface_ui_write_news_reload(const char *buf, size_t len);
/** @brief Open or raise TikuNews on the widget's active source and story. */
int surface_ui_write_news_launch(const char *buf, size_t len);
/** @brief Read latest News widget status string. */
int surface_ui_read_news_status(char *buf, size_t cap);
#endif

#if SURFACE_RADIO
/** @brief Read whether the Radio widget is open ("0" or "1"). */
int surface_ui_read_radio_open(char *buf, size_t cap);
/** @brief Open ("1"), close ("0") or toggle ("t") the Radio widget. */
int surface_ui_write_radio_open(const char *buf, size_t len);
/** @brief Read whether the radio plays, in the program or the widget ("0" or "1"). */
int surface_ui_read_radio_playing(char *buf, size_t cap);
/** @brief Open the widget and play ("1"), stop ("0") or toggle ("t"). */
int surface_ui_write_radio_playing(const char *buf, size_t len);
/** @brief Read the name of the station the radio is set to. */
int surface_ui_read_radio_station(char *buf, size_t cap);
/** @brief Set the radio to a station by its name or its number among all
 *         stations, from 1; one that does not exist leaves it as it is. */
int surface_ui_write_radio_station(const char *buf, size_t len);
/** @brief Read the radio's volume, 0 to 100; SURFACE_UI_EIO before the
 *         radio was used. */
int surface_ui_read_radio_volume(char *buf, size_t cap);
/** @brief Set the radio's volume, 0 to 100. */
int surface_ui_write_radio_volume(const char *buf, size_t len);
/** @brief Read the title of what the radio plays, or an empty line. */
int surface_ui_read_radio_title(char *buf, size_t cap);
/** @brief Read what the radio does, or why it is silent. */
int surface_ui_read_radio_status(char *buf, size_t cap);
/** @brief Read which countries' stations are shown, such as
 *         "Singapore=1 Sweden=0"; SURFACE_UI_EIO until the radio's settings
 *         are read, which the first call asks for. */
int surface_ui_read_radio_countries(char *buf, size_t cap);
/** @brief Show a country's stations ("Sweden=1") or not ("Sweden=0"). */
int surface_ui_write_radio_countries(const char *buf, size_t len);
#endif

#endif /* SURFACE_UI_VFS_H_ */
