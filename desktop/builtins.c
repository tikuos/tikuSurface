/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * builtins.c - Bundled desktop applications
 *
 * Registers applications linked into the firmware for use in the desktop
 * workspace.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "basic_launcher.h"
#if !SURFACE_EXTERNAL_CALCULATOR
#include "../packages/apps/calculator/calculator.h"
#endif
#include "camera.h"
#if !SURFACE_EXTERNAL_MAGNIFY
#include "../packages/apps/magnify/magnify.h"
#endif
#include "notes.h"
#include "datetime_preferences.h"
#if SURFACE_NET_PREFS
#include "browser.h"
#include "news.h"
#include "data_sources_preferences.h"
#include "network_preferences.h"
#include "widgets_web.h"
#include "widgets_news.h"
#endif
#include "recorder.h"
#include "orbit.h"
#include "timezone.h"
#include "widgets.h"
#include "widget_session.h"
#if !SURFACE_EXTERNAL_WIDGETS
#include "widgets_dengue.h"
#include "widgets_more.h"
#endif
#include "widgets_preferences.h"
#include "task_manager.h"
#include "tiku_posix.h"
#include <fcntl.h>
#include "tiku_app_product.h"
#include "terminal.h"
#include "touch_preferences.h"
#if !SURFACE_EXTERNAL_VFS_EXPLORER
#include "../packages/apps/vfs_explorer/vfs_explorer.h"
#endif
#include "tiku_image_window.h"
#include "tiku_trk_builtin.h"
#if TIKU_SHELL_PACKAGE_PROCESSES
#include "tiku_trk_package.h"
#endif
#include <string.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

tiku_window_t *surface_mouse_preferences_open(tiku_workspace_t *, tiku_rect_t, int *, const char *);

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/* TikuImage's viewer, made at its first open and kept while its window
 * closes and opens again. */
static tiku_image_window_t *viewer;
/* Last workspace geometry passed to Image Viewer or Camera, used when a
 * file is chosen from the panel or a captured photo is opened for review. */
static tiku_workspace_t *last_workspace;
static tiku_rect_t last_area;
static int *last_dirty;
static tiku_window_t *image_open(tiku_workspace_t *workspace, tiku_rect_t area,
                                 int *dirty, const char *path);

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Load the image chosen from the desktop file panel. */
static void image_picked(void *ctx, const char *path)
{
    (void)ctx;
    if (last_workspace != NULL && path != NULL)
        (void)image_open(last_workspace, last_area, last_dirty, path);
}
/** @brief Ask the desktop's file panel for an image file. */
static void image_choose(void *ctx)
{
    tiku_trk_builtin_pick_file(NULL, image_picked, ctx);
}
/** @brief Open @p path, or the viewer alone, its window filling @p area
 *         whenever it opens anew. */
static tiku_window_t *image_open(tiku_workspace_t *workspace, tiku_rect_t area,
                                 int *dirty, const char *path)
{
    int fresh;
    last_workspace = workspace;
    last_area = area;
    last_dirty = dirty;
    if (viewer == NULL) {
        viewer = tiku_image_window_new(workspace, dirty, image_choose, NULL);
        if (viewer == NULL) return NULL;
        /* The heap holds a picture the size of the view, not a camera's
         * whole frame beside it. */
        tiku_image_window_bound(viewer, 1);
    }
    fresh = tiku_image_window_handle(viewer) == NULL;
    tiku_image_window_open(viewer);
    if (fresh && tiku_image_window_handle(viewer) != NULL)
        (void)tiku_image_window_zoom(viewer, area);
    if (path != NULL) (void)tiku_image_window_file(viewer, path);
    return tiku_image_window_handle(viewer);
}
/** @brief Each desktop turn: Image Viewer's Watch refresh. */
static void image_tick(int64_t now)
{
    tiku_image_window_tick(viewer, now);
}
/** @brief Show the photo Camera saved at @p path in Image Viewer. */
static void review(const char *path)
{
    if (last_workspace != NULL) (void)image_open(last_workspace, last_area, last_dirty, path);
}
/** @brief Open Camera; saved photos open in Image Viewer via review(). */
static tiku_window_t *camera_entry(tiku_workspace_t *workspace, tiku_rect_t area,
                                   int *dirty, const char *path)
{
    (void)path;
    last_workspace = workspace;
    last_area = area;
    last_dirty = dirty;
    return surface_camera_open(workspace, area, dirty, tiku_trk_builtin_damage, review);
}
/** @brief Open Sound Recorder; a recording opened from Tracker opens it too. */
static tiku_window_t *recorder_entry(tiku_workspace_t *workspace, tiku_rect_t area,
                                     int *dirty, const char *path)
{
    (void)path;
    return surface_recorder_open(workspace, area, dirty, tiku_trk_builtin_damage);
}

