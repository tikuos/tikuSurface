/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ui_vfs.c - Desktop VFS interface
 *
 * Publishes desktop snapshots under /surface and queues commands for the
 * desktop thread.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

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
#if !SURFACE_EXTERNAL_WIDGETS
#include "widgets_dengue.h"
#include "widgets_more.h"
#endif
#if SURFACE_NET_PREFS
#include "widgets_news.h"
#include "widgets_web.h"
#endif
#if SURFACE_RADIO
#include "radio_widget.h"
#endif
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

/* Provided when the touch keyboard module is linked into the desktop. */
extern int surface_keyboard_height(void) __attribute__((weak));
/* Provided when built-in desktop applications are linked into the desktop. */
extern void surface_builtins_tray_sync(
    const tiku_trk_builtin_shell_snapshot_t *shell) __attribute__((weak));
extern void surface_widget_session_reset(void) __attribute__((weak));
/* Provided when News is linked into the desktop. */
extern void surface_news_reading(surface_news_reading_t *out) __attribute__((weak));
/* The armed fixture package; provided when the image serves bench fixtures. */
extern int surface_fixture_package(char *out, size_t capacity) __attribute__((weak));
extern void surface_widget_session_request_snap(void) __attribute__((weak));
extern int tiku_trk_builtin_widget_snap_on_release(void) __attribute__((weak));
extern void surface_widget_session_set_snap_on_release(int enabled) __attribute__((weak));
extern int  surface_widget_session_auto_snap(void) __attribute__((weak));
extern void surface_widget_session_set_auto_snap(int enabled) __attribute__((weak));
extern int  surface_widget_session_snap_on_enter(void) __attribute__((weak));
extern void surface_widget_session_set_snap_on_enter(int enabled) __attribute__((weak));
extern int  tiku_trk_builtin_widgets_on_desktop(void) __attribute__((weak));
extern void surface_widget_session_set_on_desktop(int enabled) __attribute__((weak));

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define UI_CMD_SLOTS    24u
#define UI_CMD_TEXT_MAX 224u
#define UI_CMD_LBL_MAX  16u
#define UI_PKG_MAX      24u
/* Room for one row of the launch list or the window list, with its NUL. */
#define UI_ROW_MAX      192u
#ifndef SURFACE_PPA_PAINT
#define SURFACE_PPA_PAINT 0
#endif

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

/** @brief Queued desktop-thread mutations submitted from kernel VFS writes. */
typedef enum {
    UI_CMD_THEME = 1,
    UI_CMD_WIDGET_MODE,
    UI_CMD_WIDGETS_SCREEN,
    UI_CMD_WIDGETS_SNAP,
    UI_CMD_WIDGETS_AUTO_SNAP,
    UI_CMD_WIDGETS_SNAP_ON_RELEASE,
    UI_CMD_WIDGETS_SNAP_ON_ENTER,
    UI_CMD_WIDGETS_ON_DESKTOP,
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
#if !SURFACE_EXTERNAL_WIDGETS
    UI_CMD_SLIDE_OPEN,
    UI_CMD_SLIDE_PLAYING,
    UI_CMD_SLIDE_STEP,
    UI_CMD_SLIDE_GOTO,
    UI_CMD_SLIDE_PATH,
#endif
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
#if !SURFACE_EXTERNAL_WIDGETS
    , UI_CMD_POMO_OPEN,
    UI_CMD_POMO_MODE,
    UI_CMD_POMO_ACTION,
    UI_CMD_POMO_REM,
    UI_CMD_POMO_DONE,
    UI_CMD_WCLK_OPEN,
    UI_CMD_WCLK_24H,
    UI_CMD_WCLK_CITIES,
    UI_CMD_TIMER_OPEN,
    UI_CMD_TIMER_SET,
    UI_CMD_TIMER_ACTION,
    UI_CMD_SW_OPEN,
    UI_CMD_SW_ACTION,
    UI_CMD_TODO_OPEN,
    UI_CMD_TODO_ITEMS,
    UI_CMD_TODO_ADD,
    UI_CMD_TODO_TOGGLE,
    UI_CMD_TODO_CLEAR_DONE,
    UI_CMD_CNT_OPEN,
    UI_CMD_CNT_ACTIVE,
    UI_CMD_CNT_VALUE,
    UI_CMD_CNT_GOAL,
    UI_CMD_CNT_SLOTS,
    UI_CMD_SKETCH_OPEN,
    UI_CMD_SKETCH_COLOR,
    UI_CMD_SKETCH_BRUSH,
    UI_CMD_SKETCH_CLEAR,
    UI_CMD_MEDIA_OPEN,
    UI_CMD_MEDIA_TITLE,
    UI_CMD_MEDIA_ARTIST,
    UI_CMD_MEDIA_STATE,
    UI_CMD_MEDIA_PROGRESS,
    UI_CMD_MEDIA_VOLUME,
    UI_CMD_MEDIA_CMD,
    UI_CMD_HOME_OPEN,
    UI_CMD_HOME_ROOM,
    UI_CMD_HOME_CLIMATE,
    UI_CMD_HOME_DEVICES,
    UI_CMD_HOME_TOGGLE,
    UI_CMD_TELE_OPEN,
    UI_CMD_TELE_CHAN,
    UI_CMD_TELE_LABEL,
    UI_CMD_TELE_UNIT,
    UI_CMD_TELE_PUSH,
    UI_CMD_TELE_CLEAR,
    UI_CMD_DENGUE_OPEN,
    UI_CMD_DENGUE_POSTAL,
    UI_CMD_DENGUE_CASES_NOW,
    UI_CMD_DENGUE_CASES_PREV,
    UI_CMD_DENGUE_CASES_YEAR,
    UI_CMD_DENGUE_UPDATED,
    UI_CMD_DENGUE_CLUSTERS,
    UI_CMD_DENGUE_SNAPSHOT
#endif
#if SURFACE_NET_PREFS
    , UI_CMD_WEB_OPEN,
    UI_CMD_WEB_URL,
    UI_CMD_WEB_REFRESH_MIN,
    UI_CMD_WEB_RELOAD,
    UI_CMD_WEB_LAUNCH,
    UI_CMD_NEWS_OPEN,
    UI_CMD_NEWS_URL,
    UI_CMD_NEWS_SOURCE,
    UI_CMD_NEWS_REFRESH_MIN,
    UI_CMD_NEWS_LARGE,
    UI_CMD_NEWS_OPEN_NEWS,
    UI_CMD_NEWS_RELOAD,
    UI_CMD_NEWS_LAUNCH
#endif
#if SURFACE_RADIO
    , UI_CMD_RADIO_OPEN,
    UI_CMD_RADIO_PLAYING,
    UI_CMD_RADIO_STATION,
    UI_CMD_RADIO_VOLUME,
    UI_CMD_RADIO_READY,
    UI_CMD_RADIO_COUNTRY
#endif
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
    int      widgets_auto_snap;
    int      widgets_snap_on_release;
    int      widgets_snap_on_enter;
    int      widgets_on_desktop;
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
    surface_weather_status_t    weather;
    surface_stocks_status_t     stocks;
    surface_news_reading_t      news_reading;
#if SURFACE_NET_PREFS
    surface_web_widget_status_t web;
    surface_news_widget_status_t news;
#endif
#if SURFACE_RADIO
    surface_radio_widget_status_t radio;
#endif
#if !SURFACE_EXTERNAL_WIDGETS
    int      slide_open;
    int      slide_playing;
    int      slide_index;
    int      slide_count;
    char     slide_path[128];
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
#endif
    unsigned pkg_count;
    ui_pkg_entry_t pkgs[UI_PKG_MAX];
} ui_snapshot_t;

/** The part of a list's text that a read asks for. */
typedef struct {
    char  *buf;      /**< Receives the part; may be NULL */
    size_t cap;      /**< Bytes @c buf takes */
    size_t offset;   /**< First byte of the text that is wanted */
    size_t total;    /**< Bytes of text rendered so far */
    size_t kept;     /**< Bytes copied to @c buf */
} ui_part_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static ui_snapshot_t snap[2];
static unsigned snap_active;
static unsigned snap_readers[2];
static unsigned snap_ready;
/* The desktop heap's live bytes, sampled with each snapshot on the desktop
 * thread: the allocator answers on the desktop's threads only, and the VFS
 * reader runs on the kernel thread. */
static size_t heap_live_sample;

static ui_cmd_t cmd_ring[UI_CMD_SLOTS];
static unsigned cmd_head;
static unsigned cmd_tail;
#if !SURFACE_EXTERNAL_WIDGETS
static surface_dengue_snapshot_t dengue_stage[2];
static unsigned dengue_stage_idx;
#endif

