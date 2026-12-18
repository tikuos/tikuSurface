/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * rss_feed.h - Feed parser interface
 *
 * Describes the entries, media links and text returned to News clients by the
 * XML parser.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RSS_FEED_H_
#define SURFACE_RSS_FEED_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define SURFACE_RSS_ITEMS_MAX      20
#define SURFACE_RSS_TITLE_MAX      160u
#define SURFACE_RSS_LINK_MAX       320u
#define SURFACE_RSS_IMG_URL_MAX    512u
#define SURFACE_RSS_AUTHOR_MAX     64u
#define SURFACE_RSS_DATE_MAX       32u
#define SURFACE_RSS_SUMMARY_MAX    280u
#define SURFACE_RSS_BODY_MAX       4096u

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief One parsed story from an RSS 2.0 or Atom 1.0 feed. */
typedef struct {
    char title[SURFACE_RSS_TITLE_MAX];
    char link[SURFACE_RSS_LINK_MAX];
    char image_url[SURFACE_RSS_IMG_URL_MAX];
    char author[SURFACE_RSS_AUTHOR_MAX];
    char published[SURFACE_RSS_DATE_MAX];
    char summary[SURFACE_RSS_SUMMARY_MAX];
    char body_html[SURFACE_RSS_BODY_MAX];
    int  image_score;
} surface_rss_item_t;

/** @brief Parsed RSS/Atom feed metadata and bounded story array. */
typedef struct {
    char               title[96];
    char               link[SURFACE_RSS_LINK_MAX];
    char               description[160];
    int                is_atom;
    int                item_count;
    surface_rss_item_t items[SURFACE_RSS_ITEMS_MAX];
} surface_rss_feed_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Return 1 if @p content_type or the opening bytes of @p body look
 *  like an RSS or Atom XML feed, else 0. */
int surface_rss_is_feed(const char *content_type,
                        const char *body, size_t body_len);

/** @brief Parse RSS 2.0, RSS 1.0 (RDF), or Atom 1.0 XML from @p xml into @p out.
 *  Relative links and image URLs are resolved against @p base_url when given.
 *  @return 1 when at least feed metadata or one item was parsed, else 0. */
int surface_rss_parse(const char *xml, size_t xml_len,
                      const char *base_url, surface_rss_feed_t *out);

/** @brief Format a single item @p idx of @p feed as reader HTML into @p out.
 *  When @p has_hero_image is nonzero, inserts <img src="news-hero"> above the
 *  headline so tiku_html_view scrolls the decoded photo with the story.
 *  @return Bytes written (excluding NUL). */
size_t surface_rss_render_item_html(const surface_rss_feed_t *feed, int idx,
                                    int has_hero_image,
                                    char *out, size_t cap);

/** @brief Format the entire @p feed as a readable HTML page for TikuBrowser.
 *  @return Bytes written (excluding NUL). */
size_t surface_rss_render_feed_html(const surface_rss_feed_t *feed,
                                    char *out, size_t cap);

#endif /* SURFACE_RSS_FEED_H_ */