#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD) && !SURFACE_EXTERNAL_EDITOR
extern const tiku_app_descriptor_t tiku_edit_app;
#endif

/** @brief Nonzero when @p shell holds an open window titled @p title. */
static int snapshot_has_title(const tiku_trk_builtin_shell_snapshot_t *shell,
                              const char *title)
{
    if (shell == NULL || title == NULL) return 0;
    for (int i = 0; i < shell->win_count; i++) {
        if (strcmp(shell->wins[i].title, title) == 0) return 1;
    }
    return 0;
}

/** @brief Keep shell tray icon @p id visible while @p active is nonzero. */
static void sync_tray_utility(const char *id, const char *icon,
                              const char *tip, int active)
{
    if (active) {
        (void)tiku_trk_builtin_shell_trayicon_set(id, icon, "", tip);
    } else {
        (void)tiku_trk_builtin_shell_trayicon_remove(id);
    }
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

/**
 * @brief Synchronize Deskbar tray utility icons with core system tools and
 *        currently running desktop widgets and utilities.
 */
void surface_builtins_tray_sync(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    int notes_open = 0, clock_open = 0, cal_open = 0;
    surface_weather_status_t weather;
    surface_stocks_status_t stocks;
#if SURFACE_NET_PREFS
    surface_web_widget_status_t web_w;
    surface_news_widget_status_t news_w;
#endif
#if !SURFACE_EXTERNAL_WIDGETS
    int slide_open = 0;
    surface_dengue_status_t dengue;
    surface_pomodoro_status_t pomo;
    surface_worldclock_status_t wclk;
    surface_timer_status_t tmr;
    surface_stopwatch_status_t sw;
    surface_todo_status_t todo;
    surface_counter_status_t cnt;
    surface_sketch_status_t sketch;
    surface_media_status_t media;
    surface_smarthome_status_t home;
    surface_telemetry_status_t tele;
#endif
    int image_open_now;
#if SURFACE_NET_PREFS
    int net_avail = 0;
    char net_icon[24];
    char net_tip[64];
#endif

    /* Core system utilities: always present beside the switch and clock. */
#if SURFACE_TOUCH_MODE
    (void)tiku_trk_builtin_shell_trayicon_set("touch-prefs", "folder_prefs",
                                              "", "Touch Preferences");
#else
    (void)tiku_trk_builtin_shell_trayicon_set("mouse-prefs", "folder_prefs",
                                              "", "Mouse Preferences");
#endif
#if SURFACE_NET_PREFS
    surface_net_tray_status(&net_avail, net_icon, sizeof net_icon,
                            net_tip, sizeof net_tip);
    sync_tray_utility("network-prefs", net_icon, net_tip, net_avail);
#endif
    if (surface_tz_sync_desktop()) {
        surface_widgets_on_timezone_changed();
#if !SURFACE_EXTERNAL_WIDGETS
        surface_dengue_widget_on_timezone_changed();
#endif
#if SURFACE_NET_PREFS
        surface_web_widget_on_timezone_changed();
        surface_news_widget_on_timezone_changed();
#endif
    }
    (void)tiku_trk_builtin_shell_trayicon_set("recorder", "sound_recorder",
                                              "", "Sound Recorder");
    (void)tiku_trk_builtin_shell_trayicon_set("terminal", "terminal",
                                              "", TIKU_PRODUCT_TERMINAL_NAME);

    /* Running desktop widgets and built-in utilities. */
    surface_notes_status(&notes_open, NULL);
    surface_clock_widget_status(&clock_open, NULL, NULL);
    surface_calendar_widget_status(&cal_open, NULL, NULL, NULL);
    surface_weather_widget_status(&weather);
    surface_stocks_widget_status(&stocks);
#if SURFACE_NET_PREFS
    surface_web_widget_status(&web_w);
    surface_news_widget_status(&news_w);
#endif
#if !SURFACE_EXTERNAL_WIDGETS
    surface_slideshow_widget_status(&slide_open, NULL, NULL, NULL, NULL, 0u);
    surface_dengue_widget_status(&dengue);
    surface_pomodoro_widget_status(&pomo);
    surface_worldclock_widget_status(&wclk);
    surface_timer_widget_status(&tmr);
    surface_stopwatch_widget_status(&sw);
    surface_todo_widget_status(&todo);
    surface_counter_widget_status(&cnt);
    surface_sketch_widget_status(&sketch);
    surface_media_widget_status(&media);
    surface_smarthome_widget_status(&home);
    surface_telemetry_widget_status(&tele);
#endif
    image_open_now = viewer != NULL && tiku_image_window_handle(viewer) != NULL;

    sync_tray_utility("notes", "app_notes", "Sticky Notes", notes_open);
    sync_tray_utility("clock", "app_clock", "Clock", clock_open);
    sync_tray_utility("calendar", "doc_pages", "Calendar", cal_open);
    sync_tray_utility("weather", "app_sensors", "Weather", weather.open);
    sync_tray_utility("stocks", "tool_monitor", "Stocks", stocks.open);
#if SURFACE_NET_PREFS
    sync_tray_utility("web", "reader", "Web Page", web_w.open);
    sync_tray_utility("news-widget", "doc_pages", "News", news_w.open);
#endif
#if !SURFACE_EXTERNAL_WIDGETS
    sync_tray_utility("slideshow", "image_viewer", "Slideshow", slide_open);
    sync_tray_utility("dengue", "app_sensors", "Dengue (SG)", dengue.open);
    sync_tray_utility("pomodoro", "app_clock", "Pomodoro", pomo.open);
    sync_tray_utility("worldclock", "app_clock", "World Clock", wclk.open);
    sync_tray_utility("timer", "app_clock", "Timers", tmr.open);
    sync_tray_utility("stopwatch", "app_clock", "Stopwatch", sw.open);
    sync_tray_utility("todo", "app_notes", "Checklist", todo.open);
    sync_tray_utility("counter", "app_counter", "Tally", cnt.open);
    sync_tray_utility("sketch", "app_sketch", "Sketchpad", sketch.open);
    sync_tray_utility("media", "sound_recorder", "Now Playing", media.open);
    sync_tray_utility("smarthome", "section_power", "Smart Home", home.open);
    sync_tray_utility("telemetry", "tool_monitor", "Telemetry", tele.open);
#endif
#if SURFACE_NET_PREFS
    sync_tray_utility("browser", "reader", "TikuBrowser",
                      tiku_trk_builtin_shell_embed_running(
                          surface_browser_app.id));
    sync_tray_utility("news", "doc_pages", "TikuNews",
                      tiku_trk_builtin_shell_embed_running(
                          surface_news_app.id));
#endif
    sync_tray_utility("basic-launcher", "app_basic", "Basic Launcher",
                      snapshot_has_title(shell, "Basic Launcher"));
    sync_tray_utility("camera", "camera", "Camera",
                      snapshot_has_title(shell, "Camera"));
    sync_tray_utility("image", "image_viewer", "Image Viewer", image_open_now);
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD) && !SURFACE_EXTERNAL_EDITOR
    sync_tray_utility("editor", "editor", "Editor",
                      tiku_trk_builtin_shell_embed_running(tiku_edit_app.id));
#endif
#if SURFACE_TASK_MANAGER
    sync_tray_utility("task-manager", "tool_monitor", "Task Manager",
                      snapshot_has_title(shell, "Task Manager"));
#endif
#if !SURFACE_EXTERNAL_VFS_EXPLORER
    sync_tray_utility("vfs-explorer", "tool_inspector", "VFS Explorer",
                      tiku_trk_builtin_shell_embed_running(
                          surface_vfs_explorer_app.id));
#else
    sync_tray_utility("vfs-explorer", "tool_inspector", "VFS Explorer",
                      snapshot_has_title(shell, "VFS Explorer"));
#endif
#if !SURFACE_EXTERNAL_CALCULATOR
    sync_tray_utility("calculator", "calculator", "Calculator",
                      tiku_trk_builtin_shell_embed_running(
                          surface_calculator_app.id));
#else
    sync_tray_utility("calculator", "calculator", "Calculator",
                      snapshot_has_title(shell, "Calculator"));
#endif
    sync_tray_utility("orbit", "application", "Orbit",
                      snapshot_has_title(shell, "Orbit"));
#if !SURFACE_EXTERNAL_MAGNIFY
    sync_tray_utility("magnify", "magnifier", "Magnify",
                      tiku_trk_builtin_shell_embed_running(
                          surface_magnify_app.id));
#else
    sync_tray_utility("magnify", "magnifier", "Magnify",
                      snapshot_has_title(shell, "Magnify"));
#endif
#if SURFACE_TOUCH_MODE
    sync_tray_utility("mouse-prefs", "folder_prefs", "Mouse Preferences",
                      snapshot_has_title(shell, "Mouse Preferences"));
#endif
    surface_widget_session_sync(shell);
}

