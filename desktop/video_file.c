/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_file.c - Video file reader
 *
 * Reads the boxes of MP4 and MOV files and the lists of AVI files, and
 * checks an H.264 track's parameter sets against what the decoder plays.
 * Every length and count comes from the file: each is bounded by the box,
 * the table or the file that holds it before it is used.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "video_file.h"
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define SIDE_MAX 4096u      /* pixels across or down */
#define FRAMES_MAX 0x7fffffffu
#define PARTS_MAX 4096u     /* boxes or chunks looked at in one list */

#define PLAYS "TikuVideo plays H.264 baseline and JPEG video."

/*---------------------------------------------------------------------------*/
/* READING                                                                   */
/*---------------------------------------------------------------------------*/

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

/** @brief Read @p bytes at @p at when the file holds them. */
static int get(const surface_video_source_t *s, uint64_t at, void *out, uint32_t bytes)
{
    if (at > s->size || bytes > s->size - at) return -1;
    return s->read(s->ctx, at, out, bytes) ? -1 : 0;
}

/** @brief The @p width bytes of table entry @p n, at @p field inside it, or
 *  NULL. An entry is @p stride bytes. */
static const uint8_t *cell(surface_video_file_t *f, surface_video_table_t *t, uint32_t n,
                           uint32_t stride, uint32_t field, uint32_t width)
{
    if (n >= t->count) return NULL;
    uint64_t at = t->at + (uint64_t)n * stride + field, end = t->at + (uint64_t)t->count * stride;
    if (!t->length || at < t->held || at + width > t->held + t->length) {
        uint64_t left = end - (at - field);
        uint32_t want = left < sizeof t->bytes ? (uint32_t)left : (uint32_t)sizeof t->bytes;
        t->length = 0;
        if (get(&f->source, at - field, t->bytes, want)) return NULL;
        t->held = at - field;
        t->length = want;
    }
    return t->bytes + (at - t->held);
}

static int refuse(char *why, size_t n, const char *text)
{
    if (why && n) snprintf(why, n, "%s", text);
    return -1;
}

/*---------------------------------------------------------------------------*/
/* H.264 PARAMETER SETS                                                      */
/*---------------------------------------------------------------------------*/

/** @brief The bits of one parameter set, its 00 00 03 escapes removed. */
typedef struct {
    uint8_t bytes[256];
    uint32_t bits, at;
    int over;       /**< read past the end */
} bits_t;

static void bits_open(bits_t *b, const uint8_t *unit, uint32_t n)
{
    uint32_t out = 0, zeros = 0;
    for (uint32_t i = 0; i < n && out < sizeof b->bytes; ++i) {
        if (zeros >= 2 && unit[i] == 3) { zeros = 0; continue; }
        zeros = unit[i] ? 0 : zeros + 1;
        b->bytes[out++] = unit[i];
    }
    b->bits = out * 8;
    b->at = 0;
    b->over = 0;
}

static uint32_t take(bits_t *b, unsigned n)
{
    uint32_t v = 0;
    while (n--) {
        if (b->at >= b->bits) { b->over = 1; return 0; }
        v = v << 1 | (b->bytes[b->at >> 3] >> (7 - (b->at & 7)) & 1);
        ++b->at;
    }
    return v;
}

/** @brief An unsigned Exp-Golomb number. */
static uint32_t golomb(bits_t *b)
{
    unsigned zeros = 0;
    while (!b->over && !take(b, 1)) if (++zeros > 31) { b->over = 1; return 0; }
    return b->over ? 0 : (1u << zeros) - 1 + take(b, zeros);
}

/** @brief Take the picture's size from a sequence parameter set.
 *  @return NULL, or what in it the decoder does not play. */
