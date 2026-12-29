/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * card_fat_fixture.c - A FAT32 card for the file layer's tests
 *
 * Answers the layer's card requests with the FAT32 client over the P4X's
 * bridge, which reads a volume in memory through a simulated card slot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "card_fat_fixture.h"
#include "../../platform/tikuos/p4x_card.c"
#include <compat/posix/tiku_posix_fat.h>
#include "fat_image.h"

/*---------------------------------------------------------------------------*/
/* THE CARD SLOT                                                             */
/*---------------------------------------------------------------------------*/

static fat_image_t image;
static uint32_t volumes, number;
static int in_owner, busy_every, reads;
static unsigned char picture[100u * 1024u];

int surface_os_in_owner(void) { return in_owner; }

int tiku_sd_volume_poll(void)
{
    assert(in_owner);
    return number != 0;
}

uint32_t tiku_sd_volume_generation(void) { return number; }

tiku_sd_volume_result_t tiku_sd_volume_read(uint32_t lba, uint32_t count, void *data)
{
    assert(in_owner && count >= 1 && count <= TIKU_SD_VOLUME_READ_MAX);
    if (!number) return TIKU_SD_VOLUME_NONE;
    if (busy_every && ++reads % busy_every == 0) return TIKU_SD_VOLUME_BUSY;
    assert(lba + count <= FAT_IMAGE_SECTORS);
    memcpy(data, image.bytes + (size_t)lba * 512u, (size_t)count * 512u);
    return TIKU_SD_VOLUME_OK;
}

/*---------------------------------------------------------------------------*/
/* THE CLIENT                                                                */
/*---------------------------------------------------------------------------*/

static card_bridge_t bridge;
static tiku_posix_fat_t client;
static max_align_t memory[(TIKU_POSIX_FAT_BYTES + 65536u) / sizeof(max_align_t)];

static int sectors(void *context, uint32_t lba, uint32_t count, void *data)
{
    surface_media_io_t io = {.operation = SURFACE_MEDIA_SECTORS, .offset = lba, .bytes = data,
                             .length = (size_t)count * SECTOR};

    (void)context;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_INVALID);     /* not the owner */
    in_owner = 1;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_OK);
    while (!surface_os_media_poll(&bridge)) assert(io.count < io.length);
    in_owner = 0;
    return io.result != SURFACE_MEDIA_OK;
}

static uint32_t generation(void *context) { (void)context; return surface_os_card_volume(); }

void card_fat_request(surface_media_io_t *io) { tiku_posix_fat_request(&client, io); }
unsigned card_fat_changes(void) { return surface_os_media_foreign(&bridge); }

void card_fat_start(void)
{
    static const tiku_posix_fat_source_t source = {sectors, generation, NULL};

    assert(surface_os_media_size() <= sizeof bridge);
    surface_os_media_init(&bridge);
    in_owner = 1;
    assert(surface_os_card_mount() == 0);       /* without a card */
    in_owner = 0;
    assert(tiku_posix_fat_init(&client, &source, memory, sizeof memory) == 0);
}

/** @brief An owner's idle turn after the card changed: the count of changes
 *  goes up, with a card and without one. */
static void look(void)
{
    unsigned before = surface_os_media_foreign(&bridge);

    in_owner = 1;
    (void)surface_os_media_idle(&bridge);
    in_owner = 0;
    assert(surface_os_media_foreign(&bridge) == before + 1u);
}

void card_fat_remove(void)
{
    number = 0;
    look();
}

void card_fat_insert(int which)
{
    uint32_t folder;

    fat_image_new(&image);
    for (size_t i = 0; i < sizeof picture; i++) picture[i] = (unsigned char)(i * 7u + (unsigned)which);
    fat_image_file(&image, FAT_IMAGE_ROOT, which ? "Other.txt" : "Read me first.txt", "a card", 6, 1);
    folder = fat_image_folder(&image, FAT_IMAGE_ROOT, "Videos");
    fat_image_file(&image, folder, "A film in pieces.mp4", picture, sizeof picture, 3);
    if (!which) {
        fat_image_file(&image, folder, "empty.avi", "", 0, 1);
        folder = fat_image_folder(&image, FAT_IMAGE_ROOT, "home");
        fat_image_file(&image, folder, "note.txt", "its own home", 12, 1);
    }
    number = ++volumes;
    look();
}

void card_fat_busy(int every) { busy_every = every; }

/** @brief The bridge refuses what it does not carry, and one request more. */
void card_fat_bridge_test(void)
{
    static uint8_t bytes[9u * SECTOR];
    surface_media_io_t io = {.operation = SURFACE_MEDIA_READ, .bytes = bytes, .length = SECTOR};
    surface_media_io_t other = {.operation = SURFACE_MEDIA_SECTORS, .bytes = bytes, .length = SECTOR};

    in_owner = 1;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_DENIED);
    io.operation = SURFACE_MEDIA_SECTORS;
    io.length = SECTOR + 1u;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_INVALID);
    io.length = 0;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_INVALID);
    io.length = sizeof bytes;
    io.offset = 1ull << 32;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_INVALID);
    io.offset = 0;
    io.bytes = NULL;
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_INVALID);
    io.bytes = bytes;
    /* Nine sectors take two turns; the slot's other users run between them. */
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_OK);
    assert(surface_os_media_submit(&bridge, &other) == SURFACE_MEDIA_BUSY);
    assert(!surface_os_media_poll(&bridge) && io.count == 8u * SECTOR);
    in_owner = 0;
    assert(!surface_os_media_poll(&bridge) && !surface_os_media_cancel(&bridge));
    in_owner = 1;
    assert(surface_os_media_poll(&bridge) && io.result == SURFACE_MEDIA_OK);
    assert(!memcmp(bytes, image.bytes, sizeof bytes) && !surface_os_media_poll(&bridge));
    /* A cancelled request leaves the bridge free. */
    assert(surface_os_media_submit(&bridge, &io) == SURFACE_MEDIA_OK && surface_os_media_cancel(&bridge));
    assert(surface_os_media_submit(&bridge, &other) == SURFACE_MEDIA_OK && surface_os_media_poll(&bridge));
    in_owner = 0;
}
