/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_widgets_preferences.c - Widget preferences tests
 *
 * Exercises the widget controls in Settings and supports rendering the window
 * for inspection.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_preferences.h"
#if !SURFACE_EXTERNAL_WIDGETS
#include "../packages/widgets/dengue/dengue_sg.h"
#endif
#include "tiku_gfx.h"
#include "tiku_posix.h"
#include "tiku_remote.h"
#include "tiku_ui.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
static int fails;

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/*
 * The two builds select built-in and installed widgets with
 * SURFACE_EXTERNAL_WIDGETS. The package fixture lists applications under
 * /surface/launch, tracks windows under /surface/windows and saves fields
 * declared by widget.prefs under /data/ts.
 */

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        fails++; \
    } \
} while (0)

/*---------------------------------------------------------------------------*/
/* MOCK VFS AND PACKAGE RESOURCE BACKEND                                     */
/*---------------------------------------------------------------------------*/

typedef struct {
    int    used;
    int    writing;
    char   path[80];
    char   data[4096];
    size_t len;
    size_t off;
} mock_fd_t;

static mock_fd_t fds[8];

static int  mock_open_dengue = 1;
static int  mock_open_weather = 1;
static int  mock_open_stocks = 0;
static int  mock_open_web = 0;
static int  mock_open_news = 0;
static int  mock_open_radio = 0;
static char mock_countries[64] = "";        /* empty: the radio has not read its settings */
static int  mock_countries_reads = 0, mock_countries_writes = 0, mock_countries_refuse = 0;
static int  mock_open_clock = 1;
static int  mock_open_wclk = 0;
static int  mock_auto_snap = 0;
static int  mock_snap_on_enter = 1;
static int  mock_snap_on_release = 1;
static int  refuse_placement;
static char mock_web_url[224] = "https://example.com/";
static int  mock_web_refresh_min = 0;
static int  mock_web_reload_count = 0;
static int  mock_web_launch_count = 0;
static char mock_news_url[224] = "https://www.channelnewsasia.com/api/v1/rss-outbound-feed?_format=xml&category=10416";
static char mock_news_source[32] = "CNA Singapore";
static int  mock_news_refresh_min = 15;
static int  mock_news_large = 0;
static int  mock_news_open_news = 0;
static int  mock_news_open_news_writes = 0;
static int  mock_news_reload_count = 0;
static int  mock_news_launch_count = 0;
static char mock_dengue_postal[16] = "119077";
static char mock_dengue_sync_postal[16] = "119077";
#if !SURFACE_EXTERNAL_WIDGETS
static char mock_dengue_area[32] = "Queenstown";
#endif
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

/* Mock external .tsp packages discovered via /surface/launch. */
static int  mock_pkg_dengue_open = 0;
static int  mock_pkg_pomo_open = 1;
/* Serve a launch list of 21 programs and 24 widget packages, the number
 * the package catalog holds. */
static int  mock_full_catalog = 0;
static char mock_last_launch[64];
static int  mock_launch_calls;
static int  mock_close_calls;
static char mock_dengue_store[256] = "postal=119077\ncases_now=48\n";

static const char mock_dengue_prefs[] =
    "title=Dengue (SG)\n"
    "icon=app_sensors\n"
    "desc=Nearest SG cluster & weekly cases\n"
    "file=/data/ts/dengue\n"
    "group=Singapore Postal Code\n"
    "key=postal\n"
    "label=Postal:\n"
    "default=119077\n"
    "pattern=digits6\n"
    "hint=Enter a 6-digit Singapore postal code\n";

static const char mock_pomo_prefs[] =
    "title=Pomodoro\n"
    "icon=app_clock\n"
    "desc=Focus & break interval timer\n";

