/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_radio_link.c - Tests of the radio's connection
 *
 * Runs the process "radio" with its stream and the kernel's resolver over a
 * made-up UDP and TCP, beside another that needs the resolver.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#define TIKU_KITS_NET_TCP_RX_BUF_SIZE 32768     /* as platform/tikuos/p4x-image.mk has it */
#include "../../platform/tikuos/radio_link.c"
#include <tikukits/net/ipv4/tiku_kits_net_dns.h>
#include <tikukits/net/ipv4/tiku_kits_net_udp.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* THE KERNEL AND THE NETWORK                                                */
/*---------------------------------------------------------------------------*/

static tiku_clock_time_t ticks;
static unsigned polls, locks, unlocked, timers_armed, tcp_timers, queries, refused_segments;
static tiku_net_state_t net_state = TIKU_NET_STATE_READY;
static tiku_kits_net_udp_recv_cb_t reply_to;
static uint8_t query[256];
static uint16_t query_bytes;
static uint8_t resolver[4];     /* where the query went */

static struct {
    tiku_kits_net_tcp_conn_t conn;
    tiku_kits_net_tcp_recv_cb_t received;
    tiku_kits_net_tcp_event_cb_t event;
    unsigned open, opened, aborted;
    uint16_t port, local;
    uint8_t ip[4];
    char sent[1024];
    uint16_t sent_bytes;
    const char *incoming;
    size_t incoming_bytes;
} tcp;

tiku_clock_time_t tiku_clock_time(void) { return ticks; }
unsigned long tiku_clock_seconds(void) { return ticks / TIKU_CLOCK_SECOND; }
/* The decoder's, which makes UTF-8 of a title; there is none here. */
void surface_audio_text(char *out, size_t max, const char *text, size_t n) { snprintf(out, max, "%.*s", (int)n, text); }
void tiku_atomic_enter(void) { assert(!locks); locks = 1; }
void tiku_atomic_exit(void) { assert(locks); locks = 0; }
uint16_t tiku_mpu_unlock_nvm(void) { unlocked++; return 0; }
void tiku_mpu_lock_nvm(uint16_t saved) { (void)saved; unlocked--; }
void tiku_process_start(struct tiku_process *p, tiku_event_data_t data)
{ (void)data; assert(p == &surface_radio_process); PT_INIT(&p->pt); (void)p->thread(&p->pt, TIKU_EVENT_INIT, NULL); }
void tiku_process_poll(struct tiku_process *p) { assert(p == &surface_radio_process); polls++; }
static struct tiku_timer *armed;
void tiku_timer_set_event(struct tiku_timer *t, tiku_clock_time_t after)
{ assert(!armed && after == TURN_TICKS); armed = t; timers_armed++; }
void tiku_net_mgr_snapshot(tiku_net_snapshot_t *out) { memset(out, 0, sizeof *out); out->state = net_state; }
uint16_t surface_sync_local_port(void) { return 50000; }
void surface_sync_tcp_timers(void) { tcp_timers++; }

int8_t tiku_kits_net_udp_bind(uint16_t port, tiku_kits_net_udp_recv_cb_t cb)
{ (void)port; assert(!reply_to); reply_to = cb; return TIKU_KITS_NET_OK; }
int8_t tiku_kits_net_udp_unbind(uint16_t port) { (void)port; reply_to = NULL; return TIKU_KITS_NET_OK; }
int8_t tiku_kits_net_udp_send(const uint8_t *to, uint16_t port, uint16_t from, const uint8_t *bytes, uint16_t n)
{
    (void)from;
    assert(port == 53 && n <= sizeof query);
    memcpy(resolver, to, 4);
    memcpy(query, bytes, n);
    query_bytes = n;
    queries++;
    return TIKU_KITS_NET_OK;
}

