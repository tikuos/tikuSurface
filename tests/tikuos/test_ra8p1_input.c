/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_ra8p1_input.c - RA8P1 input tests
 *
 * Checks which touch reports the EK-RA8P1 accepts and how it decodes and
 * releases contacts.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "../../platform/tikuos/input.h"
#include <arch/ra8p1/tiku_touch_ready_arch.h>
#include <interfaces/bus/tiku_i2c_bus.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static tiku_i2c_config_t bus;
static unsigned bus_open, irq_open, irq, frame_reads, fail_read;
static uint8_t sensor[33];
static uint64_t now_us;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int surface_os_in_owner(void) { return 1; }
uint64_t surface_os_time(void) { return now_us; }
void tiku_touch_ready_arch_open(void) { irq_open = 1; }
void tiku_touch_ready_arch_close(void) { irq_open = irq = 0; }
int tiku_touch_ready_arch_take(void)
{
    unsigned ready = irq;
    assert(irq_open);
    irq = 0;
    return (int)ready;
}

const tiku_i2c_config_t *tiku_i2c_get_config(void) { return bus_open ? &bus : NULL; }
int tiku_i2c_init(const tiku_i2c_config_t *config)
{
    bus = *config;
    assert(bus.speed == TIKU_I2C_SPEED_STANDARD);
    bus_open = 1;
    return TIKU_I2C_OK;
}
void tiku_i2c_close(void) { bus_open = 0; }
int tiku_i2c_write_read(uint8_t addr, const uint8_t *request, uint16_t request_bytes,
                       uint8_t *out, uint16_t out_bytes)
{
    assert(bus_open && addr == 0x38 && request_bytes == 1);
    if (*request == 0xa8) {
        assert(out_bytes == 1);
        *out = 0x79;
        return TIKU_I2C_OK;
    }
    assert(*request == 0 && out_bytes == sizeof sensor);
    ++frame_reads;
    if (fail_read) return TIKU_I2C_ERR_TIMEOUT;
    memcpy(out, sensor, sizeof sensor);
    return TIKU_I2C_OK;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    unsigned owned = 0;
    surface_touch_report_t report;
    assert(surface_os_input_open(&owned));
    assert(owned && irq_open && bus_open);
    sensor[2] = 2;
    memcpy(sensor + 3, (const uint8_t[]){3, 0x22, 0x92, 0x41, 0, 0, 0x80, 0x48, 0x41, 0x04, 0, 0}, 12);
    now_us += 15000;
    assert(surface_os_input_poll(&report) == SURFACE_OS_INPUT_REPORT && report.count == 2);
    assert(report.points[0].x == 0x322 && report.points[0].y == 0x241 && report.points[0].id == 9);
    assert(report.points[1].x == 0x48 && report.points[1].y == 0x104 && report.points[1].id == 4);
    assert(frame_reads == 1);
    sensor[2] = 0;
    assert(surface_os_input_poll(&report) == SURFACE_OS_INPUT_NONE && frame_reads == 1);
    now_us += 15000;
    assert(surface_os_input_poll(&report) == SURFACE_OS_INPUT_REPORT &&
           report.count == 0 && frame_reads == 2);
    irq = 1;
    sensor[2] = 7;
    assert(surface_os_input_poll(&report) == SURFACE_OS_INPUT_FAILED && report.cancel);
    irq = fail_read = 1;
    assert(surface_os_input_poll(&report) == SURFACE_OS_INPUT_FAILED && report.cancel);
    surface_os_input_close(&owned);
    assert(!owned && !bus_open && !irq_open);
    puts("EK-RA8P1 touch report admission, contact coordinates and release passed");
    return 0;
}
