/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_notes_widgets.c - Notes and widget tests
 *
 * Runs Sticky Notes and the floating desktop widgets against host window
 * services.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "notes.h"
#include "widgets.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_msg.h"
#include "tiku_remote.h"
#include "tiku_trk_builtin.h"
#include "tiku_ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    tiku_workspace_t *ws;
    tiku_window_t *win[16];
    uint32_t id[16];
    void (*draw[16])(void *app, uint32_t id, tiku_surface_t *s);
    void *draw_app[16];
    int placed_note[16];
    int text_focus_count;
    int menu_updates;
    int pick_calls;
    void (*pick_cb)(void *ctx, const char *path);
    void *pick_ctx;
    uint32_t next_id;
    char clip[512];
} host_stub_t;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static host_stub_t host;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Workspace draw bridge invoking the app's open_drawn() callback. */
static void host_draw_bridge(tiku_window_t *w, tiku_surface_t *s, tiku_rect_t r,
                             void *ctx)
{
    int slot = (int)(intptr_t)ctx;
    tiku_surface_t view;

    (void)w;
    if (slot < 0 || slot >= 16 || !host.draw[slot]) return;
    if (tiku_surface_view(&view, s, r) == 0) {
        host.draw[slot](host.draw_app[slot], host.id[slot], &view);
    }
}

/** @brief Look up stub slot by window id. */
static int host_slot(uint32_t id)
{
    for (int i = 0; i < 16; i++) {
        if (host.id[i] == id && host.win[i]) return i;
    }
    return -1;
}

static uint32_t svc_open_drawn(void *ctx, const char *title, int w, int h,
                               void (*draw)(void *, uint32_t, tiku_surface_t *),
                               void *app)
{
    (void)ctx;
    for (int i = 0; i < 16; i++) {
        if (!host.win[i]) {
            tiku_rect_t frame = {
                18 + (i % 2) * (w + 18),
                18 + (i / 2) * (h + 26),
                w + 2 * TIKU_WINDOW_BORDER,
                h + tiku_window_tab_h() + 2 * TIKU_WINDOW_BORDER
            };

            host.id[i] = ++host.next_id;
            host.draw[i] = draw;
            host.draw_app[i] = app;
            host.win[i] = tiku_workspace_open(host.ws, title, frame,
                                              host_draw_bridge,
                                              (void *)(intptr_t)i,
                                              (void *)(intptr_t)i);
            assert(host.win[i] != NULL);
            return host.id[i];
        }
    }
    return 0u;
}

static void svc_redraw(void *ctx, uint32_t id)
{
    int slot = host_slot(id);

    (void)ctx;
    if (slot >= 0) tiku_workspace_cache_forget(host.ws, host.win[slot]);
}

static void svc_close(void *ctx, uint32_t id)
{
    int slot = host_slot(id);

    (void)ctx;
    if (slot >= 0) {
        tiku_workspace_close(host.ws, host.win[slot]);
        host.win[slot] = NULL;
        host.id[slot] = 0u;
        host.draw[slot] = NULL;
    }
}

static int svc_place(void *ctx, uint32_t id, int role)
{
    int slot = host_slot(id);

    (void)ctx;
    if (slot < 0) return -1;
    if (role == TIKU_APP_PLACE_NOTE) {
        host.placed_note[slot] = 1;
        tiku_window_set_tab_auto_hide(host.win[slot], 1);
    }
    return 0;
}

static int svc_sizeable(void *ctx, uint32_t id)
{
    int slot = host_slot(id);

    (void)ctx;
    if (slot < 0) return -1;
    tiku_window_set_size_controls(host.win[slot], 1, 1);
    return 0;
}

static int svc_configure(void *ctx, uint32_t id, const char *title,
                         int w, int h, int resizable, int zoomable)
{
    int slot = host_slot(id);

    (void)ctx;
    (void)w;
    (void)h;
    if (slot < 0) return -1;
    if (title) snprintf(host.win[slot]->title, sizeof host.win[slot]->title, "%s", title);
    tiku_window_set_size_controls(host.win[slot], resizable, zoomable);
    return 0;
}

static int svc_menus(void *ctx, uint32_t id, const tiku_menuset_t *menus)
{
    (void)ctx;
    (void)id;
    (void)menus;
    host.menu_updates++;
    return 0;
}

static int svc_clip_set(void *ctx, const char *text)
{
    (void)ctx;
    snprintf(host.clip, sizeof host.clip, "%s", text ? text : "");
    return 1;
}

static const char *svc_clip_text(void *ctx, unsigned *stamp)
{
    (void)ctx;
    if (stamp) *stamp = 1u;
    return host.clip;
}

static int svc_send_message(void *ctx, const tiku_msg_t *m)
{
    (void)ctx;
#ifdef TIKU_MSG_TEXT_FOCUS
    int32_t active = 0;

    if (tiku_msg_what(m) == TIKU_MSG_TEXT_FOCUS &&
        tiku_msg_find_int32(m, "active", 0, &active) && active) {
        host.text_focus_count++;
        return 1;
    }
#else
    (void)m;
#endif
    return 0;
}

