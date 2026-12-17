/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets_dengue.c - floating Dengue (Singapore) desktop widget with inline
 *                    6-digit postal input, BeOS 3D touch keypad, nearest
 *                    cluster distance calculation, and SG weekly/YTD totals.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widgets_dengue.h"
#if SURFACE_NET_PREFS
#include "data_sources.h"
#endif
#include "widgets_util.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

extern int tiku_posix_open(const char *path, int flags) __attribute__((weak));
extern ssize_t tiku_posix_read(int fd, void *buf, size_t n) __attribute__((weak));
extern ssize_t tiku_posix_write(int fd, const void *buf, size_t n) __attribute__((weak));
extern int tiku_posix_close(int fd) __attribute__((weak));

#define DENGUE_W      298
#define DENGUE_H      316
#define DENGUE_H_PAD  428

static const char dengue_store_path[] = "/data/ts/dengue";

static tiku_workspace_t        *dengue_ws;
static tiku_window_t           *dengue_win;
static int                     *dengue_dirty;
static wmore_drag_t             dengue_drag;
static surface_dengue_snapshot_t dengue_snap;
static int                      dengue_loaded;
static int                      dengue_editing;
static char                     dengue_edit_buf[8];
static char                     dengue_err_msg[32];
#if SURFACE_NET_PREFS
static uint32_t                 dengue_last_sync_seq;
static uint8_t                  dengue_last_sync_state;
#endif

static tiku_rgb_t d_mix(tiku_rgb_t a, tiku_rgb_t b, unsigned alpha)
{
    return tiku_rgb_mix(a, b, alpha);
}

static void d_fit_text(const tiku_font_t *font, const char *src, int max_w,
                       char *out, size_t cap)
{
    size_t len;

    if (out == NULL || cap == 0u) return;
    if (src == NULL || max_w <= 0) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%s", src);
    if (tiku_text_width(font, out) <= max_w) return;
    len = strlen(out);
    while (len > 0u) {
        len--;
        if (len + 4u < cap) {
            memcpy(out + len, "...", 4u);
            if (tiku_text_width(font, out) <= max_w) return;
        }
    }
    out[0] = '\0';
}

