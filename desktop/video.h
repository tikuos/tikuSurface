/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video.h - TikuVideo descriptor
 *
 * Declares the desktop entry for the videos in ~/Videos and their player.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DESKTOP_VIDEO_H
#define SURFACE_DESKTOP_VIDEO_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open TikuVideo in @p workspace within @p area, or bring it
 *  forward, and play @p path unless it is NULL; @p damage redraws a part of
 *  the window.  @return the window, or NULL. */
tiku_window_t *surface_video_app_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                      void (*damage)(tiku_window_t *window, tiku_rect_t rect),
                                      const char *path);

/** @brief Each desktop turn: show the picture that is due, and read the
 *  library's next file. */
void surface_video_app_tick(int64_t now);

#endif
