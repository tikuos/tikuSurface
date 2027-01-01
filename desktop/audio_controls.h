/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * audio_controls.h - The controls of a window that plays sound
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_AUDIO_CONTROLS_H
#define SURFACE_AUDIO_CONTROLS_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_player.h"
#include "tiku_gfx.h"
#include "tiku_slider.h"
#include "tiku_ui.h"

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define SURFACE_AUDIO_BARS 16           /**< in the picture of the sound */
#define SURFACE_AUDIO_BARS_US 80000     /**< between two of these pictures */
#define SURFACE_AUDIO_VOLUME 60         /**< before the user sets one */

enum {
    SURFACE_GLYPH_PLAY, SURFACE_GLYPH_PAUSE, SURFACE_GLYPH_STOP,
    SURFACE_GLYPH_PREVIOUS, SURFACE_GLYPH_NEXT, SURFACE_GLYPH_SPEAKER
};

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief @p ms as minutes and seconds, with hours when there are any. */
void surface_audio_timecode(char *out, size_t max, uint32_t ms);

/** @brief Write "MP3, 44.1 kHz, 128 kbit/s" for @p info. */
void surface_audio_kind(char *out, size_t max, const surface_audio_info_t *info);

/** @brief A symbol in the middle of @p r, half as large as it is high. */
void surface_audio_glyph(tiku_surface_t *s, tiku_rect_t r, int glyph, tiku_rgb_t ink);

/** @brief The round button of the dialog's control @p id, which shows
 *         @p glyph and is called @p label; filled when @p main_one. */
void surface_audio_button(tiku_surface_t *s, const tiku_dialog_t *d, int id, int glyph,
                          const char *label, int main_one);

/** @brief The dark field @p r with the sound of @p player as bars; flat
 *         without a player. */
void surface_audio_bars(tiku_surface_t *s, tiku_rect_t r, const surface_audio_player_t *player);

/** @brief A track with the part before its knob filled; @p on 0 leaves the
 *         knob out. */
void surface_audio_track(tiku_surface_t *s, tiku_rect_t r, const tiku_slider_t *slider, int on);

/** @brief The path of @p name in ~/Music, or of the folder when it is "". */
void surface_audio_home(char *out, size_t max, const char *name);

/** @brief Write @p text to @p name in ~/Music on a worker, and make the
 *         folder when it is missing. */
void surface_audio_keep(const char *name, const char *text);

/** @brief On a worker: read @p name in ~/Music into @p out as text.
 *  @return its length, 0 when there is none. */
size_t surface_audio_kept(const char *name, char *out, size_t max);

#endif