static tiku_rect_t d_clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);

    if (x1 <= x0 || y1 <= y0) return (tiku_rect_t){ 0, 0, 0, 0 };
    return (tiku_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

static unsigned d_btn_pressed(tiku_rect_t r)
{
    return (dengue_drag.down && !dengue_drag.dragging &&
            wmore_pt_in(r, dengue_drag.start_x, dengue_drag.start_y))
               ? TIKU_S_PRESSED : 0u;
}

static void dengue_redraw(void)
{
    if (dengue_win && dengue_win->open) {
        tiku_trk_builtin_damage(dengue_win, dengue_win->frame);
    }
    if (dengue_dirty) *dengue_dirty = 1;
}

static void dengue_apply_height(void)
{
    int target_h;
    tiku_surface_t *ws_s;

    if (!dengue_win || !dengue_win->open) return;
    target_h = dengue_editing ? DENGUE_H_PAD : DENGUE_H;
    if (dengue_win->frame.h != target_h) {
        tiku_trk_builtin_damage(dengue_win, dengue_win->frame);
        dengue_win->frame.h = target_h;
        ws_s = dengue_ws ? tiku_workspace_surface(dengue_ws) : NULL;
        if (ws_s && dengue_win->frame.y + target_h > ws_s->h - 8) {
            int ny = ws_s->h - 8 - target_h;
            dengue_win->frame.y = ny < 20 ? 20 : ny;
        }
        if (dengue_ws) tiku_workspace_cache_forget(dengue_ws, dengue_win);
        (void)tiku_trk_builtin_shell_window_frame(
            (uint32_t)dengue_win->generation, dengue_win->frame);
    }
    dengue_redraw();
}

static void dengue_notify_sync_postal(const char *postal)
{
#if SURFACE_NET_PREFS
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    int fd = tiku_posix_open("/surface/sync/dengue/postal", O_WRONLY);
    if (fd >= 0) {
        (void)tiku_posix_write(fd, postal, strlen(postal));
        (void)tiku_posix_close(fd);
    }
    fd = tiku_posix_open("/surface/sync/refresh", O_WRONLY);
    if (fd >= 0) {
        (void)tiku_posix_write(fd, "dengue", 6u);
        (void)tiku_posix_close(fd);
    }
#else
    (void)postal;
#endif
}

static void dengue_request_sync(void)
{
#if SURFACE_NET_PREFS
    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    int fd = tiku_posix_open("/surface/sync/refresh", O_WRONLY);
    if (fd >= 0) {
        (void)tiku_posix_write(fd, "dengue", 6u);
        (void)tiku_posix_close(fd);
    }
#endif
}

/** @brief Persist Dengue widget postal code and latest headline stats to /data/ts/dengue. */
static void dengue_save(void)
{
    char buf[256];
    int n, fd;

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_write == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    n = snprintf(buf, sizeof buf,
                 "postal=%s\narea=%s\ncases_now=%u\ncases_prev=%u\ncases_year=%lu\n"
                 "week=%s\nyear=%s\nupdated=%s\n",
                 dengue_snap.postal, dengue_snap.area,
                 (unsigned)dengue_snap.cases_now,
                 (unsigned)dengue_snap.cases_prev_week,
                 (unsigned long)dengue_snap.cases_year,
                 dengue_snap.week_label, dengue_snap.year_label,
                 dengue_snap.updated);
    if (n <= 0 || (size_t)n >= sizeof buf) return;
    fd = tiku_posix_open(dengue_store_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    (void)tiku_posix_write(fd, buf, (size_t)n);
    (void)tiku_posix_close(fd);
}

static void dengue_ensure_loaded(void)
{
    char buf[256];
    ssize_t got;
    int fd;

    if (dengue_loaded) return;
    dengue_loaded = 1;
    surface_dengue_seed_default(&dengue_snap, "119077");

    if ((uintptr_t)tiku_posix_open == 0u ||
        (uintptr_t)tiku_posix_read == 0u ||
        (uintptr_t)tiku_posix_close == 0u) {
        return;
    }
    fd = tiku_posix_open(dengue_store_path, O_RDONLY);
    if (fd < 0) return;
    got = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return;
    buf[got] = '\0';

    char *line = buf;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (eq && eq > line) {
            *eq = '\0';
            const char *val = eq + 1;
            size_t vlen = strlen(val);
            if (vlen > 0u && val[vlen - 1u] == '\r') vlen--;
            if (strcmp(line, "postal") == 0) {
                char norm[8];
                if (surface_dengue_valid_postal(val, vlen, norm)) {
                    snprintf(dengue_snap.postal, sizeof dengue_snap.postal, "%s", norm);
                    (void)surface_dengue_sector_lookup(
                        dengue_snap.postal, &dengue_snap.user_lat_e5,
                        &dengue_snap.user_lon_e5, dengue_snap.area,
                        sizeof dengue_snap.area);
                    surface_dengue_recompute_distances(&dengue_snap);
                }
            } else if (strcmp(line, "cases_now") == 0 && vlen > 0u) {
                unsigned long v = strtoul(val, NULL, 10);
                if (v <= 65535u) dengue_snap.cases_now = (uint16_t)v;
            } else if (strcmp(line, "cases_prev") == 0 && vlen > 0u) {
                unsigned long v = strtoul(val, NULL, 10);
                if (v <= 65535u) dengue_snap.cases_prev_week = (uint16_t)v;
            } else if (strcmp(line, "cases_year") == 0 && vlen > 0u) {
                unsigned long v = strtoul(val, NULL, 10);
                if (v <= 999999u) dengue_snap.cases_year = (uint32_t)v;
            } else if (strcmp(line, "week") == 0 && vlen > 0u) {
                snprintf(dengue_snap.week_label, sizeof dengue_snap.week_label,
                         "%.*s", (int)vlen, val);
            } else if (strcmp(line, "year") == 0 && vlen > 0u) {
                snprintf(dengue_snap.year_label, sizeof dengue_snap.year_label,
                         "%.*s", (int)vlen, val);
            } else if (strcmp(line, "updated") == 0 && vlen > 0u) {
                snprintf(dengue_snap.updated, sizeof dengue_snap.updated,
                         "%.*s", (int)vlen, val);
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
}

typedef struct {
    tiku_rect_t hero;
    tiku_rect_t banner;
    tiku_rect_t sync_btn;
    tiku_rect_t postal_box;
    tiku_rect_t edit_btn;
    tiku_rect_t card_now;
    tiku_rect_t card_year;
    tiku_rect_t pad_box;
    tiku_rect_t digit_btn[10]; /* index 0..9 -> '1'..'9','0' */
    tiku_rect_t clr_btn;
    tiku_rect_t bs_btn;
    tiku_rect_t apply_btn;
} dengue_layout_t;

static dengue_layout_t dengue_layout(tiku_rect_t r)
{
    dengue_layout_t l;
    int pad = 8;
    int cw = r.w - 2 * pad;
    int half = (cw - 6) / 2;

    memset(&l, 0, sizeof l);
    l.hero = (tiku_rect_t){ r.x + pad, r.y + 7, cw, 184 };
    l.banner = (tiku_rect_t){ l.hero.x, l.hero.y, l.hero.w, 38 };
    l.sync_btn = (tiku_rect_t){ l.banner.x + l.banner.w - 64,
                                l.banner.y + 6, 58, 26 };
    l.postal_box = (tiku_rect_t){ l.hero.x + 50, l.hero.y + 44, 72, 26 };
    l.edit_btn = (tiku_rect_t){ l.hero.x + l.hero.w - 64,
                                l.hero.y + 44, 58, 26 };
    l.card_now = (tiku_rect_t){ l.hero.x, l.hero.y + l.hero.h + 7, half, 85 };
    l.card_year = (tiku_rect_t){ l.card_now.x + half + 6, l.card_now.y,
                                 cw - half - 6, 85 };

    l.pad_box = (tiku_rect_t){ l.hero.x, l.card_now.y + l.card_now.h + 7,
                               cw, 104 };
    {
        int kx0 = l.pad_box.x + 6;
        int kgap = 5;
        int kw = (l.pad_box.w - 12 - 4 * kgap) / 5;
        int kh = 28;
        int ky0 = l.pad_box.y + 6;
        int ky1 = ky0 + kh + 5;
        int ky2 = ky1 + kh + 5;

        for (int i = 0; i < 5; i++) {
            l.digit_btn[i] = (tiku_rect_t){ kx0 + i * (kw + kgap), ky0, kw, kh };
            l.digit_btn[5 + i] = (tiku_rect_t){ kx0 + i * (kw + kgap), ky1, kw, kh };
        }
        l.clr_btn = (tiku_rect_t){ kx0, ky2, 74, kh };
        l.bs_btn = (tiku_rect_t){ l.clr_btn.x + l.clr_btn.w + kgap, ky2, 74, kh };
        l.apply_btn = (tiku_rect_t){ l.bs_btn.x + l.bs_btn.w + kgap, ky2,
                                     (l.pad_box.x + l.pad_box.w - 6) -
                                         (l.bs_btn.x + l.bs_btn.w + kgap),
                                     kh };
    }
    return l;
}

/* Alert tier: 2=Red, 1=Amber/Yellow, 0=Low/Green. */
static int dengue_alert_level(void)
{
    if (dengue_snap.cluster_count == 0u) return 0;
    const surface_dengue_cluster_t *n0 = &dengue_snap.clusters[0];
    if ((n0->dist_m < 1000u && n0->cases >= 10u) || n0->dist_m < 350u) {
        return 2;
    }
    if (n0->dist_m < 2500u || (n0->cases >= 10u && n0->dist_m < 4000u)) {
        return 1;
    }
    return 0;
}

static void dengue_paint(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                         void *ctx)
{
    const tiku_font_t *sf = wmore_small_font();
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *big = wmore_big_font();
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t card_bg = TIKU_C_DOC;
    int dark_card = wmore_is_dark();
    int lvl = dengue_alert_level();
    tiku_rgb_t accent = wmore_color(
        lvl == 2 ? TIKU_RGB(0xdc, 0x26, 0x26)
      : lvl == 1 ? TIKU_RGB(0xd9, 0x77, 0x06)
                 : TIKU_RGB(0x16, 0xa3, 0x4a));
    tiku_rgb_t accent_ink = dark_card ? d_mix(accent, 0xffffff, 110u) : accent;
    tiku_rgb_t hero_bg = d_mix(card_bg, accent, 22u);
    tiku_rgb_t banner_bg = d_mix(card_bg, accent, 48u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, card_bg);
    tiku_rgb_t sep = d_mix(card_bg, border, 130u);
    dengue_layout_t l = dengue_layout(r);
    tiku_rect_t saved = s->clip;
    char dist_s[20], now_s[20], year_s[20], prev_s[32], upd_s[32], info_s[48];
    uint32_t sync_epoch = 0u;
    int syncing = 0;

    (void)w;
    (void)ctx;
    dengue_ensure_loaded();
    tiku_ui_panel(s, r);

    /* Main hero card with NEA-alert-tinted header banner. */
    tiku_fill_round(s, l.hero, 6, TIKU_CORNER_ALL, hero_bg);
    tiku_fill_round(s, l.banner, 6, TIKU_CORNER_TOP, banner_bg);
    tiku_hline(s, l.hero.x + 1, l.banner.y + l.banner.h, l.hero.w - 2,
               d_mix(border, accent, 60u));
    tiku_frame_round(s, l.hero, 6, TIKU_CORNER_ALL, border);

    /* Banner title, alert badge chip, and Sync button. */
    tiku_text(s, bold, l.banner.x + 10,
              l.banner.y + (l.banner.h - bold->height) / 2 + bold->ascent,
              "Dengue (SG)", TIKU_C_TEXT);
    {
        const char *lvl_lbl = (lvl == 2) ? "RED" : (lvl == 1) ? "ALERT" : "LOW";
        int tw = tiku_text_width(bold, "Dengue (SG)");
        int bw = tiku_text_width(sf, lvl_lbl) + 12;
        tiku_rect_t badge = { l.banner.x + 16 + tw,
                              l.banner.y + (l.banner.h - 18) / 2, bw, 18 };
        if (badge.x + badge.w < l.sync_btn.x - 6) {
            tiku_fill_round(s, badge, 4, TIKU_CORNER_ALL, accent);
            tiku_text_centered(s, sf, badge, lvl_lbl, TIKU_C_SELTEXT);
        }
    }
    tiku_ui_button(s, l.sync_btn, "Sync", d_btn_pressed(l.sync_btn));

    /* Postal code row: label, sunken input box, resolved SG area, Edit/Done button. */
    tiku_text(s, sf, l.hero.x + 10,
              l.postal_box.y + (l.postal_box.h - sf->height) / 2 + sf->ascent,
              "Postal", quiet);
    tiku_ui_sunken(s, l.postal_box, TIKU_C_DOC);
    if (dengue_editing) {
        tiku_frame(s, l.postal_box, TIKU_C_FOCUS);
    }
    {
        const char *shown = dengue_editing ? dengue_edit_buf : dengue_snap.postal;
        int tx = l.postal_box.x + 8;
        int ty = l.postal_box.y + (l.postal_box.h - bold->height) / 2 + bold->ascent;
        tiku_text(s, bold, tx, ty, shown, TIKU_C_TEXT);
        if (dengue_editing) {
            int cw = tiku_text_width(bold, shown);
            int cx = tx + cw + 1;
            if (cx < l.postal_box.x + l.postal_box.w - 4) {
                tiku_vline(s, cx, l.postal_box.y + 5, l.postal_box.h - 10,
                           TIKU_C_FOCUS);
            }
        }
    }
    {
        int ax = l.postal_box.x + l.postal_box.w + 8;
        int aw = l.edit_btn.x - ax - 6;
        const char *sub = (dengue_err_msg[0] != '\0') ? dengue_err_msg
                                                      : dengue_snap.area;
        tiku_rgb_t scol = (dengue_err_msg[0] != '\0')
                              ? wmore_color(TIKU_C_DANGER)
                              : TIKU_C_TEXT;
        if (aw > 12) {
            char fitted[40];
            d_fit_text(sf, sub, aw, fitted, sizeof fitted);
            tiku_text(s, sf, ax,
                      l.postal_box.y + (l.postal_box.h - sf->height) / 2 + sf->ascent,
                      fitted, scol);
        }
    }
    tiku_ui_button(s, l.edit_btn, dengue_editing ? "Done" : "Edit",
                   (dengue_editing ? TIKU_S_ON : 0u) | d_btn_pressed(l.edit_btn));

    /* Nearest cluster section. */
    tiku_hline(s, l.hero.x + 10, l.hero.y + 76, l.hero.w - 20, sep);
    tiku_text(s, sf, l.hero.x + 10, l.hero.y + 81 + sf->ascent,
              "Nearest Dengue Cluster", quiet);

#if SURFACE_NET_PREFS
    {
        surface_sync_feed_status_t fst;
        surface_sync_get_feed_status(SURFACE_SYNC_FEED_DENGUE, &fst);
        if (fst.state == SURFACE_SYNC_ST_FETCHING ||
            fst.state == SURFACE_SYNC_ST_PARSING) {
            syncing = 1;
        }
        if (fst.last_success_epoch != 0u) {
            sync_epoch = fst.last_success_epoch;
        }
    }
#endif
    if (syncing) {
        snprintf(upd_s, sizeof upd_s, "Syncing...");
    } else if (sync_epoch != 0u) {
        time_t t = (time_t)sync_epoch;
        struct tm tmv;
        (void)localtime_r(&t, &tmv);
        snprintf(upd_s, sizeof upd_s, "Upd %02d:%02d", tmv.tm_hour, tmv.tm_min);
    } else {
        snprintf(upd_s, sizeof upd_s, "%s",
                 dengue_snap.updated[0] ? dengue_snap.updated : "NEA");
    }
    {
        int uw = tiku_text_width(sf, upd_s);
        tiku_text(s, sf, l.hero.x + l.hero.w - 10 - uw,
                  l.hero.y + 81 + sf->ascent, upd_s, quiet);
    }

    if (dengue_snap.cluster_count > 0u) {
        const surface_dengue_cluster_t *n0 = &dengue_snap.clusters[0];
        int is_red = (n0->cases >= 10u);
        tiku_rgb_t c_col = wmore_color(
            is_red ? TIKU_RGB(0xdc, 0x26, 0x26) : TIKU_RGB(0xd9, 0x77, 0x06));
        tiku_rgb_t c_bg = dark_card ? d_mix(card_bg, c_col, 62u)
                                    : d_mix(card_bg, c_col, 36u);
        tiku_rgb_t c_ink = dark_card ? d_mix(c_col, 0xffffff, 130u) : c_col;
        char cbadge[28];

        surface_dengue_format_dist(n0->dist_m, dist_s, sizeof dist_s);
        tiku_text(s, big, l.hero.x + 10, l.hero.y + 98 + big->ascent,
                  dist_s, TIKU_C_TEXT);

        snprintf(cbadge, sizeof cbadge, is_red ? "%u cases (RED)" : "%u cases",
                 (unsigned)n0->cases);
        {
            int pw = tiku_text_width(sf, cbadge) + 14;
            tiku_rect_t pill = { l.hero.x + l.hero.w - 10 - pw,
                                 l.hero.y + 103, pw, 20 };
            tiku_fill_round(s, pill, 4, TIKU_CORNER_ALL, c_bg);
            tiku_text_centered(s, sf, pill, cbadge, c_ink);
        }

        {
            char fitted[SURFACE_DENGUE_LOCALITY_MAX];
            d_fit_text(bold, n0->locality, l.hero.w - 20, fitted, sizeof fitted);
            tiku_text(s, bold, l.hero.x + 10, l.hero.y + 132 + bold->ascent,
                      fitted, accent_ink);
        }
    } else {
        tiku_text(s, big, l.hero.x + 10, l.hero.y + 98 + big->ascent,
                  "Clear", accent_ink);
        tiku_text(s, sf, l.hero.x + 10, l.hero.y + 134 + sf->ascent,
                  "No active clusters reported", quiet);
    }

    /* Active clusters summary footer inside hero card. */
    tiku_hline(s, l.hero.x + 10, l.hero.y + 154, l.hero.w - 20, sep);
    snprintf(info_s, sizeof info_s, "%u active (%u red)",
             (unsigned)dengue_snap.active_clusters,
             (unsigned)dengue_snap.red_clusters);
    tiku_text(s, sf, l.hero.x + 10, l.hero.y + 161 + sf->ascent,
              info_s, TIKU_C_TEXT);
    if (dengue_snap.cluster_count >= 2u) {
        char d2[16], next_s[40];
        surface_dengue_format_dist(dengue_snap.clusters[1].dist_m, d2, sizeof d2);
        snprintf(next_s, sizeof next_s, "Next: %s (%u)",
                 d2, (unsigned)dengue_snap.clusters[1].cases);
        int nw = tiku_text_width(sf, next_s);
        tiku_text(s, sf, l.hero.x + l.hero.w - 10 - nw,
                  l.hero.y + 161 + sf->ascent, next_s, quiet);
    }

    /* Bottom row: Singapore overall cases now (left) and year total (right). */
    tiku_fill_round(s, l.card_now, 5, TIKU_CORNER_ALL, card_bg);
    tiku_frame_round(s, l.card_now, 5, TIKU_CORNER_ALL, border);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 6,
                                      l.card_now.w - 8, sf->height },
                       "SG Cases (Now)", quiet);
    surface_dengue_format_commas(dengue_snap.cases_now, now_s, sizeof now_s);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 23,
                                      l.card_now.w - 8, big->height },
                       now_s, accent_ink);
    tiku_clip_set(s, d_clip_intersect(saved,
        (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 53,
                       l.card_now.w - 8, 28 }));
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 54,
                                      l.card_now.w - 8, sf->height },
                       dengue_snap.week_label[0] ? dengue_snap.week_label : "This E-Week",
                       TIKU_C_TEXT);
    snprintf(prev_s, sizeof prev_s, "Prev wk: %u",
             (unsigned)dengue_snap.cases_prev_week);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 68,
                                      l.card_now.w - 8, sf->height },
                       prev_s, quiet);
    tiku_clip_set(s, saved);

    tiku_fill_round(s, l.card_year, 5, TIKU_CORNER_ALL, card_bg);
    tiku_frame_round(s, l.card_year, 5, TIKU_CORNER_ALL, border);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 6,
                                      l.card_year.w - 8, sf->height },
                       "SG Cases (Year)", quiet);
    surface_dengue_format_commas(dengue_snap.cases_year, year_s, sizeof year_s);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 23,
                                      l.card_year.w - 8, big->height },
                       year_s, TIKU_C_TEXT);
    tiku_clip_set(s, d_clip_intersect(saved,
        (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 53,
                       l.card_year.w - 8, 28 }));
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 54,
                                      l.card_year.w - 8, sf->height },
                       dengue_snap.year_label[0] ? dengue_snap.year_label : "Year to date",
                       TIKU_C_TEXT);
    snprintf(info_s, sizeof info_s, "%u in clusters",
             (unsigned)dengue_snap.cluster_cases_total);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 68,
                                      l.card_year.w - 8, sf->height },
                       info_s, quiet);
    tiku_clip_set(s, saved);

    /* Optional inline BeOS 3D touch numeric keypad when editing postal code. */
    if (dengue_editing && r.h >= 390) {
        static const char *const klbl[10] = {
            "1", "2", "3", "4", "5", "6", "7", "8", "9", "0"
        };
        int can_apply = surface_dengue_valid_postal(
            dengue_edit_buf, strlen(dengue_edit_buf), NULL);

        tiku_fill_round(s, l.pad_box, 5, TIKU_CORNER_ALL, card_bg);
        tiku_frame_round(s, l.pad_box, 5, TIKU_CORNER_ALL, border);
        for (int i = 0; i < 10; i++) {
            tiku_ui_button(s, l.digit_btn[i], klbl[i],
                           d_btn_pressed(l.digit_btn[i]));
        }
        tiku_ui_button(s, l.clr_btn, "Clear", d_btn_pressed(l.clr_btn));
        tiku_ui_button(s, l.bs_btn, "Bksp", d_btn_pressed(l.bs_btn));
        tiku_ui_button(s, l.apply_btn, "Set Postal",
                       (can_apply ? TIKU_S_DEFAULT : TIKU_S_DISABLED) |
                       (can_apply ? d_btn_pressed(l.apply_btn) : 0u));
    }
}

