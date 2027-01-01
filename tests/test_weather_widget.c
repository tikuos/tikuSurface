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
#include "weather_radar.h"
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
#include <fcntl.h>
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
static unsigned releases, damages;
static tiku_rect_t damage;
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

static tiku_work_job_t saves[4];
static int waiting, refuses;
static unsigned writes;
static char record[600], record_path[64];

int tiku_work_post(const tiku_work_job_t *job)
{
    if (refuses) return -1;
    assert(waiting < 4);
    saves[waiting++] = *job;
    return 0;
}

int tiku_posix_open(const char *path, int flags)
{
    if (!(flags & O_CREAT)) return -1;
    snprintf(record_path, sizeof record_path, "%s", path);
    record[0] = '\0';
    writes++;
    return 7;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t n) { (void)fd; (void)buf; (void)n; return -1; }

ssize_t tiku_posix_write(int fd, const void *buf, size_t n)
{
    assert(fd == 7 && n < sizeof record);
    memcpy(record, buf, n);
    record[n] = '\0';
    return (ssize_t)n;
}

int tiku_posix_close(int fd) { assert(fd == 7); return 0; }

/** @brief Run the writes that wait for a worker; their number. */
static int run_saves(void)
{
    int n = waiting;

    waiting = 0;
    for (int i = 0; i < n; i++) {
        saves[i].run(saves[i].ctx);
        saves[i].done(saves[i].ctx);
        saves[i].free(saves[i].ctx);
    }
    return n;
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

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t r)
{
    assert(w && w->open);
    damage = r;
    damages++;
}

void __real_tiku_image_free(tiku_image_t *image);

/** @brief Count releases of the display image, excluding the source tile. */
void __wrap_tiku_image_free(tiku_image_t *image)
{
    if (image && image->px && image->w == 384 && image->h == 384) releases++;
    __real_tiku_image_free(image);
}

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

/** @brief Tap the shared button using the current view width. */
static void switch_view(tiku_window_t *w)
{
    click(w, tiku_window_content(w).w - 60, 24);
}

/** @brief Check both layouts against the right and bottom screen edges. */
static void radar_size(tiku_window_t *w, tiku_surface_t *s)
{
    for (int hourly = 0; hourly < 2; ++hourly) {
        surface_weather_widget_set_hourly_open(hourly);
        w->frame.x = s->w - w->frame.w;
        w->frame.y = s->h - w->frame.h;
        tiku_rect_t original = w->frame;
        switch_view(w);
        assert(w->frame.w == 429 && w->frame.h == (hourly ? 516 : 378));
        tiku_rect_t saved = surface_weather_widget_layout_frame(w->generation, w->frame);
        assert(saved.x == original.x && saved.y == original.y);
        assert(saved.w == original.w && saved.h == original.h);
        assert(w->frame.x >= 0 && w->frame.x + w->frame.w <= s->w);
        assert(w->frame.y >= 0 && w->frame.y + w->frame.h <= s->h);
        switch_view(w);
        assert(w->frame.x == original.x && w->frame.y == original.y);
        assert(w->frame.w == original.w && w->frame.h == original.h);
    }

    w->frame.x = 32;
    w->frame.y = 42;
    switch_view(w);
    assert(w->frame.x == 32 && w->frame.y == 42);
    surface_weather_widget_set_hourly_open(0);
    assert(w->frame.h == 378);
    w->frame.x += 24;
    switch_view(w);
    assert(w->frame.w == 286 && w->frame.h == 252 && w->frame.x == 56);
    surface_weather_widget_set_hourly_open(1);

    int width = s->w, height = s->h;
    s->w = 360;
    s->h = 400;
    switch_view(w);
    assert(w->frame.x >= 0 && w->frame.x + w->frame.w <= s->w);
    assert(w->frame.y >= 0 && w->frame.y + w->frame.h <= s->h);
    switch_view(w);
    assert(w->frame.w == 286 && w->frame.h == 344);
    s->w = width;
    s->h = height;
}

