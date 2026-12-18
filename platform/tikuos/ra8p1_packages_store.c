/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ra8p1_packages_store.c - RA8P1 package storage
 *
 * Uses the first 4 MiB of OSPI NOR below /data at 0x00400000 and the desktop
 * image at 0x03C00000. The last two sectors of the volume hold a CRC-checked
 * redo log.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <arch/ra8p1/tiku_xflash_arch.h>
#include <kernel/cpu/tiku_watchdog.h>
#include <kernel/fs/tiku_tfs.h>
#include <kernel/memory/tiku_nvm_meter.h>
#include <kernel/memory/tiku_nvm_mirror.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define PKG_SECTOR      TIKU_RA8P1_XFLASH_SECTOR
#define PKG_START       0x00000000u
#define PKG_END         0x00400000u
#define PKG_REDO_DATA   (PKG_END - 2u * PKG_SECTOR)
#define PKG_REDO_HEADER (PKG_END - PKG_SECTOR)
#define PKG_REDO_MAGIC  0x524e504bu /* "RNPK" */
#define PKG_PROG_UNIT   64u

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t magic;
    uint32_t address;
    uint32_t crc;
    uint32_t check;
} pkg_redo_t;

static uint64_t pkg_sector_buf[PKG_SECTOR / sizeof(uint64_t)];

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static unsigned pkg_online, pkg_writing;

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static const uint8_t *pkg_mapped(uint32_t offset)
{
    return (const uint8_t *)(TIKU_RA8P1_XFLASH_ADDR + offset);
}

static int pkg_refresh(void)
{
#if (TIKU_RA8P1_NOR_DATA + 0)
    return tiku_ra8p1_xflash_refresh();
#else
    return tiku_ra8p1_xflash_mmap_enable();
#endif
}

static int pkg_erase(uint32_t address)
{
    tiku_nvm_mark_t mark = tiku_nvm_meter_begin();
    int rc = tiku_ra8p1_xflash_erase_sector(address);
    tiku_nvm_meter_end(mark, 0, 0, 1);
    if (rc || pkg_refresh()) return -1;
    const uint8_t *p = pkg_mapped(address);
    for (size_t i = 0; i < PKG_SECTOR; ++i) {
        if (p[i] != 0xffu) return -1;
    }
    tiku_watchdog_kick();
    return 0;
}

static int pkg_stamp(uint32_t address, const void *src, uint8_t bytes)
{
    tiku_nvm_mark_t mark = tiku_nvm_meter_begin();
    int rc = tiku_ra8p1_xflash_program(address, src, bytes);
    tiku_nvm_meter_end(mark, bytes, 1, 0);
    return rc;
}

static int pkg_replace(uint32_t address)
{
    const uint8_t *image = (const uint8_t *)pkg_sector_buf;
    size_t first = 0, end = PKG_SECTOR;

    if (pkg_erase(address)) return -1;
    while (first < end && image[first] == 0xffu) ++first;
    while (end > first && image[end - 1u] == 0xffu) --end;
    if (first < end) {
        first &= ~(size_t)(PKG_PROG_UNIT - 1u);
        end = (end + PKG_PROG_UNIT - 1u) & ~(size_t)(PKG_PROG_UNIT - 1u);
        tiku_nvm_mark_t mark = tiku_nvm_meter_begin();
        int rc = tiku_ra8p1_xflash_write(address + first, image + first, end - first);
        tiku_nvm_meter_end(mark, end - first, (end - first) / PKG_PROG_UNIT, 0);
        if (rc || pkg_refresh()) return -1;
    }
    tiku_watchdog_kick();
    return memcmp(pkg_mapped(address), image, PKG_SECTOR) ? -1 : 0;
}

static int pkg_recover(void)
{
    pkg_redo_t hdr;
    memcpy(&hdr, pkg_mapped(PKG_REDO_HEADER), sizeof hdr);
    if (hdr.magic != PKG_REDO_MAGIC) return 0;
    if (hdr.address < PKG_START || hdr.address >= PKG_REDO_DATA ||
        hdr.address % PKG_SECTOR ||
        hdr.check != tiku_nvm_crc32(&hdr.address, 2u * sizeof(uint32_t))) {
        return -1;
    }
    memcpy(pkg_sector_buf, pkg_mapped(PKG_REDO_DATA), PKG_SECTOR);
    if (hdr.crc != tiku_nvm_crc32(pkg_sector_buf, PKG_SECTOR)) return -1;
    return memcmp(pkg_mapped(hdr.address), pkg_sector_buf, PKG_SECTOR)
        ? pkg_replace(hdr.address) : 0;
}

