/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_widget.h - Radio widget interface
 *
 * A small window that plays the stations of the program Radio. Every function is called
 * on the desktop's loop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RADIO_WIDGET_H
#define SURFACE_RADIO_WIDGET_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief What /surface/widgets/radio shows. */
typedef struct {
    int open;
    int playing;                /**< or about to */
    int volume;                 /**< 0 to 100, -1 before the radio was used */
    char station[48];
    char title[160];            /**< of what plays now, or empty */
    char status[96];            /**< in a few words */
    char countries[96];         /**< each with "=1" when it is shown, else
                                     "=0"; empty before the settings are read */
} surface_radio_widget_status_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open the widget within @p area, or bring it forward; @p path is
 *         not used. */
tiku_window_t *surface_radio_widget_open(tiku_workspace_t *workspace, tiku_rect_t area, int *dirty,
                                         const char *path);

void surface_radio_widget_close(void);

/** @brief Each desktop turn; surface_radio_tick() has the radio play. */
void surface_radio_widget_tick(int64_t now);

void surface_radio_widget_status(surface_radio_widget_status_t *out);

/** @brief Play the station the radio is set to, or stop. */
void surface_radio_widget_play(int on);

/** @brief Set the radio to the station called @p name, in any case, or with
 *         that number in the list of all groups, shown or not, which begins
 *         with 1. Another name leaves it as it is. */
void surface_radio_widget_station(const char *name);

void surface_radio_widget_volume(int percent);

/** @brief Have the radio's settings read, if they are not yet. */
void surface_radio_widget_ready(void);

/** @brief Show a country's stations or not: "India=1" or "India=0", in any
 *         case. Another name changes nothing. */
void surface_radio_widget_country(const char *text);

#endif
