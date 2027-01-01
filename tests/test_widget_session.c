/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_widget_session.c - Widget session tests
 *
 * Saves and restores window placement for bundled widgets and installed widget
 * packages.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_trk_builtin.h"
#include "tiku_trk_package.h"
#include "widget_session.h"
#include "widgets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint32_t radar_id;
static tiku_rect_t forecast_frame;

tiku_rect_t surface_weather_widget_layout_frame(uint32_t id, tiku_rect_t frame)
{
    return radar_id && radar_id == id ? forecast_frame : frame;
}

static int g_checks;
static int g_fails;

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define CHECK(cond) do {                                                 \
    g_checks++;                                                          \
    if (!(cond)) {                                                       \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        g_fails++;                                                       \
    }                                                                    \
} while (0)

/*---------------------------------------------------------------------------*/
/* MOCK PERSISTENT STORE, PACKAGE CATALOG AND SHELL                          */
/*---------------------------------------------------------------------------*/

static char   g_store[2048];
static size_t g_store_len;
static int    g_store_exists;
static int    g_store_writes;

int tiku_posix_open(const char *path, int flags, ...)
{
    (void)flags;
    if (!path || strcmp(path, "/data/ts/widget_session") != 0) return -1;
    if ((flags & 3) == 0 && !g_store_exists) return -1;
    if ((flags & 3) != 0) {
        g_store_len = 0u;
        g_store[0] = '\0';
        g_store_exists = 1;
    }
    return 9;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    size_t take;
    if (fd != 9 || !g_store_exists || g_store_len == 0u) return 0;
    take = g_store_len < n ? g_store_len : n;
    memcpy(buf, g_store, take);
    return (ssize_t)take;
}

ssize_t tiku_posix_write(int fd, const void *buf, size_t n)
{
    if (fd != 9) return -1;
    if (n >= sizeof g_store) n = sizeof g_store - 1u;
    memcpy(g_store, buf, n);
    g_store[n] = '\0';
    g_store_len = n;
    g_store_exists = 1;
    g_store_writes++;
    return (ssize_t)n;
}

int tiku_posix_close(int fd)
{
    return fd == 9 ? 0 : -1;
}

/* Installed .tsp package mocks. */
unsigned tiku_trk_package_generation(void)
{
    return 1u;
}

int tiku_trk_package_manifest(unsigned index, tiku_manifest_t *out)
{
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    if (index == 0u) {
        snprintf(out->id, sizeof out->id, "org.tikuos.widget.dengue");
        snprintf(out->name, sizeof out->name, "Dengue (Singapore)");
        snprintf(out->category, sizeof out->category, "widgets");
        return 1;
    }
    if (index == 1u) {
        snprintf(out->id, sizeof out->id, "org.tikuos.widget.pomodoro");
        snprintf(out->name, sizeof out->name, "Pomodoro");
        snprintf(out->category, sizeof out->category, "widgets");
        return 1;
    }
    if (index == 2u) {
        snprintf(out->id, sizeof out->id, "org.tikuos.edit");
        snprintf(out->name, sizeof out->name, "Editor");
        snprintf(out->category, sizeof out->category, "applications");
        return 1;
    }
    return 0;
}

int surface_package_resource_read(const char *id, const char *name,
                                  void *out, size_t capacity, size_t *size)
{
    static const char dengue_prefs[] =
        "title=Dengue (SG)\nicon=app_sensors\ndesc=Nearest SG cluster\n";
    if (!id || !name || !out || !size) return -1;
    if (strcmp(id, "org.tikuos.widget.dengue") == 0 &&
        strcmp(name, "widget.prefs") == 0) {
        size_t n = strlen(dengue_prefs);
        if (n > capacity) n = capacity;
        memcpy(out, dengue_prefs, n);
        *size = n;
        return 0;
    }
    return -1;
}

static int g_notes_open;
void surface_notes_status(int *open, int *count)
{
    if (open) *open = g_notes_open;
    if (count) *count = g_notes_open ? 1 : 0;
}

/* Mock desktop shell snapshot & window table. */
static tiku_trk_builtin_shell_snapshot_t g_shell;
static uint32_t g_next_wid = 100u;
static char g_launched[16][64];
static int  g_launch_count;
static int  g_move_count;
static int  g_screen_count;     /**< Changes of a widget's screen */
static int  g_show_count;       /**< Requests to show a screen */
static int  g_home_count;       /**< Changes of an expanded widget's place */
static int  g_pending_dengue_turns;
static int  g_pending_pomo_turns;

static tiku_trk_builtin_win_t *add_win(const char *title, int x, int y,
                                       int w, int h, int resizable)
{
    tiku_trk_builtin_win_t *win;
    if (g_shell.win_count >= TIKU_WINDOW_MAX) return NULL;
    win = &g_shell.wins[g_shell.win_count++];
    memset(win, 0, sizeof *win);
    win->id = g_next_wid++;
    win->frame = (tiku_rect_t){ x, y, w, h };
    win->resizable = (uint8_t)resizable;
    win->widget = 1u;
    snprintf(win->title, sizeof win->title, "%s", title);
    return win;
}

static tiku_trk_builtin_win_t *find_win(const char *title)
{
    for (int i = 0; i < g_shell.win_count; i++) {
        if (strcmp(g_shell.wins[i].title, title) == 0) return &g_shell.wins[i];
    }
    return NULL;
}

int tiku_trk_builtin_shell_launch(const char *id)
{
    if (!id || g_launch_count >= 16) return 0;
    snprintf(g_launched[g_launch_count++], 64, "%s", id);
    if (strcmp(id, "weather") == 0) {
        add_win("Weather", 714, 180, 296, 262, 0);
        return 1;
    }
    if (strcmp(id, "news-widget") == 0) {
        add_win("News", 40, 60, 362, 536, 0);
        return 1;
    }
    if (strcmp(id, "radio-widget") == 0) {
        add_win("Radio", 40, 60, 332, 228, 0);
        return 1;
    }
    if (strcmp(id, "clock") == 0) {
        add_win("Clock", 772, 20, 238, 156, 0);
        return 1;
    }
    if (strcmp(id, "notes") == 0) {
        g_notes_open = 1;
        return 1;
    }
    if (strcmp(id, "org.tikuos.widget.dengue") == 0) {
        /* Simulate async .tsp package load completing 2 turns later. */
        g_pending_dengue_turns = 2;
        return 1;
    }
    if (strcmp(id, "org.tikuos.widget.pomodoro") == 0) {
        g_pending_pomo_turns = 1;
        return 1;
    }
    return 0;
}

