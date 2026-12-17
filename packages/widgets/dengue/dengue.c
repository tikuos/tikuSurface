/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * dengue.c - standalone loadable Dengue (Singapore) desktop widget (.tsp).
 *
 * Streams live NEA dengue clusters (data.gov.sg S3 GeoJSON) and weekly/YTD
 * case counts (nea.gov.sg) via tiku_app_http_start_stream().  Postal code is
 * configured via Settings -> Widgets (widget.prefs -> /data/ts/dengue).
 * SPDX-License-Identifier: Apache-2.0
 */
#include "dengue_sg.h"
#include "tiku_app_http.h"
#include "widget_sdk_util.h"
#include <time.h>

#define DENGUE_W            296
#define DENGUE_H            282
#define DENGUE_POLL_US      120000
#define DENGUE_REFRESH_US   (15LL * 60LL * 1000000LL)
#define DENGUE_STORE_PATH   "/data/ts/dengue"
#define DENGUE_SMALL_CAP    4096u

typedef enum {
    DSYNC_IDLE = 0,
    DSYNC_NOMINATIM,
    DSYNC_POLL,
    DSYNC_GEOJSON,
    DSYNC_NEA
} dsync_step_t;

typedef struct {
    wsdk_win_t                  win;
    surface_dengue_snapshot_t   snap;
    surface_dengue_snapshot_t   work;
    surface_dengue_geo_stream_t geo;
    surface_dengue_nea_stream_t nea;
    dsync_step_t                step;
    uint32_t                    http_id;
    uint8_t                     got_geo;
    uint8_t                     got_nea;
    uint8_t                     sync_pressed;
    char                        geo_postal[8];
    int32_t                     geo_lat_e5;
    int32_t                     geo_lon_e5;
    char                        geo_area[32];
    char                        s3_host[64];
    char                        s3_path[2176];
    uint8_t                     small_buf[DENGUE_SMALL_CAP];
    size_t                      small_len;
    uint32_t                    cfg_stamp;
    int64_t                     last_poll_us;
    int64_t                     next_auto_us;
} dengue_app_t;

typedef struct {
    tiku_rect_t hero;
    tiku_rect_t banner;
    tiku_rect_t sync_btn;
    tiku_rect_t card_now;
    tiku_rect_t card_year;
} dengue_layout_t;

static dengue_layout_t dengue_layout(tiku_rect_t r)
{
    dengue_layout_t l;
    int pad = 8;
    int cw = r.w - 2 * pad;
    int half = (cw - 6) / 2;

    l.hero = (tiku_rect_t){ r.x + pad, r.y + 7, cw, 154 };
    l.banner = (tiku_rect_t){ l.hero.x, l.hero.y, l.hero.w, 38 };
    l.sync_btn = (tiku_rect_t){ l.banner.x + l.banner.w - 64,
                                l.banner.y + 6, 58, 26 };
    l.card_now = (tiku_rect_t){ l.hero.x, l.hero.y + l.hero.h + 7, half, 84 };
    l.card_year = (tiku_rect_t){ l.card_now.x + half + 6, l.card_now.y,
                                 cw - half - 6, 84 };
    return l;
}

static void dengue_save(dengue_app_t *st)
{
    char buf[256];
    int n = snprintf(buf, sizeof buf,
                     "postal=%s\narea=%s\ncases_now=%u\ncases_prev=%u\ncases_year=%lu\n"
                     "week=%s\nyear=%s\nupdated=%s\n",
                     st->snap.postal, st->snap.area,
                     (unsigned)st->snap.cases_now,
                     (unsigned)st->snap.cases_prev_week,
                     (unsigned long)st->snap.cases_year,
                     st->snap.week_label, st->snap.year_label,
                     st->snap.updated);
    if (n > 0 && (size_t)n < sizeof buf) {
        (void)wsdk_write_file(DENGUE_STORE_PATH, buf, (size_t)n);
        st->cfg_stamp = wsdk_file_stamp(DENGUE_STORE_PATH);
    }
}

