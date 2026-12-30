/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_presentation.c - Frame presentation tests
 *
 * Compares converted pixels with independent results as damage alternates
 * between two or three buffers, with and without a plane's picture.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "host.h"
#include "presentation.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* FORWARD DECLARATIONS                                                      */
/*---------------------------------------------------------------------------*/

static _Alignas(64) uint16_t scanout[3][800 * 480];
static _Alignas(64) uint32_t pixels[800 * 480];
static _Alignas(64) uint32_t padded[804 * 480];

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint16_t expected[800 * 480];
static uint64_t sequence, submitted;
static unsigned submits, target;
static tiku_rect_t damage;
static tiku_present_result_t submission_result, completion_result;
/* The presentation the transport checks its requests against, when set. */
static surface_presentation_t *watched;
static int queued_now, piped;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Forward a borrowed source with a padded layout to the presentation provider. */
static tiku_present_result_t padded_submit(void *context, const tiku_present_view_t *view)
{
    tiku_present_view_t v = *view;
    v.pixels = padded; v.stride = 804 * sizeof(uint32_t); v.bytes = sizeof padded;
    return surface_presentation_submit(context, &v);
}

/** @brief Observe the backend request without completing the retained source. */
static tiku_present_result_t submit(void *context, unsigned index, tiku_rect_t region, uint64_t token)
{
    (void)context; ++submits;
    /* The panel is given one buffer at a time, and never the one it shows. */
    if (watched) assert(index < watched->count && index != watched->front && !watched->flying);
    if (submission_result == TIKU_PRESENT_OK) { target = index; damage = region; submitted = token; }
    return submission_result;
}
/** @brief Return a controlled completion only for the submitted transport ticket. */
static tiku_present_result_t poll(void *context, uint64_t token)
{ (void)context; assert(token == submitted); return completion_result; }
static const surface_scanout_ops_t ops = {.submit = submit, .poll = poll};
/** @brief Whether the panel has the buffer of the submitted ticket. */
static int queued(void *context, uint64_t token)
{ (void)context; assert(token == submitted); return queued_now; }

/** @brief Fill a rectangle from an independent input/expected-output color pair. */
static void color(tiku_rect_t r, uint32_t input, uint16_t output)
{
    for (int y = r.y; y < r.y + r.h; ++y) for (int x = r.x; x < r.x + r.w; ++x) {
        pixels[y * 800 + x] = input;
        expected[y * 800 + x] = output;
    }
}

/** @brief Convert until transport submission with a finite work bound; return the polls. */
static unsigned convert(surface_presentation_t *p)
{
    unsigned before = submits, polls = 0;
    for (unsigned i = 0; i < 4000 && submits == before; ++i, ++polls)
        assert(surface_presentation_poll(p) == TIKU_PRESENT_BUSY);
    assert(submits == before + 1);
    return polls;
}

/** @brief Compare complete scanout buffers after disjoint damage alternates their age. */
static void frames(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    sequence = 0; submits = 0;
    submission_result = TIKU_PRESENT_OK; completion_result = TIKU_PRESENT_BUSY;
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 1024, &sequence, &ops, NULL));
    tiku_presenter_t presenter = {surface_presentation_submit, &p};
    const uint32_t input[] = {0, 0x00ffffff, 0x00ff0000, 0x0000ff00, 0x000000ff, 0x00ff00ff, 0xaaffff00};
    const uint16_t output[] = {0, 0xffff, 0xf800, 0x07e0, 0x001f, 0xf81f, 0xffe0};
    for (unsigned i = 0; i < 800 * 480; ++i) {
        pixels[i] = input[i % 7]; expected[i] = output[i % 7];
        scanout[0][i] = scanout[1][i] = 0xdead;
    }
    tiku_rect_t rectangles[] = {{0, 0, 1, 1}, {3, 7, 5, 3}, {780, 450, 19, 29},
        {90, 30, 4, 6}, {0, 479, 800, 1}, {799, 0, 1, 480}};
    for (unsigned f = 0; f < sizeof rectangles / sizeof rectangles[0]; ++f) {
        tiku_rect_t r = rectangles[f];
        assert(tiku_framebuffer_begin(frame, &r));
        if (f) color(r, input[f], output[f]);
        unsigned previous = p.front;
        assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
        assert(!tiku_framebuffer_begin(frame, NULL));
        assert(!tiku_framebuffer_destroy(&frame));
        if (!f) {
            assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && !submits);
            assert(!memcmp(scanout[1], expected, 1024 * sizeof(uint16_t)));
            for (unsigned i = 1024; i < 800 * 480; ++i) assert(scanout[1][i] == 0xdead);
        }
        unsigned polls = convert(&p);
        assert(target == (previous ^ 1u));
        assert(!memcmp(scanout[target], expected, sizeof expected));
        if (f < 2) assert(damage.x == 0 && damage.y == 0 && damage.w == 800 && damage.h == 480);
        /* A buffer lacking two far-apart rectangles converts each, at most
         * 1280 pixels here, and the transport is given their bounds. */
        if (f >= 2) assert(polls <= 3);
        if (f == 2) assert(p.convert_px == 15 + 551 && damage.x == 3 && damage.y == 7 &&
            damage.w == 796 && damage.h == 472);
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && p.front == previous);
        completion_result = (tiku_present_result_t)99;
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && !tiku_framebuffer_begin(frame, NULL));
        completion_result = TIKU_PRESENT_OK;
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && p.front == target);
        completion_result = TIKU_PRESENT_BUSY;
    }
    assert(sequence == 6);
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

