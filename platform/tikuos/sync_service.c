/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * sync_service.c - Widget data updates
 *
 * Advances HTTPS requests in the background for Weather, Stocks and Dengue.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "sync_service.h"
#include "tiku_app_http.h"
#if SURFACE_FIXTURE_SOURCE
#include "fixture_source.h"
#endif

#if defined(SURFACE_NET_PREFS) && SURFACE_NET_PREFS && \
    defined(TIKU_NET_MGR_ENABLE) && TIKU_NET_MGR_ENABLE && \
    defined(TIKU_KITS_NET_HTTP_ENABLE) && TIKU_KITS_NET_HTTP_ENABLE && \
    defined(TIKU_KITS_NET_HTTP_CERT_ENABLE) && TIKU_KITS_NET_HTTP_CERT_ENABLE && \
    defined(TIKU_THREADS_ENABLE) && TIKU_THREADS_ENABLE

#include "browser_http.h"
#include "data_sources.h"
#include "sync_roots.h"
#include "timezone.h"
#include "wifi_store.h"
#include <tiku.h>
#include <hal/tiku_cpu.h>
#include <interfaces/wireless/tiku_wireless.h>
#include <kernel/cpu/tiku_rtc.h>
#include <kernel/process/tiku_process.h>
#include <kernel/threads/tiku_thread.h>
#include <kernel/timers/tiku_clock.h>
#include <kernel/timers/tiku_timer.h>
#include <kernel/vfs/tiku_vfs.h>
#include <services/net/tiku_net_mgr.h>
#include <services/net/tiku_net_ntp.h>
#include <tikukits/crypto/hmac/tiku_kits_crypto_hmac.h>
#include <tikukits/net/http/tiku_kits_net_http.h>
#include <tikukits/net/ipv4/tiku_kits_net_dns.h>
#include <tikukits/net/ipv4/tiku_kits_net_tcp.h>
#include TIKU_VFS_TRNG_HEADER
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/*
 * The kernel core schedules time synchronization, DNS and socket I/O.
 * A static mailbox carries work to the thread that checks certificates
 * and handles TLS and HTTP framing.
 */

#define SYNC_POLL_IDLE_TICKS   ((tiku_clock_time_t)TIKU_CLOCK_SECOND)
#define SYNC_POLL_BUSY_TICKS   ((tiku_clock_time_t)(TIKU_CLOCK_SECOND / 20u))
#define SYNC_TCP_PERIOD_TICKS  ((tiku_clock_time_t)(TIKU_CLOCK_SECOND / 8u))
#define SYNC_STOCK_GAP_TICKS   ((tiku_clock_time_t)(TIKU_CLOCK_SECOND / 10u))
#define SYNC_REQ_TIMEOUT_TICKS ((tiku_clock_time_t)(20u * TIKU_CLOCK_SECOND))
#define SYNC_NTP_RETRY_SEC     30u
#define SYNC_NTP_GRACE_SEC     15u
#define SYNC_STOCK_JOBS_MAX    9u
#define SYNC_MB_BUF_SIZE       1024u
#define SYNC_REQ_BUF_SIZE      2560u
#define SYNC_WORKER_STACK_SIZE 16384u
/* OpenStreetMap's tile server and Nominatim may refuse a request whose
 * User-Agent does not name the application. */
#define SYNC_USER_AGENT        "TikuSurface/0.06 (+https://tiku-os.org)"
#define SYNC_FEED_BROWSER      ((int)SURFACE_SYNC_FEED_COUNT)
#define SYNC_FEED_APP_HTTP     ((int)SURFACE_SYNC_FEED_COUNT + 1)
#define APP_HTTP_PATH_MAX      2240u
#define APP_HTTP_RING_MASK     (SURFACE_BROWSER_BODY_MAX - 1u)

/*---------------------------------------------------------------------------*/
/* PRIVATE TYPES                                                             */
/*---------------------------------------------------------------------------*/

typedef struct {
    char query[16];
    char label[12];
    uint8_t is_index;
} stock_job_t;

typedef enum {
    NET_IDLE = 0,
    NET_DNS,
    NET_TCP_CONNECT,
    NET_TLS_RUN,
    NET_HTTP_PLAIN,
    NET_ABORTING,
    NET_COOLDOWN
} sync_net_state_t;

typedef enum {
    TLS_IDLE = 0,
    TLS_RUNNING,
    TLS_DONE
} sync_tls_state_t;

typedef enum {
    MB_IDLE = 0,
    MB_SEND,
    MB_RECV,
    MB_RECONNECT,
    MB_RECONNECT_WAIT,
    MB_DONE
} sync_mb_op_t;

typedef enum {
    SINK_BUF = 0,
#if !SURFACE_EXTERNAL_WIDGETS
    SINK_DENGUE_GEO,
    SINK_DENGUE_NEA,
#endif
    SINK_BROWSER,
    SINK_APP_HTTP
} sync_sink_mode_t;

#if !SURFACE_EXTERNAL_WIDGETS
typedef enum {
    DENGUE_STEP_NOMINATIM = 0,
    DENGUE_STEP_POLL,
    DENGUE_STEP_GEOJSON,
    DENGUE_STEP_NEA,
    DENGUE_STEP_DONE
} dengue_step_t;
#endif

TIKU_PROCESS(surface_sync_process, "surface_sync");
TIKU_THREAD(sync_tls_worker, SYNC_WORKER_STACK_SIZE);

/*---------------------------------------------------------------------------*/
/* STATIC PSRAM-PLACED STATE (ZERO HEAP, MINIMAL SRAM)                       */
/*---------------------------------------------------------------------------*/

static uint8_t                     sync_rx_buf[SURFACE_SYNC_BODY_MAX];
static tiku_kits_net_http_parser_t sync_parser;
static surface_sync_fetch_ticket_t sync_ticket;
static surface_weather_snapshot_t  sync_weather_snap;
static surface_stocks_snapshot_t   sync_stocks_snap;
#if !SURFACE_EXTERNAL_WIDGETS
static surface_dengue_snapshot_t   sync_dengue_snap;
static surface_dengue_geo_stream_t sync_geo_stream;
static surface_dengue_nea_stream_t sync_nea_stream;
#endif
static surface_sync_config_t       sync_cfg_snap;

static stock_job_t sync_stock_jobs[SYNC_STOCK_JOBS_MAX];
static unsigned    sync_stock_count;
static unsigned    sync_stock_idx;
static unsigned    sync_stock_ok;
static volatile uint8_t sync_sink_mode;
#if !SURFACE_EXTERNAL_WIDGETS
static dengue_step_t dengue_step;
static uint8_t     dengue_got_geo;
static uint8_t     dengue_got_nea;
static char        dengue_s3_host[64];
static char        dengue_s3_path[2176];
static char        dengue_last_err[48];
static char        dengue_geo_postal[8];
static int32_t     dengue_geo_lat_e5;
static int32_t     dengue_geo_lon_e5;
static char        dengue_geo_area[32];
#endif
static int         sync_active_feed = -1;

static uint32_t    sync_ready_since_s;
static uint32_t    sync_last_ntp_try_s;
static uint32_t    sync_ready_link_gen;
static uint32_t    sync_news_link_gen;
static uint32_t    sync_ntp_attempted_gen;

extern int surface_ui_write_news_reload(const char *buf, size_t len)
    __attribute__((weak));
static uint32_t    sync_ntp_synced_gen;
static uint8_t     sync_ntp_in_flight;
static uint8_t     wifi_auto_state; /* 0=pending, 1=activating, 2=done */
static uint32_t    wifi_auto_deadline_s;

/* CPU0 network state machine */
static sync_net_state_t          net_state = NET_IDLE;
static uint8_t                   net_ip[4];
static tiku_kits_net_tcp_conn_t *sync_tcp;
static uint8_t                   sync_tcp_evt;
static uint16_t                  next_local_port = TIKU_KITS_NET_HTTP_LOCAL_PORT;
static tiku_clock_time_t         net_deadline;
static tiku_clock_time_t         dns_last_poll;
static tiku_clock_time_t         tcp_last_periodic;
static tiku_clock_time_t         cooldown_until;
static uint8_t                   net_abort_is_cancel;
static char                      net_abort_err[48];
static uint8_t                   sync_worker_started;

/* Job descriptor read by worker only while tls_state == TLS_RUNNING */
static char                      job_host[64];
static uint16_t                  job_port = 443u;
static uint8_t                   job_use_tls = 1u;
static uint16_t                  plain_tx_off;
static uint8_t                   job_req_buf[SYNC_REQ_BUF_SIZE];
static uint16_t                  job_req_len;
static tiku_kits_net_http_tls_t  job_tls;

/* Interactive TikuBrowser fetch state (static PSRAM, zero SRAM/heap).
 * browser_rx_buf is a ring: a browser response's body passes through it to
 * the reader of surface_sync_browser_read(), and an application request's
 * body to tiku_app_http_read().  One request writes it at a time. */
static uint8_t                   browser_rx_buf[SURFACE_BROWSER_BODY_MAX];
static surface_browser_http_t    browser_http;
static struct {
    uint32_t                       next_id;
    uint32_t                       active_id;
    uint32_t                       pending_id;
    uint32_t                       status_id;
    uint8_t                        hops;
    uint8_t                        cancel_req;
    uint8_t                        body_unread;   /**< a finished response has bytes in the ring */
    tiku_clock_time_t              done_tick;
    uint32_t                       ring_id;       /**< request whose body the ring holds, or 0 */
    uint32_t                       ring_head;
    uint32_t                       ring_tail;
    uint32_t                       last_progress_bytes;
    surface_browser_url_t          pending_url;
    surface_browser_url_t          cur_url;
    surface_browser_fetch_status_t status;
} browser_req;

/* Loadable application HTTP/HTTPS fetch and streaming state (reuses browser_rx_buf). */
static tiku_waitq_t                sync_stream_wq;
static struct {
    uint32_t                       next_id;
    uint32_t                       active_id;
    uint32_t                       pending_id;
    uint32_t                       status_id;
    uint8_t                        hops;
    uint8_t                        cancel_req;
    uint8_t                        pending_tls;
    uint8_t                        pending_stream;
    uint16_t                       pending_port;
    char                           pending_host[64];
    char                           pending_path[APP_HTTP_PATH_MAX];
    uint8_t                        cur_tls;
    uint8_t                        cur_stream;
    uint16_t                       cur_port;
    char                           cur_host[64];
#if SURFACE_FIXTURE_SOURCE
    uint8_t                        no_ring;   /**< the request of status_id has no body in the ring */
#endif
    uint32_t                       ring_head;
    uint32_t                       ring_tail;
    uint32_t                       last_progress_bytes;
    tiku_app_http_status_t         status;
} app_http_req;

/* Cross-core mailbox synchronized under tiku_atomic_enter()/exit() */
static tiku_waitq_t              sync_job_wq;
static tiku_waitq_t              sync_io_wq;
static volatile sync_tls_state_t tls_state = TLS_IDLE;
static volatile int8_t           tls_rc;
static volatile sync_mb_op_t     mb_op = MB_IDLE;
static volatile uint8_t          mb_abort;
static volatile int              mb_res;
static uint8_t                   mb_tx_buf[SYNC_MB_BUF_SIZE];
static uint16_t                  mb_tx_len;
static uint16_t                  mb_tx_off;
static uint8_t                   mb_rx_buf[SYNC_MB_BUF_SIZE];
static uint16_t                  mb_rx_want;

/*---------------------------------------------------------------------------*/
/* HMAC-DRBG SEEDED FROM HARDWARE TRNG BEFORE EACH HANDSHAKE                 */
/*---------------------------------------------------------------------------*/

static uint8_t  drbg_K[32];
static uint8_t  drbg_V[32];
static uint8_t  drbg_ready;
static uint32_t drbg_ctr;

static void drbg_hmac(const uint8_t *key, const uint8_t *data,
                      uint16_t dlen, uint8_t out[32])
{
    uint8_t tmp[32];
    (void)tiku_kits_crypto_hmac_sha256(key, 32u, data, dlen, tmp);
    memcpy(out, tmp, 32u);
}

static void drbg_update(const uint8_t *pd, uint16_t pd_len)
{
    uint8_t buf[32u + 1u + 48u];
    memcpy(buf, drbg_V, 32u);
    buf[32] = 0x00u;
    if (pd_len > 0u) memcpy(buf + 33u, pd, pd_len);
    drbg_hmac(drbg_K, buf, (uint16_t)(33u + pd_len), drbg_K);
    drbg_hmac(drbg_K, drbg_V, 32u, drbg_V);
    if (pd_len > 0u) {
        memcpy(buf, drbg_V, 32u);
        buf[32] = 0x01u;
        memcpy(buf + 33u, pd, pd_len);
        drbg_hmac(drbg_K, buf, (uint16_t)(33u + pd_len), drbg_K);
        drbg_hmac(drbg_K, drbg_V, 32u, drbg_V);
    }
}

/* Called on CPU0 before waking sync_tls_worker so TRNG runs on the kernel core. */
static void sync_rng_prepare(void)
{
    uint8_t seed[48];
    if (!drbg_ready) {
        memset(drbg_K, 0x00, sizeof drbg_K);
        memset(drbg_V, 0x01, sizeof drbg_V);
        drbg_ready = 1u;
        drbg_ctr = 4096u;
    }
    if (drbg_ctr < 4096u) return;
    if (tiku_trng_arch_read_bytes(seed, sizeof seed) != TIKU_TRNG_OK) {
        uint32_t t = (uint32_t)tiku_clock_time();
        for (size_t i = 0; i < sizeof seed; i++) {
            seed[i] ^= (uint8_t)(t >> ((i & 3u) * 8u));
        }
    }
    drbg_update(seed, (uint16_t)sizeof seed);
    memset(seed, 0, sizeof seed);
    drbg_ctr = 0u;
}