static int dengue_load_store(dengue_app_t *st, int initial)
{
    char val[64], norm[8];
    int postal_changed = 0;

    if (initial) {
        surface_dengue_seed_default(&st->snap, "119077");
    }
    if (wsdk_kv_read(DENGUE_STORE_PATH, "postal", val, sizeof val) &&
        surface_dengue_valid_postal(val, strlen(val), norm)) {
        if (strcmp(st->snap.postal, norm) != 0) {
            snprintf(st->snap.postal, sizeof st->snap.postal, "%s", norm);
            (void)surface_dengue_sector_lookup(st->snap.postal,
                                               &st->snap.user_lat_e5,
                                               &st->snap.user_lon_e5,
                                               st->snap.area,
                                               sizeof st->snap.area);
            st->snap.exact_geo = 0u;
            surface_dengue_recompute_distances(&st->snap);
            postal_changed = 1;
        }
    }
    if (initial) {
        if (wsdk_kv_read(DENGUE_STORE_PATH, "cases_now", val, sizeof val) && val[0]) {
            unsigned long v = strtoul(val, NULL, 10);
            if (v <= 65535u) st->snap.cases_now = (uint16_t)v;
        }
        if (wsdk_kv_read(DENGUE_STORE_PATH, "cases_prev", val, sizeof val) && val[0]) {
            unsigned long v = strtoul(val, NULL, 10);
            if (v <= 65535u) st->snap.cases_prev_week = (uint16_t)v;
        }
        if (wsdk_kv_read(DENGUE_STORE_PATH, "cases_year", val, sizeof val) && val[0]) {
            unsigned long v = strtoul(val, NULL, 10);
            if (v <= 999999u) st->snap.cases_year = (uint32_t)v;
        }
        if (wsdk_kv_read(DENGUE_STORE_PATH, "week", val, sizeof val) && val[0]) {
            snprintf(st->snap.week_label, sizeof st->snap.week_label, "%s", val);
        }
        if (wsdk_kv_read(DENGUE_STORE_PATH, "year", val, sizeof val) && val[0]) {
            snprintf(st->snap.year_label, sizeof st->snap.year_label, "%s", val);
        }
        if (wsdk_kv_read(DENGUE_STORE_PATH, "updated", val, sizeof val) && val[0]) {
            snprintf(st->snap.updated, sizeof st->snap.updated, "%s", val);
        }
    }
    st->cfg_stamp = wsdk_file_stamp(DENGUE_STORE_PATH);
    return postal_changed;
}

static void dengue_start_step(dengue_app_t *st, dsync_step_t step)
{
    char url[2304];

    if (st->http_id != 0u) {
        tiku_app_http_cancel(st->http_id);
        st->http_id = 0u;
    }
    st->step = step;
    st->small_len = 0u;

    if (step == DSYNC_NOMINATIM) {
        snprintf(url, sizeof url,
                 "https://nominatim.openstreetmap.org/search?postalcode=%s&country=Singapore&format=json&limit=1",
                 st->work.postal);
        st->http_id = tiku_app_http_start(url);
        if (st->http_id == 0u) dengue_start_step(st, DSYNC_POLL);
        return;
    }
    if (step == DSYNC_POLL) {
        st->http_id = tiku_app_http_start(
            "https://api-open.data.gov.sg/v1/public/api/datasets/d_dbfabf16158d1b0e1c420627c0819168/poll-download");
        if (st->http_id == 0u) dengue_start_step(st, DSYNC_NEA);
        return;
    }
    if (step == DSYNC_GEOJSON) {
        if (st->s3_host[0] == '\0' || st->s3_path[0] == '\0') {
            dengue_start_step(st, DSYNC_NEA);
            return;
        }
        surface_dengue_geo_init(&st->geo, st->work.user_lat_e5,
                                st->work.user_lon_e5, &st->work);
        snprintf(url, sizeof url, "https://%s%s", st->s3_host, st->s3_path);
        st->http_id = tiku_app_http_start_stream(url);
        if (st->http_id == 0u) dengue_start_step(st, DSYNC_NEA);
        return;
    }
    if (step == DSYNC_NEA) {
        surface_dengue_nea_init(&st->nea, &st->work);
        st->http_id = tiku_app_http_start_stream(
            "https://www.nea.gov.sg/service-and-information/dengue-zika/dengue-cases-and-trends");
        if (st->http_id == 0u) st->step = DSYNC_IDLE;
        return;
    }
    st->step = DSYNC_IDLE;
}

