/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_app_screen.h - Desktop screen sampling
 *
 * Provides installed applications with read access to pixels on the desktop
 * screen.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TIKU_APP_SCREEN_H
#define TIKU_APP_SCREEN_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>

/** @brief Report live desktop dimensions and last global pointer position. */
int surface_host_screen_info(int *w, int *h, int *px, int *py, uint32_t *seq);
/** @brief Sample a rectangular pixel patch from the live desktop surface. */
int surface_host_sample_rect(int x0, int y0, int w, int h,
                             uint32_t *out, uint8_t *valid);
#endif
