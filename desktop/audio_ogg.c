/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_ogg.c - Ogg files and streams with Vorbis or Opus
 *
 * Checks the pages, hands Vorbis to stb_vorbis as whole pages and Opus to
 * libopus as packets. A station may end one sound and begin another in the
 * same stream; the new one's headers then start the decoder again.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_codec.h"
#include <stdlib.h>
#include <string.h>
#include <opus.h>

#define STB_VORBIS_NO_PULLDATA_API
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_MAX_CHANNELS 8
#include "stb_vorbis.c"

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define PAGE_HEAD 27u
#define PAGE_FOUND 1            /* page_at() has one */
#define NEW_SOUND 2             /* next_packet() came to another sound's first page */
#define PART_MAX 65536u         /* of a packet on several pages, the bytes kept */
#define TAIL_BYTES 131072u      /* a file's end, which holds its last page */
#define HEADERS_MAX (1u << 20)  /* Vorbis headers, which may hold a picture */
#define OPUS_RATE 48000u
#define OPUS_FRAMES 5760u       /* the longest packet */
#define OPUS_SETTLE 3840u       /* samples Opus decodes before they are right */
#define VORBIS_SETTLE 8192u     /* samples a Vorbis page may reach back */
#define DENSE_KBPS 4u           /* a length that means fewer is no length */

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t size, head;        /* bytes in all, and before the packets */
    unsigned segments;
    int continued, starts;      /* begins within a packet; begins a sound */
    int64_t end;                /* the samples up to its end, or -1 */
    uint32_t serial;
} page_t;

typedef struct {
    int headers;                /* of Opus, those read */
    uint32_t serial;
    uint32_t data_at;           /* a file's first page with sound */
    int64_t last;               /* samples in a file, 0 when not known */
    uint64_t target;            /* of a seek that waits for its place */
    int seeking;

    stb_vorbis *vorbis;
    uint32_t feed;              /* bytes of checked pages in the window */

    OpusDecoder *opus;
    uint32_t lead;              /* samples in front that are no sound */
    page_t page;                /* the one the packets come from */
    int on_page, lost;          /* lost: within a packet whose start is missing */
    unsigned segment;
    uint32_t at;                /* of the next packet on the page */
    uint8_t *part;
    uint32_t part_n;
    int16_t pcm[OPUS_FRAMES];
} ogg_t;

/*---------------------------------------------------------------------------*/
/* PAGES                                                                     */
/*---------------------------------------------------------------------------*/

static uint32_t page_sum(const uint8_t *p, uint32_t n)
{
    static const uint32_t table[16] = {
        0x00000000u, 0x04c11db7u, 0x09823b6eu, 0x0d4326d9u, 0x130476dcu, 0x17c56b6bu,
        0x1a864db2u, 0x1e475005u, 0x2608edb8u, 0x22c9f00fu, 0x2f8ad6d6u, 0x2b4bcb61u,
        0x350c9b64u, 0x31cd86d3u, 0x3c8ea00au, 0x384fbdbdu};
    uint32_t sum = 0;

    for (uint32_t i = 0; i < n; i++) {
        sum ^= (uint32_t)(i >= 22u && i < 26u ? 0u : p[i]) << 24;   /* its own place counts as 0 */
        sum = sum << 4 ^ table[sum >> 28];
        sum = sum << 4 ^ table[sum >> 28];
    }
    return sum;
}

/** @brief Take out of the window what lies at @p off and is no page. */
static void drop_junk(surface_audio_t *a, uint32_t off)
{
    uint8_t *p = a->bytes + a->from + off;
    uint32_t n = audio_have(a) - off, junk = 1;

    while (junk + 4u <= n && memcmp(p + junk, "OggS", 4)) junk++;
    if (!off) {
        audio_take(a, junk);
        return;
    }
    memmove(p, p + junk, n - junk);
    a->to -= junk;
}

/** @brief Look at the page @p off bytes into the window; what is damaged in
 *         front of it goes. @return PAGE_FOUND, 0 at the end, or a code. */
