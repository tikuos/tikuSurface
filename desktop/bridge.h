/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * bridge.h - Desktop thread interface
 *
 * Connects the shell worker to the runtime that owns the panel, touch reports
 * and frame presentation.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DESKTOP_BRIDGE_H
#define SURFACE_DESKTOP_BRIDGE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>
#include "tiku_gfx.h"
#include "tiku_input.h"
#include "bridge_os.h"
#include "../platform/tikuos/media_io.h"

#include "../system/product/surface_panel.h"

struct tiku_window;

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define SURFACE_DESKTOP_EVENTS 64u
#define SURFACE_DESKTOP_LOG 4096u

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief State shared by the desktop thread and the kernel runtime. */
typedef struct {
    char log[SURFACE_DESKTOP_LOG];
    volatile unsigned log_head, log_tail;   /**< desktop writes head */
    volatile int exited, exit_code;
    volatile uint32_t frames, waits, turns;
    int card_mounted;   /**< fixed at desktop startup */
    int card_readonly;  /**< a FAT32 card: /Card takes no changes, /home is not on it */
} surface_desktop_bridge_t;

/** @brief What the desktop asks of the touch map. */
enum {
    SURFACE_MAP_FIT = 1,    /**< correct it from the edges it now reports */
    SURFACE_MAP_KEEP,       /**< store the map in force */
    SURFACE_MAP_REVERT      /**< put the stored map back in force */
};

/** @brief What the desktop asks of the camera. */
enum {
    SURFACE_CAM_OPEN = 1,   /**< start the sensor and stream into cam_frame */
    SURFACE_CAM_FRAME,      /* capture one whole frame into cam_frame,
                             * ending the stream */
    SURFACE_CAM_ENCODE,     /**< encode cam_frame into cam_out */
    SURFACE_CAM_STREAM,     /**< stream into cam_frame again */
    SURFACE_CAM_CLOSE       /**< stop the stream and the sensor */
};

/** @brief The one bridge, owned by desktop/runtime.c. */
extern surface_desktop_bridge_t surface_desktop_bridge;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Present a damaged region and wait for the panel to release its pixels. */
int surface_desktop_present(const tiku_surface_t *surface, tiku_rect_t damage);
/** @brief Successful panel presentations since the desktop host opened, read on its thread. */
uint64_t surface_desktop_presented_frames(void);
/** @brief Input readiness predicate for the desktop wait queue. */
int surface_desktop_input_ready(void *unused);
/** @brief Set the shape requested by the shell's desktop host. */
void surface_desktop_cursor_shape(int shape);
/** @brief Select the shell's finger lens for touch events. Desktop thread only. */
void surface_desktop_pointer_source(int mouse);
/** @brief Take the next input event. Returns 2 for a mouse, 1 for another input,
 * zero when empty; consecutive moves from the same source share an event. */
int surface_desktop_input(tiku_input_event_t *event);
#define SURFACE_HASH_PATH_BYTES 64u

/* Desktop-thread side, desktop/host.c and desktop/posix.c. */
/** @brief Append bytes to the log ring; the desktop thread waits for room,
 *  any other caller drops what does not fit. */
void surface_desktop_log(const void *bytes, size_t length);
/** @brief On the desktop thread: hash the file the control file named, if
 *  any, and print its size and SHA-256 on the log. */
void surface_desktop_hash_poll(void);
/** @brief Run one SD card request on the kernel's media bridge and wait for
 *  it; @p io's result field holds the outcome. */
void surface_desktop_card(surface_media_io_t *io);
/** @brief Changes made to the card's names by another client since the
 *  desktop started, as the kernel's turns count them; any thread. */
unsigned surface_desktop_card_foreign(void);
/** @brief Invalidate card listings after the package store publishes or
 * removes a file through the desktop's media client. Any worker may notify. */
void surface_desktop_card_published(void);
/** @brief Have the pixel engine draw @p w by @p h RGB565 pixels at @p px,
 *  @p pitch apart from row to row, at (@p x, @p y) of @p to, enlarged by
 *  @p sixteenths / 16; wholly inside it.  @return 0 when it did not. */
