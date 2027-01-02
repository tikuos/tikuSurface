/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * speaker.c - The desktop's use of the speaker
 *
 * Plays through /dev/speaker and /sys/audio/speaker, which every program on
 * the board can use, and hands the system sounds their backend.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "speaker.h"
#include "tiku_posix.h"
#include "tiku_sound.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define NODES "/sys/audio/speaker/"
/* A second of system sound may wait, so that a slow turn of the desktop does
 * not break it up; the kit closes the backend two seconds after its last
 * write, when all of it has been played. */
#define SOUNDS_AHEAD TIKU_SOUND_RATE

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/* The lock is held across the calls to the kernel, so that a player's open
 * on a worker and a system sound's write on the desktop's thread do not mix. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static surface_speaker_user_t owner;
static uint32_t written;   /* samples the desktop added since the start */
static int former = -1;    /* the volume before the owner set its own, or -1 */

/*---------------------------------------------------------------------------*/
/* KERNEL NODES                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Write @p n bytes to @p path as one value; 0, or an errno. */
static int put(const char *path, const void *bytes, size_t n)
{
    int fd = tiku_posix_open(path, O_WRONLY), err = 0;

    if (fd < 0) return errno ? errno : EIO;
    if (tiku_posix_write(fd, bytes, n) != (ssize_t)n) err = errno ? errno : EIO;
    (void)tiku_posix_close(fd);
    return err;
}

/** @brief Read the node @p path into @p text; 0, or -1. */
static int get(const char *path, char *text, size_t max)
{
    int fd = tiku_posix_open(path, O_RDONLY);
    ssize_t got;

    if (fd < 0) return -1;
    got = tiku_posix_read(fd, text, max - 1u);
    (void)tiku_posix_close(fd);
    if (got <= 0) return -1;
    text[got] = '\0';
    return 0;
}

static uint32_t count(const char *path)
{
    char text[24];

    return get(path, text, sizeof text) == 0 ? (uint32_t)strtoul(text, NULL, 10) : 0u;
}

static int running(void)
{
    char text[16];

    return get(NODES "state", text, sizeof text) == 0 && !strncmp(text, "running", 7);
}

/*---------------------------------------------------------------------------*/
/* THE SPEAKER                                                               */
/*---------------------------------------------------------------------------*/

int surface_speaker_present(void)
{
    char text[16];

    return get(NODES "state", text, sizeof text) == 0;
}

/** @brief Start the speaker, which nobody uses; 0, or an errno. */
static int start(unsigned rate)
{
    char text[12];
    int err;

    if (running()) return EBUSY;
    snprintf(text, sizeof text, "%u", rate);
    err = put(NODES "rate", text, strlen(text));
    if (err == 0) err = put(NODES "enable", "1", 1);
    written = 0;
    return err;
}

/** @brief Whether all the samples since the start are the desktop's. The
 *  count of the played is read on both sides of the waiting, since samples
 *  move from one to the other meanwhile. */
static int only_ours(void)
{
    uint32_t before = count(NODES "played"), waiting = count(NODES "buffered");
    uint32_t after = count(NODES "played");

    return written - (before + waiting) <= after - before;
}

int surface_speaker_open(surface_speaker_user_t user, unsigned rate)
{
    int err = 0;

    pthread_mutex_lock(&lock);
    if (owner == SURFACE_SPEAKER_PLAYER || owner == user) {
        err = EBUSY;
    } else {
        if (owner == SURFACE_SPEAKER_SOUNDS && running() && only_ours())
            (void)put(NODES "enable", "0", 1);
        owner = SURFACE_SPEAKER_FREE;
        err = start(rate);
        if (err == 0) owner = user;
    }
    pthread_mutex_unlock(&lock);
    return err;
}

int surface_speaker_write(surface_speaker_user_t user, const int16_t *pcm, size_t n)
{
    int err = EPERM;

    pthread_mutex_lock(&lock);
    if (owner == user) {
        err = put("/dev/speaker", pcm, n * sizeof *pcm);
        if (err == 0) written += (uint32_t)n;
    }
    pthread_mutex_unlock(&lock);
    return err;
}

long surface_speaker_waiting(surface_speaker_user_t user)
{
    long waiting = -1;

    pthread_mutex_lock(&lock);
    if (owner == user && running()) waiting = (long)count(NODES "buffered");
    pthread_mutex_unlock(&lock);
    return waiting;
}

void surface_speaker_hush(surface_speaker_user_t user)
{
    pthread_mutex_lock(&lock);
    if (owner == user) (void)put(NODES "enable", "0", 1);
    pthread_mutex_unlock(&lock);
}

/** @brief Write a percentage to the node @p path; 0, or an errno. */
static int set_percent(const char *path, unsigned percent)
{
    char text[12];

    snprintf(text, sizeof text, "%u", percent > 100u ? 100u : percent);
    return put(path, text, strlen(text));
}

static int set_volume(unsigned percent) { return set_percent(NODES "volume", percent); }

int surface_speaker_master(void)
{
    char text[12];

    return get(NODES "master", text, sizeof text) == 0 ? (int)strtol(text, NULL, 10) : -1;
}

int surface_speaker_set_master(unsigned percent) { return set_percent(NODES "master", percent); }

int surface_speaker_volume(surface_speaker_user_t user, unsigned percent)
{
    int err = EPERM;

    pthread_mutex_lock(&lock);
    if (owner == user) {
        if (former < 0) former = (int)count(NODES "volume");
        err = set_volume(percent);
    }
    pthread_mutex_unlock(&lock);
    return err;
}

void surface_speaker_close(surface_speaker_user_t user)
{
    pthread_mutex_lock(&lock);
    if (owner == user) {
        if (!running() || only_ours()) (void)put(NODES "enable", "0", 1);
        if (former >= 0) (void)set_volume((unsigned)former);
        former = -1;
        owner = SURFACE_SPEAKER_FREE;
    }
    pthread_mutex_unlock(&lock);
}

/*---------------------------------------------------------------------------*/
/* THE SYSTEM SOUNDS                                                         */
/*---------------------------------------------------------------------------*/

static int sounds_open(void *ctx, unsigned rate)
{
    (void)ctx;
    return surface_speaker_open(SURFACE_SPEAKER_SOUNDS, rate) == 0 ? 0 : -1;
}

/** @brief The samples a write may add, or -1 when the speaker is gone: the
 *  kit then writes, and the error ends the clip. */
static int sounds_room(void *ctx)
{
    long waiting = surface_speaker_waiting(SURFACE_SPEAKER_SOUNDS);

    (void)ctx;
    if (waiting < 0) return -1;
    return waiting < (long)SOUNDS_AHEAD ? (int)((long)SOUNDS_AHEAD - waiting) : 0;
}

static int sounds_write(void *ctx, const int16_t *pcm, size_t frames)
{
    int err = surface_speaker_write(SURFACE_SPEAKER_SOUNDS, pcm, frames);

    (void)ctx;
    return err == 0 ? (int)frames : err == EBUSY ? 0 : -1;
}

static void sounds_close(void *ctx)
{
    (void)ctx;
    surface_speaker_close(SURFACE_SPEAKER_SOUNDS);
}

static const tiku_sound_backend_t sounds = {
    .name = "speaker", .open = sounds_open, .room = sounds_room,
    .write = sounds_write, .close = sounds_close
};

const tiku_sound_backend_t *tiku_sound_host_backend(void)
{
    return surface_speaker_present() ? &sounds : NULL;
}
