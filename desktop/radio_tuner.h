/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_tuner.h - The radio's stations and what it plays
 *
 * The window of the program Radio and the Radio widget show and use one radio. Every
 * function is called on the desktop's loop.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RADIO_TUNER_H
#define SURFACE_RADIO_TUNER_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "audio_player.h"
#include "radio_stream.h"
#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

#define SURFACE_TUNER_URL_MAX 256
#define SURFACE_TUNER_NAME_MAX 48
/** @brief What a list without a group says. */
#define SURFACE_TUNER_NONE "Choose countries in Settings, Widgets."

/** @brief Who uses the radio. */
enum { SURFACE_TUNER_WINDOW = 1, SURFACE_TUNER_WIDGET };

typedef struct { const char *name, *note, *url; } surface_tuner_station_t;

/** @brief The groups of stations: the user's, then the given ones. */
enum {
    SURFACE_TUNER_YOURS, SURFACE_TUNER_SINGAPORE, SURFACE_TUNER_SWEDEN, SURFACE_TUNER_INDIA,
    SURFACE_TUNER_WORLD, SURFACE_TUNER_GROUPS
};

/** @brief A group, whose stations follow each other in the list. */
typedef struct {
    const char *name;
    int first, count;           /**< its stations */
    int shown;                  /**< the windows list it: it is switched on
                                     and has stations */
} surface_tuner_group_t;

/** @brief The radio as its windows show it. */
typedef struct {
    const surface_audio_player_t *player;   /**< NULL while it is off */
    surface_audio_status_t sound;
    surface_radio_status_t air;
    char name[SURFACE_TUNER_NAME_MAX];      /**< the station it is set to */
    char note[40];
    char url[SURFACE_TUNER_URL_MAX];        /**< empty before the first */
    int volume;                             /**< 0 to 100 */
    int ready;                              /**< the kept settings are read */
    uint32_t changes;       /**< a higher number with each change of what is
                                 shown, the titles and the levels apart */
} surface_tuner_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief The radio, which stays once it is there; the first call has the
 *         user's stations and the settings read. @return NULL without memory. */
const surface_tuner_t *surface_tuner_use(void);

/** @brief The same when surface_tuner_use() has made it, else NULL. */
const surface_tuner_t *surface_tuner_there(void);

/** @brief Each desktop turn, whether or not the radio is used. */
void surface_tuner_tick(int64_t now);

/* The list has the stations of all groups, shown or not, in the order of the
 * groups. The calls below are made once surface_tuner_use() has returned the
 * radio. */

int surface_tuner_count(void);
int surface_tuner_own(void);                            /**< the user's */
surface_tuner_station_t surface_tuner_station(int i);
int surface_tuner_find(const char *url);                /**< or -1 */

surface_tuner_group_t surface_tuner_group(int g);
int surface_tuner_group_of(int i);                      /**< or -1 */

/** @brief The group at place @p n of those that are shown, or -1. */
int surface_tuner_listed(int n);

/** @brief The group of the station the radio is set to, or the first that is
 *         shown when that one is not. @return -1 when none is shown. */
int surface_tuner_at(void);

/** @brief Switch the given group @p g on or off. The radio keeps the station
 *         it is set to. */
void surface_tuner_show(int g, int on);

/** @brief Whether the user's list can be changed; one too long to be read
 *         whole is never written. */
int surface_tuner_edits(void);

/** @brief Whether there is room for another station of the user's. */
int surface_tuner_room(void);

/** @brief Add a station after the user's others. @return 0 when there is no
 *         room, or @p url is none the radio takes. */
int surface_tuner_add(const char *name, const char *url);

/** @brief Remove the user's station @p i. */
void surface_tuner_remove(int i);

/** @brief Play the station @p i for @p by. */
void surface_tuner_play(int i, int by);

/** @brief Set the radio to the station @p i, and play it when the radio is
 *         on. */
void surface_tuner_tune(int i, int by);

/** @brief The same for the next station with @p way 1, the one before with
 *         -1, in the group surface_tuner_at(); the first follows the last. */
void surface_tuner_move(int way, int by);

/** @brief Play the station the radio is set to. Before the settings are
 *         read, play it as soon as they are. */
void surface_tuner_start(int by);

void surface_tuner_stop(void);

/** @brief Whether the radio plays or is about to. */
int surface_tuner_plays(void);

/** @brief @p by closes: what it started ends. */
void surface_tuner_left(int by);

void surface_tuner_volume(int percent);

/** @brief Write what the radio does in a few words, or why it does not play.
 *  @return nonzero for a reason. */
int surface_tuner_says(char *out, size_t max);

#endif
