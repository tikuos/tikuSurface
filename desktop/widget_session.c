/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widget_session.c - Widget session storage
 *
 * Records which widgets are open and restores their positions when the desktop
 * session starts.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widget_session.h"
#include "widgets.h"
#if TIKU_SHELL_PACKAGE_HOST
#include "tiku_trk_package.h"
#endif
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

extern int     tiku_posix_open(const char *path, int flags, ...) __attribute__((weak));
extern ssize_t tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int     tiku_posix_close(int fd) __attribute__((weak));
extern void    surface_notes_status(int *open, int *count) __attribute__((weak));
extern int     surface_package_resource_read(const char *id, const char *name,
                                             void *out, size_t capacity,
                                             size_t *size) __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/*
 * The session file holds both built-in and installed widget windows.
 * Movement postpones the write to /data/ts/widget_session. On startup,
 * restored frames are clamped to the current screen bounds.
 */

#define WS_STORE_PATH          "/data/ts/widget_session"
#define WS_CATALOG_MAX         32
#define WS_SESSION_MAX         16
#define WS_FREE_MAX            96
#define WS_BOOT_SETTLE_TURNS   2
#define WS_SAVE_DEBOUNCE_US    1000000LL
#define WS_DRAG_SETTLE_US      350000LL
#define WS_PKG_STAGGER_US      250000LL
#define WS_RESTORE_TIMEOUT_US  5000000LL
#define WS_SNAP_MARGIN         12
#define WS_SNAP_GAP            12
#define WS_WIDGET_PILL_BOTTOM  48
#define WS_GBAR_TOP            36
#define WS_PILL_EXCLUSION_W    230
/* Added for each screen of widgets when there is more than one: the width of
 * a number of the shell's screen pill. */
#define WS_SCREEN_PILL_W       44
#define WS_THEME_PILL_EXCLUSION_W 136
/* The Deskbar's docks along the top and the bottom edge, as the shell's
 * snapshot numbers them; its other docks are down a side edge. */
#define WS_DOCK_TOP            4
#define WS_DOCK_BOTTOM         5

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef enum {
    WS_PHASE_BOOT = 0,
    WS_PHASE_RESTORING,
    WS_PHASE_RESTORE_SETTLE,
    WS_PHASE_TRACKING
} ws_phase_t;

typedef struct {
    char    id[64];
    char    title[48];
    uint8_t is_pkg;   /**< Set for an installed widget package */
} ws_cat_entry_t;

typedef struct {
    char    id[64];
    int     x;
    int     y;
    int     w;
    int     h;
    int     screen;   /**< Screen of Widgets mode that shows it, from 0 */
} ws_item_t;

typedef struct {
    int       count;
    ws_item_t items[WS_SESSION_MAX];
} ws_list_t;

typedef struct {
    ws_item_t item;
    char      title[48];
    uint8_t   is_pkg;     /**< Set for an installed widget package */
    uint8_t   launched;   /**< Launch request sent */
    uint8_t   placed;     /**< Saved window position applied */
} ws_restore_slot_t;

static ws_phase_t        ws_phase;
static int               ws_boot_turns;
static ws_cat_entry_t    ws_cat[WS_CATALOG_MAX];
static int               ws_cat_count;
static int               ws_cat_ready;
#if TIKU_SHELL_PACKAGE_HOST
static unsigned          ws_pkg_gen = ~0u;
#endif

static ws_restore_slot_t ws_restore[WS_SESSION_MAX];
static int               ws_restore_count;
static int64_t           ws_restore_start_us;
static int64_t           ws_last_pkg_launch_us;

static ws_list_t         ws_last_obs;        /**< Most recent window positions */
static ws_list_t         ws_last_saved;      /**< Positions committed to storage */
static int               ws_pending_save;
static int64_t           ws_dirty_since_us;  /**< Start of the current write delay */

static int               ws_auto_snap;
static int               ws_snap_on_release = 1;
static int               ws_snap_on_enter = 1;
static int               ws_on_desktop;      /**< The Desktop shows widgets too */
static int               ws_placement_changed;
static int               ws_arrange_on_enable;
static int               ws_snap_requested;
static int               ws_drag_check_pending;
static int               ws_last_env_valid;
static int               ws_last_widget_mode;
static int               ws_last_deskbar_dock;
static int               ws_last_screen_w;
static int               ws_last_screen_h;

typedef struct {
    uint32_t    win_id;
    tiku_rect_t frame;
    tiku_rect_t dst;
    int         from;     /**< Screen of Widgets mode it is on, from 0 */
    int         screen;   /**< Screen it is given */
    uint8_t     placed;   /**< A free place was found for it */
    uint8_t     expanded; /**< Lies over the others; only its place moves */
} ws_snap_item_t;

typedef struct {
    tiku_rect_t work;     /**< Space for widgets */
    int         corners;  /**< Set when the pills take corners of @ref work */
} ws_area_t;

static tiku_rect_t       ws_free_rects[WS_FREE_MAX];
static ws_snap_item_t    ws_snap_items[WS_SESSION_MAX];
static ws_area_t         ws_areas[WS_SESSION_MAX];  /**< One for each screen */
static tiku_trk_builtin_shell_snapshot_t ws_arrange_snap;

/*---------------------------------------------------------------------------*/
/* TIME AND TEXT                                                             */
/*---------------------------------------------------------------------------*/

/** @brief Return monotonic time in microseconds or zero on a clock error. */
static int64_t ws_mono_now_us(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000L);
}

