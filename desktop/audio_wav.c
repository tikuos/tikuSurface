/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_wav.c - WAV files
 *
 * Samples of 8, 16, 24 and 32 bits and 32-bit floats.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_codec.h"
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

#define FRAMES 1024u
#define CHANNELS 8u

enum { FORMAT_PCM = 1, FORMAT_FLOAT = 3, FORMAT_EXTENSIBLE = 0xFFFE };

typedef struct {
    unsigned channels, width;   /* width: bytes of one sample */
    int is_float;
    uint32_t first, frames;     /* where the samples start, and how many */
    int16_t pcm[FRAMES * CHANNELS];
} wav_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

/** @brief Read the "fmt " chunk of @p n bytes at @p p. */
static int wav_format(surface_audio_t *a, wav_t *w, const uint8_t *p, uint32_t n)
{
    unsigned format = le16(p), bits = le16(p + 14);

    if (format == FORMAT_EXTENSIBLE && n >= 26u) format = le16(p + 24);
    w->channels = le16(p + 2);
    w->width = bits / 8u;
    w->is_float = format == FORMAT_FLOAT;
    if ((format != FORMAT_PCM && format != FORMAT_FLOAT) || w->channels < 1u || w->channels > CHANNELS ||
        bits % 8u || w->width < 1u || w->width > 4u || (w->is_float && w->width != 4u) ||
        le16(p + 12) != w->channels * w->width)
        return audio_fail(a, "This kind of WAV file does not play here.");
    return audio_rate(a, audio_le32(p + 4));
}

static int wav_open(surface_audio_t *a)
{
    wav_t *w = a->state;
    int rc;

    if (!a->source.seek) return audio_fail(a, "WAV plays from a file, not from a station.");
    if (!w && (w = a->state = calloc(1, sizeof *w)) == NULL)
        return audio_fail(a, "There is not enough memory for the sound.");
    audio_take(a, 12);
    for (;;) {
        const uint8_t *p;
        uint32_t n;

        if ((rc = audio_need(a, 8)) != 0) return rc;
        p = audio_bytes(a);
        if (audio_have(a) < 8u) return audio_fail(a, "The WAV file holds no samples.");
        n = audio_le32(p + 4);
        if (!memcmp(p, "data", 4)) {
            uint32_t rest;

            audio_take(a, 8);
            if (!w->channels) return audio_fail(a, "The WAV file is damaged.");
            w->first = a->at;
            rest = a->source.size > w->first ? a->source.size - w->first : 0u;
            w->frames = (n && n < rest ? n : rest) / (w->channels * w->width);
            break;
        }
        audio_take(a, 8);
        if (!memcmp(p, "fmt ", 4)) {
            if (n < 16u) return audio_fail(a, "The WAV file is damaged.");
            if ((rc = audio_need(a, n < 40u ? n : 40u)) != 0) return rc;
            if (audio_have(a) < 16u) return audio_fail(a, "The WAV file is damaged.");
            if ((rc = wav_format(a, w, audio_bytes(a), n < audio_have(a) ? n : audio_have(a))) != 0)
                return rc;
        }
        audio_take(a, n);
        if (n & 1u) audio_take(a, 1);
    }
    a->left = w->frames;
    a->info.duration = (uint32_t)((uint64_t)w->frames * 1000u / a->native);
    a->info.kbps = a->native * w->channels * w->width / 125u;
    return 0;
}

static int wav_decode(surface_audio_t *a)
{
    wav_t *w = a->state;
    unsigned frame = w->channels * w->width;
    uint32_t n = FRAMES;
    const uint8_t *p;
    int rc = audio_need(a, n * frame);

    if (rc != 0) return rc;
    if (n > audio_have(a) / frame) n = audio_have(a) / frame;
    if (!n) return AUDIO_OVER;
    p = audio_bytes(a);
    for (uint32_t i = 0; i < n * w->channels; i++, p += w->width) {
        float f;

        if (w->is_float) {
            memcpy(&f, p, sizeof f);
            /* A NaN compares false and falls to the last branch. */
            w->pcm[i] = f >= 1.0f ? 32767 : f > -1.0f ? (int16_t)(f * 32767.0f) : -32768;
        } else if (w->width == 1u) {
            w->pcm[i] = (int16_t)((p[0] - 128) * 256);
        } else {                /* the two high bytes of the sample */
            w->pcm[i] = (int16_t)le16(p + w->width - 2u);
        }
    }
    audio_take(a, n * frame);
    audio_put(a, w->pcm, n, w->channels);
    return 0;
}

static int wav_seek(surface_audio_t *a, uint64_t sample)
{
    wav_t *w = a->state;

    if (sample > w->frames) sample = w->frames;
    a->left = w->frames - sample;
    return audio_go(a, w->first + (uint32_t)sample * w->channels * w->width);
}

static void wav_close(surface_audio_t *a) { free(a->state); }

const surface_audio_codec_t surface_audio_wav = {"WAV", wav_open, wav_decode, wav_seek, wav_close};
