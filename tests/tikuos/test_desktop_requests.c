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
#if SURFACE_CARD_FAT
#include "fat_image.h"
#endif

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
static int any_damage;          /* frames need not be the four columns the host clips to */
/* What the panel answers to the converted frame's submission, then to the
 * poll for it. */
static tiku_present_result_t panel_submit = TIKU_PRESENT_OK, panel_poll = TIKU_PRESENT_OK;
static unsigned panel_polls, panel_us;  /* polls of the panel, and the time each takes */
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

static unsigned kicks;
void surface_os_desktop_kick(void) { kicks++; }
void surface_os_desktop_wake(void) {}
static size_t printed;
void surface_os_desktop_print(const void *bytes, size_t length) { (void)bytes; printed += length; }
int surface_os_desktop_blocked(void) { return 0; }
int surface_ui_vfs_pending(void) { return 0; }
static int in_owner;
int surface_os_in_owner(void) { return in_owner; }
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

#if SURFACE_PLANE
/* The window whose content the plane follows; what the presentation is
 * given, whether it takes a plane for unfit and whether the buffer shown
 * lacks the plane's picture. */
static const struct tiku_window *asked_window;
static tiku_rect_t content = {100, 60, 400, 300};
static unsigned plane_sets, refreshes;
static int plane_unfit, stale_now;

tiku_rect_t tiku_window_content(const tiku_window_t *window)
{
    assert(window == asked_window);
    return content;
}

int surface_presentation_plane(surface_presentation_t *p, const surface_plane_t *plane)
{
    int set = plane && plane->pixels;

    assert(p == &rt.presentation && !p->phase);
    plane_sets++;
    if (set && plane_unfit) return 0;
    if (set && (plane->pixels != p->plane.pixels || plane->serial != p->plane.serial)) stale_now = 1;
    if (!set) stale_now = 0;
    p->plane = set ? *plane : (surface_plane_t){0};
    return 1;
}

int surface_presentation_stale(const surface_presentation_t *p)
{
    assert(p == &rt.presentation);
    return stale_now;
}

tiku_present_result_t surface_presentation_refresh(surface_presentation_t *p)
{
    assert(!dispatching && p == &rt.presentation && !p->phase && stale_now && !p->plane.over.w);
    refreshes++;
    stale_now = 0;
    return TIKU_PRESENT_OK;
}

/* No picture is drawn into a frame here. */
int surface_os_display_picture(uint32_t *pixels, unsigned stride, unsigned rows, unsigned x,
                               unsigned y, const uint16_t *source, unsigned src_stride, unsigned w,
                               unsigned h, unsigned scale)
{
    (void)pixels; (void)stride; (void)rows; (void)x; (void)y; (void)source; (void)src_stride;
    (void)w; (void)h; (void)scale;
    abort();
}
#endif

/** @brief Take the frame as presentation.c does: refused after a failed
 *  presentation, else held until surface_presentation_poll() converts it. */