static int pkg_commit(uint32_t address)
{
    pkg_redo_t hdr = {
        .magic = PKG_REDO_MAGIC,
        .address = address,
        .crc = tiku_nvm_crc32(pkg_sector_buf, PKG_SECTOR),
    };
    hdr.check = tiku_nvm_crc32(&hdr.address, 2u * sizeof(uint32_t));
    if (pkg_erase(PKG_REDO_HEADER) || pkg_replace(PKG_REDO_DATA) ||
        pkg_stamp(PKG_REDO_HEADER + 4u, &hdr.address, 8u) ||
        pkg_stamp(PKG_REDO_HEADER + 12u, &hdr.check, 4u) ||
        pkg_refresh() ||
        memcmp(pkg_mapped(PKG_REDO_HEADER) + 4u, (const uint8_t *)&hdr + 4u,
               sizeof hdr - 4u) ||
        pkg_stamp(PKG_REDO_HEADER, &hdr.magic, 4u) ||
        pkg_refresh() ||
        memcmp(pkg_mapped(PKG_REDO_HEADER), &hdr, sizeof hdr)) {
        return -1;
    }
    return pkg_replace(address);
}

static int pkg_write(tiku_nvm_backend_t *be, size_t off, const void *data, size_t len)
{
    const uint8_t *src = data;
    uintptr_t source = (uintptr_t)src;
    uintptr_t base = (uintptr_t)be->base;

    if (!pkg_online || pkg_writing || off > be->size || len > be->size - off ||
        (len && !src) || len > UINTPTR_MAX - source) {
        return -1;
    }
    if (!len) return 0;
    if (source < base + be->size && source + len > base) return -1;

    pkg_writing = 1;
    while (len) {
        uint32_t address = PKG_START + (uint32_t)(off & ~(size_t)(PKG_SECTOR - 1u));
        size_t within = off % PKG_SECTOR;
        size_t count = len < PKG_SECTOR - within ? len : PKG_SECTOR - within;
        if (memcmp(pkg_mapped(address) + within, src, count)) {
            memcpy(pkg_sector_buf, pkg_mapped(address), PKG_SECTOR);
            memcpy((uint8_t *)pkg_sector_buf + within, src, count);
            if (pkg_commit(address)) {
                pkg_online = 0;
                break;
            }
        }
        off += count;
        src += count;
        len -= count;
    }
    pkg_writing = 0;
    return pkg_online ? 0 : -1;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_ra8p1_packages_mount(tiku_tfs_t *fs)
{
    static tiku_nvm_backend_t backend = {
        .base = (uint8_t *)(TIKU_RA8P1_XFLASH_ADDR + PKG_START),
        .size = PKG_REDO_DATA - PKG_START,
        .write = pkg_write,
    };
    uint8_t id[3];
    tiku_tfs_probe_t probe;

    if (!fs) return -1;
    if (tiku_ra8p1_xflash_read_id(id) ||
        id[0] != TIKU_RA8P1_XFLASH_ID0 || id[1] != TIKU_RA8P1_XFLASH_ID1 ||
        id[2] != TIKU_RA8P1_XFLASH_ID2) {
        return -1;
    }
#if (TIKU_RA8P1_NOR_DATA + 0)
    if (tiku_ra8p1_xflash_spi_clock(1)) return -1;
#endif
    if (tiku_ra8p1_xflash_mmap_enable() || pkg_recover()) return -1;
    pkg_online = 1;
    tiku_tfs_probe(&backend, &probe);
    if (probe.kind == TFS_PROBE_BLANK || probe.kind == TFS_PROBE_UNKNOWN) {
        return tiku_tfs_init(fs, &backend) == TFS_OK ? 0 : -1;
    }
    if (probe.kind == TFS_PROBE_COMPATIBLE) {
        return tiku_tfs_mount(fs, &backend) == TFS_OK ? 0 : -1;
    }
    return -1;
}
