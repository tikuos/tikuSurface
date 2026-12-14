/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * magnify.h - BeOS-style live screen magnifier application for TikuSurface.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_DESKTOP_MAGNIFY_H_
#define SURFACE_DESKTOP_MAGNIFY_H_

#include "tiku_app.h"
#include <stdint.h>

/** @brief Query live desktop screen dimensions and latest pointer position. */
int surface_host_screen_info(int *w, int *h, int *px, int *py, uint32_t *seq);

/**
 * @brief Copy a @p w by @p h patch starting at (@p x0, @p y0) from the live
 *        desktop surface into @p out (0x00RRGGBB); @p valid[i] is 1 when pixel
 *        @p i lies inside screen bounds and 0 otherwise.
 * @return 1 when sampled, 0 when no desktop surface is available.
 */
int surface_host_sample_rect(int x0, int y0, int w, int h,
                             uint32_t *out, uint8_t *valid);

/** @brief Embedded Magnify descriptor for TikuSurface Demos. */
extern const tiku_app_descriptor_t surface_magnify_app;

#endif