tiku_present_result_t surface_presentation_submit(void *ctx, const tiku_present_view_t *view)
{
    surface_presentation_t *p = ctx;

    assert(!dispatching && ctx == &rt.presentation);
    assert(any_damage || (view->damage.x == 0 && view->damage.w == 4));
    if (p->failed) return TIKU_PRESENT_ERROR;
    if (refuse_frame) return TIKU_PRESENT_BUSY;
    p->source = *view;
    p->phase = 1;
#if SURFACE_PLANE
    stale_now = 0;              /* a frame brings the plane's picture */
#endif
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
    panel_polls++;
    clock_us += panel_us;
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

/* What the drawing hardware answers a conversion; CONVERT_ABORTS outside
 * conversion_wait(). */
#define CONVERT_ABORTS 99
static int convert_result = CONVERT_ABORTS;

int surface_os_display_convert(unsigned back, const void *pixels, unsigned stride,
                               unsigned x, unsigned y, unsigned w, unsigned h)
{
    (void)back; (void)pixels; (void)stride; (void)x; (void)y; (void)w; (void)h;
    if (convert_result == CONVERT_ABORTS) abort();
    return convert_result;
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

/** @brief A view part waits CONVERT_WAIT_US for drawing hardware a codec has. */
static void conversion_wait(void)
{
    tiku_present_view_t view = {.pixels = paint_source, .stride = 257 * 4};
    tiku_rect_t part = {0, 0, 16, 16};
    uint64_t began = clock_us;

    convert_result = SURFACE_SCANOUT_BUSY;
    assert(scan_convert(NULL, 0, &view, part) == 1 && rt.convert_asked);
    clock_us += CONVERT_WAIT_US - 1u;
    assert(scan_convert(NULL, 0, &view, part) == 1);
    /* After the limit the part is refused, and the CPU converts it. */
    clock_us += 1u;
    assert(scan_convert(NULL, 0, &view, part) == -1 && !rt.convert_asked);
    /* The next part's limit counts from its own first request. */
    assert(scan_convert(NULL, 0, &view, part) == 1 && rt.convert_since == clock_us);
    convert_result = SURFACE_SCANOUT_OK;
    assert(scan_convert(NULL, 0, &view, part) == 0 && !rt.convert_asked);
    convert_result = SURFACE_SCANOUT_BUSY;
    assert(scan_convert(NULL, 0, &view, part) == 1 && rt.convert_asked);
    convert_result = SURFACE_SCANOUT_REFUSED;
    assert(scan_convert(NULL, 0, &view, part) == -1 && !rt.convert_asked);
    convert_result = CONVERT_ABORTS;
    clock_us = began;
}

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

#if SURFACE_CARD_FAT
static fat_image_t card;
static unsigned card_number, card_fails;

unsigned surface_os_card_volume(void) { return card_number; }

int surface_os_media_submit(void *bridge, surface_media_io_t *io)
{
    (void)bridge;
    assert(!dispatching && !media_io && io->operation == SURFACE_MEDIA_SECTORS);
    if (++media_attempts % 3u == 1u) return SURFACE_MEDIA_BUSY;
    media_io = io;
    return SURFACE_MEDIA_OK;
}

int surface_os_media_poll(void *bridge)
{
    (void)bridge;
    assert(!dispatching);
    if (!media_io || ++media_polls % 2u) return 0;
    assert(media_io->offset + media_io->length / 512u <= FAT_IMAGE_SECTORS);
    memcpy(media_io->bytes, card.bytes + media_io->offset * 512u, media_io->length);
    media_io->result = card_fails ? SURFACE_MEDIA_UNAVAILABLE : SURFACE_MEDIA_OK;
    media_io = NULL;
    return 1;
}

/** @brief One owner turn; the next request of the same call waits anew. */
static void advance_sectors(void)
{
    if (card_step()) waits = 0;
}

/* What a whole kernel turn asks beside the card and the panel: nothing. */
unsigned long surface_board_lost(void) { return 0; }
void surface_desktop_write_stats(uint32_t *console, uint32_t *files, uint32_t *calls, const char **last)
{ (void)console; (void)files; (void)calls; (void)last; }
void surface_os_camera_drop(void *frame, unsigned half) { (void)frame; (void)half; }
uint32_t surface_os_camera_newest(unsigned *half) { (void)half; return 0; }
unsigned surface_os_desktop_canary_faults(void) { return 0; }
void surface_os_desktop_lock_use(unsigned *mutexes, unsigned *conds, unsigned *refused)
{ (void)mutexes; (void)conds; (void)refused; }
size_t surface_os_desktop_sample(uintptr_t *out, size_t capacity, size_t scan_words)
{ (void)out; (void)capacity; (void)scan_words; return 0; }
void surface_os_display_convert_stats(uint32_t *jobs, uint32_t *failed, uint32_t *wakes, uint32_t *last_us)
{ (void)jobs; (void)failed; (void)wakes; (void)last_us; }
int surface_os_display_convert_wakes(void) { return 1; }
int surface_os_input_poll(surface_touch_report_t *report) { (void)report; return SURFACE_OS_INPUT_NONE; }
int surface_os_media_idle(void *bridge) { (void)bridge; return 0; }
int surface_os_psram_extent(size_t *size, size_t *below, size_t *tier, size_t *spare)
{ (void)size; (void)below; (void)tier; (void)spare; return -1; }
int tiku_posix_mutations(uint64_t *count) { (void)count; return 0; }

/** @brief A frame waits for the panel's switch and the next one behind it.
 *  Each turn then polls the panel for its share of time and gives a
 *  background card request CARD_STEPS polls: here the bridge refuses the
 *  first, and the sector arrives on the third. */
static void turn_pace(void)
{
    static unsigned char bytes[512];
    surface_media_io_t io = {.operation = SURFACE_MEDIA_SECTORS, .bytes = bytes, .length = sizeof bytes};
    card_request_t request = {.io = &io};
    frame_request_t frame = {0};

    rt.last_status = clock_us;
    rt.presentation.phase = 3;
    panel_poll = TIKU_PRESENT_BUSY;
    panel_us = 10;
    panel_polls = media_attempts = media_polls = 0;
    devices.frame = &frame;
    devices.card = &request;
    assert(surface_runtime_poll() && panel_polls == PRESENT_TURN_US / panel_us);
    assert(media_attempts == CARD_STEPS && media_polls == CARD_STEPS - 1u && !request.done);
    assert(surface_runtime_poll() && media_polls == CARD_STEPS && request.done);
    assert(io.result == SURFACE_MEDIA_OK && !devices.card && devices.frame == &frame);
    devices.frame = NULL;
    panel_us = 0;
    panel_poll = TIKU_PRESENT_OK;
    assert(present_step() == TIKU_PRESENT_OK);
}

/** @brief A FAT32 card: one request of a file's client becomes the sector
 *  requests of the walk, in the owner's turns or on the owner itself. */
static void fat_card(void)
{
    /* A path longer than the native card's 63 bytes. */
    static const char leaf[] = "a long name for a clip that a camera or a computer wrote.avi";
    static const char path[] = "Videos/a long name for a clip that a camera or a computer wrote.avi";
    static unsigned char text[9000], got[4096];
    surface_media_io_t io = {.operation = SURFACE_MEDIA_ENUMERATE};
    uint64_t reader;

    for (size_t i = 0; i < sizeof text; i++) text[i] = (unsigned char)(i * 11u + (i >> 9));
    advance = advance_sectors;
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_UNAVAILABLE && !media_attempts);      /* not mounted */
    assert(card_fat_start() == 0);
    surface_desktop_bridge.card_mounted = 1;
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_END && !media_attempts);              /* no card */
    fat_image_new(&card);
    fat_image_file(&card, fat_image_folder(&card, FAT_IMAGE_ROOT, "Videos"), leaf, text, sizeof text, 5);
    card_number = 1;
    memcpy(io.name, "Videos/", 8);
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_OK && !strcmp(io.found, path) && io.size == sizeof text);
    io = (surface_media_io_t){.operation = SURFACE_MEDIA_OPEN};
    memcpy(io.name, path, sizeof path);
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_OK && io.reader);
    reader = io.reader;
    for (in_owner = 0; in_owner < 2; in_owner++) {
        waits = 0;
        io = (surface_media_io_t){.operation = SURFACE_MEDIA_READ, .reader = reader,
                                  .offset = 1000u + 4000u * (unsigned)in_owner, .bytes = got, .length = 4000};
        surface_desktop_card(&io);
        assert(io.result == SURFACE_MEDIA_OK && io.count == 4000);
        assert(!memcmp(got, text + 1000u + 4000u * (unsigned)in_owner, 4000));
    }
    in_owner = 0;
    card_number = 2;            /* its sectors are read again, and fail */
    card_fails = 1;
    io = (surface_media_io_t){.operation = SURFACE_MEDIA_OPEN};
    memcpy(io.name, path, sizeof path);
    surface_desktop_card(&io);
    assert(io.result != SURFACE_MEDIA_OK && !devices.card);
    card_fails = 0;
    card_number = 3;
    io = (surface_media_io_t){.operation = SURFACE_MEDIA_OPEN};
    memcpy(io.name, path, sizeof path);
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_OK && card_requests > 3u);
}
#else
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
#endif

int surface_os_media_cancel(void *bridge) { (void)bridge; return 1; }
#if !SURFACE_CARD_FAT
static void advance_media(void) { (void)card_step(); }
#endif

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

void surface_presentation_mark(surface_presentation_t *p, int on, int x, int y)
{ (void)p; (void)on; (void)x; (void)y; }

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

/** @brief Present one frame of @p pixels converted pixels, submitted at
 *  @p submit and completed at @p done on the host clock. */
static void show_frame(tiku_host_t *host, uint32_t pixels, uint64_t submit, uint64_t done)
{
    tiku_surface_t surface = {.w = 800, .h = 480};
    tiku_rect_t damage = {-2, 0, 6, 4};

    waits = 0;
    rt.region_px = pixels;
    clock_us = submit;
    complete_us = done;
    assert(tiku_host_present_in(host, &surface, &damage) == 0);
    complete_us = 0;
}

/** @brief Complete a frame with @p token and @p result as the presentation
 *  would, with no frame drawn by the desktop. */
static void complete_token(uint64_t token, tiku_present_result_t result, uint64_t at)
{
    frame_request_t request = {0};

    devices.frame = &request;
    rt.presenting = token;
    clock_us = at;
    assert(tiku_framebuffer_complete(&rt.owner, token, result) && request.done);
}

/** @brief Return the trace as its node reads. */
static const char *read_trace(void)
{
    static char text[8192];
    int n = surface_runtime_trace_read(text, sizeof text);

    assert(n > 0 && (size_t)n < sizeof text && strlen(text) == (size_t)n);
    return text;
}

/** @brief Whether record @p i has no frame time: its move was not taken,
 *  or waits for a frame. */
static int unshown(unsigned i)
{
    return trace_records[i].waiting || !trace_records[i].present;
}

/** @brief Take the next event and check its type and place. */
static tiku_input_event_t next_event(tiku_host_t *host, tiku_event_type_t type, int x, int y)
{
    tiku_input_event_t event;

    assert(tiku_host_poll(host, &event));
    assert(event.type == type && event.x == x && event.y == y);
    return event;
}

