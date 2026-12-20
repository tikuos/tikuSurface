/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_console_capture.c - Console capture tests
 *
 * Drives the kernel shell's line editor over the console wire while the
 * Terminal holds a console capture, through the console service, the
 * capture and the Terminal binding, and prints three answers: whether a
 * byte on the wire still reaches the shell, which commands the capture's
 * capability leaves to the shell, and whether the Terminal's bytes and the
 * wire's share one input line.  The nodes under /surface stand in for the
 * desktop's nodes of the same paths and capabilities; test_ui_vfs.c checks
 * the desktop's own nodes under the same capability.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "terminal.h"
#include "console_io.h"
#include <kernel/process/tiku_process.h>
#include <kernel/vfs/tiku_vfs.h>
#include <kernel/vfs/tiku_vfs_cache.h>
#include <shell/tiku_shell.h>
#include <shell/tiku_shell_io.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

/* The console wire: bytes the host sends and what the board prints. */
static char wire_in[512];
static size_t wire_head, wire_tail;
static char wire_out[8192];
static size_t wire_len;

/* The last value a stand-in node took, and how many writes it took. */
static char value[64];
static unsigned writes;

static _Alignas(16) unsigned char capture[4352];

/*---------------------------------------------------------------------------*/
/* KERNEL AND BOARD SUBSTITUTES                                              */
/*---------------------------------------------------------------------------*/

void tiku_uart_putc(char c)
{
    if (wire_len < sizeof wire_out - 1) wire_out[wire_len++] = c;
}
uint8_t tiku_uart_rx_ready(void) { return wire_tail != wire_head; }
int tiku_uart_getc(void)
{
    return wire_tail != wire_head ? (unsigned char)wire_in[wire_tail++] : -1;
}
volatile uint8_t tiku_crit_held;
tiku_clock_time_t tiku_clock_time(void) { return 0; }
void tiku_atomic_enter(void) {}
void tiku_atomic_exit(void) {}
void tiku_sched_notify(void) {}
void tiku_watchdog_kick(void) {}
int surface_os_in_owner(void) { return 1; }
int tiku_thread_call(int (*fn)(void *), void *arg) { return fn(arg); }
int tiku_vfs_cache_get(const tiku_vfs_node_t *n, char *b, size_t z)
{
    (void)n;
    (void)b;
    (void)z;
    return -1;
}
int tiku_vfs_cache_sample(const tiku_vfs_node_t *n, char *b, size_t z) { return n->read(b, z); }
void tiku_vfs_cache_invalidate(const tiku_vfs_node_t *n) { (void)n; }

/* The authority surface_os_desktop_authority() gives the desktop on the P4X,
 * whose image has a microphone: platform/tikuos/desktop_bindings.c. */
uint8_t tiku_posix_authority(void)
{
    return TIKU_VFS_CAP_SYS | TIKU_VFS_CAP_FS | TIKU_VFS_CAP_HW;
}

/* Releases the capture when the Terminal exits, as platform/tikuos/p4x_services.c does. */
static void owner_exit(const tiku_process_observation_t *event, void *ctx)
{
    (void)ctx;
    if (event->transition == TIKU_PROCESS_EXITING) surface_terminal_exited(event->process);
}

/*---------------------------------------------------------------------------*/
/* STAND-IN NODES                                                            */
/*---------------------------------------------------------------------------*/

static int value_write(const char *buf, size_t len)
{
    if (len >= sizeof value) return TIKU_VFS_EINVAL;
    memcpy(value, buf, len);
    value[len] = '\0';
    ++writes;
    return TIKU_VFS_OK;
}

static int value_read(char *buf, size_t max) { return snprintf(buf, max, "%s\n", value); }

static int list_read(char *buf, size_t max)
{
    return snprintf(buf, max, "7\t1\t0\t0,0,320,200\t0\t0\tTerminal\n");
}

static int window_write(const char *name, const char *buf, size_t len)
{
    if (strcmp(name, "7/close") || len != 1 || buf[0] != '1') return TIKU_VFS_ENOENT;
    return value_write("closed 7", 8);
}

static const tiku_vfs_dynops_t window_children = {.write = window_write};

static const tiku_vfs_node_t window_nodes[] = {
    {.name = "list", .type = TIKU_VFS_FILE, .read = list_read}
};

static const tiku_vfs_node_t surface_nodes[] = {
    {.name = "windows", .type = TIKU_VFS_DIR, .children = window_nodes,
     .child_count = 1, .dyn = &window_children},
    {.name = "control", .type = TIKU_VFS_FILE, .write = value_write,
     .req_cap = TIKU_VFS_CAP_SYS},
    {.name = "net", .type = TIKU_VFS_FILE, .read = value_read, .write = value_write,
     .req_cap = TIKU_VFS_CAP_NET}
};