/** @brief Raise or launch the utility behind Deskbar tray icon @p id. */
int tiku_trk_builtin_tray_hit(const char *id)
{
    static const struct {
        const char *id;
        const char *title;
        int         prefix;
    } windowed[] = {
        { "touch-prefs",    "Touch Preferences", 0 },
        { "mouse-prefs",    "Mouse Preferences", 0 },
        { "recorder",       "Sound Recorder",    0 },
        { "terminal",       "Terminal",          1 },
        { "clock",          "Clock",             0 },
        { "calendar",       "Calendar",          0 },
        { "weather",        "Weather",           0 },
        { "stocks",         "Stocks",            0 },
#if SURFACE_NET_PREFS
        { "web",            "Web Page",          0 },
        { "news-widget",    "News",              0 },
#endif
#if !SURFACE_EXTERNAL_WIDGETS
        { "slideshow",      "Slideshow",         0 },
        { "dengue",         "Dengue (SG)",       0 },
        { "pomodoro",       "Pomodoro",          0 },
        { "worldclock",     "World Clock",       0 },
        { "timer",          "Timers",            0 },
        { "stopwatch",      "Stopwatch",         0 },
        { "todo",           "Checklist",         0 },
        { "counter",        "Tally",             0 },
        { "sketch",         "Sketchpad",         0 },
        { "media",          "Now Playing",       0 },
        { "smarthome",      "Smart Home",        0 },
        { "telemetry",      "Telemetry",         0 },
#endif
        { "basic-launcher", "Basic Launcher",    0 },
        { "camera",         "Camera",            0 },
        { "orbit",          "Orbit",             0 },
        { "task-manager",   "Task Manager",      0 },
    };

    if (id == NULL || id[0] == '\0') return 0;
    if (strcmp(id, "notes") == 0) {
        return tiku_trk_builtin_shell_embed_raise(surface_notes_app.id) ||
               tiku_trk_builtin_shell_launch("notes");
    }
    if (strcmp(id, "datetime-prefs") == 0) {
        return tiku_trk_builtin_shell_embed_raise(surface_datetime_prefs_app.id) ||
               tiku_trk_builtin_shell_launch("datetime-prefs");
    }
    if (strcmp(id, "widgets-prefs") == 0) {
        return tiku_trk_builtin_shell_embed_raise(surface_widgets_prefs_app.id) ||
               tiku_trk_builtin_shell_launch("widgets-prefs");
    }
#if SURFACE_NET_PREFS
    if (strcmp(id, "network-prefs") == 0) {
        return tiku_trk_builtin_shell_embed_raise(surface_network_prefs_app.id) ||
               tiku_trk_builtin_shell_launch("network-prefs");
    }
    if (strcmp(id, "browser") == 0) {
        return tiku_trk_builtin_shell_embed_raise(surface_browser_app.id) ||
               tiku_trk_builtin_shell_launch("browser");
    }
    if (strcmp(id, "news") == 0) {
        return tiku_trk_builtin_shell_embed_raise(surface_news_app.id) ||
               tiku_trk_builtin_shell_launch("news");
    }
#endif
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD) && !SURFACE_EXTERNAL_EDITOR
    if (strcmp(id, "editor") == 0) {
        return tiku_trk_builtin_shell_embed_raise(tiku_edit_app.id) ||
               tiku_trk_builtin_shell_launch("editor");
    }