static int page_at(surface_audio_t *a, uint32_t off, page_t *page)
{
    for (;;) {
        const uint8_t *p;
        uint32_t size = PAGE_HEAD, head;
        int rc = audio_need(a, off + PAGE_HEAD);

        if (rc != 0) return rc;
        if (audio_have(a) < off + PAGE_HEAD) return 0;
        p = audio_bytes(a) + off;
        if (!memcmp(p, "OggS", 4) && !p[4]) {
            head = size += p[26];
            if ((rc = audio_need(a, off + size)) != 0) return rc;
            if (audio_have(a) < off + size) return 0;
            p = audio_bytes(a) + off;
            for (unsigned i = 0; i < p[26]; i++) size += p[PAGE_HEAD + i];
            if ((rc = audio_need(a, off + size)) != 0) return rc;
            if (audio_have(a) >= off + size) {
                p = audio_bytes(a) + off;
                if (page_sum(p, size) == audio_le32(p + 22)) {
                    page->size = size;
                    page->head = head;
                    page->segments = p[26];
                    page->continued = p[5] & 1;
                    page->starts = p[5] >> 1 & 1;
                    page->end = (int64_t)(audio_le32(p + 6) | (uint64_t)audio_le32(p + 10) << 32);
                    page->serial = audio_le32(p + 14);
                    return PAGE_FOUND;
                }
            }
        }
        drop_junk(a, off);
    }
}

/** @brief The sound is over: nothing in the window is a page. */
static int over(surface_audio_t *a)
{
    audio_take(a, audio_have(a));
    return AUDIO_OVER;
}

/** @brief Find how long the sound @p o of a file is by its last page, and
 *         come back. */
static int measure(surface_audio_t *a, ogg_t *o)
{
    uint32_t back = a->at, size = a->source.size;
    page_t page;
    int rc;

    o->last = 0;
    if (!size) return 0;
    if (size > TAIL_BYTES && size - TAIL_BYTES > back && (rc = audio_go(a, size - TAIL_BYTES)) != 0)
        return rc;
    while ((rc = page_at(a, 0, &page)) == PAGE_FOUND) {
        if (page.serial != o->serial) o->last = 0;      /* another sound follows */
        else if (page.end > 0) o->last = page.end;
        audio_take(a, page.size);
    }
    return rc != 0 ? rc : audio_go(a, back);
}

/** @brief Say the length of the sound, of which @p lead samples are none. */
static void length(surface_audio_t *a, ogg_t *o, uint32_t lead)
{
    uint64_t ms;

    if (o->last <= (int64_t)lead) o->last = 0;
    ms = (uint64_t)(o->last ? o->last - lead : 0) * 1000u / a->native;
    if (!ms) return;
    if (ms > UINT32_MAX || (uint64_t)a->source.size * 8u / ms < DENSE_KBPS) {
        o->last = 0;
        return;
    }
    a->info.duration = (uint32_t)ms;
    a->info.kbps = (uint32_t)((uint64_t)a->source.size * 8u / ms);
    a->left = (uint64_t)o->last - lead;
}

/** @brief Go to the last page of a file whose end is at or before the
 *         sample @p want. @return 1 there, 0 when there is none, or a code. */
static int find(surface_audio_t *a, ogg_t *o, int64_t want, int64_t *end)
{
    uint32_t low = o->data_at, high = a->source.size, best = 0;
    page_t page;
    int rc;

    while (high - low > TAIL_BYTES / 2u) {
        uint32_t middle = low + (high - low) / 2u;

        if ((rc = audio_go(a, middle)) != 0) return rc;
        while ((rc = page_at(a, 0, &page)) == PAGE_FOUND &&
               (page.end < 0 || page.serial != o->serial) && a->at < high) audio_take(a, page.size);
        if (rc < 0) return rc;
        if (rc == PAGE_FOUND && a->at < high && page.end >= 0 && page.end <= want) {
            best = a->at;
            *end = page.end;
            low = a->at + page.size;
        } else {
            high = middle;
        }
    }
    if ((rc = audio_go(a, low)) != 0) return rc;
    while ((rc = page_at(a, 0, &page)) == PAGE_FOUND && (page.end < 0 || page.end <= want)) {
        if (page.end >= 0 && page.serial == o->serial) {
            best = a->at;
            *end = page.end;
        }
        audio_take(a, page.size);
    }
    if (rc < 0 || !best) return rc < 0 ? rc : 0;
    return (rc = audio_go(a, best)) != 0 ? rc : 1;
}