static unsigned amends, amended_buffer;
static tiku_rect_t amended;
/** @brief Record which pixels of the buffer on show were changed in place. */
static int amend(void *context, unsigned index, tiku_rect_t r)
{
    (void)context;
    /* Only the buffer on show changes in place, and not while another is on its way. */
    if (watched) assert(index == watched->front && !watched->flying);
    ++amends; amended_buffer = index; amended = r;
    return 1;
}
static const surface_scanout_ops_t marking = {.submit = submit, .poll = poll, .amend = amend};
static const surface_scanout_ops_t triple = {.submit = submit, .poll = poll, .amend = amend, .queued = queued};

/** @brief Whether two rectangles are the same. */
static int same(tiku_rect_t a, tiku_rect_t b)
{ return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

/** @brief Present damage @p r, with the source already holding its pixels, through its flip. */
static void flip(surface_presentation_t *p, tiku_framebuffer_t *frame, tiku_presenter_t presenter,
    tiku_rect_t r)
{
    assert(tiku_framebuffer_begin(frame, &r));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    completion_result = TIKU_PRESENT_BUSY;
    convert(p);
    assert(surface_presentation_poll(p) == TIKU_PRESENT_BUSY);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(p) == TIKU_PRESENT_OK);
}

/** @brief A touch mark shows at once, rides every frame, follows a lift after a flip
 *  and leaves both buffers as the source made them. */
static void marks(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    const uint16_t fill = 0x9578; /* half white, half 0x3333 */
    sequence = 0; submits = 0; amends = 0; submission_result = TIKU_PRESENT_OK;
    for (unsigned i = 0; i < 800 * 480; ++i) {
        pixels[i] = 0x00ffffff; expected[i] = 0xffff; scanout[0][i] = scanout[1][i] = 0xdead;
    }
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 4096, &sequence, &marking, NULL));
    tiku_presenter_t presenter = {surface_presentation_submit, &p};
    flip(&p, frame, presenter, (tiku_rect_t){0, 0, 800, 480});
    flip(&p, frame, presenter, (tiku_rect_t){0, 0, 1, 1});
    assert(!memcmp(scanout[0], expected, sizeof expected) && !memcmp(scanout[1], expected, sizeof expected));
    assert(!amends);

    /* A contact marks the buffer on show at once, and only that buffer. */
    unsigned shown = p.front;
    surface_presentation_mark(&p, 1, 100, 100);
    assert(amends == 1 && amended_buffer == shown && same(amended, (tiku_rect_t){84, 84, 32, 32}));
    assert(scanout[shown][100 * 800 + 100] == fill && scanout[shown][100 * 800 + 86] == 0x2104 &&
        scanout[shown][100 * 800 + 88] == 0xffff && scanout[shown][84 * 800 + 84] == 0xffff);
    assert(scanout[shown ^ 1u][100 * 800 + 100] == 0xffff);
    surface_presentation_mark(&p, 1, 100, 100);
    assert(amends == 1);

    /* A move puts back the old place and draws the new in one amend. */
    surface_presentation_mark(&p, 1, 300, 200);
    assert(amends == 2 && same(amended, (tiku_rect_t){84, 84, 232, 132}));
    assert(scanout[shown][100 * 800 + 100] == 0xffff && scanout[shown][200 * 800 + 300] == fill);

    /* A frame elsewhere goes out with the mark, and its region covers it. */
    color((tiku_rect_t){600, 400, 10, 10}, 0x00ff0000, 0xf800);
    flip(&p, frame, presenter, (tiku_rect_t){600, 400, 10, 10});
    assert(p.front == (shown ^ 1u) && amends == 2);
    assert(same(damage, (tiku_rect_t){0, 0, 610, 410}));
    assert(scanout[p.front][200 * 800 + 300] == fill && scanout[p.front][405 * 800 + 605] == 0xf800);

    /* A frame that changes the pixels under the mark: the mark is drawn over
     * the new pixels, and they are what it leaves behind. */
    color((tiku_rect_t){290, 190, 20, 20}, 0x000000ff, 0x001f);
    flip(&p, frame, presenter, (tiku_rect_t){290, 190, 20, 20});
    assert(scanout[p.front][200 * 800 + 300] == 0x1998); /* half 0x001f, half 0x3333 */

    /* Lifted during a submission: the buffer on show keeps the mark until
     * the flip, then the new one is cleared and amended. */
    tiku_rect_t r = {10, 10, 2, 2};
    assert(tiku_framebuffer_begin(frame, &r));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    completion_result = TIKU_PRESENT_BUSY;
    convert(&p);
    unsigned before = amends, held = p.front;
    surface_presentation_mark(&p, 0, 0, 0);
    assert(amends == before && scanout[held][200 * 800 + 300] == 0x1998);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK);
    assert(amends == before + 1 && amended_buffer == p.front && same(amended, (tiku_rect_t){284, 184, 32, 32}));
    assert(scanout[p.front][200 * 800 + 300] == 0x001f);

    /* The buffer that last held it is converted without it: both end as the source. */
    flip(&p, frame, presenter, (tiku_rect_t){0, 0, 1, 1});
    flip(&p, frame, presenter, (tiku_rect_t){0, 0, 1, 1});
    assert(!memcmp(scanout[0], expected, sizeof expected) && !memcmp(scanout[1], expected, sizeof expected));

    /* A mouse crossing the bottom edge leaves the pixels under its old
     * position intact; removing it restores its last hotspot too. */
    surface_presentation_cursor(&p, 0, 32, 799, 479);
    assert(scanout[p.front][479 * 800 + 799] == 0);
    surface_presentation_cursor(&p, 0, 32, 0, 0);
    assert(amended.w == 32 && amended.h == 32);
    assert(scanout[p.front][24 * 800 + 2] == 0);
    surface_presentation_cursor(&p, 0, 12, 0, 0);
    assert(scanout[p.front][24 * 800 + 2] == expected[24 * 800 + 2]);
    assert(scanout[p.front][479 * 800 + 799] == 0xffff);
    assert(scanout[p.front][0] == 0);
    surface_presentation_cursor(&p, -1, 0, 0, 0);
    assert(scanout[p.front][0] == 0xffff);

    /* Without an amend operation no mark is drawn. */
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        p.front, 4096, &sequence, &ops, NULL));
    surface_presentation_mark(&p, 1, 100, 100);
    assert(scanout[p.front][100 * 800 + 100] == 0xffff && !p.mark_on);
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

