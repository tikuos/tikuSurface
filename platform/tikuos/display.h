/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * display.h - Display operations
 *
 * Declares the board calls that start scanout, submit an image and report
 * completion.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DISPLAY_H
#define SURFACE_DISPLAY_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>
#include "../../system/product/surface_panel.h"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief OK accepts/completes; ERROR refuses submit or proves failed DMA retirement. */
enum { SURFACE_SCANOUT_OK = 0, SURFACE_SCANOUT_BUSY = 1,
    SURFACE_SCANOUT_ERROR = -1, SURFACE_SCANOUT_REFUSED = -2 };

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open a paired board display; caller retains buffers until close succeeds. */
int surface_os_display_open(uint16_t *front, uint16_t *back);
/** @brief Add a third scanout buffer, index 2, to the opened display; the
 *  caller retains it until close succeeds.
 * @return Nonzero when it is added; zero while a buffer is submitted. */
int surface_os_display_third(uint16_t *third);
/** @brief Submit buffer @p back, which the panel neither shows nor waits
 *  for; refusal retains no new request. */
int surface_os_display_submit(unsigned back, unsigned x, unsigned y,
    unsigned w, unsigned h, uint64_t token);
/** @brief Nonzero once the buffer submitted with @p token has been handed to
 *  the panel and the polls left only wait for it to switch. */
int surface_os_display_queued(uint64_t token);
/**
 * @brief Write back a rectangle of the buffer on show after drawing into it.
 * @return Nonzero once the rectangle's cache lines reached PSRAM; zero for the
 *         back buffer, a rectangle off the screen or a failed write-back.
 * @note Call only while no submitted buffer waits for the panel.
 */
int surface_os_display_amend(unsigned buffer, unsigned x, unsigned y,
    unsigned w, unsigned h);
/**
 * @brief Start converting the @p w x @p h rectangle at (@p x, @p y) of an
 *        XRGB8888 view with rows of @p stride bytes into the same
 *        rectangle of back buffer @p back using the drawing hardware.
 * @return SURFACE_SCANOUT_OK once running; SURFACE_SCANOUT_BUSY while a
 *         codec has the drawing hardware, and SURFACE_SCANOUT_REFUSED, leave
 *         the buffer unchanged
 * @note The view and the back buffer stay unchanged until the poll ends it.
 */
int surface_os_display_convert(unsigned back, const void *pixels, unsigned stride,
    unsigned x, unsigned y, unsigned w, unsigned h);
/**
 * @brief Start scaling the @p w by @p h RGB565 pixels at @p source, in rows
 *        of @p src_stride pixels, by @p scale / 16 into buffer @p back at
 *        (@p x, @p y) using the drawing hardware.
 * @return As surface_os_display_convert(), with the same poll.
 * @note The source and the buffer stay unchanged until the poll ends it.
 */
int surface_os_display_put(unsigned back, unsigned x, unsigned y, const uint16_t *source,
                           unsigned src_stride, unsigned w, unsigned h, unsigned scale);
/**
 * @brief Start copying the @p w x @p h rectangle at (@p x, @p y) of buffer
 *        @p from into the same rectangle of buffer @p back using the
 *        drawing hardware.
 * @return As surface_os_display_convert(), with the same poll.
 */
int surface_os_display_copy(unsigned back, unsigned from, unsigned x, unsigned y, unsigned w,
                            unsigned h);
/** @brief Start a 32-bit copy or, with a NULL source, a solid fill.
 * @return Nonzero when the job retains its pixels until paint_poll finishes. */
int surface_os_display_paint(uint32_t *pixels, unsigned stride, const uint32_t *source,
                             unsigned src_stride, unsigned width, unsigned height, uint32_t color);
#if (SURFACE_VIDEO + 0)
/** @brief Start drawing the @p w by @p h RGB565 pixels at @p source, enlarged
 *  by @p scale / 16, at (@p x, @p y) of the 32-bit @p pixels, @p rows high.
 * @return Nonzero as surface_os_display_paint(), with the same poll. */
int surface_os_display_picture(uint32_t *pixels, unsigned stride, unsigned rows, unsigned x,
                               unsigned y, const uint16_t *source, unsigned src_stride, unsigned w,
                               unsigned h, unsigned scale);
#endif
int surface_os_display_paint_poll(void);
/** @brief The conversion's state: BUSY, OK, or ERROR once it failed. */
int surface_os_display_convert_poll(void);
/** @brief Nonzero when a conversion's end queues a turn of the owner process
 *  from its interrupt; zero leaves it to the timer turns. */
int surface_os_display_convert_wakes(void);
/** @brief The conversions started, those that failed or were refused, the
 *  owner turns queued by completion callbacks, and the last elapsed microseconds. */
void surface_os_display_convert_stats(uint32_t *jobs, uint32_t *failed, uint32_t *wakes,
    uint32_t *last_us);
/** @brief Poll a request; REFUSED preserves its ownership and requires recovery. */
int surface_os_display_poll(uint64_t token);
/** @brief Observe idle/conversion scanout events; zero requests recovery. */
int surface_os_display_health(void);
/** @brief Return nonzero after hardware releases both buffers, including failed open. */
int surface_os_display_close(void);
#endif
