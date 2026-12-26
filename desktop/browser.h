/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser.h - Browser interface
 *
 * Declares the browser application and the operations shared with the Web Page
 * widget.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BROWSER_H_
#define SURFACE_BROWSER_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_app.h"

extern const tiku_app_descriptor_t surface_browser_app;

/** @brief Queue or immediately open @p url in TikuBrowser. */
void surface_browser_open_url(const char *url);

/** @brief Nonzero while an open TikuBrowser window fetches a page or has
 *         style sheets or pictures of its page still to fetch or decode. */
int surface_browser_is_loading(void);

/** @brief What the open TikuBrowser window shows. */
typedef struct {
    int         loading;    /**< a fetch is in flight */
    const char *address;    /**< address of the page */
    const char *status;     /**< the status line */
    const char *text;       /**< the page's text, text_len bytes, not terminated */
    int         text_len;
    int         links;      /**< links in the page */
    int         pictures;   /**< pictures of the page that are shown */
    int         sheets;     /**< linked style sheets the page is laid out with */
    int         place;      /**< document row at the top of the page area */
    /** Rows of the page area drawn since the window opened: a scroll
     *  draws the rows it brings in, another change of the page all of them. */
    unsigned long rows_drawn;
} surface_browser_page_t;

/**
 * @brief Describe the page of the open TikuBrowser window.
 *
 * The strings belong to the window and hold until its next event or tick.
 *
 * @return 1 with @p out filled, 0 when no window is open
 */
int surface_browser_page(surface_browser_page_t *out);

#endif /* SURFACE_BROWSER_H_ */
