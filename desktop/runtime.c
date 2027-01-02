/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * runtime.c - Desktop runtime
 *
 * Starts the shell worker and coordinates panel updates and input on the
 * kernel side of the desktop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "bridge.h"
#include "ui_vfs.h"
#include "../platform/tikuos/runtime.h"
#include "../platform/tikuos/presentation.h"
#include "../platform/tikuos/display.h"
#include "../platform/tikuos/input.h"
#include "../platform/tikuos/settings_io.h"
#include "../platform/tikuos/camera.h"
#include "board.h"
#include "gesture.h"
#include "../shell/touch_map.h"
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#include "bluetooth.h"
#include "hid_keyboard.h"
#endif
#include "mouse.h"
#include "timezone.h"
#include "volume.h"
#include "tiku_event.h"
#if SURFACE_CARD_FAT
#include <compat/posix/tiku_posix_fat.h>
#endif
#include "tiku_trk_deskbar.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The desktop keeps its state, desktop_t, in a local variable of
 * tracker_run(), whose frame is 2,609,920 bytes on the S31 with
 * TikuSurface's bounds; the rest covers the call chains on the desktop
 * thread, where no other frame passes 83,120 bytes (template_fill()).  Jobs,
 * emptying the Trash among them, run on the job thread.  The deepest use
 * seen on the panel is 2,739,456 bytes.  The stack is painted with
 * STACK_PAINT at start; the status line reports the deepest use seen and
 * the kernel's stack canary faults. */
#if TIKU_SHELL_PACKAGE_PROCESSES
/* Two further remote session records add 235,984 bytes to tracker_run(). */
#define DESKTOP_STACK_BYTES (3072u * 1024u)
#else
#define DESKTOP_STACK_BYTES (2816u * 1024u)
#endif
#if SURFACE_S31_COMPACT_TRACKER
#include "tiku_trk_navmenu.h"
_Static_assert(sizeof(tiku_trk_nav_t) <= 24576, "packed navigation required for the S31 stack");
#define STACK_BYTES (DESKTOP_STACK_BYTES - SURFACE_TRACKER_STACK_SAVING)
#else
#define STACK_BYTES DESKTOP_STACK_BYTES
#endif
#define STACK_PAINT 0xa5a5a5a5u
/* The stacks of the desktop's job threads (TIKU_WORK_WORKERS in
 * desktop/desktop.mk), carved into equal slices by compat/posix.  The deepest
 * frame a job reaches is emptying the Trash, fop_fs_empty_trash()'s 280,640
 * bytes, leaving 112,576 bytes of headroom per thread.  Each stack is painted
 * and scanned for its peak use. */
#ifndef TIKU_WORK_WORKERS
#define TIKU_WORK_WORKERS 1
#endif
_Static_assert(TIKU_WORK_WORKERS < 31, "a scan round keeps one bit per job stack");
#define JOB_STACK_BYTES (384u * 1024u)
#define JOBS_BYTES ((size_t)TIKU_WORK_WORKERS * JOB_STACK_BYTES)
/* Stages for the settings files the store group writes: three, so a save's
 * temporary, the session file's and a direct writer each have one. */
#define STAGES_BYTES (3u * 16384u)
#define STACK_SCAN_WORDS 4096u   /* words examined per turn for the high-water mark */
#define SAMPLE_SLOTS 4096u       /* program counters kept, one per kernel turn */
#define SAMPLE_LINE 48u          /* samples printed per turn by the dump */
#define STACK_SAMPLES 1024u      /* stack samples one "stacks" request takes */
#define TRACE_SLOTS 120u         /* pointer moves one trace keeps */
#define REPLAY_PERIOD_MS 1000u   /* the longest time between two replayed moves */
#define STACK_DEPTH 16u          /* words per stack sample: pc, ra, then code addresses */
#define STACK_SCAN 4096u         /* stack words examined per stack sample */
#define PICTURE_TRIES 12u       /* milliseconds to wait for the pixel engine */
#define CONVERT_WAIT_US 40000u  /* a conversion's wait for the drawing hardware a
                                 * codec has; after it the CPU converts */
#define PRESENT_TURN_US 3000u   /* presentation work per kernel turn: about three
                                 * 4096-pixel conversions, or many 1,600-byte
                                 * rows of the cache write-back */
#define TOUCH_EXPIRE_US 100000u
#ifndef SURFACE_TOUCH_MODE
/* 1: a mark under the finger from the first report, a slop before the
 * pointer moves and double taps landing on the first tap; 0: raw contacts. */
#define SURFACE_TOUCH_MODE 1
#endif
#define BURST_TURNS 32u         /* queued turns before the timer drives again */
#define BURST_US 20000u
#define STATUS_US 2000000u      /* console status line period */
#define CAPTURE_HELD 2          /* rt.capturing while a capture is held for /surface/capture */
#define CAPTURE_HOLD_MS 5000u   /* a held capture with no page read is released after this */

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

/*
 * Startup reserves both RGB565 buffers before assigning PSRAM to the
 * worker stacks, settings and heap. The desktop waits while an owner
 * turn reads its pixels. Each turn also advances input and card requests.
 */

int surface_desktop_main(int argc, char **argv);
void surface_desktop_write_stats(uint32_t *console, uint32_t *files, uint32_t *calls,
                                 const char **last);
int surface_desktop_files(void);
int surface_desktop_views_load(void);
int surface_desktop_views_save(void);
int tiku_posix_mutations(uint64_t *count);
void surface_desktop_selftest(void);

surface_desktop_bridge_t surface_desktop_bridge;

/* Whether the PSRAM statics section has been cleared.  It lives in SRAM
 * small data, which the C start-up clears; the section itself is not. */
#if defined(TIKU_BOARD_EK_RA8P1)
__attribute__((section(".data.surface_statics")))
#endif
static uint8_t statics_cleared;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Clear the desktop's PSRAM statics once, before any of them is read. */
static void clear_statics(void)
{
    void *statics;
    size_t bytes;

    if (statics_cleared) return;
    surface_os_desktop_statics(&statics, &bytes);
    if (bytes) memset(statics, 0, bytes);
    statics_cleared = 1;
}

struct tiku_framebuffer { int unused; };

static struct {
    int running, failed;
    void *span;
    uint16_t *rgb[SURFACE_PRESENT_BUFFERS];
    surface_presentation_t presentation;
    uint64_t sequence, presenting;
    struct tiku_framebuffer owner;
    unsigned input_owned;
    int input_open;
    surface_touch_map_t map;
    unsigned map_status;
    int touch_active, touch_x, touch_y;
    unsigned touch_id, second_id;   /**< the pressed finger, and one beside it */
    surface_gesture_t gesture;
    surface_pinch_t pinch;
    surface_mouse_position_t pointer;
    uint32_t mouse_sequence;
    unsigned mouse_buttons;
    int mouse_connected, mouse_blocked, mouse_shape, mouse_visible;
    int touch_held;   /**< a finger placed by the control file: kept until lift */
    uint64_t last_report, frame_started;
    surface_input_stats_t input;
    surface_frame_stats_t frame;
    uint32_t turns, max_turn_us, last_turn_us, overruns;
    uint32_t burst;
    uint32_t *stack;   /**< lowest word of the desktop thread's stack */
    uint32_t stack_scan;   /**< next word the high-water scan examines */
    uint32_t stack_used;   /**< deepest use found, in bytes */
    uint32_t scan_gen;     /**< rounds of high-water scans finished */
    uint32_t scan_done;    /**< stacks scanned in this round: bit 0 the desktop's, 1 + i slice i */
    uint32_t display_completed;   /**< frames whose presentation ended without error */
    uint32_t display_errors;   /**< refused submissions and failed presentations */
    uint32_t *jobs;   /**< lowest word of the job threads' stacks */
    uint32_t jobs_scan[TIKU_WORK_WORKERS];   /**< next word examined in each slice */
    uint32_t jobs_used[TIKU_WORK_WORKERS];   /**< deepest use found in each slice */
    unsigned jobs_slot;   /**< slice scanned on this turn */
    size_t psram, psram_below, psram_tier;   /**< PSRAM, below the tier, the tier */
    size_t psram_top_store;   /**< mounted file store at the end of PSRAM */
    size_t psram_spare;   /**< the tier's bytes not reserved */
    uint64_t burst_start, last_status;
    int capturing;   /**< 1 while a capture prints, CAPTURE_HELD while one is held */
    unsigned capture_row, capture_x;
    uint32_t capture_read;   /**< millisecond of the hold or of its last page read, modulo 2^32 */
    uint32_t sample_head;   /**< samples taken, the ring's next slot modulo SAMPLE_SLOTS */
    uint32_t sample_idle;   /**< turns that found the desktop thread blocked */
    uint32_t wait_spent;   /**< microseconds of polls since the frame was handed to the display */
    uint32_t sample_dump;   /**< next sample the dump prints, or UINT32_MAX */
    uint32_t sample_end;    /**< sample_head when the dump was asked for */
    uint64_t phase_at;   /**< when the presentation entered its current phase */
    unsigned phase_seen;         /**< that phase: 1 convert, 2 submit, 3 wait */
    uint32_t phase_us[4];        /**< the last frame's time in each phase */
    uint32_t region_px;          /**< the last frame's converted pixels */
    uint32_t convert_cpu;   /**< time inside conversion calls for this frame */
    int convert_asked;      /**< a part waits for the drawing hardware */
    uint64_t convert_since; /**< when that part first asked */
    uint32_t convert_cpu_last;   /**< the same for the last frame */
    uint64_t input_at;        /* when a down event was posted, until a frame
                               * the desktop drew after taking it is shown */
    uint64_t input_taken;     /**< when the desktop took that down event */
    int stacks_on;   /**< stack samples are being taken */
    uint32_t stacks_taken;       /**< stack samples taken by this request */
    uint32_t stacks_dump;   /**< next stack sample the dump prints, or UINT32_MAX */
} rt;

/** @brief One replayed pointer move in a trace.  The times count
 *  microseconds from the arming of the trace. */
typedef struct {
    uint16_t seq;       /**< the move's number in its replay, from 1 */
    uint16_t waiting;   /**< nonzero from the desktop's take of the move until
                         *   a frame drawn after the take completes */
    int16_t x, y;
    uint32_t sched;     /**< when the replay was due to post it */
    uint32_t post;      /**< when it was posted */
    uint32_t present;   /**< when a frame drawn after the desktop took it
                         *   completed, 0 when none did; while waiting, the
                         *   low 32 bits of the first frame token drawn after
                         *   the take */
    uint32_t pixels;    /**< pixels converted for that frame */
} trace_record_t;

static trace_record_t trace_records[TRACE_SLOTS];
/* The trace record of each queued event, counted from 1; 0 for an event
 * with none. */
static uint8_t trace_slot[SURFACE_DESKTOP_EVENTS];

static struct {
    uint64_t armed_at;       /* the time the records count from */
    uint32_t count;          /* records in use */
    uint32_t waiting;        /* the first record that may wait for its frame */
    uint32_t taken;          /* one past the last record whose move was taken */
    uint32_t overflow;       /* moves posted with every record in use */
    uint32_t dropped;        /* traced moves the desktop did not take */
    uint8_t armed;           /* replayed moves are being recorded */
    uint8_t next;            /* record, from 1, for the event being posted */
} trace;

/* The replay in progress: steps is 0 with none.  A pinch has the middle of
 * two fingers in x0 and y0, their first distance in x1 and their last in y1. */
static struct {
    uint64_t start;          /* when the replay was asked for */
    uint32_t period;         /* microseconds from one move to the next */
    uint16_t steps, next;    /* its moves, and the next to post, from 1 */
    int16_t x0, y0, x1, y1;
    uint8_t pinch;
} replay;

/* Each stack sample: the program counter, the return address, then words
 * from the interrupted stack that fall in a code range, nearest first.
 * Words that are not return addresses are filtered on the host. */
static uintptr_t stack_samples[STACK_SAMPLES][STACK_DEPTH];

/** @brief Record one stack sample of the preempted desktop thread. */
static void stack_sample(void)
{
    uintptr_t *out = stack_samples[rt.stacks_taken];
    size_t n = surface_os_desktop_sample(out, STACK_DEPTH, STACK_SCAN);

    if (n == 0) return;
    memset(out + n, 0, (STACK_DEPTH - n) * sizeof *out);
    if (++rt.stacks_taken == STACK_SAMPLES) {
        static const char head[] = "STACKS BEGIN\n";

        rt.stacks_on = 0;
        rt.stacks_dump = 0;
        surface_os_desktop_print(head, sizeof head - 1u);
    }
}

/** @brief Print the next stack sample of the dump. */
static void stack_line(void)
{
    char line[8 + STACK_DEPTH * 9];
    int at = snprintf(line, sizeof line, "K");

    for (unsigned i = 0; i < STACK_DEPTH; i++)
        at += snprintf(line + at, sizeof line - (size_t)at, " %08lx",
                       (unsigned long)stack_samples[rt.stacks_dump][i]);
    line[at++] = '\n';
    surface_os_desktop_print(line, (size_t)at);
    if (++rt.stacks_dump == STACK_SAMPLES) {
        static const char end[] = "STACKS END\n";

        surface_os_desktop_print(end, sizeof end - 1u);
        rt.stacks_dump = UINT32_MAX;
    }
}

int surface_runtime_stacks(void)
{
    if (!rt.running || rt.stacks_on || rt.stacks_dump != UINT32_MAX) return 0;
    rt.stacks_taken = 0;
    rt.stacks_on = 1;
    return 1;
}

typedef struct {
    const tiku_surface_t *surface;
    tiku_rect_t damage;
    int result, done;
    surface_plane_t plane;      /**< the picture this frame leaves room for; no pixels: none */
} frame_request_t;