static const char *const theme_names[] = { "light", "dark", "mono" };
static const char *const dock_names[] = {
    "right", "left", "right-mini", "left-mini", "top", "bottom"
};
static const int icon_steps[] = { 32, 40, 48, 64, 96, 128 };

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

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

/**
 * @brief Add a row that snprintf() formatted into @p row of UI_ROW_MAX bytes
 *        and returned @p wrote for; copy the bytes that lie in the part.
 */
static void part_row(ui_part_t *p, const char *row, int wrote)
{
    size_t len, from;

    if (wrote <= 0) return;
    len = (size_t)wrote < UI_ROW_MAX ? (size_t)wrote : UI_ROW_MAX - 1u;
    from = p->offset > p->total ? p->offset - p->total : 0u;
    if (p->buf != NULL && from < len && p->kept < p->cap) {
        size_t n = len - from;

        if (n > p->cap - p->kept) n = p->cap - p->kept;
        memcpy(p->buf + p->kept, row + from, n);
        p->kept += n;
    }
    p->total += len;
}

/** @brief The part for a read of the whole text into @p buf as a string. */
static ui_part_t part_text(char *buf, size_t cap)
{
    ui_part_t part = { buf, (buf != NULL && cap > 0u) ? cap - 1u : 0u, 0u, 0u, 0u };

    if (cap == 0u) part.buf = NULL;
    return part;
}

/** @brief Terminate the string of a part_text() part; return the text's length. */
static int part_text_end(ui_part_t *p)
{
    if (p->buf != NULL) p->buf[p->kept] = '\0';
    return (int)p->total;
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
    case UI_CMD_WIDGETS_SCREEN:
        (void)tiku_trk_builtin_shell_show_widget_screen(cmd->arg0);
        break;
    case UI_CMD_WIDGETS_SNAP:
        if ((uintptr_t)surface_widget_session_request_snap != 0u) {
            surface_widget_session_request_snap();
        }
        break;
    case UI_CMD_WIDGETS_SNAP_ON_RELEASE:
        if (surface_widget_session_set_snap_on_release) {
            surface_widget_session_set_snap_on_release(cmd->arg0);
        }
        break;
    case UI_CMD_WIDGETS_AUTO_SNAP:
        if ((uintptr_t)surface_widget_session_set_auto_snap != 0u) {
            surface_widget_session_set_auto_snap(cmd->arg0 != 0);
        }
        break;
    case UI_CMD_WIDGETS_SNAP_ON_ENTER:
        if ((uintptr_t)surface_widget_session_set_snap_on_enter != 0u) {
            surface_widget_session_set_snap_on_enter(cmd->arg0 != 0);
        }
        break;
    case UI_CMD_WIDGETS_ON_DESKTOP:
        if ((uintptr_t)surface_widget_session_set_on_desktop != 0u) {
            surface_widget_session_set_on_desktop(cmd->arg0 != 0);
        }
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
#if !SURFACE_EXTERNAL_WIDGETS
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
#endif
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
#if !SURFACE_EXTERNAL_WIDGETS
    case UI_CMD_POMO_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("pomodoro");
        else surface_pomodoro_widget_close();
        break;
    case UI_CMD_POMO_MODE:
        surface_pomodoro_widget_set_mode(cmd->arg0);
        break;
    case UI_CMD_POMO_ACTION:
        surface_pomodoro_widget_action(cmd->arg0);
        break;
    case UI_CMD_POMO_REM:
        surface_pomodoro_widget_set_remaining(cmd->arg0);
        break;
    case UI_CMD_POMO_DONE:
        surface_pomodoro_widget_set_completed(cmd->arg0);
        break;
    case UI_CMD_WCLK_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("worldclock");
        else surface_worldclock_widget_close();
        break;
    case UI_CMD_WCLK_24H:
        surface_worldclock_widget_set_24h(cmd->arg0);
        break;
    case UI_CMD_WCLK_CITIES:
        (void)surface_worldclock_widget_set_cities(cmd->text);
        break;
    case UI_CMD_TIMER_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("timer");
        else surface_timer_widget_close();
        break;
    case UI_CMD_TIMER_SET:
        (void)surface_timer_widget_apply_set(cmd->text);
        break;
    case UI_CMD_TIMER_ACTION:
        (void)surface_timer_widget_apply_action(cmd->text);
        break;
    case UI_CMD_SW_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("stopwatch");
        else surface_stopwatch_widget_close();
        break;
    case UI_CMD_SW_ACTION:
        surface_stopwatch_widget_action(cmd->arg0);
        break;
    case UI_CMD_TODO_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("todo");
        else surface_todo_widget_close();
        break;
    case UI_CMD_TODO_ITEMS:
        (void)surface_todo_widget_set_items(cmd->text);
        break;
    case UI_CMD_TODO_ADD:
        (void)surface_todo_widget_add(cmd->text);
        break;
    case UI_CMD_TODO_TOGGLE:
        (void)surface_todo_widget_toggle(cmd->arg0);
        break;
    case UI_CMD_TODO_CLEAR_DONE:
        surface_todo_widget_clear_done();
        break;
    case UI_CMD_CNT_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("counter");
        else surface_counter_widget_close();
        break;
    case UI_CMD_CNT_ACTIVE:
        surface_counter_widget_set_active(cmd->arg0);
        break;
    case UI_CMD_CNT_VALUE:
        surface_counter_widget_set_value(cmd->arg0);
        break;
    case UI_CMD_CNT_GOAL:
        surface_counter_widget_set_goal(cmd->arg0);
        break;
    case UI_CMD_CNT_SLOTS:
        (void)surface_counter_widget_set_slots(cmd->text);
        break;
    case UI_CMD_SKETCH_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("sketch");
        else surface_sketch_widget_close();
        break;
    case UI_CMD_SKETCH_COLOR:
        surface_sketch_widget_set_color(cmd->arg0);
        break;
    case UI_CMD_SKETCH_BRUSH:
        surface_sketch_widget_set_brush(cmd->arg0);
        break;
    case UI_CMD_SKETCH_CLEAR:
        surface_sketch_widget_clear();
        break;
    case UI_CMD_MEDIA_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("media");
        else surface_media_widget_close();
        break;
    case UI_CMD_MEDIA_TITLE:
        surface_media_widget_set_title(cmd->text);
        break;
    case UI_CMD_MEDIA_ARTIST:
        surface_media_widget_set_artist(cmd->text);
        break;
    case UI_CMD_MEDIA_STATE:
        surface_media_widget_set_state(cmd->arg0);
        break;
    case UI_CMD_MEDIA_PROGRESS:
        surface_media_widget_set_progress(cmd->arg0, cmd->arg1);
        break;
    case UI_CMD_MEDIA_VOLUME:
        surface_media_widget_set_volume(cmd->arg0);
        break;
    case UI_CMD_MEDIA_CMD:
        surface_media_widget_command(cmd->text);
        break;
    case UI_CMD_HOME_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("smarthome");
        else surface_smarthome_widget_close();
        break;
    case UI_CMD_HOME_ROOM:
        surface_smarthome_widget_set_room(cmd->text);
        break;
    case UI_CMD_HOME_CLIMATE:
        surface_smarthome_widget_set_climate(cmd->arg0, cmd->arg1, cmd->arg2);
        break;
    case UI_CMD_HOME_DEVICES:
        (void)surface_smarthome_widget_set_devices(cmd->text);
        break;
    case UI_CMD_HOME_TOGGLE:
        (void)surface_smarthome_widget_toggle(cmd->text);
        break;
    case UI_CMD_TELE_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("telemetry");
        else surface_telemetry_widget_close();
        break;
    case UI_CMD_TELE_CHAN:
        surface_telemetry_widget_set_channel(cmd->arg0);
        break;
    case UI_CMD_TELE_LABEL:
        surface_telemetry_widget_set_label(cmd->text);
        break;
    case UI_CMD_TELE_UNIT:
        surface_telemetry_widget_set_unit(cmd->text);
        break;
    case UI_CMD_TELE_PUSH:
        surface_telemetry_widget_push(cmd->arg0);
        break;
    case UI_CMD_TELE_CLEAR:
        surface_telemetry_widget_clear();
        break;
    case UI_CMD_DENGUE_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("dengue");
        else surface_dengue_widget_close();
        break;
    case UI_CMD_DENGUE_POSTAL:
        (void)surface_dengue_widget_set_postal(cmd->text);
        break;
    case UI_CMD_DENGUE_CASES_NOW:
        surface_dengue_widget_set_cases_now(cmd->arg0);
        break;
    case UI_CMD_DENGUE_CASES_PREV:
        surface_dengue_widget_set_cases_prev_week(cmd->arg0);
        break;
    case UI_CMD_DENGUE_CASES_YEAR:
        surface_dengue_widget_set_cases_year(cmd->arg0);
        break;
    case UI_CMD_DENGUE_UPDATED:
        surface_dengue_widget_set_updated(cmd->text);
        break;
    case UI_CMD_DENGUE_CLUSTERS:
        (void)surface_dengue_widget_set_clusters(cmd->text);
        break;
    case UI_CMD_DENGUE_SNAPSHOT:
        (void)surface_dengue_widget_apply_snapshot(&dengue_stage[cmd->arg0 & 1]);
        break;
#endif
#if SURFACE_NET_PREFS
    case UI_CMD_WEB_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("web");
        else surface_web_widget_close();
        break;
    case UI_CMD_WEB_URL:
        (void)surface_web_widget_set_url(cmd->text);
        break;
    case UI_CMD_WEB_REFRESH_MIN:
        (void)surface_web_widget_set_refresh_min(cmd->arg0);
        break;
    case UI_CMD_WEB_RELOAD:
        surface_web_widget_reload();
        break;
    case UI_CMD_WEB_LAUNCH:
        surface_web_widget_launch_browser();
        break;
    case UI_CMD_NEWS_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("news-widget");
        else surface_news_widget_close();
        break;
    case UI_CMD_NEWS_URL:
        (void)surface_news_widget_set_url(cmd->text);
        break;
    case UI_CMD_NEWS_SOURCE:
        (void)surface_news_widget_set_source_index(cmd->arg0);
        break;
    case UI_CMD_NEWS_REFRESH_MIN:
        (void)surface_news_widget_set_refresh_min(cmd->arg0);
        break;
    case UI_CMD_NEWS_LARGE:
        surface_news_widget_set_large(cmd->arg0);
        break;
    case UI_CMD_NEWS_OPEN_NEWS:
        surface_news_widget_set_open_news(cmd->arg0);
        break;
    case UI_CMD_NEWS_RELOAD:
        surface_news_widget_reload();
        break;
    case UI_CMD_NEWS_LAUNCH:
        surface_news_widget_launch_news();
        break;
#endif
#if SURFACE_RADIO
    case UI_CMD_RADIO_OPEN:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("radio-widget");
        else surface_radio_widget_close();
        break;
    case UI_CMD_RADIO_PLAYING:
        if (cmd->arg0) (void)tiku_trk_builtin_shell_launch("radio-widget");
        surface_radio_widget_play(cmd->arg0);
        break;
    case UI_CMD_RADIO_STATION:
        surface_radio_widget_station(cmd->text);
        break;
    case UI_CMD_RADIO_VOLUME:
        surface_radio_widget_volume(cmd->arg0);
        break;
    case UI_CMD_RADIO_READY:
        surface_radio_widget_ready();
        break;
    case UI_CMD_RADIO_COUNTRY:
        surface_radio_widget_country(cmd->text);
        break;
#endif
    default:
        break;
    }
}