/** @brief Settings own the units and height across view changes. */
static void weather_settings(tiku_window_t *w)
{
    surface_weather_status_t st;
    tiku_rect_t r = tiku_window_content(w);

    surface_weather_widget_status(&st);
    assert(!st.fahrenheit && st.hourly_open && w->frame.h == 344);
    click(w, r.w - 36, 26);
    switch_view(w);
    surface_weather_widget_status(&st);
    assert(!st.fahrenheit && st.hourly_open && w->frame.h == 344);

    surface_weather_widget_set_fahrenheit(1);
    surface_weather_widget_set_hourly_open(0);
    click(w, r.w - 102, 26);
    switch_view(w);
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

/** @brief A bounded repaint must match a full redraw of the new state. */
static void check_repaint(tiku_window_t *w, tiku_surface_t *s)
{
    static tiku_rgb_t partial[1024 * 600];
    tiku_rect_t r = tiku_window_content(w);

    tiku_clip_damage(s, &damage);
    w->draw(w, s, r, NULL);
    tiku_clip_damage(s, NULL);
    memcpy(partial, s->px, sizeof partial);
    w->draw(w, s, r, NULL);
    assert(!memcmp(partial, s->px, sizeof partial));
}

/** @brief Press the button and release outside it without changing views. */
static void button_damage(tiku_window_t *w, tiku_surface_t *s)
{
    tiku_rect_t r = tiku_window_content(w);
    tiku_rect_t button = weather_radar_button(r);
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1,
                        .x = button.x + 10, .y = button.y + 10 };

    w->draw(w, s, r, NULL);
    for (int i = 0; i < 2; i++) {
        damages = 0;
        tiku_window_send(w, &ev);
        assert(damages == 1 && damage.x == button.x && damage.y == button.y);
        assert(damage.w == button.w && damage.h == button.h);
        check_repaint(w, s);
        ev.type = TIKU_EVENT_POINTER_UP;
        ev.x = button.x - 1;
    }
}