/* Called on the TLS worker thread during handshake and record encryption. */
static void sync_rng_fill(uint8_t *out, size_t len)
{
    size_t off = 0u;
    while (off < len) {
        size_t take = len - off;
        drbg_hmac(drbg_K, drbg_V, 32u, drbg_V);
        if (take > 32u) take = 32u;
        memcpy(out + off, drbg_V, take);
        off += take;
    }
    drbg_update(NULL, 0u);
    drbg_ctr++;
}

/*---------------------------------------------------------------------------*/
/* WORKER-SIDE MAILBOX TRANSPORT (RUNS ON CPU1 WORKER THREAD)                */
/*---------------------------------------------------------------------------*/

static int worker_tls_send(void *ctx, const uint8_t *buf, size_t len)
{
    size_t sent = 0u;
    (void)ctx;

    while (sent < len) {
        uint16_t chunk = (uint16_t)((len - sent) > SYNC_MB_BUF_SIZE
                                        ? SYNC_MB_BUF_SIZE
                                        : (len - sent));
        int r;

        memcpy(mb_tx_buf, buf + sent, chunk);
        tiku_atomic_enter();
        if (mb_abort) {
            tiku_atomic_exit();
            return -1;
        }
        mb_tx_len = chunk;
        mb_tx_off = 0u;
        mb_res = 0;
        mb_op = MB_SEND;
        tiku_atomic_exit();

        tiku_process_poll(&surface_sync_process);

        tiku_atomic_enter();
        while (mb_op != MB_DONE && !mb_abort) {
            (void)tiku_thread_wait(&sync_io_wq, 0u);
        }
        r = mb_abort ? -1 : mb_res;
        mb_op = MB_IDLE;
        tiku_atomic_exit();

        if (r <= 0) return -1;
        sent += (size_t)r;
    }
    return (int)len;
}

static int worker_tls_recv(void *ctx, uint8_t *buf, size_t len)
{
    uint16_t want = (uint16_t)(len > SYNC_MB_BUF_SIZE ? SYNC_MB_BUF_SIZE : len);
    int r;
    (void)ctx;

    if (want == 0u) return 0;

    tiku_atomic_enter();
    if (mb_abort) {
        tiku_atomic_exit();
        return -1;
    }
    mb_rx_want = want;
    mb_res = 0;
    mb_op = MB_RECV;
    tiku_atomic_exit();

    tiku_process_poll(&surface_sync_process);

    tiku_atomic_enter();
    while (mb_op != MB_DONE && !mb_abort) {
        (void)tiku_thread_wait(&sync_io_wq, 0u);
    }
    r = mb_abort ? -1 : mb_res;
    tiku_atomic_exit();

    if (r > 0) {
        memcpy(buf, mb_rx_buf, (size_t)r);
    }

    tiku_atomic_enter();
    mb_op = MB_IDLE;
    tiku_atomic_exit();
    return r;
}

static void *worker_tls_reconnect(void *rc_ctx, void *old_ctx)
{
    int r;
    (void)rc_ctx;
    (void)old_ctx;

    tiku_atomic_enter();
    if (mb_abort) {
        tiku_atomic_exit();
        return NULL;
    }
    mb_res = 0;
    mb_op = MB_RECONNECT;
    tiku_atomic_exit();

    tiku_process_poll(&surface_sync_process);

    tiku_atomic_enter();
    while (mb_op != MB_DONE && !mb_abort) {
        (void)tiku_thread_wait(&sync_io_wq, 0u);
    }
    r = mb_abort ? -1 : mb_res;
    mb_op = MB_IDLE;
    tiku_atomic_exit();

    return (r > 0) ? (void *)1 : NULL;
}

static int app_http_ring_push(void *ctx, const uint8_t *data, size_t len)
{
    int blocking = (ctx != NULL);
    size_t off = 0u;

    while (off < len) {
        uint32_t head, tail, free_sp;

        tiku_atomic_enter();
        while (1) {
            if (mb_abort || app_http_req.cancel_req) {
                tiku_atomic_exit();
                return 0;
            }
            head = app_http_req.ring_head;
            tail = app_http_req.ring_tail;
            if (!app_http_req.cur_stream) {
                free_sp = (head < SURFACE_BROWSER_BODY_MAX)
                              ? (SURFACE_BROWSER_BODY_MAX - head)
                              : 0u;
                if (free_sp == 0u) {
                    if (app_http_req.status_id == app_http_req.active_id) {
                        app_http_req.status.truncated = 1u;
                    }
                    tiku_atomic_exit();
                    return 0;
                }
                break;
            }
            free_sp = SURFACE_BROWSER_BODY_MAX - (head - tail);
            if (free_sp > 0u) break;
            if (!blocking) {
                tiku_atomic_exit();
                return 0;
            }
            (void)tiku_thread_wait(&sync_stream_wq, 0u);
        }
        tiku_atomic_exit();

        size_t take = len - off;
        if (take > (size_t)free_sp) take = (size_t)free_sp;
        uint32_t pos = head & APP_HTTP_RING_MASK;
        size_t first = (size_t)(SURFACE_BROWSER_BODY_MAX - pos);
        if (first > take) first = take;
        memcpy(browser_rx_buf + pos, data + off, first);
        if (take > first) {
            memcpy(browser_rx_buf, data + off + first, take - first);
        }
        off += take;

        tiku_atomic_enter();
        app_http_req.ring_head = head + (uint32_t)take;
        if (app_http_req.status_id == app_http_req.active_id) {
            app_http_req.status.body_len += (uint32_t)take;
            app_http_req.status.avail_bytes =
                app_http_req.ring_head - app_http_req.ring_tail;
            if (app_http_req.status.state == TIKU_APP_HTTP_TLS) {
                app_http_req.status.state = TIKU_APP_HTTP_READING;
            }
        }
        tiku_atomic_exit();
    }
    return 1;
}

/**
 * @brief Body sink of a browser response: append @p len bytes to the ring.
 *
 * The first bytes publish the response's status code, content type and
 * address, which the reader needs before it takes the body.  With a
 * non-NULL @p ctx (the TLS worker) a full ring is waited on; with NULL
 * (the plain HTTP path, which reads no more than the ring has room for)
 * the bytes that do not fit end the response.
 *
 * @return 1 to continue, 0 when the request was cancelled or aborted
 */
static int browser_ring_push(void *ctx, const uint8_t *data, size_t len)
{
    int blocking = (ctx != NULL);
    size_t off = 0u;

    while (off < len) {
        uint32_t head, tail, free_sp;

        tiku_atomic_enter();
        while (1) {
            if (mb_abort || browser_req.cancel_req ||
                browser_req.ring_id != browser_req.active_id) {
                tiku_atomic_exit();
                return 0;
            }
            head = browser_req.ring_head;
            tail = browser_req.ring_tail;
            free_sp = SURFACE_BROWSER_BODY_MAX - (head - tail);
            if (free_sp > 0u) break;
            if (!blocking) {
                tiku_atomic_exit();
                return 0;
            }
            (void)tiku_thread_wait(&sync_stream_wq, 0u);
        }
        tiku_atomic_exit();

        size_t take = len - off;
        if (take > (size_t)free_sp) take = (size_t)free_sp;
        uint32_t pos = head & APP_HTTP_RING_MASK;
        size_t first = (size_t)(SURFACE_BROWSER_BODY_MAX - pos);
        if (first > take) first = take;
        memcpy(browser_rx_buf + pos, data + off, first);
        if (take > first) {
            memcpy(browser_rx_buf, data + off + first, take - first);
        }
        off += take;

        tiku_atomic_enter();
        browser_req.ring_head = head + (uint32_t)take;
        if (browser_req.status_id == browser_req.active_id) {
            if (browser_req.status.body_len == 0u) {
                browser_req.status.status_code = browser_http.status_code;
                (void)surface_browser_url_format(
                    &browser_req.cur_url, browser_req.status.final_url,
                    sizeof browser_req.status.final_url);
                snprintf(browser_req.status.content_type,
                         sizeof browser_req.status.content_type, "%s",
                         browser_http.content_type);
            }
            browser_req.status.body_len += (uint32_t)take;
            browser_req.status.state = SURFACE_BROWSER_FETCH_READING;
        }
        tiku_atomic_exit();
    }
    return 1;
}

static uint8_t worker_tls_sink(void *ctx, const uint8_t *data, uint16_t len)
{
    uint8_t mode = sync_sink_mode;
    (void)ctx;
    if (mb_abort) return 0u;
#if !SURFACE_EXTERNAL_WIDGETS
    if (mode == SINK_DENGUE_GEO || mode == SINK_DENGUE_NEA) {
        uint16_t off = 0u;
        while (off < len) {
            uint16_t chunk = (uint16_t)(len - off);
            if (chunk > 1024u) chunk = 1024u;
            tiku_kits_net_http_parser_feed(&sync_parser, data + off, chunk);
            off = (uint16_t)(off + chunk);
            if (sync_parser.body_len > 0u) {
                uint16_t blen = sync_parser.body_len;
                sync_parser.body_len = 0u;
                if (mode == SINK_DENGUE_GEO) {
                    surface_dengue_geo_feed(&sync_geo_stream, sync_rx_buf, blen);
                } else if (!surface_dengue_nea_feed(&sync_nea_stream,
                                                    sync_rx_buf, blen)) {
                    return 0u;
                }
            }
        }
        return 1u;
    }
#endif
    if (mode == SINK_BROWSER) {
        int cont = surface_browser_http_feed(&browser_http, data, len);
        tiku_atomic_enter();
        if (browser_req.status_id == browser_req.active_id &&
            browser_req.status.state == SURFACE_BROWSER_FETCH_TLS) {
            browser_req.status.state = SURFACE_BROWSER_FETCH_READING;
        }
        tiku_atomic_exit();
        return cont ? 1u : 0u;
    }
    if (mode == SINK_APP_HTTP) {
        int cont = surface_browser_http_feed(&browser_http, data, len);
        tiku_atomic_enter();
        if (app_http_req.status_id == app_http_req.active_id &&
            app_http_req.status.state == TIKU_APP_HTTP_TLS) {
            app_http_req.status.state = TIKU_APP_HTTP_READING;
        }
        tiku_atomic_exit();
        return cont ? 1u : 0u;
    }
    tiku_kits_net_http_parser_feed(&sync_parser, data, len);
    return (sync_parser.body_len < sync_parser.body_max) ? 1u : 0u;
}

static void sync_tls_worker_entry(void *arg)
{
    (void)arg;
    for (;;) {
        tiku_kits_crypto_tls13_io_t io;
        int8_t rc;

        tiku_atomic_enter();
        while (tls_state != TLS_RUNNING) {
            (void)tiku_thread_wait(&sync_job_wq, 0u);
        }
        tiku_atomic_exit();

        memset(&io, 0, sizeof io);
        io.send = worker_tls_send;
        io.recv = worker_tls_recv;
        io.ctx = (void *)1;

        rc = tiku_kits_net_http_cert_exchange(
            &io, worker_tls_reconnect, NULL,
            &job_tls, job_host,
            job_req_buf, job_req_len,
            NULL, 0u,
            worker_tls_sink, NULL);

        tiku_atomic_enter();
        tls_rc = rc;
        mb_op = MB_IDLE;
        tls_state = TLS_DONE;
        tiku_atomic_exit();

        tiku_process_poll(&surface_sync_process);
    }
}

/*---------------------------------------------------------------------------*/
/* CPU0 TCP CALLBACKS AND HELPERS                                            */
/*---------------------------------------------------------------------------*/

static uint32_t mono_sec(void)
{
    return (uint32_t)(tiku_clock_time() / (tiku_clock_time_t)TIKU_CLOCK_SECOND);
}

static int deadline_expired(tiku_clock_time_t now, tiku_clock_time_t dl)
{
    return !TIKU_CLOCK_LT(now, dl);
}

static uint16_t alloc_local_port(void)
{
    uint16_t p = next_local_port++;
    if (next_local_port < 49152u || next_local_port > 65000u) {
        next_local_port = TIKU_KITS_NET_HTTP_LOCAL_PORT;
    }
    return p;
}

static void sync_tcp_recv_cb(tiku_kits_net_tcp_conn_t *conn, uint16_t avail)
{
    (void)avail;
    if (conn == sync_tcp) {
        tiku_process_poll(&surface_sync_process);
    }
}

static void sync_tcp_evt_cb(tiku_kits_net_tcp_conn_t *conn, uint8_t evt)
{
    if (conn != sync_tcp) return;
    sync_tcp_evt = evt;
    if (evt == TIKU_KITS_NET_TCP_EVT_ABORTED) {
        sync_tcp = NULL;
    }
    tiku_process_poll(&surface_sync_process);
}

static void close_sync_tcp(void)
{
    tiku_kits_net_tcp_conn_t *c = sync_tcp;
    sync_tcp = NULL;
    sync_tcp_evt = 0u;
    if (c != NULL) {
        tiku_kits_net_tcp_abort(c);
    }
}