static const char *read_sps(surface_video_file_t *f, const uint8_t *unit, uint32_t n)
{
    bits_t b;
    bits_open(&b, unit, n);
    (void)take(&b, 8);
    uint32_t profile = take(&b, 8);
    uint32_t conforms = take(&b, 8);
    (void)take(&b, 8);
    /* Bit 7 says that a stream of another profile keeps to baseline too. */
    if (profile != 66 && !(conforms & 0x80))
        return profile == 77 ? "in the main profile" : profile == 88 ? "in the extended profile" :
               "in the high profile";
    (void)golomb(&b);
    (void)golomb(&b);
    uint32_t order = golomb(&b);
    if (order == 0) {
        (void)golomb(&b);
    } else if (order == 1) {
        (void)take(&b, 1); (void)golomb(&b); (void)golomb(&b);
        for (uint32_t i = golomb(&b); i && !b.over; --i) (void)golomb(&b);
    }
    (void)golomb(&b);
    (void)take(&b, 1);
    uint32_t across = golomb(&b), down = golomb(&b);
    if (b.over || across >= SIDE_MAX / 16 || down >= SIDE_MAX / 16) return "with an unknown picture size";
    if (!take(&b, 1)) return "with interlaced pictures";
    (void)take(&b, 1);
    uint32_t left = 0, right = 0, top = 0, bottom = 0;
    if (take(&b, 1)) { left = golomb(&b); right = golomb(&b); top = golomb(&b); bottom = golomb(&b); }
    uint32_t w = (across + 1) * 16, h = (down + 1) * 16;
    if (b.over || left > SIDE_MAX || right > SIDE_MAX || top > SIDE_MAX || bottom > SIDE_MAX ||
        2 * (left + right) >= w || 2 * (top + bottom) >= h) return "with an unknown picture size";
    f->coded_w = w; f->coded_h = h;
    f->crop_x = 2 * left; f->crop_y = 2 * top;
    f->width = w - 2 * (left + right); f->height = h - 2 * (top + bottom);
    return NULL;
}

/** @brief What in a picture parameter set the decoder does not play, or NULL. */
static const char *read_pps(const uint8_t *unit, uint32_t n)
{
    bits_t b;
    bits_open(&b, unit, n);
    (void)take(&b, 8);
    (void)golomb(&b); (void)golomb(&b);
    if (take(&b, 1)) return "with CABAC coding";
    (void)take(&b, 1);
    if (golomb(&b)) return "with grouped slices";
    (void)golomb(&b); (void)golomb(&b);
    if (take(&b, 1) || take(&b, 2)) return "with weighted prediction";
    return b.over ? "with a damaged header" : NULL;
}

/** @brief Keep a parameter set behind a start code. */
static int keep(surface_video_file_t *f, const uint8_t *unit, uint32_t n)
{
    static const uint8_t code[4] = {0, 0, 0, 1};
    if (n + 4 > sizeof f->config - f->config_bytes) return -1;
    memcpy(f->config + f->config_bytes, code, 4);
    memcpy(f->config + f->config_bytes + 4, unit, n);
    f->config_bytes += n + 4;
    return 0;
}

/** @brief Read an avcC box: the length of unit lengths and the sets. */
static int read_avcc(surface_video_file_t *f, uint64_t at, uint64_t bytes, char *why, size_t n)
{
    uint8_t box[SURFACE_VIDEO_CONFIG];
    uint32_t have = bytes < sizeof box ? (uint32_t)bytes : (uint32_t)sizeof box, i = 6;
    const char *bad = NULL;
    int sets = 0;
    if (have < 7 || get(&f->source, at, box, have)) return refuse(why, n, "This video's H.264 header is damaged.");
    if ((box[4] & 3) != 3) return refuse(why, n, "This video packs H.264 in a way TikuVideo does not read.");
    for (int kind = 0; kind < 2 && !bad; ++kind) {
        unsigned count = kind ? box[i - 1] : box[5] & 31u;
        for (unsigned k = 0; k < count && !bad; ++k) {
            if (i + 2 > have || !be16(box + i) || be16(box + i) > have - i - 2) { bad = "with a damaged header"; break; }
            uint32_t length = be16(box + i);
            const uint8_t *unit = box + i + 2;
            bad = kind ? read_pps(unit, length) : read_sps(f, unit, length);
            if (!bad && keep(f, unit, length)) bad = "with a damaged header";
            i += 2 + length;
            sets |= 1 << kind;
        }
        if (!kind && ++i > have) bad = bad ? bad : "with a damaged header";
    }
    if (!bad && sets != 3) bad = "with a damaged header";
    if (!bad) { f->prefixed = 1; return 0; }
    if (why && n) snprintf(why, n, "This video is H.264 %s. " PLAYS, bad);
    return -1;
}

