/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * presentation.h - Presentation state
 *
 * Retains the render view while converting changed pixels into the paired
 * RGB565 buffers.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_PRESENTATION_H
#define SURFACE_PRESENTATION_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_framebuffer.h"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Scanout buffers a presentation may hold. */
#define SURFACE_PRESENT_BUFFERS 3

/** @brief Rectangles a scanout buffer keeps apart while each pair's union
 *  would be more than twice their area. */
#define SURFACE_PRESENT_PARTS 2

/** @brief Steps of one frame: each part in at most four pieces around a
 *  plane, the plane's picture and the frame's pixels above it. */
#define SURFACE_PRESENT_STEPS (4 * SURFACE_PRESENT_PARTS + 2)

/** @brief Side of the square a touch mark covers, centred on the contact. */
#define SURFACE_MARK_SIZE 32

/** @brief The colour, without its top byte, of the frame's pixels a plane's
 *  picture shows through. */
#define SURFACE_PLANE_KEY 0x000100u

/**
 * @brief A picture the scanout buffers take in place of the frame's pixels.
 * @note pixels are RGB565 rows of stride pixels, w by h of them the picture,
 * shown scale sixteenths of that size at the rectangle at, which is
 * w * scale / 16 by h * scale / 16 on the screen. serial changes with the
 * picture's content. over, inside at and empty for none, bounds the frame's
 * pixels inside at that are not SURFACE_PLANE_KEY: they show above the
 * picture. The caller keeps pixels readable until another plane is accepted.
 */
typedef struct {
    const uint16_t *pixels;
    unsigned stride, w, h, scale;
    uint32_t serial;
    tiku_rect_t at, over;
} surface_plane_t;

/**
 * @brief Submit refuses BUSY/error without retention; poll error proves DMA retirement.
 * @note amend makes pixels changed in place in the buffer on show visible; it
 * is called only while no buffer is on its way to the panel. Without it no
 * touch mark is drawn.
 * convert, when present, starts converting a part of the view into the back
 * buffer in hardware (0 started, 1 when the hardware is in use and the next
 * poll asks again, -1 refused) and convert_poll reports it (1 running, 0
 * done, -1 failed); after a refusal or failure the CPU does the rest of
 * the frame. picture starts scaling a plane's picture into a buffer and copy
 * starts copying a rectangle from one buffer to another the same way; both
 * are reported by convert_poll.
 * queued answers 1 once the buffer of a submission has been handed to the
 * panel and only the switch is waited for; a third buffer needs it.
 */
typedef struct {
    tiku_present_result_t (*submit)(void *, unsigned, tiku_rect_t, uint64_t);
    tiku_present_result_t (*poll)(void *, uint64_t);
    int (*amend)(void *, unsigned, tiku_rect_t);
    int (*convert)(void *, unsigned, const tiku_present_view_t *, tiku_rect_t);
    int (*convert_poll)(void *);
    int (*queued)(void *, uint64_t);
    int (*picture)(void *, unsigned, const surface_plane_t *);
    int (*copy)(void *, unsigned, unsigned, tiku_rect_t);
} surface_scanout_ops_t;

/** @brief One rectangle of a frame's work and where its pixels come from. */
typedef struct {
    tiku_rect_t rect;
    unsigned kind;
} surface_step_t;

/**
 * @brief Serialized provider; caller retains buffers, operations and sequence storage.
 * @note pending lists the rectangles each buffer lacks. A frame brings one
 * buffer, back, up to date in steps and submits their bounding region,
 * convert_px pixels. With two buffers back is the one not on show and the
 * frame ends when the panel shows it. With three the frame ends when the
 * panel has the buffer: it is the flight, and the next frame works on the
 * buffer that is neither on show nor the flight and is submitted when the
 * flight has landed. newest is the buffer submitted last.
 * marked is where each buffer holds the touch mark, under the pixels it
 * covers, and drawn the mark_seq it was drawn for.
 * plane is the picture shown in place of the frame, plane_seq counts its
 * changes and shown is the plane_seq each buffer holds.
 */
