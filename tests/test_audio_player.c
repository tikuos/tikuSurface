/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_audio_player.c - Sound player tests
 *
 * Plays fixtures and a made-up stream on a speaker of the test, with a job
 * runner the test steps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdlib.h>
static void *test_malloc(size_t bytes);
#define malloc test_malloc
#include "../desktop/audio_player.c"
#undef malloc
#include "speaker_fixture.h"
#include <math.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_work_job_t queue[8];
static int queued, posted;
static int64_t now = 1000000;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

/* The heap of a desktop in use: free memory, in pieces of up to 128 KB. */
static size_t largest = 131072;
static int refuse_at;           /* the block refused, counted from 1; 0 for none */

static void *test_malloc(size_t bytes)
{
    if (refuse_at && --refuse_at == 0) return NULL;
    return bytes > largest ? NULL : malloc(bytes);
}

int tiku_posix_open(const char *path, int flags) { return spk_open(path, flags); }
ssize_t tiku_posix_read(int fd, void *buf, size_t n) { return spk_read(fd, buf, n); }
ssize_t tiku_posix_write(int fd, const void *buf, size_t n) { return spk_write(fd, buf, n); }
int tiku_posix_close(int fd) { spk_close(fd); return 0; }

int tiku_work_post(const tiku_work_job_t *j)
{
    assert(queued < 8);
    queue[queued++] = *j;
    posted++;
    return 0;
}

static uint32_t slow;       /* played during each call of a job to the kernel */

/** @brief The jobs posted until now, run and ended. */
static void jobs(void)
{
    while (queued) {
        tiku_work_job_t j = queue[0];

        memmove(queue, queue + 1, sizeof queue - sizeof *queue);
        queued--;
        spk.trip = slow;
        j.run(j.ctx);
        spk.trip = 0;
        if (j.done) j.done(j.ctx);
        if (j.free) j.free(j.ctx);
    }
}

static surface_audio_status_t status(const surface_audio_player_t *p)
{
    surface_audio_status_t st;

    surface_audio_player_status(p, &st);
    return st;
}

/** @brief @p ms of the desktop's turns, 20 ms each, with the speaker
 *         playing as long. */
static void turns(surface_audio_player_t *p, unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) {
        now += 20000;
        spk_play(spk.rate / 50u);
        surface_audio_player_tick(p, now);
        jobs();
    }
}

static surface_audio_player_t *file(const char *name, int play)
{
    char path[256];

    snprintf(path, sizeof path, "%s/%s", AUDIO_DATA, name);
    return surface_audio_player_file(path, play, 40);
}

/** @brief The pitch of the 0.1 s from sample @p at of what the speaker got. */
static double pitch(uint32_t at, uint32_t rate)
{
    unsigned crossings = 0;

    assert(at + rate / 10 <= spk.head);
    for (uint32_t i = at + 1; i < at + rate / 10; i++)
        crossings += (spk.kept[i - 1] < 0) != (spk.kept[i] < 0);
    return crossings * 5.0;
}

static int near(double a, double b, double by) { return fabs(a - b) <= by; }

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief From the start to the end: what it is, where it is, how loud. */
static void test_whole(void)
{
    surface_audio_player_t *p = file("ladder.ogg", 1);
    surface_audio_status_t st;
    uint8_t level[8];

    assert(p && status(p).state == SURFACE_AUDIO_OPENING);
    jobs();                                     /* each gives a second */
    assert(spk.head >= 44100 && spk.head < 44100 + 2 * BLOCK);
    turns(p, 20);
    assert(spk.head >= 2 * 44100 && spk.head < 2 * 44100 + 4 * BLOCK);
    st = status(p);
    assert(st.state == SURFACE_AUDIO_PLAYING && st.known && st.info.duration == 3000);
    assert(!strcmp(st.info.title, "Six steps"));
    assert(spk.running && spk.rate == 44100 && spk.volume == 40);
    assert(st.ahead > 950 && st.ahead < 1100);
    turns(p, 1000);
    st = status(p);
    assert(st.position >= 900 && st.position <= 1020);
    surface_audio_player_levels(p, level, 8);
    for (int i = 0; i < 8; i++) assert(level[i] > 50 && level[i] < 75);     /* 8000 of 32767 */
    surface_audio_player_volume(p, 25);
    assert(spk.volume == 25);
    for (int i = 0; i < 97; i++) {
        turns(p, 20);
        assert(spk.head <= 3 * 44100 + 2000);
    }
    assert(status(p).state == SURFACE_AUDIO_PLAYING);
    turns(p, 200);
    st = status(p);
    assert(st.state == SURFACE_AUDIO_ENDED && near(st.position, 3000, 5));
    assert(!spk.running && spk.volume == 70 && spk.head == spk.tail);
    surface_audio_player_levels(p, level, 8);
    assert(level[7] == 0);

    /* Playing at the end starts from the beginning. */
    surface_audio_player_play(p, 1);
    turns(p, 200);
    st = status(p);
    assert(st.state == SURFACE_AUDIO_PLAYING && st.position < 250);
    assert(near(pitch(1000, 44100), 400, 15));
    surface_audio_player_close(p);
    assert(!spk.running && spk.volume == 70 && spk.fds == 0);
}

