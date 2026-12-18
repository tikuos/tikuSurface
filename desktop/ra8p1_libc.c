/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ra8p1_libc.c - RA8P1 C library support
 *
 * Supplies the desktop's POSIX routines that Arm newlib omits on this target.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#if defined(TIKU_BOARD_EK_RA8P1)
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <reent.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int _rename(const char *from, const char *to);

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int _rename_r(struct _reent *state, const char *from, const char *to)
{
    int result = _rename(from, to);
    if (result < 0) state->_errno = errno;
    return result;
}

int usleep(useconds_t us)
{
    const struct timespec wait = {us / 1000000U, (long)(us % 1000000U) * 1000L};
    return nanosleep(&wait, NULL);
}

int alphasort(const struct dirent **left, const struct dirent **right)
{
    return strcoll((*left)->d_name, (*right)->d_name);
}

int scandir(const char *path, struct dirent ***out,
    int (*filter)(const struct dirent *),
    int (*compare)(const struct dirent **, const struct dirent **))
{
    DIR *dir = opendir(path);
    if (!dir) return -1;
    struct dirent **entries = NULL;
    size_t count = 0, capacity = 0;
    int error = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            error = errno;
            break;
        }
        if (filter && !filter(entry)) continue;
        if (count == capacity) {
            if (capacity > INT_MAX / 2 || capacity > SIZE_MAX / (2 * sizeof *entries)) {
                error = ENOMEM;
                break;
            }
            capacity = capacity ? 2 * capacity : 8;
            struct dirent **grown = realloc(entries, capacity * sizeof *entries);
            if (!grown) {
                error = ENOMEM;
                break;
            }
            entries = grown;
        }
        struct dirent *copy = malloc(sizeof *copy);
        if (!copy) {
            error = ENOMEM;
            break;
        }
        *copy = *entry;
        entries[count++] = copy;
    }
    if (closedir(dir) < 0 && !error) error = errno;
    if (error) {
        while (count) free(entries[--count]);
        free(entries);
        errno = error;
        return -1;
    }
    if (compare) {
        for (size_t i = 1; i < count; ++i) {
            struct dirent *entry = entries[i];
            const struct dirent *right = entry;
            size_t j = i;
            while (j > 0) {
                const struct dirent *left = entries[j - 1];
                if (compare(&left, &right) <= 0) break;
                entries[j] = entries[j - 1];
                --j;
            }
            entries[j] = entry;
        }
    }
    *out = entries;
    return (int)count;
}
#endif
