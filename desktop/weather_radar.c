/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * weather_radar.c - RainViewer observations around the selected city
 *
 * Fetches the latest observed radar frame and its city-centred PNG.
 * A worker decodes the image and draws distance rings behind the echoes.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "weather_radar.h"
#include "data_sources.h"
#include "tiku_app_http.h"
#include "tiku_image.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include "tiku_work.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define RADAR_INDEX    "https://api.rainviewer.com/public/weather-maps.json"
#define RADAR_WORK     "surface.weather.radar"
#define RADAR_REFRESH  600000000LL
#define RADAR_RETRY     60000000LL
#define RADAR_TIMEOUT   45000000LL
#define RADAR_TILE     256
#define RADAR_VIEW     (RADAR_TILE * 3 / 2)
#define RADAR_MAX      (RADAR_TILE * RADAR_TILE * 4u + 4096u)
#define RADAR_SKY      0x10273b

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

extern int surface_sync_app_http_busy(void) __attribute__((weak));
extern uint32_t tiku_app_http_start_stream(const char *) __attribute__((weak));
extern void tiku_app_http_poll(uint32_t, tiku_app_http_status_t *) __attribute__((weak));
extern size_t tiku_app_http_read(uint32_t, void *, size_t) __attribute__((weak));
extern void tiku_app_http_cancel(uint32_t) __attribute__((weak));

typedef struct {
    uint32_t generation;
    uint8_t *data;
    size_t len;
    int radius;                 /**< Pixels between range rings at zoom 7. */
    int echoes;
    tiku_image_t image;
} radar_job_t;

static struct radar_state {
    tiku_window_t *window;
    uint32_t generation;
    char location[SURFACE_SYNC_LOC_MAX];
    char city[SURFACE_SYNC_LOC_MAX];
    char latitude[18], longitude[18];
    int distance_km, radius;
    const char *status;
    int64_t now, next, started;
    uint32_t request;
    uint8_t *data;
    size_t len, cap;
    surface_radar_frame_t pending;
    int decoding;
    surface_radar_frame_t shown;
    tiku_image_t image;
    int echoes;
    int failed;                 /**< the last update, or the settings, failed */
} radar;

/* Tiles decoded and not yet freed, shown or held by a job; a worker adds
 * to it. */
static uint32_t radar_images;
/* Decode jobs posted and not yet freed, counted on the desktop thread. */
static unsigned radar_jobs;

/** @brief Free a decoded tile and take it from the count. */
static void release_image(tiku_image_t *image)
{
    if (image->px) __atomic_fetch_sub(&radar_images, 1u, __ATOMIC_RELAXED);
    tiku_image_free(image);
}

/*---------------------------------------------------------------------------*/
/* LOCATION AND LIFETIME                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Reject invalid coordinates and supply a decimal point for tile URLs. */
static int coordinate(const char *s, size_t n, int limit, char out[18], float *value)
{
    while (n && *s == ' ') { ++s; --n; }
    while (n && s[n - 1] == ' ') --n;
    if (!n || n > 15) return 0;
    size_t i = s[0] == '-' ? 1u : 0u;
    int whole = 0, decimal = 0;
    float fraction = 0, place = 0.1f;

    if (i == n || s[i] < '0' || s[i] > '9') return 0;
    for (; i < n; i++) {
        if (s[i] == '.' && !decimal && i + 1 < n) {
            decimal = 1;
            continue;
        }
        if (s[i] < '0' || s[i] > '9') return 0;
        int digit = s[i] - '0';
        if (decimal) {
            if (whole == limit && digit) return 0;
            fraction += digit * place;
            place *= 0.1f;
        } else {
            whole = whole * 10 + digit;
            if (whole > limit) return 0;
        }
    }
    if (value) *value = (s[0] == '-' ? -1 : 1) * (whole + fraction);
    memcpy(out, s, n);
    strcpy(out + n, decimal ? "" : ".0");
    return 1;
}

