/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * datetime_preferences.c - Settings -> Date & Time preferences window.
 *
 * Displays live local and UTC time, an interactive world timezone map with
 * solar day/night shading and clickable city pins synchronized with a
 * scrollable timezone dropdown picker, and SNTP sync controls.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "datetime_preferences.h"
#include "bridge_os.h"
#include "timezone.h"
#include "widgets.h"
#include "world_map_data.h"
#include "tiku_dialog.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_list.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include "tiku_scroll.h"
#include "tiku_ui.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DT_WIN_W        602
#define DT_WIN_H        420
#define DT_PAD          12
#define DT_ROW_H        30
#define DT_BAR_W        18
#define DT_BTN_H        32
#define DT_PICK_H       34
#define DT_STEP_W       32
#define DT_POPUP_ROWS   7
#define DT_PIN_HIT_R    16
#define DT_POLL_US      500000LL
#define DT_DBLTAP_US    500000LL

enum {
    DT_CTL_MAP = 1,
    DT_CTL_DROPDOWN,
    DT_CTL_PREV,
    DT_CTL_NEXT,
    DT_CTL_POPUP,
    DT_CTL_SYNC,
    DT_CTL_APPLY
};

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w, h;
    tiku_dialog_t              dialog;
    int                        pressed_ctl;
    int                        hover_ctl;
    int                        dropdown_open;
    tiku_list_t                tz_list;
    tiku_scroll_t              tz_scroll;
    int                        drag_mode; /* 1=popup drag, 2=scrollbar, 3=map scrub */
    int                        drag_press_y;
    int                        drag_press_top;
    int                        drag_press_row;
    int                        last_tap_idx;
    int64_t                    last_tap_us;
    int                        has_ntp;
    int                        net_ready;
    char                       ntp_state[24];
    char                       ntp_err[64];
    char                       notice[80];
    int                        notice_err;
    int64_t                    last_poll_us;
    time_t                     last_sec;
} dt_prefs_t;

typedef struct {
    tiku_rect_t header;
    tiku_rect_t sync_btn;
    tiku_rect_t map_frame;
    tiku_rect_t map;
    tiku_rect_t pick_label;
    tiku_rect_t dropdown;
    tiku_rect_t prev_btn;
    tiku_rect_t next_btn;
    tiku_rect_t popup;
    tiku_rect_t popup_rows;
    tiku_rect_t popup_bar;
    tiku_rect_t status;
    tiku_rect_t apply_btn;
} dt_layout_t;

typedef struct {
    tiku_rgb_t ocean_day;
    tiku_rgb_t ocean_night;
    tiku_rgb_t ocean_band;
    tiku_rgb_t grid_day;
    tiku_rgb_t grid_night;
    tiku_rgb_t land_day;
    tiku_rgb_t land_night;
    tiku_rgb_t land_band;
    tiku_rgb_t coast_day;
    tiku_rgb_t coast_night;
    tiku_rgb_t coast_band;
    tiku_rgb_t pin_dot;
    tiku_rgb_t pin_halo;
    tiku_rgb_t pin_sel;
    tiku_rgb_t pin_cur;
} dt_map_palette_t;

static int rect_has(tiku_rect_t r, int x, int y)
{
    return r.w > 0 && r.h > 0 &&
           x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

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

static void set_notice(dt_prefs_t *st, const char *msg, int is_err)
{
    snprintf(st->notice, sizeof st->notice, "%s", msg ? msg : "");
    st->notice_err = is_err;
}

static void request_redraw(dt_prefs_t *st)
{
    if (st->services && st->services->redraw && st->id) {
        st->services->redraw(st->services->ctx, st->id);
    }
}

static void refresh_state(dt_prefs_t *st)
{
    char buf[64];

    st->has_ntp = 0;
    st->net_ready = 0;
    st->ntp_state[0] = '\0';
    st->ntp_err[0] = '\0';

    if (vfs_read_str("/sys/net/ntp/state", st->ntp_state, sizeof st->ntp_state) >= 0) {
        st->has_ntp = 1;
        (void)vfs_read_str("/sys/net/ntp/last_error", st->ntp_err, sizeof st->ntp_err);
    }
    if (vfs_read_str("/sys/net/state", buf, sizeof buf) >= 0 &&
        strcmp(buf, "ready") == 0) {
        st->net_ready = 1;
    }
    if (!st->notice_err && strcmp(st->notice, "Synchronizing clock...") == 0 &&
        strcmp(st->ntp_state, "synced") == 0) {
        set_notice(st, "Clock synchronized.", 0);
    }
}

static int map_bit(int mx, int my)
{
    if (mx < 0 || mx >= SURFACE_WORLD_MAP_W ||
        my < 0 || my >= SURFACE_WORLD_MAP_H) {
        return 0;
    }
    return (surface_world_map_bits[my * SURFACE_WORLD_MAP_ROW_B + (mx >> 3)] >>
            (7 - (mx & 7))) & 1;
}

static void geo_to_map_xy(tiku_rect_t map, int lat_deg10, int lon_deg10,
                          int *out_x, int *out_y)
{
    int lat_span = SURFACE_WORLD_MAP_LAT_MAX - SURFACE_WORLD_MAP_LAT_MIN;
    int x = map.x + ((lon_deg10 + 1800) * map.w + 1800) / 3600;
    int y = map.y + ((SURFACE_WORLD_MAP_LAT_MAX - lat_deg10) * map.h +
                     lat_span / 2) / lat_span;

    if (x < map.x) x = map.x;
    if (x >= map.x + map.w) x = map.x + map.w - 1;
    if (y < map.y) y = map.y;
    if (y >= map.y + map.h) y = map.y + map.h - 1;
    *out_x = x;
    *out_y = y;
}

static size_t map_pick_tz(tiku_rect_t map, int x, int y)
{
    size_t cnt = surface_tz_count();
    size_t best_pin = 0u;
    int best_d2 = DT_PIN_HIT_R * DT_PIN_HIT_R + 1;
    int found_pin = 0;

    for (size_t i = 0u; i < cnt; i++) {
        const surface_tz_entry_t *e = surface_tz_at(i);
        int px, py, dx, dy, d2;
        if (e == NULL) continue;
        geo_to_map_xy(map, e->lat_deg10, e->lon_deg10, &px, &py);
        dx = x - px;
        dy = y - py;
        d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_pin = i;
            found_pin = 1;
        }
    }
    if (found_pin) return best_pin;

    {
        int rx = x - map.x;
        int ry = y - map.y;
        int lon_deg10;
        int lat_deg10;

        if (rx < 0) rx = 0;
        if (rx > map.w) rx = map.w;
        if (ry < 0) ry = 0;
        if (ry > map.h) ry = map.h;
        lon_deg10 = -1800 + (rx * 3600) / (map.w > 0 ? map.w : 1);
        lat_deg10 = SURFACE_WORLD_MAP_LAT_MAX -
                    (ry * (SURFACE_WORLD_MAP_LAT_MAX - SURFACE_WORLD_MAP_LAT_MIN)) /
                    (map.h > 0 ? map.h : 1);
        return surface_tz_nearest_geo(lat_deg10, lon_deg10);
    }
}

