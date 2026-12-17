/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets_preferences.c - Settings -> Widgets preferences window.
 *
 * Lists all desktop widgets with live On/Off toggles and hosts per-widget
 * settings (including Singapore postal code for Dengue (SG), location and
 * unit for Weather, symbols and display options for Stocks, and Clock /
 * World Clock options) through the /surface/widgets and /surface/sync VFS.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widgets_preferences.h"
#if SURFACE_NET_PREFS
#include "browser_http.h"
#endif
#include "dengue_sg.h"
#include "tiku_dialog.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#include "tiku_msg.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WP_WIN_W      596
#define WP_WIN_H      340
#define WP_PAD        10
#define WP_LIST_W     196
#define WP_SB_W       16
#define WP_ROW_H      24
#define WP_POLL_US    300000

enum {
    WP_W_DENGUE = 0,
    WP_W_WEATHER,
    WP_W_STOCKS,
#if SURFACE_NET_PREFS
    WP_W_WEB,
#endif
    WP_W_CLOCK,
    WP_W_WORLDCLOCK,
    WP_W_CALENDAR,
    WP_W_NOTES,
    WP_W_SLIDESHOW,
    WP_W_POMODORO,
    WP_W_TIMER,
    WP_W_STOPWATCH,
    WP_W_TODO,
    WP_W_COUNTER,
    WP_W_SKETCH,
    WP_W_MEDIA,
    WP_W_SMARTHOME,
    WP_W_TELEMETRY,
    WP_W_COUNT
};

enum {
    WP_FIELD_NONE = -1,
    WP_FIELD_POSTAL = 0,
    WP_FIELD_WLOC   = 1,
    WP_FIELD_SSYM   = 2,
    WP_FIELD_WCLK   = 3,
#if SURFACE_NET_PREFS
    WP_FIELD_WEB    = 4,
    WP_FIELD_COUNT  = 5
#else
    WP_FIELD_COUNT  = 4
#endif
};

enum {
    WP_SEG_NONE = -1,
    WP_SEG_A    = 0,
    WP_SEG_B    = 1,
    WP_SEG_COUNT = 2
};

enum {
    CTL_SHOW_SWITCH  = 10,
    CTL_APPLY        = 11,
    CTL_SYNC_NOW     = 12,
    CTL_OPEN_BROWSER = 13
};

typedef struct {
    const char *id;
    const char *name;
    const char *icon;
    const char *desc;
} wp_item_t;

static const wp_item_t wp_items[WP_W_COUNT] = {
    { "dengue",     "Dengue (SG)",  "app_sensors",    "Nearest SG cluster & weekly cases" },
    { "weather",    "Weather",      "app_sensors",    "Current conditions & hourly forecast" },
    { "stocks",     "Stocks",       "tool_monitor",   "Market indices & ticker watchlist" },
#if SURFACE_NET_PREFS
    { "web",        "Web Page",     "reader",         "Pinned live website card & launcher" },
#endif
    { "clock",      "Clock",        "app_clock",      "Digital or analog desktop clock" },
    { "worldclock", "World Clock",  "app_clock",      "Multi-city world time zones" },
    { "calendar",   "Calendar",     "doc_pages",      "Monthly desktop calendar" },
    { "notes",      "Sticky Notes", "app_notes",      "Persistent desktop sticky notes" },
    { "slideshow",  "Slideshow",    "image_viewer",   "Desktop photo slideshow frame" },
    { "pomodoro",   "Pomodoro",     "app_clock",      "Focus & break interval timer" },
    { "timer",      "Timers",       "app_clock",      "Three independent countdown timers" },
    { "stopwatch",  "Stopwatch",    "app_clock",      "Elapsed time & lap split recorder" },
    { "todo",       "Checklist",    "app_notes",      "Touch checklist with completion state" },
    { "counter",    "Tally",        "app_counter",    "Multi-slot tally counters & goals" },
    { "sketch",     "Sketchpad",    "app_sketch",     "Quick touch drawing canvas" },
    { "media",      "Now Playing",  "sound_recorder", "Media status & transport controls" },
    { "smarthome",  "Smart Home",   "section_power",  "Room climate & device switches" },
    { "telemetry",  "Telemetry",    "tool_monitor",   "Live sparkline & heap monitor" }
};

typedef struct {
    uint8_t  open[WP_W_COUNT];
    int      active_count;
    /* Dengue */
    char     dengue_postal[12];
    char     dengue_sync_eff[16];
    /* Weather */
    char     weather_loc[64];
    char     weather_unit[8];
    uint8_t  weather_hourly;
    char     weather_sync_eff[16];
    /* Stocks */
    char     stocks_syms[64];
    char     stocks_mode[8];
    uint8_t  stocks_expanded;
    char     stocks_sync_eff[16];
    /* Clock */
    char     clock_mode[16];
    uint8_t  clock_seconds;
    /* World Clock */
    char     wclk_format[8];
    char     wclk_cities[128];
#if SURFACE_NET_PREFS
    /* Web Page */
    char     web_url[224];
    uint16_t web_refresh_min;
#endif
} wp_snap_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;
    tiku_dialog_t              dialog;
    wp_snap_t                  snap;
    int                        selected;
    int                        scroll_row;
    int                        sb_drag;
    int                        sb_drag_off;
    int                        sb_held;
    int64_t                    last_poll_us;
    char                       notice[88];
    int                        notice_err;
    tiku_field_t               fields[WP_FIELD_COUNT];
    tiku_field_input_t         finputs[WP_FIELD_COUNT];
    int                        focus_field;
    int                        text_focus_sent;
    uint8_t                    field_seeded[WP_FIELD_COUNT];
    int                        press_seg;
    int                        press_idx;
} wp_prefs_t;

typedef struct {
    tiku_rect_t header;
    tiku_rect_t list_outer;
    tiku_rect_t list_rows;
    tiku_rect_t list_sb;
    int         vis_rows;
    tiku_rect_t detail;
    tiku_rect_t show_sw;
    tiku_rect_t grp_cfg;
    tiku_rect_t field_rect;
    int         active_field;
    tiku_rect_t r_apply;
    tiku_rect_t r_sync;
    tiku_rect_t r_open;
    tiku_rect_t seg[WP_SEG_COUNT];
    int         seg_n[WP_SEG_COUNT];
    tiku_rect_t footer;
} wp_layout_t;

static void trim_ws(char *s)
{
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == '\n' || s[n - 1u] == '\r' ||
                      s[n - 1u] == ' ' || s[n - 1u] == '\t')) {
        s[--n] = '\0';
    }
}

static int vfs_read_str(const char *path, char *out, size_t cap)
{
    int fd;
    size_t total = 0u;

    if (out == NULL || cap == 0u) return -1;
    out[0] = '\0';
    fd = tiku_posix_open(path, O_RDONLY);
    if (fd < 0) return -1;
    while (total + 1u < cap) {
        ssize_t r = tiku_posix_read(fd, out + total, cap - 1u - total);
        if (r <= 0) break;
        total += (size_t)r;
    }
    (void)tiku_posix_close(fd);
    out[total] = '\0';
    trim_ws(out);
    return (int)total;
}

