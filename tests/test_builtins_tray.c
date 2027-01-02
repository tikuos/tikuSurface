/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_builtins_tray.c - Deskbar tray icon tests
 *
 * The tray beside the clock holds the system utilities and the programs
 * that are running.  An open widget has no icon there.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser.h"
#include "datetime_preferences.h"
#include "network_preferences.h"
#include "news.h"
#include "notes.h"
#include "pdf.h"
#include "timezone.h"
#include "volume.h"
#include "tiku_image_window.h"
#include "tiku_trk_builtin.h"
#include "widget_session.h"
#include "widgets.h"
#include "widgets_news.h"
#include "widgets_preferences.h"
#include "widgets_web.h"
#if !SURFACE_EXTERNAL_WIDGETS
#include "widgets_dengue.h"
#include "widgets_more.h"
#endif
#include "../packages/apps/calculator/calculator.h"
#include "../packages/apps/magnify/magnify.h"
#include "../packages/apps/vfs_explorer/vfs_explorer.h"
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define TRAY_MAX 48

#define CHECK(cond, what) do {                                           \
    g_checks++;                                                          \
    if (!(cond)) {                                                       \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, what);   \
        g_fails++;                                                       \
    }                                                                    \
} while (0)

/** @brief A widget of the build: its tray id and its window's title. */
typedef struct {
    const char *id;
    const char *title;
} widget_t;

static const widget_t g_widgets[] = {
    { "notes",       "Sticky Notes" },
    { "clock",       "Clock" },
    { "calendar",    "Calendar" },
    { "weather",     "Weather" },
    { "stocks",      "Stocks" },
    { "web",         "Web Page" },
    { "news-widget", "News" },
    { "radio-widget", "Radio" },
#if !SURFACE_EXTERNAL_WIDGETS
    { "slideshow",   "Slideshow" },
    { "dengue",      "Dengue (SG)" },
    { "pomodoro",    "Pomodoro" },
    { "worldclock",  "World Clock" },
    { "timer",       "Timers" },
    { "stopwatch",   "Stopwatch" },
    { "todo",        "Checklist" },
    { "counter",     "Tally" },
    { "sketch",      "Sketchpad" },
    { "media",       "Now Playing" },
    { "smarthome",   "Smart Home" },
    { "telemetry",   "Telemetry" },
#endif
};

#define WIDGETS ((int)(sizeof g_widgets / sizeof g_widgets[0]))

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int g_checks;
static int g_fails;

static char g_tray[TRAY_MAX][24];
static int  g_tray_count;

static const char *g_running[8];
static int         g_running_count;

static char g_focused[48];
static char g_raised[48];
static char g_launched[48];
static int  g_session_syncs;
static uint32_t g_window_focused;

static tiku_window_t g_pdf = {.generation = 77};
static int g_pdf_open;

/*---------------------------------------------------------------------------*/
/* THE SHELL'S TRAY AND WINDOWS                                              */
/*---------------------------------------------------------------------------*/

static int tray_find(const char *id)
{
    for (int i = 0; i < g_tray_count; i++) {
        if (strcmp(g_tray[i], id) == 0) return i;
    }
    return -1;
}

int tiku_trk_builtin_shell_trayicon_set(const char *id, const char *icon,
                                        const char *text, const char *tip)
{
    (void)icon; (void)text; (void)tip;
    if (tray_find(id) >= 0) return 0;
    if (g_tray_count >= TRAY_MAX) return -1;
    snprintf(g_tray[g_tray_count++], sizeof g_tray[0], "%s", id);
    return 1;
}

int tiku_trk_builtin_shell_trayicon_remove(const char *id)
{
    int at = tray_find(id);

    if (at < 0) return 0;
    memmove(g_tray[at], g_tray[at + 1],
            (size_t)(g_tray_count - at - 1) * sizeof g_tray[0]);
    g_tray_count--;
    return 1;
}

int tiku_trk_builtin_shell_embed_running(const char *descriptor_id)
{
    for (int i = 0; i < g_running_count; i++) {
        if (strcmp(g_running[i], descriptor_id) == 0) return 1;
    }
    return 0;
}

