/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_desktop_requests.c - Desktop request scheduling tests
 *
 * Wakes a worker before the device completes its operation. Each simulated
 * driver runs on an owner turn.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../desktop/runtime.c"
#include "tiku_host.h"

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int dispatches, dispatching, waits;

/*---------------------------------------------------------------------------*/
/* FORWARD DECLARATIONS                                                      */
/*---------------------------------------------------------------------------*/

static void (*advance)(void);
static surface_media_io_t *media_io;
static unsigned media_attempts, media_polls;
static int refuse_frame;
/* What the panel answers to the converted frame's submission, then to the
 * poll for it. */
static tiku_present_result_t panel_submit = TIKU_PRESENT_OK, panel_poll = TIKU_PRESENT_OK;
static unsigned char settings_record[SURFACE_SETTINGS_BYTES];

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int surface_os_desktop_call(int (*fn)(void *), void *arg)
{
    assert(!dispatching);
    dispatches++;
    dispatching = 1;
    int (*volatile callback)(void *) = fn;
    int result = callback(arg);
    dispatching = 0;
    return result;
}

void surface_os_desktop_wait(int (*ready)(void *), void *arg, uint64_t timeout)
{
    (void)timeout;
    assert(!dispatching && advance && !ready(arg));
    if (++waits > 1) advance();
    assert(waits < 10);
}

void surface_os_desktop_kick(void) {}
void surface_os_desktop_wake(void) {}
int surface_ui_vfs_pending(void) { return 0; }
int surface_os_in_owner(void) { return 0; }
int surface_os_in_desktop(void) { return 1; }
/* The host clock, and the time it reads from the conversion of a frame on. */
static uint64_t clock_us = 8, complete_us;
uint64_t surface_os_time(void) { return clock_us; }

void surface_os_desktop_heap_use(size_t *used, size_t *total, uint32_t *refused, size_t *largest)
{
    if (used) *used = 0;
    if (total) *total = 0;
    if (refused) *refused = 0;
    if (largest) *largest = 0;
}

/** @brief Take the frame as presentation.c does: refused after a failed
 *  presentation, else held until surface_presentation_poll() converts it. */
tiku_present_result_t surface_presentation_submit(void *ctx, const tiku_present_view_t *view)
{
    surface_presentation_t *p = ctx;

    assert(!dispatching && ctx == &rt.presentation);
    assert(view->damage.x == 0 && view->damage.w == 4);
    if (p->failed) return TIKU_PRESENT_ERROR;
    if (refuse_frame) return TIKU_PRESENT_BUSY;
    p->source = *view;
    p->phase = 1;
    return TIKU_PRESENT_OK;
}

/** @brief Step the frame as presentation.c does with an early lease.  The
 *  first step converts it and ends its lease without error; the second
 *  submits it and the third polls the panel.  The step that ends the
 *  submission returns the panel's result, and an error stays in p->failed. */
tiku_present_result_t surface_presentation_poll(surface_presentation_t *p)
{
    tiku_present_result_t result;

    assert(!dispatching && p == &rt.presentation && p->early);
    if (!p->phase) return p->failed ? TIKU_PRESENT_ERROR : TIKU_PRESENT_OK;
    if (p->phase == 1) {
        if (complete_us) clock_us = complete_us;
        assert(!tiku_framebuffer_complete(p->source.owner, p->source.token + 1, TIKU_PRESENT_OK));
        assert(tiku_framebuffer_complete(p->source.owner, p->source.token, TIKU_PRESENT_OK));
        p->source = (tiku_present_view_t){0};
        p->phase = 2;
        return TIKU_PRESENT_BUSY;
    }
    result = p->phase == 2 ? panel_submit : panel_poll;
    if (result == TIKU_PRESENT_BUSY) return result;
    if (p->phase == 2 && result == TIKU_PRESENT_OK) {
        p->phase = 3;
        return TIKU_PRESENT_BUSY;
    }
    if (result == TIKU_PRESENT_ERROR) p->failed = 1;
    p->phase = 0;
    return result;
}