static void finish_mb(int result)
{
    tiku_atomic_enter();
    mb_res = result;
    mb_op = MB_DONE;
    tiku_atomic_exit();
    tiku_thread_wake_one(&sync_io_wq);
}

static void append_token(char *dst, size_t cap, const char *tok)
{
    size_t cur = strlen(dst);
    size_t add = strlen(tok);
    size_t sep = cur > 0u ? 1u : 0u;
    if (cur + sep + add >= cap) return;
    if (sep) dst[cur++] = ' ';
    memcpy(dst + cur, tok, add + 1u);
}

static void build_stock_jobs(const char *symbols)
{
    static const struct { const char *q; const char *lbl; } idxs[3] = {
        { "^GSPC", "SPX" },
        { "^IXIC", "NDX" },
        { "^STI",  "STI" }
    };
    const char *p = symbols ? symbols : "";

    sync_stock_count = 0u;
    sync_stock_idx = 0u;
    sync_stock_ok = 0u;
    memset(&sync_stocks_snap, 0, sizeof sync_stocks_snap);
    snprintf(sync_stocks_snap.title, sizeof sync_stocks_snap.title, "Markets");
    snprintf(sync_stocks_snap.status, sizeof sync_stocks_snap.status, "Live");

    for (unsigned i = 0; i < 3u && sync_stock_count < SYNC_STOCK_JOBS_MAX; i++) {
        snprintf(sync_stock_jobs[sync_stock_count].query,
                 sizeof sync_stock_jobs[0].query, "%s", idxs[i].q);
        snprintf(sync_stock_jobs[sync_stock_count].label,
                 sizeof sync_stock_jobs[0].label, "%s", idxs[i].lbl);
        sync_stock_jobs[sync_stock_count].is_index = 1u;
        sync_stock_count++;
    }
    while (*p != '\0' && sync_stock_count < SYNC_STOCK_JOBS_MAX) {
        char tok[16];
        size_t n = 0u;
        while (*p == ' ' || *p == ',') p++;
        while (*p != '\0' && *p != ' ' && *p != ',' && n + 1u < sizeof tok) {
            tok[n++] = *p++;
        }
        tok[n] = '\0';
        if (n == 0u) break;
        snprintf(sync_stock_jobs[sync_stock_count].query,
                 sizeof sync_stock_jobs[0].query, "%s", tok);
        snprintf(sync_stock_jobs[sync_stock_count].label,
                 sizeof sync_stock_jobs[0].label, "%s", tok);
        sync_stock_jobs[sync_stock_count].is_index = 0u;
        sync_stock_count++;
    }
}

static int ensure_worker_started(void)
{
    if (sync_worker_started) return 1;
    if (tiku_thread_start(&sync_tls_worker, sync_tls_worker_entry, NULL) != 0) {
        return 0;
    }
    sync_worker_started = 1u;
    return 1;
}

static int begin_tcp_connect(void)
{
    close_sync_tcp();
    sync_tcp = tiku_kits_net_tcp_connect(net_ip, job_port, alloc_local_port(),
                                         sync_tcp_recv_cb, sync_tcp_evt_cb);
    if (sync_tcp == NULL) {
        return 0;
    }
    tcp_last_periodic = tiku_clock_time();
    net_state = NET_TCP_CONNECT;
    return 1;
}

static int start_net_request_ex(const char *host, uint16_t port,
                                uint8_t use_tls, const char *path,
                                const char *user_agent, const char *accept,
                                char *err_out, size_t err_cap)
{
    uint8_t dns_srv[4];
    int n;
    int8_t drc;
    uint16_t def_port = use_tls ? 443u : 80u;
    const char *proto = (sync_sink_mode == SINK_BROWSER ||
                         sync_sink_mode == SINK_APP_HTTP) ? "HTTP/1.1"
                                                          : "HTTP/1.0";
    const char *enc_hdr = (sync_sink_mode == SINK_BROWSER ||
                           sync_sink_mode == SINK_APP_HTTP)
                              ? "Accept-Encoding: identity\r\n"
                              : "";

    if (use_tls && !ensure_worker_started()) {
        snprintf(err_out, err_cap, "tls worker unavailable");
        return 0;
    }
    if (strlen(host) >= sizeof job_host) {
        snprintf(err_out, err_cap, "host too long");
        return 0;
    }
    if (port != 0u && port != def_port) {
        n = snprintf((char *)job_req_buf, sizeof job_req_buf,
                     "GET %s %s\r\n"
                     "Host: %s:%u\r\n"
                     "User-Agent: %s\r\n"
                     "Accept: %s\r\n"
                     "%s"
                     "Connection: close\r\n\r\n",
                     path, proto, host, (unsigned)port,
                     user_agent, accept, enc_hdr);
    } else {
        n = snprintf((char *)job_req_buf, sizeof job_req_buf,
                     "GET %s %s\r\n"
                     "Host: %s\r\n"
                     "User-Agent: %s\r\n"
                     "Accept: %s\r\n"
                     "%s"
                     "Connection: close\r\n\r\n",
                     path, proto, host, user_agent, accept, enc_hdr);
    }
    if (n <= 0 || (size_t)n >= sizeof job_req_buf) {
        snprintf(err_out, err_cap, "request too long");
        return 0;
    }
    snprintf(job_host, sizeof job_host, "%s", host);
    job_port = port ? port : def_port;
    job_use_tls = use_tls;
    job_req_len = (uint16_t)n;
    plain_tx_off = 0u;

    net_deadline = (tiku_clock_time_t)(tiku_clock_time() + SYNC_REQ_TIMEOUT_TICKS);

    if (surface_browser_parse_ipv4(job_host, net_ip)) {
        if (!begin_tcp_connect()) {
            snprintf(err_out, err_cap, "tcp connect failed");
            return 0;
        }
        return 1;
    }

    if (tiku_kits_net_dns_get_state() == TIKU_KITS_NET_DNS_STATE_SENT) {
        snprintf(err_out, err_cap, "dns busy");
        return 0;
    }
    tiku_kits_net_dns_default_server(dns_srv);
    if ((dns_srv[0] | dns_srv[1] | dns_srv[2] | dns_srv[3]) != 0u) {
        (void)tiku_kits_net_dns_set_server(dns_srv);
    }
    drc = tiku_kits_net_dns_resolve(job_host);
    if (drc != TIKU_KITS_NET_OK) {
        snprintf(err_out, err_cap, "dns start failed");
        return 0;
    }

    dns_last_poll = tiku_clock_time();

    if (tiku_kits_net_dns_get_state() == TIKU_KITS_NET_DNS_STATE_DONE) {
        tiku_kits_net_dns_get_addr(net_ip);
        if (!begin_tcp_connect()) {
            snprintf(err_out, err_cap, "tcp connect failed");
            return 0;
        }
        return 1;
    }

    net_state = NET_DNS;
    return 1;
}

static int start_net_request(const char *host, const char *path,
                             char *err_out, size_t err_cap)
{
#if !SURFACE_EXTERNAL_WIDGETS
    const char *accept = sync_sink_mode == SINK_DENGUE_NEA
                             ? "text/html,*/*"
                             : "application/json,*/*";
#else
    const char *accept = "application/json,*/*";
#endif
    return start_net_request_ex(host, 443u, 1u, path, SYNC_USER_AGENT,
                                accept, err_out, err_cap);
}

static void browser_set_state(surface_browser_fetch_state_t st)
{
    tiku_atomic_enter();
    if (browser_req.active_id != 0u &&
        browser_req.status_id == browser_req.active_id) {
        browser_req.status.state = st;
    }
    tiku_atomic_exit();
}

static void browser_fail_active(const char *err)
{
    tiku_atomic_enter();
    if (browser_req.active_id != 0u &&
        browser_req.status_id == browser_req.active_id) {
        browser_req.status.state = SURFACE_BROWSER_FETCH_ERROR;
        browser_req.status.body = NULL;
        browser_req.status.body_len = 0u;
        snprintf(browser_req.status.error, sizeof browser_req.status.error,
                 "%s", (err && err[0]) ? err : "Fetch failed");
    }
    browser_req.active_id = 0u;
    browser_req.cancel_req = 0u;
    tiku_atomic_exit();
    sync_sink_mode = SINK_BUF;
    sync_active_feed = -1;
    net_state = NET_IDLE;
}

static int start_browser_hop(char *err_out, size_t err_cap)
{
    uint8_t use_tls = (browser_req.cur_url.scheme == SURFACE_BROWSER_SCHEME_HTTPS)
                          ? 1u : 0u;
    uint16_t port = browser_req.cur_url.port
                        ? browser_req.cur_url.port
                        : (use_tls ? 443u : 80u);
    const char *path = browser_req.cur_url.path[0]
                           ? browser_req.cur_url.path : "/";

    sync_sink_mode = SINK_BROWSER;
    surface_browser_http_init(&browser_http, NULL, 0u);
    surface_browser_http_set_sink(&browser_http, browser_ring_push,
                                  use_tls ? (void *)1 : NULL);

    tiku_atomic_enter();
    if (browser_req.status_id == browser_req.active_id) {
        browser_req.status.is_tls = use_tls;
        browser_req.status.state = SURFACE_BROWSER_FETCH_DNS;
        (void)surface_browser_url_format(&browser_req.cur_url,
                                         browser_req.status.final_url,
                                         sizeof browser_req.status.final_url);
    }
    tiku_atomic_exit();

    if (!start_net_request_ex(browser_req.cur_url.host, port, use_tls, path,
                              "TikuBrowser/0.06",
                              "text/html,text/plain;q=0.9,*/*;q=0.5",
                              err_out, err_cap)) {
        sync_sink_mode = SINK_BUF;
        return 0;
    }
    if (net_state == NET_TCP_CONNECT) {
        browser_set_state(SURFACE_BROWSER_FETCH_CONNECT);
    }
    return 1;
}

static int app_http_parse_url(const char *url, char *host, size_t host_cap,
                              uint16_t *port_out, uint8_t *tls_out,
                              char *path, size_t path_cap)
{
    const char *p, *host_end, *colon, *frag;
    size_t rem, host_len, path_rem;
    uint16_t port;
    uint8_t tls;

    if (url == NULL || host == NULL || path == NULL ||
        host_cap < 2u || path_cap < 2u) {
        return 0;
    }
    while (*url == ' ' || *url == '\t') url++;
    if (strncmp(url, "https://", 8u) == 0) {
        tls = 1u;
        port = 443u;
        p = url + 8;
    } else if (strncmp(url, "http://", 7u) == 0) {
        tls = 0u;
        port = 80u;
        p = url + 7;
    } else {
        return 0;
    }
    rem = strlen(p);
    while (rem > 0u && (p[rem - 1u] == ' ' || p[rem - 1u] == '\t' ||
                        p[rem - 1u] == '\r' || p[rem - 1u] == '\n')) {
        rem--;
    }
    if (rem == 0u) return 0;
    frag = memchr(p, '#', rem);
    if (frag != NULL) rem = (size_t)(frag - p);
    host_end = p + rem;
    for (const char *s = p; s < p + rem; s++) {
        if (*s == '/' || *s == '?') {
            host_end = s;
            break;
        }
    }
    host_len = (size_t)(host_end - p);
    if (host_len == 0u) return 0;
    colon = memchr(p, ':', host_len);
    if (colon != NULL) {
        uint32_t pv = 0u;
        const char *dp = colon + 1;
        if (dp >= host_end) return 0;
        while (dp < host_end) {
            if (*dp < '0' || *dp > '9') return 0;
            pv = pv * 10u + (uint32_t)(*dp - '0');
            if (pv > 65535u) return 0;
            dp++;
        }
        if (pv == 0u) return 0;
        port = (uint16_t)pv;
        host_len = (size_t)(colon - p);
    }
    if (host_len == 0u || host_len >= host_cap) return 0;
    for (size_t i = 0u; i < host_len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c <= ' ' || c > 126u || c == '@') return 0;
        host[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c;
    }
    host[host_len] = '\0';

    path_rem = (size_t)((p + rem) - host_end);
    if (path_rem == 0u) {
        path[0] = '/';
        path[1] = '\0';
    } else if (*host_end == '?') {
        if (path_rem + 2u > path_cap) return 0;
        path[0] = '/';
        memcpy(path + 1, host_end, path_rem);
        path[path_rem + 1u] = '\0';
    } else {
        if (path_rem + 1u > path_cap) return 0;
        memcpy(path, host_end, path_rem);
        path[path_rem] = '\0';
    }
    for (size_t i = 0u; path[i] != '\0'; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c <= ' ' || c > 126u) return 0;
    }
    if (port_out) *port_out = port;
    if (tls_out) *tls_out = tls;
    return 1;
}

static void app_http_set_state(tiku_app_http_state_t st)
{
    tiku_atomic_enter();
    if (app_http_req.active_id != 0u &&
        app_http_req.status_id == app_http_req.active_id) {
        app_http_req.status.state = st;
    }
    tiku_atomic_exit();
}

static void app_http_fail_active(const char *err)
{
    tiku_atomic_enter();
    if (app_http_req.active_id != 0u &&
        app_http_req.status_id == app_http_req.active_id) {
        app_http_req.status.state = TIKU_APP_HTTP_ERROR;
        snprintf(app_http_req.status.error, sizeof app_http_req.status.error,
                 "%s", (err && err[0]) ? err : "Fetch failed");
    }
    app_http_req.active_id = 0u;
    app_http_req.cancel_req = 0u;
    tiku_atomic_exit();
    tiku_thread_wake_one(&sync_stream_wq);
    sync_sink_mode = SINK_BUF;
    sync_active_feed = -1;
    net_state = NET_IDLE;
}