static uint32_t vfs_read_u32(const char *path)
{
    char buf[24];
    if (vfs_read_str(path, buf, sizeof buf) <= 0) return 0u;
    return (uint32_t)strtoul(buf, NULL, 10);
}

static int vfs_write_str(const char *path, const char *val)
{
    int fd;
    ssize_t w;
    size_t len;

    if (path == NULL || val == NULL) return -1;
    len = strlen(val);
    fd = tiku_posix_open(path, O_WRONLY);
    if (fd < 0) return -1;
    w = tiku_posix_write(fd, val, len);
    (void)tiku_posix_close(fd);
    return (w == (ssize_t)len) ? 0 : -1;
}

static void fit_text(const tiku_font_t *f, const char *src, int max_w,
                     char *out, size_t cap)
{
    size_t len;

    if (out == NULL || cap == 0u) return;
    if (src == NULL || max_w <= 0) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%s", src);
    if (tiku_text_width(f, out) <= max_w) return;
    len = strlen(out);
    while (len > 0u) {
        len--;
        if (len + 4u < cap) {
            memcpy(out + len, "...", 4u);
            if (tiku_text_width(f, out) <= max_w) return;
        }
    }
    out[0] = '\0';
}

static void sync_text_focus(wp_prefs_t *st, int field)
{
    int active = (field != WP_FIELD_NONE);
    if (st->focus_field != WP_FIELD_NONE && st->focus_field != field) {
        tiku_field_t *old = &st->fields[st->focus_field];
        old->sel_a = old->caret;
        old->sel_b = old->caret;
    }
    st->focus_field = field;
    if (st->text_focus_sent != active) {
        st->text_focus_sent = active;
#ifdef TIKU_MSG_TEXT_FOCUS
        (void)tiku_app_text_focus(st->services, st->id, active);
#endif
    }
}

