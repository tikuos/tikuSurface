/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_app_vfs.h - Application VFS access
 *
 * Declares the kernel file and directory operations available to installed
 * applications.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TIKU_APP_VFS_H
#define TIKU_APP_VFS_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <dirent.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Open kernel VFS path @p path with POSIX @p flags. */
int tiku_posix_open(const char *path, int flags);
/** @brief Read up to @p n bytes from kernel VFS descriptor @p fd. */
ssize_t tiku_posix_read(int fd, void *buf, size_t n);
/** @brief Write @p n bytes to writable kernel VFS descriptor @p fd. */
ssize_t tiku_posix_write(int fd, const void *buf, size_t n);
/** @brief Close kernel VFS descriptor @p fd. */
int tiku_posix_close(int fd);
/** @brief Stat kernel VFS path @p path into @p st. */
int tiku_posix_stat(const char *path, struct stat *st);
/** @brief Open a kernel VFS directory stream for @p path. */
DIR *tiku_posix_opendir(const char *path);
/** @brief Read the next child entry from kernel VFS directory @p dir. */
struct dirent *tiku_posix_readdir(DIR *dir);
/** @brief Close kernel VFS directory stream @p dir. */
int tiku_posix_closedir(DIR *dir);
#endif
