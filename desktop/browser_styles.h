/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_styles.h - style sheets the page TikuBrowser shows links to
 *
 * Fetches the sheets a page links to, one at a time, and joins them into
 * the style sheet the page is laid out with.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BROWSER_STYLES_H_
#define SURFACE_BROWSER_STYLES_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "browser_http.h"
#include "tiku_doc.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

/** Sheets fetched for one page: the first this many it links to. */
#define SURFACE_BROWSER_STYLES_MAX    4
/** Bytes the sheets kept for one page hold together: what the page view
 *  reads as one page's styles. */
#define SURFACE_BROWSER_STYLES_BYTES  TIKU_DOC_CSS_BYTES_MAX

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief The linked sheets of one page; zeroed memory is an empty set. */
typedef struct {
    char     href[SURFACE_BROWSER_STYLES_MAX][SURFACE_BROWSER_URL_MAX];
    int      count;         /**< sheets the page links to */
    int      next;          /**< first sheet not yet asked for */
    int      kept;          /**< sheets whose text is in css */
    uint32_t req_id;        /**< fetch under way, or 0 */
    char    *page;          /**< the page's own copy, terminated */
    char    *css;           /**< the kept sheets, joined and terminated */
    uint32_t css_len;
    surface_browser_url_t base; /**< address the links resolve against */
} surface_browser_styles_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Give up the set: cancel the fetch under way and free the page
 *         copy and the sheets. */
void surface_browser_styles_clear(surface_browser_styles_t *ss);

/**
 * @brief Take the sheets @p page links to; the set before it is given up.
 *
 * @p page is a page as browser_filter.h leaves it, fetched from @p base.
 * Listed: the first SURFACE_BROWSER_STYLES_MAX different links that
 * resolve to an http or https address.  When there is one, the set keeps
 * a copy of the page to lay out again.
 *
 * @return how many sheets are listed; 0 also when memory for the copy
 *         was refused
 */
int surface_browser_styles_page(surface_browser_styles_t *ss, const char *page,
                                uint32_t len,
                                const surface_browser_url_t *base);

/** @brief Whether a sheet is waiting or arriving. */
int surface_browser_styles_busy(const surface_browser_styles_t *ss);

/**
 * @brief Move the fetch under way, or start the next sheet's.
 *
 * One sheet is fetched at a time, through surface_browser_fetch_*.  Kept:
 * a sheet answered with status 200 and whole, of type text/css or of no
 * stated type, with no NUL byte and no "</style", that fits in what is
 * left of SURFACE_BROWSER_STYLES_BYTES.
 *
 * @return 1 once, when the last sheet has been dealt with and at least
 *         one is kept: page and css are then what to lay out
 */
int surface_browser_styles_tick(surface_browser_styles_t *ss);

#endif /* SURFACE_BROWSER_STYLES_H_ */