int surface_ui_vfs_pending(void)
{
    return __atomic_load_n(&cmd_head, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&cmd_tail, __ATOMIC_ACQUIRE);
}

#if defined(TIKU_SURFACE_TIKUOS) && TIKU_SURFACE_TIKUOS
static uint64_t next_snap_us;
#endif

void surface_ui_vfs_poll(void)
{
    unsigned tail = __atomic_load_n(&cmd_tail, __ATOMIC_RELAXED);
    unsigned head = __atomic_load_n(&cmd_head, __ATOMIC_ACQUIRE);
    unsigned next;
    int ran_cmd = 0;
    surface_mouse_settings_t ms;

    while (tail != head) {
        exec_cmd(&cmd_ring[tail % UI_CMD_SLOTS]);
        tail++;
        ran_cmd = 1;
        __atomic_store_n(&cmd_tail, tail, __ATOMIC_RELEASE);
    }
#if defined(TIKU_SURFACE_TIKUOS) && TIKU_SURFACE_TIKUOS
    {
        uint64_t now = surface_desktop_now_us();

        /* Keep commands immediate. During motion a periodic snapshot can
         * wait up to 350 ms past its usual 150 ms deadline. */
        if (!ran_cmd && __atomic_load_n(&snap_ready, __ATOMIC_RELAXED) != 0u) {
            if (now < next_snap_us ||
                (now - next_snap_us < 350000u && surface_host_motion_recent(now))) {
                return;
            }
        }
        next_snap_us = now + 150000u;
    }
#else
    (void)ran_cmd;
#endif
    next = __atomic_load_n(&snap_active, __ATOMIC_RELAXED) ^ 1u;
    if (__atomic_load_n(&snap_readers[next], __ATOMIC_ACQUIRE) != 0u) {
        return;
    }
    if (!tiku_trk_builtin_shell_snapshot(&snap[next].shell)) {
        return;
    }
    __atomic_store_n(&heap_live_sample, surface_os_desktop_heap_live(), __ATOMIC_RELAXED);
    if ((uintptr_t)surface_builtins_tray_sync != 0u) {
        surface_builtins_tray_sync(&snap[next].shell);
    }
    snap[next].touch_magnifier = surface_touch_magnifier() != 0;
    snap[next].keyboard_visible =
        (uintptr_t)surface_keyboard_height != 0u &&
        surface_keyboard_height() > 0;
    snap[next].widgets_snap_on_release =
        !tiku_trk_builtin_widget_snap_on_release ||
        tiku_trk_builtin_widget_snap_on_release();
    snap[next].widgets_auto_snap =
        (uintptr_t)surface_widget_session_auto_snap != 0u &&
        surface_widget_session_auto_snap() != 0;
    snap[next].widgets_snap_on_enter =
        (uintptr_t)surface_widget_session_snap_on_enter != 0u &&
        surface_widget_session_snap_on_enter() != 0;
    snap[next].widgets_on_desktop =
        (uintptr_t)tiku_trk_builtin_widgets_on_desktop != 0u &&
        tiku_trk_builtin_widgets_on_desktop() != 0;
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
    surface_weather_widget_status(&snap[next].weather);
    surface_stocks_widget_status(&snap[next].stocks);
    if (surface_news_reading) surface_news_reading(&snap[next].news_reading);
#if SURFACE_NET_PREFS
    surface_web_widget_status(&snap[next].web);
    surface_news_widget_status(&snap[next].news);
#endif
#if SURFACE_RADIO
    surface_radio_widget_status(&snap[next].radio);
#endif
#if !SURFACE_EXTERNAL_WIDGETS
    surface_slideshow_widget_status(&snap[next].slide_open,
                                    &snap[next].slide_playing,
                                    &snap[next].slide_index,
                                    &snap[next].slide_count,
                                    snap[next].slide_path,
                                    sizeof snap[next].slide_path);
    surface_dengue_widget_status(&snap[next].dengue);
    surface_pomodoro_widget_status(&snap[next].pomo);
    surface_worldclock_widget_status(&snap[next].wclk);
    surface_timer_widget_status(&snap[next].timer);
    surface_stopwatch_widget_status(&snap[next].sw);
    surface_todo_widget_status(&snap[next].todo);
    surface_counter_widget_status(&snap[next].cnt);
    surface_sketch_widget_status(&snap[next].sketch);
    surface_media_widget_status(&snap[next].media);
    surface_smarthome_widget_status(&snap[next].home);
    surface_telemetry_widget_status(&snap[next].tele);
#endif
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
#if defined(TIKU_SURFACE_TIKUOS) && TIKU_SURFACE_TIKUOS
    next_snap_us = 0u;
#endif
    cmd_head = 0u;
    cmd_tail = 0u;
#if !SURFACE_EXTERNAL_WIDGETS
    memset(dengue_stage, 0, sizeof dengue_stage);
    dengue_stage_idx = 0u;
#endif
    if ((uintptr_t)surface_widget_session_reset != 0u) {
        surface_widget_session_reset();
    }
}