/* Presentation is simulated above. A direct register operation would bypass it. */
int surface_os_display_submit(unsigned back, unsigned x, unsigned y, unsigned w, unsigned h,
                              uint64_t token)
{
    (void)back; (void)x; (void)y; (void)w; (void)h; (void)token;
    abort();
}

int surface_os_display_amend(unsigned back, unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)back; (void)x; (void)y; (void)w; (void)h;
    abort();
}

int surface_os_display_convert(unsigned back, const void *pixels, unsigned stride,
                               unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)back; (void)pixels; (void)stride; (void)x; (void)y; (void)w; (void)h;
    abort();
}

int surface_os_display_convert_poll(void) { abort(); }
int surface_os_display_poll(uint64_t token) { (void)token; abort(); }

static _Alignas(64) uint32_t paint_pixels[256 * 97], paint_source[257 * 97];
static unsigned paint_polls;
static int paint_fails;

int surface_os_display_paint(uint32_t *pixels, unsigned stride, const uint32_t *source,
                             unsigned src_stride, unsigned width, unsigned height, uint32_t color)
{
    assert(dispatching && pixels == paint_pixels + 16 && stride == 256);
    assert(width == 224 && height == 95);
    assert(!source || (source == paint_source + 13 && src_stride == 257));
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x)
            pixels[y*stride+x] = source ? source[y*src_stride+x] : color;
    paint_polls = 0;
    return 1;
}

int surface_os_display_paint_poll(void)
{
    assert(!dispatching);
    if (!paint_polls++) return SURFACE_SCANOUT_BUSY;
    return paint_fails ? SURFACE_SCANOUT_ERROR : SURFACE_SCANOUT_OK;
}

static void advance_paint(void) { (void)poll_paint(); }

static void raster_edges(void)
{
    for (unsigned i = 0; i < 257*97; ++i) paint_source[i] = 0x45908000u + i;
    for (int copy = 0; copy < 2; ++copy) {
        memset(paint_pixels, 0, sizeof paint_pixels);
        waits = 0;
        advance = advance_paint;
        int ok = copy ? tiku_gfx_native_blit(paint_pixels+3, 256, paint_source, 257, 246, 95)
                      : tiku_gfx_native_fill(paint_pixels+3, 256, 246, 95, 0x1234abcd);
        assert(ok && paint_polls == 2 && !active_paint);
        for (unsigned y = 0; y < 97; ++y) {
            for (unsigned x = 0; x < 256; ++x) {
                uint32_t expected = 0;
                if (y < 95 && x >= 3 && x < 249)
                    expected = copy ? paint_source[y*257+x-3] : 0x1234abcdu;
                assert(paint_pixels[y*256+x] == expected);
            }
        }
    }
    paint_fails = 1;
    waits = 0;
    assert(!tiku_gfx_native_fill(paint_pixels+3, 256, 246, 95, 0));
    assert(!active_paint && paint_polls == 2);
    int calls = dispatches;
    assert(!tiku_gfx_native_fill(paint_pixels, 256, 3, 4, 0));
    assert(!tiku_gfx_native_fill(paint_pixels, 255, 246, 95, 0));
    /* Narrow blocks whose width is less than half the stride stay on CPU. */
    assert(!tiku_gfx_native_fill(paint_pixels, 256, 96, 200, 0));
    assert(!tiku_gfx_native_blit(paint_pixels, 256, paint_source, 96, 96, 200));
    assert(dispatches == calls);
}

/** @brief Take the waiting frame and step it until its presentation ends. */
static void advance_frame(void)
{
    take_frame();
    while (rt.presentation.phase) (void)present_step();
}

int surface_os_media_submit(void *bridge, surface_media_io_t *io)
{
    (void)bridge;
    assert(!dispatching);
    if (++media_attempts == 1) return SURFACE_MEDIA_BUSY;
    media_io = io;
    return SURFACE_MEDIA_OK;
}

