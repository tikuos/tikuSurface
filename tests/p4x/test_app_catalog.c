/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_app_catalog.c - Package catalog tests
 *
 * Commits, lists, prints, opens, reads and removes packages in a file store
 * held in memory. A substitute ELF loader admits a module whose fingerprint
 * matches the firmware's and records the module's descriptor.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_catalog.h"
#include "app_exports.h"
#include <tikukits/crypto/sha256/tiku_kits_crypto_sha256.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define ABI 0x5a
#define ABI8 ABI, ABI, ABI, ABI, ABI, ABI, ABI, ABI
#define STORE_FILES 32u
#define TILE_BYTES 10000u
#define IMAGES 4u

/** The module bytes: "\177ELF", a 32-byte fingerprint, the descriptor's ID
 * and its NUL, then 'S' when the descriptor has a start function.  A
 * fingerprint of zeros stands for a module without an identity section. */
enum { WITH_START = 1, OTHER_ABI = 2, NO_ABI = 4 };

const surface_app_exports_t tiku_surface_app_exports = {.fingerprint = {ABI8, ABI8, ABI8, ABI8}};

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint8_t store[TIKU_TFS_EXTENT_FOR_SLOTS(STORE_FILES)];
static tiku_nvm_backend_t backend;
static tiku_tfs_t fs;
static surface_app_catalog_t catalog;
static uint8_t package[16384], tile[TILE_BYTES], chunk[1000];
static unsigned loads, releases;

static struct {
    int used;
    char id[64];
    uint8_t storage;
    tiku_app_descriptor_t descriptor;
} images[IMAGES];

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static int write_store(tiku_nvm_backend_t *be, size_t off, const void *data, size_t n)
{
    assert(off <= be->size && n <= be->size - off);
    memmove(be->base + off, data, n);
    return 0;
}

static int start(void **state, const tiku_app_services_t *services)
{
    (void)state;
    (void)services;
    return -1;
}

int tiku_elf32_load(const tiku_elf_reader_t *reader, const tiku_elf_contract_t *contract,
                    const tiku_elf_target_t *target, tiku_elf_image_t *image)
{
    uint8_t bytes[128] = {0};
    uint32_t n = reader->size < sizeof bytes - 1 ? reader->size : sizeof bytes - 1;
    ++loads;
    if (n < 4 + 32 + 2 || reader->read(reader->ctx, 0, bytes, n)) return TIKU_ELF_IO;
    if (memcmp(bytes + 4, contract->fingerprint, 32)) return TIKU_ELF_IDENTITY;
    for (unsigned i = 0; i < IMAGES; ++i) {
        if (images[i].used) continue;
        const char *id = (const char *)bytes + 36;
        size_t length = strlen(id);
        assert(length < sizeof images[i].id);
        images[i].used = 1;
        strcpy(images[i].id, id);
        memset(&images[i].descriptor, 0, sizeof images[i].descriptor);
        images[i].descriptor.id = images[i].descriptor.name = images[i].id;
        if (bytes[36 + length + 1] == 'S') images[i].descriptor.start = start;
        ((surface_app_module_t *)target->ctx)->arena.active = 1;
        image->write_map = &images[i].storage;
        return TIKU_ELF_OK;
    }
    return TIKU_ELF_MEMORY;
}

int tiku_elf32_identity(const tiku_elf_reader_t *reader, const char *name, uint8_t out[32])
{
    static const uint8_t none[32];
    assert(!strcmp(name, ".tiku.abi"));
    if (reader->size < 36 || reader->read(reader->ctx, 4, out, 32)) return TIKU_ELF_FORMAT;
    return memcmp(out, none, sizeof none) ? TIKU_ELF_OK : TIKU_ELF_IDENTITY;
}

void tiku_elf32_unload(const tiku_elf_target_t *target, tiku_elf_image_t *image)
{
    for (unsigned i = 0; i < IMAGES; ++i) {
        if (image->write_map == &images[i].storage) {
            images[i].used = 0;
            target->release(target->ctx, image->write_map);
            *image = (tiku_elf_image_t){0};
            return;
        }
    }
    assert(!image->write_map);
}

const tiku_app_descriptor_t *surface_app_descriptor(const tiku_elf_image_t *image)
{
    for (unsigned i = 0; i < IMAGES; ++i)
        if (images[i].used && image->write_map == &images[i].storage) return &images[i].descriptor;
    return NULL;
}

tiku_mem_err_t tiku_tier_arena_create_span(tiku_arena_t *arena, tiku_mem_tier_t tier,
        uint8_t span, tiku_mem_arch_size_t bytes, tiku_mem_arch_size_t alignment, uint8_t id)
{
    (void)arena; (void)tier; (void)span; (void)bytes; (void)alignment; (void)id;
    return TIKU_MEM_ERR_FULL;
}

