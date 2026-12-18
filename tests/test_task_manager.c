/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_task_manager.c - Task Manager tests
 *
 * Exercises process selection, accounting display and updates of the process
 * list.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "task_manager.h"
#include "task_snapshot.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int reads, omit_first, fail_read;
#if SURFACE_APP_PROCESSES
static int package_only;
#endif
static char painted[4096];

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int surface_task_snapshot(surface_task_snapshot_t *s)
{
    ++reads;
    if (fail_read) return -1;
    memset(s, 0, sizeof *s);
    s->total = (surface_task_bytes_t){2048, 4096, 8192};
    s->shared = (surface_task_bytes_t){1948, 3896, 7892};
    if (!omit_first) {
        s->rows[0].pid = 1;
        strcpy(s->rows[0].info.name, "Shell");
        ++s->count;
    }
    surface_task_row_t *r = &s->rows[s->count++];
    strcpy(r->info.name, "TikuSurface");
    r->pid = 4;
    r->has_image = r->has_reservation = r->has_worker = 1;
    r->image = (surface_task_bytes_t){100, 200, 300};
    r->reserved = 12345678;
    r->cycles = 9876543210ULL;
#if SURFACE_APP_PROCESSES
    if (package_only) {
        s->total = s->shared = (surface_task_bytes_t){0};
        r->has_image = 0;
        r->code = 1588;
        r->data = 264;
        r->package = 4187;
        r->heap_capacity = 262144;
        r->heap_used = r->heap_peak = 144064;
        r->stack_bytes = 65536;
    }
#endif
    return 0;
}

void tiku_trk_builtin_damage(tiku_window_t *w, tiku_rect_t r)
{
    assert(w->open && r.w > 0 && r.h > 0);
}

void __wrap_tiku_text_line_draw(tiku_surface_t *s, tiku_rect_t r, int face,
                                const char *line, tiku_rgb_t color)
{
    (void)s; (void)r; (void)face; (void)color;
    assert(strlen(painted) + strlen(line) + 2 < sizeof painted);
    strcat(painted, line);
    strcat(painted, "\n");
}

static void draw(tiku_window_t *w, tiku_surface_t *s)
{
    painted[0] = 0;
    w->draw(w, s, tiku_window_content(w), w->context);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    static uint32_t pixels[800 * 480];
    tiku_rect_t area = {0, 0, 800, 480};
    tiku_surface_t s = {.px = pixels, .w = 800, .h = 480, .scale = 1, .clip = area};
    void *storage = calloc(1, tiku_workspace_size());
    tiku_workspace_t *ws = tiku_workspace_init(storage, tiku_workspace_size(), &s, NULL);
    int dirty = 0;
    tiku_window_t *w = surface_task_manager_open(ws, area, &dirty, NULL);
    assert(w && dirty && surface_task_manager_open(ws, area, &dirty, NULL) == w);
    surface_task_manager_tick(0);
    draw(w, &s);
    assert(reads == 1 && strstr(painted, "Shell") && strstr(painted, "Unreported"));
    tiku_event_t key = {.type = TIKU_EVENT_KEY_DOWN, .key = TIKU_KEY_DOWN};
    assert(w->event(w, &key, NULL));
    draw(w, &s);
    assert(strstr(painted, "12345678") && strstr(painted, "9876543210"));
    assert(strstr(painted, "100 / 2048") && strstr(painted, "300 / 8192"));
    assert(w->event(w, &key, NULL));
    draw(w, &s);
    assert(strstr(painted, "1948 / 2048") && !strstr(painted, "Reserved PSRAM"));
    key.key = TIKU_KEY_UP;
    assert(w->event(w, &key, NULL));
    surface_task_manager_tick(999999);
    assert(reads == 1);
    omit_first = 1;
    surface_task_manager_tick(1000000);
    draw(w, &s);
    assert(reads == 2 && !strstr(painted, "Shell") && strstr(painted, "12345678"));
    w->minimized = 1;
    surface_task_manager_tick(2000000);
    assert(reads == 2);
    w->minimized = 0;
    fail_read = 1;
    surface_task_manager_tick(2000001);
    draw(w, &s);
    assert(strstr(painted, "unavailable") && !strstr(painted, "12345678"));
    fail_read = 0;
    surface_task_manager_tick(3000001);
    draw(w, &s);
    assert(strstr(painted, "12345678"));
    tiku_rect_t content = tiku_window_content(w);
    tiku_event_t tap = {.type = TIKU_EVENT_POINTER_DOWN, .button = 1,
                        .x = content.x + content.w - 38, .y = content.y + 15};
    assert(w->event(w, &tap, NULL));
    tap.type = TIKU_EVENT_POINTER_UP;
    assert(w->event(w, &tap, NULL));
    surface_task_manager_tick(5000000);
    assert(reads == 4);
    key.key = ' ';
    assert(w->event(w, &key, NULL));
    surface_task_manager_tick(5000001);
    assert(reads == 5);
#if SURFACE_APP_PROCESSES
    package_only = 1;
    surface_task_manager_tick(6000001);
    draw(w, &s);
    assert(!strstr(painted, "Shared / other"));
    assert(strstr(painted, "1588 B") && strstr(painted, "264 B"));
    assert(strstr(painted, "144064 / 262144 B") && strstr(painted, "4187 B"));
#endif
    int before_close = reads;
    tiku_workspace_close(ws, w);
    surface_task_manager_tick(5000000);
    assert(reads == before_close);
    tiku_workspace_deinit(ws);
    free(storage);
    puts("Task Manager: footprints, unavailable counters, selection and refresh passed");
    return 0;
}
