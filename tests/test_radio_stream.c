/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_radio_stream.c - Station stream tests
 *
 * Servers of the test answer as SHOUTcast, Icecast and the stations' web
 * servers do, in pieces of any size, on a clock the test moves.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/radio_stream.c"
#include "radio_fixture.h"

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Byte @p i of the sound a server sends. */
static uint8_t tone(uint32_t i) { return (uint8_t)(i * 7u + (i >> 8) * 3u + (i >> 16)); }

/** @brief Add sound, tones @p from to @p to, with a title after each
 *         @p every bytes of it: "One", "Two" and so on, then empty ones. */
static void play(answer_t *a, uint32_t from, uint32_t to, uint32_t every)
{
    static const char *const titles[] = {"StreamTitle='One';", "", "StreamTitle='Two - It's';StreamUrl='';",
                                         "StreamTitle='Caf\xe9';"};

    for (uint32_t i = from; i < to; i++) {
        a->bytes[a->n++] = tone(i);
        if (every && (i - from + 1) % every == 0) {
            uint32_t k = (i - from) / every;
            const char *t = k < 4 ? titles[k] : "";
            uint32_t sixteenths = ((uint32_t)strlen(t) + 15u) / 16u;

            a->bytes[a->n++] = (uint8_t)sixteenths;
            memset(a->bytes + a->n, 0, sixteenths * 16u);
            memcpy(a->bytes + a->n, t, strlen(t));
            a->n += sixteenths * 16u;
        }
    }
}

/** @brief Put what follows byte @p from of the answer in chunks. */
static void chunk(answer_t *a, uint32_t from)
{
    static uint8_t body[400000];
    uint32_t n = a->n - from, at = 0, size = 1;

    memcpy(body, a->bytes + from, n);
    a->n = from;
    while (at < n) {
        char head[32];
        uint32_t run = n - at < size ? n - at : size;

        snprintf(head, sizeof head, size & 1u ? "%x\r\n" : "%X;name=value\r\n", (unsigned)run);
        answers(a, head);
        memcpy(a->bytes + a->n, body + at, run);
        a->n += run;
        answers(a, "\r\n");
        at += run;
        size = size * 3u % 5003u;
    }
}

static surface_radio_status_t status(uint32_t id)
{
    surface_radio_status_t st;

    surface_radio_status(id, 0, &st);
    return st;
}

static void turns(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 50) {
        world.clock += 50;
        (void)surface_radio_step();
        assert(!world.locked);
    }
}

/** @brief Read and check the sound from tone @p *at on, up to @p most bytes. */
static uint32_t listen(uint32_t id, uint32_t *at, uint32_t most)
{
    uint8_t buf[3000];
    uint32_t done = 0;
    int32_t n;

    while (done < most && (n = surface_radio_read(id, buf, sizeof buf)) > 0) {
        for (int32_t i = 0; i < n; i++) assert(buf[i] == tone((*at)++));
        done += (uint32_t)n;
    }
    return done;
}

