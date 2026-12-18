/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * local_session.c - Local window sessions
 *
 * Delivers complete kernel messages to the Stomme window session for a local
 * program.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "local_programs.h"
#if TIKU_SHELL_PACKAGE_PROCESSES
#include "app_session.h"
#endif
#include "terminal.h"
#include "bridge_os.h"
#include "tiku_remote.h"
#include <string.h>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static surface_program_buffers_t buffers;
static tiku_remote_session_t *program;
static unsigned resetting, restart_requested;

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

void surface_program_reconnect(void)
{
    __atomic_store_n(&restart_requested, 1, __ATOMIC_RELEASE);
    surface_os_desktop_wake();
}

static int reply(void *ctx, uint32_t type, const void *data, uint32_t n)
{
    return surface_program_send((int)(uintptr_t)ctx, type, data, n) == 0;
}

static void attach_program(tiku_remote_listener_t *listener)
{
    uint32_t invite[] = {TIKU_REMOTE_VERSION, 0x80000000u | TIKU_FEAT_COMMAND_STREAM};
    int generation = surface_program_attach(&buffers);
    if (generation < 0) return;
    void *token = (void *)(uintptr_t)generation;
    program = tiku_remote_attach(listener, reply, token);
    if (!program || !reply(token, TIKU_RMSG_WELCOME, invite, sizeof invite)) {
        surface_program_detach(generation);
        if (program) tiku_remote_detach(program);
        program = NULL;
    }
}

static void detach_program(void)
{
    if (program) {
        surface_program_detach((int)(uintptr_t)program->packet_ctx);
        tiku_remote_detach(program);
        program = NULL;
    }
}

int tiku_remote_listen(tiku_remote_listener_t *listener)
{
    memset(listener, 0, sizeof *listener);
    listener->fd = -1;
#if TIKU_SHELL_PACKAGE_PROCESSES
    surface_app_sessions_bind(listener);
#endif
    surface_terminal_bind(listener);
    attach_program(listener);
    return 0;
}

void tiku_remote_shutdown(tiku_remote_listener_t *listener)
{
    (void)listener;
#if TIKU_SHELL_PACKAGE_PROCESSES
    surface_app_sessions_bind(NULL);
#endif
    surface_terminal_bind(NULL);
    surface_terminal_stop();
    detach_program();
    resetting = 0;
}

int tiku_remote_wait(tiku_remote_listener_t *listener, int timeout_us)
{
    (void)listener;
    if (!program) return 0;
    if (timeout_us > 0)
        surface_os_desktop_wait(surface_program_ready, NULL, (uint64_t)timeout_us);
    return surface_program_ready(NULL);
}

int tiku_remote_poll(tiku_remote_listener_t *listener)
{
    unsigned char packet[SURFACE_PROGRAM_MTU];
    tiku_remote_session_t *s = program;
    int changed = surface_terminal_poll();
#if TIKU_SHELL_PACKAGE_PROCESSES
    changed |= surface_app_sessions_poll();
#endif
    if (resetting) {
        detach_program();
        resetting = 0;
        attach_program(listener);
        return 1;
    }
    if (__atomic_exchange_n(&restart_requested, 0, __ATOMIC_ACQ_REL)) {
        for (int i = 0; s && i < TIKU_REMOTE_WINDOWS; i++) {
            if (!s->win[i].opened) continue;
            uint32_t close[] = {TIKU_RMSG_CLOSE, 4, s->win[i].win_id};
            (void)tiku_remote_receive(s, (unsigned char *)close, sizeof close);
        }
        resetting = 1;
        return 1;
    }
    if (!s) return changed;
    int generation = (int)(uintptr_t)s->packet_ctx;
    for (unsigned i = 0; s->used && i < SURFACE_PROGRAM_SLOTS && surface_program_ready(NULL); i++) {
        int n = surface_program_read(generation, packet, sizeof packet);
        if (n <= 0) break;
        int r = tiku_remote_receive(s, packet, (size_t)n);
        if (r < 0) {
            detach_program();
            return 1;
        }
        changed |= r;
    }
    return changed;
}