/** @brief A pause keeps what the speaker had not played. */
static void test_pause(void)
{
    surface_audio_player_t *p = file("ladder.flac", 1);
    static int16_t before[16000];
    uint32_t at, left;

    jobs();
    turns(p, 700);
    at = status(p).position;
    left = spk.head - spk.tail;
    memcpy(before, spk.kept + spk.tail, 8000 * sizeof *before);
    surface_audio_player_play(p, 0);
    surface_audio_player_tick(p, now += 1000);
    assert(status(p).state == SURFACE_AUDIO_PAUSED && !spk.running && left > 8000);
    at = status(p).position;
    turns(p, 500);
    assert(status(p).position == at && !spk.running);
    surface_audio_player_play(p, 1);
    surface_audio_player_tick(p, now += 1000);
    jobs();
    assert(spk.running && !memcmp(before, spk.kept, sizeof *before * 8000));
    turns(p, 100);
    assert(status(p).position >= at && status(p).position <= at + 120);
    turns(p, 2600);
    assert(status(p).state == SURFACE_AUDIO_ENDED);
    surface_audio_player_close(p);
}

/** @brief Paused over the last samples, and a move while paused. */
static void test_pause_at_end(void)
{
    surface_audio_player_t *p = file("ladder.flac", 1);

    jobs();
    turns(p, 2700);
    assert(status(p).state == SURFACE_AUDIO_PLAYING);
    surface_audio_player_play(p, 0);
    turns(p, 100);
    assert(status(p).state == SURFACE_AUDIO_PAUSED);
    surface_audio_player_play(p, 1);
    turns(p, 100);
    assert(status(p).state == SURFACE_AUDIO_PLAYING);
    turns(p, 500);
    assert(status(p).state == SURFACE_AUDIO_ENDED);
    surface_audio_player_seek(p, 1100);
    assert(status(p).position == 1100);
    turns(p, 100);
    assert(status(p).state == SURFACE_AUDIO_PAUSED && status(p).position == 1100 && !spk.running);
    surface_audio_player_play(p, 1);
    turns(p, 60);
    assert(near(pitch(1600, 16000), 800, 15));
    surface_audio_player_seek(p, 2200);         /* while it plays */
    turns(p, 60);
    assert(near(pitch(1600, 16000), 1200, 15) && status(p).position >= 2200);
    surface_audio_player_close(p);
}

/** @brief A player that only reads what a file is leaves the speaker alone. */
static void test_look(void)
{
    unsigned starts = spk.starts;
    surface_audio_player_t *p = file("ladder.mp3", 0);

    assert(!strcmp(queue[0].key, "audio-read"));
    jobs();
    turns(p, 400);
    assert(status(p).known && !strcmp(status(p).info.artist, "Tiku tests"));
    assert(status(p).state == SURFACE_AUDIO_PAUSED && spk.starts == starts);
    surface_audio_player_close(p);
}

