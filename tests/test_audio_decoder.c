/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_audio_decoder.c - Sound decoder tests
 *
 * Every fixture of tests/data/audio has the same six half-second tones, 400
 * to 1400 Hz in steps of 200: what is decoded is checked by their pitch.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_decoder.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

/** @brief Bytes as a source: a file, or a stream that delivers @p piece
 *         bytes at most and then nothing for one call. */
typedef struct {
    const uint8_t *bytes;
    uint32_t size, at, piece;
    int dry;
} bytes_t;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static int16_t pcm[48000 * 10];
static uint32_t pcm_n;

static int32_t bytes_read(void *ctx, void *out, uint32_t max)
{
    bytes_t *b = ctx;
    uint32_t n = b->size - b->at;

    if (b->piece && (b->dry = !b->dry)) return SURFACE_AUDIO_WAIT;
    if (b->piece && max > b->piece) max = b->piece;
    if (n > max) n = max;
    memcpy(out, b->bytes + b->at, n);
    b->at += n;
    return (int32_t)n;
}

static int bytes_seek(void *ctx, uint32_t at)
{
    bytes_t *b = ctx;

    if (at > b->size) return -1;
    b->at = at;
    return 0;
}

static surface_audio_t *open_bytes(bytes_t *b, int *rc)
{
    surface_audio_source_t src = {bytes_read, b->piece ? NULL : bytes_seek, b, b->piece ? 0 : b->size, NULL};
    surface_audio_t *a = surface_audio_new(&src);

    assert(a);
    for (int i = 0; (*rc = surface_audio_open(a)) == SURFACE_AUDIO_WAIT; i++) assert(i < 100000);
    return a;
}

/** @brief Decode to the end, or to an error. @return the last code. */
static int drain(surface_audio_t *a)
{
    unsigned calls = 0;
    int32_t n;

    pcm_n = 0;
    while ((n = surface_audio_read(a, pcm + pcm_n, 2048)) > 0 || n == SURFACE_AUDIO_WAIT) {
        if (n > 0) pcm_n += (uint32_t)n;
        if (pcm_n + 2048 > sizeof pcm / sizeof *pcm) pcm_n = 0;     /* of a damaged file */
        assert(++calls < 1000000);
    }
    return n;
}

static uint8_t *load_file(const char *name, uint32_t *size)
{
    static uint8_t buf[65536];
    char path[256];
    FILE *f;

    snprintf(path, sizeof path, "%s/%s", AUDIO_DATA, name);
    f = fopen(path, "rb");
    assert(f);
    *size = (uint32_t)fread(buf, 1, sizeof buf, f);
    assert(*size > 0 && *size < sizeof buf);
    fclose(f);
    return buf;
}

/** @brief How strong @p hz is in the @p n samples at @p p. */
static double strength(const int16_t *p, uint32_t n, double hz, double rate)
{
    double re = 0, im = 0;

    for (uint32_t i = 0; i < n; i++) {
        re += p[i] * cos(2 * M_PI * hz * i / rate);
        im += p[i] * sin(2 * M_PI * hz * i / rate);
    }
    return sqrt(re * re + im * im) * 2 / n;
}

/** @brief The tone's step, 0 to 5, a quarter of a second around @p ms of
 *         the decoded samples, the first of which is at @p from ms. */
static int step_at(uint32_t ms, uint32_t from, uint32_t rate)
{
    uint32_t at = (uint32_t)((uint64_t)(ms - from) * rate / 1000), n = rate / 8;
    int best = 0;
    double most = 0;

    assert(at + n <= pcm_n);
    for (int i = 0; i < 6; i++) {
        double s = strength(pcm + at, n, 400 + 200 * i, rate);

        if (s > most) { most = s; best = i; }
    }
    assert(most > 6000 && most < 10000);        /* 8000 was put in */
    return best;
}

static void check_ladder(uint32_t from, uint32_t rate)
{
    for (int i = (int)(from / 500u) + 1; i < 6; i++) assert(step_at((uint32_t)i * 500 + 150, from, rate) == i);
}

/** @brief Whether the first tone begins with the first sample, as it was put
 *         in: what an encoder adds in front is left out. */
