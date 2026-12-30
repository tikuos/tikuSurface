/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_player.c - Video playback without a window
 *
 * One job at a time reads, decodes and scales pictures into a small ring on
 * a worker thread and ends when the ring is full. The loop takes the picture
 * that is due and posts the next job. Late pictures are passed over.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "video_player.h"
#include "video_decoder.h"
#include "tiku_work.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define SLOTS 4u                /* the picture shown and three ahead */
#define FRAME_MAX (4u << 20)    /* bytes of one frame */
#define JUMP_MS 1000u           /* this late, look for a later key picture */
#define EARLY_MS 8u             /* a turn this long before a picture's time
                                 * shows it: the loop's next turn is later */
#define JUMP_LOOK 8u            /* frames between two looks */
#define BAD_RUN 30u             /* frames in a row that may fail to decode */

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

/** @brief A picture ready to show at @c time, in milliseconds. */
typedef struct {
    uint16_t *px;
    uint32_t stride, time;
} slot_t;

struct surface_video_player {
    /* The worker's while a job runs, the loop's otherwise. */
    char path[512];
    int fd, opened, over, broken;
    int go;                     /* go to frame at go_at before decoding */
    uint32_t go_at;
    int go_exact;
    surface_video_file_t file;
    const surface_video_decoder_t *decoder;
    void *state;
    uint8_t *bytes;
    uint32_t room, next, want, bad_run, looked;
    uint32_t w, h;              /* of the pictures kept, first the most */
    size_t slot_bytes;
    uint32_t asked;             /* pictures asked for, one more than made
                                 * while the decoder completes the last */
    surface_video_picture_t picture;
    char why[128];
    slot_t slot[SLOTS];

    /* Shared, read and written whole through load() and store(). Pictures
     * [taken - 1, made) are in use, the first of them on the screen, and
     * with them every picture from keep on. */
    uint32_t made, taken;       /* the decoder's count, the loop's count */
    uint32_t keep;              /* UINT32_MAX: none but those */
    uint32_t stop, clock;       /* clock: milliseconds, 0 while none runs */
    uint32_t skipped;

    /* The loop's. */
    int running, closing, looping;
    int seek, seek_exact;       /* a seek that waits for the job to end */
    uint32_t seek_at;
    int playing, waiting, ended;    /* waiting: for the first picture */
    int64_t now, since;
    uint32_t base, shown, passed;
    surface_video_status_t info;
};

/*---------------------------------------------------------------------------*/
/* SHARED WORDS                                                              */
/*---------------------------------------------------------------------------*/

static uint32_t load(const uint32_t *word) { return __atomic_load_n(word, __ATOMIC_ACQUIRE); }
static void store(uint32_t *word, uint32_t v) { __atomic_store_n(word, v, __ATOMIC_RELEASE); }

/** @brief The oldest picture in use when the loop has taken @p taken. */
static uint32_t oldest(const surface_video_player_t *p, uint32_t taken)
{
    uint32_t shown = taken ? taken - 1u : 0u, keep = load(&p->keep);

    return keep < shown ? keep : shown;
}

/*---------------------------------------------------------------------------*/
/* THE WORKER                                                                */
/*---------------------------------------------------------------------------*/

static int read_file(void *ctx, uint64_t offset, void *out, uint32_t bytes)
{
    surface_video_player_t *p = ctx;

    for (uint32_t done = 0; done < bytes;) {
        ssize_t got = pread(p->fd, (uint8_t *)out + done, bytes - done, (off_t)(offset + done));

        if (got <= 0) return -1;
        done += (uint32_t)got;
    }
    return 0;
}

static uint32_t to_ms(const surface_video_player_t *p, uint64_t time)
{
    return (uint32_t)(time * 1000u / p->file.timescale);
}

/** @brief Stop for good with the sentence @p why. */
static void fail(surface_video_player_t *p, const char *why)
{
    if (!p->why[0]) snprintf(p->why, sizeof p->why, "%s", why);
    p->broken = 1;
}

/** @brief Give the loop the picture asked for last; surface_video_done_t. */
static void picture_done(void *ctx)
{
    surface_video_player_t *p = ctx;

    p->slot[p->made % SLOTS].stride = p->picture.rgb_stride;
    store(&p->made, p->made + 1u);
}