static void dengue_begin_edit(void)
{
    dengue_editing = 1;
    snprintf(dengue_edit_buf, sizeof dengue_edit_buf, "%s", dengue_snap.postal);
    dengue_err_msg[0] = '\0';
    dengue_apply_height();
}

static void dengue_commit_edit(void)
{
    if (surface_dengue_widget_set_postal(dengue_edit_buf)) {
        dengue_editing = 0;
        dengue_err_msg[0] = '\0';
        dengue_notify_sync_postal(dengue_snap.postal);
        dengue_apply_height();
    } else {
        snprintf(dengue_err_msg, sizeof dengue_err_msg, "Use 6-digit SG code");
        dengue_redraw();
    }
}

static void dengue_push_digit(char d)
{
    size_t n = strlen(dengue_edit_buf);

    if (n >= SURFACE_DENGUE_POSTAL_LEN) {
        /* Fresh entry after 6 digits already shown: start new code cleanly. */
        dengue_edit_buf[0] = d;
        dengue_edit_buf[1] = '\0';
    } else {
        dengue_edit_buf[n] = d;
        dengue_edit_buf[n + 1u] = '\0';
    }
    dengue_err_msg[0] = '\0';
    dengue_redraw();
}

static int dengue_any_btn_pressed(const dengue_layout_t *l)
{
    if (d_btn_pressed(l->sync_btn) || d_btn_pressed(l->edit_btn)) return 1;
    if (dengue_editing) {
        for (int i = 0; i < 10; i++) {
            if (d_btn_pressed(l->digit_btn[i])) return 1;
        }
        if (d_btn_pressed(l->clr_btn) || d_btn_pressed(l->bs_btn) ||
            d_btn_pressed(l->apply_btn)) {
            return 1;
        }
    }
    return 0;
}