static uint32_t start(const char *url)
{
    char why[96] = "";
    uint32_t id = surface_radio_start(url, why, sizeof why);

    assert(id && !why[0]);
    return id;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Sound with titles in it, for every size of the pieces. */
static void test_titles(void)
{
    static const uint32_t pieces[] = {1, 2, 3, 17, 536, 1460};

    for (unsigned k = 0; k < sizeof pieces / sizeof *pieces; k++) {
        uint32_t id, at = 0, got = 0;
        surface_radio_status_t st;

        fresh();
        world.piece = pieces[k];
        answers(&answer[0], "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\nicy-br:128\r\n"
                        "ICY-NAME: Test FM\r\nicy-metaint: 8192\r\n\r\n");
        play(&answer[0], 0, 60000, 8192);
        id = start("http://radio.example/live.mp3?a=b");
        for (int i = 0; i < 300 && got + status(id).buffered < 60000; i++) {
            turns(50);
            got += listen(id, &at, 60000);
        }
        /* The last bytes stay under the start's threshold: they are there. */
        st = status(id);
        assert(got + st.buffered == 60000 && got >= 40000);
        assert(st.state == SURFACE_RADIO_ON && st.kbps == 128 && !strcmp(st.name, "Test FM"));
        assert(st.titles == 3 && !strcmp(st.title, "Caf\xc3\xa9"));
        surface_radio_stop(id);
        turns(50);
        assert(!world.open && status(id).state == SURFACE_RADIO_OFF);
    }
    assert(!strncmp(world.request, "GET /live.mp3?a=b HTTP/1.1\r\nHost: radio.example\r\n", 49));
    assert(strstr(world.request, "Icy-MetaData: 1\r\n") && world.port == 80);
}

/** @brief The title while it plays, one after the other. */
static void test_title_order(void)
{
    uint32_t id, got = 0;

    fresh();
    answers(&answer[0], "ICY 200 OK\r\nicy-metaint:1000\r\n\r\n");
    play(&answer[0], 0, 1000, 1000);
    id = start("http://192.168.1.9:8000/;stream");
    turns(300);
    assert(!world.lookups && world.port == 8000);       /* the address is a number */
    assert(strstr(world.request, "Host: 192.168.1.9:8000\r\n"));
    assert(status(id).titles == 1 && !strcmp(status(id).title, "One"));
    assert(surface_radio_read(id, (uint8_t[8]){0}, 8) == -1);   /* too little to begin */
    answer[0].n = 0;
    answers(&answer[0], "ICY 200 OK\r\nicy-metaint:1000\r\n\r\n");
    play(&answer[0], 0, 3000, 1000);
    turns(100);
    /* The second belongs to sound that was not read yet. */
    assert(status(id).titles == 1 && !strcmp(status(id).title, "One"));
    for (uint32_t i = answer[0].n; i < 60000; i++) answer[0].bytes[i] = 0;      /* sound and no titles */
    answer[0].n = 59000;
    turns(500);
    while (status(id).titles == 1 && surface_radio_read(id, (uint8_t[1]){0}, 1) == 1) got++;
    assert(got == 3000 && !strcmp(status(id).title, "Two - It's"));
    surface_radio_stop(id);
    turns(50);

    /* What the speaker still has to play comes before the title. */
    fresh();
    answers(&answer[0], "ICY 200 OK\r\nicy-br:128\r\nicy-metaint:15000\r\n\r\n");
    play(&answer[0], 0, 59000, 15000);
    id = start("http://192.168.1.9:8000/;stream");
    turns(1000);
    for (uint32_t ahead = 500, read = 0; read < 59000; read += 1000) {
        surface_radio_status_t st;

        surface_radio_status(id, ahead, &st);           /* 16 bytes a millisecond */
        assert(!strcmp(st.title, read < 45000 + 8000 ? "One" : "Two - It's"));
        assert(surface_radio_read(id, (uint8_t[1000]){0}, 1000) == 1000);
    }
    surface_radio_stop(id);
    turns(50);
}

/** @brief The chunked coding, around the titles and through them. */
static void test_chunked(void)
{
    static const uint32_t pieces[] = {1, 5, 1460};

    for (unsigned k = 0; k < 3; k++) {
        uint32_t id, at = 0, head;

        fresh();
        world.piece = pieces[k];
        answers(&answer[0], "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nicy-metaint: 1024\r\n\r\n");
        head = answer[0].n;
        play(&answer[0], 0, 50000, 1024);
        chunk(&answer[0], head);
        id = start("http://radio.example/");
        for (int i = 0; i < 3000 && status(id).buffered < 50000; i++) turns(50);
        assert(status(id).buffered == 50000 && listen(id, &at, 50000) == 50000);
        assert(status(id).titles == 3 && status(id).state == SURFACE_RADIO_ON);
        answers(&answer[0], "0\r\n\r\n");        /* the last chunk ends the stream */
        turns(400);
        assert(status(id).state == SURFACE_RADIO_LOST);
        surface_radio_stop(id);
        turns(50);
    }
}

/** @brief Moved within the server, to another one, in a circle, to https. */
static void test_moved(void)
{
    uint32_t id, at = 0;

    fresh();
    answers(&answer[0], "HTTP/1.1 302 Found\r\nLocation: /m/other/mp3_128?x=1\r\nContent-Type: text/html\r\n"
                    "Content-Length: 5\r\n\r\nMoved");
    answers(&answer[1], "HTTP/1.1 301 Moved\r\nlocation: http://node7.example:8080/a/LIVE.mp3\r\n\r\n");
    answers(&answer[2], "HTTP/1.1 200 OK\r\n\r\n");
    play(&answer[2], 0, 50000, 0);
    id = start("http://radio.example/start");
    turns(3000);
    assert(world.connections == 3 && world.port == 8080 && !strcmp(world.host, "node7.example"));
    assert(strstr(world.request, "GET /a/LIVE.mp3 HTTP/1.1\r\nHost: node7.example:8080\r\n"));
    assert(status(id).state == SURFACE_RADIO_ON && listen(id, &at, 50000) == 50000);

    fresh();
    for (int i = 0; i < 16; i++) answers(&answer[i], "HTTP/1.1 302 Found\r\nLocation: /round\r\n\r\n");
    id = start("http://radio.example/round");
    turns(5000);
    assert(status(id).state == SURFACE_RADIO_ERROR && strstr(status(id).why, "nowhere"));
    assert(world.connections == (int)HOPS + 1 && !world.open);

    fresh();
    answers(&answer[0], "HTTP/1.1 302 Found\r\nLocation: https://secure.example/live\r\n\r\n");
    id = start("http://radio.example/");
    turns(2000);
    assert(status(id).state == SURFACE_RADIO_ERROR && strstr(status(id).why, "secure"));
    assert(surface_radio_read(id, (uint8_t[8]){0}, 8) == 0);
}

/** @brief Answers that are no station's. */
static void test_refused(void)
{
    static const struct { const char *answer, *why; int tries; } cases[] = {
        {"HTTP/1.1 404 Not Found\r\n\r\n", "any more", 1},
        {"HTTP/1.1 403 Forbidden\r\n\r\n", "refuses", 1},
        {"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<html>", "page", 1},
        {"HTTP/1.1 200 OK\r\nContent-Type: audio/aacp\r\n\r\n", "AAC", 1},
        {"HTTP/1.1 503 Busy\r\n\r\n", "answer", (int)TRIES},
        {"SSH-2.0-OpenSSH_9.6\r\n", "answer", (int)TRIES},
    };

    for (unsigned k = 0; k < sizeof cases / sizeof *cases; k++) {
        uint32_t id;

        fresh();
        for (int i = 0; i < 16; i++) answers(&answer[i], cases[k].answer);
        id = start("http://radio.example/");
        turns(90000);
        assert(status(id).state == SURFACE_RADIO_ERROR && strstr(status(id).why, cases[k].why));
        assert(world.connections == cases[k].tries && !world.open);
    }
}

/** @brief A lost connection is made again, and the sound goes on. */
static void test_lost(void)
{
    uint32_t id, at = 0, got;

    fresh();
    answers(&answer[0], "HTTP/1.1 302 Found\r\nLocation: http://node1.example/live\r\n\r\n");
    answers(&answer[1], "HTTP/1.1 200 OK\r\n\r\n");
    play(&answer[1], 0, 50000, 0);
    answer[1].closes = 1;
    answer[2].refuses = 1;
    answers(&answer[3], "HTTP/1.1 200 OK\r\n\r\n");
    play(&answer[3], 50000, 120000, 0);
    id = start("http://radio.example/start");
    turns(1500);
    assert(world.connections == 2 && status(id).state == SURFACE_RADIO_LOST);
    got = listen(id, &at, 200000);
    assert(got == 50000);                       /* the sound it had plays on */
    turns(1500);
    assert(world.connections == 3 && !strcmp(world.host, "radio.example"));     /* from the start */
    turns(4000);
    assert(world.connections == 4 && status(id).state == SURFACE_RADIO_ON);
    assert(listen(id, &at, 200000) == 70000 && at == 120000);

    /* A server that falls silent counts as lost after a while. */
    turns(SILENT_MS - 4000);
    assert(status(id).state == SURFACE_RADIO_ON);
    turns(5000);
    assert(world.connections == 5);

    /* The pauses between tries grow from a second to sixteen. */
    fresh();
    for (int i = 0; i < 16; i++) answer[i].refuses = 1;
    id = start("http://radio.example/");
    for (int k = 2; k <= (int)TRIES; k++) {
        uint32_t since = world.clock;

        while (world.connections < k) turns(50);
        assert(k == 2 || world.clock - since >= 1000u << (k - 2));
        assert(world.clock - since <= (1000u << (k - 2)) + 500u);
    }
    turns(500);
    assert(status(id).state == SURFACE_RADIO_ERROR);

    /* A server that never takes the request counts as lost too. */
    fresh();
    for (int i = 0; i < 16; i++) answer[i].mute = 1;
    id = start("http://radio.example/");
    turns(200000);
    assert(status(id).state == SURFACE_RADIO_ERROR && world.connections == (int)TRIES);
}

static void test_no_network(void)
{
    uint32_t id;
    char why[96] = "";

    fresh();
    world.offline = 1;
    id = start("http://radio.example/");
    turns(5000);
    assert(!world.lookups && status(id).state == SURFACE_RADIO_LOOKUP);
    world.offline = 0;                          /* the board has just joined */
    answers(&answer[0], "HTTP/1.1 200 OK\r\n\r\n");
    turns(1000);
    assert(status(id).state == SURFACE_RADIO_ON);
    world.offline = 1;
    id = start("http://radio.example/");
    turns(ANSWER_MS + 200);
    assert(status(id).state == SURFACE_RADIO_ERROR && strstr(status(id).why, "network"));

    fresh();
    world.no_name = 1;
    id = start("http://no.example/");
    turns(90000);
    assert(status(id).state == SURFACE_RADIO_ERROR && strstr(status(id).why, "not found"));

    assert(!surface_radio_start("about:blank", why, sizeof why) && why[0]);
    assert(!surface_radio_start("", why, sizeof why));
}

/** @brief The ring: it fills and no further, the sound waits for a start,
 *         and another station begins with nothing of the one before. */
static void test_ring(void)
{
    uint32_t id, next, at = 0, got;

    fresh();
    answers(&answer[0], "HTTP/1.1 200 OK\r\nicy-br: 128\r\n\r\n");
    play(&answer[0], 0, 390000, 0);
    answers(&answer[1], "HTTP/1.1 200 OK\r\n\r\n");
    play(&answer[1], 0, 45000, 0);
    id = start("http://radio.example/");
    turns(3000);
    assert(status(id).buffered <= RING && status(id).buffered > RING - SEGMENT);
    turns(SILENT_MS + 5000);                    /* paused: a full ring is no silence */
    assert(status(id).state == SURFACE_RADIO_ON);
    got = listen(id, &at, 100000);
    turns(1000);
    got += listen(id, &at, 400000);
    turns(1000);
    got += listen(id, &at, 400000);
    assert(got + status(id).buffered == 390000 && status(id).buffered < START_MAX);
    turns(1000);
    assert(surface_radio_read(id, (uint8_t[8]){0}, 8) == -1);

    next = start("http://other.example/");
    assert(next != id && surface_radio_read(id, (uint8_t[8]){0}, 8) == 0);
    at = 0;
    turns(2000);
    assert(status(id).state == SURFACE_RADIO_OFF && status(next).state == SURFACE_RADIO_ON);
    assert(listen(next, &at, 100000) == 45000);
    surface_radio_stop(id);                     /* not the one that runs */
    assert(status(next).state == SURFACE_RADIO_ON);
    surface_radio_stop(next);
    assert(surface_radio_read(next, (uint8_t[8]){0}, 8) == 0);
    turns(50);
    assert(!world.open && !surface_radio_step());
}

/** @brief An empty ring is read on at once, unless the reader starved. */
static void test_dry(void)
{
    uint32_t id, at = 0;

    fresh();
    answers(&answer[0], "HTTP/1.1 200 OK\r\nicy-br: 128\r\n\r\n");
    play(&answer[0], 0, 50000, 0);
    id = start("http://radio.example/");
    turns(1000);
    assert(listen(id, &at, 100000) == 50000);
    assert(surface_radio_read(id, (uint8_t[8]){0}, 8) == -1);
    play(&answer[0], 50000, 50500, 0);
    turns(1000);
    assert(listen(id, &at, 100000) == 500);
    surface_radio_starved(id + 1);
    play(&answer[0], 50500, 51000, 0);
    turns(1000);
    assert(listen(id, &at, 100000) == 500);
    surface_radio_starved(id);
    play(&answer[0], 51000, 90000, 0);
    turns(1000);
    assert(status(id).buffered == 39000 && listen(id, &at, 100000) == 0);
    play(&answer[0], 90000, 91000, 0);          /* two and a half seconds */
    turns(1000);
    assert(listen(id, &at, 100000) == 40000);
    surface_radio_stop(id);
    turns(50);
}

int main(void)
{
    test_titles();
    test_title_order();
    test_chunked();
    test_moved();
    test_refused();
    test_lost();
    test_no_network();
    test_ring();
    test_dry();
    puts("radio stream: ok");
    return 0;
}
