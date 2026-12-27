/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_news.h - News widget interface
 *
 * Declares the window that shows the lead story and three headlines. Selecting
 * a story opens it in News.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WIDGETS_NEWS_H_
#define SURFACE_WIDGETS_NEWS_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "rss_feed.h"
#include "tiku_window.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Snapshot of the floating News widget state for VFS and settings. */
typedef struct {
    int      open;
    char     url[SURFACE_RSS_LINK_MAX];
    char     source_label[32];
    uint16_t refresh_min;
    uint8_t  large;
    uint8_t  open_news;     /**< A tapped headline opens TikuNews */
    uint16_t item_count;
    uint8_t  loading;       /**< The shown source is being fetched or drawn up;
                                 0 while another source's copy is fetched */
    char     updated[16];
    char     status[80];
    char     featured_title[SURFACE_RSS_TITLE_MAX];
} surface_news_widget_status_t;

/** @brief Open or raise the floating News desktop widget. */
tiku_window_t *surface_news_widget_open(tiku_workspace_t *workspace,
                                        tiku_rect_t area, int *dirty,
                                        const char *path);

/** @brief Periodic desktop turn hook for the News widget: its transfers,
 *         the shown source's refresh and the copies of the other sources. */
void surface_news_widget_tick(int64_t now);

/** @brief Copy live News widget state on the desktop thread. */
void surface_news_widget_status(surface_news_widget_status_t *out);

/** @brief Set and persist the configured RSS/Atom feed URL; return 1 on valid URL.
 *         An open widget shows the copy it keeps of that source, or fetches
 *         the source when it keeps none. */
int surface_news_widget_set_url(const char *url);

/** @brief Select built-in or custom TikuNews source @p idx; return 1 on success.
 *         An open widget shows the source as surface_news_widget_set_url()
 *         does. */
int surface_news_widget_set_source_index(int idx);

/** @brief Step to the next source in the TikuNews source list, from the
 *         last one to the first. */
void surface_news_widget_cycle_source(void);

/** @brief Set and persist auto-refresh interval in minutes (0=manual, 15, 30). */
int surface_news_widget_set_refresh_min(int minutes);

/** @brief Toggle between Compact (0) and screen-height Large (1) layout. */
void surface_news_widget_set_large(int large);

/** @brief Set and persist whether a tap on a headline opens it in TikuNews
 *         (1) or does nothing (0, the default). */
void surface_news_widget_set_open_news(int on);

/** @brief Trigger an immediate feed refresh in the News widget. */
void surface_news_widget_reload(void);

/** @brief Apply a freshly parsed feed from TikuNews when its URL matches. */
void surface_news_widget_on_feed_updated(const char *feed_url,
                                         const surface_rss_feed_t *feed);

/** @brief Open or raise TikuNews on the widget's active source and featured story. */
void surface_news_widget_launch_news(void);

/** @brief Close the News widget if open. */
void surface_news_widget_close(void);

/** @brief Repaint the News widget after a timezone change. */
void surface_news_widget_on_timezone_changed(void);

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_WIDGETS_NEWS_H_ */