int tiku_trk_builtin_shell_embed_raise(const char *descriptor_id)
{
    if (!tiku_trk_builtin_shell_embed_running(descriptor_id)) return 0;
    snprintf(g_raised, sizeof g_raised, "%s", descriptor_id);
    return 1;
}

int tiku_trk_builtin_shell_focus_title(const char *title, int prefix)
{
    (void)prefix;
    snprintf(g_focused, sizeof g_focused, "%s", title);
    return 1;
}

int tiku_trk_builtin_shell_launch(const char *id)
{
    snprintf(g_launched, sizeof g_launched, "%s", id);
    return 1;
}

int tiku_trk_builtin_shell_window_focus(uint32_t id)
{
    g_window_focused = id;
    return 1;
}

static int g_speaker = 1;

const char *surface_volume_icon(char *tip, size_t max)
{
    if (!g_speaker) return NULL;
    snprintf(tip, max, "Volume 60%%");
    return "volume_high";
}

tiku_window_t *surface_pdf_window(void) { return g_pdf_open ? &g_pdf : NULL; }

tiku_window_t *surface_pdf_open(tiku_workspace_t *workspace, tiku_rect_t area,
                                int *dirty, const char *path)
{
    (void)workspace; (void)area; (void)dirty; (void)path;
    return NULL;
}

tiku_window_t *tiku_image_window_handle(tiku_image_window_t *c)
{
    (void)c;
    return NULL;
}

/*---------------------------------------------------------------------------*/
/* THE PROGRAMS AND SERVICES THE TRAY ASKS                                   */
/*---------------------------------------------------------------------------*/

const tiku_app_descriptor_t surface_browser_app = {.id = "t.browser"};
const tiku_app_descriptor_t surface_news_app = {.id = "t.news"};
const tiku_app_descriptor_t surface_calculator_app = {.id = "t.calculator"};
const tiku_app_descriptor_t surface_magnify_app = {.id = "t.magnify"};
const tiku_app_descriptor_t surface_vfs_explorer_app = {.id = "t.vfs"};
const tiku_app_descriptor_t surface_datetime_prefs_app = {.id = "t.datetime"};
const tiku_app_descriptor_t surface_widgets_prefs_app = {.id = "t.widgets"};
const tiku_app_descriptor_t surface_network_prefs_app = {.id = "t.network"};
const tiku_app_descriptor_t surface_notes_app = {.id = "t.notes"};

void surface_net_tray_status(int *available, char *icon, size_t icon_cap,
                             char *tip, size_t tip_cap)
{
    *available = 1;
    snprintf(icon, icon_cap, "wifi_connected");
    snprintf(tip, tip_cap, "Network");
}

int surface_tz_sync_desktop(void) { return 0; }
void surface_widgets_on_timezone_changed(void) {}
void surface_web_widget_on_timezone_changed(void) {}
void surface_news_widget_on_timezone_changed(void) {}

void surface_widget_session_sync(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    (void)shell;
    g_session_syncs++;
}

/*---------------------------------------------------------------------------*/
/* THE WIDGETS: EACH ONE ANSWERS THAT IT IS OPEN                             */
/*---------------------------------------------------------------------------*/

void surface_notes_status(int *open, int *count)
{
    if (open != NULL) *open = 1;
    if (count != NULL) *count = 1;
}

void surface_clock_widget_status(int *open, int *analog, int *seconds)
{
    (void)analog; (void)seconds;
    if (open != NULL) *open = 1;
}

void surface_calendar_widget_status(int *open, int *year, int *month, int *day)
{
    (void)year; (void)month; (void)day;
    if (open != NULL) *open = 1;
}

void surface_weather_widget_status(surface_weather_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->open = 1;
}

void surface_stocks_widget_status(surface_stocks_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->open = 1;
}

void surface_web_widget_status(surface_web_widget_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->open = 1;
}

void surface_news_widget_status(surface_news_widget_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->open = 1;
}

#if !SURFACE_EXTERNAL_WIDGETS
void surface_dengue_widget_on_timezone_changed(void) {}

