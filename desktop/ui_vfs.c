/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * ui_vfs.c - lock-free snapshot and command ring connecting the kernel VFS
 * under /surface to the desktop worker thread.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "ui_vfs.h"
#include "bridge.h"
#include "mouse.h"
#include "notes.h"
#include "tiku_trk_builtin.h"
#if TIKU_SHELL_PACKAGE_HOST
#include "tiku_trk_package.h"
#endif
#include "touch_preferences.h"
#include "widgets.h"
#include <stdio.h>
#include <string.h>

/* Provided when the touch keyboard module is linked into the desktop. */
extern int surface_keyboard_height(void) __attribute__((weak));
/* Provided when built-in desktop applications are linked into the desktop. */
extern void surface_builtins_tray_sync(
    const tiku_trk_builtin_shell_snapshot_t *shell) __attribute__((weak));

#define UI_CMD_SLOTS    16u
#define UI_CMD_TEXT_MAX 224u
#define UI_CMD_LBL_MAX  16u
#define UI_PKG_MAX      16u
#ifndef SURFACE_PPA_PAINT
#define SURFACE_PPA_PAINT 0
#endif

/** @brief Queued desktop-thread mutations submitted from kernel VFS writes. */
typedef enum {
    UI_CMD_THEME = 1,
    UI_CMD_WIDGET_MODE,
    UI_CMD_WALLPAPER,
    UI_CMD_CLIPBOARD,
    UI_CMD_NOTIFY,
    UI_CMD_LAUNCH,
    UI_CMD_OPEN_PATH,
    UI_CMD_SCREENSHOT,
    UI_CMD_TOUCH_MAG,
    UI_CMD_DESKBAR_DOCK,
    UI_CMD_DESKBAR_CLOCK,
    UI_CMD_TRAY_ADD,
    UI_CMD_TRAY_DROP,
    UI_CMD_FONT_SIZE,
    UI_CMD_FONT_FAMILY,
    UI_CMD_MOUSE_SPEED,
    UI_CMD_MOUSE_CURSOR,
    UI_CMD_PREF_MENUBAR,
    UI_CMD_PREF_MOTION,
    UI_CMD_PREF_ICON_SIZE,
    UI_CMD_WIN_FRAME,
    UI_CMD_WIN_FOCUS,
    UI_CMD_WIN_MINIMIZE,
    UI_CMD_WIN_ZOOM,
    UI_CMD_WIN_CLOSE,
    UI_CMD_CLOCK_OPEN,
    UI_CMD_CLOCK_MODE,
    UI_CMD_CLOCK_SECONDS,
    UI_CMD_CAL_OPEN,
    UI_CMD_CAL_DATE,
    UI_CMD_NOTES_OPEN,
    UI_CMD_NOTES_NEW,
    UI_CMD_SLIDE_OPEN,
    UI_CMD_SLIDE_PLAYING,
    UI_CMD_SLIDE_STEP,
    UI_CMD_SLIDE_GOTO,
    UI_CMD_SLIDE_PATH,
    UI_CMD_WEATHER_OPEN,
    UI_CMD_WEATHER_CITY,
    UI_CMD_WEATHER_TEMP,
    UI_CMD_WEATHER_FEELS,
    UI_CMD_WEATHER_HIGH,
    UI_CMD_WEATHER_LOW,
    UI_CMD_WEATHER_COND,
    UI_CMD_WEATHER_HUMIDITY,
    UI_CMD_WEATHER_WIND,
    UI_CMD_WEATHER_UNIT,
    UI_CMD_WEATHER_UPDATED,
    UI_CMD_WEATHER_FORECAST,
    UI_CMD_WEATHER_HOURLY_OPEN,
    UI_CMD_WEATHER_HOURLY,
    UI_CMD_STOCKS_OPEN,
    UI_CMD_STOCKS_TITLE,
    UI_CMD_STOCKS_STATUS,
    UI_CMD_STOCKS_MODE,
    UI_CMD_STOCKS_EXPANDED,
    UI_CMD_STOCKS_INDICES,
    UI_CMD_STOCKS_WATCHLIST,
    UI_CMD_STOCKS_QUOTE
} ui_cmd_kind_t;

/** @brief One bounded command slot in the kernel-to-desktop SPSC ring. */
typedef struct {
    ui_cmd_kind_t kind;
    int           arg0;
    int           arg1;
    int           arg2;
    uint32_t      win_id;
    tiku_rect_t   rect;
    size_t        len;
    char          label[UI_CMD_LBL_MAX];
    char          text[UI_CMD_TEXT_MAX];
} ui_cmd_t;

typedef struct {
    char id[64];
    char category[24];
    char name[48];
} ui_pkg_entry_t;

/** @brief Published UI state snapshot read wait-free by kernel VFS handlers. */
typedef struct {
    tiku_trk_builtin_shell_snapshot_t shell;
    int      touch_magnifier;
    int      keyboard_visible;
    uint16_t mouse_speed;
    uint8_t  mouse_cursor_px;
    int      clock_open;
    int      clock_analog;
    int      clock_seconds;
    int      cal_open;
    int      cal_year;
    int      cal_month;
    int      cal_day;
    int      notes_open;
    int      notes_count;
    int      slide_open;
    int      slide_playing;
    int      slide_index;
    int      slide_count;
    char     slide_path[128];
    surface_weather_status_t weather;
    surface_stocks_status_t  stocks;
    unsigned pkg_count;
    ui_pkg_entry_t pkgs[UI_PKG_MAX];
} ui_snapshot_t;

static ui_snapshot_t snap[2];
static unsigned snap_active;
static unsigned snap_readers[2];
static unsigned snap_ready;

static ui_cmd_t cmd_ring[UI_CMD_SLOTS];
static unsigned cmd_head;
static unsigned cmd_tail;

static const char *const theme_names[] = { "light", "dark", "mono" };
static const char *const dock_names[] = {
    "right", "left", "right-mini", "left-mini", "top", "bottom"
};
static const int icon_steps[] = { 32, 40, 48, 64, 96, 128 };

/** @brief Reject embedded NUL bytes and strip one optional trailing newline. */
static int trim_text(const char *buf, size_t len, size_t *out_len)
{
    if (!buf && len > 0u) return 0;
    for (size_t i = 0u; i < len; i++) {
        if (buf[i] == '\0') return 0;
    }
    if (len > 0u && buf[len - 1u] == '\n') len--;
    if (len > 0u && buf[len - 1u] == '\r') len--;
    *out_len = len;
    return 1;
}

/** @brief Parse an unsigned base-10 integer within [0, @p limit]. */
static int parse_u32(const char *s, size_t len, uint32_t limit, uint32_t *out)
{
    uint32_t v = 0u;

    if (!s || len == 0u) return 0;
    for (size_t i = 0u; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        uint32_t d = (uint32_t)(s[i] - '0');

        if (d > limit || v > (limit - d) / 10u) return 0;
        v = v * 10u + d;
    }
    *out = v;
    return 1;
}