/*---------------------------------------------------------------------------*/
/* VORBIS                                                                    */
/*---------------------------------------------------------------------------*/

/** @brief Start on the headers, whose first page has @p first bytes. */
static int vorbis_start(surface_audio_t *a, ogg_t *o, uint32_t first, uint32_t kbps)
{
    stb_vorbis_comment comment;
    stb_vorbis_info info;
    page_t page;
    int rc, used = 0, error = 0;

    o->feed = first;
    for (;;) {
        if ((rc = page_at(a, o->feed, &page)) < 0) return rc;
        if (rc != PAGE_FOUND || page.starts || o->feed > HEADERS_MAX)
            return audio_fail(a, "The Ogg file is damaged.");
        o->feed += page.size;
        o->vorbis = stb_vorbis_open_pushdata(audio_bytes(a), (int)o->feed, &used, &error, NULL);
        if (o->vorbis) break;
        if (error != VORBIS_need_more_data) return audio_fail(a, "The Ogg file is damaged.");
    }
    audio_take(a, (uint32_t)used);
    o->feed -= (uint32_t)used;
    o->data_at = a->at;
    info = stb_vorbis_get_info(o->vorbis);
    if ((rc = audio_rate(a, info.sample_rate)) != 0) return rc;
    comment = stb_vorbis_get_comment(o->vorbis);
    for (int i = 0; i < comment.comment_list_length; i++)
        audio_comment(a, comment.comment_list[i], strlen(comment.comment_list[i]));
    a->info.format = "Ogg Vorbis";
    a->info.kbps = kbps;
    a->drop = 0;
    a->left = AUDIO_ENDLESS;
    length(a, o, 0);
    return 0;
}

static int start(surface_audio_t *a, ogg_t *o);

static int vorbis_decode(surface_audio_t *a, ogg_t *o)
{
    float **out;
    page_t page;
    int rc, used, channels, n;

    for (;;) {
        used = o->feed ? stb_vorbis_decode_frame_pushdata(o->vorbis, audio_bytes(a), (int)o->feed,
                                                          &channels, &out, &n) : 0;
        if (used > 0) {
            audio_take(a, (uint32_t)used);
            o->feed -= (uint32_t)used;
            if (n > 0 && o->seeking) {
                int64_t at = stb_vorbis_get_sample_offset64(o->vorbis);

                if (at < 0) return 0;
                at = at > n ? at - n : 0;
                a->drop = o->target > (uint64_t)at ? o->target - (uint64_t)at : 0u;
                o->seeking = 0;
            }
            if (n > 0) audio_put_float(a, out, (uint32_t)n, (unsigned)channels);
            return 0;
        }
        if ((rc = page_at(a, o->feed, &page)) < 0) return rc;
        if (rc == 0) return over(a);
        if (page.starts) {
            audio_take(a, o->feed);
            return start(a, o);
        }
        o->feed += page.size;
    }
}

/*---------------------------------------------------------------------------*/
/* OPUS                                                                      */
/*---------------------------------------------------------------------------*/

/** @brief The next packet, valid until the next call. @return 1, NEW_SOUND,
 *         0 at the end, or a code. */