static void format_utc_offset(int offset_min, char *out, size_t cap)
{
    int abs_m = offset_min < 0 ? -offset_min : offset_min;
    int hh = abs_m / 60;
    int mm = abs_m % 60;
    char sign = offset_min < 0 ? '-' : '+';

    if (mm == 0) {
        snprintf(out, cap, "UTC%c%d", sign, hh);
    } else {
        snprintf(out, cap, "UTC%c%d:%02d", sign, hh, mm);
    }
}

static void format_zone_preview(const surface_tz_entry_t *e, time_t now,
                                int clk_state, char *out, size_t cap)
{
    if (e == NULL || out == NULL || cap == 0u) return;
    if (clk_state == SURFACE_CLOCK_UNSET) {
        format_utc_offset(e->offset_min, out, cap);
        return;
    }
    {
        int64_t adj = (int64_t)now + (int64_t)e->offset_min * 60LL;
        int64_t sd = adj % 86400LL;
        if (sd < 0) sd += 86400LL;
        snprintf(out, cap, "%02u:%02u %s",
                 (unsigned)(sd / 3600LL),
                 (unsigned)((sd % 3600LL) / 60LL),
                 e->abbr);
    }
}

static void short_city_name(const surface_tz_entry_t *e, char *out, size_t cap)
{
    const char *p;
    size_t n = 0u;

    if (e == NULL || out == NULL || cap == 0u) return;
    p = e->label;
    while (p[n] != '\0' && p[n] != '(' && p[n] != '/' && n + 1u < cap) {
        out[n] = p[n];
        n++;
    }
    while (n > 0u && out[n - 1u] == ' ') n--;
    out[n] = '\0';
    if (out[0] == '\0') {
        snprintf(out, cap, "%s", e->abbr);
    }
}

static void dt_layout(const dt_prefs_t *st, dt_layout_t *L)
{
    int w = st->w > 0 ? st->w : DT_WIN_W;
    int h = st->h > 0 ? st->h : DT_WIN_H;
    int inner_w = w - 2 * DT_PAD;
    int fy = h - DT_PAD - DT_BTN_H;
    int py = fy - 12 - DT_PICK_H;
    int my = DT_PAD + 66 + 10;
    int mh = py - my - 12;
    int label_w = 78;
    int step_gap = 6;
    int dd_x;
    int dd_w;
    int pop_h;

    if (mh < 120) mh = 120;
    memset(L, 0, sizeof *L);

    L->header = (tiku_rect_t){ DT_PAD, DT_PAD, inner_w, 66 };
    if (st->has_ntp) {
        L->sync_btn = (tiku_rect_t){
            L->header.x + L->header.w - 104,
            L->header.y + L->header.h - DT_BTN_H - 6,
            94, DT_BTN_H - 2
        };
    }

    L->map_frame = (tiku_rect_t){ DT_PAD, my, inner_w, mh };
    L->map = (tiku_rect_t){
        L->map_frame.x + 1, L->map_frame.y + 1,
        L->map_frame.w - 2, L->map_frame.h - 2
    };

    L->pick_label = (tiku_rect_t){ DT_PAD, py, label_w, DT_PICK_H };
    L->next_btn = (tiku_rect_t){ w - DT_PAD - DT_STEP_W, py, DT_STEP_W, DT_PICK_H };
    L->prev_btn = (tiku_rect_t){ L->next_btn.x - step_gap - DT_STEP_W, py, DT_STEP_W, DT_PICK_H };
    dd_x = L->pick_label.x + L->pick_label.w;
    dd_w = L->prev_btn.x - step_gap - dd_x;
    if (dd_w < 120) dd_w = 120;
    L->dropdown = (tiku_rect_t){ dd_x, py, dd_w, DT_PICK_H };

    pop_h = DT_POPUP_ROWS * DT_ROW_H + 4;
    if (pop_h > L->map_frame.h - 8) pop_h = L->map_frame.h - 8;
    L->popup = (tiku_rect_t){
        L->dropdown.x,
        L->dropdown.y - pop_h - 4,
        L->dropdown.w,
        pop_h
    };
    L->popup_rows = (tiku_rect_t){
        L->popup.x + 2, L->popup.y + 2,
        L->popup.w - DT_BAR_W - 4, L->popup.h - 4
    };
    L->popup_bar = (tiku_rect_t){
        L->popup.x + L->popup.w - DT_BAR_W - 2, L->popup.y + 2,
        DT_BAR_W, L->popup.h - 4
    };

    L->apply_btn = (tiku_rect_t){ w - DT_PAD - 96, fy, 96, DT_BTN_H };
    L->status = (tiku_rect_t){ DT_PAD, fy + 6, L->apply_btn.x - DT_PAD - 10, 20 };
}

static void sync_scroll_bounds(dt_prefs_t *st, const dt_layout_t *L)
{
    int visible = tiku_list_visible_rows(&st->tz_list, L->popup_rows);
    tiku_scroll_set_range(&st->tz_scroll, st->tz_list.count, visible);
    tiku_list_scroll_to(&st->tz_list, st->tz_scroll.value, L->popup_rows);
}

static void ensure_row_visible(dt_prefs_t *st, int row, const dt_layout_t *L)
{
    int visible = tiku_list_visible_rows(&st->tz_list, L->popup_rows);
    int top = st->tz_list.top;

    if (visible < 1) visible = 1;
    if (row < top) {
        top = row;
    } else if (row >= top + visible) {
        top = row - visible + 1;
    }
    int next = tiku_scroll_to(&st->tz_scroll, top);
    tiku_list_scroll_to(&st->tz_list, next, L->popup_rows);
}

static void select_tz_index(dt_prefs_t *st, int idx, const dt_layout_t *L)
{
    int cnt = (int)surface_tz_count();
    if (cnt <= 0) return;
    if (idx < 0) idx = 0;
    if (idx >= cnt) idx = cnt - 1;
    tiku_list_select_only(&st->tz_list, idx);
    ensure_row_visible(st, idx, L);
    st->notice[0] = '\0';
    st->notice_err = 0;
}

