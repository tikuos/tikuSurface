/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_player.c - Sound on the speaker without a window
 *
 * One job at a time decodes up to a second of sound for the speaker's
 * reserve and ends. The loop posts the next one, and has the player between two jobs.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_player.h"
#include "speaker.h"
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

#define BLOCK 2048u             /* samples decoded at once */
#define PIECES 4u               /* in a second of sound, each given to the speaker at once */
#define AHEAD 4u                /* seconds of sound the speaker has in reserve */
#define KEPT SURFACE_SPEAKER_RING   /* the last samples given to the speaker */
#define KEPT_BLOCK 32768u           /* of them, those in one block of the heap */
#define KEPT_BLOCKS (KEPT / KEPT_BLOCK)
#define LEVELS 256u             /* a power of two: more than AHEAD and a second behind */
#define LEVEL_HZ 25u
#define LOOK_US 50000           /* between two looks at the speaker */
#define RETRY_US 100000         /* between two jobs that found nothing to do */
#define CALM_US 250000          /* the same while the speaker has over a second */
#define BUSY_TRIES 15u          /* the speaker stays another's so long: 1.5 s */
#define TAIL_US 40000           /* the speaker's buffers after the last sample */

_Static_assert(KEPT % KEPT_BLOCK == 0, "the samples kept fill their blocks");

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

struct surface_audio_player {
    surface_audio_input_t input;

    /* The worker's while a job runs, the loop's otherwise. */
    surface_audio_source_t source;
    surface_audio_t *audio;
    int ready;                  /* the decoder is open */
    int play;                   /* the speaker is wanted */
    int go;                     /* move to go_at first */
    uint32_t go_at;
    int dry, over, broken;
    unsigned busy;              /* jobs that found the speaker in use */
    uint64_t total;             /* samples given to it since base */
    uint32_t resume;            /* of them, those a pause took back */
    int16_t *kept[KEPT_BLOCKS]; /* in blocks: a heap in use has no large piece free */
    uint32_t peak, peak_n;
    char why[128];
    int16_t block[BLOCK];

    /* Shared, through load() and store(). */
    uint32_t stop;
    uint32_t speaker;           /* this player has it */
    uint8_t level[LEVELS];

    /* The loop's. */
    int running, closing, wanted, seek, ended;
    unsigned volume;
    uint32_t seek_at, base;     /* base: milliseconds where total began */
    uint32_t waiting;           /* samples the speaker had at the last look */
    int64_t looked, posted, silent;
    surface_audio_status_t status;
};

/** @brief A file as input. */
typedef struct {
    int fd;
    char path[512];
} file_t;

/** @brief The player that plays or is about to, or NULL: there is one
 *         speaker, and the latest to want it pauses the one before. */
static surface_audio_player_t *speaking;

/*---------------------------------------------------------------------------*/
/* SHARED WORDS                                                              */
/*---------------------------------------------------------------------------*/

static uint32_t load(const uint32_t *word) { return __atomic_load_n(word, __ATOMIC_ACQUIRE); }
static void store(uint32_t *word, uint32_t v) { __atomic_store_n(word, v, __ATOMIC_RELEASE); }

/*---------------------------------------------------------------------------*/
/* FILES                                                                     */
/*---------------------------------------------------------------------------*/

static int32_t file_read(void *ctx, void *out, uint32_t max)
{
    ssize_t got = read(((file_t *)ctx)->fd, out, max);

    return got < 0 ? SURFACE_AUDIO_FAILED : (int32_t)got;
}

static int file_seek(void *ctx, uint32_t at)
{
    return lseek(((file_t *)ctx)->fd, (off_t)at, SEEK_SET) == (off_t)at ? 0 : -1;
}

static int file_open(void *ctx, surface_audio_source_t *source, char *why, size_t max)
{
    file_t *f = ctx;
    struct stat st;

    f->fd = open(f->path, O_RDONLY);
    if (f->fd < 0 || fstat(f->fd, &st) != 0 || st.st_size > INT32_MAX) {
        snprintf(why, max, "The file could not be opened.");
        return -1;
    }
    *source = (surface_audio_source_t){file_read, file_seek, f, (uint32_t)st.st_size, NULL};
    return 0;
}

static void file_close(void *ctx)
{
    file_t *f = ctx;

    if (f->fd >= 0) (void)close(f->fd);
    free(f);
}

/*---------------------------------------------------------------------------*/
/* THE WORKER                                                                */
/*---------------------------------------------------------------------------*/