tiku_mem_err_t tiku_arena_destroy(tiku_arena_t *arena)
{
    assert(arena->active);
    arena->active = 0;
    ++releases;
    return TIKU_MEM_OK;
}

void tiku_cpu_dcache_clean(const void *map, unsigned long bytes) { (void)map; (void)bytes; }
void tiku_cpu_icache_invalidate(void) {}

static int resident(const char *id)
{
    return !strcmp(id, "terminal");
}

static size_t put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
    return 4;
}

/** Write a package for manifest ID id whose module names module_id. */
static size_t build(const char *id, const char *module_id, int flags, int with_tile)
{
    char manifest[256];
    int text = snprintf(manifest, sizeof manifest,
                        "version=1\nid=%s\nname=Bench %s\nmodule=bench.so\ncategory=development\n",
                        id, id);
    assert(text > 0 && (size_t)text < sizeof manifest);
    uint8_t module[128];
    size_t elf = 0;
    memcpy(module, "\177ELF", 4);
    elf += 4;
    memset(module + elf, flags & NO_ABI ? 0 : flags & OTHER_ABI ? ABI + 1 : ABI, 32);
    elf += 32;
    memcpy(module + elf, module_id, strlen(module_id) + 1);
    elf += strlen(module_id) + 1;
    module[elf++] = flags & WITH_START ? 'S' : '-';
    size_t at = 0;
    memcpy(package, "TSAPP001", 8);
    at = 8;
    at += put32(package + at, (uint32_t)text);
    at += put32(package + at, (uint32_t)elf);
    memcpy(package + at, manifest, (size_t)text);
    at += (size_t)text;
    memcpy(package + at, module, elf);
    at += elf;
    static const char *const names[] = {"fixture.map", "tile.png"};
    static const char map[] = "https://example.invalid/tile.png\ttile.png\n";
    for (unsigned i = 0; with_tile && i < 2; ++i) {
        size_t length = strlen(names[i]);
        size_t bytes = i ? sizeof tile : sizeof map - 1;
        package[at++] = (uint8_t)length;
        at += put32(package + at, (uint32_t)bytes);
        memcpy(package + at, names[i], length + 1);
        at += length + 1;
        memcpy(package + at, i ? (const void *)tile : map, bytes);
        at += bytes;
    }
    assert(at <= sizeof package);
    return at;
}

/** Stage, send in 1000-byte chunks and commit size bytes of the package buffer as id. */
static int install(const char *id, size_t size, int corrupt_digest)
{
    uint8_t digest[32];
    int rc = surface_catalog_begin(&catalog, id, (uint32_t)size);
    if (rc) return rc;
    for (size_t at = 0; at < size; at += sizeof chunk) {
        size_t n = size - at < sizeof chunk ? size - at : sizeof chunk;
        memcpy(chunk, package + at, n);
        rc = surface_catalog_chunk(&catalog, (uint32_t)at, chunk, n);
        assert(!rc);
    }
    assert(!tiku_kits_crypto_sha256_hash(package, size, digest));
    digest[0] ^= (uint8_t)corrupt_digest;
    return surface_catalog_commit(&catalog, digest);
}

static unsigned listed(void)
{
    tiku_manifest_t m;
    unsigned n = 0;
    while (!surface_catalog_manifest(&catalog, n, &m)) ++n;
    return n;
}

static int staged(void)
{
    size_t length;
    return tiku_tfs_stat(&fs, ".incoming", &length) != TFS_ERR_NOTFOUND;
}

static int live_images(void)
{
    int n = 0;
    for (unsigned i = 0; i < IMAGES; ++i) n += images[i].used;
    return n;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

/** A commit loads the module: a refused module leaves no package behind. */
static void commit_loads_the_module(void)
{
    unsigned generation = catalog.generation;
    struct { const char *module_id; int flags, digest, rc; } refused[] = {
        {"tsb-fixtures", WITH_START | OTHER_ABI, 0, TIKU_ELF_IDENTITY},
        {"other", WITH_START, 0, TFS_ERR_CORRUPT},
        {"tsb-fixtures", 0, 0, TFS_ERR_CORRUPT},
        {"tsb-fixtures", WITH_START, 1, TFS_ERR_CORRUPT},
    };
    for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        unsigned before = loads;
        size_t size = build("tsb-fixtures", refused[i].module_id, refused[i].flags, 1);
        assert(install("tsb-fixtures", size, refused[i].digest) == refused[i].rc);
        assert(loads == before + (refused[i].digest ? 0u : 1u));
        assert(!listed() && !staged() && !live_images() && catalog.generation == generation);
    }
    size_t size = build("tsb-fixtures", "other-id", WITH_START, 1);
    assert(install("other-id", size, 0) == TFS_ERR_CORRUPT);
    assert(!listed() && !staged() && !live_images());
    size = build("tsb-fixtures", "tsb-fixtures", WITH_START, 1);
    unsigned before = loads, released = releases;
    assert(install("tsb-fixtures", size, 0) == TFS_OK);
    assert(loads == before + 1 && releases == released + 1 && !live_images());
    assert(listed() == 1 && !staged() && catalog.generation == generation + 1);
    assert(install("tsb-fixtures", build("tsb-fixtures", "tsb-fixtures", WITH_START | OTHER_ABI, 0), 0) ==
           TIKU_ELF_IDENTITY);
    size_t length;
    assert(!tiku_tfs_stat(&fs, "tsb-fixtures", &length) && length == size);
    puts("PASS a commit loads the module; a refused fingerprint, descriptor, start or digest installs nothing");
}

