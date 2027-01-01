/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_speaker.c - System sounds through the speaker
 *
 * Runs the sound kit over desktop/speaker.c and a speaker that follows the
 * kernel's rules, with other programs and a player beside it.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "speaker_fixture.h"
#include "../desktop/speaker.h"
#include "tiku_posix.h"
#include "tiku_sound.h"
#include <time.h>

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_posix_open(const char *path, int flags) { return spk_open(path, flags); }
ssize_t tiku_posix_read(int fd, void *buf, size_t n) { return spk_read(fd, buf, n); }
ssize_t tiku_posix_write(int fd, const void *buf, size_t n) { return spk_write(fd, buf, n); }
int tiku_posix_close(int fd) { spk_close(fd); return 0; }

static int64_t now_ms = 5000;

int __wrap_clock_gettime(clockid_t id, struct timespec *t)
{
    (void)id;
    t->tv_sec = (time_t)(now_ms / 1000);
    t->tv_nsec = (long)(now_ms % 1000) * 1000000;
    return 0;
}

/** @brief One turn of the desktop that takes @p ms milliseconds. */
static void turn(unsigned ms)
{
    tiku_sound_pump();
    now_ms += ms;
    if (spk.running) spk_play(spk.rate * ms / 1000u);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

enum { SECOND = TIKU_SOUND_RATE, LONG = 3 * SECOND };

int main(void)
{
    static int16_t clip[LONG], more[1000];
    const tiku_sound_backend_t *backend;

    for (int i = 0; i < LONG; i++) clip[i] = (int16_t)(i % 30000 + 1);

    /* No speaker, no backend: the kit stays silent. */
    spk.absent = 1;
    assert(!surface_speaker_present() && tiku_sound_host_backend() == NULL);
    spk.absent = 0;
    backend = tiku_sound_host_backend();
    assert(surface_speaker_present() && backend != NULL);

    /* A clip of three seconds: a second ahead at once, the whole of it in
     * order, and no more than a second ahead at any time. */
    tiku_sound_init(backend);
    tiku_sound_set_clip(TIKU_SOUND_STARTUP, clip, LONG);
    tiku_sound_play(TIKU_SOUND_STARTUP);
    turn(0);
    assert(spk.running && spk.starts == 1 && spk.rate == TIKU_SOUND_RATE && spk.head == SECOND);
    for (int i = 0; i < 200 && tiku_sound_playing(); i++) {
        turn(75);
        assert(spk.head - spk.tail <= SECOND);
    }
    assert(!tiku_sound_playing() && spk.head == LONG && !memcmp(spk.kept, clip, sizeof clip));

    /* The speaker stops two seconds after the last sample was handed over,
     * with all of them played. */
    for (int i = 0; i < 20; i++) turn(100);
    assert(spk.running && spk.tail == LONG);
    for (int i = 0; i < 3; i++) turn(100);
    assert(!spk.running && spk.stops == 1 && spk.fds == 0);

    /* A beep while another program plays is dropped, and its sound goes on. */
    spk.running = 1;
    spk.starts++;
    spk.head = spk.tail = 0;
    assert(spk_write(SPK_FD + SPK_DEV, more, sizeof more) > 0);
    tiku_sound_set_clip(TIKU_SOUND_BEEP, clip, 2000);
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(!tiku_sound_playing() && spk.head == 1000 && spk.running && spk.stops == 1);
    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == EBUSY);
    spk.running = 0;

    /* A program that adds samples while the kit holds the speaker keeps it:
     * after two seconds the kit lets go without a stop. */
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(spk.running && spk.head == 2000);
    assert(spk_write(SPK_FD + SPK_DEV, more, sizeof more) > 0);
    for (int i = 0; i < 25; i++) turn(100);
    assert(spk.running && spk.stops == 1);
    /* The next beep finds it in use. */
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(!tiku_sound_playing() && spk.head == 3000);
    spk.running = 0;

    /* Samples that play between the reads of two counts do not make the
     * stream look like another program's. */
    spk.drift = 30;
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    surface_speaker_close(SURFACE_SPEAKER_SOUNDS);
    assert(!spk.running && spk.stops == 2);
    spk.drift = 0;
    now_ms += 3000;
    turn(0);

    /* The speaker stopped by another program: the clip is dropped, and the
     * next one starts it again. */
    tiku_sound_set_clip(TIKU_SOUND_STARTUP, clip, LONG);
    tiku_sound_play(TIKU_SOUND_STARTUP);
    turn(100);
    assert(spk.running && tiku_sound_playing());
    assert(spk_write(SPK_FD + SPK_ENABLE, "0", 1) == 1);
    turn(0);
    assert(!tiku_sound_playing() && !spk.running);
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(spk.running && spk.head == 2000);

    /* A port that failed is stopped by the close, so that it can start. */
    spk.failed = 1;
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(!tiku_sound_playing() && !spk.running && !spk.failed);

    /* A player takes the speaker from a system sound, whose clip ends, and
     * keeps it from the next; closing it frees the speaker for both. */
    tiku_sound_play(TIKU_SOUND_STARTUP);
    turn(0);
    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == 0);
    assert(spk.running && spk.head == 0);
    turn(0);
    assert(!tiku_sound_playing() && spk.running && spk.head == 0);
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(!tiku_sound_playing() && spk.head == 0);
    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == EBUSY);
    assert(surface_speaker_write(SURFACE_SPEAKER_SOUNDS, more, 10) == EPERM);
    assert(surface_speaker_waiting(SURFACE_SPEAKER_SOUNDS) == -1);
    assert(surface_speaker_write(SURFACE_SPEAKER_PLAYER, more, 1000) == 0);
    assert(surface_speaker_waiting(SURFACE_SPEAKER_PLAYER) == 1000);
    surface_speaker_hush(SURFACE_SPEAKER_SOUNDS);
    assert(spk.running);
    surface_speaker_hush(SURFACE_SPEAKER_PLAYER);
    assert(!spk.running && surface_speaker_waiting(SURFACE_SPEAKER_PLAYER) == -1);
    surface_speaker_close(SURFACE_SPEAKER_PLAYER);
    tiku_sound_play(TIKU_SOUND_BEEP);
    turn(0);
    assert(spk.running && spk.head == 2000);

    /* A start the board refuses gives its errno and leaves the speaker free. */
    now_ms += 3000;
    turn(0);
    spk.enable_err = EIO;
    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == EIO);
    spk.enable_err = 0;
    assert(surface_speaker_open(SURFACE_SPEAKER_PLAYER, 16000) == 0);
    surface_speaker_close(SURFACE_SPEAKER_PLAYER);
    assert(spk.fds == 0);
    tiku_sound_free();
    puts("speaker: sounds, other programs, a player, refusals OK");
    return 0;
}