/*---------------------------------------------------------------------------*/
/* MP4 AND MOV                                                               */
/*---------------------------------------------------------------------------*/

typedef struct { uint64_t at, end; uint32_t type; } box_t;
#define TYPE(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/** @brief The box at @p at inside @p end: its body and type.  @return 1, 0
 *  at the end of the list, or -1 when it is damaged. */
static int box_at(const surface_video_source_t *s, uint64_t at, uint64_t end, box_t *out)
{
    uint8_t head[16];
    if (at >= end || end - at < 8) return 0;
    if (get(s, at, head, 8)) return -1;
    uint64_t size = be32(head), body = at + 8;
    out->type = be32(head + 4);
    if (size == 1) {
        if (end - at < 16 || get(s, at + 8, head + 8, 8)) return -1;
        size = be64(head + 8);
        body = at + 16;
    } else if (size == 0) {
        size = end - at;
    }
    if (size < body - at || size > end - at) return -1;
    out->at = body;
    out->end = at + size;
    return 1;
}

/** @brief The first box of @p type inside [@p at, @p end), from box to box.
 *  @return 1 when found. */
static int find(const surface_video_source_t *s, uint64_t at, uint64_t end, uint32_t type, box_t *out)
{
    for (unsigned i = 0; i < PARTS_MAX && box_at(s, at, end, out) > 0; ++i) {
        if (out->type == type) return 1;
        at = out->end;
    }
    return 0;
}

/** @brief Take a table whose entries follow @p header bytes and a count. */
static int table(surface_video_file_t *f, const box_t *stbl, uint32_t type, uint32_t stride,
                 surface_video_table_t *t)
{
    box_t b;
    uint8_t head[8];
    t->count = t->length = 0;
    if (!find(&f->source, stbl->at, stbl->end, type, &b)) return 0;
    if (b.end - b.at < 8 || get(&f->source, b.at, head, 8)) return -1;
    t->count = be32(head + 4);
    t->at = b.at + 8;
    return t->count > (b.end - t->at) / stride ? -1 : 1;
}

/** @brief Say which codec @p type names. */
static int refuse_codec(uint32_t type, char *why, size_t n)
{
    static const struct { uint32_t type; const char *name; } names[] = {
        {TYPE('h','v','c','1'), "H.265"}, {TYPE('h','e','v','1'), "H.265"},
        {TYPE('v','p','0','9'), "VP9"}, {TYPE('v','p','0','8'), "VP8"},
        {TYPE('a','v','0','1'), "AV1"}, {TYPE('m','p','4','v'), "MPEG-4 Part 2"},
        {TYPE('s','2','6','3'), "H.263"}, {TYPE('a','p','c','n'), "ProRes"},
        {TYPE('a','p','c','h'), "ProRes"}, {TYPE('e','n','c','v'), "copy-protected"}
    };
    char text[8];
    const char *name = text;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned c = type >> (24 - 8 * i) & 255;
        text[i] = c >= 33 && c < 127 ? (char)c : '?';
    }
    text[4] = 0;
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (names[i].type == type) name = names[i].name;
    if (why && n) snprintf(why, n, "This video is %s. " PLAYS, name);
    return -1;
}

/** @brief Read a video track's tables.  @return 1 when it plays, 0 when it
 *  is not video, or -1 with a reason. */