static void fail(surface_audio_player_t *p, const char *why)
{
    if (!p->why[0]) snprintf(p->why, sizeof p->why, "%s", why);
    p->broken = 1;
}

/** @brief Note how loud the @p n samples at @p pcm are. */
static void measure(surface_audio_player_t *p, const int16_t *pcm, uint32_t n, uint32_t rate)
{
    uint32_t slice = rate / LEVEL_HZ;

    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = (uint32_t)(pcm[i] < 0 ? -pcm[i] : pcm[i]);

        if (v > p->peak) p->peak = v;
        if (++p->peak_n < slice) continue;
        __atomic_store_n(&p->level[(p->total + i) / slice % LEVELS],
                         (uint8_t)(p->peak > 32767u ? 255u : p->peak >> 7), __ATOMIC_RELAXED);
        p->peak = p->peak_n = 0;
    }
}

/** @brief Give the speaker the last @p n samples kept; 0, or -1. */
static int repeat(surface_audio_player_t *p, uint32_t n)
{
    while (n) {
        uint32_t at = (uint32_t)(p->total - n) % KEPT, in = at % KEPT_BLOCK;
        uint32_t run = KEPT_BLOCK - in < n ? KEPT_BLOCK - in : n;

        if (surface_speaker_write(SURFACE_SPEAKER_PLAYER, p->kept[at / KEPT_BLOCK] + in, run) != 0) return -1;
        n -= run;
    }
    return 0;
}

/** @brief Start the speaker. @return nonzero when it runs. */
static int start(surface_audio_player_t *p, uint32_t rate)
{
    int err;

    for (unsigned i = 0; i < KEPT_BLOCKS; i++) {
        if (p->kept[i] || (p->kept[i] = malloc(KEPT_BLOCK * sizeof *p->kept[i])) != NULL) continue;
        fail(p, "There is not enough memory for the sound.");
        return 0;
    }
    err = surface_speaker_open(SURFACE_SPEAKER_PLAYER, rate);
    if (err != 0) {
        if (err != EBUSY) fail(p, "The speaker did not start.");
        else if (++p->busy >= BUSY_TRIES) fail(p, "The speaker is in use.");
        return 0;
    }
    store(&p->speaker, 1);
    p->busy = 0;
    (void)surface_speaker_volume(SURFACE_SPEAKER_PLAYER, p->volume);
    if (p->resume && repeat(p, p->resume) != 0) fail(p, "The speaker was stopped.");
    p->resume = 0;
    return !p->broken;
}

/** @brief Decode @p want samples or a few more into those kept. @return how
 *         many; fewer at the end, when nothing has come, or on a stop. */
static uint32_t gather(surface_audio_player_t *p, uint32_t rate, uint32_t want)
{
    uint32_t done = 0;

    while (done < want && !load(&p->stop)) {
        int32_t n = surface_audio_read(p->audio, p->block, BLOCK);

        p->dry = n == SURFACE_AUDIO_WAIT;
        p->over = n == SURFACE_AUDIO_END;
        if (n == SURFACE_AUDIO_FAILED) fail(p, surface_audio_why(p->audio));
        if (n <= 0) break;
        measure(p, p->block, (uint32_t)n, rate);
        for (int32_t i = 0; i < n; i++) {
            uint32_t at = (uint32_t)(p->total + (uint32_t)i) % KEPT;

            p->kept[at / KEPT_BLOCK][at % KEPT_BLOCK] = p->block[i];
        }
        p->total += (uint32_t)n;
        done += (uint32_t)n;
    }
    return done;
}

/** @brief Add up to a second of sound to the speaker's reserve. Beside a
 *         busy worker each call to the kernel waits for a tick, so the
 *         speaker gets a piece of many blocks at once. */
static void fill(surface_audio_player_t *p, uint32_t rate)
{
    long waiting = surface_speaker_waiting(SURFACE_SPEAKER_PLAYER), most = (long)(AHEAD * rate);

    if (waiting < 0) fail(p, "The speaker was stopped.");
    if (most > waiting + (long)rate) most = waiting + (long)rate;
    if (waiting == 0 && p->dry && p->source.starved) p->source.starved(p->source.ctx);
    while (!p->broken && waiting < most) {
        uint32_t left = (uint32_t)(most - waiting), want = rate / PIECES;
        uint32_t n;

        /* The first piece outlasts the decoding of the next ones. */
        if (!waiting || want > left) want = left;
        n = gather(p, rate, want);
        if (n && repeat(p, n) != 0) fail(p, "The speaker was stopped.");
        if (n < want) return;
        waiting += (long)n;
    }
}