/** Write the store record expected with files package files and used_slots
 * data slots in use. */
static void store_record(char *out, size_t capacity, unsigned files, size_t used_slots)
{
    snprintf(out, capacity, "schema=1 package_files=%u package_slots=24 free_bytes=%lu store_bytes=%lu\n",
             files, (unsigned long)((fs.nslots - used_slots) * TIKU_TFS_SLOT_BYTES),
             (unsigned long)(fs.nslots * TIKU_TFS_SLOT_BYTES));
}

/** An empty store prints no package and a record with every slot free. */
static void empty_store_is_printed(void)
{
    char text[256] = "x", expect[256];
    assert(surface_catalog_print_packages(&catalog, text, sizeof text) == 0 && !text[0]);
    store_record(expect, sizeof expect, 0, 0);
    assert(surface_catalog_print_store(&catalog, text, sizeof text) == (int)strlen(expect));
    assert(!strcmp(text, expect) && fs.nslots >= STORE_FILES);
    puts("PASS an empty store lists no package and prints every data slot free");
}

/** The expected line for a package file of size bytes from the package buffer. */
static void package_line(char *out, size_t capacity, const char *id, size_t size, const char *identity)
{
    uint8_t digest[32];
    assert(!tiku_kits_crypto_sha256_hash(package, size, digest));
    int n = snprintf(out, capacity, "%s\t%lu\t", id, (unsigned long)size);
    for (unsigned i = 0; i < 8; ++i) n += snprintf(out + n, capacity - (size_t)n, "%02x", digest[i]);
    snprintf(out + n, capacity - (size_t)n, "\t%s\n", identity);
}

/** Each package prints its bytes, its digest and the fingerprint its module
 * carries; the record counts every file that holds a package slot. */
static void packages_are_printed(void)
{
    struct { const char *id; int flags; char line[128]; size_t size; } files[] = {
        {"tsb-fixtures", WITH_START, "", 0},
        {"older", WITH_START | OTHER_ABI, "", 0},
        {"broken", WITH_START | NO_ABI, "", 0},
    };
    const char *identity[] = {"5a5a5a5a5a5a5a5a", "5b5b5b5b5b5b5b5b", "-"};
    for (unsigned i = 0; i < 3; ++i) {
        files[i].size = build(files[i].id, files[i].id, files[i].flags, i == 0);
        package_line(files[i].line, sizeof files[i].line, files[i].id, files[i].size, identity[i]);
        if (i) assert(!tiku_tfs_write(&fs, files[i].id, package, files[i].size));
    }
    assert(!tiku_tfs_write(&fs, "notes", "not a package", 13));
    char text[512] = "", expect[512] = "";
    tiku_manifest_t m;
    for (unsigned i = 0; !surface_catalog_manifest(&catalog, i, &m); ++i)
        for (unsigned j = 0; j < 3; ++j)
            if (!strcmp(m.id, files[j].id)) strcat(expect, files[j].line);
    assert(listed() == 3 && strlen(expect) > 3 * 40);
    assert(surface_catalog_print_packages(&catalog, text, sizeof text) == (int)strlen(expect));
    assert(!strcmp(text, expect));
    assert(surface_catalog_print_packages(&catalog, NULL, 0) == (int)strlen(expect));
    assert(surface_catalog_print_packages(&catalog, text, 20) == (int)strlen(expect) &&
           strlen(text) == 19 && !strncmp(text, expect, 19));
    size_t used = 1;
    for (unsigned i = 0; i < 3; ++i) used += TIKU_TFS_SPAN_FOR(files[i].size);
    store_record(expect, sizeof expect, 4, used);
    assert(surface_catalog_print_store(&catalog, text, sizeof text) == (int)strlen(expect));
    assert(!strcmp(text, expect));
    for (unsigned i = 1; i < 3; ++i) assert(!tiku_tfs_delete(&fs, files[i].id));
    assert(!tiku_tfs_delete(&fs, "notes") && listed() == 1);
    puts("PASS each package prints its bytes, digest and module fingerprint; the record counts its slots");
}

