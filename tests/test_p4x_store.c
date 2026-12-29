/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_p4x_store.c - P4X file store tests
 *
 * Restarts the onboard file store after interrupted writes and checks the
 * recovered data.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "p4x_store.h"
#include <arch/esp32p4/tiku_p4x_flash_layout.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define FIRST ((uint32_t)TIKU_P4X_FLASH_PACKAGES_START)
#define DOCUMENTS ((uint32_t)TIKU_P4X_FLASH_DOCUMENTS_START)
#define BYTES ((uint32_t)TIKU_P4X_FLASH_DOCUMENTS_END - FIRST)

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint8_t flash[BYTES], baseline[BYTES], ram[BYTES];
static unsigned calls, cut;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static uint8_t *sector(uint32_t offset, size_t size)
{
    assert(offset >= FIRST && offset <= FIRST + BYTES && size <= FIRST + BYTES - offset);
    return flash + offset - FIRST;
}

int tiku_p4x_boot_read(uint32_t offset, void *out, uint32_t n)
{
    memcpy(out, sector(offset, n), n);
    return 0;
}

int tiku_p4x_boot_erase(uint32_t offset)
{
    assert(!(offset % 4096));
    if (++calls == cut) {
        memset(sector(offset, 4096), 0xff, 2048);
        return -1;
    }
    memset(sector(offset, 4096), 0xff, 4096);
    return 0;
}

int tiku_p4x_boot_program(uint32_t offset, const void *in, uint32_t n)
{
    const uint8_t *bytes = in;
    uint8_t *out = sector(offset, n);
    int interrupted = ++calls == cut;
    if (interrupted) n /= 2;
    for (uint32_t i = 0; i < n; ++i) {
        assert((out[i] & bytes[i]) == bytes[i]);
        out[i] &= bytes[i];
    }
    return interrupted ? -1 : 0;
}

static void boot(tiku_tfs_t *fs)
{
    memset(fs, 0, sizeof *fs);
    memset(ram, 0xab, sizeof ram);
    assert(!surface_p4x_store_mount(fs, ram, sizeof ram));
}