tiku_kits_net_tcp_conn_t *tiku_kits_net_tcp_connect(const uint8_t *ip, uint16_t port, uint16_t local,
    tiku_kits_net_tcp_recv_cb_t received_cb, tiku_kits_net_tcp_event_cb_t event_cb)
{
    assert(!tcp.open);
    memcpy(tcp.ip, ip, 4);
    tcp.port = port;
    tcp.local = local;
    tcp.received = received_cb;
    tcp.event = event_cb;
    tcp.open = 1;
    tcp.opened++;
    tcp.sent_bytes = 0;
    tcp.conn.snd_mss = 50;
    return &tcp.conn;
}
int8_t tiku_kits_net_tcp_send(tiku_kits_net_tcp_conn_t *c, const uint8_t *bytes, uint16_t n)
{
    assert(c == &tcp.conn && tcp.open && n <= 50);
    if (refused_segments) { refused_segments--; return TIKU_KITS_NET_ERR_NOLINK; }
    memcpy(tcp.sent + tcp.sent_bytes, bytes, n);
    tcp.sent_bytes = (uint16_t)(tcp.sent_bytes + n);
    tcp.sent[tcp.sent_bytes] = '\0';
    return TIKU_KITS_NET_OK;
}
uint16_t tiku_kits_net_tcp_read(tiku_kits_net_tcp_conn_t *c, uint8_t *out, uint16_t max)
{
    uint16_t n = tcp.incoming_bytes > max ? max : (uint16_t)tcp.incoming_bytes;

    assert(c == &tcp.conn && tcp.open);
    if (n) memcpy(out, tcp.incoming, n);
    tcp.incoming += n;
    tcp.incoming_bytes -= n;
    return n;
}
void tiku_kits_net_tcp_abort(tiku_kits_net_tcp_conn_t *c)
{ assert(c == &tcp.conn && tcp.open); tcp.open = 0; tcp.aborted++; }

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static void deliver(tiku_event_t what, void *data)
{ (void)surface_radio_process.thread(&surface_radio_process.pt, what, data); }

/** @brief Let @p ms pass: the timer's turns, and the polls asked for. */
static void pass(unsigned ms)
{
    static unsigned clock_ms;

    for (unsigned i = 0; i < ms; i += 10) {
        clock_ms += 10;
        ticks += clock_ms * TIKU_CLOCK_SECOND / 1000u - (clock_ms - 10u) * TIKU_CLOCK_SECOND / 1000u;
        if (i % 50 == 0 && armed) {
            struct tiku_timer *t = armed;

            armed = NULL;
            deliver(TIKU_EVENT_TIMER, t);
        }
        if (polls) { polls = 0; deliver(TIKU_EVENT_POLL, NULL); }
        assert(!locks && !unlocked);
    }
}

/** @brief Answer the query that was sent with address 10.0.0.@p last,
 *         good for a minute. */
static void answer(uint8_t last)
{
    static const uint8_t record[12] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4};
    uint8_t packet[300];

    assert(reply_to && query_bytes);
    memcpy(packet, query, query_bytes);
    packet[2] = 0x81;
    packet[3] = 0x80;
    packet[7] = 1;
    memcpy(packet + query_bytes, record, 12);
    memcpy(packet + query_bytes + 12, (uint8_t[4]){10, 0, 0, last}, 4);
    reply_to(resolver, 53, packet, (uint16_t)(query_bytes + 16));
}

static surface_radio_status_t status(uint32_t id)
{ surface_radio_status_t st; surface_radio_status(id, 0, &st); return st; }

static uint32_t start(const char *url)
{
    char why[96] = "";
    uint32_t id = surface_radio_start(url, why, sizeof why);

    assert(id);
    return id;
}

/*---------------------------------------------------------------------------*/
/* TESTS                                                                     */
/*---------------------------------------------------------------------------*/

/** @brief Two that ask share the resolver: one waits, and neither ends nor
 *         takes the other's answer. */
static void test_lookup(void)
{
    surface_lookup_t a = {0}, b = {0};
    uint8_t ip[4] = {0};
    tiku_clock_time_t since;
    int rc;

    assert(surface_lookup(&a, "one.example", ip) == 0 && queries == 1);
    assert(surface_lookup(&b, "two.example", ip) == 0 && queries == 1);
    answer(1);
    ticks += TIKU_CLOCK_SECOND;
    assert(surface_lookup(&b, "two.example", ip) == 0 && !ip[0]);   /* not b's answer */
    surface_lookup_abort(&b);
    assert(surface_lookup(&a, "one.example", ip) == 1 && ip[3] == 1);
    assert(surface_lookup(&b, "two.example", ip) == 0 && queries == 2);
    assert(surface_lookup(&a, "three.example", ip) == 0 && queries == 2);
    surface_lookup_abort(&a);
    ticks++;
    assert(surface_lookup(&b, "two.example", ip) == 0);
    answer(2);                                  /* taken at once, not when the second is over */
    assert(surface_lookup(&b, "two.example", ip) == 1 && ip[3] == 2);
    /* No answer: a poll a second, and then the end. */
    assert(surface_lookup(&a, "three.example", ip) == 0 && queries == 3);
    since = ticks;
    do ticks += 8; while ((rc = surface_lookup(&a, "three.example", ip)) == 0);
    assert(rc == -1 && !a.asked && ticks - since == TIKU_KITS_NET_DNS_MAX_RETRIES * TIKU_CLOCK_SECOND);
    assert(surface_lookup(&a, "", ip) == -1 && !a.asked);
}

