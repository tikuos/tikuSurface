/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * xattr.h - Extended file attributes
 *
 * Declares the Linux attribute calls provided by desktop/posix.c for Stomme
 * builds with TIKU_STATE_XATTR.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_COMPAT_SYS_XATTR_H
#define SURFACE_COMPAT_SYS_XATTR_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <sys/types.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define XATTR_CREATE  1
#define XATTR_REPLACE 2
ssize_t getxattr(const char *path, const char *name, void *value, size_t size);
int setxattr(const char *path, const char *name, const void *value, size_t size, int flags);
ssize_t listxattr(const char *path, char *list, size_t size);
int removexattr(const char *path, const char *name);
ssize_t fgetxattr(int fd, const char *name, void *value, size_t size);
int fsetxattr(int fd, const char *name, const void *value, size_t size, int flags);
int fremovexattr(int fd, const char *name);
#endif