static int dengue_event(tiku_window_t *w, const tiku_event_t *ev, void *ctx)
{
    tiku_rect_t r = tiku_window_content(w);
    dengue_layout_t l = dengue_layout(r);
    int had_press;

    (void)ctx;
    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if (ev->key == TIKU_KEY_ESCAPE) {
            if (dengue_editing) {
                dengue_editing = 0;
                dengue_err_msg[0] = '\0';
                dengue_apply_height();
                return 0;
            }
            return 1;
        }
        if (ev->key == TIKU_KEY_RETURN) {
            if (dengue_editing) dengue_commit_edit();
            return 0;
        }
        if (ev->key == TIKU_KEY_BACKSPACE) {
            if (!dengue_editing) dengue_begin_edit();
            size_t n = strlen(dengue_edit_buf);
            if (n > 0u) dengue_edit_buf[n - 1u] = '\0';
            dengue_err_msg[0] = '\0';
            dengue_redraw();
            return 0;
        }
        if (ev->text[0] >= '0' && ev->text[0] <= '9') {
            if (!dengue_editing) {
                dengue_editing = 1;
                dengue_edit_buf[0] = '\0';
                dengue_apply_height();
            }
            dengue_push_digit(ev->text[0]);
            return 0;
        }
        if (ev->key >= '0' && ev->key <= '9') {
            if (!dengue_editing) {
                dengue_editing = 1;
                dengue_edit_buf[0] = '\0';
                dengue_apply_height();
            }
            dengue_push_digit((char)ev->key);
            return 0;
        }
        return 0;
    }

    had_press = dengue_any_btn_pressed(&l);
    if (!wmore_drag_step(dengue_ws, &dengue_drag, w, ev, dengue_dirty)) {
        int now_press = dengue_any_btn_pressed(&l);
        if (had_press != now_press) dengue_redraw();
        return 0;
    }

    if (wmore_pt_in(l.sync_btn, dengue_drag.start_x, dengue_drag.start_y) &&
        wmore_pt_in(l.sync_btn, ev->x, ev->y)) {
        dengue_request_sync();
        dengue_redraw();
        return 0;
    }
    if ((wmore_pt_in(l.edit_btn, dengue_drag.start_x, dengue_drag.start_y) &&
         wmore_pt_in(l.edit_btn, ev->x, ev->y)) ||
        (wmore_pt_in(l.postal_box, dengue_drag.start_x, dengue_drag.start_y) &&
         wmore_pt_in(l.postal_box, ev->x, ev->y))) {
        if (dengue_editing) {
            if (surface_dengue_valid_postal(dengue_edit_buf,
                                            strlen(dengue_edit_buf), NULL)) {
                dengue_commit_edit();
            } else {
                dengue_editing = 0;
                dengue_err_msg[0] = '\0';
                dengue_apply_height();
            }
        } else {
            dengue_begin_edit();
        }
        return 0;
    }

    if (dengue_editing) {
        static const char kdig[10] = {
            '1', '2', '3', '4', '5', '6', '7', '8', '9', '0'
        };
        for (int i = 0; i < 10; i++) {
            if (wmore_pt_in(l.digit_btn[i], dengue_drag.start_x, dengue_drag.start_y) &&
                wmore_pt_in(l.digit_btn[i], ev->x, ev->y)) {
                dengue_push_digit(kdig[i]);
                return 0;
            }
        }
        if (wmore_pt_in(l.clr_btn, dengue_drag.start_x, dengue_drag.start_y) &&
            wmore_pt_in(l.clr_btn, ev->x, ev->y)) {
            dengue_edit_buf[0] = '\0';
            dengue_err_msg[0] = '\0';
            dengue_redraw();
            return 0;
        }
        if (wmore_pt_in(l.bs_btn, dengue_drag.start_x, dengue_drag.start_y) &&
            wmore_pt_in(l.bs_btn, ev->x, ev->y)) {
            size_t n = strlen(dengue_edit_buf);
            if (n > 0u) dengue_edit_buf[n - 1u] = '\0';
            dengue_err_msg[0] = '\0';
            dengue_redraw();
            return 0;
        }
        if (wmore_pt_in(l.apply_btn, dengue_drag.start_x, dengue_drag.start_y) &&
            wmore_pt_in(l.apply_btn, ev->x, ev->y)) {
            dengue_commit_edit();
            return 0;
        }
    }

    if (had_press) dengue_redraw();
    return 0;
}

