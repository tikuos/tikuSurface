/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_catalog.c - Installed package catalog
 *
 * Publishes a checked generation of a package through the TikuOS file store.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_catalog.h"
#include "app_descriptor.h"
#include <tikukits/crypto/sha256/tiku_kits_crypto_sha256.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define STAGE ".incoming"
#define IMAGE_LIMIT (512u * 1024u)

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

static int valid_id(const char *id)
{
    if (!id || !*id || *id == '.' || strlen(id) >= TIKU_TFS_NAME_MAX || strlen(id) >= 64) return 0;
    for (; *id; ++id) {
        char c = *id;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return 0;
    }
    return 1;
}

static int live(surface_app_catalog_t *catalog, const char *id)
{
    for (unsigned i = 0; i < SURFACE_PACKAGE_SLOTS; ++i)
        if (!strcmp(catalog->active[i].id, id)) return 1;
    return 0;
}

static int package_file(tiku_tfs_t *fs, const char *name, surface_app_package_t *package)
{
    const void *data;
    size_t length;
    int rc = tiku_tfs_map(fs, name, &data, &length);
    if (rc) return rc;
    return surface_app_package_read(data, length, package) ? TFS_ERR_CORRUPT : TFS_OK;
}

int surface_catalog_bind(surface_app_catalog_t *catalog, tiku_tfs_t *fs, int (*reserved)(const char *id))
{
    if (!catalog || catalog->fs || !fs || !fs->mounted) return TFS_ERR_INVAL;
    int rc = tiku_tfs_delete(fs, STAGE);
    if (rc && rc != TFS_ERR_NOTFOUND) return rc;
    catalog->reserved = reserved;
    catalog->fs = fs;
    catalog->generation = 1;
    return TFS_OK;
}

struct listing {
    unsigned skip;
    const char *name;
    surface_app_catalog_t *catalog;
    tiku_manifest_t *manifest;
};

static void visit(const char *name, size_t length, void *context)
{
    struct listing *list = context;
    (void)length;
    if (list->name || !valid_id(name)) return;
    if (list->manifest) {
        surface_app_package_t package;
        if ((list->catalog->reserved && list->catalog->reserved(name)) ||
            package_file(list->catalog->fs, name, &package) ||
            strcmp(name, package.manifest.id)) return;
        if (!list->skip) *list->manifest = package.manifest;
    }
    if (list->skip) --list->skip;
    else list->name = name;
}

int surface_catalog_manifest(surface_app_catalog_t *catalog, unsigned index, tiku_manifest_t *out)
{
    struct listing list = {.skip = index, .catalog = catalog, .manifest = out};
    if (!catalog || !out || !catalog->fs) return TFS_ERR_INVAL;
    int rc = tiku_tfs_list(catalog->fs, visit, &list);
    if (rc < 0) return rc;
    return list.name ? TFS_OK : TFS_ERR_NOTFOUND;
}

int surface_catalog_begin(surface_app_catalog_t *catalog, const char *id, uint32_t length)
{
    if (!catalog || !catalog->fs || !valid_id(id) || !length) return TFS_ERR_INVAL;
    if (catalog->reserved && catalog->reserved(id)) return TFS_ERR_EXISTS;
    if (catalog->writer.active || live(catalog, id)) return TFS_ERR_BUSY;
    const void *existing;
    size_t bytes;
    int rc = tiku_tfs_map(catalog->fs, id, &existing, &bytes);
    if (rc == TFS_ERR_NOTFOUND) {
        struct listing list = {.skip = SURFACE_PACKAGE_SLOTS - 1};
        if (tiku_tfs_list(catalog->fs, visit, &list) < 0) return TFS_ERR_IO;
        if (list.name) return TFS_ERR_NOSPACE;
    } else if (rc) return rc;
    rc = tiku_tfs_open_w(catalog->fs, &catalog->writer, STAGE, length);
    if (!rc) {
        strcpy(catalog->incoming, id);
        catalog->received = 0;
        catalog->expected = length;
    }
    return rc;
}

int surface_catalog_chunk(surface_app_catalog_t *catalog, uint32_t offset, const void *bytes, size_t size)
{
    if (!catalog || !catalog->writer.active || offset != catalog->received ||
        !bytes || !size || size > catalog->expected - offset) return TFS_ERR_INVAL;
    int rc = tiku_tfs_write_chunk(&catalog->writer, bytes, size);
    if (!rc) catalog->received += size;
    return rc;
}

void surface_catalog_abort(surface_app_catalog_t *catalog)
{
    if (catalog && catalog->writer.active) tiku_tfs_abort(&catalog->writer);
}