static int read_track(surface_video_file_t *f, const box_t *trak, char *why, size_t n)
{
    const surface_video_source_t *s = &f->source;
    box_t mdia, minf, stbl, b, entry;
    uint8_t head[36];
    if (!find(s, trak->at, trak->end, TYPE('m','d','i','a'), &mdia) ||
        !find(s, mdia.at, mdia.end, TYPE('h','d','l','r'), &b) || b.end - b.at < 12 ||
        get(s, b.at, head, 12) || be32(head + 8) != TYPE('v','i','d','e')) return 0;
    static const char damaged[] = "This video's index is damaged.";
    if (!find(s, mdia.at, mdia.end, TYPE('m','d','h','d'), &b) || b.end - b.at < 24 || get(s, b.at, head, 24))
        return refuse(why, n, damaged);
    if (head[0] == 1 && b.end - b.at < 32) return refuse(why, n, damaged);
    f->timescale = be32(head + (head[0] == 1 ? 20 : 12));
    if (!f->timescale || !find(s, mdia.at, mdia.end, TYPE('m','i','n','f'), &minf) ||
        !find(s, minf.at, minf.end, TYPE('s','t','b','l'), &stbl) ||
        !find(s, stbl.at, stbl.end, TYPE('s','t','s','d'), &b) || b.end - b.at < 8 ||
        box_at(s, b.at + 8, b.end, &entry) <= 0) return refuse(why, n, damaged);

    if (entry.type != TYPE('a','v','c','1') && entry.type != TYPE('a','v','c','3') &&
        entry.type != TYPE('j','p','e','g') && entry.type != TYPE('m','j','p','a') &&
        entry.type != TYPE('m','j','p','g')) return refuse_codec(entry.type, why, n);
    if (entry.end - entry.at < 78 || get(s, entry.at, head, 28)) return refuse(why, n, damaged);
    f->width = f->coded_w = be16(head + 24);
    f->height = f->coded_h = be16(head + 26);
    if (entry.type == TYPE('a','v','c','1') || entry.type == TYPE('a','v','c','3')) {
        f->codec = SURFACE_VIDEO_H264;
        if (!find(s, entry.at + 78, entry.end, TYPE('a','v','c','C'), &b)) return refuse(why, n, damaged);
        if (read_avcc(f, b.at, b.end - b.at, why, n)) return -1;
    } else {
        f->codec = SURFACE_VIDEO_JPEG;
    }

    /* Sizes: one for every frame, or a table of them. */
    if (!find(s, stbl.at, stbl.end, TYPE('s','t','s','z'), &b) || b.end - b.at < 12 || get(s, b.at, head, 12))
        return refuse(why, n, damaged);
    f->same_size = be32(head + 4);
    f->frames = f->sizes.count = be32(head + 8);
    f->sizes.at = b.at + 12;
    if (!f->frames) return refuse(why, n, "This video keeps its frames in fragments, which TikuVideo does not read.");
    if (f->frames > FRAMES_MAX || (!f->same_size && f->frames > (b.end - f->sizes.at) / 4))
        return refuse(why, n, damaged);
    f->chunk_width = 4;
    int chunks = table(f, &stbl, TYPE('s','t','c','o'), 4, &f->chunks);
    if (!chunks) { f->chunk_width = 8; chunks = table(f, &stbl, TYPE('c','o','6','4'), 8, &f->chunks); }
    if (chunks <= 0 || !f->chunks.count || table(f, &stbl, TYPE('s','t','s','c'), 12, &f->runs) <= 0 ||
        table(f, &stbl, TYPE('s','t','t','s'), 8, &f->times) <= 0 ||
        table(f, &stbl, TYPE('s','t','s','s'), 4, &f->keys) < 0) return refuse(why, n, damaged);
    for (uint32_t i = 0; i < f->times.count; ++i) {
        const uint8_t *p = cell(f, &f->times, i, 8, 0, 8);
        if (!p) return refuse(why, n, damaged);
        f->duration += (uint64_t)be32(p) * be32(p + 4);
    }
    return f->duration ? 1 : refuse(why, n, damaged);
}

static int open_mp4(surface_video_file_t *f, char *why, size_t n)
{
    box_t moov, trak;
    if (!find(&f->source, 0, f->source.size, TYPE('m','o','o','v'), &moov))
        return refuse(why, n, "This video file is not complete: it has no index.");
    uint64_t at = moov.at;
    for (unsigned i = 0; i < PARTS_MAX && find(&f->source, at, moov.end, TYPE('t','r','a','k'), &trak); ++i) {
        int rc = read_track(f, &trak, why, n);
        if (rc) return rc > 0 ? 0 : -1;
        at = trak.end;
    }
    return refuse(why, n, "There is no video in this file.");
}

/** @brief Frames in each chunk of run @p run, and where the run ends. */
static int run_at(surface_video_file_t *f, uint32_t run, uint32_t *per_chunk, uint32_t *end)
{
    const uint8_t *p = cell(f, &f->runs, run, 12, 0, 12);
    if (!p) return -1;
    *per_chunk = be32(p + 4);
    *end = UINT32_MAX;
    if (run + 1 < f->runs.count) {
        if (!(p = cell(f, &f->runs, run + 1, 12, 0, 4))) return -1;
        *end = be32(p) - 1;
    }
    return 0;
}

