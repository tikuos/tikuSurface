/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * dengue_sg.c - Singapore 82-sector postal centroid lookup, distance math,
 *               and zero-heap streaming parsers for live NEA Dengue data.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "dengue_sg.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int32_t     lat_e5;
    int32_t     lon_e5;
    const char *area;
} sg_sector_t;

/*
 * Official SingPost/URA Singapore 2-digit postal sector table (01..82).
 * Index 0 is unused; sector 74 is unallocated.  Coordinates are sector
 * centroids in 1e-5 degrees (lat_e5, lon_e5) for instant offline fallback.
 */
static const sg_sector_t sg_sectors[83] = {
    [1]  = { 128320, 10385150, "Raffles Place" },
    [2]  = { 128050, 10384900, "Marina Bay" },
    [3]  = { 128940, 10385850, "Marina Centre" },
    [4]  = { 128380, 10385120, "Boat Quay" },
    [5]  = { 128420, 10384380, "Chinatown" },
    [6]  = { 127890, 10384820, "Shenton Way" },
    [7]  = { 127640, 10384580, "Tanjong Pagar" },
    [8]  = { 127850, 10384150, "Outram" },
    [9]  = { 126550, 10382150, "HarbourFront" },
    [10] = { 127350, 10380900, "Telok Blangah" },
    [11] = { 129450, 10377600, "Kent Ridge" },
    [12] = { 131350, 10376450, "Clementi" },
    [13] = { 130650, 10379050, "Buona Vista" },
    [14] = { 129450, 10380550, "Queenstown" },
    [15] = { 128800, 10381650, "Redhill" },
    [16] = { 128550, 10382950, "Tiong Bahru" },
    [17] = { 129150, 10385050, "City Hall" },
    [18] = { 129950, 10385450, "Bugis" },
    [19] = { 130250, 10386150, "Beach Road" },
    [20] = { 130850, 10385650, "Little India" },
    [21] = { 131250, 10385350, "Farrer Park" },
    [22] = { 130050, 10384050, "Orchard" },
    [23] = { 130150, 10383650, "River Valley" },
    [24] = { 129850, 10382350, "Tanglin" },
    [25] = { 131550, 10381850, "Bukit Timah" },
    [26] = { 132350, 10380650, "Sixth Avenue" },
    [27] = { 131150, 10379450, "Holland" },
    [28] = { 132650, 10381250, "Watten Estate" },
    [29] = { 133150, 10383650, "Thomson" },
    [30] = { 132050, 10384350, "Novena" },
    [31] = { 133450, 10384850, "Toa Payoh" },
    [32] = { 132550, 10385150, "Balestier" },
    [33] = { 132150, 10386250, "Kallang" },
    [34] = { 132850, 10387550, "MacPherson" },
    [35] = { 133250, 10386750, "Potong Pasir" },
    [36] = { 133650, 10387650, "Bartley" },
    [37] = { 132550, 10388550, "Aljunied" },
    [38] = { 131350, 10387850, "Geylang" },
    [39] = { 130850, 10388450, "Mountbatten" },
    [40] = { 131850, 10389350, "Paya Lebar" },
    [41] = { 132150, 10390650, "Eunos" },
    [42] = { 130750, 10390550, "Katong" },
    [43] = { 130150, 10389550, "Amber Road" },
    [44] = { 130250, 10390750, "Marine Parade" },
    [45] = { 131150, 10392350, "Siglap" },
    [46] = { 132450, 10393250, "Bedok" },
    [47] = { 133250, 10392350, "Bedok North" },
    [48] = { 133550, 10395850, "Expo" },
    [49] = { 137250, 10398150, "Loyang" },
    [50] = { 136550, 10397850, "Changi" },
    [51] = { 137350, 10394950, "Pasir Ris" },
    [52] = { 135350, 10394450, "Tampines" },
    [53] = { 136150, 10388950, "Hougang" },
    [54] = { 139150, 10389550, "Sengkang" },
    [55] = { 136350, 10386650, "Serangoon" },
    [56] = { 137150, 10384550, "Ang Mo Kio" },
    [57] = { 135250, 10383850, "Bishan" },
    [58] = { 133950, 10377650, "Upper Bt Timah" },
    [59] = { 133550, 10377250, "Clementi Park" },
    [60] = { 133350, 10374250, "Jurong East" },
    [61] = { 133650, 10372350, "Taman Jurong" },
    [62] = { 132250, 10370650, "Boon Lay" },
    [63] = { 133150, 10366550, "Tuas" },
    [64] = { 134350, 10370550, "Jurong West" },
    [65] = { 135050, 10375150, "Bukit Batok" },
    [66] = { 136150, 10376450, "Hillview" },
    [67] = { 137850, 10376650, "Bukit Panjang" },
    [68] = { 138550, 10374450, "Choa Chu Kang" },
    [69] = { 139550, 10371550, "Tengah" },
    [70] = { 141050, 10371850, "Lim Chu Kang" },
    [71] = { 142250, 10371650, "Kranji West" },
    [72] = { 142550, 10375650, "Kranji" },
    [73] = { 143850, 10378650, "Woodlands" },
    [75] = { 144950, 10382050, "Sembawang" },
    [76] = { 142850, 10383550, "Yishun" },
    [77] = { 139850, 10381950, "Springleaf" },
    [78] = { 138750, 10382950, "Upper Thomson" },
    [79] = { 139550, 10387450, "Seletar" },
    [80] = { 138350, 10387150, "Yio Chu Kang" },
    [81] = { 135850, 10398950, "Changi Airport" },
    [82] = { 140450, 10390250, "Punggol" }
};