static void request_redraw(wp_prefs_t *st)
{
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

static void set_notice(wp_prefs_t *st, int is_err, const char *msg)
{
    st->notice_err = is_err;
    snprintf(st->notice, sizeof st->notice, "%s", msg ? msg : "");
}

static void seed_field_if_needed(wp_prefs_t *st, int fid, const char *val)
{
    if (fid < 0 || fid >= WP_FIELD_COUNT) return;
    if (!st->field_seeded[fid] && val != NULL && val[0] != '\0') {
        tiku_field_start(&st->fields[fid], val);
        tiku_field_input_init(&st->finputs[fid]);
        st->field_seeded[fid] = 1u;
    }
}

static void refresh_snapshot(wp_prefs_t *st)
{
    wp_snap_t next;
    char path[80];
    char tmp[32];

    memset(&next, 0, sizeof next);
    for (int i = 0; i < WP_W_COUNT; i++) {
        snprintf(path, sizeof path, "/surface/widgets/%s/open", wp_items[i].id);
        if (vfs_read_str(path, tmp, sizeof tmp) > 0 && tmp[0] == '1') {
            next.open[i] = 1u;
            next.active_count++;
        }
    }

    /* Dengue */
    if (vfs_read_str("/surface/widgets/dengue/postal", next.dengue_postal,
                     sizeof next.dengue_postal) <= 0) {
        (void)vfs_read_str("/surface/sync/dengue/postal", next.dengue_postal,
                           sizeof next.dengue_postal);
    }
    if (next.dengue_postal[0] == '\0') {
        snprintf(next.dengue_postal, sizeof next.dengue_postal, "119077");
    }
    (void)vfs_read_str("/surface/sync/dengue/effective_mode",
                       next.dengue_sync_eff, sizeof next.dengue_sync_eff);
    seed_field_if_needed(st, WP_FIELD_POSTAL, next.dengue_postal);

    /* Weather */
    if (vfs_read_str("/surface/sync/weather/location", next.weather_loc,
                     sizeof next.weather_loc) <= 0) {
        (void)vfs_read_str("/surface/widgets/weather/city", next.weather_loc,
                           sizeof next.weather_loc);
    }
    (void)vfs_read_str("/surface/widgets/weather/unit", next.weather_unit,
                       sizeof next.weather_unit);
    if (next.weather_unit[0] == '\0') snprintf(next.weather_unit, sizeof next.weather_unit, "C");
    next.weather_hourly = (uint8_t)(vfs_read_u32("/surface/widgets/weather/hourly_open") != 0u);
    (void)vfs_read_str("/surface/sync/weather/effective_mode",
                       next.weather_sync_eff, sizeof next.weather_sync_eff);
    seed_field_if_needed(st, WP_FIELD_WLOC, next.weather_loc);

    /* Stocks */
    (void)vfs_read_str("/surface/sync/stocks/symbols", next.stocks_syms,
                       sizeof next.stocks_syms);
    (void)vfs_read_str("/surface/widgets/stocks/mode", next.stocks_mode,
                       sizeof next.stocks_mode);
    if (next.stocks_mode[0] == '\0') snprintf(next.stocks_mode, sizeof next.stocks_mode, "pct");
    next.stocks_expanded = (uint8_t)(vfs_read_u32("/surface/widgets/stocks/expanded") != 0u);
    (void)vfs_read_str("/surface/sync/stocks/effective_mode",
                       next.stocks_sync_eff, sizeof next.stocks_sync_eff);
    seed_field_if_needed(st, WP_FIELD_SSYM, next.stocks_syms);

    /* Clock */
    (void)vfs_read_str("/surface/widgets/clock/mode", next.clock_mode,
                       sizeof next.clock_mode);
    if (next.clock_mode[0] == '\0') snprintf(next.clock_mode, sizeof next.clock_mode, "digital");
    next.clock_seconds = (uint8_t)(vfs_read_u32("/surface/widgets/clock/seconds") != 0u);

    /* World Clock */
    (void)vfs_read_str("/surface/widgets/worldclock/format", next.wclk_format,
                       sizeof next.wclk_format);
    if (next.wclk_format[0] == '\0') snprintf(next.wclk_format, sizeof next.wclk_format, "24h");
    (void)vfs_read_str("/surface/widgets/worldclock/cities", next.wclk_cities,
                       sizeof next.wclk_cities);
    seed_field_if_needed(st, WP_FIELD_WCLK, next.wclk_cities);

#if SURFACE_NET_PREFS
    /* Web Page */
    (void)vfs_read_str("/surface/widgets/web/url", next.web_url,
                       sizeof next.web_url);
    if (next.web_url[0] == '\0') {
        snprintf(next.web_url, sizeof next.web_url, "https://example.com/");
    }
    next.web_refresh_min = (uint16_t)vfs_read_u32("/surface/widgets/web/refresh_min");
    seed_field_if_needed(st, WP_FIELD_WEB, next.web_url);
#endif

    st->snap = next;
}

static void clamp_scroll(wp_prefs_t *st, int vis_rows)
{
    int max_sc = WP_W_COUNT - vis_rows;
    if (max_sc < 0) max_sc = 0;
    if (st->scroll_row < 0) st->scroll_row = 0;
    if (st->scroll_row > max_sc) st->scroll_row = max_sc;
}

static void ensure_selected_visible(wp_prefs_t *st, int vis_rows)
{
    if (st->selected < st->scroll_row) {
        st->scroll_row = st->selected;
    } else if (st->selected >= st->scroll_row + vis_rows) {
        st->scroll_row = st->selected - vis_rows + 1;
    }
    clamp_scroll(st, vis_rows);
}

static void compute_layout(wp_prefs_t *st, wp_layout_t *L)
{
    int x = WP_PAD;
    int y = WP_PAD;
    int bw = st->w - 2 * WP_PAD;
    int main_y = y + 34;
    int main_h = st->h - main_y - 28;
    int dx, dw, gy;

    memset(L, 0, sizeof *L);
    L->active_field = WP_FIELD_NONE;
    if (main_h < 220) main_h = 220;

    tiku_dialog_begin(&st->dialog, TIKU_DIALOG_NONE, TIKU_DIALOG_NONE);

    L->header = (tiku_rect_t){ x, y, bw, 28 };
    L->list_outer = (tiku_rect_t){ x, main_y, WP_LIST_W, main_h };
    L->list_rows = (tiku_rect_t){ x + 2, main_y + 2, WP_LIST_W - WP_SB_W - 4,
                                  main_h - 4 };
    L->list_sb = (tiku_rect_t){ x + WP_LIST_W - WP_SB_W - 2, main_y + 2,
                                WP_SB_W, main_h - 4 };
    L->vis_rows = L->list_rows.h / WP_ROW_H;
    if (L->vis_rows < 1) L->vis_rows = 1;
    clamp_scroll(st, L->vis_rows);

    dx = x + WP_LIST_W + 10;
    dw = bw - WP_LIST_W - 10;
    L->detail = (tiku_rect_t){ dx, main_y, dw, main_h };

    {
        int sw_w = tiku_ui_switch_w("Show");
        L->show_sw = (tiku_rect_t){ dx + dw - 12 - sw_w, main_y + 12, sw_w, 24 };
        tiku_dialog_add(&st->dialog, CTL_SHOW_SWITCH, L->show_sw,
                        TIKU_DIALOG_TOGGLE, 1);
    }

    gy = main_y + 56;
    if (st->selected == WP_W_DENGUE) {
        int gx = dx + 10;
        int gw = dw - 20;
        int can_sync = (strcmp(st->snap.dengue_sync_eff, "internet") == 0);
        int can_apply = surface_dengue_valid_postal(
            st->fields[WP_FIELD_POSTAL].text,
            strlen(st->fields[WP_FIELD_POSTAL].text), NULL);

        L->grp_cfg = (tiku_rect_t){ gx, gy, gw, 118 };
        L->active_field = WP_FIELD_POSTAL;
        L->field_rect = (tiku_rect_t){ gx + 64, gy + 22, gw - 148, 26 };
        L->r_apply = (tiku_rect_t){ gx + gw - 76, gy + 22, 66, 26 };
        L->r_sync = (tiku_rect_t){ gx + 10, gy + 82, 88, 26 };
        tiku_dialog_add(&st->dialog, CTL_APPLY, L->r_apply,
                        TIKU_DIALOG_BUTTON, can_apply);
        tiku_dialog_add(&st->dialog, CTL_SYNC_NOW, L->r_sync,
                        TIKU_DIALOG_BUTTON, can_sync);
    } else if (st->selected == WP_W_WEATHER || st->selected == WP_W_STOCKS) {
        int gx = dx + 10;
        int gw = dw - 20;
        int is_w = (st->selected == WP_W_WEATHER);
        int can_sync = is_w
            ? (strcmp(st->snap.weather_sync_eff, "internet") == 0)
            : (strcmp(st->snap.stocks_sync_eff, "internet") == 0);

        L->grp_cfg = (tiku_rect_t){ gx, gy, gw, 166 };
        L->active_field = is_w ? WP_FIELD_WLOC : WP_FIELD_SSYM;
        L->field_rect = (tiku_rect_t){ gx + 74, gy + 22, gw - 158, 26 };
        L->r_apply = (tiku_rect_t){ gx + gw - 76, gy + 22, 66, 26 };
        tiku_dialog_add(&st->dialog, CTL_APPLY, L->r_apply,
                        TIKU_DIALOG_BUTTON, 1);
        L->seg[WP_SEG_A] = (tiku_rect_t){ gx + 74, gy + 56, gw - 84, 24 };
        L->seg_n[WP_SEG_A] = 2;
        L->seg[WP_SEG_B] = (tiku_rect_t){ gx + 74, gy + 88, gw - 84, 24 };
        L->seg_n[WP_SEG_B] = 2;
        L->r_sync = (tiku_rect_t){ gx + 10, gy + 122, 88, 26 };
        tiku_dialog_add(&st->dialog, CTL_SYNC_NOW, L->r_sync,
                        TIKU_DIALOG_BUTTON, can_sync);
#if SURFACE_NET_PREFS
    } else if (st->selected == WP_W_WEB) {
        int gx = dx + 10;
        int gw = dw - 20;
        surface_browser_url_t parsed;
        int can_apply = surface_browser_url_parse(st->fields[WP_FIELD_WEB].text,
                                                  &parsed);

        L->grp_cfg = (tiku_rect_t){ gx, gy, gw, 140 };
        L->active_field = WP_FIELD_WEB;
        L->field_rect = (tiku_rect_t){ gx + 68, gy + 22, gw - 152, 26 };
        L->r_apply = (tiku_rect_t){ gx + gw - 76, gy + 22, 66, 26 };
        tiku_dialog_add(&st->dialog, CTL_APPLY, L->r_apply,
                        TIKU_DIALOG_BUTTON, can_apply);
        L->seg[WP_SEG_A] = (tiku_rect_t){ gx + 68, gy + 58, gw - 78, 24 };
        L->seg_n[WP_SEG_A] = 3;
        L->r_sync = (tiku_rect_t){ gx + 10, gy + 98, 96, 26 };
        L->r_open = (tiku_rect_t){ gx + 114, gy + 98, 114, 26 };
        tiku_dialog_add(&st->dialog, CTL_SYNC_NOW, L->r_sync,
                        TIKU_DIALOG_BUTTON, 1);
        tiku_dialog_add(&st->dialog, CTL_OPEN_BROWSER, L->r_open,
                        TIKU_DIALOG_BUTTON, 1);
#endif
    } else if (st->selected == WP_W_CLOCK) {
        int gx = dx + 10;
        int gw = dw - 20;
        L->grp_cfg = (tiku_rect_t){ gx, gy, gw, 108 };
        L->seg[WP_SEG_A] = (tiku_rect_t){ gx + 82, gy + 24, gw - 94, 24 };
        L->seg_n[WP_SEG_A] = 2;
        L->seg[WP_SEG_B] = (tiku_rect_t){ gx + 82, gy + 58, gw - 94, 24 };
        L->seg_n[WP_SEG_B] = 2;
    } else if (st->selected == WP_W_WORLDCLOCK) {
        int gx = dx + 10;
        int gw = dw - 20;
        L->grp_cfg = (tiku_rect_t){ gx, gy, gw, 126 };
        L->seg[WP_SEG_A] = (tiku_rect_t){ gx + 68, gy + 22, 180, 24 };
        L->seg_n[WP_SEG_A] = 2;
        L->active_field = WP_FIELD_WCLK;
        L->field_rect = (tiku_rect_t){ gx + 68, gy + 56, gw - 152, 26 };
        L->r_apply = (tiku_rect_t){ gx + gw - 76, gy + 56, 66, 26 };
        tiku_dialog_add(&st->dialog, CTL_APPLY, L->r_apply,
                        TIKU_DIALOG_BUTTON, 1);
    }

    L->footer = (tiku_rect_t){ x, main_y + main_h + 6, bw, 18 };
    tiku_dialog_end(&st->dialog);
}

static const tiku_dialog_control_t *find_ctl(const tiku_dialog_t *d, int id)
{
    for (int i = 0; i < d->count; i++) {
        if (d->control[i].id == id) return &d->control[i];
    }
    return NULL;
}

static void draw_btn(tiku_surface_t *s, const tiku_dialog_t *d, int id,
                     const char *label, int is_default)
{
    const tiku_dialog_control_t *c = find_ctl(d, id);
    if (c == NULL || c->rect.w <= 0) return;
    unsigned flags = tiku_ui_dialog_flags(d, id, c->enabled) |
                     ((is_default && c->enabled) ? TIKU_S_DEFAULT : 0u);
    tiku_ui_button(s, c->rect, label, flags);
}

static void draw_wrapped(tiku_surface_t *s, const tiku_font_t *f,
                         tiku_rect_t box, const char *text, tiku_rgb_t col)
{
    const char *p = text ? text : "";
    int y = box.y + f->ascent;
    int line_h = f->height + 3;

    if (p[0] == '\0' || box.w < 20) return;
    while (*p != '\0' && y <= box.y + box.h) {
        char line[96];
        size_t n = 0u, last_sp = 0u;

        while (*p == ' ') p++;
        if (*p == '\0') break;
        while (p[n] != '\0' && p[n] != '\n' && n + 1u < sizeof line) {
            line[n] = p[n];
            line[n + 1u] = '\0';
            if (p[n] == ' ') last_sp = n;
            if (tiku_text_width(f, line) > box.w) {
                if (last_sp > 0u) {
                    n = last_sp;
                } else if (n > 0u) {
                    n--;
                }
                break;
            }
            n++;
        }
        if (n == 0u) break;
        line[n] = '\0';
        tiku_text(s, f, box.x, y, line, col);
        p += n;
        if (*p == '\n') p++;
        y += line_h;
    }
}

static void wp_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    wp_prefs_t *st = app;
    wp_layout_t L;
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    const wp_item_t *it;
    char line[128];

    (void)id;
    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);
    it = &wp_items[st->selected];

    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    /* Window header: icon, title, active count pill. */
    (void)tiku_icon_paint(s, "app_sensors", L.header.x, L.header.y, 26);
    tiku_text(s, bold, L.header.x + 34,
              L.header.y + (L.header.h - bold->height) / 2 + bold->ascent,
              "Widgets", TIKU_C_TEXT);
    snprintf(line, sizeof line, "%d active", st->snap.active_count);
    {
        int pw = tiku_ui_pill_w(line);
        tiku_rect_t pr = { L.header.x + L.header.w - pw,
                           L.header.y + (L.header.h - 20) / 2, pw, 20 };
        tiku_ui_pill(s, pr, line,
                     st->snap.active_count > 0 ? TIKU_TONE_PASS : TIKU_TONE_IDLE);
    }

    /* Left pane: scrollable list of all desktop widgets. */
    tiku_ui_sunken(s, L.list_outer, TIKU_C_DOC);
    for (int row = 0; row < L.vis_rows; row++) {
        int idx = st->scroll_row + row;
        if (idx >= WP_W_COUNT) break;
        tiku_rect_t rr = { L.list_rows.x, L.list_rows.y + row * WP_ROW_H,
                           L.list_rows.w, WP_ROW_H };
        int sel = (idx == st->selected);
        int is_on = (st->snap.open[idx] != 0u);
        tiku_rgb_t ink = sel ? TIKU_C_SELTEXT : TIKU_C_TEXT;

        if (sel) {
            tiku_fill(s, rr, TIKU_C_SELECT);
        }
        /* Status indicator dot */
        {
            tiku_rect_t dot = { rr.x + 8, rr.y + (rr.h - 8) / 2, 8, 8 };
            if (is_on) {
                tiku_fill_round(s, dot, 4, TIKU_CORNER_ALL,
                                sel ? TIKU_C_SELTEXT : TIKU_C_SUCCESS);
            } else {
                tiku_frame_round(s, dot, 4, TIKU_CORNER_ALL,
                                 sel ? TIKU_C_SELTEXT : border);
            }
        }
        tiku_text(s, is_on ? bold : font, rr.x + 22,
                  rr.y + (rr.h - font->height) / 2 + font->ascent,
                  wp_items[idx].name, ink);
        if (is_on) {
            int ow = tiku_text_width(font, "On");
            tiku_text(s, font, rr.x + rr.w - 6 - ow,
                      rr.y + (rr.h - font->height) / 2 + font->ascent,
                      "On", sel ? TIKU_C_SELTEXT : TIKU_C_SUCCESS);
        }
    }
    {
        int max_sc = WP_W_COUNT - L.vis_rows;
        float frac = (float)L.vis_rows / (float)WP_W_COUNT;
        float pos = (max_sc > 0) ? ((float)st->scroll_row / (float)max_sc) : 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        tiku_ui_scrollbar_held(s, L.list_sb, pos, frac, 0, st->sb_held);
    }

    /* Right pane: selected widget card & settings. */
    tiku_ui_card(s, L.detail, 5, TIKU_C_PANEL);
    (void)tiku_icon_paint(s, it->icon, L.detail.x + 12, L.detail.y + 10, 28);
    tiku_text(s, bold, L.detail.x + 48, L.detail.y + 12 + bold->ascent,
              it->name, TIKU_C_TEXT);
    {
        char sub[64];
        int max_sw = L.show_sw.x - (L.detail.x + 48) - 8;
        fit_text(font, it->desc, max_sw, sub, sizeof sub);
        tiku_text(s, font, L.detail.x + 48, L.detail.y + 29 + font->ascent,
                  sub, quiet);
    }
    {
        const tiku_dialog_control_t *sw = find_ctl(&st->dialog, CTL_SHOW_SWITCH);
        if (sw != NULL) {
            unsigned fl = tiku_ui_dialog_flags(&st->dialog, CTL_SHOW_SWITCH, 1) |
                          (st->snap.open[st->selected] ? TIKU_S_ON : 0u);
            tiku_ui_switch(s, sw->rect, "Show", fl);
        }
    }
    tiku_hline(s, L.detail.x + 10, L.detail.y + 48, L.detail.w - 20, border);

    if (st->selected == WP_W_DENGUE) {
        char norm[8], preview_area[32], preview_txt[64];
        const char *ptxt = st->fields[WP_FIELD_POSTAL].text;
        int valid = surface_dengue_valid_postal(ptxt, strlen(ptxt), norm);
        int py = L.field_rect.y + L.field_rect.h + 8;
        int pw = (L.grp_cfg.x + L.grp_cfg.w - 10) - L.field_rect.x;

        (void)tiku_ui_group(s, L.grp_cfg, "Singapore Postal Code");
        tiku_text(s, font, L.grp_cfg.x + 10,
                  L.field_rect.y + (L.field_rect.h - font->height) / 2 + font->ascent,
                  "Postal:", TIKU_C_TEXT);
        tiku_ui_textfield_field(s, L.field_rect, &st->fields[WP_FIELD_POSTAL],
                                &st->finputs[WP_FIELD_POSTAL],
                                st->focus_field == WP_FIELD_POSTAL ? TIKU_S_FOCUS : 0u);
        draw_btn(s, &st->dialog, CTL_APPLY, "Apply", 1);

        if (valid && surface_dengue_sector_lookup(norm, NULL, NULL,
                                                  preview_area,
                                                  sizeof preview_area)) {
            char area_line[56];
            snprintf(area_line, sizeof area_line, "District: %s", preview_area);
            fit_text(bold, area_line, pw, preview_txt, sizeof preview_txt);
            tiku_text(s, bold, L.field_rect.x, py + bold->ascent,
                      preview_txt, TIKU_C_SUCCESS);
        } else if (strlen(ptxt) >= 6u) {
            fit_text(font, "Invalid Singapore postal code", pw,
                     preview_txt, sizeof preview_txt);
            tiku_text(s, font, L.field_rect.x, py + font->ascent,
                      preview_txt, TIKU_C_DANGER);
        } else {
            fit_text(font, "Enter a 6-digit Singapore postal code", pw,
                     preview_txt, sizeof preview_txt);
            tiku_text(s, font, L.field_rect.x, py + font->ascent,
                      preview_txt, quiet);
        }

        draw_btn(s, &st->dialog, CTL_SYNC_NOW, "Sync Now", 0);
        tiku_text(s, font, L.r_sync.x + L.r_sync.w + 10,
                  L.r_sync.y + (L.r_sync.h - font->height) / 2 + font->ascent,
                  "NEA live clusters & weekly cases", quiet);
    } else if (st->selected == WP_W_WEATHER) {
        static const char *const u_lbl[2] = { "Celsius (C)", "Fahrenheit (F)" };
        static const char *const f_lbl[2] = { "Compact", "Hourly" };
        int u_idx = (st->snap.weather_unit[0] == 'F' || st->snap.weather_unit[0] == 'f') ? 1 : 0;

        (void)tiku_ui_group(s, L.grp_cfg, "Weather Settings");
        tiku_text(s, font, L.grp_cfg.x + 10, L.field_rect.y + 17, "Location:", TIKU_C_TEXT);
        tiku_ui_textfield_field(s, L.field_rect, &st->fields[WP_FIELD_WLOC],
                                &st->finputs[WP_FIELD_WLOC],
                                st->focus_field == WP_FIELD_WLOC ? TIKU_S_FOCUS : 0u);
        draw_btn(s, &st->dialog, CTL_APPLY, "Apply", 1);

        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_A].y + 16, "Unit:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_A], u_lbl, 2, u_idx,
                          st->press_seg == WP_SEG_A ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_B].y + 16, "Forecast:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_B], f_lbl, 2, st->snap.weather_hourly ? 1 : 0,
                          st->press_seg == WP_SEG_B ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        draw_btn(s, &st->dialog, CTL_SYNC_NOW, "Sync Now", 0);
        tiku_text(s, font, L.r_sync.x + L.r_sync.w + 10,
                  L.r_sync.y + 17, "Format: City,lat,lon", quiet);
    } else if (st->selected == WP_W_STOCKS) {
        static const char *const m_lbl[2] = { "Percent (%)", "Points" };
        static const char *const v_lbl[2] = { "Compact", "Expanded" };
        int m_idx = (strcmp(st->snap.stocks_mode, "pts") == 0) ? 1 : 0;

        (void)tiku_ui_group(s, L.grp_cfg, "Stocks Settings");
        tiku_text(s, font, L.grp_cfg.x + 10, L.field_rect.y + 17, "Symbols:", TIKU_C_TEXT);
        tiku_ui_textfield_field(s, L.field_rect, &st->fields[WP_FIELD_SSYM],
                                &st->finputs[WP_FIELD_SSYM],
                                st->focus_field == WP_FIELD_SSYM ? TIKU_S_FOCUS : 0u);
        draw_btn(s, &st->dialog, CTL_APPLY, "Apply", 1);

        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_A].y + 16, "Change:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_A], m_lbl, 2, m_idx,
                          st->press_seg == WP_SEG_A ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_B].y + 16, "View:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_B], v_lbl, 2, st->snap.stocks_expanded ? 1 : 0,
                          st->press_seg == WP_SEG_B ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        draw_btn(s, &st->dialog, CTL_SYNC_NOW, "Sync Now", 0);
        tiku_text(s, font, L.r_sync.x + L.r_sync.w + 10,
                  L.r_sync.y + 17, "Space-separated tickers", quiet);