int surface_package_resource_read(const char *id, const char *name,
                                  void *out, size_t capacity, size_t *size)
{
    const char *src = NULL;
    size_t len;

    if (id == NULL || name == NULL || strcmp(name, "widget.prefs") != 0) {
        return -1;
    }
    if (strcmp(id, "org.tikuos.widget.dengue") == 0) src = mock_dengue_prefs;
    else if (strcmp(id, "org.tikuos.widget.pomodoro") == 0) src = mock_pomo_prefs;
    else return -1;

    len = strlen(src);
    if (size) *size = len;
    if (out != NULL && capacity > 0u) {
        size_t take = len < capacity ? len : capacity;
        memcpy(out, src, take);
    }
    return 0;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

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
        if (strcmp(path, "/surface/launch") == 0 && mock_full_catalog) {
            size_t pos = (size_t)snprintf(d, cap, "weather\twidgets\tWeather\n");
            for (int i = 0; i < 20; i++) {
                pos += (size_t)snprintf(d + pos, cap - pos,
                                        "org.tikuos.app.program%02d\tutilities\t"
                                        "Utility Program Number %02d\n", i, i);
            }
            for (int i = 0; i < 24; i++) {
                pos += (size_t)snprintf(d + pos, cap - pos,
                                        "org.tikuos.widget.pack%02d\twidgets\t"
                                        "Pack %02d\n", i, i);
            }
        } else if (strcmp(path, "/surface/launch") == 0) {
#if SURFACE_EXTERNAL_WIDGETS
            snprintf(d, cap,
                     "weather\twidgets\tWeather\n"
                     "org.tikuos.widget.dengue\twidgets\tDengue (Singapore)\n"
                     "org.tikuos.widget.pomodoro\twidgets\tPomodoro\n"
                     "org.tikuos.edit\tutilities\tEditor\n");
#else
            snprintf(d, cap, "weather\twidgets\tWeather\n");
#endif
        } else if (strcmp(path, "/surface/windows/list") == 0) {
            size_t pos = 0u;
            if (mock_pkg_dengue_open) {
                pos += (size_t)snprintf(d + pos, cap - pos,
                                        "42\t1\t0\t100,80,296,282\t0\t1\tDengue (SG)\n");
            }
            if (mock_pkg_pomo_open) {
                pos += (size_t)snprintf(d + pos, cap - pos,
                                        "43\t0\t0\t420,80,256,240\t0\t1\tPomodoro\n");
            }
            (void)pos;
        } else if (strcmp(path, "/data/ts/dengue") == 0) {
            snprintf(d, cap, "%s", mock_dengue_store);
        } else if (strcmp(path, "/surface/widgets/dengue/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_dengue);
        } else if (strcmp(path, "/surface/widgets/weather/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_weather);
        } else if (strcmp(path, "/surface/widgets/stocks/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_stocks);
        } else if (strcmp(path, "/surface/widgets/web/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_web);
        } else if (strcmp(path, "/surface/widgets/web/url") == 0) {
            snprintf(d, cap, "%s\n", mock_web_url);
        } else if (strcmp(path, "/surface/widgets/web/refresh_min") == 0) {
            snprintf(d, cap, "%d\n", mock_web_refresh_min);
        } else if (strcmp(path, "/surface/widgets/news/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_news);
        } else if (strcmp(path, "/surface/widgets/radio/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_radio);
        } else if (strcmp(path, "/surface/widgets/radio/countries") == 0) {
            mock_countries_reads++;
            if (!mock_countries[0]) return -1;
            snprintf(d, cap, "%s\n", mock_countries);
        } else if (strcmp(path, "/surface/widgets/news/url") == 0) {
            snprintf(d, cap, "%s\n", mock_news_url);
        } else if (strcmp(path, "/surface/widgets/news/source") == 0) {
            snprintf(d, cap, "%s\n", mock_news_source);
        } else if (strcmp(path, "/surface/widgets/news/refresh_min") == 0) {
            snprintf(d, cap, "%d\n", mock_news_refresh_min);
        } else if (strcmp(path, "/surface/widgets/news/large") == 0) {
            snprintf(d, cap, "%d\n", mock_news_large);
        } else if (strcmp(path, "/surface/widgets/news/open_news") == 0) {
            snprintf(d, cap, "%d\n", mock_news_open_news);
        } else if (strcmp(path, "/surface/widgets/clock/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_clock);
        } else if (strcmp(path, "/surface/widgets/worldclock/open") == 0) {
            snprintf(d, cap, "%d\n", mock_open_wclk);
        } else if (strstr(path, "/open") != NULL) {
            snprintf(d, cap, "0\n");
        } else if (strcmp(path, "/surface/widgets/dengue/postal") == 0) {
            snprintf(d, cap, "%s\n", mock_dengue_postal);
        } else if (strcmp(path, "/surface/sync/dengue/postal") == 0) {
            snprintf(d, cap, "%s\n", mock_dengue_sync_postal);
        } else if (strcmp(path, "/surface/sync/dengue/effective_mode") == 0) {
            snprintf(d, cap, "internet\n");
        } else if (strcmp(path, "/surface/sync/weather/location") == 0) {
            snprintf(d, cap, "%s\n", mock_weather_loc);
        } else if (strcmp(path, "/surface/widgets/weather/unit") == 0) {
            snprintf(d, cap, "%s\n", mock_weather_unit);
        } else if (strcmp(path, "/surface/widgets/weather/hourly_open") == 0) {
            snprintf(d, cap, "%d\n", mock_weather_hourly);
        } else if (strcmp(path, "/surface/sync/weather/effective_mode") == 0) {
            snprintf(d, cap, "internet\n");
        } else if (strcmp(path, "/surface/sync/stocks/symbols") == 0) {
            snprintf(d, cap, "%s\n", mock_stocks_syms);
        } else if (strcmp(path, "/surface/widgets/stocks/mode") == 0) {
            snprintf(d, cap, "%s\n", mock_stocks_mode);
        } else if (strcmp(path, "/surface/widgets/stocks/expanded") == 0) {
            snprintf(d, cap, "%d\n", mock_stocks_exp);
        } else if (strcmp(path, "/surface/sync/stocks/effective_mode") == 0) {
            snprintf(d, cap, "internet\n");
        } else if (strcmp(path, "/surface/widgets/clock/mode") == 0) {
            snprintf(d, cap, "%s\n", mock_clock_mode);
        } else if (strcmp(path, "/surface/widgets/clock/seconds") == 0) {
            snprintf(d, cap, "%d\n", mock_clock_sec);
        } else if (strcmp(path, "/surface/widgets/snap_on_release") == 0) {
            snprintf(d, cap, "%d\n", mock_snap_on_release);
        } else if (strcmp(path, "/surface/widgets/auto_snap") == 0) {
            snprintf(d, cap, "%d\n", mock_auto_snap);
        } else if (strcmp(path, "/surface/widgets/snap_on_enter") == 0) {
            snprintf(d, cap, "%d\n", mock_snap_on_enter);
        } else if (strcmp(path, "/surface/widgets/worldclock/format") == 0) {
            snprintf(d, cap, "%s\n", mock_wclk_fmt);
        } else if (strcmp(path, "/surface/widgets/worldclock/cities") == 0) {
            snprintf(d, cap, "%s\n", mock_wclk_cities);
        } else {
            snprintf(d, cap, "ready\n");
        }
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

ssize_t tiku_posix_write(int fd, const void *buf, size_t count)
{
    int slot = fd - 10;
    char val[256];
    size_t n;

    if (slot < 0 || slot >= 8 || !fds[slot].used || !fds[slot].writing) {
        errno = EBADF;
        return -1;
    }
    n = count < sizeof val - 1u ? count : sizeof val - 1u;
    memcpy(val, buf, n);
    val[n] = '\0';

    const char *p = fds[slot].path;
    if (strcmp(p, "/surface/launch") == 0) {
        copy_str(mock_last_launch, sizeof mock_last_launch, val);
        mock_launch_calls++;
        if (strcmp(val, "org.tikuos.widget.dengue") == 0) mock_pkg_dengue_open = 1;
        else if (strcmp(val, "org.tikuos.widget.pomodoro") == 0) mock_pkg_pomo_open = 1;
    } else if (strcmp(p, "/surface/windows/42/close") == 0) {
        mock_pkg_dengue_open = 0;
        mock_close_calls++;
    } else if (strcmp(p, "/surface/windows/43/close") == 0) {
        mock_pkg_pomo_open = 0;
        mock_close_calls++;
    } else if (strcmp(p, "/data/ts/dengue") == 0) {
        copy_str(mock_dengue_store, sizeof mock_dengue_store, val);
    } else if (strcmp(p, "/surface/widgets/auto_snap") == 0) {
        if (refuse_placement) return -1;
        mock_auto_snap = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/snap_on_release") == 0) {
        if (refuse_placement) return -1;
        mock_snap_on_release = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/snap_on_enter") == 0) {
        if (refuse_placement) return -1;
        mock_snap_on_enter = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/dengue/open") == 0) {
        mock_open_dengue = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/weather/open") == 0) {
        mock_open_weather = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/stocks/open") == 0) {
        mock_open_stocks = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/web/open") == 0) {
        mock_open_web = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/web/url") == 0) {
        copy_str(mock_web_url, sizeof mock_web_url, val);
    } else if (strcmp(p, "/surface/widgets/web/refresh_min") == 0) {
        mock_web_refresh_min = atoi(val);
    } else if (strcmp(p, "/surface/widgets/web/reload") == 0) {
        mock_web_reload_count++;
    } else if (strcmp(p, "/surface/widgets/web/launch") == 0) {
        mock_web_launch_count++;
    } else if (strcmp(p, "/surface/widgets/news/open") == 0) {
        mock_open_news = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/radio/open") == 0) {
        mock_open_radio = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/radio/countries") == 0) {
        char *flag = strstr(mock_countries, val);

        /* "India=0" finds no country that is at 0 already, and changes the other. */
        if (mock_countries_refuse || flag != NULL) return -1;
        CHECK(strchr(val, '=') != NULL);
        {
            char name[32];
            size_t n = strcspn(val, "=") + 1u;

            snprintf(name, sizeof name, "%.*s", (int)n, val);
            flag = strstr(mock_countries, name);
            CHECK(flag != NULL);
            if (flag != NULL) flag[n] = val[n];
        }
        mock_countries_writes++;
    } else if (strcmp(p, "/surface/widgets/news/url") == 0) {
        copy_str(mock_news_url, sizeof mock_news_url, val);
    } else if (strcmp(p, "/surface/widgets/news/source") == 0) {
        int si = atoi(val);
        if (si == 2) {
            copy_str(mock_news_source, sizeof mock_news_source, "BBC World");
            copy_str(mock_news_url, sizeof mock_news_url, "https://feeds.bbci.co.uk/news/world/rss.xml");
        } else if (si == 4) {
            copy_str(mock_news_source, sizeof mock_news_source, "The Guardian");
            copy_str(mock_news_url, sizeof mock_news_url, "https://www.theguardian.com/world/rss");
        } else {
            copy_str(mock_news_source, sizeof mock_news_source, "CNA Singapore");
        }
    } else if (strcmp(p, "/surface/widgets/news/refresh_min") == 0) {
        mock_news_refresh_min = atoi(val);
    } else if (strcmp(p, "/surface/widgets/news/large") == 0) {
        mock_news_large = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/news/open_news") == 0) {
        mock_news_open_news = (val[0] == '1');
        mock_news_open_news_writes++;
    } else if (strcmp(p, "/surface/widgets/news/reload") == 0) {
        mock_news_reload_count++;
    } else if (strcmp(p, "/surface/widgets/news/launch") == 0) {
        mock_news_launch_count++;
    } else if (strcmp(p, "/surface/widgets/clock/open") == 0) {
        mock_open_clock = (val[0] == '1');
    } else if (strcmp(p, "/surface/widgets/worldclock/open") == 0) {
        mock_open_wclk = (val[0] == '1');
#if !SURFACE_EXTERNAL_WIDGETS
    } else if (strcmp(p, "/surface/widgets/dengue/postal") == 0) {
        char norm[8];
        if (!surface_dengue_valid_postal(val, n, norm)) return -1;
        copy_str(mock_dengue_postal, sizeof mock_dengue_postal, norm);
        (void)surface_dengue_sector_lookup(norm, NULL, NULL, mock_dengue_area,
                                           sizeof mock_dengue_area);
    } else if (strcmp(p, "/surface/sync/dengue/postal") == 0) {
        char norm[8];
        if (!surface_dengue_valid_postal(val, n, norm)) return -1;
        copy_str(mock_dengue_sync_postal, sizeof mock_dengue_sync_postal, norm);
#endif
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

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    host_ctx_t hc;
    tiku_app_services_t svcs;
    void *state = NULL;
    const char *preview_dir = (argc == 3 && strcmp(argv[1], "--preview") == 0)
                                  ? argv[2] : NULL;
    int main_y = 144, list_y = main_y + 2;
    int gx = 226, gy = main_y + 56, gw = 350;
    int apply_cx = gx + gw - 76 + 33;
    int apply_cy = gy + 22 + 13;

    memset(&hc, 0, sizeof hc);
    memset(&svcs, 0, sizeof svcs);
    svcs.ctx = &hc;
    svcs.open_drawn = h_open_drawn;
    svcs.redraw = h_redraw;
    svcs.sizeable = h_sizeable;

    CHECK(surface_widgets_prefs_app.start(&state, &svcs) == 0);
    CHECK(state != NULL && hc.px != NULL);

#if !SURFACE_EXTERNAL_WIDGETS
    /* Built-in mode: row 0=Dengue, 1=Weather, 2=Stocks, 3=Web, 4=Clock, 5=WorldClock. */
    int field_cx = gx + 64 + 100;
    int field_cy = gy + 22 + 13;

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
    }

    click(state, field_cx, field_cy);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 8; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "740123");
    click(state, apply_cx, apply_cy);
    CHECK(strcmp(mock_dengue_postal, "560609") == 0);
    CHECK(text_focus_active == 1);
    click(state, gx + 100, gy + 160);
    CHECK(text_focus_active == 0);

    click(state, field_cx, field_cy);
    for (int i = 0; i < 8; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "560609");
    key_down(state, TIKU_KEY_RETURN);
    CHECK(text_focus_active == 0);

    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_dengue == 0);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_dengue == 1);

    click(state, 50, list_y + 24 + 12);
    click(state, 226 + 74 + 200, gy + 56 + 12);
    CHECK(strcmp(mock_weather_unit, "F") == 0);
    click(state, 226 + 74 + 200, gy + 88 + 12);
    CHECK(mock_weather_hourly == 1);

    click(state, 50, list_y + 2 * 24 + 12);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_stocks == 1);
    click(state, 226 + 74 + 200, gy + 56 + 12);
    CHECK(strcmp(mock_stocks_mode, "pts") == 0);
    click(state, 226 + 74 + 200, gy + 88 + 12);
    CHECK(mock_stocks_exp == 1);

    key_down(state, TIKU_KEY_DOWN);
    click(state, gx + 68 + 80, gy + 22 + 13);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 32; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "text.npr.org");
    click(state, apply_cx, apply_cy);
    CHECK(text_focus_active == 0);
    CHECK(strcmp(mock_web_url, "https://text.npr.org/") == 0);
    click(state, gx + 68 + 130, gy + 58 + 12);
    CHECK(mock_web_refresh_min == 5);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_web == 1);
    click(state, gx + 10 + 48, gy + 98 + 13);
    CHECK(mock_web_reload_count == 1);
    click(state, gx + 114 + 55, gy + 98 + 13);
    CHECK(mock_web_launch_count == 1);

    /* Next row: News widget (source preset, large view, refresh interval,
     * what a headline's tap does, toggle, reload, launch). */
    key_down(state, TIKU_KEY_DOWN);
    click(state, gx + 68 + 130, gy + 50 + 12);
    CHECK(strcmp(mock_news_source, "BBC World") == 0);
    click(state, gx + 68 + 200, gy + 77 + 12);
    CHECK(mock_news_large == 1);
    click(state, gx + 68 + 230, gy + 104 + 12);
    CHECK(mock_news_refresh_min == 30);
    CHECK(mock_news_open_news == 0 && mock_news_open_news_writes == 0);
    {
        /* The option in force is the one drawn chosen, in the colour of
         * the chosen size above it. */
        tiku_rgb_t chosen;

        h_redraw(&hc, 1u);
        chosen = tiku_peek(&hc.surf, gx + 68 + 262, gy + 77 + 4);
        CHECK(tiku_peek(&hc.surf, gx + 68 + 6, gy + 131 + 4) == chosen);
        CHECK(tiku_peek(&hc.surf, gx + 68 + 262, gy + 131 + 4) != chosen);
        click(state, gx + 68 + 200, gy + 131 + 12);
        CHECK(mock_news_open_news == 1 && mock_news_open_news_writes == 1);
        h_redraw(&hc, 1u);
        CHECK(tiku_peek(&hc.surf, gx + 68 + 6, gy + 131 + 4) != chosen);
        CHECK(tiku_peek(&hc.surf, gx + 68 + 262, gy + 131 + 4) == chosen);
        click(state, gx + 68 + 40, gy + 131 + 12);
        CHECK(mock_news_open_news == 0 && mock_news_open_news_writes == 2);
    }
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_news == 1);
    click(state, gx + 10 + 48, gy + 162 + 13);
    CHECK(mock_news_reload_count == 1);
    click(state, gx + 114 + 60, gy + 162 + 13);
    CHECK(mock_news_launch_count == 1);

    if (preview_dir) {
        char p[256];
        snprintf(p, sizeof p, "%s/widgets_prefs_news_light.ppm", preview_dir);
        save_ppm(&hc.surf, p);
    }

    key_down(state, TIKU_KEY_DOWN);
    click(state, 226 + 82 + 200, gy + 24 + 12);
    CHECK(strcmp(mock_clock_mode, "analog") == 0);
    click(state, 226 + 82 + 40, gy + 58 + 12);
    CHECK(mock_clock_sec == 0);

    key_down(state, TIKU_KEY_DOWN);
    click(state, 226 + 68 + 130, gy + 22 + 12);
    CHECK(strcmp(mock_wclk_fmt, "12h") == 0);

    {
        tiku_event_t wev = { .type = TIKU_EVENT_WHEEL, .x = 80, .y = 160, .dy = 1 };
        surface_widgets_prefs_app.event(state, &wev);
    }
    for (int i = 0; i < 12; i++) key_down(state, TIKU_KEY_DOWN);
#else
    /* External widget package mode:
     * Rows 0..7 = Weather, Stocks, Web Page, News, Radio, Clock, Calendar, Sticky Notes.
     * Rows 8..9 = dynamically discovered .tsp packages (Dengue, Pomodoro). */

    /* Row 0: Weather. */
    click(state, 226 + 74 + 200, gy + 56 + 12);
    CHECK(strcmp(mock_weather_unit, "F") == 0);

    /* Row 2: Web Page. */
    click(state, 50, list_y + 2 * 24 + 12);
    click(state, gx + 68 + 80, gy + 22 + 13);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 32; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "text.npr.org");
    click(state, apply_cx, apply_cy);
    CHECK(text_focus_active == 0);
    CHECK(strcmp(mock_web_url, "https://text.npr.org/") == 0);

    /* Row 3: News widget. */
    click(state, 50, list_y + 3 * 24 + 12);
    click(state, gx + 68 + 130, gy + 50 + 12);
    CHECK(strcmp(mock_news_source, "BBC World") == 0);
    click(state, gx + 68 + 200, gy + 77 + 12);
    CHECK(mock_news_large == 1);
    CHECK(mock_news_open_news == 0 && mock_news_open_news_writes == 0);
    click(state, gx + 68 + 200, gy + 131 + 12);
    CHECK(mock_news_open_news == 1 && mock_news_open_news_writes == 1);
    click(state, gx + 68 + 40, gy + 131 + 12);
    CHECK(mock_news_open_news == 0 && mock_news_open_news_writes == 2);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_news == 1);

    /* Row 4: Radio, with a switch for each country once its settings are read. */
    CHECK(mock_countries_reads == 0);
    click(state, 50, list_y + 4 * 24 + 12);
    CHECK(mock_countries_reads > 0);
    click(state, 500, gy + 14 + 2 * 27 + 13);
    CHECK(mock_countries_writes == 0);
    snprintf(mock_countries, sizeof mock_countries, "Singapore=1 Sweden=1 India=1 World=0");
    surface_widgets_prefs_app.tick(state, 10000000);
    click(state, 500, gy + 14 + 2 * 27 + 13);
    CHECK(strcmp(mock_countries, "Singapore=1 Sweden=1 India=0 World=0") == 0);
    click(state, 300, gy + 14 + 3 * 27 + 13);
    CHECK(strcmp(mock_countries, "Singapore=1 Sweden=1 India=0 World=1") == 0);
    click(state, 300, gy + 14 + 13);
    CHECK(strcmp(mock_countries, "Singapore=0 Sweden=1 India=0 World=1") == 0);
    click(state, 300, gy + 14 + 13);
    click(state, 500, gy + 14 + 2 * 27 + 13);
    CHECK(strcmp(mock_countries, "Singapore=1 Sweden=1 India=1 World=1") == 0 && mock_countries_writes == 5);
    click(state, 300, gy + 14 + 4 * 27 + 13);      /* below the last */
    mock_countries_refuse = 1;
    click(state, 300, gy + 14 + 13);
    mock_countries_refuse = 0;
    click(state, 300, gy + 14 + 13);               /* a refused write left the switch on */
    CHECK(strcmp(mock_countries, "Singapore=0 Sweden=1 India=1 World=1") == 0 && mock_countries_writes == 6);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_radio == 1);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_open_radio == 0);

    /* Row 8: loadable Dengue (Singapore) .tsp package. */
    click(state, 50, list_y + 8 * 24 + 12);

    /* Toggle Show ON -> writes org.tikuos.widget.dengue to /surface/launch. */
    CHECK(mock_pkg_dengue_open == 0);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_pkg_dengue_open == 1);
    CHECK(mock_launch_calls == 1);
    CHECK(strcmp(mock_last_launch, "org.tikuos.widget.dengue") == 0);

    /* Generic widget.prefs field: reject non-6-digit input, then save 238801. */
    click(state, gx + 68 + 80, gy + 22 + 13);
    CHECK(text_focus_active == 1);
    for (int i = 0; i < 12; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "123");
    click(state, apply_cx, apply_cy);
    CHECK(strstr(mock_dengue_store, "postal=119077") != NULL);

    for (int i = 0; i < 12; i++) key_down(state, TIKU_KEY_BACKSPACE);
    type_str(state, "238801");
    click(state, apply_cx, apply_cy);
    CHECK(text_focus_active == 0);
    CHECK(strstr(mock_dengue_store, "postal=238801") != NULL);
    /* Preserves other keys stored in /data/ts/dengue. */
    CHECK(strstr(mock_dengue_store, "cases_now=48") != NULL);

    if (preview_dir) {
        char p[256];
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_ext_dengue_light.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(tiku_theme_dark());
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_ext_dengue_dark.ppm", preview_dir);
        save_ppm(&hc.surf, p);
        tiku_theme_set(NULL);
        h_redraw(&hc, 1u);
    }

    /* Toggle Show OFF -> closes window 42 via /surface/windows/42/close. */
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_pkg_dengue_open == 0);
    CHECK(mock_close_calls == 1);

    /* Row 9: loadable Pomodoro .tsp package (no cfg field, currently open=43). */
    key_down(state, TIKU_KEY_DOWN);
    CHECK(mock_pkg_pomo_open == 1);
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(mock_pkg_pomo_open == 0);
    CHECK(mock_close_calls == 2);