static int start_app_http_hop(const char *path, char *err_out, size_t err_cap)
{
    uint8_t use_tls = app_http_req.cur_tls;
    uint16_t port = app_http_req.cur_port ? app_http_req.cur_port
                                          : (use_tls ? 443u : 80u);
    const char *req_path = (path && path[0]) ? path : "/";

    sync_sink_mode = SINK_APP_HTTP;
    surface_browser_http_init(&browser_http, NULL, 0u);
    surface_browser_http_set_sink(&browser_http, app_http_ring_push,
                                  use_tls ? (void *)1 : NULL);

    tiku_atomic_enter();
    app_http_req.ring_head = 0u;
    app_http_req.ring_tail = 0u;
    app_http_req.last_progress_bytes = 0u;
    if (app_http_req.status_id == app_http_req.active_id) {
        app_http_req.status.is_tls = use_tls;
        app_http_req.status.state = TIKU_APP_HTTP_DNS;
        app_http_req.status.body_len = 0u;
        app_http_req.status.avail_bytes = 0u;
        app_http_req.status.truncated = 0u;
        snprintf(app_http_req.status.final_url,
                 sizeof app_http_req.status.final_url,
                 "%s://%.63s%.180s",
                 use_tls ? "https" : "http",
                 app_http_req.cur_host, req_path);
    }
    tiku_atomic_exit();

    if (!start_net_request_ex(app_http_req.cur_host, port, use_tls, req_path,
                              SYNC_USER_AGENT, "*/*", err_out, err_cap)) {
        sync_sink_mode = SINK_BUF;
        return 0;
    }
    if (net_state == NET_TCP_CONNECT) {
        app_http_set_state(TIKU_APP_HTTP_CONNECT);
    }
    return 1;
}

static void launch_tls_worker(void)
{
    sync_rng_prepare();
    memset(&job_tls, 0, sizeof job_tls);
    job_tls.trust    = TIKU_KITS_NET_HTTP_CERT;
    job_tls.roots    = tiku_https_roots;
    job_tls.nroots   = TIKU_HTTPS_NROOTS;
    job_tls.rng      = sync_rng_fill;
    job_tls.now_unix = tiku_rtc_is_set() ? (uint64_t)tiku_rtc_get_seconds() : 0u;

    tiku_kits_net_http_parser_init(&sync_parser, sync_rx_buf,
                                   (uint16_t)(sizeof sync_rx_buf - 1u));

    tiku_atomic_enter();
    mb_abort = 0u;
    mb_op = MB_IDLE;
    tls_rc = TIKU_KITS_NET_OK;
    tls_state = TLS_RUNNING;
    tiku_atomic_exit();

    net_state = NET_TLS_RUN;
    tiku_thread_wake_one(&sync_job_wq);
}

static int start_next_stock_job(char *err_out, size_t err_cap)
{
    char host[64];
    char path[320];

    while (sync_stock_idx < sync_stock_count) {
        const stock_job_t *j = &sync_stock_jobs[sync_stock_idx];
        sync_sink_mode = SINK_BUF;
        if (surface_sync_build_stock_symbol_url(j->query, host, sizeof host,
                                                path, sizeof path) == SURFACE_SYNC_OK &&
            start_net_request(host, path, err_out, err_cap)) {
            return 1;
        }
        sync_stock_idx++;
    }
    return 0;
}

#if !SURFACE_EXTERNAL_WIDGETS
static int start_dengue_step(char *err_out, size_t err_cap)
{
    char host[64];
    char path[320];

    while (dengue_step < DENGUE_STEP_DONE) {
        if (dengue_step == DENGUE_STEP_NOMINATIM) {
            sync_sink_mode = SINK_BUF;
            if (surface_sync_build_dengue_nominatim_url(
                    sync_dengue_snap.postal, host, sizeof host,
                    path, sizeof path) == SURFACE_SYNC_OK &&
                start_net_request(host, path, err_out, err_cap)) {
                return 1;
            }
            dengue_step = DENGUE_STEP_POLL;
            continue;
        }
        if (dengue_step == DENGUE_STEP_POLL) {
            sync_sink_mode = SINK_BUF;
            if (surface_sync_build_dengue_poll_url(
                    host, sizeof host, path, sizeof path) == SURFACE_SYNC_OK &&
                start_net_request(host, path, err_out, err_cap)) {
                return 1;
            }
            dengue_step = DENGUE_STEP_NEA;
            continue;
        }
        if (dengue_step == DENGUE_STEP_GEOJSON) {
            if (dengue_s3_host[0] == '\0' || dengue_s3_path[0] == '\0') {
                dengue_step = DENGUE_STEP_NEA;
                continue;
            }
            surface_dengue_geo_init(&sync_geo_stream,
                                    sync_dengue_snap.user_lat_e5,
                                    sync_dengue_snap.user_lon_e5,
                                    &sync_dengue_snap);
            sync_sink_mode = SINK_DENGUE_GEO;
            if (start_net_request(dengue_s3_host, dengue_s3_path,
                                  err_out, err_cap)) {
                return 1;
            }
            sync_sink_mode = SINK_BUF;
            dengue_step = DENGUE_STEP_NEA;
            continue;
        }
        if (dengue_step == DENGUE_STEP_NEA) {
            surface_dengue_nea_init(&sync_nea_stream, &sync_dengue_snap);
            sync_sink_mode = SINK_DENGUE_NEA;
            if (surface_sync_build_dengue_nea_url(
                    host, sizeof host, path, sizeof path) == SURFACE_SYNC_OK &&
                start_net_request(host, path, err_out, err_cap)) {
                return 1;
            }
            sync_sink_mode = SINK_BUF;
            dengue_step = DENGUE_STEP_DONE;
            break;
        }
    }
    return 0;
}

static void finish_dengue_batch(uint32_t current_link_gen, const char *err_msg)
{
    sync_dengue_snap.valid = 0u;
    if (dengue_got_geo) sync_dengue_snap.valid |= SURFACE_DENGUE_VALID_CLUSTERS;
    if (dengue_got_nea) sync_dengue_snap.valid |= SURFACE_DENGUE_VALID_TOTALS;
    if (sync_dengue_snap.valid != 0u) {
        char hm[8];
        surface_tz_format_hm(tiku_rtc_get_seconds(), hm, sizeof hm);
        if (hm[0] != '\0') {
            snprintf(sync_dengue_snap.updated, sizeof sync_dengue_snap.updated,
                     "Upd %s", hm);
        } else {
            snprintf(sync_dengue_snap.updated, sizeof sync_dengue_snap.updated,
                     "NEA");
        }
        (void)surface_sync_commit_dengue(&sync_dengue_snap,
                                         sync_ticket.req_id,
                                         sync_ticket.cfg_rev,
                                         sync_ticket.link_gen,
                                         current_link_gen);
    } else {
        const char *why = dengue_last_err[0]
                              ? dengue_last_err
                              : (err_msg ? err_msg : "dengue fetch failed");
        (void)surface_sync_fail_fetch(SURFACE_SYNC_FEED_DENGUE,
                                      sync_ticket.req_id,
                                      sync_ticket.cfg_rev,
                                      sync_ticket.link_gen,
                                      current_link_gen, why);
    }
    sync_sink_mode = SINK_BUF;
    sync_active_feed = -1;
    net_state = NET_IDLE;
}
#endif

static void finish_stocks_batch(uint32_t current_link_gen, const char *err_msg)
{
    if (sync_stock_ok > 0u) {
        char hm[8];
        surface_tz_format_hm(tiku_rtc_get_seconds(), hm, sizeof hm);
        if (hm[0] != '\0') {
            snprintf(sync_stocks_snap.status, sizeof sync_stocks_snap.status,
                     "Updated %s", hm);
        }
        sync_stocks_snap.valid = 1u;
        (void)surface_sync_commit_stocks(&sync_stocks_snap,
                                         sync_ticket.req_id,
                                         sync_ticket.cfg_rev,
                                         sync_ticket.link_gen,
                                         current_link_gen);
    } else {
        (void)surface_sync_fail_fetch(SURFACE_SYNC_FEED_STOCKS,
                                      sync_ticket.req_id,
                                      sync_ticket.cfg_rev,
                                      sync_ticket.link_gen,
                                      current_link_gen,
                                      err_msg ? err_msg : "stocks fetch failed");
    }
    sync_active_feed = -1;
    net_state = NET_IDLE;
}

