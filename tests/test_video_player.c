/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_video_player.c - Video player tests
 *
 * Plays made-up videos with a job runner the test steps, then with threads,
 * and checks which picture shows when.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "video_fixture.h"
#include <pthread.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_work_job_t queue[8];
static int queued, refuse, threads;
static pthread_t thread;
static int thread_ended;
static char path[] = "/tmp/test-video-player-XXXXXX";
static int64_t now;             /* the loop's clock, microseconds */

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static void *thread_run(void *arg)
{
    tiku_work_job_t *j = arg;

    j->run(j->ctx);
    __atomic_store_n(&thread_ended, 1, __ATOMIC_RELEASE);
    return NULL;
}

int tiku_work_post_slow(const tiku_work_job_t *j)
{
    if (refuse) return -1;
    assert(queued < 8 && (!threads || queued == 0));
    queue[queued++] = *j;
    if (threads) {
        thread_ended = 0;
        assert(pthread_create(&thread, NULL, thread_run, &queue[0]) == 0);
    }
    return 0;
}

/** @brief Run the posted job, or with threads collect one that ended. */
static void work(void)
{
    tiku_work_job_t j = queue[0];

    if (!queued) return;
    if (threads) {
        if (!__atomic_load_n(&thread_ended, __ATOMIC_ACQUIRE)) return;
        pthread_join(thread, NULL);
    } else {
        j.run(j.ctx);
    }
    queued = 0;
    if (j.done) j.done(j.ctx);
    j.free(j.ctx);
}

/** @brief The number of the frame shown, or -1. */
static int shown(surface_video_player_t *p)
{
    uint32_t w = 0, h = 0, pitch = 0;
    const uint16_t *px = surface_video_player_picture(p, &w, &h, &pitch);

    if (!px) return -1;
    assert(w && h && pitch >= w && px[0] == px[(h - 1u) * pitch + w - 1u]);
    return px[0];
}

static surface_video_status_t status(surface_video_player_t *p)
{
    surface_video_status_t st;

    surface_video_player_status(p, &st);
    return st;
}

/** @brief One turn of the loop @p ms after the last, a job run before it. */
static int turn(surface_video_player_t *p, int ms)
{
    now += ms * 1000;
    work();
    return surface_video_player_tick(p, now);
}

static surface_video_player_t *opened(uint32_t at)
{
    surface_video_player_t *p = surface_video_player_open(path, 64, 64, at);

    assert(p && status(p).state == SURFACE_VIDEO_OPENING && shown(p) == -1);
    turn(p, 1);
    turn(p, 1);
    return p;
}

/** @brief Close @p p; everything it held is gone after its job. */
static void closed(surface_video_player_t *p)
{
    surface_video_player_close(p);
    work();
    assert(fix_open == 0 && fix_taken == 0);
}

/*---------------------------------------------------------------------------*/
/* THE TESTS                                                                 */
/*---------------------------------------------------------------------------*/

static void test_render(void)
{
    /* Limited-range white, black and red, and a 2 x 2 picture made 4 x 2. */
    uint8_t y[4] = {235, 16, 81, 235}, u[2] = {128, 90}, v[2] = {128, 240};
    surface_video_picture_t pic = {.y = y, .u = u, .v = v, .y_stride = 2, .c_stride = 1,
                                   .width = 2, .height = 2, .half_w = 1, .half_h = 1};
    uint16_t out[8], rgb[6] = {1, 2, 3, 4, 5, 6};
    uint32_t w = 1024, h = 556;

    pic.half_h = 0;
    surface_video_render(&pic, out, 4, 2);
    assert(out[0] == 0xFFFFu && out[1] == out[0] && out[2] == 0 && out[3] == out[2]);
    assert(out[4] == 0xF800u);
    pic.full = 1;
    y[0] = 255;
    y[1] = 0;
    surface_video_render(&pic, out, 2, 2);
    assert(out[0] == 0xFFFFu && out[1] == 0);
    y[0] = 100;                 /* its colour terms differ too */
    v[0] = 148;
    surface_video_render(&pic, out, 2, 2);
    assert(out[0] == 0x82ACu);
    /* RGB565 rows of three pixels, two of them shown. */
    pic = (surface_video_picture_t){.rgb = rgb, .rgb_stride = 3, .width = 2, .height = 2};
    surface_video_render(&pic, out, 2, 2);
    assert(out[0] == 1 && out[1] == 2 && out[2] == 4 && out[3] == 5);
    surface_video_render(&pic, out, 4, 1);
    assert(out[0] == 4 && out[1] == 4 && out[2] == 5 && out[3] == 5);
    surface_video_fit(640, 360, &w, &h);
    assert(w == 988 && h == 556);
    w = 300;
    h = 900;
    surface_video_fit(640, 360, &w, &h);
    assert(w == 300 && h == 168);
    w = 1;
    h = 1;
    surface_video_fit(4000, 2, &w, &h);
    assert(w == 1 && h == 1);
}