static void dengue_destroy(tiku_window_t *w, void *ctx)
{
    (void)ctx;
    wmore_drag_cancel(dengue_ws, &dengue_drag, w);
    dengue_editing = 0;
    dengue_win = NULL;
}

tiku_window_t *surface_dengue_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path)
{
    (void)path;
    dengue_ws = workspace;
    dengue_dirty = dirty;
    dengue_ensure_loaded();
    if (!dengue_win || !dengue_win->open) {
        int h = dengue_editing ? DENGUE_H_PAD : DENGUE_H;
        int x = area.x + area.w - DENGUE_W - 28;
        int y = area.y + 38;
        tiku_rect_t frame;

        if (x < area.x + 8) x = area.x + 8;
        if (y + h > area.y + area.h - 8) y = area.y + 12;
        frame = (tiku_rect_t){ x, y, DENGUE_W, h };
        dengue_win = wmore_open_win(workspace, "Dengue (SG)", frame,
                                    dengue_paint, dengue_event, dengue_destroy);
        if (!dengue_win) return NULL;
    }
    tiku_workspace_activate(workspace, dengue_win);
    if (dirty) *dirty = 1;
    return dengue_win;
}

void surface_dengue_widget_tick(int64_t now)
{
    (void)now;
#if SURFACE_NET_PREFS
    if (dengue_win && dengue_win->open) {
        surface_sync_feed_status_t fst;
        surface_sync_get_feed_status(SURFACE_SYNC_FEED_DENGUE, &fst);
        if (fst.seq != dengue_last_sync_seq ||
            fst.state != dengue_last_sync_state) {
            dengue_last_sync_seq = fst.seq;
            dengue_last_sync_state = fst.state;
            dengue_redraw();
        }
    }
#endif
}

