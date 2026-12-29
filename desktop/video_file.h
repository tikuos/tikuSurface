/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_file.h - Video file reader
 *
 * Finds the frames of the first video track in an MP4, MOV or AVI file. The
 * file is read through a caller's function, its tables in windows of 1 KB,
 * so the reader's memory does not depend on the length of the video.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_VIDEO_FILE_H
#define SURFACE_VIDEO_FILE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define SURFACE_VIDEO_WINDOW 1024u  /**< bytes of a table held at a time */
#define SURFACE_VIDEO_CONFIG 512u   /**< H.264 parameter sets kept, bytes */
#define SURFACE_VIDEO_MARKS 64u     /**< places remembered in an AVI index */

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

enum { SURFACE_VIDEO_H264 = 1, SURFACE_VIDEO_JPEG };

/** @brief Where a file's bytes come from. */
typedef struct {
    /** Read exactly @p bytes at @p offset; 0, or nonzero on an error. */
    int (*read)(void *ctx, uint64_t offset, void *out, uint32_t bytes);
    void *ctx;
    uint64_t size;
} surface_video_source_t;

/** @brief One frame: where its bytes are, when it is shown and for how long,
 *  in units of 1/timescale second.  No bytes: the picture before it stays. */
typedef struct {
    uint64_t offset, time;
    uint32_t bytes, duration;
    int key;                /**< decodes without the frames before it */
} surface_video_frame_t;

/** @brief A table in the file, with the part of it read last. */
typedef struct {
    uint64_t at, held;      /**< first entry, and the offset of bytes[0] */
    uint32_t count, length; /**< entries, and bytes held */
    uint8_t bytes[SURFACE_VIDEO_WINDOW];
} surface_video_table_t;

/** @brief An open file. The caller reads the fields up to config_bytes; the
 *  rest is the reader's. */
typedef struct {
    int codec;
    uint32_t width, height;     /**< the picture, without H.264's padding */
    uint32_t coded_w, coded_h;  /**< the decoder's picture, whole macroblocks */
    uint32_t crop_x, crop_y;    /**< the picture's corner in the decoder's */
    uint32_t frames, timescale;
    uint64_t duration;          /**< of the video, in 1/timescale second */
    uint8_t config[SURFACE_VIDEO_CONFIG];   /**< parameter sets with start codes */
    uint32_t config_bytes;

    surface_video_source_t source;
    int avi, prefixed;          /* the container; units carry their length */
    surface_video_table_t sizes, chunks, runs, times, keys;
    uint32_t same_size, chunk_width;    /* one size for all, or 0; 4 or 8 */
    uint32_t run_step;          /* a run's chunks end where the next begins */
    struct {                    /* the frame found last */
        int valid;
        uint32_t frame, chunk, in_chunk, run, time_run, in_time;
        uint64_t offset, time;
        uint32_t entry;         /* AVI: its index entry */
    } last;
    uint64_t base;              /* AVI: what index offsets count from */
    char id[2];                 /* AVI: the track's chunk number */
    struct { uint32_t entry, frame; } marks[SURFACE_VIDEO_MARKS];
    uint32_t mark_count, mark_step;
} surface_video_file_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/**
 * @brief Read the file's headers and find its video track.
 * @param why Receives a sentence for the person when the file is refused.
 * @return 0, or -1 when the file cannot be read or holds no video this
 *         reader's decoders play.
 */
int surface_video_open(surface_video_file_t *file, const surface_video_source_t *source,
                       char *why, size_t why_bytes);

/** @brief Find frame @p n; the frame after the last one asked for costs
 *  least.  @return 0, or -1 when there is none or the file is damaged. */
int surface_video_frame(surface_video_file_t *file, uint32_t n, surface_video_frame_t *out);

/** @brief The frame shown at @p time, in 1/timescale second; the last frame
 *  past the end. */
uint32_t surface_video_frame_at(surface_video_file_t *file, uint64_t time);

/** @brief The last frame at or before @p n that decodes on its own. */
uint32_t surface_video_key_before(surface_video_file_t *file, uint32_t n);

/** @brief Put start codes in place of the unit lengths in one frame's
 *  @p bytes, when the file's frames carry lengths.  @return 0, or -1 when a
 *  length runs past the frame. */
int surface_video_start_codes(const surface_video_file_t *file, uint8_t *frame, uint32_t bytes);

/** @brief Whether pictures after this H.264 frame refer to it, by the mark of
 *  its first slice.  @p frame has start codes; one without a slice is not
 *  referred to. */
int surface_video_kept(const uint8_t *frame, uint32_t bytes);

#endif