/** @brief Invalid layouts refuse retention; transport failures require proven close. */
static void refusals_and_errors(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    assert(!surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[0], sizeof scanout[0], 0, 1, &sequence, &ops, NULL));
    assert(!surface_presentation_init(&p, scanout[0], 64, scanout[1], sizeof scanout[1], 0, 1, &sequence, &ops, NULL));
    for (unsigned mode = 0; mode < 4; ++mode) {
        assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1], 0, 4096, &sequence, &ops, NULL));
        assert(tiku_framebuffer_begin(frame, NULL));
        submission_result = mode == 1 ? TIKU_PRESENT_ERROR : TIKU_PRESENT_OK;
        completion_result = mode == 2 ? TIKU_PRESENT_ERROR : TIKU_PRESENT_BUSY;
        assert(tiku_framebuffer_present(frame, (tiku_presenter_t){surface_presentation_submit, &p}) == TIKU_PRESENT_OK);
        if (mode == 0) assert(surface_presentation_closed(&p));
        else if (mode == 1) {
            tiku_present_result_t result = TIKU_PRESENT_BUSY;
            for (unsigned i = 0; i < 1000 && result == TIKU_PRESENT_BUSY; ++i) result = surface_presentation_poll(&p);
            assert(result == TIKU_PRESENT_ERROR);
        } else {
            convert(&p);
            if (mode == 2) assert(surface_presentation_poll(&p) == TIKU_PRESENT_ERROR);
            else {
                assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
                assert(!tiku_framebuffer_destroy(&frame));
                assert(surface_presentation_closed(&p));
            }
        }
        assert(p.failed && tiku_framebuffer_begin(frame, NULL));
        assert(tiku_framebuffer_abandon(frame));
    }
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

/** @brief Padded rows, refused submissions and exhausted tickets preserve source ownership. */
static void layouts_and_retries(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    sequence = 10;
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1], 0, 4096, &sequence, &ops, NULL));
    assert(surface_presentation_submit(&p, NULL) == TIKU_PRESENT_ERROR);
    tiku_present_view_t invalid = {.owner = frame, .token = 1, .pixels = pixels,
        .bytes = sizeof pixels, .width = 800, .height = 480, .stride = 3200,
        .format = TIKU_PIXELS_XRGB8888, .damage = {799, 0, 2, 1}};
    assert(surface_presentation_submit(&p, &invalid) == TIKU_PRESENT_ERROR && !p.phase);
    invalid.damage = (tiku_rect_t){0, 0, 800, 480}; invalid.stride = 3196;
    assert(surface_presentation_submit(&p, &invalid) == TIKU_PRESENT_ERROR && !p.phase);
    invalid.stride = 3200; invalid.bytes--;
    assert(surface_presentation_submit(&p, &invalid) == TIKU_PRESENT_ERROR && !p.phase);
    for (unsigned y = 0; y < 480; ++y) for (unsigned x = 0; x < 804; ++x)
        padded[y * 804 + x] = x >= 800 ? 0x00ff0000 : (y & 1 ? 0x000000ff : 0x0000ff00);
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, (tiku_presenter_t){padded_submit, &p}) == TIKU_PRESENT_OK);
    assert(surface_presentation_submit(&p, NULL) == TIKU_PRESENT_BUSY);
    submission_result = TIKU_PRESENT_BUSY;
    convert(&p);
    assert(sequence == 11 && p.ticket == 11 && !tiku_framebuffer_begin(frame, NULL));
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && sequence == 11);
    for (unsigned y = 0; y < 480; ++y) for (unsigned x = 0; x < 800; ++x)
        assert(scanout[1][y * 800 + x] == (y & 1 ? 0x001f : 0x07e0));
    submission_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && submitted == 11);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK);
    sequence = UINT64_MAX;
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, (tiku_presenter_t){padded_submit, &p}) == TIKU_PRESENT_OK);
    tiku_present_result_t result = TIKU_PRESENT_BUSY;
    unsigned before = submits;
    for (unsigned i = 0; i < 1000 && result == TIKU_PRESENT_BUSY; ++i) result = surface_presentation_poll(&p);
    assert(result == TIKU_PRESENT_ERROR && submits == before && sequence == UINT64_MAX);
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

/* A hardware converter: it converts a part at once but reports it running
 * for `runs` polls; it may be in use for `hw_wait` calls, refuse, or fail
 * after writing garbage. */
static unsigned hw_calls, hw_runs, hw_left, hw_refuse, hw_fail, hw_polls, hw_wait;
static tiku_rect_t hw_parts[4];

static int hw_convert(void *context, unsigned back, const tiku_present_view_t *v, tiku_rect_t r)
{
    (void)context;
    if (watched) assert(back != watched->front && !(watched->flying && back == watched->flight));
    if (hw_calls < 4) hw_parts[hw_calls] = r;
    hw_calls++;
    if (hw_refuse) return -1;
    if (hw_wait) { hw_wait--; return 1; }
    for (int y = r.y; y < r.y + r.h; ++y) for (int x = r.x; x < r.x + r.w; ++x) {
        uint32_t c = ((const uint32_t *)((const unsigned char *)v->pixels + y * v->stride))[x];
        scanout[back][y * 800 + x] = hw_fail ? 0xbeef : (uint16_t)(((c >> 8) & 0xf800u) |
            ((c >> 5) & 0x07e0u) | ((c >> 3) & 0x001fu));
    }
    hw_left = hw_runs;
    return 0;
}