void surface_slideshow_widget_status(int *open, int *playing, int *index,
                                     int *count, char *path, size_t cap)
{
    (void)playing; (void)index; (void)count; (void)path; (void)cap;
    if (open != NULL) *open = 1;
}

#define OPEN_STATUS(name, type)                                          \
    void name(type *out) { memset(out, 0, sizeof *out); out->open = 1; }

OPEN_STATUS(surface_dengue_widget_status, surface_dengue_status_t)
OPEN_STATUS(surface_pomodoro_widget_status, surface_pomodoro_status_t)
OPEN_STATUS(surface_worldclock_widget_status, surface_worldclock_status_t)
OPEN_STATUS(surface_timer_widget_status, surface_timer_status_t)
OPEN_STATUS(surface_stopwatch_widget_status, surface_stopwatch_status_t)
OPEN_STATUS(surface_todo_widget_status, surface_todo_status_t)
OPEN_STATUS(surface_counter_widget_status, surface_counter_status_t)
OPEN_STATUS(surface_sketch_widget_status, surface_sketch_status_t)
OPEN_STATUS(surface_media_widget_status, surface_media_status_t)
OPEN_STATUS(surface_smarthome_widget_status, surface_smarthome_status_t)
OPEN_STATUS(surface_telemetry_widget_status, surface_telemetry_status_t)
#endif

/*---------------------------------------------------------------------------*/
/* HELPERS                                                                   */
/*---------------------------------------------------------------------------*/

extern void surface_builtins_tray_sync(
    const tiku_trk_builtin_shell_snapshot_t *shell);

/** @brief Add a window titled @p title to @p shell. */
static void add_window(tiku_trk_builtin_shell_snapshot_t *shell,
                       const char *title, int widget)
{
    tiku_trk_builtin_win_t *w = &shell->wins[shell->win_count];

    w->id = (uint32_t)(100 + shell->win_count);
    w->widget = (uint8_t)widget;
    snprintf(w->title, sizeof w->title, "%s", title);
    shell->win_count++;
}

/** @brief How many of the build's widgets have an icon in the tray. */
static int widget_icons(void)
{
    int n = 0;

    for (int i = 0; i < WIDGETS; i++) {
        if (tray_find(g_widgets[i].id) >= 0) {
            fprintf(stderr, "  widget icon in the tray: %s\n", g_widgets[i].id);
            n++;
        }
    }
    return n;
}

/*---------------------------------------------------------------------------*/
/* MAIN                                                                      */
/*---------------------------------------------------------------------------*/