/** @brief Check a pinch's button and distances. */
static void is_pinch(tiku_input_event_t event, unsigned on, int apart, int landed)
{
    assert(event.button == on && event.dx == apart && event.dy == landed);
}

/** @brief Report up to three fingers in the order of their ids, which are 4,
 *  7 and 2; one with a negative x is left out. */
static int fingers(uint64_t now, int x0, int x1, int x2, int y)
{
    const int x[] = {x2, x0, x1};
    static const uint8_t id[] = {2, 4, 7};
    surface_touch_report_t r = {0};

    for (unsigned i = 0; i < 3; i++) {
        if (x[i] < 0) continue;
        r.points[r.count].x = (uint16_t)x[i];
        r.points[r.count].y = (uint16_t)y;
        r.points[r.count++].id = id[i];
    }
    return touch(&r, now);
}

/** @brief Two fingers post the first one's pointer events as before, and
 *  pinches beside them; what waits is taken once, as it is last. */
static void pinch_events(tiku_host_t *host)
{
    tiku_input_event_t event;
    surface_touch_map_t map = rt.map;

    while (tiku_host_poll(host, &event)) {}
    rt.map = surface_touch_map_default();
    assert(!rt.touch_active && !rt.mouse_buttons);
    /* A finger, then a second: a press, and a pinch at the distance that
     * they land at. */
    assert(fingers(1000, 300, -1, -1, 200));
    (void)next_event(host, TIKU_EVENT_POINTER_DOWN, 300, 200);
    assert(fingers(2000, 300, 400, -1, 200));
    event = next_event(host, TIKU_EVENT_PINCH, 350, 200);
    is_pinch(event, 1, 100, 100);
    assert(event.time_us == 2000 && !tiku_host_poll(host, &event));
    assert(!fingers(3000, 300, 400, -1, 200) && !tiku_host_poll(host, &event));
    /* A third finger with a lower id takes the place of neither, but of the
     * second when that has lifted. */
    assert(!fingers(4000, 300, 400, 600, 200) && !tiku_host_poll(host, &event));
    assert(fingers(4500, 300, -1, 600, 200));
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 450, 200), 1, 300, 100);
    assert(fingers(5000, 300, 400, -1, 200));
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 350, 200), 1, 100, 100);
    /* Moves of both fingers wait while the desktop draws: it takes one move
     * and one pinch, the last of each. */
    for (int i = 1; i <= 5; i++) assert(fingers(6000 + (uint64_t)i, 300 - 20 * i, 400 + 20 * i, -1, 200));
    (void)next_event(host, TIKU_EVENT_POINTER_MOVE, 200, 200);
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 350, 200), 1, 300, 100);
    assert(!tiku_host_poll(host, &event));
    /* The second lifts and lands again: an end, and a new first distance. */
    assert(fingers(7000, 200, -1, -1, 200));
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 350, 200), 0, 300, 100);
    assert(!fingers(8000, 200, -1, -1, 200));
    assert(fingers(9000, 200, 260, -1, 200));
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 230, 200), 1, 60, 60);
    /* An end is not dropped for the pinch that follows it. */
    assert(fingers(9100, 200, -1, -1, 200) && fingers(9200, 200, 280, -1, 200));
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 230, 200), 0, 60, 60);
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 240, 200), 1, 80, 80);
    /* Both lift at once: the end comes before the release. */
    assert(fingers(9300, -1, -1, -1, 0));
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 240, 200), 0, 80, 80);
    (void)next_event(host, TIKU_EVENT_POINTER_UP, 200, 200);
    assert(!tiku_host_poll(host, &event) && !rt.touch_active);

    /* A move of the mouse is no later place of the finger. */
    post_button(TIKU_EVENT_POINTER_MOVE, 10, 20, 0, 0, 9400);
    post_button(TIKU_EVENT_POINTER_MOVE, 30, 40, 0, 1, 9400);
    (void)next_event(host, TIKU_EVENT_POINTER_MOVE, 10, 20);
    (void)next_event(host, TIKU_EVENT_POINTER_MOVE, 30, 40);

    /* pinch=: two fingers a period apart in time, held between the steps. */
    clock_us = 1000000;
    assert(!surface_runtime_pinch(100, 200, 202, 80, 4, 10));
    assert(!surface_runtime_pinch(100, 200, 80, 202, 4, 10));
    assert(!surface_runtime_pinch(SURFACE_DESKTOP_W - 40, 200, 80, 60, 4, 10));
    assert(!surface_runtime_pinch(100, SURFACE_DESKTOP_H, 80, 60, 4, 10));
    assert(!surface_runtime_pinch(100, 200, 0, 60, 4, 10) && !surface_runtime_pinch(100, 200, 60, 0, 4, 10));
    assert(!surface_runtime_pinch(100, 200, 80, 60, 0, 10) && !replay.steps);
    assert(surface_runtime_pinch(300, 200, 100, 200, 2, 10) == 1);
    assert(surface_runtime_pinch(300, 200, 100, 200, 2, 10) == -1);
    assert(replay_due(1000000) && rt.touch_held);
    (void)next_event(host, TIKU_EVENT_POINTER_DOWN, 250, 200);
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 300, 200), 1, 100, 100);
    assert(surface_runtime_pinch(300, 200, 100, 200, 2, 10) == -1);
    assert(!replay_due(1009999) && replay_due(1010000) && rt.touch_active);
    (void)next_event(host, TIKU_EVENT_POINTER_MOVE, 225, 200);
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 300, 200), 1, 150, 100);
    assert(replay_due(1020000) && !replay.steps && !rt.touch_active && !rt.touch_held);
    (void)next_event(host, TIKU_EVENT_POINTER_MOVE, 200, 200);
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 300, 200), 1, 200, 100);
    is_pinch(next_event(host, TIKU_EVENT_PINCH, 300, 200), 0, 200, 100);
    (void)next_event(host, TIKU_EVENT_POINTER_UP, 200, 200);
    assert(!tiku_host_poll(host, &event));
    /* With a finger on the panel none is started, and a line is no pinch. */
    assert(fingers(1030000, 300, -1, -1, 200) && !surface_runtime_pinch(300, 200, 100, 200, 2, 10));
    assert(fingers(1040000, -1, -1, -1, 0));
    while (tiku_host_poll(host, &event)) {}
    clock_us = 1050000;
    assert(surface_runtime_replay(100, 50, 101, 50, 1, 10) == 1 && !replay_due(1050000));
    assert(replay_due(1060000) && !rt.touch_active);
    (void)next_event(host, TIKU_EVENT_POINTER_MOVE, 101, 50);
    rt.map = map;
}

/** @brief replay= posts its moves when they are due, and a trace keeps for
 *  each the time it was due, the time it was posted and the time of the
 *  first frame drawn after the desktop took it. */