#if SURFACE_NET_PREFS
    } else if (st->selected == WP_W_WEB) {
        static const char *const r_lbl[3] = { "Manual", "5 min", "15 min" };
        int r_idx = (st->snap.web_refresh_min == 15u) ? 2
                  : (st->snap.web_refresh_min == 5u)  ? 1 : 0;

        (void)tiku_ui_group(s, L.grp_cfg, "Website Settings");
        tiku_text(s, font, L.grp_cfg.x + 10,
                  L.field_rect.y + (L.field_rect.h - font->height) / 2 + font->ascent,
                  "Website:", TIKU_C_TEXT);
        tiku_ui_textfield_field(s, L.field_rect, &st->fields[WP_FIELD_WEB],
                                &st->finputs[WP_FIELD_WEB],
                                st->focus_field == WP_FIELD_WEB ? TIKU_S_FOCUS : 0u);
        draw_btn(s, &st->dialog, CTL_APPLY, "Apply", 1);

        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_A].y + 16,
                  "Refresh:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_A], r_lbl, 3, r_idx,
                          st->press_seg == WP_SEG_A ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        draw_btn(s, &st->dialog, CTL_SYNC_NOW, "Reload Now", 0);
        draw_btn(s, &st->dialog, CTL_OPEN_BROWSER, "Open Browser", 0);
