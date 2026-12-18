/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_dengue.h - Dengue widget interface
 *
 * Shares the selected postal code, nearby clusters and Singapore case totals
 * with desktop clients.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WIDGETS_DENGUE_H_
#define SURFACE_WIDGETS_DENGUE_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../packages/widgets/dengue/dengue_sg.h"
#include "tiku_window.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Snapshot of the floating Dengue (Singapore) widget state for VFS. */
typedef struct {
    int      open;
    char     postal[8];
    char     area[32];
    char     nearest_name[SURFACE_DENGUE_LOCALITY_MAX];
    uint32_t nearest_dist_m;
    uint16_t nearest_cases;
    uint16_t active_clusters;   /**< Total before limiting the nearby list */
    uint16_t red_clusters;
    uint16_t cluster_cases_total;
    uint16_t cases_now;
    uint16_t cases_prev_week;
    uint32_t cases_year;
    char     week_label[28];
    char     year_label[28];
    char     updated[16];
    char     summary[224];
} surface_dengue_status_t;

/** @brief Open or raise the floating Dengue (Singapore) desktop widget. */
tiku_window_t *surface_dengue_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path);

/** @brief Periodic desktop turn hook for the Dengue (Singapore) widget. */
void surface_dengue_widget_tick(int64_t now);

/** @brief Copy live Dengue widget state on the desktop thread. */
void surface_dengue_widget_status(surface_dengue_status_t *out);

/** @brief Update the 6-digit Singapore postal code and recompute distances. */
int surface_dengue_widget_set_postal(const char *postal);

/** @brief Apply a complete live or agent-supplied Dengue snapshot. */
int surface_dengue_widget_apply_snapshot(const surface_dengue_snapshot_t *snap);

/** @brief Update Singapore current-week cases (0..65535). */
void surface_dengue_widget_set_cases_now(int count);

/** @brief Update Singapore previous-week cases (0..65535). */
void surface_dengue_widget_set_cases_prev_week(int count);

/** @brief Update Singapore cumulative year-to-date cases (0..999999). */
void surface_dengue_widget_set_cases_year(int count);

/** @brief Update displayed updated timestamp or source caption. */
void surface_dengue_widget_set_updated(const char *updated);

/** @brief Replace nearest/cached clusters from "lat:lon:cases:name;..." text. */
int surface_dengue_widget_set_clusters(const char *spec);

/** @brief Close the Dengue (Singapore) widget if open. */
void surface_dengue_widget_close(void);

/** @brief Repaint the Dengue (Singapore) widget after a timezone change. */
void surface_dengue_widget_on_timezone_changed(void);

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_WIDGETS_DENGUE_H_ */