static void replay_trace(tiku_host_t *host)
{
    tiku_input_event_t event;

    /* Whatever is queued is taken, and no frame is in flight. */
    advance = advance_frame;
    while (tiku_host_poll(host, &event)) {}
    assert(!rt.presenting && !devices.frame);
    assert(sizeof(trace_record_t) == 24 && TRACE_SLOTS <= UINT8_MAX);
    /* The trace's statics, against the 3,056 bytes of zeroed memory the
     * bench additions have left. */
    assert(sizeof trace_records + sizeof trace_slot + sizeof trace + sizeof replay <= 3056);

    clock_us = 1000;
    assert(!surface_runtime_replay(SURFACE_DESKTOP_W, 50, 104, 50, 4, 10));
    assert(!surface_runtime_replay(100, SURFACE_DESKTOP_H, 104, 50, 4, 10));
    assert(!surface_runtime_replay(100, 50, SURFACE_DESKTOP_W, 50, 4, 10));
    assert(!surface_runtime_replay(100, 50, 104, SURFACE_DESKTOP_H, 4, 10));
    assert(!surface_runtime_replay(100, 50, 104, 50, 0, 10));
    assert(!surface_runtime_replay(100, 50, 104, 50, TRACE_SLOTS + 1u, 10));
    assert(!surface_runtime_replay(100, 50, 104, 50, 4, 0));
    assert(!surface_runtime_replay(100, 50, 104, 50, 4, 1001));
    assert(!replay_due(UINT64_MAX / 2u) && devices.head == devices.tail);
    /* Before a recording and with an empty one, the trace is its first line. */
    assert(!strcmp(read_trace(),
                   "schema=1 armed=0 replay=0 count=0 overflow=0 dropped_moves=0 waiting=0\n"));
    assert(surface_runtime_trace(1) == 1);
    assert(!strcmp(read_trace(),
                   "schema=1 armed=1 replay=0 count=0 overflow=0 dropped_moves=0 waiting=0\n"));

    /* A recording started at 1,000 us and, 500 us later, four moves 10 ms
     * apart. */
    clock_us = 1500;
    assert(surface_runtime_replay(100, 50, 104, 58, 4, 10) == 1);
    assert(surface_runtime_replay(100, 50, 104, 58, 4, 10) == -1);
    assert(!surface_runtime_trace(1) && trace.armed_at == 1000);
    assert(!replay_due(11499) && devices.head == devices.tail);
    /* The first is posted 300 us late, taken, and shown by the next frame. */
    assert(replay_due(11800) && devices.head - devices.tail == 1);
    assert(!replay_due(11850));
    assert(!strcmp(read_trace(),
                   "schema=1 armed=1 replay=1 count=1 overflow=0 dropped_moves=0 waiting=0\n"
                   "T 1 101 52 10500 10800 0 0\n"));
    assert(tiku_host_poll(host, &event) && event.type == TIKU_EVENT_POINTER_MOVE);
    assert(event.x == 101 && event.y == 52 && event.time_us == 11800);
    /* A frame submitted before the move was taken is not its frame, and
     * neither is one the panel refused.  A waiting move reads no frame. */
    complete_token(devices.serial, TIKU_PRESENT_OK, 11900);
    assert(unshown(0));
    devices.serial++;
    complete_token(devices.serial, TIKU_PRESENT_ERROR, 11950);
    assert(unshown(0) && trace.waiting == 0 && trace.taken == 1);
    assert(!strcmp(read_trace(),
                   "schema=1 armed=1 replay=1 count=1 overflow=0 dropped_moves=0 waiting=1\n"
                   "T 1 101 52 10500 10800 0 0\n"));
    show_frame(host, 77, 12000, 13000);
    assert(!unshown(0) && trace_records[0].present == 12000 && trace.waiting == 1);
    /* The second and third fall due in one turn: the desktop takes the
     * later one and the second is dropped. */
    assert(replay_due(32000) && devices.head - devices.tail == 2);
    assert(tiku_host_poll(host, &event) && event.x == 103 && event.y == 56);
    assert(!tiku_host_poll(host, &event));
    /* The fourth is posted when it is due and ends the replay.  One frame
     * drawn after the third and the fourth were taken is the frame of both. */
    assert(replay_due(41500) && !replay.steps && !replay_due(90000));
    assert(tiku_host_poll(host, &event) && event.x == 104 && event.y == 58);
    assert(strstr(read_trace(), "replay=0 count=4 overflow=0 dropped_moves=1 waiting=2\n"));
    show_frame(host, 99, 45000, 46000);
    /* A later frame changes no record that has its frame. */
    show_frame(host, 11, 50000, 51000);
    /* A move the replay did not post has no record. */
    post(TIKU_EVENT_POINTER_MOVE, 9, 9, 52000);
    assert(tiku_host_poll(host, &event) && event.x == 9);
    show_frame(host, 12, 53000, 54000);
    assert(!strcmp(read_trace(),
                   "schema=1 armed=1 replay=0 count=4 overflow=0 dropped_moves=1 waiting=0\n"
                   "T 1 101 52 10500 10800 12000 77\n"
                   "T 2 102 54 20500 31000 0 0\n"
                   "T 3 103 56 30500 31000 45000 99\n"
                   "T 4 104 58 40500 40500 45000 99\n"));
    /* A buffer that cannot hold a record and its end leaves the record out,
     * and one that cannot hold the first line holds nothing. */
    {
        static const char first[] = "T 1 101 52 10500 10800 12000 77\n";
        size_t head = strlen("schema=1 armed=1 replay=0 count=4 overflow=0 dropped_moves=1 waiting=0\n");
        size_t one = sizeof first - 1u;
        char small[128];

        assert(head + one + 20u < sizeof small);
        assert(surface_runtime_trace_read(small, head + one + 20u) == (int)(head + one));
        assert(!strcmp(small + head, first));
        assert(surface_runtime_trace_read(small, head + one + 1u) == (int)(head + one));
        assert(surface_runtime_trace_read(small, head + one) == (int)head && strlen(small) == head);
        assert(surface_runtime_trace_read(small, head + 1u) == (int)head);
        assert(surface_runtime_trace_read(small, head) == 0);
    }
    /* With the recording stopped a replay adds no record, and the longest
     * period is 1,000 ms. */
    assert(surface_runtime_trace(0) == 1);
    assert(surface_runtime_replay(10, 10, 12, 10, 2, 1000) == 1);
    assert(!replay_due(1053999) && replay_due(3000000) && !replay.steps);
    assert(tiku_host_poll(host, &event) && event.x == 12);
    show_frame(host, 13, 3000500, 3000600);
    assert(strstr(read_trace(), "schema=1 armed=0 replay=0 count=4 overflow=0 dropped_moves=1 waiting=0\n"
                                "T 1 101 52 10500 10800 12000 77\n"));

    /* An event that reuses a traced move's place in the ring is not that
     * move: a frame after it leaves the record as it was. */
    clock_us = 200000;
    assert(surface_runtime_trace(1) == 1);
    unsigned place = devices.head % SURFACE_DESKTOP_EVENTS;
    assert(surface_runtime_replay(20, 20, 21, 20, 1, 1) == 1 && replay_due(201000));
    assert(tiku_host_poll(host, &event) && event.x == 21);
    show_frame(host, 5, 202000, 203000);
    assert(trace_records[0].present == 3000 && trace_records[0].pixels == 5);
    while (devices.head % SURFACE_DESKTOP_EVENTS != place) {
        assert(surface_runtime_keys("a", 1) && tiku_host_poll(host, &event));
    }
    assert(surface_runtime_keys("b", 1) && tiku_host_poll(host, &event));
    assert(event.type == TIKU_EVENT_KEY_DOWN && event.key == 'b');
    show_frame(host, 6, 204000, 205000);
    assert(!unshown(0) && trace_records[0].present == 3000 && trace_records[0].pixels == 5);
    /* The same for a move that was dropped for a later one. */
    place = devices.head % SURFACE_DESKTOP_EVENTS;
    assert(surface_runtime_replay(20, 20, 22, 20, 2, 1) == 1 && replay_due(208000));
    assert(tiku_host_poll(host, &event) && event.x == 22 && trace.dropped == 1);
    show_frame(host, 7, 208500, 208600);
    while (devices.head % SURFACE_DESKTOP_EVENTS != place) {
        assert(surface_runtime_keys("a", 1) && tiku_host_poll(host, &event));
    }
    assert(surface_runtime_keys("c", 1) && tiku_host_poll(host, &event) && event.key == 'c');
    show_frame(host, 8, 209000, 209100);
    assert(unshown(1) && !trace_records[1].waiting && trace_records[2].present == 8600);
    /* And for the later move, in the place after it. */
    assert(surface_runtime_keys("d", 1) && tiku_host_poll(host, &event) && event.key == 'd');
    show_frame(host, 8, 209200, 209300);
    assert(!unshown(2) && trace_records[2].present == 8600 && trace_records[2].pixels == 7);
    /* A move taken before the recording stops still takes its frame. */
    assert(surface_runtime_replay(20, 20, 23, 20, 1, 1) == 1 && replay_due(212000));
    assert(tiku_host_poll(host, &event) && event.x == 23);
    assert(surface_runtime_trace(0) == 1);
    show_frame(host, 9, 213000, 214000);
    assert(!strcmp(read_trace(),
                   "schema=1 armed=0 replay=0 count=4 overflow=0 dropped_moves=1 waiting=0\n"
                   "T 1 21 20 1000 1000 3000 5\nT 1 21 20 6000 8000 0 0\n"
                   "T 2 22 20 7000 8000 8600 7\nT 1 23 20 10300 12000 14000 9\n"));

    /* A new recording forgets the moves of the one before that are still
     * queued: of the four moves the desktop then finds, the new recording's
     * first is the one dropped. */
    clock_us = 350000;
    assert(surface_runtime_trace(1) == 1);
    assert(surface_runtime_replay(30, 30, 32, 30, 2, 1) == 1 && replay_due(353000));
    assert(surface_runtime_trace(1) == 1 && !trace.count);
    assert(surface_runtime_replay(40, 30, 42, 30, 2, 1) == 1 && replay_due(356000));
    assert(devices.head - devices.tail == 4);
    assert(tiku_host_poll(host, &event) && event.x == 42 && !tiku_host_poll(host, &event));
    assert(trace.count == 2 && trace.dropped == 1 && trace.taken == 2);
    show_frame(host, 10, 357000, 358000);
    assert(!strcmp(read_trace(),
                   "schema=1 armed=1 replay=0 count=2 overflow=0 dropped_moves=1 waiting=0\n"
                   "T 1 41 30 1000 6000 0 0\nT 2 42 30 2000 6000 8000 10\n"));

    /* As many moves as there are records fill them; the ring takes 64 of
     * them, and the three of a second replay find no record. */
    clock_us = 400000;
    assert(surface_runtime_trace(1) == 1);
    assert(surface_runtime_replay(0, 40, TRACE_SLOTS, 40, TRACE_SLOTS, 1) == 1);
    assert(replay_due(600000));
    assert(devices.head - devices.tail == SURFACE_DESKTOP_EVENTS && trace.count == TRACE_SLOTS);
    assert(trace.dropped == TRACE_SLOTS - SURFACE_DESKTOP_EVENTS && !trace.overflow);
    assert(surface_runtime_replay(0, 40, 3, 40, 3, 1) == 1 && replay_due(700000));
    assert(trace.count == TRACE_SLOTS && trace.overflow == 3);
    assert(trace.dropped == TRACE_SLOTS - SURFACE_DESKTOP_EVENTS);
    assert(tiku_host_poll(host, &event) && event.x == 64 && !tiku_host_poll(host, &event));
    show_frame(host, 8, 710000, 711000);
    const char *dump = read_trace();
    assert(!strncmp(dump, "schema=1 armed=1 replay=0 count=120 overflow=3 dropped_moves=119 waiting=0\n"
                          "T 1 1 40 1000 200000 0 0\n", 100));
    assert(strstr(dump, "\nT 63 63 40 63000 200000 0 0\nT 64 64 40 64000 200000 311000 8\n"
                        "T 65 65 40 65000 200000 0 0\n"));
    assert(strstr(dump, "\nT 120 120 40 120000 200000 0 0\n") + 32 == dump + strlen(dump));
    /* A replay with the recording stopped counts no overflow. */
    assert(surface_runtime_trace(0) == 1);
    assert(surface_runtime_replay(0, 40, 2, 40, 2, 1) == 1 && replay_due(800000));
    assert(tiku_host_poll(host, &event) && event.x == 2);
    assert(trace.overflow == 3 && trace.count == TRACE_SLOTS);
    /* A stopped runtime takes neither a replay nor a recording. */
    rt.running = 0;
    assert(!surface_runtime_trace(1) && !surface_runtime_trace(0));
    assert(!surface_runtime_replay(100, 50, 104, 50, 4, 10));
    rt.running = 1;
    clock_us = 8;
}

