/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * input.c - Touch provider binding
 *
 * Serializes access to the board touch provider while the desktop is running.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "input.h"
#include "runtime.h"
#include <interfaces/input/tiku_touch.h>
#include <interfaces/bus/tiku_i2c_bus.h>
#include <string.h>
#if defined(TIKU_BOARD_EK_RA8P1)
#include <arch/ra8p1/tiku_touch_ready_arch.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

#define RA8P1_TOUCH_POLL_US 15000U

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint64_t next_touch_poll_us;
#endif

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int surface_os_input_open(unsigned *owned)
{
    if (!owned || *owned || !surface_os_in_owner()) return 0;
    if (!tiku_i2c_get_config()) {
#if defined(TIKU_BOARD_EK_RA8P1)
        const tiku_i2c_config_t config = {TIKU_I2C_SPEED_STANDARD};
#else
        const tiku_i2c_config_t config = {TIKU_I2C_SPEED_FAST};
#endif
        if (tiku_i2c_init(&config)) return 0;
        *owned = 1;
    }
    if (!tiku_touch_probe()) {
#if defined(TIKU_BOARD_EK_RA8P1)
        next_touch_poll_us = 0;
        tiku_touch_ready_arch_open();
#endif
        return 1;
    }
    surface_os_input_close(owned);
    return 0;
}

int surface_os_input_poll(surface_touch_report_t *out)
{
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    tiku_touch_report_t report;
    if (!surface_os_in_owner()) { out->cancel = 1; return SURFACE_OS_INPUT_FAILED; }
#if defined(TIKU_BOARD_EK_RA8P1)
    uint64_t now = surface_os_time();
    if (!tiku_touch_ready_arch_take() && now < next_touch_poll_us) return SURFACE_OS_INPUT_NONE;
    next_touch_poll_us = now + RA8P1_TOUCH_POLL_US;
#else
    if (tiku_i2c_budget_begin(3500)) { out->cancel = 1; return SURFACE_OS_INPUT_FAILED; }
#endif
    int result = tiku_touch_poll(&report);
#if !defined(TIKU_BOARD_EK_RA8P1)
    tiku_i2c_budget_end();
#endif
    if (result) { out->cancel = 1; return SURFACE_OS_INPUT_FAILED; }
    if (!report.fresh && !report.cancel) return SURFACE_OS_INPUT_NONE;
    out->cancel = report.cancel;
    out->count = report.count;
    if (out->count > SURFACE_TOUCH_CONTACTS) { out->cancel = 1; return SURFACE_OS_INPUT_FAILED; }
    for (unsigned i = 0; i < out->count; ++i) {
        out->points[i].x = report.contacts[i].x;
        out->points[i].y = report.contacts[i].y;
        out->points[i].id = report.contacts[i].id;
    }
    return SURFACE_OS_INPUT_REPORT;
}

void surface_os_input_close(unsigned *owned)
{
#if defined(TIKU_BOARD_EK_RA8P1)
    if (surface_os_in_owner()) tiku_touch_ready_arch_close();
#endif
    if (owned && *owned && surface_os_in_owner()) { tiku_i2c_close(); *owned = 0; }
}
