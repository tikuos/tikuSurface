/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_decoder.h - Sound files and streams as samples
 *
 * Reads MP3, Ogg Vorbis, Ogg Opus, FLAC and WAV from a source of bytes and
 * gives mono 16-bit samples at a rate the speaker takes.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_AUDIO_DECODER_H
#define SURFACE_AUDIO_DECODER_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief What a read gives when it gives no bytes or samples. */
enum { SURFACE_AUDIO_END = 0, SURFACE_AUDIO_WAIT = -1, SURFACE_AUDIO_FAILED = -2 };

/** @brief Where the bytes come from: a file, or a stream without seek(). */
typedef struct {
    /** Up to @p max bytes, SURFACE_AUDIO_END after the last one,
     *  SURFACE_AUDIO_WAIT when a stream has none yet, or _FAILED. */
    int32_t (*read)(void *ctx, void *out, uint32_t max);
    int (*seek)(void *ctx, uint32_t at);    /**< 0, or -1; NULL for a stream */
    void *ctx;
    uint32_t size;                          /**< bytes in all, 0 for a stream */
    /** All that a stream gave was heard: it may keep back what comes until
     *  there is enough to go on. NULL when it does not. */
    void (*starved)(void *ctx);
} surface_audio_source_t;

/** @brief What the sound is; a stream's title changes as it plays. */
typedef struct {
    const char *format;         /**< "MP3", "Ogg Vorbis", "Opus", "FLAC" or "WAV" */
    uint32_t rate;              /**< samples a second, as read */
    uint32_t kbps;              /**< 0 when it is not known */
    uint32_t duration;          /**< milliseconds, 0 when it is not known */
    char title[128], artist[96], album[96];     /**< UTF-8, or empty */
} surface_audio_info_t;

typedef struct surface_audio surface_audio_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief A decoder over @p source, which stays the caller's to close.
 *  @return it, or NULL without memory. */
surface_audio_t *surface_audio_new(const surface_audio_source_t *source);

/** @brief Find the format and the first samples.
 *  @return 0, SURFACE_AUDIO_WAIT when it is to be called again once the
 *          stream has more bytes, or SURFACE_AUDIO_FAILED. */
int surface_audio_open(surface_audio_t *audio);

/** @brief Up to @p max samples. @return their number, SURFACE_AUDIO_END,
 *         SURFACE_AUDIO_WAIT or SURFACE_AUDIO_FAILED. */
int32_t surface_audio_read(surface_audio_t *audio, int16_t *out, uint32_t max);

/** @brief Continue from @p ms of a file. @return 0, or SURFACE_AUDIO_FAILED. */
int surface_audio_seek(surface_audio_t *audio, uint32_t ms);

/** @brief What is known of the sound once surface_audio_open() gave 0. */
const surface_audio_info_t *surface_audio_info(const surface_audio_t *audio);

/** @brief A sentence once something gave SURFACE_AUDIO_FAILED. */
const char *surface_audio_why(const surface_audio_t *audio);

void surface_audio_free(surface_audio_t *audio);

/** @brief Copy @p n bytes of text to @p out as UTF-8 on one line. Bytes that
 *         are no UTF-8 are read as Latin-1. */
void surface_audio_text(char *out, size_t max, const void *text, size_t n);

#endif