typedef struct {
    uint16_t *buffers[SURFACE_PRESENT_BUFFERS];
    tiku_rect_t pending[SURFACE_PRESENT_BUFFERS][SURFACE_PRESENT_PARTS], region;
    tiku_present_view_t source;
    const surface_scanout_ops_t *ops;
    void *context;
    uint64_t *sequence, ticket, flight_ticket;
    unsigned count, front, back, newest, flight, from;
    unsigned phase, failed, x, y, pixel_budget;
    unsigned flying;       /**< a submitted buffer is not on show yet */
    unsigned submitted;    /**< this frame's buffer is the flight */
    unsigned valid;        /**< newest names a complete buffer */
    unsigned hw, cpu;   /**< a hardware step runs; the CPU does the rest */
    unsigned early;        /* set by the owner after init: the source lease
                              ends with conversion, before the panel shows it */
    uint32_t convert_px;
    surface_step_t steps[SURFACE_PRESENT_STEPS];
    unsigned step, steps_n;
    unsigned copies;       /**< this frame reads the buffer from */
    surface_plane_t plane;
    uint32_t plane_seq, shown[SURFACE_PRESENT_BUFFERS];
    unsigned needs_frame;  /**< the plane moved: its next frame has a source */
    int mark_on, mark_x, mark_y, cursor_shape, cursor_size;
    unsigned mark_seq, drawn[SURFACE_PRESENT_BUFFERS];
    tiku_rect_t marked[SURFACE_PRESENT_BUFFERS];
    uint16_t under[SURFACE_PRESENT_BUFFERS][SURFACE_MARK_SIZE * SURFACE_MARK_SIZE];
} surface_presentation_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/**
 * @brief Bind disjoint 64-byte-aligned panel-sized RGB565 buffers, initially invalid.
 * @note Call on an idle/closed provider. The sequence starts at zero once and
 * persists across reopen. Pixel budgets are 1..4096; front is the scanned index.
 */
int surface_presentation_init(surface_presentation_t *, uint16_t *, size_t,
    uint16_t *, size_t, unsigned front, unsigned pixel_budget, uint64_t *sequence,
    const surface_scanout_ops_t *, void *context);
/**
 * @brief Add a third buffer, disjoint from the two bound and aligned like them.
 * @return 1 when it is bound; 0 while a frame is in work, without the queued
 * operation or for a buffer that does not fit.
 */
int surface_presentation_third(surface_presentation_t *, uint16_t *, size_t);
/** @brief Retain a valid SDK view; BUSY/error retains nothing. */
tiku_present_result_t surface_presentation_submit(void *, const tiku_present_view_t *);
/**
 * @brief Convert at most pixel_budget pixels, start or ask after one hardware
 * step, submit once or poll the panel once per call.
 * @return OK when no frame is in work or the one in work ended, BUSY while it
 * is in work, ERROR after a failure.
 */
tiku_present_result_t surface_presentation_poll(surface_presentation_t *);
/**
 * @brief Set the plane, or take it away with NULL or a plane without pixels.
 * @return 1 when it is accepted; 0 while a frame is in work or for a plane
 * that does not fit the screen or its own size.
 * @note A plane that differs from the one set makes every buffer lack it.
 * One at another rectangle needs a submitted frame next: the frame's pixels
 * replace the picture where it was. Taking the plane away does the same.
 */
int surface_presentation_plane(surface_presentation_t *, const surface_plane_t *);
/** @brief Whether the buffer submitted last lacks the plane that is set. */
int surface_presentation_stale(const surface_presentation_t *);
/**
 * @brief Start a frame without a source that brings a buffer to the plane
 * that is set; the rectangles it lacks come from the buffer submitted last.
 * @return OK when the frame started, BUSY while one is in work, ERROR when
 * no buffer is stale, the plane has pixels of the frame above it, it moved
 * since the last submitted frame, or the provider failed.
 */
tiku_present_result_t surface_presentation_refresh(surface_presentation_t *);
/**
 * @brief Show a touch mark centred on (@p x, @p y), or none when @p on is 0.
 * @note While no buffer is on its way to the panel the buffer on show changes
 * at once; else it follows when the panel has switched. Each frame submitted
 * carries the mark.
 */
void surface_presentation_mark(surface_presentation_t *, int on, int x, int y);
/** @brief Show the desktop cursor with its hotspot at the panel point. A
 * negative shape hides it. Shapes follow the desktop host cursor order. */
void surface_presentation_cursor(surface_presentation_t *, int shape, int size, int x, int y);
/** @brief Complete retained source with error after the transport proves hardware closed. */
int surface_presentation_closed(surface_presentation_t *);
#endif
