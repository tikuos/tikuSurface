/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_loadable_widgets.c - Host ASan/UBSan test suite and preview renderer
 *                           for all 12 standalone loadable .tsp desktop widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "tiku_app.h"
#include "tiku_app_http.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

tiku_surface_t *tiku_surface_new(int w, int h, tiku_rgb_t bg)
{
    tiku_surface_t *s = calloc(1u, sizeof *s);
    if (!s || w <= 0 || h <= 0) { free(s); return NULL; }
    s->px = calloc((size_t)w * (size_t)h, sizeof *s->px);
    if (!s->px) { free(s); return NULL; }
    s->w = w;
    s->h = h;
    s->stride = w;
    s->clip = (tiku_rect_t){ 0, 0, w, h };
    if (bg != 0u) tiku_fill(s, s->clip, bg);
    return s;
}

void tiku_surface_free(tiku_surface_t *s)
{
    if (!s) return;
    free(s->px);
    free(s);
}

const tiku_font_t *tiku_font_styled(const tiku_font_t *f, unsigned style)
{
    if (style & TIKU_FONT_BOLD) return tiku_font_bold();
    return f ? f : tiku_font_plain();
}

void tiku_paint_image(tiku_surface_t *s, const tiku_image_t *im,
                      tiku_rect_t dst, tiku_rect_t clip)
{
    if (!s || !im || !im->px || dst.w <= 0 || dst.h <= 0) return;
    for (int y = 0; y < dst.h && y < im->h; y++) {
        int dy = dst.y + y;
        if (dy < clip.y || dy >= clip.y + clip.h || dy < 0 || dy >= s->h) continue;
        for (int x = 0; x < dst.w && x < im->w; x++) {
            int dx = dst.x + x;
            if (dx < clip.x || dx >= clip.x + clip.w || dx < 0 || dx >= s->w) continue;
            s->px[dy * s->stride + dx] = im->px[y * im->w + x] & 0x00ffffffu;
        }
    }
}

extern const tiku_app_descriptor_t widget_sketch_app;
extern const tiku_app_descriptor_t widget_dengue_app;
extern const tiku_app_descriptor_t widget_slideshow_app;
extern const tiku_app_descriptor_t widget_worldclock_app;
extern const tiku_app_descriptor_t widget_pomodoro_app;
extern const tiku_app_descriptor_t widget_timer_app;
extern const tiku_app_descriptor_t widget_stopwatch_app;
extern const tiku_app_descriptor_t widget_todo_app;
extern const tiku_app_descriptor_t widget_counter_app;
extern const tiku_app_descriptor_t widget_smarthome_app;
extern const tiku_app_descriptor_t widget_media_app;
extern const tiku_app_descriptor_t widget_telemetry_app;

static int checks;
static int fails;

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        fails++; \
    } \
} while (0)

/*---------------------------------------------------------------------------*/
/* TEMP STORE PATH REDIRECTION FOR /data/ts/<leaf>                           */
/*---------------------------------------------------------------------------*/

static char test_root[128];

const char *wsdk_test_map_path(const char *path)
{
    static char mapped[4][256];
    static unsigned slot;

    if (path != NULL && strncmp(path, "/data/ts/", 9u) == 0) {
        char *dst = mapped[slot++ & 3u];
        snprintf(dst, 256u, "%s/%s", test_root, path + 9u);
        return dst;
    }
    return path;
}

static void write_sample_bmp(const char *path)
{
    const int w = 64, h = 48;
    const int row = w * 3;
    const int img_sz = row * h;
    const int file_sz = 54 + img_sz;
    unsigned char hdr[54];
    FILE *f = fopen(path, "wb");

    if (!f) return;
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (unsigned char)(file_sz & 0xff);
    hdr[3] = (unsigned char)((file_sz >> 8) & 0xff);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = (unsigned char)w;
    hdr[22] = (unsigned char)h;
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = (unsigned char)(img_sz & 0xff);
    hdr[35] = (unsigned char)((img_sz >> 8) & 0xff);
    fwrite(hdr, 1, sizeof hdr, f);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            unsigned char bgr[3] = {
                (unsigned char)(60 + y * 3),
                (unsigned char)(100 + x * 2),
                (unsigned char)(180 - y * 2)
            };
            fwrite(bgr, 1, 3, f);
        }
    }
    fclose(f);
}

/*---------------------------------------------------------------------------*/
/* MOCK tiku_app_http STREAMING BACKEND FOR DENGUE                           */
/*---------------------------------------------------------------------------*/