static void apply_selected_tz(dt_prefs_t *st)
{
    int sel = tiku_list_chosen(&st->tz_list);
    const surface_tz_entry_t *e;
    char msg[80];

    if (sel < 0 || (size_t)sel >= surface_tz_count()) return;
    e = surface_tz_at((size_t)sel);
    if (e == NULL) return;

    /* Persist through VFS when available; fall back to direct timezone API. */
    if (vfs_write_str("/surface/settings/timezone", e->id) != 0) {
        (void)surface_tz_set_index((size_t)sel);
    }
    if (surface_tz_sync_desktop()) {
        surface_widgets_on_timezone_changed();
    }
    snprintf(msg, sizeof msg, "Timezone set to %s.", e->label);
    set_notice(st, msg, 0);
    request_redraw(st);
}

static tiku_rgb_t maybe_mono(tiku_rgb_t c, int mono)
{
    return mono ? tiku_grey(c) : c;
}

static void build_map_palette(dt_map_palette_t *p)
{
    tiku_rgb_t doc = TIKU_C_DOC;
    unsigned r = (doc >> 16) & 0xFFu;
    unsigned g = (doc >> 8) & 0xFFu;
    unsigned b = doc & 0xFFu;
    unsigned lum = (r * 77u + g * 150u + b * 29u) >> 8;
    int dark = (lum < 128u);
    int mono = tiku_theme_achromatic();

    if (dark) {
        p->ocean_day   = maybe_mono(TIKU_RGB(30, 42, 58), mono);
        p->ocean_night = maybe_mono(TIKU_RGB(20, 28, 40), mono);
        p->ocean_band  = maybe_mono(TIKU_RGB(40, 64, 94), mono);
        p->grid_day    = maybe_mono(TIKU_RGB(42, 56, 74), mono);
        p->grid_night  = maybe_mono(TIKU_RGB(30, 40, 54), mono);
        p->land_day    = maybe_mono(TIKU_RGB(72, 92, 82), mono);
        p->land_night  = maybe_mono(TIKU_RGB(50, 64, 58), mono);
        p->land_band   = maybe_mono(TIKU_RGB(82, 134, 184), mono);
        p->coast_day   = maybe_mono(TIKU_RGB(106, 130, 118), mono);
        p->coast_night = maybe_mono(TIKU_RGB(74, 92, 84), mono);
        p->coast_band  = maybe_mono(TIKU_RGB(128, 182, 232), mono);
        p->pin_dot     = maybe_mono(TIKU_RGB(186, 214, 246), mono);
        p->pin_halo    = maybe_mono(TIKU_RGB(18, 24, 34), mono);
        p->pin_sel     = mono ? TIKU_C_TEXT : TIKU_RGB(238, 92, 78);
        p->pin_cur     = mono ? TIKU_C_SELECT : TIKU_C_SUCCESS;
    } else {
        p->ocean_day   = maybe_mono(TIKU_RGB(220, 234, 246), mono);
        p->ocean_night = maybe_mono(TIKU_RGB(192, 208, 226), mono);
        p->ocean_band  = maybe_mono(TIKU_RGB(192, 218, 244), mono);
        p->grid_day    = maybe_mono(TIKU_RGB(202, 220, 238), mono);
        p->grid_night  = maybe_mono(TIKU_RGB(178, 196, 216), mono);
        p->land_day    = maybe_mono(TIKU_RGB(174, 198, 174), mono);
        p->land_night  = maybe_mono(TIKU_RGB(142, 166, 148), mono);
        p->land_band   = maybe_mono(TIKU_RGB(122, 174, 222), mono);
        p->coast_day   = maybe_mono(TIKU_RGB(118, 144, 122), mono);
        p->coast_night = maybe_mono(TIKU_RGB(96, 120, 104), mono);
        p->coast_band  = maybe_mono(TIKU_RGB(66, 120, 178), mono);
        p->pin_dot     = maybe_mono(TIKU_RGB(46, 82, 146), mono);
        p->pin_halo    = maybe_mono(TIKU_RGB(252, 254, 255), mono);
        p->pin_sel     = mono ? TIKU_C_TEXT : TIKU_RGB(218, 62, 52);
        p->pin_cur     = mono ? TIKU_C_SELECT : TIKU_C_SUCCESS;
    }
}

static void compute_terminator(const struct tm *gtm, int clk_state,
                               int16_t term_y[SURFACE_WORLD_MAP_W],
                               int *night_north)
{
    double utc_h;
    double sun_lon;
    double decl;
    double tan_decl;

    if (clk_state == SURFACE_CLOCK_UNSET || gtm == NULL) {
        for (int x = 0; x < SURFACE_WORLD_MAP_W; x++) term_y[x] = -1;
        *night_north = 1;
        return;
    }

    utc_h = (double)gtm->tm_hour + (double)gtm->tm_min / 60.0;
    sun_lon = (12.0 - utc_h) * 15.0 * (3.14159265 / 180.0);
    decl = -0.4091 * cos(2.0 * 3.14159265 * (double)(gtm->tm_yday + 10) / 365.0);
    tan_decl = tan(decl);
    if (tan_decl > -0.01 && tan_decl < 0.01) {
        tan_decl = tan_decl < 0.0 ? -0.01 : 0.01;
    }
    *night_north = (tan_decl < 0.0) ? 1 : 0;

    for (int x = 0; x < SURFACE_WORLD_MAP_W; x += 2) {
        double lon = (-180.0 + ((double)x + 0.5) * (360.0 / SURFACE_WORLD_MAP_W)) *
                     (3.14159265 / 180.0);
        double lat_deg = atan(-cos(lon - sun_lon) / tan_decl) * (180.0 / 3.14159265);
        int y = (int)(((80.0 - lat_deg) / 140.0) * (double)SURFACE_WORLD_MAP_H + 0.5);
        if (y < 0) y = 0;
        if (y > SURFACE_WORLD_MAP_H) y = SURFACE_WORLD_MAP_H;
        term_y[x] = (int16_t)y;
        if (x + 1 < SURFACE_WORLD_MAP_W) term_y[x + 1] = (int16_t)y;
    }
}

