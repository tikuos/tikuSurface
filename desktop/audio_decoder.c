/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_decoder.c - Sound files and streams as samples
 *
 * Keeps a window over the bytes, reads an ID3 tag in front of them, chooses
 * the format by its first bytes, and mixes what the format decodes to one
 * channel at a rate of the speaker.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_codec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define WINDOW_MAX (2u << 20)   /* the largest window: a Vorbis header with a picture */
#define READ_BYTES 16384u       /* asked of a source at once */
#define TEXT_FRAME_MAX 1024u    /* a longer ID3 text is passed over */
#define ID3_HEAD 10u

/*---------------------------------------------------------------------------*/
/* THE WINDOW                                                                */
/*---------------------------------------------------------------------------*/

int audio_fail(surface_audio_t *a, const char *why)
{
    if (!a->why[0]) snprintf(a->why, sizeof a->why, "%s", why);
    return SURFACE_AUDIO_FAILED;
}

/** @brief Read once into the window, which has room for it. */
static int more(surface_audio_t *a, uint32_t max)
{
    int32_t got = a->source.read(a->source.ctx, a->bytes + a->to, max);

    if (got > 0) a->to += (uint32_t)got;
    else if (got == SURFACE_AUDIO_END) a->ended = 1;
    else if (got == SURFACE_AUDIO_WAIT) return SURFACE_AUDIO_WAIT;
    else return audio_fail(a, "The sound could not be read.");
    return 0;
}

/** @brief Pass over the bytes that are still to be passed over. */
static int skip(surface_audio_t *a)
{
    while (a->skip) {
        uint32_t n = audio_have(a) < a->skip ? audio_have(a) : a->skip;
        int rc;

        a->from += n;
        a->at += n;
        a->skip -= n;
        if (!a->skip) break;
        if (a->ended) {
            a->skip = 0;
            break;
        }
        if (a->source.seek && a->skip >= a->source.size - a->at) {      /* past the end */
            a->at = a->source.size;
            a->ended = 1;
            a->from = a->to = a->skip = 0;
            break;
        }
        if (a->source.seek && a->skip > READ_BYTES) return audio_go(a, a->at + a->skip);
        a->from = a->to = 0;
        if ((rc = more(a, READ_BYTES)) != 0) return rc;
    }
    return 0;
}

int audio_need(surface_audio_t *a, uint32_t n)
{
    int rc;

    if (!a->bytes) {
        a->bytes = malloc(a->room = 2u * READ_BYTES);
        if (!a->bytes) return audio_fail(a, "There is not enough memory for the sound.");
    }
    if ((rc = skip(a)) != 0) return rc;
    while (audio_have(a) < n && !a->ended) {
        if (a->room - a->to < READ_BYTES && a->from) {
            memmove(a->bytes, a->bytes + a->from, audio_have(a));
            a->to -= a->from;
            a->from = 0;
        }
        if (a->room - a->to < READ_BYTES) {
            uint32_t room = a->room * 2u;
            uint8_t *bytes = room <= WINDOW_MAX ? realloc(a->bytes, room) : NULL;

            if (!bytes) return audio_fail(a, "There is not enough memory for the sound.");
            a->bytes = bytes;
            a->room = room;
        }
        if ((rc = more(a, READ_BYTES)) != 0) return rc;
    }
    return 0;
}

void audio_take(surface_audio_t *a, uint32_t n)
{
    uint32_t have = audio_have(a), now = n < have ? n : have;

    a->from += now;
    a->at += now;
    n -= now;
    a->skip = n < UINT32_MAX - a->skip ? a->skip + n : UINT32_MAX;
}

int audio_go(surface_audio_t *a, uint32_t at)
{
    if (!a->source.seek || a->source.seek(a->source.ctx, at) != 0)
        return audio_fail(a, "The sound could not be read.");
    a->at = at;
    a->from = a->to = a->skip = 0;
    a->ended = 0;
    return 0;
}