static void open_file(surface_video_player_t *p)
{
    surface_video_source_t source = {read_file, p, 0};
    struct stat st;

    p->fd = open(p->path, O_RDONLY);
    if (p->fd < 0 || fstat(p->fd, &st) != 0) {
        fail(p, "The file could not be opened.");
        return;
    }
    source.size = (uint64_t)st.st_size;
    if (surface_video_open(&p->file, &source, p->why, sizeof p->why) != 0) {
        fail(p, "The file could not be read.");
        return;
    }
    p->decoder = surface_video_decoder(p->file.codec);
    if (!p->decoder) {
        fail(p, p->file.codec == SURFACE_VIDEO_H264 ? "H.264 video does not play on this board." :
                "JPEG video does not play on this board.");
        return;
    }
    if (p->decoder->open(&p->state, &p->file, picture_done, p, p->why, sizeof p->why) != 0) {
        p->state = NULL;
        fail(p, "The decoder did not start.");
        return;
    }
    /* Never larger than the video, and with room for a decoder's blocks. */
    if (p->file.width <= p->w && p->file.height <= p->h) {
        p->w = p->file.width;
        p->h = p->file.height;
    } else {
        surface_video_fit(p->file.width, p->file.height, &p->w, &p->h);
    }
    p->slot_bytes = (size_t)((p->w + 15u) & ~15u) * ((p->h + 15u) & ~15u) * sizeof(uint16_t);
    p->opened = 1;
}

/** @brief Aim at the picture shown at go_at. Decoding goes on from where it
 *  is when that is on the way there. */
static void go(surface_video_player_t *p)
{
    uint32_t n = surface_video_frame_at(&p->file, (uint64_t)p->go_at * p->file.timescale / 1000u);
    uint32_t key = surface_video_key_before(&p->file, n);

    if (!p->go_exact) n = key;
    if (p->next < key || p->next > n) p->next = key;
    p->want = n;
    p->go = p->over = 0;
    p->bad_run = 0;
    p->looked = p->next;
}

/** @brief When the clock is far ahead, continue from the last key picture
 *  before it. */
static void jump(surface_video_player_t *p, uint32_t clock, uint32_t end)
{
    uint32_t key;

    if (clock < JUMP_MS || end >= clock - JUMP_MS || p->next - p->looked < JUMP_LOOK) return;
    key = surface_video_key_before(&p->file, surface_video_frame_at(&p->file,
        (uint64_t)clock * p->file.timescale / 1000u));
    p->looked = p->next;
    if (key <= p->next) return;
    store(&p->skipped, p->skipped + key - p->next);
    p->next = p->looked = key;
}

/** @brief The ring's next slot with memory for a picture, or NULL. */
static slot_t *next_slot(surface_video_player_t *p)
{
    slot_t *s = &p->slot[p->asked % SLOTS];

    if (!s->px && !(s->px = surface_video_take(p->slot_bytes)))
        fail(p, "There is not enough memory for the pictures.");
    return s->px ? s : NULL;
}

/** @brief Read frame @p f, start codes in place. @return 0, or -1. */
static int fetch(surface_video_player_t *p, const surface_video_frame_t *f)
{
    if (f->bytes > FRAME_MAX) return -1;
    if (f->bytes > p->room) {
        uint32_t room = (f->bytes + f->bytes / 4u + 63u) & ~63u;

        free(p->bytes);
        p->bytes = aligned_alloc(64, room);
        p->room = p->bytes ? room : 0;
        if (!p->bytes) return -1;
    }
    return read_file(p, f->offset, p->bytes, f->bytes) != 0 ? -1 :
           surface_video_start_codes(&p->file, p->bytes, f->bytes);
}

