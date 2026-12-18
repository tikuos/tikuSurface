/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_posix.h - File operation fixture
 *
 * Declares the TikuOS POSIX file operations supplied by the host test
 * environment.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_HOST_TIKU_POSIX_H
#define SURFACE_HOST_TIKU_POSIX_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int tiku_posix_open(const char *path, int flags);
ssize_t tiku_posix_read(int fd, void *buf, size_t n);
off_t tiku_posix_lseek(int fd, off_t offset, int whence);
int tiku_posix_close(int fd);
int tiku_posix_fcntl(int fd, int cmd);
int tiku_posix_fstat(int fd, struct stat *st);
int tiku_posix_stat(const char *path, struct stat *st);
int tiku_posix_is_open(int fd);
DIR *tiku_posix_opendir(const char *path);
struct dirent *tiku_posix_readdir(DIR *dir);
void tiku_posix_rewinddir(DIR *dir);
int tiku_posix_closedir(DIR *dir);
int tiku_posix_is_dir_stream(const DIR *dir);
uint8_t tiku_posix_authority_set(uint8_t cap);
ssize_t tiku_posix_write(int fd, const void *buf, size_t n);
int tiku_posix_fsync(int fd);
int tiku_posix_rename(const char *from, const char *to);
int tiku_posix_unlink(const char *path);
#endif
