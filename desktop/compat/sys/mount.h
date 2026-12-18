/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * mount.h - Volume mount interface
 *
 * Declares the mount operations referenced by the desktop volume kit on
 * TikuOS.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_COMPAT_SYS_MOUNT_H
#define SURFACE_COMPAT_SYS_MOUNT_H
int mount(const char *source, const char *target, const char *type,
          unsigned long flags, const void *data);
int umount(const char *target);
#endif