static int read_elf(void *ctx, uint32_t offset, void *out, uint32_t bytes)
{
    const surface_app_package_t *p = ctx;
    if (offset > p->elf_bytes || bytes > p->elf_bytes - offset) return -1;
    memcpy(out, p->elf + offset, bytes);
    return 0;
}

static int load(surface_app_module_t *module, surface_app_package_t *p, const char *id, uint8_t arena)
{
    if (strcmp(p->manifest.id, id)) return TFS_ERR_CORRUPT;
    tiku_elf_reader_t reader = {p, p->elf_bytes, read_elf};
    int rc = surface_app_module_load(module, &reader, IMAGE_LIMIT, arena);
    if (rc) return rc;
    const tiku_app_descriptor_t *app = surface_app_descriptor(&module->image);
    if (app && !strcmp(app->id, id) && app->start) return TFS_OK;
    surface_app_module_unload(module);
    return TFS_ERR_CORRUPT;
}

int surface_catalog_commit(surface_app_catalog_t *catalog, const uint8_t digest[32])
{
    if (!catalog || !digest || !catalog->writer.active) return TFS_ERR_INVAL;
    if (catalog->received != catalog->expected) {
        surface_catalog_abort(catalog);
        return TFS_ERR_INVAL;
    }
    int rc = tiku_tfs_commit(&catalog->writer);
    if (rc) { surface_catalog_abort(catalog); return rc; }
    const void *data;
    size_t length;
    uint8_t actual[32];
    surface_app_package_t package;
    surface_app_module_t module = {0};
    rc = tiku_tfs_map(catalog->fs, STAGE, &data, &length);
    if (!rc && (tiku_kits_crypto_sha256_hash(data, length, actual) ||
                memcmp(actual, digest, sizeof actual) ||
                surface_app_package_read(data, length, &package))) rc = TFS_ERR_CORRUPT;
    if (!rc) rc = load(&module, &package, catalog->incoming, 0xd6);
    surface_app_module_unload(&module);
    if (!rc) rc = tiku_tfs_rename(catalog->fs, STAGE, catalog->incoming);
    if (rc) (void)tiku_tfs_delete(catalog->fs, STAGE);
    else ++catalog->generation;
    return rc;
}

int surface_catalog_remove(surface_app_catalog_t *catalog, const char *id)
{
    if (!catalog || !catalog->fs || !valid_id(id)) return TFS_ERR_INVAL;
    if (catalog->writer.active || live(catalog, id)) return TFS_ERR_BUSY;
    int rc = tiku_tfs_delete(catalog->fs, id);
    if (!rc) ++catalog->generation;
    return rc;
}

const tiku_app_descriptor_t *surface_catalog_open(surface_app_catalog_t *catalog, const char *id)
{
    if (!catalog || !catalog->fs || !valid_id(id) || live(catalog, id)) return NULL;
    if (catalog->writer.active && !strcmp(catalog->incoming, id)) return NULL;
    unsigned i = 0;
    while (i < SURFACE_PACKAGE_SLOTS && catalog->active[i].id[0]) ++i;
    if (i == SURFACE_PACKAGE_SLOTS) return NULL;
    surface_app_package_t package;
    if (package_file(catalog->fs, id, &package) ||
        load(&catalog->active[i].module, &package, id, (uint8_t)(0xb0 + i))) return NULL;
    const tiku_elf_image_t *image = surface_app_module_acquire(&catalog->active[i].module,
                                                              &catalog->active[i].lease);
    surface_app_module_unload(&catalog->active[i].module);
    if (!image) return NULL;
    strcpy(catalog->active[i].id, id);
    catalog->active[i].heap_bytes = package.heap_bytes;
    catalog->active[i].package_bytes = package.file_bytes;
    catalog->active[i].descriptor = surface_app_descriptor(image);
    return catalog->active[i].descriptor;
}

void surface_catalog_close(surface_app_catalog_t *catalog, const tiku_app_descriptor_t *descriptor)
{
    if (!catalog || !descriptor) return;
    for (unsigned i = 0; i < SURFACE_PACKAGE_SLOTS; ++i) {
        if (catalog->active[i].descriptor == descriptor) {
            surface_app_module_release(&catalog->active[i].lease);
            catalog->active[i].descriptor = NULL;
            catalog->active[i].id[0] = 0;
            return;
        }
    }
}

