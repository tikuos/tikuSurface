/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_widgets_preferences.c - Host ASan/UBSan UI tests and optional visual
 *                              preview renderer for Settings -> Widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widgets_preferences.h"
#include "dengue_sg.h"
#include "tiku_gfx.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
/* MOCK VFS BACKEND FOR /surface/widgets AND /surface/sync                   */
/*---------------------------------------------------------------------------*/

typedef struct {
    int    used;
    int    writing;
    char   path[80];
    char   data[256];
    size_t len;
    size_t off;
} mock_fd_t;

static mock_fd_t fds[8];

static int  mock_open_dengue = 1;
static int  mock_open_weather = 1;
static int  mock_open_stocks = 0;
static int  mock_open_web = 0;
static int  mock_open_clock = 1;
static int  mock_open_wclk = 0;
static char mock_web_url[224] = "https://example.com/";
static int  mock_web_refresh_min = 0;
static int  mock_web_reload_count = 0;
static int  mock_web_launch_count = 0;
static char mock_dengue_postal[16] = "119077";
static char mock_dengue_sync_postal[16] = "119077";
static char mock_dengue_area[32] = "Queenstown";
static char mock_dengue_nearest[64] = "Jln Papan";
static unsigned mock_dengue_dist = 6000u;
static unsigned mock_dengue_ncases = 2u;
static char mock_weather_loc[64] = "Singapore,1.35,103.82";
static char mock_weather_unit[8] = "C";
static int  mock_weather_hourly = 0;
static char mock_stocks_syms[64] = "AAPL MSFT NVDA";
static char mock_stocks_mode[8] = "pct";
static int  mock_stocks_exp = 0;
static char mock_clock_mode[16] = "digital";
static int  mock_clock_sec = 1;
static char mock_wclk_fmt[8] = "24h";
static char mock_wclk_cities[128] = "Singapore:+8 London:+0 Tokyo:+9";
static char last_refresh[32];
static int  refresh_count;