typedef struct {
    surface_media_io_t *io;
    int foreground, done;
} card_request_t;

typedef struct {
    int kind;
    void *frame;
    uint8_t *out;
    uint32_t cap, quality;
} camera_request_t;

typedef struct {
    int kind;
    const int *edge;
    int result, done;
} map_request_t;

/* The kernel admits requests and advances drivers on the surface process turn.
 * A waiting caller retains its request and buffers through completion. */
static struct {
    frame_request_t *frame;
    uint64_t serial, down_serial;
    int down_taken;
    tiku_input_event_t events[SURFACE_DESKTOP_EVENTS];
    uint8_t from_mouse[SURFACE_DESKTOP_EVENTS];
    unsigned head, tail;
    card_request_t *card;
    map_request_t *map;
    camera_request_t camera;
    void *stream_buffer;
    int cam_started, cam_opened, cam_result;
    uint32_t cam_len, picture, drawn, draw_us;
    char hash_path[SURFACE_HASH_PATH_BYTES];
    int hash_ready;
} devices;

static int request_done(void *arg)
{
    return __atomic_load_n((int *)arg, __ATOMIC_ACQUIRE);
}

static void wait_request(int *done)
{
    while (!request_done(done)) surface_os_desktop_wait(request_done, done, 0);
}

typedef struct {
    uint32_t *first, color;
    const uint32_t *source;
    unsigned stride, src_stride, width, height;
    const uint16_t *picture;    /**< RGB565, enlarged to (x, y) by scale / 16 */
    unsigned x, y, rows, scale;
    int done, result;
} paint_request_t;

static paint_request_t *active_paint;
static uint32_t fills_done, blits_done, paints_failed;

static int start_paint(void *arg)
{
    paint_request_t *r = arg;

    if (active_paint || rt.presenting || !rt.running) return 0;
#if (SURFACE_VIDEO + 0)
    if (r->picture) {
        if (!surface_os_display_picture(r->first, r->stride, r->rows, r->x, r->y, r->picture,
                                        r->src_stride, r->width, r->height, r->scale)) return 0;
    } else
#endif
    if (!surface_os_display_paint(r->first, r->stride, r->source, r->src_stride,
                                  r->width, r->height, r->color)) return 0;
    active_paint = r;
    surface_os_desktop_kick();
    return 1;
}

/** @brief Release the worker's pixels when the pixel accelerator finishes. */
static int poll_paint(void)
{
    paint_request_t *r = active_paint;
    if (!r) return 0;
    int rc = surface_os_display_paint_poll();
    if (rc == SURFACE_SCANOUT_BUSY) return 0;
    active_paint = NULL;
    r->result = rc == SURFACE_SCANOUT_OK;
    if (!r->result) ++paints_failed;
    else if (r->source) ++blits_done;
    else ++fills_done;
    __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
    return 1;
}

static int paint_block(uint32_t *first, unsigned stride, const uint32_t *source,
                       unsigned src_stride, unsigned width, unsigned height, uint32_t color)
{
    if (!width || !height || width > stride || stride > 16383u ||
        (source && (width > src_stride || src_stride > 16383u)) ||
        height > 16383u || !surface_os_in_desktop()) return 0;
#if defined(TIKU_BOARD_EK_RA8P1)
    const unsigned line_pixels = 8, min_area = 4096;
#else
    const unsigned line_pixels = 16, min_area = 16384;
#endif
    /* Each DMA row owns whole cache lines. The worker paints both edges. */
    unsigned mask = line_pixels - 1u;
    if (width < 2u * line_pixels || (stride & mask) || width * height < min_area) return 0;
#if !defined(TIKU_BOARD_EK_RA8P1)
    /* PPA cache maintenance invalidates one contiguous span across the full
     * row stride; narrow blocks (such as floating widgets on a wide surface)
     * thrash L2 and are faster on the CPU. */
    if (width * 2u < stride) return 0;
#endif
    unsigned left = (unsigned)(-(uintptr_t)first & (line_pixels * sizeof *first - 1u)) /
                    sizeof *first;
    unsigned aligned = (width - left) & ~mask;
    paint_request_t r = {.first = first + left, .stride = stride, .width = aligned,
                        .height = height, .color = color, .source = source ? source + left : NULL,
                        .src_stride = src_stride};
    if (surface_os_desktop_call(start_paint, &r) != 1) return 0;
    wait_request(&r.done);
    if (!r.result || aligned == width) return r.result;
    for (unsigned y = 0; y < height; ++y) {
        uint32_t *row = first + (size_t)y * stride;
        unsigned right = left + aligned;
        if (source) {
            const uint32_t *in = source + (size_t)y * src_stride;
            memcpy(row, in, left * sizeof *row);
            memcpy(row + right, in + right, (width - right) * sizeof *row);
        } else {
            for (unsigned x = 0; x < left; ++x) row[x] = color;
            for (unsigned x = right; x < width; ++x) row[x] = color;
        }
    }
    return 1;
}

int tiku_gfx_native_fill(uint32_t *first, unsigned stride, unsigned width,
                         unsigned height, uint32_t color)
{
    return paint_block(first, stride, NULL, 0, width, height, color);
}

int tiku_gfx_native_blit(uint32_t *to, unsigned dst_stride, const uint32_t *from,
                         unsigned src_stride, unsigned width, unsigned height)
{
    return paint_block(to, dst_stride, from, src_stride, width, height, 0);
}

#if (SURFACE_VIDEO + 0)
/** @brief For surface_os_desktop_wait(): nothing to wait for but the time. */
static int not_ready(void *arg)
{
    (void)arg;
    return 0;
}

int surface_desktop_picture(tiku_surface_t *to, int x, int y, const uint16_t *px, uint32_t w,
                            uint32_t h, uint32_t pitch, uint32_t sixteenths)
{
    paint_request_t r = {.first = to->px, .stride = (unsigned)tiku_surface_stride(to),
                        .rows = (unsigned)to->h, .x = (unsigned)x, .y = (unsigned)y, .picture = px,
                        .src_stride = pitch, .width = w, .height = h, .scale = sixteenths};

    if (to->record || to->scale > 1 || x < 0 || y < 0 || !surface_os_in_desktop()) return 0;
    /* A video codec takes turns with it on the 2D-DMA. */
    for (unsigned tries = 0; surface_os_desktop_call(start_paint, &r) != 1; tries++) {
        if (tries == PICTURE_TRIES) return 0;
        surface_os_desktop_wait(not_ready, NULL, 1000u);
    }
    wait_request(&r.done);
    return r.result;
}
#endif

#if SURFACE_PLANE
#include "tiku_window.h"

/* The picture a window shows through the scanout buffers.  The window
 * fills its place in the frame with SURFACE_PLANE_KEY; whatever else the
 * frame holds there shows above the picture.  wanted is the desktop
 * thread's, with in base the serial it had when the window began to ask.
 * posted, the kernel thread's, is a picture given since the last frame.
 * plane_serial is one more than the serial of the picture the presentation
 * reads, 0 while it has none. */
static struct {
    const struct tiku_window *window;
    int dx, dy, on;
    uint32_t base;
    surface_plane_t plane;
} wanted;
static struct {
    const uint16_t *px;
    uint32_t stride, serial;
    int on;
} posted;
static uint32_t plane_serial;
static uint32_t plane_refused;      /* the presentation took a plane for unfit: no window is given one */
static const uint32_t *screen_px;   /* the pixels of the frame presented last */

int surface_desktop_plane(tiku_surface_t *to, const struct tiku_window *window, int dx, int dy,
                          const uint16_t *px, uint32_t w, uint32_t h, uint32_t pitch,
                          uint32_t sixteenths, uint32_t serial, uint32_t *key)
{
    tiku_rect_t c;
    int was;

    /* The frame the panel shows has the plane; drawn elsewhere, a window draws its picture. */
    if (!surface_os_in_desktop() || !window || to->px != screen_px ||
        (wanted.on && wanted.window != window)) return 0;
    if (__atomic_load_n(&plane_refused, __ATOMIC_ACQUIRE)) {
        wanted.on = 0;
        return 0;
    }
    c = tiku_window_content(window);
    was = wanted.on;
    wanted.on = 0;
    if (wanted.window != window) wanted.plane = (surface_plane_t){0};
    if (to->record || to->scale > 1 || !px || ((uintptr_t)px & 63u) || !w || !h || pitch < w ||
        pitch > 16383u || h > 16383u || !sixteenths || sixteenths > 0xFFFu || c.x + dx < 0 ||
        c.y + dy < 0 || c.x + dx + (int)(w * sixteenths / 16u) > SURFACE_DESKTOP_W ||
        c.y + dy + (int)(h * sixteenths / 16u) > SURFACE_DESKTOP_H) return 0;
    wanted.window = window;
    wanted.dx = dx; wanted.dy = dy;
    wanted.plane.pixels = px; wanted.plane.stride = pitch;
    wanted.plane.w = w; wanted.plane.h = h; wanted.plane.scale = sixteenths;
    wanted.plane.serial = serial;
    if (!was) wanted.base = serial;
    wanted.on = 1;
    *key = 0xFF000000u | SURFACE_PLANE_KEY;
    return 1;
}

/** @brief Where the wanted plane stands in the frame about to be shown and
 *  what of the frame lies above it, into @p out; no pixels when it has
 *  left the screen or nothing of it is left in the frame. */
static void plane_frame(const tiku_surface_t *s, tiku_rect_t damage, surface_plane_t *out)
{
    tiku_rect_t c, at, q, over = {0};
    uint32_t keys = 0;
    int whole;

    *out = (surface_plane_t){0};
    screen_px = s->px;
    if (!wanted.on) return;
    c = tiku_window_content(wanted.window);
    at = (tiku_rect_t){c.x + wanted.dx, c.y + wanted.dy, (int)(wanted.plane.w * wanted.plane.scale / 16u),
                       (int)(wanted.plane.h * wanted.plane.scale / 16u)};
    if (s->scale > 1 || at.x < 0 || at.y < 0 || at.x + at.w > SURFACE_DESKTOP_W ||
        at.y + at.h > SURFACE_DESKTOP_H) {
        wanted.on = 0;
        return;
    }
    /* A plane that stands where it stood is looked at where the frame changed. */
    whole = at.x != wanted.plane.at.x || at.y != wanted.plane.at.y || at.w != wanted.plane.at.w ||
            at.h != wanted.plane.at.h;
    q = whole ? at : tiku_rect_intersect(at, damage);
    if (q.w == at.w && q.h == at.h) whole = 1;
    for (int y = q.y; q.w > 0 && y < q.y + q.h; y++) {
        const uint32_t *row = s->px + (size_t)y * (size_t)s->w + q.x;
        int first = -1, last = -1;

        for (int x = 0; x < q.w; x++) {
            if ((row[x] & 0xffffffu) == SURFACE_PLANE_KEY) {
                keys++;
                continue;
            }
            if (first < 0) first = x;
            last = x;
        }
        if (first < 0) continue;
        if (!over.w) over = (tiku_rect_t){q.x + first, y, last - first + 1, 1};
        else {
            int x0 = over.x < q.x + first ? over.x : q.x + first;
            int x1 = over.x + over.w > q.x + last + 1 ? over.x + over.w : q.x + last + 1;

            over = (tiku_rect_t){x0, over.y, x1 - x0, y - over.y + 1};
        }
    }
    if (whole && !keys) {
        /* The window drew none of it into this frame. */
        wanted.on = 0;
        wanted.plane.at = (tiku_rect_t){0};
        return;
    }
    if (!whole && wanted.plane.over.w &&
        !(q.w > 0 && q.x <= wanted.plane.over.x && q.y <= wanted.plane.over.y &&
          q.x + q.w >= wanted.plane.over.x + wanted.plane.over.w &&
          q.y + q.h >= wanted.plane.over.y + wanted.plane.over.h)) {
        /* What lay above it outside the change may still do. */
        tiku_rect_t was = wanted.plane.over;

        if (!over.w) over = was;
        else {
            int x0 = over.x < was.x ? over.x : was.x, y0 = over.y < was.y ? over.y : was.y;
            int x1 = over.x + over.w > was.x + was.w ? over.x + over.w : was.x + was.w;
            int y1 = over.y + over.h > was.y + was.h ? over.y + over.h : was.y + was.h;

            over = (tiku_rect_t){x0, y0, x1 - x0, y1 - y0};
        }
    }
    wanted.plane.at = at;
    wanted.plane.over = over;
    *out = wanted.plane;
}

/** @brief On the kernel thread: keep the picture in @p arg for the plane. */
static int post_plane(void *arg)
{
    posted = *(const __typeof__(posted) *)arg;
    surface_os_desktop_kick();
    return 1;
}

int surface_desktop_plane_picture(const uint16_t *px, uint32_t w, uint32_t h, uint32_t pitch,
                                  uint32_t serial)
{
    __typeof__(posted) post = {px, pitch, serial, 1};

    if (!surface_os_in_desktop() || !wanted.on || wanted.plane.over.w || !px || ((uintptr_t)px & 63u) ||
        w != wanted.plane.w || h != wanted.plane.h || pitch != wanted.plane.stride ||
        surface_os_desktop_call(post_plane, &post) != 1) return 0;
    wanted.plane.pixels = px;
    wanted.plane.serial = serial;
    return 1;
}

int surface_desktop_plane_above(void)
{
    return wanted.on && wanted.plane.over.w != 0;
}

int surface_desktop_plane_serial(uint32_t *serial)
{
    uint32_t held = __atomic_load_n(&plane_serial, __ATOMIC_ACQUIRE);

    /* Until a frame has brought the plane, each picture the window named may yet be read. */
    if (held) *serial = held - 1u;
    else if (wanted.on) *serial = wanted.base;
    else return 0;
    return 1;
}