/*---------------------------------------------------------------------------*/
/* THE SAMPLES                                                               */
/*---------------------------------------------------------------------------*/

int audio_rate(surface_audio_t *a, uint32_t rate)
{
    static const uint32_t rates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};

    a->native = rate;
    for (uint32_t step = 1; step <= 8u; step++)
        for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; i++)
            if (rate == rates[i] * step) {
                a->step = step;
                a->info.rate = rates[i];
                return 0;
            }
    return audio_fail(a, "The speaker does not play sound at this sample rate.");
}

/** @brief Put one sample of the sound's own rate. */
static inline void put(surface_audio_t *a, int32_t v)
{
    if (a->step > 1u) {
        a->sum += v;
        if (++a->summed < a->step) return;
        v = a->sum / (int32_t)a->step;
        a->sum = 0;
        a->summed = 0;
    }
    if (a->pcm_n < AUDIO_BLOCK) a->pcm[a->pcm_n++] = (int16_t)v;
}

/** @brief Of @p frames decoded, pass over those to drop and those past the
 *         end. @return how many to put, the first at @p *from. */
static uint32_t wanted(surface_audio_t *a, uint32_t frames, uint32_t *from)
{
    uint32_t n = frames;

    *from = a->drop < frames ? (uint32_t)a->drop : frames;
    a->drop -= *from;
    n -= *from;
    if (a->left != AUDIO_ENDLESS) {
        if (n > a->left) n = (uint32_t)a->left;
        a->left -= n;
    }
    return n;
}

void audio_put(surface_audio_t *a, const int16_t *pcm, uint32_t frames, unsigned channels)
{
    uint32_t from, n = wanted(a, frames, &from);

    pcm += (size_t)from * channels;
    if (channels == 1u) {
        for (uint32_t i = 0; i < n; i++) put(a, pcm[i]);
    } else if (channels == 2u) {
        for (uint32_t i = 0; i < n; i++, pcm += 2) put(a, (pcm[0] + pcm[1]) / 2);
    } else {
        for (uint32_t i = 0; i < n; i++, pcm += channels) {
            int32_t sum = 0;

            for (unsigned c = 0; c < channels; c++) sum += pcm[c];
            put(a, sum / (int32_t)channels);
        }
    }
}

void audio_put_float(surface_audio_t *a, float *const *pcm, uint32_t frames, unsigned channels)
{
    uint32_t from, n = wanted(a, frames, &from);
    float scale = 32767.0f / (float)channels;

    for (uint32_t i = from; i < from + n; i++) {
        float sum = 0;

        for (unsigned c = 0; c < channels; c++) sum += pcm[c][i];
        sum *= scale;
        /* A NaN compares false and falls to the last branch. */
        put(a, sum >= 32767.0f ? 32767 : sum > -32768.0f ? (int32_t)sum : -32768);
    }
}

/*---------------------------------------------------------------------------*/
/* TEXT                                                                      */
/*---------------------------------------------------------------------------*/

/** @brief The bytes of the UTF-8 character at @p p, or 0 when it is none. */
static unsigned utf8(const uint8_t *p, size_t n)
{
    unsigned more_bytes = p[0] < 0x80u ? 0u : p[0] >= 0xC2u && p[0] < 0xE0u ? 1u :
                          p[0] >= 0xE0u && p[0] < 0xF0u ? 2u : p[0] >= 0xF0u && p[0] < 0xF5u ? 3u : 4u;

    if (more_bytes > 3u || more_bytes >= n) return 0;
    for (unsigned i = 1; i <= more_bytes; i++)
        if ((p[i] & 0xC0u) != 0x80u) return 0;
    if ((p[0] == 0xE0u && p[1] < 0xA0u) || (p[0] == 0xEDu && p[1] >= 0xA0u) ||
        (p[0] == 0xF0u && p[1] < 0x90u) || (p[0] == 0xF4u && p[1] >= 0x90u)) return 0;
    return more_bytes + 1u;
}

