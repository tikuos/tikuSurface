/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_terminal_io.c - Terminal wakeup tests
 *
 * Checks prompt redisplay and polling wakeups in the shell bindings for boards
 * other than the P4X.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "terminal.h"
#include "console_io.h"
#include <kernel/process/tiku_process.h>
#include <shell/tiku_shell.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

extern struct tiku_process terminal_process;
struct tiku_process tiku_shell_process;

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static void *opened_storage;
static unsigned char opened_cap;
static unsigned opens, closes, writes, interrupts, redisplays, shell_polls;
static char written[64];
static size_t written_len;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_thread_call(int (*fn)(void *), void *arg)
{
    return fn(arg);
}

uint8_t tiku_posix_authority(void)
{
    return 0x05u;
}

void surface_os_console_init(void *storage)
{
    assert(storage != NULL);
}

int surface_os_console_open_cap(void *storage, unsigned char cap)
{
    if (opened_storage) return 0;
    opened_storage = storage;
    opened_cap = cap;
    opens++;
    return 1;
}

int surface_os_console_close(void *storage)
{
    assert(storage == opened_storage);
    opened_storage = NULL;
    closes++;
    return 1;
}

int surface_os_console_write(void *storage, const void *bytes, size_t len)
{
    assert(storage == opened_storage);
    assert(written_len + len <= sizeof written);
    memcpy(written + written_len, bytes, len);
    written_len += len;
    writes++;
    return (int)len;
}

int surface_os_console_read(void *storage, void *bytes, size_t len, unsigned *lost)
{
    (void)bytes;
    (void)len;
    assert(storage == opened_storage && lost != NULL);
    *lost = 0;
    return 0;
}

int surface_os_console_interrupt(void *storage)
{
    assert(storage == opened_storage);
    interrupts++;
    return 1;
}

void tiku_process_start(struct tiku_process *p, tiku_event_data_t data)
{
    (void)data;
    p->is_running = 1;
}

int8_t tiku_process_register(const char *name, struct tiku_process *p)
{
    (void)name;
    (void)p;
    return 0;
}

uint8_t tiku_process_is_running(struct tiku_process *p)
{
    return p->is_running;
}

void tiku_process_exit(struct tiku_process *p)
{
    p->is_running = 0;
    surface_terminal_exited(p);
}

void tiku_process_poll(struct tiku_process *p)
{
    assert(p == &tiku_shell_process);
    shell_polls++;
}

void tiku_shell_redisplay(void)
{
    assert(opened_storage != NULL);
    redisplays++;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    static _Alignas(16) unsigned char storage[SURFACE_CONSOLE_BRIDGE_BYTES];
    int handle = surface_terminal_claim(storage);

    assert(handle == 1);
    assert(opens == 1 && opened_cap == 0x05u);
    assert(redisplays == 1);
    assert(surface_terminal_write(handle, "ls\r", 3) == 3);
    assert(writes == 1 && written_len == 3 && !memcmp(written, "ls\r", 3));
    assert(shell_polls == 1);
    assert(surface_terminal_interrupt(handle) == 1);
    assert(interrupts == 1 && shell_polls == 2);
    surface_terminal_release(handle);
    assert(closes == 1 && opened_storage == NULL);
    assert(surface_terminal_claim(storage) == 2);
    assert(redisplays == 2);
    surface_terminal_release(2);
    assert(closes == 2);
    puts("Terminal IO: shell prompt redisplay, input/interrupt poll wake and release passed");
    return 0;
}