static const char mock_nominatim[] =
    "[{\"lat\":\"1.29450\",\"lon\":\"103.77600\","
    "\"display_name\":\"Kent Ridge, Queenstown, Singapore\"}]";

static const char mock_poll[] =
    "{\"code\":0,\"data\":{\"url\":"
    "\"https://s3.ap-southeast-1.amazonaws.com/datagovsg/dengue.geojson?sig=ok\"}}";

static const char mock_geojson[] =
    "{\"type\":\"FeatureCollection\",\"features\":["
    "{\"type\":\"Feature\",\"properties\":{"
    "\"LOCALITY\":\"Clementi Ave 2 (Blk 351-356)\",\"CASE_SIZE\":\"15\"},"
    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[103.7695,1.3135],"
    "[103.7705,1.3135],[103.7705,1.3145],[103.7695,1.3145]]]}}"
    ","
    "{\"type\":\"Feature\",\"properties\":{"
    "\"LOCALITY\":\"West Coast Rd (Blk 502)\",\"CASE_SIZE\":\"4\"},"
    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[103.7580,1.3070],"
    "[103.7590,1.3070],[103.7590,1.3080],[103.7580,1.3080]]]}}"
    "]}";

static const char mock_nea_html[] =
    "<html><body>"
    "<div>Weekly reported cases <span>E-Week 42: 12 Oct - 18 Oct</span>"
    "<span class=\"text-5xl font-bold\">92</span></div>"
    "<div>Total cases so far <span class=\"text-5xl font-bold\">4,215</span>"
    "<div>Based on the 2026 YTD total</div></div></div>"
    "<div><strong>Weekly dengue cases:</strong> 87 cases reported</div>"
    "</body></html>";

typedef struct {
    uint32_t    id;
    const char *body;
    size_t      len;
    size_t      off;
    int         stream;
    int         active;
    int         reqs_seen;
} mock_http_t;

static mock_http_t mhttp;

static uint32_t mock_http_begin(const char *url, int stream)
{
    const char *payload = NULL;

    if (!url) return 0u;
    if (strstr(url, "nominatim.openstreetmap.org")) payload = mock_nominatim;
    else if (strstr(url, "api-open.data.gov.sg")) payload = mock_poll;
    else if (strstr(url, "s3.ap-southeast-1.amazonaws.com")) payload = mock_geojson;
    else if (strstr(url, "nea.gov.sg")) payload = mock_nea_html;
    else return 0u;

    mhttp.id++;
    mhttp.body = payload;
    mhttp.len = strlen(payload);
    mhttp.off = 0u;
    mhttp.stream = stream;
    mhttp.active = 1;
    mhttp.reqs_seen++;
    return mhttp.id;
}

uint32_t tiku_app_http_start(const char *url)
{
    return mock_http_begin(url, 0);
}

uint32_t tiku_app_http_start_stream(const char *url)
{
    return mock_http_begin(url, 1);
}

size_t tiku_app_http_read(uint32_t id, void *out, size_t max_len)
{
    if (!mhttp.active || id != mhttp.id || !out || max_len == 0u) return 0u;
    size_t rem = mhttp.len - mhttp.off;
    /* Feed streaming responses in small chunks to exercise incremental parsers. */
    size_t cap = mhttp.stream ? 47u : max_len;
    if (cap > max_len) cap = max_len;
    size_t take = rem < cap ? rem : cap;
    if (take > 0u) {
        memcpy(out, mhttp.body + mhttp.off, take);
        mhttp.off += take;
    }
    return take;
}

void tiku_app_http_poll(uint32_t id, tiku_app_http_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!mhttp.active || id != mhttp.id) {
        out->state = TIKU_APP_HTTP_IDLE;
        return;
    }
    out->req_id = id;
    out->status_code = 200u;
    out->body_len = (uint32_t)mhttp.len;
    out->avail_bytes = (uint32_t)(mhttp.len - mhttp.off);
    out->state = (mhttp.off >= mhttp.len)
                     ? TIKU_APP_HTTP_DONE
                     : TIKU_APP_HTTP_READING;
}

void tiku_app_http_cancel(uint32_t id)
{
    if (mhttp.active && id == mhttp.id) {
        mhttp.active = 0;
    }
}

/*---------------------------------------------------------------------------*/
/* HOST WINDOW HARNESS                                                       */
/*---------------------------------------------------------------------------*/

typedef void (*draw_cb_t)(void *app, uint32_t id, tiku_surface_t *s);

