/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * music.h - Music
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_MUSIC_H
#define SURFACE_MUSIC_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open Music in @p workspace within @p area, or bring it forward,
 *  and play the file at @p path unless it is NULL; @p damage redraws part
 *  of its window. */
tiku_window_t *surface_music_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                  void (*damage)(tiku_window_t *window, tiku_rect_t rect),
                                  const char *path);

/** @brief Each desktop turn. */
void surface_music_tick(int64_t now);

#endif