static void on_request_finished(int ok, const char *err_msg,
                                uint32_t current_link_gen)
{
    surface_sync_feed_t f = (surface_sync_feed_t)sync_active_feed;

    close_sync_tcp();
    net_state = NET_IDLE;

    if (sync_active_feed < 0) return;

    if (sync_active_feed == SYNC_FEED_BROWSER) {
        uint8_t canceled;
        sync_sink_mode = SINK_BUF;
        tiku_atomic_enter();
        canceled = browser_req.cancel_req;
        tiku_atomic_exit();
        if (canceled) {
            tiku_atomic_enter();
            browser_req.active_id = 0u;
            browser_req.cancel_req = 0u;
            tiku_atomic_exit();
            sync_active_feed = -1;
            tiku_process_poll(&surface_sync_process);
            return;
        }
        if (!ok) {
            browser_fail_active(err_msg ? err_msg : "Fetch failed");
            return;
        }
        if (surface_browser_http_is_redirect(browser_http.status_code) &&
            browser_http.location[0] != '\0') {
            surface_browser_url_t next_url;
            char err[48] = "Redirect failed";
            if (browser_req.hops >= SURFACE_BROWSER_MAX_HOPS) {
                browser_fail_active("Too many redirects");
                return;
            }
            if (!surface_browser_url_resolve(&browser_req.cur_url,
                                             browser_http.location,
                                             &next_url) ||
                (next_url.scheme != SURFACE_BROWSER_SCHEME_HTTP &&
                 next_url.scheme != SURFACE_BROWSER_SCHEME_HTTPS)) {
                browser_fail_active("Unsupported redirect target");
                return;
            }
            if (next_url.fragment[0] == '\0' &&
                browser_req.cur_url.fragment[0] != '\0') {
                snprintf(next_url.fragment, sizeof next_url.fragment, "%s",
                         browser_req.cur_url.fragment);
            }
            browser_req.cur_url = next_url;
            browser_req.hops++;
            if (!start_browser_hop(err, sizeof err)) {
                browser_fail_active(err);
            }
            return;
        }
        if (browser_http.gzip) {
            browser_fail_active("Compressed (gzip) page unsupported");
            return;
        }
        tiku_atomic_enter();
        if (browser_req.status_id == browser_req.active_id) {
            browser_req.status.state = SURFACE_BROWSER_FETCH_DONE;
            browser_req.status.status_code = browser_http.status_code;
            browser_req.status.truncated = 0u;
            browser_req.status.is_tls =
                (browser_req.cur_url.scheme == SURFACE_BROWSER_SCHEME_HTTPS)
                    ? 1u : 0u;
            browser_req.status.body = NULL;
            (void)surface_browser_url_format(
                &browser_req.cur_url,
                browser_req.status.final_url,
                sizeof browser_req.status.final_url);
            snprintf(browser_req.status.content_type,
                     sizeof browser_req.status.content_type, "%s",
                     browser_http.content_type);
            browser_req.status.error[0] = '\0';
            /* An application request waits for the reader to take what
             * the ring still holds, up to two seconds. */
            browser_req.body_unread =
                (browser_req.ring_id == browser_req.active_id &&
                 browser_req.ring_head != browser_req.ring_tail) ? 1u : 0u;
            browser_req.done_tick = tiku_clock_time();
        } else if (browser_req.ring_id == browser_req.active_id) {
            browser_req.ring_id = 0u;
        }
        browser_req.active_id = 0u;
        browser_req.cancel_req = 0u;
        tiku_atomic_exit();
        sync_active_feed = -1;
        return;
    }

    if (sync_active_feed == SYNC_FEED_APP_HTTP) {
        uint8_t canceled;
        sync_sink_mode = SINK_BUF;
        tiku_atomic_enter();
        canceled = app_http_req.cancel_req;
        tiku_atomic_exit();
        if (canceled) {
            tiku_atomic_enter();
            app_http_req.active_id = 0u;
            app_http_req.cancel_req = 0u;
            tiku_atomic_exit();
            sync_active_feed = -1;
            tiku_process_poll(&surface_sync_process);
            return;
        }
        if (!ok) {
            app_http_fail_active(err_msg ? err_msg : "Fetch failed");
            return;
        }
        if (surface_browser_http_is_redirect(browser_http.status_code) &&
            browser_http.location[0] != '\0') {
            char next_host[64];
            char next_path[APP_HTTP_PATH_MAX];
            uint16_t next_port = 443u;
            uint8_t next_tls = 1u;
            char err[48] = "Redirect failed";
            if (app_http_req.hops >= SURFACE_BROWSER_MAX_HOPS) {
                app_http_fail_active("Too many redirects");
                return;
            }
            if (app_http_parse_url(browser_http.location,
                                   next_host, sizeof next_host,
                                   &next_port, &next_tls,
                                   next_path, sizeof next_path)) {
                snprintf(app_http_req.cur_host, sizeof app_http_req.cur_host,
                         "%s", next_host);
                app_http_req.cur_port = next_port;
                app_http_req.cur_tls = next_tls;
            } else if (browser_http.location[0] == '/') {
                snprintf(next_path, sizeof next_path, "%s",
                         browser_http.location);
            } else {
                app_http_fail_active("Unsupported redirect target");
                return;
            }
            app_http_req.hops++;
            if (!start_app_http_hop(next_path, err, sizeof err)) {
                app_http_fail_active(err);
            }
            return;
        }
        if (browser_http.gzip) {
            app_http_fail_active("Compressed (gzip) response unsupported");
            return;
        }
        tiku_atomic_enter();
        if (app_http_req.status_id == app_http_req.active_id) {
            app_http_req.status.state = TIKU_APP_HTTP_DONE;
            app_http_req.status.status_code = browser_http.status_code;
            app_http_req.status.is_tls = app_http_req.cur_tls;
            app_http_req.status.avail_bytes =
                app_http_req.ring_head - app_http_req.ring_tail;
            snprintf(app_http_req.status.content_type,
                     sizeof app_http_req.status.content_type, "%s",
                     browser_http.content_type);
            app_http_req.status.error[0] = '\0';
        }
        app_http_req.active_id = 0u;
        app_http_req.cancel_req = 0u;
        tiku_atomic_exit();
        sync_active_feed = -1;
        return;
    }

    if (f == SURFACE_SYNC_FEED_WEATHER) {
        if (ok) {
            sync_rx_buf[sync_parser.body_len] = '\0';
            surface_sync_mark_parsing(f, sync_ticket.req_id);
            surface_sync_get_config(&sync_cfg_snap);
            (void)surface_sync_parse_weather_json(
                sync_rx_buf, sync_parser.body_len,
                sync_cfg_snap.weather_location, &sync_weather_snap);
            (void)surface_sync_commit_weather(
                &sync_weather_snap, sync_ticket.req_id,
                sync_ticket.cfg_rev, sync_ticket.link_gen, current_link_gen);
        } else {
            (void)surface_sync_fail_fetch(f, sync_ticket.req_id,
                                          sync_ticket.cfg_rev,
                                          sync_ticket.link_gen,
                                          current_link_gen,
                                          err_msg ? err_msg : "weather fetch failed");
        }
        sync_active_feed = -1;
        return;
    }

    if (f == SURFACE_SYNC_FEED_STOCKS) {
        if (ok && sync_stock_idx < sync_stock_count) {
            char entry[48];
            const stock_job_t *j = &sync_stock_jobs[sync_stock_idx];
            sync_rx_buf[sync_parser.body_len] = '\0';
            if (surface_sync_parse_yahoo_chart_json(
                    sync_rx_buf, sync_parser.body_len, j->label,
                    entry, sizeof entry) == SURFACE_SYNC_OK) {
                if (j->is_index) {
                    append_token(sync_stocks_snap.indices,
                                 sizeof sync_stocks_snap.indices, entry);
                } else {
                    append_token(sync_stocks_snap.watchlist,
                                 sizeof sync_stocks_snap.watchlist, entry);
                }
                sync_stock_ok++;
            }
        }
        sync_stock_idx++;
        if (sync_stock_idx < sync_stock_count) {
            cooldown_until = (tiku_clock_time_t)(tiku_clock_time() + SYNC_STOCK_GAP_TICKS);
            net_state = NET_COOLDOWN;
        } else {
            finish_stocks_batch(current_link_gen, err_msg);
        }
        return;
    }

#if !SURFACE_EXTERNAL_WIDGETS
    if (f == SURFACE_SYNC_FEED_DENGUE) {
        sync_sink_mode = SINK_BUF;
        if (!ok && err_msg != NULL && err_msg[0] != '\0') {
            snprintf(dengue_last_err, sizeof dengue_last_err, "%s", err_msg);
        }
        if (dengue_step == DENGUE_STEP_NOMINATIM) {
            if (ok) {
                int32_t lat = 0, lon = 0;
                char area[32];
                sync_rx_buf[sync_parser.body_len] = '\0';
                if (surface_dengue_parse_nominatim(
                        sync_rx_buf, sync_parser.body_len,
                        &lat, &lon, area, sizeof area) == 0) {
                    sync_dengue_snap.user_lat_e5 = lat;
                    sync_dengue_snap.user_lon_e5 = lon;
                    sync_dengue_snap.exact_geo = 1u;
                    if (area[0] != '\0') {
                        snprintf(sync_dengue_snap.area,
                                 sizeof sync_dengue_snap.area, "%s", area);
                    }
                    snprintf(dengue_geo_postal, sizeof dengue_geo_postal, "%s",
                             sync_dengue_snap.postal);
                    dengue_geo_lat_e5 = lat;
                    dengue_geo_lon_e5 = lon;
                    snprintf(dengue_geo_area, sizeof dengue_geo_area, "%s",
                             sync_dengue_snap.area);
                }
            }
            dengue_step = DENGUE_STEP_POLL;
        } else if (dengue_step == DENGUE_STEP_POLL) {
            dengue_s3_host[0] = '\0';
            dengue_s3_path[0] = '\0';
            if (ok) {
                sync_rx_buf[sync_parser.body_len] = '\0';
                if (surface_dengue_parse_poll_download(
                        sync_rx_buf, sync_parser.body_len,
                        dengue_s3_host, sizeof dengue_s3_host,
                        dengue_s3_path, sizeof dengue_s3_path) == 0) {
                    dengue_step = DENGUE_STEP_GEOJSON;
                } else {
                    snprintf(dengue_last_err, sizeof dengue_last_err,
                             "bad poll response");
                    dengue_step = DENGUE_STEP_NEA;
                }
            } else {
                dengue_step = DENGUE_STEP_NEA;
            }
        } else if (dengue_step == DENGUE_STEP_GEOJSON) {
            if (ok) {
                surface_sync_mark_parsing(f, sync_ticket.req_id);
                if (surface_dengue_geo_finish(&sync_geo_stream) == 0) {
                    dengue_got_geo = 1u;
                } else {
                    snprintf(dengue_last_err, sizeof dengue_last_err,
                             "bad cluster geojson");
                }
            }
            dengue_step = DENGUE_STEP_NEA;
        } else if (dengue_step == DENGUE_STEP_NEA) {
            if (ok) {
                surface_sync_mark_parsing(f, sync_ticket.req_id);
                if (surface_dengue_nea_finish(&sync_nea_stream) == 0) {
                    dengue_got_nea = 1u;
                } else {
                    snprintf(dengue_last_err, sizeof dengue_last_err,
                             "bad nea page");
                }
            }
            dengue_step = DENGUE_STEP_DONE;
        } else {
            dengue_step = DENGUE_STEP_DONE;
        }

        if (dengue_step < DENGUE_STEP_DONE) {
            cooldown_until = (tiku_clock_time_t)(tiku_clock_time() + SYNC_STOCK_GAP_TICKS);
            net_state = NET_COOLDOWN;
        } else {
            finish_dengue_batch(current_link_gen, err_msg);
        }
    }
#endif
}

static void abort_active(const char *reason)
{
    if (net_state == NET_DNS) {
        tiku_kits_net_dns_abort();
        sync_sink_mode = SINK_BUF;
        net_state = NET_IDLE;
    } else if (net_state == NET_TCP_CONNECT || net_state == NET_HTTP_PLAIN ||
               net_state == NET_COOLDOWN) {
        close_sync_tcp();
        sync_sink_mode = SINK_BUF;
        net_state = NET_IDLE;
    } else if (net_state == NET_TLS_RUN || net_state == NET_ABORTING) {
        tiku_atomic_enter();
        mb_abort = 1u;
        tiku_atomic_exit();
        tiku_thread_wake_one(&sync_io_wq);
        tiku_thread_wake_one(&sync_stream_wq);
        net_abort_is_cancel = 1u;
        net_state = NET_ABORTING;
    }
    if (sync_active_feed == SYNC_FEED_BROWSER) {
        tiku_atomic_enter();
        if (reason != NULL && reason[0] != '\0' &&
            browser_req.active_id != 0u &&
            browser_req.status_id == browser_req.active_id) {
            browser_req.status.state = SURFACE_BROWSER_FETCH_ERROR;
            browser_req.status.body = NULL;
            browser_req.status.body_len = 0u;
            snprintf(browser_req.status.error, sizeof browser_req.status.error,
                     "%s", reason);
        }
        browser_req.active_id = 0u;
        browser_req.cancel_req = 0u;
        tiku_atomic_exit();
        sync_active_feed = -1;
    } else if (sync_active_feed == SYNC_FEED_APP_HTTP) {
        tiku_atomic_enter();
        if (reason != NULL && reason[0] != '\0' &&
            app_http_req.active_id != 0u &&
            app_http_req.status_id == app_http_req.active_id) {
            app_http_req.status.state = TIKU_APP_HTTP_ERROR;
            snprintf(app_http_req.status.error, sizeof app_http_req.status.error,
                     "%s", reason);
        }
        app_http_req.active_id = 0u;
        app_http_req.cancel_req = 0u;
        tiku_atomic_exit();
        tiku_thread_wake_one(&sync_stream_wq);
        sync_active_feed = -1;
    } else if (sync_active_feed >= 0) {
        surface_sync_cancel_inflight((surface_sync_feed_t)sync_active_feed, reason);
        sync_active_feed = -1;
    }
}

static void begin_tls_abort_timeout(const char *err)
{
    snprintf(net_abort_err, sizeof net_abort_err, "%s", err);
    net_abort_is_cancel = 0u;
    tiku_atomic_enter();
    mb_abort = 1u;
    tiku_atomic_exit();
    tiku_thread_wake_one(&sync_io_wq);
    tiku_thread_wake_one(&sync_stream_wq);
    net_state = NET_ABORTING;
}

static int sync_is_busy(void)
{
    uint32_t bpend, apend;
    tiku_atomic_enter();
    bpend = browser_req.pending_id;
    apend = app_http_req.pending_id;
    tiku_atomic_exit();
    return (sync_active_feed >= 0 || net_state != NET_IDLE ||
            sync_ntp_in_flight || bpend != 0u || apend != 0u);
}

static void pump_tcp_periodic(tiku_clock_time_t now)
{
    if (sync_tcp == NULL) return;
    if ((tiku_clock_time_t)(now - tcp_last_periodic) >= SYNC_TCP_PERIOD_TICKS) {
        tcp_last_periodic = now;
        tiku_kits_net_tcp_periodic();
    }
}

static uint8_t wifi_auth_to_drv(uint8_t auth)
{
    if (auth == SURFACE_WIFI_AUTH_OPEN) return TIKU_WIRELESS_AUTH_OPEN;
    if (auth == SURFACE_WIFI_AUTH_WPA3) return TIKU_WIRELESS_AUTH_WPA3_SAE;
    return TIKU_WIRELESS_AUTH_WPA2_PSK;
}

static void step_wifi_autoconnect(const tiku_net_snapshot_t *ns, uint32_t now_s)
{
    surface_wifi_profile_t prof;

    if (ns->state == TIKU_NET_STATE_FAILED) {
        surface_wifi_store_clear_staged();
    } else if (ns->state == TIKU_NET_STATE_READY &&
               surface_wifi_store_has_staged()) {
        tiku_wireless_status_t ws;
        if (tiku_wireless_status(&ws) == 0 && ws.joined_ssid_len > 0u) {
            char joined[SURFACE_WIFI_SSID_MAX + 1u];
            size_t n = ws.joined_ssid_len;
            if (n > SURFACE_WIFI_SSID_MAX) n = SURFACE_WIFI_SSID_MAX;
            memcpy(joined, ws.joined_ssid, n);
            joined[n] = '\0';
            (void)surface_wifi_store_commit_staged(joined);
        }
    }

    if (wifi_auto_state >= 2u || now_s < 1u) return;

    if (wifi_auto_state == 0u) {
        if (surface_wifi_store_first_auto(&prof) != 0) {
            wifi_auto_state = 2u;
            return;
        }
        if (ns->state == TIKU_NET_STATE_OFFLINE) {
            (void)tiku_net_mgr_activate("wifi");
            wifi_auto_state = 1u;
            wifi_auto_deadline_s = now_s + 15u;
        } else if (ns->state == TIKU_NET_STATE_IDLE) {
            (void)tiku_net_mgr_wifi_connect(prof.ssid, prof.psk,
                                            wifi_auth_to_drv(prof.auth));
            wifi_auto_state = 2u;
        } else {
            wifi_auto_state = 2u;
        }
        surface_wifi_store_wipe(&prof, sizeof prof);
        return;
    }

    /* wifi_auto_state == 1u: waiting for Wi-Fi activation to reach IDLE. */
    if (ns->state == TIKU_NET_STATE_IDLE) {
        if (surface_wifi_store_first_auto(&prof) == 0) {
            (void)tiku_net_mgr_wifi_connect(prof.ssid, prof.psk,
                                            wifi_auth_to_drv(prof.auth));
            surface_wifi_store_wipe(&prof, sizeof prof);
        }
        wifi_auto_state = 2u;
    } else if (ns->state == TIKU_NET_STATE_JOINING ||
               ns->state == TIKU_NET_STATE_READY ||
               ns->state == TIKU_NET_STATE_FAILED ||
               now_s >= wifi_auto_deadline_s) {
        wifi_auto_state = 2u;
    }
}