/** @brief Decode the rows of a capture page after its first line into
 *  @p out, a row of SURFACE_DESKTOP_W pixels each, and return their count;
 *  the rows must start at @p first and follow one another. */
static unsigned decode_page(const char *page, unsigned first, uint16_t *out)
{
    const char *at = strchr(page, '\n') + 1;
    unsigned rows = 0;

    while (*at) {
        unsigned row, x = 0;
        int used = 0;

        assert(sscanf(at, "F%3u %n", &row, &used) == 1 && used == 5 && row == first + rows);
        at += used;
        while (*at != '\n') {
            unsigned run, color;

            assert(sscanf(at, "%2x%4x", &run, &color) == 2 && run >= 1 && run <= 255);
            assert(x + run <= SURFACE_DESKTOP_W);
            for (unsigned i = 0; i < run; i++) out[rows * SURFACE_DESKTOP_W + x + i] = (uint16_t)color;
            x += run;
            at += 6;
        }
        assert(x == SURFACE_DESKTOP_W);
        at++;
        rows++;
    }
    return rows;
}

#if SURFACE_PLANE
static int same_rect(tiku_rect_t a, tiku_rect_t b)
{ return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

static void paint(uint32_t *screen, tiku_rect_t r, uint32_t color)
{
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++) screen[y * SURFACE_DESKTOP_W + x] = color;
}

/* Ends the frame that plane_requests() left in work; the plane is not
 * taken away under it. */
static void end_work(void)
{
    assert(rt.presentation.plane.pixels && rt.presentation.phase == 3);
    rt.presentation.phase = 0;
}

