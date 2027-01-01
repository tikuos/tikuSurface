/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_codec.h - What the sound formats share
 *
 * The window over a sound's bytes, and the place where a format puts the
 * samples it decoded. Used by audio_decoder.c and the audio_*.c formats.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_AUDIO_CODEC_H
#define SURFACE_AUDIO_CODEC_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_decoder.h"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

#define AUDIO_BLOCK 8192u       /* the most samples a format puts at once */
#define AUDIO_ENDLESS UINT64_MAX
#define AUDIO_OVER 1            /* decode() came to the end of the sound */

/** @brief One format. Its functions give 0, or a negative code of
 *         audio_decoder.h. */
typedef struct {
    const char *name;
    /** Called again after SURFACE_AUDIO_WAIT, with the window as it was left. */
    int (*open)(surface_audio_t *a);
    /** Decode some: 0 whether or not that gave samples, or AUDIO_OVER. */
    int (*decode)(surface_audio_t *a);
    /** Continue from @p sample of the sound at its own rate. */
    int (*seek)(surface_audio_t *a, uint64_t sample);
    void (*close)(surface_audio_t *a);
} surface_audio_codec_t;

struct surface_audio {
    surface_audio_source_t source;
    surface_audio_info_t info;
    char why[128];
    const surface_audio_codec_t *codec;
    void *state;                /* the codec's, NULL before its open */
    int opened;

    /* The window: bytes[from..to) of the source, the first at offset at. */
    uint8_t *bytes;
    uint32_t room, from, to, at;
    uint32_t skip;              /* bytes to pass over before the next */
    int ended;                  /* the source has no more */

    /* The samples put and not read. */
    uint32_t native;            /* the sound's own rate */
    uint32_t step;              /* so many of its samples make one */
    int32_t sum;
    uint32_t summed;
    uint64_t drop, left;        /* samples to drop, then to put before the end */
    uint32_t pcm_at, pcm_n;
    int16_t pcm[AUDIO_BLOCK];
};

extern const surface_audio_codec_t surface_audio_mp3, surface_audio_ogg, surface_audio_flac,
    surface_audio_wav;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Fail with the sentence @p why unless there is one already.
 *  @return SURFACE_AUDIO_FAILED. */
int audio_fail(surface_audio_t *a, const char *why);

/** @brief Have @p n bytes in the window. @return 0 when it has them or the
 *         source ended before them, or a code. */
int audio_need(surface_audio_t *a, uint32_t n);

static inline const uint8_t *audio_bytes(const surface_audio_t *a) { return a->bytes + a->from; }
static inline uint32_t audio_have(const surface_audio_t *a) { return a->to - a->from; }

/** @brief Pass over @p n bytes, which may reach past the window. */
void audio_take(surface_audio_t *a, uint32_t n);

/** @brief Continue at byte @p at of a file. @return 0, or a code. */
int audio_go(surface_audio_t *a, uint32_t at);

/** @brief Say the sound's own rate. @return 0, or a code for one that no
 *         whole number of samples brings to a rate of the speaker. */
int audio_rate(surface_audio_t *a, uint32_t rate);

/** @brief Put @p frames of @p channels interleaved samples. */
void audio_put(surface_audio_t *a, const int16_t *pcm, uint32_t frames, unsigned channels);

/** @brief Put @p frames of one float in -1..1 for each of @p channels. */
void audio_put_float(surface_audio_t *a, float *const *pcm, uint32_t frames, unsigned channels);

/** @brief Take the title, artist or album from a comment "KEY=value". */
void audio_comment(surface_audio_t *a, const char *text, size_t n);

/** @brief Take them from a block of Vorbis comments. */
void audio_comments(surface_audio_t *a, const uint8_t *block, size_t n);

static inline uint32_t audio_le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint32_t audio_be32(const uint8_t *p)
{
    return p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24;
}

#endif
