/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_video_file.c - Video file reader tests
 *
 * Builds MP4 and AVI files in memory and checks the frames the reader finds,
 * its reasons for refusing a file, and that damaged files are refused or
 * read within their bounds.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../desktop/video_file.c"
#include <assert.h>
#include <stdlib.h>

/*---------------------------------------------------------------------------*/
/* FILES IN MEMORY                                                           */
/*---------------------------------------------------------------------------*/

#define FRAMES 1000u
#define ROOM (1u << 20)

typedef struct { uint8_t *p; uint32_t n; } blob_t;

static uint64_t bytes_read;

/** @brief Hand out the file's bytes, from an allocation of its exact size. */
static int fetch(void *ctx, uint64_t at, void *out, uint32_t n)
{
    blob_t *b = ctx;
    assert(at + n <= b->n);
    memcpy(out, b->p + at, n);
    bytes_read += n;
    return 0;
}

static void raw(blob_t *b, const void *p, uint32_t n)
{
    assert(b->n + n <= ROOM);
    if (p) memcpy(b->p + b->n, p, n);
    else memset(b->p + b->n, 0, n);
    b->n += n;
}
static void w32(blob_t *b, uint32_t v)
{
    uint8_t p[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    raw(b, p, 4);
}
static void l32(blob_t *b, uint32_t v)
{
    uint8_t p[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    raw(b, p, 4);
}
/** @brief Start a box or chunk; close() writes its size. */
static uint32_t box(blob_t *b, const char *type) { w32(b, 0); raw(b, type, 4); return b->n - 8; }
static void close_box(blob_t *b, uint32_t at)
{
    uint32_t end = b->n;
    b->n = at; w32(b, end - at); b->n = end;
}
static uint32_t chunk(blob_t *b, const char *type) { raw(b, type, 4); l32(b, 0); return b->n - 8; }
static void close_chunk(blob_t *b, uint32_t at)
{
    uint32_t end = b->n;
    b->n = at + 4; l32(b, end - at - 8); b->n = end;
    if ((end - at) & 1) raw(b, NULL, 1);
}

/*---------------------------------------------------------------------------*/
/* PARAMETER SETS                                                            */
/*---------------------------------------------------------------------------*/

typedef struct { uint8_t p[64]; uint32_t bits; } put_t;
static void put(put_t *b, uint32_t v, unsigned n)
{
    while (n--) { if (v >> n & 1) b->p[b->bits >> 3] |= (uint8_t)(0x80 >> (b->bits & 7)); ++b->bits; }
}
static void ue(put_t *b, uint32_t v)
{
    unsigned n = 0;
    while ((v + 1) >> (n + 1)) ++n;
    put(b, 0, n); put(b, v + 1, n + 1);
}

/** @brief What a test changes in an otherwise plain video. */
typedef struct {
    const char *codec;
    int profile, conforms, fields, cabac, groups, weighted, wide, vary, sound;
    int escape, sets;       /* a header with an escape; copies of the first set */
} make_t;

/** @brief 640 x 360 in 40 x 23 macroblocks. */
static uint32_t make_sps(uint8_t *out, const make_t *m)
{
    put_t b = {0};
    put(&b, 0x67, 8); put(&b, (uint32_t)m->profile, 8); put(&b, m->conforms ? 0xc0 : 0, 8);
    if (m->escape) { put(&b, 0, 8); put(&b, 3, 8); ue(&b, 127); }   /* 00 00 03 01 */
    else { put(&b, 30, 8); ue(&b, 0); }
    ue(&b, 0); ue(&b, 2); ue(&b, 1); put(&b, 0, 1);
    ue(&b, 39); ue(&b, 22); put(&b, !m->fields, 1); if (m->fields) put(&b, 0, 1);
    put(&b, 1, 1); put(&b, 1, 1); ue(&b, 0); ue(&b, 0); ue(&b, 0); ue(&b, 4); put(&b, 0, 1); put(&b, 1, 1);
    memcpy(out, b.p, (b.bits + 7) / 8);
    return (b.bits + 7) / 8;
}
static uint32_t make_pps(uint8_t *out, const make_t *m)
{
    put_t b = {0};
    put(&b, 0x68, 8); ue(&b, 0); ue(&b, 0); put(&b, (uint32_t)m->cabac, 1); put(&b, 0, 1); ue(&b, (uint32_t)m->groups);
    ue(&b, 0); ue(&b, 0); put(&b, (uint32_t)m->weighted, 1); put(&b, 0, 2); ue(&b, 0); ue(&b, 0); ue(&b, 0);
    put(&b, 4, 3); put(&b, 1, 1);
    memcpy(out, b.p, (b.bits + 7) / 8);
    return (b.bits + 7) / 8;
}

/*---------------------------------------------------------------------------*/
/* THE VIDEOS                                                                */
/*---------------------------------------------------------------------------*/

/* Frame n: its size, its first byte after the unit length, whether it is a
 * key and how long it lasts. */
static uint32_t frame_bytes(uint32_t n) { return n % 97 == 5 ? 0 : 9 + n * 7 % 60; }
static int frame_key(uint32_t n) { return n == 0 || n % 48 == 1; }
static uint32_t frame_lasts(const make_t *m, uint32_t n) { return m->vary && n >= 700 ? 200 : 100; }
/* Chunks hold 3 frames up to chunk 100 and 7 after it. */
static uint32_t chunk_frames(uint32_t c) { return c < 100 ? 3 : 7; }

static void put_frame(blob_t *b, uint32_t n)
{
    uint32_t size = frame_bytes(n);
    if (!size) return;
    w32(b, size - 4);
    for (uint32_t i = 4; i < size; ++i) raw(b, &(uint8_t){(uint8_t)(n + i)}, 1);
}

static blob_t shrink(blob_t b)
{
    uint8_t *exact = malloc(b.n);
    assert(exact);
    memcpy(exact, b.p, b.n);
    free(b.p);
    b.p = exact;
    return b;
}

static blob_t make_mp4(const make_t *m)
{
    blob_t b = {malloc(ROOM), 0};
    uint32_t at[FRAMES], chunks = 0, sizes[4], n = 0;
    uint8_t unit[64];
    uint32_t t = box(&b, "ftyp"); raw(&b, "isom\0\0\0\0", 8); close_box(&b, t);
    t = box(&b, "mdat");
    while (n < FRAMES) {
        raw(&b, "sound", 5);
        at[chunks] = b.n;
        for (uint32_t i = 0; i < chunk_frames(chunks) && n < FRAMES; ++i) put_frame(&b, n++);
        ++chunks;
    }
    close_box(&b, t);
    uint32_t moov = box(&b, "moov");
    if (m->sound) {
        uint32_t trak = box(&b, "trak"), mdia = box(&b, "mdia"), h = box(&b, "hdlr");
        raw(&b, NULL, 8); raw(&b, "soun", 4); raw(&b, NULL, 12);
        close_box(&b, h); close_box(&b, mdia); close_box(&b, trak);
    }
    uint32_t trak = box(&b, "trak"), mdia = box(&b, "mdia");
    t = box(&b, "mdhd"); w32(&b, 0); w32(&b, 0); w32(&b, 0); w32(&b, 2400); w32(&b, FRAMES * 100); w32(&b, 0); close_box(&b, t);
    t = box(&b, "hdlr"); raw(&b, NULL, 8); raw(&b, "vide", 4); raw(&b, NULL, 13); close_box(&b, t);
    sizes[0] = box(&b, "minf"); sizes[1] = box(&b, "stbl");
    t = box(&b, "stsd"); w32(&b, 0); w32(&b, 1);
    uint32_t entry = box(&b, m->codec); raw(&b, NULL, 24); w32(&b, 640u << 16 | 360); raw(&b, NULL, 50);
    if (!strcmp(m->codec, "avc1")) {
        uint32_t c = box(&b, "avcC"), len;
        uint8_t sets = (uint8_t)(m->sets ? m->sets : 1);
        raw(&b, "\1\x42\xc0\x1e\xff", 5); raw(&b, &(uint8_t){(uint8_t)(0xe0 | sets)}, 1);
        memset(unit, 0, sizeof unit);
        len = make_sps(unit, m);
        if (sets > 1) len = 14;
        while (sets--) { raw(&b, &(uint8_t[2]){0, (uint8_t)len}, 2); raw(&b, unit, len); }
        raw(&b, "\1", 1);
        len = make_pps(unit, m); raw(&b, &(uint8_t[2]){0, (uint8_t)len}, 2); raw(&b, unit, len);
        close_box(&b, c);
    }
    close_box(&b, entry); close_box(&b, t);
    t = box(&b, "stts"); w32(&b, 0);
    if (m->vary) { w32(&b, 2); w32(&b, 700); w32(&b, 100); w32(&b, FRAMES - 700); w32(&b, 200); }
    else { w32(&b, 1); w32(&b, FRAMES); w32(&b, 100); }
    close_box(&b, t);
    uint32_t keys = 0;
    t = box(&b, "stss"); w32(&b, 0); w32(&b, 0);
    for (n = 0; n < FRAMES; ++n) if (frame_key(n)) { w32(&b, n + 1); ++keys; }
    close_box(&b, t);
    uint32_t end = b.n; b.n = t + 12; w32(&b, keys); b.n = end;
    t = box(&b, "stsc"); w32(&b, 0); w32(&b, 2);
    w32(&b, 1); w32(&b, 3); w32(&b, 1); w32(&b, 101); w32(&b, 7); w32(&b, 1); close_box(&b, t);
    t = box(&b, "stsz"); w32(&b, 0); w32(&b, 0); w32(&b, FRAMES);
    for (n = 0; n < FRAMES; ++n) w32(&b, frame_bytes(n));
    close_box(&b, t);
    t = box(&b, m->wide ? "co64" : "stco"); w32(&b, 0); w32(&b, chunks);
    for (n = 0; n < chunks; ++n) { if (m->wide) w32(&b, 0); w32(&b, at[n]); }
    close_box(&b, t);
    close_box(&b, sizes[1]); close_box(&b, sizes[0]); close_box(&b, mdia); close_box(&b, trak); close_box(&b, moov);
    return shrink(b);
}

static blob_t make_avi(const make_t *m, int absolute)
{
    blob_t b = {malloc(ROOM), 0};
    uint32_t at[FRAMES], size[FRAMES];
    uint8_t unit[64];
    uint32_t riff = chunk(&b, "RIFF"); raw(&b, "AVI ", 4);
    uint32_t hdrl = chunk(&b, "LIST"); raw(&b, "hdrl", 4);
    uint32_t t = chunk(&b, "avih"); raw(&b, NULL, 56); close_chunk(&b, t);
    if (m->sound) {
        uint32_t strl = chunk(&b, "LIST"); raw(&b, "strl", 4);
        t = chunk(&b, "strh"); raw(&b, "auds", 4); raw(&b, NULL, 52); close_chunk(&b, t);
        close_chunk(&b, strl);
    }
    uint32_t strl = chunk(&b, "LIST"); raw(&b, "strl", 4);
    t = chunk(&b, "strh"); raw(&b, "vids", 4); raw(&b, m->codec, 4); raw(&b, NULL, 12);
    l32(&b, 1001); l32(&b, 30000); raw(&b, NULL, 28); close_chunk(&b, t);
    t = chunk(&b, "strf"); l32(&b, 40); l32(&b, 640); l32(&b, 360); l32(&b, 24u << 16 | 1);
    raw(&b, m->codec, 4); raw(&b, NULL, 20); close_chunk(&b, t);
    close_chunk(&b, strl); close_chunk(&b, hdrl);
    uint32_t movi = chunk(&b, "LIST"); raw(&b, "movi", 4);
    for (uint32_t n = 0; n < FRAMES; ++n) {
        if (m->sound) { t = chunk(&b, "00wb"); raw(&b, "abc", 3); close_chunk(&b, t); }
        at[n] = b.n - (absolute ? 0 : movi + 8);
        t = chunk(&b, m->sound ? "01dc" : "00dc");
        if (!n) {
            raw(&b, "\0\0\0\1", 4); raw(&b, unit, make_sps(unit, m));
            raw(&b, "\0\0\0\1", 4); raw(&b, unit, make_pps(unit, m)); raw(&b, "\0\0\1\x65", 4);
        }
        put_frame(&b, n);
        size[n] = b.n - t - 8;
        close_chunk(&b, t);
    }
    close_chunk(&b, movi);
    t = chunk(&b, "idx1");
    for (uint32_t n = 0; n < FRAMES; ++n) {
        if (m->sound) { raw(&b, "00wb", 4); l32(&b, 16); l32(&b, 0); l32(&b, 3); }
        if (m->sound) { raw(&b, "02dc", 4); l32(&b, 16); l32(&b, 0); l32(&b, 3); }
        raw(&b, m->sound ? "01dc" : "00dc", 4); l32(&b, frame_key(n) ? 16 : 0); l32(&b, at[n]); l32(&b, size[n]);
    }
    close_chunk(&b, t); close_chunk(&b, riff);
    return shrink(b);
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

static surface_video_file_t file;
static char why[160];

static int open_blob(blob_t *b)
{
    surface_video_source_t s = {fetch, b, b->n};
    return surface_video_open(&file, &s, why, sizeof why);
}

/** @brief Check frame @p n of a video made above, asked for in any order. */
static void check_frame(blob_t *b, const make_t *m, uint32_t n)
{
    surface_video_frame_t f;
    assert(!surface_video_frame(&file, n, &f));
    uint32_t each = file.avi ? 1001 : frame_lasts(m, n);
    uint64_t time = file.avi ? (uint64_t)n * 1001 : n <= 700 || !m->vary ? n * 100u : 70000 + (n - 700) * 200u;
    assert(f.time == time && f.duration == each);
    assert(f.key == (file.codec == SURFACE_VIDEO_JPEG && file.avi ? 1 : frame_key(n)));
    if (!file.avi || n) assert(f.bytes == frame_bytes(n));
    if (f.bytes && (!file.avi || n)) assert(b->p[f.offset + 4] == (uint8_t)(n + 4));
    assert(surface_video_frame_at(&file, f.time) == n);
    assert(surface_video_frame_at(&file, f.time + f.duration - 1) == n);
    uint32_t key = n;
    while (file.codec == SURFACE_VIDEO_H264 && !frame_key(key)) --key;
    assert(surface_video_key_before(&file, n) == key);
}

static void test_frames(const make_t *m, blob_t b)
{
    bytes_read = 0;
    assert(!open_blob(&b));
    assert(file.width == 640 && file.height == 360 && file.frames == FRAMES);
    if (file.codec == SURFACE_VIDEO_H264) assert(file.coded_w == 640 && file.coded_h == 368);
    for (uint32_t n = 0; n < FRAMES; ++n) check_frame(&b, m, n);
    srand(7);
    for (unsigned i = 0; i < 4000; ++i) check_frame(&b, m, (uint32_t)rand() % FRAMES);
    surface_video_frame_t f;
    assert(surface_video_frame(&file, FRAMES, &f));
    assert(surface_video_frame_at(&file, UINT64_MAX / 2) == FRAMES - 1);
    assert(surface_video_key_before(&file, UINT32_MAX) == surface_video_key_before(&file, FRAMES - 1));
    free(b.p);
}

/** @brief In order, a table is read once: about its size and no more. */
static void test_reading_is_bounded(void)
{
    make_t m = {.codec = "avc1", .profile = 66};
    surface_video_frame_t f;
    blob_t b = make_mp4(&m);
    bytes_read = 0;
    assert(!open_blob(&b));
    assert(bytes_read < 2048);
    bytes_read = 0;
    for (uint32_t n = 0; n < FRAMES; ++n) assert(!surface_video_frame(&file, n, &f));
    assert(bytes_read < 3 * SURFACE_VIDEO_WINDOW + FRAMES * 4 + 400 * 4);
    free(b.p);
}

static void test_start_codes(void)
{
    make_t m = {.codec = "avc1", .profile = 66};
    blob_t b = make_mp4(&m);
    uint8_t two[] = {0, 0, 0, 2, 0x65, 9, 0, 0, 0, 1, 0x41}, bad[] = {0, 0, 0, 9, 1, 2};
    assert(!open_blob(&b));
    assert(!surface_video_start_codes(&file, two, sizeof two));
    assert(!memcmp(two, "\0\0\0\1\x65\x09\0\0\0\1\x41", sizeof two));
    assert(surface_video_start_codes(&file, bad, sizeof bad) == -1);
    assert(surface_video_start_codes(&file, bad, 3) == -1);
    assert(file.config_bytes > 8 && !memcmp(file.config, "\0\0\0\1\x67", 5));
    free(b.p);
}

static void test_kept(void)
{
    /* The slice after a delimiter and a message decides, not the first unit. */
    uint8_t kept[] = {0, 0, 0, 1, 0x09, 0x10, 0, 0, 0, 1, 0x06, 5, 0, 0, 1, 0x41, 0x9a};
    uint8_t passed[] = {0, 0, 0, 1, 0x67, 66, 0, 0, 1, 0x68, 1, 0, 0, 0, 1, 0x01, 0x9a};
    uint8_t key[] = {0, 0, 1, 0x65};
    assert(surface_video_kept(kept, sizeof kept));
    assert(!surface_video_kept(passed, sizeof passed));
    assert(surface_video_kept(key, sizeof key));
    assert(!surface_video_kept(key, 3));
    assert(!surface_video_kept(kept, 12));
    assert(!surface_video_kept(kept, 0));
}

static void refused(blob_t b, const char *reason)
{
    assert(open_blob(&b) == -1);
    if (!strstr(why, reason)) { fprintf(stderr, "'%s' lacks '%s'\n", why, reason); abort(); }
    free(b.p);
}

static void test_refusals(void)
{
    make_t base = {.codec = "avc1", .profile = 66}, m;
#define WITH(...) (m = base, __VA_ARGS__, make_mp4(&m))
    refused(WITH(m.profile = 100), "in the high profile");
    refused(WITH(m.profile = 77), "in the main profile");
    refused(WITH(m.fields = 1), "interlaced");
    refused(WITH(m.cabac = 1), "CABAC");
    refused(WITH(m.groups = 1), "grouped slices");
    refused(WITH(m.weighted = 1), "weighted prediction");
    refused(WITH(m.codec = "hvc1"), "H.265");
    refused(WITH(m.codec = "vp09"), "VP9");
    refused(WITH(m.codec = "av01"), "AV1");
    refused(WITH(m.codec = "zz\1z"), "This video is zz?z.");
    blob_t b = WITH(m.profile = 77, m.conforms = 1);
    assert(!open_blob(&b));
    free(b.p);
    m = (make_t){.codec = "DIVX", .profile = 66};
    refused(make_avi(&m, 0), "This video is DIVX.");
    m = (make_t){.codec = "H264", .profile = 100};
    refused(make_avi(&m, 0), "in the high profile");
    b = (blob_t){malloc(20), 20};
    memcpy(b.p, "This is a text file.", 20);
    refused(b, "not an MP4, MOV or AVI video");
    b = (blob_t){malloc(3), 3};
    memcpy(b.p, "abc", 3);
    refused(b, "could not be read");
    b = make_mp4(&base);
    b.n -= 20000;
    b = shrink(b);
    refused(b, "no index");
}

/** @brief Where @p text starts in a file. */
static uint32_t where(const blob_t *b, const char *text)
{
    uint32_t at = 0;
    while (memcmp(b->p + at, text, 4)) { ++at; assert(at + 4 <= b->n); }
    return at;
}

/** @brief One field of the index changed: @p v at @p skip bytes after the
 *  name @p type. */
static blob_t with_field(blob_t b, const char *type, uint32_t skip, uint32_t v)
{
    uint32_t end = b.n;
    b.n = where(&b, type) + 4 + skip;
    w32(&b, v);
    b.n = end;
    return b;
}

static void test_wrong_fields(void)
{
    make_t m = {.codec = "avc1", .profile = 66}, avi = {.codec = "MJPG"};
    surface_video_frame_t f;
    refused(with_field(make_mp4(&m), "stco", 4, 5000), "index is damaged");
    refused(with_field(make_mp4(&m), "stsz", 8, 5000), "index is damaged");
    refused(with_field(make_mp4(&m), "stsz", 8, 0), "fragments");
    refused(with_field(make_mp4(&m), "mdhd", 12, 0), "index is damaged");
    refused(with_field(make_mp4(&m), "stts", 8, 0), "index is damaged");
    refused(with_field(make_mp4(&m), "minf", UINT32_MAX - 7, 4), "index is damaged");
    refused(with_field(make_mp4(&m), "stco", UINT32_MAX - 7, 4), "index is damaged");
    refused(with_field(make_mp4(&m), "moov", UINT32_MAX - 7, 1u << 20), "no index");
    refused(with_field(make_avi(&avi, 0), "MJPG", 12, 0), "index is damaged");
    refused(with_field(make_avi(&avi, 0), "MJPG", 16, 0), "index is damaged");
    /* The picture set's length runs past its box. */
    blob_t b = make_mp4(&m);
    uint8_t unit[64];
    uint32_t at = where(&b, "avcC") + 4 + 6 + 2 + make_sps(unit, &m) + 1;
    b.p[at + 1] = 60;
    refused(b, "damaged header");
    /* More sets than the reader keeps. */
    m.sets = 31;
    refused(make_mp4(&m), "damaged header");
    m.sets = 0;
    /* Times for the first 900 frames only. */
    b = with_field(make_mp4(&m), "stts", 8, 900);
    assert(!open_blob(&b));
    assert(!surface_video_frame(&file, 899, &f) && surface_video_frame(&file, 950, &f));
    free(b.p);
    m.escape = 1;
    b = make_mp4(&m);
    assert(!open_blob(&b) && file.height == 360);
    free(b.p);
}

/** @brief Open a file and visit frames; every answer lies inside it. */
static void use(blob_t *b)
{
    surface_video_frame_t f;
    if (open_blob(b)) { assert(why[0]); return; }
    for (unsigned i = 0; i < 40; ++i) {
        uint32_t n = i < 10 ? i : (uint32_t)rand() % file.frames;
        if (!surface_video_frame(&file, n, &f)) assert(f.offset <= b->n && f.bytes <= b->n - f.offset);
        assert(surface_video_key_before(&file, n) <= n);
        assert(surface_video_frame_at(&file, (uint64_t)rand() * 1000) < file.frames);
    }
}

/** @brief Damage a file's index in many ways, and cut it short. */
static void test_damage(blob_t b, uint32_t index)
{
    uint8_t *whole = malloc(b.n);
    uint32_t size = b.n;
    memcpy(whole, b.p, size);
    srand(11);
    for (unsigned i = 0; i < 20000; ++i) {
        for (unsigned k = 1 + (unsigned)rand() % 3; k; --k) {
            /* The headers before the tables take most of the damage. */
            uint32_t span = rand() % 4 ? 900 : size - index, at = index + (uint32_t)rand() % (span < size - index ? span : size - index);
            uint8_t v = rand() % 3 ? (uint8_t)rand() : rand() % 2 ? 0xff : 0;
            b.p[at] = v;
        }
        use(&b);
        memcpy(b.p, whole, size);
    }
    for (unsigned i = 0; i < 300; ++i) {
        blob_t cut = {malloc(size), (uint32_t)rand() % size + 1};
        memcpy(cut.p, whole, cut.n);
        cut = shrink(cut);
        use(&cut);
        free(cut.p);
    }
    free(whole);
    free(b.p);
}

int main(void)
{
    make_t plain = {.codec = "avc1", .profile = 66};
    make_t all = {.codec = "avc1", .profile = 66, .wide = 1, .vary = 1, .sound = 1};
    make_t jpeg = {.codec = "MJPG", .sound = 1}, h264 = {.codec = "H264", .profile = 66};
    test_frames(&plain, make_mp4(&plain));
    test_frames(&all, make_mp4(&all));
    test_frames(&jpeg, make_avi(&jpeg, 0));
    test_frames(&jpeg, make_avi(&jpeg, 1));
    test_frames(&h264, make_avi(&h264, 0));
    test_reading_is_bounded();
    test_start_codes();
    test_kept();
    test_refusals();
    test_wrong_fields();
    blob_t b = make_mp4(&all);
    uint32_t moov = 0;
    while (memcmp(b.p + moov, "moov", 4)) ++moov;
    test_damage(b, moov);
    test_damage(make_avi(&h264, 0), 0);
    puts("video file: PASS");
    return 0;
}