static void dengue_begin_sync(dengue_app_t *st)
{
    st->work = st->snap;
    st->work.valid = 0u;
    st->work.active_clusters = 0u;
    st->work.red_clusters = 0u;
    st->work.cluster_cases_total = 0u;
    st->work.cluster_count = 0u;
    st->got_geo = 0u;
    st->got_nea = 0u;
    st->s3_host[0] = '\0';
    st->s3_path[0] = '\0';

    if (strcmp(st->geo_postal, st->work.postal) == 0 && st->geo_lat_e5 != 0) {
        st->work.user_lat_e5 = st->geo_lat_e5;
        st->work.user_lon_e5 = st->geo_lon_e5;
        st->work.exact_geo = 1u;
        if (st->geo_area[0] != '\0') {
            snprintf(st->work.area, sizeof st->work.area, "%s", st->geo_area);
        }
        dengue_start_step(st, DSYNC_POLL);
    } else {
        dengue_start_step(st, DSYNC_NOMINATIM);
    }
    wsdk_redraw(&st->win);
}

static void dengue_finish_sync(dengue_app_t *st)
{
    st->step = DSYNC_IDLE;
    st->http_id = 0u;
    if (st->got_geo || st->got_nea) {
        if (st->got_geo) {
            st->snap.active_clusters = st->work.active_clusters;
            st->snap.red_clusters = st->work.red_clusters;
            st->snap.cluster_cases_total = st->work.cluster_cases_total;
            st->snap.cluster_count = st->work.cluster_count;
            memcpy(st->snap.clusters, st->work.clusters, sizeof st->snap.clusters);
            st->snap.user_lat_e5 = st->work.user_lat_e5;
            st->snap.user_lon_e5 = st->work.user_lon_e5;
            st->snap.exact_geo = st->work.exact_geo;
            if (st->work.area[0] != '\0') {
                snprintf(st->snap.area, sizeof st->snap.area, "%s", st->work.area);
            }
            surface_dengue_recompute_distances(&st->snap);
        }
        if (st->got_nea) {
            st->snap.cases_now = st->work.cases_now;
            st->snap.cases_prev_week = st->work.cases_prev_week;
            st->snap.cases_year = st->work.cases_year;
            if (st->work.week_label[0]) {
                snprintf(st->snap.week_label, sizeof st->snap.week_label,
                         "%s", st->work.week_label);
            }
            if (st->work.year_label[0]) {
                snprintf(st->snap.year_label, sizeof st->snap.year_label,
                         "%s", st->work.year_label);
            }
        }
        {
            time_t now = time(NULL);
            struct tm tmv;
            if (now > 1700000000L && localtime_r(&now, &tmv) != NULL) {
                snprintf(st->snap.updated, sizeof st->snap.updated,
                         "Upd %02d:%02d", tmv.tm_hour, tmv.tm_min);
            } else {
                snprintf(st->snap.updated, sizeof st->snap.updated, "NEA Live");
            }
        }
        dengue_save(st);
    }
    wsdk_redraw(&st->win);
}