static void draw_world_map(tiku_surface_t *s, const dt_prefs_t *st,
                           const dt_layout_t *L, time_t now,
                           const struct tm *gtm, int clk_state,
                           int sel, size_t cur_idx)
{
    dt_map_palette_t pal;
    int16_t term_y[SURFACE_WORLD_MAP_W];
    int night_north = 1;
    int band_x0 = -1, band_x1 = -1;
    const surface_tz_entry_t *sel_e =
        (sel >= 0 && (size_t)sel < surface_tz_count())
        ? surface_tz_at((size_t)sel) : NULL;
    tiku_rect_t map = L->map;
    tiku_rgb_t frame_col = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    int eq_y;

    build_map_palette(&pal);
    compute_terminator(gtm, clk_state, term_y, &night_north);

    tiku_frame(s, L->map_frame, frame_col);
    tiku_clip_set(s, map);

    if (sel_e != NULL) {
        int sel_mx = ((sel_e->lon_deg10 + 1800) * SURFACE_WORLD_MAP_W + 1800) / 3600;
        band_x0 = sel_mx - 14;
        band_x1 = sel_mx + 14;
        if (band_x0 < 0) band_x0 = 0;
        if (band_x1 > SURFACE_WORLD_MAP_W) band_x1 = SURFACE_WORLD_MAP_W;
    }

    /* 1. Ocean fill with subtle curved solar night shading and selected band. */
    tiku_fill(s, map, pal.ocean_day);
    for (int y = 0; y < map.h; y++) {
        int my = (y * SURFACE_WORLD_MAP_H) / map.h;
        int x = 0;
        while (x < map.w) {
            int mx = (x * SURFACE_WORLD_MAP_W) / map.w;
            int is_band = (mx >= band_x0 && mx < band_x1);
            int is_night = (!is_band && clk_state != SURFACE_CLOCK_UNSET)
                ? (night_north ? (my < term_y[mx]) : (my >= term_y[mx]))
                : 0;
            if (!is_band && !is_night) {
                x++;
                continue;
            }
            tiku_rgb_t col = is_band ? pal.ocean_band : pal.ocean_night;
            int x0 = x;
            x++;
            while (x < map.w) {
                int mx2 = (x * SURFACE_WORLD_MAP_W) / map.w;
                int b2 = (mx2 >= band_x0 && mx2 < band_x1);
                int n2 = (!b2 && clk_state != SURFACE_CLOCK_UNSET)
                    ? (night_north ? (my < term_y[mx2]) : (my >= term_y[mx2]))
                    : 0;
                if (b2 != is_band || n2 != is_night) break;
                x++;
            }
            tiku_hline(s, map.x + x0, map.y + y, x - x0, col);
        }
    }

    /* 2. Subtle meridian gridlines (every 15 deg / 1 hour) and equator on ocean. */
    for (int h = 1; h < 24; h++) {
        int gx = map.x + (h * map.w) / 24;
        int mx = ((gx - map.x) * SURFACE_WORLD_MAP_W) / map.w;
        if (mx >= band_x0 && mx < band_x1) continue;
        if (clk_state == SURFACE_CLOCK_UNSET) {
            tiku_vline(s, gx, map.y, map.h, pal.grid_day);
        } else {
            int cut_y = (term_y[mx] * map.h) / SURFACE_WORLD_MAP_H;
            if (cut_y < 0) cut_y = 0;
            if (cut_y > map.h) cut_y = map.h;
            if (night_north) {
                if (cut_y > 0) tiku_vline(s, gx, map.y, cut_y, pal.grid_night);
                if (cut_y < map.h) tiku_vline(s, gx, map.y + cut_y, map.h - cut_y, pal.grid_day);
            } else {
                if (cut_y > 0) tiku_vline(s, gx, map.y, cut_y, pal.grid_day);
                if (cut_y < map.h) tiku_vline(s, gx, map.y + cut_y, map.h - cut_y, pal.grid_night);
            }
        }
    }
    eq_y = map.y + (SURFACE_WORLD_MAP_LAT_MAX * map.h) /
           (SURFACE_WORLD_MAP_LAT_MAX - SURFACE_WORLD_MAP_LAT_MIN);
    tiku_hline(s, map.x, eq_y, map.w, pal.grid_day);

    /* 3. Continents + 1-pixel coastline edge via horizontal span runs. */
    for (int y = 0; y < map.h; y++) {
        int my = (y * SURFACE_WORLD_MAP_H) / map.h;
        int x = 0;
        while (x < map.w) {
            int mx = (x * SURFACE_WORLD_MAP_W) / map.w;
            if (!map_bit(mx, my)) {
                x++;
                continue;
            }
            int is_band = (mx >= band_x0 && mx < band_x1);
            int is_night = (!is_band && clk_state != SURFACE_CLOCK_UNSET)
                ? (night_north ? (my < term_y[mx]) : (my >= term_y[mx]))
                : 0;
            int is_edge = !(map_bit(mx - 1, my) && map_bit(mx + 1, my) &&
                            map_bit(mx, my - 1) && map_bit(mx, my + 1));
            tiku_rgb_t col;
            int x0 = x;

            if (is_band) {
                col = is_edge ? pal.coast_band : pal.land_band;
            } else if (is_night) {
                col = is_edge ? pal.coast_night : pal.land_night;
            } else {
                col = is_edge ? pal.coast_day : pal.land_day;
            }
            x++;
            while (x < map.w) {
                int mx2 = (x * SURFACE_WORLD_MAP_W) / map.w;
                if (!map_bit(mx2, my)) break;
                int b2 = (mx2 >= band_x0 && mx2 < band_x1);
                int n2 = (!b2 && clk_state != SURFACE_CLOCK_UNSET)
                    ? (night_north ? (my < term_y[mx2]) : (my >= term_y[mx2]))
                    : 0;
                int e2 = !(map_bit(mx2 - 1, my) && map_bit(mx2 + 1, my) &&
                           map_bit(mx2, my - 1) && map_bit(mx2, my + 1));
                if (b2 != is_band || n2 != is_night || e2 != is_edge) break;
                x++;
            }
            tiku_hline(s, map.x + x0, map.y + y, x - x0, col);
        }
    }

    /* 4. Unselected and currently-applied city pins. */
    {
        size_t cnt = surface_tz_count();
        for (size_t i = 0u; i < cnt; i++) {
            const surface_tz_entry_t *e = surface_tz_at(i);
            int px, py;
            if (e == NULL || (int)i == sel) continue;
            geo_to_map_xy(map, e->lat_deg10, e->lon_deg10, &px, &py);
            if (i == cur_idx) {
                tiku_fill_round(s, (tiku_rect_t){ px - 4, py - 4, 9, 9 },
                                4, TIKU_CORNER_ALL, pal.pin_halo);
                tiku_fill_round(s, (tiku_rect_t){ px - 3, py - 3, 7, 7 },
                                3, TIKU_CORNER_ALL, pal.pin_cur);
            } else {
                tiku_fill_round(s, (tiku_rect_t){ px - 3, py - 3, 7, 7 },
                                3, TIKU_CORNER_ALL, pal.pin_halo);
                tiku_fill_round(s, (tiku_rect_t){ px - 2, py - 2, 5, 5 },
                                2, TIKU_CORNER_ALL, pal.pin_dot);
            }
        }
    }

    /* 5. Selected city target marker and floating callout badge. */
    if (sel_e != NULL) {
        const tiku_font_t *font = tiku_font_plain();
        const tiku_font_t *bold = tiku_font_bold();
        int px, py;
        char off_s[16];
        int ow;

        geo_to_map_xy(map, sel_e->lat_deg10, sel_e->lon_deg10, &px, &py);

        /* Offset tag tucked cleanly at the bottom of the highlighted band. */
        format_utc_offset(sel_e->offset_min, off_s, sizeof off_s);
        ow = tiku_text_width(font, off_s) + 10;
        {
            int bx = px - ow / 2;
            int by = map.y + map.h - font->height - 6;
            tiku_rect_t tag;
            if (bx < map.x + 4) bx = map.x + 4;
            if (bx + ow > map.x + map.w - 4) bx = map.x + map.w - 4 - ow;
            tag = (tiku_rect_t){ bx, by, ow, font->height + 3 };
            tiku_fill_round(s, tag, 3, TIKU_CORNER_ALL, TIKU_C_DOC);
            tiku_frame_round(s, tag, 3, TIKU_CORNER_ALL, pal.coast_band);
            tiku_text(s, font, tag.x + 5, tag.y + 1 + font->ascent,
                      off_s, TIKU_C_TEXT);
        }

        /* Target pin marker. */
        tiku_fill_round(s, (tiku_rect_t){ px - 6, py - 6, 13, 13 },
                        6, TIKU_CORNER_ALL, pal.pin_halo);
        tiku_fill_round(s, (tiku_rect_t){ px - 4, py - 4, 9, 9 },
                        4, TIKU_CORNER_ALL, pal.pin_sel);
        tiku_fill_round(s, (tiku_rect_t){ px - 1, py - 1, 3, 3 },
                        1, TIKU_CORNER_ALL, pal.pin_halo);

        /* Floating callout pill (hidden while dropdown popup is open). */
        if (!st->dropdown_open) {
            char city[32], prev[20], pill_txt[64];
            int pw, ph, cx, cy;
            tiku_rect_t pill;

            short_city_name(sel_e, city, sizeof city);
            format_zone_preview(sel_e, now, clk_state, prev, sizeof prev);
            snprintf(pill_txt, sizeof pill_txt, "%s  %s", city, prev);
            pw = tiku_text_width(bold, pill_txt) + 14;
            ph = bold->height + 8;

            cx = px + 11;
            if (cx + pw > map.x + map.w - 6) {
                cx = px - 11 - pw;
            }
            if (cx < map.x + 6) cx = map.x + 6;
            cy = py - ph / 2;
            if (cy < map.y + 6) cy = map.y + 6;
            if (cy + ph > map.y + map.h - font->height - 10) {
                cy = map.y + map.h - font->height - 10 - ph;
            }
            pill = (tiku_rect_t){ cx, cy, pw, ph };
            tiku_fill_round(s, pill, 4, TIKU_CORNER_ALL, TIKU_C_DOC);
            tiku_frame_round(s, pill, 4, TIKU_CORNER_ALL, pal.pin_sel);
            tiku_text(s, bold, pill.x + 7,
                      pill.y + (pill.h - bold->height) / 2 + bold->ascent,
                      pill_txt, TIKU_C_TEXT);
        }
    }

    tiku_clip_reset(s);
}

