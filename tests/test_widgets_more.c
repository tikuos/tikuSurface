/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_widgets_more.c - Desktop widget tests
 *
 * Exercises the ten time, desk and ambient widgets and can capture their
 * rendered windows.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "bridge.h"
#include "widgets_more.h"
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
static uint32_t mock_heap_bytes = 6400u * 1024u;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t rect)
{
    (void)w;
    (void)rect;
    damage_calls++;
}

void surface_desktop_memory(surface_desktop_memory_t *m)
{
    memset(m, 0, sizeof *m);
    m->heap = mock_heap_bytes;
}

static void tap(tiku_window_t *w, int x, int y)
{
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                        .x = x, .y = y };
    assert(w && w->event);
    w->event(w, &ev, NULL);
    ev.type = TIKU_EVENT_POINTER_UP;
    w->event(w, &ev, NULL);
}

static void stroke(tiku_window_t *w, int x0, int y0, int x1, int y1)
{
    tiku_event_t ev = { .type = TIKU_EVENT_POINTER_DOWN, .button = 1u,
                        .x = x0, .y = y0 };
    w->event(w, &ev, NULL);
    ev.type = TIKU_EVENT_POINTER_MOVE;
    for (int i = 1; i <= 8; i++) {
        ev.x = x0 + ((x1 - x0) * i) / 8;
        ev.y = y0 + ((y1 - y0) * i) / 8;
        w->event(w, &ev, NULL);
    }
    ev.type = TIKU_EVENT_POINTER_UP;
    ev.x = x1;
    ev.y = y1;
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

static void render_sheets(const char *dir)
{
    static const char *const tnames[3] = { "light", "dark", "mono" };
    tiku_surface_t *surf = tiku_surface_new(1024, 660, TIKU_C_BACKDROP);
    tiku_workspace_t *ws = tiku_workspace_new(surf);
    tiku_rect_t area = { 0, 0, 1024, 660 };
    int dirty = 0;
    char path[256];

    assert(surf && ws);
    /* Reset rich preview state before rendering sheets. */
    surface_pomodoro_widget_set_mode(0);
    surface_pomodoro_widget_set_remaining(19 * 60 + 24);
    surface_pomodoro_widget_set_completed(3);
    surface_pomodoro_widget_action(1);
    surface_worldclock_widget_set_24h(1);
    (void)surface_worldclock_widget_set_cities("Singapore:+8 London:+0 New_York:-5 Tokyo:+9");
    (void)surface_timer_widget_apply_set("1:125:Tea");
    (void)surface_timer_widget_apply_set("2:300:Break");
    (void)surface_timer_widget_apply_set("3:600:Bench");
    (void)surface_timer_widget_apply_action("start:1");
    surface_stopwatch_widget_action(2);
    surface_stopwatch_widget_action(1);
    surface_stopwatch_widget_tick(1000000);
    surface_stopwatch_widget_tick(13450000);
    surface_stopwatch_widget_action(4);
    surface_stopwatch_widget_tick(31820000);
    surface_stopwatch_widget_action(4);
    (void)surface_todo_widget_set_items("[x] Check board telemetry; [ ] Review pull requests; [x] Calibrate touch; [ ] Water desk plants; [ ] Prepare live demo");
    (void)surface_counter_widget_set_slots("Water:6:8 Coffee:2:3 Breaks:3:6 Builds:14:20");
    surface_counter_widget_set_active(1);
    surface_media_widget_set_title("Midnight Groove");
    surface_media_widget_set_artist("Tiku Radio - Lo-Fi");
    surface_media_widget_set_progress(102, 238);
    surface_media_widget_set_volume(72);
    surface_media_widget_set_state(1);
    surface_smarthome_widget_set_room("Studio");
    surface_smarthome_widget_set_climate(23, 48, 510);
    (void)surface_smarthome_widget_set_devices("Desk_Lamp:1:80 Ceiling:0:0 Air_Con:1:65 Desk_Fan:0:0");
    surface_telemetry_widget_set_channel(1);
    surface_telemetry_widget_set_label("Power Draw");
    surface_telemetry_widget_set_unit("W");
    surface_telemetry_widget_clear();
    {
        static const int pts[] = { 38, 42, 41, 47, 53, 50, 58, 62, 57, 65, 69, 64, 71 };
        for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
            surface_telemetry_widget_push(pts[i]);
        }
    }

    /* Sheet A: 5 widgets (Pomodoro, World Clock, Timers, Stopwatch, Checklist). */
    tiku_window_t *w1 = surface_pomodoro_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w2 = surface_worldclock_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w3 = surface_timer_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w4 = surface_stopwatch_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w5 = surface_todo_widget_open(ws, area, &dirty, NULL);
    w1->frame.x = 20;  w1->frame.y = 14;
    w2->frame.x = 296; w2->frame.y = 14;
    w3->frame.x = 588; w3->frame.y = 14;
    w4->frame.x = 20;  w4->frame.y = 316;
    w5->frame.x = 296; w5->frame.y = 316;
    tiku_workspace_deactivate(ws, w5);

    for (int t = 0; t < 3; t++) {
        tiku_theme_set(t == 1 ? tiku_theme_dark()
                     : t == 2 ? tiku_theme_mono() : NULL);
        tiku_fill(surf, area, TIKU_C_BACKDROP);
        tiku_workspace_draw(ws);
        snprintf(path, sizeof path, "%s/widgets_a_%s.ppm", dir, tnames[t]);
        save_ppm(surf, path);
    }
    surface_pomodoro_widget_close();
    surface_worldclock_widget_close();
    surface_timer_widget_close();
    surface_stopwatch_widget_close();
    surface_todo_widget_close();

    /* Sheet B: 5 widgets (Tally, Sketchpad, Now Playing, Smart Home, Telemetry). */
    tiku_window_t *w6 = surface_counter_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w7 = surface_sketch_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w8 = surface_media_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w9 = surface_smarthome_widget_open(ws, area, &dirty, NULL);
    tiku_window_t *w10 = surface_telemetry_widget_open(ws, area, &dirty, NULL);
    w6->frame.x = 16;  w6->frame.y = 14;
    w7->frame.x = 304; w7->frame.y = 14;
    w8->frame.x = 608; w8->frame.y = 14;
    w9->frame.x = 20;  w9->frame.y = 324;
    w10->frame.x = 324; w10->frame.y = 324;

    /* Draw a small smiling doodle on Sketchpad so rendered preview shines. */
    tiku_rect_t sc = tiku_window_content(w7);
    surface_sketch_widget_set_color(1);
    surface_sketch_widget_set_brush(2);
    stroke(w7, sc.x + 50, sc.y + 80, sc.x + 120, sc.y + 150);
    surface_sketch_widget_set_color(2);
    stroke(w7, sc.x + 120, sc.y + 150, sc.x + 210, sc.y + 80);
    surface_sketch_widget_set_color(3);
    stroke(w7, sc.x + 60, sc.y + 175, sc.x + 215, sc.y + 175);
    tiku_workspace_deactivate(ws, w10);

    for (int t = 0; t < 3; t++) {
        tiku_theme_set(t == 1 ? tiku_theme_dark()
                     : t == 2 ? tiku_theme_mono() : NULL);
        tiku_fill(surf, area, TIKU_C_BACKDROP);
        tiku_workspace_draw(ws);
        snprintf(path, sizeof path, "%s/widgets_b_%s.ppm", dir, tnames[t]);
        save_ppm(surf, path);
    }
    surface_counter_widget_close();
    surface_sketch_widget_close();
    surface_media_widget_close();
    surface_smarthome_widget_close();
    surface_telemetry_widget_close();
    tiku_theme_set(NULL);
    tiku_workspace_free(ws);
    tiku_surface_free(surf);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    tiku_surface_t *surf = tiku_surface_new(1024, 660, TIKU_C_BACKDROP);
    tiku_workspace_t *ws = tiku_workspace_new(surf);
    tiku_rect_t area = { 0, 0, 1024, 660 };
    int dirty = 0;

    assert(surf && ws);

    /* 1. Pomodoro: mode switch, countdown completion, session count, touch tap. */
    {
        surface_pomodoro_status_t st;
        tiku_window_t *w = surface_pomodoro_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        surface_pomodoro_widget_set_mode(0);
        surface_pomodoro_widget_set_remaining(3);
        surface_pomodoro_widget_action(1);
        surface_pomodoro_widget_tick(1000000);
        surface_pomodoro_widget_tick(4500000);
        surface_pomodoro_widget_status(&st);
        assert(st.open == 1 && st.state == 3 && st.remaining_sec == 0 && st.completed == 1);
        tiku_workspace_draw(ws);
        /* Tap Start/Again button at bottom-left. */
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + 40, r.y + r.h - 20);
        surface_pomodoro_widget_status(&st);
        assert(st.state == 1 && st.remaining_sec == 1500);
        surface_pomodoro_widget_close();
    }

    /* 2. World Clock: validators, custom cities, 12h/24h toggle via touch. */
    {
        surface_worldclock_status_t st;
        tiku_window_t *w = surface_worldclock_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        assert(!surface_worldclock_validate_cities("BadOffset", 9u));
        assert(!surface_worldclock_validate_cities("A:+99", 5u));
        assert(surface_worldclock_validate_cities("SGP:+8 DEL:+5:30 NYC:-5", 23u));
        assert(surface_worldclock_widget_set_cities("SGP:+8 DEL:+5:30 NYC:-5"));
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + r.w - 30, r.y + 18);
        surface_worldclock_widget_status(&st);
        assert(st.open == 1 && st.count == 3 && st.use_24h == 0);
        assert(strstr(st.cities, "DEL:+5:30") != NULL);
        tiku_workspace_draw(ws);
        surface_worldclock_widget_close();
    }

    /* 3. Timers: 3 independent countdown slots, preset tap, completion. */
    {
        surface_timer_status_t st;
        tiku_window_t *w = surface_timer_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        assert(!surface_timer_validate_set("4:10:Bad", 8u));
        assert(!surface_timer_validate_action("boom:1", 6u));
        assert(surface_timer_widget_apply_set("1:2:Tea"));
        assert(surface_timer_widget_apply_action("start:1"));
        surface_timer_widget_tick(1000000);
        surface_timer_widget_tick(3500000);
        surface_timer_widget_status(&st);
        assert(st.open == 1 && st.done_count == 1 && strstr(st.slots, "Tea:0/2:done") != NULL);
        tiku_workspace_draw(ws);
        surface_timer_widget_close();
    }

    /* 4. Stopwatch: start, elapsed ticks, lap recording, reset. */
    {
        surface_stopwatch_status_t st;
        tiku_window_t *w = surface_stopwatch_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        surface_stopwatch_widget_action(1);
        surface_stopwatch_widget_tick(1000000);
        surface_stopwatch_widget_tick(2250000);
        surface_stopwatch_widget_action(4);
        surface_stopwatch_widget_tick(3500000);
        surface_stopwatch_widget_action(4);
        surface_stopwatch_widget_status(&st);
        assert(st.open == 1 && st.state == 1 && st.elapsed_ms == 2500u && st.lap_count == 2);
        tiku_workspace_draw(ws);
        surface_stopwatch_widget_action(2);
        surface_stopwatch_widget_status(&st);
        assert(st.state == 0 && st.elapsed_ms == 0u && st.lap_count == 0);
        surface_stopwatch_widget_close();
    }

    /* 5. Checklist: items replace, touch row toggle, add, clear_done. */
    {
        surface_todo_status_t st;
        tiku_window_t *w = surface_todo_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        assert(surface_todo_widget_set_items("[ ] One; [x] Two"));
        assert(surface_todo_widget_add("Three"));
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + 60, r.y + 52); /* Toggle row 0 ("One") to checked. */
        surface_todo_widget_status(&st);
        assert(st.count == 3 && st.done_count == 2);
        surface_todo_widget_clear_done();
        surface_todo_widget_status(&st);
        assert(st.count == 1 && st.done_count == 0 && strstr(st.items, "Three") != NULL);
        tiku_workspace_draw(ws);
        surface_todo_widget_close();
    }

    /* 6. Tally Counter: touch + button, step switching, VFS slots. */
    {
        surface_counter_status_t st;
        tiku_window_t *w = surface_counter_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        assert(!surface_counter_validate_slots("BadSlot", 7u));
        assert(surface_counter_widget_set_slots("Water:4:8 Reps:10:20"));
        surface_counter_widget_set_active(1);
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + 150, r.y + 180); /* Big + button. */
        surface_counter_widget_status(&st);
        assert(st.value == 5 && st.goal == 8);
        tiku_workspace_draw(ws);
        surface_counter_widget_close();
    }

    /* 7. Touch Sketchpad: finger stroke increments strokes, clear resets. */
    {
        surface_sketch_status_t st;
        tiku_window_t *w = surface_sketch_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        tiku_rect_t r = tiku_window_content(w);
        surface_sketch_widget_set_color(2);
        surface_sketch_widget_set_brush(2);
        stroke(w, r.x + 40, r.y + 80, r.x + 160, r.y + 140);
        surface_sketch_widget_status(&st);
        assert(st.color == 2 && st.brush == 2 && st.strokes == 1u);
        tiku_workspace_draw(ws);
        surface_sketch_widget_clear();
        surface_sketch_widget_status(&st);
        assert(st.strokes == 0u);
        surface_sketch_widget_close();
    }

    /* 8. Now Playing: progress tick, touch transport records command, volume tap. */
    {
        surface_media_status_t st;
        tiku_window_t *w = surface_media_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        surface_media_widget_set_title("Synth Drift");
        surface_media_widget_set_artist("Tiku FM");
        surface_media_widget_set_progress(10, 120);
        surface_media_widget_set_state(1);
        surface_media_widget_tick(1000000);
        surface_media_widget_tick(3500000);
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + r.w - 30, r.y + 140); /* Next button. */
        surface_media_widget_status(&st);
        assert(strcmp(st.command, "next") == 0 && st.pos_sec == 0);
        tap(w, r.x + 56 + (r.w - 108) / 2, r.y + 180); /* Mid volume bar ~50%. */
        surface_media_widget_status(&st);
        assert(st.volume >= 45 && st.volume <= 55);
        tiku_workspace_draw(ws);
        surface_media_widget_close();
    }

    /* 9. Smart Home: climate + devices validation, touch tile toggle, all_off. */
    {
        surface_smarthome_status_t st;
        tiku_window_t *w = surface_smarthome_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        int t = 0, h = 0, c = 0;
        assert(surface_smarthome_validate_climate("24:55:620", 9u, &t, &h, &c));
        assert(t == 24 && h == 55 && c == 620);
        surface_smarthome_widget_set_climate(t, h, c);
        assert(surface_smarthome_widget_set_devices("Lamp:1:80 AC:0:0 Fan:0:0 LED:1:40"));
        tiku_rect_t r = tiku_window_content(w);
        tap(w, r.x + 40, r.y + 110); /* Toggle tile 0 ("Lamp") off. */
        surface_smarthome_widget_status(&st);
        assert(st.active_count == 1);
        assert(surface_smarthome_widget_toggle("all_off"));
        surface_smarthome_widget_status(&st);
        assert(st.active_count == 0);
        tiku_workspace_draw(ws);
        surface_smarthome_widget_close();
    }

    /* 10. Telemetry Sparkline: live heap tick + custom VFS push & clear. */
    {
        surface_telemetry_status_t st;
        tiku_window_t *w = surface_telemetry_widget_open(ws, area, &dirty, NULL);
        assert(w && w->auto_hide_tab == 1);
        surface_telemetry_widget_set_channel(0);
        mock_heap_bytes = 7168u * 1024u;
        surface_telemetry_widget_tick(2000000);
        surface_telemetry_widget_status(&st);
        assert(st.channel == 0 && st.latest == 7168);
        surface_telemetry_widget_set_channel(1);
        surface_telemetry_widget_set_label("Power");
        surface_telemetry_widget_set_unit("W");
        surface_telemetry_widget_clear();
        surface_telemetry_widget_push(12);
        surface_telemetry_widget_push(48);
        surface_telemetry_widget_push(30);
        surface_telemetry_widget_status(&st);
        assert(st.channel == 1 && st.count == 3 && st.latest == 30 &&
               st.min_val == 12 && st.max_val == 48);
        tiku_workspace_draw(ws);
        surface_telemetry_widget_close();
    }

    tiku_workspace_free(ws);
    tiku_surface_free(surf);

    if (argc == 3 && strcmp(argv[1], "--render") == 0) {
        render_sheets(argv[2]);
    }
    printf("PASS widgets_more: all 10 touch widgets verified (damage_calls=%d)\n",
           damage_calls);
    return 0;
}
