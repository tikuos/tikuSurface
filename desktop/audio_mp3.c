/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_mp3.c - MPEG audio, layers 1 to 3
 *
 * Decodes frames with minimp3. A file's length, its seek table and the
 * silence its encoder added come from the Xing or Info frame in front; a
 * file without one is taken to have a constant bit rate.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_codec.h"
#include <stdlib.h>
#include <string.h>

/* The board has no vector unit that minimp3 knows; the host runs the same
 * code as the board. */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "minimp3.h"

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define FRAME_BYTES 4096u       /* holds the longest frame and the next header */
#define SYNC_BYTES 16384u       /* of a file: ten frames that agree */
#define JUNK_MAX 262144u        /* bytes in front of the first frame */
#define DECODER_DELAY 529u      /* samples the decoder adds in front */

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    mp3dec_t decoder;
    uint32_t want, junk;
    uint32_t first, bytes;      /* where the frames start, and their bytes */
    uint64_t samples;           /* in all, or 0 */
    uint32_t delay;             /* samples to drop in front */
    int table;
    uint8_t toc[100];           /* of each hundredth, its place in 256ths */
    mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
} mp3_t;

/*---------------------------------------------------------------------------*/
/* THE FRAME IN FRONT                                                        */
/*---------------------------------------------------------------------------*/

/** @brief Read the Xing or Info frame of @p n bytes at @p p, whose sound has
 *         @p each samples a frame. @return 0 when it is an ordinary frame. */
static int xing(mp3_t *m, const uint8_t *p, uint32_t n, uint32_t each)
{
    int lsf = !(p[1] & 8u), mono = (p[3] & 0xC0u) == 0xC0u;
    uint32_t at = 4u + (lsf ? mono ? 9u : 17u : mono ? 17u : 32u), flags, frames = 0;

    if (n >= at + 10u && memcmp(p + at, "Xing", 4) && memcmp(p + at, "Info", 4)) at += 2u;  /* a CRC */
    if (n < at + 8u || (memcmp(p + at, "Xing", 4) && memcmp(p + at, "Info", 4))) return 0;
    flags = audio_be32(p + at + 4);
    at += 8u;
    if (flags & 1u) {
        if (n < at + 4u) return 1;
        frames = audio_be32(p + at);
        at += 4u;
    }
    if (flags & 2u) at += 4u;
    if (flags & 4u) {
        if (n < at + 100u) return 1;
        memcpy(m->toc, p + at, 100);
        m->table = 1;
        at += 100u;
    }
    if (flags & 8u) at += 4u;
    m->samples = (uint64_t)frames * each;
    /* An encoder's name, and 21 bytes on the samples it added at both ends. */
    if (n >= at + 24u && (!memcmp(p + at, "LAME", 4) || !memcmp(p + at, "Lav", 3))) {
        uint32_t front = (uint32_t)p[at + 21u] << 4 | p[at + 22u] >> 4;
        uint32_t back = (uint32_t)(p[at + 22u] & 15u) << 8 | p[at + 23u];

        m->delay = front + DECODER_DELAY;
        if (m->samples > front + back) m->samples -= front + back;
    }
    return 1;
}

/** @brief From the first frame, @p frame at the window's start: the length
 *         and the bit rate. */
static int describe(surface_audio_t *a, mp3_t *m, const mp3dec_frame_info_t *frame, uint32_t each)
{
    const uint8_t *p = audio_bytes(a);
    uint32_t n = (uint32_t)(frame->frame_bytes - frame->frame_offset);
    int rc = audio_rate(a, (uint32_t)frame->hz);

    if (rc != 0) return rc;
    a->info.kbps = (uint32_t)frame->bitrate_kbps;
    if (frame->layer == 3 && xing(m, p, n, each)) audio_take(a, n);
    if (!a->source.seek) m->samples = 0;        /* of one file, and a stream goes on after it */
    m->first = a->at + a->skip;
    m->bytes = a->source.size > m->first ? a->source.size - m->first : 0u;
    if (m->samples) {
        a->info.duration = (uint32_t)(m->samples * 1000u / a->native);
        if (m->bytes && a->info.duration)
            a->info.kbps = (uint32_t)((uint64_t)m->bytes * 8u / a->info.duration);
        a->left = m->samples;
    } else if (a->info.kbps) {
        m->samples = (uint64_t)m->bytes * a->native / (a->info.kbps * 125u);
        a->info.duration = (uint32_t)((uint64_t)m->bytes * 8u / a->info.kbps);
    }
    a->drop = m->delay;
    mp3dec_init(&m->decoder);
    return 0;
}