int surface_desktop_picture(tiku_surface_t *to, int x, int y, const uint16_t *px, uint32_t w,
                            uint32_t h, uint32_t pitch, uint32_t sixteenths);
/**
 * @brief Have the scanout buffers show @p w by @p h RGB565 pixels at @p px,
 *        @p pitch apart from row to row and enlarged by @p sixteenths / 16,
 *        in place of what @p window draws @p dx, @p dy from the corner of
 *        its content.  Call while drawing the window into @p to and fill
 *        that rectangle with the colour in *@p key: the picture shows where
 *        the frame holds that colour, and what else is drawn there shows
 *        above it.  @p serial names the picture's content.
 * @return 1 when the picture is shown this way; 0 when it is not, and the
 *         window draws it itself: without the pixel engine, off the screen
 *         or while another window has the plane.
 * @note Each picture given stays readable while its serial is not below
 *       the one surface_desktop_plane_serial() answers.
 */
int surface_desktop_plane(tiku_surface_t *to, const struct tiku_window *window, int dx, int dy,
                          const uint16_t *px, uint32_t w, uint32_t h, uint32_t pitch,
                          uint32_t sixteenths, uint32_t serial, uint32_t *key);
/** @brief Give the plane the picture @p px, named @p serial, without a
 *  frame.  @return 0 when a frame has to bring it: no plane is shown,
 *  something is drawn above it, or @p w, @p h and @p pitch are not the
 *  plane's. */
int surface_desktop_plane_picture(const uint16_t *px, uint32_t w, uint32_t h, uint32_t pitch,
                                  uint32_t serial);
/** @brief The lowest serial among the pictures the scanout buffers read or
 *  may yet read, in *@p serial.  @return 0 when there is no plane. */
int surface_desktop_plane_serial(uint32_t *serial);
/** @brief Whether the last frame held pixels above the picture of the plane
 *  shown; 0 without a plane. */
int surface_desktop_plane_above(void);
/** @brief Take @p window's plane away; on return its picture is not read. */
void surface_desktop_plane_end(const struct tiku_window *window);
/** @brief Monotonic microseconds since boot. */
uint64_t surface_desktop_now_us(void);
/** @brief Whether the desktop has handled a drag or wheel event in the last 120 ms. */
int surface_host_motion_recent(uint64_t now_us);
/** @brief On the desktop thread: hand the kernel camera request @p kind with
 *  its buffers.  @return 0 when handed, -1 while the last one runs. */
int surface_desktop_camera(int kind, void *frame, uint8_t *out, uint32_t cap,
                           unsigned quality);
/** @brief The last camera request's state: SURFACE_CAMERA_BUSY while it
 *  runs, otherwise its result and, for an encode, *@p len. */
int surface_desktop_camera_result(uint32_t *len);
/** @brief The newest streamed picture's number, from 1, and in *@p half the
 *  half of the frame that holds it, ready to read; 0 when none streams. */
uint32_t surface_desktop_camera_picture(unsigned *half);
/** @brief Count a picture drawn in @p us microseconds, for the status
 *  line. */
void surface_desktop_camera_drawn(uint32_t us);

/** @brief The desktop runtime's memory, in bytes: PSRAM, the part below the
 *  kernel's tier, the tier and its bytes not reserved (0 when unknown, the
 *  last as of the latest status line), the runtime's span in the tier, and
 *  the span's parts with the stacks' deepest use. */
typedef struct {
    size_t psram, below, tier, spare;
    size_t span, frames, stack, stack_used, jobs, jobs_used, stages, heap;
    size_t top_store;   /**< file store reserved at the upper end of PSRAM */
    /** Rounds of high-water scans finished, each over the desktop stack and
     *  every job stack.  Once it has grown by two past a value read, the
     *  stack figures include all use made before that read. */
    uint32_t scan_gen;
} surface_desktop_memory_t;
/** @brief Fill @p m; any thread. */
void surface_desktop_memory(surface_desktop_memory_t *m);

#endif