static void sync_step_once(void)
{
    tiku_net_snapshot_t ns;
    tiku_clock_time_t now = tiku_clock_time();
    uint32_t now_s = mono_sec();

    /* Complete worker unwind before starting any new request or teardown. */
    if (net_state == NET_ABORTING) {
        sync_tls_state_t ts;
        tiku_atomic_enter();
        ts = tls_state;
        if (ts == TLS_DONE) {
            tls_state = TLS_IDLE;
            mb_abort = 0u;
            mb_op = MB_IDLE;
        }
        tiku_atomic_exit();
        if (ts != TLS_DONE) {
            tiku_thread_wake_one(&sync_io_wq);
            tiku_thread_wake_one(&sync_stream_wq);
            return;
        }
        close_sync_tcp();
        sync_sink_mode = SINK_BUF;
        net_state = NET_IDLE;
        if (!net_abort_is_cancel && sync_active_feed >= 0) {
            tiku_net_mgr_snapshot(&ns);
            on_request_finished(0, net_abort_err, ns.link_gen);
        }
        if (browser_req.pending_id != 0u || app_http_req.pending_id != 0u) {
            tiku_process_poll(&surface_sync_process);
        }
        return;
    }

    tiku_net_mgr_snapshot(&ns);
    step_wifi_autoconnect(&ns, now_s);
    if (ns.state != TIKU_NET_STATE_READY || ns.link_gen == 0u) {
        abort_active("Wi-Fi offline - open Settings > Network");
        tiku_atomic_enter();
        if (browser_req.pending_id != 0u) {
            if (browser_req.status_id == browser_req.pending_id) {
                browser_req.status.state = SURFACE_BROWSER_FETCH_ERROR;
                browser_req.status.body = NULL;
                browser_req.status.body_len = 0u;
                snprintf(browser_req.status.error,
                         sizeof browser_req.status.error,
                         "Wi-Fi offline - open Settings > Network");
            }
            browser_req.pending_id = 0u;
        }
        if (app_http_req.pending_id != 0u) {
            if (app_http_req.status_id == app_http_req.pending_id) {
                app_http_req.status.state = TIKU_APP_HTTP_ERROR;
                snprintf(app_http_req.status.error,
                         sizeof app_http_req.status.error,
                         "Wi-Fi offline - open Settings > Network");
            }
            app_http_req.pending_id = 0u;
        }
        tiku_atomic_exit();
        sync_ready_link_gen = 0u;
        sync_news_link_gen = 0u;
        sync_ready_since_s = 0u;
        sync_last_ntp_try_s = 0u;
        sync_ntp_attempted_gen = 0u;
        sync_ntp_in_flight = 0u;
        return;
    }

    if (sync_ready_link_gen != ns.link_gen) {
        abort_active("link changed");
        sync_ready_link_gen = ns.link_gen;
        sync_ready_since_s = now_s;
        sync_last_ntp_try_s = 0u;
        sync_ntp_attempted_gen = 0u;
        sync_ntp_in_flight = 0u;
    }

    /* Auto-sync system date and time via SNTP on every new READY link and
     * whenever the wall clock has not been set during this boot (including
     * TIKU_RTC_RESUMED carried over from a previous boot). */
    if (sync_ntp_synced_gen != ns.link_gen || tiku_rtc_state() != TIKU_RTC_SET) {
        tiku_net_ntp_status_t ntp;
        tiku_net_ntp_status(&ntp);
        if (ntp.state == TIKU_NET_NTP_RESOLVING ||
            ntp.state == TIKU_NET_NTP_QUERYING) {
            sync_ntp_in_flight = 1u;
        } else {
            if (sync_ntp_in_flight &&
                ntp.state == TIKU_NET_NTP_SYNCED &&
                tiku_rtc_state() == TIKU_RTC_SET) {
                sync_ntp_synced_gen = ns.link_gen;
            }
            sync_ntp_in_flight = 0u;
            if ((sync_ntp_synced_gen != ns.link_gen ||
                 tiku_rtc_state() != TIKU_RTC_SET) &&
                sync_active_feed < 0 &&
                (sync_ntp_attempted_gen != ns.link_gen ||
                 now_s - sync_last_ntp_try_s >= SYNC_NTP_RETRY_SEC)) {
                sync_ntp_attempted_gen = ns.link_gen;
                sync_last_ntp_try_s = now_s;
                if (tiku_net_mgr_ntp_sync() == TIKU_VFS_OK) {
                    sync_ntp_in_flight = 1u;
                }
            }
        }
        if ((sync_ntp_synced_gen != ns.link_gen ||
             tiku_rtc_state() != TIKU_RTC_SET) &&
            now_s - sync_ready_since_s < SYNC_NTP_GRACE_SEC &&
            browser_req.pending_id == 0u &&
            app_http_req.pending_id == 0u &&
            sync_active_feed != SYNC_FEED_BROWSER &&
            sync_active_feed != SYNC_FEED_APP_HTTP) {
            return;
        }
    }

    /* Advance an in-flight request if one is active. */
    if (sync_active_feed >= 0) {
        surface_sync_feed_t f = (surface_sync_feed_t)sync_active_feed;
        if (sync_active_feed == SYNC_FEED_BROWSER) {
            uint8_t canceled;
            uint32_t prog;
            tiku_atomic_enter();
            canceled = browser_req.cancel_req;
            prog = browser_req.ring_head + browser_req.ring_tail;
            tiku_atomic_exit();
            if (canceled) {
                abort_active(NULL);
                if (browser_req.pending_id != 0u || app_http_req.pending_id != 0u) {
                    tiku_process_poll(&surface_sync_process);
                }
                return;
            }
            /* The request's time runs from the last byte written or read. */
            if (prog != browser_req.last_progress_bytes) {
                browser_req.last_progress_bytes = prog;
                net_deadline = (tiku_clock_time_t)(now + SYNC_REQ_TIMEOUT_TICKS);
            }
        } else if (sync_active_feed == SYNC_FEED_APP_HTTP) {
            uint8_t canceled;
            uint32_t prog;
            tiku_atomic_enter();
            canceled = app_http_req.cancel_req;
            prog = app_http_req.ring_head + app_http_req.ring_tail;
            tiku_atomic_exit();
            if (canceled) {
                abort_active(NULL);
                if (browser_req.pending_id != 0u || app_http_req.pending_id != 0u) {
                    tiku_process_poll(&surface_sync_process);
                }
                return;
            }
            if (prog != app_http_req.last_progress_bytes) {
                app_http_req.last_progress_bytes = prog;
                net_deadline = (tiku_clock_time_t)(now + SYNC_REQ_TIMEOUT_TICKS);
            }
        } else if (surface_sync_effective_mode(f) != SURFACE_SYNC_SRC_INTERNET ||
                   surface_sync_config_rev() != sync_ticket.cfg_rev ||
                   ns.link_gen != sync_ticket.link_gen) {
            abort_active("config changed");
            return;
        }

        if (net_state == NET_COOLDOWN) {
            if (sync_active_feed != SYNC_FEED_BROWSER &&
                sync_active_feed != SYNC_FEED_APP_HTTP &&
                (browser_req.pending_id != 0u || app_http_req.pending_id != 0u)) {
                abort_active(NULL);
                tiku_process_poll(&surface_sync_process);
                return;
            }
            if (!deadline_expired(now, cooldown_until)) return;
            if (f == SURFACE_SYNC_FEED_STOCKS) {
                char err[48] = "stocks fetch failed";
                if (!start_next_stock_job(err, sizeof err)) {
                    finish_stocks_batch(ns.link_gen, err);
                }
#if !SURFACE_EXTERNAL_WIDGETS
            } else if (f == SURFACE_SYNC_FEED_DENGUE) {
                char err[48] = "dengue fetch failed";
                if (!start_dengue_step(err, sizeof err)) {
                    finish_dengue_batch(ns.link_gen, err);
                }
#endif
            } else {
                net_state = NET_IDLE;
            }
            return;
        }

        if (net_state == NET_DNS) {
            tiku_kits_net_dns_state_t dst = tiku_kits_net_dns_get_state();
            if (dst == TIKU_KITS_NET_DNS_STATE_SENT &&
                (tiku_clock_time_t)(now - dns_last_poll) >=
                (tiku_clock_time_t)TIKU_CLOCK_SECOND) {
                dns_last_poll = now;
                (void)tiku_kits_net_dns_poll();
                dst = tiku_kits_net_dns_get_state();
            }
            if (dst == TIKU_KITS_NET_DNS_STATE_DONE) {
                tiku_kits_net_dns_get_addr(net_ip);
                if (!begin_tcp_connect()) {
                    on_request_finished(0, "tcp connect failed", ns.link_gen);
                } else if (sync_active_feed == SYNC_FEED_BROWSER) {
                    browser_set_state(SURFACE_BROWSER_FETCH_CONNECT);
                } else if (sync_active_feed == SYNC_FEED_APP_HTTP) {
                    app_http_set_state(TIKU_APP_HTTP_CONNECT);
                }
                return;
            }
            if (dst == TIKU_KITS_NET_DNS_STATE_ERROR) {
                on_request_finished(0, "dns failed", ns.link_gen);
                return;
            }
            if (deadline_expired(now, net_deadline)) {
                tiku_kits_net_dns_abort();
                on_request_finished(0, "dns timeout", ns.link_gen);
            }
            return;
        }

        if (net_state == NET_TCP_CONNECT) {
            pump_tcp_periodic(now);
            if (sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CONNECTED) {
                if (job_use_tls) {
                    if (sync_active_feed == SYNC_FEED_BROWSER) {
                        browser_set_state(SURFACE_BROWSER_FETCH_TLS);
                    } else if (sync_active_feed == SYNC_FEED_APP_HTTP) {
                        app_http_set_state(TIKU_APP_HTTP_TLS);
                    }
                    launch_tls_worker();
                } else {
                    plain_tx_off = 0u;
                    if (sync_active_feed == SYNC_FEED_BROWSER) {
                        browser_set_state(SURFACE_BROWSER_FETCH_READING);
                    } else if (sync_active_feed == SYNC_FEED_APP_HTTP) {
                        app_http_set_state(TIKU_APP_HTTP_READING);
                    }
                    net_state = NET_HTTP_PLAIN;
                    tiku_process_poll(&surface_sync_process);
                }
                return;
            }
            if (sync_tcp == NULL ||
                sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_ABORTED ||
                sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CLOSED) {
                on_request_finished(0, "tcp connect failed", ns.link_gen);
                return;
            }
            if (deadline_expired(now, net_deadline)) {
                on_request_finished(0, "tcp timeout", ns.link_gen);
            }
            return;
        }

        if (net_state == NET_HTTP_PLAIN) {
            pump_tcp_periodic(now);
            if (plain_tx_off < job_req_len) {
                if (sync_tcp == NULL ||
                    sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_ABORTED ||
                    sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CLOSED) {
                    on_request_finished(0, "tcp send failed", ns.link_gen);
                    return;
                }
                uint16_t mss = sync_tcp->snd_mss ? sync_tcp->snd_mss
                                                 : TIKU_KITS_NET_TCP_MSS;
                uint16_t rem = (uint16_t)(job_req_len - plain_tx_off);
                uint16_t chunk = rem > mss ? mss : rem;
                if (tiku_kits_net_tcp_send(sync_tcp, job_req_buf + plain_tx_off,
                                           chunk) == TIKU_KITS_NET_OK) {
                    plain_tx_off = (uint16_t)(plain_tx_off + chunk);
                    if (plain_tx_off < job_req_len) {
                        tiku_process_poll(&surface_sync_process);
                    }
                }
            } else {
                uint8_t tmp[512];
                int done = 0;
                int stalled = 0;
                while (sync_tcp != NULL) {
                    if (sync_active_feed == SYNC_FEED_BROWSER ||
                        (sync_active_feed == SYNC_FEED_APP_HTTP &&
                         app_http_req.cur_stream)) {
                        uint32_t used;
                        tiku_atomic_enter();
                        used = (sync_active_feed == SYNC_FEED_BROWSER)
                            ? browser_req.ring_head - browser_req.ring_tail
                            : app_http_req.ring_head - app_http_req.ring_tail;
                        tiku_atomic_exit();
                        /* The body of one read is no longer than the read. */
                        if (SURFACE_BROWSER_BODY_MAX - used < sizeof tmp) {
                            stalled = 1;
                            break;
                        }
                    }
                    uint16_t got = tiku_kits_net_tcp_read(
                        sync_tcp, tmp, (uint16_t)sizeof tmp);
                    if (got == 0u) break;
                    if (!surface_browser_http_feed(&browser_http, tmp, got)) {
                        done = 1;
                        break;
                    }
                }
                if (!stalled && (done || sync_tcp == NULL ||
                    sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CLOSED ||
                    sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_ABORTED)) {
                    if (browser_http.status_code != 0u &&
                        browser_http.state != SURFACE_BROWSER_HTTP_ERROR) {
                        on_request_finished(1, NULL, ns.link_gen);
                    } else {
                        on_request_finished(0, "empty response", ns.link_gen);
                    }
                    return;
                }
            }
            if (deadline_expired(now, net_deadline)) {
                on_request_finished(0, "request timeout", ns.link_gen);
            }
            return;
        }

        if (net_state == NET_TLS_RUN) {
            sync_tls_state_t ts;
            sync_mb_op_t op;
            int8_t trc;

            pump_tcp_periodic(now);

            tiku_atomic_enter();
            ts = tls_state;
            op = mb_op;
            trc = tls_rc;
            if (ts == TLS_DONE) {
                tls_state = TLS_IDLE;
                mb_op = MB_IDLE;
            }
            tiku_atomic_exit();

            if (ts == TLS_DONE) {
                if (trc != TIKU_KITS_NET_OK) {
                    char err[48];
                    if (trc == TIKU_KITS_NET_ERR_HTTP_TLS) {
                        snprintf(err, sizeof err, "tls verify failed");
                    } else if (trc == TIKU_KITS_NET_ERR_HTTP_TCP) {
                        snprintf(err, sizeof err, "tcp connect failed");
                    } else {
                        snprintf(err, sizeof err, "fetch error %d", (int)trc);
                    }
                    on_request_finished(0, err, ns.link_gen);
                } else if (sync_active_feed == SYNC_FEED_BROWSER ||
                           sync_active_feed == SYNC_FEED_APP_HTTP) {
                    if (browser_http.status_code != 0u &&
                        browser_http.state != SURFACE_BROWSER_HTTP_ERROR) {
                        on_request_finished(1, NULL, ns.link_gen);
                    } else {
                        on_request_finished(0, "empty response", ns.link_gen);
                    }
                } else if (sync_parser.status_code == 200u
#if !SURFACE_EXTERNAL_WIDGETS
                           || (sync_active_feed == (int)SURFACE_SYNC_FEED_DENGUE &&
                               dengue_step == DENGUE_STEP_POLL &&
                               sync_parser.status_code == 201u)
#endif
                           ) {
                    on_request_finished(1, NULL, ns.link_gen);
                } else {
                    char err[48];
                    if (sync_parser.status_code != 0u) {
                        snprintf(err, sizeof err, "http %u",
                                 (unsigned)sync_parser.status_code);
                    } else {
                        snprintf(err, sizeof err, "empty response");
                    }
                    on_request_finished(0, err, ns.link_gen);
                }
                return;
            }

            if (deadline_expired(now, net_deadline)) {
                begin_tls_abort_timeout("request timeout");
                return;
            }

            switch (op) {
            case MB_SEND:
                if (sync_tcp == NULL ||
                    sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_ABORTED) {
                    finish_mb(-1);
                } else {
                    uint16_t mss = sync_tcp->snd_mss ? sync_tcp->snd_mss
                                                     : TIKU_KITS_NET_TCP_MSS;
                    uint16_t rem = (uint16_t)(mb_tx_len - mb_tx_off);
                    uint16_t chunk = rem > mss ? mss : rem;
                    if (tiku_kits_net_tcp_send(sync_tcp, mb_tx_buf + mb_tx_off,
                                               chunk) == TIKU_KITS_NET_OK) {
                        mb_tx_off = (uint16_t)(mb_tx_off + chunk);
                        if (mb_tx_off >= mb_tx_len) {
                            finish_mb((int)mb_tx_len);
                        } else {
                            tiku_process_poll(&surface_sync_process);
                        }
                    }
                }
                break;

            case MB_RECV:
                if (sync_tcp == NULL ||
                    sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_ABORTED) {
                    finish_mb(-1);
                } else {
                    uint16_t got = tiku_kits_net_tcp_read(sync_tcp, mb_rx_buf,
                                                          mb_rx_want);
                    if (got > 0u) {
                        finish_mb((int)got);
                    } else if (sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CLOSED) {
                        finish_mb(-1);
                    }
                }
                break;

            case MB_RECONNECT:
                close_sync_tcp();
                sync_tcp = tiku_kits_net_tcp_connect(net_ip, job_port,
                                                     alloc_local_port(),
                                                     sync_tcp_recv_cb,
                                                     sync_tcp_evt_cb);
                if (sync_tcp == NULL) {
                    finish_mb(-1);
                } else {
                    tcp_last_periodic = now;
                    tiku_atomic_enter();
                    mb_op = MB_RECONNECT_WAIT;
                    tiku_atomic_exit();
                }
                break;

            case MB_RECONNECT_WAIT:
                if (sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CONNECTED) {
                    finish_mb(1);
                } else if (sync_tcp == NULL ||
                           sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_ABORTED ||
                           sync_tcp_evt == TIKU_KITS_NET_TCP_EVT_CLOSED) {
                    close_sync_tcp();
                    finish_mb(-1);
                }
                break;

            default:
                break;
            }
            return;
        }
    }

    /* Defer while another caller (e.g. SNTP) owns the shared DNS resolver. */
    if (tiku_kits_net_dns_get_state() == TIKU_KITS_NET_DNS_STATE_SENT) {
        return;
    }

    /* Interactive TikuBrowser requests take priority over background syncs. */
    {
        uint32_t pid = 0u;
        surface_browser_url_t purl;
        tiku_atomic_enter();
        if (browser_req.pending_id != 0u) {
            pid = browser_req.pending_id;
            purl = browser_req.pending_url;
            browser_req.pending_id = 0u;
            browser_req.active_id = pid;
            browser_req.cancel_req = 0u;
            browser_req.hops = 0u;
            browser_req.cur_url = purl;
            browser_req.ring_id = pid;
            browser_req.ring_head = 0u;
            browser_req.ring_tail = 0u;
            browser_req.last_progress_bytes = 0u;
            browser_req.body_unread = 0u;
        }
        tiku_atomic_exit();
        if (pid != 0u) {
            char err[48] = "Fetch failed";
            sync_active_feed = SYNC_FEED_BROWSER;
            if (!start_browser_hop(err, sizeof err)) {
                browser_fail_active(err);
            }
            return;
        }
    }

    /* Loadable application HTTP/HTTPS requests run next (Wait if browser body is still unread). */
    {
        uint32_t aid = 0u;
        char apath[APP_HTTP_PATH_MAX];
        tiku_atomic_enter();
        if (app_http_req.pending_id != 0u) {
            int browser_busy = browser_req.body_unread &&
                !deadline_expired(now, (tiku_clock_time_t)(browser_req.done_tick +
                                                           2u * TIKU_CLOCK_SECOND));
            if (!browser_busy) {
                /* The ring is this request's from here: what a browser
                 * response left in it is lost to its reader. */
                if (browser_req.body_unread) browser_req.status.truncated = 1u;
                browser_req.body_unread = 0u;
                browser_req.ring_id = 0u;
                aid = app_http_req.pending_id;
                app_http_req.pending_id = 0u;
                app_http_req.active_id = aid;
                app_http_req.cancel_req = 0u;
                app_http_req.hops = 0u;
                app_http_req.cur_tls = app_http_req.pending_tls;
                app_http_req.cur_stream = app_http_req.pending_stream;
                app_http_req.cur_port = app_http_req.pending_port;
                snprintf(app_http_req.cur_host, sizeof app_http_req.cur_host,
                         "%s", app_http_req.pending_host);
                snprintf(apath, sizeof apath, "%s", app_http_req.pending_path);
            }
        }
        tiku_atomic_exit();
        if (aid != 0u) {
            char err[48] = "Fetch failed";
            sync_active_feed = SYNC_FEED_APP_HTTP;
            if (!start_app_http_hop(apath, err, sizeof err)) {
                app_http_fail_active(err);
            }
            return;
        }
    }

    /* Start the next due feed (Weather, Stocks, and built-in Dengue if enabled). */
    for (unsigned fi = 0u; fi < SURFACE_SYNC_FEED_COUNT; fi++) {
        surface_sync_feed_t f = (surface_sync_feed_t)fi;
#if SURFACE_EXTERNAL_WIDGETS
        if (f == SURFACE_SYNC_FEED_DENGUE) continue;
#endif
#if SURFACE_FIXTURE_SOURCE
        /* An armed fixture answers the Weather feed below; no other feed
         * starts while it is armed. */
        if (f != SURFACE_SYNC_FEED_WEATHER && surface_fixture_armed()) continue;
#endif
        if (!surface_sync_refresh_due(f, now_s)) continue;

        int rc = surface_sync_begin_fetch(f, ns.link_gen,
                                          tiku_rtc_is_set(), &sync_ticket);
        if (rc != SURFACE_SYNC_OK) {
            break;
        }
        if (f == SURFACE_SYNC_FEED_WEATHER) {
            char err[48] = "weather fetch failed";
            sync_sink_mode = SINK_BUF;
#if SURFACE_FIXTURE_SOURCE
            if (surface_fixture_armed()) {
                size_t length = 0;
                int ok = surface_fixture_feed(sync_ticket.host, sync_ticket.path, sync_rx_buf,
                                              sizeof sync_rx_buf - 1u, &length);

                /* The body is parsed and committed as a response's is. */
                sync_parser.body_len = (uint16_t)length;
                sync_active_feed = (int)f;
                on_request_finished(ok, "fixture: no answer for this URL", ns.link_gen);
                return;
            }
#endif
            if (start_net_request(sync_ticket.host, sync_ticket.path,
                                  err, sizeof err)) {
                sync_active_feed = (int)f;
            } else {
                (void)surface_sync_fail_fetch(f, sync_ticket.req_id,
                                              sync_ticket.cfg_rev,
                                              sync_ticket.link_gen,
                                              ns.link_gen, err);
            }
            return;
        }
        if (f == SURFACE_SYNC_FEED_STOCKS) {
            char err[48] = "no valid stock symbols";
            surface_sync_get_config(&sync_cfg_snap);
            build_stock_jobs(sync_cfg_snap.stocks_symbols);
            if (start_next_stock_job(err, sizeof err)) {
                sync_active_feed = (int)f;
            } else {
                finish_stocks_batch(ns.link_gen, err);
            }
            return;
        }
    #if !SURFACE_EXTERNAL_WIDGETS
    if (f == SURFACE_SYNC_FEED_DENGUE) {
            char err[48] = "dengue fetch failed";
            char norm[8];
            surface_sync_get_config(&sync_cfg_snap);
            memset(&sync_dengue_snap, 0, sizeof sync_dengue_snap);
            if (surface_dengue_valid_postal(sync_cfg_snap.dengue_postal,
                                            strlen(sync_cfg_snap.dengue_postal),
                                            norm)) {
                snprintf(sync_dengue_snap.postal,
                         sizeof sync_dengue_snap.postal, "%s", norm);
            } else {
                snprintf(sync_dengue_snap.postal,
                         sizeof sync_dengue_snap.postal, "119077");
            }
            (void)surface_dengue_sector_lookup(
                sync_dengue_snap.postal,
                &sync_dengue_snap.user_lat_e5,
                &sync_dengue_snap.user_lon_e5,
                sync_dengue_snap.area, sizeof sync_dengue_snap.area);
            dengue_got_geo = 0u;
            dengue_got_nea = 0u;
            dengue_s3_host[0] = '\0';
            dengue_s3_path[0] = '\0';
            dengue_last_err[0] = '\0';
            if (strcmp(dengue_geo_postal, sync_dengue_snap.postal) == 0 &&
                dengue_geo_lat_e5 != 0) {
                sync_dengue_snap.user_lat_e5 = dengue_geo_lat_e5;
                sync_dengue_snap.user_lon_e5 = dengue_geo_lon_e5;
                sync_dengue_snap.exact_geo = 1u;
                if (dengue_geo_area[0] != '\0') {
                    snprintf(sync_dengue_snap.area,
                             sizeof sync_dengue_snap.area, "%s", dengue_geo_area);
                }
                dengue_step = DENGUE_STEP_POLL;
            } else {
                dengue_step = DENGUE_STEP_NOMINATIM;
            }
            if (start_dengue_step(err, sizeof err)) {
                sync_active_feed = (int)f;
            } else {
                finish_dengue_batch(ns.link_gen, err);
            }
            return;
        }
#endif
    }

    /* Trigger one News widget refresh per new READY link once scheduled feeds settle. */
    if (sync_news_link_gen != ns.link_gen) {
        sync_news_link_gen = ns.link_gen;
        if ((uintptr_t)surface_ui_write_news_reload != 0u) {
            (void)surface_ui_write_news_reload("1", 1u);
        }
    }
}