/** @brief Parse a signed base-10 integer within [@p lo, @p hi]. */
static int parse_i32(const char *s, size_t len, int lo, int hi, int *out)
{
    int neg = 0;
    uint32_t mag = 0u;
    uint32_t cap;
    int val;

    if (!s || len == 0u) return 0;
    if (s[0] == '-') {
        neg = 1;
        s++;
        len--;
    }
    cap = neg ? (uint32_t)(-(int64_t)lo) : (uint32_t)hi;
    if (!parse_u32(s, len, cap, &mag)) return 0;
    val = neg ? -(int)mag : (int)mag;
    if (val < lo || val > hi) return 0;
    *out = val;
    return 1;
}

/** @brief Parse a boolean written as "0"/"1", "false"/"true", or "off"/"on". */
static int parse_bool(const char *s, size_t len, int *out)
{
    if (len == 1u && s[0] == '0') { *out = 0; return 1; }
    if (len == 1u && s[0] == '1') { *out = 1; return 1; }
    if (len == 5u && memcmp(s, "false", 5u) == 0) { *out = 0; return 1; }
    if (len == 4u && memcmp(s, "true", 4u) == 0) { *out = 1; return 1; }
    if (len == 3u && memcmp(s, "off", 3u) == 0) { *out = 0; return 1; }
    if (len == 2u && memcmp(s, "on", 2u) == 0) { *out = 1; return 1; }
    return 0;
}

/** @brief Acquire a consistent read reference to the latest snapshot slot. */
static int snap_acquire(const ui_snapshot_t **out)
{
    if (!__atomic_load_n(&snap_ready, __ATOMIC_ACQUIRE)) return -1;
    for (;;) {
        unsigned idx = __atomic_load_n(&snap_active, __ATOMIC_ACQUIRE);

        __atomic_add_fetch(&snap_readers[idx], 1u, __ATOMIC_ACQ_REL);
        if (__atomic_load_n(&snap_active, __ATOMIC_ACQUIRE) == idx) {
            *out = &snap[idx];
            return (int)idx;
        }
        __atomic_sub_fetch(&snap_readers[idx], 1u, __ATOMIC_ACQ_REL);
    }
}

/** @brief Release a read reference obtained from snap_acquire(). */
static void snap_release(int slot)
{
    if (slot >= 0) {
        __atomic_sub_fetch(&snap_readers[(unsigned)slot], 1u, __ATOMIC_ACQ_REL);
    }
}

/** @brief Append @p cmd to the SPSC ring and wake the desktop thread. */
static int cmd_push(const ui_cmd_t *cmd)
{
    unsigned head = __atomic_load_n(&cmd_head, __ATOMIC_RELAXED);
    unsigned tail = __atomic_load_n(&cmd_tail, __ATOMIC_ACQUIRE);

    if (head - tail >= UI_CMD_SLOTS) return SURFACE_UI_EBUSY;
    cmd_ring[head % UI_CMD_SLOTS] = *cmd;
    __atomic_store_n(&cmd_head, head + 1u, __ATOMIC_RELEASE);
    surface_ui_vfs_wake();
    return SURFACE_UI_OK;
}

/** @brief Parse bool or "t" toggle using @p current from the active snapshot. */
static int push_toggle_cmd(ui_cmd_kind_t kind, const char *buf, size_t len,
                           int (*current)(const ui_snapshot_t *))
{
    size_t n = 0u;
    int v = 0;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if (n == 1u && buf[0] == 't') {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s);

        if (slot < 0) return SURFACE_UI_EIO;
        v = !current(s);
        snap_release(slot);
    } else if (!parse_bool(buf, n, &v)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = kind;
    cmd.arg0 = v;
    return cmd_push(&cmd);
}

/** @brief Find window @p id inside snapshot @p s, or NULL. */
static const tiku_trk_builtin_win_t *
snap_find_win(const ui_snapshot_t *s, uint32_t id)
{
    for (int i = 0; i < s->shell.win_count; i++) {
        if (s->shell.wins[i].id == id) return &s->shell.wins[i];
    }
    return NULL;
}

/** @brief Split dynamic window path "<id>/<field>" into numeric id and field. */
static int split_win_path(const char *name, uint32_t *id, const char **field)
{
    const char *slash;

    if (!name || !name[0]) return 0;
    slash = strchr(name, '/');
    if (!slash) {
        if (!parse_u32(name, strlen(name), 0xffffffffu, id) || *id == 0u) {
            return 0;
        }
        *field = NULL;
        return 1;
    }
    if (strchr(slash + 1, '/') != NULL) return 0;
    if (!parse_u32(name, (size_t)(slash - name), 0xffffffffu, id) || *id == 0u) {
        return 0;
    }
    *field = slash + 1;
    return (*field)[0] != '\0';
}