static void dengue_pump_sync(dengue_app_t *st)
{
    tiku_app_http_status_t hs;
    uint8_t chunk[512];
    size_t got;
    int early_done = 0;

    if (st->step == DSYNC_IDLE || st->http_id == 0u) return;

    tiku_app_http_poll(st->http_id, &hs);
    while ((got = tiku_app_http_read(st->http_id, chunk, sizeof chunk)) > 0u) {
        if (st->step == DSYNC_NOMINATIM || st->step == DSYNC_POLL) {
            size_t room = (DENGUE_SMALL_CAP - 1u) - st->small_len;
            size_t take = got < room ? got : room;
            if (take > 0u) {
                memcpy(st->small_buf + st->small_len, chunk, take);
                st->small_len += take;
            }
        } else if (st->step == DSYNC_GEOJSON) {
            surface_dengue_geo_feed(&st->geo, chunk, got);
        } else if (st->step == DSYNC_NEA) {
            if (!surface_dengue_nea_feed(&st->nea, chunk, got)) {
                early_done = 1;
                tiku_app_http_cancel(st->http_id);
                break;
            }
        }
    }

    if (!early_done &&
        hs.state != TIKU_APP_HTTP_DONE &&
        hs.state != TIKU_APP_HTTP_ERROR &&
        hs.state != TIKU_APP_HTTP_IDLE) {
        return;
    }

    int ok = early_done || (hs.state == TIKU_APP_HTTP_DONE &&
                            (hs.status_code == 200u ||
                             (st->step == DSYNC_POLL && hs.status_code == 201u)));
    st->http_id = 0u;

    if (st->step == DSYNC_NOMINATIM) {
        if (ok && st->small_len > 0u) {
            int32_t lat = 0, lon = 0;
            char area[32];
            st->small_buf[st->small_len] = '\0';
            if (surface_dengue_parse_nominatim(st->small_buf, st->small_len,
                                               &lat, &lon, area, sizeof area) == 0) {
                st->work.user_lat_e5 = lat;
                st->work.user_lon_e5 = lon;
                st->work.exact_geo = 1u;
                if (area[0]) snprintf(st->work.area, sizeof st->work.area, "%s", area);
                snprintf(st->geo_postal, sizeof st->geo_postal, "%s", st->work.postal);
                st->geo_lat_e5 = lat;
                st->geo_lon_e5 = lon;
                snprintf(st->geo_area, sizeof st->geo_area, "%s", st->work.area);
            }
        }
        dengue_start_step(st, DSYNC_POLL);
        return;
    }
    if (st->step == DSYNC_POLL) {
        if (ok && st->small_len > 0u) {
            st->small_buf[st->small_len] = '\0';
            if (surface_dengue_parse_poll_download(st->small_buf, st->small_len,
                                                   st->s3_host, sizeof st->s3_host,
                                                   st->s3_path, sizeof st->s3_path) == 0) {
                dengue_start_step(st, DSYNC_GEOJSON);
                return;
            }
        }
        dengue_start_step(st, DSYNC_NEA);
        return;
    }
    if (st->step == DSYNC_GEOJSON) {
        if (ok && surface_dengue_geo_finish(&st->geo) == 0) {
            st->got_geo = 1u;
        }
        dengue_start_step(st, DSYNC_NEA);
        return;
    }
    if (st->step == DSYNC_NEA) {
        if (ok && surface_dengue_nea_finish(&st->nea) == 0) {
            st->got_nea = 1u;
        }
        dengue_finish_sync(st);
    }
}

static int dengue_alert_level(const surface_dengue_snapshot_t *snap)
{
    if (snap->cluster_count == 0u) return 0;
    const surface_dengue_cluster_t *n0 = &snap->clusters[0];
    if ((n0->dist_m < 1000u && n0->cases >= 10u) || n0->dist_m < 350u) return 2;
    if (n0->dist_m < 2500u || (n0->cases >= 10u && n0->dist_m < 4000u)) return 1;
    return 0;
}