static void package_recovery(void)
{
    static uint8_t package_ram[0x80000];
    static uint8_t document_flash[0x80000];
    static tiku_tfs_t packages;
    tiku_tfs_t documents;
    const char first[] = "first package", peer[] = "open peer";
    static char next[65000];
    memset(next, 'N', sizeof next);
    memset(flash, 0xff, sizeof flash);
    boot(&documents);
    assert(!tiku_tfs_write(&documents, "settings", peer, sizeof peer));
    memcpy(document_flash, sector(DOCUMENTS, sizeof document_flash), sizeof document_flash);
    uint8_t *last = sector(DOCUMENTS - 1, 1);
    *last = 0;
    calls = 0;
    assert(surface_p4x_packages_mount(&packages, package_ram, sizeof package_ram) < 0);
    assert(!calls && !*last);
    *last = 0xff;
    assert(!surface_p4x_packages_mount(&packages, package_ram, sizeof package_ram));
    assert(!tiku_tfs_write(&packages, "editor", first, sizeof first));
    assert(!tiku_tfs_write(&packages, "counter", peer, sizeof peer));
    tiku_tfs_wr_t writer = {0};
    assert(tiku_tfs_open_w(&packages, &writer, ".incoming", sizeof package_ram) == TFS_ERR_NOSPACE);
    assert(!writer.active);
    memcpy(baseline, flash, BYTES);
    unsigned staging_operations = 0;
    for (unsigned fault = 0; fault <= staging_operations; ++fault) {
        memcpy(flash, baseline, BYTES);
        assert(!surface_p4x_packages_mount(&packages, package_ram, sizeof package_ram));
        assert(!tiku_tfs_open_w(&packages, &writer, ".incoming", sizeof next));
        calls = 0;
        cut = fault;
        int rc = tiku_tfs_write_chunk(&writer, next, sizeof next);
        if (!fault) { assert(!rc); staging_operations = calls; }
        cut = 0;
        assert(!surface_p4x_packages_mount(&packages, package_ram, sizeof package_ram));
        size_t n;
        const void *bytes;
        assert(!tiku_tfs_map(&packages, "editor", &bytes, &n));
        assert(n == sizeof first && !memcmp(bytes, first, n));
        assert(!tiku_tfs_map(&packages, "counter", &bytes, &n));
        assert(n == sizeof peer && !memcmp(bytes, peer, n));
        assert(tiku_tfs_map(&packages, ".incoming", &bytes, &n) == TFS_ERR_NOTFOUND);
        assert(!memcmp(document_flash, sector(DOCUMENTS, sizeof document_flash), sizeof document_flash));
    }
    assert(!tiku_tfs_write(&packages, ".incoming", next, sizeof next));
    memcpy(baseline, flash, BYTES);
    unsigned operations = 0;
    for (unsigned fault = 0; fault <= operations; ++fault) {
        memcpy(flash, baseline, BYTES);
        assert(!surface_p4x_packages_mount(&packages, package_ram, sizeof package_ram));
        calls = 0;
        cut = fault;
        int rc = tiku_tfs_rename(&packages, ".incoming", "editor");
        if (!fault) { assert(!rc); operations = calls; }
        cut = 0;
        assert(!surface_p4x_packages_mount(&packages, package_ram, sizeof package_ram));
        const void *bytes;
        size_t n;
        assert(!tiku_tfs_map(&packages, "editor", &bytes, &n));
        if (n == sizeof first) assert(rc && !memcmp(bytes, first, n));
        else assert(n == sizeof next && !memcmp(bytes, next, n));
        assert(!tiku_tfs_map(&packages, "counter", &bytes, &n));
        assert(n == sizeof peer && !memcmp(bytes, peer, n));
        assert(!memcmp(document_flash, sector(DOCUMENTS, sizeof document_flash), sizeof document_flash));
    }
    printf("PASS P4X packages: %u interrupted staging operations, %u rename operations, "
           "full-store refusal, peer and document bytes preserved\n", staging_operations, operations);
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    tiku_tfs_t fs = {0};
    memset(flash, 0xff, sizeof flash);
    flash[BYTES - 4] = 0;
    assert(surface_p4x_store_mount(&fs, ram, sizeof ram) < 0 && calls == 0);
    memset(flash, 0xff, sizeof flash);
    boot(&fs);
    const char old[] = "original source";
    char replacement[6000], readback[sizeof replacement];
    memset(replacement, 'B', sizeof replacement);
    unsigned total = 0;
    for (unsigned rename = 0; rename < 2; ++rename) {
        memset(flash, 0xff, sizeof flash);
        boot(&fs);
        assert(!tiku_tfs_write(&fs, "doc/file.txt", old, sizeof old));
        if (rename) assert(!tiku_tfs_write(&fs, "doc/.edit-test", replacement, sizeof replacement));
        memcpy(baseline, flash, sizeof flash);
        unsigned operations = 0;
        for (unsigned fault = 0; fault <= operations; ++fault) {
            memcpy(flash, baseline, sizeof flash);
            boot(&fs);
            calls = 0;
            cut = fault;
            int rc = rename ? tiku_tfs_rename(&fs, "doc/.edit-test", "doc/file.txt") :
                              tiku_tfs_write(&fs, "doc/file.txt", replacement, sizeof replacement);
            if (!fault) { assert(rc == TFS_OK); operations = calls; }
            cut = 0;
            boot(&fs);
            size_t n = 0;
            assert(!tiku_tfs_read(&fs, "doc/file.txt", readback, sizeof readback, &n));
            int updated = n == sizeof replacement && !memcmp(readback, replacement, n);
            if (rc == TFS_OK) assert(updated);
            else assert(updated || (n == sizeof old && !memcmp(readback, old, n)));
        }
        total += operations;
    }
    printf("PASS P4X file store, %u interrupted writes and renames, occupied-volume refusal\n", total);
    package_recovery();
    return 0;
}
