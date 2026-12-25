/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_images.h - pictures of the page TikuBrowser shows
 *
 * Fetches the pictures a page names, one at a time, decodes each on a
 * worker and keeps the pixels for the page view to size and draw.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BROWSER_IMAGES_H_
#define SURFACE_BROWSER_IMAGES_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_http.h"
#include "tiku_doc.h"
#include "tiku_gfx.h"
#include "tiku_image.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

/** Pictures fetched for one page: the first this many it names. */
#define SURFACE_BROWSER_IMAGES_MAX          12
/** Width and height a picture is reduced to fit when it is decoded. */
#define SURFACE_BROWSER_IMAGE_W_MAX         480
#define SURFACE_BROWSER_IMAGE_H_MAX         360
/** Decoded pixels one page's pictures hold together (four bytes each). */
#define SURFACE_BROWSER_IMAGES_PIXELS       524288u
/** Pixels of a PNG or BMP, which is decoded whole before it is reduced. */
#define SURFACE_BROWSER_IMAGE_WHOLE_PIXELS  1048576u
/** A picture narrower or lower than this is not shown. */
#define SURFACE_BROWSER_IMAGE_SIDE_MIN      16
/** Key of the decode jobs on the worker queue. */
#define SURFACE_BROWSER_IMAGES_WORK_KEY     "browser-images"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

typedef enum {
    SURFACE_BROWSER_IMAGE_WAITING = 0,  /**< not yet asked for */
    SURFACE_BROWSER_IMAGE_LOADING,      /**< its bytes are arriving */
    SURFACE_BROWSER_IMAGE_DECODING,     /**< a worker has its bytes */
    SURFACE_BROWSER_IMAGE_READY,        /**< its pixels are held */
    SURFACE_BROWSER_IMAGE_FAILED        /**< not fetched, not decoded or not kept */
} surface_browser_image_state_t;

/** @brief One picture of the page. */
typedef struct {
    char         src[SURFACE_BROWSER_URL_MAX];  /**< as the page names it */
    uint8_t      state;                         /**< surface_browser_image_state_t */
    tiku_image_t image;                         /**< pixels when READY */
} surface_browser_image_t;

/** @brief The pictures of one page; zeroed memory is an empty set. */
typedef struct {
    surface_browser_image_t item[SURFACE_BROWSER_IMAGES_MAX];
    int                     count;
    int                     current;    /**< item LOADING or DECODING, or -1 */
    uint32_t                req_id;     /**< fetch of the LOADING item, or 0 */
    uint32_t                pixels;     /**< decoded pixels held */
    int                     max_w;      /**< width pictures are reduced to */
    int                     changed;    /**< an item became READY since the last tick */
    surface_browser_url_t   base;       /**< address the page's names resolve against */
} surface_browser_images_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Give up every picture: cancel the fetch and the decode under
 *         way and free the pixels. */
void surface_browser_images_clear(surface_browser_images_t *im);

/**
 * @brief Take the pictures of @p doc, a page fetched from @p base.
 *
 * Listed: the first SURFACE_BROWSER_IMAGES_MAX different names that
 * resolve to an http or https address and do not end in .svg, .gif,
 * .webp, .avif or .ico.  The set before it is given up.
 *
 * @param max_w  width of the page's column; pictures are reduced to it
 *               and to SURFACE_BROWSER_IMAGE_W_MAX
 */
void surface_browser_images_page(surface_browser_images_t *im,
                                 const tiku_doc_t *doc,
                                 const surface_browser_url_t *base, int max_w);

/** @brief Whether a picture is waiting, arriving or being decoded. */
int surface_browser_images_busy(const surface_browser_images_t *im);

/**
 * @brief Move the fetch under way, or start the next picture's.
 *
 * One picture is fetched at a time, through surface_browser_fetch_*; its
 * bytes go to a worker that decodes them.
 *
 * @return 1 when a picture became READY since the last call: the page is
 *         to be laid out again
 */
int surface_browser_images_tick(surface_browser_images_t *im);

/** @brief Size of the READY picture the page names @p src (a
 *         tiku_doc_image_fn whose context is the set).
 *  @return 1 with the size, 0 when no such picture is READY */
int surface_browser_images_size(void *ctx, const char *src, int *w, int *h);

/** @brief Draw the READY picture named @p src into @p where on @p s. */
void surface_browser_images_draw(const surface_browser_images_t *im,
                                 tiku_surface_t *s, const char *src,
                                 tiku_rect_t where);

/** @brief How many pictures are READY. */
int surface_browser_images_ready(const surface_browser_images_t *im);

#endif /* SURFACE_BROWSER_IMAGES_H_ */