static int hw_poll(void *context)
{
    (void)context;
    hw_polls++;
    if (hw_left) { hw_left--; return 1; }
    return hw_fail ? -1 : 0;
}

static const surface_scanout_ops_t hardware_ops = {.submit = submit, .poll = poll, .convert = hw_convert,
    .convert_poll = hw_poll};

/** @brief One frame of @p r over a full first frame, through the hardware
 *  converter: the polls until the transport is given it. */
static unsigned hw_frame(surface_presentation_t *p, tiku_framebuffer_t *frame,
                         tiku_presenter_t presenter, tiku_rect_t r, uint32_t in, uint16_t out)
{
    unsigned polls;

    assert(tiku_framebuffer_begin(frame, &r));
    color(r, in, out);
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    polls = convert(p);
    assert(!memcmp(scanout[target], expected, sizeof expected));
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(p) == TIKU_PRESENT_OK);
    completion_result = TIKU_PRESENT_BUSY;
    return polls;
}

/** @brief Parts go to the hardware converter one at a time; a refusal or a
 *  failure leaves the frame to the CPU, which converts it whole. */
static void hardware(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    tiku_presenter_t presenter;
    surface_presentation_t p;
    unsigned polls;

    sequence = 0; submits = 0;
    submission_result = TIKU_PRESENT_OK; completion_result = TIKU_PRESENT_BUSY;
    for (unsigned i = 0; i < 800 * 480; ++i) { pixels[i] = 0x00ffffff; expected[i] = 0xffff; }
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 64, &sequence, &hardware_ops, NULL));
    presenter = (tiku_presenter_t){surface_presentation_submit, &p};
    /* The first frame is the whole screen, in one part. */
    hw_runs = 3;
    polls = hw_frame(&p, frame, presenter, (tiku_rect_t){0, 0, 800, 480}, 0x00ffffff, 0xffff);
    assert(hw_calls == 1 && hw_parts[0].w == 800 && hw_parts[0].h == 480 && polls <= 6);
    hw_frame(&p, frame, presenter, (tiku_rect_t){0, 0, 800, 480}, 0x00ffffff, 0xffff);
    /* Two far-apart parts: two jobs, each started at its own corner. */
    hw_calls = 0;
    polls = hw_frame(&p, frame, presenter, (tiku_rect_t){3, 7, 5, 3}, 0x00ff0000, 0xf800);
    assert(hw_calls == 1);
    hw_calls = 0;
    color((tiku_rect_t){3, 7, 5, 3}, 0x00ff0000, 0xf800);
    polls = hw_frame(&p, frame, presenter, (tiku_rect_t){780, 450, 19, 29}, 0x0000ff00, 0x07e0);
    assert(hw_calls == 2 && hw_parts[0].x == 3 && hw_parts[0].y == 7 &&
           hw_parts[1].x == 780 && hw_parts[1].y == 450 && polls <= 10);
    /* Refused: the CPU converts the frame's two parts, 64 pixels a poll. */
    hw_frame(&p, frame, presenter, (tiku_rect_t){0, 0, 64, 10}, 0x000000ff, 0x001f);
    hw_refuse = 1;
    hw_calls = 0;
    polls = hw_frame(&p, frame, presenter, (tiku_rect_t){200, 300, 64, 10}, 0x00ffff00, 0xffe0);
    assert(hw_calls == 1 && polls >= 20);
    hw_refuse = 0;
    /* Failed after writing garbage: the CPU converts the part again. */
    hw_fail = 1;
    hw_calls = 0;
    polls = hw_frame(&p, frame, presenter, (tiku_rect_t){100, 100, 64, 10}, 0x00ff00ff, 0xf81f);
    assert(hw_calls == 1 && polls >= 10);
    hw_fail = 0;
    /* In use for three calls: the part asks again and the hardware converts
     * both parts of the frame; the CPU would need 40 polls for the second. */
    hw_runs = 0;
    hw_wait = 3;
    hw_calls = 0;
    polls = hw_frame(&p, frame, presenter, (tiku_rect_t){400, 200, 64, 40}, 0x0000ffff, 0x07ff);
    assert(hw_calls == 5 && !p.cpu && !hw_wait && polls <= 8);
    /* Closed while a job runs: it is waited for first. */
    hw_runs = 5;
    assert(tiku_framebuffer_begin(frame, &(tiku_rect_t){0, 0, 8, 8}));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && p.hw);
    hw_polls = 0;
    assert(surface_presentation_closed(&p));
    assert(!p.hw && hw_polls >= 5);
    assert(p.failed && tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_abandon(frame));
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

/** @brief An early lease ends with conversion: the owner draws again while
 *  the transport waits, and the next frame is refused until the panel has
 *  this one. */
static void early_lease(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    sequence = 0; submits = 0;
    submission_result = TIKU_PRESENT_OK; completion_result = TIKU_PRESENT_BUSY;
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 4096, &sequence, &ops, NULL));
    p.early = 1;
    tiku_presenter_t presenter = {surface_presentation_submit, &p};
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    /* Held while the source is read. */
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && !tiku_framebuffer_begin(frame, NULL));
    convert(&p);
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && p.front == 0);
    assert(tiku_framebuffer_result(frame) == TIKU_PRESENT_OK);
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_BUSY);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && p.front == 1 && !p.phase);
    completion_result = TIKU_PRESENT_BUSY;
    /* The panel has the frame: the next one is taken. */
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    convert(&p);
    /* A transport failure after the lease ended fails the presentation. */
    completion_result = TIKU_PRESENT_ERROR;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_ERROR && p.failed && p.front == 1);
    assert(tiku_framebuffer_result(frame) == TIKU_PRESENT_OK);
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_ERROR);
    (void)tiku_framebuffer_abandon(frame);
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

/** @brief Whether buffer @p b holds `expected`. */
static int whole(unsigned b) { return !memcmp(scanout[b], expected, sizeof expected); }