#endif
    if (strcmp(id, "vfs-explorer") == 0) {
#if !SURFACE_EXTERNAL_VFS_EXPLORER
        return tiku_trk_builtin_shell_embed_raise(
                   surface_vfs_explorer_app.id) ||
               tiku_trk_builtin_shell_launch("vfs-explorer");
#else
        if (tiku_trk_builtin_shell_focus_title("VFS Explorer", 0)) return 1;
#if TIKU_SHELL_PACKAGE_PROCESSES
        return tiku_trk_package_launch("org.tikuos.vfs-explorer", NULL);
#else
        return 0;
#endif
#endif
    }
    if (strcmp(id, "calculator") == 0) {
#if !SURFACE_EXTERNAL_CALCULATOR
        return tiku_trk_builtin_shell_embed_raise(
                   surface_calculator_app.id) ||
               tiku_trk_builtin_shell_launch("calculator");
#else
        if (tiku_trk_builtin_shell_focus_title("Calculator", 0)) return 1;
#if TIKU_SHELL_PACKAGE_PROCESSES
        return tiku_trk_package_launch("org.tikuos.calculator", NULL);
#else
        return 0;
#endif
#endif
    }
    if (strcmp(id, "magnify") == 0) {
#if !SURFACE_EXTERNAL_MAGNIFY
        return tiku_trk_builtin_shell_embed_raise(
                   surface_magnify_app.id) ||
               tiku_trk_builtin_shell_launch("magnify");
#else
        if (tiku_trk_builtin_shell_focus_title("Magnify", 0)) return 1;
#if TIKU_SHELL_PACKAGE_PROCESSES
        return tiku_trk_package_launch("org.tikuos.magnify", NULL);
#else
        return 0;
#endif
#endif
    }
    if (strcmp(id, "image") == 0) {
        tiku_window_t *w = viewer != NULL ? tiku_image_window_handle(viewer) : NULL;

        if (w != NULL) {
            return tiku_trk_builtin_shell_window_focus((uint32_t)w->generation);
        }
        return tiku_trk_builtin_shell_launch("image");
    }
    for (size_t i = 0; i < sizeof windowed / sizeof windowed[0]; i++) {
        if (strcmp(id, windowed[i].id) == 0) {
            if (tiku_trk_builtin_shell_focus_title(windowed[i].title,
                                                   windowed[i].prefix)) {
                return 1;
            }
            return tiku_trk_builtin_shell_launch(id);
        }
    }
    return 0;
}

