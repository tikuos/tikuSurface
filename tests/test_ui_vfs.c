/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_ui_vfs.c - Desktop VFS tests
 *
 * Checks window directories, node capabilities and command delivery under
 * /surface.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "boot.h"
#include "bridge.h"
#include "mouse.h"
#include "notes.h"
#include "packages_vfs.h"
#include "radio_widget.h"
#include "runtime.h"
#include "tiku_trk_builtin.h"
#include "touch_preferences.h"
#include "ui_vfs.h"
#include "widgets.h"
#include "widgets_dengue.h"
#include "widgets_more.h"
#include <kernel/vfs/tiku_vfs.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

struct tiku_process { int unused; };

/** @brief Simulated live desktop shell state controlled through VFS writes. */
typedef struct {
    int theme;
    int widget_mode;
    int widget_screen;
    int dock;
    int deskbar_clock;
    tiku_rect_t bar_frame;
    int font_size;
    char font_family[40];
    int global_menubar;
    int reduce_motion;
    int icon_size;
    int touch_mag;
    int keyboard_h;
    surface_mouse_settings_t mouse;
    char wallpaper[128];
    char clipboard[256];
    char last_notify[160];
    char last_launch[64];
    char last_open[160];
    char last_shot[160];
    char tray_text[256];
    int tray_next_id;
    int win_count;
    uint32_t focused_id;
    tiku_trk_builtin_win_t wins[4];
    int clock_open;
    int clock_analog;
    int clock_seconds;
    int cal_open;
    int cal_year, cal_month, cal_day;
    int notes_open;
    int notes_count;
    char last_note[160];
    int slide_open;
    int slide_playing;
    int slide_index;
    int slide_count;
    char slide_path[128];
    surface_weather_status_t    weather;
    surface_stocks_status_t     stocks;
    surface_dengue_status_t     dengue;
    surface_pomodoro_status_t   pomo;
    surface_worldclock_status_t wclk;
    surface_timer_status_t      timer;
    surface_stopwatch_status_t  sw;
    surface_todo_status_t       todo;
    surface_counter_status_t    cnt;
    surface_sketch_status_t     sketch;
    surface_media_status_t      media;
    surface_smarthome_status_t  home;
    surface_telemetry_status_t  tele;
    surface_radio_widget_status_t radio;
    int wakes;
} mock_desktop_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static mock_desktop_t mock;
static int owner = 1;

struct tiku_process terminal_process;
struct tiku_process draw_program_process;
struct tiku_process gui_demo_process;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_process_is_running(const struct tiku_process *p) { (void)p; return 0; }
void tiku_process_exit(struct tiku_process *p) { (void)p; }
int surface_os_in_owner(void) { return owner; }
int surface_os_free_bytes(uint32_t *b) { *b = 12345678u; return 1; }
int tiku_application_start(void) { return 1; }
void tiku_application_stop(void) {}
void surface_runtime_stats(surface_runtime_stats_t *s) { memset(s, 0, sizeof *s); s->running = 1u; }
int surface_runtime_frame_stats(surface_frame_stats_t *s)
{
    *s = (surface_frame_stats_t){ .input_frame = 17, .input_us = 13000,
        .input_present_us = 5100, .input_pixels = 2880, .input_queue_us = 900,
        .input_submit_us = 7000 };
    return 1;
}
int surface_runtime_input_stats(surface_input_stats_t *s) { memset(s, 0, sizeof *s); return 1; }
int surface_runtime_touch_log(char *b, size_t c) { return snprintf(b, c, "empty\n"); }
int surface_runtime_calibration(surface_touch_map_t *m, unsigned *st) { memset(m, 0, sizeof *m); *st = 0u; return 1; }
int surface_runtime_calibrate(const surface_touch_map_t *m) { (void)m; return 1; }
int surface_runtime_launch(unsigned id) { (void)id; return 0; }
void surface_runtime_fail_at(unsigned n) { (void)n; }
int surface_runtime_keys(const char *t, size_t l) { (void)t; (void)l; return 1; }
void surface_program_reconnect(void) {}
int surface_basic_window_start(void) { return 0; }
void surface_basic_window_stop(void) {}
int surface_program_queue_status(char *b, size_t c) { return snprintf(b, c, "ok\n"); }
int surface_basic_window_status(char *b, size_t c) { return snprintf(b, c, "ok\n"); }
int surface_runtime_capture(void) { return 1; }
int surface_runtime_hash(const char *p, size_t l) { (void)p; (void)l; return 1; }
int surface_runtime_report(void) { return 1; }
int surface_runtime_stacks(void) { return 1; }
int surface_runtime_samples(void) { return 1; }
int surface_runtime_heap_report(void) { return 1; }
int surface_runtime_inject(char k, unsigned x, unsigned y) { (void)k; (void)x; (void)y; return 1; }
int surface_runtime_drag(unsigned x0, unsigned y0, unsigned x1, unsigned y1) { (void)x0; (void)y0; (void)x1; (void)y1; return 1; }
/* The last replay asked for, the answer the next one gets, and the trace
 * requests taken: 'a' for a start and 'o' for a stop. */
static unsigned replay_args[6];
static int replay_answer = 1, trace_answer = 1;
static char trace_verbs[8];
int surface_runtime_replay(unsigned x0, unsigned y0, unsigned x1, unsigned y1, unsigned steps,
                           unsigned period_ms)
{
    unsigned args[6] = {x0, y0, x1, y1, steps, period_ms};

    memcpy(replay_args, args, sizeof args);
    return replay_answer;
}
static int pinched;             /* the last request was a pinch */
int surface_runtime_pinch(unsigned x, unsigned y, unsigned from, unsigned to, unsigned steps,
                          unsigned period_ms)
{
    pinched = 1;
    return surface_runtime_replay(x, y, from, to, steps, period_ms);
}
int surface_runtime_trace(int on)
{
    size_t n = strlen(trace_verbs);

    if (n + 1u < sizeof trace_verbs) trace_verbs[n] = on ? 'a' : 'o';
    return trace_answer;
}
int surface_runtime_trace_read(char *buffer, size_t capacity)
{ return snprintf(buffer, capacity, "schema=1 armed=1 replay=0 count=1 overflow=0 dropped_moves=0 waiting=0\nT 1 2 3 4 5 6 7\n"); }
/* The capture requests made, the answer the next one gets and the last row
 * asked for. */
static int capture_answer = 1;
static char capture_verbs[8];
static unsigned capture_row_asked = 99999u;
int surface_runtime_capture_hold(int on)
{
    size_t n = strlen(capture_verbs);

    if (n + 1u < sizeof capture_verbs) capture_verbs[n] = on ? 'h' : 'o';
    return capture_answer;
}
int surface_runtime_capture_seek(unsigned row)
{
    capture_row_asked = row;
    return capture_answer;
}
int surface_runtime_capture_read(char *buffer, size_t capacity)
{ return snprintf(buffer, capacity, "schema=1 held=1 width=2 height=1 front=0 row=0\nF000 02ffff\n"); }

/* The desktop heap's live bytes: a desktop turn samples them. */
static size_t heap_live;

/* The News reader's position as news.c gives it. */
static surface_news_reading_t news_reading = { .article = -1, .anchor_line = -1 };

void surface_news_reading(surface_news_reading_t *out) { *out = news_reading; }

/* The Radio widget: what it is told is what it shows. */
void surface_radio_widget_status(surface_radio_widget_status_t *out) { *out = mock.radio; }
void surface_radio_widget_close(void) { mock.radio.open = 0; }
void surface_radio_widget_play(int on) { mock.radio.playing = on; }
void surface_radio_widget_volume(int percent) { mock.radio.volume = percent; }
void surface_radio_widget_station(const char *name)
{ snprintf(mock.radio.station, sizeof mock.radio.station, "%s", name); }
void surface_radio_widget_ready(void)
{ snprintf(mock.radio.countries, sizeof mock.radio.countries, "Singapore=1 Sweden=1"); }
void surface_radio_widget_country(const char *text)
{ snprintf(mock.radio.countries, sizeof mock.radio.countries, "told %s", text); }

/* The armed fixture package as fixture_source.c gives it, NULL for none. */
static const char *fixture_armed;

int surface_fixture_package(char *out, size_t capacity)
{
    if (!fixture_armed || capacity <= strlen(fixture_armed)) return 0;
    strcpy(out, fixture_armed);
    return 1;
}

size_t surface_os_desktop_heap_live(void) { return heap_live; }

void surface_desktop_memory(surface_desktop_memory_t *m)
{
    memset(m, 0, sizeof *m);
    m->scan_gen = 3u;
    m->psram = 67108864u;
    m->tier = 16777216u;
    m->heap = 13451264u;
    m->frames = 2457600u;
    m->stack = 2883584u;
    m->stack_used = 1048576u;
}

int surface_touch_magnifier(void) { return mock.touch_mag; }
int surface_touch_set_magnifier(int enabled) { mock.touch_mag = enabled != 0; return 1; }
int surface_keyboard_height(void) { return mock.keyboard_h; }
surface_mouse_settings_t surface_mouse_settings(void) { return mock.mouse; }
int surface_mouse_save(surface_mouse_settings_t s)
{
    for (unsigned i = 0u; i < SURFACE_CURSOR_SIZES; i++) {
        if (s.size == surface_cursor_size(i)) {
            mock.mouse = s;
            return 1;
        }
    }
    return 0;
}

void surface_ui_vfs_wake(void) { mock.wakes++; }

const tiku_trk_builtin_t *tiku_trk_builtins(int *count)
{
    static const tiku_trk_builtin_t list[] = {
        {.id = "notes", .name = "Sticky Notes", .category = "widgets"},
        {.id = "clock", .name = "Clock", .category = "widgets"},
        {.id = "calendar", .name = "Calendar", .category = "widgets"},
        {.id = "slideshow", .name = "Slideshow", .category = "widgets"},
        {.id = "weather", .name = "Weather", .category = "widgets"},
        {.id = "stocks", .name = "Stocks", .category = "widgets"},
        {.id = "dengue", .name = "Dengue (Singapore)", .category = "widgets"},
        {.id = "pomodoro", .name = "Pomodoro", .category = "widgets"},
        {.id = "worldclock", .name = "World Clock", .category = "widgets"},
        {.id = "timer", .name = "Timers", .category = "widgets"},
        {.id = "stopwatch", .name = "Stopwatch", .category = "widgets"},
        {.id = "todo", .name = "Checklist", .category = "widgets"},
        {.id = "counter", .name = "Tally", .category = "widgets"},
        {.id = "sketch", .name = "Sketchpad", .category = "widgets"},
        {.id = "media", .name = "Now Playing", .category = "widgets"},
        {.id = "smarthome", .name = "Smart Home", .category = "widgets"},
        {.id = "telemetry", .name = "Telemetry", .category = "widgets"},
        {.id = "terminal", .name = "Terminal", .category = "utilities"}
    };

    *count = (int)(sizeof list / sizeof list[0]);
    return list;
}