int tiku_trk_builtin_shell_snapshot(tiku_trk_builtin_shell_snapshot_t *out)
{
    if (!out) return 0;
    *out = g_shell;
    return 1;
}

int tiku_trk_builtin_shell_window_frame(uint32_t id, tiku_rect_t frame)
{
    for (int i = 0; i < g_shell.win_count; i++) {
        if (g_shell.wins[i].id == id) {
            g_shell.wins[i].frame.x = frame.x;
            g_shell.wins[i].frame.y = frame.y;
            if (g_shell.wins[i].resizable) {
                g_shell.wins[i].frame.w = frame.w;
                g_shell.wins[i].frame.h = frame.h;
            }
            g_move_count++;
            return 1;
        }
    }
    return 0;
}

int tiku_trk_builtin_shell_widget_home(uint32_t id, int x, int y)
{
    for (int i = 0; i < g_shell.win_count; i++) {
        if (g_shell.wins[i].id == id && g_shell.wins[i].zoomed) {
            g_shell.wins[i].home.x = x;
            g_shell.wins[i].home.y = y;
            g_home_count++;
            return 1;
        }
    }
    return 0;
}

/** @brief Expand a widget over the others, as its own button does. */
static void expand_win(tiku_trk_builtin_win_t *win)
{
    win->zoomed = 1u;
    win->home = win->frame;
    win->frame = (tiku_rect_t){ 12, 9, 1000, 537 };
}

int tiku_trk_builtin_shell_widget_screen(uint32_t id, int screen)
{
    for (int i = 0; i < g_shell.win_count; i++) {
        if (g_shell.wins[i].id == id) {
            g_screen_count += g_shell.wins[i].screen != screen;
            g_shell.wins[i].screen = (uint8_t)screen;
            return 1;
        }
    }
    return 0;
}

int tiku_trk_builtin_shell_show_widget_screen(int screen)
{
    g_show_count++;
    g_shell.widget_screen = screen;
    return 1;
}

/** @brief Close the widget with this title. */
static void close_win(const char *title)
{
    tiku_trk_builtin_win_t *win = find_win(title);

    if (win != NULL) *win = g_shell.wins[--g_shell.win_count];
}

/** @brief Whether the widgets of a screen are in the middle of its width. */
static int centred(int screen)
{
    int left = 1024, right = 0;

    for (int i = 0; i < g_shell.win_count; i++) {
        tiku_rect_t f = g_shell.wins[i].frame;
        if (g_shell.wins[i].screen != screen) continue;
        if (f.x < left) left = f.x;
        if (f.x + f.w > right) right = f.x + f.w;
    }
    return right > left && left - (1024 - right) <= 1 &&
           (1024 - right) - left <= 1;
}

static void step_turn(int64_t *now, int64_t dt_us)
{
    *now += dt_us;
    if (g_pending_dengue_turns > 0) {
        g_pending_dengue_turns--;
        if (g_pending_dengue_turns == 0) {
            add_win("Dengue (SG)", 50, 50, 274, 252, 0);
        }
    }
    if (g_pending_pomo_turns > 0) {
        g_pending_pomo_turns--;
        if (g_pending_pomo_turns == 0) {
            add_win("Pomodoro", 60, 60, 256, 200, 0);
        }
    }
    surface_widget_session_sync_at(&g_shell, *now);
}

static int rects_overlap(tiku_rect_t a, tiku_rect_t b)
{
    return a.x < b.x + b.w && a.x + a.w > b.x &&
           a.y < b.y + b.h && a.y + a.h > b.y;
}

/** @brief Clear the desktop and leave an empty screen in the given mode. */
static void clear_shell(int widget_mode)
{
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_shell.widget_mode = widget_mode;
}

/** @brief Return the count of widgets on a screen, or -1 for one that is
 *         partly outside the space above the pills. */
static int widgets_on(int screen)
{
    int n = 0;

    for (int i = 0; i < g_shell.win_count; i++) {
        tiku_rect_t f = g_shell.wins[i].frame;
        if (g_shell.wins[i].screen != screen) continue;
        if (f.x < 12 || f.y < 12 || f.x + f.w > 1024 - 12 ||
            f.y + f.h > 600 - 48) {
            return -1;
        }
        n++;
    }
    return n;
}

