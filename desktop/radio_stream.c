/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_stream.c - A station's sound over HTTP
 *
 * Asks for the stream, follows redirects, takes the titles out of the sound
 * (the ICY metadata of SHOUTcast and Icecast) and keeps the sound in a ring.
 * A lost connection is made again.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio_stream.h"
#include "audio_decoder.h"
#include "browser_http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define RING 262144u            /* a power of two: 16 s at 128 kbit/s */
#define PIECE 1024u             /* bytes copied under the lock at once */
#define SEGMENT 2048u           /* read from the connection at once */
#define TURN_BYTES 16384u       /* taken from the connection in one turn */
#define LINE_MAX 1024u          /* of a header; what follows is passed over */
#define HOPS 5u
#define ANSWER_MS 15000u        /* for an address, a connection or an answer */
#define SILENT_MS 20000u        /* without a byte a stream counts as lost */
#define TRIES 6u                /* in a row that gave no sound */
#define PAUSE_MS 1000u          /* before the second try, twice as long each time */
#define PAUSE_MAX_MS 16000u
#define START_MS 2500u          /* of sound to have before it is read */
#define START_MIN 24576u
#define START_MAX 131072u
#define KBPS_GUESS 128u

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

enum { IN_STATUS, IN_HEADERS, IN_SOUND };
enum { CHUNK_NONE, CHUNK_SIZE, CHUNK_DATA, CHUNK_END };

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static const surface_radio_net_t *const net = &surface_radio_net;

/* Shared, under the lock. */
static struct {
    uint32_t id;                /* the stream wanted, 0 for none */
    surface_browser_url_t url;
    surface_radio_status_t status;
    uint8_t *ring;              /* RING bytes of the desktop's heap while a stream is wanted */
    uint32_t head, tail;        /* of the ring: bytes put, bytes read */
    int filling;                /* nothing is read until enough is there */
    char next[160];             /* a title whose sound begins at next_at */
    uint32_t next_at;
    int coming;
} air;

/* The process's own. */
static struct {
    uint32_t id;                /* the stream it works on */
    surface_browser_url_t url;
    int state;
    unsigned hops, tries;
    uint32_t since, heard;      /* when the state began; the last bytes came */
    char request[640];
    uint16_t request_n, sent;
    /* the answer */
    int part, code, moved, chunked;
    char line[LINE_MAX], place[SURFACE_BROWSER_URL_MAX];
    uint32_t line_n;
    int chunk;
    uint32_t chunk_left;
    uint32_t every, until;      /* bytes of sound between two titles */
    uint32_t meta_left, meta_n;
    int in_meta;
    char meta[512];             /* a longer one is cut */
} work;
static uint32_t last_id;

/*---------------------------------------------------------------------------*/
/* STATES                                                                    */
/*---------------------------------------------------------------------------*/

static void enter(int state)
{
    work.state = state;
    work.since = net->now();
    net->lock();
    if (air.id == work.id) air.status.state = state;
    net->unlock();
}

static void give_up(const char *why)
{
    net->close();
    net->lock();
    if (air.id == work.id) snprintf(air.status.why, sizeof air.status.why, "%s", why);
    net->unlock();
    enter(SURFACE_RADIO_ERROR);
}

/** @brief The connection is gone: try again, or give up with @p why. */
static void lost(const char *why)
{
    net->close();
    if (++work.tries >= TRIES) give_up(why);
    else enter(SURFACE_RADIO_LOST);
}

/** @brief Ask for the stream at work.url. */
static void ask(void)
{
    const surface_browser_url_t *u = &work.url;
    char port[8] = "";
    int n;

    if (u->scheme != SURFACE_BROWSER_SCHEME_HTTP) {
        give_up("This station only offers a secure connection, which the radio does not use.");
        return;
    }
    if (u->port != 80u) snprintf(port, sizeof port, ":%u", (unsigned)u->port);
    n = snprintf(work.request, sizeof work.request,
                 "GET %s HTTP/1.1\r\nHost: %s%s\r\nUser-Agent: TikuRadio\r\nAccept: audio/*, */*\r\n"
                 "Icy-MetaData: 1\r\nConnection: close\r\n\r\n", u->path, u->host, port);
    work.request_n = (uint16_t)n;       /* the longest path and host fit */
    work.sent = 0;
    work.part = IN_STATUS;
    work.code = work.moved = work.chunked = work.in_meta = 0;
    work.chunk = CHUNK_NONE;
    work.line_n = work.every = work.until = work.meta_left = 0;
    work.place[0] = '\0';
    enter(SURFACE_RADIO_LOOKUP);
}

/*---------------------------------------------------------------------------*/
/* THE SOUND AND ITS TITLES                                                  */
/*---------------------------------------------------------------------------*/

