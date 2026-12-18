/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * statvfs.h - Volume capacity for Arm newlib
 *
 * Describes the file system statistics returned to desktop clients for a
 * mounted volume.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_ARM_STATVFS_H
#define SURFACE_ARM_STATVFS_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <sys/types.h>

struct statvfs {
    unsigned long f_bsize, f_frsize;
    fsblkcnt_t f_blocks, f_bfree, f_bavail;
    fsfilcnt_t f_files, f_ffree, f_favail;
    unsigned long f_fsid, f_flag, f_namemax;
};

#define ST_RDONLY 1
#define ST_NOSUID 2

int statvfs(const char *path, struct statvfs *info);
int fstatvfs(int fd, struct statvfs *info);
#endif
