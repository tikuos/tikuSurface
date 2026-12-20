/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x_packages.c - P4X package service
 *
 * Serves the desktop application catalog and handles package operations over
 * the console.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_catalog.h"
#include "packages_vfs.h"
#if SURFACE_FIXTURE_SOURCE
#include "fixture_source.h"
#endif
#if SURFACE_APP_PROCESSES
#include "app_worker.h"
#endif
#if defined(TIKU_BOARD_EK_RA8P1)
int surface_ra8p1_packages_mount(tiku_tfs_t *fs);
#else
#include "p4x_store.h"
#endif
#include "tiku_trk_package.h"
#include "tiku_trk_builtin.h"
#include "tiku_app_asset.h"
#include <kernel/threads/tiku_thread.h>
#include <kernel/vfs/tiku_vfs.h>
#include <services/console/tiku_console.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define CHANNEL 0xf7
static tiku_tfs_t files;
static surface_app_catalog_t catalog;
static uint32_t published;
static uint8_t frame[1032], page[4096];
static size_t pending;
static int media_status = TFS_ERR_NOSTORE;

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

struct request {
    unsigned index;
    tiku_manifest_t *manifest;
    const char *id;
    const void *descriptor;
};

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static int get_manifest(void *arg)
{
    struct request *r = arg;
    return !surface_catalog_manifest(&catalog, r->index, r->manifest);
}

unsigned tiku_trk_package_generation(void)
{
    return __atomic_load_n(&published, __ATOMIC_ACQUIRE);
}

int tiku_trk_package_manifest(unsigned index, tiku_manifest_t *out)
{
    struct request r = {.index = index, .manifest = out};
    return tiku_thread_call(get_manifest, &r) == 1;
}

static int open_package(void *arg)
{
    struct request *r = arg;
    r->descriptor = surface_catalog_open(&catalog, r->id);
    return r->descriptor != NULL;
}

const tiku_app_descriptor_t *tiku_trk_package_open(const char *id)
{
    struct request r = {.id = id};
    return tiku_thread_call(open_package, &r) == 1 ? r.descriptor : NULL;
}

#if SURFACE_APP_PROCESSES
void surface_app_package_retire(const void *descriptor)
{
    surface_catalog_close(&catalog, descriptor);
}

const tiku_arena_t *surface_app_package_arena(const void *descriptor, surface_app_sizes_t *sizes)
{
    for (unsigned i = 0; i < SURFACE_PACKAGE_SLOTS; ++i) {
        if (catalog.active[i].descriptor == descriptor) {
            const tiku_elf_image_t *image = &catalog.active[i].module.image;
            *sizes = (surface_app_sizes_t){image->code_bytes, image->bytes - image->data_offset,
                catalog.active[i].package_bytes, catalog.active[i].heap_bytes};
            return &catalog.active[i].module.arena;
        }
    }
    return NULL;
}
#endif

static int close_package(void *arg)
{
    surface_catalog_close(&catalog, arg);
    return 0;
}

void tiku_trk_package_close(const tiku_app_descriptor_t *descriptor)
{
    (void)tiku_thread_call(close_package, (void *)descriptor);
}

#if SURFACE_FIXTURE_SOURCE
/* The package fixture_source.c holds open while it is armed. */
static const tiku_app_descriptor_t *held_package;
static char held_id[TIKU_TFS_NAME_MAX];

static int hold_package(void *arg)
{
    const char *id = arg;

    if (!id) {
        if (held_package) surface_catalog_close(&catalog, held_package);
        held_package = NULL;
        return 0;
    }
    if (held_package) return TFS_ERR_BUSY;
    if (strlen(id) >= sizeof held_id) return TFS_ERR_INVAL;
    held_package = surface_catalog_open(&catalog, id);
    if (!held_package) return TFS_ERR_NOTFOUND;
    strcpy(held_id, id);
    return 0;
}

int surface_package_hold(const char *id)
{
    return tiku_thread_call(hold_package, (void *)id);
}

struct range_request {
    const char *name;
    size_t offset;
    void *out;
    size_t capacity, *copied, *total;
};

static int read_range(void *arg)
{
    struct range_request *r = arg;

    if (!held_package) return TFS_ERR_NOTFOUND;
    return surface_catalog_resource_range(&catalog, held_id, r->name, r->offset, r->out,
                                          r->capacity, r->copied, r->total);
}

int surface_package_range(const char *name, size_t offset, void *out, size_t capacity,
                          size_t *copied, size_t *total)
{
    struct range_request r = {name, offset, out, capacity, copied, total};
    return tiku_thread_call(read_range, &r);
}
#endif

struct asset_request {
    const char *id, *name;
    void *out;
    size_t capacity, *size;
};

static int read_asset(void *arg)
{
    struct asset_request *r = arg;
    return surface_catalog_resource(&catalog, r->id, r->name, r->out, r->capacity, r->size);
}

int tiku_app_asset_read(const char *id, const char *name, void *out, size_t capacity, size_t *size)
{
    struct asset_request r = {id, name, out, capacity, size};
    return tiku_thread_call(read_asset, &r);
}