typedef struct {
    tiku_surface_t surf;
    tiku_rgb_t    *px;
    draw_cb_t      paint;
    void          *paint_ctx;
    int            redraws;
    int            place_hint;
    int            sizeable_called;
} w_host_t;

static uint32_t wh_open_drawn(void *ctx, const char *title, int w, int h,
                              draw_cb_t paint, void *paint_ctx)
{
    w_host_t *hc = ctx;
    (void)title;
    hc->px = calloc((size_t)w * (size_t)h, sizeof *hc->px);
    if (!hc->px) return 0u;
    hc->surf.w = w;
    hc->surf.h = h;
    hc->surf.stride = w;
    hc->surf.px = hc->px;
    hc->surf.clip = (tiku_rect_t){ 0, 0, w, h };
    hc->paint = paint;
    hc->paint_ctx = paint_ctx;
    return 1u;
}

static void wh_redraw(void *ctx, uint32_t id)
{
    w_host_t *hc = ctx;
    hc->redraws++;
    if (hc->px && hc->paint) hc->paint(hc->paint_ctx, id, &hc->surf);
}

static int wh_place(void *ctx, uint32_t id, int placement)
{
    w_host_t *hc = ctx;
    (void)id;
    hc->place_hint = placement;
    return 0;
}

static int wh_sizeable(void *ctx, uint32_t id)
{
    w_host_t *hc = ctx;
    (void)id;
    hc->sizeable_called = 1;
    return 0;
}

static int surface_has_variance(const tiku_surface_t *s)
{
    if (!s || !s->px || s->w <= 0 || s->h <= 0) return 0;
    tiku_rgb_t first = s->px[0];
    int n = s->w * s->h;
    for (int i = 1; i < n; i++) {
        if (s->px[i] != first) return 1;
    }
    return 0;
}