/* The package service's readers; tests/p4x/test_app_catalog.c checks their text. */
static const char packages_text[] = "tsb-fixtures\t22324\t0123456789abcdef\t6bb1280cfbafcb14\n";
static const char package_store_text[] =
    "schema=1 package_files=1 package_slots=24 free_bytes=499712 store_bytes=524288\n";

int surface_packages_read(char *out, size_t capacity)
{
    return snprintf(out, capacity, "%s", packages_text);
}

int surface_package_store_read(char *out, size_t capacity)
{
    return snprintf(out, capacity, "%s", package_store_text);
}

int tiku_trk_builtin_shell_snapshot(tiku_trk_builtin_shell_snapshot_t *out)
{
    memset(out, 0, sizeof *out);
    out->theme = mock.theme;
    out->widget_mode = mock.widget_mode;
    out->widget_screen = mock.widget_screen;
    out->deskbar_dock = mock.dock;
    out->deskbar_clock = mock.deskbar_clock;
    out->deskbar_frame = mock.bar_frame;
    out->screen_w = 1024;
    out->screen_h = 600;
    out->font_size = mock.font_size;
    out->global_menubar = mock.global_menubar;
    out->reduce_motion = mock.reduce_motion;
    out->icon_size = mock.icon_size;
    snprintf(out->font_family, sizeof out->font_family, "%s", mock.font_family);
    snprintf(out->font_offers, sizeof out->font_offers, "Sans,Mono");
    snprintf(out->wallpaper, sizeof out->wallpaper, "%s", mock.wallpaper);
    snprintf(out->wallpapers, sizeof out->wallpapers,
             "/system/wallpapers/dune.jpg\n/system/wallpapers/grove.jpg\n");
    snprintf(out->tray_text, sizeof out->tray_text, "%s", mock.tray_text);
    snprintf(out->clipboard, sizeof out->clipboard, "%s", mock.clipboard);
    out->focused_id = mock.focused_id;
    out->win_count = mock.win_count;
    for (int i = 0; i < mock.win_count; i++) {
        out->wins[i] = mock.wins[i];
    }
    return 1;
}

int tiku_trk_builtin_shell_set_theme(int mode) { mock.theme = mode; return 1; }
static int snap_on_release = 1;
static int auto_arrange;
static int snap_on_enter = 1;
static int widgets_on_desktop;

int tiku_trk_builtin_widget_snap_on_release(void) { return snap_on_release; }
void surface_widget_session_set_snap_on_release(int on) { snap_on_release = on; }
int surface_widget_session_auto_snap(void) { return auto_arrange; }
void surface_widget_session_set_auto_snap(int on) { auto_arrange = on; }
int surface_widget_session_snap_on_enter(void) { return snap_on_enter; }
void surface_widget_session_set_snap_on_enter(int on) { snap_on_enter = on; }
int tiku_trk_builtin_widgets_on_desktop(void) { return widgets_on_desktop; }
void surface_widget_session_set_on_desktop(int on) { widgets_on_desktop = on; }

int tiku_trk_builtin_shell_set_widget_mode(int enabled)
{
    mock.widget_mode = enabled != 0;
    return 1;
}

/** @brief A shell in Widgets mode with widgets on two screens. */
int tiku_trk_builtin_shell_show_widget_screen(int screen)
{
    if (!mock.widget_mode || screen < 0 || screen > 1) return 0;
    mock.widget_screen = screen;
    return 1;
}

int tiku_trk_builtin_shell_set_wallpaper(const char *path)
{
    if (!path || !path[0] || strcmp(path, "none") == 0 || strcmp(path, "solid") == 0) {
        mock.wallpaper[0] = '\0';
    } else {
        snprintf(mock.wallpaper, sizeof mock.wallpaper, "%s", path);
    }
    return 1;
}

int tiku_trk_builtin_shell_set_deskbar_dock(int dock) { mock.dock = dock; return 1; }
int tiku_trk_builtin_shell_set_deskbar_clock(int vis) { mock.deskbar_clock = vis != 0; return 1; }

int tiku_trk_builtin_shell_tray_add(const char *label, const char *path)
{
    int id = ++mock.tray_next_id;

    snprintf(mock.tray_text, sizeof mock.tray_text, "%d\t%s\t%s\t42\n",
             id, label, path);
    return 1;
}

int tiku_trk_builtin_shell_tray_drop(int id)
{
    (void)id;
    mock.tray_text[0] = '\0';
    return 1;
}

int tiku_trk_builtin_shell_launch(const char *id)
{
    snprintf(mock.last_launch, sizeof mock.last_launch, "%s", id);
    if (strcmp(id, "clock") == 0) mock.clock_open = 1;
    if (strcmp(id, "calendar") == 0) mock.cal_open = 1;
    if (strcmp(id, "notes") == 0) {
        mock.notes_open = 1;
        if (mock.notes_count == 0) mock.notes_count = 1;
    }
    if (strcmp(id, "slideshow") == 0) {
        mock.slide_open = 1;
        if (mock.slide_count == 0) {
            mock.slide_count = 3;
            mock.slide_index = 0;
            snprintf(mock.slide_path, sizeof mock.slide_path,
                     "/system/wallpapers/dune.jpg");
        }
    }
    if (strcmp(id, "weather") == 0) mock.weather.open = 1;
    if (strcmp(id, "stocks") == 0) mock.stocks.open = 1;
    if (strcmp(id, "dengue") == 0) mock.dengue.open = 1;
    if (strcmp(id, "radio-widget") == 0) mock.radio.open = 1;
    return 1;
}

int tiku_trk_builtin_shell_open_path(const char *path)
{
    snprintf(mock.last_open, sizeof mock.last_open, "%s", path);
    return 1;
}

int tiku_trk_builtin_shell_screenshot(const char *path)
{
    snprintf(mock.last_shot, sizeof mock.last_shot, "%s", path);
    return 1;
}

int tiku_trk_builtin_shell_set_font_size(int sz) { mock.font_size = sz; return 1; }

int tiku_trk_builtin_shell_set_font_family(const char *name)
{
    snprintf(mock.font_family, sizeof mock.font_family, "%s", name);
    return 1;
}

int tiku_trk_builtin_shell_set_pref(const char *key, int val)
{
    if (strcmp(key, "GlobalMenuBar") == 0) mock.global_menubar = val != 0;
    else if (strcmp(key, "ReduceMotion") == 0) mock.reduce_motion = val != 0;
    return 1;
}

int tiku_trk_builtin_shell_set_icon_size(int sz) { mock.icon_size = sz; return 1; }

int tiku_trk_builtin_shell_set_clipboard(const char *text, size_t len)
{
    if (len >= sizeof mock.clipboard) len = sizeof mock.clipboard - 1u;
    memcpy(mock.clipboard, text, len);
    mock.clipboard[len] = '\0';
    return 1;
}

int tiku_trk_builtin_shell_notify(const char *text)
{
    snprintf(mock.last_notify, sizeof mock.last_notify, "%s", text);
    return 1;
}

int tiku_trk_builtin_shell_window_frame(uint32_t id, tiku_rect_t frame)
{
    for (int i = 0; i < mock.win_count; i++) {
        if (mock.wins[i].id == id) {
            mock.wins[i].frame = frame;
            return 1;
        }
    }
    return 0;
}

int tiku_trk_builtin_shell_window_focus(uint32_t id)
{
    mock.focused_id = id;
    for (int i = 0; i < mock.win_count; i++) {
        mock.wins[i].focused = (uint8_t)(mock.wins[i].id == id);
    }
    return 1;
}

int tiku_trk_builtin_shell_window_minimize(uint32_t id, int minimized)
{
    for (int i = 0; i < mock.win_count; i++) {
        if (mock.wins[i].id == id) {
            mock.wins[i].minimized = (uint8_t)(minimized != 0);
            return 1;
        }
    }
    return 0;
}

int tiku_trk_builtin_shell_window_zoom(uint32_t id, int zoomed)
{
    for (int i = 0; i < mock.win_count; i++) {
        if (mock.wins[i].id == id) {
            mock.wins[i].zoomed = (uint8_t)(zoomed != 0);
            return 1;
        }
    }
    return 0;
}

int tiku_trk_builtin_shell_window_close(uint32_t id)
{
    for (int i = 0; i < mock.win_count; i++) {
        if (mock.wins[i].id == id) {
            for (int j = i + 1; j < mock.win_count; j++) {
                mock.wins[j - 1] = mock.wins[j];
            }
            mock.win_count--;
            if (mock.focused_id == id) mock.focused_id = 0u;
            return 1;
        }
    }
    return 0;
}

void surface_clock_widget_status(int *open, int *analog, int *seconds)
{
    if (open) *open = mock.clock_open;
    if (analog) *analog = mock.clock_analog;
    if (seconds) *seconds = mock.clock_seconds;
}
void surface_clock_widget_set_mode(int analog) { mock.clock_analog = analog != 0; }
void surface_clock_widget_set_seconds(int sec) { mock.clock_seconds = sec != 0; }
void surface_clock_widget_close(void) { mock.clock_open = 0; }

void surface_calendar_widget_status(int *open, int *y, int *m, int *d)
{
    if (open) *open = mock.cal_open;
    if (y) *y = mock.cal_year;
    if (m) *m = mock.cal_month;
    if (d) *d = mock.cal_day;
}
int surface_calendar_widget_set_date(int y, int m, int d)
{
    if (y == 0) { mock.cal_year = 2026; mock.cal_month = 12; mock.cal_day = 13; }
    else { mock.cal_year = y; mock.cal_month = m; mock.cal_day = d; }
    return 1;
}
void surface_calendar_widget_close(void) { mock.cal_open = 0; }

void surface_notes_status(int *open, int *count)
{
    if (open) *open = mock.notes_open;
    if (count) *count = mock.notes_count;
}
int surface_notes_post(const char *text)
{
    snprintf(mock.last_note, sizeof mock.last_note, "%s", text);
    mock.notes_open = 1;
    mock.notes_count++;
    return 1;
}
void surface_notes_close_all(void) { mock.notes_open = 0; mock.notes_count = 0; }

void surface_slideshow_widget_status(int *open, int *playing, int *index,
                                     int *count, char *path, size_t cap)
{
    if (open) *open = mock.slide_open;
    if (playing) *playing = mock.slide_playing;
    if (index) *index = mock.slide_index;
    if (count) *count = mock.slide_count;
    if (path && cap > 0u) snprintf(path, cap, "%s", mock.slide_path);
}
void surface_slideshow_widget_set_playing(int playing) { mock.slide_playing = playing != 0; }
void surface_slideshow_widget_step(int delta)
{
    if (!mock.slide_open || mock.slide_count <= 0) return;
    mock.slide_index = (mock.slide_index + delta) % mock.slide_count;
    if (mock.slide_index < 0) mock.slide_index += mock.slide_count;
}
void surface_slideshow_widget_goto(int index)
{
    if (mock.slide_open && index >= 0 && index < mock.slide_count) {
        mock.slide_index = index;
    }
}
void surface_slideshow_widget_set_path(const char *path)
{
    snprintf(mock.slide_path, sizeof mock.slide_path, "%s", path);
}
void surface_slideshow_widget_close(void) { mock.slide_open = 0; }

