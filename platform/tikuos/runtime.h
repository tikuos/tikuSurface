/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * runtime.h - Runtime and firmware interface
 *
 * Defines the calls and records passed between the UI runtime and the firmware
 * adapters.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RUNTIME_H
#define SURFACE_RUNTIME_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>
#include "../../shell/touch_report.h"
#include "../../shell/settings.h"

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#ifndef SURFACE_LCD_ENABLE
#define SURFACE_LCD_ENABLE 0
#endif
#ifndef SURFACE_CONNECTED_ENABLE
#define SURFACE_CONNECTED_ENABLE 0
#endif

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/**
 * @brief Input counters and the first raw contact from the most recent nonempty report.
 * @note downs and ups count the presses and releases the touch path posted,
 * quick the presses that came within 60 ms of a release, and gap_ms the
 * shortest time from a release to the next press (0 before the second press).
 */
typedef struct {
    uint32_t reports, errors, contacts, id, x, y, downs, ups, quick, gap_ms;
} surface_input_stats_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Copy input observations without bus access; zero means no LCD runtime. */
int surface_runtime_input_stats(surface_input_stats_t *);
/**
 * @brief Write the touch path's last pointer events as text, oldest first.
 * @note One line an event: d press, m moves (the last position and their
 * count), u release, r the contact a press was moved from, x a release for
 * want of reports; then the position and the milliseconds since the line
 * before. Returns the text's length, 0 without a desktop runtime.
 */
int surface_runtime_keys(const char *text, size_t length);
int surface_runtime_touch_log(char *buffer, size_t capacity);
/** @brief Reserved UI PSRAM, including pixels, app allowance and pool metadata. */
#ifndef SURFACE_DESKTOP
#define SURFACE_DESKTOP 0
#endif
#ifndef SURFACE_READER
#define SURFACE_READER 0
#endif
#ifndef SURFACE_EDITOR_DOCUMENTS
#define SURFACE_EDITOR_DOCUMENTS 0
#endif
#ifndef SURFACE_IMAGE
#define SURFACE_IMAGE 0
#endif
#ifndef SURFACE_NOTES
#define SURFACE_NOTES 0
#endif
#ifndef SURFACE_DIFF
#define SURFACE_DIFF 0
#endif
#ifndef SURFACE_NATIVE_DESKTOP
#define SURFACE_NATIVE_DESKTOP 0
#endif
/* The native desktop: its RGB565 frame buffers, reserved first, then
 * the desktop thread's stack, its job thread's stack, the settings stages
 * and the C-library heap the shell allocates from.  The rest is reserved
 * after the panel opens, so it takes the 768,000 bytes the display driver
 * holds until it is handed the frames. The native heap leaves a 256 KiB
 * allowance for the interpreter and local program services. */
#if SURFACE_NATIVE_DESKTOP
#include "../../system/product/surface_panel.h"
/* The P4X has a third: a frame is converted while the one before it waits
 * for the panel.  Its pixel engine also puts a video picture into them. */
#ifndef SURFACE_SCANOUT_BUFFERS
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#define SURFACE_SCANOUT_BUFFERS 3u
#else
#define SURFACE_SCANOUT_BUFFERS 2u
#endif
#endif
#ifndef SURFACE_PLANE
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#define SURFACE_PLANE (SURFACE_VIDEO + 0)
#else
#define SURFACE_PLANE 0
#endif
#endif
#define SURFACE_FRAMES_BYTES (SURFACE_SCANOUT_BUFFERS * SURFACE_SCANOUT_BYTES)
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD) || defined(TIKU_BOARD_EK_RA8P1)
/* The detached Terminal holds its application canvas in the worker arena. */
#if SURFACE_APP_PROCESSES && SURFACE_EXTERNAL_TERMINAL
#define SURFACE_RUNTIME_BYTES (15u * 1024u * 1024u)
#else
#define SURFACE_RUNTIME_BYTES (16u * 1024u * 1024u)
#endif
#else
#if SURFACE_S31_COMPACT_TRACKER
#define SURFACE_TRACKER_STACK_SAVING (608u * 1024u)
#else
#define SURFACE_TRACKER_STACK_SAVING 0u
#endif
#if SURFACE_S31_EDITOR_KIT
#define SURFACE_S31_APP_HEAP_RESERVE (960u * 1024u)
#else
#define SURFACE_S31_APP_HEAP_RESERVE 0u
#endif
#define SURFACE_RUNTIME_BYTES (12050u * 1024u - SURFACE_TRACKER_STACK_SAVING - SURFACE_S31_APP_HEAP_RESERVE)
#endif
#else
#define SURFACE_RUNTIME_BYTES (1536000u + (SURFACE_IMAGE?8388608u:SURFACE_NOTES?3145728u:SURFACE_DIFF?1048576u:SURFACE_READER?786432u:SURFACE_DESKTOP?786432u:262144u) + 65536u + 4096u + SURFACE_LCD_ENABLE * 1536000u)
#endif
/** @brief Diagnostic counters copied without exposing SDK types to firmware.
 * @note live_bytes counts allocation payloads. peak_bytes is the highest used
 * offset in the reserved region, including runtime state, alignment and gaps. */
