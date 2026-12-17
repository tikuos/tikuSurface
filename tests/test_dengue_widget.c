/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * test_dengue_widget.c - host ASan/UBSan tests and optional visual preview
 *                        renderer for the floating Dengue (Singapore) widget.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "widgets_dengue.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_trk_builtin.h"
#include "tiku_window.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int damage_calls;
static int frame_updates;

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t rect)
{
    (void)w;
    (void)rect;
    damage_calls++;
}

int tiku_trk_builtin_shell_window_frame(uint32_t id, tiku_rect_t frame)
{
    (void)id;
    (void)frame;
    frame_updates++;
    return 1;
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

static void send_key(tiku_window_t *w, uint32_t key)
{
    tiku_event_t ev = { .type = TIKU_EVENT_KEY_DOWN, .key = key };
    assert(w != NULL && w->event != NULL);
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
    tiku_surface_t *surf = tiku_surface_new(960, 470, TIKU_C_BACKDROP);
    tiku_workspace_t *ws = tiku_workspace_new(surf);
    tiku_rect_t area = { 0, 0, 960, 470 };
    int dirty = 0;
    char path[256];

    assert(surf != NULL && ws != NULL);

    for (int t = 0; t < 3; t++) {
        tiku_theme_set(t == 1 ? tiku_theme_dark()
                     : t == 2 ? tiku_theme_mono() : NULL);
        tiku_fill(surf, area, TIKU_C_BACKDROP);

        /* Panel 1: Default NUS 119077 (LOW/ALERT, compact). */
        (void)surface_dengue_widget_set_postal("119077");
        surface_dengue_widget_set_updated("Upd 10:15");
        tiku_window_t *w = surface_dengue_widget_open(ws, area, &dirty, NULL);
        assert(w != NULL);
        w->frame.x = 16;
        w->frame.y = 20;
        tiku_workspace_draw(ws);

        /* Copy Panel 1 to a staging snapshot, then paint Panel 2 & 3 onto the same sheet. */
        tiku_surface_t *sheet = tiku_surface_new(960, 470, TIKU_C_BACKDROP);
        assert(sheet != NULL);
        memcpy(sheet->px, surf->px, (size_t)surf->w * (size_t)surf->h * sizeof sheet->px[0]);

        /* Panel 2: Ang Mo Kio 560609 exact-geocoded inside 22-case RED cluster. */
        {
            surface_dengue_snapshot_t red_snap;
            surface_dengue_seed_default(&red_snap, "560609");
            red_snap.user_lat_e5 = 137950;
            red_snap.user_lon_e5 = 10383680;
            red_snap.exact_geo = 1u;
            snprintf(red_snap.updated, sizeof red_snap.updated, "Upd 10:15");
            surface_dengue_recompute_distances(&red_snap);
            (void)surface_dengue_widget_apply_snapshot(&red_snap);
        }
        tiku_fill(surf, area, TIKU_C_BACKDROP);
        w->frame.x = 330;
        w->frame.y = 20;
        tiku_workspace_cache_forget(ws, w);
        tiku_workspace_draw(ws);
        for (int y = 0; y < 380; y++) {
            memcpy(&sheet->px[y * sheet->w + 320],
                   &surf->px[y * surf->w + 320],
                   320u * sizeof sheet->px[0]);
        }

        /* Panel 3: Ang Mo Kio 560609 with inline 3D touch keypad expanded. */
        tiku_rect_t c = tiku_window_content(w);
        tap(w, c.x + c.w - 30, c.y + 58); /* Edit button */
        tiku_fill(surf, area, TIKU_C_BACKDROP);
        w->frame.x = 644;
        w->frame.y = 20;
        tiku_workspace_cache_forget(ws, w);
        tiku_workspace_draw(ws);
        for (int y = 0; y < 470; y++) {
            memcpy(&sheet->px[y * sheet->w + 634],
                   &surf->px[y * surf->w + 634],
                   326u * sizeof sheet->px[0]);
        }

        snprintf(path, sizeof path, "%s/dengue_%s.ppm", dir, tnames[t]);
        save_ppm(sheet, path);
        if (t == 0) {
            snprintf(path, sizeof path, "%s/dengue_rgb565_2x.ppm", dir);
            save_rgb565_2x_ppm(sheet, (tiku_rect_t){ 636, 16, 314, 444 }, path);
        }

        /* Collapse edit mode and close before next theme. */
        send_key(w, TIKU_KEY_ESCAPE);
        surface_dengue_widget_close();
        tiku_surface_free(sheet);
    }

    tiku_theme_set(NULL);
    tiku_workspace_free(ws);
    tiku_surface_free(surf);
}

int main(int argc, char **argv)
{
    tiku_surface_t *surf = tiku_surface_new(1024, 600, TIKU_C_BACKDROP);
    tiku_workspace_t *ws = tiku_workspace_new(surf);
    tiku_rect_t area = { 0, 0, 1024, 600 };
    surface_dengue_status_t st;
    int dirty = 0;

    assert(surf != NULL && ws != NULL);

    /* 1. Open widget and check seeded NEA snapshot defaults. */
    tiku_window_t *w = surface_dengue_widget_open(ws, area, &dirty, NULL);
    assert(w != NULL && w->open);
    assert(w->frame.w == 298 && w->frame.h == 316);
    surface_dengue_widget_status(&st);
    assert(st.open == 1);
    assert(strcmp(st.postal, "119077") == 0);
    assert(strcmp(st.area, "Kent Ridge") == 0);
    assert(st.active_clusters == 16u && st.red_clusters == 3u);
    assert(st.cases_now == 48u && st.cases_prev_week == 112u && st.cases_year == 3337u);
    assert(st.nearest_dist_m > 3000u);

    tiku_workspace_draw(ws);

    /* 2. Tap Edit button to expand inline touch numeric keypad. */
    tiku_rect_t c = tiku_window_content(w);
    tap(w, c.x + c.w - 30, c.y + 58);
    assert(w->frame.h == 428);
    assert(frame_updates > 0);
    tiku_workspace_draw(ws);

    /* 3. Enter postal code "560609" via touch keypad buttons and tap Set Postal. */
    c = tiku_window_content(w);
    int pad_x = c.x + 10;
    int pad_y = c.y + 10 + 186 + 8 + 86 + 8; /* hero(186) + gap(8) + cards(86) + gap(8) */
    int pad_w = c.w - 20;
    int kw = (pad_w - 16 - 4 * 5) / 5;
    int kh = 28;
    int r1 = pad_y + 8 + kh / 2;
    int r2 = pad_y + 8 + kh + 6 + kh / 2;
    int r3 = pad_y + 8 + 2 * (kh + 6) + kh / 2;
    int col_cx[5];
    for (int i = 0; i < 5; i++) {
        col_cx[i] = pad_x + 8 + i * (kw + 5) + kw / 2;
    }
    /* Tap digits 5, 6, 0, 6, 0, 9: row1=[1,2,3,4,5], row2=[6,7,8,9,0]. */
    tap(w, col_cx[4], r1); /* 5 */
    tap(w, col_cx[0], r2); /* 6 */
    tap(w, col_cx[4], r2); /* 0 */
    tap(w, col_cx[0], r2); /* 6 */
    tap(w, col_cx[4], r2); /* 0 */
    tap(w, col_cx[3], r2); /* 9 */
    /* Tap Set Postal (right side of row 3). */
    tap(w, pad_x + pad_w - 40, r3);
    assert(w->frame.h == 316);
    surface_dengue_widget_status(&st);
    assert(strcmp(st.postal, "560609") == 0);
    assert(strcmp(st.area, "Ang Mo Kio") == 0);
    assert(strstr(st.nearest_name, "Ang Mo Kio") != NULL);
    assert(st.nearest_dist_m < 1000u);
    assert(st.nearest_cases >= 3u);

    /* 4. Reject invalid Singapore sector 74 via keypad + verify Bksp/Clear. */
    c = tiku_window_content(w);
    tap(w, c.x + 80, c.y + 58); /* Tap postal input box itself */
    assert(w->frame.h == 428);
    tap(w, pad_x + 30, r3); /* Clear */
    tap(w, col_cx[1], r2);  /* 7 */
    tap(w, col_cx[3], r1);  /* 4 */
    tap(w, col_cx[4], r2);  /* 0 */
    tap(w, col_cx[0], r1);  /* 1 */
    tap(w, col_cx[1], r1);  /* 2 */
    tap(w, col_cx[2], r1);  /* 3 */
    tap(w, pad_x + pad_w - 40, r3); /* Set Postal -> must reject sector 74 */
    assert(w->frame.h == 428);
    surface_dengue_widget_status(&st);
    assert(strcmp(st.postal, "560609") == 0);
    /* Escape cancels editing cleanly. */
    send_key(w, TIKU_KEY_ESCAPE);
    assert(w->frame.h == 316);

    /* 5. Direct physical keyboard entry updates postal to 018956 (Marina Bay). */
    send_key(w, '0');
    assert(w->frame.h == 428);
    send_key(w, '1');
    send_key(w, '8');
    send_key(w, '9');
    send_key(w, '5');
    send_key(w, '9');
    send_key(w, TIKU_KEY_BACKSPACE);
    send_key(w, '6');
    send_key(w, TIKU_KEY_RETURN);
    assert(w->frame.h == 316);
    surface_dengue_widget_status(&st);
    assert(strcmp(st.postal, "018956") == 0);
    assert(strstr(st.area, "Marina") != NULL || strstr(st.area, "Raffles") != NULL);

    /* 6. Partial snapshot merge preserves unaffected fields. */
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
    assert(st.active_clusters == 16u); /* clusters preserved! */
    assert(strcmp(st.postal, "018956") == 0);

    /* 7. MCP cluster override + case setters + close. */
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
        /* Restore realistic seeded state for preview screenshots. */
        surface_dengue_snapshot_t seeded;
        surface_dengue_seed_default(&seeded, "119077");
        (void)surface_dengue_widget_apply_snapshot(&seeded);
        render_previews(argv[2]);
    }

    printf("PASS test_dengue_widget (damage=%d, frame_updates=%d)\n",
           damage_calls, frame_updates);
    return 0;
}
