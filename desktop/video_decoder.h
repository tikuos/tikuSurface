/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_decoder.h - Video decoders and their pictures
 *
 * What a decoder offers the video player, and the conversion of a decoded
 * picture into the desktop's pixels at the size it is shown.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_VIDEO_DECODER_H
#define SURFACE_VIDEO_DECODER_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "video_file.h"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief A decoded picture: RGB565 pixels at @c rgb, or 8-bit planes when
 *  that is NULL.  The first bytes are the shown picture's corner. */
typedef struct {
    const uint16_t *rgb;
    uint32_t rgb_stride;        /**< in pixels */
    const uint8_t *y, *u, *v;
    uint32_t y_stride, c_stride;
    uint32_t width, height;     /**< the shown picture, in luma samples */
    uint8_t half_w, half_h;     /**< chroma has half the columns, the rows */
    uint8_t full;               /**< luma spans 0..255, not 16..235 */
} surface_video_picture_t;

/** @brief Called when a picture decode() answered 2 for is complete; from
 *  any thread, perhaps before decode() returns. */
typedef void (*surface_video_done_t)(void *context);

/** @brief A decoder. Each function runs on the player's worker thread. */
typedef struct {
    /** Make a decoder for @p file; 0, or -1 with a sentence in @p why. */
    int (*open)(void **state, const surface_video_file_t *file, surface_video_done_t done,
                void *context, char *why, size_t why_bytes);
    /** Decode one frame, which it may change; with no @p out, only what later
     *  frames need of it.  The picture may go into the @p bytes at @p room,
     *  which @c rgb then names; others stay valid until the next call.
     *  @return 0, 1 when the frame gave no picture, 2 when it is still being
     *  written into @p room, or -1.  The one before is complete by then. */
    int (*decode)(void *state, uint8_t *frame, uint32_t frame_bytes, uint16_t *room, size_t bytes,
                  surface_video_picture_t *out);
    /** Wait until the last picture is complete; NULL when none is late. */
    void (*finish)(void *state);
    void (*close)(void *state);
} surface_video_decoder_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief The platform's decoder for @p codec, or NULL when it has none. */
const surface_video_decoder_t *surface_video_decoder(int codec);

/** @brief Memory for a picture, from the platform: @p bytes on a 64-byte
 *  line, or NULL.  Called on a thread that may wait. */
void *surface_video_take(size_t bytes);

/** @brief Give back what surface_video_take() returned, or NULL. */
void surface_video_give(void *memory);

/** @brief The largest size of @p width by @p height's shape inside *@p w by
 *  *@p h, written back there; at least one pixel each way. */
void surface_video_fit(uint32_t width, uint32_t height, uint32_t *w, uint32_t *h);

/** @brief Draw @p picture into the @p w by @p h RGB565 pixels at @p out,
 *  scaled by taking the nearest sample. */
void surface_video_render(const surface_video_picture_t *picture, uint16_t *out,
                          uint32_t w, uint32_t h);

#endif