/** @brief Set the radar centre and the ground distance per ring at that latitude. */
static int locate(const char *location)
{
    const char *a = strchr(location, ',');
    const char *b = a ? strchr(a + 1, ',') : NULL;
    float lat;

    if (!a || a == location || !b ||
        !coordinate(a + 1, (size_t)(b - a - 1), 85, radar.latitude, &lat) ||
        !coordinate(b + 1, strlen(b + 1), 180, radar.longitude, NULL)) return 0;
    snprintf(radar.city, sizeof radar.city, "%.*s", (int)(a - location), location);
    /* Web Mercator at zoom 7 spans 128 tiles across the equator. */
    float km_px = 40075.0f * cosf(lat * 0.017453293f) / (128 * RADAR_TILE);
    radar.distance_km = km_px > 0.82f ? 50 : km_px > 0.4f ? 25 :
                        km_px > 0.18f ? 10 : 5;
    radar.radius = (int)(radar.distance_km / km_px + 0.5f);
    return 1;
}

/** @brief Fit the map between the controls and the observation time. */
static tiku_rect_t radar_map(tiku_rect_t r)
{
    int width = r.w - 20 < RADAR_VIEW ? r.w - 20 : RADAR_VIEW;
    int height = r.h - 78 < width ? r.h - 78 : width;
    return (tiku_rect_t){ r.x + (r.w - width) / 2, r.y + 46 + (r.h - 78 - height) / 2,
                          width, height };
}

/** @brief Repaint the loading line or the status beside the observation time. */
static void show_status(const char *text)
{
    if (radar.status == text || (text && radar.status && !strcmp(text, radar.status)))
        return;
    radar.status = text;
    tiku_rect_t r = tiku_window_content(radar.window);
    tiku_rect_t map = radar_map(r);
    tiku_rect_t line = weather_radar_credit(r);

    if (radar.image.px) {
        line.w = line.x - map.x;
        line.x = map.x;
    } else {
        line = (tiku_rect_t){ map.x, map.y + map.h / 2 - 16, map.w, 32 };
    }
    tiku_trk_builtin_damage(radar.window, line);
}

/** @brief Release the current response buffer and cancel an unfinished GET. */
static void end_request(void)
{
    if (radar.request) tiku_app_http_cancel(radar.request);
    radar.request = 0;
    free(radar.data);
    radar.data = NULL;
    radar.len = radar.cap = 0;
}

void weather_radar_stop(void)
{
    if (!radar.window) return;
    ++radar.generation;
    end_request();
    if (radar.decoding) (void)tiku_work_cancel(RADAR_WORK);
    release_image(&radar.image);
    radar = (struct radar_state){ .generation = radar.generation };
}

/** @brief Keep the timestamp on a previous frame while waiting to retry. */
static void retry(void)
{
    end_request();
    radar.failed = 1;
    radar.pending = (surface_radar_frame_t){0};
    radar.next = radar.now + RADAR_RETRY;
    show_status(radar.image.px ? "Cached" : "Radar unavailable");
}

/*---------------------------------------------------------------------------*/
/* TILE DECODING                                                             */
/*---------------------------------------------------------------------------*/

/** @brief Composite transparent radar pixels over a north-up range grid. */
static void decode_tile(void *context)
{
    radar_job_t *job = context;
    static const uint8_t header[] = {
        137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
        0, 0, 1, 0, 0, 0, 1, 0
    };

    if (job->len < sizeof header || memcmp(job->data, header, sizeof header) ||
        tiku_image_decode(job->data, job->len, &job->image) != TIKU_IMG_OK) return;
    __atomic_fetch_add(&radar_images, 1u, __ATOMIC_RELAXED);
    /* Scale once on the worker and draw the range grid at display resolution;
     * the enlarged tile takes the decoded one's place in the count. */
    tiku_image_t enlarged = {0};
    if (tiku_image_thumb(&job->image, RADAR_VIEW, &enlarged) == 0) {
        tiku_image_free(&job->image);
        job->image = enlarged;
    }
    int size = job->image.w;
    int radius = (job->radius * size + RADAR_TILE / 2) / RADAR_TILE;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            uint32_t *pixel = &job->image.px[y * size + x];
            unsigned alpha = *pixel >> 24;
            int dx = x - size / 2, dy = y - size / 2;
            int d2 = dx * dx + dy * dy;
            uint32_t bg = dx && dy ? RADAR_SKY : 0x2b4960;

            for (int r = radius; r <= size / 2; r += radius) {
                if (abs(d2 - r * r) <= r) bg = 0x406178;
            }
            if (alpha) job->echoes = 1;
            *pixel = tiku_rgb_mix(bg, *pixel & 0xffffffu, alpha);
        }
    }
}