static void run(void *ctx)
{
    surface_audio_player_t *p = ctx;
    int rc;

    if (load(&p->stop) || p->broken) return;
    if (!p->audio) {
        if (p->input.open(p->input.ctx, &p->source, p->why, sizeof p->why) != 0) {
            fail(p, "The sound could not be opened.");
            return;
        }
        if ((p->audio = surface_audio_new(&p->source)) == NULL) {
            fail(p, "There is not enough memory for the sound.");
            return;
        }
    }
    if (!p->ready) {
        rc = surface_audio_open(p->audio);
        if (rc == SURFACE_AUDIO_FAILED) fail(p, surface_audio_why(p->audio));
        if (rc != 0) return;
        p->ready = 1;
    }
    if (p->go) {
        p->go = 0;
        if (surface_audio_seek(p->audio, p->go_at) != 0) {
            fail(p, surface_audio_why(p->audio));
            return;
        }
    }
    if (!p->play) return;
    if (load(&p->speaker) || start(p, surface_audio_info(p->audio)->rate))
        fill(p, surface_audio_info(p->audio)->rate);
}

/*---------------------------------------------------------------------------*/
/* THE LOOP                                                                  */
/*---------------------------------------------------------------------------*/

/** @brief Want the speaker, or no longer. */
static void want(surface_audio_player_t *p, int on)
{
    if (on && speaking && speaking != p) {
        speaking->wanted = 0;
        store(&speaking->stop, 1);
    }
    if (on) speaking = p;
    else if (speaking == p) speaking = NULL;
    p->wanted = on;
}

static void destroy(surface_audio_player_t *p)
{
    if (p->speaker) surface_speaker_close(SURFACE_SPEAKER_PLAYER);
    surface_audio_free(p->audio);
    p->input.close(p->input.ctx);
    for (unsigned i = 0; i < KEPT_BLOCKS; i++) free(p->kept[i]);
    free(p);
}

/** @brief The job ended: its half of the player is the loop's again. */
static void job_ended(void *ctx)
{
    surface_audio_player_t *p = ctx;

    p->running = 0;
    if (p->closing) {
        destroy(p);
        return;
    }
    if (p->ready) {
        p->status.info = *surface_audio_info(p->audio);
        p->status.known = 1;
    }
    p->looked = 0;
}

static void post(surface_audio_player_t *p, int64_t now)
{
    /* One that only reads what a file is does not hold up one that plays. */
    tiku_work_job_t work = {run, NULL, job_ended, p, "audio"};

    if (!p->wanted) snprintf(work.key, sizeof work.key, "audio-read");
    p->play = p->wanted;
    p->posted = now;
    store(&p->stop, 0);
    if (tiku_work_post(&work) == 0) p->running = 1;
}

/** @brief Give the speaker back, with @p keep remembering what it had not
 *         played. */
static void halt(surface_audio_player_t *p, int keep)
{
    long waiting = keep ? surface_speaker_waiting(SURFACE_SPEAKER_PLAYER) : 0;

    if (!p->speaker) return;
    p->resume = waiting > 0 ? (uint32_t)waiting : 0u;
    if (p->resume > p->total) p->resume = (uint32_t)p->total;
    p->waiting = p->resume;
    surface_speaker_hush(SURFACE_SPEAKER_PLAYER);
    surface_speaker_close(SURFACE_SPEAKER_PLAYER);
    store(&p->speaker, 0);
}

surface_audio_player_t *surface_audio_player_open(const surface_audio_input_t *input, int play,
                                                  unsigned volume)
{
    surface_audio_player_t *p = calloc(1, sizeof *p);

    if (!p) {
        input->close(input->ctx);
        return NULL;
    }
    p->input = *input;
    want(p, !!play);
    p->volume = volume;
    post(p, 0);
    return p;
}

surface_audio_player_t *surface_audio_player_file(const char *path, int play, unsigned volume)
{
    file_t *f = calloc(1, sizeof *f);
    surface_audio_input_t input = {file_open, file_close, f};

    if (!f) return NULL;
    f->fd = -1;
    snprintf(f->path, sizeof f->path, "%s", path);
    return surface_audio_player_open(&input, play, volume);
}

void surface_audio_player_close(surface_audio_player_t *p)
{
    if (!p) return;
    p->closing = 1;
    want(p, 0);
    store(&p->stop, 1);
    if (load(&p->speaker)) surface_speaker_hush(SURFACE_SPEAKER_PLAYER);
    if (!p->running) destroy(p);
}