static int next_packet(surface_audio_t *a, ogg_t *o, const uint8_t **packet, uint32_t *bytes)
{
    for (;;) {
        const uint8_t *p;
        uint32_t n = 0;
        int whole = 0;

        if (o->on_page && o->segment == o->page.segments) {
            audio_take(a, o->page.size);
            o->on_page = 0;
        }
        if (!o->on_page) {
            int rc = page_at(a, 0, &o->page);

            if (rc != PAGE_FOUND) return rc;
            if (o->page.starts) return NEW_SOUND;
            if (o->page.serial != o->serial) {
                audio_take(a, o->page.size);
                continue;
            }
            o->on_page = 1;
            o->segment = 0;
            o->at = o->page.head;
            o->lost = o->page.continued && !o->part_n;
            if (!o->page.continued) o->part_n = 0;
        }
        p = audio_bytes(a);
        while (o->segment < o->page.segments && !whole) {
            unsigned lace = p[PAGE_HEAD + o->segment++];

            n += lace;
            whole = lace < 255u;
        }
        p += o->at;
        o->at += n;
        if (whole && o->lost) {
            o->lost = 0;
        } else if (whole && !o->part_n) {
            *packet = p;
            *bytes = n;
            return 1;
        } else if (!o->lost && n) {
            if (!o->part && (o->part = malloc(PART_MAX)) == NULL)
                return audio_fail(a, "There is not enough memory for the sound.");
            if (n > PART_MAX - o->part_n) n = PART_MAX - o->part_n;
            memcpy(o->part + o->part_n, p, n);
            o->part_n += n;
        }
        if (whole && o->part_n) {
            *packet = o->part;
            *bytes = o->part_n;
            o->part_n = 0;
            return 1;
        }
    }
}

/** @brief Start on the head packet @p p of the page @p page. */
static int opus_start(surface_audio_t *a, ogg_t *o, const uint8_t *p, const page_t *page)
{
    uint32_t n = page->size - page->head;
    int error;

    if (n < 19u || (p[8] & 0xF0u)) return audio_fail(a, "The Ogg file is damaged.");
    if (p[9] < 1u || p[9] > 2u || p[18] > 1u)
        return audio_fail(a, "Opus with more than two channels does not play here.");
    if (!o->opus && (o->opus = opus_decoder_create((opus_int32)OPUS_RATE, 1, &error)) == NULL)
        return audio_fail(a, "There is not enough memory for the sound.");
    (void)opus_decoder_ctl(o->opus, OPUS_RESET_STATE);
    (void)opus_decoder_ctl(o->opus, OPUS_SET_GAIN((int16_t)(p[16] | p[17] << 8)));
    o->lead = p[10] | (uint32_t)p[11] << 8;
    a->drop = o->lead;
    a->left = AUDIO_ENDLESS;
    a->info.format = "Opus";
    a->info.kbps = 0;
    audio_take(a, page->size);
    o->on_page = 0;
    o->part_n = 0;
    o->headers = 1;
    return audio_rate(a, OPUS_RATE);
}

/** @brief Read the packet of comments after the head. */
static int opus_tags(surface_audio_t *a, ogg_t *o)
{
    const uint8_t *p;
    uint32_t n;
    int rc = next_packet(a, o, &p, &n);

    if (rc < 0) return rc;
    if (rc != 1) return audio_fail(a, "The Ogg file is damaged.");
    if (n > 8u && !memcmp(p, "OpusTags", 8)) audio_comments(a, p + 8, n - 8u);
    /* The sound starts on a page of its own. */
    audio_take(a, o->page.size);
    o->on_page = 0;
    o->data_at = a->at + a->skip;
    o->headers = 2;
    length(a, o, o->lead);
    return 0;
}

static int opus_play(surface_audio_t *a, ogg_t *o)
{
    const uint8_t *p;
    uint32_t n;
    int rc, got;

    if (o->headers == 1) return opus_tags(a, o);
    if ((rc = next_packet(a, o, &p, &n)) < 0) return rc;
    if (rc == 0) return over(a);
    if (rc == NEW_SOUND) return start(a, o);
    got = opus_decode(o->opus, p, (opus_int32)n, o->pcm, (int)OPUS_FRAMES, 0);
    if (got > 0) audio_put(a, o->pcm, (uint32_t)got, 1);
    return 0;
}

/*---------------------------------------------------------------------------*/
/* THE FORMAT                                                                */
/*---------------------------------------------------------------------------*/

