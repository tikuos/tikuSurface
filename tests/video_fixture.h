/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_fixture.h - Made-up videos for the player's tests
 *
 * A file here is one line of text: frames, frames between key pictures,
 * milliseconds a frame, width, height and codec. Its decoder paints frame n
 * in luma n % 200 and refuses a frame whose predecessor it has not seen.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TESTS_VIDEO_FIXTURE_H
#define TESTS_VIDEO_FIXTURE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/video_decoder.h"
#include "../desktop/video_player.h"
#include "tiku_work.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* THE FILE AND ITS DECODER                                                  */
/*---------------------------------------------------------------------------*/

#define FRAME_OFFSET 64u        /* frame n's bytes: its number, 4 of them */

static unsigned fix_decoded, fix_failed, fix_open, fix_bad_from = ~0u;
static void (*fix_during)(void);     /* called inside each decode */

int surface_video_open(surface_video_file_t *f, const surface_video_source_t *source, char *why,
                       size_t why_bytes)
{
    char head[FRAME_OFFSET + 1] = {0};
    unsigned frames, key, each, w, h, codec;

    memset(f, 0, sizeof *f);
    f->source = *source;
    if (source->size < FRAME_OFFSET || source->read(source->ctx, 0, head, FRAME_OFFSET) != 0 ||
        sscanf(head, "%u %u %u %u %u %u", &frames, &key, &each, &w, &h, &codec) != 6) {
        snprintf(why, why_bytes, "This is no video.");
        return -1;
    }
    f->frames = frames;
    f->run_step = key;
    f->timescale = 1000;
    f->mark_step = each;
    f->duration = (uint64_t)frames * each;
    f->width = f->coded_w = w;
    f->height = f->coded_h = h;
    f->codec = (int)codec;
    return 0;
}

int surface_video_frame(surface_video_file_t *f, uint32_t n, surface_video_frame_t *out)
{
    if (n >= f->frames) return -1;
    *out = (surface_video_frame_t){.offset = FRAME_OFFSET + 4u * (uint64_t)n, .bytes = 4,
        .time = (uint64_t)n * f->mark_step, .duration = f->mark_step, .key = n % f->run_step == 0};
    return out->offset + out->bytes > f->source.size ? -1 : 0;
}

uint32_t surface_video_frame_at(surface_video_file_t *f, uint64_t time)
{
    uint64_t n = time / f->mark_step;

    return n < f->frames ? (uint32_t)n : f->frames - 1u;
}

uint32_t surface_video_key_before(surface_video_file_t *f, uint32_t n)
{
    return f->codec == SURFACE_VIDEO_JPEG ? n : n - n % f->run_step;
}

int surface_video_start_codes(const surface_video_file_t *f, uint8_t *frame, uint32_t bytes)
{ (void)f; (void)frame; (void)bytes; return 0; }

static unsigned fix_unwanted, fix_in_place; /* frames decoded for others, into the room */
static int fix_apart;           /* keep pictures in the decoder's own memory */
static int fix_gaps;            /* every fourth frame gives no picture */
static int fix_taken;           /* picture memory not given back */

void *surface_video_take(size_t bytes)
{
    __atomic_fetch_add(&fix_taken, 1, __ATOMIC_RELAXED);
    return aligned_alloc(64, (bytes + 63u) & ~(size_t)63u);
}

void surface_video_give(void *memory)
{
    if (memory) __atomic_fetch_sub(&fix_taken, 1, __ATOMIC_RELAXED);
    free(memory);
}

typedef struct { uint32_t last, key, jpeg; uint16_t *px; uint32_t w, h, late, stride; uint16_t *room;
                 surface_video_done_t done; void *context; } fix_decoder_t;