static void dengue_paint(void *ctx, uint32_t id, tiku_surface_t *s)
{
    dengue_app_t *st = ctx;
    const tiku_font_t *sf = wsdk_small_font();
    const tiku_font_t *bold = tiku_font_bold();
    const tiku_font_t *big = wsdk_big_font();
    tiku_rect_t r = { 0, 0, s->w, s->h };
    tiku_rgb_t border = tiku_tint(TIKU_C_PANEL, TIKU_DARKEN_2);
    tiku_rgb_t card_bg = TIKU_C_DOC;
    int dark_card = wsdk_is_dark();
    int lvl = dengue_alert_level(&st->snap);
    tiku_rgb_t accent = wsdk_color(
        lvl == 2 ? TIKU_RGB(0xdc, 0x26, 0x26)
      : lvl == 1 ? TIKU_RGB(0xd9, 0x77, 0x06)
                 : TIKU_RGB(0x16, 0xa3, 0x4a));
    tiku_rgb_t accent_ink = dark_card ? tiku_rgb_mix(accent, 0xffffff, 110u) : accent;
    tiku_rgb_t hero_bg = tiku_rgb_mix(card_bg, accent, 22u);
    tiku_rgb_t banner_bg = tiku_rgb_mix(card_bg, accent, 48u);
    tiku_rgb_t quiet = tiku_dim(TIKU_C_TEXT, card_bg);
    tiku_rgb_t sep = tiku_rgb_mix(card_bg, border, 130u);
    dengue_layout_t l = dengue_layout(r);
    tiku_rect_t saved = s->clip;
    char dist_s[20], now_s[20], year_s[20], prev_s[32], upd_s[32], info_s[48];

    (void)id;
    tiku_ui_panel(s, r);

    tiku_fill_round(s, l.hero, 6, TIKU_CORNER_ALL, hero_bg);
    tiku_fill_round(s, l.banner, 6, TIKU_CORNER_TOP, banner_bg);
    tiku_hline(s, l.hero.x + 1, l.banner.y + l.banner.h, l.hero.w - 2,
               tiku_rgb_mix(border, accent, 60u));
    tiku_frame_round(s, l.hero, 6, TIKU_CORNER_ALL, border);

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
    tiku_ui_button(s, l.sync_btn, "Sync", st->sync_pressed ? TIKU_S_PRESSED : 0u);

    if (st->step != DSYNC_IDLE) {
        snprintf(upd_s, sizeof upd_s, "Syncing...");
    } else {
        snprintf(upd_s, sizeof upd_s, "%s",
                 st->snap.updated[0] ? st->snap.updated : "NEA");
    }
    {
        int uw = tiku_text_width(sf, upd_s);
        int max_lw = l.hero.w - 26 - uw;
        char loc_line[56], fitted[56];
        snprintf(loc_line, sizeof loc_line, "SG %s - %s",
                 st->snap.postal,
                 st->snap.area[0] ? st->snap.area : "Singapore");
        wsdk_fit_text(sf, loc_line, max_lw, fitted, sizeof fitted);
        tiku_text(s, sf, l.hero.x + 10, l.hero.y + 44 + sf->ascent,
                  fitted, TIKU_C_TEXT);
        tiku_text(s, sf, l.hero.x + l.hero.w - 10 - uw,
                  l.hero.y + 44 + sf->ascent, upd_s, quiet);
    }

    tiku_hline(s, l.hero.x + 10, l.hero.y + 62, l.hero.w - 20, sep);
    tiku_text(s, sf, l.hero.x + 10, l.hero.y + 67 + sf->ascent,
              "Nearest Dengue Cluster", quiet);

    if (st->snap.cluster_count > 0u) {
        const surface_dengue_cluster_t *n0 = &st->snap.clusters[0];
        int is_red = (n0->cases >= 10u);
        tiku_rgb_t c_col = wsdk_color(
            is_red ? TIKU_RGB(0xdc, 0x26, 0x26) : TIKU_RGB(0xd9, 0x77, 0x06));
        tiku_rgb_t c_bg = dark_card ? tiku_rgb_mix(card_bg, c_col, 62u)
                                    : tiku_rgb_mix(card_bg, c_col, 36u);
        tiku_rgb_t c_ink = dark_card ? tiku_rgb_mix(c_col, 0xffffff, 130u) : c_col;
        char cbadge[28], fitted[SURFACE_DENGUE_LOCALITY_MAX];

        surface_dengue_format_dist(n0->dist_m, dist_s, sizeof dist_s);
        tiku_text(s, big, l.hero.x + 10, l.hero.y + 82 + big->ascent,
                  dist_s, TIKU_C_TEXT);

        snprintf(cbadge, sizeof cbadge, is_red ? "%u cases (RED)" : "%u cases",
                 (unsigned)n0->cases);
        {
            int pw = tiku_text_width(sf, cbadge) + 14;
            tiku_rect_t pill = { l.hero.x + l.hero.w - 10 - pw,
                                 l.hero.y + 87, pw, 20 };
            tiku_fill_round(s, pill, 4, TIKU_CORNER_ALL, c_bg);
            tiku_text_centered(s, sf, pill, cbadge, c_ink);
        }
        wsdk_fit_text(bold, n0->locality, l.hero.w - 20, fitted, sizeof fitted);
        tiku_text(s, bold, l.hero.x + 10, l.hero.y + 114 + bold->ascent,
                  fitted, accent_ink);
    } else {
        tiku_text(s, big, l.hero.x + 10, l.hero.y + 82 + big->ascent,
                  "Clear", accent_ink);
        tiku_text(s, sf, l.hero.x + 10, l.hero.y + 116 + sf->ascent,
                  "No active clusters reported", quiet);
    }

    tiku_hline(s, l.hero.x + 10, l.hero.y + 132, l.hero.w - 20, sep);
    snprintf(info_s, sizeof info_s, "%u active (%u red)",
             (unsigned)st->snap.active_clusters,
             (unsigned)st->snap.red_clusters);
    tiku_text(s, sf, l.hero.x + 10, l.hero.y + 137 + sf->ascent,
              info_s, TIKU_C_TEXT);
    if (st->snap.cluster_count >= 2u) {
        char d2[16], next_s[40];
        surface_dengue_format_dist(st->snap.clusters[1].dist_m, d2, sizeof d2);
        snprintf(next_s, sizeof next_s, "Next: %s (%u)",
                 d2, (unsigned)st->snap.clusters[1].cases);
        int nw = tiku_text_width(sf, next_s);
        tiku_text(s, sf, l.hero.x + l.hero.w - 10 - nw,
                  l.hero.y + 137 + sf->ascent, next_s, quiet);
    }

    /* Bottom cards: SG cases now & year total. */
    tiku_fill_round(s, l.card_now, 5, TIKU_CORNER_ALL, card_bg);
    tiku_frame_round(s, l.card_now, 5, TIKU_CORNER_ALL, border);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 6,
                                      l.card_now.w - 8, sf->height },
                       "SG Cases (Now)", quiet);
    surface_dengue_format_commas(st->snap.cases_now, now_s, sizeof now_s);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 23,
                                      l.card_now.w - 8, big->height },
                       now_s, accent_ink);
    tiku_clip_set(s, wsdk_clip_intersect(saved,
        (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 53,
                       l.card_now.w - 8, 28 }));
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 54,
                                      l.card_now.w - 8, sf->height },
                       st->snap.week_label[0] ? st->snap.week_label : "This E-Week",
                       TIKU_C_TEXT);
    snprintf(prev_s, sizeof prev_s, "Prev wk: %u",
             (unsigned)st->snap.cases_prev_week);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_now.x + 4, l.card_now.y + 67,
                                      l.card_now.w - 8, sf->height },
                       prev_s, quiet);
    tiku_clip_set(s, saved);

    tiku_fill_round(s, l.card_year, 5, TIKU_CORNER_ALL, card_bg);
    tiku_frame_round(s, l.card_year, 5, TIKU_CORNER_ALL, border);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 6,
                                      l.card_year.w - 8, sf->height },
                       "SG Cases (Year)", quiet);
    surface_dengue_format_commas(st->snap.cases_year, year_s, sizeof year_s);
    tiku_text_centered(s, big,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 23,
                                      l.card_year.w - 8, big->height },
                       year_s, TIKU_C_TEXT);
    tiku_clip_set(s, wsdk_clip_intersect(saved,
        (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 53,
                       l.card_year.w - 8, 28 }));
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 54,
                                      l.card_year.w - 8, sf->height },
                       st->snap.year_label[0] ? st->snap.year_label : "Year Total",
                       TIKU_C_TEXT);
    tiku_text_centered(s, sf,
                       (tiku_rect_t){ l.card_year.x + 4, l.card_year.y + 67,
                                      l.card_year.w - 8, sf->height },
                       "NEA Singapore", quiet);
    tiku_clip_set(s, saved);
}