/** @brief The room of the ring. */
static uint32_t room(void)
{
    uint32_t n;

    net->lock();
    n = RING - (air.head - air.tail);
    net->unlock();
    return n;
}

static void keep(const uint8_t *p, uint32_t n)
{
    while (n) {
        uint32_t at, run;

        net->lock();
        at = air.head % RING;
        run = RING - at < n ? RING - at : n;
        if (run > PIECE) run = PIECE;
        if (air.id == work.id) {
            memcpy(air.ring + at, p, run);
            air.head += run;
        }
        net->unlock();
        p += run;
        n -= run;
    }
}

/** @brief Show the title that waited; the lock is held. */
static void show_next(void)
{
    memcpy(air.status.title, air.next, sizeof air.status.title);
    air.status.titles++;
    air.coming = 0;
}

/** @brief Take the title out of "StreamTitle='...';". It is shown once the
 *         sound in front of it has been read, the first one at once. */
static void title(void)
{
    static const char key[] = "StreamTitle='";
    char text[sizeof air.status.title];
    const char *from, *to;

    work.meta[work.meta_n] = '\0';
    if ((from = strstr(work.meta, key)) == NULL) return;
    from += sizeof key - 1u;
    if ((to = strstr(from, "';")) == NULL) to = from + strlen(from);
    surface_audio_text(text, sizeof text, from, (size_t)(to - from));
    net->lock();
    if (air.id == work.id && strcmp(air.coming ? air.next : air.status.title, text)) {
        if (air.coming) show_next();
        memcpy(air.next, text, sizeof text);
        air.next_at = air.head;
        air.coming = 1;
        if (!air.status.titles) show_next();
    }
    net->unlock();
}

/** @brief Part the stream's bytes in sound and titles. */
static void sound(const uint8_t *p, uint32_t n)
{
    while (n) {
        uint32_t run;

        if (work.in_meta) {     /* the length in 16s, then the text */
            if (work.in_meta == 1) {
                work.meta_left = *p++ * 16u;
                n--;
                work.meta_n = 0;
                work.in_meta = 2;
            }
            run = n < work.meta_left ? n : work.meta_left;
            for (uint32_t i = 0; i < run && work.meta_n < sizeof work.meta - 1u; i++)
                work.meta[work.meta_n++] = (char)p[i];
            p += run;
            n -= run;
            work.meta_left -= run;
            if (work.meta_left) return;
            if (work.meta_n) title();
            work.in_meta = 0;
            work.until = work.every;
            continue;
        }
        run = work.every && work.until < n ? work.until : n;
        keep(p, run);
        p += run;
        n -= run;
        if (!work.every) return;
        work.until -= run;
        if (!work.until) work.in_meta = 1;
    }
}

/** @brief Take the chunked coding off. @return 0 after the last chunk, or
 *         for what is none. */
static int chunks(const uint8_t *p, uint32_t n)
{
    while (n) {
        if (work.chunk == CHUNK_DATA) {
            uint32_t run = n < work.chunk_left ? n : work.chunk_left;

            sound(p, run);
            p += run;
            n -= run;
            work.chunk_left -= run;
            if (!work.chunk_left) work.chunk = CHUNK_END;
            continue;
        }
        n--;
        if (*p++ != '\n') {
            if (work.line_n < 16u) work.line[work.line_n++] = (char)p[-1];
            continue;
        }
        if (work.chunk == CHUNK_SIZE) {
            char *end;

            work.line[work.line_n] = '\0';
            work.chunk_left = (uint32_t)strtoul(work.line, &end, 16);
            if (end == work.line || !work.chunk_left) return 0;
            work.chunk = CHUNK_DATA;
        } else {
            work.chunk = CHUNK_SIZE;
        }
        work.line_n = 0;
    }
    return 1;
}

/*---------------------------------------------------------------------------*/
/* THE ANSWER                                                                */
/*---------------------------------------------------------------------------*/

/** @brief The value of the header @p name on the line, or NULL. */
static const char *header(const char *name)
{
    size_t n = strlen(name);

    if (strncasecmp(work.line, name, n) || work.line[n] != ':') return NULL;
    for (n++; work.line[n] == ' ' || work.line[n] == '\t'; n++) { }
    return work.line + n;
}

/** @brief Read the line of the answer that is whole now.
 *  @return nonzero when the stream cannot go on. */
