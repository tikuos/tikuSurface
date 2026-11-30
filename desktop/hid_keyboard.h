/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_HID_KEYBOARD_H
#define SURFACE_HID_KEYBOARD_H
#include "tiku_event.h"
/** @brief Translate one USB HID usage to a native desktop event, using a US layout. */
int surface_hid_key(unsigned usage, int down, unsigned physical_mods, int caps,
                    tiku_input_event_t *event);
#endif
