/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_player.h - Video playback without a window
 *
 * Decodes a file on a worker thread, a few pictures ahead of the clock, and
 * hands the desktop's loop the picture for the present moment.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_VIDEO_PLAYER_H
#define SURFACE_VIDEO_PLAYER_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef struct surface_video_player surface_video_player_t;

enum { SURFACE_VIDEO_OPENING, SURFACE_VIDEO_READY, SURFACE_VIDEO_FAILED };

/** @brief What a player says of itself; all of it is copied. */
typedef struct {
    int state;                      /**< SURFACE_VIDEO_OPENING, _READY or _FAILED */
    int codec;                      /**< SURFACE_VIDEO_H264 or _JPEG */
    int playing, ended, seeking;
    uint32_t width, height;         /**< the video's picture */
    uint32_t duration, position;    /**< milliseconds */
    uint32_t shown, skipped;        /**< pictures shown, and passed over late */
    char why[128];                  /**< a sentence, once it has failed */
} surface_video_status_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/* Every function is called on the desktop's loop, times in microseconds of
 * the clock its ticks receive. */

/** @brief Open @p path to fit pictures into @p w by @p h, starting at @p at
 *  milliseconds, paused.  @return the player, or NULL without memory. */
surface_video_player_t *surface_video_player_open(const char *path, uint32_t w, uint32_t h,
                                                  uint32_t at);

/** @brief End the player; its memory goes once its worker has stopped. */
void surface_video_player_close(surface_video_player_t *player);

/** @brief Play or pause; playing at the end starts from the beginning. */
void surface_video_player_play(surface_video_player_t *player, int on, int64_t now);

/** @brief Begin again whenever the end is reached, or stop there. */
void surface_video_player_loop(surface_video_player_t *player, int on);

/** @brief Go to @p at milliseconds: to the picture there when @p exact, else
 *  to the key picture before it, which takes less decoding. */
void surface_video_player_seek(surface_video_player_t *player, uint32_t at, int exact);

/** @brief Each desktop turn.  @return nonzero when another picture is due. */
int surface_video_player_tick(surface_video_player_t *player, int64_t now);

/** @brief The picture to show, its size and the pixels from one row to the
 *  next, or NULL before the first; valid until the next tick. */
const uint16_t *surface_video_player_picture(const surface_video_player_t *player,
                                             uint32_t *w, uint32_t *h, uint32_t *stride);

/** @brief The number of the picture surface_video_player_picture() returns;
 *  each later picture has a higher one. */
uint32_t surface_video_player_serial(const surface_video_player_t *player);

/** @brief Leave the picture numbered @p serial and every later one unchanged
 *  past the next ticks, until this is called with another number.
 *  UINT32_MAX, the state after opening, keeps none but the one
 *  surface_video_player_picture() returns. */
void surface_video_player_keep(surface_video_player_t *player, uint32_t serial);

void surface_video_player_status(const surface_video_player_t *player,
                                 surface_video_status_t *out);

#endif