/** @brief On the kernel thread, with no frame in work: give the plane the
 *  posted picture when it is a later one of the plane's row pitch. */
static void take_post(void)
{
    surface_plane_t plane = rt.presentation.plane;

    if (!posted.on || rt.presentation.phase) return;
    if (plane.pixels && posted.stride == plane.stride && (int32_t)(posted.serial - plane.serial) > 0) {
        plane.pixels = posted.px;
        plane.serial = posted.serial;
        if (surface_presentation_plane(&rt.presentation, &plane))
            __atomic_store_n(&plane_serial, plane.serial + 1u, __ATOMIC_RELEASE);
    }
    posted.on = 0;
}

/** @brief Whether the plane's picture can go out without a frame now. */
static int plane_due(void)
{
    return !rt.presenting && !rt.presentation.phase && !rt.presentation.failed && !devices.frame &&
           !rt.capturing && !rt.presentation.plane.over.w && !rt.presentation.needs_frame &&
           surface_presentation_stale(&rt.presentation);
}

/** @brief On the kernel thread: take the plane away between frames.
 *  @return 1 done, 2 while a frame is in work. */
static int drop_plane(void *arg)
{
    (void)arg;
    if (!rt.presentation.failed && (rt.presentation.phase || devices.frame)) return 2;
    (void)surface_presentation_plane(&rt.presentation, NULL);
    posted.on = 0;
    __atomic_store_n(&plane_serial, 0u, __ATOMIC_RELEASE);
    return 1;
}

void surface_desktop_plane_end(const struct tiku_window *window)
{
    if (!surface_os_in_desktop() || (wanted.window != window && wanted.on)) return;
    wanted.on = 0;
    wanted.plane = (surface_plane_t){0};
    if (!__atomic_load_n(&plane_serial, __ATOMIC_ACQUIRE)) return;
    while (surface_os_desktop_call(drop_plane, NULL) == 2) surface_os_desktop_wait(not_ready, NULL, 1000u);
}
#elif (SURFACE_VIDEO + 0)
int surface_desktop_plane(tiku_surface_t *to, const struct tiku_window *window, int dx, int dy,
                          const uint16_t *px, uint32_t w, uint32_t h, uint32_t pitch,
                          uint32_t sixteenths, uint32_t serial, uint32_t *key)
{
    (void)to; (void)window; (void)dx; (void)dy; (void)px; (void)w; (void)h; (void)pitch;
    (void)sixteenths; (void)serial; (void)key;
    return 0;
}

int surface_desktop_plane_picture(const uint16_t *px, uint32_t w, uint32_t h, uint32_t pitch,
                                  uint32_t serial)
{
    (void)px; (void)w; (void)h; (void)pitch; (void)serial;
    return 0;
}

int surface_desktop_plane_above(void) { return 0; }

int surface_desktop_plane_serial(uint32_t *serial)
{
    (void)serial;
    return 0;
}

void surface_desktop_plane_end(const struct tiku_window *window) { (void)window; }
#endif

static int submit_frame(void *arg)
{
    if (devices.frame) return -1;
    devices.frame = arg;
    if (++devices.serial == 0) devices.serial++;
    surface_os_desktop_kick();
    return 0;
}

int surface_desktop_present(const tiku_surface_t *surface, tiku_rect_t damage)
{
    frame_request_t request = {.surface = surface, .damage = damage};
#if SURFACE_PLANE
    plane_frame(surface, damage, &request.plane);
#endif
    if (surface_os_desktop_call(submit_frame, &request) < 0) return -1;
    wait_request(&request.done);
    return request.result;
}

static void release_frame(int result)
{
    frame_request_t *request = devices.frame;
    devices.frame = NULL;
    request->result = result;
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    surface_os_desktop_wake();
}

/* The SD card's queued media bridge: one request runs at a time. */
static _Alignas(8) unsigned char card_bridge[SURFACE_MEDIA_BRIDGE_BYTES];
static int card_submitted;
static uint64_t card_began;       /* when the pending request was first seen */
static uint32_t card_requests, card_polls, card_last_us, card_max_us; /* for the status line */
static uint64_t card_total_us;    /* time all finished requests took */
#define CARD_TURN_US 2000u        /* time a card request may take per kernel
                                   * turn, after the presentation's */
/* Its polls per turn while a frame is drawn or shown.  One of a FAT32 card
 * reads 4 KB, and a JPEG video needs more than one of them a turn. */
#if SURFACE_CARD_FAT
#define CARD_STEPS 2u
#else
#define CARD_STEPS 1u
#endif

/** @brief Whether a card request waits for the kernel. */
static int card_pending(void)
{
    return devices.card != NULL;
}

/** @brief Whether the pending card request may have the processor: the
 *  driver moves its bytes by polling on the kernel thread, which preempts
 *  the desktop thread.  The desktop thread's own request may, since that
 *  thread waits for it.  The job thread's may only while the desktop thread
 *  is blocked and no frame of its waits for the panel, so a press and the
 *  frames it brings come first. */
static int card_urgent(void)
{
    if (devices.card->foreground) return 1;
    return surface_os_desktop_blocked() && rt.presenting == 0u &&
           devices.frame == NULL;
}

/** @brief Advance the desktop's card request by one bridge phase; nonzero
 *  when it finished.  A busy queue is retried on a later turn. */
static int card_step(void)
{
    card_request_t *request = devices.card;
    if (!request) return 0;
    surface_media_io_t *io = request->io;
    if (!card_submitted) {
        int r;

        if (card_began == 0) card_began = surface_os_time();
        r = surface_os_media_submit(card_bridge, io);

        if (r == SURFACE_MEDIA_BUSY) return 0;
        if (r != SURFACE_MEDIA_OK) {
            io->result = r;
            devices.card = NULL;
            card_began = 0;
            __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
            return 1;
        }
        card_submitted = 1;
    }
    card_polls++;
    if (!surface_os_media_poll(card_bridge)) return 0;
    if (io->result == SURFACE_MEDIA_BUSY) {
        card_submitted = 0;
        return 0;
    }
    card_submitted = 0;
    card_requests++;
    card_last_us = (uint32_t)(surface_os_time() - card_began);
    card_total_us += card_last_us;
    if (card_last_us > card_max_us) card_max_us = card_last_us;
    card_began = 0;
    devices.card = NULL;
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    return 1;
}

/* Program counters of the preempted desktop thread, one per kernel turn. */
static uint32_t samples[SAMPLE_SLOTS];

uint64_t surface_desktop_now_us(void) { return surface_os_time(); }

static int submit_card(void *arg)
{
    if (!surface_desktop_bridge.card_mounted || devices.card) return -1;
    devices.card = arg;
    surface_os_desktop_kick();
    return 0;
}

/* The desktop thread and its job thread both ask for card requests; the
 * bridge carries one at a time. */
static pthread_mutex_t card_turn = PTHREAD_MUTEX_INITIALIZER;

#define CARD_NOW_US 5000000u    /* a start-up card request's limit */

/** @brief Run card request @p io to its end on the kernel thread, which
 *  asks only while the desktop starts, before its threads run: the bridge
 *  is polled here until the request ends, or cancelled past CARD_NOW_US. */
static void card_now(surface_media_io_t *io)
{
    uint64_t began = surface_os_time();
    int r;

    while ((r = surface_os_media_submit(card_bridge, io)) == SURFACE_MEDIA_BUSY) {
        (void)surface_os_media_poll(card_bridge);
        if (surface_os_time() - began > CARD_NOW_US) {
            io->result = SURFACE_MEDIA_UNAVAILABLE;
            return;
        }
    }
    if (r != SURFACE_MEDIA_OK) {
        io->result = r;
        return;
    }
    while (!surface_os_media_poll(card_bridge)) {
        if (surface_os_time() - began > CARD_NOW_US) {
            began = surface_os_time();
            while (!surface_os_media_cancel(card_bridge) && surface_os_time() - began < CARD_NOW_US) {
            }
            io->result = SURFACE_MEDIA_UNAVAILABLE;
            return;
        }
    }
}

/** @brief Run one bridge request to its end, from the desktop thread or the
 *  job thread through the owner's turns, or on the kernel thread itself. */
static void card_exchange(surface_media_io_t *io)
{
    if (surface_os_in_owner()) {
        card_now(io);
        return;
    }
    card_request_t request = {.io = io, .foreground = surface_os_in_desktop()};
    if (surface_os_desktop_call(submit_card, &request) == 0) wait_request(&request.done);
    else io->result = SURFACE_MEDIA_UNAVAILABLE;
}

#if SURFACE_CARD_FAT
/* The card holds a FAT32 volume: the thread that asks walks its folders and
 * files, and the bridge reads its sectors. */
#define CARD_FAT_BYTES (TIKU_POSIX_FAT_BYTES + 131072u)
static tiku_posix_fat_t card_fat;

static int card_sectors(void *context, uint32_t lba, uint32_t sectors, void *data)
{
    surface_media_io_t io = {.operation = SURFACE_MEDIA_SECTORS, .offset = lba,
                             .bytes = data, .length = (size_t)sectors * TIKU_FAT_SECTOR};

    (void)context;
    card_exchange(&io);
    return io.result != SURFACE_MEDIA_OK;
}

static uint32_t card_volume(void *context)
{
    (void)context;
    return surface_os_card_volume();
}

/** @brief Prepare the FAT32 reader; nonzero without memory for it. */
static int card_fat_start(void)
{
    static const tiku_posix_fat_source_t source = {card_sectors, card_volume, NULL};

    return tiku_posix_fat_init(&card_fat, &source, malloc(CARD_FAT_BYTES), CARD_FAT_BYTES);
}
#endif

unsigned surface_desktop_card_foreign(void) { return surface_os_media_foreign(card_bridge); }

void surface_desktop_card(surface_media_io_t *io)
{
    const int owner = surface_os_in_owner();

    if (!surface_desktop_bridge.card_mounted) {
        io->result = SURFACE_MEDIA_UNAVAILABLE;
        return;
    }
    if (!owner) (void)pthread_mutex_lock(&card_turn);
#if SURFACE_CARD_FAT
    tiku_posix_fat_request(&card_fat, io);
#else
    card_exchange(io);
#endif
    if (!owner) (void)pthread_mutex_unlock(&card_turn);
}

static int submit_map(void *arg)
{
    if (devices.map) return -1;
    devices.map = arg;
    surface_os_desktop_kick();
    return 0;
}

static int map_request(int kind, const int *edge)
{
    map_request_t request = {.kind = kind, .edge = edge};
    if (surface_os_desktop_call(submit_map, &request) < 0) return -1;
    wait_request(&request.done);
    return request.result;
}

/* The Deskbar clock's standing (TIKU_SHELL_CLOCK_STATE): the kernel's
 * wall-clock state, which tiku_rtc_state() reads safely on this thread. */
int tiku_shell_clock_state(void)
{
    switch (surface_os_clock_state()) {
    case SURFACE_CLOCK_SET:
        return TIKU_TRK_CLOCK_CURRENT;
    case SURFACE_CLOCK_RESUMED:
        return TIKU_TRK_CLOCK_RESUMED;
    default:
        return TIKU_TRK_CLOCK_UNSET;
    }
}

/* The shell's pointer map (TIKU_SHELL_TOUCH), which its calibration page
 * corrects. */
int tiku_shell_touch_fit(int x0, int x1, int y0, int y1)
{
    int edge[4] = { x0, x1, y0, y1 };

    return map_request(SURFACE_MAP_FIT, edge);
}

int tiku_shell_touch_keep(void) { return map_request(SURFACE_MAP_KEEP, NULL); }

void tiku_shell_touch_revert(void) { (void)map_request(SURFACE_MAP_REVERT, NULL); }

static int submit_camera(void *arg)
{
    if (devices.camera.kind) return -1;
    devices.camera = *(camera_request_t *)arg;
    devices.cam_len = 0;
    surface_os_desktop_kick();
    return 0;
}

int surface_desktop_camera(int kind, void *frame, uint8_t *out, uint32_t cap,
                           unsigned quality)
{
    if (kind < SURFACE_CAM_OPEN || kind > SURFACE_CAM_CLOSE) return -1;
    camera_request_t request = {kind, frame, out, cap, quality};
    return surface_os_desktop_call(submit_camera, &request);
}

static int camera_result(void *arg)
{
    if (devices.camera.kind) return SURFACE_CAMERA_BUSY;
    if (arg) *(uint32_t *)arg = devices.cam_len;
    return devices.cam_result;
}

int surface_desktop_camera_result(uint32_t *len)
{
    return surface_os_desktop_call(camera_result, len);
}

uint32_t surface_desktop_camera_picture(unsigned *half)
{
    uint32_t picture = __atomic_load_n(&devices.picture, __ATOMIC_ACQUIRE);
    if (half) *half = picture & 1u;
    return picture >> 1;
}

void surface_desktop_camera_drawn(uint32_t us)
{
    __atomic_store_n(&devices.draw_us, us, __ATOMIC_RELAXED);
    __atomic_add_fetch(&devices.drawn, 1, __ATOMIC_RELAXED);
}

/** @brief Advance the desktop's camera request by one turn; nonzero when
 *  it finished.  A frame or an encode starts on one turn and is polled on
 *  the later ones; open and close finish in the turn that starts them. */
