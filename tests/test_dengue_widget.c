/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_dengue_widget.c - Dengue widget tests
 *
 * Runs the Singapore dengue widget on the host and can render its display for
 * inspection.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "widgets_dengue.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_trk_builtin.h"
#include "tiku_window.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int damage_calls;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t rect)
{
    (void)w;
    (void)rect;
    damage_calls++;
}

static void tap(tiku_window_t *w, int x, int y)
{
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                        .x = x, .y = y };
    assert(w != NULL && w->event != NULL);
    w->event(w, &ev, NULL);
    ev.type = TIKU_EVENT_POINTER_UP;
    w->event(w, &ev, NULL);
}

static void save_ppm(const tiku_surface_t *s, const char *path)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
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

static void save_rgb565_2x_ppm(const tiku_surface_t *s, tiku_rect_t crop,
                               const char *path)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    fprintf(f, "P6\n%d %d\n255\n", crop.w * 2, crop.h * 2);
    for (int y = 0; y < crop.h; y++) {
        for (int ry = 0; ry < 2; ry++) {
            for (int x = 0; x < crop.w; x++) {
                tiku_rgb_t c = s->px[(crop.y + y) * s->w + (crop.x + x)];
                unsigned r = ((c >> 16) & 0xf8u);
                unsigned g = ((c >> 8) & 0xfcu);
                unsigned b = (c & 0xf8u);
                unsigned char rgb[3] = {
                    (unsigned char)(r | (r >> 5)),
                    (unsigned char)(g | (g >> 6)),
                    (unsigned char)(b | (b >> 5))
                };
                fwrite(rgb, 1, 3, f);
                fwrite(rgb, 1, 3, f);
            }
        }
    }
    fclose(f);
}