int tiku_posix_open(const char *path, int flags)
{
    int wr = ((flags & O_ACCMODE) != O_RDONLY);
    int slot = -1;

    if (path == NULL) { errno = EINVAL; return -1; }
    for (int i = 0; i < 8; i++) {
        if (!fds[i].used) { slot = i; break; }
    }
    if (slot < 0) { errno = EMFILE; return -1; }
    memset(&fds[slot], 0, sizeof fds[slot]);
    fds[slot].used = 1;
    fds[slot].writing = wr;
    snprintf(fds[slot].path, sizeof fds[slot].path, "%s", path);

    if (!wr) {
        char *d = fds[slot].data;
        size_t cap = sizeof fds[slot].data;
        if (strcmp(path, "/surface/widgets/dengue/open") == 0) snprintf(d, cap, "%d\n", mock_open_dengue);
        else if (strcmp(path, "/surface/widgets/weather/open") == 0) snprintf(d, cap, "%d\n", mock_open_weather);
        else if (strcmp(path, "/surface/widgets/stocks/open") == 0) snprintf(d, cap, "%d\n", mock_open_stocks);
        else if (strcmp(path, "/surface/widgets/web/open") == 0) snprintf(d, cap, "%d\n", mock_open_web);
        else if (strcmp(path, "/surface/widgets/web/url") == 0) snprintf(d, cap, "%s\n", mock_web_url);
        else if (strcmp(path, "/surface/widgets/web/refresh_min") == 0) snprintf(d, cap, "%d\n", mock_web_refresh_min);
        else if (strcmp(path, "/surface/widgets/clock/open") == 0) snprintf(d, cap, "%d\n", mock_open_clock);
        else if (strcmp(path, "/surface/widgets/worldclock/open") == 0) snprintf(d, cap, "%d\n", mock_open_wclk);
        else if (strstr(path, "/open") != NULL) snprintf(d, cap, "0\n");
        else if (strcmp(path, "/surface/widgets/dengue/postal") == 0) snprintf(d, cap, "%s\n", mock_dengue_postal);
        else if (strcmp(path, "/surface/sync/dengue/postal") == 0) snprintf(d, cap, "%s\n", mock_dengue_sync_postal);
        else if (strcmp(path, "/surface/widgets/dengue/area") == 0) snprintf(d, cap, "%s\n", mock_dengue_area);
        else if (strcmp(path, "/surface/widgets/dengue/nearest_name") == 0) snprintf(d, cap, "%s\n", mock_dengue_nearest);
        else if (strcmp(path, "/surface/widgets/dengue/nearest_dist_m") == 0) snprintf(d, cap, "%u\n", mock_dengue_dist);
        else if (strcmp(path, "/surface/widgets/dengue/nearest_cases") == 0) snprintf(d, cap, "%u\n", mock_dengue_ncases);
        else if (strcmp(path, "/surface/widgets/dengue/cases_now") == 0) snprintf(d, cap, "48\n");
        else if (strcmp(path, "/surface/widgets/dengue/cases_prev_week") == 0) snprintf(d, cap, "112\n");
        else if (strcmp(path, "/surface/widgets/dengue/cases_year") == 0) snprintf(d, cap, "3337\n");
        else if (strcmp(path, "/surface/widgets/dengue/updated") == 0) snprintf(d, cap, "Upd 10:46\n");
        else if (strcmp(path, "/surface/sync/dengue/effective_mode") == 0) snprintf(d, cap, "internet\n");
        else if (strcmp(path, "/surface/sync/weather/location") == 0) snprintf(d, cap, "%s\n", mock_weather_loc);
        else if (strcmp(path, "/surface/widgets/weather/unit") == 0) snprintf(d, cap, "%s\n", mock_weather_unit);
        else if (strcmp(path, "/surface/widgets/weather/hourly_open") == 0) snprintf(d, cap, "%d\n", mock_weather_hourly);
        else if (strcmp(path, "/surface/sync/weather/effective_mode") == 0) snprintf(d, cap, "internet\n");
        else if (strcmp(path, "/surface/widgets/weather/summary") == 0) snprintf(d, cap, "Singapore 30C partly_cloudy humidity=74%% wind=12km/h\n");
        else if (strcmp(path, "/surface/sync/stocks/symbols") == 0) snprintf(d, cap, "%s\n", mock_stocks_syms);
        else if (strcmp(path, "/surface/widgets/stocks/mode") == 0) snprintf(d, cap, "%s\n", mock_stocks_mode);
        else if (strcmp(path, "/surface/widgets/stocks/expanded") == 0) snprintf(d, cap, "%d\n", mock_stocks_exp);
        else if (strcmp(path, "/surface/sync/stocks/effective_mode") == 0) snprintf(d, cap, "internet\n");
        else if (strcmp(path, "/surface/widgets/stocks/summary") == 0) snprintf(d, cap, "SPX=6893.5(-1.31%%) NDX=21480(+0.90%%) STI=3812.4\n");
        else if (strcmp(path, "/surface/widgets/clock/mode") == 0) snprintf(d, cap, "%s\n", mock_clock_mode);
        else if (strcmp(path, "/surface/widgets/clock/seconds") == 0) snprintf(d, cap, "%d\n", mock_clock_sec);
        else if (strcmp(path, "/surface/widgets/worldclock/format") == 0) snprintf(d, cap, "%s\n", mock_wclk_fmt);
        else if (strcmp(path, "/surface/widgets/worldclock/cities") == 0) snprintf(d, cap, "%s\n", mock_wclk_cities);
        else if (strcmp(path, "/surface/widgets/worldclock/summary") == 0) snprintf(d, cap, "Singapore 10:46  London 02:46  Tokyo 11:46\n");
        else snprintf(d, cap, "ready\n");
        fds[slot].len = strlen(d);
    }
    return slot + 10;
}