/** An open package's resource is read at any offset from its mapping. */
static void resource_is_read_by_range(void)
{
    uint8_t out[777];
    size_t copied = 1, total = 0;
    assert(surface_catalog_resource_range(&catalog, "tsb-fixtures", "tile.png", 0, out, sizeof out,
                                          &copied, &total) == TFS_ERR_INVAL);
    const tiku_app_descriptor_t *app = surface_catalog_open(&catalog, "tsb-fixtures");
    assert(app && !strcmp(app->id, "tsb-fixtures") && live_images() == 1);
    for (size_t at = 0; at < TILE_BYTES + sizeof out; at += sizeof out) {
        assert(!surface_catalog_resource_range(&catalog, "tsb-fixtures", "tile.png", at, out,
                                               sizeof out, &copied, &total));
        size_t expect = at < TILE_BYTES ? TILE_BYTES - at : 0;
        if (expect > sizeof out) expect = sizeof out;
        assert(total == TILE_BYTES && copied == expect && !memcmp(out, tile + at, copied));
    }
    assert(!surface_catalog_resource_range(&catalog, "tsb-fixtures", "tile.png", SIZE_MAX, out,
                                           sizeof out, &copied, &total) && !copied);
    assert(!surface_catalog_resource_range(&catalog, "tsb-fixtures", "fixture.map", 0, NULL, 0,
                                           &copied, &total) && !copied && total == 42);
    assert(surface_catalog_resource_range(&catalog, "tsb-fixtures", "tile.png", 0, NULL, 1,
                                          &copied, &total) == TFS_ERR_INVAL);
    assert(surface_catalog_resource_range(&catalog, "tsb-fixtures", "missing", 0, out, sizeof out,
                                          &copied, &total) == TFS_ERR_NOTFOUND);
    size_t size = build("tsb-fixtures", "tsb-fixtures", WITH_START, 1);
    assert(surface_catalog_remove(&catalog, "tsb-fixtures") == TFS_ERR_BUSY);
    assert(surface_catalog_begin(&catalog, "tsb-fixtures", (uint32_t)size) == TFS_ERR_BUSY);
    assert(!surface_catalog_open(&catalog, "tsb-fixtures"));
    surface_catalog_close(&catalog, app);
    assert(!live_images());
    assert(surface_catalog_resource_range(&catalog, "tsb-fixtures", "tile.png", 0, out, sizeof out,
                                          &copied, &total) == TFS_ERR_INVAL);
    puts("PASS an open package's resource reads by range across slots; it cannot be replaced or removed");
}

/** The package is listed beside any other, counts against the 24 slots and is removable. */
static void package_is_visible(void)
{
    tiku_manifest_t m;
    assert(!surface_catalog_manifest(&catalog, 0, &m));
    assert(!strcmp(m.id, "tsb-fixtures") && !strcmp(m.category, "development") &&
           !strcmp(m.name, "Bench tsb-fixtures"));
    size_t size = build("terminal", "terminal", WITH_START, 0);
    assert(surface_catalog_begin(&catalog, "terminal", (uint32_t)size) == TFS_ERR_EXISTS);
    char id[16];
    for (unsigned i = 1; i < SURFACE_PACKAGE_SLOTS; ++i) {
        snprintf(id, sizeof id, "app%02u", i);
        assert(install(id, build(id, id, WITH_START, 0), 0) == TFS_OK);
    }
    assert(listed() == SURFACE_PACKAGE_SLOTS);
    size = build("one-more", "one-more", WITH_START, 0);
    assert(surface_catalog_begin(&catalog, "one-more", (uint32_t)size) == TFS_ERR_NOSPACE);
    size = build("tsb-fixtures", "tsb-fixtures", WITH_START, 1);
    assert(install("tsb-fixtures", size, 0) == TFS_OK);
    assert(!surface_catalog_remove(&catalog, "tsb-fixtures"));
    assert(listed() == SURFACE_PACKAGE_SLOTS - 1);
    assert(install("one-more", build("one-more", "one-more", WITH_START, 0), 0) == TFS_OK);
    assert(surface_catalog_remove(&catalog, "tsb-fixtures") == TFS_ERR_NOTFOUND);
    puts("PASS the package is listed, holds one of 24 slots, and is removed when closed");
}

int main(void)
{
    for (size_t i = 0; i < sizeof tile; ++i) tile[i] = (uint8_t)(i * 7u + (i >> 8));
    backend = (tiku_nvm_backend_t){.base = store, .size = sizeof store, .write = write_store};
    assert(tiku_tfs_init(&fs, &backend) == TFS_OK);
    assert(!surface_catalog_bind(&catalog, &fs, resident));
    empty_store_is_printed();
    commit_loads_the_module();
    packages_are_printed();
    resource_is_read_by_range();
    package_is_visible();
    return 0;
}