static int camera_step(void)
{
    int rc = SURFACE_CAMERA_ERROR;
    uint32_t len = 0;

    if (!devices.camera.kind) return 0;
    if (!devices.cam_started) {
        switch (devices.camera.kind) {
        case SURFACE_CAM_OPEN:
            rc = devices.cam_opened ? SURFACE_CAMERA_OK : surface_os_camera_open();
            devices.cam_opened = rc == SURFACE_CAMERA_OK;
            if (devices.cam_opened) rc = surface_os_camera_stream(devices.camera.frame);
            break;
        case SURFACE_CAM_STREAM:
            if (devices.cam_opened) rc = surface_os_camera_stream(devices.camera.frame);
            break;
        case SURFACE_CAM_CLOSE:
            if (devices.cam_opened) {
                (void)surface_os_camera_stream(NULL);
                surface_os_camera_close();
            }
            devices.cam_opened = 0;
            rc = SURFACE_CAMERA_OK;
            break;
        case SURFACE_CAM_FRAME:
            if (devices.cam_opened) rc = surface_os_camera_capture(devices.camera.frame);
            break;
        case SURFACE_CAM_ENCODE:
            rc = surface_os_camera_encode(devices.camera.frame, devices.camera.quality, devices.camera.out, devices.camera.cap);
            break;
        default:
            break;
        }
        if (rc == SURFACE_CAMERA_BUSY) {
            devices.cam_started = 1;
            return 0;
        }
    } else {
        rc = devices.camera.kind == SURFACE_CAM_FRAME ? surface_os_camera_capture_poll() :
             surface_os_camera_encode_poll(&len);
        if (rc == SURFACE_CAMERA_BUSY) return 0;
        devices.cam_started = 0;
    }
    devices.cam_len = len;
    if (rc == SURFACE_CAMERA_OK && (devices.camera.kind == SURFACE_CAM_OPEN ||
                                    devices.camera.kind == SURFACE_CAM_STREAM))
        devices.stream_buffer = devices.camera.frame;
    if (devices.camera.kind == SURFACE_CAM_CLOSE || devices.camera.kind == SURFACE_CAM_FRAME)
        devices.stream_buffer = NULL;
    devices.cam_result = rc;
    devices.camera.kind = 0;
    return 1;
}

/** @brief Keep the newest streamed picture on the bridge, the cache's copy
 *  of its half dropped first; nonzero when it changed, so the desktop wakes
 *  to draw it. */
static int camera_watch(void)
{
    unsigned half = 0;
    uint32_t n = devices.stream_buffer ? surface_os_camera_newest(&half) : 0u;
    uint32_t picture = n ? n << 1 | half : 0u;

    if (picture == __atomic_load_n(&devices.picture, __ATOMIC_RELAXED)) return 0;
    if (n) surface_os_camera_drop(devices.stream_buffer, half);
    __atomic_store_n(&devices.picture, picture, __ATOMIC_RELEASE);
    return 1;
}

static void load_touch_map(void)
{
    unsigned char record[SURFACE_SETTINGS_BYTES];
    size_t length = 0;
    int result = surface_os_settings_read(record, sizeof record, &length);
    rt.map = surface_touch_map_default();
    rt.map_status = surface_settings_load(result, record, (unsigned)length, &rt.map);
}

/** @brief Answer the desktop's touch map request, if one waits: a fit
 *  corrects the map in force and stores nothing, keep stores it, and revert
 *  reads the stored map again, or takes the panel's default without one. */
static int apply_map(const map_request_t *request)
{
    surface_touch_map_t next;
    switch (request->kind) {
    case SURFACE_MAP_FIT:
        if (surface_touch_map_refit(&rt.map, request->edge, &next)) {
            rt.map = next;
            rt.map_status = SURFACE_SETTINGS_PENDING;
            return 0;
        }
        return -1;
    case SURFACE_MAP_KEEP:
        return surface_runtime_calibrate(&rt.map) &&
               rt.map_status == SURFACE_SETTINGS_SAVED ? 0 : -1;
    case SURFACE_MAP_REVERT:
        load_touch_map();
        return 0;
    default:
        return -1;
    }
}

static int map_step(void)
{
    map_request_t *request = devices.map;
    if (!request) return 0;
    devices.map = NULL;
    request->result = apply_map(request);
    __atomic_store_n(&request->done, 1, __ATOMIC_RELEASE);
    return 1;
}

/** @brief Whether the log ring has room for another byte. */
static int log_room(void *context)
{
    (void)context;
    return surface_desktop_bridge.log_head - surface_desktop_bridge.log_tail < SURFACE_DESKTOP_LOG;
}

void surface_desktop_log(const void *bytes, size_t length)
{
    surface_desktop_bridge_t *b = &surface_desktop_bridge;
    const unsigned char *p = bytes;
    int waits = surface_os_in_desktop();

    while (length-- > 0u) {
        unsigned head = b->log_head;

        if (head - b->log_tail >= SURFACE_DESKTOP_LOG) {
            /* The desktop thread waits for the kernel to print; any other
             * caller drops the rest. */
            if (!waits) break;
            surface_os_desktop_kick();
            surface_os_desktop_wait(log_room, NULL, 100000u);
            if (!log_room(NULL)) break;
            head = b->log_head;
        }
        b->log[head % SURFACE_DESKTOP_LOG] = (char)*p++;
        b->log_head = head + 1u;
    }
    surface_os_desktop_kick();
}

/* Set by the control file's "report"; tiku_report_asked() takes it. */
static volatile int report_asked;

int surface_runtime_hash(const char *path, size_t length)
{
    if (!rt.running || !path || !length || !path[0] || length >= sizeof devices.hash_path ||
        devices.hash_path[0]) return 0;
    memcpy(devices.hash_path, path, length);
    devices.hash_path[length] = '\0';
    __atomic_store_n(&devices.hash_ready, 1, __ATOMIC_RELEASE);
    surface_os_desktop_wake();
    return 1;
}

static int take_hash(void *path)
{
    if (!__atomic_exchange_n(&devices.hash_ready, 0, __ATOMIC_ACQ_REL)) return 0;
    memcpy(path, devices.hash_path, sizeof devices.hash_path);
    return 1;
}

static int finish_hash(void *unused)
{
    (void)unused;
    devices.hash_path[0] = '\0';
    return 0;
}

void surface_desktop_hash_poll(void)
{
    char path[SURFACE_HASH_PATH_BYTES];
    if (!__atomic_load_n(&devices.hash_ready, __ATOMIC_ACQUIRE) || surface_os_desktop_call(take_hash, path) != 1) return;
    surface_desktop_hash_file(path);
    (void)surface_os_desktop_call(finish_hash, NULL);
}

int surface_runtime_report(void)
{
    if (!rt.running) return 0;
    report_asked = 1;
    surface_os_desktop_wake();
    return 1;
}

int surface_desktop_report_asked(void)
{
    int asked = report_asked;

    report_asked = 0;
    return asked;
}

/** @brief Print the log ring in contiguous pieces. */
static void drain_log(void)
{
    surface_desktop_bridge_t *b = &surface_desktop_bridge;

    while (b->log_tail != b->log_head) {
        unsigned tail = b->log_tail, head = b->log_head;
        unsigned at = tail % SURFACE_DESKTOP_LOG;
        unsigned n = head - tail;

        if (n > SURFACE_DESKTOP_LOG - at) n = SURFACE_DESKTOP_LOG - at;
        surface_os_desktop_print(&b->log[at], n);
        b->log_tail = tail + n;
    }
}

/** @brief Queue one event; a full ring drops it. */
static void queue_event(tiku_input_event_t event, int mouse, uint64_t now)
{
    unsigned head = devices.head;

    if (head - devices.tail >= SURFACE_DESKTOP_EVENTS) return;
    event.time_us = now > INT64_MAX ? INT64_MAX : (int64_t)now;
    trace_slot[head % SURFACE_DESKTOP_EVENTS] = trace.next;
    devices.from_mouse[head % SURFACE_DESKTOP_EVENTS] = (uint8_t)mouse;
    devices.events[head % SURFACE_DESKTOP_EVENTS] = event;
    __atomic_store_n(&devices.head, head + 1u, __ATOMIC_RELEASE);
}

/** @brief Queue one pointer event.  A down event starts the measured delay
 *  until a frame the desktop drew after taking it is on the panel. */
static void post_button(tiku_event_type_t type, int x, int y, unsigned button, int mouse, uint64_t now)
{
    queue_event((tiku_input_event_t){ .type = type, .button = button, .x = x, .y = y }, mouse, now);
}

static void post(tiku_event_type_t type, int x, int y, uint64_t now)
{
    post_button(type, x, y, 1, 0, now);
}

void surface_desktop_cursor_shape(int shape)
{
    __atomic_store_n(&rt.mouse_shape, shape, __ATOMIC_RELEASE);
}

#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
static surface_bt_report_t bt_report;
static uint8_t held_keys[32];
static int bt_pending, caps_lock;

static void enqueue_hid_event(tiku_input_event_t e, uint64_t now)
{
    unsigned head = devices.head;
    e.time_us = now;
    devices.from_mouse[head % SURFACE_DESKTOP_EVENTS] = e.type == TIKU_EVENT_WHEEL;
    devices.events[head % SURFACE_DESKTOP_EVENTS] = e;
    __atomic_store_n(&devices.head, head + 1, __ATOMIC_RELEASE);
}

static int bluetooth_report(uint64_t now, int *dx, int *dy, unsigned *buttons, int *connected,
                            int *posted)
{
    if (!bt_pending && !surface_os_bt_report(&bt_report))
        return 0;
    bt_pending = 1;
    for (unsigned i = 0; i < 256; i++) {
        unsigned usage = (i + 224) % 256, mask = 1u << (usage % 8), b = usage / 8;
        if (!((bt_report.keys[b] ^ held_keys[b]) & mask))
            continue;
        if (devices.head - devices.tail >= SURFACE_DESKTOP_EVENTS - 5)
            return 0;
        held_keys[b] ^= mask;
        int down = !!(held_keys[b] & mask);
        if (usage == 57 && down)
            caps_lock = !caps_lock;
        tiku_input_event_t key;
        if (surface_hid_key(usage, down, bt_report.keys[28], caps_lock, &key)) {
            enqueue_hid_event(key, now);
            *posted = 1;
        }
    }
    if (bt_report.wheel) {
        tiku_input_event_t e = {
            .type = TIKU_EVENT_WHEEL, .x = rt.pointer.x, .y = rt.pointer.y, .dy = -bt_report.wheel};
        enqueue_hid_event(e, now);
        *posted = 1;
    }
    *dx = bt_report.dx;
    *dy = bt_report.dy;
    *buttons = bt_report.buttons;
    *connected = bt_report.connected;
    bt_pending = 0;
    return 1;
}
#endif

/** @brief A touch holds the pointer until lift; a mouse drag holds it until
 * its buttons are up. Leave room in the input ring for a complete report. */
static int mouse_input(uint64_t now)
{
    static const unsigned button_number[] = {1, 3, 2};
    int posted = 0;
    surface_mouse_settings_t prefs = surface_mouse_settings();
    for (unsigned n = 0; n < 16 && devices.head - devices.tail <= SURFACE_DESKTOP_EVENTS - 4; ++n) {
        int dx, dy, connected;
        unsigned buttons;
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
        if (!bluetooth_report(now, &dx, &dy, &buttons, &connected, &posted))
            break;
#else
        if (!surface_os_mouse_read(&rt.mouse_sequence, &dx, &dy, &buttons, &connected)) break;
#endif
        int attached = connected && !rt.mouse_connected;
        rt.mouse_connected = connected;
        if (rt.touch_active || rt.mouse_blocked) {
            rt.mouse_blocked = buttons != 0;
            continue;
        }
        int moved = surface_mouse_move(&rt.pointer, prefs, dx, dy);
        unsigned changed = buttons ^ rt.mouse_buttons;
        if (attached || dx || dy || changed) rt.mouse_visible = connected;
        if (!connected) rt.mouse_visible = 0;
        if (moved || attached) {
            post_button(TIKU_EVENT_POINTER_MOVE, rt.pointer.x, rt.pointer.y, 0, 1, now);
            posted = 1;
        }
        for (unsigned i = 0; i < 3; ++i) {
            unsigned bit = 1u << i;
            if (changed & bit) {
                post_button(buttons & bit ? TIKU_EVENT_POINTER_DOWN : TIKU_EVENT_POINTER_UP,
                            rt.pointer.x, rt.pointer.y, button_number[i], 1, now);
                posted = 1;
            }
        }
        rt.mouse_buttons = buttons;
    }
    if (!rt.touch_active && rt.mouse_visible) {
        surface_presentation_cursor(&rt.presentation, __atomic_load_n(&rt.mouse_shape, __ATOMIC_ACQUIRE),
                                    prefs.size, rt.pointer.x, rt.pointer.y);
    } else if (rt.presentation.mark_on == 2) {
        surface_presentation_cursor(&rt.presentation, -1, 0, 0, 0);
    }
    return posted;
}

int surface_desktop_input_ready(void *unused)
{
    (void)unused;
    return __atomic_load_n(&devices.head, __ATOMIC_ACQUIRE) !=
               __atomic_load_n(&devices.tail, __ATOMIC_ACQUIRE) ||
           surface_ui_vfs_pending();
}

void surface_ui_vfs_wake(void)
{
    if (rt.running) surface_os_desktop_wake();
}

/** @brief Whether @p event says where the fingers are. */
static int follows(const tiku_input_event_t *event)
{
    return event->type == TIKU_EVENT_POINTER_MOVE ||
           (event->type == TIKU_EVENT_PINCH && event->button == 1u);
}

/** @brief Whether a move or pinch is dropped for a later one of its kind,
 *  queued from @p tail on with only moves and pinches between them: the
 *  desktop sees where the fingers are now, not where they were while a
 *  frame was drawn. */
static int superseded(const tiku_input_event_t *event, int mouse, unsigned tail)
{
    if (!follows(event)) return 0;
    for (; tail != devices.head; tail++) {
        const tiku_input_event_t *next = &devices.events[tail % SURFACE_DESKTOP_EVENTS];

        if (devices.from_mouse[tail % SURFACE_DESKTOP_EVENTS] != mouse || !follows(next)) return 0;
        if (next->type == event->type) return 1;
    }
    return 0;
}

