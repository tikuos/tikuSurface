/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_flac.c - FLAC files
 *
 * Decodes with dr_flac, which reads and moves in the file itself. FLAC in
 * an Ogg file comes here from audio_ogg.c.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_codec.h"
#include <stdlib.h>
#include <string.h>

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_SIMD
#include "dr_flac.h"

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

#define FRAMES 1024u
#define CHANNELS 8u

typedef struct {
    drflac *file;
    int16_t pcm[FRAMES * CHANNELS];
} flac_t;

/*---------------------------------------------------------------------------*/
/* THE BYTES                                                                 */
/*---------------------------------------------------------------------------*/

static size_t flac_read(void *ctx, void *out, size_t n)
{
    surface_audio_t *a = ctx;
    size_t done = 0;

    while (done < n && audio_need(a, 1) == 0 && audio_have(a)) {
        uint32_t part = audio_have(a) < n - done ? audio_have(a) : (uint32_t)(n - done);

        memcpy((uint8_t *)out + done, audio_bytes(a), part);
        audio_take(a, part);
        done += part;
    }
    return done;
}

static drflac_bool32 flac_move(void *ctx, int offset, drflac_seek_origin origin)
{
    surface_audio_t *a = ctx;
    int64_t at = (origin == DRFLAC_SEEK_SET ? 0 : origin == DRFLAC_SEEK_CUR ? (int64_t)a->at :
                  (int64_t)a->source.size) + offset;

    return at >= 0 && at <= (int64_t)a->source.size && audio_go(a, (uint32_t)at) == 0;
}

static drflac_bool32 flac_tell(void *ctx, drflac_int64 *at)
{
    *at = ((surface_audio_t *)ctx)->at;
    return DRFLAC_TRUE;
}

static void flac_meta(void *ctx, drflac_metadata *meta)
{
    if (meta->type == DRFLAC_METADATA_BLOCK_TYPE_VORBIS_COMMENT && meta->pRawData)
        audio_comments(ctx, meta->pRawData, meta->rawDataSize);
}

/*---------------------------------------------------------------------------*/
/* THE FORMAT                                                                */
/*---------------------------------------------------------------------------*/

static int flac_open(surface_audio_t *a)
{
    flac_t *f;
    int rc;

    if (!a->source.seek) return audio_fail(a, "FLAC plays from a file, not from a station.");
    if ((f = a->state = calloc(1, sizeof *f)) == NULL)
        return audio_fail(a, "There is not enough memory for the sound.");
    if ((rc = audio_go(a, 0)) != 0) return rc;
    f->file = drflac_open_with_metadata(flac_read, flac_move, flac_tell, flac_meta, a, NULL);
    if (!f->file) return audio_fail(a, "The FLAC file is damaged.");
    if (f->file->channels < 1u || f->file->channels > CHANNELS)
        return audio_fail(a, "The FLAC file is damaged.");
    if ((rc = audio_rate(a, f->file->sampleRate)) != 0) return rc;
    a->info.duration = (uint32_t)(f->file->totalPCMFrameCount * 1000u / a->native);
    if (a->info.duration) a->info.kbps = (uint32_t)((uint64_t)a->source.size * 8u / a->info.duration);
    return 0;
}

static int flac_decode(surface_audio_t *a)
{
    flac_t *f = a->state;
    uint32_t n = (uint32_t)drflac_read_pcm_frames_s16(f->file, FRAMES, f->pcm);

    if (a->why[0]) return SURFACE_AUDIO_FAILED;
    if (!n) return AUDIO_OVER;
    audio_put(a, f->pcm, n, f->file->channels);
    return 0;
}

static int flac_seek(surface_audio_t *a, uint64_t sample)
{
    flac_t *f = a->state;

    return drflac_seek_to_pcm_frame(f->file, sample) ? 0 :
           audio_fail(a, "The sound could not be moved there.");
}

static void flac_close(surface_audio_t *a)
{
    flac_t *f = a->state;

    if (f && f->file) drflac_close(f->file);
    free(f);
}

const surface_audio_codec_t surface_audio_flac = {"FLAC", flac_open, flac_decode, flac_seek,
                                                  flac_close};