static int size_of(surface_video_file_t *f, uint32_t frame, uint32_t *bytes)
{
    const uint8_t *p;
    if (f->same_size) { *bytes = f->same_size; return 0; }
    if (!(p = cell(f, &f->sizes, frame, 4, 0, 4))) return -1;
    *bytes = be32(p);
    return 0;
}

static int chunk_offset(surface_video_file_t *f, uint32_t chunk, uint64_t *at)
{
    const uint8_t *p = cell(f, &f->chunks, chunk, f->chunk_width, 0, f->chunk_width);
    if (!p) return -1;
    *at = f->chunk_width == 8 ? be64(p) : be32(p);
    return 0;
}

/** @brief Move the cursor to frame @p n, from where it is when that lies
 *  before @p n and from the first frame otherwise. */
static int seek_mp4(surface_video_file_t *f, uint32_t n)
{
    uint32_t per, end, bytes;
    if (!f->last.valid || n < f->last.frame) {
        memset(&f->last, 0, sizeof f->last);
        if (chunk_offset(f, 0, &f->last.offset)) return -1;
    }
    f->last.valid = 0;
    while (f->last.frame < n) {
        const uint8_t *p;
        uint32_t here = f->last.frame, step;
        if (run_at(f, f->last.run, &per, &end)) return -1;
        /* Whole chunks go by without reading their frames' sizes. */
        step = per - f->last.in_chunk;
        if (step > n - here) {
            step = n - here;
            for (uint32_t i = 0; i < step; ++i) {
                if (size_of(f, here + i, &bytes)) return -1;
                f->last.offset += bytes;
            }
            f->last.in_chunk += step;
        } else {
            f->last.in_chunk = 0;
            if (++f->last.chunk >= end) ++f->last.run;
            if (chunk_offset(f, f->last.chunk, &f->last.offset)) return -1;
        }
        f->last.frame += step;
        for (uint32_t left = step; left;) {
            if (!(p = cell(f, &f->times, f->last.time_run, 8, 0, 8))) return -1;
            uint32_t in_run = be32(p), part = in_run - f->last.in_time;
            if (f->last.in_time > in_run) return -1;
            if (part > left) part = left;
            f->last.time += (uint64_t)part * be32(p + 4);
            f->last.in_time += part;
            left -= part;
            if (f->last.in_time == in_run) { ++f->last.time_run; f->last.in_time = 0; }
        }
    }
    f->last.valid = 1;
    return 0;
}

/** @brief The last key at or before @p n; the frame's own number when every
 *  frame is one. */
static uint32_t key_mp4(surface_video_file_t *f, uint32_t n)
{
    uint32_t low = 0, high = f->keys.count;
    if (!high) return n;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        const uint8_t *p = cell(f, &f->keys, mid, 4, 0, 4);
        if (!p) return 0;
        if (be32(p) <= n + 1) low = mid + 1;
        else high = mid;
    }
    const uint8_t *p = low ? cell(f, &f->keys, low - 1, 4, 0, 4) : NULL;
    return p && be32(p) ? be32(p) - 1 : 0;
}

/*---------------------------------------------------------------------------*/
/* AVI                                                                       */
/*---------------------------------------------------------------------------*/

/** @brief The chunk at @p at inside @p end; its body starts after 8 bytes. */
static int chunk_at(const surface_video_source_t *s, uint64_t at, uint64_t end, box_t *out)
{
    uint8_t head[8];
    if (at >= end || end - at < 8) return 0;
    if (get(s, at, head, 8)) return -1;
    uint64_t size = le32(head + 4);
    out->type = be32(head);
    out->at = at + 8;
    if (size > end - out->at) size = end - out->at;     /* a recording cut short */
    out->end = out->at + size;
    return 1;
}

/** @brief The first chunk of @p type, or the first LIST that starts with
 *  @p list when @p type is LIST. */
