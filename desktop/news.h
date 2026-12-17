/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * news.h - TikuNews RSS/Atom reader application descriptor and test hooks.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_NEWS_H_
#define SURFACE_NEWS_H_

#include "tiku_app.h"
#include "tiku_app_http.h"

extern const tiku_app_descriptor_t surface_news_app;

/** @brief Optional HTTP transport hooks for host tests. */
typedef struct {
    uint32_t (*start_stream)(void *ctx, const char *url);
    void     (*poll)(void *ctx, uint32_t req_id, tiku_app_http_status_t *out);
    size_t   (*read)(void *ctx, uint32_t req_id, void *buf, size_t cap);
    void     (*cancel)(void *ctx, uint32_t req_id);
} surface_news_http_ops_t;

/** @brief Install a test HTTP transport (NULL restores platform tiku_app_http). */
void surface_news_set_http_ops(const surface_news_http_ops_t *ops, void *ctx);

/** @brief Optional callback invoked when the user clicks Open in TikuBrowser. */
void surface_news_set_open_url_cb(void (*fn)(void *ctx, const char *url),
                                  void *ctx);

/** @brief Queue or immediately load a custom RSS/Atom feed @p url in TikuNews. */
void surface_news_open_feed(const char *url);

/** @brief Nonzero while TikuNews has a feed or photo transfer in flight. */
int surface_news_is_loading(void);

#endif /* SURFACE_NEWS_H_ */