TIKU_PROCESS_THREAD(surface_sync_process, ev, data)
{
    static struct tiku_timer tick_timer;
    static uint8_t fast_timer;

    TIKU_PROCESS_BEGIN();
    surface_sync_vfs_ensure_init();
    fast_timer = 0u;
    tiku_timer_set_event(&tick_timer, SYNC_POLL_IDLE_TICKS);
    for (;;) {
        TIKU_PROCESS_WAIT_EVENT_UNTIL(
            (ev == TIKU_EVENT_TIMER && data == &tick_timer) ||
            ev == TIKU_EVENT_POLL);
        sync_step_once();
        if (ev == TIKU_EVENT_TIMER && data == &tick_timer) {
            int busy = sync_is_busy();
            fast_timer = busy ? 1u : 0u;
            tiku_timer_set_event(&tick_timer,
                                 busy ? SYNC_POLL_BUSY_TICKS
                                      : SYNC_POLL_IDLE_TICKS);
        } else if (!fast_timer && sync_is_busy()) {
            fast_timer = 1u;
            tiku_timer_set_event(&tick_timer, SYNC_POLL_BUSY_TICKS);
        }
    }
    TIKU_PROCESS_END();
}

uint32_t surface_sync_browser_start(const surface_browser_url_t *url)
{
    uint32_t id;

    if (url == NULL || url->host[0] == '\0' ||
        (url->scheme != SURFACE_BROWSER_SCHEME_HTTP &&
         url->scheme != SURFACE_BROWSER_SCHEME_HTTPS)) {
        return 0u;
    }
    surface_sync_service_start();

    tiku_atomic_enter();
    id = ++browser_req.next_id;
    if (id == 0u) id = ++browser_req.next_id;
    browser_req.pending_id = id;
    browser_req.pending_url = *url;
    if (browser_req.active_id != 0u) {
        browser_req.cancel_req = 1u;
    }
    browser_req.status_id = id;
    memset(&browser_req.status, 0, sizeof browser_req.status);
    browser_req.status.req_id = id;
    browser_req.status.state = SURFACE_BROWSER_FETCH_DNS;
    browser_req.status.is_tls =
        (url->scheme == SURFACE_BROWSER_SCHEME_HTTPS) ? 1u : 0u;
    (void)surface_browser_url_format(url, browser_req.status.final_url,
                                     sizeof browser_req.status.final_url);
    tiku_atomic_exit();

    tiku_process_poll(&surface_sync_process);
    return id;
}