static int cur_widget_mode(const ui_snapshot_t *s) { return s->shell.widget_mode; }
static int cur_widget_screen(const ui_snapshot_t *s) { return s->shell.widget_screen + 1; }
static int cur_snap_on_release(const ui_snapshot_t *s) { return s->widgets_snap_on_release; }
static int cur_widgets_auto_snap(const ui_snapshot_t *s) { return s->widgets_auto_snap; }
static int cur_snap_on_enter(const ui_snapshot_t *s) { return s->widgets_snap_on_enter; }
static int cur_on_desktop(const ui_snapshot_t *s) { return s->widgets_on_desktop; }
static int cur_touch_mag(const ui_snapshot_t *s) { return s->touch_magnifier; }
static int cur_deskbar_clock(const ui_snapshot_t *s) { return s->shell.deskbar_clock; }
static int cur_menubar(const ui_snapshot_t *s) { return s->shell.global_menubar; }
static int cur_motion(const ui_snapshot_t *s) { return s->shell.reduce_motion; }
static int cur_clock_open(const ui_snapshot_t *s) { return s->clock_open; }
static int cur_clock_sec(const ui_snapshot_t *s) { return s->clock_seconds; }
static int cur_cal_open(const ui_snapshot_t *s) { return s->cal_open; }
static int cur_notes_open(const ui_snapshot_t *s) { return s->notes_open; }
static int cur_weather_open(const ui_snapshot_t *s) { return s->weather.open; }
static int cur_weather_hourly_open(const ui_snapshot_t *s) { return s->weather.hourly_open; }
static int cur_stocks_open(const ui_snapshot_t *s) { return s->stocks.open; }
static int cur_stocks_expanded(const ui_snapshot_t *s) { return s->stocks.expanded; }
#if !SURFACE_EXTERNAL_WIDGETS
static int cur_slide_open(const ui_snapshot_t *s) { return s->slide_open; }
static int cur_slide_playing(const ui_snapshot_t *s) { return s->slide_playing; }
static int cur_pomo_open(const ui_snapshot_t *s) { return s->pomo.open; }
static int cur_wclk_open(const ui_snapshot_t *s) { return s->wclk.open; }
static int cur_timer_open(const ui_snapshot_t *s) { return s->timer.open; }
static int cur_sw_open(const ui_snapshot_t *s) { return s->sw.open; }
static int cur_todo_open(const ui_snapshot_t *s) { return s->todo.open; }
static int cur_cnt_open(const ui_snapshot_t *s) { return s->cnt.open; }
static int cur_sketch_open(const ui_snapshot_t *s) { return s->sketch.open; }
static int cur_media_open(const ui_snapshot_t *s) { return s->media.open; }
static int cur_home_open(const ui_snapshot_t *s) { return s->home.open; }
static int cur_tele_open(const ui_snapshot_t *s) { return s->tele.open; }
static int cur_dengue_open(const ui_snapshot_t *s) { return s->dengue.open; }
#endif
#if SURFACE_NET_PREFS
static int cur_web_open(const ui_snapshot_t *s) { return s->web.open; }
static int cur_news_open(const ui_snapshot_t *s) { return s->news.open; }
#endif
#if SURFACE_RADIO
static int cur_radio_open(const ui_snapshot_t *s) { return s->radio.open; }
static int cur_radio_playing(const ui_snapshot_t *s) { return s->radio.playing; }
#endif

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

int surface_ui_write_widgets_snap(const char *buf, size_t len)
{
    ui_cmd_t cmd;
    size_t n = 0u;

    if (!trim_text(buf, len, &n) || n == 0u) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WIDGETS_SNAP;
    return cmd_push(&cmd);
}

/** @brief Read a placement setting from the latest desktop snapshot. */
static int read_placement(char *buf, size_t cap, int (*value)(const ui_snapshot_t *))
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = value(s);
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_read_widgets_snap_on_release(char *buf, size_t cap)
{
    return read_placement(buf, cap, cur_snap_on_release);
}

int surface_ui_write_widgets_snap_on_release(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WIDGETS_SNAP_ON_RELEASE, buf, len,
                           cur_snap_on_release);
}

int surface_ui_read_widgets_screen(char *buf, size_t cap)
{
    return read_placement(buf, cap, cur_widget_screen);
}

int surface_ui_write_widgets_screen(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t screen = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, TIKU_WINDOW_MAX, &screen) ||
        screen == 0u) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_WIDGETS_SCREEN;
    cmd.arg0 = (int)screen - 1;
    return cmd_push(&cmd);
}

int surface_ui_read_widgets_auto_snap(char *buf, size_t cap)
{
    return read_placement(buf, cap, cur_widgets_auto_snap);
}

int surface_ui_write_widgets_auto_snap(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WIDGETS_AUTO_SNAP, buf, len,
                           cur_widgets_auto_snap);
}

int surface_ui_read_widgets_snap_on_enter(char *buf, size_t cap)
{
    return read_placement(buf, cap, cur_snap_on_enter);
}

int surface_ui_write_widgets_snap_on_enter(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WIDGETS_SNAP_ON_ENTER, buf, len,
                           cur_snap_on_enter);
}

int surface_ui_read_widgets_on_desktop(char *buf, size_t cap)
{
    return read_placement(buf, cap, cur_on_desktop);
}

int surface_ui_write_widgets_on_desktop(const char *buf, size_t len)
{
    return push_toggle_cmd(UI_CMD_WIDGETS_ON_DESKTOP, buf, len,
                           cur_on_desktop);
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
        "stack=%lu/%lu jobs=%lu/%lu store=%lu heap_live=%lu scan_gen=%lu\n",
        (unsigned long)m.psram, (unsigned long)m.tier, (unsigned long)m.spare,
        (unsigned long)m.span, (unsigned long)m.heap, (unsigned long)m.frames,
        (unsigned long)m.stack_used, (unsigned long)m.stack,
        (unsigned long)m.jobs_used, (unsigned long)m.jobs,
        (unsigned long)m.top_store,
        (unsigned long)__atomic_load_n(&heap_live_sample, __ATOMIC_RELAXED),
        (unsigned long)m.scan_gen);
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

/** @brief Render the rows of the launch list into @p part. */
static void launch_render(ui_part_t *part)
{
    char row[UI_ROW_MAX];
    int count = 0;
    const tiku_trk_builtin_t *list = tiku_trk_builtins(&count);

    for (int i = 0; list && i < count; i++) {
        if (!list[i].id || !list[i].name) continue;
        part_row(part, row, snprintf(row, sizeof row, "%s\t%s\t%s\n", list[i].id,
                                     list[i].category ? list[i].category : "-",
                                     list[i].name));
    }
#if TIKU_SHELL_PACKAGE_HOST
    {
        const ui_snapshot_t *s = NULL;
        int slot = snap_acquire(&s);
        if (slot >= 0 && s != NULL) {
            for (unsigned i = 0u; i < s->pkg_count; i++) {
                part_row(part, row, snprintf(row, sizeof row, "%s\t%s\t%s\n",
                                             s->pkgs[i].id, s->pkgs[i].category,
                                             s->pkgs[i].name));
            }
            snap_release(slot);
        }
    }
#endif
}

int surface_ui_read_launch(char *buf, size_t cap)
{
    ui_part_t part = part_text(buf, cap);

    launch_render(&part);
    return part_text_end(&part);
}

int surface_ui_read_launch_at(uint32_t offset, char *buf, size_t cap, uint32_t *total)
{
    ui_part_t part = { buf, cap, offset, 0u, 0u };

    launch_render(&part);
    *total = (uint32_t)part.total;
    return (int)part.kept;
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

/** @brief Render the rows of the window list into @p part; 0 or EIO. */
static int windows_list_render(ui_part_t *part)
{
    char row[UI_ROW_MAX];
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);

    if (slot < 0) return SURFACE_UI_EIO;
    for (int i = 0; i < s->shell.win_count; i++) {
        const tiku_trk_builtin_win_t *w = &s->shell.wins[i];

        part_row(part, row, snprintf(row, sizeof row,
                                     "%lu\t%u\t%u\t%d,%d,%d,%d\t%u\t%u\t%s\n",
                                     (unsigned long)w->id, (unsigned)w->focused,
                                     (unsigned)w->minimized, w->frame.x, w->frame.y,
                                     w->frame.w, w->frame.h, (unsigned)w->hidden,
                                     (unsigned)w->widget, w->title));
    }
    snap_release(slot);
    return 0;
}

int surface_ui_read_windows_list(char *buf, size_t cap)
{
    ui_part_t part = part_text(buf, cap);
    int rc = windows_list_render(&part);

    return rc < 0 ? rc : part_text_end(&part);
}

