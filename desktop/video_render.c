/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * video_render.c - Decoded pictures into desktop pixels
 *
 * Fits a picture into the space it is shown in and converts its planes to
 * the desktop's pixels, with BT.601 coefficients.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "video_decoder.h"
#include <string.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

void surface_video_fit(uint32_t width, uint32_t height, uint32_t *w, uint32_t *h)
{
    uint64_t by_w = (uint64_t)*w * height, by_h = (uint64_t)*h * width;

    if (width == 0 || height == 0) return;
    if (by_w <= by_h) *h = (uint32_t)(by_w / width);
    else *w = (uint32_t)(by_h / height);
    if (*w == 0) *w = 1;
    if (*h == 0) *h = 1;
}

/** @brief @p v kept within 0..255. */
static inline uint32_t clamp(int32_t v)
{
    return v < 0 ? 0u : v > 255 ? 255u : (uint32_t)v;
}

void surface_video_render(const surface_video_picture_t *picture, uint16_t *out,
                          uint32_t w, uint32_t h)
{
    /* In 1/65536: luma's gain and the four chroma terms, limited range in
     * the first row and full range in the second. */
    static const int32_t terms[2][5] = {{76309, 104597, 25675, 53279, 132201},
                                        {65536, 91881, 22554, 46802, 116130}};
    const int32_t *k = terms[picture->full != 0];
    int32_t black = picture->full ? 0 : 16;
    uint32_t across = (picture->width << 16) / w, down = (picture->height << 16) / h;

    for (uint32_t row = 0; row < h; row++) {
        uint32_t sy = (uint32_t)(((uint64_t)row * down + down / 2u) >> 16);

        if (picture->rgb) {
            const uint16_t *from = picture->rgb + (size_t)sy * picture->rgb_stride;

            if (w == picture->width) {
                memcpy(out, from, (size_t)w * sizeof *out);
                out += w;
                continue;
            }
            for (uint32_t col = 0, at = across / 2u; col < w; col++, at += across)
                *out++ = from[at >> 16];
            continue;
        }
        const uint8_t *y = picture->y + (size_t)sy * picture->y_stride;
        size_t cy = (size_t)(picture->half_h ? sy / 2u : sy) * picture->c_stride;
        const uint8_t *u = picture->u + cy, *v = picture->v + cy;
        uint32_t at = across / 2u;

        for (uint32_t col = 0; col < w; col++, at += across) {
            uint32_t sx = at >> 16, cx = picture->half_w ? sx / 2u : sx;
            int32_t l = (y[sx] - black) * k[0] + 32768, cb = u[cx] - 128, cr = v[cx] - 128;

            *out++ = (uint16_t)((clamp((l + k[1] * cr) >> 16) >> 3) << 11 |
                                (clamp((l - k[2] * cb - k[3] * cr) >> 16) >> 2) << 5 |
                                clamp((l + k[4] * cb) >> 16) >> 3);
        }
    }
}