int surface_dengue_valid_postal(const char *raw, size_t len, char out[8])
{
    size_t st = 0u, end = len;
    int sector;

    if (raw == NULL) return 0;
    while (st < end && (raw[st] == ' ' || raw[st] == '\t' ||
                        raw[st] == '\r' || raw[st] == '\n')) {
        st++;
    }
    while (end > st && (raw[end - 1u] == ' ' || raw[end - 1u] == '\t' ||
                        raw[end - 1u] == '\r' || raw[end - 1u] == '\n')) {
        end--;
    }
    if (end - st != SURFACE_DENGUE_POSTAL_LEN) return 0;
    for (size_t i = 0u; i < SURFACE_DENGUE_POSTAL_LEN; i++) {
        if (!isdigit((unsigned char)raw[st + i])) return 0;
    }
    sector = (raw[st] - '0') * 10 + (raw[st + 1u] - '0');
    if (sector < 1 || sector > 82 || sg_sectors[sector].area == NULL) {
        return 0;
    }
    if (out != NULL) {
        memcpy(out, raw + st, SURFACE_DENGUE_POSTAL_LEN);
        out[SURFACE_DENGUE_POSTAL_LEN] = '\0';
    }
    return 1;
}

int surface_dengue_sector_lookup(const char *postal, int32_t *lat_e5,
                                 int32_t *lon_e5, char *area_out,
                                 size_t area_cap)
{
    char norm[8];
    int sector;

    if (postal == NULL || !surface_dengue_valid_postal(postal, strlen(postal), norm)) {
        return 0;
    }
    sector = (norm[0] - '0') * 10 + (norm[1] - '0');
    if (lat_e5 != NULL) *lat_e5 = sg_sectors[sector].lat_e5;
    if (lon_e5 != NULL) *lon_e5 = sg_sectors[sector].lon_e5;
    if (area_out != NULL && area_cap > 0u) {
        snprintf(area_out, area_cap, "%s", sg_sectors[sector].area);
    }
    return 1;
}

static uint32_t dengue_isqrt64(uint64_t n)
{
    uint64_t res = 0u;
    uint64_t bit = (uint64_t)1u << 62;

    while (bit > n) bit >>= 2;
    while (bit != 0u) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

uint32_t surface_dengue_distance_m(int32_t lat1_e5, int32_t lon1_e5,
                                   int32_t lat2_e5, int32_t lon2_e5)
{
    /*
     * Singapore spans ~1.15N..1.47N, where 1 deg lat = 110,574 m and
     * 1 deg lon = 111,320 * cos(1.35 deg) = 111,289 m.  Planar Euclidean
     * distance in decimeters avoids floating-point library helpers while
     * matching meters across the entire island.
     */
    uint32_t dlat = (lat2_e5 >= lat1_e5)
                        ? (uint32_t)(lat2_e5 - lat1_e5)
                        : (uint32_t)(lat1_e5 - lat2_e5);
    uint32_t dlon = (lon2_e5 >= lon1_e5)
                        ? (uint32_t)(lon2_e5 - lon1_e5)
                        : (uint32_t)(lon1_e5 - lon2_e5);
    uint32_t dlat_dm, dlon_dm, dm, m;

    if (dlat > 200000u) dlat = 200000u;
    if (dlon > 200000u) dlon = 200000u;
    dlat_dm = (dlat * 11057u + 500u) / 1000u;
    dlon_dm = (dlon * 11129u + 500u) / 1000u;
    dm = dengue_isqrt64((uint64_t)dlat_dm * (uint64_t)dlat_dm +
                        (uint64_t)dlon_dm * (uint64_t)dlon_dm);
    m = (dm + 5u) / 10u;
    return m > 200000u ? 200000u : m;
}

void surface_dengue_recompute_distances(surface_dengue_snapshot_t *snap)
{
    if (snap == NULL) return;
    if (snap->cluster_count > SURFACE_DENGUE_CLUSTERS_MAX) {
        snap->cluster_count = SURFACE_DENGUE_CLUSTERS_MAX;
    }
    for (unsigned i = 0u; i < snap->cluster_count; i++) {
        snap->clusters[i].dist_m = surface_dengue_distance_m(
            snap->user_lat_e5, snap->user_lon_e5,
            snap->clusters[i].lat_e5, snap->clusters[i].lon_e5);
    }
    /* Insertion sort nearest-first (tie-break by larger case count). */
    for (unsigned i = 1u; i < snap->cluster_count; i++) {
        surface_dengue_cluster_t key = snap->clusters[i];
        unsigned j = i;
        while (j > 0u &&
               (snap->clusters[j - 1u].dist_m > key.dist_m ||
                (snap->clusters[j - 1u].dist_m == key.dist_m &&
                 snap->clusters[j - 1u].cases < key.cases))) {
            snap->clusters[j] = snap->clusters[j - 1u];
            j--;
        }
        snap->clusters[j] = key;
    }
}

void surface_dengue_format_dist(uint32_t dist_m, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) return;
    if (dist_m < 1000u) {
        snprintf(out, cap, "%lu m", (unsigned long)dist_m);
    } else {
        uint32_t tenths = (dist_m + 50u) / 100u;
        snprintf(out, cap, "%lu.%lu km",
                 (unsigned long)(tenths / 10u),
                 (unsigned long)(tenths % 10u));
    }
}