static int answer_line(void)
{
    const char *v;

    if (work.part == IN_STATUS) {       /* "HTTP/1.1 200 OK", or "ICY 200 OK" */
        v = strchr(work.line, ' ');
        work.code = v && (!strncmp(work.line, "HTTP/", 5) || !strncmp(work.line, "ICY", 3)) ?
                    atoi(v + 1) : 0;
        work.moved = surface_browser_http_is_redirect((uint16_t)work.code);
        work.part = IN_HEADERS;
        if (work.code == 200 || work.moved) return 0;
        if (work.code >= 500 || !work.code) lost("The station does not answer as a radio does.");
        else give_up(work.code == 404 || work.code == 410 ? "The station is not at this address any more." :
                     "The station refuses to be heard.");
        return 1;
    }
    if ((v = header("location")) != NULL) snprintf(work.place, sizeof work.place, "%s", v);
    if ((v = header("transfer-encoding")) != NULL && !strncasecmp(v, "chunked", 7)) work.chunked = 1;
    if ((v = header("icy-metaint")) != NULL) work.every = work.until = (uint32_t)strtoul(v, NULL, 10);
    net->lock();
    if (air.id == work.id) {
        if ((v = header("icy-name")) != NULL)
            surface_audio_text(air.status.name, sizeof air.status.name, v, strlen(v));
        if ((v = header("icy-br")) != NULL) air.status.kbps = (uint32_t)strtoul(v, NULL, 10);
    }
    net->unlock();
    if (!work.moved && (v = header("content-type")) != NULL &&
        (!strncasecmp(v, "audio/aac", 9) || !strncasecmp(v, "audio/x-aac", 11))) {
        give_up("The station sends AAC sound, which does not play here.");
        return 1;
    }
    if (!work.moved && v && !strncasecmp(v, "text/", 5)) {
        give_up("This address is a page, not a station's sound.");
        return 1;
    }
    return 0;
}

/** @brief The headers are over. @return nonzero when the stream does not go
 *         on over this connection. */
static int answered(void)
{
    surface_browser_url_t next;

    if (!work.moved) {
        work.part = IN_SOUND;
        work.chunk = work.chunked ? CHUNK_SIZE : CHUNK_NONE;
        enter(SURFACE_RADIO_ON);
        return 0;
    }
    net->close();
    if (++work.hops > HOPS || !surface_browser_url_resolve(&work.url, work.place, &next)) {
        give_up("The station's address leads nowhere.");
        return 1;
    }
    work.url = next;
    ask();
    return 1;
}

/** @brief Take @p n bytes from the server. @return nonzero when the
 *         connection is not to be read further. */
