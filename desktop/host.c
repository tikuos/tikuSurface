/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * host.c - Desktop display and input
 *
 * Connects the shell's host calls to the panel, touch input and presentation
 * services on TikuOS.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_host.h"
#include "bridge.h"
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

/*
 * The desktop waits for presentation before reusing pixels in the damaged
 * rectangle. Consecutive pointer moves coalesce to the latest position.
 */

struct tiku_host {
    int width, height;
    uint64_t frames, bytes, rectangles;
    int x, y;
    uint32_t pointer_seq;
    int pressed;
    uint64_t motion_until_us;
    const tiku_surface_t *surface;
};

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static struct tiku_host panel;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

tiku_host_t *tiku_host_open(int width, int height, const char *title)
{
    (void)title;
    if (width != SURFACE_DESKTOP_W || height != SURFACE_DESKTOP_H) return NULL;
    memset(&panel, 0, sizeof panel);
    panel.width = width;
    panel.height = height;
    return &panel;
}

void tiku_host_close(tiku_host_t *host)
{
    if (host != NULL) host->surface = NULL;
}
void tiku_host_cancel_composition(tiku_host_t *host) { (void)host; }
void tiku_host_text_rect(tiku_host_t *host, tiku_rect_t rect) { (void)host; (void)rect; }
int tiku_host_scale(const tiku_host_t *host) { (void)host; return 1; }
void tiku_host_set_title(tiku_host_t *host, const char *title) { (void)host; (void)title; }
void tiku_host_set_fullscreen(tiku_host_t *host, int on) { (void)host; (void)on; }
void tiku_host_set_cursor(tiku_host_t *host, int kind) { if (host) surface_desktop_cursor_shape(kind); }
void tiku_host_set_resize_cursor(tiku_host_t *host, int enabled) { tiku_host_set_cursor(host, enabled ? TIKU_CURSOR_RESIZE_DIAG : TIKU_CURSOR_ARROW); }

int tiku_host_present_in(tiku_host_t *host, const tiku_surface_t *surface,
                         const tiku_rect_t *bounds)
{
    tiku_rect_t r = {0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H};

    if (host == NULL || surface == NULL || surface->w != host->width ||
        surface->h != host->height) {
        return -1;
    }
    if (bounds != NULL) {
        int x0 = bounds->x < 0 ? 0 : bounds->x, y0 = bounds->y < 0 ? 0 : bounds->y;
        int x1 = bounds->x + bounds->w, y1 = bounds->y + bounds->h;

        if (x1 > SURFACE_DESKTOP_W) x1 = SURFACE_DESKTOP_W;
        if (y1 > SURFACE_DESKTOP_H) y1 = SURFACE_DESKTOP_H;
        if (x1 <= x0 || y1 <= y0) return 0;
        r = (tiku_rect_t){x0, y0, x1 - x0, y1 - y0};
    }
    host->surface = surface;
    int result = surface_desktop_present(surface, r);
    if (result != 0) return result;
    host->frames++;
    host->rectangles++;
    host->bytes += (uint64_t)r.w * (uint64_t)r.h * 4u;
    return result;
}

uint64_t surface_desktop_presented_frames(void)
{
    return panel.frames;
}

/** @brief Report live desktop dimensions and last global pointer position. */
int surface_host_screen_info(int *w, int *h, int *px, int *py, uint32_t *seq)
{
    if (panel.width <= 0 || panel.height <= 0) return 0;
    if (w != NULL) *w = panel.width;
    if (h != NULL) *h = panel.height;
    if (px != NULL) *px = panel.x;
    if (py != NULL) *py = panel.y;
    if (seq != NULL) *seq = panel.pointer_seq;
    return 1;
}

/** @brief Sample a rectangular pixel patch from the live desktop surface. */
int surface_host_sample_rect(int x0, int y0, int w, int h,
                             uint32_t *out, uint8_t *valid)
{
    const tiku_surface_t *s = panel.surface;
    int scale, stride;

    if (s == NULL || s->px == NULL || out == NULL || w <= 0 || h <= 0) return 0;
    scale = s->scale > 0 ? s->scale : 1;
    stride = s->stride > 0 ? s->stride : s->w * scale;
    for (int dy = 0; dy < h; dy++) {
        int sy = y0 + dy;
        for (int dx = 0; dx < w; dx++) {
            int sx = x0 + dx;
            size_t idx = (size_t)dy * (size_t)w + (size_t)dx;

            if (sx < 0 || sy < 0 || sx >= s->w || sy >= s->h) {
                out[idx] = 0u;
                if (valid != NULL) valid[idx] = 0u;
            } else {
                size_t pos = (size_t)(sy * scale) * (size_t)stride +
                             (size_t)(sx * scale);
                out[idx] = s->px[pos] & 0x00ffffffu;
                if (valid != NULL) valid[idx] = 1u;
            }
        }
    }
    return 1;
}

