/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_P4X_BT_LOG_H_
#define SURFACE_P4X_BT_LOG_H_
/** @brief Keep Bluetooth diagnostics off the shell and qualification console. */
static inline void surface_bt_log(const char *format, ...) { (void)format; }
#define TIKU_BT_PRINTF surface_bt_log
#endif