int surface_weather_normalize_condition(const char *raw, size_t len,
                                        char *out, size_t cap)
{
    static const struct {
        const char *alias;
        const char *canon;
    } map[] = {
        { "clear", "clear" }, { "sunny", "clear" },
        { "partly_cloudy", "partly_cloudy" }, { "cloudy", "cloudy" },
        { "drizzle", "drizzle" }, { "light_rain", "light_rain" },
        { "moderate_rain", "moderate_rain" }, { "medium_rain", "moderate_rain" },
        { "rain", "rain" }, { "heavy_rain", "heavy_rain" },
        { "storm", "storm" }, { "thunderstorm", "storm" },
        { "snow", "snow" }, { "fog", "fog" }, { "night", "night" }
    };

    if (!raw || len == 0u) return 0;
    for (size_t i = 0u; i < sizeof map / sizeof map[0]; i++) {
        if (strlen(map[i].alias) == len && memcmp(raw, map[i].alias, len) == 0) {
            if (out && cap > 0u) snprintf(out, cap, "%s", map[i].canon);
            return 1;
        }
    }
    return 0;
}

int surface_weather_validate_forecast(const char *raw, size_t len)
{
    const char *p = raw;
    const char *end = raw + len;
    int count = 0;

    if (!raw || len == 0u) return 0;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ') p++;
        if (count >= 3) return 0;
        const char *c1 = memchr(tok, ':', (size_t)(p - tok));
        if (!c1 || c1 == tok) return 0;
        const char *c2 = memchr(c1 + 1, ':', (size_t)(p - (c1 + 1)));
        if (!c2 || c2 == c1 + 1) return 0;
        const char *sl = memchr(c2 + 1, '/', (size_t)(p - (c2 + 1)));
        if (!sl || sl == c2 + 1 || sl + 1 >= p) return 0;
        if (!surface_weather_normalize_condition(c1 + 1, (size_t)(c2 - (c1 + 1)),
                                                 NULL, 0u)) {
            return 0;
        }
        count++;
    }
    return count > 0;
}

int surface_weather_validate_hourly(const char *raw, size_t len)
{
    const char *p = raw;
    const char *end = raw + len;
    int count = 0;

    if (!raw || len == 0u) return 0;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ') p++;
        if (count >= 4) return 0;
        const char *c2 = p;
        while (c2 > tok && *(c2 - 1) != ':') c2--;
        if (c2 <= tok || c2 >= p) return 0;
        c2--;
        const char *c1 = c2;
        while (c1 > tok && *(c1 - 1) != ':') c1--;
        if (c1 <= tok || c1 >= c2) return 0;
        c1--;
        if (!surface_weather_normalize_condition(c1 + 1, (size_t)(c2 - (c1 + 1)),
                                                 NULL, 0u)) {
            return 0;
        }
        count++;
    }
    return count > 0;
}

void surface_weather_widget_status(surface_weather_status_t *out)
{
    if (out) *out = mock.weather;
}
void surface_weather_widget_set_city(const char *city)
{
    snprintf(mock.weather.city, sizeof mock.weather.city, "%s", city);
}
void surface_weather_widget_set_temp(int t) { mock.weather.temp_c = t; }
void surface_weather_widget_set_feels(int f) { mock.weather.feels_c = f; }
void surface_weather_widget_set_high(int h) { mock.weather.high_c = h; }
void surface_weather_widget_set_low(int l) { mock.weather.low_c = l; }
int surface_weather_widget_set_condition(const char *cond)
{
    return surface_weather_normalize_condition(cond, strlen(cond),
                                               mock.weather.condition,
                                               sizeof mock.weather.condition);
}
void surface_weather_widget_set_humidity(int h) { mock.weather.humidity = h; }
void surface_weather_widget_set_wind(int w) { mock.weather.wind_kmh = w; }
void surface_weather_widget_set_fahrenheit(int f) { mock.weather.fahrenheit = f != 0; }
void surface_weather_widget_set_updated(const char *u)
{
    snprintf(mock.weather.updated, sizeof mock.weather.updated, "%s", u);
}
int surface_weather_widget_set_forecast(const char *fc)
{
    if (!surface_weather_validate_forecast(fc, strlen(fc))) return 0;
    snprintf(mock.weather.forecast, sizeof mock.weather.forecast, "%s", fc);
    return 1;
}
void surface_weather_widget_set_hourly_open(int open)
{
    mock.weather.hourly_open = open != 0;
}
int surface_weather_widget_set_hourly(const char *hr)
{
    if (!surface_weather_validate_hourly(hr, strlen(hr))) return 0;
    snprintf(mock.weather.hourly, sizeof mock.weather.hourly, "%s", hr);
    return 1;
}
void surface_weather_widget_close(void) { mock.weather.open = 0; }

static int mock_stock_tok(const char *s, size_t len)
{
    const char *c1 = memchr(s, ':', len);
    if (!c1 || c1 == s) return 0;
    const char *c2 = memchr(c1 + 1, ':', (size_t)(s + len - (c1 + 1)));
    if (!c2 || c2 == c1 + 1 || c2 + 1 >= s + len) return 0;
    return 1;
}

int surface_stocks_validate_list(const char *raw, size_t len, int max_items)
{
    const char *p = raw;
    const char *end = raw + len;
    int count = 0;

    if (!raw || len == 0u || max_items <= 0) return 0;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        const char *tok = p;
        while (p < end && *p != ' ') p++;
        if (count >= max_items || !mock_stock_tok(tok, (size_t)(p - tok))) return 0;
        count++;
    }
    return count > 0;
}

int surface_stocks_validate_quote(const char *raw, size_t len)
{
    if (!raw || len == 0u) return 0;
    if (len > 5u && memcmp(raw, "drop:", 5u) == 0) {
        return memchr(raw + 5u, ' ', len - 5u) == NULL;
    }
    if (len > 6u && memcmp(raw, "index:", 6u) == 0) {
        return mock_stock_tok(raw + 6u, len - 6u);
    }
    return mock_stock_tok(raw, len);
}

void surface_stocks_widget_status(surface_stocks_status_t *out)
{
    if (out) *out = mock.stocks;
}
void surface_stocks_widget_set_title(const char *t)
{
    snprintf(mock.stocks.title, sizeof mock.stocks.title, "%s", t);
}
void surface_stocks_widget_set_status(const char *st)
{
    snprintf(mock.stocks.status, sizeof mock.stocks.status, "%s", st);
}
void surface_stocks_widget_set_points(int p) { mock.stocks.show_points = p != 0; }
void surface_stocks_widget_set_expanded(int e) { mock.stocks.expanded = e != 0; }
int surface_stocks_widget_set_indices(const char *s)
{
    if (!surface_stocks_validate_list(s, strlen(s), 3)) return 0;
    snprintf(mock.stocks.indices, sizeof mock.stocks.indices, "%s", s);
    snprintf(mock.stocks.summary_indices, sizeof mock.stocks.summary_indices, "SPX=6100.2(+0.78%%)");
    mock.stocks.index_count = 2;
    return 1;
}
int surface_stocks_widget_set_watchlist(const char *s)
{
    if (!surface_stocks_validate_list(s, strlen(s), 8)) return 0;
    snprintf(mock.stocks.watchlist, sizeof mock.stocks.watchlist, "%s", s);
    mock.stocks.watch_count = 2;
    return 1;
}
int surface_stocks_widget_apply_quote(const char *cmd)
{
    if (!surface_stocks_validate_quote(cmd, strlen(cmd))) return 0;
    if (strncmp(cmd, "drop:", 5u) == 0) {
        if (mock.stocks.watch_count > 0) mock.stocks.watch_count--;
        return 1;
    }
    if (strncmp(cmd, "index:", 6u) == 0) {
        snprintf(mock.stocks.indices, sizeof mock.stocks.indices, "%s", cmd + 6u);
        return 1;
    }
    snprintf(mock.stocks.watchlist, sizeof mock.stocks.watchlist, "%s", cmd);
    mock.stocks.watch_count++;
    return 1;
}
void surface_stocks_widget_close(void) { mock.stocks.open = 0; }

/* Lightweight mocks for the 10 additional desktop widgets. */
void surface_pomodoro_widget_status(surface_pomodoro_status_t *o) { if (o) *o = mock.pomo; }
void surface_pomodoro_widget_set_mode(int m) { mock.pomo.mode = m; }
void surface_pomodoro_widget_action(int a) { mock.pomo.state = (a == 1) ? 1 : (a == 2 ? 0 : 2); }
void surface_pomodoro_widget_set_remaining(int s) { mock.pomo.remaining_sec = s; }
void surface_pomodoro_widget_set_completed(int c) { mock.pomo.completed = c; }
void surface_pomodoro_widget_close(void) { mock.pomo.open = 0; }

void surface_worldclock_widget_status(surface_worldclock_status_t *o) { if (o) *o = mock.wclk; }
int surface_worldclock_validate_cities(const char *r, size_t l) { return r && l > 0u && memchr(r, ':', l) != NULL; }
void surface_worldclock_widget_set_24h(int u) { mock.wclk.use_24h = u != 0; }
int surface_worldclock_widget_set_cities(const char *s)
{
    snprintf(mock.wclk.cities, sizeof mock.wclk.cities, "%s", s);
    snprintf(mock.wclk.summary, sizeof mock.wclk.summary, "%s", s);
    return 1;
}
void surface_worldclock_widget_close(void) { mock.wclk.open = 0; }

void surface_timer_widget_status(surface_timer_status_t *o) { if (o) *o = mock.timer; }
int surface_timer_validate_set(const char *r, size_t l) { return r && l >= 3u && r[0] >= '1' && r[0] <= '3' && r[1] == ':'; }
int surface_timer_validate_action(const char *r, size_t l) { return r && l >= 7u && memchr(r, ':', l) != NULL; }
int surface_timer_widget_apply_set(const char *s) { snprintf(mock.timer.slots, sizeof mock.timer.slots, "%s", s); return 1; }
int surface_timer_widget_apply_action(const char *c) { if (strncmp(c, "start:", 6u) == 0) mock.timer.running_count = 1; return 1; }
void surface_timer_widget_close(void) { mock.timer.open = 0; }

void surface_stopwatch_widget_status(surface_stopwatch_status_t *o) { if (o) *o = mock.sw; }
void surface_stopwatch_widget_action(int a)
{
    if (a == 1) mock.sw.state = 1;
    else if (a == 0) mock.sw.state = 2;
    else if (a == 2) { mock.sw.state = 0; mock.sw.lap_count = 0; mock.sw.elapsed_ms = 0u; }
    else if (a == 4) { mock.sw.lap_count++; snprintf(mock.sw.laps, sizeof mock.sw.laps, "1:00:01.00"); }
}
void surface_stopwatch_widget_close(void) { mock.sw.open = 0; }