void surface_dengue_widget_status(surface_dengue_status_t *out)
{
    char dist_s[20];

    if (!out) return;
    dengue_ensure_loaded();
    memset(out, 0, sizeof *out);
    out->open = (dengue_win && dengue_win->open) ? 1 : 0;
    snprintf(out->postal, sizeof out->postal, "%s", dengue_snap.postal);
    snprintf(out->area, sizeof out->area, "%s", dengue_snap.area);
    if (dengue_snap.cluster_count > 0u) {
        snprintf(out->nearest_name, sizeof out->nearest_name, "%s",
                 dengue_snap.clusters[0].locality);
        out->nearest_dist_m = dengue_snap.clusters[0].dist_m;
        out->nearest_cases = dengue_snap.clusters[0].cases;
    }
    out->active_clusters = dengue_snap.active_clusters;
    out->red_clusters = dengue_snap.red_clusters;
    out->cluster_cases_total = dengue_snap.cluster_cases_total;
    out->cases_now = dengue_snap.cases_now;
    out->cases_prev_week = dengue_snap.cases_prev_week;
    out->cases_year = dengue_snap.cases_year;
    snprintf(out->week_label, sizeof out->week_label, "%s", dengue_snap.week_label);
    snprintf(out->year_label, sizeof out->year_label, "%s", dengue_snap.year_label);
    snprintf(out->updated, sizeof out->updated, "%s", dengue_snap.updated);
    surface_dengue_format_dist(out->nearest_dist_m, dist_s, sizeof dist_s);
    snprintf(out->summary, sizeof out->summary,
             "postal=%s area=%s nearest=%s (%s,%uc) active=%u red=%u now=%u prev=%u year=%lu",
             out->postal, out->area,
             out->nearest_name[0] ? out->nearest_name : "none",
             dist_s, (unsigned)out->nearest_cases,
             (unsigned)out->active_clusters, (unsigned)out->red_clusters,
             (unsigned)out->cases_now, (unsigned)out->cases_prev_week,
             (unsigned long)out->cases_year);
}

