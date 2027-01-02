/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_link.c - The radio's connection on TikuOS
 *
 * A process gives desktop/radio_stream.c the kernel's resolver and a TCP
 * connection of its own. The resolver has one query at a time for all who
 * use it, so this one waits for the others'.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "radio_link.h"
#include "lookup.h"
#include "radio_stream.h"
#include "sync_service.h"
#include <tiku.h>
#include <hal/tiku_cpu.h>
#include <kernel/process/tiku_process.h>
#include <kernel/timers/tiku_clock.h>
#include <kernel/timers/tiku_timer.h>
#include <services/net/tiku_net_mgr.h>
#include <tikukits/net/ipv4/tiku_kits_net_tcp.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/* A received segment wakes the process too: this is the pace of the rest. */
#define TURN_TICKS ((tiku_clock_time_t)(TIKU_CLOCK_SECOND / 20u))

/* A server sends at most one receive buffer per round trip. */
_Static_assert(TIKU_KITS_NET_TCP_RX_BUF_SIZE >= 320000 / 8 / 2,
               "a 320 kbit/s station needs more than the buffer takes in round trips of 0.5 s");

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

TIKU_PROCESS(surface_radio_process, "radio");

static tiku_kits_net_tcp_conn_t *link;
static uint8_t link_event;
static surface_lookup_t question;

/*---------------------------------------------------------------------------*/
/* THE NETWORK UNDER A STREAM                                                */
/*---------------------------------------------------------------------------*/

static int radio_lookup(const char *host, uint8_t ip[4]) { return surface_lookup(&question, host, ip); }

static void received(tiku_kits_net_tcp_conn_t *conn, uint16_t n)
{
    (void)n;
    if (conn == link) tiku_process_poll(&surface_radio_process);
}

static void event(tiku_kits_net_tcp_conn_t *conn, uint8_t what)
{
    if (conn != link) return;
    link_event = what;
    if (what == TIKU_KITS_NET_TCP_EVT_ABORTED) link = NULL;     /* the kernel freed it */
    tiku_process_poll(&surface_radio_process);
}

static void radio_close(void)
{
    tiku_kits_net_tcp_conn_t *old = link;

    link = NULL;
    link_event = 0u;
    if (old) (void)tiku_kits_net_tcp_abort(old);
    surface_lookup_abort(&question);
}

static int radio_connect(const uint8_t ip[4], uint16_t port)
{
    radio_close();
    link = tiku_kits_net_tcp_connect(ip, port, surface_sync_local_port(), received, event);
    return link ? 0 : -1;
}

static int radio_connected(void)
{
    if (!link || link_event == TIKU_KITS_NET_TCP_EVT_CLOSED) return -1;
    return link_event == TIKU_KITS_NET_TCP_EVT_CONNECTED;
}

static int radio_send(const void *bytes, uint16_t n)
{
    if (!link || link_event == TIKU_KITS_NET_TCP_EVT_CLOSED) return -1;
    if (n > link->snd_mss) n = link->snd_mss;
    /* Refused while no segment is free: 0 has it tried again. */
    return tiku_kits_net_tcp_send(link, bytes, n) == TIKU_KITS_NET_OK ? n : 0;
}

static int radio_receive(void *out, uint16_t max)
{
    uint16_t n = link ? tiku_kits_net_tcp_read(link, out, max) : 0u;

    if (n) return n;
    return !link || link_event == TIKU_KITS_NET_TCP_EVT_CLOSED ? -1 : 0;
}

static uint32_t radio_now(void)
{
    return (uint32_t)((uint64_t)tiku_clock_time() * 1000u / TIKU_CLOCK_SECOND);
}

static int radio_online(void)
{
    tiku_net_snapshot_t net;

    tiku_net_mgr_snapshot(&net);
    return net.state == TIKU_NET_STATE_READY;
}

static void radio_wake(void) { tiku_process_poll(&surface_radio_process); }

const surface_radio_net_t surface_radio_net = {
    radio_lookup, radio_connect, radio_connected, radio_send, radio_receive, radio_close,
    radio_now, radio_online, tiku_atomic_enter, tiku_atomic_exit, radio_wake
};

/*---------------------------------------------------------------------------*/
/* THE PROCESS                                                               */
/*---------------------------------------------------------------------------*/

TIKU_PROCESS_THREAD(surface_radio_process, ev, data)
{
    static struct tiku_timer turn;
    static uint8_t ticking;

    TIKU_PROCESS_BEGIN();
    for (;;) {
        TIKU_PROCESS_WAIT_EVENT_UNTIL(ev == TIKU_EVENT_POLL ||
                                      (ev == TIKU_EVENT_TIMER && data == &turn));
        if (ev == TIKU_EVENT_TIMER) ticking = 0u;
        if (surface_radio_step() && !ticking) {
            tiku_timer_set_event(&turn, TURN_TICKS);
            ticking = 1u;
        }
        if (link) surface_sync_tcp_timers();
    }
    TIKU_PROCESS_END();
}

void surface_radio_link_start(void)
{
    static uint8_t started;

    if (started) return;
    started = 1u;
    tiku_process_start(&surface_radio_process, NULL);
}