#endif
    } else if (st->selected == WP_W_CLOCK) {
        static const char *const c_lbl[2] = { "Digital", "Analog" };
        static const char *const s_lbl[2] = { "Hide", "Show" };
        int c_idx = (strcmp(st->snap.clock_mode, "analog") == 0) ? 1 : 0;

        (void)tiku_ui_group(s, L.grp_cfg, "Clock Settings");
        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_A].y + 16, "Style:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_A], c_lbl, 2, c_idx,
                          st->press_seg == WP_SEG_A ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_B].y + 16, "Seconds:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_B], s_lbl, 2, st->snap.clock_seconds ? 1 : 0,
                          st->press_seg == WP_SEG_B ? st->press_idx : -1,
                          TIKU_S_NORMAL);

        draw_wrapped(s, font,
                     (tiku_rect_t){ L.grp_cfg.x + 2, L.grp_cfg.y + L.grp_cfg.h + 12,
                                    L.grp_cfg.w - 4, 40 },
                     "Clock follows the system timezone configured in Settings > Date & Time.",
                     quiet);
    } else if (st->selected == WP_W_WORLDCLOCK) {
        static const char *const f_lbl[2] = { "24-Hour", "12-Hour" };
        int f_idx = (strcmp(st->snap.wclk_format, "12h") == 0) ? 1 : 0;

        (void)tiku_ui_group(s, L.grp_cfg, "World Clock Settings");
        tiku_text(s, font, L.grp_cfg.x + 10, L.seg[WP_SEG_A].y + 16, "Format:", TIKU_C_TEXT);
        tiku_ui_segmented(s, L.seg[WP_SEG_A], f_lbl, 2, f_idx,
                          st->press_seg == WP_SEG_A ? st->press_idx : -1,
                          TIKU_S_NORMAL);
        tiku_text(s, font, L.grp_cfg.x + 10, L.field_rect.y + 17, "Cities:", TIKU_C_TEXT);
        tiku_ui_textfield_field(s, L.field_rect, &st->fields[WP_FIELD_WCLK],
                                &st->finputs[WP_FIELD_WCLK],
                                st->focus_field == WP_FIELD_WCLK ? TIKU_S_FOCUS : 0u);
        draw_btn(s, &st->dialog, CTL_APPLY, "Apply", 1);
        tiku_text(s, font, L.grp_cfg.x + 10, L.field_rect.y + 44,
                  "Example: Singapore:+8 London:+0 Tokyo:+9", quiet);
    } else {
        draw_wrapped(s, font,
                     (tiku_rect_t){ L.detail.x + 14, L.detail.y + 62,
                                    L.detail.w - 28, 60 },
                     "No additional settings. Use Show above to display or hide this widget.",
                     quiet);
    }

    /* Footer */
    {
        const char *foot = st->notice[0]
            ? st->notice
            : "Select a widget to show, hide, or configure. Sync policy: Data Sources.";
        char ffit[120];
        fit_text(font, foot, L.footer.w, ffit, sizeof ffit);
        tiku_text(s, font, L.footer.x, L.footer.y + font->ascent,
                  ffit, st->notice_err ? TIKU_C_DANGER : TIKU_C_TEXT);
    }
}