/** @brief A window's plane from its drawing to the presentation: asked for
 *  while drawing, carried by the frame with what the frame holds above it,
 *  given later pictures between frames, dropped when the frame no longer
 *  shows its key, and taken away between frames. */
static void plane_requests(void)
{
    static _Alignas(64) uint32_t screen[SURFACE_DESKTOP_W * SURFACE_DESKTOP_H];
    static _Alignas(64) uint16_t film[2][64 * 40];
    static const char tag[2];
    const struct tiku_window *w = (const void *)&tag[0], *other = (const void *)&tag[1];
    tiku_surface_t s = {.w = SURFACE_DESKTOP_W, .h = SURFACE_DESKTOP_H, .scale = 1, .px = screen}, off = s;
    const tiku_rect_t corner = {0, 0, 4, 4}, box = {150, 100, 20, 10};
    const uint32_t keyed = 0xFF000000u | SURFACE_PLANE_KEY;
    const surface_plane_t *held = &rt.presentation.plane;
    tiku_rect_t at = {110, 80, 120, 80};
    uint32_t key = 0, serial = 0;
    unsigned before;

    asked_window = w;
    advance = advance_frame;
    rt.capturing = 0;
    assert(!rt.presentation.failed && !rt.presentation.phase && !devices.frame);
    paint(screen, (tiku_rect_t){0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H}, 0xFFFFFFFFu);
    /* Before a frame was presented no surface is known for the screen's. */
    assert(!surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 7, &key));
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && !held->pixels);
    assert(!surface_desktop_plane_serial(&serial));
    /* Refused: drawn elsewhere, a picture not aligned or wider than its
     * rows, no size, a place off the screen. */
    off.px = screen + SURFACE_DESKTOP_W;
    assert(!surface_desktop_plane(&off, w, 10, 20, film[0], 60, 40, 64, 32, 7, &key));
    assert(!surface_desktop_plane(&s, w, 10, 20, film[0] + 1, 60, 40, 64, 32, 7, &key));
    assert(!surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 59, 32, 7, &key));
    assert(!surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 0, 7, &key));
    assert(!surface_desktop_plane(&s, w, -101, 20, film[0], 60, 40, 64, 32, 7, &key));
    assert(!surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 256, 7, &key));
    assert(!surface_desktop_plane_serial(&serial) && !key && !surface_desktop_plane_above());
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && !held->pixels);

    /* Asked for while drawing: the window is told the key, another window
     * is refused, and each picture from this one on may yet be read. */
    assert(surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 7, &key) && key == keyed);
    assert(!surface_desktop_plane(&s, other, 10, 20, film[0], 60, 40, 64, 32, 7, &key));
    assert(surface_desktop_plane_serial(&serial) && serial == 7);
    /* The frame holds the key there: it brings the plane, nothing above it. */
    paint(screen, at, keyed);
    waits = 0;
    before = plane_sets;
    assert(surface_desktop_present(&s, corner) == 0 && plane_sets == before + 1);
    assert(held->pixels == film[0] && held->stride == 64 && held->w == 60 && held->h == 40 &&
           held->scale == 32 && held->serial == 7 && same_rect(held->at, at) && !held->over.w);
    assert(surface_desktop_plane_serial(&serial) && serial == 7 && !surface_desktop_plane_above());

    /* A later picture of the same size is posted and goes out by itself in
     * the kernel's next turn; until then the buffers read the one before. */
    assert(!surface_desktop_plane_picture(film[1], 60, 40, 60, 8));
    assert(!surface_desktop_plane_picture(film[1], 60, 41, 64, 8));
    assert(!surface_desktop_plane_picture(film[1] + 1, 60, 40, 64, 8));
    before = kicks;
    assert(surface_desktop_plane_picture(film[1], 60, 40, 64, 8) && kicks == before + 1);
    assert(held->serial == 7 && surface_desktop_plane_serial(&serial) && serial == 7);
    assert(surface_runtime_continue());
    before = refreshes;
    assert(surface_runtime_poll() && held->pixels == film[1] && held->serial == 8 && refreshes == before + 1);
    assert(same_rect(held->at, at) && surface_desktop_plane_serial(&serial) && serial == 8);
    /* Of two posted the later one is given; one posted while a frame is in
     * work waits for its end; an earlier picture is not given. */
    assert(surface_desktop_plane_picture(film[0], 60, 40, 64, 9));
    assert(surface_desktop_plane_picture(film[1], 60, 40, 64, 10));
    rt.presentation.phase = 3;
    take_post();
    assert(held->serial == 8 && posted.on);
    rt.presentation.phase = 0;
    take_post();
    assert(held->pixels == film[1] && held->serial == 10 && !posted.on);
    posted = (__typeof__(posted)){film[0], 64, 9, 1};
    take_post();
    assert(held->pixels == film[1] && held->serial == 10 && !posted.on);
    posted = (__typeof__(posted)){film[0], 60, 11, 1};
    take_post();
    assert(held->pixels == film[1] && held->serial == 10 && !posted.on);
    stale_now = 0;

    /* Pixels the frame holds above the picture are bounded for the
     * presentation, and a picture needs a frame while they are there. */
    paint(screen, box, 0xFF0000FFu);
    assert(surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 11, &key));
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){0, 0, 4, SURFACE_DESKTOP_H}) == 0);
    assert(held->serial == 11 && !held->over.w);        /* the change did not reach them */
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){0, 0, 4, 4}) == 0 && !held->over.w);
    at.x = 0;                   /* the window moved: the whole place is looked at */
    content.x = -10;
    paint(screen, (tiku_rect_t){0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H}, 0xFFFFFFFFu);
    paint(screen, at, keyed);
    paint(screen, (tiku_rect_t){2, 100, 20, 10}, 0xFF0000FFu);
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0);
    assert(same_rect(held->at, at) && same_rect(held->over, (tiku_rect_t){2, 100, 20, 10}));
    assert(!surface_desktop_plane_picture(film[1], 60, 40, 64, 12) && surface_desktop_plane_above());
    /* A change beside them adds to the bounds; one that covers them all
     * replaces the bounds. */
    paint(screen, (tiku_rect_t){0, 150, 3, 2}, 0xFF00FF00u);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){0, 140, 4, 20}) == 0);
    assert(same_rect(held->over, (tiku_rect_t){0, 100, 22, 52}));
    paint(screen, (tiku_rect_t){0, 80, 4, 80}, keyed);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){0, 80, 4, 80}) == 0);
    assert(same_rect(held->over, (tiku_rect_t){0, 100, 22, 52}));       /* the box reaches past the change */
    paint(screen, at, keyed);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){0, 0, 4, 4}) == 0 && held->over.w);
    /* While they are bounded no picture goes out by itself, nor after a move. */
    stale_now = 1;
    assert(!plane_due());
    /* A change that covers the bounds replaces them: by none, then by the
     * pixels it holds. */
    any_damage = 1;
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){0, 90, 60, 70}) == 0 && !held->over.w);
    paint(screen, (tiku_rect_t){30, 120, 5, 5}, 0xFF00FF00u);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){20, 110, 30, 30}) == 0);
    assert(same_rect(held->over, (tiku_rect_t){30, 120, 5, 5}));
    paint(screen, (tiku_rect_t){30, 120, 5, 5}, keyed);
    paint(screen, (tiku_rect_t){100, 81, 2, 2}, 0xFF00FF00u);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){20, 110, 30, 30}) == 0 && !held->over.w);
    assert(!surface_desktop_plane_above());
    /* The window draws its view again: the whole place is looked at. */
    waits = 0;
    assert(surface_desktop_present(&s, at) == 0 && same_rect(held->over, (tiku_rect_t){100, 81, 2, 2}));
    paint(screen, at, keyed);
    stale_now = 1;
    waits = 0;
    assert(surface_desktop_present(&s, at) == 0 && !held->over.w && !stale_now);
    stale_now = 1;
    assert(plane_due());
    rt.presentation.needs_frame = 1;
    assert(!plane_due());
    rt.presentation.needs_frame = 0;
    devices.frame = (frame_request_t *)(void *)screen;
    assert(!plane_due());
    devices.frame = NULL;
    stale_now = 0;

    /* Taken away between frames: asked while one is in work, it waits. */
    assert(surface_desktop_plane_picture(film[1], 60, 40, 64, 12) == 1 && posted.on);
    rt.presentation.phase = 3;
    advance = end_work;
    waits = 0;
    surface_desktop_plane_end(other);
    assert(held->pixels && waits == 0);
    surface_desktop_plane_end(w);
    assert(!held->pixels && waits == 2 && !posted.on && !surface_desktop_plane_serial(&serial));
    assert(!surface_desktop_plane_above());
    advance = advance_frame;

    /* A frame that shows none of the key over the whole place drops it. */
    content.x = 100;
    at.x = 110;
    paint(screen, (tiku_rect_t){0, 0, SURFACE_DESKTOP_W, SURFACE_DESKTOP_H}, 0xFFFFFFFFu);
    paint(screen, at, keyed);
    assert(surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 20, &key));
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && held->pixels == film[0] && held->serial == 20);
    paint(screen, at, 0xFF202020u);
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && held->pixels);   /* seen in part: kept */
    assert(same_rect(held->over, (tiku_rect_t){0}));
    at.y = 90;                  /* seen whole, as after a move */
    content.y = 70;
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && !held->pixels);
    assert(!surface_desktop_plane_serial(&serial) && !surface_desktop_plane_picture(film[1], 60, 40, 64, 21));
    /* And one that changed the whole place and left none of the key. */
    paint(screen, at, keyed);
    assert(surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 22, &key));
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && held->serial == 22);
    paint(screen, (tiku_rect_t){at.x + 4, at.y + 4, 6, 6}, 0xFF00FF00u);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){at.x, at.y, 20, 20}) == 0 && surface_desktop_plane_above());
    paint(screen, at, 0xFF202020u);
    waits = 0;
    assert(surface_desktop_present(&s, (tiku_rect_t){100, 80, 200, 100}) == 0 && !held->pixels);
    assert(!surface_desktop_plane_serial(&serial) && !surface_desktop_plane_above());

    /* A plane the presentation takes for unfit goes, and no window is given one after it. */
    paint(screen, at, keyed);
    assert(surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 30, &key));
    plane_unfit = 1;
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && !held->pixels);
    plane_unfit = 0;
    assert(!surface_desktop_plane(&s, w, 10, 20, film[0], 60, 40, 64, 32, 31, &key));
    assert(!surface_desktop_plane_serial(&serial));
    waits = 0;
    assert(surface_desktop_present(&s, corner) == 0 && !held->pixels);
    any_damage = 0;
}
#endif