void surface_dengue_format_commas(uint32_t value, char *out, size_t cap)
{
    char rev[20];
    size_t n = 0u, out_i = 0u;
    unsigned digits = 0u;

    if (out == NULL || cap == 0u) return;
    if (value == 0u) {
        snprintf(out, cap, "0");
        return;
    }
    while (value > 0u && n < sizeof rev) {
        if (digits > 0u && (digits % 3u) == 0u) {
            rev[n++] = ',';
        }
        rev[n++] = (char)('0' + (value % 10u));
        value /= 10u;
        digits++;
    }
    while (n > 0u && out_i + 1u < cap) {
        out[out_i++] = rev[--n];
    }
    out[out_i] = '\0';
}

void surface_dengue_seed_default(surface_dengue_snapshot_t *out,
                                 const char *postal)
{
    /* Seeded from NEA Singapore clusters and bulletin (Dec 2026) for offline use. */
    static const struct {
        int32_t lat_e5;
        int32_t lon_e5;
        uint16_t cases;
        const char *loc;
    } seed[] = {
        { 137990, 10383740, 22u, "Ang Mo Kio Ave 4 (Blk 609-616) / Ave 5" },
        { 137740, 10383380, 19u, "Ang Mo Kio Ave 2 / Thomson Cl" },
        { 136700, 10386580, 13u, "Cowdray Ave / Kensington Pk Rd" },
        { 135470, 10375990,  7u, "Hillview Ave (Merawoods) / Hillview Cres" },
        { 145290, 10379790,  6u, "Woodlands Ind Pk E1, E3, E5, E7" },
        { 138360, 10386030,  5u, "Mimosa Dr, Ter / Saraca Ter" },
        { 135210, 10388180,  4u, "Hougang St 11 (The Minton) / Lor Ah Soo" },
        { 137140, 10383940,  4u, "Ang Mo Kio Ave 3 (Blk 102, 131)" },
        { 134010, 10372100,  3u, "Kang Ching Rd (Blk 339D, 342A, 346)" },
        { 137340, 10385040,  3u, "Ang Mo Kio Ave 5 (Blk 521) / Ave 8" },
        { 137890, 10384100,  3u, "Ang Mo Kio Ave 4 (Blk 631, 644)" },
        { 134940, 10384380,  2u, "Clover Rise" },
        { 132240, 10387040,  2u, "Geylang Bahru (Blk 57, 68)" },
        { 132140, 10373070,  2u, "Jln Papan" },
        { 130090, 10389810,  2u, "Amber Gdns (One Amber)" },
        { 137170, 10394570,  2u, "Pasir Ris Gr (Coco Palms)" }
    };
    char norm[8];

    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    if (postal != NULL && surface_dengue_valid_postal(postal, strlen(postal), norm)) {
        snprintf(out->postal, sizeof out->postal, "%s", norm);
    } else {
        snprintf(out->postal, sizeof out->postal, "119077");
    }
    (void)surface_dengue_sector_lookup(out->postal, &out->user_lat_e5,
                                       &out->user_lon_e5, out->area,
                                       sizeof out->area);
    out->active_clusters = (uint16_t)(sizeof seed / sizeof seed[0]);
    out->red_clusters = 3u;
    out->cluster_cases_total = 0u;
    out->cases_now = 48u;
    out->cases_prev_week = 112u;
    out->cases_year = 3337u;
    snprintf(out->week_label, sizeof out->week_label, "13 to 16 Dec 2026");
    snprintf(out->year_label, sizeof out->year_label, "First 49 E-weeks");
    snprintf(out->updated, sizeof out->updated, "NEA");
    out->cluster_count = (uint8_t)(sizeof seed / sizeof seed[0]);
    for (unsigned i = 0u; i < out->cluster_count; i++) {
        out->clusters[i].lat_e5 = seed[i].lat_e5;
        out->clusters[i].lon_e5 = seed[i].lon_e5;
        out->clusters[i].cases = seed[i].cases;
        out->cluster_cases_total = (uint16_t)(out->cluster_cases_total + seed[i].cases);
        snprintf(out->clusters[i].locality, sizeof out->clusters[i].locality,
                 "%s", seed[i].loc);
    }
    surface_dengue_recompute_distances(out);
    out->valid = SURFACE_DENGUE_VALID_ALL;
}