int surface_os_media_poll(void *bridge)
{
    (void)bridge;
    assert(!dispatching && media_io);
    if (++media_polls == 1) return 0;
    media_io->result = SURFACE_MEDIA_OK;
    return 1;
}

int surface_os_media_cancel(void *bridge) { (void)bridge; return 1; }
static void advance_media(void) { (void)card_step(); }

/* The desktop stack and the job stacks for the high-water scans. */
static uint32_t scan_stack[STACK_BYTES / 4u], scan_jobs[JOBS_BYTES / 4u];

/** @brief Scanned stack @p n, 0 the desktop's and 1 + i job stack i, and its words. */
static uint32_t *scan_words(unsigned n, uint32_t *count)
{
    *count = n ? JOB_STACK_BYTES / 4u : STACK_BYTES / 4u;
    return n ? scan_jobs + (n - 1u) * (JOB_STACK_BYTES / 4u) : scan_stack;
}

/* A run of the scans: each turn reads 4096 words of the desktop stack and
 * of one job stack, the job stacks in turn. */
typedef struct {
    uint32_t first[1 + TIKU_WORK_WORKERS];   /**< lowest word used in each stack */
    unsigned turn[2], stack[2];   /**< stack[k] uses word 1024 as turn[k] begins */
    unsigned ends[4];             /**< the turns rounds end on, to the last checked */
} scan_case_t;

/** @brief Rounds end on the turns ends[] gives, and two rounds after a read
 *  taken as the turn after the last use begins, the figures include every
 *  use made before it. */
static void scan_case(const scan_case_t *c)
{
    surface_desktop_memory_t m;
    uint32_t count, read = UINT32_MAX, rounds = 0, low[1 + TIKU_WORK_WORKERS];

    for (unsigned n = 0; n <= TIKU_WORK_WORKERS; ++n) {
        uint32_t *words = scan_words(n, &count);

        for (uint32_t i = 0; i < count; ++i) words[i] = i < c->first[n] ? STACK_PAINT : 0u;
        low[n] = c->first[n];
    }
    rt.stack_scan = rt.stack_used = rt.scan_done = rt.scan_gen = 0u;
    memset(rt.jobs_scan, 0, sizeof rt.jobs_scan);
    memset(rt.jobs_used, 0, sizeof rt.jobs_used);
    rt.jobs_slot = 0u;
    rt.stack = scan_stack;
    rt.jobs = scan_jobs;
    for (unsigned turn = 1; read == UINT32_MAX || rounds < read + 2u; ++turn) {
        assert(turn < 1000u);
        for (unsigned k = 0; k < 2; ++k) {
            if (c->turn[k] != turn) continue;
            scan_words(c->stack[k], &count)[1024] = 0u;
            if (low[c->stack[k]] > 1024u) low[c->stack[k]] = 1024u;
        }
        if (turn == c->turn[1] + 1u) read = rounds;
        scan_stacks();
        surface_desktop_memory(&m);
        if (m.scan_gen != rounds) {
            assert(m.scan_gen == rounds + 1u && rounds < 4u && c->ends[rounds] == turn);
            rounds = m.scan_gen;
        }
    }
    assert(m.stack_used == STACK_BYTES - 4u * low[0]);
    for (unsigned i = 0; i < TIKU_WORK_WORKERS; ++i)
        assert(rt.jobs_used[i] == JOB_STACK_BYTES - 4u * low[1 + i]);
    rt.stack = NULL;
    rt.jobs = NULL;
}

