/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_package.c - Application package reader
 *
 * Reads the manifest, native image and assets from an SDK bundle before the
 * module runs.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_package.h"
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static uint32_t word(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/** Resource records are sorted ASCII leaf names followed by their bytes. */
static int resources(const uint8_t *p, size_t left, const char *wanted,
                     const void **bytes, size_t *size)
{
    const char *previous = "";
    while (left) {
        if (left < 6) return -1;
        size_t len = p[0], count = word(p + 1);
        if (!len || len > 63 || len + 6 > left || count > left - len - 6) return -1;
        const char *name = (const char *)p + 5;
        if (name[len] || name[0] == '.' || strcmp(previous, name) >= 0) return -1;
        for (size_t i = 0; i < len; ++i) {
            char c = name[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return -1;
        }
        previous = name;
        if (wanted && !strcmp(wanted, name)) {
            *bytes = p + len + 6;
            *size = count;
            return 0;
        }
        p += len + 6 + count;
        left -= len + 6 + count;
    }
    return wanted ? -1 : 0;
}

static int read_manifest(const void *prefix, size_t prefix_bytes, size_t file_bytes,
                         tiku_manifest_t *out, uint32_t *elf_offset,
                         uint32_t *elf_bytes, uint32_t *heap_bytes)
{
    const uint8_t *p = prefix;
    if (!p || !out || !elf_offset || !elf_bytes || prefix_bytes < 16 || prefix_bytes > file_bytes ||
        file_bytes > UINT32_MAX || memcmp(p, "TSAPP001", 8)) return -1;
    uint32_t manifest = word(p + 8), elf = word(p + 12);
    if (!manifest || manifest > 4096 || manifest > prefix_bytes - 16) return -1;
    uint32_t offset = 16 + manifest;
    if (elf < 4 || elf > file_bytes - offset || prefix_bytes - offset < 4 ||
        memcmp(p + offset, "\177ELF", 4) ||
        tiku_manifest_parse_package((const char *)p + 16, manifest, out, heap_bytes) ||
        out->id[0] == '.') return -1;
    *elf_offset = offset;
    *elf_bytes = elf;
    return 0;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_app_package_manifest(const void *prefix, size_t prefix_bytes, size_t file_bytes,
                                 tiku_manifest_t *out, uint32_t *elf_offset, uint32_t *elf_bytes)
{
    return read_manifest(prefix, prefix_bytes, file_bytes, out, elf_offset, elf_bytes, NULL);
}

int surface_app_package_read(const void *data, size_t size, surface_app_package_t *out)
{
    uint32_t offset, elf;
    if (!out || read_manifest(data, size, size, &out->manifest, &offset, &elf, &out->heap_bytes)) return -1;
    const uint8_t *module = (const uint8_t *)data + offset, *tail = module + elf;
    size_t remaining = size - offset - elf;
    if (resources(tail, remaining, NULL, NULL, NULL)) return -1;
    out->file_bytes = size;
    out->elf = module;
    out->elf_bytes = elf;
    out->resources = tail;
    out->resource_bytes = remaining;
    return 0;
}

int surface_app_package_resource(const surface_app_package_t *p, const char *name,
                                 const void **bytes, size_t *size)
{
    if (!p || !name || !bytes || !size) return -1;
    return resources(p->resources, p->resource_bytes, name, bytes, size);
}