static uint16_t kept[3][800 * 480];

/** @brief With a third buffer a frame ends when the panel has its buffer; the
 *  next is converted into the buffer neither shown nor on its way and is
 *  held back until the panel has switched. */
static void three(void)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    tiku_presenter_t presenter = {surface_presentation_submit, &p};
    const uint32_t input[] = {0, 0x00ffffff, 0x00ff0000, 0x0000ff00, 0x000000ff, 0x00ff00ff, 0xaaffff00};
    const uint16_t output[] = {0, 0xffff, 0xf800, 0x07e0, 0x001f, 0xf81f, 0xffe0};
    const tiku_rect_t rectangles[] = {{0, 0, 1, 1}, {3, 7, 5, 3}, {780, 450, 19, 29}, {90, 30, 4, 6},
        {0, 479, 800, 1}, {799, 0, 1, 480}, {100, 100, 300, 200}, {10, 400, 60, 60}, {500, 20, 200, 100}};
    tiku_rect_t r = {40, 50, 30, 20};
    unsigned first, second, before;

    sequence = 0; submits = 0; amends = 0; queued_now = 0; watched = NULL;
    submission_result = TIKU_PRESENT_OK; completion_result = TIKU_PRESENT_BUSY;
    for (unsigned i = 0; i < 800 * 480; ++i) {
        pixels[i] = 0x00ffffff; expected[i] = 0xffff;
        scanout[0][i] = scanout[1][i] = scanout[2][i] = 0xdead;
    }
    /* A third buffer needs the queued operation and its own aligned memory, once. */
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 4096, &sequence, &marking, NULL));
    assert(!surface_presentation_third(&p, scanout[2], sizeof scanout[2]));
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 4096, &sequence, &triple, NULL));
    assert(!surface_presentation_third(&p, scanout[1], sizeof scanout[1]));
    assert(!surface_presentation_third(&p, scanout[2] + 1, sizeof scanout[2] - 2));
    assert(!surface_presentation_third(&p, scanout[2], sizeof scanout[2] - 1));
    assert(surface_presentation_third(&p, scanout[2], sizeof scanout[2]) && p.count == 3);
    assert(!surface_presentation_third(&p, scanout[2], sizeof scanout[2]));
    p.early = 1;
    watched = &p;

    /* The first frame is in work until the panel has its buffer, not until it shows it. */
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    convert(&p);
    first = target;
    assert(first != 0 && whole(first) && p.flying && p.flight == first && p.front == 0);
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
    queued_now = 1;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && !p.phase && p.flying && p.front == 0);
    queued_now = 0;

    /* The second is converted while the first is on its way, into the buffer
     * that is neither shown nor on its way, and waits for the panel. */
    assert(tiku_framebuffer_begin(frame, &r));
    color(r, 0x00ff0000, 0xf800);
    memcpy(kept, scanout, sizeof kept);
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    before = submits;
    for (unsigned i = 0; i < 400; ++i) assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
    second = 3u - first;
    assert(submits == before && p.back == second && whole(second));
    assert(!memcmp(scanout[0], kept[0], sizeof kept[0]) && !memcmp(scanout[first], kept[first], sizeof kept[0]));
    assert(tiku_framebuffer_result(frame) == TIKU_PRESENT_OK);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && p.front == first && !p.flying && submits == before);
    completion_result = TIKU_PRESENT_BUSY;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && submits == before + 1 && target == second &&
           p.flying && p.flight == second);
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
    queued_now = 1;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && !p.phase);
    queued_now = 0;

    /* Frames whose predecessor lands before them, while they are converted
     * and after: each buffer submitted is complete, and the others are left
     * as they were. */
    for (unsigned f = 0; f < sizeof rectangles / sizeof rectangles[0]; ++f) {
        unsigned when = f % 3u, front, flight;

        r = rectangles[f];
        if (when == 0) {
            completion_result = TIKU_PRESENT_OK;
            assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && !p.flying);
            completion_result = TIKU_PRESENT_BUSY;
        }
        assert(tiku_framebuffer_begin(frame, &r));
        color(r, input[f % 6u + 1u], output[f % 6u + 1u]);
        memcpy(kept, scanout, sizeof kept);
        front = p.front; flight = p.flying ? p.flight : 3u;
        before = submits;
        assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
        if (when == 1) {
            assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
            completion_result = TIKU_PRESENT_OK;
            assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && !p.flying && p.front == flight);
            completion_result = TIKU_PRESENT_BUSY;
        } else if (when == 2) {
            while (p.phase == 1) assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
            assert(p.phase == 3 && submits == before);
            completion_result = TIKU_PRESENT_OK;
            assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && !p.flying && p.front == flight);
            completion_result = TIKU_PRESENT_BUSY;
        }
        convert(&p);
        assert(target != front && target != flight && whole(target));
        for (unsigned b = 0; b < 3; ++b)
            if (b != target) assert(!memcmp(scanout[b], kept[b], sizeof kept[b]));
        queued_now = 1;
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && p.flying);
        queued_now = 0;
    }

    /* A mark set while a buffer is on its way waits for the panel's switch
     * and shows on the buffer it switched to. */
    before = amends;
    surface_presentation_mark(&p, 1, 700, 300);
    assert(amends == before && p.flying);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && !p.flying);
    completion_result = TIKU_PRESENT_BUSY;
    assert(amends == before + 1 && amended_buffer == p.front && scanout[p.front][300 * 800 + 700] == 0x9578);
    /* The next frame carries it; lifted while that one is on its way, it
     * goes when the panel has switched. */
    r = (tiku_rect_t){0, 0, 1, 1};
    assert(tiku_framebuffer_begin(frame, &r));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    convert(&p);
    assert(scanout[target][300 * 800 + 700] == 0x9578);
    queued_now = 1;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK);
    queued_now = 0;
    before = amends;
    surface_presentation_mark(&p, 0, 0, 0);
    assert(amends == before && scanout[target][300 * 800 + 700] == 0x9578);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && p.front == target);
    completion_result = TIKU_PRESENT_BUSY;
    assert(amends == before + 1 && whole(p.front));

    /* A mark set while a buffer is on its way shows when the panel switches
     * to it under the next frame's conversion, before that frame goes out. */
    assert(tiku_framebuffer_begin(frame, &r));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    convert(&p);
    queued_now = 1;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && p.flying);
    queued_now = 0;
    before = amends;
    surface_presentation_mark(&p, 1, 700, 300);
    assert(tiku_framebuffer_begin(frame, NULL));
    assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && p.phase == 1 && amends == before);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY && p.phase == 1 && !p.flying);
    completion_result = TIKU_PRESENT_BUSY;
    assert(amends == before + 1 && amended_buffer == p.front && scanout[p.front][300 * 800 + 700] == 0x9578);
    convert(&p);
    completion_result = TIKU_PRESENT_OK;
    assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && !p.flying);
    completion_result = TIKU_PRESENT_BUSY;
    surface_presentation_mark(&p, 0, 0, 0);
    assert(whole(p.front));

    /* The transport retiring a buffer on its way fails the presentation:
     * with no frame in work, and under a frame being converted. */
    for (unsigned mode = 0; mode < 2; ++mode) {
        assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
            0, 4096, &sequence, &triple, NULL));
        assert(surface_presentation_third(&p, scanout[2], sizeof scanout[2]));
        assert(tiku_framebuffer_begin(frame, NULL));
        assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
        convert(&p);
        queued_now = 1;
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && p.flying);
        queued_now = 0;
        if (mode) {
            assert(tiku_framebuffer_begin(frame, NULL));
            assert(tiku_framebuffer_present(frame, presenter) == TIKU_PRESENT_OK);
            assert(surface_presentation_poll(&p) == TIKU_PRESENT_BUSY);
        }
        completion_result = TIKU_PRESENT_ERROR;
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_ERROR && p.failed && !p.phase);
        completion_result = TIKU_PRESENT_BUSY;
        assert(surface_presentation_closed(&p));
        assert(tiku_framebuffer_begin(frame, NULL));
        assert(tiku_framebuffer_abandon(frame));
    }
    watched = NULL;
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

