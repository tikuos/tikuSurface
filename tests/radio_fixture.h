/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_fixture.h - Made-up servers for the tests of the radio
 *
 * A network whose connections are answered by answer[0], answer[1] and so on,
 * in their order, and a clock the test moves.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_RADIO_FIXTURE_H_
#define SURFACE_RADIO_FIXTURE_H_

#include "radio_stream.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/** @brief One answer of a server, in the order of the connections. */
typedef struct {
    uint8_t bytes[400000];
    uint32_t n;
    int closes;                 /* the server closes after it */
    int refuses;                /* no connection is made */
    int mute;                   /* the request is never taken */
} answer_t;

static answer_t answer[16];
static struct {
    uint32_t clock, piece, at;
    int offline, no_name, connections, open, lookups, locked, wakes, slow;
    char host[65], request[1024];
    uint16_t port;
    uint32_t request_n;
} world = {.piece = 1460};

static int t_lookup(const char *host, uint8_t ip[4])
{
    world.lookups++;
    snprintf(world.host, sizeof world.host, "%s", host);
    if (world.no_name) return -1;
    if (world.lookups % 3) return 0;
    memcpy(ip, "\x0a\x01\x02\x03", 4);
    return 1;
}

static int t_connect(const uint8_t ip[4], uint16_t port)
{
    assert(!world.open && (ip[0] == 10 || ip[0] == 192 || ip[0] == 130));
    world.port = port;
    world.open = 1;
    world.at = world.request_n = 0;
    world.connections++;
    return 0;
}

static answer_t *here(void)
{
    assert(world.connections > 0 && world.connections <= 16);
    return &answer[world.connections - 1];
}

static int t_connected(void) { assert(world.open); return here()->refuses ? -1 : 1; }

static int t_send(const void *bytes, uint16_t n)
{
    assert(world.open);
    if (here()->mute) return 0;
    if (n > 100) n = 100;
    memcpy(world.request + world.request_n, bytes, n);
    world.request_n += n;
    world.request[world.request_n] = '\0';
    return n;
}

static int t_receive(void *out, uint16_t max)
{
    answer_t *a = here();
    uint32_t n = a->n - world.at;

    assert(world.open && strstr(world.request, "\r\n\r\n"));
    if (!n) return a->closes ? -1 : 0;
    if (n > max) n = max;
    if (n > world.piece) n = world.piece;
    memcpy(out, a->bytes + world.at, n);
    world.at += n;
    return (int)n;
}

static void t_close(void) { world.open = 0; }
static uint32_t t_now(void) { return world.clock; }
static int t_online(void) { return !world.offline; }
static void t_lock(void) { assert(!world.locked); world.locked = 1; }
static void t_unlock(void) { assert(world.locked); world.locked = 0; }
static void t_wake(void) { world.wakes++; }

const surface_radio_net_t surface_radio_net = {
    t_lookup, t_connect, t_connected, t_send, t_receive, t_close, t_now, t_online, t_lock, t_unlock, t_wake
};

static void fresh(void)
{
    for (int i = 0; i < 16; i++) memset(&answer[i], 0, offsetof(answer_t, bytes) + 1), answer[i].n = 0,
        answer[i].closes = answer[i].refuses = answer[i].mute = 0;
    world.connections = world.lookups = world.offline = world.no_name = 0;
    world.piece = 1460;
}

static void answers(answer_t *a, const char *text)
{
    memcpy(a->bytes + a->n, text, strlen(text));
    a->n += (uint32_t)strlen(text);
}

/** @brief An answer that sends the test's song @p times, titled when
 *         @p title is not NULL, and "Second" after 64000 bytes. */
static inline void station(answer_t *a, const char *title, int times)
{
    static uint8_t song[30000];
    FILE *f = fopen(AUDIO_DATA "/ladder.mp3", "rb");
    size_t n = f ? fread(song, 1, sizeof song, f) : 0, sent = 0;

    assert(f && n > 20000 && n < sizeof song);
    fclose(f);
    answers(a, "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\nicy-br: 64\r\n");
    answers(a, title ? "icy-metaint: 8000\r\n\r\n" : "\r\n");
    while (times--)
        for (size_t i = 0; i < n; i++) {
            a->bytes[a->n++] = song[i];
            if (!title || ++sent % 8000) continue;
            a->bytes[a->n++] = sent == 8000 || sent == 64000 ? 4 : 0;
            if (sent != 8000 && sent != 64000) continue;
            memset(a->bytes + a->n, 0, 64);
            snprintf((char *)a->bytes + a->n, 64, "StreamTitle='%s';", sent == 8000 ? title : "Second");
            a->n += 64;
        }
    assert(a->n < sizeof a->bytes);
}

#endif
