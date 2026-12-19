/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_weather_widget.c - Weather display and input tests
 *
 * Renders the widget in a borrowed workspace with host services.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets.h"
#include "data_sources.h"
#include "tiku_app_http.h"
#include "tiku_image.h"
#include "tiku_work.h"
#include "tiku_dl.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* HOST SERVICES                                                             */
/*---------------------------------------------------------------------------*/

static const char index_json[] =
    "{\"host\":\"https://tilecache.rainviewer.com\",\"radar\":{\"past\":["
    "{\"time\":1780000200,\"path\":\"/v2/radar/f734badc\"},"
    "{\"time\":1780000000,\"path\":\"/v2/radar/older\"}],"
    "\"nowcast\":[{\"time\":1780000800,\"path\":\"/v2/radar/future\"}]}}";
static uint8_t tile[300000];
static size_t tile_len;
static const uint8_t *response;
static size_t left;
static unsigned requests, decoded, busy, links;
static int http_code = 200;
static char url[256];
static tiku_work_job_t queued;

int surface_sync_app_http_busy(void) { return busy; }

void surface_browser_open_url(const char *link)
{
    assert(strcmp(link, "https://www.rainviewer.com/") == 0);
    links++;
}

uint32_t tiku_app_http_start_stream(const char *target)
{
    assert(!busy && !left);
    snprintf(url, sizeof url, "%s", target);
    if (strstr(url, "weather-maps.json")) {
        response = (const uint8_t *)index_json;
        left = strlen(index_json);
    } else {
        response = tile;
        left = tile_len;
    }
    return ++requests;
}

void tiku_app_http_poll(uint32_t id, tiku_app_http_status_t *out)
{
    assert(id == requests);
    *out = (tiku_app_http_status_t){ .state = TIKU_APP_HTTP_DONE,
        .avail_bytes = left, .status_code = http_code, .req_id = id };
}

size_t tiku_app_http_read(uint32_t id, void *dst, size_t n)
{
    assert(id == requests && n <= left && n <= 8192);
    memcpy(dst, response, n);
    response += n;
    left -= n;
    return n;
}

void tiku_app_http_cancel(uint32_t id)
{
    assert(id == requests);
    left = 0;
}

int tiku_work_post_slow(const tiku_work_job_t *job)
{
    assert(!queued.ctx);
    queued = *job;
    return 0;
}

int tiku_work_cancel(const char *key)
{
    assert(queued.ctx && strcmp(key, queued.key) == 0);
    queued.free(queued.ctx);
    queued = (tiku_work_job_t){0};
    return 1;
}

/** @brief Collect a worker result after the UI has yielded. */
static void decode(void)
{
    assert(queued.ctx);
    queued.run(queued.ctx);
    queued.done(queued.ctx);
    queued.free(queued.ctx);
    queued = (tiku_work_job_t){0};
    decoded++;
}

/** @brief Collect the generated test tile. */
static int emit(void *ctx, const void *data, size_t len)
{
    (void)ctx;
    assert(tile_len + len <= sizeof tile);
    memcpy(tile + tile_len, data, len);
    tile_len += len;
    return 0;
}

/** @brief Press and release within a widget control. */
static void click(tiku_window_t *w, int x, int y)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1,
                        .x = r.x + x, .y = r.y + y };
    tiku_window_send(w, &ev);
    ev.type = TIKU_EVENT_POINTER_UP;
    tiku_window_send(w, &ev);
}

/** @brief Run enough desktop turns to receive the index and a bounded tile. */
static void advance(int64_t now)
{
    for (int i = 0; i < 48; i++) surface_weather_widget_tick(now + i * 50000);
}

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t r) { (void)w; (void)r; }

int tiku_trk_builtin_shell_window_frame(uint32_t id, tiku_rect_t r)
{
    (void)id;
    (void)r;
    return 1;
}

void tiku_dl_miss(tiku_dl_t *dl) { (void)dl; }