/** @brief Take one frame: into the ring, or passed over. */
static void step(surface_video_player_t *p)
{
    uint32_t clock = load(&p->clock), n, time, end;
    surface_video_frame_t f;
    slot_t *s = NULL;
    int late, rc, whole = p->w == p->file.width && p->h == p->file.height;

    if (surface_video_frame(&p->file, p->next, &f) != 0) {
        fail(p, "The file is damaged.");
        return;
    }
    end = to_ms(p, f.time + f.duration);
    if (clock) {
        n = p->next;
        jump(p, clock, end);
        if (p->next != n) return;
    }
    n = p->next++;
    time = to_ms(p, f.time);
    if (f.bytes == 0) return;
    /* A late picture is passed over when two wait for the loop, so that one
     * that seldom comes finds a recent one. */
    late = clock && end <= clock && p->asked - load(&p->taken) >= 2u;
    if (late) {
        store(&p->skipped, p->skipped + 1u);
        if (p->file.codec == SURFACE_VIDEO_JPEG) return;    /* none depends on it */
    }
    if (!late && n >= p->want && !(s = next_slot(p))) return;
    if (s) s->time = time;
    rc = fetch(p, &f) != 0 ? -1 :
         p->decoder->decode(p->state, p->bytes, f.bytes, s && whole ? s->px : NULL,
                            s && whole ? p->slot_bytes : 0, s ? &p->picture : NULL);
    if (rc < 0) {
        if (++p->bad_run >= BAD_RUN) fail(p, "The pictures could not be decoded.");
        return;
    }
    p->bad_run = 0;
    if (rc == 1 || !s) return;
    p->asked++;
    if (rc == 2) return;
    if (p->picture.rgb != s->px) {
        surface_video_render(&p->picture, s->px, p->w, p->h);
        p->picture.rgb_stride = p->w;
    }
    picture_done(p);
}

static void run(void *ctx)
{
    surface_video_player_t *p = ctx;

    if (!p->opened) open_file(p);
    if (!p->broken && p->go) go(p);
    while (!p->broken && !load(&p->stop)) {
        uint32_t taken = load(&p->taken);

        if (p->asked - oldest(p, taken) >= SLOTS) break;
        if (p->next >= p->file.frames) {
            p->over = 1;
            break;
        }
        step(p);
    }
    if (p->opened && p->decoder->finish) p->decoder->finish(p->state);
}

/*---------------------------------------------------------------------------*/
/* THE LOOP                                                                  */
/*---------------------------------------------------------------------------*/

static void destroy(surface_video_player_t *p)
{
    if (p->state) p->decoder->close(p->state);
    if (p->fd >= 0) (void)close(p->fd);
    for (uint32_t i = 0; i < SLOTS; i++) surface_video_give(p->slot[i].px);
    free(p->bytes);
    free(p);
}

/** @brief The job ended: its half of the player is the loop's again. */
static void job_ended(void *ctx)
{
    surface_video_player_t *p = ctx;

    p->running = 0;
    if (p->closing) {
        destroy(p);
        return;
    }
    if (p->opened && p->info.state == SURFACE_VIDEO_OPENING) {
        p->info.state = SURFACE_VIDEO_READY;
        p->info.codec = p->file.codec;
        p->info.width = p->file.width;
        p->info.height = p->file.height;
        p->info.duration = to_ms(p, p->file.duration);
    }
}

static void post(surface_video_player_t *p)
{
    tiku_work_job_t work = {run, NULL, job_ended, p, "video"};

    if (tiku_work_post_slow(&work) == 0) p->running = 1;
}

static uint32_t position(const surface_video_player_t *p)
{
    uint64_t at = p->base;

    if (p->seek) return p->seek_at;
    if (p->playing && !p->waiting) at += (uint64_t)(p->now - p->since) / 1000u;
    return at < p->info.duration || !p->info.duration ? (uint32_t)at : p->info.duration;
}

surface_video_player_t *surface_video_player_open(const char *path, uint32_t w, uint32_t h,
                                                  uint32_t at)
{
    surface_video_player_t *p = calloc(1, sizeof *p);

    if (!p) return NULL;
    snprintf(p->path, sizeof p->path, "%s", path);
    p->fd = -1;
    p->w = w;
    p->h = h;
    p->waiting = 1;
    p->base = p->go_at = at;
    p->go = p->go_exact = 1;
    p->keep = UINT32_MAX;
    post(p);
    return p;
}

void surface_video_player_close(surface_video_player_t *p)
{
    if (!p) return;
    p->closing = 1;
    store(&p->stop, 1);
    if (!p->running) destroy(p);
}

void surface_video_player_play(surface_video_player_t *p, int on, int64_t now)
{
    if (p->info.state == SURFACE_VIDEO_FAILED || p->playing == !!on) return;
    p->now = now;
    p->base = position(p);
    p->since = now;
    p->playing = !!on;
    if (on && p->ended) surface_video_player_seek(p, 0, 1);
}

