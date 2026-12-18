/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * news.h - News application and layout helpers
 *
 * Declares the reader entry and the feed, image scaling and text layout
 * operations shared with the News widget.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_NEWS_H_
#define SURFACE_NEWS_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "rss_feed.h"
#include "tiku_app.h"
#include "tiku_app_http.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_image.h"

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define SURFACE_NEWS_BUILTIN_COUNT 6
#define SURFACE_NEWS_CUSTOM_MAX    6
#define SURFACE_NEWS_FEEDS_MAX     (SURFACE_NEWS_BUILTIN_COUNT + SURFACE_NEWS_CUSTOM_MAX)

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Built-in or user-added RSS/Atom news source entry. */
typedef struct {
    char label[28];
    char url[SURFACE_RSS_LINK_MAX];
    int  custom;
} surface_news_feed_entry_t;

extern const tiku_app_descriptor_t surface_news_app;

/** @brief Optional HTTP transport hooks for host tests. */
typedef struct {
    uint32_t (*start_stream)(void *ctx, const char *url);
    void     (*poll)(void *ctx, uint32_t req_id, tiku_app_http_status_t *out);
    size_t   (*read)(void *ctx, uint32_t req_id, void *buf, size_t cap);
    void     (*cancel)(void *ctx, uint32_t req_id);
} surface_news_http_ops_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Install a test HTTP transport (NULL restores platform tiku_app_http). */
void surface_news_set_http_ops(const surface_news_http_ops_t *ops, void *ctx);

/** @brief Read the installed test HTTP transport, if any. */
void surface_news_get_http_ops(const surface_news_http_ops_t **ops_out,
                               void **ctx_out);

/** @brief The current feed or image body, passed to the worker at completion. */
typedef struct {
    uint8_t *data; /**< Received bytes followed by a zero byte. */
    size_t len;    /**< Number of received bytes. */
    size_t cap;    /**< Allocated payload capacity, excluding the terminator. */
} surface_news_body_t;

/** @brief Read up to one turn's budget from the HTTP ring into @p body.
 *  @return 0 when the snapshot is drained, 1 if bytes remain, -1 on overflow
 *  or allocation failure. The caller owns the accumulated prefix. */
int surface_news_drain(surface_news_body_t *body, uint32_t req_id,
                       size_t available, int moving);

/** @brief Whether a drag or scroll takes priority over background news work. */
int surface_news_in_motion(int64_t now_us);

/** @brief Return the number of built-in TikuNews sources. */
int surface_news_builtin_count(void);

/** @brief Return built-in source @p idx, or NULL if out of range. */
const surface_news_feed_entry_t *surface_news_builtin_feed(int idx);

/** @brief Load built-in plus persisted custom sources into @p out. */
int surface_news_load_feeds(surface_news_feed_entry_t *out, int max_feeds);

/** @brief Resolve a short display label for feed @p url into @p out. */
void surface_news_resolve_label(const char *url, char *out, size_t cap);

/** @brief Resample decoded image @p src to opaque 0x00RRGGBB (@p dw x @p dh). */
int surface_news_resample_rgb(const tiku_image_t *src, int dw, int dh,
                              tiku_rgb_t bg, tiku_image_t *out);

/** @brief Word-wrap @p text into at most @p max_lines lines within @p max_w px,
 *         adding "..." on the final line when truncated. @return line count. */
int surface_news_wrap_lines(const tiku_font_t *font, int max_w,
                            const char *text, int max_lines,
                            char out[][128]);

/** @brief Queue or immediately load a custom RSS/Atom feed @p url in TikuNews. */
void surface_news_open_feed(const char *url);

/** @brief Queue or open @p feed_url in TikuNews and select @p story_title. */
void surface_news_open_story(const char *feed_url, const char *story_title);

/** @brief Nonzero while TikuNews has a feed or photo transfer in flight. */
int surface_news_is_loading(void);

#endif /* SURFACE_NEWS_H_ */