/** @brief Add the character @p code to @p out as UTF-8 when it fits; a
 *         control character becomes a space. */
static void add(char *out, size_t max, size_t *used, uint32_t code)
{
    uint8_t b[4];
    unsigned n;

    if (code < 0x20u || (code >= 0x7Fu && code < 0xA0u)) code = ' ';
    if (code == ' ' && (*used == 0 || out[*used - 1u] == ' ')) return;
    if (code < 0x80u) {
        b[0] = (uint8_t)code;
        n = 1;
    } else if (code < 0x800u) {
        b[0] = (uint8_t)(0xC0u | code >> 6);
        b[1] = (uint8_t)(0x80u | (code & 63u));
        n = 2;
    } else if (code < 0x10000u) {
        b[0] = (uint8_t)(0xE0u | code >> 12);
        b[1] = (uint8_t)(0x80u | (code >> 6 & 63u));
        b[2] = (uint8_t)(0x80u | (code & 63u));
        n = 3;
    } else {
        b[0] = (uint8_t)(0xF0u | code >> 18);
        b[1] = (uint8_t)(0x80u | (code >> 12 & 63u));
        b[2] = (uint8_t)(0x80u | (code >> 6 & 63u));
        b[3] = (uint8_t)(0x80u | (code & 63u));
        n = 4;
    }
    if (*used + n >= max) return;
    memcpy(out + *used, b, n);
    *used += n;
}

static void finish_text(char *out, size_t used)
{
    while (used && out[used - 1u] == ' ') used--;
    out[used] = '\0';
}

void surface_audio_text(char *out, size_t max, const void *text, size_t n)
{
    const uint8_t *p = text;
    size_t used = 0, i = 0;
    int latin = 0;

    for (size_t k = 0; k < n && p[k]; ) {
        unsigned len = utf8(p + k, n - k);

        if (!len) latin = 1;
        k += len ? len : 1u;
    }
    while (i < n && p[i]) {
        unsigned len = latin ? 1u : utf8(p + i, n - i);
        uint32_t code = p[i];

        if (len > 1u) {
            code &= 0x7Fu >> len;
            for (unsigned k = 1; k < len; k++) code = code << 6 | (p[i + k] & 63u);
        }
        add(out, max, &used, code);
        i += len;
    }
    finish_text(out, used);
}

/** @brief Copy UTF-16 text to @p out as UTF-8; a byte order mark in front
 *         says the order, which is else @p big. */
static void utf16_text(char *out, size_t max, const uint8_t *p, size_t n, int big)
{
    size_t used = 0;

    if (n >= 2u && ((p[0] == 0xFFu && p[1] == 0xFEu) || (p[0] == 0xFEu && p[1] == 0xFFu))) {
        big = p[0] == 0xFEu;
        p += 2;
        n -= 2u;
    }
    for (size_t i = 0; i + 1u < n; i += 2u) {
        uint32_t code = big ? (uint32_t)p[i] << 8 | p[i + 1u] : p[i] | (uint32_t)p[i + 1u] << 8;

        if (!code) break;
        if (code >= 0xD800u && code < 0xDC00u && i + 3u < n) {
            uint32_t low = big ? (uint32_t)p[i + 2u] << 8 | p[i + 3u] :
                                 p[i + 2u] | (uint32_t)p[i + 3u] << 8;

            if (low >= 0xDC00u && low < 0xE000u) {
                code = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
                i += 2u;
            }
        }
        if (code >= 0xD800u && code < 0xE000u) code = '?';
        add(out, max, &used, code);
    }
    finish_text(out, used);
}