/** @brief In Widgets mode, compare only the widgets of one screen. */
static int no_widget_overlaps(void)
{
    for (int i = 0; i < g_shell.win_count; i++) {
        if (strcmp(g_shell.wins[i].title, "TikuNews") == 0) continue;
        for (int j = i + 1; j < g_shell.win_count; j++) {
            if (strcmp(g_shell.wins[j].title, "TikuNews") == 0) continue;
            if (g_shell.widget_mode &&
                g_shell.wins[i].screen != g_shell.wins[j].screen) {
                continue;
            }
            if (rects_overlap(g_shell.wins[i].frame, g_shell.wins[j].frame)) {
                return 0;
            }
        }
    }
    return 1;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    int64_t now = 1000000LL;
    tiku_trk_builtin_win_t *w;

    /* Before a reset the session arranges on entering Widgets mode. */
    CHECK(surface_widget_session_snap_on_enter() == 1);

    /* 1. Virgin boot (no saved file): no launches, no spurious writes. */
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    surface_widget_session_reset();

    step_turn(&now, 20000);
    step_turn(&now, 20000);
    step_turn(&now, 2000000);
    CHECK(g_launch_count == 0);
    CHECK(g_store_writes == 0);

    /* 2. User opens fused + .tsp widgets plus a non-widget app (TikuNews),
     *    drags them continuously, then settles -> single debounced save. */
    add_win("Weather", 680, 42, 296, 262, 0);
    add_win("News", 310, 34, 362, 536, 0);
    add_win("Dengue (SG)", 18, 34, 274, 252, 0);
    add_win("TikuNews", 100, 80, 820, 476, 1); /* non-widget app: must ignore */
    g_notes_open = 1;

    step_turn(&now, 50000);
    CHECK(g_store_writes == 0);

    /* Drag News widget in 5 steps (200ms apart) -> zero writes during drag. */
    w = find_win("News");
    CHECK(w != NULL);
    for (int i = 1; i <= 5; i++) {
        w->frame.x = 310 + i * 8;
        step_turn(&now, 200000);
        CHECK(g_store_writes == 0);
    }

    /* Wait 1.1s after drag settles -> single flash write with final coords. */
    step_turn(&now, 1100000);
    CHECK(g_store_writes == 1);
    CHECK(strstr(g_store, "version=1") != NULL);
    CHECK(strstr(g_store, "widget=weather 680 42 296 262") != NULL);
    CHECK(strstr(g_store, "widget=news-widget 350 34 362 536") != NULL);
    CHECK(strstr(g_store, "widget=org.tikuos.widget.dengue 18 34 274 252") != NULL);
    CHECK(strstr(g_store, "widget=notes 0 0 0 0") != NULL);
    CHECK(strstr(g_store, "TikuNews") == NULL);

    /* Idle desktop produces zero additional writes. */
    step_turn(&now, 5000000);
    CHECK(g_store_writes == 1);

    /* 3. Simulate reboot: clear desktop windows and reset session tracker. */
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_notes_open = 0;
    g_launch_count = 0;
    g_move_count = 0;
    g_pending_dengue_turns = 0;
    g_pending_pomo_turns = 0;
    surface_widget_session_reset();

    /* Boot settle turns + restore turns (including async .tsp Dengue load). */
    for (int i = 0; i < 8; i++) {
        step_turn(&now, 50000);
    }
    CHECK(g_launch_count == 4);
    CHECK(g_notes_open == 1);
    CHECK(g_store_writes == 1); /* restore must not clobber saved file */

    w = find_win("Weather");
    CHECK(w != NULL && w->frame.x == 680 && w->frame.y == 42);
    w = find_win("News");
    CHECK(w != NULL && w->frame.x == 350 && w->frame.y == 34);
    w = find_win("Dengue (SG)");
    CHECK(w != NULL && w->frame.x == 18 && w->frame.y == 34);

    /* Idle after restore must not trigger any write. */
    step_turn(&now, 2000000);
    CHECK(g_store_writes == 1);

    /* 4. Off-screen clamping when rebooting onto a smaller 800x480 screen. */
    snprintf(g_store, sizeof g_store,
             "version=1\nwidget=clock 920 520 238 156\n");
    g_store_len = strlen(g_store);
    g_store_exists = 1;
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 800;
    g_shell.screen_h = 480;
    g_launch_count = 0;
    g_move_count = 0;
    surface_widget_session_reset();

    for (int i = 0; i < 6; i++) {
        step_turn(&now, 50000);
    }
    w = find_win("Clock");
    CHECK(w != NULL);
    CHECK(w->frame.x == 800 - 238);
    CHECK(w->frame.y == 480 - 156);

    /* 5. Closing all widgets saves empty session -> next reboot stays empty. */
    g_shell.win_count = 0;
    g_notes_open = 0;
    step_turn(&now, 50000);
    step_turn(&now, 1200000);
    CHECK(g_store_writes == 2);
    CHECK(strcmp(g_store, "version=1\nauto_snap=0\nsnap_on_release=1\n"
                          "snap_on_enter=1\non_desktop=0\n") == 0);

    g_launch_count = 0;
    surface_widget_session_reset();
    for (int i = 0; i < 6; i++) {
        step_turn(&now, 50000);
    }
    CHECK(g_launch_count == 0);

    /* 6. Best-placement 2D snap in Widget Mode (1024x600): 5 overlapping
     *    heterogeneous widgets pack with zero overlap above lower-left pills. */
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_shell.widget_mode = 1;
    add_win("News",        10, 10, 352, 502, 0);
    add_win("Dengue (SG)", 20, 20, 296, 282, 0);
    add_win("Weather",     30, 30, 288, 236, 0);
    add_win("Stocks",      40, 40, 320, 218, 0);
    add_win("Clock",       50, 50, 200, 216, 0);
    CHECK(!no_widget_overlaps());
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps());
    for (int i = 0; i < g_shell.win_count; i++) {
        tiku_rect_t f = g_shell.wins[i].frame;
        CHECK(f.x >= 12 && f.x + f.w <= 1024 - 12);
        CHECK(f.y >= 12 && f.y + f.h <= 600 - 48);
    }

    /* 6b. A widget taller than the room above the pills takes the whole
     *     height; the rest keep clear of the Desktop and Snap pills in the
     *     lower-left corner and of the theme pill in the lower-right.  The
     *     last widget's first place by position is under Weather, over
     *     the theme pill; it goes under Clock instead. */
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_shell.widget_mode = 1;
    add_win("News",     10, 10, 300, 560, 0);
    add_win("Stocks",   20, 20, 200, 320, 0);
    add_win("Clock",    30, 30, 100, 302, 0);
    add_win("Weather",  40, 40, 340, 270, 0);
    add_win("Calendar", 50, 50, 300, 260, 0);
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps());
    {
        tiku_rect_t f;

        for (int i = 0; i < g_shell.win_count; i++) {
            int in_band;

            f = g_shell.wins[i].frame;
            in_band = f.y + f.h > 600 - 48;
            CHECK(f.x >= 12 && f.x + f.w <= 1024 - 12 && f.y >= 12 &&
                  f.y + f.h <= 600 - 12);
            CHECK(!(in_band && f.x < 230));
            CHECK(!(in_band && f.x + f.w > 1024 - 136));
        }
        f = find_win("Weather")->frame;
        CHECK(f.x == 654 && f.y == 12);
        f = find_win("Calendar")->frame;
        CHECK(f.x == 542 && f.y == 326 && f.w == 300 && f.h == 260);
    }

    /* 7. Desktop Mode snap with right-docked Deskbar (168px) + Global Menu Bar,
     *    where the Desktop shows widgets: all of them clear Deskbar and top
     *    bar with zero overlap. */
    surface_widget_session_set_on_desktop(1);
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_shell.widget_mode = 0;
    g_shell.global_menubar = 1;
    g_shell.deskbar_frame = (tiku_rect_t){ 1024 - 168, 26, 168, 360 };
    add_win("News",    900, 10, 352, 502, 0);
    add_win("Weather", 900, 10, 288, 236, 0);
    add_win("Clock",   900, 10, 200, 216, 0);
    CHECK(surface_widget_session_snap(&g_shell) == 1);
    CHECK(no_widget_overlaps());
    for (int i = 0; i < g_shell.win_count; i++) {
        tiku_rect_t f = g_shell.wins[i].frame;
        CHECK(f.x >= 12 && f.x + f.w <= 1024 - 168 - 12);
        CHECK(f.y >= 36 && f.y + f.h <= 600 - 12);
    }

    /* 7b. The Deskbar's edge is its dock's.  Down a side with no
     *     application row the bar is wider than tall; the widgets go
     *     beside it from the top margin.  Along the top or the bottom they
     *     keep a margin below or above it. */
    for (int dock = 0; dock < 6; dock++) {
        int left = dock == 1 || dock == 3, top = dock == 4, bottom = dock == 5;

        memset(&g_shell, 0, sizeof g_shell);
        g_shell.screen_w = 1024;
        g_shell.screen_h = 600;
        g_shell.deskbar_dock = dock;
        g_shell.deskbar_frame =
            top ? (tiku_rect_t){ 0, 0, 1024, 38 }
            : bottom ? (tiku_rect_t){ 0, 600 - 38, 1024, 38 }
            : (tiku_rect_t){ left ? 0 : 1024 - 134, 0, 134, 95 };
        add_win("News",    900, 10, 352, 480, 0);
        add_win("Weather", 900, 10, 288, 236, 0);
        add_win("Clock",   900, 10, 200, 216, 0);
        CHECK(surface_widget_session_snap(&g_shell) == 1);
        CHECK(no_widget_overlaps());
        for (int i = 0; i < g_shell.win_count; i++) {
            tiku_rect_t f = g_shell.wins[i].frame;

            CHECK(f.x >= (left ? 134 + 12 : 12));
            CHECK(f.x + f.w <= ((top || bottom || left) ? 1024 - 12
                                                        : 1024 - 134 - 12));
            CHECK(f.y >= (top ? 38 + 12 : 12));
            CHECK(f.y + f.h <= 600 - 48);
        }
    }

    /* 8. Auto-Snap toggle persists across reboots and auto-snaps on widget
     *    resize or overlapping drag drop. */
    g_store_exists = 0;
    g_store[0] = '\0';
    g_store_writes = 0;
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_shell.deskbar_frame = (tiku_rect_t){ 1024 - 168, 0, 168, 320 };
    surface_widget_session_reset();
    step_turn(&now, 20000);
    step_turn(&now, 20000);
    add_win("Weather", 20, 20, 288, 236, 0);
    add_win("Clock",   30, 30, 200, 216, 0);
    step_turn(&now, 20000);
    CHECK(!no_widget_overlaps());
    surface_widget_session_set_auto_snap(1);
    CHECK(surface_widget_session_auto_snap() == 1);
    CHECK(strstr(g_store, "auto_snap=1") != NULL);
    step_turn(&now, 20000);
    CHECK(no_widget_overlaps());

    /* Opening Radar leaves the saved layout and the other widgets in place. */
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    w = find_win("Weather");
    radar_id = w->id;
    forecast_frame = w->frame;
    int writes = g_store_writes, moves = g_move_count;
    w->frame = (tiku_rect_t){ 12, 24, 429, 516 };
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    CHECK(g_store_writes == writes && g_move_count == moves);
    /* So does moving one of them under it. */
    find_win("Clock")->frame.y += 1;
    w->frame = (tiku_rect_t){ find_win("Clock")->frame.x - 40, 24, 429, 516 };
    CHECK(rects_overlap(w->frame, find_win("Clock")->frame));
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(g_move_count == moves);
    w->frame = forecast_frame;
    radar_id = 0;
    step_turn(&now, 50000);
    CHECK(g_move_count == moves);

    /* Drag Clock onto Weather -> after 350ms settle Auto-Snap separates them. */
    w = find_win("Clock");
    CHECK(w != NULL);
    w->frame.x = find_win("Weather")->frame.x + 10;
    w->frame.y = find_win("Weather")->frame.y + 10;
    step_turn(&now, 50000);
    CHECK(!no_widget_overlaps()); /* still dragging / before settle */
    step_turn(&now, 400000);
    CHECK(no_widget_overlaps());

    /* In Widgets mode beside a widget taller than the room above the
     * pills, a widget let go over the theme pill's corner is moved off it;
     * one let go beside the corner stays. */
    g_shell.widget_mode = 1;
    find_win("Weather")->frame.h = 560;
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    w = find_win("Clock");
    w->frame.x = 1024 - 136 - w->frame.w;
    w->frame.y = 600 - 12 - w->frame.h;
    CHECK(no_widget_overlaps());
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(w->frame.x == 1024 - 136 - w->frame.w &&
          w->frame.y == 600 - 12 - w->frame.h);
    w->frame.x += 1;
    CHECK(no_widget_overlaps());
    step_turn(&now, 50000);
    CHECK(w->frame.y == 600 - 12 - w->frame.h);
    step_turn(&now, 400000);
    CHECK(no_widget_overlaps());
    CHECK(w->frame.y + w->frame.h <= 600 - 48 ||
          w->frame.x + w->frame.w <= 1024 - 136);
    g_shell.widget_mode = 0;
    find_win("Weather")->frame.h = 236;
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(no_widget_overlaps());

    /* Reboot preserves auto_snap=1. */
    surface_widget_session_reset();
    CHECK(surface_widget_session_auto_snap() == 0);
    for (int i = 0; i < 6; i++) {
        step_turn(&now, 50000);
    }
    CHECK(surface_widget_session_auto_snap() == 1);

    /* Alignment can be disabled without rearranging the layout. */
    CHECK(tiku_trk_builtin_widget_snap_on_release() == 1);
    surface_widget_session_set_snap_on_release(0);
    CHECK(!tiku_trk_builtin_widget_snap_on_release());
    CHECK(surface_widget_session_auto_snap());
    CHECK(strstr(g_store, "snap_on_release=0\n") != NULL);
    surface_widget_session_reset();
    for (int i = 0; i < 6; i++) step_turn(&now, 50000);
    CHECK(!tiku_trk_builtin_widget_snap_on_release());
    CHECK(surface_widget_session_auto_snap());
    surface_widget_session_set_auto_snap(0);
    CHECK(!tiku_trk_builtin_widget_snap_on_release());
    CHECK(!surface_widget_session_auto_snap());
    w = find_win("Clock");
    CHECK(w != NULL);
    w->frame.x = find_win("Weather")->frame.x;
    w->frame.y = find_win("Weather")->frame.y;
    step_turn(&now, 50000);
    surface_widget_session_set_snap_on_release(1);
    step_turn(&now, 400000);
    CHECK(!no_widget_overlaps());
    CHECK(!surface_widget_session_auto_snap());
    CHECK(tiku_trk_builtin_arrange_widgets());
    CHECK(no_widget_overlaps());

    /* A saved layout from before the release preference keeps its defaults. */
    strcpy(g_store, "version=1\nauto_snap=1\n");
    surface_widget_session_reset();
    step_turn(&now, 20000);
    step_turn(&now, 20000);
    CHECK(surface_widget_session_auto_snap());
    CHECK(tiku_trk_builtin_widget_snap_on_release());

    /* 9. Entering Widgets mode arranges the open widgets once, with
     *    Auto-Snap off; the preference for it is on in a new session. */
    g_store_exists = 0;
    g_store[0] = '\0';
    g_store_len = 0u;
    g_store_writes = 0;
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_notes_open = 0;
    surface_widget_session_reset();
    step_turn(&now, 20000);
    step_turn(&now, 20000);
    CHECK(surface_widget_session_snap_on_enter() == 1);
    CHECK(!surface_widget_session_auto_snap());
    add_win("Weather", 20, 20, 288, 236, 0);
    add_win("Clock",   30, 30, 200, 216, 0);
    add_win("TikuNews", 100, 80, 820, 476, 1);
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(!no_widget_overlaps());
    CHECK(strstr(g_store, "widget=weather 20 20 288 236") != NULL);
    CHECK(strstr(g_store, "snap_on_enter=1\n") != NULL);
    moves = g_move_count;
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    CHECK(no_widget_overlaps());
    CHECK(g_move_count > moves);
    for (int i = 0; i < 2; i++) {
        tiku_rect_t f = g_shell.wins[i].frame;
        CHECK(f.x >= 12 && f.x + f.w <= 1024 - 12);
        CHECK(f.y >= 12 && f.y + f.h <= 600 - 48);
    }
    w = find_win("TikuNews");
    CHECK(w->frame.x == 100 && w->frame.y == 80);
    writes = g_store_writes;
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(g_store_writes == writes + 1);
    CHECK(strstr(g_store, "widget=weather 20 20 288 236") == NULL);
    {
        char line[96];
        w = find_win("Weather");
        snprintf(line, sizeof line, "widget=weather %d %d 288 236 0\n", w->frame.x,
                 w->frame.y);
        CHECK(strstr(g_store, line) != NULL);
    }

    /* Inside Widgets mode a widget dropped on another stays there, and
     * leaving the mode moves nothing. */
    moves = g_move_count;
    w = find_win("Clock");
    w->frame.x = find_win("Weather")->frame.x + 10;
    w->frame.y = find_win("Weather")->frame.y + 10;
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    step_turn(&now, 1500000);
    CHECK(!no_widget_overlaps());
    g_shell.widget_mode = 0;
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(!no_widget_overlaps() && g_move_count == moves);

    /* Entering again arranges again. */
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    CHECK(no_widget_overlaps() && g_move_count > moves);
    step_turn(&now, 20000);
    step_turn(&now, 1500000);

    /* Turned off, the preference is saved without a move, and entering
     * Widgets mode leaves the widgets where they are. */
    g_shell.widget_mode = 0;
    step_turn(&now, 50000);
    moves = g_move_count;
    writes = g_store_writes;
    surface_widget_session_set_snap_on_enter(0);
    CHECK(!surface_widget_session_snap_on_enter());
    CHECK(g_store_writes == writes + 1 && g_move_count == moves);
    CHECK(strstr(g_store, "snap_on_enter=0\n") != NULL);
    surface_widget_session_set_snap_on_enter(0);
    CHECK(g_store_writes == writes + 1);
    w = find_win("Clock");
    w->frame.x = find_win("Weather")->frame.x + 10;
    w->frame.y = find_win("Weather")->frame.y + 10;
    step_turn(&now, 50000);
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    step_turn(&now, 400000);
    step_turn(&now, 1500000);
    CHECK(!no_widget_overlaps() && g_move_count == moves);
    CHECK(tiku_trk_builtin_widget_snap_on_release());

    /* The preference survives a restart, which restores the saved places
     * in Widgets mode without arranging them. */
    surface_widget_session_reset();
    CHECK(surface_widget_session_snap_on_enter() == 1);
    for (int i = 0; i < 6; i++) step_turn(&now, 50000);
    CHECK(!surface_widget_session_snap_on_enter());
    surface_widget_session_set_snap_on_enter(1);
    CHECK(strstr(g_store, "snap_on_enter=1\n") != NULL);
    CHECK(!no_widget_overlaps());
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    g_shell.widget_mode = 1;
    g_launch_count = 0;
    surface_widget_session_reset();
    for (int i = 0; i < 8; i++) step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(g_launch_count == 2 && surface_widget_session_snap_on_enter());
    CHECK(find_win("Weather") != NULL && find_win("Clock") != NULL);
    CHECK(!no_widget_overlaps());

    /* With no widget open, entering moves and saves nothing, and a widget
     * opened inside the mode stays where it opens. */
    g_shell.widget_mode = 0;
    g_shell.win_count = 0;
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    moves = g_move_count;
    writes = g_store_writes;
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    CHECK(g_move_count == moves && g_store_writes == writes);
    add_win("Weather", 20, 20, 288, 236, 0);
    add_win("Clock",   30, 30, 200, 216, 0);
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(!no_widget_overlaps() && g_move_count == moves);

    /* A layout saved before the preference existed has it on and keeps its
     * other two. */
    surface_widget_session_set_snap_on_enter(0);
    strcpy(g_store, "version=1\nauto_snap=0\nsnap_on_release=0\n"
                    "widget=weather 20 20 288 236\nwidget=clock 30 30 200 216\n");
    g_store_len = strlen(g_store);
    memset(&g_shell, 0, sizeof g_shell);
    g_shell.screen_w = 1024;
    g_shell.screen_h = 600;
    surface_widget_session_reset();
    for (int i = 0; i < 8; i++) step_turn(&now, 50000);
    CHECK(surface_widget_session_snap_on_enter());
    CHECK(!surface_widget_session_auto_snap());
    CHECK(!tiku_trk_builtin_widget_snap_on_release());
    CHECK(!no_widget_overlaps());
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    CHECK(no_widget_overlaps());

    /* Auto-Snap arranges on entering whatever this preference says: the
     * widgets leave the places they had under the menu bar on a Desktop
     * that shows them. */
    surface_widget_session_set_on_desktop(1);
    g_shell.widget_mode = 0;
    g_shell.global_menubar = 1;
    step_turn(&now, 50000);
    surface_widget_session_set_snap_on_enter(0);
    surface_widget_session_set_auto_snap(1);
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(no_widget_overlaps());
    moves = g_move_count;
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    CHECK(g_move_count > moves && no_widget_overlaps());
    CHECK(!surface_widget_session_snap_on_enter());

    /* 10. In Widgets mode the widgets that do not fit above the pills get
     *     another screen.  The tallest are on the first. */
    clear_shell(1);
    surface_widget_session_reset();
    add_win("Clock",       10, 10, 238, 156, 0);
    add_win("Weather",     20, 20, 296, 262, 0);
    add_win("Dengue (SG)", 30, 30, 592, 384, 0);
    add_win("News",        40, 40, 362, 536, 0);
    add_win("Pomodoro",    50, 50, 592, 384, 0);
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps());
    CHECK(widgets_on(0) == 2 && widgets_on(1) == 3 && widgets_on(2) == 0);
    CHECK(find_win("News")->screen == 0 && find_win("Dengue (SG)")->screen == 0);
    CHECK(find_win("Pomodoro")->screen == 1 && find_win("Weather")->screen == 1);
    /* Each screen's block is in the middle. */
    CHECK(find_win("News")->frame.x == 1024 - find_win("Dengue (SG)")->frame.x -
                                           592);
    CHECK(find_win("Pomodoro")->frame.x ==
          1024 - find_win("Weather")->frame.x - 296);

    /* Arranging again changes nothing, two widgets of one size included. */
    moves = g_move_count;
    g_screen_count = 0;
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(g_move_count == moves && g_screen_count == 0 && g_show_count == 0);

    /* With one of them closed there is room for Weather on the first screen.
     * It keeps the second, and moves when Widgets mode is entered. */
    close_win("News");
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps() && centred(0) && centred(1));
    CHECK(find_win("Dengue (SG)")->screen == 0 && find_win("Weather")->screen == 1);
    CHECK(widgets_on(0) == 1 && widgets_on(1) == 3);
    for (int automatic = 0; automatic < 2; automatic++) {
        g_store_exists = 0;
        g_store_len = 0u;
        g_shell.widget_mode = 0;
        surface_widget_session_reset();
        for (int i = 0; i < 8; i++) step_turn(&now, 50000);
        surface_widget_session_set_snap_on_enter(!automatic);
        surface_widget_session_set_auto_snap(automatic);
        step_turn(&now, 50000);
        find_win("Weather")->screen = 1;
        g_shell.widget_mode = 1;
        step_turn(&now, 20000);
        CHECK(no_widget_overlaps() && centred(0) && centred(1));
        CHECK(find_win("Dengue (SG)")->screen == 0);
        CHECK(find_win("Weather")->screen == 0);
        CHECK(find_win("Pomodoro")->screen == 1 && widgets_on(2) == 0);
    }

    /* On a Desktop that shows them, which has one screen, the last ones
     * overlap and keep the screen they have in Widgets mode. */
    surface_widget_session_set_auto_snap(0);
    surface_widget_session_set_on_desktop(1);
    g_shell.widget_mode = 0;
    g_screen_count = 0;
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(g_screen_count == 0 && !no_widget_overlaps());

    /* There a widget larger than the space lies under the others, which do
     * not overlap each other. */
    clear_shell(0);
    add_win("News",    40, 40, 1010, 560, 0);
    add_win("Weather", 50, 50, 288, 236, 0);
    add_win("Clock",   60, 60, 200, 216, 0);
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(find_win("News")->frame.x == 12 && find_win("News")->frame.y == 12);
    CHECK(!rects_overlap(find_win("Weather")->frame, find_win("Clock")->frame));
    surface_widget_session_set_on_desktop(0);

    /* Snap on the second screen lines its widgets up at the sizes they are
     * shown in: Weather's radar beside Dengue, where the forecast was. */
    clear_shell(1);
    add_win("News",        24, 17, 362, 525, 0);
    add_win("Pomodoro",    398, 17, 602, 419, 0);
    add_win("Weather",     210, 56, 286, 344, 0)->screen = 1;
    add_win("Dengue (SG)", 508, 56, 306, 317, 0)->screen = 1;
    g_shell.widget_screen = 1;
    w = find_win("Weather");
    radar_id = w->id;
    forecast_frame = w->frame;
    w->frame.w = 429;
    w->frame.h = 516;
    CHECK(!no_widget_overlaps());
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps() && centred(0) && centred(1));
    CHECK(widgets_on(0) == 2 && widgets_on(1) == 2);
    CHECK(g_shell.widget_screen == 1);
    radar_id = 0;

    /* A widget too tall for the room above the pills leaves the other
     * screen's in the middle. */
    find_win("News")->frame.h = 560;
    find_win("Weather")->frame = (tiku_rect_t){ 40, 90, 286, 344 };
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps() && centred(1) && widgets_on(1) == 2);
    CHECK(find_win("Weather")->screen == 1);

    /* An expanded widget stays as it is while the others are lined up, and
     * its place to go back to is lined up with them on their one screen. */
    clear_shell(1);
    add_win("News",    10, 10, 362, 500, 0);
    add_win("Weather", 20, 20, 286, 344, 0);
    add_win("Clock",   30, 30, 238, 156, 0);
    w = find_win("News");
    expand_win(w);
    g_home_count = 0;
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(w->frame.x == 12 && w->frame.y == 9 && w->frame.w == 1000);
    CHECK(g_home_count == 1 && w->home.w == 362 && w->home.h == 500);
    w->frame = w->home;
    w->zoomed = 0u;
    CHECK(no_widget_overlaps() && centred(0) && widgets_on(0) == 3);

    /* The saved layout has its place too, whether it opens or goes back. */
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    writes = g_store_writes;
    moves = g_move_count;
    expand_win(w);
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    CHECK(g_store_writes == writes && g_move_count == moves);
    CHECK(strstr(g_store, "1000") == NULL);
    w->frame = w->home;
    w->zoomed = 0u;
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(g_store_writes == writes && g_move_count == moves);

    /* A widget opened on a screen without room for it goes on to the next,
     * and those of that screen keep their places before it. */
    clear_shell(1);
    add_win("News",        10, 10, 602, 419, 0);
    add_win("Clock",       20, 20, 238, 156, 0);
    add_win("Dengue (SG)", 30, 30, 700, 300, 0);
    add_win("Weather",     40, 40, 280, 300, 0)->screen = 1;
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(no_widget_overlaps() && find_win("Clock")->screen == 0);
    CHECK(find_win("Dengue (SG)")->screen == 1 && widgets_on(1) == 2);
    CHECK(find_win("Weather")->frame.x < find_win("Dengue (SG)")->frame.x);

    /* One that is taller than all of that screen has its own after it. */
    clear_shell(1);
    add_win("News",    10, 10, 900, 419, 0);
    add_win("Clock",   20, 20, 238, 400, 0);
    add_win("Stocks",  30, 30, 800, 300, 0)->screen = 1;
    add_win("Weather", 40, 40, 286, 250, 0)->screen = 2;
    g_shell.widget_screen = 2;
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(find_win("Stocks")->screen == 1 && find_win("Weather")->screen == 2);
    CHECK(find_win("Clock")->screen == 2 && no_widget_overlaps());
    CHECK(g_shell.widget_screen == 2);

    /* A screen that lost its widgets is left out, and the one shown is
     * followed to its new number. */
    close_win("Stocks");
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(find_win("Weather")->screen == 1 && find_win("Clock")->screen == 1);
    CHECK(widgets_on(2) == 0 && g_shell.widget_screen == 1);
    g_shell.widget_mode = 0;
    g_shell.widget_screen = 3;
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(g_shell.widget_screen == 3);

    /* A widget larger than the space has a screen of its own. */
    clear_shell(1);
    add_win("News",    10, 10, 1010, 536, 0);
    add_win("Clock",   20, 20, 238, 156, 0);
    add_win("Weather", 30, 30, 296, 262, 0);
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(find_win("News")->screen == 0 && find_win("News")->frame.x == 12);
    CHECK(widgets_on(1) == 2 && no_widget_overlaps());

    /* Beside a widget taller than the room above the pills, the others keep
     * clear of the screen pill as well once there is a second screen: the
     * pill and its margin end at 230 and 44 more for each screen. */
    for (int second = 0; second < 2; second++) {
        clear_shell(1);
        add_win("News",     10, 10, 440, 560, 0);
        add_win("Weather",  20, 20, 200, 320, 0);
        add_win("Calendar", 30, 30, 180, 260, 0);
        if (second) add_win("Stocks", 40, 40, 900, 300, 0);
        CHECK(tiku_trk_builtin_arrange_widgets() == 1);
        CHECK(no_widget_overlaps());
        CHECK(find_win("News")->frame.x == (second ? 318 : 230));
        CHECK(!second || find_win("Stocks")->screen == 1);
    }

    /* Auto-Snap leaves widgets at one place of two screens alone, and moves
     * one that is dropped on another of its screen. */
    clear_shell(1);
    g_store_exists = 0;
    g_store_len = 0u;
    surface_widget_session_reset();
    step_turn(&now, 20000);
    step_turn(&now, 20000);
    add_win("News",        10, 10, 592, 384, 0);
    add_win("Dengue (SG)", 20, 20, 592, 384, 0);
    add_win("Clock",       30, 30, 238, 156, 0);
    surface_widget_session_set_auto_snap(1);
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    CHECK(find_win("Dengue (SG)")->screen == 1 && no_widget_overlaps());
    moves = g_move_count;
    w = find_win("News");
    w->frame.x -= 3;
    CHECK(rects_overlap(w->frame, find_win("Dengue (SG)")->frame));
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(g_move_count == moves);
    find_win("Clock")->frame.x = w->frame.x + 20;
    find_win("Clock")->frame.y = w->frame.y + 20;
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(g_move_count > moves && no_widget_overlaps());

    /* The room above the pills is each screen's own: beside a tall widget of
     * the other screen, one let go lower than that room is moved up. */
    clear_shell(1);
    add_win("News",    10, 10, 440, 560, 0);
    add_win("Weather", 20, 20, 288, 236, 0)->screen = 1;
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    CHECK(find_win("Weather")->screen == 1 && widgets_on(1) == 1);
    find_win("Weather")->frame.x = 500;
    find_win("Weather")->frame.y = 600 - 12 - 236;
    CHECK(widgets_on(1) == -1);
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(widgets_on(1) == 1);

    /* On a Desktop that shows widgets the screens do not keep two apart. */
    clear_shell(0);
    surface_widget_session_set_on_desktop(1);
    add_win("Weather", 20, 20, 288, 236, 0);
    add_win("Clock",   400, 20, 200, 216, 0)->screen = 1;
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    step_turn(&now, 1500000);
    CHECK(no_widget_overlaps());
    find_win("Clock")->frame.x = find_win("Weather")->frame.x + 10;
    find_win("Clock")->frame.y = find_win("Weather")->frame.y + 10;
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    CHECK(no_widget_overlaps() && find_win("Clock")->screen == 1);
    surface_widget_session_set_on_desktop(0);

    /* The screens are saved and restored with the places. */
    clear_shell(1);
    add_win("News",        10, 10, 592, 384, 0);
    add_win("Dengue (SG)", 20, 20, 592, 384, 0);
    add_win("Clock",       30, 30, 238, 156, 0);
    step_turn(&now, 20000);
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(strstr(g_store, " 592 384 1\n") != NULL);
    CHECK(strstr(g_store, " 592 384 0\n") != NULL);
    surface_widget_session_set_auto_snap(0);
    surface_widget_session_set_snap_on_enter(0);
    clear_shell(0);
    surface_widget_session_reset();
    for (int i = 0; i < 8; i++) step_turn(&now, 50000);
    CHECK(find_win("News")->screen == 0 && find_win("Clock")->screen == 0);
    CHECK(find_win("Dengue (SG)")->screen == 1);

    /* A change of the screen alone is saved. */
    step_turn(&now, 1500000);
    writes = g_store_writes;
    find_win("Clock")->screen = 1;
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(g_store_writes == writes + 1);

    /* A layout saved without screens, or with numbers that are none, has
     * each widget on the first. */
    strcpy(g_store, "version=1\nsnap_on_enter=0\nwidget=weather 20 20 296 262\n"
                    "widget=clock 30 30 238 156 99\n"
                    "widget=news-widget 40 40 362 536 -1\n"
                    "widget=radio-widget 50 50 332 228\n");
    g_store_len = strlen(g_store);
    clear_shell(0);
    surface_widget_session_reset();
    for (int i = 0; i < 8; i++) step_turn(&now, 50000);
    CHECK(g_shell.win_count == 4 && find_win("News") != NULL && find_win("Radio") != NULL);
    for (int i = 0; i < g_shell.win_count; i++) {
        CHECK(g_shell.wins[i].screen == 0);
    }

    /* A program's window with a widget's title is no widget: it is not
     * moved, and not saved once the widget is closed. */
    strcpy(g_store, "version=1\nsnap_on_enter=0\nwidget=radio-widget 50 50 332 228\n");
    g_store_len = strlen(g_store);
    clear_shell(0);
    add_win("Radio", 300, 80, 500, 440, 1)->widget = 0u;
    surface_widget_session_reset();
    for (int i = 0; i < 8; i++) step_turn(&now, 50000);
    CHECK(g_shell.win_count == 2 && g_shell.wins[1].frame.x == 50);
    CHECK(surface_widget_session_snap(&g_shell) == 1);
    CHECK(g_shell.wins[0].frame.x == 300 && g_shell.wins[0].frame.y == 80);
    step_turn(&now, 1500000);
    CHECK(strstr(g_store, "widget=radio-widget") != NULL);
    g_shell.win_count = 1;
    step_turn(&now, 50000);
    step_turn(&now, 1500000);
    CHECK(strstr(g_store, "widget=radio-widget") == NULL);

    /* 11. A Desktop that shows no widgets has them laid out for Widgets
     *     mode: over the Deskbar's place, clear of the pills, a screen each
     *     where they do not fit together. */
    g_store_exists = 0;
    g_store_len = 0u;
    clear_shell(0);
    g_shell.global_menubar = 1;
    g_shell.deskbar_frame = (tiku_rect_t){ 1024 - 168, 26, 168, 360 };
    surface_widget_session_reset();
    CHECK(tiku_trk_builtin_widgets_on_desktop() == 0);
    step_turn(&now, 20000);
    step_turn(&now, 20000);
    add_win("News",        10, 10, 592, 384, 0);
    add_win("Dengue (SG)", 20, 20, 592, 384, 0);
    add_win("Clock",       30, 30, 238, 156, 0);
    CHECK(tiku_trk_builtin_arrange_widgets() == 1);
    CHECK(widgets_on(0) == 2 && widgets_on(1) == 1);
    CHECK(centred(0) && centred(1));
    CHECK(g_shell.widget_screen == 0);
    step_turn(&now, 50000);
    step_turn(&now, 1500000);

    /* Entering and leaving Widgets mode then moves nothing, and nor does
     * another place of the Deskbar, Auto-Snap on or off. */
    for (int automatic = 0; automatic < 2; automatic++) {
        surface_widget_session_set_auto_snap(automatic);
        step_turn(&now, 20000);
        step_turn(&now, 1500000);
        moves = g_move_count;
        writes = g_store_writes;
        for (int change = 0; change < 6; change++) {
            if (change == 2) {
                g_shell.deskbar_dock = automatic ? 0 : 4;
                g_shell.deskbar_frame = automatic
                    ? (tiku_rect_t){ 1024 - 168, 26, 168, 360 }
                    : (tiku_rect_t){ 0, 0, 1024, 38 };
            } else {
                g_shell.widget_mode = !g_shell.widget_mode;
            }
            step_turn(&now, 20000);
            step_turn(&now, 400000);
            step_turn(&now, 1500000);
        }
        CHECK(g_shell.widget_mode == 1);
        CHECK(g_move_count == moves && g_store_writes == writes);
        g_shell.widget_mode = 0;
        step_turn(&now, 20000);
    }

    /* With Auto-Snap a widget let go in a free place of Widgets mode has it
     * still when the mode is left, and is arranged on the next entry. */
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    w = find_win("Clock");
    w->frame.y = 12;
    w->frame.x += 3;
    CHECK(no_widget_overlaps() && !centred(0));
    step_turn(&now, 50000);
    step_turn(&now, 400000);
    moves = g_move_count;
    g_shell.widget_mode = 0;
    step_turn(&now, 20000);
    g_shell.deskbar_dock = 4;
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    CHECK(g_move_count == moves && !centred(0));
    g_shell.deskbar_dock = 0;
    g_shell.widget_mode = 1;
    step_turn(&now, 20000);
    CHECK(g_move_count > moves && centred(0));
    g_shell.widget_mode = 0;
    step_turn(&now, 20000);

    /* A widget moved on the Desktop is arranged on the next entry. */
    surface_widget_session_set_auto_snap(0);
    find_win("Clock")->frame.x = find_win("News")->frame.x;
    find_win("Clock")->frame.y = find_win("News")->frame.y;
    find_win("Clock")->screen = find_win("News")->screen;
    step_turn(&now, 20000);
    g_shell.widget_mode = 1;
    CHECK(!no_widget_overlaps());
    step_turn(&now, 20000);
    CHECK(no_widget_overlaps());
    g_shell.widget_mode = 0;
    step_turn(&now, 20000);
    step_turn(&now, 1500000);

    /* Showing them on the Desktop is saved at once and moves nothing; with
     * Auto-Snap they are laid out for the Desktop, and back. */
    moves = g_move_count;
    writes = g_store_writes;
    surface_widget_session_set_on_desktop(1);
    CHECK(tiku_trk_builtin_widgets_on_desktop() == 1);
    CHECK(g_store_writes == writes + 1);
    CHECK(strstr(g_store, "on_desktop=1\n") != NULL);
    surface_widget_session_set_on_desktop(1);
    CHECK(g_store_writes == writes + 1);
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    CHECK(g_move_count == moves);
    surface_widget_session_set_auto_snap(1);
    surface_widget_session_set_on_desktop(0);
    step_turn(&now, 20000);
    step_turn(&now, 1500000);
    CHECK(widgets_on(0) == 2 && widgets_on(1) == 1);
    surface_widget_session_set_on_desktop(1);
    step_turn(&now, 20000);
    for (int i = 0; i < g_shell.win_count; i++) {
        tiku_rect_t f = g_shell.wins[i].frame;
        CHECK(f.y >= 36 && f.x + f.w <= 1024 - 168 - 12);
    }
    step_turn(&now, 1500000);

    /* The setting survives a restart, and a layout without it has none. */
    surface_widget_session_reset();
    CHECK(tiku_trk_builtin_widgets_on_desktop() == 0);
    for (int i = 0; i < 6; i++) step_turn(&now, 50000);
    CHECK(tiku_trk_builtin_widgets_on_desktop() == 1);
    surface_widget_session_set_on_desktop(0);
    CHECK(strstr(g_store, "on_desktop=0\n") != NULL);
    strcpy(g_store, "version=1\nauto_snap=1\n");
    g_store_len = strlen(g_store);
    surface_widget_session_reset();
    for (int i = 0; i < 6; i++) step_turn(&now, 50000);
    CHECK(surface_widget_session_auto_snap());
    CHECK(tiku_trk_builtin_widgets_on_desktop() == 0);

    if (g_fails != 0) {
        fprintf(stderr, "test_widget_session: %d/%d checks failed\n",
                g_fails, g_checks);
        return 1;
    }
    printf("test_widget_session: %d/%d checks passed\n", g_checks, g_checks);
    return 0;
}