void surface_audio_player_play(surface_audio_player_t *p, int on)
{
    if (p->status.state == SURFACE_AUDIO_BROKEN) return;
    if (on && p->ended) surface_audio_player_seek(p, 0);
    want(p, !!on);
    if (!on) store(&p->stop, 1);
}

void surface_audio_player_seek(surface_audio_player_t *p, uint32_t ms)
{
    if (p->status.state == SURFACE_AUDIO_BROKEN) return;
    p->seek = 1;
    p->seek_at = ms;
    p->ended = 0;
    store(&p->stop, 1);
}

void surface_audio_player_volume(surface_audio_player_t *p, unsigned percent)
{
    p->volume = percent;        /* start() sets it when the speaker is not yet this player's */
    if (load(&p->speaker)) (void)surface_speaker_volume(SURFACE_SPEAKER_PLAYER, percent);
}

/** @brief Look how much the speaker still has, now and then. */
static void look(surface_audio_player_t *p, int64_t now)
{
    long waiting;

    if (!p->speaker || now - p->looked < LOOK_US) return;
    p->looked = now;
    waiting = surface_speaker_waiting(SURFACE_SPEAKER_PLAYER);
    if (waiting < 0) fail(p, "The speaker was stopped.");
    p->waiting = waiting > 0 ? (uint32_t)waiting : 0u;
    if (p->waiting || !p->over) p->silent = 0;
    else if (!p->silent) p->silent = now;
}

/** @brief Whether a job has something to do at @p now. */
static int due(const surface_audio_player_t *p, int64_t now)
{
    uint32_t rate = p->status.info.rate;
    int64_t pause = p->ready && p->waiting > rate ? CALM_US : RETRY_US;

    if ((!p->ready || p->dry || p->busy) && now - p->posted < pause) return 0;
    if (!p->ready || p->go) return 1;
    if (!p->wanted) return 0;
    if (!p->speaker) return !p->over || p->resume;
    return !p->over && p->waiting < AHEAD * rate - rate / 4u;
}

void surface_audio_player_tick(surface_audio_player_t *p, int64_t now)
{
    surface_audio_status_t *st = &p->status;

    if (p->running || st->state == SURFACE_AUDIO_BROKEN) return;
    if (p->seek) {
        halt(p, 0);
        p->seek = p->over = p->dry = 0;
        p->go = 1;
        p->go_at = p->base = p->seek_at;
        p->total = p->resume = p->waiting = p->peak = p->peak_n = 0;
        memset(p->level, 0, sizeof p->level);
    }
    if (!p->wanted) halt(p, 1);
    look(p, now);
    if (p->broken) {
        halt(p, 0);
        want(p, 0);
        st->state = SURFACE_AUDIO_BROKEN;
        memcpy(st->why, p->why, sizeof st->why);
        return;
    }
    if (st->known) {
        st->position = p->base + (uint32_t)((p->total - p->waiting) * 1000u / st->info.rate);
        st->ahead = (uint32_t)((uint64_t)p->waiting * 1000u / st->info.rate);
    }
    if (p->over && p->wanted && !p->resume && (!p->speaker || (p->silent && now - p->silent >= TAIL_US))) {
        halt(p, 0);
        p->ended = 1;
        want(p, 0);
    }
    st->state = !p->ready ? SURFACE_AUDIO_OPENING : p->ended ? SURFACE_AUDIO_ENDED :
                !p->wanted ? SURFACE_AUDIO_PAUSED :
                !p->speaker || (p->dry && !p->waiting) ? SURFACE_AUDIO_STARVED : SURFACE_AUDIO_PLAYING;
    if (!p->ended && due(p, now)) post(p, now);
}

void surface_audio_player_status(const surface_audio_player_t *p, surface_audio_status_t *out)
{
    *out = p->status;
    if (p->seek) out->position = p->seek_at;
}

void surface_audio_player_levels(const surface_audio_player_t *p, uint8_t *out, unsigned n)
{
    uint32_t rate = p->status.info.rate, slice = rate / LEVEL_HZ;
    uint32_t heard = (uint32_t)((uint64_t)(p->status.position - p->base) * rate / 1000u);

    memset(out, 0, n);
    if (!slice || p->status.state != SURFACE_AUDIO_PLAYING) return;
    for (uint32_t i = 0, last = heard / slice; i < n && i <= last; i++)
        out[n - 1u - i] = __atomic_load_n(&p->level[(last - i) % LEVELS], __ATOMIC_RELAXED);
}