/*---------------------------------------------------------------------------*/
/* DECIMAL PARSERS & BOUNDED JSON EXTRACTORS                                 */
/*---------------------------------------------------------------------------*/

static int parse_fixed_e5(const char *s, const char *end, int32_t *out)
{
    int neg = 0;
    int64_t whole = 0, frac = 0;
    int frac_d = 0;
    const char *p = s;

    if (p == NULL || p >= end) return 0;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '"')) p++;
    if (p >= end) return 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }
    if (p >= end || !isdigit((unsigned char)*p)) return 0;
    while (p < end && isdigit((unsigned char)*p)) {
        if (whole > 20000) return 0;
        whole = whole * 10 + (*p - '0');
        p++;
    }
    if (p < end && *p == '.') {
        p++;
        int round_up = 0;
        while (p < end && isdigit((unsigned char)*p)) {
            if (frac_d < 5) {
                frac = frac * 10 + (*p - '0');
                frac_d++;
            } else if (frac_d == 5) {
                if (*p >= '5') round_up = 1;
                frac_d++;
            }
            p++;
        }
        while (frac_d < 5) {
            frac *= 10;
            frac_d++;
        }
        frac += round_up;
    }
    int64_t v = whole * 100000 + frac;
    *out = (int32_t)(neg ? -v : v);
    return 1;
}

