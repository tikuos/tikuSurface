/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_stream.h - A station's sound over HTTP
 *
 * One stream at a time on a connection of its own, beside the one of the
 * browser and the widgets. The desktop starts it, a process of the kernel
 * moves it, and a worker reads the sound.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RADIO_STREAM_H
#define SURFACE_RADIO_STREAM_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

enum {
    SURFACE_RADIO_OFF,
    SURFACE_RADIO_LOOKUP,       /**< asks for the server's address */
    SURFACE_RADIO_CONNECT,
    SURFACE_RADIO_ANSWER,       /**< waits for the server's answer */
    SURFACE_RADIO_ON,           /**< the sound arrives */
    SURFACE_RADIO_LOST,         /**< tries again in a moment */
    SURFACE_RADIO_ERROR
};

/** @brief What a stream says of itself. */
typedef struct {
    int state;
    uint32_t titles;            /**< a higher number with each title sent */
    uint32_t kbps;              /**< 0 when the station does not say */
    uint32_t buffered;          /**< bytes of sound not read yet */
    char name[96];              /**< as the station calls itself, or empty */
    char title[160];            /**< of what plays now, or empty */
    char why[96];               /**< a sentence in SURFACE_RADIO_ERROR */
} surface_radio_status_t;

/** @brief The network under a stream. Nothing waits; a call that has to be
 *         repeated until it is done says so with 0. */
typedef struct {
    /** 1 with the address of @p host in @p ip, 0 not yet, -1 when none. */
    int (*lookup)(const char *host, uint8_t ip[4]);
    int (*connect)(const uint8_t ip[4], uint16_t port);     /**< 0, or -1 */
    int (*connected)(void);                                 /**< 1, 0 not yet, -1 */
    int (*send)(const void *bytes, uint16_t n);             /**< bytes taken, or -1 */
    /** Bytes, 0 for none yet, -1 once the server closed and all are read. */
    int (*receive)(void *out, uint16_t max);
    void (*close)(void);
    uint32_t (*now)(void);                                  /**< milliseconds */
    int (*online)(void);                    /**< whether there is a network */
    void (*lock)(void);                     /**< around what the threads share */
    void (*unlock)(void);
    void (*wake)(void);                     /**< have surface_radio_step() called */
} surface_radio_net_t;

/** @brief The platform's network. It is a constant because the kernel's
 *         processes run before the desktop clears its statics. */
extern const surface_radio_net_t surface_radio_net;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Start on the stream at @p url, which ends one that runs.
 *  @return its number, or 0 with a sentence in @p why. */
uint32_t surface_radio_start(const char *url, char *why, size_t max);

/** @brief End the stream @p id, if it still runs. */
void surface_radio_stop(uint32_t id);

/** @brief What the stream @p id says of itself. The last @p ahead milliseconds
 *         read are still to be heard, and a title waits for its sound. */
void surface_radio_status(uint32_t id, uint32_t ahead, surface_radio_status_t *out);

/** @brief All that was read has been heard: a read gives nothing until there
 *         is enough to go on, as at the start. */
void surface_radio_starved(uint32_t id);

/** @brief Up to @p max bytes of sound. @return their number, 0 when the
 *         stream @p id has ended, or -1 when there are none yet. */
int32_t surface_radio_read(uint32_t id, void *out, uint32_t max);

/** @brief One turn of the process that moves the stream.
 *  @return nonzero when it wants the next one soon. */
int surface_radio_step(void);

#endif