static void draw_btn(tiku_surface_t *s, const dt_prefs_t *st, tiku_rect_t r,
                     int ctl_id, const char *label, int enabled, int primary)
{
    unsigned flags = 0u;

    if (r.w <= 0 || r.h <= 0) return;
    if (!enabled) flags |= TIKU_S_DISABLED;
    if (primary && enabled) flags |= TIKU_S_DEFAULT;
    if (st->pressed_ctl == ctl_id && enabled) flags |= TIKU_S_PRESSED;
    tiku_ui_button(s, r, label, flags);
}

static void draw_step_btn(tiku_surface_t *s, const dt_prefs_t *st, tiku_rect_t r,
                          int ctl_id, int dir, int enabled)
{
    unsigned flags = 0u;

    if (!enabled) flags |= TIKU_S_DISABLED;
    if (st->pressed_ctl == ctl_id && enabled) flags |= TIKU_S_PRESSED;
    tiku_ui_button(s, r, "", flags);
    tiku_ui_arrow(s, r, dir, enabled);
}

static void draw_dropdown_bar(tiku_surface_t *s, const dt_prefs_t *st,
                              const dt_layout_t *L, const surface_tz_entry_t *e,
                              int is_cur, time_t now, int clk_state)
{
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    tiku_rgb_t border = st->dropdown_open
        ? TIKU_C_SELECT
        : tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t face = (st->pressed_ctl == DT_CTL_DROPDOWN)
        ? tiku_tint(TIKU_C_DOC, TIKU_DARKEN_1)
        : TIKU_C_DOC;
    tiku_rgb_t muted = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rect_t r = L->dropdown;
    tiku_rect_t arrow_r = { r.x + r.w - 28, r.y, 26, r.h };
    char prev[20];
    int pw;
    int text_right;

    tiku_fill_round(s, r, 4, TIKU_CORNER_ALL, face);
    tiku_frame_round(s, r, 4, TIKU_CORNER_ALL, border);

    /* Status indicator dot. */
    if (is_cur) {
        tiku_fill_round(s, (tiku_rect_t){ r.x + 10, r.y + r.h / 2 - 4, 8, 8 },
                        4, TIKU_CORNER_ALL, TIKU_C_SELECT);
    } else {
        tiku_frame_round(s, (tiku_rect_t){ r.x + 10, r.y + r.h / 2 - 4, 8, 8 },
                         4, TIKU_CORNER_ALL, TIKU_C_SELECT);
    }

    /* Right chevron + divider + preview time. */
    tiku_vline(s, arrow_r.x - 1, r.y + 6, r.h - 12,
               tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_1));
    {
        int cx = arrow_r.x + arrow_r.w / 2;
        int cy = arrow_r.y + arrow_r.h / 2;
        tiku_rgb_t ac = tiku_dim(TIKU_C_TEXT, face);
        for (int row = 0; row < 4; row++) {
            int half = st->dropdown_open ? row : (3 - row);
            tiku_hline(s, cx - half, cy - 2 + row, half * 2 + 1, ac);
        }
    }

    text_right = arrow_r.x - 8;
    if (e != NULL) {
        format_zone_preview(e, now, clk_state, prev, sizeof prev);
        pw = tiku_text_width(font, prev);
        if (text_right - pw > r.x + 140) {
            tiku_text(s, font, text_right - pw,
                      r.y + (r.h - font->height) / 2 + font->ascent,
                      prev, muted);
            text_right -= pw + 10;
        }
        tiku_clip_set(s, (tiku_rect_t){ r.x + 24, r.y + 1,
                                        text_right - (r.x + 24), r.h - 2 });
        tiku_text(s, is_cur ? bold : font, r.x + 24,
                  r.y + (r.h - font->height) / 2 + font->ascent,
                  e->label, TIKU_C_TEXT);
        tiku_clip_reset(s);
    }
}