static const char *find_json_key(const char *buf, const char *end, const char *key)
{
    size_t klen = strlen(key);
    const char *p = buf;
    int in_str = 0, esc = 0;

    while (p < end) {
        char c = *p;
        if (in_str) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') in_str = 0;
            p++;
            continue;
        }
        if (c == '"') {
            const char *s = p + 1;
            const char *q = s;
            while (q < end && *q != '"') {
                if (*q == '\\' && q + 1 < end) q += 2;
                else q++;
            }
            if (q >= end) return NULL;
            if ((size_t)(q - s) == klen && memcmp(s, key, klen) == 0) {
                const char *v = q + 1;
                while (v < end && (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n')) v++;
                if (v < end && *v == ':') {
                    v++;
                    while (v < end && (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n')) v++;
                    return v;
                }
            }
            p = q + 1;
            continue;
        }
        p++;
    }
    return NULL;
}

static int parse_json_str(const char *v, const char *end, char *out, size_t cap)
{
    size_t n = 0u;
    const char *p = v;

    if (p == NULL || p >= end || *p != '"' || out == NULL || cap == 0u) return 0;
    p++;
    while (p < end && *p != '"') {
        char ch = *p++;
        if (ch == '\\') {
            if (p >= end) return 0;
            char e = *p++;
            if (e == '"' || e == '\\' || e == '/') ch = e;
            else if (e == 'n' || e == 'r' || e == 't') ch = ' ';
            else ch = e;
        }
        if (n + 1u < cap && (unsigned char)ch >= 0x20u && (unsigned char)ch < 0x7fu) {
            out[n++] = ch;
        }
    }
    if (p >= end || *p != '"') return 0;
    while (n > 0u && out[n - 1u] == ' ') n--;
    out[n] = '\0';
    return 1;
}

int surface_dengue_parse_nominatim(const uint8_t *raw, size_t len,
                                   int32_t *lat_e5, int32_t *lon_e5,
                                   char *area_out, size_t area_cap)
{
    const char *buf, *end, *v;
    int32_t lat = 0, lon = 0;

    if (raw == NULL || len < 10u || lat_e5 == NULL || lon_e5 == NULL) {
        return -1;
    }
    buf = (const char *)raw;
    end = buf + len;
    v = find_json_key(buf, end, "lat");
    if (v == NULL || !parse_fixed_e5(v, end, &lat)) return -1;
    v = find_json_key(buf, end, "lon");
    if (v == NULL || !parse_fixed_e5(v, end, &lon)) return -1;
    /* Verify coordinate lies within Singapore bounds. */
    if (lat < 110000 || lat > 152000 || lon < 10355000 || lon > 10415000) {
        return -1;
    }
    *lat_e5 = lat;
    *lon_e5 = lon;

    if (area_out != NULL && area_cap > 0u) {
        char disp[128];
        v = find_json_key(buf, end, "display_name");
        if (v != NULL && parse_json_str(v, end, disp, sizeof disp)) {
            /* Nominatim display_name: "119077, Queenstown, Central Region, Singapore" */
            const char *c1 = strchr(disp, ',');
            if (c1 != NULL) {
                c1++;
                while (*c1 == ' ') c1++;
                const char *c2 = strchr(c1, ',');
                size_t alen = c2 ? (size_t)(c2 - c1) : strlen(c1);
                while (alen > 0u && c1[alen - 1u] == ' ') alen--;
                if (alen > 0u && strcmp(c1, "Singapore") != 0) {
                    if (alen >= area_cap) alen = area_cap - 1u;
                    memcpy(area_out, c1, alen);
                    area_out[alen] = '\0';
                }
            }
        }
    }
    return 0;
}

int surface_dengue_parse_poll_download(const uint8_t *raw, size_t len,
                                       char *host_out, size_t host_cap,
                                       char *path_out, size_t path_cap)
{
    const char *buf, *end, *v;
    const char *p, *slash;
    char url[2304];

    if (raw == NULL || len < 16u || host_out == NULL || path_out == NULL ||
        host_cap < 16u || path_cap < 32u) {
        return -1;
    }
    buf = (const char *)raw;
    end = buf + len;
    v = find_json_key(buf, end, "url");
    if (v == NULL || !parse_json_str(v, end, url, sizeof url)) {
        return -1;
    }
    if (strncmp(url, "https://", 8u) != 0) {
        return -1;
    }
    p = url + 8;
    slash = strchr(p, '/');
    if (slash == NULL || slash == p) return -1;
    size_t hlen = (size_t)(slash - p);
    size_t plen = strlen(slash);
    if (hlen >= host_cap || plen >= path_cap) return -1;
    memcpy(host_out, p, hlen);
    host_out[hlen] = '\0';
    memcpy(path_out, slash, plen + 1u);
    return 0;
}

/*---------------------------------------------------------------------------*/
/* ZERO-HEAP STREAMING NEA GEOJSON CLUSTER SCANNER                           */
/*---------------------------------------------------------------------------*/

static void geo_reset_feature(surface_dengue_geo_stream_t *st)
{
    st->cur_loc[0] = '\0';
    st->cur_cases = 0u;
    st->sum_lat = 0;
    st->sum_lon = 0;
    st->pt_count = 0u;
    st->min_dist_m = 0xffffffffu;
    st->in_coords = 0u;
    st->pair_idx = 0u;
    st->want_field = 0u;
}

static void geo_insert_cluster(surface_dengue_snapshot_t *dst,
                               int32_t lat_e5, int32_t lon_e5,
                               uint16_t cases, uint32_t dist_m,
                               const char *loc)
{
    unsigned pos = dst->cluster_count;

    if (pos < SURFACE_DENGUE_CLUSTERS_MAX) {
        dst->cluster_count++;
    } else if (dist_m >= dst->clusters[SURFACE_DENGUE_CLUSTERS_MAX - 1u].dist_m) {
        return;
    } else {
        pos = SURFACE_DENGUE_CLUSTERS_MAX - 1u;
    }
    while (pos > 0u &&
           (dst->clusters[pos - 1u].dist_m > dist_m ||
            (dst->clusters[pos - 1u].dist_m == dist_m &&
             dst->clusters[pos - 1u].cases < cases))) {
        dst->clusters[pos] = dst->clusters[pos - 1u];
        pos--;
    }
    dst->clusters[pos].lat_e5 = lat_e5;
    dst->clusters[pos].lon_e5 = lon_e5;
    dst->clusters[pos].cases = cases;
    dst->clusters[pos].dist_m = dist_m;
    snprintf(dst->clusters[pos].locality, sizeof dst->clusters[pos].locality,
             "%s", loc[0] ? loc : "Active Cluster");
}

static int32_t dengue_div_s64_u32(int64_t num, uint32_t den)
{
    uint64_t a, d, q = 0u;
    int neg = 0;

    if (den == 0u) return 0;
    if (num < 0) {
        neg = 1;
        a = (uint64_t)(-(num + 1)) + 1u;
    } else {
        a = (uint64_t)num;
    }
    d = den;
    int shift = 0;
    while ((d << 1) <= a && shift < 63) {
        d <<= 1;
        shift++;
    }
    while (shift >= 0) {
        q <<= 1;
        if (a >= d) {
            a -= d;
            q |= 1u;
        }
        d >>= 1;
        shift--;
    }
    return neg ? -(int32_t)q : (int32_t)q;
}

static void geo_commit_feature(surface_dengue_geo_stream_t *st)
{
    if (st->dst == NULL || st->pt_count == 0u || st->cur_loc[0] == '\0') {
        geo_reset_feature(st);
        return;
    }
    int32_t clat = dengue_div_s64_u32(st->sum_lat, st->pt_count);
    int32_t clon = dengue_div_s64_u32(st->sum_lon, st->pt_count);
    uint32_t cdist = surface_dengue_distance_m(st->user_lat_e5, st->user_lon_e5,
                                               clat, clon);
    uint32_t best = (st->min_dist_m < cdist) ? st->min_dist_m : cdist;

    st->dst->active_clusters++;
    if (st->cur_cases >= 10u) {
        st->dst->red_clusters++;
    }
    st->dst->cluster_cases_total =
        (uint16_t)(st->dst->cluster_cases_total + st->cur_cases);
    geo_insert_cluster(st->dst, clat, clon, st->cur_cases, best, st->cur_loc);
    geo_reset_feature(st);
}

static void geo_finish_number(surface_dengue_geo_stream_t *st)
{
    if (!st->in_num) return;
    st->in_num = 0u;
    st->tok[st->tok_len] = '\0';

    if (st->want_field == 2u) {
        unsigned long v = strtoul(st->tok, NULL, 10);
        if (v > 65535u) v = 65535u;
        st->cur_cases = (uint16_t)v;
        st->want_field = 0u;
    } else if (st->in_coords) {
        int32_t val_e5 = 0;
        if (parse_fixed_e5(st->tok, st->tok + st->tok_len, &val_e5)) {
            if (st->pair_idx == 0u) {
                st->pair_lon = val_e5;
                st->pair_idx = 1u;
            } else if (st->pair_idx == 1u) {
                int32_t lat = val_e5;
                int32_t lon = st->pair_lon;
                st->pair_idx = 2u;
                if (lat >= 105000 && lat <= 155000 &&
                    lon >= 10350000 && lon <= 10420000) {
                    uint32_t d = surface_dengue_distance_m(
                        st->user_lat_e5, st->user_lon_e5, lat, lon);
                    st->sum_lat += lat;
                    st->sum_lon += lon;
                    st->pt_count++;
                    if (d < st->min_dist_m) st->min_dist_m = d;
                }
            }
        }
    }
    st->tok_len = 0u;
}

void surface_dengue_geo_init(surface_dengue_geo_stream_t *st,
                             int32_t user_lat_e5, int32_t user_lon_e5,
                             surface_dengue_snapshot_t *dst)
{
    if (st == NULL) return;
    memset(st, 0, sizeof *st);
    st->dst = dst;
    st->user_lat_e5 = user_lat_e5;
    st->user_lon_e5 = user_lon_e5;
    if (dst != NULL) {
        dst->active_clusters = 0u;
        dst->red_clusters = 0u;
        dst->cluster_cases_total = 0u;
        dst->cluster_count = 0u;
    }
    geo_reset_feature(st);
}

void surface_dengue_geo_feed(surface_dengue_geo_stream_t *st,
                             const uint8_t *data, size_t len)
{
    if (st == NULL || data == NULL || st->err) return;

    for (size_t i = 0u; i < len; i++) {
        char c = (char)data[i];

        if (st->in_str) {
            if (st->esc) {
                st->esc = 0u;
                if (c == 'n' || c == 'r' || c == 't') c = ' ';
                if (st->tok_len + 1u < sizeof st->tok &&
                    (unsigned char)c >= 0x20u && (unsigned char)c < 0x7fu) {
                    st->tok[st->tok_len++] = c;
                }
            } else if (c == '\\') {
                st->esc = 1u;
            } else if (c == '"') {
                st->in_str = 0u;
                st->tok[st->tok_len] = '\0';
                if (st->str_is_key) {
                    if (st->brace_depth == 1 && strcmp(st->tok, "features") == 0) {
                        st->saw_features = 1u;
                    } else if (st->brace_depth == 3) {
                        if (strcmp(st->tok, "LOCALITY") == 0) {
                            st->want_field = 1u;
                        } else if (strcmp(st->tok, "CASE_SIZE") == 0) {
                            st->want_field = 2u;
                        } else if (strcmp(st->tok, "coordinates") == 0) {
                            st->want_field = 3u;
                        } else {
                            st->want_field = 0u;
                        }
                    } else {
                        st->want_field = 0u;
                    }
                    st->expect_val = 1u;
                } else {
                    if (st->want_field == 1u) {
                        size_t n = st->tok_len;
                        while (n > 0u && st->tok[n - 1u] == ' ') n--;
                        st->tok[n] = '\0';
                        snprintf(st->cur_loc, sizeof st->cur_loc, "%s", st->tok);
                    } else if (st->want_field == 2u) {
                        char *ep = NULL;
                        unsigned long v = strtoul(st->tok, &ep, 10);
                        if (ep != st->tok && v <= 65535ul) {
                            st->cur_cases = (uint16_t)v;
                        }
                    }
                    st->want_field = 0u;
                    st->expect_val = 0u;
                }
                st->tok_len = 0u;
            } else {
                if (st->tok_len + 1u < sizeof st->tok &&
                    (unsigned char)c >= 0x20u && (unsigned char)c < 0x7fu) {
                    st->tok[st->tok_len++] = c;
                }
            }
            continue;
        }

        if (st->in_num) {
            if ((c >= '0' && c <= '9') || c == '.' || c == '-' ||
                c == '+' || c == 'e' || c == 'E') {
                if (st->tok_len + 1u < sizeof st->tok) {
                    st->tok[st->tok_len++] = c;
                }
                continue;
            }
            geo_finish_number(st);
        }

        if (c == '"') {
            st->in_str = 1u;
            st->esc = 0u;
            st->tok_len = 0u;
            st->str_is_key = !st->expect_val;
        } else if (c == ':') {
            st->expect_val = 1u;
        } else if (c == ',') {
            if (!st->in_coords) {
                st->expect_val = 0u;
                st->want_field = 0u;
            }
        } else if (c == '{') {
            st->brace_depth++;
            st->expect_val = 0u;
            st->want_field = 0u;
            if (st->brace_depth == 2 && st->saw_features) {
                geo_reset_feature(st);
            }
        } else if (c == '}') {
            if (st->brace_depth == 2 && st->saw_features) {
                geo_commit_feature(st);
            }
            if (st->brace_depth > 0) st->brace_depth--;
            st->expect_val = 0u;
            st->want_field = 0u;
        } else if (c == '[') {
            st->bracket_depth++;
            if (st->want_field == 3u) {
                st->in_coords = 1u;
                st->coord_bdepth = st->bracket_depth;
                st->want_field = 0u;
            }
            if (st->in_coords) {
                st->pair_idx = 0u;
            }
        } else if (c == ']') {
            if (st->in_coords && st->bracket_depth == st->coord_bdepth) {
                st->in_coords = 0u;
            }
            if (st->bracket_depth > 0) st->bracket_depth--;
            st->pair_idx = 0u;
        } else if ((c >= '0' && c <= '9') || c == '-') {
            if (st->in_coords || st->want_field == 2u) {
                st->in_num = 1u;
                st->tok_len = 0u;
                st->tok[st->tok_len++] = c;
            }
        }
    }
}

int surface_dengue_geo_finish(surface_dengue_geo_stream_t *st)
{
    if (st == NULL || st->dst == NULL || st->err) return -1;
    geo_finish_number(st);
    if (!st->saw_features || st->brace_depth != 0) return -1;
    return 0;
}

/*---------------------------------------------------------------------------*/
/* ZERO-HEAP STREAMING NEA CASES & TRENDS HTML SCANNER                       */
/*---------------------------------------------------------------------------*/

static int parse_grouped_uint(const char *p, uint32_t *out)
{
    uint32_t v = 0u;
    unsigned digits = 0u;

    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    while ((*p >= '0' && *p <= '9') || *p == ',') {
        if (*p == ',') {
            p++;
            continue;
        }
        if (v > 400000000u) return 0;
        v = v * 10u + (uint32_t)(*p - '0');
        digits++;
        p++;
    }
    if (digits == 0u || *p == '\0') return 0;
    *out = v;
    return 1;
}

/* Extract the big number inside the next <span class="text-5xl ...">NUM</span>. */
static int extract_card_value(const char *s, uint32_t *out)
{
    const char *p = strstr(s, "text-5xl");
    if (p == NULL) return 0;
    p = strchr(p, '>');
    if (p == NULL) return 0;
    return parse_grouped_uint(p + 1, out);
}

static void copy_clean_text(const char *src, const char *stop,
                            char *out, size_t cap)
{
    size_t n = 0u;
    int in_tag = 0;

    if (out == NULL || cap == 0u) return;
    while (src < stop && *src != '\0') {
        unsigned char c = (unsigned char)*src++;
        if (c == '<') { in_tag = 1; continue; }
        if (c == '>') { in_tag = 0; continue; }
        if (in_tag) continue;
        if (c == 0xc2u && src < stop && (unsigned char)*src == 0xa0u) {
            src++;
            c = ' ';
        }
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && (n == 0u || out[n - 1u] == ' ')) continue;
        if (c >= 0x20u && c < 0x7fu && n + 1u < cap) {
            out[n++] = (char)c;
        }
    }
    while (n > 0u && out[n - 1u] == ' ') n--;
    out[n] = '\0';
}

static void nea_scan_window(surface_dengue_nea_stream_t *st)
{
    const char *m;

    st->win[st->win_len] = '\0';

    if (!st->got_now) {
        m = strstr(st->win, "Weekly reported cases");
        if (m != NULL) {
            uint32_t v = 0u;
            if (extract_card_value(m, &v)) {
                st->dst->cases_now = (v > 65535u) ? 65535u : (uint16_t)v;
                st->got_now = 1u;
            }
        }
    }
    if (st->dst->week_label[0] == '\0') {
        m = strstr(st->win, "Weekly reported cases");
        const char *ew = m ? strstr(m, "E-Week") : NULL;
        if (ew != NULL) {
            const char *col = strchr(ew, ':');
            if (col != NULL) {
                const char *end = strstr(col, "</span>");
                if (end != NULL && end > col + 1) {
                    copy_clean_text(col + 1, end,
                                    st->dst->week_label,
                                    sizeof st->dst->week_label);
                }
            }
        }
    }

    if (!st->got_year) {
        m = strstr(st->win, "Total cases so far");
        if (m != NULL) {
            uint32_t v = 0u;
            if (extract_card_value(m, &v)) {
                st->dst->cases_year = v;
                st->got_year = 1u;
            }
        }
    }
    if (st->dst->year_label[0] == '\0') {
        m = strstr(st->win, "Total cases so far");
        const char *b = m ? strstr(m, "Based on the ") : NULL;
        if (b != NULL) {
            const char *end = strstr(b, "</div></div>");
            if (end != NULL) {
                copy_clean_text(b + 13, end, st->dst->year_label,
                                sizeof st->dst->year_label);
                if (st->dst->year_label[0] >= 'a' &&
                    st->dst->year_label[0] <= 'z') {
                    st->dst->year_label[0] =
                        (char)(st->dst->year_label[0] - 'a' + 'A');
                }
            }
        }
    }

    if (!st->got_prev) {
        m = strstr(st->win, "Weekly dengue cases:");
        if (m != NULL) {
            const char *p = m + 20;
            /* Skip closing </strong> or inline tags before the number. */
            while (*p != '\0') {
                if (*p == '<') {
                    while (*p != '\0' && *p != '>') p++;
                    if (*p == '>') p++;
                    continue;
                }
                if ((unsigned char)*p == 0xc2u && (unsigned char)p[1] == 0xa0u) {
                    p += 2;
                    continue;
                }
                if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
                    p++;
                    continue;
                }
                break;
            }
            uint32_t v = 0u;
            if (parse_grouped_uint(p, &v)) {
                st->dst->cases_prev_week = (v > 65535u) ? 65535u : (uint16_t)v;
                st->got_prev = 1u;
            }
        }
    }
}

void surface_dengue_nea_init(surface_dengue_nea_stream_t *st,
                             surface_dengue_snapshot_t *dst)
{
    if (st == NULL) return;
    memset(st, 0, sizeof *st);
    st->dst = dst;
}

int surface_dengue_nea_feed(surface_dengue_nea_stream_t *st,
                            const uint8_t *data, size_t len)
{
    size_t off = 0u;

    if (st == NULL || st->dst == NULL || data == NULL) return 0;
    if (st->got_now && st->got_year && st->got_prev) return 0;

    while (off < len) {
        size_t avail = sizeof st->win - 1u - st->win_len;
        size_t take = len - off;
        if (take > avail) take = avail;
        memcpy(st->win + st->win_len, data + off, take);
        st->win_len += take;
        off += take;

        nea_scan_window(st);
        if (st->got_now && st->got_year && st->got_prev) {
            return 0; /* All 3 figures captured; stop downloading early. */
        }
        /* Keep last 768 bytes of overlap so card blocks split across chunks match. */
        if (st->win_len >= sizeof st->win - 1u) {
            const size_t keep = 768u;
            memmove(st->win, st->win + (st->win_len - keep), keep);
            st->win_len = keep;
        }
    }
    return 1;
}

int surface_dengue_nea_finish(surface_dengue_nea_stream_t *st)
{
    if (st == NULL || st->dst == NULL) return -1;
    nea_scan_window(st);
    return (st->got_now && st->got_year) ? 0 : -1;
}