#endif

    /* Placement remains available with any built-in or package selected:
     * three rows, each a switch over its whole width. */
#define PLACED(release, arrange, enter) \
    (mock_snap_on_release == (release) && mock_auto_snap == (arrange) && \
     mock_snap_on_enter == (enter))
    CHECK(PLACED(1, 0, 1));
    click(state, 560, 67);
    CHECK(PLACED(0, 0, 1));
    click(state, 40, 94);
    CHECK(PLACED(0, 1, 1));
    click(state, 40, 67);
    CHECK(PLACED(1, 1, 1));
    click(state, 40, 121);
    CHECK(PLACED(1, 1, 0));
    click(state, 560, 121);
    CHECK(PLACED(1, 1, 1));
    /* The rows meet at 81 and 108. */
    click(state, 300, 80);
    CHECK(PLACED(0, 1, 1));
    click(state, 300, 81);
    CHECK(PLACED(0, 0, 1));
    click(state, 300, 107);
    CHECK(PLACED(0, 1, 1));
    click(state, 300, 108);
    CHECK(PLACED(0, 1, 0));
    click(state, 300, 134);
    CHECK(PLACED(0, 1, 1));
    click(state, 300, 67);
    CHECK(PLACED(1, 1, 1));
    refuse_placement = 1;
    click(state, 560, 94);
    click(state, 560, 67);
    click(state, 560, 121);
    CHECK(PLACED(1, 1, 1));
    refuse_placement = 0;
    click(state, 560, 94);
    CHECK(PLACED(1, 0, 1));

    /* Each row is drawn with its switch: an off switch and an on switch
     * differ in the row whose value changed and in no other. */
    {
        static tiku_rgb_t before[596 * 440];
        int rows_changed[3] = {0, 0, 0}, elsewhere = 0;

        h_redraw(&hc, 1u);
        memcpy(before, hc.px, sizeof before);
        click(state, 560, 121);
        CHECK(PLACED(1, 0, 0));
        h_redraw(&hc, 1u);
        for (int y = 0; y < 440; y++) {
            for (int x = 0; x < 596; x++) {
                if (before[y * 596 + x] == hc.px[y * 596 + x]) continue;
                if (y >= 54 && y < 135) rows_changed[(y - 54) / 27]++;
                else if (y < 400) elsewhere++;
            }
        }
        CHECK(rows_changed[2] > 0 && rows_changed[0] == 0 && rows_changed[1] == 0);
        CHECK(elsewhere == 0);
        click(state, 560, 121);
        CHECK(PLACED(1, 0, 1));
    }
    if (preview_dir) {
        char p[256];
        h_redraw(&hc, 1u);
        snprintf(p, sizeof p, "%s/widgets_prefs_placement_%d.ppm",
                 preview_dir, SURFACE_EXTERNAL_WIDGETS);
        save_ppm(&hc.surf, p);
    }

    /* In a short window the placement controls share the top row. */
    hc.surf.h = 340;
    tiku_clip_reset(&hc.surf);
    tiku_event_t resize = {.type = TIKU_EVENT_RESIZE, .width = hc.surf.w, .height = hc.surf.h};
    surface_widgets_prefs_app.event(state, &resize);
    click(state, 40, 22);
    CHECK(PLACED(0, 0, 1));
    click(state, 300, 22);
    CHECK(PLACED(0, 1, 1));
    click(state, 560, 22);
    CHECK(PLACED(0, 1, 0));
    /* The thirds meet at 202 and 394. */
    click(state, 201, 22);
    CHECK(PLACED(1, 1, 0));
    click(state, 202, 22);
    CHECK(PLACED(1, 0, 0));
    click(state, 393, 22);
    CHECK(PLACED(1, 1, 0));
    click(state, 394, 22);
    CHECK(PLACED(1, 1, 1));