static void check_start(uint32_t rate)
{
    double sines = 0, cosines = 0;

    for (uint32_t i = 0; i < rate / 4u; i++) {
        double at = 2 * M_PI * 400 * (i + 1u) / rate;

        sines += pcm[i] * sin(at);
        cosines += pcm[i] * cos(at);
    }
    assert(fabs(atan2(cosines, sines)) < 0.3);      /* of a turn of 6.28 */
}

/** @brief A WAV file of the tones. */
static uint8_t *make_wav(uint32_t rate, unsigned channels, unsigned bits, int real, uint32_t *size)
{
    static uint8_t out[48000 * 3 * 8 + 64];
    uint32_t frames = rate * 3, width = bits / 8, data = frames * channels * width, n = 44;
    uint32_t words[] = {36 + data, 16, (channels << 16) | (real ? 3u : 1u), rate, rate * channels * width,
                        (bits << 16) | (channels * width), data};
    double ph = 0;

    assert(n + data <= sizeof out);
    memcpy(out, "RIFF", 4); memcpy(out + 4, &words[0], 4); memcpy(out + 8, "WAVEfmt ", 8);
    memcpy(out + 16, &words[1], 20); memcpy(out + 36, "data", 4); memcpy(out + 40, &words[6], 4);
    for (uint32_t i = 0; i < frames; i++) {
        ph += 2 * M_PI * (400 + 200 * (int)(i * 2 / rate)) / rate;
        for (unsigned c = 0; c < channels; c++, n += width) {
            double v = 8000.0 / 32768 * sin(ph);
            float f = (float)v;
            int32_t wide = (int32_t)(v * 2147483647.0);

            if (real) memcpy(out + n, &f, 4);
            else if (bits == 8) out[n] = (uint8_t)(128 + (wide >> 24));
            else memcpy(out + n, (uint8_t *)&wide + 4 - width, width);
        }
    }
    *size = n;
    return out;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

static const struct { const char *file, *format, *title, *artist; uint32_t rate; } fixtures[] = {
    {"ladder.mp3", "MP3", "Six steps", "Tiku tests", 44100},
    {"ladder-vbr.mp3", "MP3", "Six steps", "", 16000},
    {"ladder.ogg", "Ogg Vorbis", "Six steps", "Tiku tests", 44100},
    {"ladder.opus", "Opus", "Six steps", "Tiku tests", 48000},
    {"ladder.flac", "FLAC", "Six steps", "Tiku tests", 16000},
};
#define FIXTURES (sizeof fixtures / sizeof *fixtures)

/** @brief As a file: what it is, its length, its tones, and from the middle. */
static void test_files(void)
{
    for (unsigned i = 0; i < FIXTURES; i++) {
        bytes_t b = {0};
        const surface_audio_info_t *info;
        surface_audio_t *a;
        uint32_t from;
        int rc;

        b.bytes = load_file(fixtures[i].file, &b.size);
        a = open_bytes(&b, &rc);
        assert(rc == 0);
        info = surface_audio_info(a);
        assert(!strcmp(info->format, fixtures[i].format));
        assert(!strcmp(info->title, fixtures[i].title) && !strcmp(info->artist, fixtures[i].artist));
        assert(info->rate == fixtures[i].rate);
        assert(info->duration >= 2990 && info->duration <= 3010);
        assert(drain(a) == SURFACE_AUDIO_END);
        assert(pcm_n >= info->rate * 299u / 100u && pcm_n <= info->rate * 301u / 100u);
        assert(step_at(150, 0, info->rate) == 0);
        check_start(info->rate);
        check_ladder(0, info->rate);
        assert(surface_audio_seek(a, 1700) == 0 && drain(a) == SURFACE_AUDIO_END);
        /* An MP3 frame needs bytes of those before it, so the first ones are
         * silent or left out; the others begin where they are told to. */
        from = 3000u - (uint32_t)((uint64_t)pcm_n * 1000u / info->rate);
        assert(from >= 1690 && from <= (strcmp(fixtures[i].format, "MP3") ? 1710 : 1970));
        check_ladder(from, info->rate);
        assert(surface_audio_seek(a, 0) == 0 && drain(a) == SURFACE_AUDIO_END);
        assert(pcm_n >= info->rate * 299u / 100u);
        surface_audio_free(a);
    }
}

/** @brief A file whose bit rate varies is entered where its table says. */
static void test_seek_table(void)
{
    bytes_t b = {0};
    uint8_t *bytes = load_file("ladder-vbr.mp3", &b.size), *xing = NULL;
    surface_audio_t *a;
    int rc;

    for (uint32_t i = 0; i < 2000 && !xing; i++)
        if (!memcmp(bytes + i, "Xing", 4)) xing = bytes + i;
    assert(xing && (xing[7] & 7) == 7);         /* its frames, bytes and table */
    memset(xing + 16, 0, 90);                   /* nine tenths of it at the start */
    b.bytes = bytes;
    a = open_bytes(&b, &rc);
    assert(rc == 0 && surface_audio_seek(a, 2000) == 0);
    assert(surface_audio_read(a, pcm, 2048) >= 0 && drain(a) == SURFACE_AUDIO_END);
    assert(step_at(100, 0, surface_audio_info(a)->rate) == 0);
    surface_audio_free(a);
}

/** @brief As a stream, in pieces of 700 bytes with nothing between them. */
static void test_streams(void)
{
    for (unsigned i = 0; i < FIXTURES; i++) {
        bytes_t b = {.piece = 700};
        surface_audio_t *a;
        int rc;

        b.bytes = load_file(fixtures[i].file, &b.size);
        a = open_bytes(&b, &rc);
        if (!strcmp(fixtures[i].format, "FLAC")) {      /* only from a file */
            assert(rc == SURFACE_AUDIO_FAILED && strstr(surface_audio_why(a), "station"));
            surface_audio_free(a);
            continue;
        }
        assert(rc == 0 && surface_audio_info(a)->rate == fixtures[i].rate);
        assert(drain(a) == SURFACE_AUDIO_END);
        check_ladder(0, fixtures[i].rate);
        surface_audio_free(a);
    }
}

/** @brief A station that sends one file after the other: the length in front
 *         of each is not the station's. */
static void test_station_of_files(void)
{
    static const char *const names[] = {"ladder.mp3", "ladder.ogg", "ladder.opus"};

    for (int i = 0; i < 3; i++) {
        bytes_t b = {.piece = 700};
        const uint8_t *one = load_file(names[i], &b.size);
        uint8_t *three = malloc(3u * b.size);
        surface_audio_t *a;
        uint32_t rate;
        int rc;

        assert(three);
        for (int k = 0; k < 3; k++) memcpy(three + (size_t)k * b.size, one, b.size);
        b.bytes = three;
        b.size *= 3u;
        a = open_bytes(&b, &rc);
        assert(rc == 0 && !surface_audio_info(a)->duration);
        rate = surface_audio_info(a)->rate;
        assert(drain(a) == SURFACE_AUDIO_END);
        assert(pcm_n > rate * 89 / 10 && pcm_n < rate * 94 / 10);
        surface_audio_free(a);
        free(three);
    }
}

/** @brief Listening that begins in the middle of a broadcast. */
static void test_join(void)
{
    bytes_t b = {.piece = 700};
    surface_audio_t *a;
    int rc;

    b.bytes = load_file("ladder.mp3", &b.size);
    b.at = 9001;
    a = open_bytes(&b, &rc);
    assert(rc == 0 && drain(a) == SURFACE_AUDIO_END);
    assert(pcm_n > 44100 * 3 / 2 && pcm_n < 44100 * 5 / 2);
    surface_audio_free(a);
}

static void test_wav(void)
{
    static const struct { uint32_t rate; unsigned channels, bits; int real; uint32_t out; } kinds[] = {
        {8000, 1, 8, 0, 8000}, {44100, 2, 16, 0, 44100}, {48000, 1, 24, 0, 48000},
        {22050, 2, 32, 1, 22050}, {96000, 1, 16, 0, 48000},
    };

    for (unsigned i = 0; i < sizeof kinds / sizeof *kinds; i++) {
        bytes_t b = {0};
        surface_audio_t *a;
        int rc;

        b.bytes = make_wav(kinds[i].rate, kinds[i].channels, kinds[i].bits, kinds[i].real, &b.size);
        a = open_bytes(&b, &rc);
        assert(rc == 0 && surface_audio_info(a)->rate == kinds[i].out);
        assert(surface_audio_info(a)->duration == 3000);
        assert(drain(a) == SURFACE_AUDIO_END && pcm_n == kinds[i].out * 3);
        check_ladder(0, kinds[i].out);
        assert(surface_audio_seek(a, 1700) == 0 && drain(a) == SURFACE_AUDIO_END);
        check_ladder(1700, kinds[i].out);
        surface_audio_free(a);
    }
}

/** @brief What is no sound is refused with a sentence. */
static void test_refused(void)
{
    static uint8_t m4a[4096] = {0, 0, 0, 32, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '};
    static uint8_t aac[4096];
    static const char page[] = "<html><body>Not a sound</body></html>";
    const bytes_t none[] = {{.bytes = m4a, .size = sizeof m4a}, {.bytes = (const uint8_t *)page, .size = sizeof page},
                            {.bytes = aac, .size = sizeof aac}, {.bytes = m4a, .size = 0}};

    for (unsigned i = 0; i < sizeof none / sizeof *none; i++) {
        bytes_t b = none[i];
        surface_audio_t *a;
        int rc;

        a = open_bytes(&b, &rc);
        assert(rc == SURFACE_AUDIO_FAILED && strlen(surface_audio_why(a)) > 10);
        if (i == 0) assert(strstr(surface_audio_why(a), "AAC"));
        surface_audio_free(a);
    }
}

/** @brief A stream without end that holds no sound is given up. */
static void test_endless_noise(void)
{
    static uint8_t noise[1000000];
    bytes_t b = {.bytes = noise, .size = sizeof noise, .piece = 5000};
    surface_audio_t *a;
    int rc;

    memset(noise, 0x55, sizeof noise);
    a = open_bytes(&b, &rc);
    assert(rc == SURFACE_AUDIO_FAILED && b.at < 300000);
    surface_audio_free(a);
}

/** @brief Cut short and damaged files end, and read nothing but themselves. */
static void test_damaged(void)
{
    unsigned seed = 7;

    for (unsigned i = 0; i < FIXTURES; i++)
        for (unsigned round = 0; round < 24; round++) {
            bytes_t b = {.piece = round & 1u ? 1000u : 0u};
            uint8_t *bytes = load_file(fixtures[i].file, &b.size), *own;
            surface_audio_t *a;
            int rc;

            if (round % 3 == 0) b.size = b.size * (round + 1u) / 25u;
            own = malloc(b.size);               /* exact, for the sanitizer */
            assert(own);
            memcpy(own, bytes, b.size);
            for (unsigned k = 0; round % 3 && k < round; k++) {
                seed = seed * 1103515245u + 12345u;
                own[(seed >> 8) % b.size] ^= (uint8_t)(1u << (seed >> 4 & 7u));
            }
            b.bytes = own;
            a = open_bytes(&b, &rc);
            if (rc == 0) {
                (void)drain(a);
                if (!b.piece && surface_audio_seek(a, 1200) == 0) (void)drain(a);
            }
            surface_audio_free(a);
            free(own);
        }
}

static void test_text(void)
{
    char out[16];

    surface_audio_text(out, sizeof out, "Caf\xe9", 4);          /* Latin-1 */
    assert(!strcmp(out, "Caf\xc3\xa9"));
    surface_audio_text(out, sizeof out, "Caf\xc3\xa9", 5);      /* UTF-8 already */
    assert(!strcmp(out, "Caf\xc3\xa9"));
    surface_audio_text(out, sizeof out, "1234567890123\xc3\xa9\xc3\xa9", 17);
    assert(!strcmp(out, "1234567890123\xc3\xa9"));              /* no half character */
}

int main(void)
{
    test_files();
    test_seek_table();
    test_streams();
    test_station_of_files();
    test_join();
    test_wav();
    test_refused();
    test_endless_noise();
    test_damaged();
    test_text();
    puts("audio decoder: ok");
    return 0;
}
