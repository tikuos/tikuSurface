/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widget_session.c - persist and restore open desktop widgets and placements.
 *
 * Stores open built-in and installed category=widgets .tsp packages together
 * with their screen frame coordinates in /data/ts/widget_session using a
 * debounced write so dragging does not write to flash until movement stops.
 * On the next boot, launches each saved widget and moves its window back to
 * its saved placement (clamped within the active screen bounds).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widget_session.h"
#if TIKU_SHELL_PACKAGE_HOST
#include "tiku_trk_package.h"
#endif
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

extern int     tiku_posix_open(const char *path, int flags, ...) __attribute__((weak));
extern ssize_t tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int     tiku_posix_close(int fd) __attribute__((weak));
extern void    surface_notes_status(int *open, int *count) __attribute__((weak));
extern int     surface_package_resource_read(const char *id, const char *name,
                                             void *out, size_t capacity,
                                             size_t *size) __attribute__((weak));

#define WS_STORE_PATH          "/data/ts/widget_session"
#define WS_CATALOG_MAX         32
#define WS_SESSION_MAX         16
#define WS_BOOT_SETTLE_TURNS   2
#define WS_SAVE_DEBOUNCE_US    1000000LL
#define WS_PKG_STAGGER_US      250000LL
#define WS_RESTORE_TIMEOUT_US  5000000LL

typedef enum {
    WS_PHASE_BOOT = 0,
    WS_PHASE_RESTORING,
    WS_PHASE_RESTORE_SETTLE,
    WS_PHASE_TRACKING
} ws_phase_t;

typedef struct {
    char    id[64];
    char    title[48];
    uint8_t is_pkg;
} ws_cat_entry_t;

typedef struct {
    char    id[64];
    int     x;
    int     y;
    int     w;
    int     h;
} ws_item_t;

typedef struct {
    int       count;
    ws_item_t items[WS_SESSION_MAX];
} ws_list_t;

typedef struct {
    ws_item_t item;
    char      title[48];
    uint8_t   is_pkg;
    uint8_t   launched;
    uint8_t   placed;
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

static ws_list_t         ws_last_obs;
static ws_list_t         ws_last_saved;
static int               ws_pending_save;
static int64_t           ws_dirty_since_us;

static int64_t ws_mono_now_us(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000L);
}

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

static int ws_cat_find_id(const char *id)
{
    for (int i = 0; i < ws_cat_count; i++) {
        if (strcmp(ws_cat[i].id, id) == 0) return i;
    }
    return -1;
}

static int ws_cat_find_title(const char *title)
{
    for (int i = 0; i < ws_cat_count; i++) {
        if (strcmp(ws_cat[i].title, title) == 0) return i;
    }
    return -1;
}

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

static int ws_list_contains(const ws_list_t *l, const char *id)
{
    for (int i = 0; i < l->count; i++) {
        if (strcmp(l->items[i].id, id) == 0) return 1;
    }
    return 0;
}

static int ws_list_equal(const ws_list_t *a, const ws_list_t *b)
{
    if (a->count != b->count) return 0;
    for (int i = 0; i < a->count; i++) {
        if (strcmp(a->items[i].id, b->items[i].id) != 0 ||
            a->items[i].x != b->items[i].x ||
            a->items[i].y != b->items[i].y ||
            a->items[i].w != b->items[i].w ||
            a->items[i].h != b->items[i].h) {
            return 0;
        }
    }
    return 1;
}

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
        ci = ws_cat_find_title(w->title);
        if (ci < 0) continue;
        if (ws_list_contains(out, ws_cat[ci].id)) continue;

        ws_copy_str(out->items[out->count].id,
                    sizeof out->items[out->count].id, ws_cat[ci].id);
        out->items[out->count].x = w->frame.x;
        out->items[out->count].y = w->frame.y;
        out->items[out->count].w = w->frame.w;
        out->items[out->count].h = w->frame.h;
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
        } else if (strncmp(line, "widget=", 7u) == 0 &&
                   out->count < WS_SESSION_MAX) {
            char id[64];
            int x = 0, y = 0, w = 0, h = 0;
            if (sscanf(line + 7, "%63s %d %d %d %d", id, &x, &y, &w, &h) == 5 &&
                !ws_list_contains(out, id)) {
                ws_copy_str(out->items[out->count].id,
                            sizeof out->items[out->count].id, id);
                out->items[out->count].x = x;
                out->items[out->count].y = y;
                out->items[out->count].w = w;
                out->items[out->count].h = h;
                out->count++;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    return has_ver ? 1 : 0;
}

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
    n = snprintf(buf, sizeof buf, "version=1\n");
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    pos = (size_t)n;
    for (int i = 0; i < list->count; i++) {
        n = snprintf(buf + pos, sizeof buf - pos, "widget=%s %d %d %d %d\n",
                     list->items[i].id, list->items[i].x, list->items[i].y,
                     list->items[i].w, list->items[i].h);
        if (n <= 0 || pos + (size_t)n >= sizeof buf) break;
        pos += (size_t)n;
    }
    fd = tiku_posix_open(WS_STORE_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, pos);
    (void)tiku_posix_close(fd);
}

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

static const tiku_trk_builtin_win_t *
ws_find_window_by_title(const tiku_trk_builtin_shell_snapshot_t *shell,
                        const char *title)
{
    for (int i = 0; i < shell->win_count; i++) {
        if (strcmp(shell->wins[i].title, title) == 0) {
            return &shell->wins[i];
        }
    }
    return NULL;
}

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
        w = ws_find_window_by_title(shell, r->title);
        if (w != NULL) {
            tiku_rect_t dst = ws_clamp_frame(shell, w, &r->item);
            if (dst.x != w->frame.x || dst.y != w->frame.y ||
                dst.w != w->frame.w || dst.h != w->frame.h) {
                (void)tiku_trk_builtin_shell_window_frame(w->id, dst);
            }
            r->placed = 1u;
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
        w = ws_find_window_by_title(shell, r->title);
        if (w != NULL) {
            tiku_rect_t dst = ws_clamp_frame(shell, w, &r->item);
            if (dst.x != w->frame.x || dst.y != w->frame.y ||
                dst.w != w->frame.w || dst.h != w->frame.h) {
                (void)tiku_trk_builtin_shell_window_frame(w->id, dst);
            }
            r->placed = 1u;
        } else {
            all_done = 0;
        }
    }

    if (all_done || (now_us > 0 && ws_restore_start_us > 0 &&
                     now_us - ws_restore_start_us >= WS_RESTORE_TIMEOUT_US)) {
        ws_phase = WS_PHASE_RESTORE_SETTLE;
    }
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
        ws_pending_save = 0;
        ws_phase = WS_PHASE_TRACKING;
        return;
    }

    ws_capture_current(shell, &cur);
    if (!ws_list_equal(&cur, &ws_last_obs)) {
        ws_last_obs = cur;
        ws_dirty_since_us = now_us;
        ws_pending_save = 1;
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
}