static int take(const uint8_t *p, uint32_t n)
{
    while (n && work.part != IN_SOUND) {
        char c = (char)*p++;

        n--;
        if (c != '\n') {
            if (c != '\r' && work.line_n < LINE_MAX - 1u) work.line[work.line_n++] = c;
            continue;
        }
        work.line[work.line_n] = '\0';
        if (work.line_n || work.part == IN_STATUS ? answer_line() : answered()) return 1;
        work.line_n = 0;
    }
    if (!n) return 0;
    work.tries = 0;
    if (work.chunk == CHUNK_NONE) {
        sound(p, n);
    } else if (!chunks(p, n)) {
        lost("The station stopped sending.");
        return 1;
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* THE PROCESS                                                               */
/*---------------------------------------------------------------------------*/

/** @brief Read what came. */
static void receive(void)
{
    static uint8_t bytes[SEGMENT];
    uint32_t taken = 0, now = net->now();

    while (taken < TURN_BYTES && room() >= sizeof bytes) {
        int n = net->receive(bytes, sizeof bytes);

        if (n < 0) {
            lost(work.part == IN_SOUND ? "The station stopped sending." :
                 "The station closed the connection.");
            return;
        }
        if (!n) break;
        taken += (uint32_t)n;
        if (take(bytes, (uint32_t)n)) return;
    }
    if (taken || room() < sizeof bytes) work.heard = now;
    if (now - work.heard > (work.part == IN_SOUND ? SILENT_MS : ANSWER_MS))
        lost("The station is silent.");
}

/** @brief Take up another stream, or none. */
static void change(void)
{
    net->lock();
    work.id = air.id;
    work.url = air.url;
    net->unlock();
    net->close();
    work.state = SURFACE_RADIO_OFF;
    work.hops = work.tries = 0;
    if (work.id) ask();
}

int surface_radio_step(void)
{
    uint32_t wanted, now;
    uint8_t ip[4];
    int rc;

    net->lock();
    wanted = air.id;
    net->unlock();
    if (wanted != work.id) change();
    now = net->now();
    switch (work.state) {
    case SURFACE_RADIO_LOOKUP:
        if (!net->online()) {
            if (now - work.since > ANSWER_MS)
                give_up("There is no network. Open Network in Settings.");
            break;
        }
        rc = surface_browser_parse_ipv4(work.url.host, ip) ? 1 : net->lookup(work.url.host, ip);
        if (rc > 0 && net->connect(ip, work.url.port) != 0) rc = -1;
        if (rc > 0) enter(SURFACE_RADIO_CONNECT);
        else if (rc < 0 || now - work.since > ANSWER_MS) lost("The station was not found.");
        break;
    case SURFACE_RADIO_CONNECT:
        rc = net->connected();
        if (rc > 0) {
            enter(SURFACE_RADIO_ANSWER);
            work.heard = now;
        } else if (rc < 0 || now - work.since > ANSWER_MS) {
            lost("The station does not answer.");
        }
        break;
    case SURFACE_RADIO_ANSWER:
    case SURFACE_RADIO_ON:
        if (work.sent < work.request_n) {
            rc = net->send(work.request + work.sent, (uint16_t)(work.request_n - work.sent));
            if (rc < 0 || now - work.since > ANSWER_MS) lost("The station closed the connection.");
            else work.sent = (uint16_t)(work.sent + rc);
            break;
        }
        receive();
        break;
    case SURFACE_RADIO_LOST: {
        uint32_t pause = PAUSE_MS << (work.tries - 1u);

        if (now - work.since < (pause < PAUSE_MAX_MS ? pause : PAUSE_MAX_MS)) break;
        net->lock();
        if (air.id == work.id) work.url = air.url;      /* a redirect may have run out */
        net->unlock();
        work.hops = 0;
        ask();
        break;
    }
    default:
        return 0;
    }
    return 1;
}

/*---------------------------------------------------------------------------*/
/* THE DESKTOP AND ITS WORKERS                                               */
/*---------------------------------------------------------------------------*/

uint32_t surface_radio_start(const char *text, char *why, size_t max)
{
    surface_browser_url_t url;
    uint8_t *ring = NULL;
    uint32_t id;

    if (!surface_browser_url_parse(text, &url) || url.scheme == SURFACE_BROWSER_SCHEME_ABOUT) {
        snprintf(why, max, "This is no address of a station.");
        return 0;
    }
    if (!air.ring && (ring = malloc(RING)) == NULL) {   /* only this loop sets it */
        snprintf(why, max, "There is not enough memory for the radio.");
        return 0;
    }
    net->lock();
    if (ring) air.ring = ring;
    if (!++last_id) last_id = 1;
    id = air.id = last_id;
    air.url = url;
    memset(&air.status, 0, sizeof air.status);
    air.status.state = SURFACE_RADIO_LOOKUP;
    air.head = air.tail = 0;
    air.filling = 1;
    air.coming = 0;
    net->unlock();
    net->wake();
    return id;
}

void surface_radio_stop(uint32_t id)
{
    uint8_t *ring = NULL;

    if (!id) return;
    net->lock();
    if (air.id == id) {
        air.id = 0;
        ring = air.ring;
        air.ring = NULL;
    }
    net->unlock();
    free(ring);
    net->wake();
}

/** @brief The size of @p ms of sound; the lock is held. */
static uint32_t bytes_of(uint32_t ms)
{
    return (uint32_t)((uint64_t)(air.status.kbps ? air.status.kbps : KBPS_GUESS) * ms / 8u);
}

void surface_radio_starved(uint32_t id)
{
    net->lock();
    if (air.id == id) air.filling = 1;
    net->unlock();
}

void surface_radio_status(uint32_t id, uint32_t ahead, surface_radio_status_t *out)
{
    uint32_t unheard;

    memset(out, 0, sizeof *out);
    if (!id) return;
    net->lock();
    if (air.id == id) {
        unheard = bytes_of(ahead);
        if (air.coming && (int32_t)(air.tail - unheard - air.next_at) >= 0) show_next();
        *out = air.status;
        out->buffered = air.head - air.tail;
    }
    net->unlock();
}

/** @brief The bytes to have before the first is read, and again after the
 *         reader starved. */
static uint32_t enough(void)
{
    uint32_t n = bytes_of(START_MS);

    return n < START_MIN ? START_MIN : n > START_MAX ? START_MAX : n;
}

int32_t surface_radio_read(uint32_t id, void *out, uint32_t max)
{
    uint32_t done = 0;
    int ended = 0;

    while (done < max && !ended) {
        uint32_t have, at, run;

        net->lock();
        have = air.head - air.tail;
        ended = air.id != id || (!have && air.status.state == SURFACE_RADIO_ERROR);
        if (air.filling && (have >= enough() || air.status.state == SURFACE_RADIO_ERROR)) air.filling = 0;
        at = air.tail % RING;
        run = RING - at < max - done ? RING - at : max - done;
        if (run > have) run = have;
        if (run > PIECE) run = PIECE;
        if (ended || air.filling) run = 0;
        if (run) memcpy((uint8_t *)out + done, air.ring + at, run);
        air.tail += run;
        net->unlock();
        if (!run) break;
        done += run;
    }
    return done ? (int32_t)done : ended ? 0 : -1;
}