static int take_input(void *arg)
{
    tiku_input_event_t *event = arg;
    unsigned tail = devices.tail;

    if (tail == devices.head) return 0;
    int mouse = devices.from_mouse[tail % SURFACE_DESKTOP_EVENTS];
    uint8_t traced = trace_slot[tail % SURFACE_DESKTOP_EVENTS];
    *event = devices.events[tail % SURFACE_DESKTOP_EVENTS];
    trace_slot[tail % SURFACE_DESKTOP_EVENTS] = 0;
    tail++;
    while (superseded(event, mouse, tail)) {
        if (traced) trace.dropped++;
        traced = trace_slot[tail % SURFACE_DESKTOP_EVENTS];
        *event = devices.events[tail % SURFACE_DESKTOP_EVENTS];
        trace_slot[tail % SURFACE_DESKTOP_EVENTS] = 0;
        tail++;
    }
    __atomic_store_n(&devices.tail, tail, __ATOMIC_RELEASE);
    if (traced) {
        trace_records[traced - 1u].present = (uint32_t)devices.serial + 1u;
        trace_records[traced - 1u].waiting = 1;
        trace.taken = traced;
    }
    if (event->type == TIKU_EVENT_POINTER_DOWN) {
        rt.input_at = (uint64_t)event->time_us;
        rt.input_taken = surface_os_time();
        devices.down_serial = devices.serial;
        devices.down_taken = 1;
    }
    return mouse ? 2 : 1;
}

int surface_desktop_input(tiku_input_event_t *event)
{
    return surface_desktop_input_ready(NULL) ? surface_os_desktop_call(take_input, event) : 0;
}

int surface_runtime_keys(const char *text, size_t length)
{
    unsigned head = devices.head;
    if (!rt.running || !length || length > SURFACE_DESKTOP_EVENTS ||
        head - devices.tail > SURFACE_DESKTOP_EVENTS - length) return 0;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c != 3 && c != '\r' && (c < 32 || c > 126)) return 0;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        tiku_input_event_t key = {.type = TIKU_EVENT_KEY_DOWN, .key = c,
                                  .time_us = (int64_t)surface_os_time()};
        if (c == '\r') key.key = TIKU_KEY_RETURN;
        else if (c == 3) {
            key.key = 'c';
            key.modifiers = TIKU_MOD_CMD;
        } else key.text[0] = (char)c;
        devices.from_mouse[(head + i) % SURFACE_DESKTOP_EVENTS] = 0;
        devices.events[(head + i) % SURFACE_DESKTOP_EVENTS] = key;
    }
    __atomic_store_n(&devices.head, head + (unsigned)length, __ATOMIC_RELEASE);
    surface_os_desktop_wake();
    return 1;
}

static void release(uint64_t now);
static int contact(int x, int y, unsigned id, uint64_t now);
static int second(int x0, int y0, int x1, int y1, uint64_t now);

/* The touch path's last pointer events, for /surface/touchlog. */
#define TOUCH_LOG 80u
#define TOUCH_QUICK_US 60000u   /* a press this soon after a release is no second touch */
typedef struct { char kind; uint16_t x, y, moves; uint32_t ms; } touch_log_t;
static touch_log_t touch_log[TOUCH_LOG];
static unsigned touch_log_head;
static uint64_t touch_lift_at;  /* when the touch path last released, 0 before */

/** @brief Keep one event of the touch path; moves in a row share a line. */
static void touch_note(char kind, int x, int y, uint64_t now)
{
    touch_log_t *last = touch_log_head ? &touch_log[(touch_log_head - 1u) % TOUCH_LOG] : NULL;

    if (kind == 'm' && last != NULL && last->kind == 'm') {
        last->x = (uint16_t)x;
        last->y = (uint16_t)y;
        last->ms = (uint32_t)(now / 1000u);
        if (last->moves < UINT16_MAX) last->moves++;
        return;
    }
    touch_log[touch_log_head % TOUCH_LOG] =
        (touch_log_t){ kind, (uint16_t)x, (uint16_t)y, 1u, (uint32_t)(now / 1000u) };
    touch_log_head++;
}

int surface_runtime_touch_log(char *buffer, size_t capacity)
{
    unsigned count = touch_log_head < TOUCH_LOG ? touch_log_head : TOUCH_LOG;
    unsigned first = touch_log_head - count;
    uint32_t before = 0;
    size_t used = 0;

    if (buffer == NULL || capacity == 0u) return 0;
    buffer[0] = 0;
    for (unsigned i = first; i != touch_log_head; i++) {
        const touch_log_t *e = &touch_log[i % TOUCH_LOG];
        int n = snprintf(buffer + used, capacity - used, "%c %u,%u +%lu n=%u\n", e->kind,
                         (unsigned)e->x, (unsigned)e->y,
                         (unsigned long)(i == first ? 0u : e->ms - before), (unsigned)e->moves);

        if (n < 0 || (size_t)n >= capacity - used) break;
        used += (size_t)n;
        before = e->ms;
    }
    return (int)used;
}

int surface_runtime_inject(char kind, unsigned x, unsigned y)
{
    uint64_t now = surface_os_time();

    if (!rt.running || x >= SURFACE_DESKTOP_W || y >= SURFACE_DESKTOP_H) return 0;
    switch (kind) {
    case 'd': post(TIKU_EVENT_POINTER_DOWN, (int)x, (int)y, now); break;
    case 'm': post(TIKU_EVENT_POINTER_MOVE, (int)x, (int)y, now); break;
    case 'u': post(TIKU_EVENT_POINTER_UP, (int)x, (int)y, now); break;
    case 't':
        post(TIKU_EVENT_POINTER_DOWN, (int)x, (int)y, now);
        post(TIKU_EVENT_POINTER_UP, (int)x, (int)y, now);
        break;
    case 'D':
        post(TIKU_EVENT_POINTER_DOWN, (int)x, (int)y, now);
        post(TIKU_EVENT_POINTER_UP, (int)x, (int)y, now);
        post(TIKU_EVENT_POINTER_DOWN, (int)x, (int)y, now);
        post(TIKU_EVENT_POINTER_UP, (int)x, (int)y, now);
        break;
    case 'f':
        (void)contact((int)x, (int)y, 0u, now);
        rt.touch_held = 1;
        break;
    case 'l':
        if (rt.touch_active) release(now);
        rt.touch_held = 0;
        break;
#if SURFACE_TOUCH_MODE
    case 'k':
        /* The mark with no finger: it stays until a finger moves it. */
        surface_presentation_mark(&rt.presentation, 1, (int)x, (int)y);
        break;
#endif
    default: return 0;
    }
    surface_os_desktop_wake();
    return 1;
}

/** @brief Post one move of the replay, with a trace record while a trace
 *  is armed.  A move the full event ring refuses counts as dropped. */
static void replay_move(unsigned step, uint64_t now)
{
    int x = replay.x0 + (replay.x1 - replay.x0) * (int)step / (int)replay.steps;
    int y = replay.y0 + (replay.y1 - replay.y0) * (int)step / (int)replay.steps;

    if (trace.armed && trace.count == TRACE_SLOTS) trace.overflow++;
    if (trace.armed && trace.count < TRACE_SLOTS) {
        uint64_t due = replay.start + (uint64_t)step * replay.period;

        trace_records[trace.count] = (trace_record_t){
            .seq = (uint16_t)step, .x = (int16_t)x, .y = (int16_t)y,
            .sched = (uint32_t)(due - trace.armed_at), .post = (uint32_t)(now - trace.armed_at) };
        trace.next = (uint8_t)++trace.count;
        if (devices.head - devices.tail >= SURFACE_DESKTOP_EVENTS) trace.dropped++;
    }
    post(TIKU_EVENT_POINTER_MOVE, x, y, now);
    trace.next = 0;
}

/** @brief Post one step of a replayed pinch, the last with the lift. */
static void replay_fingers(unsigned step, uint64_t now)
{
    int apart = replay.x1 + (replay.y1 - replay.x1) * (int)step / (int)replay.steps;
    int x = replay.x0 - apart / 2;

    (void)contact(x, replay.y0, 0u, now);
    (void)second(x, replay.y0, x + apart, replay.y0, now);
    rt.touch_held = step != replay.steps;
    if (step == replay.steps) release(now);
}

/** @brief Post the replay's moves that are due at @p now; nonzero when
 *  one was posted. */
static int replay_due(uint64_t now)
{
    int posted = 0;

    while (replay.steps && now - replay.start >= (uint64_t)replay.next * replay.period) {
        if (replay.pinch) replay_fingers(replay.next, now);
        else replay_move(replay.next, now);
        if (replay.next++ == replay.steps) replay.steps = 0;
        posted = 1;
    }
    return posted;
}

int surface_runtime_replay(unsigned x0, unsigned y0, unsigned x1, unsigned y1, unsigned steps,
                           unsigned period_ms)
{
    if (!rt.running || x0 >= SURFACE_DESKTOP_W || x1 >= SURFACE_DESKTOP_W ||
        y0 >= SURFACE_DESKTOP_H || y1 >= SURFACE_DESKTOP_H || steps == 0u ||
        steps > TRACE_SLOTS || period_ms == 0u || period_ms > REPLAY_PERIOD_MS) return 0;
    if (replay.steps) return -1;
    replay.start = surface_os_time();
    replay.period = period_ms * 1000u;
    replay.x0 = (int16_t)x0;
    replay.y0 = (int16_t)y0;
    replay.x1 = (int16_t)x1;
    replay.y1 = (int16_t)y1;
    replay.next = 1;
    replay.steps = (uint16_t)steps;
    replay.pinch = 0;
    return 1;
}

int surface_runtime_pinch(unsigned x, unsigned y, unsigned from, unsigned to, unsigned steps,
                          unsigned period_ms)
{
    unsigned half = ((from > to ? from : to) + 1u) / 2u;
    int started;

    if ((rt.touch_active && !replay.steps) || from == 0u || to == 0u || half > x ||
        x + half >= SURFACE_DESKTOP_W) return 0;
    started = surface_runtime_replay(x, y, from, 0u, steps, period_ms);
    if (started <= 0) return started;
    replay.y1 = (int16_t)to;
    replay.pinch = 1;
    replay.next = 0;
    return 1;
}

int surface_runtime_trace(int on)
{
    if (!rt.running) return 0;
    if (!on) {
        trace.armed = 0;
        return 1;
    }
    if (replay.steps) return 0;
    memset(trace_slot, 0, sizeof trace_slot);
    memset(&trace, 0, sizeof trace);
    trace.armed_at = surface_os_time();
    trace.armed = 1;
    return 1;
}

int surface_runtime_trace_read(char *buffer, size_t capacity)
{
    unsigned waiting = 0;
    size_t used;
    int n;

    for (uint32_t i = trace.waiting; i < trace.taken; i++) waiting += trace_records[i].waiting;
    n = snprintf(buffer, capacity,
                 "schema=1 armed=%u replay=%u count=%lu overflow=%lu dropped_moves=%lu waiting=%u\n",
                 (unsigned)trace.armed, replay.steps ? 1u : 0u, (unsigned long)trace.count,
                 (unsigned long)trace.overflow, (unsigned long)trace.dropped, waiting);
    if (n < 0 || (size_t)n >= capacity) return 0;
    used = (size_t)n;
    for (uint32_t i = 0; i < trace.count; i++) {
        const trace_record_t *r = &trace_records[i];

        n = snprintf(buffer + used, capacity - used, "T %u %d %d %lu %lu %lu %lu\n",
                     (unsigned)r->seq, r->x, r->y, (unsigned long)r->sched,
                     (unsigned long)r->post, r->waiting ? 0ul : (unsigned long)r->present,
                     (unsigned long)r->pixels);
        if (n < 0 || (size_t)n >= capacity - used) {
            buffer[used] = 0;
            break;
        }
        used += (size_t)n;
    }
    return (int)used;
}

int surface_runtime_drag(unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    uint64_t now = surface_os_time();

    if (!rt.running || x0 >= SURFACE_DESKTOP_W || x1 >= SURFACE_DESKTOP_W ||
        y0 >= SURFACE_DESKTOP_H || y1 >= SURFACE_DESKTOP_H) return 0;
    post(TIKU_EVENT_POINTER_DOWN, (int)x0, (int)y0, now);
    for (int k = 1; k <= 8; k++)
        post(TIKU_EVENT_POINTER_MOVE, (int)x0 + ((int)x1 - (int)x0) * k / 8,
             (int)y0 + ((int)y1 - (int)y0) * k / 8, now);
    post(TIKU_EVENT_POINTER_UP, (int)x1, (int)y1, now);
    surface_os_desktop_wake();
    return 1;
}

/** @brief Post the pinch's state, unless @p what is SURFACE_PINCH_NONE. */
static int post_pinch(int what, uint64_t now)
{
    if (what == SURFACE_PINCH_NONE) return 0;
    queue_event((tiku_input_event_t){ .type = TIKU_EVENT_PINCH, .button = what == SURFACE_PINCH_MOVE,
                                      .x = rt.pinch.x, .y = rt.pinch.y,
                                      .dx = rt.pinch.apart, .dy = rt.pinch.landed }, 0, now);
    return 1;
}

/** @brief The second finger beside the pressed one, as pinch events. */
static int second(int x0, int y0, int x1, int y1, uint64_t now)
{
    int was = rt.pinch.on, what = surface_pinch_contacts(&rt.pinch, x0, y0, x1, y1);

    if (!was) touch_note('p', x1, y1, now);
    return post_pinch(what, now);
}

