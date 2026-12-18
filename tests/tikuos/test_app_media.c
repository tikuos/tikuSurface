/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_app_media.c - Package volume tests
 *
 * Publishes packages through the media service and checks reads of specific
 * versions.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_media.h"
#include "card_fixture.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static const char manifest[] = "version=1\nid=sample\nname=Sample\nmodule=x.so\ncategory=demos\n";
static uint8_t first[73000], second[sizeof first], scratch[sizeof first];
static tiku_posix_media_entry_t old;
static int replace_on_read, disconnect, unplug_on_final_chunk, unplugged;
static tiku_posix_media_t volume;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static int check_package(void *context, const surface_app_package_t *p)
{
    (void)context;
    return p->elf_bytes < 5 || p->elf[4] != 1;
}

static void request(void *ctx, tiku_posix_media_io_t *io)
{
    (void)ctx;
    if (unplug_on_final_chunk && io->operation == TIKU_POSIX_MEDIA_APPEND &&
        io->length < TIKU_POSIX_MEDIA_CHUNK) unplugged = 1;
    if (unplugged || (disconnect && io->operation == TIKU_POSIX_MEDIA_READ && io->offset)) {
        io->result = TIKU_POSIX_MEDIA_UNAVAILABLE;
        return;
    }
    card_fixture_request(io);
    if (replace_on_read && io->operation == TIKU_POSIX_MEDIA_READ) {
        replace_on_read = 0;
        assert(!surface_app_media_publish(&volume, "sample", old.id, second, sizeof second, check_package, NULL));
    }
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    volume.request = request;
    memcpy(first, "TSAPP001", 8);
    first[8] = sizeof manifest - 1;
    uint32_t elf = sizeof first - 16 - (sizeof manifest - 1);
    for (unsigned i=0; i<4; ++i) first[12+i] = elf >> (8*i);
    memcpy(first+16, manifest, sizeof manifest-1);
    memcpy(first+15+sizeof manifest, "\177ELF", 4);
    first[19+sizeof manifest] = 1;
    memcpy(second, first, sizeof second);
    second[sizeof second-1] = 99;
    card_fixture_reset();
    card_fixture_put("doc/keep", "peer", 4);
    assert(!surface_app_media_publish(&volume, "sample", 0, first, sizeof first, check_package, NULL));
    assert(!tiku_posix_media_stat(&volume, "apps/sample", &old));
    surface_app_package_t p;
    first[19+sizeof manifest] = 2;
    assert(surface_app_media_publish(&volume,"sample",old.id,first,sizeof first,check_package,NULL) && errno == ENOEXEC);
    first[19+sizeof manifest] = 1;
    replace_on_read = 1;
    assert(!surface_app_media_read(&volume, &old, scratch, sizeof scratch, &p));
    assert(!replace_on_read && p.elf[p.elf_bytes-1] == 0);
    assert(surface_app_media_read(&volume, &old, scratch, sizeof scratch, &p) && errno == ESTALE);
    assert(surface_app_media_publish(&volume, "sample", old.id, first, sizeof first, check_package, NULL));
    card_fixture_remount();
    tiku_posix_media_entry_t entry;
    assert(!tiku_posix_media_stat(&volume, "apps/sample", &entry));
    assert(!surface_app_media_read(&volume, &entry, scratch, sizeof scratch, &p));
    assert(p.elf[p.elf_bytes-1] == 99);
    disconnect = 1;
    assert(surface_app_media_read(&volume, &entry, scratch, sizeof scratch, &p));
    disconnect = 0;
    assert(!surface_app_media_read(&volume, &entry, scratch, sizeof scratch, &p));
    unplug_on_final_chunk = 1;
    assert(surface_app_media_publish(&volume, "sample", entry.id, first, sizeof first, check_package, NULL));
    assert(unplugged);
    unplugged = unplug_on_final_chunk = 0;
    card_fixture_remount();
    assert(!surface_app_media_recover(&volume));
    assert(!tiku_posix_media_stat(&volume, "apps/sample", &entry));
    assert(!surface_app_media_read(&volume, &entry, scratch, sizeof scratch, &p));
    assert(p.elf[p.elf_bytes-1] == 99);
    card_fixture_unfinished("apps/.incoming", first, 200);
    assert(!surface_app_media_recover(&volume) && !card_fixture_exists("apps/.incoming"));
    assert(card_fixture_get("doc/keep", scratch, sizeof scratch) == 4 && !memcmp(scratch,"peer",4));
    surface_app_media_scan_t scan;
    tiku_manifest_t description;
    tiku_posix_media_entry_t found;
    card_fixture_put("apps/aaa", first, 90);
    card_fixture_put("apps/folder/note", "note", 4);
    card_fixture_put("apps/.hidden", first, sizeof first);
    const size_t id_offset = 16 + sizeof "version=1\nid=" - 1;
    assert(!memcmp(first + id_offset, "sample", 6));
    memcpy(first + id_offset, "second", 6);
    assert(!surface_app_media_publish(&volume, "second", 0, first, sizeof first, check_package, NULL));
    assert(!surface_app_media_scan_begin(&scan));
    assert(surface_app_media_next(&volume, &scan, &found, &description) == 1);
    assert(!strcmp(description.id, "sample") && found.id == entry.id);
    assert(surface_app_media_remove(&volume, &old));
    assert(!surface_app_media_remove(&volume, &found));
    assert(surface_app_media_next(&volume, &scan, &found, &description) < 0 && errno == ESTALE);
    assert(!surface_app_media_scan_begin(&scan));
    assert(surface_app_media_next(&volume, &scan, &found, &description) == 1);
    assert(!strcmp(description.id, "second"));
    assert(!surface_app_media_next(&volume, &scan, &found, &description));
    assert(!tiku_posix_media_stat(&volume, "doc/keep", &found));
    assert(surface_app_media_remove(&volume, &found) && errno == EINVAL);
    assert(card_fixture_exists("apps/aaa") && card_fixture_exists("doc/keep"));
    puts("PASS manifest listing, epoch restart, versioned removal and peer retention");
    puts("PASS card packages: 73 kB, pinned peer replacement, stale ID, restart, media loss during read and upload, recovery");
    return 0;
}