static void handle_apply(wp_prefs_t *st)
{
    if (st->selected == WP_W_DENGUE) {
        char norm[8], area[32], msg[88];
        const char *raw = st->fields[WP_FIELD_POSTAL].text;
        if (!surface_dengue_valid_postal(raw, strlen(raw), norm)) {
            set_notice(st, 1, "Enter a valid 6-digit Singapore postal code.");
            return;
        }
        int r1 = vfs_write_str("/surface/widgets/dengue/postal", norm);
        int r2 = vfs_write_str("/surface/sync/dengue/postal", norm);
        if (r1 == 0 || r2 == 0) {
            (void)vfs_write_str("/surface/sync/refresh", "dengue");
            tiku_field_start(&st->fields[WP_FIELD_POSTAL], norm);
            tiku_field_input_init(&st->finputs[WP_FIELD_POSTAL]);
            if (surface_dengue_sector_lookup(norm, NULL, NULL, area, sizeof area)) {
                snprintf(msg, sizeof msg, "Saved SG postal %s (%s).", norm, area);
            } else {
                snprintf(msg, sizeof msg, "Saved SG postal %s.", norm);
            }
            set_notice(st, 0, msg);
        } else {
            set_notice(st, 1, "Could not save Singapore postal code.");
        }
    } else if (st->selected == WP_W_WEATHER) {
        const char *loc = st->fields[WP_FIELD_WLOC].text;
        int r1 = vfs_write_str("/surface/sync/weather/location", loc);
        int r2 = (r1 == 0) ? 0 : vfs_write_str("/surface/widgets/weather/city", loc);
        if (r1 == 0) {
            (void)vfs_write_str("/surface/sync/refresh", "weather");
            set_notice(st, 0, "Weather location saved.");
        } else if (r2 == 0) {
            set_notice(st, 0, "Weather city updated.");
        } else {
            set_notice(st, 1, "Invalid weather location.");
        }
    } else if (st->selected == WP_W_STOCKS) {
        int rc = vfs_write_str("/surface/sync/stocks/symbols",
                               st->fields[WP_FIELD_SSYM].text);
        if (rc == 0) {
            (void)vfs_write_str("/surface/sync/refresh", "stocks");
            set_notice(st, 0, "Stock symbols saved.");
        } else {
            set_notice(st, 1, "Invalid stock symbols.");
        }
    } else if (st->selected == WP_W_WORLDCLOCK) {
        int rc = vfs_write_str("/surface/widgets/worldclock/cities",
                               st->fields[WP_FIELD_WCLK].text);
        set_notice(st, rc != 0,
                   rc == 0 ? "World Clock cities saved."
                           : "Use format: City:+8 City2:-5");
#if SURFACE_NET_PREFS
    } else if (st->selected == WP_W_WEB) {
        surface_browser_url_t parsed;
        char norm[224];
        const char *raw = st->fields[WP_FIELD_WEB].text;
        if (!surface_browser_url_parse(raw, &parsed) ||
            !surface_browser_url_format(&parsed, norm, sizeof norm)) {
            set_notice(st, 1, "Enter a valid http:// or https:// website URL.");
            return;
        }
        if (vfs_write_str("/surface/widgets/web/url", norm) == 0) {
            tiku_field_start(&st->fields[WP_FIELD_WEB], norm);
            tiku_field_input_init(&st->finputs[WP_FIELD_WEB]);
            st->fields[WP_FIELD_WEB].sel_a = st->fields[WP_FIELD_WEB].caret;
            st->fields[WP_FIELD_WEB].sel_b = st->fields[WP_FIELD_WEB].caret;
            set_notice(st, 0, "Website URL saved.");
        } else {
            set_notice(st, 1, "Could not save website URL.");
        }
#endif
    }
}

