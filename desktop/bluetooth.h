/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * bluetooth.h - Bluetooth input devices
 *
 * Describes peers, pairing state and requests exchanged between Settings and
 * the Bluetooth service.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_BLUETOOTH_H
#define SURFACE_BLUETOOTH_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* TYPES                                                                     */
/*---------------------------------------------------------------------------*/

enum { SURFACE_BT_ROWS = 20 };
enum {
    SURFACE_BT_VIEW,
    SURFACE_BT_SCAN,
    SURFACE_BT_CONNECT,
    SURFACE_BT_FORGET,
    SURFACE_BT_ACCEPT,
    SURFACE_BT_REJECT,
    SURFACE_BT_DISCONNECT
};
typedef struct {
    char name[32];
    uint8_t address[6], type, input;
    int bond, handle;
} surface_bt_peer_t;
typedef struct {
    surface_bt_peer_t peers[SURFACE_BT_ROWS], selected;
    unsigned count, auth, passkey;
    int scanning;
    int op;
    char status[64];
} surface_bt_view_t;
typedef struct {
    uint8_t keys[32];
    int dx, dy, wheel, buttons, connected;
} surface_bt_report_t;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int surface_os_bt_view(void *context);
int surface_os_bt_report(surface_bt_report_t *report);
#endif
