/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ra8p1_display.c - RA8P1 LCD presentation
 *
 * Hands the completed display buffer to the EK-RA8P1 LCD at a frame boundary.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "display.h"
#include "runtime.h"
#include <arch/ra8p1/tiku_cache_arch.h>
#include <arch/ra8p1/tiku_glcdc_arch.h>
#if (TIKU_HAS_DRW + 0)
#include <arch/ra8p1/tiku_drw_arch.h>
#include <string.h>
#endif

static uint16_t *buffers[2];
static uint64_t pending_token;
static uint64_t pending_since;
static unsigned front_index;
static unsigned closing;

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

#if (TIKU_HAS_DRW + 0)
enum { DRAW_IDLE, DRAW_PAINT, DRAW_CONVERT };
enum { DRAW_FILL = 1u, DRAW_COPY = 2u, DRAW_RGB565 = 4u };
static unsigned capabilities;
static volatile unsigned drawing;
static uint64_t conversion_since;
static uint32_t conversions, failed, conversion_us;
static volatile uint32_t conversion_wakes;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Wake the display owner after a display-list interrupt. */
static void draw_ready(void)
{
    if (drawing == DRAW_CONVERT) ++conversion_wakes;
    surface_os_poll_isr();
}

/** @brief Compare a small startup draw with the desktop's pixel format. */
static int probe_draw(tiku_drw_job_t job)
{
    if (tiku_drw_arch_submit(&job, NULL) != TIKU_DRW_OK) return 0;
    int rc;
    do { rc = tiku_drw_arch_poll(); } while (rc == TIKU_DRW_PENDING);
    return rc == TIKU_DRW_OK;
}

/** @brief Check each operation in a scratch area of the unused back buffer. */
static unsigned probe_accelerator(uint16_t *back)
{
    if (tiku_drw_arch_init() != TIKU_DRW_OK) return 0;
    static const uint32_t pattern[] = {
        0x00192335u, 0xfe0f82fau, 0x800001ffu, 0xfffffffeu,
        0xdeadbeefu, 0xfff80107u, 0x80c3fe17u, 0x00ffffffu, 0x0133a092u,
    };
    uint32_t *source = (uint32_t *)(void *)back + 1;
    uint32_t *out = source + 16;
    uint16_t *rgb = back + 65;
    const unsigned count = 9;
    unsigned checked = 0;
    const uint32_t fill = 0xa57893d6u;
    memcpy(source, pattern, sizeof pattern);
    memset(out, 0, count * sizeof *out);
    memset(rgb, 0, count * sizeof *rgb);
    tiku_drw_job_t job = {.dst = out, .color = fill, .width = 4, .height = 2,
                          .dst_pitch = 5, .format = TIKU_DRW_XRGB8888};
    if (probe_draw(job)) {
        const uint32_t expected[] = {fill, fill, fill, fill, 0, fill, fill, fill, fill};
        if (!memcmp(out, expected, sizeof expected)) checked |= DRAW_FILL;
    }
    memset(out, 0, count * sizeof *out);
    job.src = source;
    job.src_pitch = 5;
    if (probe_draw(job)) {
        uint32_t expected[9];
        memcpy(expected, pattern, sizeof expected);
        expected[4] = 0;
        if (!memcmp(out, expected, sizeof expected)) checked |= DRAW_COPY;
    }
    job.dst = rgb;
    job.format = TIKU_DRW_RGB565;
    if (probe_draw(job)) {
        uint16_t expected[9] = {0};
        for (unsigned i = 0; i < count; ++i) {
            uint32_t c = pattern[i];
            if (i == 4) continue;
            expected[i] = (uint16_t)(((c >> 8) & 0xf800u) |
                                     ((c >> 5) & 0x07e0u) | ((c >> 3) & 0x1fu));
        }
        if (!memcmp(rgb, expected, sizeof expected)) checked |= DRAW_RGB565;
    }
    memset(source, 0, sizeof pattern);
    memset(out, 0, count * sizeof *out);
    memset(rgb, 0, count * sizeof *rgb);
    return checked;
}

/** @brief Retain the named operation until DRW returns its buffers. */
static int start_draw(const tiku_drw_job_t *job, unsigned kind)
{
    if (drawing != DRAW_IDLE) return 0;
    drawing = kind;
    if (tiku_drw_arch_submit(job, draw_ready) == TIKU_DRW_OK) return 1;
    drawing = DRAW_IDLE;
    return 0;
}

static int poll_draw(unsigned kind)
{
    if (!surface_os_in_owner() || drawing != kind) return SURFACE_SCANOUT_REFUSED;
    int rc = tiku_drw_arch_poll();
    if (rc == TIKU_DRW_PENDING) return SURFACE_SCANOUT_BUSY;
    drawing = DRAW_IDLE;
    return rc == TIKU_DRW_OK ? SURFACE_SCANOUT_OK : SURFACE_SCANOUT_ERROR;
}
#endif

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
#if (TIKU_HAS_DRW + 0)
    capabilities = probe_accelerator(back);
#endif
    return 1;
}

