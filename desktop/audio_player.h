/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_player.h - Sound on the speaker without a window
 *
 * Decodes a file or a stream on a worker, a second ahead of the speaker.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_AUDIO_PLAYER_H
#define SURFACE_AUDIO_PLAYER_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_decoder.h"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct surface_audio_player surface_audio_player_t;

/** @brief What is played. open() runs on a worker, close() on the desktop's
 *         loop once no worker reads any more. */
typedef struct {
    /** Fill in @p source. @return 0, or -1 with a sentence in @p why. */
    int (*open)(void *ctx, surface_audio_source_t *source, char *why, size_t max);
    void (*close)(void *ctx);
    void *ctx;
} surface_audio_input_t;

enum {
    SURFACE_AUDIO_OPENING,
    SURFACE_AUDIO_PLAYING,
    SURFACE_AUDIO_PAUSED,
    SURFACE_AUDIO_STARVED,      /**< a stream has nothing to play yet */
    SURFACE_AUDIO_ENDED,
    SURFACE_AUDIO_BROKEN
};

/** @brief What a player says of itself; all of it is copied. */
typedef struct {
    int state;
    int known;                  /**< info holds what the sound is */
    uint32_t position;          /**< milliseconds heard, from the beginning */
    uint32_t ahead;             /**< milliseconds the speaker still has to play */
    surface_audio_info_t info;
    char why[128];              /**< a sentence in SURFACE_AUDIO_BROKEN */
} surface_audio_status_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/* Every function is called on the desktop's loop. There is one speaker: a
 * player that begins to play pauses the one that plays. */

/** @brief Play @p input at @p volume, or with @p play 0 find out what it is
 *         and wait. @return the player, which closes @p input; or NULL
 *         without memory, with @p input closed. */
surface_audio_player_t *surface_audio_player_open(const surface_audio_input_t *input, int play,
                                                  unsigned volume);

/** @brief The same for the file at @p path. */
surface_audio_player_t *surface_audio_player_file(const char *path, int play, unsigned volume);

/** @brief Be silent at once and end; the memory goes when the worker has
 *         stopped. */
void surface_audio_player_close(surface_audio_player_t *player);

/** @brief Play or pause; playing at the end starts from the beginning. */
void surface_audio_player_play(surface_audio_player_t *player, int on);

/** @brief Continue a file from @p ms. */
void surface_audio_player_seek(surface_audio_player_t *player, uint32_t ms);

/** @brief The speaker's volume, 0 to 100, while this player has it. */
void surface_audio_player_volume(surface_audio_player_t *player, unsigned percent);

/** @brief Each desktop turn, with the clock its ticks receive. */
void surface_audio_player_tick(surface_audio_player_t *player, int64_t now);

void surface_audio_player_status(const surface_audio_player_t *player, surface_audio_status_t *out);

/** @brief The loudest sample, 0 to 255, in each of the last @p n 25ths of a
 *         second heard, the latest last. */
void surface_audio_player_levels(const surface_audio_player_t *player, uint8_t *out, unsigned n);

#endif