/*---------------------------------------------------------------------------*/
/* THE FORMAT                                                                */
/*---------------------------------------------------------------------------*/

static int mp3_open(surface_audio_t *a)
{
    mp3_t *m = a->state;
    mp3dec_frame_info_t frame = {0};
    int rc, each;

    if (!m) {
        if ((m = a->state = calloc(1, sizeof *m)) == NULL)
            return audio_fail(a, "There is not enough memory for the sound.");
        m->want = a->source.seek ? SYNC_BYTES : FRAME_BYTES;
    }
    for (;;) {
        if ((rc = audio_need(a, m->want)) != 0) return rc;
        each = mp3dec_decode_frame(&m->decoder, audio_bytes(a), (int)audio_have(a), NULL, &frame);
        if (each > 0) break;
        m->junk += (uint32_t)frame.frame_bytes;
        audio_take(a, (uint32_t)frame.frame_bytes);
        if (!frame.frame_bytes) m->want += FRAME_BYTES;
        if (m->junk > JUNK_MAX || m->want > JUNK_MAX || (a->ended && !frame.frame_bytes))
            return audio_fail(a, "This is no sound that plays here. MP3, Ogg, FLAC and WAV do.");
    }
    audio_take(a, (uint32_t)frame.frame_offset);
    return describe(a, m, &frame, (uint32_t)each);
}

static int mp3_decode(surface_audio_t *a)
{
    mp3_t *m = a->state;
    mp3dec_frame_info_t frame = {0};
    int rc = audio_need(a, FRAME_BYTES), n;

    if (rc != 0) return rc;
    if (!audio_have(a)) return AUDIO_OVER;
    n = mp3dec_decode_frame(&m->decoder, audio_bytes(a), (int)audio_have(a), m->pcm, &frame);
    if (!frame.frame_bytes) {
        /* No frame is whole: the rest of a file, or a stream's next bytes. */
        if (a->ended) audio_take(a, audio_have(a));
        else if (audio_have(a) >= JUNK_MAX) audio_take(a, audio_have(a) - FRAME_BYTES);
        else return audio_need(a, audio_have(a) + 1u);
        return 0;
    }
    audio_take(a, (uint32_t)frame.frame_bytes);
    if (n > 0 && (uint32_t)frame.hz == a->native)
        audio_put(a, m->pcm, (uint32_t)n, (unsigned)frame.channels);
    return 0;
}

static int mp3_seek(surface_audio_t *a, uint64_t sample)
{
    mp3_t *m = a->state;
    uint64_t part, place;
    int rc;

    if (!m->samples) return audio_fail(a, "The length of this sound is not known.");
    if (sample > m->samples) sample = m->samples;
    part = sample * 25600u / m->samples;        /* of 100 in the high bits, 256ths in the low */
    if (m->table && part < 25600u) {
        uint32_t i = (uint32_t)(part >> 8), low = m->toc[i], high = i < 99u ? m->toc[i + 1u] : 256u;

        if (high < low) high = low;
        place = ((uint64_t)low * 256u + (high - low) * (part & 255u)) * m->bytes >> 16;
    } else {
        place = (uint64_t)m->bytes * sample / m->samples;
    }
    if ((rc = audio_go(a, m->first + (uint32_t)place)) != 0) return rc;
    mp3dec_init(&m->decoder);
    a->drop = sample ? 0u : m->delay;
    a->left = a->left == AUDIO_ENDLESS ? AUDIO_ENDLESS : m->samples - sample;
    return 0;
}

static void mp3_close(surface_audio_t *a) { free(a->state); }

const surface_audio_codec_t surface_audio_mp3 = {"MP3", mp3_open, mp3_decode, mp3_seek, mp3_close};