static void save_ppm(const tiku_surface_t *s, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
    for (int i = 0; i < s->w * s->h; i++) {
        tiku_rgb_t c = s->px[i];
        unsigned char rgb[3] = {
            (unsigned char)((c >> 16) & 0xffu),
            (unsigned char)((c >> 8) & 0xffu),
            (unsigned char)(c & 0xffu)
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void send_click(const tiku_app_descriptor_t *app, void *state, int x, int y)
{
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u, .x = x, .y = y };
    if (app->event) (void)app->event(state, &ev);
    ev.type = TIKU_EVENT_POINTER_UP;
    if (app->event) (void)app->event(state, &ev);
}

static void init_host(w_host_t *hc, tiku_app_services_t *svcs)
{
    memset(hc, 0, sizeof *hc);
    memset(svcs, 0, sizeof *svcs);
    svcs->ctx = hc;
    svcs->open_drawn = wh_open_drawn;
    svcs->redraw = wh_redraw;
    svcs->place = wh_place;
    svcs->sizeable = wh_sizeable;
}

static void test_dengue(const char *preview_dir)
{
    w_host_t hc;
    tiku_app_services_t svcs;
    void *state = NULL;
    char store_buf[512];
    FILE *f;

    memset(&mhttp, 0, sizeof mhttp);
    init_host(&hc, &svcs);
    CHECK(widget_dengue_app.start(&state, &svcs) == 0);
    CHECK(state != NULL && hc.place_hint == TIKU_APP_PLACE_NOTE);

    /* Pump ticks until all 4 streaming HTTP steps complete. */
    for (int i = 1; i <= 40; i++) {
        widget_dengue_app.tick(state, (int64_t)i * 200000LL);
    }
    CHECK(mhttp.reqs_seen == 4);
    CHECK(surface_has_variance(&hc.surf));

    /* Verify parsed NEA counts persisted to mapped /data/ts/dengue. */
    memset(store_buf, 0, sizeof store_buf);
    f = fopen(wsdk_test_map_path("/data/ts/dengue"), "rb");
    CHECK(f != NULL);
    if (f) {
        size_t n = fread(store_buf, 1, sizeof store_buf - 1u, f);
        store_buf[n] = '\0';
        fclose(f);
    }
    CHECK(strstr(store_buf, "cases_now=92") != NULL);
    CHECK(strstr(store_buf, "cases_year=4215") != NULL);
    CHECK(strstr(store_buf, "cases_prev=87") != NULL);

    if (preview_dir) {
        char p[256];
        snprintf(p, sizeof p, "%s/widget_dengue_light.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(tiku_theme_dark());
        wh_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widget_dengue_dark.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(NULL);
    }

    /* Update /data/ts/dengue externally (as Settings -> Widgets does) and confirm reload. */
    f = fopen(wsdk_test_map_path("/data/ts/dengue"), "wb");
    CHECK(f != NULL);
    if (f) {
        fprintf(f, "postal=238801\n");
        fclose(f);
    }
    for (int i = 41; i <= 80; i++) {
        widget_dengue_app.tick(state, (int64_t)i * 200000LL);
    }
    CHECK(mhttp.reqs_seen == 8);

    widget_dengue_app.stop(state);
    free(hc.px);
}

static void test_generic_widget(const tiku_app_descriptor_t *app,
                                const char *short_name,
                                int expect_sizeable,
                                const char *preview_dir)
{
    w_host_t hc;
    tiku_app_services_t svcs;
    void *state = NULL;

    init_host(&hc, &svcs);
    CHECK(app->start(&state, &svcs) == 0);
    CHECK(state != NULL && hc.px != NULL);
    CHECK(hc.place_hint == TIKU_APP_PLACE_NOTE);
    CHECK(hc.sizeable_called == expect_sizeable);
    CHECK(surface_has_variance(&hc.surf));

    /* Exercise touch interactions across top, middle and bottom controls. */
    send_click(app, state, 40, 20);
    send_click(app, state, hc.surf.w / 2, hc.surf.h / 2);
    send_click(app, state, 50, hc.surf.h - 20);
    send_click(app, state, hc.surf.w - 40, hc.surf.h - 20);

    /* Sketch drag stroke if applicable. */
    if (strcmp(short_name, "sketch") == 0) {
        tiku_event_t d = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u, .x = 60, .y = 90 };
        tiku_event_t m = { .type = TIKU_EVENT_POINTER_MOVE, .x = 180, .y = 160 };
        tiku_event_t u = { .type = TIKU_EVENT_POINTER_UP, .button = 1u, .x = 180, .y = 160 };
        app->event(state, &d);
        app->event(state, &m);
        app->event(state, &u);
    }

    if (app->tick) {
        for (int i = 1; i <= 6; i++) {
            app->tick(state, (int64_t)i * 600000LL);
        }
    }

    if (preview_dir) {
        char p[256];
        snprintf(p, sizeof p, "%s/widget_%s_light.ppm", preview_dir, short_name);
        save_ppm(&hc.surf, p);
    }

    /* Escape key signals close cleanly. */
    {
        tiku_event_t esc = { .type = TIKU_EVENT_KEY_DOWN, .key = TIKU_KEY_ESCAPE };
        CHECK(app->event(state, &esc) == 1);
    }

    app->stop(state);
    free(hc.px);
}

int main(int argc, char **argv)
{
    const char *preview_dir = (argc == 3 && strcmp(argv[1], "--preview") == 0)
                                  ? argv[2] : NULL;
    char wdir[192], bmp_path[224], cfg_path[224];
    FILE *f;

    snprintf(test_root, sizeof test_root, "/tmp/ts_widgets_XXXXXX");
    CHECK(mkdtemp(test_root) != NULL);

    /* Seed a sample BMP for Slideshow widget. */
    snprintf(wdir, sizeof wdir, "%s/wallpapers", test_root);
    (void)mkdir(wdir, 0755);
    snprintf(bmp_path, sizeof bmp_path, "%s/demo.bmp", wdir);
    write_sample_bmp(bmp_path);
    snprintf(cfg_path, sizeof cfg_path, "%s/slideshow", test_root);
    f = fopen(cfg_path, "wb");
    if (f) {
        fprintf(f, "dir=%s\n", wdir);
        fclose(f);
    }

    test_dengue(preview_dir);
    test_generic_widget(&widget_sketch_app,     "sketch",     0, preview_dir);
    test_generic_widget(&widget_slideshow_app,  "slideshow",  1, preview_dir);
    test_generic_widget(&widget_worldclock_app, "worldclock", 0, preview_dir);
    test_generic_widget(&widget_pomodoro_app,   "pomodoro",   0, preview_dir);
    test_generic_widget(&widget_timer_app,      "timer",      0, preview_dir);
    test_generic_widget(&widget_stopwatch_app,  "stopwatch",  0, preview_dir);
    test_generic_widget(&widget_todo_app,       "todo",       0, preview_dir);
    test_generic_widget(&widget_counter_app,    "counter",    0, preview_dir);
    test_generic_widget(&widget_smarthome_app,  "smarthome",  0, preview_dir);
    test_generic_widget(&widget_media_app,      "media",      0, preview_dir);
    test_generic_widget(&widget_telemetry_app,  "telemetry",  0, preview_dir);

    printf("loadable_widgets (12 packages): %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