typedef struct {
    uint32_t running, stopping, turns, frames, allocations, live_bytes, peak_bytes;
    uint32_t last_dispatch_us, max_dispatch_us, overruns, allocation_failures;
    uint32_t foreground, media_unavailable;
    uint32_t lcd, completed, display_errors;
} surface_runtime_stats_t;
/** @brief Completed paint-to-handoff duration and outstanding frame work. */
typedef struct {
    uint32_t frame_us, max_frame_us, foreground, completed, pending;
    uint32_t request_us, max_request_us, requested, presented_request;
    uint32_t input_frame;        /**< First completed frame following a pointer press. */
    uint32_t input_us;           /**< Time from posting the press to display handoff. */
    uint32_t input_present_us;   /**< Presentation time within that interval. */
    uint32_t input_pixels;       /**< Pixels converted for the sampled frame. */
    uint32_t input_queue_us;     /**< Time from posting the press until the desktop took it. */
    uint32_t input_submit_us;    /**< Time from taking the press to submitting that frame. */
} surface_frame_stats_t;
/** @brief Copy live LCD frame counters; zero means no running LCD runtime. */
int surface_runtime_frame_stats(surface_frame_stats_t *out);
/** @brief Reserve the UI region and construct the selected runtime; 0 on failure. */
int surface_runtime_start(void);
/** @brief Request stop; completion and storage retirement continue on owner turns. */
void surface_runtime_stop(void);
/** @brief Dispatch one owner turn; return nonzero while resources remain owned. */
int surface_runtime_poll(void);
/** @brief Continue within 32 turns and 20 ms for desktop or 2 ms for launcher. */
int surface_runtime_continue(void);
/** @brief Request an app by public numeric ID; refuse invalid IDs or stopped state. */
int surface_runtime_launch(unsigned id);
/** @brief Queue measured calibration for persistent save; diagnostic or stopping runtimes refuse. */
int surface_runtime_calibrate(const surface_touch_map_t *);
/** @brief Copy active calibration and persistence status; zero means no LCD runtime. */
int surface_runtime_calibration(surface_touch_map_t *, unsigned *status);
/** @brief Copy applied desktop choices and persistence status; zero means unavailable. */
int surface_runtime_preferences(surface_preferences_t *,unsigned *);
/** @brief Queue one explicit desktop update; serialized with calibration writes. */
int surface_runtime_set_preferences(const surface_preferences_t *);
/** @brief Copy runtime counters, including the completed stop result. */
void surface_runtime_stats(surface_runtime_stats_t *out);
#if SURFACE_NATIVE_DESKTOP
/** @brief Print the panel's front buffer on the console as run-length rows,
 *  holding new frames until it is printed; zero when a capture is running. */
int surface_runtime_capture(void);
/** @brief Queue a pointer event as touch would: @p kind is 'd' (down), 'm'
 *  (move), 'u' (up), 't' (down then up) or 'D' (two taps) at panel point
 *  @p x, @p y, or 'f' (a finger there, through the touch path) or 'l' (the
 *  finger lifts); zero when the runtime is stopped or the point is off the
 *  panel.  A finger placed with 'f' stays until 'l'. */
int surface_runtime_inject(char kind, unsigned x, unsigned y);
/** @brief Queue a drag as touch would: down at @p x0, @p y0, eight moves to
 *  @p x1, @p y1, then up; zero when a point is off the panel. */
int surface_runtime_drag(unsigned x0, unsigned y0, unsigned x1, unsigned y1);
/** @brief Post @p steps pointer moves along the line from @p x0, @p y0 to
 *  @p x1, @p y1, one each @p period_ms milliseconds on the kernel's turns,
 *  the first one period from now and the last at the line's end.  A move
 *  whose time has passed is posted on the next turn.  Returns 1; 0 when
 *  the runtime is stopped, a point is off the panel, @p steps is not 1 to
 *  120 or @p period_ms not 1 to 1000; -1 while a replay is in progress. */