void surface_todo_widget_status(surface_todo_status_t *o) { if (o) *o = mock.todo; }
int surface_todo_widget_set_items(const char *s) { snprintf(mock.todo.items, sizeof mock.todo.items, "%s", s); mock.todo.count = 2; return 1; }
int surface_todo_widget_add(const char *t) { (void)t; mock.todo.count++; return 1; }
int surface_todo_widget_toggle(int i) { (void)i; mock.todo.done_count++; return 1; }
void surface_todo_widget_clear_done(void) { mock.todo.count -= mock.todo.done_count; mock.todo.done_count = 0; }
void surface_todo_widget_close(void) { mock.todo.open = 0; }

void surface_counter_widget_status(surface_counter_status_t *o) { if (o) *o = mock.cnt; }
int surface_counter_validate_slots(const char *r, size_t l) { return r && l > 0u && memchr(r, ':', l) != NULL; }
void surface_counter_widget_set_active(int a) { mock.cnt.active = a; }
void surface_counter_widget_set_value(int v) { mock.cnt.value = v; }
void surface_counter_widget_set_goal(int g) { mock.cnt.goal = g; }
int surface_counter_widget_set_slots(const char *s) { snprintf(mock.cnt.slots, sizeof mock.cnt.slots, "%s", s); return 1; }
void surface_counter_widget_close(void) { mock.cnt.open = 0; }

void surface_sketch_widget_status(surface_sketch_status_t *o) { if (o) *o = mock.sketch; }
void surface_sketch_widget_set_color(int c) { mock.sketch.color = c; }
void surface_sketch_widget_set_brush(int b) { mock.sketch.brush = b; }
void surface_sketch_widget_clear(void) { mock.sketch.strokes = 0u; }
void surface_sketch_widget_close(void) { mock.sketch.open = 0; }

void surface_media_widget_status(surface_media_status_t *o) { if (o) *o = mock.media; }
int surface_media_validate_progress(const char *r, size_t l, int *p, int *d)
{
    if (!r || !memchr(r, '/', l)) return 0;
    if (p) *p = 30;
    if (d) *d = 180;
    return 1;
}
void surface_media_widget_set_title(const char *t) { snprintf(mock.media.title, sizeof mock.media.title, "%s", t); }
void surface_media_widget_set_artist(const char *a) { snprintf(mock.media.artist, sizeof mock.media.artist, "%s", a); }
void surface_media_widget_set_state(int s) { mock.media.state = s == 3 ? 2 : s; }
void surface_media_widget_set_progress(int p, int d) { mock.media.pos_sec = p; mock.media.dur_sec = d; }
void surface_media_widget_set_volume(int v) { mock.media.volume = v; }
void surface_media_widget_command(const char *c) { snprintf(mock.media.command, sizeof mock.media.command, "%s", c); }
void surface_media_widget_close(void) { mock.media.open = 0; }

void surface_smarthome_widget_status(surface_smarthome_status_t *o) { if (o) *o = mock.home; }
int surface_smarthome_validate_climate(const char *r, size_t l, int *t, int *h, int *c)
{
    if (!r || !memchr(r, ':', l)) return 0;
    if (t) *t = 22;
    if (h) *h = 50;
    if (c) *c = 450;
    return 1;
}
int surface_smarthome_validate_devices(const char *r, size_t l) { return r && l > 0u && memchr(r, ':', l) != NULL; }
void surface_smarthome_widget_set_room(const char *r) { snprintf(mock.home.room, sizeof mock.home.room, "%s", r); }
void surface_smarthome_widget_set_climate(int t, int h, int c) { mock.home.temp_c = t; mock.home.humidity = h; mock.home.co2_ppm = c; }
int surface_smarthome_widget_set_devices(const char *s) { snprintf(mock.home.devices, sizeof mock.home.devices, "%s", s); return 1; }
int surface_smarthome_widget_toggle(const char *t) { if (strcmp(t, "all_off") == 0) mock.home.active_count = 0; else mock.home.active_count = 1; return 1; }
void surface_smarthome_widget_close(void) { mock.home.open = 0; }

void surface_telemetry_widget_status(surface_telemetry_status_t *o) { if (o) *o = mock.tele; }
void surface_telemetry_widget_set_channel(int c) { mock.tele.channel = c != 0; }
void surface_telemetry_widget_set_label(const char *l) { snprintf(mock.tele.label, sizeof mock.tele.label, "%s", l); }
void surface_telemetry_widget_set_unit(const char *u) { snprintf(mock.tele.unit, sizeof mock.tele.unit, "%s", u); }
void surface_telemetry_widget_push(int s) { mock.tele.latest = s; mock.tele.count++; }
void surface_telemetry_widget_clear(void) { mock.tele.count = 0; }
void surface_telemetry_widget_close(void) { mock.tele.open = 0; }

void surface_dengue_widget_status(surface_dengue_status_t *o)
{
    if (!o) return;
    *o = mock.dengue;
}
int surface_dengue_widget_set_postal(const char *p)
{
    snprintf(mock.dengue.postal, sizeof mock.dengue.postal, "%s", p);
    snprintf(mock.dengue.area, sizeof mock.dengue.area,
             strcmp(p, "560609") == 0 ? "Ang Mo Kio" : "Pasir Panjang / NUS");
    mock.dengue.nearest_dist_m = strcmp(p, "560609") == 0 ? 180u : 5800u;
    snprintf(mock.dengue.summary, sizeof mock.dengue.summary,
             "postal=%s area=%s now=%u year=%lu",
             mock.dengue.postal, mock.dengue.area,
             (unsigned)mock.dengue.cases_now, (unsigned long)mock.dengue.cases_year);
    return 1;
}
int surface_dengue_widget_apply_snapshot(const surface_dengue_snapshot_t *snap)
{
    if (!snap || snap->valid == 0u) return 0;
    snprintf(mock.dengue.postal, sizeof mock.dengue.postal, "%s", snap->postal);
    snprintf(mock.dengue.area, sizeof mock.dengue.area, "%s", snap->area);
    mock.dengue.active_clusters = snap->active_clusters;
    mock.dengue.red_clusters = snap->red_clusters;
    mock.dengue.cases_now = snap->cases_now;
    mock.dengue.cases_prev_week = snap->cases_prev_week;
    mock.dengue.cases_year = snap->cases_year;
    if (snap->cluster_count > 0u) {
        snprintf(mock.dengue.nearest_name, sizeof mock.dengue.nearest_name,
                 "%s", snap->clusters[0].locality);
        mock.dengue.nearest_dist_m = snap->clusters[0].dist_m;
        mock.dengue.nearest_cases = snap->clusters[0].cases;
    }
    snprintf(mock.dengue.updated, sizeof mock.dengue.updated, "%s", snap->updated);
    return 1;
}
void surface_dengue_widget_set_cases_now(int c) { mock.dengue.cases_now = (uint16_t)c; }
void surface_dengue_widget_set_cases_prev_week(int c) { mock.dengue.cases_prev_week = (uint16_t)c; }
void surface_dengue_widget_set_cases_year(int c) { mock.dengue.cases_year = (uint32_t)c; }
void surface_dengue_widget_set_updated(const char *u) { snprintf(mock.dengue.updated, sizeof mock.dengue.updated, "%s", u); }
int surface_dengue_widget_set_clusters(const char *s)
{
    if (!s || !s[0]) {
        mock.dengue.active_clusters = 0u;
        mock.dengue.red_clusters = 0u;
        mock.dengue.nearest_name[0] = '\0';
        return 1;
    }
    mock.dengue.active_clusters = 1u;
    mock.dengue.red_clusters = 1u;
    snprintf(mock.dengue.nearest_name, sizeof mock.dengue.nearest_name, "Ang Mo Kio Ave 4");
    mock.dengue.nearest_cases = 22u;
    return 1;
}
void surface_dengue_widget_close(void) { mock.dengue.open = 0; }