int surface_dengue_widget_set_postal(const char *postal)
{
    char norm[8];

    dengue_ensure_loaded();
    if (postal == NULL || !surface_dengue_valid_postal(postal, strlen(postal), norm)) {
        return 0;
    }
    snprintf(dengue_snap.postal, sizeof dengue_snap.postal, "%s", norm);
    dengue_snap.exact_geo = 0u;
    (void)surface_dengue_sector_lookup(dengue_snap.postal,
                                       &dengue_snap.user_lat_e5,
                                       &dengue_snap.user_lon_e5,
                                       dengue_snap.area,
                                       sizeof dengue_snap.area);
    surface_dengue_recompute_distances(&dengue_snap);
    dengue_save();
    dengue_redraw();
    return 1;
}

int surface_dengue_widget_apply_snapshot(const surface_dengue_snapshot_t *snap)
{
    if (snap == NULL || snap->valid == 0u) return 0;
    dengue_ensure_loaded();
    if (snap->postal[0] != '\0') {
        snprintf(dengue_snap.postal, sizeof dengue_snap.postal, "%s", snap->postal);
    }
    if (snap->area[0] != '\0') {
        snprintf(dengue_snap.area, sizeof dengue_snap.area, "%s", snap->area);
    }
    if (snap->user_lat_e5 != 0 || snap->user_lon_e5 != 0) {
        dengue_snap.user_lat_e5 = snap->user_lat_e5;
        dengue_snap.user_lon_e5 = snap->user_lon_e5;
        dengue_snap.exact_geo = snap->exact_geo;
    }
    if (snap->valid & SURFACE_DENGUE_VALID_CLUSTERS) {
        uint8_t n = snap->cluster_count;
        if (n > SURFACE_DENGUE_CLUSTERS_MAX) n = SURFACE_DENGUE_CLUSTERS_MAX;
        dengue_snap.cluster_count = n;
        dengue_snap.active_clusters = snap->active_clusters;
        dengue_snap.red_clusters = snap->red_clusters;
        dengue_snap.cluster_cases_total = snap->cluster_cases_total;
        if (n > 0u) {
            memcpy(dengue_snap.clusters, snap->clusters,
                   (size_t)n * sizeof dengue_snap.clusters[0]);
        }
    }
    surface_dengue_recompute_distances(&dengue_snap);
    if (snap->valid & SURFACE_DENGUE_VALID_TOTALS) {
        dengue_snap.cases_now = snap->cases_now;
        dengue_snap.cases_prev_week = snap->cases_prev_week;
        dengue_snap.cases_year = snap->cases_year;
        if (snap->week_label[0] != '\0') {
            snprintf(dengue_snap.week_label, sizeof dengue_snap.week_label,
                     "%s", snap->week_label);
        }
        if (snap->year_label[0] != '\0') {
            snprintf(dengue_snap.year_label, sizeof dengue_snap.year_label,
                     "%s", snap->year_label);
        }
    }
    if (snap->updated[0] != '\0') {
        snprintf(dengue_snap.updated, sizeof dengue_snap.updated, "%s",
                 snap->updated);
    }
    dengue_snap.valid = SURFACE_DENGUE_VALID_ALL;
    dengue_save();
    dengue_redraw();
    return 1;
}