/** @brief Check the Radar fields the desktop thread copies for the VFS. */
static void radar_is(int view, weather_radar_state_t state, unsigned images, unsigned jobs)
{
    surface_weather_status_t status;

    surface_weather_widget_status(&status);
    assert(status.radar_view == view && status.radar.state == state);
    assert(status.radar.live_images == images && status.radar.jobs == jobs);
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
    button_damage(w, s);
    switch_view(w);
    r = tiku_window_content(w);
    advance(1000);
    assert(!requests);
    radar_is(1, WEATHER_RADAR_ERROR, 0, 0);
    assert(!surface_sync_set_global_mode(SURFACE_SYNC_SRC_INTERNET));
    busy = 1;
    advance(3000000);
    assert(!requests);
    radar_is(1, WEATHER_RADAR_IDLE, 0, 0);
    w->draw(w, s, r, NULL);
    busy = 0;
    damages = 0;
    advance(6000000);
    assert(damages == 1 && damage.y > r.y && damage.h <= 32);
    check_repaint(w, s);
    assert(requests == 2 && !decoded);
    assert(!strcmp(url, "https://tilecache.rainviewer.com/v2/radar/f734badc/"
                        "256/7/1.3521/103.8198/2/1_0.png"));
    radar_is(1, WEATHER_RADAR_DECODING, 0, 1);
    decode();
    radar_is(1, WEATHER_RADAR_READY, 1, 0);
    w->draw(w, s, r, NULL);
    assert((tiku_peek(s, r.x + 75, r.y + 80) & 0xffffff) == 0x39bb73);
    /* Both edges of the larger map carry radar data. */
    int mid = r.x + r.w / 2;
    assert((tiku_peek(s, mid - 190, r.y + 100) & 0xffffff) == 0x39bb73);
    assert((tiku_peek(s, mid + 190, r.y + 100) & 0xffffff) == 0x39bb73);
    click(w, r.w - 64, r.h - 15);
    assert(links == 1);
    button_damage(w, s);
    damages = 0;
    surface_weather_widget_set_temp(27);
    assert(!damages);
    advance(620000000);
    assert(requests == 3 && !queued.ctx);
    radar_is(1, WEATHER_RADAR_READY, 1, 0);
    assert(damages == 2 && damage.y >= r.y + r.h - 32 && damage.h <= 32);
    http_code = 503;
    advance(1250000000);
    assert(requests == 4 && !queued.ctx);
    radar_is(1, WEATHER_RADAR_CACHED, 1, 0);
    check_repaint(w, s);
    assert((tiku_peek(s, r.x + 75, r.y + 80) & 0xffffff) == 0x39bb73);
    assert(!releases);
    switch_view(w);
    assert(releases == 1);
    radar_is(0, WEATHER_RADAR_IDLE, 0, 0);
    surface_weather_widget_status(&state);
    assert(state.hourly_open && w->frame.h == 344);
    advance(1255000000);
    assert(requests == 4);
    http_code = 200;
    switch_view(w);
    advance(1257500000);
    assert(requests == 6 && queued.ctx);
    radar_is(1, WEATHER_RADAR_DECODING, 0, 1);
    decode();
    assert(decoded == 2);
    assert(!surface_sync_set_weather_location(bad, strlen(bad)));
    advance(1260000000);
    assert(requests == 6 && releases == 2);
    radar_is(1, WEATHER_RADAR_ERROR, 0, 0);
    w->draw(w, s, r, NULL);
    assert((tiku_peek(s, r.x + 75, r.y + 80) & 0xffffff) != 0x39bb73);
    assert(!surface_sync_set_weather_location(other, strlen(other)));
    advance(1270000000);
    assert(requests == 8 && strstr(url, "/35.68/139.0/"));
    assert(queued.ctx);
    radar_is(1, WEATHER_RADAR_DECODING, 0, 1);
    switch_view(w);
    assert(!queued.ctx);
    radar_is(0, WEATHER_RADAR_IDLE, 0, 0);
    switch_view(w);
    surface_weather_widget_tick(1300000000);
    assert(left);
    radar_is(1, WEATHER_RADAR_FETCHING, 0, 0);
    switch_view(w);
    assert(!left);
    radar_is(0, WEATHER_RADAR_IDLE, 0, 0);
    advance(2200000000LL);
    assert(requests == 9);

    switch_view(w);
    advance(2210000000LL);
    decode();
    w->hidden = 1;
    advance(2220000000LL);
    assert(releases == 3 && requests == 11);
    w->hidden = 0;
    switch_view(w);
    assert(releases == 3);

    /* A tile a job has decoded counts until the job is freed, and leaving
     * Radar frees both. */
    radar_is(0, WEATHER_RADAR_IDLE, 0, 0);
    switch_view(w);
    advance(2230000000LL);
    assert(queued.ctx);
    radar_is(1, WEATHER_RADAR_DECODING, 0, 1);
    queued.run(queued.ctx);
    radar_is(1, WEATHER_RADAR_DECODING, 1, 1);
    switch_view(w);
    assert(!queued.ctx && releases == 4);
    radar_is(0, WEATHER_RADAR_IDLE, 0, 0);

    /* A failure with no frame is an error and with one is cached; the next
     * tile, or the next index that names the frame shown, clears it. */
    http_code = 503;
    switch_view(w);
    advance(2240000000LL);
    radar_is(1, WEATHER_RADAR_ERROR, 0, 0);
    http_code = 200;
    advance(2310000000LL);
    radar_is(1, WEATHER_RADAR_DECODING, 0, 1);
    decode();
    radar_is(1, WEATHER_RADAR_READY, 1, 0);
    http_code = 503;
    advance(2920000000LL);
    radar_is(1, WEATHER_RADAR_CACHED, 1, 0);
    http_code = 200;
    advance(2990000000LL);
    radar_is(1, WEATHER_RADAR_READY, 1, 0);
    switch_view(w);
    radar_is(0, WEATHER_RADAR_IDLE, 0, 0);
}

