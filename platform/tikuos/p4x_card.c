/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x_card.c - The P4X's SD card
 *
 * Reads the sectors of the card's FAT32 volume in kernel turns, for the
 * desktop's read-only /Card.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "bridge_os.h"
#include "media_io.h"
#include "runtime.h"
#include <services/storage/tiku_sd_volume.h>

#define SECTOR 512u

typedef struct { surface_media_io_t *io; } card_bridge_t;

static uint32_t seen;           /* the volume's number at the last turn */
static unsigned changes;        /* how often it changed; any thread reads it */

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static void note_volume(void)
{
    uint32_t now = tiku_sd_volume_generation();

    if (now == seen) return;
    seen = now;
    __atomic_fetch_add(&changes, 1u, __ATOMIC_RELEASE);
}

/* The slot is mounted, with a card in it or without one. */
int surface_os_card_mount(void)
{
    (void)tiku_sd_volume_poll();
    note_volume();
    return 0;
}

unsigned surface_os_card_volume(void) { return tiku_sd_volume_generation(); }

size_t surface_os_media_size(void) { return sizeof(card_bridge_t); }

void surface_os_media_init(void *storage) { ((card_bridge_t *)storage)->io = NULL; }

int surface_os_media_submit(void *storage, surface_media_io_t *io)
{
    card_bridge_t *b = storage;

    if (!surface_os_in_owner() || io->bytes == NULL || io->length == 0u || io->length % SECTOR != 0u ||
        io->offset > UINT32_MAX)
        return SURFACE_MEDIA_INVALID;
    if (io->operation != SURFACE_MEDIA_SECTORS) return SURFACE_MEDIA_DENIED;
    if (b->io != NULL) return SURFACE_MEDIA_BUSY;
    io->count = 0;
    b->io = io;
    return SURFACE_MEDIA_OK;
}

/* A poll reads up to TIKU_SD_VOLUME_READ_MAX sectors, between the radio's
 * transfers. */
int surface_os_media_poll(void *storage)
{
    card_bridge_t *b = storage;
    surface_media_io_t *io = b->io;
    size_t left;
    int result;

    if (!surface_os_in_owner() || io == NULL) return 0;
    left = (io->length - io->count) / SECTOR;
    if (left > TIKU_SD_VOLUME_READ_MAX) left = TIKU_SD_VOLUME_READ_MAX;
    result = tiku_sd_volume_read((uint32_t)io->offset + (uint32_t)(io->count / SECTOR), (uint32_t)left,
                                 io->bytes + io->count);
    if (result == TIKU_SD_VOLUME_BUSY) return 0;
    if (result == TIKU_SD_VOLUME_OK) {
        io->count += left * SECTOR;
        if (io->count < io->length) return 0;
        io->result = SURFACE_MEDIA_OK;
    } else {
        io->result = SURFACE_MEDIA_UNAVAILABLE;
        note_volume();
    }
    b->io = NULL;
    return 1;
}

int surface_os_media_cancel(void *storage)
{
    if (!surface_os_in_owner()) return 0;
    ((card_bridge_t *)storage)->io = NULL;
    return 1;
}

int surface_os_media_idle(void *storage)
{
    (void)storage;
    if (!surface_os_in_owner()) return 0;
    (void)tiku_sd_volume_poll();
    note_volume();
    return 0;
}

unsigned surface_os_media_foreign(const void *storage)
{
    (void)storage;
    return __atomic_load_n(&changes, __ATOMIC_ACQUIRE);
}