int surface_catalog_resource(surface_app_catalog_t *catalog, const char *id, const char *name,
                             void *out, size_t capacity, size_t *size)
{
    surface_app_package_t p;
    const void *bytes;
    if (!catalog || !valid_id(id) || !live(catalog, id) || !size || !name) return TFS_ERR_INVAL;
    int rc = package_file(catalog->fs, id, &p);
    if (rc) return rc;
    if (surface_app_package_resource(&p, name, &bytes, size)) return TFS_ERR_NOTFOUND;
    if (*size > capacity) return TFS_ERR_TOOBIG;
    if (*size && !out) return TFS_ERR_INVAL;
    if (*size) memcpy(out, bytes, *size);
    return 0;
}

int surface_catalog_resource_range(surface_app_catalog_t *catalog, const char *id, const char *name,
                                   size_t offset, void *out, size_t capacity, size_t *copied,
                                   size_t *total)
{
    surface_app_package_t p;
    const void *bytes;
    if (!catalog || !valid_id(id) || !live(catalog, id) || !name || !copied || !total ||
        (capacity && !out)) return TFS_ERR_INVAL;
    int rc = package_file(catalog->fs, id, &p);
    if (rc) return rc;
    if (surface_app_package_resource(&p, name, &bytes, total)) return TFS_ERR_NOTFOUND;
    *copied = offset < *total ? *total - offset : 0;
    if (*copied > capacity) *copied = capacity;
    if (*copied) memcpy(out, (const uint8_t *)bytes + offset, *copied);
    return 0;
}

/** Write the first eight bytes as 16 lower-case hex digits and a NUL. */
static void hex8(char out[17], const uint8_t *bytes)
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 8; ++i) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
    out[16] = 0;
}

int surface_catalog_print_packages(surface_app_catalog_t *catalog, char *out, size_t capacity)
{
    tiku_manifest_t manifest;
    size_t total = 0;
    if (!catalog || !catalog->fs || (capacity && !out)) return TFS_ERR_INVAL;
    if (capacity) *out = 0;
    for (unsigned i = 0; !surface_catalog_manifest(catalog, i, &manifest); ++i) {
        const void *data;
        size_t length;
        surface_app_package_t p;
        uint8_t digest[32], abi[32];
        char sum[17], identity[17] = "-";
        if (tiku_tfs_map(catalog->fs, manifest.id, &data, &length) ||
            surface_app_package_read(data, length, &p) ||
            tiku_kits_crypto_sha256_hash(data, length, digest)) return TFS_ERR_CORRUPT;
        tiku_elf_reader_t reader = {&p, p.elf_bytes, read_elf};
        hex8(sum, digest);
        if (!tiku_elf32_identity(&reader, SURFACE_APP_ABI_SECTION, abi)) hex8(identity, abi);
        int n = snprintf(total < capacity ? out + total : NULL, total < capacity ? capacity - total : 0,
                         "%s\t%lu\t%s\t%s\n", manifest.id, (unsigned long)length, sum, identity);
        if (n < 0) return TFS_ERR_INVAL;
        total += (size_t)n;
    }
    return (int)total;
}

int surface_catalog_print_store(surface_app_catalog_t *catalog, char *out, size_t capacity)
{
    struct listing list = {.skip = UINT_MAX};
    if (!catalog || !catalog->fs || (capacity && !out)) return TFS_ERR_INVAL;
    if (tiku_tfs_list(catalog->fs, visit, &list) < 0) return TFS_ERR_IO;
    unsigned long slots = catalog->fs->nslots, used = tiku_tfs_used_slots(catalog->fs);
    return snprintf(out, capacity,
                    "schema=1 package_files=%u package_slots=%u free_bytes=%lu store_bytes=%lu\n",
                    UINT_MAX - list.skip, (unsigned)SURFACE_PACKAGE_SLOTS,
                    (slots - used) * TIKU_TFS_SLOT_BYTES, slots * TIKU_TFS_SLOT_BYTES);
}

int surface_catalog_installed_resource(surface_app_catalog_t *catalog, const char *id,
                                       const char *name, void *out, size_t capacity,
                                       size_t *size)
{
    surface_app_package_t p;
    const void *bytes;
    if (!catalog || !catalog->fs || !valid_id(id) || !size || !name) return TFS_ERR_INVAL;
    if (catalog->writer.active && !strcmp(catalog->incoming, id)) return TFS_ERR_BUSY;
    int rc = package_file(catalog->fs, id, &p);
    if (rc) return rc;
    if (surface_app_package_resource(&p, name, &bytes, size)) return TFS_ERR_NOTFOUND;
    if (*size > capacity) return TFS_ERR_TOOBIG;
    if (*size && !out) return TFS_ERR_INVAL;
    if (*size) memcpy(out, bytes, *size);
    return 0;
}