/** @brief What a refresh from the internet sets. */
static void refresh(int temp)
{
    surface_weather_widget_set_city("Testville");
    surface_weather_widget_set_temp(temp);
    surface_weather_widget_set_feels(temp + 2);
    surface_weather_widget_set_high(temp + 3);
    surface_weather_widget_set_low(temp - 4);
    (void)surface_weather_widget_set_condition("rain");
    surface_weather_widget_set_humidity(80);
    surface_weather_widget_set_wind(12);
    surface_weather_widget_set_updated("12:05");
    surface_stocks_widget_set_title("Markets");
    surface_stocks_widget_set_status("Open");
}

static void save_ticks(int64_t *now, int64_t us)
{
    for (int64_t end = *now + us; *now < end; *now += 50000) {
        surface_weather_widget_tick(*now);
        surface_stocks_widget_tick(*now);
    }
}

/** @brief A refresh is one write for each widget, on a worker and at most
 *         once an hour; what the user sets is written soon. */
static void records(void)
{
    int64_t now = 4000000000LL;

    for (int i = 0; i < 2; i++) {               /* what the tests before this one set */
        save_ticks(&now, 5000000000LL);
        (void)run_saves();
    }
    save_ticks(&now, 5000000000LL);
    assert(!waiting);
    writes = 0;
    refresh(20);
    assert(!writes && !waiting);
    save_ticks(&now, 400000);
    assert(!waiting);
    save_ticks(&now, 1000000);
    assert(waiting == 2 && !writes);
    refresh(21);                                /* while the first is written */
    save_ticks(&now, 1000000);
    assert(run_saves() == 2 && writes == 2);
    assert(!strcmp(record_path, "/data/ts/stocks") && strstr(record, "title=Markets\nstatus=Open\n"));
    for (int i = 0; i < 11; i++) {              /* every five minutes */
        save_ticks(&now, 300000000);
        assert(!waiting);
        refresh(22 + i);
    }
    save_ticks(&now, 310000000);
    assert(run_saves() == 2 && writes == 4);

    surface_weather_widget_set_fahrenheit(1);
    save_ticks(&now, 1000000);
    assert(run_saves() == 1 && writes == 5 && !strcmp(record_path, "/data/ts/weather"));
    assert(strstr(record, "city=Testville\ntemp=32\n") && strstr(record, "unit=F\n"));
    surface_stocks_widget_set_points(1);
    refuses = 1;                                /* no room for a job: later */
    save_ticks(&now, 1000000);
    refuses = 0;
    save_ticks(&now, 1000000);
    assert(run_saves() == 1 && writes == 6 && strstr(record, "mode=pts\n"));
    surface_weather_widget_set_fahrenheit(0);
    surface_weather_widget_set_hourly_open(1);
    save_ticks(&now, 1000000);
    assert(waiting == 1);
    surface_weather_widget_set_hourly_open(0);
    save_ticks(&now, 1000000);
    assert(run_saves() == 1 && strstr(record, "hourly_open=1\n"));
    save_ticks(&now, 1000000);
    assert(run_saves() == 1 && strstr(record, "hourly_open=0\n"));
}

int main(void)
{
    static tiku_rgb_t pixels[1024 * 600];
    tiku_surface_t s = { .w = 1024, .h = 600, .scale = 1, .px = pixels };
    tiku_rect_t area = { 0, 0, s.w, s.h };
    int dirty = 0;
    void *memory = calloc(1, tiku_workspace_size());

    tiku_clip_reset(&s);
    tiku_workspace_t *ws = tiku_workspace_init(memory, tiku_workspace_size(), &s, NULL);
    assert(ws);
    tiku_window_t *w = surface_weather_widget_open(ws, area, &dirty, NULL);
    assert(w);
    radar_size(w, &s);
    weather_settings(w);
    daily_icons(w, &s, 0);
    daily_icons(w, &s, 1);
    observation_time(w, &s);
    radar_view(w, &s);
    records();
    tiku_workspace_deinit(ws);
    free(memory);
    puts("Weather widget checks passed");
    return 0;
}
