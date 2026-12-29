/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * card_fat_fixture.h - A FAT32 card for the file layer's tests
 *
 * The simulated slot starts empty and takes one of two cards.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_CARD_FAT_FIXTURE_H
#define SURFACE_CARD_FAT_FIXTURE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../../platform/tikuos/media_io.h"

/*---------------------------------------------------------------------------*/
/* FUNCTION PROTOTYPES                                                       */
/*---------------------------------------------------------------------------*/

/** @brief Mount the empty slot. */
void card_fat_start(void);
/** @brief Put card 0 or 1 in. */
void card_fat_insert(int which);
void card_fat_remove(void);
/** @brief Make every @p every-th read of the slot answer busy; 0 for none. */
void card_fat_busy(int every);
/** @brief Answer one request, and the count of changes of the card. */
void card_fat_request(surface_media_io_t *io);
unsigned card_fat_changes(void);
void card_fat_bridge_test(void);

#endif /* SURFACE_CARD_FAT_FIXTURE_H */
