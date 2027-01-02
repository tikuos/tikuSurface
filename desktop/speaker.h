/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * speaker.h - The desktop's use of the speaker
 *
 * Gives the kernel's speaker to one user in the desktop at a time: the
 * system sounds, or a player. speaker.c also holds the system sounds'
 * backend, tiku_sound_host_backend().
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_SPEAKER_H_
#define SURFACE_SPEAKER_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

/** @brief Samples that the speaker holds, a power of two: over five seconds at
 *         48 kHz. The image builds the kernel's ring as large. */
#define SURFACE_SPEAKER_RING 262144u

/** @brief Who plays. A player takes the speaker from the system sounds. */
typedef enum {
    SURFACE_SPEAKER_FREE, SURFACE_SPEAKER_SOUNDS, SURFACE_SPEAKER_PLAYER
} surface_speaker_user_t;

/** @brief Whether the kernel has a speaker. */
int surface_speaker_present(void);

/** @brief Start the speaker at @p rate Hz for @p user.
 *  @return 0, or an errno: EBUSY while a player or a program outside the
 *          desktop plays, or while the microphone runs at another rate. */
int surface_speaker_open(surface_speaker_user_t user, unsigned rate);

/** @brief Add @p n mono samples, all or none.
 *  @return 0, or an errno: EBUSY while they do not fit, EPERM once @p user
 *          no longer has the speaker. */
int surface_speaker_write(surface_speaker_user_t user, const int16_t *pcm, size_t n);

/** @brief The samples that wait to be played, or -1 when @p user does not
 *         have a running speaker. */
long surface_speaker_waiting(surface_speaker_user_t user);

/** @brief Stop at once and drop what waits; @p user keeps the speaker, which
 *         takes no more samples. */
void surface_speaker_hush(surface_speaker_user_t user);

/** @brief Set the volume, 0 to 100, while @p user has the speaker; the one it
 *         had returns when the speaker is given back. @return 0, or an errno. */
int surface_speaker_volume(surface_speaker_user_t user, unsigned percent);

/** @brief The percentage of each volume that is played, set for the whole
 *         system, or -1 when the kernel has no such setting. */
int surface_speaker_master(void);

/** @brief Set it, 0 to 100, 0 silent. @return 0, or an errno. */
int surface_speaker_set_master(unsigned percent);

/** @brief Give the speaker back. It is stopped unless another program has
 *         added samples of its own. */
void surface_speaker_close(surface_speaker_user_t user);

#endif
