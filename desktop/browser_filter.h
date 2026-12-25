/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * browser_filter.h - HTML reduction for fetched pages
 *
 * Copies an HTML source as it arrives, leaving out the parts the page view
 * does not read, so that a page's text reaches the view within the page
 * byte limit.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BROWSER_FILTER_H_
#define SURFACE_BROWSER_FILTER_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

/** Bytes of style sheets the page view reads from one page
 *  (TIKU_DOC_CSS_BYTES_MAX); a sheet that does not fit in what remains is
 *  left out of the copy, as the view leaves it out of the page. */
#define SURFACE_BROWSER_FILTER_STYLE_MAX 32768u

/** Bytes of a tag opening or an attribute name held until it is classified. */
#define SURFACE_BROWSER_FILTER_HOLD      24u
/** Bytes of a link element's attributes read for its style sheet; a
 *  longer tag is left out. */
#define SURFACE_BROWSER_FILTER_LINK_MAX  448u
/** What a kept style sheet link is copied as, before its address and
 *  after it: shorter than any link it is copied from.  No other link
 *  element is copied. */
#define SURFACE_BROWSER_FILTER_SHEET     "<link href=\""
#define SURFACE_BROWSER_FILTER_SHEET_END "\">"

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief State of one page's reduction; set by surface_browser_filter_init(). */
typedef struct {
    uint8_t  state;       /**< position in the HTML source */
    uint8_t  after;       /**< what follows the tag being read */
    uint8_t  raw;         /**< raw element being read */
    uint8_t  quote;       /**< open quote character inside a tag, or 0 */
    uint8_t  drop;        /**< the attribute being read is left out */
    uint8_t  gap;         /**< blank seen and not yet copied inside a tag */
    uint8_t  slash;       /**< last byte of the tag being dropped was '/' */
    uint8_t  subtree;     /**< element whose content is being dropped */
    uint8_t  full;        /**< the output had no room for a byte */
    uint8_t  tail;        /**< last byte copied, 0 before the first */
    uint8_t  tail2;       /**< the byte copied before it */
    uint8_t  entity;      /**< the copy ends inside a character reference */
    uint8_t  unended;     /**< the copy ends in a tag that had no '>' */
    uint8_t  style_tail[4];   /**< those four before the sheet being read */
    uint8_t  held_len;    /**< bytes in held */
    uint8_t  match;       /**< bytes matched of a comment or raw element end */
    uint8_t  link;        /**< the tag being dropped is a link: 1 held, 2 too long */
    uint16_t link_len;    /**< bytes in link_tag */
    uint16_t depth;       /**< open elements of the dropped subtree's name */
    char     held[SURFACE_BROWSER_FILTER_HOLD];
    uint32_t style_used;  /**< content bytes of the style sheets copied */
    uint32_t style_len;   /**< content bytes of the sheet being read */
    uint32_t style_mark;  /**< output length before the sheet being read */
    char     link_tag[SURFACE_BROWSER_FILTER_LINK_MAX];   /**< its attributes */
} surface_browser_filter_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Start the reduction of a new page. */
void surface_browser_filter_init(surface_browser_filter_t *f);

/**
 * @brief Append the reduced form of @p len source bytes to @p out.
 *
 * Left out: scripts, comments, svg and template elements, meta, link and
 * base tags, style sheets past SURFACE_BROWSER_FILTER_STYLE_MAX and the
 * attributes browser_filter.c lists; "<!>" stands where a drop would join
 * two tokens.  The caller keeps @p out in place between calls: a sheet
 * found too large is removed by lowering @p out_len.  With no room for a
 * byte the full flag is set and nothing more is copied.
 *
 * @param out_len  in/out: bytes in @p out
 * @return source bytes read
 */
size_t surface_browser_filter_feed(surface_browser_filter_t *f,
                                   const uint8_t *data, size_t len,
                                   uint8_t *out, uint32_t *out_len,
                                   uint32_t out_cap);

/** @brief Append what the filter still holds at the end of the source. */
void surface_browser_filter_end(surface_browser_filter_t *f,
                                uint8_t *out, uint32_t *out_len,
                                uint32_t out_cap);

#endif /* SURFACE_BROWSER_FILTER_H_ */