static int find_chunk(const surface_video_source_t *s, uint64_t at, uint64_t end, uint32_t type,
                      uint32_t list, box_t *out)
{
    uint8_t name[4];
    for (unsigned i = 0; i < PARTS_MAX && chunk_at(s, at, end, out) > 0; ++i) {
        if (out->type == type && (type != TYPE('L','I','S','T') ||
            (out->end - out->at >= 4 && !get(s, out->at, name, 4) && be32(name) == list))) return 1;
        at = out->end + ((out->end - out->at) & 1);
    }
    return 0;
}

/** @brief Whether index entry @p e is a frame of the video track. */
static int is_frame(const surface_video_file_t *f, const uint8_t *e)
{
    return e[0] == (uint8_t)f->id[0] && e[1] == (uint8_t)f->id[1] && e[2] == 'd' && (e[3] == 'c' || e[3] == 'b');
}

/** @brief Remember every mark_step'th frame's entry; when the marks are
 *  full, keep every other one and double the step. */
static void add_mark(surface_video_file_t *f, uint32_t entry, uint32_t frame)
{
    if (frame % f->mark_step) return;
    if (f->mark_count == SURFACE_VIDEO_MARKS) {
        for (uint32_t i = 0; i < SURFACE_VIDEO_MARKS / 2; ++i) f->marks[i] = f->marks[2 * i];
        f->mark_count = SURFACE_VIDEO_MARKS / 2;
        f->mark_step *= 2;
        if (frame % f->mark_step) return;
    }
    f->marks[f->mark_count].entry = entry;
    f->marks[f->mark_count++].frame = frame;
}

/** @brief Look for a sequence and a picture parameter set in the first frame. */
static int read_first_units(surface_video_file_t *f, char *why, size_t n)
{
    uint8_t head[SURFACE_VIDEO_CONFIG];
    surface_video_frame_t frame;
    const char *bad = NULL;
    int sets = 0;
    if (surface_video_frame(f, 0, &frame)) return refuse(why, n, "This video's index is damaged.");
    uint32_t have = frame.bytes < sizeof head ? frame.bytes : (uint32_t)sizeof head;
    if (get(&f->source, frame.offset, head, have)) return refuse(why, n, "This video could not be read.");
    for (uint32_t i = 0; i + 4 < have && !bad && sets != 3; ++i) {
        if (head[i] || head[i + 1] || head[i + 2] != 1) continue;
        uint32_t from = i + 3, to = from;
        unsigned kind = head[from] & 31;
        while (to + 2 < have && (head[to] || head[to + 1] || head[to + 2] > 1)) ++to;
        if (to + 2 >= have) to = have;
        if (kind == 7) { bad = read_sps(f, head + from, to - from); sets |= 1; }
        if (kind == 8) { bad = read_pps(head + from, to - from); sets |= 2; }
        i = to - 1;
    }
    if (!bad && sets != 3) bad = "without a header in its first frame";
    if (!bad) return 0;
    if (why && n) snprintf(why, n, "This video is H.264 %s. " PLAYS, bad);
    return -1;
}