/** @brief Publish the worker result on the owning desktop session. */
static void tile_done(void *context)
{
    radar_job_t *job = context;

    if (job->generation != radar.generation) return;
    radar.decoding = 0;
    if (!job->image.px) {
        retry();
        return;
    }
    release_image(&radar.image);
    radar.image = job->image;
    job->image.px = NULL;
    radar.failed = 0;
    radar.shown = radar.pending;
    radar.pending = (surface_radar_frame_t){0};
    radar.echoes = job->echoes;
    radar.next = radar.now + RADAR_REFRESH;
    show_status(NULL);
    tiku_trk_builtin_damage(radar.window, radar_map(tiku_window_content(radar.window)));
}

/** @brief Release the response and any image the window did not take. */
static void tile_free(void *context)
{
    radar_job_t *job = context;
    free(job->data);
    release_image(&job->image);
    free(job);
    --radar_jobs;
}

/** @brief Transfer the PNG to a worker with the current location generation. */
static void submit_tile(void)
{
    radar_job_t *job = calloc(1u, sizeof *job);

    if (!job) {
        retry();
        return;
    }
    ++radar_jobs;
    job->generation = radar.generation;
    job->data = radar.data;
    job->len = radar.len;
    job->radius = radar.radius;
    radar.data = NULL;
    end_request();
    tiku_work_job_t work = { .run = decode_tile, .done = tile_done,
                             .free = tile_free, .ctx = job, .key = RADAR_WORK };
    radar.decoding = 1;
    if (tiku_work_post_slow(&work) != 0) {
        radar.decoding = 0;
        tile_free(job);
        retry();
    }
}

/*---------------------------------------------------------------------------*/
/* HTTP TRANSFERS                                                            */
/*---------------------------------------------------------------------------*/

/** @brief Drain at most 8 KiB per tick and admit complete responses. */
static void poll_request(void)
{
    tiku_app_http_status_t status;

    tiku_app_http_poll(radar.request, &status);
    if (status.state == TIKU_APP_HTTP_IDLE || status.state == TIKU_APP_HTTP_ERROR ||
        status.truncated || radar.now - radar.started >= RADAR_TIMEOUT ||
        status.avail_bytes > radar.cap - radar.len) {
        retry();
        return;
    }
    if (status.avail_bytes) {
        size_t n = status.avail_bytes > 8192 ? 8192 : status.avail_bytes;
        radar.len += tiku_app_http_read(radar.request, radar.data + radar.len, n);
        return;
    }
    if (status.state != TIKU_APP_HTTP_DONE) return;
    if (status.status_code != 200 || !radar.len) {
        retry();
        return;
    }
    if (radar.pending.epoch) {
        submit_tile();
        return;
    }
    if (!surface_sync_parse_radar(radar.data, radar.len, &radar.pending)) {
        retry();
        return;
    }
    end_request();
    if (radar.image.px && radar.pending.epoch <= radar.shown.epoch) {
        radar.pending = (surface_radar_frame_t){0};
        radar.next = radar.now + RADAR_REFRESH;
        radar.failed = 0;
        show_status(NULL);
    }
}