#undef PLACED
    h_redraw(&hc, 1u);
    if (preview_dir) {
        char p[256];
        snprintf(p, sizeof p, "%s/widgets_prefs_compact_%d.ppm",
                 preview_dir, SURFACE_EXTERNAL_WIDGETS);
        save_ppm(&hc.surf, p);
    }

    surface_widgets_prefs_app.stop(state);
    free(hc.px);

    /* With every package slot holding a widget, the last package is listed
     * after the built-in widgets and can be shown from its row. */
    mock_full_catalog = 1;
    memset(&hc, 0, sizeof hc);
    state = NULL;
    CHECK(surface_widgets_prefs_app.start(&state, &svcs) == 0);
    for (int i = 0; i < 64; i++) key_down(state, TIKU_KEY_DOWN);
    mock_last_launch[0] = '\0';
    click(state, 216 + 370 - 30, main_y + 24);
    CHECK(strcmp(mock_last_launch, "org.tikuos.widget.pack23") == 0);
    surface_widgets_prefs_app.stop(state);
    free(hc.px);
    mock_full_catalog = 0;

    printf("widgets_preferences (ext=%d): %d checks, %d failed\n",
           SURFACE_EXTERNAL_WIDGETS, checks, fails);
    return fails ? 1 : 0;
}