static int open_avi(surface_video_file_t *f, char *why, size_t n)
{
    static const char damaged[] = "This video's index is damaged.";
    const surface_video_source_t *s = &f->source;
    box_t riff, hdrl, strl, movi, b;
    uint8_t head[36];
    uint32_t type = 0;
    f->avi = 1;
    if (chunk_at(s, 0, s->size, &riff) <= 0 ||
        !find_chunk(s, riff.at + 4, riff.end, TYPE('L','I','S','T'), TYPE('h','d','r','l'), &hdrl) ||
        !find_chunk(s, riff.at + 4, riff.end, TYPE('L','I','S','T'), TYPE('m','o','v','i'), &movi))
        return refuse(why, n, damaged);
    uint64_t at = hdrl.at + 4;
    for (unsigned stream = 0; stream < 100 && !f->timescale &&
         find_chunk(s, at, hdrl.end, TYPE('L','I','S','T'), TYPE('s','t','r','l'), &strl); ++stream) {
        at = strl.end + ((strl.end - strl.at) & 1);
        if (!find_chunk(s, strl.at + 4, strl.end, TYPE('s','t','r','h'), 0, &b) || b.end - b.at < 36 ||
            get(s, b.at, head, 36) || be32(head) != TYPE('v','i','d','s')) continue;
        uint32_t scale = le32(head + 20), rate = le32(head + 24);
        if (!scale || !rate || !find_chunk(s, strl.at + 4, strl.end, TYPE('s','t','r','f'), 0, &b) ||
            b.end - b.at < 20 || get(s, b.at, head, 20)) return refuse(why, n, damaged);
        f->timescale = rate;
        f->run_step = scale;
        f->width = f->coded_w = le32(head + 4);
        f->height = f->coded_h = le32(head + 8);
        type = be32(head + 16);
        f->id[0] = (char)('0' + stream / 10);
        f->id[1] = (char)('0' + stream % 10);
    }
    if (!f->timescale) return refuse(why, n, "There is no video in this file.");
    if (type == TYPE('M','J','P','G') || type == TYPE('m','j','p','g')) f->codec = SURFACE_VIDEO_JPEG;
    else if (type == TYPE('H','2','6','4') || type == TYPE('h','2','6','4') || type == TYPE('a','v','c','1') ||
             type == TYPE('X','2','6','4')) f->codec = SURFACE_VIDEO_H264;
    else return refuse_codec(type, why, n);

    if (!find_chunk(s, riff.at + 4, riff.end, TYPE('i','d','x','1'), 0, &b))
        return refuse(why, n, "This video file is not complete: it has no index.");
    f->keys.at = b.at;
    f->keys.count = (uint32_t)((b.end - b.at) / 16);
    f->mark_step = 1;
    f->base = UINT64_MAX;
    for (uint32_t i = 0; i < f->keys.count; ++i) {
        const uint8_t *e = cell(f, &f->keys, i, 16, 0, 16);
        if (!e) return refuse(why, n, damaged);
        if (!is_frame(f, e)) continue;
        if (f->base == UINT64_MAX) {
            /* Offsets count from the list's name, or from the file's start. */
            uint32_t offset = le32(e + 8), id = be32(e);
            uint8_t there[4];
            f->base = !get(s, movi.at + offset, there, 4) && be32(there) == id ? movi.at : 0;
            if (!f->base && (get(s, offset, there, 4) || be32(there) != id)) return refuse(why, n, damaged);
        }
        if (f->frames == FRAMES_MAX) return refuse(why, n, damaged);
        add_mark(f, i, f->frames++);
    }
    if (!f->frames) return refuse(why, n, damaged);
    f->duration = (uint64_t)f->frames * f->run_step;
    return f->codec == SURFACE_VIDEO_H264 ? read_first_units(f, why, n) : 0;
}

/** @brief Move the cursor to frame @p n's index entry. */
static int seek_avi(surface_video_file_t *f, uint32_t n)
{
    uint32_t mark = n / f->mark_step;
    if (mark >= f->mark_count) mark = f->mark_count - 1;
    if (!f->last.valid || n < f->last.frame || f->marks[mark].frame > f->last.frame) {
        f->last.frame = f->marks[mark].frame;
        f->last.entry = f->marks[mark].entry;
    }
    f->last.valid = 0;
    while (f->last.frame < n) {
        const uint8_t *e = cell(f, &f->keys, ++f->last.entry, 16, 0, 4);
        if (!e) return -1;
        if (is_frame(f, e)) ++f->last.frame;
    }
    f->last.valid = 1;
    return 0;
}

/** @brief The last key at or before @p n: each stretch between two marks is
 *  read forward once, from the one that holds @p n to the first. */