static const tiku_vfs_node_t top[] = {
    {.name = "surface", .type = TIKU_VFS_DIR, .children = surface_nodes,
     .child_count = sizeof surface_nodes / sizeof surface_nodes[0]}
};

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

/** @brief Let the shell take what waits in the injection queue and on the wire. */
static void run(void)
{
    tiku_process_poll(&tiku_shell_process);
    while (tiku_process_run()) {
    }
}

/** @brief Send @p text on the wire and let the shell take it. */
static void send(const char *text)
{
    size_t n = strlen(text);

    if (wire_tail == wire_head) wire_tail = wire_head = 0;
    assert(wire_head + n <= sizeof wire_in);
    memcpy(wire_in + wire_head, text, n);
    wire_head += n;
    run();
}

/** @brief Send @p text from the Terminal and let the shell take it. */
static void type(int handle, const char *text)
{
    size_t n = strlen(text);

    assert(surface_terminal_write(handle, text, n) == (int)n);
    run();
}

/** @brief What the board printed on the wire since the last call, as text. */
static const char *printed(void)
{
    static char text[sizeof wire_out];

    memcpy(text, wire_out, wire_len);
    text[wire_len] = '\0';
    wire_len = 0;
    return text;
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    const tiku_vfs_node_t root = {.name = "", .type = TIKU_VFS_DIR, .children = top,
                                  .child_count = 1};
    char seen[257];
    unsigned lost;

    tiku_process_init();
    tiku_vfs_init(&root);
    assert(tiku_process_observer_add(owner_exit, NULL));
    tiku_shell_init();
    tiku_process_start(&tiku_shell_process, NULL);
    run();
    assert(strstr(printed(), "tikuOS:/> "));
    send("write /surface/control lift\n");
    assert(!strcmp(value, "lift"));

    /* 1. A byte on the wire reaches the shell while the Terminal holds the
     *    console, and the shell's reply goes to the wire and the Terminal. */
    int handle = surface_terminal_claim(capture);
    assert(handle > 0 && tiku_shell_io_get_backend() != &tiku_shell_io_uart);
    (void)printed();
    send("write /surface/control tap=1,2\n");
    assert(!strcmp(value, "tap=1,2"));
    assert(strstr(printed(), "write /surface/control tap=1,2"));
    int n = surface_terminal_read(handle, seen, sizeof seen - 1, &lost);
    assert(n > 0 && !lost);
    seen[n] = '\0';
    assert(strstr(seen, "write /surface/control tap=1,2"));
    puts("Console capture: 1. a byte on the console wire reaches the shell while the "
         "Terminal holds the console; the reply goes to the wire and the Terminal");

    /* 2. Under the capability the capture keeps, the shell reads the window
     *    list, closes a window and writes the control node; a node that
     *    needs NET is refused. */
    send("read /surface/windows/list\n");
    assert(strstr(printed(), "7\t1\t0\t0,0,320,200\t0\t0\tTerminal"));
    send("write /surface/windows/7/close 1\n");
    assert(!strcmp(value, "closed 7"));
    unsigned before = writes;
    send("write /surface/net on\n");
    assert(writes == before && strstr(printed(), "write: cannot write '/surface/net' (EPERM)"));
    puts("Console capture: 2. with the Terminal open the shell reads /surface/windows/list, "
         "closes a window and writes /surface/control; a write that needs NET gets EPERM");

    /* 3. The Terminal's bytes and the wire's share one input line. */
    send("write /surface/control fing");
    type(handle, "er=3,4\n");
    assert(!strcmp(value, "finger=3,4"));
    type(handle, "x");
    before = writes;
    (void)printed();
    send("write /surface/control lift\n");
    assert(writes == before && strstr(printed(), "Unknown command: xwrite"));

    /* Closing the Terminal sends Ctrl-C through that line: the line being
     *    typed on the wire is dropped. */
    send("write /surface/control up=5,");
    surface_terminal_release(handle);
    run();
    assert(tiku_shell_io_get_backend() == &tiku_shell_io_uart);
    send("6\n");
    const char *out = printed();
    assert(writes == before && strstr(out, "^C") && strstr(out, "Unknown command: 6"));
    puts("Console capture: 3. the Terminal's bytes and the wire's share one input line, and "
         "closing the Terminal drops the line being typed");

    /* With the capture closed, the console's full capability is back. */
    send("write /surface/net on\n");
    assert(!strcmp(value, "on"));
    puts("Console capture: the console's capability returns when the Terminal closes");
    return 0;
}
