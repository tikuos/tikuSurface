/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * widgets_web.h - floating Web Page desktop widget.
 *
 * Renders a user-configured simple HTTP or HTTPS website inside a floating
 * desktop card, with configurable auto-refresh, touch scrolling, and one-tap
 * handoff to the full TikuBrowser window.  Configured from Settings -> Widgets
 * or /surface/widgets/web.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_WIDGETS_WEB_H_
#define SURFACE_WIDGETS_WEB_H_

#include "browser_http.h"
#include "tiku_window.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Snapshot of the floating Web Page widget state for VFS and settings. */
typedef struct {
    int      open;
    char     url[SURFACE_BROWSER_URL_MAX];
    uint16_t refresh_min;
    uint16_t status_code;
    uint8_t  loading;
    char     updated[16];
    char     status[80];
    char     summary[192];
} surface_web_widget_status_t;

/** @brief Open or raise the floating Web Page desktop widget. */
tiku_window_t *surface_web_widget_open(tiku_workspace_t *workspace,
                                       tiku_rect_t area, int *dirty,
                                       const char *path);

/** @brief Periodic desktop turn hook for the Web Page widget. */
void surface_web_widget_tick(int64_t now);

/** @brief Copy live Web Page widget state on the desktop thread. */
void surface_web_widget_status(surface_web_widget_status_t *out);

/** @brief Set and persist the configured website URL; return 1 on valid URL. */
int surface_web_widget_set_url(const char *url);

/** @brief Set and persist auto-refresh interval in minutes (0=manual, 5, 15). */
int surface_web_widget_set_refresh_min(int minutes);

/** @brief Trigger an immediate reload of the configured website. */
void surface_web_widget_reload(void);

/** @brief Open or raise TikuBrowser directly on the configured website URL. */
void surface_web_widget_launch_browser(void);

/** @brief Close the Web Page widget if open. */
void surface_web_widget_close(void);

/** @brief Repaint the Web Page widget after a timezone change. */
void surface_web_widget_on_timezone_changed(void);

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_WIDGETS_WEB_H_ */