static uint32_t key_avi(surface_video_file_t *f, uint32_t n)
{
    uint32_t mark = n / f->mark_step, end = n;
    if (mark >= f->mark_count) mark = f->mark_count - 1;
    for (;; --mark) {
        uint32_t frame = f->marks[mark].frame, key = UINT32_MAX;
        for (uint32_t entry = f->marks[mark].entry; frame <= end; ++entry) {
            const uint8_t *e = cell(f, &f->keys, entry, 16, 0, 16);
            if (!e) return 0;
            if (!is_frame(f, e)) continue;
            if (e[4] & 0x10) key = frame;
            ++frame;
        }
        if (key != UINT32_MAX) return key;
        if (!mark) return 0;
        end = f->marks[mark].frame - 1;
    }
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_video_open(surface_video_file_t *f, const surface_video_source_t *source, char *why, size_t n)
{
    uint8_t head[12];
    if (why && n) why[0] = 0;
    memset(f, 0, sizeof *f);
    f->source = *source;
    if (get(source, 0, head, sizeof head)) return refuse(why, n, "This file could not be read.");
    int rc = be32(head) == TYPE('R','I','F','F') && be32(head + 8) == TYPE('A','V','I',' ') ? open_avi(f, why, n) :
             be32(head + 4) == TYPE('f','t','y','p') || be32(head + 4) == TYPE('m','o','o','v') ||
             be32(head + 4) == TYPE('m','d','a','t') || be32(head + 4) == TYPE('w','i','d','e') ||
             be32(head + 4) == TYPE('f','r','e','e') || be32(head + 4) == TYPE('s','k','i','p') ? open_mp4(f, why, n) :
             refuse(why, n, "This file is not an MP4, MOV or AVI video.");
    if (!rc && (!f->width || !f->height || f->width > SIDE_MAX || f->height > SIDE_MAX))
        rc = refuse(why, n, "This video's picture size is not supported.");
    return rc;
}

int surface_video_frame(surface_video_file_t *f, uint32_t n, surface_video_frame_t *out)
{
    if (n >= f->frames) return -1;
    if (f->avi) {
        const uint8_t *e;
        if (seek_avi(f, n) || !(e = cell(f, &f->keys, f->last.entry, 16, 0, 16))) return -1;
        out->offset = f->base + le32(e + 8) + 8;
        out->bytes = le32(e + 12);
        out->key = f->codec == SURFACE_VIDEO_JPEG || (e[4] & 0x10) != 0;
        out->duration = f->run_step;
        out->time = (uint64_t)n * f->run_step;
    } else {
        const uint8_t *p;
        if (seek_mp4(f, n) || size_of(f, n, &out->bytes) ||
            !(p = cell(f, &f->times, f->last.time_run, 8, 4, 4))) return -1;
        out->duration = be32(p);
        out->offset = f->last.offset;
        out->time = f->last.time;
        out->key = key_mp4(f, n) == n;
    }
    return out->offset > f->source.size || out->bytes > f->source.size - out->offset ? -1 : 0;
}

uint32_t surface_video_frame_at(surface_video_file_t *f, uint64_t time)
{
    uint32_t frame = 0;
    uint64_t at = 0;
    if (f->avi) {
        uint64_t n = time / f->run_step;
        return n < f->frames ? (uint32_t)n : f->frames - 1;
    }
    for (uint32_t i = 0; i < f->times.count; ++i) {
        const uint8_t *p = cell(f, &f->times, i, 8, 0, 8);
        if (!p) break;
        uint64_t count = be32(p), each = be32(p + 4), n = each ? (time - at) / each : count;
        if (n < count) { frame += (uint32_t)n; break; }
        frame += (uint32_t)count;
        at += count * each;
        if (frame >= f->frames) break;
    }
    return frame < f->frames ? frame : f->frames - 1;
}

uint32_t surface_video_key_before(surface_video_file_t *f, uint32_t n)
{
    if (n >= f->frames) n = f->frames - 1;
    if (f->codec == SURFACE_VIDEO_JPEG) return n;
    return f->avi ? key_avi(f, n) : key_mp4(f, n);
}

int surface_video_start_codes(const surface_video_file_t *f, uint8_t *frame, uint32_t bytes)
{
    if (!f->prefixed) return 0;
    for (uint32_t i = 0; i < bytes;) {
        if (bytes - i < 4) return -1;
        uint32_t length = be32(frame + i);
        if (length > bytes - i - 4) return -1;
        frame[i] = frame[i + 1] = frame[i + 2] = 0;
        frame[i + 3] = 1;
        i += 4 + length;
    }
    return 0;
}

int surface_video_kept(const uint8_t *frame, uint32_t bytes)
{
    for (uint32_t i = 0; i + 3u < bytes; i++) {
        if (frame[i] || frame[i + 1] || frame[i + 2] != 1) continue;
        unsigned unit = frame[i + 3];
        /* Types 1 to 5 are slices; delimiters and messages before them
         * carry a mark of their own. */
        if ((unit & 31u) >= 1 && (unit & 31u) <= 5) return (unit & 0x60u) != 0;
    }
    return 0;
}