static void handle_segment(wp_prefs_t *st, int seg, int idx)
{
    st->notice[0] = '\0';
    if (st->selected == WP_W_WEATHER) {
        if (seg == WP_SEG_A) {
            (void)vfs_write_str("/surface/widgets/weather/unit", idx ? "F" : "C");
        } else if (seg == WP_SEG_B) {
            (void)vfs_write_str("/surface/widgets/weather/hourly_open", idx ? "1" : "0");
        }
    } else if (st->selected == WP_W_STOCKS) {
        if (seg == WP_SEG_A) {
            (void)vfs_write_str("/surface/widgets/stocks/mode", idx ? "pts" : "pct");
        } else if (seg == WP_SEG_B) {
            (void)vfs_write_str("/surface/widgets/stocks/expanded", idx ? "1" : "0");
        }
#if SURFACE_NET_PREFS
    } else if (st->selected == WP_W_WEB && seg == WP_SEG_A) {
        const char *mins = (idx == 2) ? "15" : (idx == 1) ? "5" : "0";
        (void)vfs_write_str("/surface/widgets/web/refresh_min", mins);
#endif
    } else if (st->selected == WP_W_CLOCK) {
        if (seg == WP_SEG_A) {
            (void)vfs_write_str("/surface/widgets/clock/mode", idx ? "analog" : "digital");
        } else if (seg == WP_SEG_B) {
            (void)vfs_write_str("/surface/widgets/clock/seconds", idx ? "1" : "0");
        }
    } else if (st->selected == WP_W_WORLDCLOCK && seg == WP_SEG_A) {
        (void)vfs_write_str("/surface/widgets/worldclock/format", idx ? "12h" : "24h");
    }
    refresh_snapshot(st);
}

static void handle_activation(wp_prefs_t *st, int id)
{
    char path[64], msg[64];

    if (id == CTL_SHOW_SWITCH) {
        int want = !st->snap.open[st->selected];
        snprintf(path, sizeof path, "/surface/widgets/%s/open",
                 wp_items[st->selected].id);
        if (vfs_write_str(path, want ? "1" : "0") == 0) {
            st->snap.open[st->selected] = (uint8_t)want;
            snprintf(msg, sizeof msg, "%s %s.",
                     wp_items[st->selected].name, want ? "opened" : "hidden");
            set_notice(st, 0, msg);
        } else {
            set_notice(st, 1, "Could not toggle widget.");
        }
    } else if (id == CTL_APPLY) {
        handle_apply(st);
    } else if (id == CTL_SYNC_NOW) {
#if SURFACE_NET_PREFS
        if (st->selected == WP_W_WEB) {
            int rc = vfs_write_str("/surface/widgets/web/reload", "1");
            set_notice(st, rc != 0,
                       rc == 0 ? "Reloading website..."
                               : "Could not reload website.");
        } else
#endif
        {
            const char *feed = (st->selected == WP_W_DENGUE) ? "dengue"
                             : (st->selected == WP_W_WEATHER) ? "weather" : "stocks";
            int rc = vfs_write_str("/surface/sync/refresh", feed);
            set_notice(st, rc != 0,
                       rc == 0 ? "Sync queued."
                               : "Switch feed to Internet in Data Sources.");
        }
#if SURFACE_NET_PREFS
    } else if (id == CTL_OPEN_BROWSER) {
        /* Apply any valid edited URL first before opening in TikuBrowser. */
        surface_browser_url_t parsed;
        char norm[224];
        if (surface_browser_url_parse(st->fields[WP_FIELD_WEB].text, &parsed) &&
            surface_browser_url_format(&parsed, norm, sizeof norm)) {
            (void)vfs_write_str("/surface/widgets/web/url", norm);
        }
        int rc = vfs_write_str("/surface/widgets/web/launch", "1");
        set_notice(st, rc != 0,
                   rc == 0 ? "Opened in TikuBrowser."
                           : "Could not open TikuBrowser.");
#endif
    }
    refresh_snapshot(st);
}