/** @brief The finger left the panel: release the pointer where it is. */
static void release(uint64_t now)
{
    int x = rt.touch_x, y = rt.touch_y;

    (void)post_pinch(surface_pinch_lift(&rt.pinch), now);
#if SURFACE_TOUCH_MODE
    (void)surface_gesture_lift(&rt.gesture, now, &x, &y);
    surface_presentation_mark(&rt.presentation, 0, 0, 0);
#endif
    post(TIKU_EVENT_POINTER_UP, x, y, now);
    touch_note('u', x, y, now);
    rt.input.ups++;
    touch_lift_at = now ? now : 1u;
    rt.touch_active = 0;
}

/** @brief One touch report as pointer down, move and up events. */
static int touch(const surface_touch_report_t *r, uint64_t now)
{
    unsigned i, primary, other;
    int posted, x, y, x1, y1;

    rt.input.reports++;
    if (rt.mouse_buttons) return 0;
    if (r->cancel || r->count > SURFACE_TOUCH_CONTACTS) {
        rt.input.errors++;
        if (rt.touch_active) {
            release(now);
            return 1;
        }
        return 0;
    }
    rt.input.contacts = r->count;
    rt.last_report = now;
    if (r->count == 0u) {
        /* A finger placed by the control file stays until "lift". */
        if (!rt.touch_active || rt.touch_held) return 0;
        release(now);
        return 1;
    }
    primary = 0;
    for (i = 0; i < r->count; i++) {
        if (rt.touch_active && r->points[i].id == rt.touch_id) {
            primary = i;
            break;
        }
        if (r->points[i].id < r->points[primary].id) primary = i;
    }
    rt.input.id = r->points[primary].id;
    rt.input.x = r->points[primary].x;
    rt.input.y = r->points[primary].y;
    rt.touch_held = 0;
    surface_touch_map_point(&rt.map, r->points[primary].x, r->points[primary].y, &x, &y);
    posted = contact(x, y, r->points[primary].id, now);
    if (r->count < 2u) return post_pinch(surface_pinch_lift(&rt.pinch), now) || posted;
    other = primary == 0u ? 1u : 0u;
    for (i = 0; i < r->count; i++) {
        if (i != primary && rt.pinch.on && r->points[i].id == rt.second_id) other = i;
    }
    rt.second_id = r->points[other].id;
    surface_touch_map_point(&rt.map, r->points[other].x, r->points[other].y, &x1, &y1);
    return second(x, y, x1, y1, now) || posted;
}

/** @brief The primary contact at panel point (@p x, @p y) as pointer events. */
static int contact(int x, int y, unsigned id, uint64_t now)
{
    if (rt.mouse_buttons) return 0;
    rt.mouse_visible = 0;
#if SURFACE_TOUCH_MODE
    int px = rt.touch_x, py = rt.touch_y, event;

    /* The mark follows the finger itself; the pointer follows the gesture,
     * which holds a press still inside the slop. */
    surface_presentation_mark(&rt.presentation, 1, x, y);
    event = surface_gesture_contact(&rt.gesture, x, y, now, &px, &py);
    if (!rt.touch_active) {
        rt.touch_active = 1;
        rt.touch_id = id;
    }
    rt.touch_x = px;
    rt.touch_y = py;
    if (event == SURFACE_GESTURE_NONE) return 0;
    if (event == SURFACE_GESTURE_DOWN) {
        if (px != x || py != y) touch_note('r', x, y, now);
        rt.input.downs++;
        if (touch_lift_at != 0u) {
            uint32_t gap = (uint32_t)((now - touch_lift_at) / 1000u);

            if (now - touch_lift_at < TOUCH_QUICK_US) rt.input.quick++;
            if (rt.input.gap_ms == 0u || gap < rt.input.gap_ms) rt.input.gap_ms = gap ? gap : 1u;
        }
    }
    touch_note(event == SURFACE_GESTURE_DOWN ? 'd' : 'm', px, py, now);
    post(event == SURFACE_GESTURE_DOWN ? TIKU_EVENT_POINTER_DOWN : TIKU_EVENT_POINTER_MOVE,
         px, py, now);
    return 1;
#else
    if (!rt.touch_active) {
        rt.touch_active = 1;
        rt.touch_id = id;
        rt.touch_x = x;
        rt.touch_y = y;
        post(TIKU_EVENT_POINTER_DOWN, x, y, now);
        return 1;
    }
    if (x == rt.touch_x && y == rt.touch_y) return 0;
    rt.touch_x = x;
    rt.touch_y = y;
    post(TIKU_EVENT_POINTER_MOVE, x, y, now);
    return 1;
#endif
}

int surface_touch_map_valid(const surface_touch_map_t *m)
{
    return m != NULL && m->x_min < m->x_max && m->y_min < m->y_max &&
           m->swap <= 1 && m->invert_x <= 1 && m->invert_y <= 1;
}

static tiku_present_result_t scan_submit(void *context, unsigned back, tiku_rect_t r,
                                         uint64_t ticket)
{
    (void)context;
    int result = surface_os_display_submit(back, (unsigned)r.x, (unsigned)r.y,
                                           (unsigned)r.w, (unsigned)r.h, ticket);
    return result == SURFACE_SCANOUT_OK ? TIKU_PRESENT_OK : TIKU_PRESENT_ERROR;
}

static tiku_present_result_t scan_poll(void *context, uint64_t ticket)
{
    (void)context;
    int result = surface_os_display_poll(ticket);

    return result == SURFACE_SCANOUT_OK ? TIKU_PRESENT_OK :
           result == SURFACE_SCANOUT_BUSY ? TIKU_PRESENT_BUSY : TIKU_PRESENT_ERROR;
}

/** @brief Start hardware conversion of a view part.
 *  @return 0 running, 1 while a codec has the hardware and CONVERT_WAIT_US
 *  have not passed since the part first asked, else -1 refused. */
static int scan_convert(void *context, unsigned back, const tiku_present_view_t *v, tiku_rect_t r)
{
    int result = surface_os_display_convert(back, v->pixels, (unsigned)v->stride, (unsigned)r.x,
        (unsigned)r.y, (unsigned)r.w, (unsigned)r.h);
    uint64_t now = surface_os_time();

    (void)context;
    if (result == SURFACE_SCANOUT_BUSY && (!rt.convert_asked || now - rt.convert_since < CONVERT_WAIT_US)) {
        if (!rt.convert_asked) rt.convert_since = now;
        rt.convert_asked = 1;
        return 1;
    }
    rt.convert_asked = 0;
    return result == SURFACE_SCANOUT_OK ? 0 : -1;
}

/** @brief Return 1 while the conversion runs, 0 when done or -1 on failure. */
static int scan_convert_poll(void *context)
{
    (void)context;
    int result = surface_os_display_convert_poll();

    return result == SURFACE_SCANOUT_BUSY ? 1 : result == SURFACE_SCANOUT_OK ? 0 : -1;
}

/** @brief Make the pointer mark drawn into the buffer on show visible. */
static int scan_amend(void *context, unsigned buffer, tiku_rect_t r)
{
    (void)context;
    return surface_os_display_amend(buffer, (unsigned)r.x, (unsigned)r.y,
                                    (unsigned)r.w, (unsigned)r.h);
}

#if SURFACE_SCANOUT_BUFFERS > 2u
/** @brief Whether the panel has the buffer submitted with @p ticket. */
static int scan_queued(void *context, uint64_t ticket)
{
    (void)context;
    return surface_os_display_queued(ticket);
}
#endif

#if SURFACE_PLANE
/** @brief A hardware step other than a conversion, by the rule of scan_convert(). */
static int scan_step(int result)
{
    uint64_t now = surface_os_time();

    if (result == SURFACE_SCANOUT_BUSY && (!rt.convert_asked || now - rt.convert_since < CONVERT_WAIT_US)) {
        if (!rt.convert_asked) rt.convert_since = now;
        rt.convert_asked = 1;
        return 1;
    }
    rt.convert_asked = 0;
    return result == SURFACE_SCANOUT_OK ? 0 : -1;
}

/** @brief Start scaling the plane's picture into buffer @p back. */
static int scan_picture(void *context, unsigned back, const surface_plane_t *plane)
{
    (void)context;
    return scan_step(surface_os_display_put(back, (unsigned)plane->at.x, (unsigned)plane->at.y,
                                            plane->pixels, plane->stride, plane->w, plane->h,
                                            plane->scale));
}

/** @brief Start copying a rectangle of buffer @p from into buffer @p back. */
static int scan_copy(void *context, unsigned back, unsigned from, tiku_rect_t r)
{
    (void)context;
    return scan_step(surface_os_display_copy(back, from, (unsigned)r.x, (unsigned)r.y,
                                             (unsigned)r.w, (unsigned)r.h));
}
#endif

static const surface_scanout_ops_t scanout = {
    .submit = scan_submit, .poll = scan_poll, .amend = scan_amend, .convert = scan_convert,
    .convert_poll = scan_convert_poll,
#if SURFACE_SCANOUT_BUFFERS > 2u
    .queued = scan_queued,
#endif
#if SURFACE_PLANE
    .picture = scan_picture, .copy = scan_copy,
#endif
};


/** @brief The presentation lease ends: the frame is on the panel, or failed. */
int tiku_framebuffer_complete(tiku_framebuffer_t *owner, uint64_t token,
                              tiku_present_result_t result)
{
    surface_desktop_bridge_t *b = &surface_desktop_bridge;
    uint64_t now = surface_os_time();

    if (owner != &rt.owner || !devices.frame || !token || token != rt.presenting) return 0;
    rt.presenting = 0;
    b->frames++;
    rt.frame.completed++;
    rt.frame.frame_us = (uint32_t)(now - rt.frame_started);
    if (rt.frame.frame_us > rt.frame.max_frame_us) rt.frame.max_frame_us = rt.frame.frame_us;
    if (result == TIKU_PRESENT_OK && devices.down_taken && token > devices.down_serial) {
        uint64_t elapsed = now - rt.input_at;
        uint64_t queued = rt.input_taken - rt.input_at;
        uint64_t drawn = rt.frame_started - rt.input_taken;
        rt.frame.input_frame = rt.frame.completed;
        rt.frame.input_us = elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
        rt.frame.input_queue_us = queued > UINT32_MAX ? UINT32_MAX : (uint32_t)queued;
        rt.frame.input_submit_us = drawn > UINT32_MAX ? UINT32_MAX : (uint32_t)drawn;
        rt.frame.input_present_us = rt.frame.frame_us;
        rt.frame.input_pixels = rt.region_px;
        devices.down_taken = 0;
    }
    if (result == TIKU_PRESENT_OK) {
        for (uint32_t i = trace.waiting; i < trace.taken; i++) {
            trace_record_t *r = &trace_records[i];

            if (!r->waiting || (int32_t)((uint32_t)token - r->present) < 0) continue;
            r->present = (uint32_t)(now - trace.armed_at);
            r->pixels = rt.region_px;
            r->waiting = 0;
        }
        while (trace.waiting < trace.taken && !trace_records[trace.waiting].waiting)
            trace.waiting++;
    }
    release_frame(result == TIKU_PRESENT_OK ? 0 : -1);
    return 1;
}

/** @brief Write the run of equal pixels at @p x of @p row as two hex digits
 *  of length, at most 255, and four of RGB565; return the run's length. */
static unsigned capture_run(const uint16_t *row, unsigned x, char out[6])
{
    static const char hex[] = "0123456789abcdef";
    unsigned run = 1, color = row[x];

    while (run < 255 && x + run < SURFACE_DESKTOP_W && row[x + run] == color) run++;
    out[0] = hex[run >> 4];
    out[1] = hex[run & 15];
    for (int shift = 12; shift >= 0; shift -= 4) out[5 - shift / 4] = hex[(color >> shift) & 15];
    return run;
}

/** @brief Send up to 32 RGB565 runs from the frozen front buffer per kernel turn. */
static void capture_chunk(void)
{
    const uint16_t *row = rt.rgb[rt.presentation.front] + rt.capture_row * SURFACE_DESKTOP_W;
    char chunk[8 + 32 * 6];
    size_t n = 0;
    unsigned x = rt.capture_x;

    if (x == 0) n = (size_t)snprintf(chunk, sizeof chunk, "F%03u ", rt.capture_row);
    for (unsigned i = 0; i < 32 && x < SURFACE_DESKTOP_W; i++) {
        x += capture_run(row, x, chunk + n);
        n += 6;
    }
    if (x == SURFACE_DESKTOP_W) {
        chunk[n++] = '\n';
        x = 0;
        rt.capture_row++;
    }
    rt.capture_x = x;
    surface_os_desktop_print(chunk, n);
    if (rt.capture_row == SURFACE_DESKTOP_H) {
        static const char end[] = "CAPTURE END\n";
        surface_os_desktop_print(end, sizeof end - 1u);
        rt.capturing = 0;
    }
}

/* Present in a profile build only; see heap_profile.c. */
extern void surface_desktop_heap_report(void (*print)(const void *, size_t)) __attribute__((weak));

int surface_runtime_heap_report(void)
{
    if ((uintptr_t)surface_desktop_heap_report == 0u) return 0;
    surface_desktop_heap_report(surface_os_desktop_print);
    return 1;
}

int surface_runtime_samples(void)
{
    char head[80];
    int n;

    if (!rt.running || rt.capturing || rt.sample_dump != UINT32_MAX) return 0;
    rt.sample_end = rt.sample_head;
    rt.sample_dump = rt.sample_end > SAMPLE_SLOTS ? rt.sample_end - SAMPLE_SLOTS : 0u;
    n = snprintf(head, sizeof head, "SAMPLES BEGIN taken=%lu idle=%lu\n",
                 (unsigned long)rt.sample_end, (unsigned long)rt.sample_idle);
    surface_os_desktop_print(head, (size_t)n);
    return 1;
}