/** @brief Collect listed node names into a newline-separated buffer. */
static void collect_list(const tiku_vfs_node_t *node, void *ctx)
{
    char *out = ctx;

    strcat(out, node->name);
    if (node->type == TIKU_VFS_DIR) strcat(out, "/");
    strcat(out, "\n");
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

static char paged_whole[4096];

/**
 * @brief Read @p path whole, then again @p chunk bytes at a time from the
 *        offset reached. Return the text's length, or -1 unless the pages
 *        hold the bytes of the whole read and each names that length.
 */
static int paged(const char *path, size_t chunk)
{
    static char pages[sizeof paged_whole];
    int whole = tiku_vfs_read(path, paged_whole, sizeof paged_whole);
    uint32_t at = 0u, total = 0u;

    if (whole <= 0 || (size_t)whole >= sizeof paged_whole - 1u) return -1;
    for (;;) {
        int got = tiku_vfs_read_at(path, at, pages + at, chunk, &total);

        if (got < 0 || total != (uint32_t)whole) return -1;
        if (got == 0) break;
        if ((size_t)got > chunk || at + (uint32_t)got > (uint32_t)whole) return -1;
        at += (uint32_t)got;
    }
    if (at != (uint32_t)whole || memcmp(pages, paged_whole, (size_t)whole) != 0) return -1;
    return whole == (int)strlen(paged_whole) ? whole : -1;
}

int main(void)
{
    static const tiku_vfs_node_t root = {.name = "", .type = TIKU_VFS_DIR};
    char buf[512];
    char list[512];
    char manifest[16384];

    memset(&mock, 0, sizeof mock);
    mock.deskbar_clock = 1;
    mock.bar_frame = (tiku_rect_t){ 890, 21, 134, 163 };
    mock.font_size = 12;
    snprintf(mock.font_family, sizeof mock.font_family, "Sans");
    mock.icon_size = 32;
    mock.touch_mag = 1;
    mock.mouse = (surface_mouse_settings_t){ .speed = 100u, .size = 16u };
    snprintf(mock.wallpaper, sizeof mock.wallpaper, "/system/wallpapers/dune.jpg");
    snprintf(mock.clipboard, sizeof mock.clipboard, "init");
    mock.win_count = 2;
    mock.focused_id = 7u;
    mock.wins[0] = (tiku_trk_builtin_win_t){
        .id = 4u, .frame = { 564, 20, 212, 136 }, .focused = 0u,
        .minimized = 0u, .resizable = 0u, .zoomed = 0u, .widget = 1u, .title = "Clock"
    };
    mock.wins[1] = (tiku_trk_builtin_win_t){
        .id = 7u, .frame = { 520, 172, 256, 196 }, .focused = 1u,
        .minimized = 0u, .resizable = 1u, .zoomed = 0u, .title = "Slideshow"
    };
    mock.clock_open = 1;
    mock.clock_seconds = 1;
    mock.cal_year = 2026;
    mock.cal_month = 12;
    mock.cal_day = 13;
    mock.slide_open = 1;
    mock.slide_playing = 1;
    mock.slide_index = 0;
    mock.slide_count = 3;
    snprintf(mock.slide_path, sizeof mock.slide_path, "/system/wallpapers/dune.jpg");
    mock.weather.temp_c = 30;
    mock.weather.feels_c = 34;
    mock.weather.high_c = 32;
    mock.weather.low_c = 26;
    mock.weather.humidity = 74;
    mock.weather.wind_kmh = 12;
    snprintf(mock.weather.city, sizeof mock.weather.city, "Singapore");
    snprintf(mock.weather.condition, sizeof mock.weather.condition, "partly_cloudy");
    snprintf(mock.weather.updated, sizeof mock.weather.updated, "VFS");
    snprintf(mock.weather.forecast, sizeof mock.weather.forecast,
             "Tue:rain:31/25 Wed:partly_cloudy:32/26 Thu:clear:33/26");
    snprintf(mock.weather.hourly, sizeof mock.weather.hourly,
             "12:00:partly_cloudy:30 15:00:rain:29 18:00:storm:27 21:00:night:26");
    mock.stocks.index_count = 3;
    mock.stocks.watch_count = 6;
    snprintf(mock.stocks.title, sizeof mock.stocks.title, "Markets");
    snprintf(mock.stocks.status, sizeof mock.stocks.status, "VFS");
    snprintf(mock.stocks.indices, sizeof mock.stocks.indices,
             "SPX:6052.8:+38.4:+0.64 NDX:21480:+192.5:+0.90 STI:3812.4:-11.2:-0.29");
    snprintf(mock.stocks.watchlist, sizeof mock.stocks.watchlist,
             "AAPL:246.80:+3.10:+1.27 NVDA:138.45:+4.25:+3.17");
    snprintf(mock.stocks.summary_indices, sizeof mock.stocks.summary_indices,
             "SPX=6052.8(+0.64%%) NDX=21480(+0.90%%) STI=3812.4(-0.29%%)");

    surface_ui_vfs_reset();
    tiku_vfs_init(&root);
    assert(tiku_vfs_mount("/", tiku_application_vfs_get()) == TIKU_VFS_OK);

    assert(tiku_vfs_read("/surface/theme", buf, sizeof buf) == TIKU_VFS_EIO);
    tiku_trk_builtin_turn_hook();

    /* Manifest includes all new /surface descriptors. */
    assert(tiku_vfs_manifest(manifest, sizeof manifest) > 0);
    assert(strstr(manifest, "/surface/screen") != NULL);
    assert(strstr(manifest, "/surface/widget_mode") != NULL);
    assert(strstr(manifest, "/surface/widgets/snap_on_release") != NULL);
    assert(strstr(manifest, "/surface/widgets/auto_snap") != NULL);
    assert(strstr(manifest, "/surface/widgets/snap_on_enter\tf\trw\tbool,bool,cached,free;"
                            "read=poll\tsys\t") != NULL);
    assert(strstr(manifest, "/surface/widgets/on_desktop\tf\trw\tbool,bool,cached,free;"
                            "read=poll\tsys\t") != NULL);
    assert(strstr(manifest, "/surface/widgets/screen\tf\trw\tu32,,cached,free;"
                            "read=poll\tsys\t") != NULL);
    assert(strstr(manifest, "/surface/memory") != NULL);
    assert(strstr(manifest, "/surface/deskbar/tray") != NULL);
    assert(strstr(manifest, "/surface/font/size") != NULL);
    assert(strstr(manifest, "/surface/mouse/speed") != NULL);
    assert(strstr(manifest, "/surface/prefs/global_menubar") != NULL);
    assert(strstr(manifest, "/surface/widgets/notes/new") != NULL);
    assert(strstr(manifest, "/surface/widgets/weather/temp") != NULL);
    assert(strstr(manifest, "/surface/widgets/weather/humidity") != NULL);
    assert(strstr(manifest, "/surface/widgets/weather/hourly_open") != NULL);
    assert(strstr(manifest, "/surface/widgets/weather/hourly") != NULL);
    assert(strstr(manifest, "/surface/widgets/weather/summary") != NULL);
    assert(strstr(manifest, "/surface/widgets/stocks/indices") != NULL);
    assert(strstr(manifest, "/surface/widgets/stocks/watchlist") != NULL);
    assert(strstr(manifest, "/surface/widgets/stocks/quote") != NULL);
    assert(strstr(manifest, "/surface/widgets/stocks/summary") != NULL);
    assert(strstr(manifest, "/surface/widgets/pomodoro/mode") != NULL);
    assert(strstr(manifest, "/surface/widgets/worldclock/cities") != NULL);
    assert(strstr(manifest, "/surface/widgets/timer/set") != NULL);
    assert(strstr(manifest, "/surface/widgets/stopwatch/laps") != NULL);
    assert(strstr(manifest, "/surface/widgets/todo/items") != NULL);
    assert(strstr(manifest, "/surface/widgets/counter/value") != NULL);
    assert(strstr(manifest, "/surface/widgets/sketch/color") != NULL);
    assert(strstr(manifest, "/surface/widgets/media/volume") != NULL);
    assert(strstr(manifest, "/surface/widgets/smarthome/climate") != NULL);
    assert(strstr(manifest, "/surface/widgets/telemetry/push") != NULL);

    /* Capability and owner gating. */
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
    assert(tiku_vfs_write("/surface/theme", "dark", 4u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/widget_mode", "1", 1u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/widgets/snap_on_release", "0", 1u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/widgets/auto_snap", "1", 1u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/widgets/snap_on_enter", "0", 1u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/widgets/on_desktop", "1", 1u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/widgets/screen", "1", 1u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/font/size", "14", 2u) == TIKU_VFS_EPERM);
    assert(tiku_vfs_write("/surface/windows/7/zoom", "1", 1u) == TIKU_VFS_EPERM);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);
    owner = 0;
    assert(tiku_vfs_read("/surface/screen", buf, sizeof buf) == TIKU_VFS_EACCES);
    assert(tiku_vfs_read("/surface/input_timing", buf, sizeof buf) == TIKU_VFS_EACCES);
    assert(tiku_vfs_read("/surface/capture", buf, sizeof buf) == TIKU_VFS_EACCES);
    assert(tiku_vfs_write("/surface/open", "/home", 5u) == TIKU_VFS_EACCES);
    owner = 1;

    assert(tiku_vfs_read("/surface/input_timing", buf, sizeof buf) > 0);
    assert(strcmp(buf, "input_frame=17 input_us=13000 present_us=5100 pixels=2880 queue_us=900 "
                       "submit_us=7000\n") == 0);

    /* Screen, memory, touch_magnifier, keyboard, wallpapers, open, screenshot. */
    assert(tiku_vfs_read("/surface/screen", buf, sizeof buf) > 0 && strstr(buf, "width=1024 height=600"));
    assert(tiku_vfs_read("/surface/memory", buf, sizeof buf) > 0 && strstr(buf, "psram=67108864"));
    assert(tiku_vfs_read("/surface/wallpapers", buf, sizeof buf) > 0 && strstr(buf, "dune.jpg"));
    assert(tiku_vfs_read("/surface/keyboard", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_write("/surface/touch_magnifier", "t", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/open", "/home/Pictures", 14u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/open", "relative", 8u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/screenshot", "/home/Pictures/shot.png", 23u) == TIKU_VFS_OK);

    /* Switching views keeps the theme, including a choice made in Widgets. */
    assert(tiku_vfs_read("/surface/widget_mode", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    /* A queued change to one placement switch leaves the other alone. */
    const char *drop = "/surface/widgets/snap_on_release";
    const char *arrange = "/surface/widgets/auto_snap";
    assert(tiku_vfs_read(drop, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_write(drop, "maybe", 5u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write(drop, "0", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read(drop, buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_read(arrange, buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_write(arrange, "1", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(!snap_on_release && auto_arrange);
    assert(tiku_vfs_write(drop, "t", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(snap_on_release && auto_arrange);
    /* Arranging on entering Widgets mode is a third switch: it reads on,
     * and a change to it leaves the other two alone. */
    const char *enter = "/surface/widgets/snap_on_enter";
    assert(tiku_vfs_read(enter, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_write(enter, "maybe", 5u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write(enter, "0", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(!snap_on_enter && snap_on_release && auto_arrange);
    assert(tiku_vfs_read(enter, buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_read(drop, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read(arrange, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_write(arrange, "0", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(!snap_on_enter && snap_on_release && !auto_arrange);
    assert(tiku_vfs_write(enter, "t", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(snap_on_enter && snap_on_release && !auto_arrange);
    assert(tiku_vfs_read(enter, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_write(arrange, "1", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(snap_on_enter && snap_on_release && auto_arrange);
    /* Widgets on the Desktop are off until asked for, and leave the three
     * placement switches alone. */
    const char *desk = "/surface/widgets/on_desktop";
    assert(tiku_vfs_read(desk, buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_write(desk, "maybe", 5u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write(desk, "1", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read(desk, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(widgets_on_desktop && snap_on_enter && snap_on_release && auto_arrange);
    assert(tiku_vfs_write(desk, "t", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(!widgets_on_desktop);
    assert(tiku_vfs_write("/surface/widget_mode", "maybe", 5u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/widget_mode", "1", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/widget_mode", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read("/surface/theme", buf, sizeof buf) > 0 && strcmp(buf, "light\n") == 0);
    /* The screens of widgets are numbered from 1, and a number that has no
     * widgets changes nothing. */
    const char *screen = "/surface/widgets/screen";
    assert(tiku_vfs_read(screen, buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_write(screen, "0", 1u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write(screen, "two", 3u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write(screen, "99999", 5u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write(screen, "2", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(mock.widget_screen == 1);
    assert(tiku_vfs_read(screen, buf, sizeof buf) > 0 && strcmp(buf, "2\n") == 0);
    assert(tiku_vfs_write(screen, "3", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read(screen, buf, sizeof buf) > 0 && strcmp(buf, "2\n") == 0);
    assert(tiku_vfs_write("/surface/theme", "dark", 4u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/theme", buf, sizeof buf) > 0 && strcmp(buf, "dark\n") == 0);
    assert(tiku_vfs_write("/surface/widget_mode", "t", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/widget_mode", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_read("/surface/theme", buf, sizeof buf) > 0 && strcmp(buf, "dark\n") == 0);
    assert(tiku_vfs_write("/surface/screenshot", "nope.png", 8u) == TIKU_VFS_EINVAL);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/touch_magnifier", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(strcmp(mock.last_open, "/home/Pictures") == 0);
    assert(strcmp(mock.last_shot, "/home/Pictures/shot.png") == 0);

    /* Deskbar clock and tray replicants (space and colon forms). */
    assert(tiku_vfs_write("/surface/deskbar/clock", "t", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/deskbar/tray", "badcmd", 6u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/deskbar/tray", "add:Up:nopath", 13u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/deskbar/tray", "add Up /sys/uptime", 18u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/deskbar/clock", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_read("/surface/deskbar/tray", buf, sizeof buf) > 0 && strstr(buf, "Up\t/sys/uptime"));
    assert(tiku_vfs_write("/surface/deskbar/tray", "drop 1", 6u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/deskbar/tray", buf, sizeof buf) == 0);
    assert(tiku_vfs_write("/surface/deskbar/tray", "add:Up:/sys/uptime", 18u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/deskbar/tray", buf, sizeof buf) > 0 && strstr(buf, "Up\t/sys/uptime"));
    assert(tiku_vfs_write("/surface/deskbar/tray", "drop:1", 6u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/deskbar/tray", buf, sizeof buf) == 0);

    /* Font, mouse, and desktop prefs. */
    assert(tiku_vfs_write("/surface/font/size", "13", 2u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/font/size", "14", 2u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/font/family", "Mono", 4u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/mouse/speed", "10", 2u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/mouse/speed", "200", 3u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/mouse/cursor_size", "18", 2u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/mouse/cursor_size", "24", 2u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/prefs/global_menubar", "1", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/prefs/reduce_motion", "t", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/prefs/icon_size", "50", 2u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/prefs/icon_size", "48", 2u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/font/size", buf, sizeof buf) > 0 && strcmp(buf, "14\n") == 0);
    assert(tiku_vfs_read("/surface/font/family", buf, sizeof buf) > 0 && strncmp(buf, "Mono ", 5u) == 0);
    assert(tiku_vfs_read("/surface/mouse/speed", buf, sizeof buf) > 0 && strcmp(buf, "200\n") == 0);
    assert(tiku_vfs_read("/surface/mouse/cursor_size", buf, sizeof buf) > 0 && strcmp(buf, "24\n") == 0);
    assert(tiku_vfs_read("/surface/prefs/global_menubar", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read("/surface/prefs/reduce_motion", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read("/surface/prefs/icon_size", buf, sizeof buf) > 0 && strcmp(buf, "48\n") == 0);

    /* Dynamic window zoom & frame. */
    list[0] = '\0';
    assert(tiku_vfs_list("/surface/windows/7", collect_list, list) == 0);
    assert(strstr(list, "zoom\n") != NULL);
    assert(tiku_vfs_write("/surface/windows/7/zoom", "t", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/windows/7/frame", "100,80,400,280", 14u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/windows/7/zoom", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read("/surface/windows/7/frame", buf, sizeof buf) > 0 && strcmp(buf, "100,80,400,280\n") == 0);
    /* A row is the ID, focus, minimized, frame, hidden and widget flags, then
     * the title, which keeps any further tabs. */
    mock.wins[1].hidden = 1u;
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/windows/list", buf, sizeof buf) > 0 &&
           strcmp(buf, "4\t0\t0\t564,20,212,136\t0\t1\tClock\n"
                       "7\t1\t0\t100,80,400,280\t1\t0\tSlideshow\n") == 0);
    /* A reader that takes 256 bytes or fewer at a time, as a POSIX read
     * does, gets the same bytes of each list as one whole read. */
    assert(paged("/surface/windows/list", 256u) > 0);
    assert(paged("/surface/windows/list", 16u) > 0);
    assert(paged("/surface/windows/list", 1u) > 0);
    assert(paged("/surface/launch", 256u) > 255);
    assert(paged("/surface/launch", 255u) > 255);
    assert(paged("/surface/launch", 7u) > 255);
    {
        char one[8];
        uint32_t total = 0u;
        int whole = paged("/surface/launch", 64u);

        /* At the end and past it a read gives nothing; one that starts
         * three bytes before the end gives those three. */
        assert(tiku_vfs_read_at("/surface/launch", (uint32_t)whole, one, sizeof one, &total) == 0 &&
               total == (uint32_t)whole);
        assert(tiku_vfs_read_at("/surface/launch", (uint32_t)whole + 9u, one, sizeof one, &total) == 0);
        assert(tiku_vfs_read_at("/surface/launch", (uint32_t)whole - 3u, one, sizeof one, &total) == 3 &&
               memcmp(one, paged_whole + whole - 3, 3u) == 0);
        /* A whole read into a short buffer gives a terminated start of the
         * text and the text's length, and writes nothing past the buffer. */
        memset(list, 'x', sizeof list);
        assert(surface_ui_read_launch(list, 16u) == whole && strlen(list) == 15u &&
               memcmp(list, paged_whole, 15u) == 0 && list[16] == 'x');
        assert(surface_ui_read_launch(NULL, 0u) == whole);
        memset(list, 'x', sizeof list);
        assert(surface_ui_read_windows_list(list, 16u) == paged("/surface/windows/list", 64u) &&
               strlen(list) == 15u && memcmp(list, paged_whole, 15u) == 0 && list[16] == 'x');
    }
    mock.wins[1].hidden = 0u;
    tiku_trk_builtin_turn_hook();

    /* The memory record reports the desktop heap's live bytes as a desktop
     * turn last sampled them, and the rounds of stack scans finished. */
    heap_live = 40000u;
    assert(tiku_vfs_read("/surface/memory", buf, sizeof buf) > 0 && strstr(buf, " heap_live=0 scan_gen=3\n"));
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/memory", buf, sizeof buf) > 0 && strstr(buf, " heap_live=40000 scan_gen=3\n"));
    heap_live = 0u;
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/memory", buf, sizeof buf) > 0 && strstr(buf, " heap_live=0 scan_gen=3\n"));

    /* The Radar and News records read the copy a desktop turn takes. */
    {
        static const char *const radar[] = { "idle", "fetching", "decoding", "ready", "cached", "error", "error" };
        static const char *const photo[] = { "idle", "loading", "ready", "error", "error" };
        char want[128];

        assert(surface_ui_read_weather_radar(buf, sizeof buf) > 0 &&
               !strcmp(buf, "schema=1 view=forecast state=idle live_images=0 jobs=0 fixture=none\n"));
        assert(surface_ui_read_news_state(buf, sizeof buf) > 0 &&
               !strcmp(buf, "schema=1 article=-1 scroll_y=0 anchor_line=-1 anchor_y=0 photo_state=idle photo_h=0\n"));
        mock.weather.radar_view = 1;
        mock.weather.radar = (weather_radar_status_t){ .live_images = 1, .jobs = 2 };
        news_reading = (surface_news_reading_t){ .article = 2, .scroll_y = 388, .anchor_line = 7,
                                                 .anchor_y = -9, .photo_h = 180 };
        fixture_armed = "tsb-fixtures";
        for (unsigned i = 0; i < sizeof radar / sizeof radar[0]; ++i) {
            mock.weather.radar.state = (uint8_t)i;
            tiku_trk_builtin_turn_hook();
            snprintf(want, sizeof want, "schema=1 view=radar state=%s live_images=1 jobs=2 fixture=tsb-fixtures\n",
                     radar[i]);
            assert(surface_ui_read_weather_radar(buf, sizeof buf) > 0 && !strcmp(buf, want));
        }
        for (unsigned i = 0; i < sizeof photo / sizeof photo[0]; ++i) {
            news_reading.photo_state = (uint8_t)i;
            tiku_trk_builtin_turn_hook();
            snprintf(want, sizeof want, "schema=1 article=2 scroll_y=388 anchor_line=7 anchor_y=-9 "
                     "photo_state=%s photo_h=180\n", photo[i]);
            assert(surface_ui_read_news_state(buf, sizeof buf) > 0 && !strcmp(buf, want));
        }
        fixture_armed = NULL;
        mock.weather.radar_view = 0;
        mock.weather.radar = (weather_radar_status_t){0};
        news_reading = (surface_news_reading_t){ .article = -1, .anchor_line = -1 };
        tiku_trk_builtin_turn_hook();
    }

    /* The radio's files: Play opens the widget, and a volume is there once
     * the radio was used. */
    {
        mock.radio = (surface_radio_widget_status_t){ .volume = -1, .title = "Somebody - A song", .status = "Off" };
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/radio/volume", buf, sizeof buf) < 0);
        assert(tiku_vfs_read("/surface/widgets/radio/open", buf, sizeof buf) > 0 && !strcmp(buf, "0\n"));
        assert(tiku_vfs_write("/surface/widgets/radio/volume", "101", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/radio/station", "", 0u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/radio/volume", "35", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/radio/station", "FIP Jazz", 8u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(!mock.radio.open && !mock.radio.playing);
        /* The first reading of the countries asks for the radio's settings. */
        assert(!mock.radio.countries[0]);
        assert(tiku_vfs_read("/surface/widgets/radio/countries", buf, sizeof buf) < 0);
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/radio/countries", buf, sizeof buf) > 0 &&
               !strcmp(buf, "Singapore=1 Sweden=1\n"));
        assert(tiku_vfs_write("/surface/widgets/radio/countries", "Sweden", 6u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/radio/countries", "Sweden=2", 8u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/radio/countries", "=1", 2u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/radio/countries", "", 0u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/radio/countries", "Sweden=0\n", 9u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/radio/countries", buf, sizeof buf) > 0 &&
               !strcmp(buf, "told Sweden=0\n"));
        assert(tiku_vfs_read("/surface/widgets/radio/volume", buf, sizeof buf) > 0 && !strcmp(buf, "35\n"));
        assert(tiku_vfs_read("/surface/widgets/radio/station", buf, sizeof buf) > 0 && !strcmp(buf, "FIP Jazz\n"));
        assert(tiku_vfs_write("/surface/widgets/radio/playing", "1", 1u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(mock.radio.open && !strcmp(mock.last_launch, "radio-widget"));
        assert(tiku_vfs_read("/surface/widgets/radio/playing", buf, sizeof buf) > 0 && !strcmp(buf, "1\n"));
        assert(tiku_vfs_read("/surface/widgets/radio/title", buf, sizeof buf) > 0 &&
               !strcmp(buf, "Somebody - A song\n"));
        assert(tiku_vfs_read("/surface/widgets/radio/status", buf, sizeof buf) > 0 && !strcmp(buf, "Off\n"));
        assert(tiku_vfs_write("/surface/widgets/radio/playing", "t", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/radio/open", "0", 1u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(!mock.radio.open && !mock.radio.playing);
    }

    /* The package list and the store record read without a capability. */
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
    assert(tiku_vfs_read("/surface/packages", buf, sizeof buf) > 0 && strcmp(buf, packages_text) == 0);
    assert(tiku_vfs_read("/surface/package_store", buf, sizeof buf) > 0 &&
           strcmp(buf, package_store_text) == 0);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);

    /* Clock, Calendar, Sticky Notes, and Slideshow widget VFS nodes. */
    assert(tiku_vfs_write("/surface/widgets/clock/mode", "analog", 6u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/widgets/clock/mode", "sundial", 7u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/widgets/clock/seconds", "t", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/widgets/calendar/open", "1", 1u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/widgets/calendar/date", "2027-01-15", 10u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/widgets/calendar/date", "bad-date", 8u) == TIKU_VFS_EINVAL);
    assert(tiku_vfs_write("/surface/widgets/notes/new", "Check temp sensor", 17u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/widgets/slideshow/playing", "t", 1u) == TIKU_VFS_OK);
    tiku_trk_builtin_turn_hook();
    assert(tiku_vfs_read("/surface/widgets/clock/mode", buf, sizeof buf) > 0 && strcmp(buf, "analog\n") == 0);
    assert(tiku_vfs_read("/surface/widgets/clock/seconds", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    assert(tiku_vfs_read("/surface/widgets/calendar/open", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read("/surface/widgets/calendar/date", buf, sizeof buf) > 0 && strcmp(buf, "2027-01-15\n") == 0);
    assert(tiku_vfs_read("/surface/widgets/notes/open", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
    assert(tiku_vfs_read("/surface/widgets/notes/count", buf, sizeof buf) > 0 && strcmp(buf, "2\n") == 0);
    assert(strcmp(mock.last_note, "Check temp sensor") == 0);
    assert(tiku_vfs_read("/surface/widgets/slideshow/playing", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);

    /* Weather widget VFS nodes: typed descriptors, capability checks, writes, and validation. */
    {
        tiku_vfs_val_t tv;

        assert(tiku_vfs_read_val("/surface/widgets/weather/temp", &tv) == TIKU_VFS_OK);
        assert(tv.vtype == TIKU_VFS_T_I32 && tv.unit == TIKU_VFS_U_CELSIUS && tv.as.i == 30);
        assert(tiku_vfs_read_val("/surface/widgets/weather/humidity", &tv) == TIKU_VFS_OK);
        assert(tv.vtype == TIKU_VFS_T_U32 && tv.unit == TIKU_VFS_U_PERCENT && tv.as.u == 74u);
        assert(tiku_vfs_read_val("/surface/widgets/weather/wind", &tv) == TIKU_VFS_OK);
        assert(tv.vtype == TIKU_VFS_T_U32 && tv.as.u == 12u);

        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
        assert(tiku_vfs_write("/surface/widgets/weather/temp", "28", 2u) == TIKU_VFS_EPERM);
        assert(tiku_vfs_write("/surface/widgets/weather/city", "Oslo", 4u) == TIKU_VFS_EPERM);
        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);
        assert(tiku_vfs_write("/surface/widgets/weather/summary", "x", 1u) == TIKU_VFS_EACCES);

        /* Reject out-of-range and malformed inputs before queueing. */
        assert(tiku_vfs_write("/surface/widgets/weather/temp", "61", 2u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/temp", "-61", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/humidity", "101", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/wind", "301", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/condition", "tornado", 7u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/unit", "K", 1u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/city", "", 0u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/city", "Bad\nName", 8u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/forecast", "bad", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/hourly", "bad", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/weather/hourly_open", "maybe", 5u) == TIKU_VFS_EINVAL);

        /* Update all 14 writable weather fields in one burst. */
        assert(tiku_vfs_write("/surface/widgets/weather/open", "1", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/city", "Zurich", 6u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/temp", "-3", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/feels", "-7", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/high", "1", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/low", "-6", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/condition", "thunderstorm", 12u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/humidity", "88", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/wind", "24", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/unit", "F", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/updated", "10:15", 5u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/forecast",
                              "Thu:snow:0/-5 Fri:clear:3/-4 Sat:fog:2/-3", 41u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/hourly_open", "t", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/hourly",
                              "12:00:snow:-3 15:00:cloudy:-2 18:00:fog:-4 21:00:night:-5", 57u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();

        assert(tiku_vfs_read("/surface/widgets/weather/open", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/city", buf, sizeof buf) > 0 && strcmp(buf, "Zurich\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/temp", buf, sizeof buf) > 0 && strcmp(buf, "-3\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/feels", buf, sizeof buf) > 0 && strcmp(buf, "-7\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/high", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/low", buf, sizeof buf) > 0 && strcmp(buf, "-6\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/condition", buf, sizeof buf) > 0 && strcmp(buf, "storm\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/humidity", buf, sizeof buf) > 0 && strcmp(buf, "88\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/wind", buf, sizeof buf) > 0 && strcmp(buf, "24\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/unit", buf, sizeof buf) > 0 && strcmp(buf, "F\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/updated", buf, sizeof buf) > 0 && strcmp(buf, "10:15\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/forecast", buf, sizeof buf) > 0 &&
               strcmp(buf, "Thu:snow:0/-5 Fri:clear:3/-4 Sat:fog:2/-3\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/hourly_open", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/hourly", buf, sizeof buf) > 0 &&
               strcmp(buf, "12:00:snow:-3 15:00:cloudy:-2 18:00:fog:-4 21:00:night:-5\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/summary", buf, sizeof buf) > 0 &&
               strstr(buf, "city=Zurich temp=-3C feels=-7C high=1C low=-6C condition=storm humidity=88% wind=24km/h unit=F hourly=1 updated=10:15") != NULL);

        /* Toggle unit back to C, collapse hourly, and close widget. */
        assert(tiku_vfs_write("/surface/widgets/weather/unit", "t", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/hourly_open", "0", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/weather/open", "0", 1u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/weather/unit", buf, sizeof buf) > 0 && strcmp(buf, "C\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/hourly_open", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/weather/open", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    }

    /* Stock Market widget VFS nodes: capabilities, indices, watchlist, quote upsert/drop, summary. */
    {
        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
        assert(tiku_vfs_write("/surface/widgets/stocks/indices", "SPX:6100:+1", 11u) == TIKU_VFS_EPERM);
        assert(tiku_vfs_write("/surface/widgets/stocks/quote", "NVDA:140:+2", 11u) == TIKU_VFS_EPERM);
        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);
        assert(tiku_vfs_write("/surface/widgets/stocks/summary", "x", 1u) == TIKU_VFS_EACCES);
        assert(tiku_vfs_read("/surface/widgets/stocks/quote", buf, sizeof buf) == TIKU_VFS_EACCES);

        /* Reject malformed inputs. */
        assert(tiku_vfs_write("/surface/widgets/stocks/title", "Bad\nT", 5u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/stocks/mode", "usd", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/stocks/indices", "bad", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/stocks/indices", "A:1:1 B:2:2 C:3:3 D:4:4", 23u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/stocks/watchlist", "bad", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/stocks/quote", "bad", 3u) == TIKU_VFS_EINVAL);

        /* Update Stocks widget fields via VFS. */
        assert(tiku_vfs_write("/surface/widgets/stocks/open", "1", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/title", "Global", 6u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/status", "Live", 4u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/mode", "pts", 3u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/expanded", "t", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/indices",
                              "SPX:6100.2:+47.4:+0.78 NDX:21650:+170:+0.79", 43u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/watchlist",
                              "AAPL:250.00:+3.20:+1.30 NVDA:142.00:+3.55:+2.56", 47u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();

        assert(tiku_vfs_read("/surface/widgets/stocks/open", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/title", buf, sizeof buf) > 0 && strcmp(buf, "Global\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/status", buf, sizeof buf) > 0 && strcmp(buf, "Live\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/mode", buf, sizeof buf) > 0 && strcmp(buf, "pts\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/expanded", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/indices", buf, sizeof buf) > 0 &&
               strcmp(buf, "SPX:6100.2:+47.4:+0.78 NDX:21650:+170:+0.79\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/watchlist", buf, sizeof buf) > 0 &&
               strcmp(buf, "AAPL:250.00:+3.20:+1.30 NVDA:142.00:+3.55:+2.56\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/summary", buf, sizeof buf) > 0 &&
               strstr(buf, "title=Global status=Live mode=pts expanded=1 indices=2 stocks=2 SPX=6100.2(+0.78%)") != NULL);

        /* Single-ticker upsert, drop, mode toggle, and close. */
        assert(tiku_vfs_write("/surface/widgets/stocks/quote", "META:610.50:+8.10:+1.34", 23u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/quote", "index:STI:3845.5:+15.5:+0.40", 28u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/mode", "t", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stocks/open", "0", 1u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/stocks/mode", buf, sizeof buf) > 0 && strcmp(buf, "pct\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/open", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/indices", buf, sizeof buf) > 0 &&
               strcmp(buf, "STI:3845.5:+15.5:+0.40\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stocks/watchlist", buf, sizeof buf) > 0 &&
               strcmp(buf, "META:610.50:+8.10:+1.34\n") == 0);
    }

    /* Ten additional touch widgets VFS control, validation and capabilities. */
    {
        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
        assert(tiku_vfs_write("/surface/widgets/pomodoro/mode", "short", 5u) == TIKU_VFS_EPERM);
        assert(tiku_vfs_write("/surface/widgets/media/volume", "80", 2u) == TIKU_VFS_EPERM);
        assert(tiku_vfs_write("/surface/widgets/smarthome/toggle", "1", 1u) == TIKU_VFS_EPERM);
        assert(tiku_vfs_write("/surface/widgets/telemetry/push", "42", 2u) == TIKU_VFS_EPERM);
        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);

        assert(tiku_vfs_write("/surface/widgets/pomodoro/mode", "bad", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/worldclock/format", "48h", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/media/volume", "150", 3u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/sketch/color", "purple", 6u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/counter/active", "9", 1u) == TIKU_VFS_EINVAL);

        assert(tiku_vfs_write("/surface/widgets/pomodoro/mode", "short", 5u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/pomodoro/state", "start", 5u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/pomodoro/completed", "3", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/worldclock/cities", "SGP:+8 NYC:-5", 13u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/timer/set", "1:90:Tea", 8u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/timer/action", "start:1", 7u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stopwatch/state", "start", 5u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/stopwatch/state", "lap", 3u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/todo/items", "[ ] A; [x] B", 12u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/todo/add", "C", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/counter/active", "2", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/counter/value", "7", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/sketch/color", "blue", 4u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/sketch/brush", "thick", 5u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/media/title", "Radio", 5u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/media/volume", "65", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/media/command", "next", 4u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/smarthome/room", "Lab", 3u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/smarthome/climate", "22:50:450", 9u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/telemetry/channel", "custom", 6u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/telemetry/push", "88", 2u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();

        assert(tiku_vfs_read("/surface/widgets/pomodoro/mode", buf, sizeof buf) > 0 && strcmp(buf, "short\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/pomodoro/completed", buf, sizeof buf) > 0 && strcmp(buf, "3\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/worldclock/cities", buf, sizeof buf) > 0 && strcmp(buf, "SGP:+8 NYC:-5\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/timer/slots", buf, sizeof buf) > 0 && strcmp(buf, "1:90:Tea\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/stopwatch/laps", buf, sizeof buf) > 0 && strcmp(buf, "1:00:01.00\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/counter/value", buf, sizeof buf) > 0 && strcmp(buf, "7\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/sketch/color", buf, sizeof buf) > 0 && strcmp(buf, "blue\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/sketch/brush", buf, sizeof buf) > 0 && strcmp(buf, "thick\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/media/volume", buf, sizeof buf) > 0 && strcmp(buf, "65\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/media/command", buf, sizeof buf) > 0 && strcmp(buf, "next\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/smarthome/room", buf, sizeof buf) > 0 && strcmp(buf, "Lab\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/smarthome/climate", buf, sizeof buf) > 0 && strcmp(buf, "22:50:450\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/telemetry/channel", buf, sizeof buf) > 0 && strcmp(buf, "custom\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/telemetry/value", buf, sizeof buf) > 0 && strcmp(buf, "88\n") == 0);
    }

    /* Dengue (Singapore) widget VFS control, validation, snapshot & capabilities. */
    {
        surface_dengue_snapshot_t ds;

        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
        assert(tiku_vfs_write("/surface/widgets/dengue/postal", "560609", 6u) == TIKU_VFS_EPERM);
        assert(tiku_vfs_write("/surface/widgets/dengue/cases_now", "55", 2u) == TIKU_VFS_EPERM);
        tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);

        assert(tiku_vfs_write("/surface/widgets/dengue/postal", "740123", 6u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/dengue/postal", "12345", 5u) == TIKU_VFS_EINVAL);
        assert(tiku_vfs_write("/surface/widgets/dengue/cases_now", "-1", 2u) == TIKU_VFS_EINVAL);

        assert(tiku_vfs_write("/surface/widgets/dengue/open", "1", 1u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/dengue/postal", "560609", 6u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/dengue/cases_now", "64", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/dengue/cases_prev_week", "95", 2u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/dengue/cases_year", "3410", 4u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/dengue/updated", "Upd 14:20", 9u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/widgets/dengue/clusters",
                              "137990:10383740:22:Ang Mo Kio Ave 4", 35u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();

        assert(tiku_vfs_read("/surface/widgets/dengue/open", buf, sizeof buf) > 0 && strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/postal", buf, sizeof buf) > 0 && strcmp(buf, "560609\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/area", buf, sizeof buf) > 0 && strcmp(buf, "Ang Mo Kio\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/nearest_name", buf, sizeof buf) > 0 &&
               strcmp(buf, "Ang Mo Kio Ave 4\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/nearest_dist_m", buf, sizeof buf) > 0 &&
               strcmp(buf, "180\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/nearest_cases", buf, sizeof buf) > 0 &&
               strcmp(buf, "22\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/active_clusters", buf, sizeof buf) > 0 &&
               strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/red_clusters", buf, sizeof buf) > 0 &&
               strcmp(buf, "1\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/cases_now", buf, sizeof buf) > 0 &&
               strcmp(buf, "64\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/cases_prev_week", buf, sizeof buf) > 0 &&
               strcmp(buf, "95\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/cases_year", buf, sizeof buf) > 0 &&
               strcmp(buf, "3410\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/updated", buf, sizeof buf) > 0 &&
               strcmp(buf, "Upd 14:20\n") == 0);

        surface_dengue_seed_default(&ds, "119077");
        assert(surface_ui_apply_dengue_snapshot(&ds) == SURFACE_UI_OK);
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/dengue/postal", buf, sizeof buf) > 0 &&
               strcmp(buf, "119077\n") == 0);
        assert(tiku_vfs_read("/surface/widgets/dengue/cases_year", buf, sizeof buf) > 0 &&
               strcmp(buf, "3337\n") == 0);
        assert(tiku_vfs_write("/surface/widgets/dengue/open", "0", 1u) == TIKU_VFS_OK);
        tiku_trk_builtin_turn_hook();
        assert(tiku_vfs_read("/surface/widgets/dengue/open", buf, sizeof buf) > 0 && strcmp(buf, "0\n") == 0);
    }

    /* Under the capability a Terminal's console capture leaves the shell on
     * the P4X, the desktop's SYS, FS and HW (tests/tikuos/test_console_capture.c),
     * the window list reads, the control node takes a pointer event and a
     * window closes. */
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_SYS | TIKU_VFS_CAP_FS | TIKU_VFS_CAP_HW);
    assert(tiku_vfs_read("/surface/windows/list", buf, sizeof buf) > 0 && strstr(buf, "\tClock\n"));
    assert(tiku_vfs_write("/surface/control", "lift", 4u) == TIKU_VFS_OK);
    assert(tiku_vfs_write("/surface/windows/4/close", "1", 1u) == TIKU_VFS_OK);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_ALL);
    tiku_trk_builtin_turn_hook();
    for (int i = 0; i < mock.win_count; i++) assert(mock.wins[i].id != 4u);

    /* replay= takes six numbers and nothing else; the runtime's answer is
     * the write's: started, busy, or refused. */
    {
        static const unsigned want[6] = {10, 20, 70, 21, 60, 16};
        static const char *const bad[] = {
            "replay=", "replay=10,20,70,21,60", "replay=10,20,70,21,60,", "replay=10,20,70,21,60,16,1",
            "replay=10,20,70,21,60,16,", "replay=10,,70,21,60,16", "replay=10,20,70,21,60,x",
            "replay=10,20,70,21,60,65536", "replay=-1,20,70,21,60,16", "replay 10,20,70,21,60,16" };
        static const char ok[] = "replay=10,20,70,21,60,16";

        assert(tiku_vfs_write("/surface/control", ok, sizeof ok - 1u) == TIKU_VFS_OK);
        assert(!memcmp(replay_args, want, sizeof want));
        memset(replay_args, 0, sizeof replay_args);
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
            assert(tiku_vfs_write("/surface/control", bad[i], strlen(bad[i])) == TIKU_VFS_EINVAL);
            assert(!replay_args[4]);
        }
        replay_answer = -1;
        assert(tiku_vfs_write("/surface/control", ok, sizeof ok - 1u) == TIKU_VFS_EBUSY);
        replay_answer = 0;
        assert(tiku_vfs_write("/surface/control", ok, sizeof ok - 1u) == TIKU_VFS_EINVAL);
        replay_answer = 1;
    }
    /* pinch= takes six numbers as well, and is no replay= of a line. */
    {
        static const unsigned want[6] = {300, 200, 80, 240, 30, 17};
        static const char *const bad[] = {
            "pinch=", "pinch=300,200,80,240,30", "pinch=300,200,80,240,30,17,1", "pinch=300,200,80,240,30,x",
            "pinch 300,200,80,240,30,17", "pinc=300,200,80,240,30,17" };
        static const char ok[] = "pinch=300,200,80,240,30,17";

        assert(!pinched);
        assert(tiku_vfs_write("/surface/control", ok, sizeof ok - 1u) == TIKU_VFS_OK);
        assert(pinched && !memcmp(replay_args, want, sizeof want));
        memset(replay_args, 0, sizeof replay_args);
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
            assert(tiku_vfs_write("/surface/control", bad[i], strlen(bad[i])) == TIKU_VFS_EINVAL);
            assert(!replay_args[4]);
        }
        replay_answer = -1;
        assert(tiku_vfs_write("/surface/control", ok, sizeof ok - 1u) == TIKU_VFS_EBUSY);
        replay_answer = 1;
    }
    /* trace= takes arm and off, and /surface/trace reads the runtime's
     * record.  A start the runtime refuses reads busy. */
    {
        static const char *const bad[] = {"trace=", "trace=on", "trace=armed", "trace=ar", "trace",
                                          "trace=dump", "trace=of", "trace=offs"};

        assert(tiku_vfs_write("/surface/control", "trace=arm", 9u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/control", "trace=off", 9u) == TIKU_VFS_OK);
        assert(!strcmp(trace_verbs, "ao"));
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
            assert(tiku_vfs_write("/surface/control", bad[i], strlen(bad[i])) == TIKU_VFS_EINVAL);
        assert(!strcmp(trace_verbs, "ao"));
        trace_answer = 0;
        assert(tiku_vfs_write("/surface/control", "trace=arm", 9u) == TIKU_VFS_EBUSY);
        assert(tiku_vfs_write("/surface/control", "trace=off", 9u) == TIKU_VFS_EIO);
        assert(!strcmp(trace_verbs, "aoao"));
        trace_answer = 1;
        assert(tiku_vfs_read("/surface/trace", buf, sizeof buf) > 0);
        assert(!strcmp(buf, "schema=1 armed=1 replay=0 count=1 overflow=0 dropped_moves=0 waiting=0\n"
                            "T 1 2 3 4 5 6 7\n"));
        assert(tiku_vfs_write("/surface/trace", "1", 1u) != TIKU_VFS_OK);
    }
    /* capture= takes hold, off and row:N, and /surface/capture reads the
     * runtime's page.  A hold the runtime refuses reads busy. */
    {
        static const char *const bad[] = {"capture=", "capture=held", "capture=hol", "capture=of",
                                          "capture=holx", "capture=holds", "capture=ofx",
                                          "capture=offs", "capture=row:", "capture=row:x",
                                          "capture=row:1,2", "capture=row:65536", "capture=row=3",
                                          "capture=dump"};

        assert(tiku_vfs_write("/surface/control", "capture=hold", 12u) == TIKU_VFS_OK);
        assert(tiku_vfs_write("/surface/control", "capture=off", 11u) == TIKU_VFS_OK);
        assert(!strcmp(capture_verbs, "ho") && capture_row_asked == 99999u);
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
            assert(tiku_vfs_write("/surface/control", bad[i], strlen(bad[i])) == TIKU_VFS_EINVAL);
        assert(!strcmp(capture_verbs, "ho") && capture_row_asked == 99999u);
        assert(tiku_vfs_write("/surface/control", "capture=row:0", 13u) == TIKU_VFS_OK);
        assert(capture_row_asked == 0u);
        assert(tiku_vfs_write("/surface/control", "capture=row:65535", 17u) == TIKU_VFS_OK);
        assert(capture_row_asked == 65535u);
        capture_answer = 0;
        assert(tiku_vfs_write("/surface/control", "capture=hold", 12u) == TIKU_VFS_EBUSY);
        assert(tiku_vfs_write("/surface/control", "capture=off", 11u) == TIKU_VFS_EIO);
        assert(tiku_vfs_write("/surface/control", "capture=row:7", 13u) == TIKU_VFS_EINVAL);
        assert(!strcmp(capture_verbs, "hoho") && capture_row_asked == 7u);
        capture_answer = 1;
        assert(tiku_vfs_read("/surface/capture", buf, sizeof buf) > 0);
        assert(!strcmp(buf, "schema=1 held=1 width=2 height=1 front=0 row=0\nF000 02ffff\n"));
        assert(tiku_vfs_write("/surface/capture", "1", 1u) != TIKU_VFS_OK);
    }

    assert(mock.wakes > 0);
    printf("PASS ui_vfs: full /surface UI tree, widgets, tray, font, mouse, prefs, and manifest\n");
    return 0;
}
