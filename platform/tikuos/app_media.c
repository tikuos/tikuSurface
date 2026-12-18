/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * app_media.c - Package media access
 *
 * Reads a pinned version of a package and checks the expected version before
 * publishing a change.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_media.h"
#include <errno.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define PREFIX "apps/"
#define STAGE PREFIX ".incoming"

/*---------------------------------------------------------------------------*/
/* PRIVATE FUNCTIONS                                                         */
/*---------------------------------------------------------------------------*/

static int fail(int error)
{
    errno = error;
    return -1;
}

static const char *package_id(const tiku_posix_media_entry_t *entry)
{
    if (!entry || !entry->id || entry->directory || !memchr(entry->name, 0, sizeof entry->name) ||
        strncmp(entry->name, PREFIX, sizeof PREFIX - 1)) return NULL;
    const char *id = entry->name + sizeof PREFIX - 1;
    return *id && *id != '.' && !strchr(id, '/') ? id : NULL;
}

static uint64_t open_version(const tiku_posix_media_t *volume, const tiku_posix_media_entry_t *entry)
{
    tiku_posix_media_entry_t current = *entry;
    uint64_t reader = tiku_posix_media_open(volume, &current);
    if (reader && (current.id != entry->id || current.size != entry->size)) {
        (void)tiku_posix_media_close(volume, reader);
        errno = ESTALE;
        return 0;
    }
    return reader;
}

/*---------------------------------------------------------------------------*/
/* PUBLIC FUNCTIONS                                                          */
/*---------------------------------------------------------------------------*/

int surface_app_media_scan_begin(surface_app_media_scan_t *scan)
{
    return scan ? tiku_posix_media_opendir(&scan->directory, "apps") : fail(EINVAL);
}

int surface_app_media_next(const tiku_posix_media_t *volume, surface_app_media_scan_t *scan,
                           tiku_posix_media_entry_t *entry, tiku_manifest_t *manifest)
{
    if (!volume || !scan || !entry || !manifest) return fail(EINVAL);
    int rc;
    while ((rc = tiku_posix_media_readdir(volume, &scan->directory, entry)) == 1) {
        const char *id = package_id(entry);
        if (!id || entry->size < 20 || entry->size > UINT32_MAX) continue;
        size_t take = entry->size < sizeof scan->prefix ? (size_t)entry->size : sizeof scan->prefix;
        uint64_t reader = open_version(volume, entry);
        if (!reader) return -1;
        ssize_t n = tiku_posix_media_pread(volume, reader, scan->prefix, take, 0);
        int error = n == (ssize_t)take ? 0 : (n < 0 ? errno : EIO);
        if (tiku_posix_media_close(volume, reader) && !error) error = errno;
        if (error) return fail(error);
        uint32_t offset, size;
        if (!surface_app_package_manifest(scan->prefix, take, (size_t)entry->size, manifest, &offset, &size) &&
            !strcmp(id, manifest->id)) return 1;
    }
    return rc;
}

int surface_app_media_remove(const tiku_posix_media_t *volume, const tiku_posix_media_entry_t *entry)
{
    if (!volume || !package_id(entry)) return fail(EINVAL);
    return tiku_posix_media_unlink(volume, entry->name, entry->id);
}

int surface_app_media_read(const tiku_posix_media_t *volume, const tiku_posix_media_entry_t *entry,
                           void *buffer, size_t capacity, surface_app_package_t *out)
{
    const char *id = package_id(entry);
    if (!volume || !id || !buffer || !out) return fail(EINVAL);
    if (entry->size > capacity || entry->size > UINT32_MAX) return fail(EFBIG);
    uint64_t reader = open_version(volume, entry);
    if (!reader) return -1;
    int error = 0;
    for (size_t offset = 0; !error && offset < entry->size;) {
        size_t take = (size_t)entry->size - offset;
        if (take > TIKU_POSIX_MEDIA_CHUNK) take = TIKU_POSIX_MEDIA_CHUNK;
        ssize_t n = tiku_posix_media_pread(volume, reader, (uint8_t *)buffer + offset, take, offset);
        if (n != (ssize_t)take) error = n < 0 ? errno : EIO;
        offset += take;
    }
    if (tiku_posix_media_close(volume, reader) && !error) error = errno;
    if (error) return fail(error);
    surface_app_package_t package;
    if (surface_app_package_read(buffer, (size_t)entry->size, &package) ||
        strcmp(id, package.manifest.id)) return fail(EINVAL);
    *out = package;
    return 0;
}

int surface_app_media_recover(const tiku_posix_media_t *volume)
{
    tiku_posix_media_entry_t entry;
    if (tiku_posix_media_stat(volume, STAGE, &entry)) return errno == ENOENT ? 0 : -1;
    if (entry.directory) return fail(EISDIR);
    return tiku_posix_media_discard(volume, STAGE, entry.id);
}

int surface_app_media_publish(const tiku_posix_media_t *volume, const char *id, uint64_t expected,
                              const void *bytes, size_t length,
                              int (*validate)(void *context, const surface_app_package_t *package),
                              void *context)
{
    surface_app_package_t package;
    if (!volume || !id || !validate || surface_app_package_read(bytes, length, &package) ||
        strcmp(id, package.manifest.id)) return fail(EINVAL);
    char path[TIKU_POSIX_MEDIA_NAME] = PREFIX;
    if (strlen(id) >= sizeof path - (sizeof PREFIX - 1)) return fail(ENAMETOOLONG);
    if (validate(context, &package)) return fail(ENOEXEC);
    strcpy(path + sizeof PREFIX - 1, id);
    uint64_t staging = 0;
    for (size_t at = 0; at < length;) {
        size_t take = length - at;
        if (take > TIKU_POSIX_MEDIA_CHUNK) take = TIKU_POSIX_MEDIA_CHUNK;
        if (tiku_posix_media_flush(volume, STAGE, &staging, (const uint8_t *)bytes + at, take,
                                   take == length - at)) goto failed;
        at += take;
    }
    if (!tiku_posix_media_rename(volume, STAGE, staging, path, &expected)) return 0;
failed:
    if (staging) {
        int error = errno;
        (void)tiku_posix_media_discard(volume, STAGE, staging);
        errno = error;
    }
    return -1;
}