const tiku_font_t *tiku_font_styled(const tiku_font_t *face, unsigned style)
{
    (void)style;
    return face ? face : tiku_font_bold();
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Settings own the units and height across view changes. */
static void weather_settings(tiku_window_t *w)
{
    surface_weather_status_t st;
    tiku_rect_t r = tiku_window_content(w);

    surface_weather_widget_status(&st);
    assert(!st.fahrenheit && st.hourly_open && w->frame.h == 344);
    click(w, r.w - 36, 26);
    click(w, r.w - 102, 26);
    surface_weather_widget_status(&st);
    assert(!st.fahrenheit && st.hourly_open && w->frame.h == 344);

    surface_weather_widget_set_fahrenheit(1);
    surface_weather_widget_set_hourly_open(0);
    click(w, r.w - 102, 26);
    click(w, r.w - 36, 26);
    surface_weather_widget_status(&st);
    assert(st.fahrenheit && !st.hourly_open && w->frame.h == 252);
    surface_weather_widget_set_fahrenheit(0);
    surface_weather_widget_set_hourly_open(1);
}

/** @brief Keep the labels and temperatures fixed while changing each icon. */
static void daily_icons(tiku_window_t *w, tiku_surface_t *s, int hourly)
{
    static tiku_rgb_t before[80][280];
    int changed[3] = {0};
    int top = hourly ? 243 : 150;

    surface_weather_widget_set_hourly_open(hourly);
    tiku_rect_t r = tiku_window_content(w);
    /* Reserve extra height for the large window tab and text margins. */
    r.h = top + 54;
    assert(r.w == 276);
    assert(surface_weather_widget_set_forecast(
        "Tue:clear:32/26 Wed:storm:32/26 Thu:rain:32/26"));
    w->draw(w, s, r, NULL);
    for (int y = top; y < r.h; y++) {
        for (int x = 0; x < r.w; x++)
            before[y - top][x] = tiku_peek(s, r.x + x, r.y + y);
    }
    assert(surface_weather_widget_set_forecast(
        "Tue:rain:32/26 Wed:partly_cloudy:32/26 Thu:clear:32/26"));
    w->draw(w, s, r, NULL);
    for (int y = top; y < r.h; y++) {
        for (int x = 0; x < r.w; x++)
            if (before[y - top][x] != tiku_peek(s, r.x + x, r.y + y))
                changed[x / 92]++;
    }
    for (int i = 0; i < 3; i++) assert(changed[i] > 60);
}

/** @brief Changing the observation time leaves the precipitation symbol intact. */
static void observation_time(tiku_window_t *w, tiku_surface_t *s)
{
    static tiku_rgb_t before[68][260];
    tiku_rect_t r = tiku_window_content(w);
    int changed = 0;

    assert(surface_weather_widget_set_condition("drizzle"));
    surface_weather_widget_set_updated("13:57");
    w->draw(w, s, r, NULL);
    for (int y = 0; y < 68; ++y) {
        for (int x = 0; x < 260; ++x)
            before[y][x] = tiku_peek(s, r.x + 8 + x, r.y + 48 + y);
    }
    surface_weather_widget_set_updated("00:00");
    w->draw(w, s, r, NULL);
    for (int y = 0; y < 68; ++y) {
        for (int x = 0; x < 260; ++x) {
            if (before[y][x] == tiku_peek(s, r.x + 8 + x, r.y + 48 + y)) continue;
            assert(x > 130);
            ++changed;
        }
    }
    assert(changed > 0);
}

/** @brief Verify gating, location changes, caching and cancellation. */
static void radar_view(tiku_window_t *w, tiku_surface_t *s)
{
    static uint32_t png[256 * 256];
    static const char other[] = "Tokyo,35.68,139";
    static const char bad[] = "Paris,95,2";
    surface_radar_frame_t frame;
    tiku_rect_t r = tiku_window_content(w);
    surface_weather_status_t state;

    assert(surface_sync_parse_radar((const uint8_t *)index_json,
                                    strlen(index_json), &frame));
    assert(frame.epoch == 1780000200 && !strcmp(frame.id, "f734badc"));
    assert(!surface_sync_parse_radar((const uint8_t *)index_json, 50, &frame));
    for (size_t i = 0; i < 256 * 256; i++) png[i] = 0xff39bb73;
    assert(!tiku_png_rgba_stream(png, 256, 256, emit, NULL));
    surface_sync_reset();
    click(w, r.w - 60, 24);
    advance(1000);
    assert(!requests);
    assert(!surface_sync_set_global_mode(SURFACE_SYNC_SRC_INTERNET));
    busy = 1;
    advance(3000000);
    assert(!requests);
    busy = 0;
    advance(6000000);
    assert(requests == 2 && !decoded);
    assert(!strcmp(url, "https://tilecache.rainviewer.com/v2/radar/f734badc/"
                        "256/7/1.3521/103.8198/2/1_0.png"));
    decode();
    w->draw(w, s, r, NULL);
    assert((tiku_peek(s, r.x + 75, r.y + 80) & 0xffffff) == 0x39bb73);
    click(w, r.w - 64, r.h - 15);
    assert(links == 1);
    click(w, r.w - 60, 24);
    surface_weather_widget_status(&state);
    assert(state.hourly_open && w->frame.h == 344);
    advance(9000000);
    click(w, r.w - 60, 24);
    advance(12000000);
    assert(requests == 2 && decoded == 1);
    advance(620000000);
    assert(requests == 3 && !queued.ctx);
    http_code = 503;
    advance(1250000000);
    assert(requests == 4 && !queued.ctx);
    w->draw(w, s, r, NULL);
    assert((tiku_peek(s, r.x + 75, r.y + 80) & 0xffffff) == 0x39bb73);
    /* Reopening during the retry interval keeps the cached frame label. */
    tiku_rgb_t label[30][104];
    for (int y = 0; y < 30; y++) {
        for (int x = 0; x < 104; x++)
            label[y][x] = tiku_peek(s, r.x + 10 + x, r.y + r.h - 31 + y);
    }
    click(w, r.w - 60, 24);
    click(w, r.w - 60, 24);
    advance(1255000000);
    w->draw(w, s, r, NULL);
    for (int y = 0; y < 30; y++) {
        for (int x = 0; x < 104; x++)
            assert(label[y][x] == tiku_peek(s, r.x + 10 + x, r.y + r.h - 31 + y));
    }
    http_code = 200;
    assert(!surface_sync_set_weather_location(bad, strlen(bad)));
    advance(1260000000);
    assert(requests == 4);
    w->draw(w, s, r, NULL);
    assert((tiku_peek(s, r.x + 75, r.y + 80) & 0xffffff) != 0x39bb73);
    assert(!surface_sync_set_weather_location(other, strlen(other)));
    advance(1270000000);
    assert(requests == 6 && strstr(url, "/35.68/139.0/"));
    assert(queued.ctx);
    click(w, r.w - 60, 24);
    assert(!queued.ctx);
    click(w, r.w - 60, 24);
    surface_weather_widget_tick(1300000000);
    assert(left);
    click(w, r.w - 60, 24);
    assert(!left);
    advance(2200000000LL);
    assert(requests == 7);
}

int main(void)
{
    static tiku_rgb_t pixels[360 * 400];
    tiku_surface_t s = { .w = 360, .h = 400, .scale = 1, .px = pixels };
    tiku_rect_t area = { 0, 0, s.w, s.h };
    int dirty = 0;
    void *memory = calloc(1, tiku_workspace_size());

    tiku_clip_reset(&s);
    tiku_workspace_t *ws = tiku_workspace_init(memory, tiku_workspace_size(), &s, NULL);
    assert(ws);
    tiku_window_t *w = surface_weather_widget_open(ws, area, &dirty, NULL);
    assert(w);
    weather_settings(w);
    daily_icons(w, &s, 0);
    daily_icons(w, &s, 1);
    observation_time(w, &s);
    radar_view(w, &s);
    tiku_workspace_deinit(ws);
    free(memory);
    puts("Weather widget checks passed");
    return 0;
}