void surface_sync_browser_poll(uint32_t req_id,
                               surface_browser_fetch_status_t *out)
{
    if (out == NULL) return;
    tiku_atomic_enter();
    if (req_id != 0u && browser_req.status_id == req_id) {
        *out = browser_req.status;
    } else {
        memset(out, 0, sizeof *out);
        out->req_id = req_id;
        out->state = SURFACE_BROWSER_FETCH_IDLE;
    }
    tiku_atomic_exit();
}

size_t surface_sync_browser_read(uint32_t req_id, uint8_t *buf, size_t cap)
{
    uint32_t head, tail, avail;
    size_t take, first;

    if (req_id == 0u || buf == NULL || cap == 0u) return 0u;

    tiku_atomic_enter();
    if (browser_req.ring_id != req_id || browser_req.status_id != req_id) {
        tiku_atomic_exit();
        return 0u;
    }
    head = browser_req.ring_head;
    tail = browser_req.ring_tail;
    tiku_atomic_exit();

    avail = head - tail;
    if (avail == 0u) return 0u;
    take = cap < (size_t)avail ? cap : (size_t)avail;
    uint32_t pos = tail & APP_HTTP_RING_MASK;
    first = (size_t)(SURFACE_BROWSER_BODY_MAX - pos);
    if (first > take) first = take;
    memcpy(buf, browser_rx_buf + pos, first);
    if (take > first) {
        memcpy(buf + first, browser_rx_buf, take - first);
    }

    tiku_atomic_enter();
    if (browser_req.ring_id == req_id) {
        browser_req.ring_tail = tail + (uint32_t)take;
        /* The last byte of a finished response frees the ring. */
        if (browser_req.active_id != req_id &&
            browser_req.ring_tail == browser_req.ring_head) {
            browser_req.body_unread = 0u;
        }
    } else {
        take = 0u;
    }
    tiku_atomic_exit();

    if (take > 0u) {
        tiku_thread_wake_one(&sync_stream_wq);
        tiku_process_poll(&surface_sync_process);
    }
    return take;
}

void surface_sync_browser_cancel(uint32_t req_id)
{
    tiku_atomic_enter();
    if (req_id == 0u || browser_req.pending_id == req_id) {
        browser_req.pending_id = 0u;
    }
    if (req_id == 0u || browser_req.active_id == req_id) {
        browser_req.cancel_req = 1u;
    }
    if (req_id == 0u || browser_req.status_id == req_id) {
        browser_req.body_unread = 0u;
        if (browser_req.active_id == 0u) browser_req.ring_id = 0u;
        if (browser_req.status.state != SURFACE_BROWSER_FETCH_DONE &&
            browser_req.status.state != SURFACE_BROWSER_FETCH_ERROR) {
            browser_req.status.state = SURFACE_BROWSER_FETCH_IDLE;
        }
    }
    tiku_atomic_exit();
    tiku_process_poll(&surface_sync_process);
}

#if SURFACE_FIXTURE_SOURCE
/** @brief Register a request for the armed fixture to answer or refuse; the
 *         network does not see it.  While it is the latest request, its
 *         status reads as an error whenever the fixture does not answer it.
 *  @return the request's ID. */
static uint32_t app_http_fixture_start(const char *url, uint8_t tls, uint8_t stream)
{
    uint32_t id;
    uint8_t cancel;

    tiku_atomic_enter();
    id = ++app_http_req.next_id;
    if (id == 0u) id = ++app_http_req.next_id;
    app_http_req.pending_id = 0u;
    cancel = app_http_req.active_id != 0u;
    if (cancel) app_http_req.cancel_req = 1u;
    app_http_req.status_id = id;
    app_http_req.no_ring = 1u;
    app_http_req.ring_head = 0u;
    app_http_req.ring_tail = 0u;
    memset(&app_http_req.status, 0, sizeof app_http_req.status);
    app_http_req.status.req_id = id;
    app_http_req.status.state = TIKU_APP_HTTP_ERROR;
    snprintf(app_http_req.status.error, sizeof app_http_req.status.error, "fixture: closed");
    tiku_atomic_exit();
    surface_fixture_start(id, url, tls, stream ? UINT32_MAX : SURFACE_BROWSER_BODY_MAX);
    if (cancel) {
        tiku_thread_wake_one(&sync_stream_wq);
        tiku_process_poll(&surface_sync_process);
    }
    return id;
}

void surface_app_http_drop(void)
{
    tiku_atomic_enter();
    app_http_req.pending_id = 0u;
    if (app_http_req.active_id != 0u) app_http_req.cancel_req = 1u;
    app_http_req.no_ring = 1u;
    if (app_http_req.status_id != 0u && app_http_req.status.state != TIKU_APP_HTTP_ERROR) {
        app_http_req.status.state = TIKU_APP_HTTP_ERROR;
        app_http_req.status.avail_bytes = 0u;
        snprintf(app_http_req.status.error, sizeof app_http_req.status.error, "fixture: armed");
    }
    tiku_atomic_exit();
    tiku_thread_wake_one(&sync_stream_wq);
    tiku_process_poll(&surface_sync_process);
}
#endif

static uint32_t app_http_start_common(const char *url, uint8_t stream)
{
    char host[64];
    char path[APP_HTTP_PATH_MAX];
    uint16_t port = 443u;
    uint8_t tls = 1u;
    uint32_t id;

    if (!app_http_parse_url(url, host, sizeof host, &port, &tls,
                            path, sizeof path)) {
        return 0u;
    }
#if SURFACE_FIXTURE_SOURCE
    if (surface_fixture_armed()) return app_http_fixture_start(url, tls, stream);
#endif
    surface_sync_service_start();

    tiku_atomic_enter();
#if SURFACE_FIXTURE_SOURCE
    /* Arming ends the request registered before it, so one that registers
     * after it must go to the fixture: the check is repeated in the section
     * that registers the request. */
    if (surface_fixture_armed()) {
        tiku_atomic_exit();
        return app_http_fixture_start(url, tls, stream);
    }
    app_http_req.no_ring = 0u;
#endif
    id = ++app_http_req.next_id;
    if (id == 0u) id = ++app_http_req.next_id;
    app_http_req.pending_id = id;
    app_http_req.pending_tls = tls;
    app_http_req.pending_stream = stream;
    app_http_req.pending_port = port;
    snprintf(app_http_req.pending_host, sizeof app_http_req.pending_host,
             "%s", host);
    snprintf(app_http_req.pending_path, sizeof app_http_req.pending_path,
             "%s", path);
    if (app_http_req.active_id != 0u) {
        app_http_req.cancel_req = 1u;
    }
    app_http_req.status_id = id;
    app_http_req.ring_head = 0u;
    app_http_req.ring_tail = 0u;
    memset(&app_http_req.status, 0, sizeof app_http_req.status);
    app_http_req.status.req_id = id;
    app_http_req.status.state = TIKU_APP_HTTP_DNS;
    app_http_req.status.is_tls = tls;
    snprintf(app_http_req.status.final_url, sizeof app_http_req.status.final_url,
             "%s://%.63s%.180s", tls ? "https" : "http", host, path);
    tiku_atomic_exit();

    tiku_thread_wake_one(&sync_stream_wq);
    tiku_process_poll(&surface_sync_process);
    return id;
}

uint32_t tiku_app_http_start(const char *url)
{
    return app_http_start_common(url, 0u);
}

uint32_t tiku_app_http_start_stream(const char *url)
{
    return app_http_start_common(url, 1u);
}

int surface_sync_app_http_busy(void)
{
    int busy;

    tiku_atomic_enter();
    busy = (app_http_req.active_id != 0u || app_http_req.pending_id != 0u)
               ? 1 : 0;
    tiku_atomic_exit();
#if SURFACE_FIXTURE_SOURCE
    /* An answer held for its tag is a request in transfer. */
    if (surface_fixture_busy()) busy = 1;
#endif
    return busy;
}

size_t tiku_app_http_read(uint32_t req_id, void *buf, size_t cap)
{
    uint32_t head, tail, avail;
    size_t take, first;
    uint8_t *dst = (uint8_t *)buf;

    if (req_id == 0u || buf == NULL || cap == 0u) return 0u;
#if SURFACE_FIXTURE_SOURCE
    /* A request the fixture answers is read from its package. */
    if (surface_fixture_body(req_id, buf, cap, &take)) return take;
#endif

    tiku_atomic_enter();
#if SURFACE_FIXTURE_SOURCE
    /* A request the fixture took, or one an arming ended, has no body here:
     * the ring may hold bytes of a response the network path was writing. */
    if (app_http_req.no_ring) {
        tiku_atomic_exit();
        return 0u;
    }
#endif
    if (app_http_req.status_id != req_id) {
        tiku_atomic_exit();
        return 0u;
    }
    head = app_http_req.ring_head;
    tail = app_http_req.ring_tail;
    tiku_atomic_exit();

    avail = head - tail;
    if (avail == 0u) return 0u;
    take = cap < (size_t)avail ? cap : (size_t)avail;
    uint32_t pos = tail & APP_HTTP_RING_MASK;
    first = (size_t)(SURFACE_BROWSER_BODY_MAX - pos);
    if (first > take) first = take;
    memcpy(dst, browser_rx_buf + pos, first);
    if (take > first) {
        memcpy(dst + first, browser_rx_buf, take - first);
    }

    tiku_atomic_enter();
    if (app_http_req.status_id == req_id) {
        app_http_req.ring_tail = tail + (uint32_t)take;
        app_http_req.status.avail_bytes =
            app_http_req.ring_head - app_http_req.ring_tail;
    } else {
        take = 0u;
    }
    tiku_atomic_exit();

    if (take > 0u) {
        tiku_thread_wake_one(&sync_stream_wq);
        tiku_process_poll(&surface_sync_process);
    }
    return take;
}

void tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
{
    if (out == NULL) return;
#if SURFACE_FIXTURE_SOURCE
    if (surface_fixture_status(req_id, out)) return;
#endif
    tiku_atomic_enter();
    if (req_id != 0u && app_http_req.status_id == req_id) {
        *out = app_http_req.status;
    } else {
        memset(out, 0, sizeof *out);
        out->req_id = req_id;
        out->state = TIKU_APP_HTTP_IDLE;
    }
    tiku_atomic_exit();
}

void tiku_app_http_cancel(uint32_t req_id)
{
#if SURFACE_FIXTURE_SOURCE
    surface_fixture_cancel(req_id);
#endif
    tiku_atomic_enter();
    if (req_id == 0u || app_http_req.pending_id == req_id) {
        app_http_req.pending_id = 0u;
    }
    if (req_id == 0u || app_http_req.active_id == req_id) {
        app_http_req.cancel_req = 1u;
    }
    if (req_id == 0u || app_http_req.status_id == req_id) {
        if (app_http_req.status.state != TIKU_APP_HTTP_DONE &&
            app_http_req.status.state != TIKU_APP_HTTP_ERROR) {
            app_http_req.status.state = TIKU_APP_HTTP_IDLE;
        }
    }
    tiku_atomic_exit();
    tiku_thread_wake_one(&sync_stream_wq);
    tiku_process_poll(&surface_sync_process);
}

void surface_sync_service_start(void)
{
    static uint8_t started;
    if (started) return;
    started = 1u;
    surface_sync_vfs_ensure_init();
    tiku_process_start(&surface_sync_process, NULL);
}

#else

uint32_t surface_sync_browser_start(const surface_browser_url_t *url)
{
    (void)url;
    return 0u;
}

void surface_sync_browser_poll(uint32_t req_id,
                               surface_browser_fetch_status_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    out->state = SURFACE_BROWSER_FETCH_ERROR;
    snprintf(out->error, sizeof out->error, "Network unavailable");
}

size_t surface_sync_browser_read(uint32_t req_id, uint8_t *buf, size_t cap)
{
    (void)req_id;
    (void)buf;
    (void)cap;
    return 0u;
}

void surface_sync_browser_cancel(uint32_t req_id)
{
    (void)req_id;
}

uint32_t tiku_app_http_start(const char *url)
{
    (void)url;
    return 0u;
}

uint32_t tiku_app_http_start_stream(const char *url)
{
    (void)url;
    return 0u;
}

size_t tiku_app_http_read(uint32_t req_id, void *buf, size_t cap)
{
    (void)req_id;
    (void)buf;
    (void)cap;
    return 0u;
}

void tiku_app_http_poll(uint32_t req_id, tiku_app_http_status_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    out->req_id = req_id;
    out->state = TIKU_APP_HTTP_ERROR;
    snprintf(out->error, sizeof out->error, "Network unavailable");
}

void tiku_app_http_cancel(uint32_t req_id)
{
    (void)req_id;
}

int surface_sync_app_http_busy(void)
{
    return 0;
}

void surface_sync_service_start(void)
{
}

#endif