/** @brief Print the next line of the sample dump. */
static void sample_line(void)
{
    char line[16 + SAMPLE_LINE * 9];
    int at = snprintf(line, sizeof line, "S");

    for (unsigned i = 0; i < SAMPLE_LINE && rt.sample_dump < rt.sample_end; i++, rt.sample_dump++)
        at += snprintf(line + at, sizeof line - (size_t)at, " %08lx",
                       (unsigned long)samples[rt.sample_dump % SAMPLE_SLOTS]);
    line[at++] = '\n';
    surface_os_desktop_print(line, (size_t)at);
    if (rt.sample_dump == rt.sample_end) {
        static const char end[] = "SAMPLES END\n";

        surface_os_desktop_print(end, sizeof end - 1u);
        rt.sample_dump = UINT32_MAX;
    }
}

int surface_runtime_capture(void)
{
    if (!rt.running || rt.capturing || rt.presenting || rt.presentation.phase ||
        rt.presentation.flying || rt.sample_dump != UINT32_MAX) return 0;
    rt.capturing = 1;
    rt.capture_row = rt.capture_x = 0;
    {
        char head[64];
        int n = snprintf(head, sizeof head, "CAPTURE BEGIN %d %d front=%u\n",
                         SURFACE_DESKTOP_W, SURFACE_DESKTOP_H, rt.presentation.front);

        surface_os_desktop_print(head, (size_t)n);
    }
    return 1;
}

int surface_runtime_capture_hold(int on)
{
    if (!rt.running) return 0;
    if (!on) {
        if (rt.capturing != CAPTURE_HELD) return 0;
        rt.capturing = 0;
        surface_os_desktop_kick();
        return 1;
    }
    if (rt.capturing || rt.presenting || rt.presentation.phase || rt.presentation.flying ||
        rt.sample_dump != UINT32_MAX) return 0;
    rt.capturing = CAPTURE_HELD;
    rt.capture_row = 0;
    rt.capture_read = (uint32_t)(surface_os_time() / 1000u);
    return 1;
}

int surface_runtime_capture_seek(unsigned row)
{
    if (!rt.running || rt.capturing != CAPTURE_HELD || row >= SURFACE_DESKTOP_H) return 0;
    rt.capture_row = row;
    return 1;
}

int surface_runtime_capture_read(char *buffer, size_t capacity)
{
    int held = rt.running && rt.capturing == CAPTURE_HELD;
    unsigned row = held ? rt.capture_row : 0u;
    size_t used;
    int n = snprintf(buffer, capacity, "schema=1 held=%d width=%d height=%d front=%u row=%u\n",
                     held, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H, rt.presentation.front, row);

    if (n < 0 || (size_t)n >= capacity) return 0;
    used = (size_t)n;
    if (!held) return (int)used;
    for (; row < SURFACE_DESKTOP_H; row++) {
        const uint16_t *pixels = rt.rgb[rt.presentation.front] + row * SURFACE_DESKTOP_W;
        size_t at = used;
        unsigned x = 0;

        n = snprintf(buffer + at, capacity - at, "F%03u ", row);
        if (n < 0 || (size_t)n >= capacity - at) break;
        at += (size_t)n;
        /* A run, the row's newline and the terminator are 8 bytes. */
        while (x < SURFACE_DESKTOP_W && capacity - at >= 8u) {
            x += capture_run(pixels, x, buffer + at);
            at += 6;
        }
        if (x < SURFACE_DESKTOP_W) break;
        buffer[at++] = '\n';
        used = at;
    }
    buffer[used] = 0;
    rt.capture_row = row;
    rt.capture_read = (uint32_t)(surface_os_time() / 1000u);
    return (int)used;
}

/** @brief Release a held capture that no page was read from for
 *  CAPTURE_HOLD_MS, at time @p now in microseconds, so that a host that
 *  stopped reading leaves the panel with its frames. */
static void capture_expire(uint64_t now)
{
    if ((uint32_t)(now / 1000u) - rt.capture_read >= CAPTURE_HOLD_MS) rt.capturing = 0;
}

