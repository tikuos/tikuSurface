/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * data_sources.h - Data source settings and results
 *
 * Defines the policy, saved records and parsed readings shared by Settings and
 * the desktop widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_DATA_SOURCES_H
#define SURFACE_DATA_SOURCES_H

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#if !SURFACE_EXTERNAL_WIDGETS
#include "../packages/widgets/dengue/dengue_sg.h"
#endif
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SURFACE_SYNC_LOC_MAX      48u
#define SURFACE_SYNC_SYM_MAX      64u
#define SURFACE_SYNC_POSTAL_MAX   8u
#define SURFACE_SYNC_ERR_MAX      64u
#define SURFACE_SYNC_BODY_MAX     4096u
#define SURFACE_SYNC_INTERVAL_MIN 60u
#define SURFACE_SYNC_INTERVAL_MAX 86400u
#define SURFACE_SYNC_INTERVAL_DEF 900u
#define SURFACE_SYNC_CFG_PATH     "/data/sync.cfg"

typedef enum {
    SURFACE_SYNC_SRC_NONE     = 0,
    SURFACE_SYNC_SRC_INTERNET = 1,
    SURFACE_SYNC_SRC_AGENT    = 2,
    SURFACE_SYNC_SRC_MANUAL   = 3
} surface_sync_source_t;

typedef enum {
    SURFACE_SYNC_MODE_INHERIT  = 0,
    SURFACE_SYNC_MODE_INTERNET = 1,
    SURFACE_SYNC_MODE_AGENT    = 2,
    SURFACE_SYNC_MODE_MANUAL   = 3
} surface_sync_feed_mode_t;

typedef enum {
    SURFACE_SYNC_FEED_WEATHER = 0,
    SURFACE_SYNC_FEED_STOCKS  = 1,
    SURFACE_SYNC_FEED_DENGUE  = 2,
    SURFACE_SYNC_FEED_COUNT   = 3
} surface_sync_feed_t;

typedef enum {
    SURFACE_SYNC_ST_IDLE     = 0,
    SURFACE_SYNC_ST_FETCHING = 1,
    SURFACE_SYNC_ST_PARSING  = 2,
    SURFACE_SYNC_ST_OK       = 3,
    SURFACE_SYNC_ST_ERROR    = 4
} surface_sync_state_t;

typedef enum {
    SURFACE_SYNC_OK       = 0,
    SURFACE_SYNC_EINVAL   = -1,
    SURFACE_SYNC_EACCES   = -2,
    SURFACE_SYNC_EBUSY    = -3,
    SURFACE_SYNC_STALE    = -4,
    SURFACE_SYNC_NO_TIME  = -5,
    SURFACE_SYNC_OFFLINE  = -6,
    SURFACE_SYNC_BAD_DATA = -7
} surface_sync_rc_t;

typedef struct {
    uint8_t  global_mode;   /**< SURFACE_SYNC_SRC_INTERNET..MANUAL */
    uint8_t  feed_mode[SURFACE_SYNC_FEED_COUNT];   /**< INHERIT..MANUAL */
    uint32_t interval_sec;   /**< 0 = manual-only, or 60..86400 */
    char     weather_location[SURFACE_SYNC_LOC_MAX];
    char     stocks_symbols[SURFACE_SYNC_SYM_MAX];
    char     dengue_postal[SURFACE_SYNC_POSTAL_MAX];
} surface_sync_config_t;

typedef struct {
    uint8_t  mode;   /**< configured per-feed mode */
    uint8_t  effective_mode;        /**< resolved INTERNET/AGENT/MANUAL */
    uint8_t  state;   /**< surface_sync_state_t */
    uint8_t  last_source;           /**< surface_sync_source_t */
    uint32_t seq;   /**< monotonic publication sequence */
    uint32_t last_success_epoch;    /**< UTC epoch of last valid snapshot */
    uint32_t last_success_mono_s;   /**< monotonic seconds of last valid snapshot */
    uint32_t inflight_req_id;
    uint32_t inflight_cfg_rev;
    uint32_t inflight_link_gen;
    uint32_t stale_discards;
    char     last_error[SURFACE_SYNC_ERR_MAX];
} surface_sync_feed_status_t;

typedef struct {
    uint8_t valid;
    char    err[48];
    char    city[32];
    int     temp_c;
    int     feels_c;
    int     high_c;
    int     low_c;
    char    condition[20];
    int     humidity;
    int     wind_kmh;
    char    updated[16];
    char    forecast[128];
    char    hourly[160];
} surface_weather_snapshot_t;

typedef struct {
    uint8_t valid;
    char    err[48];
    char    title[32];
    char    status[32];
    char    indices[128];
    char    watchlist[256];
} surface_stocks_snapshot_t;

typedef struct {
    uint32_t req_id;
    uint32_t cfg_rev;
    uint32_t link_gen;
    uint8_t  feed;
    char     host[64];
    char     path[320];
} surface_sync_fetch_ticket_t;

typedef struct {
    void (*notify_vfs)(const char *path);
    int  (*apply_weather)(const surface_weather_snapshot_t *snap);
    int  (*apply_stocks)(const surface_stocks_snapshot_t *snap);
#if !SURFACE_EXTERNAL_WIDGETS
    int  (*apply_dengue)(const surface_dengue_snapshot_t *snap);
#endif
    int  (*persist_save)(const uint8_t *buf, size_t len);
    int  (*persist_load)(uint8_t *buf, size_t cap, size_t *out_len);
    uint32_t (*now_epoch)(void);
    uint32_t (*now_mono_s)(void);
} surface_sync_hooks_t;