/** @brief Copy a widget name into a buffer with room for its terminator. */
static void ws_copy_str(char *dst, size_t cap, const char *src)
{
    size_t n;

    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/*---------------------------------------------------------------------------*/
/* WIDGET CATALOG                                                            */
/*---------------------------------------------------------------------------*/

/** @brief Find the catalog index for an application identifier. */
static int ws_cat_find_id(const char *id)
{
    for (int i = 0; i < ws_cat_count; i++) {
        if (strcmp(ws_cat[i].id, id) == 0) return i;
    }
    return -1;
}

/** @brief Look up the widget that owns window @p w; a program's window may
 *         have the same title. */
static int ws_cat_find_window(const tiku_trk_builtin_win_t *w)
{
    for (int i = 0; w->widget && i < ws_cat_count; i++) {
        if (strcmp(ws_cat[i].title, w->title) == 0) return i;
    }
    return -1;
}

/** @brief Register a widget identifier, title and launch method. */
static void ws_cat_add(const char *id, const char *title, uint8_t is_pkg)
{
    if (!id || !id[0] || !title || !title[0]) return;
    if (ws_cat_count >= WS_CATALOG_MAX) return;
    if (ws_cat_find_id(id) >= 0) return;
    ws_copy_str(ws_cat[ws_cat_count].id, sizeof ws_cat[ws_cat_count].id, id);
    ws_copy_str(ws_cat[ws_cat_count].title, sizeof ws_cat[ws_cat_count].title,
                title);
    ws_cat[ws_cat_count].is_pkg = is_pkg;
    ws_cat_count++;
}

#if TIKU_SHELL_PACKAGE_HOST
/** @brief Read the display name supplied by an installed widget. */
static void ws_read_pkg_title(const char *id, char *out, size_t cap)
{
    char buf[512];
    size_t sz = 0u;
    char *line;

    if (!out || cap == 0u) return;
    out[0] = '\0';
    if ((uintptr_t)surface_package_resource_read == 0u) return;
    if (surface_package_resource_read(id, "widget.prefs", buf,
                                      sizeof buf - 1u, &sz) != 0 || sz == 0u) {
        return;
    }
    buf[sz] = '\0';
    line = buf;
    while (*line != '\0') {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\r' || line[len - 1u] == ' ')) {
            line[--len] = '\0';
        }
        if (strncmp(line, "title=", 6u) == 0 && line[6] != '\0') {
            ws_copy_str(out, cap, line + 6);
            return;
        }
        if (!nl) break;
        line = nl + 1;
    }
}
#endif