/** @brief The speaker in another's hands, for a moment and for good. */
static void test_busy(void)
{
    surface_audio_player_t *p;

    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == 0);
    p = file("ladder.flac", 1);
    jobs();
    turns(p, 400);
    assert(status(p).state == SURFACE_AUDIO_STARVED);
    surface_speaker_close(SURFACE_SPEAKER_PLAYER);
    turns(p, 200);
    assert(status(p).state == SURFACE_AUDIO_PLAYING);
    surface_audio_player_close(p);

    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == 0);
    p = file("ladder.flac", 1);
    jobs();
    turns(p, 3000);
    assert(status(p).state == SURFACE_AUDIO_BROKEN && strstr(status(p).why, "in use"));
    assert(spk.running);                        /* the other goes on */
    surface_audio_player_close(p);
    assert(spk.running);
    surface_speaker_close(SURFACE_SPEAKER_PLAYER);
}

/** @brief The latest to play has the speaker, the one before is paused. */
static void test_two(void)
{
    surface_audio_player_t *a = file("ladder.flac", 1), *b;

    jobs();
    turns(a, 300);
    b = file("ladder.ogg", 1);
    for (int i = 0; i < 20; i++) {
        turns(a, 20);
        surface_audio_player_tick(b, now);
        jobs();
    }
    assert(status(a).state == SURFACE_AUDIO_PAUSED && status(b).state == SURFACE_AUDIO_PLAYING);
    assert(spk.rate == 44100);
    surface_audio_player_volume(a, 90);
    assert(spk.volume == 40);
    surface_audio_player_close(a);
    assert(spk.running);
    surface_audio_player_close(b);
    assert(!spk.running);

    /* The first one's job has not begun when the second wants to play. */
    a = file("ladder.flac", 1);
    b = file("ladder.ogg", 1);
    jobs();
    assert(!a->speaker && b->speaker && spk.rate == 44100);
    surface_audio_player_close(a);
    surface_audio_player_close(b);
    jobs();
    assert(!spk.running);
}

static void test_failures(void)
{
    surface_audio_player_t *p = file("no such file", 1);

    jobs();
    turns(p, 40);
    assert(status(p).state == SURFACE_AUDIO_BROKEN && strstr(status(p).why, "opened"));
    surface_audio_player_play(p, 1);
    surface_audio_player_close(p);

    p = file("ladder.flac", 1);                 /* the speaker stops by itself */
    jobs();
    turns(p, 200);
    spk.failed = 1;
    turns(p, 200);
    assert(status(p).state == SURFACE_AUDIO_BROKEN && strstr(status(p).why, "stopped"));
    surface_audio_player_close(p);
    spk.failed = 0;

    p = file("ladder.flac", 1);                 /* closed with its job on the way */
    assert(queued == 1);
    surface_audio_player_close(p);
    jobs();
}

/** @brief Without room for a part of its memory a player says so, and gives
 *         back what it had: the sanitizer looks at the end. */
static void test_no_room(void)
{
    surface_audio_player_t *p;

    for (int at = 1; at <= (int)KEPT_BLOCKS; at++) {
        p = file("ladder.flac", 1);
        refuse_at = at;
        jobs();
        turns(p, 40);
        assert(!refuse_at && !spk.running);
        assert(status(p).state == SURFACE_AUDIO_BROKEN && strstr(status(p).why, "memory"));
        surface_audio_player_close(p);
    }
}

/*---------------------------------------------------------------------------*/
/* A STREAM                                                                  */
/*---------------------------------------------------------------------------*/

static struct { uint8_t bytes[32768]; uint32_t size, at, allowed; int closed, starved; } air;

static int32_t air_read(void *ctx, void *out, uint32_t max)
{
    uint32_t n = air.allowed - air.at;

    (void)ctx;
    if (air.at == air.size) return SURFACE_AUDIO_END;
    if (!n) return SURFACE_AUDIO_WAIT;
    if (n > max) n = max;
    memcpy(out, air.bytes + air.at, n);
    air.at += n;
    return (int32_t)n;
}

static void air_starved(void *ctx)
{
    (void)ctx;
    assert(spk.running && spk.head == spk.tail);
    air.starved++;
}