void tiku_trk_builtin_damage(tiku_window_t *window, tiku_rect_t rect)
{
    (void)window;
    (void)rect;
}

int tiku_trk_builtin_shell_window_frame(uint32_t id, tiku_rect_t frame)
{
    (void)id;
    (void)frame;
    return 1;
}

void tiku_trk_builtin_pick_file(const char *start,
                                void (*picked)(void *ctx, const char *path),
                                void *ctx)
{
    (void)start;
    host.pick_calls++;
    host.pick_cb = picked;
    host.pick_ctx = ctx;
}

/** @brief Write a solid-colour 8x8 24-bit BMP at @p path for slideshow tests. */
static void write_bmp_8x8(const char *path, unsigned r, unsigned g, unsigned b)
{
    unsigned char hdr[54] = {
        'B', 'M', 246, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0,
        40, 0, 0, 0, 8, 0, 0, 0, 8, 0, 0, 0, 1, 0, 24, 0,
        0, 0, 0, 0, 192, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0
    };
    unsigned char px[3] = { (unsigned char)b, (unsigned char)g, (unsigned char)r };
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    assert(fwrite(hdr, 1u, sizeof hdr, f) == sizeof hdr);
    for (int i = 0; i < 64; i++) {
        assert(fwrite(px, 1u, 3u, f) == 3u);
    }
    assert(fclose(f) == 0);
}

/** @brief Write @p text to host file @p path for fixture setup. */
static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    assert(fwrite(text, 1u, strlen(text), f) == strlen(text));
    assert(fclose(f) == 0);
}

/** @brief Read entire file @p path into @p out. */
static size_t read_file_text(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    size_t n;

    if (!f) return 0u;
    n = fread(out, 1u, cap - 1u, f);
    fclose(f);
    out[n] = '\0';
    return n;
}

/** @brief Save surface pixels as P6 PPM for preview inspection. */
static void save_ppm(const tiku_surface_t *s, const char *path)
{
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
    for (int i = 0; i < s->w * s->h; i++) {
        uint32_t c = s->px[i];
        unsigned char rgb[3] = {
            (unsigned char)((c >> 16) & 0xffu),
            (unsigned char)((c >> 8) & 0xffu),
            (unsigned char)(c & 0xffu)
        };
        fwrite(rgb, 1u, 3u, f);
    }
    fclose(f);
}

/** @brief Send one left click to embedded app @p desc on window @p id. */
static void embed_click(const tiku_app_descriptor_t *desc, void *state,
                        uint32_t id, int x, int y, int64_t ts)
{
    tiku_event_t down = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                          .x = x, .y = y, .time_us = ts };
    tiku_event_t up = { .type = TIKU_EVENT_POINTER_UP, .button = 1u,
                        .x = x, .y = y, .time_us = ts + 10000 };

    (void)desc->event_in(state, id, &down);
    (void)desc->event_in(state, id, &up);
}

/** @brief Send one left click to a workspace widget window @p w. */
static void win_click(tiku_window_t *w, int x, int y)
{
    tiku_event_t down = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u, .x = x, .y = y };
    tiku_event_t up = { .type = TIKU_EVENT_POINTER_UP, .button = 1u, .x = x, .y = y };

    (void)w->event(w, &down, NULL);
    (void)w->event(w, &up, NULL);
}

/** @brief Drag workspace widget window @p w from (@p x0,@p y0) to (@p x1,@p y1). */
static void win_drag(tiku_window_t *w, int x0, int y0, int x1, int y1)
{
    tiku_event_t down = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u, .x = x0, .y = y0 };
    tiku_event_t move = { .type = TIKU_EVENT_POINTER_MOVE, .button = 1u, .x = x1, .y = y1 };
    tiku_event_t up = { .type = TIKU_EVENT_POINTER_UP, .button = 1u, .x = x1, .y = y1 };

    (void)w->event(w, &down, NULL);
    (void)w->event(w, &move, NULL);
    (void)w->event(w, &up, NULL);
}

