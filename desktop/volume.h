/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * volume.h - System volume interface
 *
 * The volume of everything the speaker plays, and its panel in the Deskbar.
 * The functions are called on the desktop's loop, and surface_volume_load()
 * before it starts.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_VOLUME_H
#define SURFACE_VOLUME_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Give the speaker the volume of /data/ts/volume, or leave it at
 *         100 percent without one. */
void surface_volume_load(void);

/** @brief Set the volume, 0 to 100, and end a mute. */
void surface_volume_set(int percent);

/** @brief Silence the speaker, or return to the volume before. */
void surface_volume_mute(int on);

/** @brief The name of the tray's icon, and its tip in @p tip; NULL without a
 *         speaker. */
const char *surface_volume_icon(char *tip, size_t max);

/** @brief Open the panel beside the tray's icon; @p area and @p path are not
 *         used. @return its window, NULL where the icon does not show. */
tiku_window_t *surface_volume_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                   const char *path);

/** @brief Follow a volume set elsewhere, and save one that has rested. */
void surface_volume_tick(int64_t now);

#endif