/** @brief Reserve response storage before taking the shared HTTP client. */
static void start_request(void)
{
    char url[192];
    const char *target = RADAR_INDEX;

    if (!tiku_app_http_start_stream || !tiku_app_http_read ||
        !tiku_app_http_poll || !tiku_app_http_cancel) {
        retry();
        return;
    }
    if (surface_sync_app_http_busy && surface_sync_app_http_busy()) return;
    if (radar.pending.epoch) {
        snprintf(url, sizeof url,
                 "https://tilecache.rainviewer.com/v2/radar/%s/256/7/%s/%s/2/1_0.png",
                 radar.pending.id, radar.latitude, radar.longitude);
        target = url;
    }
    radar.cap = radar.pending.epoch ? RADAR_MAX : SURFACE_SYNC_BODY_MAX;
    radar.data = malloc(radar.cap);
    if (!radar.data || !(radar.request = tiku_app_http_start_stream(target))) {
        retry();
        return;
    }
    radar.started = radar.now;
    show_status(radar.image.px ? "Updating" : "Loading radar...");
}

void weather_radar_tick(tiku_window_t *window, int64_t now)
{
    surface_sync_config_t cfg;

    if (surface_sync_effective_mode(SURFACE_SYNC_FEED_WEATHER) !=
        SURFACE_SYNC_SRC_INTERNET) {
        if (radar.location[0] || !radar.window) {
            weather_radar_stop();
            radar.window = window;
            radar.status = "Set Weather to Internet";
            radar.failed = 1;
            tiku_trk_builtin_damage(window, window->frame);
        }
        return;
    }
    surface_sync_get_config(&cfg);
    if (!radar.window || strcmp(radar.location, cfg.weather_location) != 0) {
        weather_radar_stop();
        radar.window = window;
        memcpy(radar.location, cfg.weather_location, sizeof radar.location);
        radar.failed = !locate(radar.location);
        radar.status = radar.failed ? "Set city, latitude, longitude" : "Waiting for network...";
        tiku_trk_builtin_damage(window, window->frame);
    }
    radar.now = now;
    if (!radar.city[0] || radar.decoding) return;
    if (radar.request) {
        poll_request();
    } else if (now >= radar.next) {
        start_request();
    }
}

