/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * rename.h - Desktop POSIX test symbols
 *
 * Renames the desktop functions so tests can also call the host C library in
 * the same process.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_HOST_RENAME_H
#define SURFACE_HOST_RENAME_H

/*---------------------------------------------------------------------------*/
/* CONSTANTS AND MACROS                                                      */
/*---------------------------------------------------------------------------*/

#define access pxaccess
#define chdir pxchdir
#define chmod pxchmod
#define chown pxchown
#define _close px_close
#define closedir pxclosedir
#define environ pxenviron
#define execlp pxexeclp
#define execvp pxexecvp
#define _exit px_exit
#define fchmod pxfchmod
#define _fcntl px_fcntl
#define fgetxattr pxfgetxattr
#define fremovexattr pxfremovexattr
#define fsetxattr pxfsetxattr
#define _fstat px_fstat
#define fstatvfs pxfstatvfs
#define fsync pxfsync
#define ftruncate pxftruncate
#define getcwd pxgetcwd
#define geteuid pxgeteuid
#define getloadavg pxgetloadavg
#define _getpid px_getpid
#define getxattr pxgetxattr
#define _isatty px_isatty
#define lchown pxlchown
#define _link px_link
#define listxattr pxlistxattr
#define _lseek px_lseek
#define lstat pxlstat
#define mkdir pxmkdir
#define _mkdir px_mkdir
#define mkdtemp pxmkdtemp
#define mkstemp pxmkstemp
#define mkstemps pxmkstemps
#define mount pxmount
#define nanosleep pxnanosleep
#define _open px_open
#define opendir pxopendir
#define pread pxpread
#define pwrite pxpwrite
#define _read px_read
#define readdir pxreaddir
#define readlink pxreadlink
#define realpath pxrealpath
#define removexattr pxremovexattr
#define _rename px_rename
#define rewinddir pxrewinddir
#define rmdir pxrmdir
#define setxattr pxsetxattr
#define _stat px_stat
#define statvfs pxstatvfs
#define symlink pxsymlink
#define sysconf pxsysconf
#define umask pxumask
#define umount pxumount
#define _unlink px_unlink
#define utimensat pxutimensat
#define waitpid pxwaitpid
#define _write px_write
#endif