static int air_open(void *ctx, surface_audio_source_t *source, char *why, size_t max)
{
    (void)why; (void)max;
    *source = (surface_audio_source_t){air_read, NULL, ctx, 0, air_starved};
    return 0;
}

static void air_close(void *ctx) { (void)ctx; air.closed++; }

/** @brief A stream that is late is waited for, before and while it plays. */
static void test_stream(void)
{
    const surface_audio_input_t input = {air_open, air_close, NULL};
    surface_audio_player_t *p;
    FILE *f = fopen(AUDIO_DATA "/ladder.mp3", "rb");

    assert(f);
    air.size = (uint32_t)fread(air.bytes, 1, sizeof air.bytes, f);
    fclose(f);
    p = surface_audio_player_open(&input, 1, 50);
    jobs();
    turns(p, 300);
    assert(status(p).state == SURFACE_AUDIO_OPENING && !spk.running);
    air.allowed = 8000;                         /* 0.4 s */
    turns(p, 200);
    assert(status(p).state == SURFACE_AUDIO_PLAYING);
    turns(p, 100);
    assert(status(p).state == SURFACE_AUDIO_PLAYING && !air.starved);
    turns(p, 1400);
    assert(status(p).state == SURFACE_AUDIO_STARVED && air.starved);
    air.allowed = air.size;
    turns(p, 200);
    assert(status(p).state == SURFACE_AUDIO_PLAYING);
    turns(p, 3000);
    assert(status(p).state == SURFACE_AUDIO_ENDED && !air.closed);
    surface_audio_player_close(p);
    assert(air.closed == 1);
}

/*---------------------------------------------------------------------------*/
/* A LONG SOUND                                                              */
/*---------------------------------------------------------------------------*/

#define LONG_RATE 44100u
#define LONG_BYTES (44u + 2u * 40u * LONG_RATE)     /* 40 s of a WAV file */

static uint32_t long_at, long_most = LONG_BYTES;
static uint32_t late_at, late;      /* the read past this byte takes as long as these samples play */

/** @brief The sample @p i, which tells where it is from: every other second
 *         is quiet. */
static int16_t long_sample(uint32_t i)
{
    return (int16_t)((int16_t)(i * 7919u >> 3) / (i / LONG_RATE % 2u ? 1 : 16));
}

static int32_t long_read(void *ctx, void *out, uint32_t max)
{
    static const uint8_t head[44] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        LONG_RATE & 255u, LONG_RATE >> 8, 0, 0, LONG_RATE * 2u & 255u, LONG_RATE * 2u >> 8 & 255u,
        LONG_RATE * 2u >> 16, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a',
        (LONG_BYTES - 44u) & 255u, (LONG_BYTES - 44u) >> 8 & 255u, (LONG_BYTES - 44u) >> 16 & 255u, 0};
    uint8_t *to = out;
    uint32_t n = long_most - long_at < max ? long_most - long_at : max;

    (void)ctx;
    if (!n && long_most < LONG_BYTES) return SURFACE_AUDIO_WAIT;
    if (late && long_at + n > late_at) {
        spk_play(late);
        late = 0;
    }
    for (uint32_t i = 0; i < n; i++, long_at++) {
        uint16_t v = (uint16_t)long_sample((long_at - 44u) / 2u);

        to[i] = long_at < 44u ? head[long_at] : (uint8_t)(long_at & 1u ? v >> 8 : v);
    }
    return (int32_t)n;
}

static int long_seek(void *ctx, uint32_t at) { (void)ctx; long_at = at; return 0; }

static int long_open(void *ctx, surface_audio_source_t *source, char *why, size_t max)
{
    (void)why; (void)max;
    long_at = 0;
    *source = (surface_audio_source_t){long_read, long_seek, ctx, LONG_BYTES, NULL};
    return 0;
}

static void long_close(void *ctx) { (void)ctx; }

/** @brief The speaker has four seconds in reserve, no more, and plays on
 *         while the desktop has no turn. */
