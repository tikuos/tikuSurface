/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_magnify.c - host tests for BeOS-style Magnify screen loupe app.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "magnify.h"
#include "tiku_gfx.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MOCK_W 320
#define MOCK_H 240

static int mock_px = 100;
static int mock_py = 60;
static uint32_t mock_seq = 1u;
static uint32_t mock_xor = 0u;

static uint32_t mock_pixel_at(int x, int y)
{
    uint32_t r = (uint32_t)(x & 0xff);
    uint32_t g = (uint32_t)(y & 0xff);
    uint32_t b = (uint32_t)((x + y) & 0xff);
    return ((r << 16) | (g << 8) | b) ^ mock_xor;
}

int surface_host_screen_info(int *w, int *h, int *px, int *py, uint32_t *seq)
{
    if (w) *w = MOCK_W;
    if (h) *h = MOCK_H;
    if (px) *px = mock_px;
    if (py) *py = mock_py;
    if (seq) *seq = mock_seq;
    return 1;
}

int surface_host_sample_rect(int x0, int y0, int w, int h,
                             uint32_t *out, uint8_t *valid)
{
    for (int dy = 0; dy < h; dy++) {
        int sy = y0 + dy;
        for (int dx = 0; dx < w; dx++) {
            int sx = x0 + dx;
            size_t idx = (size_t)dy * (size_t)w + (size_t)dx;
            if (sx < 0 || sy < 0 || sx >= MOCK_W || sy >= MOCK_H) {
                out[idx] = 0u;
                if (valid) valid[idx] = 0u;
            } else {
                out[idx] = mock_pixel_at(sx, sy);
                if (valid) valid[idx] = 1u;
            }
        }
    }
    return 1;
}

static void (*draw_cb)(void *, uint32_t, tiku_surface_t *);
static void *draw_app;
static int win_w, win_h;
static int sizeable_called, menus_called, redraws;
static char clip_buf[32];
static tiku_surface_t *surf;

static uint32_t host_open_drawn(void *ctx, const char *title, int w, int h,
                                void (*draw)(void *, uint32_t, tiku_surface_t *),
                                void *app)
{
    (void)ctx;
    assert(strcmp(title, "Magnify") == 0);
    win_w = w;
    win_h = h;
    draw_cb = draw;
    draw_app = app;
    surf = tiku_surface_new(w, h, TIKU_C_PANEL);
    assert(surf != NULL);
    return 1u;
}

static void host_redraw(void *ctx, uint32_t id)
{
    (void)ctx;
    assert(id == 1u);
    redraws++;
    if (draw_cb && surf) draw_cb(draw_app, id, surf);
}

static int host_sizeable(void *ctx, uint32_t id)
{
    (void)ctx;
    assert(id == 1u);
    sizeable_called++;
    return 1;
}

static int host_menus(void *ctx, uint32_t id, const tiku_menuset_t *set)
{
    (void)ctx;
    assert(id == 1u && set->nmenu == 1 && set->menu[0].nitem == 7);
    menus_called++;
    return 1;
}

static int host_clip_set(void *ctx, const char *text)
{
    (void)ctx;
    snprintf(clip_buf, sizeof clip_buf, "%s", text ? text : "");
    return 1;
}

static void assert_hex_at(void *app, int x, int y)
{
    char want[12];
    uint32_t rgb = mock_pixel_at(x, y);

    snprintf(want, sizeof want, "#%06lX", (unsigned long)rgb);
    clip_buf[0] = '\0';
    assert(surface_magnify_app.pick(app, 1, 6) == 0); /* Copy Color */
    assert(strcmp(clip_buf, want) == 0);
}

static void tap(void *app, int x, int y)
{
    tiku_event_t d = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1, .x = x, .y = y };
    tiku_event_t u = { .type = TIKU_EVENT_POINTER_UP, .button = 1, .x = x, .y = y };
    assert(surface_magnify_app.event(app, &d) == 0);
    assert(surface_magnify_app.event(app, &u) == 0);
}

static void drag(void *app, int x0, int y0, int x1, int y1)
{
    tiku_event_t d = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1, .x = x0, .y = y0 };
    tiku_event_t m = { .type = TIKU_EVENT_POINTER_MOVE, .button = 1, .x = x1, .y = y1 };
    tiku_event_t u = { .type = TIKU_EVENT_POINTER_UP, .button = 1, .x = x1, .y = y1 };
    assert(surface_magnify_app.event(app, &d) == 0);
    assert(surface_magnify_app.event(app, &m) == 0);
    assert(surface_magnify_app.event(app, &u) == 0);
}

