/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x_store.c - P4X file store backing
 *
 * Maintains sector mirrors for the TikuOS file store on the desktop's onboard
 * flash.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "p4x_store.h"
#include "documents.h"
#include <kernel/threads/tiku_thread.h>
#include <kernel/vfs/tree/tiku_vfs_tree_data.h>
#include <arch/esp32p4/tiku_boot_arch.h>
#include <arch/esp32p4/tiku_p4x_flash_layout.h>
#include <kernel/memory/tiku_nvm_mirror.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#if SURFACE_P4X_PACKAGE_STORE
#define START ((uint32_t)TIKU_P4X_FLASH_PACKAGES_START)
#define END   ((uint32_t)TIKU_P4X_FLASH_PACKAGES_END)
#else
#define START ((uint32_t)TIKU_P4X_FLASH_DOCUMENTS_START)
#define END   ((uint32_t)TIKU_P4X_FLASH_DOCUMENTS_END)
#endif
#define SECTOR 4096u
#define PAIRS ((END - START) / (2u * SECTOR))
#define PAYLOAD (SECTOR - TIKU_NVM_MIRROR_HDR_BYTES - 8u)

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    uint32_t header[4], page, generation;
    uint8_t data[PAYLOAD];
} page_t;
_Static_assert(sizeof(page_t) == SECTOR, "onboard store sector geometry");

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static page_t page;
static struct { uint32_t generation; int active; } pages[PAIRS];
static tiku_nvm_backend_t backend;
static int mounted, creating;
_Static_assert(TIKU_TFS_NAME_MAX <= sizeof(surface_document_name_t), "document name capacity");

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static uint32_t address(unsigned n, unsigned copy)
{
    return START + (2 * n + copy) * SECTOR;
}

static int valid(unsigned n)
{
    size_t length;
    return tiku_nvm_mirror_image(page.header, sizeof page, &length) &&
           length == sizeof page - sizeof page.header && page.page == n;
}

static int erased(void)
{
    const uint8_t *p = (const uint8_t *)&page;
    for (size_t i = 0; i < sizeof page; ++i) if (p[i] != 0xff) return 0;
    return 1;
}

/** Publish the new sector after writing its bytes and verifying its checksum. */
static int publish(unsigned n, size_t offset, const uint8_t *src, size_t len)
{
    uint8_t *cached = backend.base + n * PAYLOAD;
    unsigned next = pages[n].active == 0 ? 1 : 0;
    uint32_t where = address(n, next);
    if (pages[n].active >= 0 && !memcmp(cached + offset, src, len)) return 0;
    page.page = n;
    page.generation = pages[n].generation + 1;
    memcpy(page.data, cached, PAYLOAD);
    memcpy(page.data + offset, src, len);
    page.header[0] = TIKU_NVM_MIRROR_MAGIC_V2;
    page.header[1] = tiku_nvm_crc32(&page.page, SECTOR - sizeof page.header);
    page.header[2] = SECTOR - sizeof page.header;
    page.header[3] = UINT32_MAX;
    if (tiku_p4x_boot_erase(where) ||
        tiku_p4x_boot_program(where + sizeof page.header, &page.page, page.header[2]) ||
        tiku_p4x_boot_program(where, page.header, sizeof page.header) ||
        tiku_p4x_boot_read(where, &page, sizeof page) || !valid(n) ||
        page.generation != pages[n].generation + 1) return -1;
    memcpy(cached, page.data, PAYLOAD);
    pages[n].active = (int)next;
    pages[n].generation = page.generation;
    return 0;
}

static int write_bytes(tiku_nvm_backend_t *be, size_t off, const void *data, size_t n)
{
    const uint8_t *src = data;
    if (off > be->size || n > be->size - off) return -1;
    if (creating) { memmove(be->base + off, src, n); return 0; }
    while (n) {
        size_t within = off % PAYLOAD, part = PAYLOAD - within;
        if (part > n) part = n;
        if (publish(off / PAYLOAD, within, src, part)) return -1;
        src += part;
        off += part;
        n -= part;
    }
    return 0;
}

#if SURFACE_P4X_PACKAGE_STORE
int surface_p4x_packages_mount(tiku_tfs_t *fs, void *memory, size_t capacity)
#else
int surface_p4x_store_mount(tiku_tfs_t *fs, void *memory, size_t capacity)
#endif
{
    int virgin = 1;
    mounted = creating = 0;
    if (!fs || !memory || capacity < PAIRS * PAYLOAD) return -1;
    backend = (tiku_nvm_backend_t){.base = memory, .size = PAIRS * PAYLOAD, .write = write_bytes};
    memset(memory, 0xff, backend.size);
    for (unsigned i = 0; i < PAIRS; ++i) {
        int bad = 0;
        pages[i].active = -1;
        pages[i].generation = 0;
        for (unsigned side = 0; side < 2; ++side) {
            if (tiku_p4x_boot_read(address(i, side), &page, sizeof page)) return -1;
            if (erased()) continue;
            virgin = 0;
            if (!valid(i)) { ++bad; continue; }
            if (pages[i].active < 0 || (int32_t)(page.generation - pages[i].generation) > 0) {
                pages[i].active = (int)side;
                pages[i].generation = page.generation;
                memcpy(backend.base + i * PAYLOAD, page.data, PAYLOAD);
            }
        }
        /* An interrupted first write leaves one erased copy of a new page.
         * Page zero identifies a provisioned volume before accepting that copy. */
        if (bad && pages[i].active < 0 && (bad == 2 || pages[0].active < 0)) return -1;
    }
    creating = virgin;
    int rc = virgin ? tiku_tfs_init(fs, &backend) : tiku_tfs_mount(fs, &backend);
    if (rc != TFS_OK) return -1;
#if !SURFACE_P4X_PACKAGE_STORE
    if (virgin) {
        static const char welcome[] = "TikuSurface runs TikuDesktop's shell on TikuOS.\n";
        if (tiku_tfs_write(fs, "doc/Welcome.txt", welcome, sizeof welcome - 1) != TFS_OK)
            return -1;
    }
#endif
    creating = 0;
    if (virgin) {
        for (unsigned i = PAIRS; i-- > 0;) {
            uint8_t *bytes = backend.base + i * PAYLOAD;
            size_t at = 0;
            while (at < PAYLOAD && bytes[at] == 0xff) ++at;
            if (at < PAYLOAD && publish(i, 0, bytes, PAYLOAD)) return -1;
        }
    }
    mounted = 1;
    return 0;
}

#if !SURFACE_P4X_PACKAGE_STORE
int surface_os_documents_ready(void)
{
    return mounted;
}

struct listing {
    surface_document_name_t *names;
    size_t count, capacity;
};

static void record_name(const char *name, size_t length, void *ctx)
{
    struct listing *l = ctx;
    (void)length;
    if (l->count < l->capacity) strcpy(l->names[l->count], name);
    ++l->count;
}

static int list_files(void *ctx)
{
    struct listing *l = ctx;
    int rc = tiku_tfs_list_dir(tiku_vfs_tree_data_store(), "doc/", record_name, l);
    return rc < 0 ? -1 : (int)l->count;
}

int surface_os_documents_list(surface_document_name_t *names, size_t capacity)
{
    struct listing l = {names, 0, capacity};
    return tiku_thread_call(list_files, &l);
}
#endif