#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
tiku_window_t *surface_bluetooth_open(tiku_workspace_t *, tiku_rect_t, int *, const char *);
void surface_bluetooth_tick(int64_t now);
#endif

const tiku_trk_builtin_t *tiku_trk_builtins(int *count)
{
    static const tiku_trk_builtin_t list[] = {
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD) && !SURFACE_EXTERNAL_EDITOR
        {.id = "editor", .name = "Editor", .types = "text/", .icon = "editor",
         .category = "documents", .descriptor = &tiku_edit_app},
#endif
        {.id = "notes", .name = "Sticky Notes", .icon = "app_notes",
         .category = "widgets", .descriptor = &surface_notes_app},
        {.id = "clock", .name = "Clock", .icon = "app_clock",
         .category = "widgets", .open = surface_clock_widget_open,
         .tick = surface_clock_widget_tick},
        {.id = "calendar", .name = "Calendar", .icon = "doc_pages",
         .category = "widgets", .open = surface_calendar_widget_open,
         .tick = surface_calendar_widget_tick},
        {.id = "weather", .name = "Weather", .icon = "app_sensors",
         .category = "widgets", .open = surface_weather_widget_open,
         .tick = surface_weather_widget_tick},
        {.id = "stocks", .name = "Stocks", .icon = "tool_monitor",
         .category = "widgets", .open = surface_stocks_widget_open,
         .tick = surface_stocks_widget_tick},
#if SURFACE_NET_PREFS
        {.id = "web", .name = "Web Page", .icon = "reader",
         .category = "widgets", .open = surface_web_widget_open,
         .tick = surface_web_widget_tick},
        {.id = "news-widget", .name = "News", .icon = "doc_pages",
         .category = "widgets", .open = surface_news_widget_open,
         .tick = surface_news_widget_tick},
#endif
#if !SURFACE_EXTERNAL_WIDGETS
        {.id = "slideshow", .name = "Slideshow", .icon = "image_viewer",
         .category = "widgets", .open = surface_slideshow_widget_open,
         .tick = surface_slideshow_widget_tick},
        {.id = "dengue", .name = "Dengue (Singapore)", .icon = "app_sensors",
         .category = "widgets", .open = surface_dengue_widget_open,
         .tick = surface_dengue_widget_tick},
        {.id = "pomodoro", .name = "Pomodoro", .icon = "app_clock",
         .category = "widgets", .open = surface_pomodoro_widget_open,
         .tick = surface_pomodoro_widget_tick},
        {.id = "worldclock", .name = "World Clock", .icon = "app_clock",
         .category = "widgets", .open = surface_worldclock_widget_open,
         .tick = surface_worldclock_widget_tick},
        {.id = "timer", .name = "Timers", .icon = "app_clock",
         .category = "widgets", .open = surface_timer_widget_open,
         .tick = surface_timer_widget_tick},
        {.id = "stopwatch", .name = "Stopwatch", .icon = "app_clock",
         .category = "widgets", .open = surface_stopwatch_widget_open,
         .tick = surface_stopwatch_widget_tick},
        {.id = "todo", .name = "Checklist", .icon = "app_notes",
         .category = "widgets", .open = surface_todo_widget_open,
         .tick = surface_todo_widget_tick},
        {.id = "counter", .name = "Tally", .icon = "app_counter",
         .category = "widgets", .open = surface_counter_widget_open,
         .tick = surface_counter_widget_tick},
        {.id = "sketch", .name = "Sketchpad", .icon = "app_sketch",
         .category = "widgets", .open = surface_sketch_widget_open,
         .tick = surface_sketch_widget_tick},
        {.id = "media", .name = "Now Playing", .icon = "sound_recorder",
         .category = "widgets", .open = surface_media_widget_open,
         .tick = surface_media_widget_tick},
        {.id = "smarthome", .name = "Smart Home", .icon = "section_power",
         .category = "widgets", .open = surface_smarthome_widget_open,
         .tick = surface_smarthome_widget_tick},
        {.id = "telemetry", .name = "Telemetry", .icon = "tool_monitor",
         .category = "widgets", .open = surface_telemetry_widget_open,
         .tick = surface_telemetry_widget_tick},
#endif
        {.id = "basic-launcher", .name = "Basic Launcher", .icon = "app_basic",
         .category = "development", .open = surface_basic_launcher_open},
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
        {.id = "bluetooth-prefs",
         .name = "Bluetooth",
         .icon = "section_radio",
         .category = "settings",
         .open = surface_bluetooth_open,
         .tick = surface_bluetooth_tick},
#endif
#if SURFACE_NET_PREFS
        {.id = "browser",
         .name = "TikuBrowser",
         .types = "text/html",
         .icon = "reader",
         .category = "applications",
         .descriptor = &surface_browser_app},
        {.id = "news",
         .name = "TikuNews",
         .types = "application/rss+xml,application/atom+xml",
         .icon = "doc_pages",
         .category = "applications",
         .descriptor = &surface_news_app},
        {.id = "network-prefs",
         .name = "Network",
         .icon = "wifi_connected",
         .category = "settings",
         .descriptor = &surface_network_prefs_app},
        {.id = "data-sources-prefs",
         .name = "Data Sources",
         .icon = "folder_prefs",
         .category = "settings",
         .descriptor = &surface_data_sources_prefs_app},
#endif
        {.id = "datetime-prefs",
         .name = "Date & Time",
         .icon = "app_clock",
         .category = "settings",
         .descriptor = &surface_datetime_prefs_app},
        {.id = "widgets-prefs",
         .name = "Widgets",
         .icon = "app_sensors",
         .category = "settings",
         .descriptor = &surface_widgets_prefs_app},
        {.id = "mouse-prefs", .name = "Mouse", .icon = "folder_prefs",
         .category = "settings", .open = surface_mouse_preferences_open},
#if SURFACE_TOUCH_MODE
        {.id = "touch-prefs", .name = "Touch", .icon = "folder_prefs",
         .category = "settings", .open = surface_touch_preferences_open},
#endif
        {.id = "image", .name = "Image Viewer",
         .types = "image/png,image/jpeg,image/bmp,image/x-ms-bmp",
         .icon = "image_viewer", .category = "graphics",
         .open = image_open, .tick = image_tick},
        {.id = "camera", .name = "Camera", .icon = "camera",
         .category = "graphics", .open = camera_entry,
         .tick = surface_camera_tick},
        {.id = "recorder", .name = "Sound Recorder",
         .types = "audio/wav,audio/x-wav", .icon = "sound_recorder",
         .category = "audio", .open = recorder_entry,
         .tick = surface_recorder_tick},
#if SURFACE_TASK_MANAGER
        {.id = "task-manager", .name = "Task Manager", .icon = "tool_monitor",
         .category = "utilities", .open = surface_task_manager_open,
         .tick = surface_task_manager_tick},
#endif
#if !SURFACE_EXTERNAL_TERMINAL
        {.id = "terminal", .name = TIKU_PRODUCT_TERMINAL_NAME, .icon = "terminal",
         .category = "utilities", .start = surface_terminal_start},
#endif
#if !SURFACE_EXTERNAL_CALCULATOR
        {.id = "calculator", .name = "Calculator", .icon = "calculator",
         .category = "utilities", .descriptor = &surface_calculator_app},
#endif
#if !SURFACE_EXTERNAL_VFS_EXPLORER
        {.id = "vfs-explorer", .name = "VFS Explorer", .icon = "tool_inspector",
         .category = "utilities", .descriptor = &surface_vfs_explorer_app},
#endif
        {.id = "orbit", .name = "Orbit", .icon = "application", .category = "demos",
         .open = surface_orbit_open, .tick = surface_orbit_tick},
#if !SURFACE_EXTERNAL_MAGNIFY
        {.id = "magnify", .name = "Magnify", .icon = "magnifier", .category = "demos",
         .descriptor = &surface_magnify_app},
#endif
    };
#if SURFACE_NET_PREFS
    surface_net_icons_init();
#endif
    *count = (int)(sizeof list / sizeof list[0]);
    return list;
}