/** @brief Combine built-in entries with the available widget packages. */
static void ws_refresh_catalog(void)
{
    static const struct {
        const char *id;
        const char *title;
    } builtins[] = {
        { "clock",       "Clock" },
        { "calendar",    "Calendar" },
        { "weather",     "Weather" },
        { "stocks",      "Stocks" },
#if SURFACE_NET_PREFS
        { "web",         "Web Page" },
        { "news-widget", "News" },
#endif
#if SURFACE_RADIO
        { "radio-widget", "Radio" },
#endif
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

#if TIKU_SHELL_PACKAGE_HOST
    unsigned gen = tiku_trk_package_generation();
    if (ws_cat_ready && gen == ws_pkg_gen) return;
    ws_pkg_gen = gen;
#else
    if (ws_cat_ready) return;
#endif

    ws_cat_count = 0;
    for (size_t i = 0u; i < sizeof builtins / sizeof builtins[0]; i++) {
        ws_cat_add(builtins[i].id, builtins[i].title, 0u);
    }

#if TIKU_SHELL_PACKAGE_HOST
    {
        tiku_manifest_t m;
        for (unsigned i = 0u;
             ws_cat_count < WS_CATALOG_MAX && tiku_trk_package_manifest(i, &m);
             i++) {
            char title[48];
            if (strcmp(m.category, "widgets") != 0 || m.id[0] == '\0') continue;
            ws_read_pkg_title(m.id, title, sizeof title);
            if (title[0] == '\0') {
                ws_copy_str(title, sizeof title, m.name);
            }
            ws_cat_add(m.id, title, 1u);
        }
    }
#endif
    ws_cat_ready = 1;
}

/*---------------------------------------------------------------------------*/
/* SESSION SNAPSHOTS                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Check for an existing window with this widget identifier. */
static int ws_list_contains(const ws_list_t *l, const char *id)
{
    for (int i = 0; i < l->count; i++) {
        if (strcmp(l->items[i].id, id) == 0) return 1;
    }
    return 0;
}

/** @brief Compare widget identifiers and frames in list order. */
static int ws_list_equal(const ws_list_t *a, const ws_list_t *b)
{
    if (a->count != b->count) return 0;
    for (int i = 0; i < a->count; i++) {
        if (strcmp(a->items[i].id, b->items[i].id) != 0 ||
            a->items[i].x != b->items[i].x ||
            a->items[i].y != b->items[i].y ||
            a->items[i].w != b->items[i].w ||
            a->items[i].h != b->items[i].h ||
            a->items[i].screen != b->items[i].screen) {
            return 0;
        }
    }
    return 1;
}

/** @brief Return whether a widget is expanded and has a place to go back to. */
static int ws_expanded(const tiku_trk_builtin_win_t *w)
{
    return w->widget && w->zoomed && !w->resizable;
}

/** @brief Keep temporary view changes out of layout and persistence. */
static tiku_rect_t ws_layout_frame(const tiku_trk_builtin_win_t *w)
{
    if (ws_expanded(w)) return w->home;
#if SURFACE_NET_PREFS
    return surface_weather_widget_layout_frame(w->id, w->frame);
#else
    return w->frame;
#endif
}

/** @brief Collect the open widget frames from a shell snapshot. */
static void ws_capture_current(const tiku_trk_builtin_shell_snapshot_t *shell,
                               ws_list_t *out)
{
    int notes_open = 0, notes_count = 0;

    memset(out, 0, sizeof *out);
    if (!shell) return;

    for (int i = 0; i < shell->win_count && out->count < WS_SESSION_MAX; i++) {
        const tiku_trk_builtin_win_t *w = &shell->wins[i];
        int ci;

        if (w->title[0] == '\0') continue;
        ci = ws_cat_find_window(w);
        if (ci < 0) continue;
        if (ws_list_contains(out, ws_cat[ci].id)) continue;

        ws_copy_str(out->items[out->count].id,
                    sizeof out->items[out->count].id, ws_cat[ci].id);
        tiku_rect_t frame = ws_layout_frame(w);
        out->items[out->count].x = frame.x;
        out->items[out->count].y = frame.y;
        out->items[out->count].w = frame.w;
        out->items[out->count].h = frame.h;
        out->items[out->count].screen = w->screen;
        out->count++;
    }

    if ((uintptr_t)surface_notes_status != 0u && out->count < WS_SESSION_MAX) {
        surface_notes_status(&notes_open, &notes_count);
        if (notes_open && !ws_list_contains(out, "notes")) {
            ws_copy_str(out->items[out->count].id,
                        sizeof out->items[out->count].id, "notes");
            out->count++;
        }
    }
}

/*---------------------------------------------------------------------------*/
/* SESSION STORAGE                                                           */
/*---------------------------------------------------------------------------*/

/** @brief Restore the saved widget list and placement preference. */
static int ws_load_store(ws_list_t *out)
{
    char buf[1536];
    ssize_t got;
    int fd;
    int has_ver = 0;
    char *line;

    memset(out, 0, sizeof *out);
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return 0;
    }
    fd = tiku_posix_open(WS_STORE_PATH, O_RDONLY);
    if (fd < 0) return 0;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return 0;
    buf[got] = '\0';

    line = buf;
    while (*line != '\0') {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\r' || line[len - 1u] == ' ')) {
            line[--len] = '\0';
        }
        if (strcmp(line, "version=1") == 0) {
            has_ver = 1;
        } else if (strncmp(line, "auto_snap=", 10u) == 0) {
            ws_auto_snap = (line[10] == '1') ? 1 : 0;
        } else if (strcmp(line, "snap_on_release=0") == 0) {
            ws_snap_on_release = 0;
        } else if (strcmp(line, "snap_on_release=1") == 0) {
            ws_snap_on_release = 1;
        } else if (strcmp(line, "snap_on_enter=0") == 0) {
            /* On unless the layout says off: a layout saved without the
             * line keeps the value the session starts with. */
            ws_snap_on_enter = 0;
        } else if (strcmp(line, "on_desktop=1") == 0) {
            ws_on_desktop = 1;
        } else if (strncmp(line, "widget=", 7u) == 0 &&
                   out->count < WS_SESSION_MAX) {
            char id[64];
            int x = 0, y = 0, w = 0, h = 0, screen = 0;
            /* A layout saved without the screen has each widget on the
             * first. */
            if (sscanf(line + 7, "%63s %d %d %d %d %d", id, &x, &y, &w, &h,
                       &screen) >= 5 &&
                !ws_list_contains(out, id)) {
                ws_copy_str(out->items[out->count].id,
                            sizeof out->items[out->count].id, id);
                out->items[out->count].x = x;
                out->items[out->count].y = y;
                out->items[out->count].w = w;
                out->items[out->count].h = h;
                out->items[out->count].screen =
                    screen > 0 && screen < WS_SESSION_MAX ? screen : 0;
                out->count++;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    return has_ver ? 1 : 0;
}

/** @brief Write window positions and the four widget preferences
 *         together. */
static void ws_save_store(const ws_list_t *list)
{
    char buf[1536];
    size_t pos = 0u;
    int n, fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    n = snprintf(buf, sizeof buf,
                 "version=1\nauto_snap=%d\nsnap_on_release=%d\nsnap_on_enter=%d\n"
                 "on_desktop=%d\n",
                 ws_auto_snap, ws_snap_on_release, ws_snap_on_enter,
                 ws_on_desktop);
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    pos = (size_t)n;
    for (int i = 0; i < list->count; i++) {
        n = snprintf(buf + pos, sizeof buf - pos, "widget=%s %d %d %d %d %d\n",
                     list->items[i].id, list->items[i].x, list->items[i].y,
                     list->items[i].w, list->items[i].h,
                     list->items[i].screen);
        if (n <= 0 || pos + (size_t)n >= sizeof buf) break;
        pos += (size_t)n;
    }
    fd = tiku_posix_open(WS_STORE_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, pos);
    (void)tiku_posix_close(fd);
}

/*---------------------------------------------------------------------------*/
/* WINDOW RESTORATION                                                        */
/*---------------------------------------------------------------------------*/

/** @brief Fit a saved frame within the current desktop bounds. */
static tiku_rect_t ws_clamp_frame(const tiku_trk_builtin_shell_snapshot_t *shell,
                                  const tiku_trk_builtin_win_t *win,
                                  const ws_item_t *saved)
{
    tiku_rect_t dst = win->frame;
    int max_x, max_y;

    dst.x = saved->x;
    dst.y = saved->y;
    if (win->resizable && saved->w >= 120 && saved->h >= 100) {
        dst.w = saved->w;
        dst.h = saved->h;
        if (dst.w > shell->screen_w) dst.w = shell->screen_w;
        if (dst.h > shell->screen_h) dst.h = shell->screen_h;
    }
    max_x = shell->screen_w - dst.w;
    if (max_x < 0) max_x = 0;
    max_y = shell->screen_h - dst.h;
    if (max_y < 0) max_y = 0;
    if (dst.x < 0) dst.x = 0;
    if (dst.x > max_x) dst.x = max_x;
    if (dst.y < 0) dst.y = 0;
    if (dst.y > max_y) dst.y = max_y;
    return dst;
}

/** @brief Find an open widget by its title in the current snapshot. */
static const tiku_trk_builtin_win_t *
ws_find_widget_by_title(const tiku_trk_builtin_shell_snapshot_t *shell,
                        const char *title)
{
    for (int i = 0; i < shell->win_count; i++) {
        if (shell->wins[i].widget && strcmp(shell->wins[i].title, title) == 0) {
            return &shell->wins[i];
        }
    }
    return NULL;
}

/** @brief Prepare a restore slot for each saved window. */
static void ws_begin_boot_restore(const tiku_trk_builtin_shell_snapshot_t *shell,
                                  int64_t now_us)
{
    ws_list_t saved;

    ws_restore_count = 0;
    if (!ws_load_store(&saved) || saved.count <= 0) {
        ws_capture_current(shell, &ws_last_obs);
        ws_last_saved = ws_last_obs;
        ws_pending_save = 0;
        ws_phase = WS_PHASE_TRACKING;
        return;
    }

    for (int i = 0; i < saved.count && ws_restore_count < WS_SESSION_MAX; i++) {
        ws_restore_slot_t *slot = &ws_restore[ws_restore_count];
        memset(slot, 0, sizeof *slot);
        slot->item = saved.items[i];
        if (strcmp(saved.items[i].id, "notes") == 0) {
            ws_copy_str(slot->title, sizeof slot->title, "Sticky Notes");
            slot->is_pkg = 0u;
            ws_restore_count++;
        } else {
            int ci = ws_cat_find_id(saved.items[i].id);
            if (ci >= 0) {
                ws_copy_str(slot->title, sizeof slot->title, ws_cat[ci].title);
                slot->is_pkg = ws_cat[ci].is_pkg;
                ws_restore_count++;
            }
        }
    }

    if (ws_restore_count == 0) {
        ws_capture_current(shell, &ws_last_obs);
        ws_last_saved = ws_last_obs;
        ws_pending_save = 0;
        ws_phase = WS_PHASE_TRACKING;
        return;
    }

    ws_restore_start_us = now_us;
    ws_last_pkg_launch_us = 0;
    ws_phase = WS_PHASE_RESTORING;
}

/** @brief Give a restored window its saved frame and screen. */
static void ws_restore_place(const tiku_trk_builtin_shell_snapshot_t *shell,
                             const tiku_trk_builtin_win_t *w,
                             ws_restore_slot_t *r)
{
    tiku_rect_t dst = ws_clamp_frame(shell, w, &r->item);

    if (dst.x != w->frame.x || dst.y != w->frame.y ||
        dst.w != w->frame.w || dst.h != w->frame.h) {
        (void)tiku_trk_builtin_shell_window_frame(w->id, dst);
    }
    (void)tiku_trk_builtin_shell_widget_screen(w->id, r->item.screen);
    r->placed = 1u;
}

/** @brief Pace package launches and place windows as they appear. */
static void ws_step_restore(const tiku_trk_builtin_shell_snapshot_t *shell,
                            int64_t now_us)
{
    int all_done = 1;
    int pkg_inflight = 0;

    /* First place any launched widget whose window has now appeared. */
    for (int i = 0; i < ws_restore_count; i++) {
        ws_restore_slot_t *r = &ws_restore[i];
        const tiku_trk_builtin_win_t *w;

        if (!r->launched || r->placed) continue;
        w = ws_find_widget_by_title(shell, r->title);
        if (w != NULL) {
            ws_restore_place(shell, w, r);
        } else if (r->is_pkg) {
            pkg_inflight = 1;
        }
    }

    /* Launch remaining saved widgets (staggering .tsp packages gently). */
    for (int i = 0; i < ws_restore_count; i++) {
        ws_restore_slot_t *r = &ws_restore[i];
        const tiku_trk_builtin_win_t *w;

        if (r->launched) {
            if (!r->placed) all_done = 0;
            continue;
        }
        if (r->is_pkg && pkg_inflight && ws_last_pkg_launch_us > 0 &&
            now_us - ws_last_pkg_launch_us < WS_PKG_STAGGER_US) {
            all_done = 0;
            continue;
        }
        (void)tiku_trk_builtin_shell_launch(r->item.id);
        r->launched = 1u;
        if (strcmp(r->item.id, "notes") == 0) {
            r->placed = 1u;
            continue;
        }
        if (r->is_pkg) {
            ws_last_pkg_launch_us = now_us;
            pkg_inflight = 1;
        }
        w = ws_find_widget_by_title(shell, r->title);
        if (w != NULL) {
            ws_restore_place(shell, w, r);
        } else {
            all_done = 0;
        }
    }

    if (all_done || (now_us > 0 && ws_restore_start_us > 0 &&
                     now_us - ws_restore_start_us >= WS_RESTORE_TIMEOUT_US)) {
        ws_phase = WS_PHASE_RESTORE_SETTLE;
    }
}

/*---------------------------------------------------------------------------*/
/* WORK AREA AND PLACEMENT                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Remember the current mode and Deskbar geometry for later checks. */
static void ws_record_env(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    if (!shell) return;
    ws_last_widget_mode = shell->widget_mode != 0;
    ws_last_deskbar_dock = shell->deskbar_dock;
    ws_last_screen_w = shell->screen_w;
    ws_last_screen_h = shell->screen_h;
    ws_last_env_valid = 1;
}

/** @brief Test whether the widgets are laid out for Widgets mode: always,
 *         unless the Desktop shows them too and is up. */
static int ws_alone(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    return shell->widget_mode || !ws_on_desktop;
}

/** @brief Test whether the desktop is in Widgets mode and was outside it at
 *         the last record.  The mode at the start is recorded before the
 *         first test. */
static int ws_entered_widget_mode(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    return shell && shell->widget_mode != 0 && !ws_last_widget_mode;
}

/** @brief Test whether the widgets need a new layout: Widgets mode entered,
 *         or the screen changed, or, with widgets on the Desktop, Widgets
 *         mode left or the Deskbar moved. */
static int ws_env_changed(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    if (!shell || !ws_last_env_valid) return 0;
    return ws_entered_widget_mode(shell) ||
           (ws_on_desktop &&
            ((shell->widget_mode != 0) != ws_last_widget_mode ||
             shell->deskbar_dock != ws_last_deskbar_dock)) ||
           shell->screen_w != ws_last_screen_w ||
           shell->screen_h != ws_last_screen_h;
}

/** @brief Compare widget IDs and sizes independently of position and order. */
static int ws_shape_equal(const ws_list_t *a, const ws_list_t *b)
{
    if (a->count != b->count) return 0;
    for (int i = 0; i < a->count; i++) {
        int found = 0;
        for (int j = 0; j < b->count; j++) {
            if (strcmp(a->items[i].id, b->items[j].id) == 0 &&
                a->items[i].w == b->items[j].w &&
                a->items[i].h == b->items[j].h) {
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

/** @brief Exclude desktop controls from the bounds available for widgets. */
static tiku_rect_t ws_compute_work_area(
    const tiku_trk_builtin_shell_snapshot_t *shell, int max_item_h,
    int *use_pill_excl)
{
    int x0 = WS_SNAP_MARGIN;
    int y0 = WS_SNAP_MARGIN;
    int x1 = shell->screen_w - WS_SNAP_MARGIN;
    int y1 = shell->screen_h - WS_SNAP_MARGIN;

    if (use_pill_excl) *use_pill_excl = 0;
    if (ws_alone(shell)) {
        if (max_item_h <= (shell->screen_h - WS_WIDGET_PILL_BOTTOM) - y0 &&
            shell->screen_h - WS_WIDGET_PILL_BOTTOM < y1) {
            y1 = shell->screen_h - WS_WIDGET_PILL_BOTTOM;
        } else if (use_pill_excl) {
            *use_pill_excl = 1;
        }
    } else {
        tiku_rect_t bf = shell->deskbar_frame;
        if (shell->global_menubar && y0 < WS_GBAR_TOP) {
            y0 = WS_GBAR_TOP;
        }
        if (bf.w > 0 && bf.h > 0) {
            /* The bar's edge is its dock's: down a side with few rows its
             * frame is wider than tall. */
            int side = shell->deskbar_dock != WS_DOCK_TOP &&
                       shell->deskbar_dock != WS_DOCK_BOTTOM;

            if (side && bf.x > shell->screen_w / 2) {
                if (bf.x - WS_SNAP_MARGIN < x1) x1 = bf.x - WS_SNAP_MARGIN;
            } else if (side) {
                if (bf.x + bf.w + WS_SNAP_MARGIN > x0) {
                    x0 = bf.x + bf.w + WS_SNAP_MARGIN;
                }
            } else if (shell->deskbar_dock == WS_DOCK_TOP) {
                if (bf.y + bf.h + WS_SNAP_MARGIN > y0) {
                    y0 = bf.y + bf.h + WS_SNAP_MARGIN;
                }
            } else {
                if (bf.y - WS_SNAP_MARGIN < y1) y1 = bf.y - WS_SNAP_MARGIN;
            }
        }
        /* Keep Desktop-mode widgets above the lower-left Widgets toggle pill. */
        if (max_item_h <= (shell->screen_h - WS_WIDGET_PILL_BOTTOM) - y0 &&
            shell->screen_h - WS_WIDGET_PILL_BOTTOM < y1) {
            y1 = shell->screen_h - WS_WIDGET_PILL_BOTTOM;
        }
    }
    if (x1 < x0 + 64) {
        x0 = WS_SNAP_MARGIN;
        x1 = shell->screen_w - WS_SNAP_MARGIN;
    }
    if (y1 < y0 + 64) {
        y0 = WS_SNAP_MARGIN;
        y1 = shell->screen_h - WS_SNAP_MARGIN;
    }
    return (tiku_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

/** @brief Test for a shared region of positive area. */
static int ws_rects_overlap(tiku_rect_t a, tiku_rect_t b)
{
    return a.x < b.x + b.w && a.x + a.w > b.x &&
           a.y < b.y + b.h && a.y + a.h > b.y;
}

/** @brief Return whether the outer rectangle encloses the inner one. */
static int ws_rect_contains(tiku_rect_t outer, tiku_rect_t inner)
{
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.w <= outer.x + outer.w &&
           inner.y + inner.h <= outer.y + outer.h;
}

/** @brief Discard free rectangles contained within other free rectangles. */
static void ws_free_prune(int *count)
{
    int n = *count;

    for (int i = 0; i < n; i++) {
        if (ws_free_rects[i].w <= 0 || ws_free_rects[i].h <= 0) {
            ws_free_rects[i] = ws_free_rects[--n];
            i--;
            continue;
        }
        for (int j = 0; j < n; j++) {
            if (i == j) continue;
            if (ws_rect_contains(ws_free_rects[j], ws_free_rects[i])) {
                ws_free_rects[i] = ws_free_rects[--n];
                i--;
                break;
            }
        }
    }
    *count = n;
}

/** @brief Remove occupied space from the list of free rectangles. */
static void ws_free_subtract(int *count, tiku_rect_t used)
{
    int n = *count;
    int orig = n;

    for (int i = 0; i < orig; i++) {
        tiku_rect_t r = ws_free_rects[i];
        int rx1, ry1, ux1, uy1;

        if (!ws_rects_overlap(r, used)) continue;
        ws_free_rects[i] = (tiku_rect_t){ 0, 0, 0, 0 };
        rx1 = r.x + r.w;
        ry1 = r.y + r.h;
        ux1 = used.x + used.w;
        uy1 = used.y + used.h;

        if (used.x > r.x && n < WS_FREE_MAX) {
            ws_free_rects[n++] = (tiku_rect_t){ r.x, r.y, used.x - r.x, r.h };
        }
        if (ux1 < rx1 && n < WS_FREE_MAX) {
            ws_free_rects[n++] = (tiku_rect_t){ ux1, r.y, rx1 - ux1, r.h };
        }
        if (used.y > r.y && n < WS_FREE_MAX) {
            ws_free_rects[n++] = (tiku_rect_t){ r.x, r.y, r.w, used.y - r.y };
        }
        if (uy1 < ry1 && n < WS_FREE_MAX) {
            ws_free_rects[n++] = (tiku_rect_t){ r.x, uy1, r.w, ry1 - uy1 };
        }
    }
    *count = n;
    ws_free_prune(count);
}

/** @brief Collect the windows eligible for automatic placement.
 *  @param shown Use the size a widget is shown in, which Weather's radar
 *               enlarges, and not the size its saved layout has. An expanded
 *               widget lies over the others and has the latter in both */
static int ws_collect_snap_items(const tiku_trk_builtin_shell_snapshot_t *shell,
                                 int shown)
{
    int count = 0;

    for (int i = 0; i < shell->win_count && count < WS_SESSION_MAX; i++) {
        const tiku_trk_builtin_win_t *w = &shell->wins[i];
        if (w->minimized || w->title[0] == '\0' ||
            w->frame.w <= 0 || w->frame.h <= 0) {
            continue;
        }
        if (ws_cat_find_window(w) < 0) continue;
        ws_snap_items[count].win_id = w->id;
        ws_snap_items[count].expanded = (uint8_t)ws_expanded(w);
        ws_snap_items[count].frame = shown && !ws_expanded(w)
                                         ? w->frame : ws_layout_frame(w);
        ws_snap_items[count].dst = ws_snap_items[count].frame;
        /* The Desktop shows the widgets of every screen together. */
        ws_snap_items[count].from = ws_alone(shell) ? w->screen : 0;
        ws_snap_items[count].screen = ws_snap_items[count].from;
        ws_snap_items[count].placed = 0u;
        count++;
    }
    return count;
}

/** @brief The lower-right corner the theme pill takes, with its margins. */
static tiku_rect_t ws_theme_pill_area(
    const tiku_trk_builtin_shell_snapshot_t *shell)
{
    return (tiku_rect_t){ shell->screen_w - WS_THEME_PILL_EXCLUSION_W,
                          shell->screen_h - WS_WIDGET_PILL_BOTTOM,
                          WS_THEME_PILL_EXCLUSION_W, WS_WIDGET_PILL_BOTTOM };
}

/** @brief Return how many screens the collected widgets are on. */
static int ws_screen_count(int n)
{
    int last = 0;

    for (int i = 0; i < n; i++) {
        if (ws_snap_items[i].screen > last) last = ws_snap_items[i].screen;
    }
    return last + 1;
}

/** @brief The lower-left corner that the pills take with @p screens screens
 *         of widgets. */
static tiku_rect_t ws_mode_pill_area(
    const tiku_trk_builtin_shell_snapshot_t *shell, int screens)
{
    int w = WS_PILL_EXCLUSION_W;

    if (screens > 1) w += screens * WS_SCREEN_PILL_W;
    return (tiku_rect_t){ 0, shell->screen_h - WS_WIDGET_PILL_BOTTOM, w,
                          WS_WIDGET_PILL_BOTTOM };
}

/** @brief Test for overlapping windows on one screen or frames outside its
 *         work area. */
static int ws_has_overlap_or_oob(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    int n = ws_collect_snap_items(shell, 0);

    for (int i = 0; i < n; i++) {
        tiku_rect_t a = ws_snap_items[i].frame, work;
        int max_h = 0, corners = 0;

        for (int j = 0; j < n; j++) {
            if (ws_snap_items[j].screen != ws_snap_items[i].screen) continue;
            if (ws_snap_items[j].frame.h > max_h) {
                max_h = ws_snap_items[j].frame.h;
            }
            if (j > i && ws_rects_overlap(a, ws_snap_items[j].frame)) return 1;
        }
        work = ws_compute_work_area(shell, max_h, &corners);
        if (a.x < work.x - 4 || a.y < work.y - 4 ||
            a.x + a.w > work.x + work.w + 4 ||
            a.y + a.h > work.y + work.h + 4) {
            return 1;
        }
        if (corners &&
            (ws_rects_overlap(a, ws_mode_pill_area(shell,
                                                   ws_screen_count(n))) ||
             ws_rects_overlap(a, ws_theme_pill_area(shell)))) {
            return 1;
        }
    }
    return 0;
}

/** @brief Test whether widget @p b is arranged before widget @p a: the
 *         taller first, then the wider, then by screen, column and row. */
static int ws_snap_before(const ws_snap_item_t *b, const ws_snap_item_t *a)
{
    if (b->frame.h != a->frame.h) return b->frame.h > a->frame.h;
    if (b->frame.w != a->frame.w) return b->frame.w > a->frame.w;
    if (b->from != a->from) return b->from < a->from;
    if (b->frame.x != a->frame.x) return b->frame.x < a->frame.x;
    return b->frame.y < a->frame.y;
}

/** @brief Give a widget the free place nearest the top left of @p work.
 *  @return nonzero if it fits */
static int ws_place(ws_snap_item_t *item, tiku_rect_t work, int *free_n)
{
    int iw = item->frame.w;
    int ih = item->frame.h;
    int best = -1;
    int best_score = 0;

    for (int f = 0; f < *free_n; f++) {
        tiku_rect_t r = ws_free_rects[f];
        int score;

        if (r.w < iw + WS_SNAP_GAP || r.h < ih + WS_SNAP_GAP) continue;
        if (r.x + iw > work.x + work.w || r.y + ih > work.y + work.h) continue;
        score = (r.y - work.y) * 4 + (r.x - work.x);
        if (best < 0 || score < best_score) {
            best = f;
            best_score = score;
        }
    }
    if (best < 0) return 0;
    item->dst = (tiku_rect_t){ ws_free_rects[best].x, ws_free_rects[best].y,
                               iw, ih };
    ws_free_subtract(free_n, (tiku_rect_t){
        item->dst.x, item->dst.y, iw + WS_SNAP_GAP, ih + WS_SNAP_GAP
    });
    return 1;
}

/**
 * @brief Fill screen @p screen with the widgets that fit on it.
 *
 * The widgets that are on screen @p own come first, then those that did not
 * fit on the screens before it. The first one sets the space there is for the
 * others, and in a layout for Widgets mode it has a place even when it is
 * larger than that space.
 *
 * @param own   Screen the widgets are on, or -1 to take those of any screen
 * @param pills Screens the screen pill has a number for
 * @return How many widgets were placed
 */
static int ws_fill(const tiku_trk_builtin_shell_snapshot_t *shell, int n,
                   int screen, int own, int pills)
{
    ws_area_t *area = &ws_areas[screen];
    int free_n = 0, started = 0, placed = 0;

    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            ws_snap_item_t *item = &ws_snap_items[i];

            if (item->placed || (own >= 0 && item->from > own)) continue;
            if ((own < 0 || item->from == own) != (pass == 0)) continue;
            if (!started) {
                area->work = ws_compute_work_area(shell, item->frame.h,
                                                  &area->corners);
                ws_free_rects[0] = (tiku_rect_t){
                    area->work.x, area->work.y, area->work.w + WS_SNAP_GAP,
                    area->work.h + WS_SNAP_GAP
                };
                free_n = 1;
                if (area->corners) {
                    ws_free_subtract(&free_n, ws_mode_pill_area(shell, pills));
                    ws_free_subtract(&free_n, ws_theme_pill_area(shell));
                }
            }
            if (!ws_place(item, area->work, &free_n)) {
                if (started || !ws_alone(shell)) {
                    started = 1;
                    continue;
                }
                item->dst = (tiku_rect_t){ area->work.x, area->work.y,
                                           item->frame.w, item->frame.h };
                free_n = 0;
            }
            started = 1;
            item->placed = 1u;
            item->screen = screen;
            placed++;
        }
    }
    return placed;
}

/**
 * @brief Give the collected widgets places that do not overlap.
 *
 * In a layout for Widgets mode a widget that does not fit on its screen goes
 * to the next one with room for it, and a screen without widgets is left out.
 * In one for the Desktop the widgets without a place keep placed at zero.
 *
 * @param gather Fill the screens in order with the widgets of all of them
 * @param pills  Screens the screen pill has a number for
 * @param shown  Receives the new number of the screen that is shown
 * @return How many screens there are
 */
static int ws_pack(const tiku_trk_builtin_shell_snapshot_t *shell, int n,
                   int gather, int pills, int *shown)
{
    int own = -1, left = n, screen = 0;

    for (int i = 0; i < n; i++) ws_snap_items[i].placed = 0u;
    *shown = shell->widget_screen;
    for (;; screen++) {
        if (!gather) {
            int next = INT_MAX;

            for (int i = 0; i < n; i++) {
                int from = ws_snap_items[i].from;
                if (from > own && from < next) next = from;
            }
            own = next;
            if (own == shell->widget_screen) *shown = screen;
        }
        left -= ws_fill(shell, n, screen, own, pills);
        if (left == 0 || !ws_alone(shell)) return screen + 1;
    }
}

/** @brief Move the block of widgets on @p screen to the middle of its work
 *         area, a third of the way down and at most 44 pixels. */
static void ws_center(const tiku_trk_builtin_shell_snapshot_t *shell, int n,
                      tiku_rect_t work, int screen)
{
    int min_x = INT_MAX, min_y = INT_MAX, max_x = 0, max_y = 0;
    int dx, dy;

    for (int i = 0; i < n; i++) {
        tiku_rect_t d = ws_snap_items[i].dst;
        if (ws_snap_items[i].screen != screen) continue;
        if (d.x < min_x) min_x = d.x;
        if (d.y < min_y) min_y = d.y;
        if (d.x + d.w > max_x) max_x = d.x + d.w;
        if (d.y + d.h > max_y) max_y = d.y + d.h;
    }
    dx = (work.w - (max_x - min_x)) / 2;
    dy = (work.h - (max_y - min_y)) / 3;
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;
    if (dy > 44) dy = 44;
    for (int i = 0; i < n; i++) {
        tiku_rect_t *d = &ws_snap_items[i].dst;
        int max_px = shell->screen_w - d->w;
        int max_py = shell->screen_h - d->h;
        if (ws_snap_items[i].screen != screen) continue;
        d->x += dx;
        d->y += dy;
        if (max_px < 0) max_px = 0;
        if (max_py < 0) max_py = 0;
        if (d->x > max_px) d->x = max_px;
        if (d->y > max_py) d->y = max_py;
    }
}

/**
 * @brief Arrange the open widgets.
 * @param gather Put them on as few screens as they fit on; without it each
 *               keeps its screen while it fits there
 * @return nonzero if at least one widget is open to arrange
 */
static int ws_arrange(const tiku_trk_builtin_shell_snapshot_t *shell,
                      int gather)
{
    int n, overflow = 0, pills = 1, screens, shown;

    if (!shell || shell->screen_w <= 0 || shell->screen_h <= 0) return 0;
    ws_refresh_catalog();
    n = ws_collect_snap_items(shell, 1);
    if (n <= 0) return 0;

    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (ws_snap_before(&ws_snap_items[j], &ws_snap_items[i])) {
                ws_snap_item_t tmp = ws_snap_items[i];
                ws_snap_items[i] = ws_snap_items[j];
                ws_snap_items[j] = tmp;
            }
        }
    }

    /* A number more in the screen pill takes room that was given out. */
    while ((screens = ws_pack(shell, n, gather, pills, &shown)) > pills) {
        pills = screens;
    }

    for (int i = 0; i < n; i++) {
        ws_snap_item_t *item = &ws_snap_items[i];
        tiku_rect_t work = ws_areas[0].work;
        int step = (overflow % 6) * 28;
        int max_cx = work.x + work.w - item->frame.w;
        int max_cy = work.y + work.h - item->frame.h;

        if (item->placed) continue;
        if (max_cx < work.x) max_cx = work.x;
        if (max_cy < work.y) max_cy = work.y;
        item->dst = item->frame;
        item->dst.x = work.x + step > max_cx ? max_cx : work.x + step;
        item->dst.y = work.y + step > max_cy ? max_cy : work.y + step;
        overflow++;
    }

    /* Center the packed blocks cleanly when all widgets have a place. */
    for (int i = 0; i < screens && overflow == 0; i++) {
        if (!ws_areas[i].corners) ws_center(shell, n, ws_areas[i].work, i);
    }

    for (int i = 0; i < n; i++) {
        tiku_rect_t cur = ws_snap_items[i].frame;
        tiku_rect_t dst = ws_snap_items[i].dst;
        if (dst.x == cur.x && dst.y == cur.y) {
            /* The widget is in its place. */
        } else if (ws_snap_items[i].expanded) {
            (void)tiku_trk_builtin_shell_widget_home(ws_snap_items[i].win_id,
                                                     dst.x, dst.y);
        } else {
            (void)tiku_trk_builtin_shell_window_frame(ws_snap_items[i].win_id,
                                                      dst);
        }
        if (ws_alone(shell)) {
            (void)tiku_trk_builtin_shell_widget_screen(ws_snap_items[i].win_id,
                                                       ws_snap_items[i].screen);
        }
    }
    if (shown != shell->widget_screen) {
        (void)tiku_trk_builtin_shell_show_widget_screen(shown);
    }
    ws_record_env(shell);
    ws_drag_check_pending = 0;
    return 1;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_widget_session_snap(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    return ws_arrange(shell, 0);
}

int tiku_trk_builtin_arrange_widgets(void)
{
    if (!tiku_trk_builtin_shell_snapshot(&ws_arrange_snap)) {
        return 0;
    }
    (void)surface_widget_session_snap(&ws_arrange_snap);
    return 1;
}

void surface_widget_session_request_snap(void)
{
    ws_snap_requested = 1;
}

int surface_widget_session_auto_snap(void)
{
    return ws_auto_snap != 0;
}

/** @brief Save the four switches with the latest observed widget positions.
 *  @note A restore must finish before its positions can be saved. */
static void ws_save_placement(void)
{
    if (ws_phase != WS_PHASE_TRACKING) {
        ws_placement_changed = 1;
        return;
    }
    ws_save_store(&ws_last_obs);
    ws_last_saved = ws_last_obs;
    ws_placement_changed = 0;
    ws_pending_save = 0;
}

void surface_widget_session_set_auto_snap(int enabled)
{
    int next = enabled != 0;

    ws_arrange_on_enable = next;
    if (next == ws_auto_snap) return;
    ws_auto_snap = next;
    ws_drag_check_pending = 0;
    ws_save_placement();
}

int tiku_trk_builtin_widget_snap_on_release(void)
{
    return ws_snap_on_release;
}

void surface_widget_session_set_snap_on_release(int enabled)
{
    int next = enabled != 0;

    if (next == ws_snap_on_release) return;
    ws_snap_on_release = next;
    ws_save_placement();
}

int surface_widget_session_snap_on_enter(void)
{
    return ws_snap_on_enter;
}

void surface_widget_session_set_snap_on_enter(int enabled)
{
    int next = enabled != 0;

    if (next == ws_snap_on_enter) return;
    ws_snap_on_enter = next;
    ws_save_placement();
}

int tiku_trk_builtin_widgets_on_desktop(void)
{
    return ws_on_desktop;
}

void surface_widget_session_set_on_desktop(int enabled)
{
    int next = enabled != 0;

    if (next == ws_on_desktop) return;
    ws_on_desktop = next;
    if (ws_auto_snap) ws_snap_requested = 1;
    ws_save_placement();
}

void surface_widget_session_sync_at(const tiku_trk_builtin_shell_snapshot_t *shell,
                                    int64_t now_us)
{
    ws_list_t cur;

    if (!shell || shell->screen_w <= 0 || shell->screen_h <= 0) return;
    ws_refresh_catalog();

    if (ws_phase == WS_PHASE_BOOT) {
        if (++ws_boot_turns < WS_BOOT_SETTLE_TURNS) return;
        ws_begin_boot_restore(shell, now_us);
        ws_record_env(shell);
        if (ws_phase == WS_PHASE_RESTORING) {
            ws_step_restore(shell, now_us);
        }
        return;
    }

    if (ws_phase == WS_PHASE_RESTORING) {
        ws_step_restore(shell, now_us);
        return;
    }

    if (ws_phase == WS_PHASE_RESTORE_SETTLE) {
        /* One extra turn so window_frame moves are reflected in shell->wins[]. */
        ws_capture_current(shell, &ws_last_obs);
        ws_last_saved = ws_last_obs;
        ws_record_env(shell);
        ws_pending_save = 0;
        ws_drag_check_pending = 0;
        ws_phase = WS_PHASE_TRACKING;
    }

    if (ws_placement_changed) ws_save_placement();
    if (ws_snap_requested || ws_arrange_on_enable) {
        ws_snap_requested = 0;
        ws_arrange_on_enable = 0;
        (void)surface_widget_session_snap(shell);
        ws_capture_current(shell, &ws_last_obs);
        ws_dirty_since_us = now_us;
        ws_pending_save = 1;
        return;
    }

    ws_capture_current(shell, &cur);
    /* Leaving Widgets mode hides the widgets where they are; the next entry
     * is told by this. */
    if (!shell->widget_mode && !ws_on_desktop) ws_last_widget_mode = 0;
    if (ws_auto_snap) {
        /* Entering Widgets mode is one of the changes this arranges for. */
        int env_chg = ws_env_changed(shell);
        int shape_chg = !ws_shape_equal(&cur, &ws_last_obs);

        if (env_chg || shape_chg) {
            int entered = ws_entered_widget_mode(shell);

            ws_record_env(shell);
            if (cur.count > 0) {
                (void)ws_arrange(shell, entered);
                ws_last_obs = cur;
                ws_dirty_since_us = now_us;
                ws_pending_save = 1;
                ws_drag_check_pending = 0;
                return;
            }
        }
    } else {
        int entered = ws_entered_widget_mode(shell);

        ws_record_env(shell);
        /* The frames this moves differ from the last ones observed, so the
         * next turn starts the wait before they are saved. */
        if (entered && ws_snap_on_enter) {
            (void)ws_arrange(shell, 1);
        }
    }

    if (!ws_list_equal(&cur, &ws_last_obs)) {
        ws_last_obs = cur;
        ws_dirty_since_us = now_us;
        ws_pending_save = 1;
        if (ws_auto_snap) {
            ws_drag_check_pending = 1;
        }
    }
    if (ws_auto_snap && ws_drag_check_pending &&
        now_us - ws_dirty_since_us >= WS_DRAG_SETTLE_US) {
        ws_drag_check_pending = 0;
        if (ws_has_overlap_or_oob(shell)) {
            (void)surface_widget_session_snap(shell);
            ws_dirty_since_us = now_us;
            ws_pending_save = 1;
            return;
        }
    }
    if (ws_pending_save && now_us - ws_dirty_since_us >= WS_SAVE_DEBOUNCE_US) {
        if (!ws_list_equal(&ws_last_obs, &ws_last_saved)) {
            ws_save_store(&ws_last_obs);
            ws_last_saved = ws_last_obs;
        }
        ws_pending_save = 0;
    }
}

void surface_widget_session_sync(const tiku_trk_builtin_shell_snapshot_t *shell)
{
    surface_widget_session_sync_at(shell, ws_mono_now_us());
}

void surface_widget_session_reset(void)
{
    ws_phase = WS_PHASE_BOOT;
    ws_boot_turns = 0;
    ws_cat_count = 0;
    ws_cat_ready = 0;
#if TIKU_SHELL_PACKAGE_HOST
    ws_pkg_gen = ~0u;
#endif
    ws_restore_count = 0;
    ws_restore_start_us = 0;
    ws_last_pkg_launch_us = 0;
    memset(&ws_last_obs, 0, sizeof ws_last_obs);
    memset(&ws_last_saved, 0, sizeof ws_last_saved);
    ws_pending_save = 0;
    ws_dirty_since_us = 0;
    ws_auto_snap = 0;
    ws_snap_on_release = 1;
    ws_snap_on_enter = 1;
    ws_on_desktop = 0;
    ws_placement_changed = 0;
    ws_arrange_on_enable = 0;
    ws_snap_requested = 0;
    ws_drag_check_pending = 0;
    ws_last_env_valid = 0;
    ws_last_widget_mode = 0;
    ws_last_deskbar_dock = 0;
    ws_last_screen_w = 0;
    ws_last_screen_h = 0;
}