static _Alignas(64) uint16_t film[2][64 * 40];
static unsigned hw_pictures, hw_copies;

/** @brief The hardware scales the plane's picture into a buffer, by the rule of hw_convert(). */
static int hw_picture(void *context, unsigned back, const surface_plane_t *plane)
{
    (void)context;
    assert(back != watched->front && !(watched->flying && back == watched->flight));
    if (hw_refuse) return -1;
    hw_pictures++;
    for (int y = 0; y < plane->at.h; ++y) for (int x = 0; x < plane->at.w; ++x)
        scanout[back][(plane->at.y + y) * 800 + plane->at.x + x] = hw_fail ? 0xbeef :
            plane->pixels[(unsigned)y * 16u / plane->scale * plane->stride + (unsigned)x * 16u / plane->scale];
    hw_left = hw_runs;
    return 0;
}

/** @brief The hardware copies a rectangle from the buffer submitted last. */
static int hw_copy(void *context, unsigned back, unsigned from, tiku_rect_t r)
{
    (void)context;
    assert(back != watched->front && !(watched->flying && back == watched->flight) && from == watched->newest);
    if (hw_refuse) return -1;
    hw_copies++;
    for (int y = r.y; y < r.y + r.h; ++y) for (int x = r.x; x < r.x + r.w; ++x)
        scanout[back][y * 800 + x] = hw_fail ? 0xbeef : scanout[from][y * 800 + x];
    hw_left = hw_runs;
    return 0;
}

static const surface_scanout_ops_t engine = {.submit = submit, .poll = poll, .amend = amend,
    .convert = hw_convert, .convert_poll = hw_poll, .queued = queued, .picture = hw_picture, .copy = hw_copy};