static void render_previews(const char *dir)
{
    static const char *const tnames[3] = { "light", "dark", "mono" };
    tiku_surface_t *surf = tiku_surface_new(648, 326, TIKU_C_BACKDROP);
    tiku_workspace_t *ws = tiku_workspace_new(surf);
    tiku_rect_t area = { 0, 0, 648, 326 };
    int dirty = 0;
    char path[256];

    assert(surf != NULL && ws != NULL);

    for (int t = 0; t < 3; t++) {
        tiku_theme_set(t == 1 ? tiku_theme_dark()
                     : t == 2 ? tiku_theme_mono() : NULL);
        tiku_fill(surf, area, TIKU_C_BACKDROP);

        /* Left panel: Kent Ridge 119077 (LOW alert). */
        (void)surface_dengue_widget_set_postal("119077");
        surface_dengue_widget_set_updated("Upd 10:46");
        tiku_window_t *w = surface_dengue_widget_open(ws, area, &dirty, NULL);
        assert(w != NULL);
        w->frame.x = 18;
        w->frame.y = 20;
        tiku_workspace_draw(ws);

        tiku_surface_t *sheet = tiku_surface_new(648, 326, TIKU_C_BACKDROP);
        assert(sheet != NULL);
        memcpy(sheet->px, surf->px, (size_t)surf->w * (size_t)surf->h * sizeof sheet->px[0]);

        /* Right panel: Ang Mo Kio 560609 exact-geocoded inside 22-case RED cluster. */
        {
            surface_dengue_snapshot_t red_snap;
            surface_dengue_seed_default(&red_snap, "560609");
            red_snap.user_lat_e5 = 137950;
            red_snap.user_lon_e5 = 10383680;
            red_snap.exact_geo = 1u;
            snprintf(red_snap.updated, sizeof red_snap.updated, "Upd 10:46");
            surface_dengue_recompute_distances(&red_snap);
            (void)surface_dengue_widget_apply_snapshot(&red_snap);
        }
        tiku_fill(surf, area, TIKU_C_BACKDROP);
        w->frame.x = 334;
        w->frame.y = 20;
        tiku_workspace_cache_forget(ws, w);
        tiku_workspace_draw(ws);
        for (int y = 0; y < 326; y++) {
            memcpy(&sheet->px[y * sheet->w + 324],
                   &surf->px[y * surf->w + 324],
                   324u * sizeof sheet->px[0]);
        }

        snprintf(path, sizeof path, "%s/dengue_%s.ppm", dir, tnames[t]);
        save_ppm(sheet, path);
        if (t == 0) {
            snprintf(path, sizeof path, "%s/dengue_rgb565_2x.ppm", dir);
            save_rgb565_2x_ppm(sheet, (tiku_rect_t){ 326, 16, 312, 294 }, path);
        }

        surface_dengue_widget_close();
        tiku_surface_free(sheet);
    }

    tiku_theme_set(NULL);
    tiku_workspace_free(ws);
    tiku_surface_free(surf);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    tiku_surface_t *surf = tiku_surface_new(1024, 600, TIKU_C_BACKDROP);
    tiku_workspace_t *ws = tiku_workspace_new(surf);
    tiku_rect_t area = { 0, 0, 1024, 600 };
    surface_dengue_status_t st;
    int dirty = 0;

    assert(surf != NULL && ws != NULL);

    /* 1. Open sleek display-only widget and check seeded NEA defaults. */
    tiku_window_t *w = surface_dengue_widget_open(ws, area, &dirty, NULL);
    assert(w != NULL && w->open);
    assert(w->frame.w == 296 && w->frame.h == 282);
    surface_dengue_widget_status(&st);
    assert(st.open == 1);
    assert(strcmp(st.postal, "119077") == 0);
    assert(strcmp(st.area, "Kent Ridge") == 0);
    assert(st.active_clusters == 16u && st.red_clusters == 3u);
    assert(st.cases_now == 48u && st.cases_prev_week == 112u && st.cases_year == 3337u);
    assert(st.nearest_dist_m > 3000u);
    tiku_workspace_draw(ws);

    /* 2. Sync button tap repaints via bounded damage (no full-screen dirty=1). */
    tiku_rect_t c = tiku_window_content(w);
    int prev_damage = damage_calls;
    dirty = 0;
    tap(w, c.x + c.w - 30, c.y + 24);
    assert(w->frame.h == 282);
    assert(damage_calls > prev_damage);
    assert(dirty == 0);

    /* 2a. The button has a symbol of 16 pixels in its middle, and answers 4
     * pixels beside itself. */
    {
        const tiku_rgb_t *row = surf->px + (c.y + 24) * surf->w + c.x + c.w - 50;
        int left = c.x + c.w - 50, in = 0, beside = 0;

        for (int x = 4; x < 32; x++)
            *(x >= 10 && x < 26 ? &in : &beside) += row[x] != row[4];
        assert(in > 0 && beside == 0);
        prev_damage = damage_calls;
        tap(w, left - 5, c.y + 24);
        assert(damage_calls == prev_damage);
        tap(w, left - 4, c.y + 24);
        assert(damage_calls > prev_damage);
    }

    /* 2b. Body drag moves window without setting full-screen dirty=1. */
    {
        int x0 = w->frame.x, y0 = w->frame.y;
        tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                            .x = c.x + 60, .y = c.y + 120 };
        dirty = 0;
        prev_damage = damage_calls;
        w->event(w, &ev, NULL);
        ev.type = TIKU_EVENT_POINTER_MOVE;
        ev.x = c.x + 95;
        ev.y = c.y + 145;
        w->event(w, &ev, NULL);
        ev.x = c.x + 115;
        ev.y = c.y + 160;
        w->event(w, &ev, NULL);
        ev.type = TIKU_EVENT_POINTER_UP;
        w->event(w, &ev, NULL);
        assert(w->frame.x == x0 + 55 && w->frame.y == y0 + 40);
        assert(dirty == 0);
        assert(damage_calls == prev_damage);
    }

    /* 3. Postal code updates (driven from Settings -> Widgets / VFS). */
    assert(surface_dengue_widget_set_postal("560609") == 1);
    surface_dengue_widget_status(&st);
    assert(strcmp(st.postal, "560609") == 0);
    assert(strcmp(st.area, "Ang Mo Kio") == 0);
    assert(strstr(st.nearest_name, "Ang Mo Kio") != NULL);
    assert(st.nearest_dist_m < 1000u);
    assert(st.nearest_cases >= 3u);

    /* Invalid sector 74 rejected; existing postal preserved. */
    assert(surface_dengue_widget_set_postal("740123") == 0);
    surface_dengue_widget_status(&st);
    assert(strcmp(st.postal, "560609") == 0);

    assert(surface_dengue_widget_set_postal("018956") == 1);
    surface_dengue_widget_status(&st);
    assert(strcmp(st.postal, "018956") == 0);
    assert(strstr(st.area, "Marina") != NULL || strstr(st.area, "Raffles") != NULL);

    /* 4. Partial snapshot merge preserves unaffected fields. */
    surface_dengue_snapshot_t partial;
    memset(&partial, 0, sizeof partial);
    partial.valid = SURFACE_DENGUE_VALID_TOTALS;
    partial.cases_now = 61u;
    partial.cases_prev_week = 89u;
    partial.cases_year = 3499u;
    snprintf(partial.week_label, sizeof partial.week_label, "14 to 17 Dec 2026");
    snprintf(partial.year_label, sizeof partial.year_label, "First 50 E-weeks");
    snprintf(partial.updated, sizeof partial.updated, "Upd 12:00");
    assert(surface_dengue_widget_apply_snapshot(&partial) == 1);
    surface_dengue_widget_status(&st);
    assert(st.cases_now == 61u && st.cases_prev_week == 89u && st.cases_year == 3499u);
    assert(st.active_clusters == 16u);
    assert(strcmp(st.postal, "018956") == 0);

    /* 5. MCP cluster override + case setters + close. */
    assert(surface_dengue_widget_set_clusters(
        "128340:10386070:14:Marina Blvd (Test);135000:10385000:3:Bishan St 11") == 1);
    surface_dengue_widget_status(&st);
    assert(st.active_clusters == 2u && st.red_clusters == 1u);
    assert(strcmp(st.nearest_name, "Marina Blvd (Test)") == 0);
    assert(st.nearest_cases == 14u);
    surface_dengue_widget_set_cases_now(72);
    surface_dengue_widget_set_cases_prev_week(104);
    surface_dengue_widget_set_cases_year(3550);
    surface_dengue_widget_status(&st);
    assert(st.cases_now == 72u && st.cases_prev_week == 104u && st.cases_year == 3550u);
    surface_dengue_widget_close();
    surface_dengue_widget_status(&st);
    assert(st.open == 0);

    tiku_workspace_free(ws);
    tiku_surface_free(surf);

    if (argc == 3 && strcmp(argv[1], "--preview") == 0) {
        surface_dengue_snapshot_t seeded;
        surface_dengue_seed_default(&seeded, "119077");
        (void)surface_dengue_widget_apply_snapshot(&seeded);
        render_previews(argv[2]);
    }

    printf("PASS test_dengue_widget (damage=%d)\n", damage_calls);
    return 0;
}
