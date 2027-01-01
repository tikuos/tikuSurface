/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * config.h - The build of libopus that the desktop decodes with
 *
 * Fixed-point, with its scratch memory on the caller's stack, so that two
 * jobs may decode at once.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_OPUS_CONFIG_H
#define SURFACE_OPUS_CONFIG_H

#define OPUS_BUILD 1
#define FIXED_POINT 1
#define DISABLE_FLOAT_API 1
#define DISABLE_DEBUG_FLOAT 1
#define VAR_ARRAYS 1
#define ENABLE_HARDENING 1
#define HAVE_LRINT 1
#define HAVE_LRINTF 1
#define PACKAGE_VERSION "1.6.1"

#endif