/** @brief Publish the cache lines touched by the scanout rectangle. */
static void clean_scanout(uint16_t *frame, unsigned x, unsigned y, unsigned w, unsigned h)
{
    uint16_t *row = frame + (size_t)y * SURFACE_DESKTOP_W + x;
    if (w == SURFACE_DESKTOP_W) {
        tiku_ra8p1_dcache_clean(row, (size_t)w * h * sizeof *row);
        return;
    }
    for (unsigned i = 0; i < h; i++) {
        tiku_ra8p1_dcache_clean(row + (size_t)i * SURFACE_DESKTOP_W, w * sizeof *row);
    }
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
#if (TIKU_HAS_DRW + 0)
    if (drawing == DRAW_CONVERT) return SURFACE_SCANOUT_BUSY;
#endif
    clean_scanout(buffers[back], x, y, w, h);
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
    clean_scanout(buffers[buffer], x, y, w, h);
    return 1;
}

int surface_os_display_convert(unsigned back, const void *pixels, unsigned stride,
    unsigned x, unsigned y, unsigned w, unsigned h)
{
#if (TIKU_HAS_DRW + 0)
    if (!(capabilities & DRAW_RGB565) || !surface_os_in_owner() || !buffers[0] || closing ||
        pending_token || drawing != DRAW_IDLE || back > 1 || back == front_index ||
        !pixels || ((uintptr_t)pixels & 3u) || (stride & 3u) ||
        stride / 4u < SURFACE_DESKTOP_W || stride / 4u > 16383u ||
        x >= SURFACE_DESKTOP_W || y >= SURFACE_DESKTOP_H ||
        !w || !h || w > SURFACE_DESKTOP_W - x || h > SURFACE_DESKTOP_H - y ||
        w * h < 1024u) return SURFACE_SCANOUT_REFUSED;

    tiku_drw_job_t job = {
        .dst = buffers[back] + (size_t)y * SURFACE_DESKTOP_W + x,
        .src = (const uint32_t *)((const uint8_t *)pixels + (size_t)y * stride) + x,
        .width = w, .height = h, .dst_pitch = SURFACE_DESKTOP_W,
        .src_pitch = stride / 4u, .format = TIKU_DRW_RGB565,
    };
    conversion_since = surface_os_time();
    if (start_draw(&job, DRAW_CONVERT)) {
        ++conversions;
        return SURFACE_SCANOUT_OK;
    }
    ++failed;
#else
    (void)back;
    (void)pixels;
    (void)stride;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
#endif
    return SURFACE_SCANOUT_REFUSED;
}

int surface_os_display_convert_poll(void)
{
#if (TIKU_HAS_DRW + 0)
    int rc = poll_draw(DRAW_CONVERT);
    if (rc == SURFACE_SCANOUT_OK || rc == SURFACE_SCANOUT_ERROR) {
        conversion_us = (uint32_t)(surface_os_time() - conversion_since);
        if (rc == SURFACE_SCANOUT_ERROR) ++failed;
    }
    return rc;
#else
    return SURFACE_SCANOUT_REFUSED;
#endif
}

int surface_os_display_convert_wakes(void)
{
#if (TIKU_HAS_DRW + 0)
    return (capabilities & DRAW_RGB565) != 0;
#else
    return 0;
#endif
}

void surface_os_display_convert_stats(uint32_t *jobs, uint32_t *errors,
    uint32_t *wakes, uint32_t *last_us)
{
#if (TIKU_HAS_DRW + 0)
    *jobs = conversions;
    *errors = failed;
    *wakes = conversion_wakes;
    *last_us = conversion_us;
#else
    *jobs = *errors = *wakes = *last_us = 0;
#endif
}

int surface_os_display_paint(uint32_t *pixels, unsigned stride, const uint32_t *source,
    unsigned src_stride, unsigned width, unsigned height, uint32_t color)
{
#if (TIKU_HAS_DRW + 0)
    if (!(capabilities & (source ? DRAW_COPY : DRAW_FILL)) ||
        !surface_os_in_owner() || !buffers[0] || closing ||
        ((uintptr_t)pixels & 31u) || ((width | stride) & 7u)) return 0;
    tiku_drw_job_t job = {
        .dst = pixels, .src = source, .width = width, .height = height,
        .dst_pitch = stride, .src_pitch = src_stride, .color = color,
        .format = TIKU_DRW_XRGB8888,
    };
    return start_draw(&job, DRAW_PAINT);
#else
    (void)pixels;
    (void)stride;
    (void)source;
    (void)src_stride;
    (void)width;
    (void)height;
    (void)color;
    return 0;
#endif
}

int surface_os_display_paint_poll(void)
{
#if (TIKU_HAS_DRW + 0)
    return poll_draw(DRAW_PAINT);
#else
    return SURFACE_SCANOUT_REFUSED;
#endif
}
#endif

int surface_os_display_close(void)
{
    if (!surface_os_in_owner()) {
        return 0;
    }
    if (!buffers[0]) {
        return 1;
    }
#if (TIKU_HAS_DRW + 0)
    if (drawing != DRAW_IDLE && poll_draw(drawing) == SURFACE_SCANOUT_BUSY) return 0;
#endif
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