static int inside(tiku_rect_t r, int x, int y)
{ return r.w > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/** @brief Buffer @p b holds the frame in `pixels`, and inside @p plane its
 *  picture at twice its size wherever nothing but the key lies above it. */
static void holds(unsigned b, const surface_plane_t *plane)
{
    for (int y = 0; y < 480; ++y) for (int x = 0; x < 800; ++x) {
        uint32_t c = pixels[y * 800 + x];
        uint16_t want = (uint16_t)(((c >> 8) & 0xf800u) | ((c >> 5) & 0x07e0u) | ((c >> 3) & 0x001fu));

        if (plane && inside(plane->at, x, y) &&
            (!inside(plane->over, x, y) || (c & 0xffffffu) == SURFACE_PLANE_KEY))
            want = plane->pixels[(y - plane->at.y) / 2 * (int)plane->stride + (x - plane->at.x) / 2];
        assert(scanout[b][y * 800 + x] == want);
    }
}

/** @brief Take the frame in work to its end: through the panel's switch, or
 *  with `piped` as far as the panel having its buffer, the buffer before it
 *  landing when the frame waits for that. */
static void out(surface_presentation_t *p)
{
    unsigned before = submits;

    for (unsigned i = 0; i < 4000 && submits == before; ++i) {
        completion_result = p->phase == 3 ? TIKU_PRESENT_OK : TIKU_PRESENT_BUSY;
        assert(surface_presentation_poll(p) == TIKU_PRESENT_BUSY);
    }
    assert(submits == before + 1);
    completion_result = piped ? TIKU_PRESENT_BUSY : TIKU_PRESENT_OK;
    queued_now = piped;
    assert(surface_presentation_poll(p) == TIKU_PRESENT_OK && p->flying == (unsigned)piped);
    completion_result = TIKU_PRESENT_BUSY;
    queued_now = 0;
}

/** @brief Present damage @p r of the frame in `pixels`; the buffer it goes
 *  out in holds the frame and @p plane. */
static void framed(surface_presentation_t *p, tiku_framebuffer_t *frame, tiku_rect_t r,
                   const surface_plane_t *plane)
{
    assert(tiku_framebuffer_begin(frame, &r));
    assert(tiku_framebuffer_present(frame, (tiku_presenter_t){surface_presentation_submit, p}) == TIKU_PRESENT_OK);
    assert(!surface_presentation_plane(p, plane));      /* not while a frame is in work */
    out(p);
    holds(target, plane);
}

/** @brief Bring a buffer to @p plane without a frame. */
static void refreshed(surface_presentation_t *p, const surface_plane_t *plane)
{
    assert(surface_presentation_plane(p, plane) && surface_presentation_stale(p));
    assert(surface_presentation_refresh(p) == TIKU_PRESENT_OK && !p->source.owner);
    assert(surface_presentation_refresh(p) == TIKU_PRESENT_BUSY);
    out(p);
    holds(target, plane);
    assert(!surface_presentation_stale(p) && surface_presentation_refresh(p) == TIKU_PRESENT_ERROR && !p->phase);
}

/** @brief A plane's picture in place of the frame's key pixels: brought by a
 *  frame and by itself, under pixels drawn above it, moved and taken away,
 *  over @p buffers buffers with the operations @p with. */
static void planes(unsigned buffers, int pipe, const surface_scanout_ops_t *with)
{
    surface_host_t host;
    surface_config_t config = surface_host_config(&host);
    tiku_framebuffer_t *frame = tiku_framebuffer_borrow(config.allocator, pixels, sizeof pixels, 800, 480);
    surface_presentation_t p;
    surface_plane_t plane = {.pixels = film[0], .stride = 64, .w = 60, .h = 40, .scale = 32, .serial = 1,
                             .at = {200, 100, 120, 80}}, bad;
    const tiku_rect_t all = {0, 0, 800, 480}, was = plane.at, strip = {100, 300, 50, 20},
        box = {235, 125, 20, 10}, above = {230, 120, 30, 20};
    const uint32_t key = 0xff000000u | SURFACE_PLANE_KEY;
    unsigned before;

    sequence = 0; submits = 0; amends = 0; queued_now = 0; piped = pipe;
    hw_pictures = hw_copies = hw_calls = hw_left = hw_wait = 0; hw_runs = 2;
    submission_result = TIKU_PRESENT_OK; completion_result = TIKU_PRESENT_BUSY;
    for (unsigned i = 0; i < 64 * 40; ++i) {
        film[0][i] = (uint16_t)(0x4000u + i); film[1][i] = (uint16_t)(0x8000u + i);
    }
    for (unsigned i = 0; i < 800 * 480; ++i) {
        pixels[i] = 0x00ffffff; scanout[0][i] = scanout[1][i] = scanout[2][i] = 0xdead;
    }
    assert(surface_presentation_init(&p, scanout[0], sizeof scanout[0], scanout[1], sizeof scanout[1],
        0, 4096, &sequence, with, NULL));
    if (buffers == 3) assert(surface_presentation_third(&p, scanout[2], sizeof scanout[2]));
    watched = &p;

    /* A plane that does not fit its size, the screen or the buffers is refused. */
    bad = plane; bad.pixels = (const uint16_t *)(const void *)((const char *)film[0] + 1);
    assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.stride = 59; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.scale = 0; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.scale = 0x1000; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.at.w = 119; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.at.x = 700; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.at.y = -1; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.over = (tiku_rect_t){190, 100, 20, 20}; assert(!surface_presentation_plane(&p, &bad));
    bad = plane; bad.pixels = scanout[1]; assert(!surface_presentation_plane(&p, &bad));
    assert(!p.plane.pixels && !p.plane_seq);

    /* Before a frame went out no buffer can take a picture by itself. */
    assert(surface_presentation_plane(&p, &plane) && !surface_presentation_stale(&p) &&
           surface_presentation_refresh(&p) == TIKU_PRESENT_ERROR);
    assert(surface_presentation_plane(&p, NULL) && !p.plane.pixels);
    framed(&p, frame, all, NULL);

    /* The frame leaves the key where the picture goes. */
    color(plane.at, key, 0);
    assert(surface_presentation_plane(&p, &plane) && surface_presentation_stale(&p));
    framed(&p, frame, plane.at, &plane);
    /* The frame's pixels under the picture are not converted. */
    assert(!surface_presentation_stale(&p) && p.convert_px == 800 * 480);
    assert(scanout[target][100 * 800 + 200] == 0x4000 && scanout[target][101 * 800 + 201] == 0x4000 &&
           scanout[target][102 * 800 + 202] == 0x4000 + 64 + 1 &&
           scanout[target][179 * 800 + 319] == 0x4000 + 39 * 64 + 59);

    /* Another picture goes out without a frame.  A buffer that lacks no
     * more than the picture has nothing else done to it. */
    plane.pixels = film[1]; plane.serial = 2;
    refreshed(&p, &plane);
    if (!piped) assert(p.convert_px == 120 * 80);
    plane.pixels = film[0]; plane.serial = 3;
    refreshed(&p, &plane);

    /* A picture by itself goes into a buffer that lacks a rectangle of an
     * earlier frame: it comes from the buffer submitted last, without the
     * mark that one carries. */
    surface_presentation_mark(&p, 1, 110, 310);
    color(strip, 0x00ff0000, 0);
    assert(tiku_framebuffer_begin(frame, &(tiku_rect_t){100, 300, 50, 20}));
    assert(tiku_framebuffer_present(frame, (tiku_presenter_t){surface_presentation_submit, &p}) == TIKU_PRESENT_OK);
    out(&p);
    assert(scanout[target][310 * 800 + 110] != 0xf800);
    plane.pixels = film[1]; plane.serial = 4;
    assert(surface_presentation_plane(&p, &plane) && surface_presentation_refresh(&p) == TIKU_PRESENT_OK);
    /* While that buffer is read its mark stays where it is; a move follows later. */
    before = amends;
    surface_presentation_mark(&p, 1, 120, 305);
    assert(amends == before);
    out(&p);
    assert(scanout[target][310 * 800 + 110] != 0xf800);
    surface_presentation_mark(&p, 0, 0, 0);
    if (p.flying) {
        completion_result = TIKU_PRESENT_OK;
        assert(surface_presentation_poll(&p) == TIKU_PRESENT_OK && !p.flying);
        completion_result = TIKU_PRESENT_BUSY;
    }
    assert(p.front == target);
    holds(p.front, &plane);

    /* Pixels drawn above the picture show; the key around them does not. */
    color(box, 0x000000ff, 0);
    plane.over = above;
    assert(surface_presentation_plane(&p, &plane));
    framed(&p, frame, above, &plane);
    assert(scanout[target][130 * 800 + 240] == 0x001f && scanout[target][121 * 800 + 231] != 0x001f);
    /* They change and shrink inside the same bounds: each buffer follows. */
    color(box, 0x00ffff00, 0);
    color((tiku_rect_t){235, 125, 8, 10}, key, 0);
    for (unsigned i = 0; i < 3; ++i) framed(&p, frame, above, &plane);
    /* With pixels above it another picture needs a frame. */
    plane.pixels = film[0]; plane.serial = 5;
    assert(surface_presentation_plane(&p, &plane) && surface_presentation_stale(&p) &&
           surface_presentation_refresh(&p) == TIKU_PRESENT_ERROR && !p.phase);
    framed(&p, frame, plane.at, &plane);
    framed(&p, frame, (tiku_rect_t){0, 0, 1, 1}, &plane);
    /* They go: the picture shows there again, and by itself after that. */
    color(box, key, 0);
    plane.over = (tiku_rect_t){0};
    assert(surface_presentation_plane(&p, &plane));
    framed(&p, frame, above, &plane);
    plane.pixels = film[1]; plane.serial = 6;
    refreshed(&p, &plane);
    refreshed(&p, &(surface_plane_t){.pixels = film[0], .stride = 64, .w = 60, .h = 40, .scale = 32,
                                     .serial = 7, .at = was});
    plane.pixels = film[0]; plane.serial = 7;

    /* Moved: the frame's pixels come back where it was, in every buffer,
     * though the frames that follow do not name that rectangle. */
    color(was, 0x0000ff00, 0);
    plane.at = (tiku_rect_t){300, 200, 120, 80};
    color(plane.at, key, 0);
    assert(surface_presentation_plane(&p, &plane));
    assert(surface_presentation_refresh(&p) == TIKU_PRESENT_ERROR && !p.phase);
    framed(&p, frame, plane.at, &plane);
    for (unsigned i = 0; i < 3; ++i) framed(&p, frame, (tiku_rect_t){0, 0, 1, 1}, &plane);
    plane.pixels = film[1]; plane.serial = 8;
    refreshed(&p, &plane);

    /* Taken away: the same. */
    color(plane.at, 0x00ff00ff, 0);
    assert(surface_presentation_plane(&p, NULL) && !surface_presentation_stale(&p) &&
           surface_presentation_refresh(&p) == TIKU_PRESENT_ERROR);
    for (unsigned i = 0; i < 4; ++i) framed(&p, frame, (tiku_rect_t){0, 0, 1, 1}, NULL);

    /* A picture at another size: three pixels for two. */
    plane = (surface_plane_t){.pixels = film[0], .stride = 64, .w = 60, .h = 40, .scale = 24, .serial = 9,
                              .at = {10, 10, 90, 60}};
    color(plane.at, key, 0);
    assert(surface_presentation_plane(&p, &plane));
    assert(tiku_framebuffer_begin(frame, &(tiku_rect_t){10, 10, 90, 60}));
    assert(tiku_framebuffer_present(frame, (tiku_presenter_t){surface_presentation_submit, &p}) == TIKU_PRESENT_OK);
    out(&p);
    assert(scanout[target][10 * 800 + 10] == 0x4000 && scanout[target][10 * 800 + 11] == 0x4000 &&
           scanout[target][10 * 800 + 12] == 0x4001 && scanout[target][10 * 800 + 13] == 0x4002 &&
           scanout[target][12 * 800 + 10] == 0x4000 + 64 && scanout[target][69 * 800 + 99] == 0x4000 + 39 * 64 + 59 &&
           scanout[target][70 * 800 + 100] == 0xffff && scanout[target][9 * 800 + 9] == 0xffff);

    if (with->picture && !hw_refuse) assert(hw_pictures && hw_copies);
    else assert(!hw_pictures && !hw_copies);
    assert(surface_presentation_closed(&p));
    watched = NULL; piped = 0;
    assert(tiku_framebuffer_destroy(&frame) && !host.memory.live);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    frames(); refusals_and_errors(); layouts_and_retries(); marks(); hardware(); early_lease();
    three();
    hw_refuse = hw_fail = 0;
    planes(2, 0, &triple); planes(3, 0, &triple); planes(3, 1, &triple);
    planes(2, 0, &engine); planes(3, 1, &engine);
    hw_refuse = 1; planes(3, 1, &engine); hw_refuse = 0;
    hw_fail = 1; planes(3, 1, &engine); hw_fail = 0;
    puts("Presentation: bounded conversion, colors, buffer age, separate parts, source leases, early leases, faults, touch marks, the hardware converter, a third buffer and a plane's picture passed");
    return 0;
}