static int read_installed_asset(void *arg)
{
    struct asset_request *r = arg;
    return surface_catalog_installed_resource(&catalog, r->id, r->name, r->out, r->capacity, r->size);
}

int surface_package_resource_read(const char *id, const char *name,
                                  void *out, size_t capacity, size_t *size)
{
    struct asset_request r = {id, name, out, capacity, size};
    return tiku_thread_call(read_installed_asset, &r);
}

struct print_request {
    int (*print)(surface_app_catalog_t *catalog, char *out, size_t capacity);
    char *out;
    size_t capacity;
};

static int print_catalog(void *arg)
{
    struct print_request *r = arg;
    int n = r->print(&catalog, r->out, r->capacity);
    return n < 0 ? TIKU_VFS_EIO : n;
}

int surface_packages_read(char *out, size_t capacity)
{
    struct print_request r = {surface_catalog_print_packages, out, capacity};
    return tiku_thread_call(print_catalog, &r);
}

int surface_package_store_read(char *out, size_t capacity)
{
    struct print_request r = {surface_catalog_print_store, out, capacity};
    return tiku_thread_call(print_catalog, &r);
}

static uint32_t word(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int flush_page(void)
{
    if (!pending) return 0;
    int rc = surface_catalog_chunk(&catalog, catalog.received, page, pending);
    if (!rc) pending = 0;
    return rc;
}

static int append(uint32_t offset, const uint8_t *p, size_t n)
{
    if (!catalog.writer.active || offset != catalog.received + pending ||
        offset > catalog.expected || n > catalog.expected - offset) return TFS_ERR_INVAL;
    while (n) {
        size_t take = sizeof page - pending;
        if (take > n) take = n;
        memcpy(page + pending, p, take);
        pending += take;
        p += take;
        n -= take;
        if (pending == sizeof page) {
            int rc = flush_page();
            if (rc) return rc;
        }
    }
    return 0;
}

/** Requests and replies begin with an ASCII operation and a four-byte request ID.
 * Replies add one signed status byte, then the operation's returned bytes. */
static void receive(void *ctx, uint8_t *p, size_t n)
{
    (void)ctx;
    if (n < 5) return;
    uint8_t reply[6];
    memcpy(reply, p, 5);
    const uint8_t *body = p + 5;
    n -= 5;
    tiku_manifest_t manifest;
    const char *result = NULL;
    int rc = media_status;
    if (!rc) {
        rc = TFS_ERR_INVAL;
        switch (reply[0]) {
        case 'B':
        case 'R': {
            size_t prefix = reply[0] == 'B' ? 4 : 0;
            if (n <= prefix || n - prefix >= sizeof manifest.id ||
                memchr(body + prefix, 0, n - prefix)) break;
            char id[sizeof manifest.id];
            memcpy(id, body + prefix, n - prefix);
            id[n - prefix] = 0;
            if (prefix) {
                rc = surface_catalog_begin(&catalog, id, word(body));
                if (!rc) pending = 0;
            } else rc = surface_catalog_remove(&catalog, id);
            break;
        }
        case 'D':
            if (n > 4) rc = append(word(body), body + 4, n - 4);
            break;
        case 'C':
            if (n == 32) {
                rc = flush_page();
                if (!rc) rc = surface_catalog_commit(&catalog, body);
                if (rc) surface_catalog_abort(&catalog);
                pending = 0;
            }
            break;
        case 'A':
            if (!n) { surface_catalog_abort(&catalog); pending = 0; rc = 0; }
            break;
        case 'L':
            if (n == 4) {
                rc = surface_catalog_manifest(&catalog, word(body), &manifest);
                if (!rc) result = manifest.id;
            }
            break;
        }
    }
    __atomic_store_n(&published, catalog.generation, __ATOMIC_RELEASE);
    reply[5] = (uint8_t)rc;
    tiku_console_send_frame(CHANNEL, reply, sizeof reply, result, result ? strlen(result) : 0);
}

static int resident_id(const char *id)
{
    int count;
    const tiku_trk_builtin_t *apps = tiku_trk_builtins(&count);
    for (int i = 0; i < count; ++i)
        if (apps[i].id && !strcmp(apps[i].id, id)) return 1;
    return 0;
}

#if defined(TIKU_BOARD_EK_RA8P1)
void surface_ra8p1_packages_start(void)
{
    if (!surface_ra8p1_packages_mount(&files))
        media_status = surface_catalog_bind(&catalog, &files, resident_id);
    (void)tiku_console_add_channel(CHANNEL, 0xff, 0, receive, NULL, frame, sizeof frame);
    __atomic_store_n(&published, catalog.generation, __ATOMIC_RELEASE);
}
#else
void surface_p4x_packages_start(void)
{
    /* The document mapping starts at 0x49d00000 and occupies 64 mirrored
     * pages of 4072 bytes. Packages take the next 512 KiB of that reservation. */
    if (!surface_p4x_packages_mount(&files, (void *)0x49d40000u, 0x80000u))
        media_status = surface_catalog_bind(&catalog, &files, resident_id);
    (void)tiku_console_add_channel(CHANNEL, 0xff, 0, receive, NULL, frame, sizeof frame);
    __atomic_store_n(&published, catalog.generation, __ATOMIC_RELEASE);
}
#endif