int main(void)
{
    static tiku_trk_builtin_shell_snapshot_t shell;
    int widget_windows;

    /* A desktop with no window: the five utilities. */
    surface_builtins_tray_sync(&shell);
    CHECK(tray_find("touch-prefs") >= 0, "Touch Preferences is in the tray");
    CHECK(tray_find("network-prefs") >= 0, "the network is in the tray");
    CHECK(tray_find("volume") >= 0, "the volume is in the tray");
    CHECK(tray_find("recorder") >= 0, "Sound Recorder is in the tray");
    CHECK(tray_find("terminal") >= 0, "Terminal is in the tray");
    CHECK(g_session_syncs == 1, "the widget session is kept in step");

    /* Each widget open, its window in the widget layer while the snapshot
     * has room beside the three programs' windows below. */
    for (int i = 0; i < WIDGETS && i < TIKU_WINDOW_MAX - 3; i++) {
        add_window(&shell, g_widgets[i].title, 1);
    }
    widget_windows = shell.win_count;
    surface_builtins_tray_sync(&shell);
    CHECK(widget_icons() == 0, "an open widget has no icon in the tray");
    CHECK(g_tray_count == 5, "with widgets open the tray holds the utilities");

    /* Programs beside the widgets. */
    add_window(&shell, "Camera", 0);
    add_window(&shell, "Task Manager", 0);
    add_window(&shell, "Mouse Preferences", 0);
    g_running[g_running_count++] = surface_browser_app.id;
    g_running[g_running_count++] = surface_news_app.id;
    g_running[g_running_count++] = surface_calculator_app.id;
    g_pdf_open = 1;
    surface_builtins_tray_sync(&shell);
    CHECK(tray_find("camera") >= 0, "Camera's window gives it an icon");
    CHECK(tray_find("task-manager") >= 0, "Task Manager has an icon");
    CHECK(tray_find("mouse-prefs") >= 0, "Mouse Preferences has an icon");
    CHECK(tray_find("browser") >= 0, "TikuBrowser running has an icon");
    CHECK(tray_find("news") >= 0, "TikuNews running has an icon");
    CHECK(tray_find("calculator") >= 0, "Calculator running has an icon");
    CHECK(tray_find("pdf") >= 0, "TikuPDF's window gives it an icon");
    CHECK(tray_find("magnify") < 0 && tray_find("vfs-explorer") < 0 &&
          tray_find("image") < 0 && tray_find("orbit") < 0 &&
          tray_find("basic-launcher") < 0,
          "a program that is not running has none");
    CHECK(widget_icons() == 0, "and the widgets still have none");
    CHECK(g_tray_count == 12, "the tray holds the utilities and seven programs");

    /* The programs close; the widgets stay. */
    shell.win_count = widget_windows;
    g_running_count = 0;
    g_pdf_open = 0;
    surface_builtins_tray_sync(&shell);
    CHECK(g_tray_count == 5 && widget_icons() == 0,
          "closed programs leave the utilities");

    /* A speaker that goes takes the volume with it. */
    g_speaker = 0;
    surface_builtins_tray_sync(&shell);
    CHECK(g_tray_count == 4 && tray_find("volume") < 0,
          "without a speaker there is no volume");
    g_speaker = 1;
    surface_builtins_tray_sync(&shell);
    CHECK(tray_find("volume") >= 0, "and with one it is back");
    CHECK(tiku_trk_builtin_tray_hit("volume") == 0,
          "its icon is left to the shell, which opens the built-in of that id");

    /* A widget's id names no tray item to press. */
    for (int i = 0; i < WIDGETS; i++) {
        g_focused[0] = g_raised[0] = g_launched[0] = '\0';
        CHECK(tiku_trk_builtin_tray_hit(g_widgets[i].id) == 0 &&
              g_focused[0] == '\0' && g_raised[0] == '\0' &&
              g_launched[0] == '\0', "a widget's id is no tray item");
    }

    /* A program's icon raises it, or starts it. */
    g_focused[0] = '\0';
    CHECK(tiku_trk_builtin_tray_hit("camera") == 1 &&
          strcmp(g_focused, "Camera") == 0, "Camera's icon shows its window");
    g_pdf_open = 1;
    g_launched[0] = '\0';
    CHECK(tiku_trk_builtin_tray_hit("pdf") == 1 && g_window_focused == 77 &&
          g_launched[0] == '\0', "TikuPDF's icon shows its window");
    g_pdf_open = 0;
    CHECK(tiku_trk_builtin_tray_hit("pdf") == 1 &&
          strcmp(g_launched, "pdf") == 0, "or starts it");
    g_running[g_running_count++] = surface_browser_app.id;
    g_raised[0] = g_launched[0] = '\0';
    CHECK(tiku_trk_builtin_tray_hit("browser") == 1 &&
          strcmp(g_raised, surface_browser_app.id) == 0 &&
          g_launched[0] == '\0', "TikuBrowser's icon raises it");
    g_running_count = 0;
    g_raised[0] = g_launched[0] = '\0';
    CHECK(tiku_trk_builtin_tray_hit("network-prefs") == 1 &&
          g_raised[0] == '\0' && strcmp(g_launched, "network-prefs") == 0,
          "the network icon starts Network Preferences");
    g_launched[0] = '\0';
    CHECK(tiku_trk_builtin_tray_hit("widgets-prefs") == 1 &&
          strcmp(g_launched, "widgets-prefs") == 0,
          "Widgets Preferences is still reached by its id");

    if (g_fails != 0) {
        fprintf(stderr, "test_builtins_tray: %d/%d checks failed\n",
                g_fails, g_checks);
        return 1;
    }
    printf("test_builtins_tray: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