/** @brief Begin the sound whose first page is at the window's start. */
static int start(surface_audio_t *a, ogg_t *o)
{
    page_t page;
    const uint8_t *p;
    uint32_t n;
    int rc;

    if (o->headers == 1) return opus_tags(a, o);
    if ((rc = page_at(a, 0, &page)) < 0) return rc;
    if (rc == 0 || !page.starts) return audio_fail(a, "The Ogg file is damaged.");
    if (!a->opened || page.serial != o->serial) {
        o->serial = page.serial;
        if (!a->opened && (rc = measure(a, o)) != 0) return rc;
        if (a->opened) o->last = 0;
        if ((rc = page_at(a, 0, &page)) != PAGE_FOUND) return rc;
    }
    a->info.title[0] = a->info.artist[0] = a->info.album[0] = '\0';
    o->headers = 0;
    if (o->vorbis) stb_vorbis_close(o->vorbis);
    o->vorbis = NULL;
    p = audio_bytes(a) + page.head;
    n = page.size - page.head;
    if (n >= 30u && !memcmp(p, "\x01vorbis", 7)) {
        uint32_t rate = audio_le32(p + 20);

        return vorbis_start(a, o, page.size, rate < 1000000u ? rate / 1000u : 0u);
    }
    if (n >= 8u && !memcmp(p, "OpusHead", 8))
        return (rc = opus_start(a, o, p, &page)) != 0 ? rc : opus_tags(a, o);
    return audio_fail(a, "Of Ogg files, those with Vorbis, Opus or FLAC sound play here.");
}

static void ogg_close(surface_audio_t *a)
{
    ogg_t *o = a->state;

    if (!o) return;
    if (o->vorbis) stb_vorbis_close(o->vorbis);
    if (o->opus) opus_decoder_destroy(o->opus);
    free(o->part);
    free(o);
}

static int ogg_open(surface_audio_t *a)
{
    ogg_t *o = a->state;
    page_t page;
    int rc;

    if (!o) {
        if ((rc = page_at(a, 0, &page)) < 0) return rc;
        if (rc == PAGE_FOUND && page.size > page.head + 5u &&
            !memcmp(audio_bytes(a) + page.head, "\x7f""FLAC", 5)) {
            a->codec = &surface_audio_flac;
            a->info.format = a->codec->name;
            return a->codec->open(a);
        }
        if ((o = a->state = calloc(1, sizeof *o)) == NULL)
            return audio_fail(a, "There is not enough memory for the sound.");
    }
    return start(a, o);
}

static int ogg_decode(surface_audio_t *a)
{
    ogg_t *o = a->state;

    if (o->vorbis) return vorbis_decode(a, o);
    return o->opus && o->headers ? opus_play(a, o) : start(a, o);
}

static int ogg_seek(surface_audio_t *a, uint64_t sample)
{
    ogg_t *o = a->state;
    uint32_t settle = o->vorbis ? VORBIS_SETTLE : OPUS_SETTLE;
    int64_t place = (int64_t)(sample + o->lead), end = 0;
    int rc;

    if (!o->last) return audio_fail(a, "The length of this sound is not known.");
    o->feed = o->part_n = 0;
    o->on_page = o->lost = 0;
    rc = place > (int64_t)settle ? find(a, o, place - settle, &end) : 0;
    if (rc < 0) return rc;
    a->left = (uint64_t)o->last > (uint64_t)place ? (uint64_t)(o->last - place) : 0u;
    if (rc == 0 && (rc = audio_go(a, o->data_at)) != 0) return rc;
    if (o->vorbis) {
        /* The decoder takes its place from the end of the first page it is
         * given; the page before the sound's first has none, so there the
         * headers start it again. */
        if (end) {
            stb_vorbis_flush_pushdata(o->vorbis);
            o->target = sample;
            o->seeking = 1;
            return 0;
        }
        if ((rc = audio_go(a, 0)) != 0 || (rc = start(a, o)) != 0) return rc;
        a->drop = sample;
        a->left = (uint64_t)o->last - sample;
        return 0;
    }
    (void)opus_decoder_ctl(o->opus, OPUS_RESET_STATE);
    if (end) {
        page_t page;

        if ((rc = page_at(a, 0, &page)) != PAGE_FOUND) return rc;
        audio_take(a, page.size);
    }
    a->drop = (uint64_t)(place - end);
    return 0;
}

const surface_audio_codec_t surface_audio_ogg = {"Ogg", ogg_open, ogg_decode, ogg_seek, ogg_close};
