/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * surface_panel.h - Panel configuration
 *
 * Selects display dimensions and touch orientation for the native desktop on
 * each board.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_PANEL_H
#define SURFACE_PANEL_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>
#if defined(TIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD)
#define SURFACE_DESKTOP_W 1024
#define SURFACE_DESKTOP_H 600
#define SURFACE_TOUCH_ROTATED_180 1
#elif defined(TIKU_BOARD_EK_RA8P1)
#define SURFACE_DESKTOP_W 1024
#define SURFACE_DESKTOP_H 600
#define SURFACE_TOUCH_ROTATED_180 0
#else
#define SURFACE_DESKTOP_W 800
#define SURFACE_DESKTOP_H 480
#define SURFACE_TOUCH_ROTATED_180 0
#endif
#define SURFACE_SCANOUT_BYTES (SURFACE_DESKTOP_W * SURFACE_DESKTOP_H * sizeof(uint16_t))
#endif