int surface_runtime_replay(unsigned x0, unsigned y0, unsigned x1, unsigned y1, unsigned steps,
                           unsigned period_ms);
/** @brief Replay two fingers beside (@p x, @p y), whose distance goes from
 *  @p from to @p to in @p steps, one each @p period_ms, and lift them.  1 when
 *  started; 0 for a finger off the panel, one that is down, or values that
 *  surface_runtime_replay() refuses; -1 while a replay is in progress. */
int surface_runtime_pinch(unsigned x, unsigned y, unsigned from, unsigned to, unsigned steps,
                          unsigned period_ms);
/** @brief Start recording replayed moves when @p on is nonzero, else stop.
 *  Starting empties the 120 records and starts their clock; stopping leaves
 *  them, and a move the desktop has taken still takes its frame.  Zero when
 *  the runtime is stopped, and for a start while a replay is in progress. */
int surface_runtime_trace(int on);
/** @brief Copy the trace into @p buffer and return its length: the line
 *  "schema=1 armed= replay= count= overflow= dropped_moves= waiting=", then
 *  "T <number> <x> <y> <due> <posted> <completed> <pixels>" per record, with
 *  times in microseconds from the start of the recording and 0 for the time
 *  and the pixels of a move no frame followed.  docs/build/native-desktop.md
 *  has the fields.  Records that do not fit @p capacity are left out. */
int surface_runtime_trace_read(char *buffer, size_t capacity);
/** @brief Hold the panel's front buffer for surface_runtime_capture_read()
 *  with new frames waiting (@p on nonzero), or release it.  A hold starts at
 *  row 0 and ends by itself 5 s after its last page was read.  Zero when the
 *  runtime is stopped, for a hold while a capture, a sample dump or a frame
 *  is in progress, and for a release with no capture held. */
int surface_runtime_capture_hold(int on);
/** @brief Make @p row the first row of the next page of a held capture; zero
 *  with no capture held or a row past the last. */
int surface_runtime_capture_seek(unsigned row);
/** @brief Copy a page of a held capture into @p buffer and return its
 *  length: the line "schema=1 held= width= height= front= row=", then each
 *  whole row that fits @p capacity as "F<row> " and its runs, a run being
 *  two hex digits of length and four of RGB565.  The next page starts after
 *  the last row copied.  With no capture held the page is its first line. */
int surface_runtime_capture_read(char *buffer, size_t capacity);
/** @brief Print the last 4096 program counters of the preempted desktop
 *  thread, a line per kernel turn; zero while a dump or capture runs. */
int surface_runtime_samples(void);
/** @brief Take 1024 stack samples of the preempted desktop thread, one per
 *  kernel turn, then print them; zero while a request is running. */
int surface_runtime_stacks(void);
/** @brief Ask the desktop for its report (frame statistics, mounts, the
 *  trail), which it prints on the console at its next turn. */
int surface_runtime_report(void);
/** @brief Ask the desktop to print the size and SHA-256 of the file at
 *  @p path (@p length bytes, fewer than 64) in its own tree. */
int surface_runtime_hash(const char *path, size_t length);
/** @brief Print the heap profile on the console; zero when the build
 *  records none (SURFACE_HEAP_PROFILE=0). */
int surface_runtime_heap_report(void);
#endif
/** @brief Fail the specified one-based allocation attempt; zero disables injection. */
void surface_runtime_fail_at(unsigned attempt);
/** @brief Firmware PSRAM reservation, 64-byte aligned; exclusive until release. */
void *surface_os_reserve(size_t bytes);
#ifdef SURFACE_FRAMES_BYTES
/** @brief The native desktop's frame buffers, SURFACE_FRAMES_BYTES in a
 *         reservation of their own, 64-byte aligned; kept until restart. */
void *surface_os_reserve_frames(size_t bytes);
#endif
/** @brief Release that reservation after its occupants retire; 0 keeps it owned. */
int surface_os_release(void *base);
/** @brief Read monotonic microseconds in the kernel owner context. */
uint64_t surface_os_time(void);
/** @brief Return nonzero in serialized kernel execution outside an interrupt. */
int surface_os_in_owner(void);
/** @brief Queue a turn of the owner process; callable from an interrupt. */
void surface_os_poll_isr(void);
/** @brief Copy unreserved PSRAM bytes; zero reports an unavailable tier. */
int surface_os_free_bytes(uint32_t *bytes);
#endif
