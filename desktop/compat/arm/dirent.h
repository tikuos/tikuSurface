/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * dirent.h - declarations for the desktop's directory layer on Arm newlib.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_ARM_DIRENT_H
#define SURFACE_ARM_DIRENT_H
#include <sys/types.h>

typedef struct { unsigned reserved; } DIR;
struct dirent {
    ino_t d_ino;
    unsigned char d_type;
    char d_name[256];
};

#define DT_UNKNOWN 0
#define DT_CHR     2
#define DT_DIR     4
#define DT_REG     8

DIR *opendir(const char *path);
struct dirent *readdir(DIR *dir);
void rewinddir(DIR *dir);
int closedir(DIR *dir);
int scandir(const char *path, struct dirent ***list,
            int (*filter)(const struct dirent *),
            int (*compare)(const struct dirent **, const struct dirent **));
int alphasort(const struct dirent **left, const struct dirent **right);
#endif