static void press_key(void *app, unsigned key, char ch)
{
    tiku_event_t e = { .type = TIKU_EVENT_KEY_DOWN, .key = key };
    if (ch) e.text[0] = ch;
    assert(surface_magnify_app.event(app, &e) == 0);
}

int main(void)
{
    static const tiku_app_services_t services = {
        .open_drawn = host_open_drawn,
        .redraw = host_redraw,
        .sizeable = host_sizeable,
        .menus = host_menus,
        .clip_set = host_clip_set
    };
    void *app = NULL;
    int before_redraws;

    assert(surface_magnify_app.start(&app, &services) == 0);
    assert(app != NULL && sizeable_called == 1 && menus_called == 1 && redraws >= 1);
    assert_hex_at(app, 100, 60);

    /* Global pointer moves outside Magnify -> tick tracks it live. */
    mock_px = 200;
    mock_py = 120;
    mock_seq++;
    surface_magnify_app.tick(app, 100000);
    assert_hex_at(app, 200, 120);

    /* Idle tick with unchanged pixels causes zero redundant redraws. */
    before_redraws = redraws;
    surface_magnify_app.tick(app, 200000);
    assert(redraws == before_redraws);

    /* Live screen content changes under (200, 120) -> tick detects and redraws. */
    mock_xor = 0x00112233u;
    surface_magnify_app.tick(app, 300000);
    assert(redraws > before_redraws);
    assert_hex_at(app, 200, 120);

    /* Arrow keys nudge 1 pixel accurately. */
    press_key(app, TIKU_KEY_RIGHT, 0);
    press_key(app, TIKU_KEY_DOWN, 0);
    assert_hex_at(app, 201, 121);

    /* Drag inside loupe at default 8x zoom by (-24, +16) -> pans (+3, -2) px. */
    drag(app, 180, 160, 156, 176);
    assert_hex_at(app, 204, 119);

    /* Freeze via Space: global pointer moves & screen mutations stay frozen. */
    press_key(app, ' ', ' ');
    uint32_t frozen_rgb = mock_pixel_at(204, 119);
    uint32_t frozen_right_rgb = mock_pixel_at(205, 119);
    mock_px = 10;
    mock_py = 10;
    mock_seq++;
    mock_xor = 0x00ff0000u;
    surface_magnify_app.tick(app, 500000);
    {
        char want[12];
        snprintf(want, sizeof want, "#%06lX", (unsigned long)frozen_rgb);
        assert(surface_magnify_app.pick(app, 1, 6) == 0);
        assert(strcmp(clip_buf, want) == 0);
    }

    /* While frozen, Right arrow moves crosshair to inspect neighboring frozen pixel. */
    press_key(app, TIKU_KEY_RIGHT, 0);
    {
        char want[12];
        snprintf(want, sizeof want, "#%06lX", (unsigned long)frozen_right_rgb);
        assert(surface_magnify_app.pick(app, 1, 6) == 0);
        assert(strcmp(clip_buf, want) == 0);
    }

    /* Unfreeze via Space -> resumes live sampling at current cx/cy (204, 119). */
    press_key(app, ' ', ' ');
    assert_hex_at(app, 204, 119);

    /* Exercise zoom out to 2x (reallocs larger patch), zoom in to 16x, Grid/Cross toggles. */
    press_key(app, '-', '-');
    press_key(app, '-', '-');
    press_key(app, '-', '-'); /* 2x */
    press_key(app, 'g', 'g'); /* grid off */
    press_key(app, 'c', 'c'); /* cross off */
    press_key(app, 'g', 'g'); /* grid on */
    press_key(app, 'c', 'c'); /* cross on */
    press_key(app, '+', '+');
    press_key(app, '+', '+');
    press_key(app, '+', '+');
    press_key(app, '+', '+');
    press_key(app, '+', '+'); /* 16x */
    assert_hex_at(app, 204, 119);

    /* Tap toolbar Copy button and resize window larger/smaller cleanly. */
    tap(app, win_w - 8 - 28, win_h - 8 - 22);
    tiku_event_t rsz = { .type = TIKU_EVENT_RESIZE, .width = 480, .height = 380 };
    tiku_surface_free(surf);
    surf = tiku_surface_new(480, 380, TIKU_C_PANEL);
    assert(surf != NULL);
    assert(surface_magnify_app.event(app, &rsz) == 0);

    /* Close via menu returns 1. */
    assert(surface_magnify_app.pick(app, 1, 7) == 1);
    surface_magnify_app.stop(app);
    tiku_surface_free(surf);
    puts("PASS Magnify: live tracking, idle skip, panning, freeze inspect, zoom, grid/cross and copy hex");
    return 0;
}