/** @brief Execute one queued UI VFS command on the desktop thread. */
static void exec_cmd(const ui_cmd_t *cmd)
{
    switch (cmd->kind) {
    case UI_CMD_THEME:
        (void)tiku_trk_builtin_shell_set_theme(cmd->arg0);
        break;
    case UI_CMD_WIDGET_MODE:
        (void)tiku_trk_builtin_shell_set_widget_mode(cmd->arg0);
        break;
    case UI_CMD_WALLPAPER:
        (void)tiku_trk_builtin_shell_set_wallpaper(cmd->text);
        break;
    case UI_CMD_CLIPBOARD:
        (void)tiku_trk_builtin_shell_set_clipboard(cmd->text, cmd->len);
        break;
    case UI_CMD_NOTIFY:
        (void)tiku_trk_builtin_shell_notify(cmd->text);
        break;
    case UI_CMD_LAUNCH:
        if (!tiku_trk_builtin_shell_launch(cmd->text)) {
#if TIKU_SHELL_PACKAGE_PROCESSES
            (void)tiku_trk_package_launch(cmd->text, NULL);
#endif
        }
        break;
    case UI_CMD_OPEN_PATH:
        (void)tiku_trk_builtin_shell_open_path(cmd->text);
        break;
    case UI_CMD_SCREENSHOT:
        (void)tiku_trk_builtin_shell_screenshot(cmd->text);
        break;
    case UI_CMD_TOUCH_MAG:
        (void)surface_touch_set_magnifier(cmd->arg0);
        break;
    case UI_CMD_DESKBAR_DOCK:
        (void)tiku_trk_builtin_shell_set_deskbar_dock(cmd->arg0);
        break;
    case UI_CMD_DESKBAR_CLOCK:
        (void)tiku_trk_builtin_shell_set_deskbar_clock(cmd->arg0);
        break;
    case UI_CMD_TRAY_ADD:
        (void)tiku_trk_builtin_shell_tray_add(cmd->label, cmd->text);
        break;
    case UI_CMD_TRAY_DROP:
        (void)tiku_trk_builtin_shell_tray_drop(cmd->arg0);
        break;
    case UI_CMD_FONT_SIZE:
        (void)tiku_trk_builtin_shell_set_font_size(cmd->arg0);
        break;
    case UI_CMD_FONT_FAMILY:
        (void)tiku_trk_builtin_shell_set_font_family(cmd->text);
        break;
    case UI_CMD_MOUSE_SPEED: {
        surface_mouse_settings_t ms = surface_mouse_settings();

        ms.speed = (uint16_t)cmd->arg0;
        (void)surface_mouse_save(ms);
        break;
    }
    case UI_CMD_MOUSE_CURSOR: {
        surface_mouse_settings_t ms = surface_mouse_settings();

        ms.size = (uint8_t)cmd->arg0;
        (void)surface_mouse_save(ms);
        break;
    }
    case UI_CMD_PREF_MENUBAR:
        (void)tiku_trk_builtin_shell_set_pref("GlobalMenuBar", cmd->arg0);
        break;
    case UI_CMD_PREF_MOTION:
        (void)tiku_trk_builtin_shell_set_pref("ReduceMotion", cmd->arg0);
        break;
    case UI_CMD_PREF_ICON_SIZE:
        (void)tiku_trk_builtin_shell_set_icon_size(cmd->arg0);
        break;
    case UI_CMD_WIN_FRAME:
        (void)tiku_trk_builtin_shell_window_frame(cmd->win_id, cmd->rect);
        break;
    case UI_CMD_WIN_FOCUS:
        (void)tiku_trk_builtin_shell_window_focus(cmd->win_id);
        break;
    case UI_CMD_WIN_MINIMIZE:
        (void)tiku_trk_builtin_shell_window_minimize(cmd->win_id, cmd->arg0);
        break;
    case UI_CMD_WIN_ZOOM:
        (void)tiku_trk_builtin_shell_window_zoom(cmd->win_id, cmd->arg0);
        break;
    case UI_CMD_WIN_CLOSE:
        (void)tiku_trk_builtin_shell_window_close(cmd->win_id);
        break;
    case UI_CMD_CLOCK_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("clock");
        else surface_clock_widget_close();
        break;
    case UI_CMD_CLOCK_MODE:
        surface_clock_widget_set_mode(cmd->arg0);
        break;
    case UI_CMD_CLOCK_SECONDS:
        surface_clock_widget_set_seconds(cmd->arg0);
        break;
    case UI_CMD_CAL_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("calendar");
        else surface_calendar_widget_close();
        break;
    case UI_CMD_CAL_DATE:
        (void)surface_calendar_widget_set_date(cmd->arg0, cmd->arg1, cmd->arg2);
        break;
    case UI_CMD_NOTES_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("notes");
        else surface_notes_close_all();
        break;
    case UI_CMD_NOTES_NEW: {
        int open = 0;

        surface_notes_status(&open, NULL);
        if (!open) (void)tiku_trk_builtin_shell_launch("notes");
        (void)surface_notes_post(cmd->text);
        break;
    }
    case UI_CMD_SLIDE_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("slideshow");
        else surface_slideshow_widget_close();
        break;
    case UI_CMD_SLIDE_PLAYING:
        surface_slideshow_widget_set_playing(cmd->arg0);
        break;
    case UI_CMD_SLIDE_STEP:
        surface_slideshow_widget_step(cmd->arg0);
        break;
    case UI_CMD_SLIDE_GOTO:
        surface_slideshow_widget_goto(cmd->arg0);
        break;
    case UI_CMD_SLIDE_PATH: {
        int open = 0;

        surface_slideshow_widget_status(&open, NULL, NULL, NULL, NULL, 0u);
        if (!open) (void)tiku_trk_builtin_shell_launch("slideshow");
        surface_slideshow_widget_set_path(cmd->text);
        break;
    }
    case UI_CMD_WEATHER_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("weather");
        else surface_weather_widget_close();
        break;
    case UI_CMD_WEATHER_CITY:
        surface_weather_widget_set_city(cmd->text);
        break;
    case UI_CMD_WEATHER_TEMP:
        surface_weather_widget_set_temp(cmd->arg0);
        break;
    case UI_CMD_WEATHER_FEELS:
        surface_weather_widget_set_feels(cmd->arg0);
        break;
    case UI_CMD_WEATHER_HIGH:
        surface_weather_widget_set_high(cmd->arg0);
        break;
    case UI_CMD_WEATHER_LOW:
        surface_weather_widget_set_low(cmd->arg0);
        break;
    case UI_CMD_WEATHER_COND:
        (void)surface_weather_widget_set_condition(cmd->text);
        break;
    case UI_CMD_WEATHER_HUMIDITY:
        surface_weather_widget_set_humidity(cmd->arg0);
        break;
    case UI_CMD_WEATHER_WIND:
        surface_weather_widget_set_wind(cmd->arg0);
        break;
    case UI_CMD_WEATHER_UNIT:
        surface_weather_widget_set_fahrenheit(cmd->arg0);
        break;
    case UI_CMD_WEATHER_UPDATED:
        surface_weather_widget_set_updated(cmd->text);
        break;
    case UI_CMD_WEATHER_FORECAST:
        (void)surface_weather_widget_set_forecast(cmd->text);
        break;
    case UI_CMD_WEATHER_HOURLY_OPEN:
        surface_weather_widget_set_hourly_open(cmd->arg0);
        break;
    case UI_CMD_WEATHER_HOURLY:
        (void)surface_weather_widget_set_hourly(cmd->text);
        break;
    case UI_CMD_STOCKS_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("stocks");
        else surface_stocks_widget_close();
        break;
    case UI_CMD_STOCKS_TITLE:
        surface_stocks_widget_set_title(cmd->text);
        break;
    case UI_CMD_STOCKS_STATUS:
        surface_stocks_widget_set_status(cmd->text);
        break;
    case UI_CMD_STOCKS_MODE:
        surface_stocks_widget_set_points(cmd->arg0);
        break;
    case UI_CMD_STOCKS_EXPANDED:
        surface_stocks_widget_set_expanded(cmd->arg0);
        break;
    case UI_CMD_STOCKS_INDICES:
        (void)surface_stocks_widget_set_indices(cmd->text);
        break;
    case UI_CMD_STOCKS_WATCHLIST:
        (void)surface_stocks_widget_set_watchlist(cmd->text);
        break;
    case UI_CMD_STOCKS_QUOTE:
        (void)surface_stocks_widget_apply_quote(cmd->text);
        break;
    default:
        break;
    }
}

int surface_ui_vfs_pending(void)
{
    return __atomic_load_n(&cmd_head, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&cmd_tail, __ATOMIC_ACQUIRE);
}

