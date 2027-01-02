/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * speaker_fixture.h - A speaker for the host tests
 *
 * Answers the POSIX calls on /dev/speaker and /sys/audio/speaker by the
 * rules of the kernel's service; the test moves the time.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_SPEAKER_FIXTURE_H_
#define SURFACE_SPEAKER_FIXTURE_H_

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define SPK_FD 100
#define SPK_RING 262144u
#define SPK_KEEP 2000000u

static const char *const spk_nodes[] = {
    "/dev/speaker", "/sys/audio/speaker/enable", "/sys/audio/speaker/rate",
    "/sys/audio/speaker/state", "/sys/audio/speaker/buffered",
    "/sys/audio/speaker/played", "/sys/audio/speaker/volume", "/sys/audio/speaker/master"
};
enum { SPK_DEV, SPK_ENABLE, SPK_RATE, SPK_STATE, SPK_BUFFERED, SPK_PLAYED, SPK_VOLUME, SPK_MASTER, SPK_NODES };

static struct {
    int absent, running, failed, enable_err;
    unsigned rate, volume, master, starts, stops, fds;
    uint32_t head, tail;
    uint32_t drift;           /**< played between a read of one count and the next */
    uint32_t trip;            /**< played during each call to the kernel */
    unsigned dry;             /**< times more was to play than waited */
    int16_t kept[SPK_KEEP];   /**< the samples written since the start */
} spk = {.rate = 16000, .volume = 70, .master = 100};

/** @brief Let @p n samples play, or what there is. */
static inline void spk_play(uint32_t n)
{
    uint32_t waiting = spk.head - spk.tail;

    spk.dry += n > waiting;
    spk.tail += n < waiting ? n : waiting;
}

/** @brief A descriptor for @p path, or -1 when it is not the speaker's. */
static inline int spk_open(const char *path, int flags)
{
    (void)flags;
    spk_play(spk.trip);
    for (int i = 0; i < SPK_NODES; i++) {
        if (strcmp(path, spk_nodes[i])) continue;
        if (spk.absent) break;
        spk.fds++;
        return SPK_FD + i;
    }
    errno = ENOENT;
    return -1;
}

static inline void spk_close(int fd)
{
    assert(fd >= SPK_FD && spk.fds > 0);
    spk_play(spk.trip);
    spk.fds--;
}

static inline ssize_t spk_read(int fd, void *buf, size_t n)
{
    spk_play(spk.trip);
    switch (fd - SPK_FD) {
    case SPK_STATE:
        return snprintf(buf, n, "%s\n", spk.failed ? "failed" : spk.running ? "running" : "idle");
    case SPK_BUFFERED: {
        int got = snprintf(buf, n, "%u\n", spk.head - spk.tail);
        spk_play(spk.drift);
        return got;
    }
    case SPK_PLAYED: {
        int got = snprintf(buf, n, "%u\n", spk.tail);
        spk_play(spk.drift);
        return got;
    }
    case SPK_VOLUME: return snprintf(buf, n, "%u\n", spk.volume);
    case SPK_MASTER: return snprintf(buf, n, "%u\n", spk.master);
    default: assert(0); return -1;
    }
}

static inline int spk_refuse(int err) { errno = err; return -1; }

static inline ssize_t spk_write(int fd, const void *buf, size_t n)
{
    const char *text = buf;

    spk_play(spk.trip);
    switch (fd - SPK_FD) {
    case SPK_DEV:
        assert(n > 0 && n % 2 == 0);
        if (!spk.running || spk.failed) return spk_refuse(EIO);
        if (n / 2 > SPK_RING - (spk.head - spk.tail)) return spk_refuse(EBUSY);
        assert(spk.head + n / 2 <= SPK_KEEP);
        memcpy(&spk.kept[spk.head], buf, n);
        spk.head += (uint32_t)(n / 2);
        return (ssize_t)n;
    case SPK_ENABLE:
        assert(n == 1 && (text[0] == '0' || text[0] == '1'));
        if (text[0] == '0') {
            spk.stops += spk.running;
            spk.running = spk.failed = 0;
            spk.head = spk.tail;
            return 1;
        }
        if (spk.enable_err) return spk_refuse(spk.enable_err);
        if (spk.running) return 1;
        spk.running = 1;
        spk.starts++;
        spk.head = spk.tail = 0;
        return 1;
    case SPK_VOLUME:
    case SPK_MASTER:
    case SPK_RATE: {
        char digits[8] = {0};

        assert(n < sizeof digits);
        memcpy(digits, buf, n);
        if (fd - SPK_FD != SPK_RATE) {
            assert(atoi(digits) >= 0 && atoi(digits) <= 100);
            *(fd - SPK_FD == SPK_VOLUME ? &spk.volume : &spk.master) = (unsigned)atoi(digits);
            return (ssize_t)n;
        }
        if (spk.running && (unsigned)atoi(digits) != spk.rate) return spk_refuse(EBUSY);
        spk.rate = (unsigned)atoi(digits);
        return (ssize_t)n;
    }
    default: assert(0); return -1;
    }
}

#endif