int surface_ui_read_windows_list_at(uint32_t offset, char *buf, size_t cap,
                                    uint32_t *total)
{
    ui_part_t part = { buf, cap, offset, 0u, 0u };
    int rc = windows_list_render(&part);

    if (rc < 0) return rc;
    *total = (uint32_t)part.total;
    return (int)part.kept;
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

#if !SURFACE_EXTERNAL_WIDGETS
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
#endif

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

int surface_ui_read_weather_radar(char *buf, size_t cap)
{
    static const char *const states[] = { "idle", "fetching", "decoding", "ready", "cached", "error" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    weather_radar_status_t r;
    unsigned view;
    char fixture[64];

    if (slot < 0) return SURFACE_UI_EIO;
    r = s->weather.radar;
    view = s->weather.radar_view;
    snap_release(slot);
    if (!surface_fixture_package || !surface_fixture_package(fixture, sizeof fixture))
        strcpy(fixture, "none");
    return snprintf(buf, cap, "schema=1 view=%s state=%s live_images=%u jobs=%u fixture=%s\n",
                    view ? "radar" : "forecast",
                    r.state < sizeof states / sizeof states[0] ? states[r.state] : "error",
                    (unsigned)r.live_images, (unsigned)r.jobs, fixture);
}

int surface_ui_read_news_state(char *buf, size_t cap)
{
    static const char *const photo[] = { "idle", "loading", "ready", "error" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    surface_news_reading_t r;

    if (slot < 0) return SURFACE_UI_EIO;
    r = s->news_reading;
    snap_release(slot);
    return snprintf(buf, cap,
                    "schema=1 article=%ld scroll_y=%ld anchor_line=%ld anchor_y=%ld "
                    "photo_state=%s photo_h=%ld\n",
                    (long)r.article, (long)r.scroll_y, (long)r.anchor_line, (long)r.anchor_y,
                    r.photo_state < sizeof photo / sizeof photo[0] ? photo[r.photo_state] : "error",
                    (long)r.photo_h);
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

/** @brief Read one boolean flag field from the published UI snapshot. */
static int read_flag(char *buf, size_t cap, int (*fn)(const ui_snapshot_t *))
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    int v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = fn(s) != 0;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

/** @brief Validate printable single-line text and queue a text command. */
static int push_str_cmd(ui_cmd_kind_t kind, const char *buf, size_t len,
                        size_t max_len, int allow_empty)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || (!allow_empty && n == 0u) ||
        n >= max_len || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (c < 0x20u || c == 0x7fu) return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = kind;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

/** @brief Queue one integer-argument command. */
static int push_int_cmd(ui_cmd_kind_t kind, int a0)
{
    ui_cmd_t cmd;

    memset(&cmd, 0, sizeof cmd);
    cmd.kind = kind;
    cmd.arg0 = a0;
    return cmd_push(&cmd);
}

#if !SURFACE_EXTERNAL_WIDGETS
/*---------------------------------------------------------------------------*/
/* POMODORO VFS HANDLERS                                                     */
/*---------------------------------------------------------------------------*/

int surface_ui_read_pomodoro_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_pomo_open); }
int surface_ui_write_pomodoro_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_POMO_OPEN, buf, len, cur_pomo_open); }

int surface_ui_read_pomodoro_mode(char *buf, size_t cap)
{
    static const char *const names[3] = { "focus", "short", "long" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), m;

    if (slot < 0) return SURFACE_UI_EIO;
    m = s->pomo.mode;
    snap_release(slot);
    if (m < 0 || m > 2) m = 0;
    return snprintf(buf, cap, "%s\n", names[m]);
}

int surface_ui_write_pomodoro_mode(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if (n == 5u && memcmp(buf, "focus", 5u) == 0) return push_int_cmd(UI_CMD_POMO_MODE, 0);
    if (n == 5u && memcmp(buf, "short", 5u) == 0) return push_int_cmd(UI_CMD_POMO_MODE, 1);
    if (n == 4u && memcmp(buf, "long", 4u) == 0)  return push_int_cmd(UI_CMD_POMO_MODE, 2);
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_pomodoro_state(char *buf, size_t cap)
{
    static const char *const names[4] = { "idle", "running", "paused", "done" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), st;

    if (slot < 0) return SURFACE_UI_EIO;
    st = s->pomo.state & 3;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", names[st]);
}

int surface_ui_write_pomodoro_state(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if (n == 5u && memcmp(buf, "pause", 5u) == 0)  return push_int_cmd(UI_CMD_POMO_ACTION, 0);
    if (n == 5u && memcmp(buf, "start", 5u) == 0)  return push_int_cmd(UI_CMD_POMO_ACTION, 1);
    if (n == 5u && memcmp(buf, "reset", 5u) == 0)  return push_int_cmd(UI_CMD_POMO_ACTION, 2);
    if ((n == 6u && memcmp(buf, "toggle", 6u) == 0) || (n == 1u && buf[0] == 't')) {
        return push_int_cmd(UI_CMD_POMO_ACTION, 3);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_pomodoro_remaining(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), rem;

    if (slot < 0) return SURFACE_UI_EIO;
    rem = s->pomo.remaining_sec;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", rem);
}

int surface_ui_write_pomodoro_remaining(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 7200u, &v) || v < 1u) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_POMO_REM, (int)v);
}

int surface_ui_read_pomodoro_completed(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->pomo.completed;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", c);
}

int surface_ui_write_pomodoro_completed(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 999u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_POMO_DONE, (int)v);
}

int surface_ui_read_pomodoro_summary(char *buf, size_t cap)
{
    static const char *const mnames[3] = { "focus", "short", "long" };
    static const char *const snames[4] = { "idle", "running", "paused", "done" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "mode=%s state=%s remaining=%ds completed=%d\n",
                 mnames[s->pomo.mode % 3], snames[s->pomo.state & 3],
                 s->pomo.remaining_sec, s->pomo.completed);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* WORLD CLOCK VFS HANDLERS                                                  */
/*---------------------------------------------------------------------------*/

int surface_ui_read_worldclock_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_wclk_open); }
int surface_ui_write_worldclock_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_WCLK_OPEN, buf, len, cur_wclk_open); }

int surface_ui_read_worldclock_format(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), f;

    if (slot < 0) return SURFACE_UI_EIO;
    f = s->wclk.use_24h;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", f ? "24h" : "12h");
}

int surface_ui_write_worldclock_format(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if (n == 3u && memcmp(buf, "24h", 3u) == 0) return push_int_cmd(UI_CMD_WCLK_24H, 1);
    if (n == 3u && memcmp(buf, "12h", 3u) == 0) return push_int_cmd(UI_CMD_WCLK_24H, 0);
    if (n == 1u && buf[0] == 't') {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s), v;
        if (slot < 0) return SURFACE_UI_EIO;
        v = !s->wclk.use_24h;
        snap_release(slot);
        return push_int_cmd(UI_CMD_WCLK_24H, v);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_worldclock_cities(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->wclk.cities);
    snap_release(slot);
    return n;
}

int surface_ui_write_worldclock_cities(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n) || !surface_worldclock_validate_cities(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_WCLK_CITIES, buf, len, sizeof snap[0].wclk.cities, 0);
}

int surface_ui_read_worldclock_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "format=%s %s\n",
                 s->wclk.use_24h ? "24h" : "12h", s->wclk.summary);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* TIMERS VFS HANDLERS                                                       */
/*---------------------------------------------------------------------------*/

int surface_ui_read_timer_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_timer_open); }
int surface_ui_write_timer_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_TIMER_OPEN, buf, len, cur_timer_open); }

int surface_ui_read_timer_slots(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->timer.slots);
    snap_release(slot);
    return n;
}

int surface_ui_write_timer_set(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n) || !surface_timer_validate_set(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_TIMER_SET, buf, len, 64u, 0);
}

int surface_ui_write_timer_action(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n) || !surface_timer_validate_action(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_TIMER_ACTION, buf, len, 32u, 0);
}

int surface_ui_read_timer_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "running=%d done=%d %s\n",
                 s->timer.running_count, s->timer.done_count, s->timer.slots);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* STOPWATCH VFS HANDLERS                                                    */
/*---------------------------------------------------------------------------*/

int surface_ui_read_stopwatch_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_sw_open); }
int surface_ui_write_stopwatch_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_SW_OPEN, buf, len, cur_sw_open); }

int surface_ui_read_stopwatch_state(char *buf, size_t cap)
{
    static const char *const names[3] = { "idle", "running", "paused" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), st;

    if (slot < 0) return SURFACE_UI_EIO;
    st = s->sw.state;
    snap_release(slot);
    if (st < 0 || st > 2) st = 0;
    return snprintf(buf, cap, "%s\n", names[st]);
}