void surface_ui_vfs_poll(void)
{
    unsigned tail = __atomic_load_n(&cmd_tail, __ATOMIC_RELAXED);
    unsigned head = __atomic_load_n(&cmd_head, __ATOMIC_ACQUIRE);
    unsigned next;
    surface_mouse_settings_t ms;

    while (tail != head) {
        exec_cmd(&cmd_ring[tail % UI_CMD_SLOTS]);
        tail++;
        __atomic_store_n(&cmd_tail, tail, __ATOMIC_RELEASE);
    }
    next = __atomic_load_n(&snap_active, __ATOMIC_RELAXED) ^ 1u;
    if (__atomic_load_n(&snap_readers[next], __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    if (!tiku_trk_builtin_shell_snapshot(&snap[next].shell)) {
        return;
    }
    if ((uintptr_t)surface_builtins_tray_sync != 0u) {
        surface_builtins_tray_sync(&snap[next].shell);
    }
    snap[next].touch_magnifier = surface_touch_magnifier() != 0;
    snap[next].keyboard_visible =
        (uintptr_t)surface_keyboard_height != 0u &&
        surface_keyboard_height() > 0;
    ms = surface_mouse_settings();
    snap[next].mouse_speed = ms.speed;
    snap[next].mouse_cursor_px = ms.size;
    surface_clock_widget_status(&snap[next].clock_open,
                                &snap[next].clock_analog,
                                &snap[next].clock_seconds);
    surface_calendar_widget_status(&snap[next].cal_open,
                                   &snap[next].cal_year,
                                   &snap[next].cal_month,
                                   &snap[next].cal_day);
    surface_notes_status(&snap[next].notes_open, &snap[next].notes_count);
    surface_slideshow_widget_status(&snap[next].slide_open,
                                    &snap[next].slide_playing,
                                    &snap[next].slide_index,
                                    &snap[next].slide_count,
                                    snap[next].slide_path,
                                    sizeof snap[next].slide_path);
    surface_weather_widget_status(&snap[next].weather);
    surface_stocks_widget_status(&snap[next].stocks);
#if TIKU_SHELL_PACKAGE_HOST
    {
        static unsigned pkg_gen = ~0u;
        static unsigned cached_count = 0u;
        static ui_pkg_entry_t cached_pkgs[UI_PKG_MAX];
        unsigned gen = tiku_trk_package_generation();

        if (gen != pkg_gen) {
            tiku_manifest_t m;
            cached_count = 0u;
            for (unsigned i = 0u;
                 cached_count < UI_PKG_MAX && tiku_trk_package_manifest(i, &m);
                 ++i) {
                snprintf(cached_pkgs[cached_count].id,
                         sizeof cached_pkgs[cached_count].id, "%s", m.id);
                snprintf(cached_pkgs[cached_count].category,
                         sizeof cached_pkgs[cached_count].category, "%s",
                         m.category[0] ? m.category : "applications");
                snprintf(cached_pkgs[cached_count].name,
                         sizeof cached_pkgs[cached_count].name, "%s", m.name);
                cached_count++;
            }
            pkg_gen = gen;
        }
        snap[next].pkg_count = cached_count;
        if (cached_count > 0u) {
            memcpy(snap[next].pkgs, cached_pkgs,
                   cached_count * sizeof cached_pkgs[0]);
        }
    }
#endif
    __atomic_store_n(&snap_active, next, __ATOMIC_RELEASE);
    __atomic_store_n(&snap_ready, 1u, __ATOMIC_RELEASE);
}

void tiku_trk_builtin_turn_hook(void)
{
    surface_ui_vfs_poll();
}

void surface_ui_vfs_reset(void)
{
    memset(snap, 0, sizeof snap);
    memset(cmd_ring, 0, sizeof cmd_ring);
    snap_active = 0u;
    snap_readers[0] = 0u;
    snap_readers[1] = 0u;
    snap_ready = 0u;
    cmd_head = 0u;
    cmd_tail = 0u;
}

static int cur_widget_mode(const ui_snapshot_t *s) { return s->shell.widget_mode; }
static int cur_touch_mag(const ui_snapshot_t *s) { return s->touch_magnifier; }
static int cur_deskbar_clock(const ui_snapshot_t *s) { return s->shell.deskbar_clock; }
static int cur_menubar(const ui_snapshot_t *s) { return s->shell.global_menubar; }
static int cur_motion(const ui_snapshot_t *s) { return s->shell.reduce_motion; }
static int cur_clock_open(const ui_snapshot_t *s) { return s->clock_open; }
static int cur_clock_sec(const ui_snapshot_t *s) { return s->clock_seconds; }
static int cur_cal_open(const ui_snapshot_t *s) { return s->cal_open; }
static int cur_notes_open(const ui_snapshot_t *s) { return s->notes_open; }
static int cur_slide_open(const ui_snapshot_t *s) { return s->slide_open; }
static int cur_slide_playing(const ui_snapshot_t *s) { return s->slide_playing; }
static int cur_weather_open(const ui_snapshot_t *s) { return s->weather.open; }
static int cur_weather_hourly_open(const ui_snapshot_t *s) { return s->weather.hourly_open; }
static int cur_stocks_open(const ui_snapshot_t *s) { return s->stocks.open; }
static int cur_stocks_expanded(const ui_snapshot_t *s) { return s->stocks.expanded; }

int surface_ui_read_theme(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int mode;

    if (slot < 0) return SURFACE_UI_EIO;
    mode = s->shell.theme;
    snap_release(slot);
    if (mode < 0 || mode > 2) mode = 0;
    return snprintf(buf, cap, "%s\n", theme_names[mode]);
}

int surface_ui_write_theme(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_THEME;
    for (int i = 0; i < 3; i++) {
        if (strlen(theme_names[i]) == n && memcmp(buf, theme_names[i], n) == 0) {
            cmd.arg0 = i;
            return cmd_push(&cmd);
        }
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_widget_mode(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->shell.widget_mode != 0;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_widget_mode(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WIDGET_MODE, buf, len, cur_widget_mode);
}

int surface_ui_read_wallpaper(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n",
                 s->shell.wallpaper[0] ? s->shell.wallpaper : "none");
    snap_release(slot);
    return n;
}

int surface_ui_write_wallpaper(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    if (n > 0u && buf[0] != '/' &&
        !(n == 4u && memcmp(buf, "none", 4u) == 0) &&
        !(n == 5u && memcmp(buf, "solid", 5u) == 0)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WALLPAPER;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_wallpapers(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s", s->shell.wallpapers);
    snap_release(slot);
    return n;
}

int surface_ui_read_screen(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int w = SURFACE_DESKTOP_W;
    int h = SURFACE_DESKTOP_H;

    if (slot >= 0) {
        if (s->shell.screen_w > 0) w = s->shell.screen_w;
        if (s->shell.screen_h > 0) h = s->shell.screen_h;
        snap_release(slot);
    }
    return snprintf(buf, cap, "width=%d height=%d bpp=16 accel=%d\n",
                    w, h, (int)(SURFACE_PPA_PAINT + 0));
}

int surface_ui_read_memory(char *buf, size_t cap)
{
    surface_desktop_memory_t m;

    memset(&m, 0, sizeof m);
    surface_desktop_memory(&m);
    return snprintf(buf, cap,
        "psram=%lu tier=%lu spare=%lu span=%lu heap=%lu frames=%lu "
        "stack=%lu/%lu jobs=%lu/%lu store=%lu\n",
        (unsigned long)m.psram, (unsigned long)m.tier, (unsigned long)m.spare,
        (unsigned long)m.span, (unsigned long)m.heap, (unsigned long)m.frames,
        (unsigned long)m.stack_used, (unsigned long)m.stack,
        (unsigned long)m.jobs_used, (unsigned long)m.jobs,
        (unsigned long)m.top_store);
}

int surface_ui_read_touch_magnifier(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->touch_magnifier;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_touch_magnifier(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_TOUCH_MAG, buf, len, cur_touch_mag);
}

int surface_ui_read_keyboard(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->keyboard_visible;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_read_clipboard(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->shell.clipboard);
    snap_release(slot);
    return n;
}

int surface_ui_write_clipboard(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_CLIPBOARD;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_write_notify(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_NOTIFY;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_launch(char *buf, size_t cap)
{
    int count = 0;
    const tiku_trk_builtin_t *list = tiku_trk_builtins(&count);
    size_t total = 0u;

    if (buf && cap > 0u) buf[0] = '\0';
    for (int i = 0; list && i < count; i++) {
        int wrote;

        if (!list[i].id || !list[i].name) continue;
        wrote = snprintf((buf && total < cap) ? buf + total : NULL,
                         (buf && total < cap) ? cap - total : 0u,
                         "%s\t%s\t%s\n", list[i].id,
                         list[i].category ? list[i].category : "-",
                         list[i].name);
        if (wrote > 0) total += (size_t)wrote;
    }
#if TIKU_SHELL_PACKAGE_HOST
    {
        const ui_snapshot_t *s = NULL;
        int slot = snap_acquire(&s);
        if (slot >= 0 && s != NULL) {
            for (unsigned i = 0u; i < s->pkg_count; i++) {
                int wrote = snprintf((buf && total < cap) ? buf + total : NULL,
                                     (buf && total < cap) ? cap - total : 0u,
                                     "%s\t%s\t%s\n", s->pkgs[i].id,
                                     s->pkgs[i].category, s->pkgs[i].name);
                if (wrote > 0) total += (size_t)wrote;
            }
            snap_release(slot);
        }
    }
#endif
    return (int)total;
}

int surface_ui_write_launch(const char *buf, size_t len)
{
    size_t n = 0u;
    int count = 0;
    const tiku_trk_builtin_t *list;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    list = tiku_trk_builtins(&count);
    for (int i = 0; list && i < count; i++) {
        if (list[i].id && strlen(list[i].id) == n &&
            memcmp(list[i].id, buf, n) == 0) {
            memset(&cmd, 0, sizeof cmd);
            cmd.kind = UI_CMD_LAUNCH;
            memcpy(cmd.text, buf, n);
            cmd.text[n] = '\0';
            cmd.len = n;
            return cmd_push(&cmd);
        }
    }
#if TIKU_SHELL_PACKAGE_HOST
    {
        const ui_snapshot_t *s = NULL;
        int slot = snap_acquire(&s);
        int found = 0;
        if (slot >= 0 && s != NULL) {
            for (unsigned i = 0u; i < s->pkg_count; i++) {
                if (strlen(s->pkgs[i].id) == n &&
                    memcmp(s->pkgs[i].id, buf, n) == 0) {
                    found = 1;
                    break;
                }
            }
            snap_release(slot);
        }
        if (found) {
            memset(&cmd, 0, sizeof cmd);
            cmd.kind = UI_CMD_LAUNCH;
            memcpy(cmd.text, buf, n);
            cmd.text[n] = '\0';
            cmd.len = n;
            return cmd_push(&cmd);
        }
    }
#endif
    return SURFACE_UI_ENOENT;
}

int surface_ui_write_open(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u || buf[0] != '/' ||
        n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_OPEN_PATH;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_write_screenshot(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n < 2u || buf[0] != '/' ||
        n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_SCREENSHOT;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_deskbar_edge(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int dock;

    if (slot < 0) return SURFACE_UI_EIO;
    dock = s->shell.deskbar_dock;
    snap_release(slot);
    if (dock < 0 || dock >= 6) dock = 0;
    return snprintf(buf, cap, "%s\n", dock_names[dock]);
}

int surface_ui_write_deskbar_edge(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_DESKBAR_DOCK;
    for (int i = 0; i < 6; i++) {
        if (strlen(dock_names[i]) == n && memcmp(buf, dock_names[i], n) == 0) {
            cmd.arg0 = i;
            return cmd_push(&cmd);
        }
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_deskbar_frame(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    tiku_rect_t f;

    if (slot < 0) return SURFACE_UI_EIO;
    f = s->shell.deskbar_frame;
    snap_release(slot);
    return snprintf(buf, cap, "%d,%d,%d,%d\n", f.x, f.y, f.w, f.h);
}

int surface_ui_read_deskbar_clock(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->shell.deskbar_clock;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_deskbar_clock(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_DESKBAR_CLOCK, buf, len, cur_deskbar_clock);
}

int surface_ui_read_deskbar_tray(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s", s->shell.tray_text);
    snap_release(slot);
    return n;
}

int surface_ui_write_deskbar_tray(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    memset(&cmd, 0, sizeof cmd);
    if (n > 5u && memcmp(buf, "drop", 4u) == 0 &&
        (buf[4] == ' ' || buf[4] == ':')) {
        uint32_t id = 0u;

        if (!parse_u32(buf + 5u, n - 5u, 65535u, &id) || id == 0u) {
            return SURFACE_UI_EINVAL;
        }
        cmd.kind = UI_CMD_TRAY_DROP;
        cmd.arg0 = (int)id;
        return cmd_push(&cmd);
    }
    if (n > 4u && memcmp(buf, "add", 3u) == 0 &&
        (buf[3] == ' ' || buf[3] == ':')) {
        char sep = buf[3];
        const char *sp = memchr(buf + 4u, sep, n - 4u);
        size_t llen;
        size_t plen;

        if (!sp) return SURFACE_UI_EINVAL;
        llen = (size_t)(sp - (buf + 4u));
        plen = n - (size_t)((sp + 1) - buf);
        if (llen == 0u || llen >= sizeof cmd.label ||
            plen == 0u || plen >= sizeof cmd.text || sp[1] != '/') {
            return SURFACE_UI_EINVAL;
        }
        cmd.kind = UI_CMD_TRAY_ADD;
        memcpy(cmd.label, buf + 4u, llen);
        cmd.label[llen] = '\0';
        memcpy(cmd.text, sp + 1, plen);
        cmd.text[plen] = '\0';
        cmd.len = plen;
        return cmd_push(&cmd);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_font_size(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->shell.font_size;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_font_size(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t sz = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 32u, &sz) ||
        sz < 10u || sz > 16u || ((sz - 10u) % 2u) != 0u) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_FONT_SIZE;
    cmd.arg0 = (int)sz;
    return cmd_push(&cmd);
}

int surface_ui_read_font_family(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    if (s->shell.font_offers[0]) {
        n = snprintf(buf, cap, "%s (%s)\n",
                     s->shell.font_family[0] ? s->shell.font_family : "-",
                     s->shell.font_offers);
    } else {
        n = snprintf(buf, cap, "%s\n",
                     s->shell.font_family[0] ? s->shell.font_family : "-");
    }
    snap_release(slot);
    return n;
}

int surface_ui_write_font_family(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_FONT_FAMILY;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_mouse_speed(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    unsigned v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->mouse_speed;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", v);
}

int surface_ui_write_mouse_speed(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, SURFACE_MOUSE_MAX, &v) ||
        v < SURFACE_MOUSE_MIN) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_MOUSE_SPEED;
    cmd.arg0 = (int)v;
    return cmd_push(&cmd);
}

int surface_ui_read_mouse_cursor_size(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int px;

    if (slot < 0) return SURFACE_UI_EIO;
    px = s->mouse_cursor_px;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", px);
}

int surface_ui_write_mouse_cursor_size(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t px = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 64u, &px)) {
        return SURFACE_UI_EINVAL;
    }
    for (unsigned i = 0u; i < SURFACE_CURSOR_SIZES; i++) {
        if ((uint32_t)surface_cursor_size(i) == px) {
            memset(&cmd, 0, sizeof cmd);
            cmd.kind = UI_CMD_MOUSE_CURSOR;
            cmd.arg0 = (int)px;
            return cmd_push(&cmd);
        }
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_pref_menubar(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->shell.global_menubar;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_pref_menubar(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_PREF_MENUBAR, buf, len, cur_menubar);
}

int surface_ui_read_pref_motion(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->shell.reduce_motion;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_pref_motion(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_PREF_MOTION, buf, len, cur_motion);
}

int surface_ui_read_pref_icon_size(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->shell.icon_size;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_pref_icon_size(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t sz = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 256u, &sz)) {
        return SURFACE_UI_EINVAL;
    }
    for (size_t i = 0u; i < sizeof icon_steps / sizeof icon_steps[0]; i++) {
        if ((uint32_t)icon_steps[i] == sz) {
            memset(&cmd, 0, sizeof cmd);
            cmd.kind = UI_CMD_PREF_ICON_SIZE;
            cmd.arg0 = (int)sz;
            return cmd_push(&cmd);
        }
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_windows_count(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int count;

    if (slot < 0) return SURFACE_UI_EIO;
    count = s->shell.win_count;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", count);
}

int surface_ui_read_windows_focused(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint32_t id;

    if (slot < 0) return SURFACE_UI_EIO;
    id = s->shell.focused_id;
    snap_release(slot);
    return snprintf(buf, cap, "%lu\n", (unsigned long)id);
}

int surface_ui_write_windows_focused(const char *buf, size_t len)
{
    const ui_snapshot_t *s;
    size_t n = 0u;
    uint32_t id = 0u;
    int slot;
    int found;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 0xffffffffu, &id) ||
        id == 0u) {
        return SURFACE_UI_EINVAL;
    }
    slot = snap_acquire(&s);
    if (slot < 0) return SURFACE_UI_EIO;
    found = snap_find_win(s, id) != NULL;
    snap_release(slot);
    if (!found) return SURFACE_UI_ENOENT;
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WIN_FOCUS;
    cmd.win_id = id;
    return cmd_push(&cmd);
}

int surface_ui_read_windows_list(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    size_t total = 0u;

    if (slot < 0) return SURFACE_UI_EIO;
    if (buf && cap > 0u) buf[0] = '\0';
    for (int i = 0; i < s->shell.win_count; i++) {
        const tiku_trk_builtin_win_t *w = &s->shell.wins[i];
        int wrote = snprintf((buf && total < cap) ? buf + total : NULL,
                             (buf && total < cap) ? cap - total : 0u,
                             "%lu\t%u\t%u\t%d,%d,%d,%d\t%s\n",
                             (unsigned long)w->id, (unsigned)w->focused,
                             (unsigned)w->minimized, w->frame.x, w->frame.y,
                             w->frame.w, w->frame.h, w->title);

        if (wrote > 0) total += (size_t)wrote;
    }
    snap_release(slot);
    return (int)total;
}

void surface_ui_windows_list_dir(const char *prefix, surface_ui_list_cb cb,
                                 void *ctx)
{
    const ui_snapshot_t *s;
    int slot;

    if (!cb) return;
    slot = snap_acquire(&s);
    if (slot < 0) return;
    if (!prefix || prefix[0] == '\0') {
        for (int i = 0; i < s->shell.win_count; i++) {
            char name[16];

            snprintf(name, sizeof name, "%lu/",
                     (unsigned long)s->shell.wins[i].id);
            cb(name, ctx);
        }
    } else {
        size_t plen = strlen(prefix);
        uint32_t id = 0u;

        if (plen > 1u && prefix[plen - 1u] == '/' &&
            parse_u32(prefix, plen - 1u, 0xffffffffu, &id) &&
            snap_find_win(s, id) != NULL) {
            cb("title", ctx);
            cb("frame", ctx);
            cb("focused", ctx);
            cb("minimized", ctx);
            cb("zoom", ctx);
            cb("close", ctx);
        }
    }
    snap_release(slot);
}

int surface_ui_windows_is_dir(const char *name)
{
    const ui_snapshot_t *s;
    uint32_t id = 0u;
    const char *field = NULL;
    int slot;
    int rc = SURFACE_UI_ENOENT;

    if (!split_win_path(name, &id, &field)) return SURFACE_UI_ENOENT;
    slot = snap_acquire(&s);
    if (slot < 0) return SURFACE_UI_EIO;
    if (snap_find_win(s, id) != NULL) {
        if (!field) {
            rc = 1;
        } else if (strcmp(field, "title") == 0 || strcmp(field, "frame") == 0 ||
                   strcmp(field, "focused") == 0 ||
                   strcmp(field, "minimized") == 0 ||
                   strcmp(field, "zoom") == 0 ||
                   strcmp(field, "close") == 0) {
            rc = 0;
        }
    }
    snap_release(slot);
    return rc;
}

int surface_ui_windows_read(const char *name, char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    const tiku_trk_builtin_win_t *w;
    uint32_t id = 0u;
    const char *field = NULL;
    int slot;
    int rc = SURFACE_UI_ENOENT;

    if (!split_win_path(name, &id, &field) || !field) {
        return SURFACE_UI_ENOENT;
    }
    slot = snap_acquire(&s);
    if (slot < 0) return SURFACE_UI_EIO;
    w = snap_find_win(s, id);
    if (w != NULL) {
        if (strcmp(field, "title") == 0) {
            rc = snprintf(buf, cap, "%s\n", w->title);
        } else if (strcmp(field, "frame") == 0) {
            rc = snprintf(buf, cap, "%d,%d,%d,%d\n",
                          w->frame.x, w->frame.y, w->frame.w, w->frame.h);
        } else if (strcmp(field, "focused") == 0) {
            rc = snprintf(buf, cap, "%u\n", (unsigned)w->focused);
        } else if (strcmp(field, "minimized") == 0) {
            rc = snprintf(buf, cap, "%u\n", (unsigned)w->minimized);
        } else if (strcmp(field, "zoom") == 0) {
            rc = snprintf(buf, cap, "%u\n", (unsigned)w->zoomed);
        } else if (strcmp(field, "close") == 0) {
            rc = SURFACE_UI_EACCES;
        }
    }
    snap_release(slot);
    return rc;
}

int surface_ui_windows_write(const char *name, const char *buf, size_t len)
{
    const ui_snapshot_t *s;
    const tiku_trk_builtin_win_t *w;
    uint32_t id = 0u;
    const char *field = NULL;
    size_t n = 0u;
    int slot;
    int found;
    int cur_min = 0;
    int cur_zoom = 0;
    ui_cmd_t cmd;

    if (!split_win_path(name, &id, &field) || !field) {
        return SURFACE_UI_ENOENT;
    }
    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    slot = snap_acquire(&s);
    if (slot < 0) return SURFACE_UI_EIO;
    w = snap_find_win(s, id);
    found = w != NULL;
    if (found) {
        cur_min = w->minimized != 0;
        cur_zoom = w->zoomed != 0;
    }
    snap_release(slot);
    if (!found) return SURFACE_UI_ENOENT;

    memset(&cmd, 0, sizeof cmd);
    cmd.win_id = id;
    if (strcmp(field, "title") == 0) {
        return SURFACE_UI_EACCES;
    }
    if (strcmp(field, "frame") == 0) {
        int vals[4];
        size_t at = 0u;

        for (int k = 0; k < 4; k++) {
            size_t start = at;

            while (at < n && buf[at] != ',') at++;
            if (!parse_i32(buf + start, at - start, k < 2 ? -4096 : 1, 4096,
                           &vals[k])) {
                return SURFACE_UI_EINVAL;
            }
            if (k < 3) {
                if (at >= n) return SURFACE_UI_EINVAL;
                at++;
            } else if (at != n) {
                return SURFACE_UI_EINVAL;
            }
        }
        cmd.kind = UI_CMD_WIN_FRAME;
        cmd.rect = (tiku_rect_t){ vals[0], vals[1], vals[2], vals[3] };
        return cmd_push(&cmd);
    }
    if (strcmp(field, "focused") == 0) {
        int v = 0;

        if (!parse_bool(buf, n, &v) || !v) return SURFACE_UI_EINVAL;
        cmd.kind = UI_CMD_WIN_FOCUS;
        return cmd_push(&cmd);
    }
    if (strcmp(field, "minimized") == 0) {
        int v = 0;

        if (n == 1u && buf[0] == 't') v = !cur_min;
        else if (!parse_bool(buf, n, &v)) return SURFACE_UI_EINVAL;
        cmd.kind = UI_CMD_WIN_MINIMIZE;
        cmd.arg0 = v;
        return cmd_push(&cmd);
    }
    if (strcmp(field, "zoom") == 0) {
        int v = 0;

        if (n == 1u && buf[0] == 't') v = !cur_zoom;
        else if (!parse_bool(buf, n, &v)) return SURFACE_UI_EINVAL;
        cmd.kind = UI_CMD_WIN_ZOOM;
        cmd.arg0 = v;
        return cmd_push(&cmd);
    }
    if (strcmp(field, "close") == 0) {
        int v = 0;

        if (!parse_bool(buf, n, &v) || !v) return SURFACE_UI_EINVAL;
        cmd.kind = UI_CMD_WIN_CLOSE;
        return cmd_push(&cmd);
    }
    return SURFACE_UI_ENOENT;
}

int surface_ui_read_clock_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->clock_open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_clock_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_CLOCK_OPEN, buf, len, cur_clock_open);
}

int surface_ui_read_clock_mode(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int analog;

    if (slot < 0) return SURFACE_UI_EIO;
    analog = s->clock_analog;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", analog ? "analog" : "digital");
}

int surface_ui_write_clock_mode(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_CLOCK_MODE;
    if (n == 7u && memcmp(buf, "digital", 7u) == 0) {
        cmd.arg0 = 0;
        return cmd_push(&cmd);
    }
    if (n == 6u && memcmp(buf, "analog", 6u) == 0) {
        cmd.arg0 = 1;
        return cmd_push(&cmd);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_clock_seconds(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->clock_seconds;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_clock_seconds(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_CLOCK_SECONDS, buf, len, cur_clock_sec);
}

int surface_ui_read_cal_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->cal_open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_cal_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_CAL_OPEN, buf, len, cur_cal_open);
}

int surface_ui_read_cal_date(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int y, m, d;

    if (slot < 0) return SURFACE_UI_EIO;
    y = s->cal_year;
    m = s->cal_month;
    d = s->cal_day;
    snap_release(slot);
    return snprintf(buf, cap, "%04d-%02d-%02d\n", y, m, d);
}

int surface_ui_write_cal_date(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t y = 0u, m = 0u, d = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_CAL_DATE;
    if (n == 5u && memcmp(buf, "today", 5u) == 0) {
        return cmd_push(&cmd);
    }
    if (n != 10u || buf[4] != '-' || buf[7] != '-' ||
        !parse_u32(buf, 4u, 2199u, &y) || y < 1970u ||
        !parse_u32(buf + 5u, 2u, 12u, &m) || m < 1u ||
        !parse_u32(buf + 8u, 2u, 31u, &d) || d < 1u) {
        return SURFACE_UI_EINVAL;
    }
    cmd.arg0 = (int)y;
    cmd.arg1 = (int)m;
    cmd.arg2 = (int)d;
    return cmd_push(&cmd);
}

int surface_ui_read_notes_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->notes_open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_notes_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_NOTES_OPEN, buf, len, cur_notes_open);
}

int surface_ui_read_notes_count(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->notes_count;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_notes_new(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_NOTES_NEW;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_slide_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->slide_open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_slide_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_SLIDE_OPEN, buf, len, cur_slide_open);
}

int surface_ui_read_slide_playing(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->slide_playing;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_slide_playing(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_SLIDE_PLAYING, buf, len, cur_slide_playing);
}

int surface_ui_read_slide_count(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->slide_count;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_read_slide_current(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    if (s->slide_count > 0 && s->slide_path[0]) {
        n = snprintf(buf, cap, "%d/%d %s\n",
                     s->slide_index + 1, s->slide_count, s->slide_path);
    } else if (s->slide_count > 0) {
        n = snprintf(buf, cap, "%d/%d\n", s->slide_index + 1, s->slide_count);
    } else {
        n = snprintf(buf, cap, "0/0\n");
    }
    snap_release(slot);
    return n;
}

int surface_ui_write_slide_current(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t idx = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    if (n == 4u && memcmp(buf, "next", 4u) == 0) {
        cmd.kind = UI_CMD_SLIDE_STEP;
        cmd.arg0 = 1;
        return cmd_push(&cmd);
    }
    if (n == 4u && memcmp(buf, "prev", 4u) == 0) {
        cmd.kind = UI_CMD_SLIDE_STEP;
        cmd.arg0 = -1;
        return cmd_push(&cmd);
    }
    if (parse_u32(buf, n, 64u, &idx) && idx >= 1u) {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s);
        int ok;

        if (slot < 0) return SURFACE_UI_EIO;
        ok = s->slide_open && idx <= (uint32_t)s->slide_count;
        snap_release(slot);
        if (!ok) return SURFACE_UI_EINVAL;
        cmd.kind = UI_CMD_SLIDE_GOTO;
        cmd.arg0 = (int)(idx - 1u);
        return cmd_push(&cmd);
    }
    if (buf[0] == '/') {
        cmd.kind = UI_CMD_SLIDE_PATH;
        memcpy(cmd.text, buf, n);
        cmd.text[n] = '\0';
        cmd.len = n;
        return cmd_push(&cmd);
    }
    return SURFACE_UI_EINVAL;
}

/** @brief Nonzero when @p buf[0..@p n) holds printable single-line text. */
static int is_printable_line(const char *buf, size_t n)
{
    if (!buf || n == 0u) return 0;
    for (size_t i = 0u; i < n; i++) {
        if ((unsigned char)buf[i] < 0x20u || buf[i] == 0x7f) return 0;
    }
    return 1;
}

/** @brief Push a Celsius temperature command validated against [-60, 60]. */
static int push_weather_temp(ui_cmd_kind_t kind, const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_i32(buf, n, -60, 60, &v)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = kind;
    cmd.arg0 = v;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_weather_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WEATHER_OPEN, buf, len, cur_weather_open);
}

int surface_ui_read_weather_city(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->weather.city);
    snap_release(slot);
    return n;
}

int surface_ui_write_weather_city(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !is_printable_line(buf, n) ||
        n >= sizeof snap[0].weather.city) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_CITY;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_temp(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.temp_c;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_weather_temp(const char *buf, size_t len)
{
    return push_weather_temp(UI_CMD_WEATHER_TEMP, buf, len);
}

int surface_ui_read_weather_feels(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.feels_c;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_weather_feels(const char *buf, size_t len)
{
    return push_weather_temp(UI_CMD_WEATHER_FEELS, buf, len);
}

int surface_ui_read_weather_high(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.high_c;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_weather_high(const char *buf, size_t len)
{
    return push_weather_temp(UI_CMD_WEATHER_HIGH, buf, len);
}

int surface_ui_read_weather_low(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.low_c;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_weather_low(const char *buf, size_t len)
{
    return push_weather_temp(UI_CMD_WEATHER_LOW, buf, len);
}

int surface_ui_read_weather_condition(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->weather.condition);
    snap_release(slot);
    return n;
}

int surface_ui_write_weather_condition(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    memset(&cmd, 0, sizeof cmd);
    if (!surface_weather_normalize_condition(buf, n, cmd.text,
                                             sizeof cmd.text)) {
        return SURFACE_UI_EINVAL;
    }
    cmd.kind = UI_CMD_WEATHER_COND;
    cmd.len = strlen(cmd.text);
    return cmd_push(&cmd);
}

int surface_ui_read_weather_humidity(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.humidity;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_weather_humidity(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 100u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_HUMIDITY;
    cmd.arg0 = (int)v;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_wind(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.wind_kmh;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_weather_wind(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 300u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_WIND;
    cmd.arg0 = (int)v;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_unit(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int f;

    if (slot < 0) return SURFACE_UI_EIO;
    f = s->weather.fahrenheit;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", f ? "F" : "C");
}

int surface_ui_write_weather_unit(const char *buf, size_t len)
{
    size_t n = 0u;
    int f = 0;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    if (n == 1u && (buf[0] == 't' || buf[0] == 'T')) {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s);

        if (slot < 0) return SURFACE_UI_EIO;
        f = !s->weather.fahrenheit;
        snap_release(slot);
    } else if ((n == 1u && (buf[0] == 'c' || buf[0] == 'C')) ||
               (n == 7u && memcmp(buf, "celsius", 7u) == 0)) {
        f = 0;
    } else if ((n == 1u && (buf[0] == 'f' || buf[0] == 'F')) ||
               (n == 10u && memcmp(buf, "fahrenheit", 10u) == 0)) {
        f = 1;
    } else {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_UNIT;
    cmd.arg0 = f;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_updated(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->weather.updated);
    snap_release(slot);
    return n;
}

int surface_ui_write_weather_updated(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !is_printable_line(buf, n) ||
        n >= sizeof snap[0].weather.updated) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_UPDATED;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_forecast(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->weather.forecast);
    snap_release(slot);
    return n;
}

int surface_ui_write_weather_forecast(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u ||
        n >= sizeof snap[0].weather.forecast ||
        !surface_weather_validate_forecast(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_FORECAST;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_hourly_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->weather.hourly_open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_weather_hourly_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WEATHER_HOURLY_OPEN, buf, len,
                           cur_weather_hourly_open);
}

int surface_ui_read_weather_hourly(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->weather.hourly);
    snap_release(slot);
    return n;
}

int surface_ui_write_weather_hourly(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u ||
        n >= sizeof snap[0].weather.hourly ||
        !surface_weather_validate_hourly(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WEATHER_HOURLY;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_weather_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap,
                 "city=%s temp=%dC feels=%dC high=%dC low=%dC condition=%s "
                 "humidity=%d%% wind=%dkm/h unit=%s hourly=%d updated=%s\n",
                 s->weather.city, s->weather.temp_c, s->weather.feels_c,
                 s->weather.high_c, s->weather.low_c, s->weather.condition,
                 s->weather.humidity, s->weather.wind_kmh,
                 s->weather.fahrenheit ? "F" : "C",
                 s->weather.hourly_open ? 1 : 0, s->weather.updated);
    snap_release(slot);
    return n;
}

int surface_ui_read_stocks_open(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->stocks.open;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_stocks_open(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_STOCKS_OPEN, buf, len, cur_stocks_open);
}

int surface_ui_read_stocks_title(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->stocks.title);
    snap_release(slot);
    return n;
}

int surface_ui_write_stocks_title(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !is_printable_line(buf, n) ||
        n >= sizeof snap[0].stocks.title) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_STOCKS_TITLE;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_stocks_status(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->stocks.status);
    snap_release(slot);
    return n;
}

int surface_ui_write_stocks_status(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !is_printable_line(buf, n) ||
        n >= sizeof snap[0].stocks.status) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_STOCKS_STATUS;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_stocks_mode(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int pts;

    if (slot < 0) return SURFACE_UI_EIO;
    pts = s->stocks.show_points;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", pts ? "pts" : "pct");
}

int surface_ui_write_stocks_mode(const char *buf, size_t len)
{
    size_t n = 0u;
    int pts = 0;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    if (n == 1u && (buf[0] == 't' || buf[0] == 'T')) {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s);

        if (slot < 0) return SURFACE_UI_EIO;
        pts = !s->stocks.show_points;
        snap_release(slot);
    } else if ((n == 3u && memcmp(buf, "pct", 3u) == 0) ||
               (n == 1u && buf[0] == '%') ||
               (n == 7u && memcmp(buf, "percent", 7u) == 0)) {
        pts = 0;
    } else if ((n == 3u && memcmp(buf, "pts", 3u) == 0) ||
               (n == 3u && memcmp(buf, "chg", 3u) == 0) ||
               (n == 6u && memcmp(buf, "points", 6u) == 0)) {
        pts = 1;
    } else {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_STOCKS_MODE;
    cmd.arg0 = pts;
    return cmd_push(&cmd);
}

int surface_ui_read_stocks_expanded(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->stocks.expanded;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v ? 1 : 0);
}

int surface_ui_write_stocks_expanded(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_STOCKS_EXPANDED, buf, len, cur_stocks_expanded);
}

int surface_ui_read_stocks_indices(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->stocks.indices);
    snap_release(slot);
    return n;
}

int surface_ui_write_stocks_indices(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u ||
        n >= sizeof snap[0].stocks.indices ||
        !surface_stocks_validate_list(buf, n, 3)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_STOCKS_INDICES;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_stocks_watchlist(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->stocks.watchlist);
    snap_release(slot);
    return n;
}

int surface_ui_write_stocks_watchlist(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u ||
        n >= sizeof snap[0].stocks.watchlist ||
        n >= sizeof cmd.text ||
        !surface_stocks_validate_list(buf, n, 8)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_STOCKS_WATCHLIST;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_write_stocks_quote(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n == 0u ||
        n >= sizeof cmd.text ||
        !surface_stocks_validate_quote(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_STOCKS_QUOTE;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_read_stocks_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap,
                 "title=%s status=%s mode=%s expanded=%d indices=%d stocks=%d %s\n",
                 s->stocks.title, s->stocks.status,
                 s->stocks.show_points ? "pts" : "pct",
                 s->stocks.expanded ? 1 : 0,
                 s->stocks.index_count, s->stocks.watch_count,
                 s->stocks.summary_indices);
    snap_release(slot);
    return n;
}