/** @brief A round waits for every stack, and its scans restart with it. */
static void stack_scan_rounds(void)
{
    static const scan_case_t cases[] = {
        /* The last job stack's scan takes three of its turns. */
        { {1024, 1024, 1024, 1024, 9216}, {0, 0}, {0, 0}, {12, 24} },
        /* The desktop stack is used below the word its scan has passed. */
        { {25600, 13312, 1024, 1024, 1024}, {2, 16}, {1, 0}, {13, 20, 24} },
        /* The first job stack is used below the word its scan has passed. */
        { {33792, 5120, 1024, 1024, 1024}, {20, 26}, {0, 1}, {9, 18, 27, 31} },
    };

    _Static_assert(TIKU_WORK_WORKERS == 4, "the cases give four job stacks");
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) scan_case(&cases[i]);
}
static void advance_map(void) { assert(map_step()); }

int surface_os_settings_write(const unsigned char *data, size_t n)
{
    assert(!dispatching && n == sizeof settings_record);
    memcpy(settings_record, data, n);
    return 0;
}

int surface_os_settings_read(unsigned char *out, size_t n, size_t *used)
{
    assert(!dispatching && n >= sizeof settings_record);
    memcpy(out, settings_record, sizeof settings_record);
    *used = sizeof settings_record;
    return 0;
}

int surface_os_camera_open(void) { assert(!dispatching); return SURFACE_CAMERA_OK; }
void surface_os_camera_close(void) { assert(!dispatching); }
int surface_os_camera_stream(void *frame) { (void)frame; assert(!dispatching); return 0; }
int surface_os_camera_capture(void *frame) { assert(frame && !dispatching); return SURFACE_CAMERA_BUSY; }
int surface_os_camera_capture_poll(void) { assert(!dispatching); return SURFACE_CAMERA_OK; }

int surface_os_camera_encode(void *frame, unsigned quality, uint8_t *out, uint32_t cap)
{
    assert(!dispatching && frame && quality == 80 && out && cap == 8);
    return SURFACE_CAMERA_BUSY;
}

int surface_os_camera_encode_poll(uint32_t *len)
{
    assert(!dispatching);
    *len = 6;
    return SURFACE_CAMERA_OK;
}

static int mouse_source;
void surface_desktop_pointer_source(int mouse) { mouse_source = mouse; }

static const int mouse_samples[][4] = {
    {0,0,0,1}, {80,-40,0,1}, {-16,7,0,1}, {8,-4,2,1}, {0,0,0,0}
};
static unsigned samples_ready;
int surface_os_mouse_read(uint32_t *sequence, int *dx, int *dy, unsigned *buttons, int *connected)
{
    if (*sequence == samples_ready) return 0;
    const int *sample = mouse_samples[(*sequence)++];
    *dx = sample[0]; *dy = sample[1]; *buttons = (unsigned)sample[2]; *connected = sample[3];
    return 1;
}

surface_mouse_settings_t surface_mouse_settings(void)
{
    return (surface_mouse_settings_t){SURFACE_MOUSE_NORMAL, SURFACE_CURSOR_NORMAL};
}

void surface_presentation_cursor(surface_presentation_t *p, int shape, int size, int x, int y)
{
    p->mark_x = x; p->mark_y = y; p->cursor_size = size;
    p->mark_on = shape < 0 ? 0 : 2;
}

