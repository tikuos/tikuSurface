/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * lookup.c - A server's address from the kernel's resolver
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "lookup.h"
#include <tikukits/net/ipv4/tiku_kits_net_dns.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

int surface_lookup(surface_lookup_t *q, const char *host, uint8_t ip[4])
{
    tiku_clock_time_t now = tiku_clock_time();

    if (!q->asked) {
        uint8_t server[4];

        if (tiku_kits_net_dns_get_state() == TIKU_KITS_NET_DNS_STATE_SENT) return 0;
        tiku_kits_net_dns_default_server(server);
        if ((server[0] | server[1] | server[2] | server[3]) != 0u)
            (void)tiku_kits_net_dns_set_server(server);
        if (tiku_kits_net_dns_resolve(host) != TIKU_KITS_NET_OK) return -1;
        q->asked = 1u;
        q->polled = now;
    } else if (tiku_kits_net_dns_answered() ||
               (tiku_clock_time_t)(now - q->polled) >= (tiku_clock_time_t)TIKU_CLOCK_SECOND) {
        /* A poll without an answer counts as a try: one a second. */
        q->polled = now;
        (void)tiku_kits_net_dns_poll();
    }
    if (tiku_kits_net_dns_get_state() == TIKU_KITS_NET_DNS_STATE_SENT) return 0;
    q->asked = 0u;
    return tiku_kits_net_dns_get_state() == TIKU_KITS_NET_DNS_STATE_DONE &&
           tiku_kits_net_dns_get_addr(ip) == TIKU_KITS_NET_OK ? 1 : -1;
}

void surface_lookup_abort(surface_lookup_t *q)
{
    if (q->asked) (void)tiku_kits_net_dns_abort();
    q->asked = 0u;
}