void audio_comment(surface_audio_t *a, const char *text, size_t n)
{
    const struct { const char *key; char *out; size_t max; } field[] = {
        {"TITLE=", a->info.title, sizeof a->info.title},
        {"ARTIST=", a->info.artist, sizeof a->info.artist},
        {"ALBUM=", a->info.album, sizeof a->info.album}};

    for (unsigned i = 0; i < sizeof field / sizeof field[0]; i++) {
        size_t key = strlen(field[i].key);

        if (n > key && !field[i].out[0] && !strncasecmp(text, field[i].key, key))
            surface_audio_text(field[i].out, field[i].max, text + key, n - key);
    }
}

void audio_comments(surface_audio_t *a, const uint8_t *p, size_t n)
{
    uint32_t len, count;

    if (n < 8u || (len = audio_le32(p)) > n - 8u) return;
    count = audio_le32(p + 4u + len);
    p += 8u + len;
    n -= 8u + len;
    while (count-- && n >= 4u && (len = audio_le32(p)) <= n - 4u) {
        audio_comment(a, (const char *)p + 4, len);
        p += 4u + len;
        n -= 4u + len;
    }
}

/*---------------------------------------------------------------------------*/
/* THE ID3 TAG                                                               */
/*---------------------------------------------------------------------------*/

static uint32_t seven(const uint8_t *p)
{
    return (uint32_t)(p[0] & 127u) << 21 | (uint32_t)(p[1] & 127u) << 14 |
           (uint32_t)(p[2] & 127u) << 7 | (p[3] & 127u);
}

/** @brief Take the text of the frame @p id, whose first byte is its
 *         encoding, when it is the title, the artist or the album. */
static void id3_text(surface_audio_t *a, const char *id, const uint8_t *p, uint32_t n)
{
    int which = !strncmp(id, "TIT2", 4) || !strncmp(id, "TT2", 3) ? 0 :
                !strncmp(id, "TPE1", 4) || !strncmp(id, "TP1", 3) ? 1 :
                !strncmp(id, "TALB", 4) || !strncmp(id, "TAL", 3) ? 2 : -1;
    char *out = which == 0 ? a->info.title : which == 1 ? a->info.artist : a->info.album;
    size_t max = which == 0 ? sizeof a->info.title : which == 1 ? sizeof a->info.artist :
                 sizeof a->info.album;

    if (which < 0 || n < 2u) return;
    if (p[0] == 1u || p[0] == 2u) utf16_text(out, max, p + 1, n - 1u, p[0] == 2u);
    else surface_audio_text(out, max, p + 1, n - 1u);
}

/** @brief Pass over the ID3v2 tag at the window's start, and take its texts
 *         when the sound is a file. */
static int id3(surface_audio_t *a)
{
    const uint8_t *p = audio_bytes(a);
    unsigned version = p[3], head = version == 2u ? 6u : 10u, name = version == 2u ? 3u : 4u;
    uint32_t end = a->at + ID3_HEAD + seven(p + 6) + (p[5] & 0x10u ? ID3_HEAD : 0u);
    int rc, plain = a->source.seek && version >= 2u && version <= 4u && !(p[5] & 0x80u);
    int extended = version >= 3u && (p[5] & 0x40u);

    audio_take(a, ID3_HEAD);
    if (plain && extended) {
        if ((rc = audio_need(a, 4)) != 0) return rc;
        if (audio_have(a) < 4u) return 0;
        p = audio_bytes(a);
        audio_take(a, version == 4u ? seven(p) : audio_be32(p) + 4u);
    }
    while (plain && a->at + a->skip < end && end - a->at - a->skip > head) {
        char id[5] = {0};
        uint32_t n;

        if ((rc = audio_need(a, head)) != 0) return rc;
        p = audio_bytes(a);
        if (audio_have(a) < head || !p[0]) break;
        memcpy(id, p, name);
        n = version == 2u ? (uint32_t)p[3] << 16 | (uint32_t)p[4] << 8 | p[5] :
            version == 4u ? seven(p + 4) : audio_be32(p + 4);
        audio_take(a, head);
        if (n > end - a->at) break;
        if (id[0] == 'T' && n <= TEXT_FRAME_MAX) {
            if ((rc = audio_need(a, n)) != 0) return rc;
            if (audio_have(a) < n) break;
            id3_text(a, id, audio_bytes(a), n);
        }
        audio_take(a, n);
    }
    a->skip = 0;
    audio_take(a, end > a->at ? end - a->at : 0u);
    return 0;
}

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

