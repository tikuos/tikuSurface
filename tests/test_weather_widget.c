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
    daily_icons(w, &s, 0);
    daily_icons(w, &s, 1);
    tiku_workspace_deinit(ws);
    free(memory);
    puts("Weather widget checks passed");
    return 0;
}