void surface_dengue_widget_set_cases_now(int count)
{
    dengue_ensure_loaded();
    if (count < 0) count = 0;
    if (count > 65535) count = 65535;
    dengue_snap.cases_now = (uint16_t)count;
    dengue_save();
    dengue_redraw();
}

void surface_dengue_widget_set_cases_prev_week(int count)
{
    dengue_ensure_loaded();
    if (count < 0) count = 0;
    if (count > 65535) count = 65535;
    dengue_snap.cases_prev_week = (uint16_t)count;
    dengue_save();
    dengue_redraw();
}

void surface_dengue_widget_set_cases_year(int count)
{
    dengue_ensure_loaded();
    if (count < 0) count = 0;
    if (count > 999999) count = 999999;
    dengue_snap.cases_year = (uint32_t)count;
    dengue_save();
    dengue_redraw();
}

void surface_dengue_widget_set_updated(const char *updated)
{
    dengue_ensure_loaded();
    if (updated == NULL || updated[0] == '\0') return;
    snprintf(dengue_snap.updated, sizeof dengue_snap.updated, "%s", updated);
    dengue_save();
    dengue_redraw();
}

/* Parse semicolon-separated "lat_e5:lon_e5:cases:locality" entries for MCP/VFS. */
int surface_dengue_widget_set_clusters(const char *spec)
{
    surface_dengue_cluster_t tmp[SURFACE_DENGUE_CLUSTERS_MAX];
    unsigned count = 0u, reds = 0u, tot_cases = 0u;
    const char *p = spec;

    dengue_ensure_loaded();
    if (spec == NULL) return 0;
    while (*p == ' ' || *p == ';') p++;
    if (*p == '\0') {
        dengue_snap.cluster_count = 0u;
        dengue_snap.active_clusters = 0u;
        dengue_snap.red_clusters = 0u;
        dengue_snap.cluster_cases_total = 0u;
        dengue_redraw();
        return 1;
    }
    while (*p != '\0' && count < SURFACE_DENGUE_CLUSTERS_MAX) {
        while (*p == ' ' || *p == ';') p++;
        if (*p == '\0') break;
        const char *semi = strchr(p, ';');
        const char *end = semi ? semi : p + strlen(p);
        const char *c1 = memchr(p, ':', (size_t)(end - p));
        if (!c1) return 0;
        const char *c2 = memchr(c1 + 1, ':', (size_t)(end - (c1 + 1)));
        if (!c2) return 0;
        const char *c3 = memchr(c2 + 1, ':', (size_t)(end - (c2 + 1)));
        if (!c3 || c3 + 1 >= end) return 0;

        char *ep = NULL;
        long lat = strtol(p, &ep, 10);
        if (ep != c1 || lat < 105000 || lat > 155000) return 0;
        long lon = strtol(c1 + 1, &ep, 10);
        if (ep != c2 || lon < 10350000 || lon > 10420000) return 0;
        unsigned long cases = strtoul(c2 + 1, &ep, 10);
        if (ep != c3 || cases == 0u || cases > 65535u) return 0;

        const char *loc = c3 + 1;
        size_t llen = (size_t)(end - loc);
        while (llen > 0u && loc[llen - 1u] == ' ') llen--;
        if (llen == 0u) return 0;

        tmp[count].lat_e5 = (int32_t)lat;
        tmp[count].lon_e5 = (int32_t)lon;
        tmp[count].cases = (uint16_t)cases;
        tmp[count].dist_m = 0u;
        snprintf(tmp[count].locality, sizeof tmp[count].locality,
                 "%.*s", (int)llen, loc);
        if (cases >= 10u) reds++;
        tot_cases += (unsigned)cases;
        count++;
        p = semi ? semi + 1 : end;
    }
    if (count == 0u) return 0;
    memcpy(dengue_snap.clusters, tmp, count * sizeof tmp[0]);
    dengue_snap.cluster_count = (uint8_t)count;
    dengue_snap.active_clusters = (uint16_t)count;
    dengue_snap.red_clusters = (uint16_t)reds;
    dengue_snap.cluster_cases_total = (uint16_t)tot_cases;
    surface_dengue_recompute_distances(&dengue_snap);
    dengue_redraw();
    return 1;
}

void surface_dengue_widget_close(void)
{
    if (dengue_ws && dengue_win && dengue_win->open) {
        tiku_workspace_close(dengue_ws, dengue_win);
        dengue_win = NULL;
        if (dengue_dirty) *dengue_dirty = 1;
    }
}

void surface_dengue_widget_on_timezone_changed(void)
{
    if (dengue_win && dengue_win->open) {
        dengue_redraw();
    }
}