int surface_ui_write_stopwatch_state(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if ((n == 4u && memcmp(buf, "stop", 4u) == 0) ||
        (n == 5u && memcmp(buf, "pause", 5u) == 0)) return push_int_cmd(UI_CMD_SW_ACTION, 0);
    if (n == 5u && memcmp(buf, "start", 5u) == 0)   return push_int_cmd(UI_CMD_SW_ACTION, 1);
    if (n == 5u && memcmp(buf, "reset", 5u) == 0)   return push_int_cmd(UI_CMD_SW_ACTION, 2);
    if ((n == 6u && memcmp(buf, "toggle", 6u) == 0) || (n == 1u && buf[0] == 't')) {
        return push_int_cmd(UI_CMD_SW_ACTION, 3);
    }
    if (n == 3u && memcmp(buf, "lap", 3u) == 0)     return push_int_cmd(UI_CMD_SW_ACTION, 4);
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_stopwatch_elapsed(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint32_t ms;

    if (slot < 0) return SURFACE_UI_EIO;
    ms = s->sw.elapsed_ms;
    snap_release(slot);
    return snprintf(buf, cap, "%lu\n", (unsigned long)ms);
}

int surface_ui_read_stopwatch_laps(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->sw.laps[0] ? s->sw.laps : "none");
    snap_release(slot);
    return n;
}

int surface_ui_read_stopwatch_summary(char *buf, size_t cap)
{
    static const char *const names[3] = { "idle", "running", "paused" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "state=%s elapsed_ms=%lu laps=%d\n",
                 names[s->sw.state % 3], (unsigned long)s->sw.elapsed_ms,
                 s->sw.lap_count);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* CHECKLIST VFS HANDLERS                                                    */
/*---------------------------------------------------------------------------*/

int surface_ui_read_todo_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_todo_open); }
int surface_ui_write_todo_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_TODO_OPEN, buf, len, cur_todo_open); }

int surface_ui_read_todo_items(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->todo.items);
    snap_release(slot);
    return n;
}

int surface_ui_write_todo_items(const char *buf, size_t len)
{
    size_t n = 0u;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || n >= sizeof cmd.text) {
        return SURFACE_UI_EINVAL;
    }
    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)buf[i];
        if ((c < 0x20u && c != '\n') || c == 0x7fu) return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_TODO_ITEMS;
    memcpy(cmd.text, buf, n);
    cmd.text[n] = '\0';
    cmd.len = n;
    return cmd_push(&cmd);
}

int surface_ui_write_todo_add(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_TODO_ADD, buf, len, 28u, 0); }

int surface_ui_write_todo_toggle(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t idx = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 7u, &idx) || idx < 1u) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_TODO_TOGGLE, (int)idx);
}

int surface_ui_write_todo_clear_done(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_bool(buf, n, &v) || !v) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_TODO_CLEAR_DONE, 1);
}

int surface_ui_read_todo_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "done=%d/%d %s\n",
                 s->todo.done_count, s->todo.count, s->todo.items);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* TALLY COUNTER VFS HANDLERS                                                */
/*---------------------------------------------------------------------------*/

int surface_ui_read_counter_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_cnt_open); }
int surface_ui_write_counter_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_CNT_OPEN, buf, len, cur_cnt_open); }

int surface_ui_read_counter_active(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), a;

    if (slot < 0) return SURFACE_UI_EIO;
    a = s->cnt.active;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", a);
}

int surface_ui_write_counter_active(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 4u, &v) || v < 1u) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_CNT_ACTIVE, (int)v);
}

int surface_ui_read_counter_value(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->cnt.value;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_counter_value(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_i32(buf, n, -9999, 99999, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_CNT_VALUE, v);
}

int surface_ui_read_counter_goal(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), g;

    if (slot < 0) return SURFACE_UI_EIO;
    g = s->cnt.goal;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", g);
}

int surface_ui_write_counter_goal(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 99999u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_CNT_GOAL, (int)v);
}

int surface_ui_read_counter_slots(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->cnt.slots);
    snap_release(slot);
    return n;
}

int surface_ui_write_counter_slots(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n) || !surface_counter_validate_slots(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_CNT_SLOTS, buf, len, sizeof snap[0].cnt.slots, 0);
}

int surface_ui_read_counter_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "active=%s(%d/%d) step=%d %s\n",
                 s->cnt.name, s->cnt.value, s->cnt.goal,
                 s->cnt.step, s->cnt.slots);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* SKETCHPAD VFS HANDLERS                                                    */
/*---------------------------------------------------------------------------*/

static const char *const sketch_color_names[6] = {
    "ink", "blue", "red", "green", "amber", "eraser"
};

int surface_ui_read_sketch_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_sketch_open); }
int surface_ui_write_sketch_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_SKETCH_OPEN, buf, len, cur_sketch_open); }

int surface_ui_read_sketch_color(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->sketch.color;
    snap_release(slot);
    if (c < 0 || c > 5) c = 0;
    return snprintf(buf, cap, "%s\n", sketch_color_names[c]);
}

int surface_ui_write_sketch_color(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    if (parse_u32(buf, n, 5u, &v)) return push_int_cmd(UI_CMD_SKETCH_COLOR, (int)v);
    for (int i = 0; i < 6; i++) {
        if (strlen(sketch_color_names[i]) == n &&
            memcmp(buf, sketch_color_names[i], n) == 0) {
            return push_int_cmd(UI_CMD_SKETCH_COLOR, i);
        }
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_sketch_brush(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), b;

    if (slot < 0) return SURFACE_UI_EIO;
    b = s->sketch.brush;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", b >= 2 ? "thick" : "thin");
}

int surface_ui_write_sketch_brush(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if ((n == 4u && memcmp(buf, "thin", 4u) == 0) || (n == 1u && buf[0] == '1')) {
        return push_int_cmd(UI_CMD_SKETCH_BRUSH, 1);
    }
    if ((n == 5u && memcmp(buf, "thick", 5u) == 0) || (n == 1u && buf[0] == '2')) {
        return push_int_cmd(UI_CMD_SKETCH_BRUSH, 2);
    }
    if (n == 1u && buf[0] == 't') {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s), b;
        if (slot < 0) return SURFACE_UI_EIO;
        b = s->sketch.brush >= 2 ? 1 : 2;
        snap_release(slot);
        return push_int_cmd(UI_CMD_SKETCH_BRUSH, b);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_sketch_strokes(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint32_t st;

    if (slot < 0) return SURFACE_UI_EIO;
    st = s->sketch.strokes;
    snap_release(slot);
    return snprintf(buf, cap, "%lu\n", (unsigned long)st);
}

int surface_ui_write_sketch_clear(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_bool(buf, n, &v) || !v) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_SKETCH_CLEAR, 1);
}

/*---------------------------------------------------------------------------*/
/* NOW PLAYING / MEDIA VFS HANDLERS                                          */
/*---------------------------------------------------------------------------*/

int surface_ui_read_media_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_media_open); }
int surface_ui_write_media_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_MEDIA_OPEN, buf, len, cur_media_open); }

int surface_ui_read_media_title(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->media.title);
    snap_release(slot);
    return n;
}

int surface_ui_write_media_title(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_MEDIA_TITLE, buf, len, sizeof snap[0].media.title, 0); }

int surface_ui_read_media_artist(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->media.artist);
    snap_release(slot);
    return n;
}

int surface_ui_write_media_artist(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_MEDIA_ARTIST, buf, len, sizeof snap[0].media.artist, 0); }

int surface_ui_read_media_state(char *buf, size_t cap)
{
    static const char *const names[3] = { "stopped", "playing", "paused" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), st;

    if (slot < 0) return SURFACE_UI_EIO;
    st = s->media.state;
    snap_release(slot);
    if (st < 0 || st > 2) st = 0;
    return snprintf(buf, cap, "%s\n", names[st]);
}

int surface_ui_write_media_state(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if (n == 7u && memcmp(buf, "stopped", 7u) == 0) return push_int_cmd(UI_CMD_MEDIA_STATE, 0);
    if (n == 7u && memcmp(buf, "playing", 7u) == 0) return push_int_cmd(UI_CMD_MEDIA_STATE, 1);
    if (n == 6u && memcmp(buf, "paused", 6u) == 0)  return push_int_cmd(UI_CMD_MEDIA_STATE, 2);
    if (n == 1u && buf[0] == 't')                   return push_int_cmd(UI_CMD_MEDIA_STATE, 3);
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_media_progress(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%d/%d\n", s->media.pos_sec, s->media.dur_sec);
    snap_release(slot);
    return n;
}

int surface_ui_write_media_progress(const char *buf, size_t len)
{
    size_t n = 0u;
    int pos = 0, dur = 0;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) ||
        !surface_media_validate_progress(buf, n, &pos, &dur)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_MEDIA_PROGRESS;
    cmd.arg0 = pos;
    cmd.arg1 = dur;
    return cmd_push(&cmd);
}

