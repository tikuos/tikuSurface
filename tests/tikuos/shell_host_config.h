/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * shell_host_config.h - Shell host build configuration
 *
 * Builds the kernel shell's line editor on the host with its read and write
 * commands and no others, over the console UART fixture.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_SHELL_HOST_CONFIG_H
#define SURFACE_SHELL_HOST_CONFIG_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "console_uart_fixture.h"

/*---------------------------------------------------------------------------*/
/* BANNER                                                                    */
/*---------------------------------------------------------------------------*/

#define TIKU_VERSION          "host"
#define TIKU_TAGLINE          "host"
#define TIKU_DEVICE_NAME      "host"
#define TIKU_DEVICE_RAM_SIZE  0
#define TIKU_DEVICE_FRAM_SIZE 0
#define TIKU_DEVICE_NVM_LABEL "NVM"

/*---------------------------------------------------------------------------*/
/* COMMANDS                                                                  */
/*---------------------------------------------------------------------------*/

/* Each command the shell builds by default, except read and write. */
#define TIKU_SHELL_ALIASES_ENABLE 0
#define TIKU_SHELL_CMD_ADC        0
#define TIKU_SHELL_CMD_ALIAS      0
#define TIKU_SHELL_CMD_CALC       0
#define TIKU_SHELL_CMD_CAT        0
#define TIKU_SHELL_CMD_CD         0
#define TIKU_SHELL_CMD_CHANGED    0
#define TIKU_SHELL_CMD_CLEAR      0
#define TIKU_SHELL_CMD_CONSOLE    0
#define TIKU_SHELL_CMD_DB         0
#define TIKU_SHELL_CMD_DF         0
#define TIKU_SHELL_CMD_ECHO       0
#define TIKU_SHELL_CMD_FREE       0
#define TIKU_SHELL_CMD_FREQ       0
#define TIKU_SHELL_CMD_FS         0
#define TIKU_SHELL_CMD_GPIO       0
#define TIKU_SHELL_CMD_HELP       0
#define TIKU_SHELL_CMD_HISTORY    0
#define TIKU_SHELL_CMD_HTIMER     0
#define TIKU_SHELL_CMD_INFO       0
#define TIKU_SHELL_CMD_IRQ        0
#define TIKU_SHELL_CMD_JOBS       0
#define TIKU_SHELL_CMD_KILL       0
#define TIKU_SHELL_CMD_LAYOUT     0
#define TIKU_SHELL_CMD_LS         0
#define TIKU_SHELL_CMD_NAME       0
#define TIKU_SHELL_CMD_POWER      0
#define TIKU_SHELL_CMD_PS         0
#define TIKU_SHELL_CMD_QUEUE      0
#define TIKU_SHELL_CMD_REBOOT     0
#define TIKU_SHELL_CMD_RESUME     0
#define TIKU_SHELL_CMD_RULES      0
#define TIKU_SHELL_CMD_SLEEP      0
#define TIKU_SHELL_CMD_START      0
#define TIKU_SHELL_CMD_TIMER      0
#define TIKU_SHELL_CMD_TOGGLE     0
#define TIKU_SHELL_CMD_TREE       0
#define TIKU_SHELL_CMD_TRNG       0
#define TIKU_SHELL_CMD_WAKE       0
#define TIKU_SHELL_CMD_WATCH      0

#endif /* SURFACE_SHELL_HOST_CONFIG_H */