static void draw_dropdown_popup(tiku_surface_t *s, dt_prefs_t *st,
                                const dt_layout_t *L, time_t now,
                                int clk_state, size_t cur_idx)
{
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    tiku_rgb_t doc_muted = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t row_sep = tiku_tint(TIKU_C_DOC, TIKU_DARKEN_1);
    int end;

    tiku_shadow(s, L->popup, 8, 3, 0.28f);
    tiku_fill(s, L->popup, TIKU_C_DOC);
    tiku_ui_popup_border(s, L->popup);

    end = st->tz_list.top + tiku_list_visible_rows(&st->tz_list, L->popup_rows);
    if (end > st->tz_list.count) end = st->tz_list.count;
    for (int i = st->tz_list.top; i < end; i++) {
        tiku_rect_t rr = tiku_list_row_rect(&st->tz_list, L->popup_rows, i);
        const surface_tz_entry_t *e = surface_tz_at((size_t)i);
        int is_sel = tiku_list_selected(&st->tz_list, i);
        int is_cur = ((size_t)i == cur_idx);
        tiku_rgb_t fg = is_sel ? TIKU_C_SELTEXT : TIKU_C_TEXT;
        tiku_rgb_t sub = is_sel ? TIKU_C_SELTEXT : doc_muted;
        char prev[20];
        int pw;

        if (is_sel) {
            tiku_fill(s, rr, TIKU_C_SELECT);
        } else if ((i & 1) != 0) {
            tiku_fill(s, rr, tiku_tint(TIKU_C_DOC, TIKU_DARKEN_1));
        }
        if (is_cur) {
            tiku_fill_round(s, (tiku_rect_t){ rr.x + 8, rr.y + rr.h / 2 - 4, 8, 8 },
                            4, TIKU_CORNER_ALL,
                            is_sel ? TIKU_C_SELTEXT : TIKU_C_SELECT);
        }
        format_zone_preview(e, now, clk_state, prev, sizeof prev);
        pw = tiku_text_width(font, prev);
        tiku_text(s, font, rr.x + rr.w - 10 - pw,
                  rr.y + (rr.h - font->height) / 2 + font->ascent,
                  prev, sub);

        tiku_clip_set(s, (tiku_rect_t){ rr.x + 22, rr.y,
                                        rr.w - 38 - pw, rr.h });
        tiku_text(s, is_cur ? bold : font, rr.x + 22,
                  rr.y + (rr.h - font->height) / 2 + font->ascent,
                  e->label, fg);
        tiku_clip_reset(s);

        if (!is_sel) {
            tiku_hline(s, rr.x, rr.y + rr.h - 1, rr.w, row_sep);
        }
    }
    if (L->popup_bar.w && tiku_scroll_max(&st->tz_scroll) > 0) {
        tiku_ui_scrollbar_held(s, L->popup_bar,
                               (float)st->tz_scroll.value / tiku_scroll_max(&st->tz_scroll),
                               (float)st->tz_scroll.visible / st->tz_scroll.total,
                               0, st->tz_scroll.arrow_dir);
    }
}

static void dt_draw(void *app, uint32_t win_id, tiku_surface_t *s)
{
    dt_prefs_t *st = app;
    dt_layout_t L;
    const tiku_font_t *font = tiku_font_plain();
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *big = tiku_font_at(18);
    tiku_rgb_t muted = tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
    tiku_rgb_t doc_muted = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    const surface_tz_entry_t *cur = surface_tz_current();
    size_t cur_idx = surface_tz_current_index();
    int sel = tiku_list_chosen(&st->tz_list);
    const surface_tz_entry_t *sel_e =
        (sel >= 0 && (size_t)sel < surface_tz_count())
        ? surface_tz_at((size_t)sel) : cur;
    time_t now = time(NULL);
    struct tm ltm, gtm;
    char time_s[32], date_s[40], utc_s[24];
    int clk_state;

    (void)win_id;
    if (!big) big = bold;
    st->w = s->w;
    st->h = s->h;
    (void)surface_tz_sync_desktop();
    dt_layout(st, &L);
    sync_scroll_bounds(st, &L);

    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    /* Top summary card with live local clock, UTC reference, and NTP sync. */
    tiku_fill_round(s, L.header, 5, TIKU_CORNER_ALL, TIKU_C_DOC);
    tiku_frame_round(s, L.header, 5, TIKU_CORNER_ALL, border);

    (void)localtime_r(&now, &ltm);
    (void)gmtime_r(&now, &gtm);
    clk_state = surface_os_clock_state();
    if (clk_state == SURFACE_CLOCK_UNSET) {
        snprintf(time_s, sizeof time_s, "--:--:-- %s", cur->abbr);
        snprintf(date_s, sizeof date_s, "Clock not set");
        snprintf(utc_s, sizeof utc_s, "UTC --:--");
    } else {
        char zbuf[12];
        if (strftime(zbuf, sizeof zbuf, "%Z", &ltm) == 0 || zbuf[0] == '\0') {
            snprintf(zbuf, sizeof zbuf, "%s", cur->abbr);
        }
        snprintf(time_s, sizeof time_s, "%02d:%02d:%02d %s",
                 ltm.tm_hour, ltm.tm_min, ltm.tm_sec, zbuf);
        if (strftime(date_s, sizeof date_s, "%a, %d %b %Y", &ltm) == 0) {
            snprintf(date_s, sizeof date_s, "%04d-%02d-%02d",
                     ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday);
        }
        snprintf(utc_s, sizeof utc_s, "%02d:%02d UTC", gtm.tm_hour, gtm.tm_min);
    }

    tiku_text(s, big, L.header.x + 12, L.header.y + 8 + big->ascent,
              time_s, TIKU_C_TEXT);
    {
        int dx = L.header.x + 12;
        int dy = L.header.y + 39 + font->ascent;
        tiku_text(s, font, dx, dy, date_s, doc_muted);
        dx += tiku_text_width(font, date_s);
        tiku_text(s, font, dx, dy, "  |  ", doc_muted);
        dx += tiku_text_width(font, "  |  ");
        tiku_text(s, font, dx, dy, cur->id, TIKU_C_SELECT);
    }

    {
        const char *badge = clk_state == SURFACE_CLOCK_SET ? "Synced"
                          : (clk_state == SURFACE_CLOCK_RESUMED ? "Resumed" : "Unset");
        char info[64];
        int iw;
        if (st->has_ntp && st->ntp_state[0] != '\0') {
            snprintf(info, sizeof info, "%s  |  NTP: %s", utc_s, st->ntp_state);
        } else {
            snprintf(info, sizeof info, "%s  |  %s", utc_s, badge);
        }
        iw = tiku_text_width(font, info);
        tiku_text(s, font, L.header.x + L.header.w - 10 - iw,
                  L.header.y + 10 + font->ascent, info, doc_muted);
    }

    if (st->has_ntp) {
        draw_btn(s, st, L.sync_btn, DT_CTL_SYNC, "Sync Now", st->net_ready, 0);
    }

    /* Interactive world map with day/night shading and city pins. */
    draw_world_map(s, st, &L, now, &gtm, clk_state, sel, cur_idx);

    /* Synchronized Time Zone dropdown picker and west/east steppers. */
    tiku_text(s, bold, L.pick_label.x,
              L.pick_label.y + (L.pick_label.h - bold->height) / 2 + bold->ascent,
              "Time Zone:", TIKU_C_TEXT);
    draw_dropdown_bar(s, st, &L, sel_e, (size_t)sel == cur_idx, now, clk_state);
    draw_step_btn(s, st, L.prev_btn, DT_CTL_PREV, 2, sel > 0);
    draw_step_btn(s, st, L.next_btn, DT_CTL_NEXT, 3,
                  sel >= 0 && (size_t)(sel + 1) < surface_tz_count());

    /* Footer: status / selected zone hint and Apply button. */
    if (st->notice[0] != '\0') {
        tiku_text(s, font, L.status.x, L.status.y + font->ascent,
                  st->notice, st->notice_err ? TIKU_C_DANGER : muted);
    } else if (sel_e != NULL && (size_t)sel != cur_idx) {
        char hint[80];
        snprintf(hint, sizeof hint, "Selected: %s - tap Apply to save", sel_e->id);
        tiku_text(s, font, L.status.x, L.status.y + font->ascent,
                  hint, TIKU_C_SELECT);
    } else if (sel_e != NULL) {
        char hint[80];
        snprintf(hint, sizeof hint, "%s (%s) - tap map or list to change",
                 sel_e->id, sel_e->abbr);
        tiku_text(s, font, L.status.x, L.status.y + font->ascent, hint, muted);
    }
    draw_btn(s, st, L.apply_btn, DT_CTL_APPLY, "Apply",
             sel >= 0 && (size_t)sel != cur_idx, 1);

    /* Dropdown popup overlays the map when opened. */
    if (st->dropdown_open) {
        draw_dropdown_popup(s, st, &L, now, clk_state, cur_idx);
    }
}