int surface_ui_read_media_volume(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->media.volume;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_media_volume(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 100u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_MEDIA_VOLUME, (int)v);
}

int surface_ui_read_media_command(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->media.command);
    snap_release(slot);
    return n;
}

int surface_ui_write_media_command(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if ((n == 4u && memcmp(buf, "play", 4u) == 0) ||
        (n == 5u && memcmp(buf, "pause", 5u) == 0) ||
        (n == 4u && memcmp(buf, "next", 4u) == 0) ||
        (n == 4u && memcmp(buf, "prev", 4u) == 0) ||
        (n == 5u && memcmp(buf, "clear", 5u) == 0)) {
        return push_str_cmd(UI_CMD_MEDIA_CMD, buf, len, sizeof snap[0].media.command, 0);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_media_summary(char *buf, size_t cap)
{
    static const char *const names[3] = { "stopped", "playing", "paused" };
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "state=%s title=%s artist=%s pos=%d/%d vol=%d%% cmd=%s\n",
                 names[s->media.state % 3], s->media.title, s->media.artist,
                 s->media.pos_sec, s->media.dur_sec, s->media.volume,
                 s->media.command);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* SMART HOME VFS HANDLERS                                                   */
/*---------------------------------------------------------------------------*/

int surface_ui_read_smarthome_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_home_open); }
int surface_ui_write_smarthome_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_HOME_OPEN, buf, len, cur_home_open); }

int surface_ui_read_smarthome_room(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->home.room);
    snap_release(slot);
    return n;
}

int surface_ui_write_smarthome_room(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_HOME_ROOM, buf, len, sizeof snap[0].home.room, 0); }

int surface_ui_read_smarthome_climate(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%d:%d:%d\n",
                 s->home.temp_c, s->home.humidity, s->home.co2_ppm);
    snap_release(slot);
    return n;
}

int surface_ui_write_smarthome_climate(const char *buf, size_t len)
{
    size_t n = 0u;
    int t = 0, h = 0, c = 0;
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) ||
        !surface_smarthome_validate_climate(buf, n, &t, &h, &c)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_HOME_CLIMATE;
    cmd.arg0 = t;
    cmd.arg1 = h;
    cmd.arg2 = c;
    return cmd_push(&cmd);
}

int surface_ui_read_smarthome_devices(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->home.devices);
    snap_release(slot);
    return n;
}

int surface_ui_write_smarthome_devices(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n) ||
        !surface_smarthome_validate_devices(buf, n)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_HOME_DEVICES, buf, len, sizeof snap[0].home.devices, 0);
}

int surface_ui_write_smarthome_toggle(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_HOME_TOGGLE, buf, len, 24u, 0); }

int surface_ui_read_smarthome_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "room=%s temp=%dC hum=%d%% co2=%dppm active=%d %s\n",
                 s->home.room, s->home.temp_c, s->home.humidity,
                 s->home.co2_ppm, s->home.active_count, s->home.devices);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* TELEMETRY SPARKLINE VFS HANDLERS                                          */
/*---------------------------------------------------------------------------*/

int surface_ui_read_telemetry_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_tele_open); }
int surface_ui_write_telemetry_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_TELE_OPEN, buf, len, cur_tele_open); }

int surface_ui_read_telemetry_channel(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), ch;

    if (slot < 0) return SURFACE_UI_EIO;
    ch = s->tele.channel;
    snap_release(slot);
    return snprintf(buf, cap, "%s\n", ch ? "custom" : "heap");
}

int surface_ui_write_telemetry_channel(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n)) return SURFACE_UI_EINVAL;
    if (n == 4u && memcmp(buf, "heap", 4u) == 0)   return push_int_cmd(UI_CMD_TELE_CHAN, 0);
    if (n == 6u && memcmp(buf, "custom", 6u) == 0) return push_int_cmd(UI_CMD_TELE_CHAN, 1);
    if (n == 1u && buf[0] == 't') {
        const ui_snapshot_t *s;
        int slot = snap_acquire(&s), ch;
        if (slot < 0) return SURFACE_UI_EIO;
        ch = !s->tele.channel;
        snap_release(slot);
        return push_int_cmd(UI_CMD_TELE_CHAN, ch);
    }
    return SURFACE_UI_EINVAL;
}

int surface_ui_read_telemetry_label(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->tele.label);
    snap_release(slot);
    return n;
}

int surface_ui_write_telemetry_label(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_TELE_LABEL, buf, len, sizeof snap[0].tele.label, 0); }

int surface_ui_read_telemetry_unit(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->tele.unit);
    snap_release(slot);
    return n;
}

int surface_ui_write_telemetry_unit(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_TELE_UNIT, buf, len, sizeof snap[0].tele.unit, 1); }

int surface_ui_read_telemetry_value(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->tele.latest;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", v);
}

int surface_ui_write_telemetry_push(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_i32(buf, n, -1000000, 1000000, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_TELE_PUSH, v);
}

int surface_ui_write_telemetry_clear(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_bool(buf, n, &v) || !v) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_TELE_CLEAR, 1);
}

int surface_ui_read_telemetry_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "channel=%s label=%s latest=%d%s min=%d max=%d count=%d\n",
                 s->tele.channel ? "custom" : "heap", s->tele.label,
                 s->tele.latest, s->tele.unit, s->tele.min_val,
                 s->tele.max_val, s->tele.count);
    snap_release(slot);
    return n;
}

/*---------------------------------------------------------------------------*/
/* DENGUE (SINGAPORE) VFS HANDLERS                                           */
/*---------------------------------------------------------------------------*/

int surface_ui_apply_dengue_snapshot(const surface_dengue_snapshot_t *s)
{
    ui_cmd_t cmd;
    unsigned slot;

    if (!s || s->valid == 0u) return SURFACE_UI_EINVAL;
    slot = dengue_stage_idx & 1u;
    dengue_stage_idx++;
    dengue_stage[slot] = *s;
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_DENGUE_SNAPSHOT;
    cmd.arg0 = (int)slot;
    return cmd_push(&cmd);
}

int surface_ui_read_dengue_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_dengue_open); }
int surface_ui_write_dengue_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_DENGUE_OPEN, buf, len, cur_dengue_open); }

int surface_ui_read_dengue_postal(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->dengue.postal);
    snap_release(slot);
    return n;
}

int surface_ui_write_dengue_postal(const char *buf, size_t len)
{
    size_t n = 0u;
    char norm[8];
    ui_cmd_t cmd;

    if (!trim_text(buf, len, &n) || !surface_dengue_valid_postal(buf, n, norm)) {
        return SURFACE_UI_EINVAL;
    }
    memset(&cmd, 0, sizeof cmd);
    cmd.kind = UI_CMD_DENGUE_POSTAL;
    snprintf(cmd.text, sizeof cmd.text, "%s", norm);
    cmd.len = strlen(cmd.text);
    return cmd_push(&cmd);
}

int surface_ui_read_dengue_area(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->dengue.area);
    snap_release(slot);
    return n;
}

int surface_ui_read_dengue_nearest_name(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n",
                 s->dengue.nearest_name[0] ? s->dengue.nearest_name : "none");
    snap_release(slot);
    return n;
}

int surface_ui_read_dengue_nearest_dist_m(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint32_t d;

    if (slot < 0) return SURFACE_UI_EIO;
    d = s->dengue.nearest_dist_m;
    snap_release(slot);
    return snprintf(buf, cap, "%lu\n", (unsigned long)d);
}

int surface_ui_read_dengue_nearest_cases(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint16_t c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->dengue.nearest_cases;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", (unsigned)c);
}

int surface_ui_read_dengue_active_clusters(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint16_t c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->dengue.active_clusters;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", (unsigned)c);
}

int surface_ui_read_dengue_red_clusters(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint16_t c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->dengue.red_clusters;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", (unsigned)c);
}

int surface_ui_read_dengue_cases_now(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint16_t c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->dengue.cases_now;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", (unsigned)c);
}

int surface_ui_write_dengue_cases_now(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 65535u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_DENGUE_CASES_NOW, (int)v);
}

int surface_ui_read_dengue_cases_prev_week(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint16_t c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->dengue.cases_prev_week;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", (unsigned)c);
}

int surface_ui_write_dengue_cases_prev_week(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 65535u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_DENGUE_CASES_PREV, (int)v);
}