static int wp_event(void *state, const tiku_event_t *ev)
{
    wp_prefs_t *st = state;
    wp_layout_t L;
    int dirty = 0;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) {
        sync_text_focus(st, WP_FIELD_NONE);
        return 1;
    }
    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        st->press_seg = WP_SEG_NONE;
        st->press_idx = -1;
        st->sb_drag = 0;
        st->sb_held = 0;
        sync_text_focus(st, WP_FIELD_NONE);
        request_redraw(st);
        return 0;
    }

    compute_layout(st, &L);

    /* Scrollbar interaction for the widget list. */
    if (ev->type == TIKU_EVENT_WHEEL &&
        tiku_rect_contains(L.list_outer, ev->x, ev->y)) {
        st->scroll_row += (ev->dy > 0) ? 2 : -2;
        clamp_scroll(st, L.vis_rows);
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        tiku_rect_contains(L.list_sb, ev->x, ev->y)) {
        int max_sc = WP_W_COUNT - L.vis_rows;
        if (max_sc > 0) {
            float frac = (float)L.vis_rows / (float)WP_W_COUNT;
            float pos = (float)st->scroll_row / (float)max_sc;
            tiku_rect_t th = tiku_ui_scrollbar_thumb(L.list_sb, pos, frac, 0);
            if (ev->y < L.list_sb.y + L.list_sb.w) {
                st->scroll_row--;
                st->sb_held = -1;
            } else if (ev->y >= L.list_sb.y + L.list_sb.h - L.list_sb.w) {
                st->scroll_row++;
                st->sb_held = 1;
            } else if (tiku_rect_contains(th, ev->x, ev->y)) {
                st->sb_drag = 1;
                st->sb_drag_off = ev->y - th.y;
            } else if (ev->y < th.y) {
                st->scroll_row -= L.vis_rows;
            } else {
                st->scroll_row += L.vis_rows;
            }
            clamp_scroll(st, L.vis_rows);
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_MOVE && st->sb_drag) {
        int max_sc = WP_W_COUNT - L.vis_rows;
        int track = L.list_sb.h - 2 * L.list_sb.w;
        float frac = (float)L.vis_rows / (float)WP_W_COUNT;
        tiku_rect_t th = tiku_ui_scrollbar_thumb(L.list_sb, 0.0f, frac, 0);
        int span = track - th.h;
        if (max_sc > 0 && span > 0) {
            int rel = (ev->y - st->sb_drag_off) - (L.list_sb.y + L.list_sb.w);
            if (rel < 0) rel = 0;
            if (rel > span) rel = span;
            st->scroll_row = (rel * max_sc + span / 2) / span;
            clamp_scroll(st, L.vis_rows);
            request_redraw(st);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && (st->sb_drag || st->sb_held)) {
        st->sb_drag = 0;
        st->sb_held = 0;
        request_redraw(st);
        return 0;
    }

    /* Widget list row selection. */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        tiku_rect_contains(L.list_rows, ev->x, ev->y)) {
        int idx = st->scroll_row + (ev->y - L.list_rows.y) / WP_ROW_H;
        if (idx >= 0 && idx < WP_W_COUNT) {
            sync_text_focus(st, WP_FIELD_NONE);
            if (st->selected != idx) {
                st->selected = idx;
                st->notice[0] = '\0';
                refresh_snapshot(st);
            }
            request_redraw(st);
        }
        return 0;
    }

    /* Up/Down arrows step widget selection when no text field is focused. */
    if (st->focus_field == WP_FIELD_NONE && ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_UP && st->selected > 0) {
            st->selected--;
            ensure_selected_visible(st, L.vis_rows);
            st->notice[0] = '\0';
            refresh_snapshot(st);
            request_redraw(st);
            return 0;
        }
        if (ev->key == TIKU_KEY_DOWN && st->selected + 1 < WP_W_COUNT) {
            st->selected++;
            ensure_selected_visible(st, L.vis_rows);
            st->notice[0] = '\0';
            refresh_snapshot(st);
            request_redraw(st);
            return 0;
        }
    }

    /* Segmented controls (2 or 3 segments each). */
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        for (int g = 0; g < WP_SEG_COUNT; g++) {
            if (L.seg[g].w <= 0 || L.seg_n[g] <= 0) continue;
            int idx = tiku_ui_segmented_hit(L.seg[g], L.seg_n[g], ev->x, ev->y);
            if (idx >= 0) {
                sync_text_focus(st, WP_FIELD_NONE);
                st->press_seg = g;
                st->press_idx = idx;
                request_redraw(st);
                return 0;
            }
        }
    }
    if (st->press_seg != WP_SEG_NONE &&
        ev->type == TIKU_EVENT_POINTER_UP && ev->button == 1) {
        int g = st->press_seg;
        int idx = (L.seg[g].w > 0 && L.seg_n[g] > 0)
                      ? tiku_ui_segmented_hit(L.seg[g], L.seg_n[g], ev->x, ev->y)
                      : -1;
        int want = st->press_idx;
        st->press_seg = WP_SEG_NONE;
        st->press_idx = -1;
        if (idx == want && idx >= 0) {
            handle_segment(st, g, idx);
        }
        request_redraw(st);
        return 0;
    }

    /* Active text field click & key input. */
    if (L.active_field != WP_FIELD_NONE &&
        ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1 &&
        tiku_rect_contains(L.field_rect, ev->x, ev->y)) {
        int was_focused = (st->focus_field == L.active_field);
        sync_text_focus(st, L.active_field);
        if (!was_focused) {
            (void)tiku_field_key(&st->fields[L.active_field],
                                 TIKU_FIELD_SELECT_ALL, 0, 0);
        } else {
            (void)tiku_field_event(&st->fields[L.active_field],
                                   &st->finputs[L.active_field],
                                   ev, L.field_rect, 1);
        }
        request_redraw(st);
        return 0;
    }
    if (st->focus_field != WP_FIELD_NONE &&
        st->focus_field == L.active_field &&
        (ev->type == TIKU_EVENT_KEY_DOWN || ev->type == TIKU_EVENT_TEXT_INPUT)) {
        int f = st->focus_field;
        tiku_field_result_t r = tiku_field_event(&st->fields[f],
                                                 &st->finputs[f],
                                                 ev, L.field_rect, 1);
        if (r == TIKU_FIELD_HANDLED) {
            request_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_COMMITTED) {
            handle_apply(st);
            if (!st->notice_err) sync_text_focus(st, WP_FIELD_NONE);
            refresh_snapshot(st);
            request_redraw(st);
            return 0;
        }
        if (r == TIKU_FIELD_CANCELLED) {
            sync_text_focus(st, WP_FIELD_NONE);
            request_redraw(st);
            return 0;
        }
    }

    /* Dialog controls (Show switch, Apply, Sync Now). */
    {
        tiku_dialog_result_t res = tiku_dialog_event(&st->dialog, ev);
        if (res.taken) dirty = 1;
        if (res.activated != TIKU_DIALOG_NONE) {
            if (ev->type == TIKU_EVENT_POINTER_UP) {
                sync_text_focus(st, WP_FIELD_NONE);
            }
            handle_activation(st, res.activated);
            dirty = 1;
        } else if (!res.taken && ev->type == TIKU_EVENT_POINTER_DOWN &&
                   ev->button == 1 && st->focus_field != WP_FIELD_NONE) {
            sync_text_focus(st, WP_FIELD_NONE);
            dirty = 1;
        }
    }

    if (dirty) request_redraw(st);
    return 0;
}

static void wp_tick(void *state, int64_t now_us)
{
    wp_prefs_t *st = state;
    wp_snap_t before;

    if (now_us - st->last_poll_us < WP_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;
    before = st->snap;
    refresh_snapshot(st);
    if (memcmp(&before, &st->snap, sizeof before) != 0) {
        request_redraw(st);
    }
}

static int wp_start(void **state, const tiku_app_services_t *services)
{
    wp_prefs_t *st = calloc(1u, sizeof *st);
    if (st == NULL) return -1;

    st->services = services;
    st->w = WP_WIN_W;
    st->h = WP_WIN_H;
    st->selected = WP_W_DENGUE;
    st->focus_field = WP_FIELD_NONE;
    st->press_seg = WP_SEG_NONE;
    st->press_idx = -1;
    tiku_dialog_init(&st->dialog);
    for (int f = 0; f < WP_FIELD_COUNT; f++) {
        tiku_field_start(&st->fields[f], "");
        tiku_field_input_init(&st->finputs[f]);
    }
    refresh_snapshot(st);

    if (services && services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "Widgets",
                                      st->w, st->h, wp_paint, st);
    } else if (services && services->open) {
        st->id = services->open(services->ctx, "Widgets", st->w, st->h);
    }
    if (!st->id) {
        free(st);
        return -1;
    }
    if (services->sizeable) services->sizeable(services->ctx, st->id);
    request_redraw(st);
    *state = st;
    return 0;
}

static void wp_stop(void *state)
{
    wp_prefs_t *st = state;
    if (st == NULL) return;
    sync_text_focus(st, WP_FIELD_NONE);
    free(st);
}

const tiku_app_descriptor_t surface_widgets_prefs_app = {
    .id    = "org.tikuos.widgets-prefs",
    .name  = "Widgets",
    .start = wp_start,
    .stop  = wp_stop,
    .event = wp_event,
    .tick  = wp_tick
};
