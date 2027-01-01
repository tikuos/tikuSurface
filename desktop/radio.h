/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio.h - TikuRadio
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RADIO_H
#define SURFACE_RADIO_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open TikuRadio in @p workspace within @p area, or bring it
 *  forward; @p damage redraws part of its window. */
tiku_window_t *surface_radio_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                  void (*damage)(tiku_window_t *window, tiku_rect_t rect));

/** @brief Each desktop turn. */
void surface_radio_tick(int64_t now);

#endif