/** @brief Send one key event to embedded app @p desc on window @p id. */
static void embed_key(const tiku_app_descriptor_t *desc, void *state,
                      uint32_t id, unsigned key, unsigned mods,
                      const char *text, int64_t ts)
{
    tiku_event_t ev = { .type = TIKU_EVENT_KEY_DOWN, .key = key,
                        .modifiers = mods, .time_us = ts };

    if (text) snprintf(ev.text, sizeof ev.text, "%s", text);
    (void)desc->event_in(state, id, &ev);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    char dir[] = "/tmp/surface-notes-XXXXXX";
    char sdir[] = "/tmp/surface-slides-XXXXXX";
    char n1[256], n2[256], n3[256], buf[512];
    char img_a[256], img_b[256];
    const char *wp = "/home/ambuj/tikuOS/temp/tikusurface/p4x-publication/desktop/assets/system/wallpapers";
    tiku_surface_t *surf;
    tiku_workspace_t *ws;
    tiku_app_services_t svc;
    void *state = NULL;
    void *state2 = NULL;
    int dirty = 0;
    tiku_window_t *clock_w, *cal_w, *slide_w, *weather_w, *stocks_w;

    assert(mkdtemp(dir) != NULL);
    assert(mkdtemp(sdir) != NULL);
    assert(setenv("TIKU_NOTES", dir, 1) == 0);
    snprintf(img_a, sizeof img_a, "%s/alpha.bmp", sdir);
    snprintf(img_b, sizeof img_b, "%s/beta.bmp", sdir);
    write_bmp_8x8(img_a, 0xd0u, 0x30u, 0x30u);
    write_bmp_8x8(img_b, 0x28u, 0x60u, 0xd8u);
    if (access("/home/ambuj/tikuOS/temp/tikusurface/p4x-publication/desktop/assets/system/wallpapers/dune.jpg",
               R_OK) == 0) {
        assert(setenv("TIKU_SLIDESHOW_DIR", wp, 1) == 0);
    } else {
        assert(setenv("TIKU_SLIDESHOW_DIR", sdir, 1) == 0);
    }
    snprintf(n1, sizeof n1, "%s/note-001.txt", dir);
    snprintf(n2, sizeof n2, "%s/note-002.txt", dir);
    snprintf(n3, sizeof n3, "%s/note-003.txt", dir);
    write_file(n1, "# tiku-note paper=Yellow important=0\n"
                   "Lab checklist\nCalibrate ADC channel 0\nFlash RA8P1 build\n");
    write_file(n2, "# tiku-note paper=Pink important=1\n"
                   "Release note\nTest Sticky Notes + widgets\n");

    surf = tiku_surface_new(800, 480, TIKU_C_BACKDROP);
    ws = tiku_workspace_new(surf);
    assert(surf && ws);
    memset(&host, 0, sizeof host);
    host.ws = ws;

    memset(&svc, 0, sizeof svc);
    svc.ctx = &host;
    svc.open_drawn = svc_open_drawn;
    svc.redraw = svc_redraw;
    svc.close = svc_close;
    svc.place = svc_place;
    svc.sizeable = svc_sizeable;
    svc.configure = svc_configure;
    svc.menus = svc_menus;
    svc.clip_set = svc_clip_set;
    svc.clip_text = svc_clip_text;
    svc.send_message = svc_send_message;

    /* Start Sticky Notes: restores note-001 and note-002 with NOTE placement. */
    assert(surface_notes_app.start(&state, &svc) == 0);
    assert(host.win[0] && host.win[1]);
    assert(host.placed_note[0] && host.placed_note[1]);
    assert(strcmp(host.win[0]->title, "Lab checklist") == 0);
    assert(strcmp(host.win[1]->title, "! Release note") == 0);
#ifdef TIKU_MSG_TEXT_FOCUS
    assert(host.text_focus_count >= 2);
#endif

    /* Open Clock, Calendar, Slideshow and Weather widgets beside the notes. */
    clock_w = surface_clock_widget_open(ws, (tiku_rect_t){ 0, 0, 800, 480 }, &dirty, NULL);
    cal_w = surface_calendar_widget_open(ws, (tiku_rect_t){ 0, 0, 800, 480 }, &dirty, NULL);
    slide_w = surface_slideshow_widget_open(ws, (tiku_rect_t){ 0, 0, 800, 480 }, &dirty, NULL);
    weather_w = surface_weather_widget_open(ws, (tiku_rect_t){ 0, 0, 800, 480 }, &dirty, NULL);
    assert(clock_w && clock_w->auto_hide_tab);
    assert(cal_w && cal_w->auto_hide_tab);
    assert(slide_w && slide_w->auto_hide_tab && slide_w->resizable);
    assert(weather_w && weather_w->auto_hide_tab && !weather_w->resizable);
    /* Place Calendar, Weather and Slideshow cleanly below the notes for previews. */
    cal_w->frame.x = 6;
    cal_w->frame.y = 232;
    weather_w->frame.x = 255;
    weather_w->frame.y = 224;
    slide_w->frame.x = 544;
    slide_w->frame.y = 248;
    surface_clock_widget_tick(1000000);
    surface_calendar_widget_tick(1000000);
    surface_slideshow_widget_tick(1000000);
    surface_weather_widget_tick(1000000);

    /* Deactivate widgets/notes so auto-hide tabs are verified visually on previews. */
    tiku_workspace_deactivate(ws, weather_w);
    tiku_workspace_draw(ws);

    if (argc >= 3 && strcmp(argv[1], "--preview") == 0) {
        char out[256];
        const tiku_theme_t *themes[3] = { NULL, tiku_theme_dark(), tiku_theme_mono() };
        const char *names[3] = { "light", "dark", "mono" };

        for (int t = 0; t < 3; t++) {
            tiku_theme_set(themes[t]);
            tiku_workspace_cache_forget(ws, NULL);
            tiku_workspace_draw(ws);
            snprintf(out, sizeof out, "%s/notes-widgets-%s.ppm", argv[2], names[t]);
            save_ppm(surf, out);
        }
        /* Also capture analog clock and expanded hourly weather in light/dark themes. */
        tiku_theme_set(NULL);
        tiku_rect_t cr = tiku_window_content(clock_w);
        win_click(clock_w, cr.x + 24, cr.y + cr.h - 14);
        tiku_workspace_cache_forget(ws, clock_w);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/notes-widgets-analog.ppm", argv[2]);
        save_ppm(surf, out);

        surface_weather_widget_set_hourly_open(1);
        weather_w->frame.y = 140;
        tiku_workspace_deactivate(ws, weather_w);
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/weather-hourly-light.ppm", argv[2]);
        save_ppm(surf, out);
        tiku_theme_set(tiku_theme_dark());
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/weather-hourly-dark.ppm", argv[2]);
        save_ppm(surf, out);
        tiku_theme_set(NULL);
        surface_weather_widget_set_hourly_open(0);
        weather_w->frame.y = 232;
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
    }

    /* Open Stock Market widget, render previews, drag, toggle pills, and test updates. */
    stocks_w = surface_stocks_widget_open(ws, (tiku_rect_t){ 0, 0, 800, 480 }, &dirty, NULL);
    assert(stocks_w && stocks_w->auto_hide_tab && !stocks_w->resizable);
    surface_stocks_widget_tick(1000000);
    if (argc >= 3 && strcmp(argv[1], "--preview") == 0) {
        char out[256];

        stocks_w->frame.x = 260;
        stocks_w->frame.y = 140;
        tiku_workspace_deactivate(ws, stocks_w);
        tiku_theme_set(NULL);
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/stocks-compact-light.ppm", argv[2]);
        save_ppm(surf, out);

        surface_stocks_widget_set_expanded(1);
        stocks_w->frame.y = 90;
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/stocks-expanded-light.ppm", argv[2]);
        save_ppm(surf, out);

        tiku_theme_set(tiku_theme_dark());
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/stocks-expanded-dark.ppm", argv[2]);
        save_ppm(surf, out);

        tiku_theme_set(tiku_theme_mono());
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
        snprintf(out, sizeof out, "%s/stocks-mono.ppm", argv[2]);
        save_ppm(surf, out);

        tiku_theme_set(NULL);
        surface_stocks_widget_set_expanded(0);
        tiku_workspace_cache_forget(ws, NULL);
        tiku_workspace_draw(ws);
    }

    {
        surface_stocks_status_t st;
        tiku_rect_t s0 = stocks_w->frame;
        tiku_rect_t sc = tiku_window_content(stocks_w);
        int compact_h = stocks_w->frame.h;

        surface_stocks_widget_status(&st);
        assert(st.open == 1 && st.expanded == 0 && st.show_points == 0);
        assert(st.index_count == 3 && st.watch_count == 6);
        assert(strcmp(st.title, "Markets") == 0);
        assert(strcmp(st.status, "VFS") == 0);
        assert(strstr(st.indices, "SPX:6052.8") != NULL);
        assert(strstr(st.watchlist, "NVDA:138.45") != NULL);

        /* Body drag moves the Stocks widget smoothly. */
        win_drag(stocks_w, sc.x + 120, sc.y + 120, sc.x + 95, sc.y + 140);
        assert(stocks_w->frame.x == s0.x - 25 && stocks_w->frame.y == s0.y + 20);

        /* Click More toggle pill to expand (6 rows) and collapse back (4 rows). */
        sc = tiku_window_content(stocks_w);
        win_click(stocks_w, sc.x + sc.w - 100, sc.y + 26);
        surface_stocks_widget_status(&st);
        assert(st.expanded == 1 && stocks_w->frame.h > compact_h);
        tiku_workspace_cache_forget(ws, stocks_w);
        tiku_workspace_draw(ws);
        sc = tiku_window_content(stocks_w);
        win_click(stocks_w, sc.x + sc.w - 100, sc.y + 26);
        surface_stocks_widget_status(&st);
        assert(st.expanded == 0 && stocks_w->frame.h == compact_h);

        /* Click %/Pts pill twice. */
        sc = tiku_window_content(stocks_w);
        win_click(stocks_w, sc.x + sc.w - 36, sc.y + 26);
        surface_stocks_widget_status(&st);
        assert(st.show_points == 1);
        tiku_workspace_cache_forget(ws, stocks_w);
        tiku_workspace_draw(ws);
        win_click(stocks_w, sc.x + sc.w - 36, sc.y + 26);
        surface_stocks_widget_status(&st);
        assert(st.show_points == 0);

        /* Setters, single-ticker upserts, index upsert, drop, and malformed rejections. */
        surface_stocks_widget_set_title("SG & US");
        surface_stocks_widget_set_title("Bad\nTitle");
        surface_stocks_widget_set_status("16:00");
        surface_stocks_widget_set_status("Bad\rStat");
        assert(surface_stocks_widget_set_indices("SPX:6100.2:+0.78% NDX:21650:+0.79 STI:3830.0:0.00") == 1);
        assert(surface_stocks_widget_set_indices("bad") == 0);
        assert(surface_stocks_widget_set_indices("A:1:+1 B:2:+2 C:3:+3 D:4:+4") == 0);
        assert(surface_stocks_widget_apply_quote("NVDA:145.00:+6.55:+4.73") == 1);
        assert(surface_stocks_widget_apply_quote("META:610.50:+8.10:+1.34") == 1);
        assert(surface_stocks_widget_apply_quote("index:STI:3845.5:+15.5:+0.40") == 1);
        assert(surface_stocks_widget_apply_quote("drop:TSLA") == 1);
        assert(surface_stocks_widget_apply_quote("drop:MISSING") == 0);
        assert(surface_stocks_widget_apply_quote("AAPL:bad:+1.0") == 0);
        surface_stocks_widget_set_expanded(1);
        surface_stocks_widget_status(&st);
        assert(strcmp(st.title, "SG & US") == 0);
        assert(strcmp(st.status, "16:00") == 0);
        assert(st.index_count == 3 && st.watch_count == 6);
        assert(strstr(st.indices, "STI:3845.5:+15.5:+0.40") != NULL);
        assert(strstr(st.watchlist, "NVDA:145.00:+6.55:+4.73") != NULL);
        assert(strstr(st.watchlist, "META:610.50:+8.10:+1.34") != NULL);
        assert(strstr(st.watchlist, "TSLA") == NULL);
        tiku_workspace_cache_forget(ws, stocks_w);
        tiku_workspace_draw(ws);

        /* Close Stocks before Slideshow pixel-peek test to avoid z-order overlap. */
        surface_stocks_widget_close();
        surface_stocks_widget_status(&st);
        assert(st.open == 0);
    }

    /* Drag Clock and Calendar by their body (outside titlebar). */
    {
        tiku_rect_t c0 = clock_w->frame;
        tiku_rect_t cc = tiku_window_content(clock_w);

        win_drag(clock_w, cc.x + cc.w / 2, cc.y + cc.h / 2,
                 cc.x + cc.w / 2 - 40, cc.y + cc.h / 2 + 25);
        assert(clock_w->frame.x == c0.x - 40 && clock_w->frame.y == c0.y + 25);

        tiku_rect_t k0 = cal_w->frame;
        tiku_rect_t kc = tiku_window_content(cal_w);

        win_drag(cal_w, kc.x + 80, kc.y + 90, kc.x + 115, kc.y + 70);
        assert(cal_w->frame.x == k0.x + 35 && cal_w->frame.y == k0.y - 20);

        tiku_rect_t s0 = slide_w->frame;
        tiku_rect_t sc = tiku_window_content(slide_w);

        win_drag(slide_w, sc.x + sc.w / 2, sc.y + 48,
                 sc.x + sc.w / 2 - 20, sc.y + 38);
        assert(slide_w->frame.x == s0.x - 20 && slide_w->frame.y == s0.y - 10);

        tiku_rect_t w0 = weather_w->frame;
        tiku_rect_t wc = tiku_window_content(weather_w);

        win_drag(weather_w, wc.x + 120, wc.y + 120,
                 wc.x + 150, wc.y + 105);
        assert(weather_w->frame.x == w0.x + 30 && weather_w->frame.y == w0.y - 15);
    }

    /* Exercise Weather defaults, unit toggle pill, all 8 conditions, and validation. */
    {
        surface_weather_status_t st;
        tiku_rect_t wc = tiku_window_content(weather_w);
        static const char *const cond_aliases[] = {
            "sunny", "scattered", "overcast",
            "drizzle", "light rain", "medium rain", "showers", "downpour",
            "thunderstorm", "sleet", "mist", "moon"
        };
        static const char *const cond_canon[] = {
            "clear", "partly_cloudy", "cloudy",
            "drizzle", "light_rain", "moderate_rain", "rain", "heavy_rain",
            "storm", "snow", "fog", "night"
        };

        surface_weather_widget_status(&st);
        assert(st.open == 1);
        assert(strcmp(st.city, "Singapore") == 0);
        assert(st.temp_c == 30 && st.feels_c == 34);
        assert(st.high_c == 32 && st.low_c == 26);
        assert(strcmp(st.condition, "partly_cloudy") == 0);
        assert(st.humidity == 74 && st.wind_kmh == 12);
        assert(st.fahrenheit == 0);
        assert(st.hourly_open == 0);
        assert(strcmp(st.updated, "VFS") == 0);
        assert(strstr(st.forecast, "Tue:rain:31/25") != NULL);
        assert(strstr(st.hourly, "12:00:partly_cloudy:30") != NULL);

        /* Tap Hourly toggle button to expand, paint, then collapse back. */
        int compact_h = weather_w->frame.h;
        {
            /* Press on Hourly, draw pressed state, release off-button -> no toggle. */
            tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                                .x = wc.x + wc.w - 102, .y = wc.y + 26 };
            weather_w->event(weather_w, &ev, NULL);
            tiku_workspace_cache_forget(ws, weather_w);
            tiku_workspace_draw(ws);
            ev.type = TIKU_EVENT_POINTER_UP;
            ev.x = wc.x + 20;
            ev.y = wc.y + 26;
            weather_w->event(weather_w, &ev, NULL);
            surface_weather_widget_status(&st);
            assert(st.hourly_open == 0);
        }
        win_click(weather_w, wc.x + wc.w - 102, wc.y + 26);
        surface_weather_widget_status(&st);
        assert(st.hourly_open == 1);
        assert(weather_w->frame.h > compact_h);
        tiku_workspace_cache_forget(ws, weather_w);
        tiku_workspace_draw(ws);
        wc = tiku_window_content(weather_w);
        win_click(weather_w, wc.x + wc.w - 102, wc.y + 26);
        surface_weather_widget_status(&st);
        assert(st.hourly_open == 0);
        assert(weather_w->frame.h == compact_h);

        /* Verify timestamp/city does not bleed into the Hourly button gutter,
         * and that the Hourly button keeps clear padding inside its 3D bevel. */
        surface_weather_widget_set_city("San Francisco");
        surface_weather_widget_set_updated("00:09");
        tiku_workspace_cache_forget(ws, weather_w);
        tiku_workspace_draw(ws);
        {
            int bx = wc.x + wc.w - 140;
            int by = wc.y + 13;
            tiku_rgb_t bg = tiku_peek(surf, bx - 3, wc.y + 10);
            tiku_rgb_t cap = tiku_peek(surf, bx + 6, by + 13);
            for (int y = by; y < by + 26; y++) {
                assert(tiku_peek(surf, bx - 3, y) == bg);
                assert(tiku_peek(surf, bx - 2, y) == bg);
            }
            /* At least 12 px of clean cap padding on left/right of "Hourly". */
            for (int dx = 4; dx <= 12; dx++) {
                assert(tiku_peek(surf, bx + dx, by + 13) == cap);
                assert(tiku_peek(surf, bx + 75 - dx, by + 13) == cap);
            }
            /* Raised 3D BeOS top highlight vs bottom bevel contrast. */
            assert((tiku_peek(surf, bx + 10, by + 1) & 0xFFu) >=
                   (cap & 0xFFu) + 20u);
            assert((cap & 0xFFu) >=
                   (tiku_peek(surf, bx + 10, by + 24) & 0xFFu) + 40u);
        }
        surface_weather_widget_set_city("Singapore");
        surface_weather_widget_set_updated("VFS");

        /* Tap °C/°F pill twice and verify live toggle + repaint. */
        wc = tiku_window_content(weather_w);
        win_click(weather_w, wc.x + wc.w - 36, wc.y + 26);
        surface_weather_widget_status(&st);
        assert(st.fahrenheit == 1);
        tiku_workspace_cache_forget(ws, weather_w);
        tiku_workspace_draw(ws);
        win_click(weather_w, wc.x + wc.w - 36, wc.y + 26);
        surface_weather_widget_status(&st);
        assert(st.fahrenheit == 0);

        /* Paint every weather condition across light, dark and mono themes. */
        for (size_t i = 0u; i < sizeof cond_aliases / sizeof cond_aliases[0]; i++) {
            assert(surface_weather_widget_set_condition(cond_aliases[i]) == 1);
            surface_weather_widget_status(&st);
            assert(strcmp(st.condition, cond_canon[i]) == 0);
            tiku_theme_set(i % 3u == 0u ? NULL :
                           (i % 3u == 1u ? tiku_theme_dark() : tiku_theme_mono()));
            tiku_workspace_cache_forget(ws, weather_w);
            tiku_workspace_draw(ws);
        }
        tiku_theme_set(NULL);

        /* Verify rainfall intensity icons render distinct hero pixels and
         * forecast/hourly accept all intensity keys without truncation. */
        {
            static const char *const rain_levels[] = {
                "drizzle", "light_rain", "moderate_rain", "heavy_rain"
            };
            uint32_t hashes[4];
            wc = tiku_window_content(weather_w);
            for (int r = 0; r < 4; r++) {
                uint32_t h = 2166136261u;
                assert(surface_weather_widget_set_condition(rain_levels[r]) == 1);
                tiku_workspace_cache_forget(ws, weather_w);
                tiku_workspace_draw(ws);
                for (int y = wc.y + 51; y < wc.y + 109; y++) {
                    for (int x = wc.x + 18; x < wc.x + 82; x++) {
                        h = (h ^ (uint32_t)tiku_peek(surf, x, y)) * 16777619u;
                    }
                }
                hashes[r] = h;
            }
            for (int a = 0; a < 4; a++) {
                for (int b = a + 1; b < 4; b++) {
                    assert(hashes[a] != hashes[b]);
                }
            }
            assert(surface_weather_widget_set_forecast(
                "Tue:drizzle:30/25 Wed:light_rain:29/24 Thu:heavy_rain:28/24") == 1);
            assert(surface_weather_widget_set_hourly(
                "09:00:drizzle:27 12:00:light_rain:28 15:00:moderate_rain:27 18:00:heavy_rain:26") == 1);
            assert(surface_weather_widget_set_condition("night") == 1);
        }

        /* Setters, clamping, and malformed input rejections. */
        surface_weather_widget_set_city("Tokyo");
        surface_weather_widget_set_city("Bad\nCity");
        surface_weather_widget_set_temp(-15);
        surface_weather_widget_set_feels(-18);
        surface_weather_widget_set_high(-8);
        surface_weather_widget_set_low(-20);
        surface_weather_widget_set_humidity(150);
        surface_weather_widget_set_wind(500);
        surface_weather_widget_set_updated("14:30");
        surface_weather_widget_set_updated("Bad\rTime");
        assert(surface_weather_widget_set_condition("tornado") == 0);
        assert(surface_weather_widget_set_forecast("Fri:snow:-2/-10 Sat:clear:4/-4 Sun:night:1/-6") == 1);
        assert(surface_weather_widget_set_forecast("bad") == 0);
        assert(surface_weather_widget_set_forecast("Mon:tornado:10/5") == 0);
        assert(surface_weather_widget_set_forecast("Mon:rain:99/5") == 0);
        assert(surface_weather_widget_set_forecast("A:clear:1/0 B:clear:1/0 C:clear:1/0 D:clear:1/0") == 0);
        assert(surface_weather_widget_set_hourly("09:00:clear:20 12:00:cloudy:24 15:00:rain:22 18:00:night:18") == 1);
        assert(surface_weather_widget_set_hourly("bad") == 0);
        assert(surface_weather_widget_set_hourly("09:00:tornado:20") == 0);
        assert(surface_weather_widget_set_hourly("09:00:clear:99") == 0);
        assert(surface_weather_widget_set_hourly("1h:clear:1 2h:clear:2 3h:clear:3 4h:clear:4 5h:clear:5") == 0);
        surface_weather_widget_set_hourly_open(1);
        surface_weather_widget_status(&st);
        assert(strcmp(st.city, "Tokyo") == 0);
        assert(st.temp_c == -15 && st.feels_c == -18);
        assert(st.high_c == -8 && st.low_c == -20);
        assert(st.humidity == 100 && st.wind_kmh == 300);
        assert(strcmp(st.updated, "14:30") == 0);
        assert(strcmp(st.condition, "night") == 0);
        assert(strcmp(st.forecast, "Fri:snow:-2/-10 Sat:clear:4/-4 Sun:night:1/-6") == 0);
        assert(st.hourly_open == 1);
        assert(strcmp(st.hourly, "09:00:clear:20 12:00:cloudy:24 15:00:rain:22 18:00:night:18") == 0);
        surface_weather_widget_set_temp(999);
        surface_weather_widget_status(&st);
        assert(st.temp_c == 60);
        surface_weather_widget_set_temp(-999);
        surface_weather_widget_status(&st);
        assert(st.temp_c == -60);
        surface_weather_widget_set_fahrenheit(1);
        tiku_workspace_cache_forget(ws, weather_w);
        tiku_workspace_draw(ws);
    }

    /* Drive Slideshow resize, folder picker, stepping, pause and auto-advance. */
    {
        tiku_window_t *hit_w = NULL;
        tiku_rect_t f0;
        int rx, ry;

        slide_w->frame.x = 420;
        slide_w->frame.y = 210;
        tiku_workspace_activate(ws, slide_w);
        f0 = slide_w->frame;
        rx = f0.x + f0.w - 4;
        ry = f0.y + f0.h - 4;

        /* Bottom-right corner hits resize handle, grows live, then re-decodes. */
        assert(tiku_workspace_hit(ws, rx, ry, &hit_w) == TIKU_HIT_RESIZE);
        assert(hit_w == slide_w);
        tiku_workspace_begin_track(ws, slide_w, TIKU_HIT_RESIZE, rx, ry);
        assert(tiku_workspace_track(ws, rx + 90, ry + 54) == 1);
        assert(slide_w->frame.w == f0.w + 90 && slide_w->frame.h == f0.h + 54);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        tiku_workspace_end_track(ws);
        surface_slideshow_widget_tick(2000000);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        if (argc >= 3 && strcmp(argv[1], "--preview") == 0) {
            char out[256];

            snprintf(out, sizeof out, "%s/notes-widgets-resized.ppm", argv[2]);
            save_ppm(surf, out);
        }
        /* Shrink past minimum size clamps cleanly to workspace minimum. */
        rx = slide_w->frame.x + slide_w->frame.w - 4;
        ry = slide_w->frame.y + slide_w->frame.h - 4;
        tiku_workspace_begin_track(ws, slide_w, TIKU_HIT_RESIZE, rx, ry);
        (void)tiku_workspace_track(ws, rx - 500, ry - 500);
        assert(slide_w->frame.w == 180);
        assert(slide_w->frame.h == 90);
        tiku_workspace_end_track(ws);
        surface_slideshow_widget_tick(3000000);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);

        tiku_rect_t sc = tiku_window_content(slide_w);
        int by = sc.y + sc.h - 8;
        int px = sc.x + sc.w / 2;
        int py = sc.y + (sc.h - 18) / 2;
        tiku_rgb_t c_alpha, c_beta;

        /* Click folder picker button (left of resize grip) and feed BMPs. */
        win_click(slide_w, sc.x + sc.w - 14 - 11, by);
        assert(host.pick_calls == 1 && host.pick_cb != NULL);
        host.pick_cb(host.pick_ctx, img_a);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        c_alpha = tiku_peek(surf, px, py);
        assert(c_alpha == 0xd03030u);

        /* Step forward via Next button to beta.bmp. */
        win_click(slide_w, sc.x + 46 + 10, by);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        c_beta = tiku_peek(surf, px, py);
        assert(c_beta == 0x2860d8u);

        /* Step back via Prev button to alpha.bmp. */
        win_click(slide_w, sc.x + 10, by);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        assert(tiku_peek(surf, px, py) == 0xd03030u);

        /* Auto-advance after 5 seconds when playing. */
        surface_slideshow_widget_tick(10000000);
        surface_slideshow_widget_tick(15000000);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        assert(tiku_peek(surf, px, py) == 0x2860d8u);

        /* Pause playback and verify tick does not advance. */
        win_click(slide_w, sc.x + 22 + 11, by);
        surface_slideshow_widget_tick(25000000);
        tiku_workspace_cache_forget(ws, slide_w);
        tiku_workspace_draw(ws);
        assert(tiku_peek(surf, px, py) == 0x2860d8u);
    }

    /* Navigate Calendar months (next, select day, Today jump). */
    {
        tiku_rect_t cr = tiku_window_content(cal_w);

        win_click(cal_w, cr.x + cr.w - 16, cr.y + 16);
        win_click(cal_w, cr.x + 80, cr.y + 90);
        tiku_workspace_cache_forget(ws, cal_w);
        tiku_workspace_draw(ws);
        win_click(cal_w, cr.x + cr.w - 24, cr.y + cr.h - 14);
        tiku_workspace_cache_forget(ws, cal_w);
        tiku_workspace_draw(ws);
    }

    /* Type into note 1, undo/redo, change color to Blue via micro-bar, autosave. */
    embed_click(&surface_notes_app, state, host.id[0], 30, 36, 100000);
    embed_key(&surface_notes_app, state, host.id[0], 'a', TIKU_MOD_CMD, NULL, 110000);
    embed_key(&surface_notes_app, state, host.id[0], 'c', TIKU_MOD_CMD, NULL, 120000);
    assert(strstr(host.clip, "Lab checklist") != NULL);
    embed_key(&surface_notes_app, state, host.id[0], TIKU_KEY_END, 0u, NULL, 130000);
    embed_key(&surface_notes_app, state, host.id[0], '!', 0u, "!", 140000);
    embed_key(&surface_notes_app, state, host.id[0], 'z', TIKU_MOD_CMD, NULL, 150000);
    embed_key(&surface_notes_app, state, host.id[0], 'y', TIKU_MOD_CMD, NULL, 160000);
    /* Click Blue swatch (index 2: x = 32 + 2*18 + 6 = 74, y = 10). */
    embed_click(&surface_notes_app, state, host.id[0], 74, 10, 170000);
    /* Click Important button (x = 240 - 52 = 188, y = 10). */
    embed_click(&surface_notes_app, state, host.id[0], 188, 10, 180000);
    surface_notes_app.tick(state, 180000 + 600000);
    assert(read_file_text(n1, buf, sizeof buf) > 0u);
    assert(strstr(buf, "paper=Blue important=1") != NULL);
    assert(strstr(buf, "Flash RA8P1 build!") != NULL);

    /* Second launch while first is open posts one fresh note (note-003.txt). */
    assert(surface_notes_app.start(&state2, &svc) == 0);
    assert(host.win[2] != NULL);
    embed_key(&surface_notes_app, state2, host.id[2], 'H', 0u, "Hi", 200000);
    surface_notes_app.tick(state2, 200000 + 600000);
    assert(read_file_text(n3, buf, sizeof buf) > 0u);
    assert(strstr(buf, "Hi") != NULL);

    /* Delete note 3 via micro-bar x -> Delete confirmation removes file. */
    embed_click(&surface_notes_app, state2, host.id[2], 240 - 28, 10, 900000);
    embed_click(&surface_notes_app, state2, host.id[2], 240 - 90, 10, 920000);
    assert(access(n3, F_OK) != 0);
    surface_notes_app.stop(state2);

    surface_notes_app.stop(state);
    tiku_workspace_close(ws, clock_w);
    tiku_workspace_close(ws, cal_w);
    tiku_workspace_close(ws, slide_w);
    surface_weather_widget_close();
    {
        surface_weather_status_t st;

        surface_weather_widget_status(&st);
        assert(st.open == 0);
    }
    /* Picker callback firing after close must be a safe no-op. */
    if (host.pick_cb) host.pick_cb(host.pick_ctx, img_a);
    tiku_workspace_free(ws);
    tiku_surface_free(surf);
    unlink(n1);
    unlink(n2);
    rmdir(dir);
    unlink(img_a);
    unlink(img_b);
    rmdir(sdir);
    printf("PASS notes_widgets: Sticky Notes, autosave, Clock, Calendar, Slideshow, Weather, and Stocks\n");
    return 0;
}