surface_audio_t *surface_audio_new(const surface_audio_source_t *source)
{
    surface_audio_t *a = calloc(1, sizeof *a);

    if (!a) return NULL;
    a->source = *source;
    a->step = 1;
    a->left = AUDIO_ENDLESS;
    return a;
}

/** @brief Choose the format by the first bytes, after any ID3 tags. */
static int choose(surface_audio_t *a)
{
    const uint8_t *p;
    int rc;

    for (;;) {
        if ((rc = audio_need(a, 16)) != 0) return rc;
        p = audio_bytes(a);
        if (audio_have(a) < 16u) return audio_fail(a, "The file holds no sound.");
        if (memcmp(p, "ID3", 3) || p[3] == 0xFFu) break;
        if ((rc = id3(a)) != 0) return rc;
    }
    if (!memcmp(p, "OggS", 4)) a->codec = &surface_audio_ogg;
    else if (!memcmp(p, "fLaC", 4)) a->codec = &surface_audio_flac;
    else if (!memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVE", 4)) a->codec = &surface_audio_wav;
    else if (!memcmp(p + 4, "ftyp", 4) || (p[0] == 0xFFu && (p[1] & 0xF6u) == 0xF0u) ||
             !memcmp(p, "ADIF", 4))
        return audio_fail(a, "AAC sound does not play here. MP3, Ogg, FLAC and WAV do.");
    else a->codec = &surface_audio_mp3;
    a->info.format = a->codec->name;
    return 0;
}

int surface_audio_open(surface_audio_t *a)
{
    int rc;

    if (a->why[0]) return SURFACE_AUDIO_FAILED;
    if (a->opened) return 0;
    if (!a->codec && (rc = choose(a)) != 0) return rc;
    if ((rc = a->codec->open(a)) != 0) return rc;
    a->opened = 1;
    return 0;
}

int32_t surface_audio_read(surface_audio_t *a, int16_t *out, uint32_t max)
{
    uint32_t n;
    int rc;

    if (a->why[0] || !a->opened) return SURFACE_AUDIO_FAILED;
    while (a->pcm_at == a->pcm_n) {
        a->pcm_at = a->pcm_n = 0;
        if (!a->left) return SURFACE_AUDIO_END;
        rc = a->codec->decode(a);
        if (a->pcm_n) break;
        if (rc != 0) return rc == AUDIO_OVER ? SURFACE_AUDIO_END : rc;
    }
    n = a->pcm_n - a->pcm_at < max ? a->pcm_n - a->pcm_at : max;
    memcpy(out, a->pcm + a->pcm_at, n * sizeof *out);
    a->pcm_at += n;
    return (int32_t)n;
}

int surface_audio_seek(surface_audio_t *a, uint32_t ms)
{
    if (!a->opened || !a->source.seek) return SURFACE_AUDIO_FAILED;
    if (a->info.duration && ms > a->info.duration) ms = a->info.duration;
    a->why[0] = '\0';
    a->pcm_at = a->pcm_n = a->summed = 0;
    a->sum = 0;
    return a->codec->seek(a, (uint64_t)ms * a->native / 1000u);
}

const surface_audio_info_t *surface_audio_info(const surface_audio_t *a) { return &a->info; }
const char *surface_audio_why(const surface_audio_t *a) { return a->why; }

void surface_audio_free(surface_audio_t *a)
{
    if (!a) return;
    if (a->codec) a->codec->close(a);
    free(a->bytes);
    free(a);
}
