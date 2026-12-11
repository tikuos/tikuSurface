/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * ra8p1_display.c - frame-boundary handoff to the EK-RA8P1 LCD.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "display.h"
#include "runtime.h"
#include <arch/ra8p1/tiku_cache_arch.h>
#include <arch/ra8p1/tiku_glcdc_arch.h>

static uint16_t *buffers[2];
static uint64_t pending_token;
static uint64_t pending_since;
static unsigned front_index;
static unsigned closing;

int surface_os_display_open(uint16_t *front, uint16_t *back)
{
    if (!surface_os_in_owner() || buffers[0] || !front || !back || front == back) {
        return 0;
    }
    tiku_ra8p1_dcache_clean(front, SURFACE_SCANOUT_BYTES);
    if (tiku_glcdc_arch_running() || tiku_glcdc_arch_panel_start(front) != TIKU_GLCDC_OK) {
        return 0;
    }
    buffers[0] = front;
    buffers[1] = back;
    return 1;
}

int surface_os_display_submit(unsigned back, unsigned x, unsigned y,
    unsigned w, unsigned h, uint64_t token)
{
    if (!surface_os_in_owner() || !buffers[0] || closing || !token ||
        back > 1 || back == front_index || !w || !h || x >= SURFACE_DESKTOP_W ||
        y >= SURFACE_DESKTOP_H || w > SURFACE_DESKTOP_W - x ||
        h > SURFACE_DESKTOP_H - y) {
        return SURFACE_SCANOUT_REFUSED;
    }
    if (pending_token || tiku_glcdc_arch_rebind_pending()) {
        return SURFACE_SCANOUT_BUSY;
    }
    tiku_ra8p1_dcache_clean(buffers[back] + y * SURFACE_DESKTOP_W,
                           h * SURFACE_DESKTOP_W * sizeof(uint16_t));
    if (tiku_glcdc_arch_rebind(buffers[back]) != TIKU_GLCDC_OK) {
        return SURFACE_SCANOUT_REFUSED;
    }
    pending_token = token;
    pending_since = surface_os_time();
    return SURFACE_SCANOUT_OK;
}

int surface_os_display_poll(uint64_t token)
{
    if (!surface_os_in_owner() || !token || token != pending_token || closing) {
        return SURFACE_SCANOUT_REFUSED;
    }
    if (tiku_glcdc_arch_rebind_pending()) {
        return surface_os_time() - pending_since < 100000U ?
            SURFACE_SCANOUT_BUSY : SURFACE_SCANOUT_REFUSED;
    }
    front_index ^= 1U;
    pending_token = 0;
    return SURFACE_SCANOUT_OK;
}

int surface_os_display_health(void)
{
    return buffers[0] && tiku_glcdc_arch_running();
}

#if SURFACE_NATIVE_DESKTOP
int surface_os_display_amend(unsigned buffer, unsigned x, unsigned y,
    unsigned w, unsigned h)
{
    if (!surface_os_in_owner() || !buffers[0] || closing || pending_token ||
        buffer != front_index || !w || !h || x >= SURFACE_DESKTOP_W ||
        y >= SURFACE_DESKTOP_H || w > SURFACE_DESKTOP_W - x ||
        h > SURFACE_DESKTOP_H - y) return 0;
    tiku_ra8p1_dcache_clean(buffers[buffer] + y * SURFACE_DESKTOP_W,
                           h * SURFACE_DESKTOP_W * sizeof(uint16_t));
    return 1;
}

int surface_os_display_convert(unsigned back, const void *pixels, unsigned stride,
    unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)back;
    (void)pixels;
    (void)stride;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    return SURFACE_SCANOUT_REFUSED;
}

int surface_os_display_convert_poll(void) { return SURFACE_SCANOUT_REFUSED; }
int surface_os_display_convert_wakes(void) { return 0; }
void surface_os_display_convert_stats(uint32_t *jobs, uint32_t *failed,
    uint32_t *wakes, uint32_t *last_us)
{
    *jobs = *failed = *wakes = *last_us = 0;
}

int surface_os_display_paint(uint32_t *pixels, unsigned stride, const uint32_t *source,
    unsigned src_stride, unsigned width, unsigned height, uint32_t color)
{
    (void)pixels;
    (void)stride;
    (void)source;
    (void)src_stride;
    (void)width;
    (void)height;
    (void)color;
    return 0;
}

int surface_os_display_paint_poll(void) { return SURFACE_SCANOUT_REFUSED; }
#endif

int surface_os_display_close(void)
{
    if (!surface_os_in_owner()) {
        return 0;
    }
    if (!buffers[0]) {
        return 1;
    }
    if (!closing) {
        tiku_glcdc_arch_panel_stop();
        closing = 1;
    }
    if (tiku_glcdc_arch_running()) {
        return 0;
    }
    buffers[0] = buffers[1] = NULL;
    pending_token = 0;
    front_index = closing = 0;
    return 1;
}
