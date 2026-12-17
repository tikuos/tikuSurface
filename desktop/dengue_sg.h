/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * dengue_sg.h - Singapore postal sector lookup, distance math, and bounded
 *               streaming parsers for live NEA Dengue clusters and case counts.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SURFACE_DENGUE_SG_H_
#define SURFACE_DENGUE_SG_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SURFACE_DENGUE_POSTAL_LEN     6u
#define SURFACE_DENGUE_CLUSTERS_MAX   24u
#define SURFACE_DENGUE_LOCALITY_MAX   64u
#define SURFACE_DENGUE_VALID_CLUSTERS 1u
#define SURFACE_DENGUE_VALID_TOTALS   2u
#define SURFACE_DENGUE_VALID_ALL      3u

/** @brief One active Singapore dengue cluster with centroid and distance. */
typedef struct {
    int32_t  lat_e5;
    int32_t  lon_e5;
    uint16_t cases;
    uint32_t dist_m;
    char     locality[SURFACE_DENGUE_LOCALITY_MAX];
} surface_dengue_cluster_t;

/** @brief Complete Singapore dengue snapshot for UI, sync, and VFS. */
typedef struct {
    uint8_t  valid;
    uint8_t  exact_geo;
    char     err[48];
    char     postal[8];
    char     area[32];
    int32_t  user_lat_e5;
    int32_t  user_lon_e5;
    uint16_t active_clusters;
    uint16_t red_clusters;
    uint16_t cluster_cases_total;
    uint16_t cases_now;
    uint16_t cases_prev_week;
    uint32_t cases_year;
    char     week_label[28];
    char     year_label[28];
    char     updated[16];
    uint8_t  cluster_count;
    surface_dengue_cluster_t clusters[SURFACE_DENGUE_CLUSTERS_MAX];
} surface_dengue_snapshot_t;

/** @brief Zero-heap streaming parser for NEA Dengue Clusters GeoJSON. */
typedef struct {
    surface_dengue_snapshot_t *dst;
    int32_t  user_lat_e5;
    int32_t  user_lon_e5;
    int      brace_depth;
    int      bracket_depth;
    uint8_t  in_str;
    uint8_t  esc;
    uint8_t  str_is_key;
    uint8_t  expect_val;
    uint8_t  want_field; /* 0=none, 1=LOCALITY, 2=CASE_SIZE, 3=coordinates */
    uint8_t  in_coords;
    int      coord_bdepth;
    uint8_t  in_num;
    uint8_t  pair_idx;
    char     tok[SURFACE_DENGUE_LOCALITY_MAX];
    size_t   tok_len;
    char     cur_loc[SURFACE_DENGUE_LOCALITY_MAX];
    uint16_t cur_cases;
    int64_t  sum_lat;
    int64_t  sum_lon;
    uint32_t pt_count;
    uint32_t min_dist_m;
    int32_t  pair_lon;
    uint8_t  saw_features;
    uint8_t  err;
} surface_dengue_geo_stream_t;

/** @brief Zero-heap streaming parser for NEA dengue-cases-and-trends HTML. */
typedef struct {
    surface_dengue_snapshot_t *dst;
    uint8_t  got_now;
    uint8_t  got_year;
    uint8_t  got_prev;
    uint8_t  stage; /* 0=scan, 1=weekly_card, 2=total_card, 3=prev_week */
    char     win[1280];
    size_t   win_len;
} surface_dengue_nea_stream_t;

/** @brief Validate a 6-digit Singapore postal code (sectors 01..82, except 74). */
int surface_dengue_valid_postal(const char *raw, size_t len, char out[8]);

/** @brief Look up Singapore postal sector centroid (e5 degrees) and area name. */
int surface_dengue_sector_lookup(const char *postal, int32_t *lat_e5,
                                 int32_t *lon_e5, char *area_out,
                                 size_t area_cap);

/** @brief Compute planar-equatorial distance in meters between two e5 points. */
uint32_t surface_dengue_distance_m(int32_t lat1_e5, int32_t lon1_e5,
                                   int32_t lat2_e5, int32_t lon2_e5);

/** @brief Recompute cluster distances for @p snap's user coordinates and sort. */
void surface_dengue_recompute_distances(surface_dengue_snapshot_t *snap);

/** @brief Seed a Singapore dengue snapshot with baseline NEA data for @p postal. */
void surface_dengue_seed_default(surface_dengue_snapshot_t *out,
                                 const char *postal);

/** @brief Format a distance in meters as "320 m" or "1.4 km". */
void surface_dengue_format_dist(uint32_t dist_m, char *out, size_t cap);

/** @brief Format an unsigned integer with comma grouping (e.g., "3,337"). */
void surface_dengue_format_commas(uint32_t value, char *out, size_t cap);

/** @brief Parse Nominatim JSON response for a Singapore postal code. */
int surface_dengue_parse_nominatim(const uint8_t *raw, size_t len,
                                   int32_t *lat_e5, int32_t *lon_e5,
                                   char *area_out, size_t area_cap);

/** @brief Parse data.gov.sg poll-download JSON and split the HTTPS URL. */
int surface_dengue_parse_poll_download(const uint8_t *raw, size_t len,
                                       char *host_out, size_t host_cap,
                                       char *path_out, size_t path_cap);

/** @brief Initialize streaming NEA GeoJSON cluster scanner. */
void surface_dengue_geo_init(surface_dengue_geo_stream_t *st,
                             int32_t user_lat_e5, int32_t user_lon_e5,
                             surface_dengue_snapshot_t *dst);

/** @brief Feed one body chunk into the streaming NEA GeoJSON cluster scanner. */
void surface_dengue_geo_feed(surface_dengue_geo_stream_t *st,
                             const uint8_t *data, size_t len);

/** @brief Finalize streaming NEA GeoJSON scan; returns 0 on success. */
int surface_dengue_geo_finish(surface_dengue_geo_stream_t *st);

/** @brief Initialize streaming NEA dengue-cases-and-trends HTML scanner. */
void surface_dengue_nea_init(surface_dengue_nea_stream_t *st,
                             surface_dengue_snapshot_t *dst);

/**
 * @brief Feed one HTML body chunk into the NEA cases scanner.
 * @return 1 to keep reading, 0 once weekly, YTD and previous-week figures are found.
 */
int surface_dengue_nea_feed(surface_dengue_nea_stream_t *st,
                            const uint8_t *data, size_t len);

/** @brief Finalize NEA HTML scan; returns 0 if weekly and YTD totals were found. */
int surface_dengue_nea_finish(surface_dengue_nea_stream_t *st);

#ifdef __cplusplus
}
#endif

#endif /* SURFACE_DENGUE_SG_H_ */