/** @brief capture=hold keeps the front buffer with new frames waiting, and
 *  the capture reads it in pages of whole rows from a row the host can set. */
static void held_capture(void)
{
    enum { W = SURFACE_DESKTOP_W, H = SURFACE_DESKTOP_H };
    static uint16_t front[W * H], back[W * H], seen[W * H];
    static char page[8192], small[8192], head[96], row0[64];
    uint16_t *saved[2] = {rt.rgb[0], rt.rgb[1]};
    unsigned was_front = rt.presentation.front, rows, pages = 0, next = 0;
    uint32_t was_samples = rt.sample_dump, was_stacks = rt.stacks_dump;
    frame_request_t request = {0};
    size_t head_len, row0_len;
    int n;

    assert(!rt.capturing && !rt.presenting && !rt.presentation.phase && !devices.frame);
    assert(W > 255 && H <= 999);
    /* No dump of samples or stacks is in progress, as after a start. */
    rt.sample_dump = rt.stacks_dump = UINT32_MAX;
    /* Row 0 is one colour, row 1 changes at every pixel, row 2 starts with
     * one pixel of its own, and each later row has its number at its end. */
    for (unsigned x = 0; x < W; x++) {
        front[x] = 0x1234;
        front[W + x] = x & 1 ? 0xffff : 0x0001;
    }
    front[2 * W] = 0xabcd;
    for (unsigned y = 3; y < H; y++) front[y * W + W - 1] = (uint16_t)(0x8000u + y);
    back[0] = 0x00f0;
    rt.rgb[0] = back;
    rt.rgb[1] = front;
    rt.presentation.front = 1;

    /* With nothing held the page is its first line, and there is neither a
     * row to choose nor a hold to release. */
    clock_us = 7999;
    rt.capture_row = 7;
    head_len = (size_t)snprintf(head, sizeof head, "schema=1 held=0 width=%d height=%d front=1 row=0\n", W, H);
    assert(surface_runtime_capture_read(page, sizeof page) == (int)head_len && !strcmp(page, head));
    assert(rt.capture_row == 7 && !surface_runtime_capture_seek(0) && !surface_runtime_capture_hold(0));

    /* A hold waits for a frame in flight, a dump and a printing capture. */
    rt.presenting = 5;
    assert(!surface_runtime_capture_hold(1));
    rt.presenting = 0;
    rt.presentation.phase = 1;
    assert(!surface_runtime_capture_hold(1));
    rt.presentation.phase = 0;
    rt.sample_dump = 0;
    assert(!surface_runtime_capture_hold(1));
    rt.sample_dump = UINT32_MAX;
    rt.capturing = 1;
    assert(!surface_runtime_capture_hold(1) && !surface_runtime_capture_hold(0) && rt.capturing == 1);
    assert(!surface_runtime_capture_seek(0));
    /* A capture that prints is not one to read in pages. */
    assert(surface_runtime_capture_read(page, sizeof page) == (int)head_len && !strcmp(page, head));
    rt.capturing = 0;
    rt.running = 0;
    assert(!surface_runtime_capture_hold(1) && !rt.capturing);
    rt.running = 1;
    kicks = 0;
    assert(surface_runtime_capture_hold(1) == 1 && rt.capturing == CAPTURE_HELD);
    assert(rt.capture_row == 0 && rt.capture_read == 7 && !kicks);
    assert(!surface_runtime_capture_hold(1) && !surface_runtime_capture());
    assert(!surface_runtime_samples());
    /* A stopped runtime has no rows to read and no row to choose. */
    rt.running = 0;
    assert(surface_runtime_capture_read(page, sizeof page) == (int)head_len && !strcmp(page, head));
    assert(!surface_runtime_capture_seek(1) && rt.capture_row == 0 && rt.capture_read == 7);
    rt.running = 1;

    /* The held frame is not replaced: a waiting frame is not taken, and it
     * asks for no further kernel turn. */
    devices.frame = &request;
    rt.burst = 0;
    {
        uint32_t requested = rt.frame.requested;

        take_frame();
        assert(rt.frame.requested == requested && !rt.presenting && !rt.presentation.phase);
    }
    assert(!surface_runtime_continue());
    devices.frame = NULL;

    /* A page is the first line and whole rows; a row that does not fit with
     * its terminator is left for the next page. */
    head_len = (size_t)snprintf(head, sizeof head, "schema=1 held=1 width=%d height=%d front=1 row=0\n", W, H);
    n = snprintf(row0, sizeof row0, "F000 ");
    for (unsigned x = 0; x < W; x += 255)
        n += snprintf(row0 + n, sizeof row0 - (size_t)n, "%02x1234", W - x < 255 ? W - x : 255u);
    row0[n++] = '\n';
    row0[n] = 0;
    row0_len = (size_t)n;
    assert(surface_runtime_capture_read(small, head_len) == 0 && rt.capture_row == 0);
    assert(surface_runtime_capture_read(small, head_len + 1u) == (int)head_len && !strcmp(small, head));
    assert(surface_runtime_capture_read(small, head_len + row0_len) == (int)head_len);
    assert(!strcmp(small, head) && rt.capture_row == 0);
    clock_us = 20000;
    assert(surface_runtime_capture_read(small, head_len + row0_len + 1u) == (int)(head_len + row0_len));
    assert(!strncmp(small, head, head_len) && !strcmp(small + head_len, row0));
    assert(rt.capture_row == 1 && rt.capture_read == 20);
    /* Row 1 has a run for each pixel: 6 bytes each after "F001 ". */
    assert(surface_runtime_capture_read(small, sizeof small) > (int)(6u * W));
    assert(!strncmp(small, "schema=1 held=1 ", 16) && strstr(small, " row=1\nF001 010001"));
    assert(strstr(small, "01000101ffff010001") && rt.capture_row >= 2);

    /* Pages from row 0 to the end give every pixel of the front buffer. */
    assert(surface_runtime_capture_seek(0) && rt.capture_row == 0);
    while (next < H) {
        unsigned first = 99999u;

        n = surface_runtime_capture_read(page, sizeof page);
        assert(n > 0 && (size_t)n < sizeof page && strlen(page) == (size_t)n);
        assert(sscanf(strstr(page, " row="), " row=%u\n", &first) == 1 && first == next);
        rows = decode_page(page, first, seen + next * W);
        assert(rows >= 1 && rt.capture_row == next + rows);
        next += rows;
        pages++;
    }
    assert(next == H && pages >= 2 && !memcmp(seen, front, sizeof front));
    /* Past the last row a page is its first line. */
    head_len = (size_t)snprintf(head, sizeof head, "schema=1 held=1 width=%d height=%d front=1 row=%d\n", W, H, H);
    assert(surface_runtime_capture_read(page, sizeof page) == (int)head_len && !strcmp(page, head));
    assert(rt.capture_row == H);

    /* The host chooses the row a page starts at, up to the last. */
    assert(!surface_runtime_capture_seek(H) && rt.capture_row == H);
    assert(surface_runtime_capture_seek(H - 1));
    n = surface_runtime_capture_read(page, sizeof page);
    memset(seen, 0, W * sizeof seen[0]);
    assert(decode_page(page, H - 1, seen) == 1 && seen[W - 1] == (uint16_t)(0x8000u + H - 1));
    assert(surface_runtime_capture_seek(2));
    assert(surface_runtime_capture_read(page, sizeof page) > 0 && strstr(page, " row=2\nF002 01abcdff0000"));
    /* The rows are those of the front buffer at the time of the read. */
    rt.presentation.front = 0;
    assert(surface_runtime_capture_seek(0));
    assert(surface_runtime_capture_read(page, sizeof page) > 0);
    assert(strstr(page, " front=0 row=0\nF000 0100f0ff0000"));
    rt.presentation.front = 1;

    /* A hold ends when the host releases it, and by itself once no page was
     * read for CAPTURE_HOLD_MS, also across the millisecond count's wrap. */
    clock_us = 90000;
    assert(surface_runtime_capture_seek(0) && rt.capture_read == 20);
    capture_expire((20u + CAPTURE_HOLD_MS) * 1000u - 1u);
    assert(rt.capturing == CAPTURE_HELD);
    rt.capture_read = UINT32_MAX - 10u;
    capture_expire(((uint64_t)UINT32_MAX + 1u + CAPTURE_HOLD_MS - 12u) * 1000u);
    assert(rt.capturing == CAPTURE_HELD);
    capture_expire(((uint64_t)UINT32_MAX + 1u + CAPTURE_HOLD_MS - 11u) * 1000u);
    assert(!rt.capturing);
    rt.capturing = CAPTURE_HELD;
    rt.capture_read = 5;
    capture_expire(((uint64_t)UINT32_MAX + 1u + 10u) * 1000u);
    assert(rt.capturing == CAPTURE_HELD);
    rt.capture_read = 20;
    capture_expire((20u + CAPTURE_HOLD_MS) * 1000u);
    assert(!rt.capturing && !surface_runtime_capture_hold(0) && !kicks);
    assert(surface_runtime_capture_read(page, sizeof page) > 0 && strstr(page, "held=0 ") && strstr(page, " row=0\n"));
    assert(surface_runtime_capture_hold(1) && rt.capture_read == 90 && rt.capture_row == 0);
    assert(surface_runtime_capture_hold(0) == 1 && !rt.capturing && kicks == 1);
    /* Released, a waiting frame asks for its turn. */
    devices.frame = &request;
    rt.burst = 0;
    assert(surface_runtime_continue() == 1);
    devices.frame = NULL;
    rt.burst = 0;
    assert(CAPTURE_HOLD_MS == 5000u);

    rt.rgb[0] = saved[0];
    rt.rgb[1] = saved[1];
    rt.presentation.front = was_front;
    rt.sample_dump = was_samples;
    rt.stacks_dump = was_stacks;
    clock_us = 8;
}

int main(void)
{
    unsigned char pixels[8] = {0};
    uint32_t len = 0;
    stack_scan_rounds();
    conversion_wait();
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

    waits = 0;
#if SURFACE_CARD_FAT
    fat_card();
    turn_pace();
    free(card.bytes);
#else
    surface_media_io_t io = {0};
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_UNAVAILABLE);
    surface_desktop_bridge.card_mounted = 1;
    advance = advance_media;
    surface_desktop_card(&io);
    assert(io.result == SURFACE_MEDIA_OK && media_attempts == 2 && media_polls == 2);
#endif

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
    replay_trace(host);
    pinch_events(host);
    held_capture();
#if SURFACE_PLANE
    plane_requests();
#endif
    puts("Native device requests passed");
    return 0;
}