/** @brief A station from its name to its sound, and its end. */
static void test_station(void)
{
    static const char sound[] = "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\nabcdef";
    surface_lookup_t other = {0};
    uint8_t ip[4];
    unsigned sent = queries, armed_before;
    uint32_t id;

    assert(!armed && !tcp.opened);              /* nothing to do: no timer */
    assert(surface_lookup(&other, "feed.example", ip) == 0);
    id = start("http://radio.example:8000/live");
    pass(1500);
    assert(queries == sent + 1 && status(id).state == SURFACE_RADIO_LOOKUP);
    answer(7);
    while (surface_lookup(&other, "feed.example", ip) == 0) pass(100);
    pass(100);
    assert(queries == sent + 2);
    answer(8);
    pass(1200);
    assert(tcp.open && tcp.port == 8000 && tcp.ip[3] == 8 && tcp.local == 50000 && !tcp.sent_bytes);
    refused_segments = 1;
    tcp.event(&tcp.conn, TIKU_KITS_NET_TCP_EVT_CONNECTED);
    pass(500);
    assert(strstr(tcp.sent, "GET /live HTTP/1.") == tcp.sent && strstr(tcp.sent, "Host: radio.example") &&
           strstr(tcp.sent, "\r\n\r\n"));
    assert(tcp_timers > 5 && !refused_segments);
    tcp.incoming = sound;
    tcp.incoming_bytes = sizeof sound - 1;
    tcp.received(&tcp.conn, sizeof sound - 1);
    assert(polls);
    pass(100);
    assert(status(id).state == SURFACE_RADIO_ON && status(id).buffered == 6);
    /* The server closes with bytes still to be read, and a new try begins. */
    tcp.incoming = "ghi";
    tcp.incoming_bytes = 3;
    tcp.event(&tcp.conn, TIKU_KITS_NET_TCP_EVT_CLOSED);
    pass(100);
    assert(status(id).state == SURFACE_RADIO_LOST && status(id).buffered == 9 && tcp.aborted == 1);
    pass(2000);
    assert(tcp.opened == 2 && queries == sent + 2);     /* the address is still good */
    /* A connection the kernel gave up is not touched again. */
    tcp.open = 0;
    tcp.event(&tcp.conn, TIKU_KITS_NET_TCP_EVT_ABORTED);
    pass(100);
    assert(status(id).state == SURFACE_RADIO_LOST && tcp.aborted == 1);
    surface_radio_stop(id);
    pass(200);
    armed_before = timers_armed;
    pass(1000);
    assert(!armed && timers_armed == armed_before && !tcp.open);
}

/** @brief Without a network it waits; stopped in a lookup it ends its query. */
static void test_offline(void)
{
    unsigned sent = queries;
    uint32_t id;

    net_state = TIKU_NET_STATE_IDLE;
    id = start("http://late.example/live");
    pass(2000);
    assert(queries == sent && !tcp.open);
    net_state = TIKU_NET_STATE_READY;
    pass(3000);
    assert(queries == sent + 1 && reply_to);
    surface_radio_stop(id);
    pass(200);
    assert(!reply_to && tiku_kits_net_dns_get_state() != TIKU_KITS_NET_DNS_STATE_SENT);
}

/** @brief Clear the stream's statics, as the desktop does with its own when
 *         it first starts, after the kernel's processes. */
__attribute__((no_sanitize("address"))) static void desktop_starts(void)
{
    extern char __start_desktop_statics[], __stop_desktop_statics[];

    assert(__stop_desktop_statics - __start_desktop_statics > 1000);
    for (volatile char *p = __start_desktop_statics; p < __stop_desktop_statics; p++) *p = 0;
}

int main(void)
{
    tiku_kits_net_dns_init();
    assert(tiku_kits_net_dns_set_server((uint8_t[4]){9, 9, 9, 9}) == TIKU_KITS_NET_OK);
    test_lookup();
    surface_radio_link_start();
    surface_radio_link_start();
    desktop_starts();
    test_station();
    test_offline();
    puts("radio link: PASS");
    return 0;
}