int surface_ui_read_dengue_cases_year(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    uint32_t c;

    if (slot < 0) return SURFACE_UI_EIO;
    c = s->dengue.cases_year;
    snap_release(slot);
    return snprintf(buf, cap, "%lu\n", (unsigned long)c);
}

int surface_ui_write_dengue_cases_year(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 999999u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_DENGUE_CASES_YEAR, (int)v);
}

int surface_ui_read_dengue_updated(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->dengue.updated);
    snap_release(slot);
    return n;
}

int surface_ui_write_dengue_updated(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_DENGUE_UPDATED, buf, len, sizeof snap[0].dengue.updated, 0); }

int surface_ui_write_dengue_clusters(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_DENGUE_CLUSTERS, buf, len, UI_CMD_TEXT_MAX, 1); }

int surface_ui_read_dengue_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->dengue.summary);
    snap_release(slot);
    return n;
}
#endif /* !SURFACE_EXTERNAL_WIDGETS */

#if SURFACE_NET_PREFS
int surface_ui_read_web_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_web_open); }

int surface_ui_write_web_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_WEB_OPEN, buf, len, cur_web_open); }

int surface_ui_read_web_url(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->web.url);
    snap_release(slot);
    return n;
}

int surface_ui_write_web_url(const char *buf, size_t len)
{
    size_t n = 0u;
    char tmp[UI_CMD_TEXT_MAX];
    surface_browser_url_t parsed;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof tmp) {
        return SURFACE_UI_EINVAL;
    }
    memcpy(tmp, buf, n);
    tmp[n] = '\0';
    if (!surface_browser_url_parse(tmp, &parsed)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_WEB_URL, tmp, n, UI_CMD_TEXT_MAX, 0);
}

int surface_ui_read_web_refresh_min(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    unsigned m;

    if (slot < 0) return SURFACE_UI_EIO;
    m = s->web.refresh_min;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", m);
}

int surface_ui_write_web_refresh_min(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 60u, &v) ||
        (v != 0u && v != 5u && v != 15u)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_WEB_REFRESH_MIN, (int)v);
}

int surface_ui_write_web_reload(const char *buf, size_t len)
{
    size_t n = 0u;
    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    return push_int_cmd(UI_CMD_WEB_RELOAD, 1);
}

int surface_ui_write_web_launch(const char *buf, size_t len)
{
    size_t n = 0u;
    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    return push_int_cmd(UI_CMD_WEB_LAUNCH, 1);
}

int surface_ui_read_web_status(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->web.status);
    snap_release(slot);
    return n;
}

int surface_ui_read_web_summary(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->web.summary);
    snap_release(slot);
    return n;
}

int surface_ui_read_news_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_news_open); }

int surface_ui_write_news_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_NEWS_OPEN, buf, len, cur_news_open); }

int surface_ui_read_news_url(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->news.url);
    snap_release(slot);
    return n;
}

int surface_ui_write_news_url(const char *buf, size_t len)
{
    size_t n = 0u;
    char tmp[UI_CMD_TEXT_MAX];
    surface_browser_url_t parsed;

    if (!trim_text(buf, len, &n) || n == 0u || n >= sizeof tmp) {
        return SURFACE_UI_EINVAL;
    }
    memcpy(tmp, buf, n);
    tmp[n] = '\0';
    if (!surface_browser_url_parse(tmp, &parsed)) {
        return SURFACE_UI_EINVAL;
    }
    return push_str_cmd(UI_CMD_NEWS_URL, tmp, n, UI_CMD_TEXT_MAX, 0);
}

int surface_ui_read_news_source(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->news.source_label);
    snap_release(slot);
    return n;
}

int surface_ui_write_news_source(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 31u, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_NEWS_SOURCE, (int)v);
}

int surface_ui_read_news_refresh_min(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s);
    unsigned m;

    if (slot < 0) return SURFACE_UI_EIO;
    m = s->news.refresh_min;
    snap_release(slot);
    return snprintf(buf, cap, "%u\n", m);
}

int surface_ui_write_news_refresh_min(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 60u, &v) ||
        (v != 0u && v != 15u && v != 30u)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_NEWS_REFRESH_MIN, (int)v);
}

int surface_ui_read_news_large(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), lg;

    if (slot < 0) return SURFACE_UI_EIO;
    lg = s->news.large ? 1 : 0;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", lg);
}

int surface_ui_write_news_large(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_bool(buf, n, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_NEWS_LARGE, v);
}

int surface_ui_read_news_open_news(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), on;

    if (slot < 0) return SURFACE_UI_EIO;
    on = s->news.open_news ? 1 : 0;
    snap_release(slot);
    return snprintf(buf, cap, "%d\n", on);
}

int surface_ui_write_news_open_news(const char *buf, size_t len)
{
    size_t n = 0u;
    int v = 0;

    if (!trim_text(buf, len, &n) || !parse_bool(buf, n, &v)) {
        return SURFACE_UI_EINVAL;
    }
    return push_int_cmd(UI_CMD_NEWS_OPEN_NEWS, v);
}

int surface_ui_write_news_reload(const char *buf, size_t len)
{
    size_t n = 0u;
    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    return push_int_cmd(UI_CMD_NEWS_RELOAD, 1);
}

int surface_ui_write_news_launch(const char *buf, size_t len)
{
    size_t n = 0u;
    if (!trim_text(buf, len, &n) || n == 0u) return SURFACE_UI_EINVAL;
    return push_int_cmd(UI_CMD_NEWS_LAUNCH, 1);
}

int surface_ui_read_news_status(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", s->news.status);
    snap_release(slot);
    return n;
}
#endif

#if SURFACE_RADIO
int surface_ui_read_radio_open(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_radio_open); }

int surface_ui_write_radio_open(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_RADIO_OPEN, buf, len, cur_radio_open); }

int surface_ui_read_radio_playing(char *buf, size_t cap)
{ return read_flag(buf, cap, cur_radio_playing); }

int surface_ui_write_radio_playing(const char *buf, size_t len)
{ return push_toggle_cmd(UI_CMD_RADIO_PLAYING, buf, len, cur_radio_playing); }

int surface_ui_write_radio_station(const char *buf, size_t len)
{ return push_str_cmd(UI_CMD_RADIO_STATION, buf, len, UI_CMD_TEXT_MAX, 0); }

int surface_ui_write_radio_volume(const char *buf, size_t len)
{
    size_t n = 0u;
    uint32_t v = 0u;

    if (!trim_text(buf, len, &n) || !parse_u32(buf, n, 100u, &v)) return SURFACE_UI_EINVAL;
    return push_int_cmd(UI_CMD_RADIO_VOLUME, (int)v);
}

int surface_ui_read_radio_volume(char *buf, size_t cap)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), v;

    if (slot < 0) return SURFACE_UI_EIO;
    v = s->radio.volume;
    snap_release(slot);
    return v < 0 ? SURFACE_UI_EIO : snprintf(buf, cap, "%d\n", v);
}

/** @brief Read one text of the radio, which lies @p at in its status. */
static int read_radio_text(char *buf, size_t cap, size_t at)
{
    const ui_snapshot_t *s;
    int slot = snap_acquire(&s), n;

    if (slot < 0) return SURFACE_UI_EIO;
    n = snprintf(buf, cap, "%s\n", (const char *)&s->radio + at);
    snap_release(slot);
    return n;
}

int surface_ui_read_radio_station(char *buf, size_t cap)
{ return read_radio_text(buf, cap, offsetof(surface_radio_widget_status_t, station)); }

int surface_ui_read_radio_title(char *buf, size_t cap)
{ return read_radio_text(buf, cap, offsetof(surface_radio_widget_status_t, title)); }

int surface_ui_read_radio_status(char *buf, size_t cap)
{ return read_radio_text(buf, cap, offsetof(surface_radio_widget_status_t, status)); }

int surface_ui_read_radio_countries(char *buf, size_t cap)
{
    int n = read_radio_text(buf, cap, offsetof(surface_radio_widget_status_t, countries));

    if (n != 1) return n;
    (void)push_int_cmd(UI_CMD_RADIO_READY, 0);      /* only a line's end: not read yet */
    return SURFACE_UI_EIO;
}

int surface_ui_write_radio_countries(const char *buf, size_t len)
{
    size_t n = 0u;

    if (!trim_text(buf, len, &n) || n < 3u || buf[n - 2u] != '=' || (buf[n - 1u] != '0' && buf[n - 1u] != '1'))
        return SURFACE_UI_EINVAL;
    return push_str_cmd(UI_CMD_RADIO_COUNTRY, buf, n, UI_CMD_TEXT_MAX, 0);
}
#endif