static int hit_ctl(const dt_prefs_t *st, const dt_layout_t *L, int x, int y)
{
    if (st->dropdown_open && rect_has(L->popup, x, y)) {
        return DT_CTL_POPUP;
    }
    if (rect_has(L->dropdown, x, y)) return DT_CTL_DROPDOWN;
    if (rect_has(L->prev_btn, x, y) && tiku_list_chosen(&st->tz_list) > 0) {
        return DT_CTL_PREV;
    }
    if (rect_has(L->next_btn, x, y)) {
        int sel = tiku_list_chosen(&st->tz_list);
        if (sel >= 0 && (size_t)(sel + 1) < surface_tz_count()) {
            return DT_CTL_NEXT;
        }
    }
    if (st->has_ntp && st->net_ready && rect_has(L->sync_btn, x, y)) {
        return DT_CTL_SYNC;
    }
    if (rect_has(L->apply_btn, x, y)) {
        int sel = tiku_list_chosen(&st->tz_list);
        if (sel >= 0 && (size_t)sel != surface_tz_current_index()) {
            return DT_CTL_APPLY;
        }
    }
    if (rect_has(L->map, x, y)) return DT_CTL_MAP;
    return 0;
}

static int dt_start(void **state_out, const tiku_app_services_t *services)
{
    dt_prefs_t *st = calloc(1, sizeof *st);
    dt_layout_t L;
    size_t cur_idx;

    if (st == NULL) return -1;
    st->services = services;
    st->w = DT_WIN_W;
    st->h = DT_WIN_H;
    st->last_tap_idx = -1;
    st->drag_press_row = -1;
    tiku_dialog_init(&st->dialog);
    tiku_list_init(&st->tz_list, 1);
    tiku_list_set_row_h(&st->tz_list, DT_ROW_H);
    tiku_list_set_count(&st->tz_list, (int)surface_tz_count());
    tiku_scroll_init(&st->tz_scroll, 1);

    cur_idx = surface_tz_current_index();
    tiku_list_select_only(&st->tz_list, (int)cur_idx);
    refresh_state(st);
    dt_layout(st, &L);
    sync_scroll_bounds(st, &L);
    ensure_row_visible(st, (int)cur_idx, &L);

    st->id = services->open_drawn(services->ctx, "Date & Time",
                                  DT_WIN_W, DT_WIN_H, dt_draw, st);
    if (st->id == 0u) {
        free(st);
        return -1;
    }
    request_redraw(st);
    *state_out = st;
    return 0;
}

static void dt_stop(void *state)
{
    free(state);
}