void surface_video_player_loop(surface_video_player_t *p, int on) { p->looping = !!on; }

void surface_video_player_seek(surface_video_player_t *p, uint32_t at, int exact)
{
    if (p->info.state == SURFACE_VIDEO_FAILED) return;
    if (p->info.duration && at > p->info.duration) at = p->info.duration;
    p->seek = 1;
    p->seek_at = at;
    p->seek_exact = exact;
    p->ended = 0;
    store(&p->clock, 0);
    store(&p->stop, 1);
}

/** @brief Take the pictures due at @p at; the last of them shows. */
static int take(surface_video_player_t *p, uint32_t at)
{
    int changed = 0;

    while (p->taken != load(&p->made)) {
        const slot_t *s = &p->slot[p->taken % SLOTS];

        if (p->waiting) {
            p->waiting = 0;
            p->base = at = s->time;
            p->since = p->now;
        } else if (s->time > at) {
            break;
        }
        if (changed) p->passed++;
        store(&p->taken, p->taken + 1u);
        changed = 1;
    }
    p->shown += (uint32_t)changed;
    return changed;
}

/** @brief Fail with the sentence @p why. */
static void give_up(surface_video_player_t *p, const char *why)
{
    p->info.state = SURFACE_VIDEO_FAILED;
    snprintf(p->info.why, sizeof p->info.why, "%s", why);
    p->playing = 0;
}

/** @brief The last picture is out and its time over: begin again or stop. */
static void finish(surface_video_player_t *p)
{
    if (!p->taken) {
        give_up(p, "The pictures could not be decoded.");
        return;
    }
    if (p->looping && p->playing) {
        surface_video_player_seek(p, 0, 1);
        return;
    }
    p->base = p->info.duration;
    p->playing = p->waiting = 0;
    p->ended = 1;
}

int surface_video_player_tick(surface_video_player_t *p, int64_t now)
{
    int changed = 0;

    p->now = now;
    if (p->info.state == SURFACE_VIDEO_FAILED) return 0;
    if (p->seek && !p->running) {
        /* The pictures made and not taken are of the old place. */
        p->asked = p->made = p->taken;
        p->go_at = p->base = p->seek_at;
        p->go_exact = p->seek_exact;
        p->go = p->waiting = 1;
        p->seek = 0;
        if (p->opened) {        /* the file may play from there */
            p->broken = 0;
            p->why[0] = 0;
        }
        store(&p->stop, 0);
        post(p);
        return 0;
    }
    if (p->seek) return 0;
    changed = take(p, position(p) + (p->playing && !p->waiting ? EARLY_MS : 0u));
    store(&p->clock, p->playing && !p->waiting ? position(p) : 0u);
    if (p->running) return changed;
    if (p->broken) {            /* after the pictures it did give */
        if (p->taken == p->made && (p->playing || p->waiting)) give_up(p, p->why);
    } else if (!p->over && !p->go) {
        if (p->made - oldest(p, p->taken) < SLOTS) post(p);
    } else if (p->go) {
        post(p);
    } else if (p->taken == p->made && (p->waiting || (p->playing && position(p) >= p->info.duration))) {
        finish(p);
    }
    return changed;
}

const uint16_t *surface_video_player_picture(const surface_video_player_t *p,
                                             uint32_t *w, uint32_t *h, uint32_t *stride)
{
    const slot_t *s;

    if (!p->taken) return NULL;
    s = &p->slot[(p->taken - 1u) % SLOTS];
    *w = p->w;
    *h = p->h;
    *stride = s->stride;
    return s->px;
}

uint32_t surface_video_player_serial(const surface_video_player_t *p)
{
    return p->taken - 1u;
}

void surface_video_player_keep(surface_video_player_t *p, uint32_t serial)
{
    store(&p->keep, serial);
}

void surface_video_player_status(const surface_video_player_t *p, surface_video_status_t *out)
{
    *out = p->info;
    out->playing = p->playing;
    out->ended = p->ended;
    out->seeking = p->info.state != SURFACE_VIDEO_FAILED && (p->seek || p->waiting);
    out->position = position(p);
    out->shown = p->shown;
    out->skipped = load(&p->skipped) + p->passed;
}