int tiku_host_present(tiku_host_t *host, const tiku_surface_t *surface)
{
    return tiku_host_present_in(host, surface, NULL);
}

int tiku_host_events_queued(tiku_host_t *host)
{
    (void)host;
    return surface_desktop_input_ready(NULL);
}

void tiku_host_wait(tiku_host_t *host, int64_t timeout_us)
{
    (void)host;
    surface_desktop_hash_poll();
    surface_desktop_bridge.waits++;
    if (timeout_us <= 0) timeout_us = 1;
    if (timeout_us > 60000000) timeout_us = 60000000;
    surface_os_desktop_wait(surface_desktop_input_ready, NULL, (uint64_t)timeout_us);
}

int surface_host_motion_recent(uint64_t now_us)
{
    return now_us < panel.motion_until_us;
}

int tiku_host_poll(tiku_host_t *host, tiku_event_t *event)
{
    if (host == NULL || event == NULL) return 0;
    int source = surface_desktop_input(event);
    if (source <= 0) return 0;
    if (event->type == TIKU_EVENT_POINTER_DOWN) host->pressed = 1;
    if (event->type == TIKU_EVENT_POINTER_UP) host->pressed = 0;
    if (event->type == TIKU_EVENT_WHEEL || event->type == TIKU_EVENT_PINCH ||
        (event->type == TIKU_EVENT_POINTER_MOVE && host->pressed)) {
        host->motion_until_us = (uint64_t)event->time_us + 120000u;
    }
    if (event->type == TIKU_EVENT_POINTER_DOWN || event->type == TIKU_EVENT_POINTER_UP ||
        event->type == TIKU_EVENT_POINTER_MOVE) {
        surface_desktop_pointer_source(source == 2);
        host->x = event->x;
        host->y = event->y;
        host->pointer_seq++;
    }
    return 1;
}

int tiku_host_pointer(tiku_host_t *host, int *x, int *y, unsigned *modifiers)
{
    if (host == NULL) return 0;
    if (x != NULL) *x = host->x;
    if (y != NULL) *y = host->y;
    if (modifiers != NULL) *modifiers = 0;
    return 1;
}

void tiku_host_present_stats(tiku_host_t *host, uint64_t *frames, uint64_t *bytes,
                             uint64_t *rectangles)
{
    if (frames != NULL) *frames = host ? host->frames : 0;
    if (bytes != NULL) *bytes = host ? host->bytes : 0;
    if (rectangles != NULL) *rectangles = host ? host->rectangles : 0;
}

int tiku_host_show(const tiku_surface_t *s, const char *title)
{
    (void)s; (void)title;
    return -1;
}

int tiku_host_access(tiku_host_t *host, uint32_t window, tiku_access_tree_t *tree, int x,
                     int y, int focused, tiku_access_action_fn action, void *context)
{
    (void)host; (void)window; (void)tree; (void)x; (void)y; (void)focused;
    (void)action; (void)context;
    return -1;
}

int tiku_host_print(tiku_host_t *host, uint64_t request, const void *pdf, size_t bytes,
                    const char *title, tiku_print_done_fn done, void *context)
{
    (void)host; (void)request; (void)pdf; (void)bytes; (void)title; (void)done;
    (void)context;
    return -1;
}

void tiku_host_print_cancel(tiku_host_t *host, uint64_t request) { (void)host; (void)request; }

void tiku_host_observe(const tiku_host_t *host, tiku_host_observation_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    strcpy(out->backend, "tikuos");
    if (host == NULL) return;
    out->available = 1;
    out->scale = 1;
    out->logical_width = out->native_width = host->width;
    out->logical_height = out->native_height = host->height;
    out->fullscreen = out->mapped = 1;
}

size_t tiku_host_print_observe(tiku_host_t *host, tiku_print_job_observation_t *out,
                               size_t capacity)
{
    (void)host; (void)out; (void)capacity;
    return 0;
}