/** @brief Hand the desktop's waiting frame to the presentation. */
static void take_frame(void)
{
    frame_request_t *request = devices.frame;
    uint64_t token = devices.serial;
    tiku_present_view_t view;

    /* A frame whose lease ended at conversion may still be on its way to
     * the panel; the next one waits for it. */
    if (rt.presenting || rt.presentation.phase || rt.capturing || !request) return;
    const tiku_surface_t *s = request->surface;
    view = (tiku_present_view_t){
        .pixels = s->px, .bytes = (size_t)s->w * (size_t)s->h * 4u,
        .stride = (size_t)s->w * 4u, .width = s->w, .height = s->h,
        .format = TIKU_PIXELS_XRGB8888, .damage = request->damage,
        .token = token, .owner = &rt.owner };
    rt.frame.requested++;
    rt.frame_started = surface_os_time();
    rt.presenting = token;
#if SURFACE_PLANE
    /* The frame was drawn for this plane; one that does not fit goes. */
    if (!surface_presentation_plane(&rt.presentation, &request->plane)) {
        (void)surface_presentation_plane(&rt.presentation, NULL);
        __atomic_store_n(&plane_refused, 1u, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&plane_serial, rt.presentation.plane.pixels ? rt.presentation.plane.serial + 1u : 0u,
                     __ATOMIC_RELEASE);
#endif
    if (surface_presentation_submit(&rt.presentation, &view) != TIKU_PRESENT_OK) {
        rt.presenting = 0;
        rt.display_errors++;
        release_frame(-1);
    }
}

/** @brief Step the presentation and count the frame whose submission the
 *  step ends: under display_completed when it ends with the frame on the
 *  panel, under display_errors when it ends with an error.  With the early
 *  lease surface_runtime_start() selects, that frame's lease has ended
 *  without error by then, so tiku_framebuffer_complete() is not told of it.
 *  @return surface_presentation_poll()'s result. */
static tiku_present_result_t present_step(void)
{
    unsigned before = rt.presentation.phase;
    tiku_present_result_t polled = surface_presentation_poll(&rt.presentation);

    if (before != 0u && polled == TIKU_PRESENT_OK) rt.display_completed++;
    else if (before != 0u && polled == TIKU_PRESENT_ERROR) rt.display_errors++;
    return polled;
}

static void desktop_thread(void *arg)
{
    static char *argv[] = { "TikuSurface", NULL };
    int code;

    (void)arg;
    surface_mouse_load();
#if SURFACE_MUSIC
    surface_volume_load();
#endif
    (void)surface_tz_sync_desktop();
    surface_desktop_selftest();
    surface_board_selftest();
    code = surface_desktop_main(1, argv);
    (void)surface_desktop_views_save();
    surface_desktop_bridge.exit_code = code;
    surface_desktop_bridge.exited = 1;
    surface_os_desktop_kick();
}

static uint32_t jobs_used_total(void)
{
    uint32_t total = 0;

    for (unsigned i = 0; i < (unsigned)TIKU_WORK_WORKERS; i++) total += rt.jobs_used[i];
    return total;
}

void surface_desktop_memory(surface_desktop_memory_t *m)
{
    /* Read first: the figures below are then no older than the round. */
    m->scan_gen = __atomic_load_n(&rt.scan_gen, __ATOMIC_ACQUIRE);
    m->psram = rt.psram;
    m->top_store = rt.psram_top_store;
    m->below = rt.psram_below;
    m->tier = rt.psram_tier;
    m->spare = rt.psram_spare;
    m->span = SURFACE_FRAMES_BYTES + SURFACE_RUNTIME_BYTES;
    m->frames = SURFACE_FRAMES_BYTES;
    m->stack = STACK_BYTES;
    m->stack_used = rt.stack_used;
    m->jobs = JOBS_BYTES;
    m->jobs_used = jobs_used_total();
    m->stages = STAGES_BYTES;
    m->heap = SURFACE_RUNTIME_BYTES - STACK_BYTES - JOBS_BYTES - STAGES_BYTES;
}

int surface_runtime_start(void)
{
    unsigned char *frames, *span, *stack, *jobs, *stages, *heap;

    clear_statics();
    if (rt.running) return 1;
    frames = surface_os_reserve_frames(SURFACE_FRAMES_BYTES);
    if (frames == NULL) return 0;
    memset(&devices, 0, sizeof devices);
    memset(&surface_desktop_bridge, 0, sizeof surface_desktop_bridge);
    memset(&rt, 0, sizeof rt);
    memset(&trace, 0, sizeof trace);
    memset(trace_slot, 0, sizeof trace_slot);
    replay.steps = 0;
    rt.pointer = (surface_mouse_position_t){.x = SURFACE_DESKTOP_W / 2, .y = SURFACE_DESKTOP_H / 2};
    rt.sample_dump = UINT32_MAX;
    rt.stacks_dump = UINT32_MAX;
    for (unsigned i = 0; i < SURFACE_SCANOUT_BUFFERS; i++)
        rt.rgb[i] = (uint16_t *)(frames + i * SURFACE_SCANOUT_BYTES);
    memset(rt.rgb[0], 0, SURFACE_FRAMES_BYTES);
    /* The panel opens on the frames before the rest is reserved: its
     * driver returns its own scan-out buffer to the PSRAM tier when it is
     * handed them, and the rest takes that room. */
    if (!surface_os_display_open(rt.rgb[0], rt.rgb[1]) ||
        !surface_presentation_init(&rt.presentation, rt.rgb[0], SURFACE_SCANOUT_BYTES, rt.rgb[1],
                                   SURFACE_SCANOUT_BYTES, 0, 4096, &rt.sequence, &scanout, NULL)) {
        rt.failed = 1;
        return 0;
    }
#if SURFACE_SCANOUT_BUFFERS > 2u
    if (!surface_os_display_third(rt.rgb[2]) ||
        !surface_presentation_third(&rt.presentation, rt.rgb[2], SURFACE_SCANOUT_BYTES)) {
        rt.failed = 1;
        return 0;
    }
#endif
    /* take_frame() and the poll loop follow the presentation's phase, so
     * the desktop has its surface back as soon as it is converted. */
    rt.presentation.early = 1;
    span = surface_os_reserve(SURFACE_RUNTIME_BYTES);
    if (span == NULL) {
        rt.failed = 1;
        return 0;
    }
    /* PSRAM's extent, for the About box: figures the kernel gives only its
     * owner, the tier's free bytes again with each status line. */
    if (surface_os_psram_extent(&rt.psram, &rt.psram_below, &rt.psram_tier, &rt.psram_spare) != 0)
        rt.psram = rt.psram_below = rt.psram_tier = rt.psram_spare = 0;
    rt.psram_top_store = surface_os_psram_top_store();
    rt.span = span;
    stack = span;
    jobs = stack + STACK_BYTES;
    stages = jobs + JOBS_BYTES;
    heap = stages + STAGES_BYTES;
    rt.stack = (uint32_t *)(void *)stack;
    for (uint32_t i = 0; i < STACK_BYTES / 4u; i++) rt.stack[i] = STACK_PAINT;
    rt.jobs = (uint32_t *)(void *)jobs;
    for (uint32_t i = 0; i < JOBS_BYTES / 4u; i++) rt.jobs[i] = STACK_PAINT;
    if (surface_os_desktop_heap_memory(heap, SURFACE_RUNTIME_BYTES - STACK_BYTES -
                                       JOBS_BYTES - STAGES_BYTES) != 0 ||
        surface_os_desktop_jobs_memory(jobs, JOBS_BYTES) != 0 ||
        surface_os_desktop_store_memory(stages, STAGES_BYTES) != 0 ||
        surface_os_desktop_authority() != 0) {
        rt.failed = 1;
        return 0;
    }
    card_submitted = 0;
    if (surface_os_media_size() <= sizeof card_bridge) {
        surface_os_media_init(card_bridge);
        surface_desktop_bridge.card_mounted = surface_os_card_mount() == 0;
#if SURFACE_CARD_FAT
        surface_desktop_bridge.card_readonly = 1;
        if (card_fat_start() != 0) surface_desktop_bridge.card_mounted = 0;
#endif
    }
    if (surface_desktop_files() != 0) return 0;
    if (surface_desktop_views_load() != 0) {
        static const char line[] = "TikuSurface: the folder views in the store did not load\n";

        surface_os_desktop_print(line, sizeof line - 1u);
    }
    load_touch_map();
    rt.input_open = surface_os_input_open(&rt.input_owned);
    if (surface_os_desktop_start(desktop_thread, NULL, stack, STACK_BYTES) != 0) {
        rt.failed = 1;
        return 0;
    }
    rt.running = 1;
    return 1;
}

void surface_runtime_stop(void)
{
    /* The desktop thread runs until the board resets. */
}

/** @brief One step of a stack's high-water scan.  The stack grows down:
 *  the first word above the bottom that no longer holds the paint marks the
 *  deepest use.  A pass reads up from the bottom over several turns, to that
 *  word or the top, and then starts again; word 0 holds the thread's canary,
 *  not paint.  Return 1 when this step ends a pass. */
static int paint_scan(const uint32_t *words, uint32_t bytes, uint32_t *scan, uint32_t *used)
{
    uint32_t end = *scan + STACK_SCAN_WORDS;

    if (end > bytes / 4u) end = bytes / 4u;
    if (*scan == 0u) *scan = 1u;
    while (*scan < end && words[*scan] == STACK_PAINT) (*scan)++;
    if (*scan < end || end == bytes / 4u) {
        uint32_t deepest = bytes - *scan * 4u;

        if (deepest > *used) *used = deepest;
        *scan = 0;
        return 1;
    }
    return 0;
}

/** @brief Advance the high-water scans by one turn: the desktop stack's and
 *  one job slice's, the slices in turn.  A round ends when each of these
 *  stacks has finished a scan; scan_gen counts the rounds, and every scan
 *  then starts again from its stack's far end, so each scan a round counts
 *  began in that round. */
static void scan_stacks(void)
{
    uint32_t all = (rt.stack != NULL ? 1u : 0u) |
                   (rt.jobs != NULL ? ((1u << TIKU_WORK_WORKERS) - 1u) << 1 : 0u);

    if (rt.stack != NULL && paint_scan(rt.stack, STACK_BYTES, &rt.stack_scan, &rt.stack_used))
        rt.scan_done |= 1u;
    if (rt.jobs != NULL) {
        unsigned slot = rt.jobs_slot;

        if (paint_scan(rt.jobs + (size_t)slot * (JOB_STACK_BYTES / 4u), JOB_STACK_BYTES,
                       &rt.jobs_scan[slot], &rt.jobs_used[slot]))
            rt.scan_done |= 2u << slot;
        rt.jobs_slot = (slot + 1u) % (unsigned)TIKU_WORK_WORKERS;
    }
    if (all == 0u || rt.scan_done != all) return;
    rt.scan_done = 0u;
    rt.stack_scan = 0u;
    memset(rt.jobs_scan, 0, sizeof rt.jobs_scan);
    __atomic_store_n(&rt.scan_gen, rt.scan_gen + 1u, __ATOMIC_RELEASE);
}

int surface_runtime_poll(void)
{
    surface_desktop_bridge_t *b = &surface_desktop_bridge;
    uint64_t begin, now;
    int woke = 0;

    if (!rt.running) return 0;
    begin = surface_os_time();
    rt.turns++;
    {
        uintptr_t pc = 0;
        surface_os_desktop_sample(&pc, 1, 0);

        if (pc != 0u) {
            samples[rt.sample_head % SAMPLE_SLOTS] = (uint32_t)pc;
            rt.sample_head++;
        } else {
            rt.sample_idle++;
        }
        if (rt.stacks_on) stack_sample();
    }
    b->turns++;
    if (rt.input_open) {
        surface_touch_report_t report;

        /* A poll with no report leaves the finger where the last report
         * put it; TOUCH_EXPIRE_US without one releases it. */
        switch (surface_os_input_poll(&report)) {
        case SURFACE_OS_INPUT_REPORT: woke |= touch(&report, begin); break;
        case SURFACE_OS_INPUT_NONE: break;
        default: rt.input.errors++; break;
        }
        if (rt.touch_active && !rt.touch_held && begin - rt.last_report >= TOUCH_EXPIRE_US) {
            touch_note('x', rt.touch_x, rt.touch_y, begin);
            release(begin);
            woke = 1;
        }
    }
    woke |= mouse_input(begin);
    woke |= replay_due(begin);
    woke |= poll_paint();
    take_frame();
    /* A buffer on its way to the panel with no frame in work is asked after. */
    if (!rt.presentation.phase && rt.presentation.flying) (void)surface_presentation_poll(&rt.presentation);
#if SURFACE_PLANE
    /* A picture posted since the last frame goes out on its own. */
    take_post();
    if (plane_due()) (void)surface_presentation_refresh(&rt.presentation);
#endif
    while ((rt.presenting || rt.presentation.phase) &&
           surface_os_time() - begin < PRESENT_TURN_US) {
        unsigned before = rt.presentation.phase;

        if (before != rt.phase_seen) {
            uint64_t t = surface_os_time();

            if (rt.phase_seen != 0u && rt.phase_seen < 4u)
                rt.phase_us[rt.phase_seen] = (uint32_t)(t - rt.phase_at);
            if (before == 1u) {
                rt.region_px = rt.presentation.convert_px;
                rt.convert_cpu = 0;
            }
            if (rt.phase_seen == 1u) rt.convert_cpu_last = rt.convert_cpu;
            rt.phase_seen = before;
            rt.phase_at = t;
        }
        uint64_t call = surface_os_time();
        tiku_present_result_t polled = present_step();

        uint32_t took = (uint32_t)(surface_os_time() - call);

        if (before == 1u) rt.convert_cpu += took;
        rt.wait_spent = before == 3u ? rt.wait_spent + took : 0u;
        /* A turn's worth of polls publishes a frame's rows.  After that the
         * panel's switch is all that is waited for, and while the desktop
         * draws with no frame waiting it is looked for once a turn. */
        if (polled == TIKU_PRESENT_BUSY && before == 3u && rt.wait_spent >= PRESENT_TURN_US &&
            !rt.presenting && !devices.frame) break;
        /* A running conversion queues the next turn from its interrupt. */
        if (polled == TIKU_PRESENT_BUSY && rt.presentation.hw && surface_os_display_convert_wakes())
            break;
        /* A part that waits for the drawing hardware asks again next turn. */
        if (polled == TIKU_PRESENT_BUSY && before == 1u && rt.convert_asked) break;
        if (polled != TIKU_PRESENT_BUSY) {
            uint64_t t = surface_os_time();

            if (rt.phase_seen != 0u && rt.phase_seen < 4u)
                rt.phase_us[rt.phase_seen] = (uint32_t)(t - rt.phase_at);
            rt.phase_seen = 0;
            break;
        }
    }
    if (map_step()) woke = 1;
    if (camera_step()) woke = 1;
    if (camera_watch()) woke = 1;
    /* A request that may not have the processor gets CARD_STEPS polls a turn. */
    for (unsigned n = 0; n < CARD_STEPS && card_pending() && !card_urgent(); n++) {
        if (card_step()) {
            woke = 1;
            break;
        }
    }
    while (card_pending() && card_urgent() &&
           surface_os_time() - begin < PRESENT_TURN_US + CARD_TURN_US) {
        if (card_step()) {
            woke = 1;
            break;
        }
    }
    /* A card session left open for the next request is closed once it
     * has lingered past the build's limit. */
    if (!card_pending() && surface_desktop_bridge.card_mounted) (void)surface_os_media_idle(card_bridge);
    if (woke) surface_os_desktop_wake();
    if (rt.capturing == CAPTURE_HELD) {
        capture_expire(begin);
    } else if (rt.capturing) {
        capture_chunk();
    } else if (rt.sample_dump != UINT32_MAX) {
        sample_line();
    } else if (rt.stacks_dump != UINT32_MAX) {
        stack_line();
    } else {
        drain_log();
    }
    scan_stacks();
    if (!rt.capturing && rt.sample_dump == UINT32_MAX && rt.stacks_dump == UINT32_MAX &&
        begin - rt.last_status >= STATUS_US) {
        char line[560];
        int n;

        size_t used = 0, total = 0, largest = 0;
        uint32_t refused = 0, console = 0, files = 0, calls = 0;
        uint64_t mutations = 0;
        uint32_t ppa_jobs = 0, ppa_failed = 0, ppa_wakes = 0, ppa_us = 0;
        const char *last = "";
        unsigned lock_mutexes = 0, lock_conds = 0, lock_refused = 0;

        rt.last_status = begin;
        if (rt.psram > 0u) {
            size_t size, below, tier;

            (void)surface_os_psram_extent(&size, &below, &tier, &rt.psram_spare);
        }
        surface_os_display_convert_stats(&ppa_jobs, &ppa_failed, &ppa_wakes, &ppa_us);
        surface_os_desktop_heap_use(&used, &total, &refused, &largest);
        surface_desktop_write_stats(&console, &files, &calls, &last);
        (void)tiku_posix_mutations(&mutations);
        surface_os_desktop_lock_use(&lock_mutexes, &lock_conds, &lock_refused);
        n = snprintf(line, sizeof line,
                     "desktop: turns=%lu frames=%lu waits=%lu events=%u/%u present=%lu/%lu phase=%u max_us=%lu"
                     " heap=%lu/%lu refused=%lu/%lu stack=%lu/%lu jobs=%lu/%lu canary=%u locks=%u/%u/%u"
                     " writes=%lu/%lu/%lu:%.24s"
                     " up_ms=%lu frame_us=%lu/%lu input_us=%lu phases=%lu/%lu/%lu px=%lu convert_cpu=%lu"
                     " card=%lu/%lu/%lu/%lu/%lu mutations=%lu ppa=%lu/%lu/%lu/%lu paint=%lu/%lu/%lu ring_lost=%lu"
                     " camera=%lu/%lu/%lu\n",
                     (unsigned long)rt.turns, (unsigned long)b->frames, (unsigned long)b->waits,
                     devices.head, devices.tail, (unsigned long)devices.serial,
                     (unsigned long)(devices.serial - (devices.frame != NULL)), rt.presentation.phase,
                     (unsigned long)rt.max_turn_us, (unsigned long)used, (unsigned long)total,
                     (unsigned long)refused, (unsigned long)largest,
                     (unsigned long)rt.stack_used, (unsigned long)STACK_BYTES,
                     (unsigned long)jobs_used_total(), (unsigned long)JOBS_BYTES,
                     surface_os_desktop_canary_faults(),
                     lock_mutexes, lock_conds, lock_refused,
                     (unsigned long)console, (unsigned long)files, (unsigned long)calls, last,
                     (unsigned long)(begin / 1000u), (unsigned long)rt.frame.frame_us,
                     (unsigned long)rt.frame.max_frame_us, (unsigned long)rt.frame.input_us,
                     (unsigned long)rt.phase_us[1], (unsigned long)rt.phase_us[2],
                     (unsigned long)rt.phase_us[3], (unsigned long)rt.region_px,
                     (unsigned long)rt.convert_cpu_last, (unsigned long)card_requests,
                     (unsigned long)card_polls, (unsigned long)card_last_us, (unsigned long)card_max_us,
                     (unsigned long)(card_total_us / 1000u), (unsigned long)mutations,
                     (unsigned long)ppa_jobs, (unsigned long)ppa_failed,
                     (unsigned long)ppa_wakes, (unsigned long)ppa_us, (unsigned long)fills_done,
                     (unsigned long)blits_done, (unsigned long)paints_failed, surface_board_lost(),
                     (unsigned long)(devices.picture >> 1), (unsigned long)__atomic_load_n(&devices.drawn, __ATOMIC_RELAXED),
                     (unsigned long)__atomic_load_n(&devices.draw_us, __ATOMIC_RELAXED));
        if (n > 0) surface_os_desktop_print(line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1u);
    }
    if (b->exited == 1) {
        static const char said[] = "TikuSurface: the desktop ended\n";

        surface_os_desktop_print(said, sizeof said - 1u);
        b->exited = 2;
    }
    now = surface_os_time();
    rt.last_turn_us = (uint32_t)(now - begin);
    if (rt.last_turn_us > rt.max_turn_us) rt.max_turn_us = rt.last_turn_us;
    if (rt.last_turn_us > 5000u) rt.overruns++;
    return 1;
}

int surface_runtime_continue(void)
{
    uint64_t now = surface_os_time();
    /* Conversion and submission continue at once; a frame waiting on the
     * panel's DMA, or a burst past its bound, waits for the timer turn, and
     * one waiting on a drawing interrupt or the timer turn; the desktop
     * has the processor meanwhile. */
    int work = rt.running && (rt.capturing == 1 || rt.sample_dump != UINT32_MAX ||
        rt.stacks_dump != UINT32_MAX || (card_pending() && card_urgent()) ||
        (rt.presentation.phase == 1u && !rt.presentation.hw && !rt.convert_asked) ||
        rt.presentation.phase == 2u ||
#if SURFACE_PLANE
        (posted.on && !rt.presentation.phase) || plane_due() ||
#endif
         (rt.presenting == 0 && devices.frame != NULL && rt.capturing != CAPTURE_HELD));

    if (!work) {
        rt.burst = 0;
        return 0;
    }
    if (rt.burst == 0) rt.burst_start = now;
    if (++rt.burst > BURST_TURNS || now - rt.burst_start > BURST_US) {
        rt.burst = 0;
        return 0;
    }
    return 1;
}

int surface_runtime_launch(unsigned id) { (void)id; return 0; }

int surface_runtime_calibrate(const surface_touch_map_t *map)
{
    unsigned char record[SURFACE_SETTINGS_BYTES];

    if (!rt.running || !surface_touch_map_valid(map)) return 0;
    rt.map = *map;
    rt.map_status = surface_settings_encode(map, record)
        ? surface_settings_stored(surface_os_settings_write(record, sizeof record))
        : SURFACE_SETTINGS_FAILED;
    return 1;
}

int surface_runtime_calibration(surface_touch_map_t *map, unsigned *status)
{
    if (!rt.running) return 0;
    if (map != NULL) *map = rt.map;
    if (status != NULL) *status = rt.map_status;
    return 1;
}

int surface_runtime_preferences(surface_preferences_t *p, unsigned *status)
{ (void)p; (void)status; return 0; }
int surface_runtime_set_preferences(const surface_preferences_t *p) { (void)p; return 0; }

void surface_runtime_stats(surface_runtime_stats_t *out)
{
    size_t used = 0, total = 0;

    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    surface_os_desktop_heap_use(&used, &total, NULL, NULL);
    out->running = (uint32_t)rt.running;
    out->turns = rt.turns;
    out->frames = surface_desktop_bridge.frames;
    out->live_bytes = (uint32_t)used;
    out->peak_bytes = (uint32_t)used;
    out->last_dispatch_us = rt.last_turn_us;
    out->max_dispatch_us = rt.max_turn_us;
    out->overruns = rt.overruns;
    out->lcd = 1;
    out->completed = rt.display_completed;
    out->display_errors = rt.display_errors;
}

int surface_runtime_frame_stats(surface_frame_stats_t *out)
{
    if (out == NULL || !rt.running) return 0;
    *out = rt.frame;
    out->pending = (uint32_t)(rt.presenting != 0);
    return 1;
}

int surface_runtime_input_stats(surface_input_stats_t *out)
{
    if (out == NULL || !rt.running) return 0;
    *out = rt.input;
    return 1;
}

void surface_runtime_fail_at(unsigned attempt) { (void)attempt; }
