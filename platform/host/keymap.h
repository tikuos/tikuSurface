/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * keymap.h - Host key translation
 *
 * Declares the mapping between X11 key symbols and the logical keys accepted
 * by the shell.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_HOST_KEYMAP_H
#define SURFACE_HOST_KEYMAP_H
/** @brief Map an X11 symbol and logical modifiers; zero denotes an unsupported key. */
unsigned surface_host_key(unsigned long symbol,unsigned modifiers);
#endif