void weather_radar_status(weather_radar_status_t *out)
{
    uint32_t images = __atomic_load_n(&radar_images, __ATOMIC_RELAXED);

    /* weather_radar_stop() clears every field but generation, so a view not
     * shown is idle. */
    out->state = radar.request ? WEATHER_RADAR_FETCHING :
                 radar.decoding ? WEATHER_RADAR_DECODING :
                 radar.image.px ? (radar.failed ? WEATHER_RADAR_CACHED : WEATHER_RADAR_READY) :
                 radar.failed ? WEATHER_RADAR_ERROR : WEATHER_RADAR_IDLE;
    out->live_images = (uint8_t)(images > 255u ? 255u : images);
    out->jobs = (uint8_t)(radar_jobs > 255u ? 255u : radar_jobs);
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

tiku_rect_t weather_radar_button(tiku_rect_t r)
{
    return (tiku_rect_t){ r.x + r.w - 110, r.y + 11, 96, 30 };
}

tiku_rect_t weather_radar_credit(tiku_rect_t r)
{
    return (tiku_rect_t){ r.x + r.w - 132, r.y + r.h - 31, 124, 28 };
}

/** @brief Centre the city and crop the square map vertically in Compact mode. */
static void paint_scope(tiku_surface_t *s, tiku_rect_t map)
{
    tiku_rect_t saved = s->clip;
    int x = map.x + map.w / 2;
    int y = map.y + map.h / 2;
    const tiku_font_t *font = tiku_font_at(12);

    if (!font) font = tiku_font_small();
    tiku_clip_set(s, tiku_rect_intersect(saved, map));
    if (radar.window && radar.image.px) {
        tiku_surface_t tile = { .px = radar.image.px, .w = radar.image.w,
                                .h = radar.image.h, .scale = 1 };
        char label[32];

        tiku_rect_t at = { map.x, y - map.w / 2, map.w, map.w };
        if (tile.w == at.w) tiku_blit(s, at.x, at.y, &tile);
        else {
            tiku_fill(s, map, RADAR_SKY);
            tiku_blend_scaled(s, at, &tile, 1.0f);
        }
        tiku_fill_circle(s, x, y, 6, RADAR_SKY);
        tiku_fill_circle(s, x, y, 5, 0xffffff);
        tiku_fill_circle(s, x, y, 3, 0xf05b38);
        tiku_fill(s, (tiku_rect_t){ map.x + 6, map.y + 6, 22, 21 }, RADAR_SKY);
        tiku_text_centered(s, font, (tiku_rect_t){ map.x + 6, map.y + 6, 22, 21 },
                           "N", 0xffffff);
        snprintf(label, sizeof label, "%d km rings", radar.distance_km);
        tiku_rect_t scale = { map.x + 5, map.y + map.h - 25,
                              tiku_text_width(font, label) + 14, 20 };
        tiku_fill(s, scale, RADAR_SKY);
        tiku_text_centered(s, font, scale, label, 0xe1f4ff);
        if (!radar.echoes) {
            tiku_text_centered(s, font, (tiku_rect_t){map.x, y + 14, map.w, 24},
                               "No echoes or no coverage", 0xffffff);
        }
    } else {
        tiku_fill(s, map, RADAR_SKY);
        tiku_text_centered(s, font, map, radar.window && radar.status ? radar.status : "Rain radar",
                           0xffffff);
    }
    tiku_clip_set(s, saved);
}

/** @brief Fill the margins around the opaque map. */
static void paint_margins(tiku_surface_t *s, tiku_rect_t r, tiku_rect_t map)
{
    int right = map.x + map.w, bottom = map.y + map.h;

    if (tiku_rect_empty(map)) {
        tiku_ui_panel(s, r);
        return;
    }
    tiku_ui_panel(s, (tiku_rect_t){ r.x, r.y, r.w, map.y - r.y });
    tiku_ui_panel(s, (tiku_rect_t){ r.x, bottom, r.w, r.y + r.h - bottom });
    tiku_ui_panel(s, (tiku_rect_t){ r.x, map.y, map.x - r.x, map.h });
    tiku_ui_panel(s, (tiku_rect_t){ right, map.y, r.x + r.w - right, map.h });
}

void weather_radar_paint(tiku_surface_t *s, tiku_rect_t r, unsigned pressed)
{
    tiku_rect_t back = weather_radar_button(r);
    tiku_rect_t credit = weather_radar_credit(r);
    tiku_rect_t map = radar_map(r);
    tiku_rect_t saved = s->clip;
    const tiku_font_t *font = tiku_font_small();
    const char *title = radar.window && radar.city[0] ? radar.city : "Rain radar";
    char info[40] = "Rain radar";

    paint_margins(s, r, map);
    tiku_clip_set(s, tiku_rect_intersect(saved, (tiku_rect_t){
        map.x, back.y, back.x - map.x - 4, back.h }));
    const tiku_font_t *bold = tiku_font_bold();
    tiku_text(s, bold, map.x, back.y + (back.h - bold->height) / 2 + bold->ascent,
              title, TIKU_C_TEXT);
    tiku_clip_set(s, saved);
    tiku_ui_button(s, back, "Forecast", pressed);
    if (tiku_rect_overlaps(saved, map)) paint_scope(s, map);
    if (saved.y + saved.h <= credit.y) return;
    if (radar.window && radar.image.px) {
        time_t stamp = (time_t)radar.shown.epoch;
        struct tm tm;
        char hm[9] = "--:--";
        if (localtime_r(&stamp, &tm)) (void)strftime(hm, sizeof hm, "%H:%M", &tm);
        snprintf(info, sizeof info, "%s %s", radar.status ? radar.status : "Radar", hm);
    }
    tiku_text(s, font, map.x, credit.y + (credit.h - font->height) / 2 + font->ascent,
              info, TIKU_C_TEXT);
    tiku_text_centered(s, font, credit, "RainViewer.com", TIKU_C_TEXT);
    int tw = tiku_text_width(font, "RainViewer.com");
    tiku_hline(s, credit.x + (credit.w - tw) / 2, credit.y + (credit.h + font->height) / 2,
               tw, TIKU_C_TEXT);
}