/* Lifecycle and hooks. */
void surface_sync_init(const surface_sync_hooks_t *hooks);
void surface_sync_reset(void);

/* Name codecs. */
const char *surface_sync_source_name(uint8_t src);
const char *surface_sync_feed_mode_name(uint8_t mode);
const char *surface_sync_state_name(uint8_t state);
int surface_sync_parse_global_mode(const char *s, size_t len, uint8_t *out);
int surface_sync_parse_feed_mode(const char *s, size_t len, uint8_t *out);

/* Configuration getters & setters (bump config_rev and persist on change). */
void surface_sync_get_config(surface_sync_config_t *out);
uint32_t surface_sync_config_rev(void);
uint8_t surface_sync_effective_mode(surface_sync_feed_t feed);
void surface_sync_get_feed_status(surface_sync_feed_t feed,
                                  surface_sync_feed_status_t *out);
uint32_t surface_sync_feed_age_sec(surface_sync_feed_t feed, uint32_t now_mono_s);

int surface_sync_set_global_mode(uint8_t mode);
int surface_sync_set_feed_mode(surface_sync_feed_t feed, uint8_t mode);
int surface_sync_set_interval(uint32_t interval_sec);
int surface_sync_set_weather_location(const char *loc, size_t len);
int surface_sync_set_stocks_symbols(const char *syms, size_t len);
int surface_sync_set_dengue_postal(const char *postal, size_t len);

/* Persistence codec (magic + version + CRC32). */
size_t surface_sync_config_encode(const surface_sync_config_t *cfg,
                                  uint8_t *out, size_t cap);
int surface_sync_config_decode(const uint8_t *in, size_t len,
                               surface_sync_config_t *out);

/* Producer gating for direct VFS / agent / manual writes to Weather & Stocks. */
int surface_sync_allow_producer(surface_sync_feed_t feed,
                                surface_sync_source_t producer);
void surface_sync_note_direct_write(surface_sync_feed_t feed,
                                    surface_sync_source_t producer);

/* Kernel-owner Internet fetch lifecycle & 4-way publication gate. */
int surface_sync_request_refresh(surface_sync_feed_t feed);
int surface_sync_refresh_due(surface_sync_feed_t feed, uint32_t now_mono_s);
int surface_sync_begin_fetch(surface_sync_feed_t feed,
                             uint32_t link_gen,
                             int rtc_synced,
                             surface_sync_fetch_ticket_t *out_ticket);
void surface_sync_mark_parsing(surface_sync_feed_t feed, uint32_t req_id);
int surface_sync_commit_weather(const surface_weather_snapshot_t *snap,
                                uint32_t req_id, uint32_t cfg_rev,
                                uint32_t link_gen, uint32_t current_link_gen);
int surface_sync_commit_stocks(const surface_stocks_snapshot_t *snap,
                               uint32_t req_id, uint32_t cfg_rev,
                               uint32_t link_gen, uint32_t current_link_gen);
#if !SURFACE_EXTERNAL_WIDGETS
int surface_sync_commit_dengue(const surface_dengue_snapshot_t *snap,
                               uint32_t req_id, uint32_t cfg_rev,
                               uint32_t link_gen, uint32_t current_link_gen);
#endif
int surface_sync_fail_fetch(surface_sync_feed_t feed,
                            uint32_t req_id, uint32_t cfg_rev,
                            uint32_t link_gen, uint32_t current_link_gen,
                            const char *err_msg);
void surface_sync_cancel_inflight(surface_sync_feed_t feed, const char *reason);

typedef struct {
    uint32_t epoch;   /**< Frame generation time in UTC seconds. */
    char id[48];      /**< RainViewer tile identifier. */
} surface_radar_frame_t;

/** @brief Select the newest observed radar frame. Return zero on invalid input. */
int surface_sync_parse_radar(const uint8_t *raw, size_t len,
                             surface_radar_frame_t *out);

/* Pure worker JSON parsers over bounded response copies (no kernel/VFS calls). */
int surface_sync_parse_weather_json(const uint8_t *raw, size_t len,
                                    const char *default_location,
                                    surface_weather_snapshot_t *out);
int surface_sync_parse_stocks_json(const uint8_t *raw, size_t len,
                                   surface_stocks_snapshot_t *out);
int surface_sync_parse_yahoo_chart_json(const uint8_t *raw, size_t len,
                                        const char *display_sym,
                                        char *entry_out, size_t entry_cap);

/* Build HTTPS host + path for a feed's configured location/symbols. */
int surface_sync_build_feed_url(surface_sync_feed_t feed,
                                char *host_out, size_t host_cap,
                                char *path_out, size_t path_cap);
int surface_sync_build_stock_symbol_url(const char *symbol,
                                        char *host_out, size_t host_cap,
                                        char *path_out, size_t path_cap);
#if !SURFACE_EXTERNAL_WIDGETS
int surface_sync_build_dengue_nominatim_url(const char *postal,
                                            char *host_out, size_t host_cap,
                                            char *path_out, size_t path_cap);
int surface_sync_build_dengue_poll_url(char *host_out, size_t host_cap,
                                       char *path_out, size_t path_cap);
int surface_sync_build_dengue_nea_url(char *host_out, size_t host_cap,
                                      char *path_out, size_t path_cap);
#endif

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_DATA_SOURCES_H */
