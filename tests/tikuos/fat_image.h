/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * fat_image.h - A FAT32 volume in memory
 *
 * Builds a volume with folders and files under long names for the card
 * tests. A file's clusters may lie apart.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_FAT_IMAGE_H
#define SURFACE_FAT_IMAGE_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* THE VOLUME                                                                */
/*---------------------------------------------------------------------------*/

#define FAT_IMAGE_CLUSTERS 66000u       /* one sector each */
#define FAT_IMAGE_RESERVED 32u
#define FAT_IMAGE_TABLE 516u
#define FAT_IMAGE_DATA (FAT_IMAGE_RESERVED + 2u * FAT_IMAGE_TABLE)
#define FAT_IMAGE_SECTORS (FAT_IMAGE_DATA + FAT_IMAGE_CLUSTERS)
#define FAT_IMAGE_ROOT 2u

typedef struct { uint8_t *bytes; uint32_t next; } fat_image_t;

static uint8_t *fat_image_cluster(fat_image_t *v, uint32_t c)
{
    return v->bytes + (size_t)(FAT_IMAGE_DATA + c - 2u) * 512u;
}

static void fat_image_put(uint8_t *p, uint32_t value, unsigned bytes)
{
    while (bytes--) {
        *p++ = (uint8_t)value;
        value >>= 8;
    }
}

/** @brief A chain of @p clusters, @p gap apart; its first cluster. */
static uint32_t fat_image_chain(fat_image_t *v, uint32_t clusters, uint32_t gap)
{
    uint32_t head = v->next, c = head;

    while (clusters--) {
        assert(c < FAT_IMAGE_CLUSTERS);
        fat_image_put(v->bytes + FAT_IMAGE_RESERVED * 512u + 4u * c, clusters ? c + gap : 0x0FFFFFFFu, 4);
        c += gap;
    }
    v->next = c;
    return head;
}

static void fat_image_new(fat_image_t *v)
{
    uint8_t *b;

    free(v->bytes);
    v->bytes = b = calloc(FAT_IMAGE_SECTORS, 512u);
    v->next = FAT_IMAGE_ROOT;
    assert(b != NULL);
    memcpy(b, "\xEB\x58\x90MSWIN4.1", 11);
    fat_image_put(b + 11, 512, 2);
    b[13] = 1;
    fat_image_put(b + 14, FAT_IMAGE_RESERVED, 2);
    b[16] = 2;
    b[21] = 0xF8;
    fat_image_put(b + 32, FAT_IMAGE_SECTORS, 4);
    fat_image_put(b + 36, FAT_IMAGE_TABLE, 4);
    fat_image_put(b + 44, FAT_IMAGE_ROOT, 4);
    fat_image_put(b + 48, 1, 2);
    memcpy(b + 82, "FAT32   ", 8);
    fat_image_put(b + 510, 0xAA55, 2);
    (void)fat_image_chain(v, 8, 1);     /* the root: 128 entries */
}

/** @brief Add the entry @p name, ASCII, to the folder whose first eight
 *  clusters start at @p folder. */
static void fat_image_entry(fat_image_t *v, uint32_t folder, const char *name, uint32_t size,
                            uint32_t first, int directory)
{
    static const uint8_t at[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    unsigned length = (unsigned)strlen(name), pieces = (length + 12u) / 13u, sum = 0, free_at = 0;
    uint8_t *e = fat_image_cluster(v, folder);
    char alias[12] = "F0000000BIN";

    while (e[32u * free_at]) free_at++;
    assert(free_at + pieces + 1u < 8u * 16u);
    e += 32u * free_at;
    for (unsigned n = free_at, i = 7; i; i--, n /= 10u) alias[i] = (char)('0' + n % 10u);
    for (unsigned i = 0; i < 11; i++) sum = (uint8_t)((sum << 7) + (sum >> 1) + (uint8_t)alias[i]);
    for (unsigned i = 0; i < pieces; i++, e += 32) {
        unsigned order = pieces - i;

        e[0] = (uint8_t)(order | (i ? 0u : 0x40u));
        e[11] = 15;
        e[13] = (uint8_t)sum;
        for (unsigned k = 0; k < 13; k++) {
            unsigned c = (order - 1u) * 13u + k;

            fat_image_put(e + at[k], c < length ? (uint8_t)name[c] : c == length ? 0u : 0xFFFFu, 2);
        }
    }
    memcpy(e, alias, 11);
    e[11] = directory ? 0x10 : 0x20;
    fat_image_put(e + 20, first >> 16, 2);
    fat_image_put(e + 26, first, 2);
    fat_image_put(e + 28, size, 4);
}

/** @brief A new folder; its first cluster. */
static uint32_t fat_image_folder(fat_image_t *v, uint32_t parent, const char *name)
{
    uint32_t first = fat_image_chain(v, 8, 1);

    fat_image_entry(v, parent, name, 0, first, 1);
    return first;
}

/** @brief A new file whose clusters lie @p gap apart. */
static void fat_image_file(fat_image_t *v, uint32_t parent, const char *name, const void *bytes,
                           uint32_t size, uint32_t gap)
{
    uint32_t first = size ? fat_image_chain(v, (size + 511u) / 512u, gap) : 0u;

    for (uint32_t at = 0, c = first; at < size; at += 512u, c += gap)
        memcpy(fat_image_cluster(v, c), (const uint8_t *)bytes + at, size - at < 512u ? size - at : 512u);
    fat_image_entry(v, parent, name, size, first, 0);
}

#endif /* SURFACE_FAT_IMAGE_H */