static unsigned hashed;
void surface_desktop_hash_file(const char *path)
{
    assert(!dispatching && !strcmp(path, "/Card/example"));
    assert(!surface_runtime_hash("/busy", 5));
    hashed++;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    unsigned char pixels[8] = {0};
    uint32_t len = 0;
    stack_scan_rounds();
    rt.running = 1;
    assert(surface_desktop_camera(SURFACE_CAM_OPEN, pixels, NULL, 0, 0) == 0);
    assert(dispatches == 1);
    assert(surface_desktop_camera(SURFACE_CAM_CLOSE, NULL, NULL, 0, 0) == -1);
    assert(surface_desktop_camera_result(NULL) == SURFACE_CAMERA_BUSY && camera_step());
    assert(surface_desktop_camera_result(NULL) == SURFACE_CAMERA_OK);
    assert(surface_desktop_camera(SURFACE_CAM_ENCODE, pixels, pixels, 8, 80) == 0);
    assert(!camera_step() && surface_desktop_camera_result(NULL) == SURFACE_CAMERA_BUSY);
    assert(camera_step() && surface_desktop_camera_result(&len) == 0 && len == 6);

    tiku_host_t *host = tiku_host_open(800, 480, "desktop");
    tiku_surface_t surface = {.w = 800, .h = 480};
    tiku_rect_t damage = {-2, 0, 6, 4};
    advance = advance_frame;
    /* surface_runtime_start() sets this on the image. */
    rt.presentation.early = 1;
    surface_runtime_stats_t stats;
    assert(tiku_host_present_in(host, &surface, &damage) == 0 && waits == 2);
    surface_runtime_stats(&stats);
    assert(stats.completed == 1 && stats.display_errors == 0);
    waits = 0;
    refuse_frame = 1;
    assert(tiku_host_present_in(host, &surface, &damage) == -1 && waits == 2);
    surface_runtime_stats(&stats);
    assert(stats.completed == 1 && stats.display_errors == 1);

    tiku_input_event_t event;
    post(TIKU_EVENT_POINTER_DOWN, 1, 2, 1);
    post(TIKU_EVENT_POINTER_MOVE, 2, 3, 2);
    post(TIKU_EVENT_POINTER_MOVE, 3, 4, 3);
    post(TIKU_EVENT_POINTER_UP, 3, 4, 4);
    int before = dispatches;
    assert(tiku_host_poll(host, &event) && event.type == TIKU_EVENT_POINTER_DOWN);
    assert(!surface_host_motion_recent(1));
    assert(tiku_host_poll(host, &event) && event.type == TIKU_EVENT_POINTER_MOVE && event.x == 3);
    assert(surface_host_motion_recent(3));
    assert(tiku_host_poll(host, &event) && event.type == TIKU_EVENT_POINTER_UP);
    assert(!tiku_host_poll(host, &event) && dispatches == before + 3);
    assert(!mouse_source);

    /* The press was posted at 1 us and taken at 8 us.  Its frame is
     * submitted at 20 us and converted at 25 us: 7 us queued, 12 us to the
     * submission and 5 us of presentation. */
    surface_frame_stats_t sample;
    assert(surface_runtime_frame_stats(&sample) && !sample.input_frame);
    refuse_frame = 0;
    waits = 0;
    rt.region_px = 16;
    clock_us = 20;
    complete_us = 25;
    assert(tiku_host_present_in(host, &surface, &damage) == 0);
    assert(surface_runtime_frame_stats(&sample));
    assert(sample.input_frame == sample.completed && sample.input_us == 24);
    assert(sample.input_queue_us == 7 && sample.input_submit_us == 12);
    assert(sample.input_pixels == 16 && sample.input_present_us == 5 && sample.frame_us == 5);
    unsigned first = sample.input_frame;
    waits = 0;
    rt.region_px = 32;
    clock_us = 40;
    complete_us = 70;
    assert(tiku_host_present_in(host, &surface, &damage) == 0);
    assert(surface_runtime_frame_stats(&sample) && sample.completed == first + 1);
    assert(sample.frame_us == 30 && sample.input_frame == first && sample.input_pixels == 16);
    assert(sample.input_us == 24 && sample.input_queue_us == 7 && sample.input_submit_us == 12);
    assert(sample.input_present_us == 5);
    complete_us = 0;
    clock_us = 8;

    /* A frame the panel refuses or fails to show has had its lease ended
     * without error: the desktop is told it was drawn, and the display
     * counts an error for it and none for a step taken with no frame. */
    surface_runtime_stats(&stats);
    unsigned shown = stats.completed, errors = stats.display_errors;
    assert(shown == 3 && errors == 1);
    for (unsigned mode = 0; mode < 2; ++mode) {
        waits = 0;
        if (mode) panel_poll = TIKU_PRESENT_ERROR;
        else panel_submit = TIKU_PRESENT_ERROR;
        assert(tiku_host_present_in(host, &surface, &damage) == 0);
        panel_submit = panel_poll = TIKU_PRESENT_OK;
        surface_runtime_stats(&stats);
        errors++;
        assert(stats.completed == shown && stats.display_errors == errors);
        assert(present_step() == TIKU_PRESENT_ERROR);
        surface_runtime_stats(&stats);
        assert(stats.completed == shown && stats.display_errors == errors);
        /* The failed presentation refuses the next frame. */
        waits = 0;
        assert(tiku_host_present_in(host, &surface, &damage) == -1);
        surface_runtime_stats(&stats);
        errors++;
        assert(stats.completed == shown && stats.display_errors == errors);
        /* The next case starts from a presentation that has not failed. */
        rt.presentation.failed = 0;
    }
    waits = 0;
    assert(tiku_host_present_in(host, &surface, &damage) == 0);
    assert(present_step() == TIKU_PRESENT_OK);
    surface_runtime_stats(&stats);
    assert(stats.completed == shown + 1 && stats.display_errors == errors);

    assert(surface_host_motion_recent(120002) && !surface_host_motion_recent(120003));
    post_button(TIKU_EVENT_POINTER_MOVE, 7, 8, 0, 1, 150000);
    assert(tiku_host_poll(host, &event) && !surface_host_motion_recent(150000));
    post(TIKU_EVENT_WHEEL, 7, 8, 160000);
    assert(tiku_host_poll(host, &event) && surface_host_motion_recent(160000));
    assert(!surface_host_motion_recent(280000));

    rt.pointer = (surface_mouse_position_t){.x=400,.y=240};
    samples_ready = 2;
    assert(mouse_input(8) && rt.presentation.mark_on == 2);
    assert(tiku_host_poll(host, &event) && mouse_source && event.type == TIKU_EVENT_POINTER_MOVE);
    assert(event.x == 480 && event.y == 200);
    assert(rt.presentation.mark_x == event.x && rt.presentation.mark_y == event.y);
    assert(rt.presentation.cursor_size == 16 && !tiku_host_poll(host, &event));
    samples_ready = 3;
    assert(mouse_input(9) && tiku_host_poll(host, &event));
    assert(event.type == TIKU_EVENT_POINTER_MOVE && event.x == 464 && event.y == 207);
    assert(!tiku_host_poll(host, &event));
    samples_ready = 4;
    assert(mouse_input(10) && tiku_host_poll(host, &event));
    assert(event.type == TIKU_EVENT_POINTER_MOVE && event.x == 472 && event.y == 203);
    assert(tiku_host_poll(host, &event) && event.type == TIKU_EVENT_POINTER_DOWN && event.button == 3);
    samples_ready = 5;
    assert(mouse_input(11) && rt.presentation.mark_on == 0);
    assert(tiku_host_poll(host, &event) && event.type == TIKU_EVENT_POINTER_UP && event.button == 3);

    surface_media_io_t io = {0};
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_UNAVAILABLE);
    surface_desktop_bridge.card_mounted = 1;
    waits = 0;
    advance = advance_media;
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_OK && media_attempts == 2 && media_polls == 2);

    rt.map = (surface_touch_map_t){0, 799, 0, 479, 0, 0, 0};
    advance = advance_map;
    waits = 0;
    assert(tiku_shell_touch_fit(10, 789, 10, 469) == 0);
    int min = rt.map.x_min;
    waits = 0;
    assert(tiku_shell_touch_keep() == 0);
    rt.map.x_min = 100;
    waits = 0;
    tiku_shell_touch_revert();
    assert(rt.map.x_min == min);

    assert(surface_runtime_hash("/Card/example", 13));
    surface_desktop_hash_poll();
    surface_desktop_hash_poll();
    assert(hashed == 1 && surface_runtime_hash("/Card/example", 13));
    surface_desktop_hash_poll();
    assert(hashed == 2);
    raster_edges();
    puts("Native device requests passed");
    return 0;
}