ssize_t tiku_posix_read(int fd, void *buf, size_t count)
{
    int slot = fd - 10;
    size_t rem;

    if (slot < 0 || slot >= 8 || !fds[slot].used || fds[slot].writing) {
        errno = EBADF;
        return -1;
    }
    rem = fds[slot].len - fds[slot].off;
    if (count > rem) count = rem;
    if (count > 0u) {
        memcpy(buf, fds[slot].data + fds[slot].off, count);
        fds[slot].off += count;
    }
    return (ssize_t)count;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

ssize_t tiku_posix_write(int fd, const void *buf, size_t count)
{
    int slot = fd - 10;
    char val[128];
    size_t n;

    if (slot < 0 || slot >= 8 || !fds[slot].used || !fds[slot].writing) {
        errno = EBADF;
        return -1;
    }
    n = count < sizeof val - 1u ? count : sizeof val - 1u;
    memcpy(val, buf, n);
    val[n] = '\0';

    const char *p = fds[slot].path;
    if (strcmp(p, "/surface/widgets/dengue/open") == 0) mock_open_dengue = (val[0] == '1');
    else if (strcmp(p, "/surface/widgets/weather/open") == 0) mock_open_weather = (val[0] == '1');
    else if (strcmp(p, "/surface/widgets/stocks/open") == 0) mock_open_stocks = (val[0] == '1');
    else if (strcmp(p, "/surface/widgets/web/open") == 0) mock_open_web = (val[0] == '1');
    else if (strcmp(p, "/surface/widgets/web/url") == 0) copy_str(mock_web_url, sizeof mock_web_url, val);
    else if (strcmp(p, "/surface/widgets/web/refresh_min") == 0) mock_web_refresh_min = atoi(val);
    else if (strcmp(p, "/surface/widgets/web/reload") == 0) mock_web_reload_count++;
    else if (strcmp(p, "/surface/widgets/web/launch") == 0) mock_web_launch_count++;
    else if (strcmp(p, "/surface/widgets/clock/open") == 0) mock_open_clock = (val[0] == '1');
    else if (strcmp(p, "/surface/widgets/worldclock/open") == 0) mock_open_wclk = (val[0] == '1');
    else if (strcmp(p, "/surface/widgets/dengue/postal") == 0) {
        char norm[8];
        if (!surface_dengue_valid_postal(val, n, norm)) return -1;
        copy_str(mock_dengue_postal, sizeof mock_dengue_postal, norm);
        (void)surface_dengue_sector_lookup(norm, NULL, NULL, mock_dengue_area, sizeof mock_dengue_area);
        if (strcmp(norm, "560609") == 0) {
            copy_str(mock_dengue_nearest, sizeof mock_dengue_nearest,
                     "Ang Mo Kio Ave 4 (Blk 609-616)");
            mock_dengue_dist = 80u;
            mock_dengue_ncases = 22u;
        }
    } else if (strcmp(p, "/surface/sync/dengue/postal") == 0) {
        char norm[8];
        if (!surface_dengue_valid_postal(val, n, norm)) return -1;
        copy_str(mock_dengue_sync_postal, sizeof mock_dengue_sync_postal, norm);
    } else if (strcmp(p, "/surface/sync/refresh") == 0) {
        copy_str(last_refresh, sizeof last_refresh, val);
        refresh_count++;
    } else if (strcmp(p, "/surface/sync/weather/location") == 0) {
        copy_str(mock_weather_loc, sizeof mock_weather_loc, val);
    } else if (strcmp(p, "/surface/widgets/weather/unit") == 0) {
        copy_str(mock_weather_unit, sizeof mock_weather_unit, val);
    } else if (strcmp(p, "/surface/widgets/weather/hourly_open") == 0) {
        mock_weather_hourly = (val[0] == '1');
    } else if (strcmp(p, "/surface/sync/stocks/symbols") == 0) {
        copy_str(mock_stocks_syms, sizeof mock_stocks_syms, val);
    } else if (strcmp(p, "/surface/widgets/stocks/mode") == 0) {
        copy_str(mock_stocks_mode, sizeof mock_stocks_mode, val);
    } else if (strcmp(p, "/surface/widgets/stocks/expanded") == 0) {
        mock_stocks_exp = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/clock/mode") == 0) {
        copy_str(mock_clock_mode, sizeof mock_clock_mode, val);
    } else if (strcmp(p, "/surface/widgets/clock/seconds") == 0) {
        mock_clock_sec = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/worldclock/format") == 0) {
        copy_str(mock_wclk_fmt, sizeof mock_wclk_fmt, val);
    } else if (strcmp(p, "/surface/widgets/worldclock/cities") == 0) {
        copy_str(mock_wclk_cities, sizeof mock_wclk_cities, val);
    }
    return (ssize_t)count;
}

int tiku_posix_close(int fd)
{
    int slot = fd - 10;
    if (slot < 0 || slot >= 8 || !fds[slot].used) { errno = EBADF; return -1; }
    fds[slot].used = 0;
    return 0;
}

int tiku_icon_paint(tiku_surface_t *s, const char *name, int x, int y, int size)
{
    (void)name;
    tiku_fill_round(s, (tiku_rect_t){ x + 2, y + 2, size - 4, size - 4 },
                    4, TIKU_CORNER_ALL, TIKU_C_SELECT);
    return 1;
}

static int text_focus_active = 0;
static int text_focus_calls  = 0;

int tiku_app_text_focus(const tiku_app_services_t *services, uint32_t id, int active)
{
    (void)services; (void)id;
    text_focus_active = active;
    text_focus_calls++;
    return 0;
}

/*---------------------------------------------------------------------------*/
/* HOST WINDOW HARNESS                                                       */
/*---------------------------------------------------------------------------*/

typedef void (*wp_draw_cb_t)(void *app, uint32_t id, tiku_surface_t *s);

typedef struct {
    tiku_surface_t  surf;
    tiku_rgb_t     *px;
    wp_draw_cb_t    paint;
    void           *paint_ctx;
    int             redraws;
} host_ctx_t;

static uint32_t h_open_drawn(void *ctx, const char *title, int w, int h,
                             wp_draw_cb_t paint, void *paint_ctx)
{
    host_ctx_t *hc = ctx;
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

static void h_redraw(void *ctx, uint32_t id)
{
    host_ctx_t *hc = ctx;
    hc->redraws++;
    if (hc->px && hc->paint) hc->paint(hc->paint_ctx, id, &hc->surf);
}

static int h_sizeable(void *ctx, uint32_t id) { (void)ctx; (void)id; return 0; }

static void click(void *state, int x, int y)
{
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u, .x = x, .y = y };
    surface_widgets_prefs_app.event(state, &ev);
    ev.type = TIKU_EVENT_POINTER_UP;
    surface_widgets_prefs_app.event(state, &ev);
}

static void key_down(void *state, uint32_t key)
{
    tiku_event_t ev = { .type = TIKU_EVENT_KEY_DOWN, .key = key };
    surface_widgets_prefs_app.event(state, &ev);
}

/* Matches desktop/touch_keyboard.c event format for printable characters. */
static void type_str(void *state, const char *s)
{
    for (; *s != '\0'; s++) {
        tiku_event_t ev = { .type = TIKU_EVENT_KEY_DOWN, .key = (uint32_t)(unsigned char)*s };
        ev.text[0] = *s;
        ev.text[1] = '\0';
        surface_widgets_prefs_app.event(state, &ev);
    }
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

int main(int argc, char **argv)
{
    host_ctx_t hc;
    tiku_app_services_t svcs;
    void *state = NULL;
    const char *preview_dir = (argc == 3 && strcmp(argv[1], "--preview") == 0)
                                  ? argv[2] : NULL;

    memset(&hc, 0, sizeof hc);
    memset(&svcs, 0, sizeof svcs);
    svcs.ctx = &hc;
    svcs.open_drawn = h_open_drawn;
    svcs.redraw = h_redraw;
    svcs.sizeable = h_sizeable;

    CHECK(surface_widgets_prefs_app.start(&state, &svcs) == 0);
    CHECK(state != NULL && hc.px != NULL);

    /* 1. Dengue (SG) selected by default: tap Postal field to raise the
     *    uniform touch keyboard, replace 119077 with 560609, then Apply.
     *    Right detail starts at x=216, grp_cfg at (226, 100), gw=350;
     *    field_rect=(290, 122, 202, 26), Apply=(500, 122, 66, 26). */
    int gx = 226, gy = 100, gw = 350;
    int field_cx = gx + 64 + 100;
    int field_cy = gy + 22 + 13;
    int apply_cx = gx + gw - 76 + 33;
    int apply_cy = gy + 22 + 13;

    CHECK(text_focus_active == 0);
    click(state, field_cx, field_cy);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 8; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "560609");
    click(state, apply_cx, apply_cy);
    CHECK(text_focus_active == 0);
    CHECK(strcmp(mock_dengue_postal, "560609") == 0);
    CHECK(strcmp(mock_dengue_sync_postal, "560609") == 0);
    CHECK(strcmp(mock_dengue_area, "Ang Mo Kio") == 0);
    CHECK(refresh_count == 1 && strcmp(last_refresh, "dengue") == 0);

    if (preview_dir) {
        char p[256];
        snprintf(p, sizeof p, "%s/widgets_prefs_dengue_light.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(tiku_theme_dark());
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_dengue_dark.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(NULL);
        h_redraw(&hc, 1u);
    }

    /* 2. Invalid sector 74 rejected; Apply stays disabled (keyboard stays up
     *    so user can fix typo) and tapping empty background dismisses focus. */
    click(state, field_cx, field_cy);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 8; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "740123");
    click(state, apply_cx, apply_cy); /* Apply disabled */
    CHECK(strcmp(mock_dengue_postal, "560609") == 0);
    CHECK(text_focus_active == 1);
    click(state, gx + 100, gy + 160); /* empty background dismisses keyboard */
    CHECK(text_focus_active == 0);

    /* Re-focus and commit a valid postal via Return from the touch keyboard. */
    click(state, field_cx, field_cy);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 8; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "560609");
    key_down(state, TIKU_KEY_RETURN);
    CHECK(text_focus_active == 0);
    CHECK(strcmp(mock_dengue_postal, "560609") == 0);

    /* 3. Toggle Dengue Show switch off & back on. */
    click(state, 216 + 370 - 30, 44 + 24); /* Show switch */
    CHECK(mock_open_dengue == 0);
    click(state, 216 + 370 - 30, 44 + 24);
    CHECK(mock_open_dengue == 1);

    /* 4. Select Weather (row 1): toggle unit to F and forecast to Hourly. */
    click(state, 50, 46 + 24 + 12);
    click(state, 226 + 74 + 200, 100 + 56 + 12); /* Fahrenheit */
    CHECK(strcmp(mock_weather_unit, "F") == 0);
    click(state, 226 + 74 + 200, 100 + 88 + 12); /* Hourly */
    CHECK(mock_weather_hourly == 1);

    if (preview_dir) {
        char p[256];
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_weather_light.ppm", preview_dir);
        save_ppm(&hc.surf, p);
    }

    /* 5. Select Stocks (row 2): toggle Show ON, switch to Points & Expanded. */
    click(state, 50, 46 + 2 * 24 + 12);
    click(state, 216 + 370 - 30, 44 + 24); /* Show ON */
    CHECK(mock_open_stocks == 1);
    click(state, 226 + 74 + 200, 100 + 56 + 12); /* Points */
    CHECK(strcmp(mock_stocks_mode, "pts") == 0);
    click(state, 226 + 74 + 200, 100 + 88 + 12); /* Expanded */
    CHECK(mock_stocks_exp == 1);

    /* 6. Select Web Page (row 3) via Down key: set URL via touch keyboard,
     *    pick 5 min refresh, toggle Show ON, click Reload Now & Open Browser. */
    key_down(state, TIKU_KEY_DOWN);
    click(state, gx + 68 + 80, gy + 22 + 13); /* Website field */
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 32; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "text.npr.org");
    click(state, apply_cx, apply_cy); /* Apply */
    CHECK(text_focus_active == 0);
    CHECK(strcmp(mock_web_url, "https://text.npr.org/") == 0);
    click(state, gx + 68 + 130, gy + 58 + 12); /* Refresh: 5 min (middle of 3) */
    CHECK(mock_web_refresh_min == 5);
    click(state, 216 + 370 - 30, 44 + 24); /* Show ON */
    CHECK(mock_open_web == 1);
    click(state, gx + 10 + 48, gy + 98 + 13); /* Reload Now */
    CHECK(mock_web_reload_count == 1);
    click(state, gx + 114 + 55, gy + 98 + 13); /* Open Browser */
    CHECK(mock_web_launch_count == 1);

    if (preview_dir) {
        char p[256];
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_web_light.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(tiku_theme_dark());
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_web_dark.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(NULL);
        h_redraw(&hc, 1u);
    }

    /* 7. Select Clock (row 4) via Down key: toggle Analog & hide Seconds. */
    key_down(state, TIKU_KEY_DOWN);
    click(state, 226 + 82 + 200, 100 + 24 + 12); /* Analog */
    CHECK(strcmp(mock_clock_mode, "analog") == 0);
    click(state, 226 + 82 + 40, 100 + 58 + 12); /* Hide seconds */
    CHECK(mock_clock_sec == 0);

    /* 8. Select World Clock (row 5) via Down key: toggle 12-Hour. */
    key_down(state, TIKU_KEY_DOWN);
    click(state, 226 + 68 + 130, 100 + 22 + 12); /* 12-Hour */
    CHECK(strcmp(mock_wclk_fmt, "12h") == 0);

    /* 9. Scroll wheel and arrow down through remaining widgets cleanly. */
    {
        tiku_event_t wev = { .type = TIKU_EVENT_WHEEL, .x = 80, .y = 160, .dy = 1 };
        surface_widgets_prefs_app.event(state, &wev);
    }
    for (int i = 0; i < 12; i++) key_down(state, TIKU_KEY_DOWN);

    surface_widgets_prefs_app.stop(state);
    free(hc.px);

    printf("widgets_preferences: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