static int dengue_event(void *state, const tiku_event_t *ev)
{
    dengue_app_t *st = state;
    dengue_layout_t l = dengue_layout((tiku_rect_t){ 0, 0, st->win.w, st->win.h });

    if (wsdk_common_event(&st->win, ev)) return 1;
    if (ev->type == TIKU_EVENT_POINTER_DOWN && ev->button == 1u &&
        wsdk_pt_in(l.sync_btn, ev->x, ev->y)) {
        st->sync_pressed = 1u;
        wsdk_redraw(&st->win);
        return 0;
    }
    if (ev->type == TIKU_EVENT_POINTER_UP && st->sync_pressed) {
        st->sync_pressed = 0u;
        if (wsdk_pt_in(l.sync_btn, ev->x, ev->y)) {
            dengue_begin_sync(st);
        } else {
            wsdk_redraw(&st->win);
        }
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED && st->sync_pressed) {
        st->sync_pressed = 0u;
        wsdk_redraw(&st->win);
    }
    return 0;
}

static void dengue_tick(void *state, int64_t now_us)
{
    dengue_app_t *st = state;
    if (now_us - st->last_poll_us < DENGUE_POLL_US && now_us >= st->last_poll_us) {
        return;
    }
    st->last_poll_us = now_us;

    uint32_t stamp = wsdk_file_stamp(DENGUE_STORE_PATH);
    if (stamp != st->cfg_stamp) {
        if (dengue_load_store(st, 0)) {
            dengue_begin_sync(st);
            st->next_auto_us = now_us + DENGUE_REFRESH_US;
            return;
        }
    }
    dengue_pump_sync(st);
    if (st->step == DSYNC_IDLE) {
        if (st->next_auto_us == 0) {
            st->next_auto_us = now_us + DENGUE_REFRESH_US;
        } else if (now_us >= st->next_auto_us) {
            st->next_auto_us = now_us + DENGUE_REFRESH_US;
            dengue_begin_sync(st);
        }
    }
}

static void dengue_stop(void *state)
{
    dengue_app_t *st = state;
    if (!st) return;
    if (st->http_id != 0u) {
        tiku_app_http_cancel(st->http_id);
        st->http_id = 0u;
    }
    wsdk_close(&st->win);
    free(st);
}

static int dengue_start(void **state, const tiku_app_services_t *services)
{
    dengue_app_t *st = calloc(1u, sizeof *st);
    if (!st) return -1;
    (void)dengue_load_store(st, 1);
    if (wsdk_open(&st->win, services, "Dengue (SG)", DENGUE_W, DENGUE_H, 0,
                  dengue_paint, st) != 0) {
        dengue_stop(st);
        return -1;
    }
    dengue_begin_sync(st);
    *state = st;
    return 0;
}

static const tiku_app_descriptor_t dengue_desc = {
    .id    = "org.tikuos.widget.dengue",
    .name  = "Dengue (Singapore)",
    .start = dengue_start,
    .stop  = dengue_stop,
    .event = dengue_event,
    .tick  = dengue_tick
};

WSDK_EXPORT_APP(widget_dengue_app, dengue_desc);