static int fix_decoder_open(void **state, const surface_video_file_t *f, surface_video_done_t done,
                            void *context, char *why, size_t why_bytes)
{
    fix_decoder_t *d = calloc(1, sizeof *d);

    (void)why; (void)why_bytes;
    d->last = ~0u - 1u;
    d->key = f->run_step;
    d->done = done;
    d->context = context;
    d->jpeg = f->codec == SURFACE_VIDEO_JPEG;
    d->w = f->width;
    d->h = f->height;
    d->px = malloc((size_t)d->w * d->h * sizeof *d->px);
    *state = d;
    __atomic_fetch_add(&fix_open, 1, __ATOMIC_RELAXED);
    return 0;
}

/** @brief Write the picture decode() left for later. */
static void fix_finish(void *state)
{
    fix_decoder_t *d = state;

    if (!d->room) return;
    for (uint32_t y = 0; y < d->h; y++)
        for (uint32_t x = 0; x < d->stride; x++)
            d->room[y * d->stride + x] = x < d->w ? (uint16_t)d->late : 0xDEADu;
    d->room = NULL;
    d->done(d->context);
}

static int fix_decode(void *state, uint8_t *frame, uint32_t frame_bytes, uint16_t *room,
                      size_t bytes, surface_video_picture_t *out)
{
    fix_decoder_t *d = state;
    uint32_t n, stride = d->w;
    uint16_t *px = d->px;

    assert(frame_bytes == 4);
    fix_finish(d);
    memcpy(&n, frame, 4);
    if (fix_during) fix_during();
    if (n >= fix_bad_from) {
        fix_failed++;
        return -1;
    }
    assert(d->jpeg || n % d->key == 0 || n == d->last + 1u);
    d->last = n;
    __atomic_fetch_add(&fix_decoded, 1, __ATOMIC_RELAXED);
    if (fix_gaps && n % 4u == 1u) return 1;
    if (!out) {
        assert(!room);
        fix_unwanted++;
        return 0;
    }
    /* In place the rows are blocks of 16 apart, the columns past the shown
     * ones holding another value. */
    if (room && !fix_apart) {
        px = room;
        stride = (d->w + 15u) & ~15u;
        assert((size_t)stride * d->h * sizeof *px <= bytes);
        fix_in_place++;
        if (!d->jpeg) {         /* until then the room holds what is no picture */
            memset(room, 0xEE, bytes);
            d->room = room;
            d->stride = stride;
            d->late = n;
        }
    }
    if (!d->room)
        for (uint32_t y = 0; y < d->h; y++)
            for (uint32_t x = 0; x < stride; x++) px[y * stride + x] = x < d->w ? (uint16_t)n : 0xDEADu;
    *out = (surface_video_picture_t){.rgb = px, .rgb_stride = stride, .width = d->w, .height = d->h};
    if (!d->room) return 0;
    if (n % 3 == 0) fix_finish(d);      /* complete before this returns */
    return 2;
}

static void fix_decoder_close(void *state)
{
    fix_decoder_t *d = state;

    free(d->px);
    free(d);
    __atomic_fetch_sub(&fix_open, 1, __ATOMIC_RELAXED);
}

const surface_video_decoder_t *surface_video_decoder(int codec)
{
    static const surface_video_decoder_t it = {fix_decoder_open, fix_decode, fix_finish, fix_decoder_close},
                                         at_once = {fix_decoder_open, fix_decode, NULL, fix_decoder_close};

    return codec == SURFACE_VIDEO_H264 ? &it : codec == SURFACE_VIDEO_JPEG ? &at_once : NULL;
}

/** @brief Write a made-up video to @p path. */
static void fix_video(const char *path, unsigned frames, unsigned key, unsigned each, unsigned w,
                      unsigned h, int codec)
{
    char head[FRAME_OFFSET] = {0};
    FILE *f = fopen(path, "wb");

    assert(f);
    snprintf(head, sizeof head, "%u %u %u %u %u %d", frames, key, each, w, h, codec);
    assert(fwrite(head, 1, sizeof head, f) == sizeof head);
    for (uint32_t n = 0; n < frames; n++) assert(fwrite(&n, 1, 4, f) == 4);
    assert(fclose(f) == 0);
}

#endif
