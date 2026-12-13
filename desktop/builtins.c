/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * builtins.c - the applications linked into the desktop, whose windows open
 * in its own workspace: Image Viewer, for PNG, JPEG and BMP files; Camera,
 * for the board's camera; Sound Recorder, for the board's microphones.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "basic_launcher.h"
#include "camera.h"
#include "notes.h"
#include "recorder.h"
#include "orbit.h"
#include "widgets.h"
#include "tiku_posix.h"
#include <fcntl.h>
#include "tiku_app_product.h"
#include "terminal.h"
#include "touch_preferences.h"
#include "tiku_image_window.h"
#include "tiku_trk_builtin.h"
tiku_window_t *surface_mouse_preferences_open(tiku_workspace_t *, tiku_rect_t, int *, const char *);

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

static int basic_start(void)
{
    int fd = tiku_posix_open("/surface/control", O_WRONLY);
    if (fd < 0) return 0;
    int ok = tiku_posix_write(fd, "basic-window", 12) == 12;
    tiku_posix_close(fd);
    return ok;
}

const tiku_trk_builtin_t *tiku_trk_builtins(int *count)
{
    static const tiku_trk_builtin_t list[] = {
        {.id = "notes", .name = "Sticky Notes", .icon = "app_notes",
         .category = "widgets", .descriptor = &surface_notes_app},
        {.id = "clock", .name = "Clock", .icon = "app_clock",
         .category = "widgets", .open = surface_clock_widget_open,
         .tick = surface_clock_widget_tick},
        {.id = "calendar", .name = "Calendar", .icon = "doc_pages",
         .category = "widgets", .open = surface_calendar_widget_open,
         .tick = surface_calendar_widget_tick},
        {.id = "slideshow", .name = "Slideshow", .icon = "image_viewer",
         .category = "widgets", .open = surface_slideshow_widget_open,
         .tick = surface_slideshow_widget_tick},
        {.id = "basic-launcher", .name = "Basic Launcher", .icon = "app_basic",
         .category = "development", .open = surface_basic_launcher_open},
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
        {.id = "terminal", .name = TIKU_PRODUCT_TERMINAL_NAME, .icon = "terminal",
         .category = "utilities", .start = surface_terminal_start},
        {.id = "orbit", .name = "Orbit", .icon = "application", .category = "demos",
         .open = surface_orbit_open, .tick = surface_orbit_tick},
        {.id = "basic-counter", .name = "BASIC Counter", .icon = "calculator",
         .category = "utilities", .start = basic_start},
    };
    *count = (int)(sizeof list / sizeof list[0]);
    return list;
}