static void test_play(void)
{
    surface_video_player_t *p;
    surface_video_status_t st;

    fix_video(path, 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
    p = opened(0);
    st = status(p);
    assert(st.state == SURFACE_VIDEO_READY && st.width == 32 && st.height == 16);
    assert(st.duration == 4000 && st.position == 0 && !st.playing && st.codec == SURFACE_VIDEO_H264);
    assert(shown(p) == 0);
    for (int i = 0; i < 10; i++) assert(turn(p, 40) == 0);     /* paused: it stays */
    assert(shown(p) == 0 && fix_decoded <= 6);
    surface_video_player_play(p, 1, now);
    for (int n = 1; n < 100; n++) {
        assert(turn(p, 20) == 0 && shown(p) == n - 1);
        assert(turn(p, 20) == 1 && shown(p) == n);
        assert(status(p).position == (uint32_t)n * 40u);
    }
    assert(status(p).playing && !status(p).ended);
    turn(p, 40);
    turn(p, 1);
    st = status(p);
    assert(!st.playing && st.ended && st.position == 4000 && shown(p) == 99);
    assert(st.shown == 100 && st.skipped == 0);
    surface_video_player_play(p, 1, now);       /* once more from the start */
    for (int i = 0; i < 3; i++) turn(p, 1);
    assert(shown(p) == 0 && status(p).playing && !status(p).ended);
    for (int i = 0; i < 20; i++) turn(p, 40);
    assert(shown(p) == 20);
    surface_video_player_play(p, 0, now);
    closed(p);
}

/** @brief A turn 8 ms before a picture's time shows it and one 9 ms before
 *  does not; a paused player shows none early. */
static void test_early(void)
{
    surface_video_player_t *p = opened(0);

    surface_video_player_play(p, 1, now);
    assert(turn(p, 31) == 0 && shown(p) == 0);
    assert(turn(p, 1) == 1 && shown(p) == 1);
    assert(turn(p, 39) == 0 && shown(p) == 1);
    assert(turn(p, 1) == 1 && shown(p) == 2);
    assert(turn(p, 28) == 0 && status(p).position == 100);
    now += 13000;
    surface_video_player_play(p, 0, now);
    for (int i = 0; i < 3; i++) assert(turn(p, 40) == 0);
    assert(status(p).position == 113 && shown(p) == 2);
    closed(p);
}

static void test_loop(void)
{
    surface_video_player_t *p = opened(3800);

    assert(shown(p) == 95 && status(p).position == 3800);
    surface_video_player_loop(p, 1);
    surface_video_player_play(p, 1, now);
    for (int i = 0; i < 10; i++) turn(p, 40);
    assert(status(p).playing && shown(p) < 10 && status(p).position < 400);
    now += 90000000;            /* the clock stops at the video's end */
    (void)surface_video_player_tick(p, now);
    assert(status(p).position == 4000);
    closed(p);
}

static void test_seek(void)
{
    surface_video_player_t *p = opened(0);
    unsigned before;

    surface_video_player_seek(p, 1500, 1);              /* frame 37: from key 25 */
    assert(status(p).position == 1500 && status(p).seeking);
    before = fix_decoded;
    turn(p, 1);
    turn(p, 1);
    turn(p, 1);
    assert(shown(p) == 37 && !status(p).seeking && status(p).position == 1480);
    assert(fix_decoded - before <= 13u + 7u);
    surface_video_player_seek(p, 1500, 0);              /* the key picture */
    for (int i = 0; i < 3; i++) turn(p, 1);
    assert(shown(p) == 25);
    before = fix_decoded;
    surface_video_player_seek(p, 1200, 1);              /* 30, already near */
    for (int i = 0; i < 3; i++) turn(p, 1);
    assert(shown(p) == 30 && fix_decoded - before <= 6u);
    surface_video_player_seek(p, 99999, 1);
    assert(status(p).position == 4000);
    for (int i = 0; i < 3; i++) turn(p, 1);
    assert(shown(p) == 99);
    /* A seek while playing holds the clock until its picture shows. */
    surface_video_player_seek(p, 0, 1);
    for (int i = 0; i < 3; i++) turn(p, 1);
    surface_video_player_play(p, 1, now);
    turn(p, 40);
    surface_video_player_seek(p, 2000, 1);
    now += 5000000;
    turn(p, 0);
    now += 1000000;             /* its job has not run yet */
    (void)surface_video_player_tick(p, now);
    assert(status(p).position == 2000 && status(p).seeking);
    for (int i = 0; i < 3; i++) turn(p, 0);
    assert(shown(p) == 50 && status(p).position == 2000);
    turn(p, 40);
    assert(shown(p) == 51);
    closed(p);
}

/** @brief A picture named to keep stays as it is, and so do those after
 *  it, while the player goes on: it makes the pictures it has room for and
 *  the rest when the picture is let go. */
static void test_keep(void)
{
    surface_video_player_t *p;
    const uint16_t *held;
    uint32_t w, h, pitch, serial;
    int n;

    fix_video(path, 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
    p = opened(0);
    surface_video_player_play(p, 1, now);
    for (int i = 0; i < 10; i++) turn(p, 40);
    n = shown(p);
    assert(n == 10);
    held = surface_video_player_picture(p, &w, &h, &pitch);
    serial = surface_video_player_serial(p);
    turn(p, 40);
    assert(surface_video_player_serial(p) == serial + 1u);
    surface_video_player_keep(p, serial);
    for (int i = 0; i < 40; i++) {
        turn(p, 40);
        assert(held[0] == n && held[(h - 1u) * pitch + w - 1u] == n);
    }
    assert(shown(p) == n + 3 && surface_video_player_serial(p) == serial + 3u);
    assert(status(p).position >= 2000 && status(p).playing);
    surface_video_player_keep(p, UINT32_MAX);
    for (int i = 0; i < 10; i++) turn(p, 40);
    assert(shown(p) > n + 3 && held[0] != n);
    surface_video_player_play(p, 0, now);
    closed(p);
}

/** @brief A loop slower than the video: time is kept, pictures are not. */
static void test_late(int codec)
{
    surface_video_player_t *p;
    surface_video_status_t st;
    unsigned before;

    fix_video(path, 200, 50, 40, 32, 16, codec);
    before = fix_decoded;
    p = opened(0);
    surface_video_player_play(p, 1, now);
    for (int i = 0; i < 20; i++) turn(p, 200);
    st = status(p);
    assert(codec != SURFACE_VIDEO_JPEG || fix_decoded - before <= 70u);     /* not decoded either */
    assert(st.position == 4000 && st.skipped > 50);
    assert(shown(p) >= 90 && shown(p) <= 100);
    now += 3000000;             /* three seconds without a turn: to a key */
    before = fix_decoded;
    for (int i = 0; i < 4; i++) turn(p, 10);
    assert(shown(p) >= 150 && status(p).position >= 7000);
    assert(fix_decoded - before < 50 && status(p).skipped > st.skipped + 40);
    closed(p);
}

static surface_video_player_t *playing;
static unsigned calls;

static void slow(void)
{
    calls++;
    now += 50000;
    (void)surface_video_player_tick(playing, now);
}

/** @brief Decoding that takes 50 ms for pictures of 40, with a quick loop:
 *  what was decoded shows. */
static void test_slow(void)
{
    surface_video_status_t st;

    fix_video(path, 400, 400, 40, 32, 16, SURFACE_VIDEO_H264);
    playing = opened(0);
    surface_video_player_play(playing, 1, now);
    fix_during = slow;
    calls = 0;
    while (calls < 200) turn(playing, 1);
    fix_during = NULL;
    st = status(playing);
    assert(st.position >= 9500 && st.shown >= 190 && st.skipped <= 10);
    assert(shown(playing) >= 180);
    closed(playing);
}

static void back(void)
{
    if (++calls == 50) surface_video_player_seek(playing, 0, 1);
}

/** @brief A seek ends the decoding toward the place asked for before it. */
static void test_stop(void)
{
    unsigned before;

    playing = opened(0);
    surface_video_player_seek(playing, 15000, 1);
    turn(playing, 1);
    before = fix_decoded;
    fix_during = back;
    calls = 0;
    turn(playing, 1);
    fix_during = NULL;
    assert(fix_decoded - before <= 51);
    for (int i = 0; i < 3; i++) turn(playing, 1);
    assert(shown(playing) == 0 && status(playing).position == 0);
    closed(playing);
}

/** @brief Check the size and row pitch of the picture at 0.4 s of a video of
 *  @p w by @p h, opened for 64 by 64, and whether decoded in place. */
static void kept(unsigned w, unsigned h, uint32_t want_w, uint32_t want_h, uint32_t want_pitch,
                 int in_place)
{
    surface_video_player_t *p;
    uint32_t got_w, got_h, pitch;
    unsigned unwanted = fix_unwanted, before = fix_in_place;

    fix_video(path, 100, 25, 40, w, h, SURFACE_VIDEO_H264);
    p = opened(400);
    assert(shown(p) == 10 && surface_video_player_picture(p, &got_w, &got_h, &pitch));
    assert(got_w == want_w && got_h == want_h && pitch == want_pitch);
    assert((fix_in_place > before) == in_place);
    assert(fix_unwanted == unwanted + 10);              /* 0 to 9 only lead there */
    closed(p);
}

/** @brief Frames that give no picture are passed; the next one shows. */
static void test_gaps(void)
{
    surface_video_player_t *p;

    fix_video(path, 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
    fix_gaps = 1;
    p = opened(5 * 40);
    assert(shown(p) == 6);
    surface_video_player_play(p, 1, now);
    for (int i = 0; i < 60; i++) {
        turn(p, 40);
        assert(shown(p) % 4 != 1);
    }
    assert(shown(p) >= 60 && status(p).state == SURFACE_VIDEO_READY);
    closed(p);
    fix_gaps = 0;
}

static void test_kept(void)
{
    kept(32, 16, 32, 16, 32, 1);
    kept(40, 16, 40, 16, 48, 1);
    kept(64, 64, 64, 64, 64, 1);
    kept(128, 64, 64, 32, 64, 0);                       /* larger: made smaller */
    kept(20, 80, 16, 64, 16, 0);
    fix_apart = 1;
    kept(40, 16, 40, 16, 40, 0);
    fix_apart = 0;
}

static void test_refused(void)
{
    surface_video_player_t *p;
    FILE *f = fopen(path, "wb");

    fputs("not a video at all, but long enough to hold a header of 64 bytes.....", f);
    fclose(f);
    p = opened(0);
    assert(status(p).state == SURFACE_VIDEO_FAILED && !strcmp(status(p).why, "This is no video."));
    surface_video_player_play(p, 1, now);
    surface_video_player_seek(p, 10, 1);
    assert(!status(p).playing && !status(p).seeking && turn(p, 1) == 0 && queued == 0);
    closed(p);
    fix_video(path, 10, 5, 40, 32, 16, 7);
    p = opened(0);
    assert(status(p).state == SURFACE_VIDEO_FAILED && strstr(status(p).why, "does not play"));
    closed(p);
    unlink(path);
    p = opened(0);
    assert(status(p).state == SURFACE_VIDEO_FAILED && strstr(status(p).why, "opened"));
    closed(p);
    /* Every frame fails: a long video after a run of them, a short one at
     * its end. */
    for (int k = 0; k < 2; k++) {
        fix_video(path, k ? 10 : 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
        fix_bad_from = fix_failed = 0;
        p = opened(0);
        for (int i = 0; i < 3; i++) turn(p, 1);
        assert(status(p).state == SURFACE_VIDEO_FAILED && strstr(status(p).why, "decoded"));
        assert(fix_failed == (k ? 10u : 30u));
        closed(p);
    }
    fix_bad_from = ~0u;
    /* Cut after frame 49: it plays up to there. */
    fix_video(path, 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
    assert(truncate(path, FRAME_OFFSET + 50 * 4 + 2) == 0);
    p = opened(1800);
    surface_video_player_play(p, 1, now);
    for (int n = 46; n < 50; n++) {
        turn(p, 40);
        assert(shown(p) == n && (n == 49 || status(p).state == SURFACE_VIDEO_READY));
    }
    turn(p, 40);
    assert(shown(p) == 49 && status(p).state == SURFACE_VIDEO_FAILED);
    assert(!strcmp(status(p).why, "The file is damaged."));
    closed(p);
    p = opened(1920);                                   /* paused near the cut */
    for (int i = 0; i < 5; i++) turn(p, 40);
    assert(shown(p) == 48 && status(p).state == SURFACE_VIDEO_READY);
    surface_video_player_seek(p, 0, 1);
    for (int i = 0; i < 3; i++) turn(p, 1);
    surface_video_player_play(p, 1, now);
    for (int i = 0; i < 20; i++) turn(p, 40);
    assert(shown(p) == 20 && status(p).playing);
    closed(p);
    p = opened(1960);                                   /* paused on the last */
    for (int i = 0; i < 5; i++) turn(p, 40);
    assert(shown(p) == 49 && status(p).state == SURFACE_VIDEO_READY);
    closed(p);
    fix_video(path, 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
    p = opened(0);                                      /* cut while it is open */
    assert(truncate(path, FRAME_OFFSET + 20 * 4 + 2) == 0);
    surface_video_player_play(p, 1, now);
    for (int i = 0; i < 30; i++) turn(p, 40);
    assert(shown(p) == 19 && status(p).state == SURFACE_VIDEO_FAILED);
    closed(p);
    assert(truncate(path, FRAME_OFFSET) == 0);          /* no frame at all */
    p = opened(0);
    assert(status(p).state == SURFACE_VIDEO_FAILED && shown(p) == -1);
    closed(p);
    fix_video(path, 100, 25, 40, 32, 16, SURFACE_VIDEO_H264);
}

/** @brief A full job table: the job is posted at a later turn. */
static void test_busy(void)
{
    surface_video_player_t *p;

    refuse = 1;
    p = surface_video_player_open(path, 64, 64, 0);
    assert(p && queued == 0);
    turn(p, 1);
    assert(status(p).state == SURFACE_VIDEO_OPENING);
    refuse = 0;
    for (int i = 0; i < 3; i++) turn(p, 1);
    assert(shown(p) == 0);
    closed(p);
    p = surface_video_player_open(path, 64, 64, 0);
    closed(p);                  /* before its first job ran */
}

/** @brief A worker thread beside the loop, with seeks, sizes and closes at
 *  any moment; the thread sanitizer watches the shared words. */
static void test_threads(void)
{
    unsigned seed = 7;

    fix_video(path, 200, 20, 5, 64, 36, SURFACE_VIDEO_H264);
    threads = 1;
    for (int round = 0; round < 40; round++) {
        surface_video_player_t *p = surface_video_player_open(path, 64, 64, 0);
        int turns = rand_r(&seed) % 200, last = -1;

        surface_video_player_loop(p, round & 1);
        surface_video_player_play(p, 1, now);
        for (int i = 0; i < turns; i++) {
            int r = rand_r(&seed) % 40;

            if (r == 0) { surface_video_player_seek(p, (uint32_t)rand_r(&seed) % 1100u, r & 1); last = -1; }
            if (r == 2) { surface_video_player_play(p, !status(p).playing, now); last = -1; }
            if (turn(p, 3) && !(round & 1) && !status(p).seeking) {
                assert(shown(p) > last);
                last = shown(p);
            }
            usleep(50);
        }
        surface_video_player_close(p);
        while (queued) { usleep(50); work(); }
        assert(fix_open == 0);
    }
    threads = 0;
}

int main(void)
{
    int fd = mkstemp(path);

    assert(fd >= 0);
    close(fd);
    test_render();
    test_play();
    test_keep();
    test_early();
    test_loop();
    test_seek();
    test_late(SURFACE_VIDEO_H264);
    test_late(SURFACE_VIDEO_JPEG);
    test_slow();
    test_stop();
    test_kept();
    test_gaps();
    test_refused();
    test_busy();
    test_threads();
    unlink(path);
    puts("video player: PASS");
    return 0;
}