static int dt_event(void *state, const tiku_event_t *ev)
{
    dt_prefs_t *st = state;
    dt_layout_t L;

    if (st == NULL || ev == NULL) return 0;
    if (ev->type == TIKU_EVENT_CLOSE) return 1;
    dt_layout(st, &L);
    sync_scroll_bounds(st, &L);

    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        int sel = tiku_list_chosen(&st->tz_list);
        int cnt = (int)surface_tz_count();
        if (ev->key == TIKU_KEY_ESCAPE) {
            if (st->dropdown_open) {
                st->dropdown_open = 0;
                request_redraw(st);
                return 0;
            }
            return 1;
        }
        if ((ev->key == TIKU_KEY_UP || ev->key == TIKU_KEY_LEFT) && sel > 0) {
            select_tz_index(st, sel - 1, &L);
            request_redraw(st);
        } else if ((ev->key == TIKU_KEY_DOWN || ev->key == TIKU_KEY_RIGHT) &&
                   sel + 1 < cnt) {
            select_tz_index(st, sel + 1, &L);
            request_redraw(st);
        } else if (ev->key == ' ') {
            st->dropdown_open = !st->dropdown_open;
            if (st->dropdown_open && sel >= 0) ensure_row_visible(st, sel, &L);
            request_redraw(st);
        } else if (ev->key == TIKU_KEY_RETURN) {
            if (st->dropdown_open) {
                st->dropdown_open = 0;
                request_redraw(st);
            } else {
                apply_selected_tz(st);
            }
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_WHEEL && st->dropdown_open &&
        rect_has(L.popup, ev->x, ev->y) && ev->dy) {
        int next = tiku_scroll_to(&st->tz_scroll, st->tz_list.top + ev->dy);
        tiku_list_scroll_to(&st->tz_list, next, L.popup_rows);
        request_redraw(st);
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1) {
        if (st->dropdown_open) {
            if (rect_has(L.popup, ev->x, ev->y)) {
                if (rect_has(L.popup_bar, ev->x, ev->y)) {
                    int track = L.popup_bar.h - 2 * DT_BAR_W;
                    int next = tiku_scroll_press(&st->tz_scroll, track,
                                                 ev->y - L.popup_bar.y - DT_BAR_W);
                    st->drag_mode = 2;
                    tiku_list_scroll_to(&st->tz_list, next, L.popup_rows);
                } else {
                    st->drag_mode = 1;
                    st->drag_press_y = ev->y;
                    st->drag_press_top = st->tz_list.top;
                    st->drag_press_row = tiku_list_at(&st->tz_list, L.popup_rows,
                                                      ev->x, ev->y);
                    if (st->drag_press_row >= 0 &&
                        (size_t)st->drag_press_row < surface_tz_count()) {
                        tiku_list_select_only(&st->tz_list, st->drag_press_row);
                    }
                }
                request_redraw(st);
                return 0;
            }
            if (rect_has(L.dropdown, ev->x, ev->y)) {
                st->dropdown_open = 0;
                st->pressed_ctl = 0;
                request_redraw(st);
                return 0;
            }
            /* Tapping outside closes the popup without losing the selection. */
            st->dropdown_open = 0;
            request_redraw(st);
            if (!rect_has(L.apply_btn, ev->x, ev->y) &&
                !rect_has(L.prev_btn, ev->x, ev->y) &&
                !rect_has(L.next_btn, ev->x, ev->y) &&
                !rect_has(L.sync_btn, ev->x, ev->y)) {
                return 0;
            }
        }

        if (rect_has(L.map, ev->x, ev->y)) {
            int picked = (int)map_pick_tz(L.map, ev->x, ev->y);
            st->drag_mode = 3;
            select_tz_index(st, picked, &L);
            request_redraw(st);
            return 0;
        }
        st->pressed_ctl = hit_ctl(st, &L, ev->x, ev->y);
        request_redraw(st);
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_MOVE) {
        if (st->drag_mode == 2 && st->tz_scroll.tracking) {
            int track = L.popup_bar.h - 2 * DT_BAR_W;
            int next = tiku_scroll_drag(&st->tz_scroll, track,
                                        ev->y - L.popup_bar.y - DT_BAR_W);
            tiku_list_scroll_to(&st->tz_list, next, L.popup_rows);
            request_redraw(st);
            return 0;
        }
        if (st->drag_mode == 1) {
            int dy = st->drag_press_y - ev->y;
            if (dy > 6 || dy < -6) {
                int next = tiku_scroll_to(&st->tz_scroll,
                                          st->drag_press_top + dy / DT_ROW_H);
                st->drag_press_row = -1;
                tiku_list_scroll_to(&st->tz_list, next, L.popup_rows);
                request_redraw(st);
            }
            return 0;
        }
        if (st->drag_mode == 3) {
            int picked = (int)map_pick_tz(L.map, ev->x, ev->y);
            if (picked != tiku_list_chosen(&st->tz_list)) {
                select_tz_index(st, picked, &L);
                request_redraw(st);
            }
            return 0;
        }
        int h = hit_ctl(st, &L, ev->x, ev->y);
        if (h != st->hover_ctl) {
            st->hover_ctl = h;
            request_redraw(st);
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_UP && ev->button == 1) {
        if (st->drag_mode != 0) {
            if (st->drag_mode == 1) {
                int row = tiku_list_at(&st->tz_list, L.popup_rows, ev->x, ev->y);
                if (row >= 0 && row == st->drag_press_row &&
                    (size_t)row < surface_tz_count()) {
                    select_tz_index(st, row, &L);
                    st->dropdown_open = 0;
                }
            } else if (st->drag_mode == 3) {
                int picked = (int)map_pick_tz(L.map, ev->x, ev->y);
                select_tz_index(st, picked, &L);
                if (picked == st->last_tap_idx &&
                    ev->time_us > st->last_tap_us &&
                    ev->time_us - st->last_tap_us <= DT_DBLTAP_US) {
                    st->last_tap_idx = -1;
                    st->last_tap_us = 0;
                    apply_selected_tz(st);
                } else {
                    st->last_tap_idx = picked;
                    st->last_tap_us = ev->time_us;
                }
            }
            st->drag_mode = 0;
            st->drag_press_row = -1;
            tiku_scroll_release(&st->tz_scroll);
            request_redraw(st);
            return 0;
        }
        int pressed = st->pressed_ctl;
        int hit = hit_ctl(st, &L, ev->x, ev->y);
        st->pressed_ctl = 0;
        if (pressed != 0 && pressed == hit) {
            int sel = tiku_list_chosen(&st->tz_list);
            if (pressed == DT_CTL_DROPDOWN) {
                st->dropdown_open = !st->dropdown_open;
                if (st->dropdown_open && sel >= 0) {
                    ensure_row_visible(st, sel, &L);
                }
                request_redraw(st);
            } else if (pressed == DT_CTL_PREV && sel > 0) {
                select_tz_index(st, sel - 1, &L);
                request_redraw(st);
            } else if (pressed == DT_CTL_NEXT &&
                       sel >= 0 && (size_t)(sel + 1) < surface_tz_count()) {
                select_tz_index(st, sel + 1, &L);
                request_redraw(st);
            } else if (pressed == DT_CTL_APPLY) {
                apply_selected_tz(st);
            } else if (pressed == DT_CTL_SYNC) {
                int rc = surface_os_net_write("/sys/net/ntp/sync", "sync", 4u);
                if (rc == 0) {
                    set_notice(st, "Synchronizing clock...", 0);
                } else {
                    set_notice(st, "NTP sync unavailable.", 1);
                }
                refresh_state(st);
                request_redraw(st);
            }
        } else {
            request_redraw(st);
        }
        return 0;
    }
    return 0;
}

static void dt_tick(void *state, int64_t now_us)
{
    dt_prefs_t *st = state;
    time_t sec = time(NULL);
    int dirty = 0;

    if (st == NULL) return;
    if (sec != st->last_sec) {
        st->last_sec = sec;
        dirty = 1;
    }
    if (now_us - st->last_poll_us >= DT_POLL_US) {
        st->last_poll_us = now_us;
        refresh_state(st);
        dirty = 1;
    }
    if (dirty) {
        request_redraw(st);
    }
}

const tiku_app_descriptor_t surface_datetime_prefs_app = {
    .id = "org.tikuos.datetime-prefs",
    .name = "Date & Time",
    .start = dt_start,
    .stop = dt_stop,
    .event = dt_event,
    .tick = dt_tick
};