static void test_reserve(void)
{
    const surface_audio_input_t input = {long_open, long_close, NULL};
    surface_audio_player_t *p = surface_audio_player_open(&input, 1, 50);
    uint32_t from;

    jobs();
    turns(p, 100);                              /* a second with each job */
    spk.dry = 0;
    for (int i = 0; i < 300; i++) {
        uint32_t has, at, second;
        uint8_t level[4];

        turns(p, 20);
        has = spk.head - spk.tail;
        assert(has < 4 * LONG_RATE + 2 * BLOCK && has > 4 * LONG_RATE - LONG_RATE / 2);
        assert(status(p).ahead <= 4100 && status(p).ahead >= 3500);
        at = status(p).position % 1000u;        /* the sound heard, not that decoded */
        second = status(p).position / 1000u;
        surface_audio_player_levels(p, level, 4);
        if (at >= 250u && at < 900u) assert(second % 2u ? level[3] > 200 : level[3] < 20);
    }
    spk_play(3 * LONG_RATE);
    turns(p, 1000);
    assert(spk.dry == 0 && spk.head - spk.tail > 3 * LONG_RATE);
    assert(near(status(p).position, 10000, 100));

    /* A pause gives all of it back, and it goes on where it was. */
    from = spk.tail;
    surface_audio_player_play(p, 0);
    turns(p, 300);
    assert(status(p).state == SURFACE_AUDIO_PAUSED && !spk.running);
    surface_audio_player_play(p, 1);
    turns(p, 1000);
    assert(spk.head > 4 * LONG_RATE);
    for (uint32_t i = 0; i < spk.head; i++) assert(spk.kept[i] == long_sample(from + LONG_RATE / 50u + i));
    surface_audio_player_close(p);
}

/** @brief A stream that gives no more is asked four times a second while the
 *         speaker has over a second of it. */
static void test_calm(void)
{
    const surface_audio_input_t input = {long_open, long_close, NULL};
    surface_audio_player_t *p = surface_audio_player_open(&input, 1, 50);

    long_most = 44u + 6u * LONG_RATE;           /* three seconds */
    jobs();
    turns(p, 500);
    posted = 0;
    turns(p, 1000);
    assert(status(p).state == SURFACE_AUDIO_PLAYING && posted >= 3 && posted <= 5);
    long_most = LONG_BYTES;
    surface_audio_player_close(p);
}

/** @brief The first sound outlasts a decoder that is held up for over half a
 *         second right after it began. */
static void test_held_up(void)
{
    const surface_audio_input_t input = {long_open, long_close, NULL};
    surface_audio_player_t *p = surface_audio_player_open(&input, 1, 50);

    spk.dry = 0;
    late_at = 44u + 2u * LONG_RATE * 3u / 2u;
    late = LONG_RATE * 6u / 10u;
    jobs();
    turns(p, 1000);
    assert(!late && spk.dry == 0 && status(p).state == SURFACE_AUDIO_PLAYING);
    surface_audio_player_close(p);

    p = surface_audio_player_open(&input, 1, 50);
    late_at = 44u + 2u * LONG_RATE * 4u / 10u;
    late = LONG_RATE * 6u / 10u;
    spk.head = spk.tail = spk.dry = 0;
    jobs();
    assert(!late && spk.head >= LONG_RATE && spk.tail == 0);
    surface_audio_player_close(p);
}

/** @brief A worker beside a busy one waits a tick for each call to the
 *         kernel, and the speaker does not run empty. */
static void test_slow_calls(void)
{
    const surface_audio_input_t input = {long_open, long_close, NULL};
    surface_audio_player_t *p = surface_audio_player_open(&input, 1, 50);

    jobs();
    turns(p, 100);
    spk.dry = 0;
    slow = spk.rate / 125u;
    turns(p, 10000);
    assert(status(p).state == SURFACE_AUDIO_PLAYING && spk.dry == 0);
    assert(spk.head - spk.tail > 3 * LONG_RATE);
    slow = 0;
    surface_audio_player_close(p);
}

int main(void)
{
    test_whole();
    test_reserve();
    test_calm();
    test_held_up();
    test_slow_calls();
    test_pause();
    test_pause_at_end();
    test_look();
    test_busy();
    test_two();
    test_failures();
    test_no_room();
    test_stream();
    assert(spk.fds == 0 && spk.volume == 70);
    puts("audio player: ok");
    return 0;
}
