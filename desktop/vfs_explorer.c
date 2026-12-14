/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * vfs_explorer.c - interactive VFS tree browser, inspector and value editor.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vfs_explorer.h"
#include "tiku_field.h"
#include "tiku_field_event.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_iconpaint.h"
#ifdef SURFACE_APP_MODULE
#include "tiku_app_vfs.h"
#else
#include "tiku_posix.h"
#endif
#include "tiku_scroll.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define EXPLORER_W       740
#define EXPLORER_H       440
#define PAD              8
#define TOOLBAR_H        32
#define STATUS_H         22
#define SCROLL_W         16
#define SPLIT_THICK      12
#define SPLIT_HIT_PAD    3
#define TREE_RATIO_DEF   390
#define META_RATIO_DEF   520
#define ROW_H            26
#define DIR_PREVIEW_MAX  64
#define DOUBLE_CLICK_US  450000
#define LIVE_PERIOD_US   1000000

#define VFS_MAX_NODES    512
#define VFS_PATH_MAX     96
#define VFS_NAME_MAX     40
#define VFS_VAL_MAX      1024
#define VFS_MANIFEST_MAX 65536u
#define VFS_CRUMB_MAX    8

#define VFS_PERM_R       0x01u
#define VFS_PERM_W       0x02u

enum {
    CMD_REFRESH = 1,
    CMD_LIVE,
    CMD_WRITABLE,
    CMD_EXPAND_ALL,
    CMD_COLLAPSE_ALL,
    CMD_QUIT,
    CMD_RESET_LAYOUT
};

typedef struct {
    char     path[VFS_PATH_MAX];
    char     name[VFS_NAME_MAX];
    int      parent;
    uint8_t  depth;
    uint8_t  is_dir;
    uint8_t  expanded;
    uint8_t  dyn_loaded;
    uint8_t  perm;
    uint8_t  is_store;
    uint8_t  is_secret;
    uint8_t  read_effect;
    uint8_t  read_consumes;
    uint8_t  has_range;
    int32_t  vmin;
    int32_t  vmax;
    char     vtype[12];
    char     unit[16];
    char     fresh[12];
    char     cost[12];
    char     read_pol[16];
    char     cap[16];
    uint32_t node_id;
} vfs_node_t;

typedef struct {
    tiku_rect_t toolbar;
    tiku_rect_t up_btn;
    tiku_rect_t crumbs_box;
    tiku_rect_t filter_btn;
    tiku_rect_t live_btn;
    tiku_rect_t refresh_btn;

    tiku_rect_t tree_box;
    tiku_rect_t tree_inner;
    tiku_rect_t tree_sb;
    int         tree_has_sb;

    tiku_rect_t vsplit;
    tiku_rect_t vsplit_hit;
    tiku_rect_t hsplit;
    tiku_rect_t hsplit_hit;
    int         detail_split_y0;
    int         detail_split_h;

    tiku_rect_t detail;
    tiku_rect_t header;
    tiku_rect_t meta_card;
    tiku_rect_t read_btn;
    tiku_rect_t val_box;
    tiku_rect_t val_inner;
    tiku_rect_t val_sb;
    int         val_has_sb;
    tiku_rect_t quick_left;
    tiku_rect_t quick_right;
    int         has_quick;
    tiku_rect_t edit_field;
    tiku_rect_t write_btn;
    tiku_rect_t dir_toggle_btn;
    tiku_rect_t dir_list;
    tiku_rect_t dir_inner;
    tiku_rect_t dir_sb;
    int         dir_has_sb;

    tiku_rect_t status;
} explorer_layout_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w;
    int                        h;

    int                        tree_ratio;
    int                        meta_ratio;
    int                        vsplit_drag;
    int                        hsplit_drag;

    vfs_node_t                 nodes[VFS_MAX_NODES];
    int                        node_count;
    int                        writable_count;
    int                        visible[VFS_MAX_NODES];
    int                        visible_count;
    int                        selected;       /* index in nodes[], or -1 */

    int                        writable_only;
    int                        live_mode;
    int64_t                    last_live_us;

    tiku_scroll_t              tree_scroll;
    int                        sb_dragging;
    int                        sb_drag_off;
    int                        list_dragging;
    int                        list_drag_y;
    int                        list_drag_start;
    int                        list_drag_moved;

    tiku_scroll_t              meta_scroll;
    int                        meta_dragging;
    int                        meta_drag_y;
    int                        meta_drag_start;

    tiku_scroll_t              val_scroll;
    int                        val_dragging;
    int                        val_drag_y;
    int                        val_drag_start;
    int                        val_drag_moved;
    int                        val_sb_dragging;
    int                        val_sb_drag_off;
    int                        dir_press_row;

    int                        last_click_node;
    int64_t                    last_click_us;

    char                       val_text[VFS_VAL_MAX];
    int                        val_truncated;
    int                        val_guarded;
    int                        val_error;

    tiku_field_t               field;
    tiku_field_input_t         field_input;
    int                        editing;

    char                       status_msg[128];
    int                        status_kind;    /* 0 info, 1 ok, -1 err */

    int                        crumb_count;
    char                       crumb_paths[VFS_CRUMB_MAX][VFS_PATH_MAX];
    tiku_rect_t                crumb_rects[VFS_CRUMB_MAX];

    int                        dir_kids[DIR_PREVIEW_MAX];
    int                        dir_kid_count;
    tiku_surface_t            *frame;
} vfs_explorer_t;

/*---------------------------------------------------------------------------*/
/* HELPERS                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Blend @p fg over @p bg by alpha @p a in 0..255. */
static tiku_rgb_t mix_rgb(tiku_rgb_t bg, tiku_rgb_t fg, unsigned a)
{
    unsigned r = ((((bg >> 16) & 0xffu) * (255u - a)) +
                  (((fg >> 16) & 0xffu) * a)) / 255u;
    unsigned g = ((((bg >> 8) & 0xffu) * (255u - a)) +
                  (((fg >> 8) & 0xffu) * a)) / 255u;
    unsigned b = (((bg & 0xffu) * (255u - a)) +
                  ((fg & 0xffu) * a)) / 255u;

    return (r << 16) | (g << 8) | b;
}

/** @brief Intersect two rectangles, returning an empty rect when disjoint. */
static tiku_rect_t clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w < b.x + b.w) ? a.x + a.w : b.x + b.w;
    int y1 = (a.y + a.h < b.y + b.h) ? a.y + a.h : b.y + b.h;

    return (tiku_rect_t){ x0, y0, x1 > x0 ? x1 - x0 : 0,
                          y1 > y0 ? y1 - y0 : 0 };
}

/** @brief Whether (@p x, @p y) falls inside @p r. */
static int pt_in(tiku_rect_t r, int x, int y)
{
    return r.w > 0 && r.h > 0 &&
           x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/** @brief Compact UI font slightly smaller than the main face. */
static const tiku_font_t *small_font(void)
{
    int px = tiku_font_size() - 2;
    const tiku_font_t *f = tiku_font_at(px < 10 ? 10 : px);

    return f ? f : tiku_font_plain();
}

/** @brief Return the leaf component of @p path. */
static const char *path_leaf(const char *path)
{
    const char *slash = strrchr(path, '/');

    return (slash != NULL && slash[1] != '\0') ? slash + 1 : path;
}

/** @brief Whether @p path is under the kernel file store (/data/). */
static int is_store_path(const char *path)
{
    return strncmp(path, "/data/", 6) == 0;
}

/** @brief Count directory depth below root (0 for /sys, 1 for /sys/boot). */
static uint8_t path_depth(const char *path)
{
    uint8_t d = 0u;
    const char *p = path;

    if (*p == '/') p++;
    while (*p != '\0') {
        if (*p == '/') d++;
        p++;
    }
    return d;
}

/** @brief Copy parent directory path of @p path into @p out. */
static void path_parent(const char *path, char *out, size_t max)
{
    const char *slash = strrchr(path, '/');

    if (slash == NULL || slash == path) {
        snprintf(out, max, "/");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n >= max) n = max - 1u;
    memcpy(out, path, n);
    out[n] = '\0';
}

/** @brief Find node index by exact @p path, or -1 if absent. */
static int find_node(const vfs_explorer_t *st, const char *path)
{
    for (int i = 0; i < st->node_count; i++) {
        if (strcmp(st->nodes[i].path, path) == 0) return i;
    }
    return -1;
}

static void explorer_paint(void *app, uint32_t id, tiku_surface_t *s);

/** @brief Notify the desktop shell whether this window accepts text input. */
static void set_text_focus(vfs_explorer_t *st, int active)
{
    st->editing = !!active;
    if (st->id) (void)tiku_app_text_focus(st->services, st->id, !!active);
}

/** @brief Schedule a repaint of the explorer window. */
static void request_redraw(vfs_explorer_t *st)
{
    if (!st->services || !st->id) return;
    if (st->services->redraw) {
        st->services->redraw(st->services->ctx, st->id);
        return;
    }
    if (!st->services->frame || st->w <= 0 || st->h <= 0) return;
    if (!st->frame || st->frame->w != st->w || st->frame->h != st->h) {
        tiku_surface_free(st->frame);
        st->frame = tiku_surface_new(st->w, st->h, 0);
        if (!st->frame) return;
    }
    explorer_paint(st, st->id, st->frame);
    (void)st->services->frame(st->services->ctx, st->id,
                              st->frame->px, st->frame->w, st->frame->h);
}

/** @brief Set the status strip message and severity (0 info, 1 ok, -1 err). */
static void set_status(vfs_explorer_t *st, int kind, const char *msg)
{
    st->status_kind = kind;
    snprintf(st->status_msg, sizeof st->status_msg, "%s", msg ? msg : "");
}

/** @brief Format default summary text in the status strip. */
static void set_default_status(vfs_explorer_t *st)
{
    st->status_kind = 0;
    snprintf(st->status_msg, sizeof st->status_msg,
             "%d nodes \xC2\xB7 %d writable",
             st->node_count, st->writable_count);
}

/*---------------------------------------------------------------------------*/
/* MANIFEST PARSING AND TREE LOADING                                         */
/*---------------------------------------------------------------------------*/

/** @brief Copy the tab- or newline-delimited field at @p p into @p out. */
static const char *next_field(const char *p, char *out, size_t max)
{
    size_t n = 0u;

    while (*p != '\0' && *p != '\t' && *p != '\n' && *p != '\r') {
        if (n + 1u < max) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return *p == '\t' ? p + 1 : p;
}

/** @brief Copy comma-delimited token into @p out and advance past separator. */
static const char *next_csv(const char *p, char *out, size_t max)
{
    size_t n = 0u;

    while (*p != '\0' && *p != ',' && *p != ';') {
        if (n + 1u < max) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return *p == ',' ? p + 1 : p;
}

/** @brief Parse packed manifest descriptor string into structured node fields. */
static void parse_meta(vfs_node_t *node, const char *meta)
{
    const char *p = meta;
    char range_tok[32];

    node->vtype[0] = '\0';
    node->unit[0] = '\0';
    node->fresh[0] = '\0';
    node->cost[0] = '\0';
    node->read_pol[0] = '\0';
    node->has_range = 0u;
    node->is_secret = 0u;
    node->read_effect = 0u;
    node->read_consumes = 0u;

    if (meta == NULL || meta[0] == '\0' || strcmp(meta, "-") == 0) {
        return;
    }

    p = next_csv(p, node->vtype, sizeof node->vtype);
    p = next_csv(p, node->unit, sizeof node->unit);
    p = next_csv(p, node->fresh, sizeof node->fresh);
    p = next_csv(p, node->cost, sizeof node->cost);
    if (*p != '\0' && *p != ';') {
        char *dots;

        p = next_csv(p, range_tok, sizeof range_tok);
        dots = strstr(range_tok, "..");
        if (dots != NULL) {
            *dots = '\0';
            node->vmin = (int32_t)strtol(range_tok, NULL, 10);
            node->vmax = (int32_t)strtol(dots + 2, NULL, 10);
            node->has_range = 1u;
        }
    }
    while (*p != '\0') {
        char flag[24];
        size_t n = 0u;

        if (*p == ';') p++;
        while (*p != '\0' && *p != ';') {
            if (n + 1u < sizeof flag) flag[n++] = *p;
            p++;
        }
        flag[n] = '\0';
        if (strncmp(flag, "read=", 5) == 0) {
            snprintf(node->read_pol, sizeof node->read_pol, "%.*s",
                     (int)(sizeof node->read_pol - 1u), flag + 5);
            if (strcmp(flag + 5, "effect") == 0) node->read_effect = 1u;
            if (strcmp(flag + 5, "consumes") == 0) node->read_consumes = 1u;
        } else if (strcmp(flag, "secret") == 0) {
            node->is_secret = 1u;
        }
    }
}

/** @brief Read an entire kernel VFS file into a freshly allocated buffer. */
static char *slurp_vfs(const char *path, size_t max_bytes)
{
    size_t cap = 2048u, len = 0u;
    int fd = tiku_posix_open(path, O_RDONLY);
    char *buf;

    if (fd < 0) return NULL;
    buf = malloc(cap);
    if (buf == NULL) {
        (void)tiku_posix_close(fd);
        return NULL;
    }
    for (;;) {
        ssize_t r;

        if (cap - len < 257u) {
            size_t next = cap * 2u;
            char *grown;

            if (next > max_bytes) next = max_bytes;
            if (next <= cap) break;
            grown = realloc(buf, next);
            if (grown == NULL) break;
            buf = grown;
            cap = next;
        }
        r = tiku_posix_read(fd, buf + len, cap - len - 1u);
        if (r <= 0) break;
        len += (size_t)r;
    }
    (void)tiku_posix_close(fd);
    buf[len] = '\0';
    return buf;
}

/** @brief Recompute parent indices and writable node totals across the tree. */
static void relink_tree(vfs_explorer_t *st)
{
    int wc = 0;

    for (int i = 0; i < st->node_count; i++) {
        char ppath[VFS_PATH_MAX];

        st->nodes[i].depth = path_depth(st->nodes[i].path);
        path_parent(st->nodes[i].path, ppath, sizeof ppath);
        st->nodes[i].parent = strcmp(ppath, "/") == 0 ? -1 : find_node(st, ppath);
        if (!st->nodes[i].is_dir && (st->nodes[i].perm & VFS_PERM_W)) wc++;
    }
    st->writable_count = wc;
}

/** @brief Insert one child node right after @p parent_idx's existing subtree. */
static int insert_dynamic_child(vfs_explorer_t *st, int parent_idx,
                                const char *child_path, int is_dir,
                                uint8_t perm)
{
    int pos;
    uint8_t pdepth;

    if (st->node_count >= VFS_MAX_NODES) return -1;
    if (find_node(st, child_path) >= 0) return -1;

    pdepth = (parent_idx >= 0) ? st->nodes[parent_idx].depth : 0u;
    if (parent_idx < 0) {
        pos = st->node_count;
    } else {
        pos = parent_idx + 1;
        while (pos < st->node_count && st->nodes[pos].depth > pdepth) {
            pos++;
        }
    }
    if (pos < st->node_count) {
        memmove(&st->nodes[pos + 1], &st->nodes[pos],
                (size_t)(st->node_count - pos) * sizeof st->nodes[0]);
    }
    st->node_count++;
    memset(&st->nodes[pos], 0, sizeof st->nodes[pos]);
    snprintf(st->nodes[pos].path, sizeof st->nodes[pos].path, "%s", child_path);
    snprintf(st->nodes[pos].name, sizeof st->nodes[pos].name, "%s",
             path_leaf(child_path));
    st->nodes[pos].is_dir = (uint8_t)(is_dir ? 1u : 0u);
    st->nodes[pos].perm = perm;
    st->nodes[pos].is_store = (uint8_t)(is_store_path(child_path) ? 1u : 0u);
    if (st->nodes[pos].is_store) {
        snprintf(st->nodes[pos].vtype, sizeof st->nodes[pos].vtype, "str");
        snprintf(st->nodes[pos].cap, sizeof st->nodes[pos].cap, "fs");
    } else {
        snprintf(st->nodes[pos].cap, sizeof st->nodes[pos].cap, "-");
    }
    return pos;
}

/** @brief Merge live children from tiku_posix_opendir() into directory @p idx. */
static void load_dynamic_children(vfs_explorer_t *st, int dir_idx)
{
    const char *dpath;
    DIR *dir;
    struct dirent *ent;
    int added = 0;
    char selected_path[VFS_PATH_MAX];

    if (dir_idx >= 0) {
        if (!st->nodes[dir_idx].is_dir || st->nodes[dir_idx].dyn_loaded) return;
        st->nodes[dir_idx].dyn_loaded = 1u;
        dpath = st->nodes[dir_idx].path;
    } else {
        dpath = "/";
    }

    selected_path[0] = '\0';
    if (st->selected >= 0 && st->selected < st->node_count) {
        snprintf(selected_path, sizeof selected_path, "%s",
                 st->nodes[st->selected].path);
    }

    dir = tiku_posix_opendir(dpath);
    if (dir == NULL) return;
    while ((ent = tiku_posix_readdir(dir)) != NULL) {
        char child[VFS_PATH_MAX];
        struct stat info;
        int is_dir;
        uint8_t perm;

        if (ent->d_name[0] == '.') continue;
        if (strcmp(dpath, "/") == 0) {
            if ((size_t)snprintf(child, sizeof child, "/%s", ent->d_name) >=
                sizeof child) {
                continue;
            }
        } else {
            if ((size_t)snprintf(child, sizeof child, "%s/%s",
                                 dpath, ent->d_name) >= sizeof child) {
                continue;
            }
        }
        if (find_node(st, child) >= 0) continue;

        is_dir = (ent->d_type == DT_DIR);
        perm = VFS_PERM_R;
        if (tiku_posix_stat(child, &info) == 0) {
            is_dir = S_ISDIR(info.st_mode);
            perm = (uint8_t)(((info.st_mode & 0444) ? VFS_PERM_R : 0u) |
                             ((info.st_mode & 0222) ? VFS_PERM_W : 0u));
        }
        if (is_store_path(child)) perm = VFS_PERM_R | VFS_PERM_W;
        if (insert_dynamic_child(st, dir_idx, child, is_dir, perm) >= 0) {
            added = 1;
        }
    }
    (void)tiku_posix_closedir(dir);

    if (added) {
        relink_tree(st);
        if (selected_path[0] != '\0') {
            int idx = find_node(st, selected_path);
            if (idx >= 0) st->selected = idx;
        }
    }
}

/** @brief Rebuild visible[] rows from expanded state and filter mode. */
static void rebuild_visible(vfs_explorer_t *st)
{
    int count = 0;

    for (int i = 0; i < st->node_count; i++) {
        if (st->writable_only) {
            if (!st->nodes[i].is_dir && (st->nodes[i].perm & VFS_PERM_W)) {
                st->visible[count++] = i;
            }
            continue;
        }
        int ok = 1;
        int p = st->nodes[i].parent;
        while (p >= 0) {
            if (!st->nodes[p].expanded) {
                ok = 0;
                break;
            }
            p = st->nodes[p].parent;
        }
        if (ok) st->visible[count++] = i;
    }
    st->visible_count = count;
}

/** @brief Return row position of node @p node_idx in visible[], or -1. */
static int visible_row_of(const vfs_explorer_t *st, int node_idx)
{
    for (int i = 0; i < st->visible_count; i++) {
        if (st->visible[i] == node_idx) return i;
    }
    return -1;
}

/** @brief Load the VFS tree from /sys/vfs/manifest, preserving expansion. */
static void load_tree(vfs_explorer_t *st)
{
    char saved_sel[VFS_PATH_MAX];
    char (*saved_exp)[VFS_PATH_MAX] = NULL;
    int saved_exp_count = 0;
    char *text;

    saved_sel[0] = '\0';
    if (st->selected >= 0 && st->selected < st->node_count) {
        snprintf(saved_sel, sizeof saved_sel, "%s",
                 st->nodes[st->selected].path);
    }
    if (st->node_count > 0) {
        saved_exp = malloc((size_t)st->node_count * sizeof *saved_exp);
        if (saved_exp != NULL) {
            for (int i = 0; i < st->node_count; i++) {
                if (st->nodes[i].is_dir && st->nodes[i].expanded) {
                    snprintf(saved_exp[saved_exp_count++], VFS_PATH_MAX, "%s",
                             st->nodes[i].path);
                }
            }
        }
    }

    st->node_count = 0;
    st->selected = -1;

    text = slurp_vfs("/sys/vfs/manifest", VFS_MANIFEST_MAX);
    if (text != NULL) {
        const char *p = text;

        while (*p != '\0' && st->node_count < VFS_MAX_NODES) {
            vfs_node_t n;
            char kind[8], perm[8], meta[80], id_tok[16];

            if (*p == '#' || *p == '\n' || *p == '\r') {
                while (*p != '\0' && *p != '\n') p++;
                if (*p == '\n') p++;
                continue;
            }
            memset(&n, 0, sizeof n);
            p = next_field(p, n.path, sizeof n.path);
            p = next_field(p, kind, sizeof kind);
            p = next_field(p, perm, sizeof perm);
            p = next_field(p, meta, sizeof meta);
            p = next_field(p, n.cap, sizeof n.cap);
            p = next_field(p, id_tok, sizeof id_tok);
            while (*p != '\0' && *p != '\n') p++;
            if (*p == '\n') p++;
            if (n.path[0] != '/' || kind[0] == '\0') continue;

            snprintf(n.name, sizeof n.name, "%s", path_leaf(n.path));
            n.is_dir = (uint8_t)(kind[0] == 'd' ? 1u : 0u);
            n.perm = (uint8_t)((perm[0] == 'r' ? VFS_PERM_R : 0u) |
                               (perm[1] == 'w' ? VFS_PERM_W : 0u));
            n.is_store = (uint8_t)(is_store_path(n.path) ? 1u : 0u);
            n.node_id = (uint32_t)strtoul(id_tok, NULL, 16);
            parse_meta(&n, meta);
            st->nodes[st->node_count++] = n;
        }
        free(text);
    }

    if (st->node_count == 0) {
        load_dynamic_children(st, -1);
    }
    relink_tree(st);

    if (saved_exp != NULL) {
        for (int i = 0; i < saved_exp_count; i++) {
            int idx = find_node(st, saved_exp[i]);
            if (idx >= 0 && st->nodes[idx].is_dir) {
                st->nodes[idx].expanded = 1u;
            }
        }
        free(saved_exp);
    }

    /* Populate dynamic files inside /data and any expanded directory. */
    {
        int data_idx = find_node(st, "/data");
        if (data_idx >= 0) load_dynamic_children(st, data_idx);
    }
    for (int i = 0; i < st->node_count; i++) {
        if (st->nodes[i].is_dir && st->nodes[i].expanded) {
            load_dynamic_children(st, i);
        }
    }

    rebuild_visible(st);
    if (saved_sel[0] != '\0') {
        st->selected = find_node(st, saved_sel);
    }
    if (st->selected < 0 && st->visible_count > 0) {
        st->selected = st->visible[0];
    }
}

/*---------------------------------------------------------------------------*/
/* NODE READ / WRITE                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Whether @p node is a boolean or 0..1 ranged writable value. */
static int is_bool_node(const vfs_node_t *node)
{
    if (node == NULL || node->is_dir || !(node->perm & VFS_PERM_W)) return 0;
    if (strcmp(node->vtype, "bool") == 0) return 1;
    if (node->has_range && node->vmin == 0 && node->vmax == 1 &&
        (strcmp(node->vtype, "u32") == 0 || strcmp(node->vtype, "i32") == 0)) {
        return 1;
    }
    return 0;
}

/** @brief Whether @p node accepts +/- integer stepping. */
static int is_int_node(const vfs_node_t *node)
{
    if (node == NULL || node->is_dir || !(node->perm & VFS_PERM_W)) return 0;
    if (is_bool_node(node)) return 0;
    return strcmp(node->vtype, "u32") == 0 || strcmp(node->vtype, "i32") == 0;
}

/** @brief Parse integer from trimmed @p text into *@p out. */
static int parse_int_value(const char *text, long *out)
{
    char *end = NULL;
    long v;

    if (text == NULL) return 0;
    while (*text == ' ' || *text == '\t') text++;
    if (*text == '\0') return 0;
    errno = 0;
    v = strtol(text, &end, 10);
    if (errno != 0 || end == text) return 0;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') end++;
    if (*end != '\0') return 0;
    *out = v;
    return 1;
}

/** @brief Copy single-line trimmed @p src into @p dst for the value field. */
static void trim_single_line(const char *src, char *dst, size_t max)
{
    size_t n = 0u;

    while (*src != '\0' && *src != '\n' && *src != '\r' && n + 1u < max) {
        dst[n++] = *src++;
    }
    while (n > 0u && (dst[n - 1u] == ' ' || dst[n - 1u] == '\t')) n--;
    dst[n] = '\0';
}

/** @brief Load the selected node's value or directory preview. */
static void read_selected(vfs_explorer_t *st, int force_sample,
                          int preserve_edit)
{
    const vfs_node_t *node;

    st->val_text[0] = '\0';
    st->val_truncated = 0;
    st->val_guarded = 0;
    st->val_error = 0;
    st->dir_kid_count = 0;

    if (st->selected < 0 || st->selected >= st->node_count) return;
    node = &st->nodes[st->selected];

    if (node->is_dir) {
        if (!node->dyn_loaded) {
            load_dynamic_children(st, st->selected);
            rebuild_visible(st);
        }
        for (int i = 0; i < st->node_count && st->dir_kid_count < DIR_PREVIEW_MAX; i++) {
            if (st->nodes[i].parent == st->selected) {
                st->dir_kids[st->dir_kid_count++] = i;
            }
        }
        return;
    }

    if (node->is_secret) {
        snprintf(st->val_text, sizeof st->val_text,
                 "[secret node \xE2\x80\x94 write-only]");
        if (!preserve_edit) {
            tiku_field_start(&st->field, "");
            tiku_field_input_init(&st->field_input);
        }
        return;
    }

    if (!(node->perm & VFS_PERM_R)) {
        snprintf(st->val_text, sizeof st->val_text, "[write-only node]");
        if (!preserve_edit) {
            tiku_field_start(&st->field, "");
            tiku_field_input_init(&st->field_input);
        }
        return;
    }

    if ((node->read_effect || node->read_consumes) && !force_sample) {
        st->val_guarded = 1;
        snprintf(st->val_text, sizeof st->val_text,
                 node->read_consumes
                     ? "Reading consumes queued data.\nTap Read Now to sample once."
                     : "Reading triggers a hardware or state action.\nTap Read Now to sample once.");
        if (!preserve_edit) {
            tiku_field_start(&st->field, "");
            tiku_field_input_init(&st->field_input);
        }
        return;
    }

    {
        int fd = tiku_posix_open(node->path, O_RDONLY);
        size_t got = 0u;
        char probe;

        if (fd < 0) {
            st->val_error = 1;
            snprintf(st->val_text, sizeof st->val_text,
                     "Read error: %s", strerror(errno));
            return;
        }
        while (got + 1u < sizeof st->val_text) {
            ssize_t r = tiku_posix_read(fd, st->val_text + got,
                                        sizeof st->val_text - 1u - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        if (got + 1u == sizeof st->val_text &&
            tiku_posix_read(fd, &probe, 1u) > 0) {
            st->val_truncated = 1;
        }
        (void)tiku_posix_close(fd);
        st->val_text[got] = '\0';
        /* Replace non-printable bytes (other than newline/tab) for safe rendering. */
        for (size_t i = 0u; i < got; i++) {
            unsigned char ch = (unsigned char)st->val_text[i];
            if (ch == '\r') st->val_text[i] = ' ';
            else if (ch != '\n' && ch != '\t' && (ch < 32u || ch == 127u)) {
                st->val_text[i] = '.';
            }
        }
    }

    if (!preserve_edit) {
        char line[TIKU_FIELD_MAX];

        trim_single_line(st->val_text, line, sizeof line);
        tiku_field_start(&st->field, line);
        tiku_field_input_init(&st->field_input);
    }
}

/** @brief Write @p value to the currently selected writable VFS node. */
static void write_selected(vfs_explorer_t *st, const char *value)
{
    const vfs_node_t *node;
    int flags, fd, err = 0;
    size_t len, put = 0u;

    if (st->selected < 0 || st->selected >= st->node_count) return;
    node = &st->nodes[st->selected];
    if (node->is_dir || !(node->perm & VFS_PERM_W)) {
        set_status(st, -1, "Selected node is read-only.");
        return;
    }
    len = strlen(value);
    if (len == 0u && !node->is_store) {
        set_status(st, -1, "Enter a value before writing.");
        return;
    }

    flags = node->is_store ? (O_WRONLY | O_CREAT | O_TRUNC) : O_WRONLY;
    fd = tiku_posix_open(node->path, flags);
    if (fd < 0) {
        err = errno;
    } else {
        while (put < len) {
            ssize_t w = tiku_posix_write(fd, value + put, len - put);
            if (w <= 0) {
                err = w < 0 ? errno : EIO;
                break;
            }
            put += (size_t)w;
            if (!node->is_store && put < len) {
                err = EIO;
                break;
            }
        }
        if (tiku_posix_close(fd) != 0 && err == 0) {
            err = errno;
        }
    }

    if (err != 0) {
        char msg[128];

        if (err == EPERM) {
            snprintf(msg, sizeof msg, "Denied: requires '%s' capability",
                     node->cap[0] ? node->cap : "cap");
        } else if (err == EINVAL) {
            snprintf(msg, sizeof msg, "Rejected: invalid value for %s",
                     node->name);
        } else if (err == ERANGE) {
            snprintf(msg, sizeof msg, "Rejected: value out of range");
        } else {
            snprintf(msg, sizeof msg, "Write failed: %s", strerror(err));
        }
        set_status(st, -1, msg);
    } else {
        char msg[128];

        snprintf(msg, sizeof msg, "Wrote \"%s\" to %s",
                 node->is_secret ? "***" : value, node->path);
        set_status(st, 1, msg);
        read_selected(st, 0, 0);
    }
    set_text_focus(st, 0);
}

/*---------------------------------------------------------------------------*/
/* NAVIGATION                                                                */
/*---------------------------------------------------------------------------*/

/** @brief Scroll the tree list so @p node_idx is visible inside @p view_h. */
static void ensure_visible(vfs_explorer_t *st, int node_idx, int view_h)
{
    int row = visible_row_of(st, node_idx);
    int top, bot, total_h;

    if (row < 0 || view_h <= 0) return;
    total_h = st->visible_count * ROW_H;
    tiku_scroll_set_range(&st->tree_scroll, total_h, view_h);
    top = row * ROW_H;
    bot = top + ROW_H;
    if (top < st->tree_scroll.value) {
        tiku_scroll_to(&st->tree_scroll, top);
    } else if (bot > st->tree_scroll.value + view_h) {
        tiku_scroll_to(&st->tree_scroll, bot - view_h);
    }
}

/** @brief Select @p node_idx, close any active text edit, and refresh detail. */
static void select_node(vfs_explorer_t *st, int node_idx, int view_h)
{
    if (node_idx < 0 || node_idx >= st->node_count) return;
    set_text_focus(st, 0);
    if (st->selected != node_idx) {
        tiku_scroll_to(&st->meta_scroll, 0);
        tiku_scroll_to(&st->val_scroll, 0);
    }
    st->selected = node_idx;
    if (view_h > 0) ensure_visible(st, node_idx, view_h);
    read_selected(st, 0, 0);
    set_default_status(st);
}

/** @brief Toggle expand/collapse on directory @p node_idx. */
static void toggle_expand(vfs_explorer_t *st, int node_idx)
{
    if (node_idx < 0 || node_idx >= st->node_count) return;
    if (!st->nodes[node_idx].is_dir) return;
    st->nodes[node_idx].expanded = !st->nodes[node_idx].expanded;
    if (st->nodes[node_idx].expanded) {
        load_dynamic_children(st, node_idx);
    }
    rebuild_visible(st);
}

/** @brief Expand every ancestor of @p node_idx so it is visible in tree mode. */
static void reveal_node(vfs_explorer_t *st, int node_idx)
{
    int p;

    if (node_idx < 0 || node_idx >= st->node_count) return;
    p = st->nodes[node_idx].parent;
    while (p >= 0) {
        st->nodes[p].expanded = 1u;
        p = st->nodes[p].parent;
    }
    rebuild_visible(st);
}

/** @brief Expand or collapse every directory in the tree. */
static void set_all_expanded(vfs_explorer_t *st, int expanded)
{
    for (int i = 0; i < st->node_count; i++) {
        if (st->nodes[i].is_dir) {
            st->nodes[i].expanded = (uint8_t)(expanded ? 1u : 0u);
        }
    }
    if (expanded) {
        for (int i = 0; i < st->node_count; i++) {
            if (st->nodes[i].is_dir) load_dynamic_children(st, i);
        }
    }
    rebuild_visible(st);
}

/*---------------------------------------------------------------------------*/
/* LAYOUT                                                                    */
/*---------------------------------------------------------------------------*/

/** @brief Count wrapped display rows for @p text at @p max_chars per row. */
static int count_wrapped_lines(const char *text, int max_chars, int truncated)
{
    int rows = 0;
    const char *p = text;

    if (max_chars < 8) max_chars = 8;
    if (*p == '\0') return 1;
    while (*p != '\0') {
        int seg = 0;
        while (*p != '\0' && *p != '\n' && seg < max_chars) {
            p++;
            seg++;
        }
        rows++;
        if (*p == '\n') {
            p++;
            if (*p == '\0') break;
        }
    }
    if (truncated) rows++;
    return rows > 0 ? rows : 1;
}

/** @brief Compute every control rectangle for the current window dimensions. */
static void compute_layout(vfs_explorer_t *st, explorer_layout_t *L)
{
    int w = st->w > 240 ? st->w : 240;
    int h = st->h > 180 ? st->h : 180;
    int body_y = PAD + TOOLBAR_H + 6;
    int body_h = h - body_y - STATUS_H - PAD;
    int avail_w, tree_w, detail_x, detail_w;
    int y, right_x;
    const vfs_node_t *node = (st->selected >= 0 && st->selected < st->node_count)
                                 ? &st->nodes[st->selected] : NULL;

    if (body_h < 80) body_h = 80;
    memset(L, 0, sizeof *L);

    /* Top toolbar: Up | Breadcrumbs | Writable | Live | Refresh */
    L->toolbar = (tiku_rect_t){ PAD, PAD, w - 2 * PAD, TOOLBAR_H };
    L->up_btn = (tiku_rect_t){ PAD, PAD + 2, 46, TOOLBAR_H - 4 };

    right_x = w - PAD;
    L->refresh_btn = (tiku_rect_t){ right_x - 68, PAD + 2, 68, TOOLBAR_H - 4 };
    right_x -= 74;
    L->live_btn = (tiku_rect_t){ right_x - 50, PAD + 2, 50, TOOLBAR_H - 4 };
    right_x -= 56;
    L->filter_btn = (tiku_rect_t){ right_x - 70, PAD + 2, 70, TOOLBAR_H - 4 };
    right_x -= 76;

    L->crumbs_box = (tiku_rect_t){
        L->up_btn.x + L->up_btn.w + 6,
        PAD + 2,
        right_x - (L->up_btn.x + L->up_btn.w + 6),
        TOOLBAR_H - 4
    };
    if (L->crumbs_box.w < 40) L->crumbs_box.w = 40;

    /* Split panes: Left tree | vertical splitter | right inspector. */
    avail_w = w - 2 * PAD - SPLIT_THICK;
    if (avail_w < 160) avail_w = 160;
    tree_w = avail_w * st->tree_ratio / 1000;
    {
        int min_tree = avail_w >= 360 ? 130 : avail_w / 4;
        int min_det = avail_w >= 360 ? 210 : avail_w / 2;

        if (tree_w < min_tree) tree_w = min_tree;
        if (tree_w > avail_w - min_det) tree_w = avail_w - min_det;
    }

    L->tree_box = (tiku_rect_t){ PAD, body_y, tree_w, body_h };
    L->tree_has_sb = (st->visible_count * ROW_H > body_h - 4);
    L->tree_inner = (tiku_rect_t){
        L->tree_box.x + 2,
        L->tree_box.y + 2,
        L->tree_box.w - 4 - (L->tree_has_sb ? SCROLL_W : 0),
        L->tree_box.h - 4
    };
    L->tree_sb = (tiku_rect_t){
        L->tree_box.x + L->tree_box.w - 2 - SCROLL_W,
        L->tree_box.y + 2,
        SCROLL_W,
        L->tree_box.h - 4
    };

    L->vsplit = (tiku_rect_t){ PAD + tree_w, body_y, SPLIT_THICK, body_h };
    L->vsplit_hit = (tiku_rect_t){
        L->vsplit.x - SPLIT_HIT_PAD, body_y,
        SPLIT_THICK + 2 * SPLIT_HIT_PAD, body_h
    };

    detail_x = L->vsplit.x + SPLIT_THICK;
    detail_w = w - PAD - detail_x;
    L->detail = (tiku_rect_t){ detail_x, body_y, detail_w, body_h };

    y = body_y;
    L->header = (tiku_rect_t){ detail_x, y, detail_w, 24 };
    y += 26;

    if (node != NULL && node->is_dir) {
        int bottom_y = body_y + body_h;
        int hdr_h = 30;
        int split_h = bottom_y - y;
        int both_h = split_h - SPLIT_THICK - hdr_h;
        int meta_h, list_h;

        L->detail_split_y0 = y;
        L->detail_split_h = split_h;
        if (both_h < 60) both_h = 60;
        meta_h = both_h * st->meta_ratio / 1000;
        {
            int min_meta = both_h >= 120 ? 54 : both_h / 3;
            int min_list = both_h >= 120 ? 54 : both_h / 3;

            if (meta_h < min_meta) meta_h = min_meta;
            if (meta_h > both_h - min_list) meta_h = both_h - min_list;
        }
        L->meta_card = (tiku_rect_t){ detail_x, y, detail_w, meta_h };
        y += meta_h;

        L->hsplit = (tiku_rect_t){ detail_x, y, detail_w, SPLIT_THICK };
        L->hsplit_hit = (tiku_rect_t){
            detail_x, y - SPLIT_HIT_PAD, detail_w,
            SPLIT_THICK + 2 * SPLIT_HIT_PAD
        };
        y += SPLIT_THICK;

        L->dir_toggle_btn = (tiku_rect_t){ detail_x, y + 2, 132, 24 };
        y += hdr_h;

        list_h = bottom_y - y;
        if (list_h < 24) list_h = 24;
        L->dir_list = (tiku_rect_t){ detail_x, y, detail_w, list_h };
        L->dir_has_sb = (st->dir_kid_count * ROW_H > list_h - 4);
        L->dir_inner = (tiku_rect_t){
            L->dir_list.x + 2,
            L->dir_list.y + 2,
            L->dir_list.w - 4 - (L->dir_has_sb ? SCROLL_W : 0),
            L->dir_list.h - 4
        };
        L->dir_sb = (tiku_rect_t){
            L->dir_list.x + L->dir_list.w - 2 - SCROLL_W,
            L->dir_list.y + 2,
            SCROLL_W,
            L->dir_list.h - 4
        };
    } else if (node != NULL) {
        int write_zone = 0;
        int quick_h = 0;
        int bottom_y = body_y + body_h;
        int val_hdr_h = 26;
        int split_h, both_h, meta_h, val_h;

        if (node->perm & VFS_PERM_W) {
            if (is_bool_node(node) || is_int_node(node)) {
                L->has_quick = 1;
                quick_h = 30;
            }
            write_zone = 32 + quick_h + 6;
            L->edit_field = (tiku_rect_t){
                detail_x, bottom_y - 28, detail_w - 74, 28
            };
            L->write_btn = (tiku_rect_t){
                detail_x + detail_w - 68, bottom_y - 28, 68, 28
            };
            if (L->has_quick) {
                int qy = L->edit_field.y - 30;
                int bw = (detail_w - 8) / 2;
                if (bw > 110) bw = 110;
                L->quick_left = (tiku_rect_t){ detail_x, qy, bw, 24 };
                L->quick_right = (tiku_rect_t){ detail_x + bw + 8, qy, bw, 24 };
            }
        }

        split_h = bottom_y - write_zone - y;
        L->detail_split_y0 = y;
        L->detail_split_h = split_h;
        both_h = split_h - SPLIT_THICK - val_hdr_h;
        if (both_h < 60) both_h = 60;

        meta_h = both_h * st->meta_ratio / 1000;
        {
            int min_meta = both_h >= 120 ? 54 : both_h / 3;
            int min_val = both_h >= 120 ? 44 : both_h / 3;

            if (meta_h < min_meta) meta_h = min_meta;
            if (meta_h > both_h - min_val) meta_h = both_h - min_val;
        }

        L->meta_card = (tiku_rect_t){ detail_x, y, detail_w, meta_h };
        y += meta_h;

        L->hsplit = (tiku_rect_t){ detail_x, y, detail_w, SPLIT_THICK };
        L->hsplit_hit = (tiku_rect_t){
            detail_x, y - SPLIT_HIT_PAD, detail_w,
            SPLIT_THICK + 2 * SPLIT_HIT_PAD
        };
        y += SPLIT_THICK;

        L->read_btn = (tiku_rect_t){ detail_x + detail_w - 86, y + 2, 86, 22 };
        y += val_hdr_h;

        val_h = bottom_y - write_zone - y;
        if (val_h < 24) val_h = 24;
        L->val_box = (tiku_rect_t){ detail_x, y, detail_w, val_h };

        {
            const tiku_font_t *mf = tiku_font_mono(0);
            int cw = tiku_text_width(mf, "M");
            int lh = mf->height + 3;
            int inner_h = val_h - 10;
            int text_w = detail_w - 10;
            int lines;

            if (cw < 4) cw = 7;
            lines = count_wrapped_lines(st->val_text, text_w / cw,
                                        st->val_truncated);
            L->val_has_sb = (inner_h > 0 && lines * lh > inner_h);
            L->val_inner = (tiku_rect_t){
                L->val_box.x + 5,
                L->val_box.y + 5,
                L->val_box.w - 10 - (L->val_has_sb ? SCROLL_W : 0),
                L->val_box.h - 10
            };
            L->val_sb = (tiku_rect_t){
                L->val_box.x + L->val_box.w - 2 - SCROLL_W,
                L->val_box.y + 2,
                SCROLL_W,
                L->val_box.h - 4
            };
        }
    }

    L->status = (tiku_rect_t){ 0, h - STATUS_H, w, STATUS_H };
}

/*---------------------------------------------------------------------------*/
/* DRAWING                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Choose a descriptive icon name for @p node. */
static const char *icon_for_node(const vfs_node_t *node)
{
    if (node->is_dir) {
        if (strcmp(node->path, "/sys") == 0) return "folder_system";
        if (strcmp(node->path, "/dev") == 0) return "microcontroller";
        if (strcmp(node->path, "/proc") == 0) return "section_processor";
        if (strcmp(node->path, "/data") == 0) return "section_storage";
        if (strcmp(node->path, "/surface") == 0) return "folder_config";
        return "folder";
    }
    if (node->is_store) return "doc_file";
    if (strncmp(node->path, "/dev/", 5) == 0) return "app_sensors";
    if (strncmp(node->path, "/surface/", 9) == 0) return "folder_prefs";
    return "doc_outline";
}

/** @brief Draw a disclosure triangle centred inside @p r. */
static void draw_chevron(tiku_surface_t *s, tiku_rect_t r, int expanded,
                         tiku_rgb_t ink)
{
    int cx = r.x + r.w / 2;
    int cy = r.y + r.h / 2;

    if (expanded) {
        for (int row = 0; row < 5; row++) {
            tiku_hline(s, cx - 4 + row, cy - 2 + row, 9 - 2 * row, ink);
        }
    } else {
        for (int col = 0; col < 5; col++) {
            tiku_vline(s, cx - 2 + col, cy - 4 + col, 9 - 2 * col, ink);
        }
    }
}

/** @brief Paint a compact rounded badge pill and return its width. */
static int draw_pill(tiku_surface_t *s, const tiku_font_t *f, int x, int y,
                     const char *label, tiku_rgb_t bg, tiku_rgb_t fg)
{
    int tw = tiku_text_width(f, label);
    int pw = tw + 10;
    int ph = f->height + 4;
    tiku_rect_t r = { x, y, pw, ph };

    tiku_fill_round(s, r, 3, TIKU_CORNER_ALL, bg);
    tiku_text(s, f, x + 5, y + 2 + f->ascent, label, fg);
    return pw;
}

/** @brief Paint the clickable breadcrumb bar and record each segment rect. */
static void paint_breadcrumbs(vfs_explorer_t *st, tiku_surface_t *s,
                              tiku_rect_t box)
{
    const tiku_font_t *f = small_font();
    const char *path = (st->selected >= 0 && st->selected < st->node_count)
                           ? st->nodes[st->selected].path : "/";
    tiku_rect_t saved = s->clip;
    int x = box.x + 6;
    int ty = box.y + (box.h - f->height) / 2 + f->ascent;
    const char *p;
    char accum[VFS_PATH_MAX];

    tiku_ui_sunken(s, box, TIKU_C_DOC);
    tiku_clip_set(s, clip_intersect(saved, tiku_inset(box, 2)));

    st->crumb_count = 0;
    snprintf(st->crumb_paths[0], VFS_PATH_MAX, "/");
    {
        int rw = tiku_text_width(f, "/") + 6;
        st->crumb_rects[0] = (tiku_rect_t){ x - 2, box.y + 2, rw, box.h - 4 };
        tiku_text(s, f, x, ty, "/", TIKU_C_TEXT);
        x += rw;
        st->crumb_count = 1;
    }

    accum[0] = '\0';
    p = path;
    if (*p == '/') p++;
    while (*p != '\0' && st->crumb_count < VFS_CRUMB_MAX) {
        char seg[VFS_NAME_MAX];
        size_t n = 0u;
        int sw;
        int is_last;

        while (*p != '\0' && *p != '/') {
            if (n + 1u < sizeof seg) seg[n++] = *p;
            p++;
        }
        seg[n] = '\0';
        if (*p == '/') p++;
        is_last = (*p == '\0');

        if (strlen(accum) + 1u + n < sizeof accum) {
            strcat(accum, "/");
            strcat(accum, seg);
        }
        tiku_text(s, f, x, ty, "\xE2\x80\xBA", tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
        x += tiku_text_width(f, "\xE2\x80\xBA") + 4;

        sw = tiku_text_width(f, seg) + 4;
        snprintf(st->crumb_paths[st->crumb_count], VFS_PATH_MAX, "%s", accum);
        st->crumb_rects[st->crumb_count] = (tiku_rect_t){
            x - 2, box.y + 2, sw, box.h - 4
        };
        tiku_text(s, f, x, ty, seg,
                  is_last ? TIKU_C_SELECT : TIKU_C_TEXT);
        x += sw + 2;
        st->crumb_count++;
    }
    tiku_clip_set(s, saved);
}

/** @brief Paint the scrollable left VFS tree pane. */
static void paint_tree(vfs_explorer_t *st, tiku_surface_t *s,
                       const explorer_layout_t *L)
{
    const tiku_font_t *f = tiku_font_plain();
    const tiku_font_t *sf = small_font();
    tiku_rect_t saved = s->clip;
    int total_h = st->visible_count * ROW_H;
    int first, last;

    tiku_ui_sunken(s, L->tree_box, TIKU_C_DOC);
    tiku_scroll_set_range(&st->tree_scroll, total_h, L->tree_inner.h);

    tiku_clip_set(s, clip_intersect(saved, L->tree_inner));
    first = st->tree_scroll.value / ROW_H;
    last = (st->tree_scroll.value + L->tree_inner.h) / ROW_H + 1;
    if (first < 0) first = 0;
    if (last > st->visible_count) last = st->visible_count;

    for (int row = first; row < last; row++) {
        int idx = st->visible[row];
        const vfs_node_t *node = &st->nodes[idx];
        int ry = L->tree_inner.y + row * ROW_H - st->tree_scroll.value;
        tiku_rect_t r = { L->tree_inner.x, ry, L->tree_inner.w, ROW_H };
        int sel = (idx == st->selected);
        tiku_rgb_t bg = sel ? TIKU_C_SELECT
                            : (row & 1) ? mix_rgb(TIKU_C_DOC, TIKU_C_PANEL, 48)
                                        : TIKU_C_DOC;
        tiku_rgb_t ink = sel ? TIKU_C_SELTEXT : TIKU_C_TEXT;
        int indent = st->writable_only ? 4 : 4 + (int)node->depth * 14;
        int x = r.x + indent;
        const char *badge = node->is_dir ? NULL
                          : (node->perm == (VFS_PERM_R | VFS_PERM_W)) ? "rw"
                          : (node->perm & VFS_PERM_W) ? "-w" : "r-";
        int badge_w = badge ? tiku_text_width(sf, badge) + 12 : 0;
        const char *label = st->writable_only ? node->path : node->name;

        tiku_fill(s, r, bg);
        if (!st->writable_only) {
            if (node->is_dir) {
                tiku_rect_t chev = { x, r.y + (r.h - 14) / 2, 14, 14 };
                draw_chevron(s, chev, node->expanded, ink);
            }
            x += 16;
        }
        if (tiku_icon_paint(s, icon_for_node(node), x, r.y + (r.h - 16) / 2, 16)) {
            x += 20;
        }
        {
            tiku_rect_t tclip = clip_intersect(
                s->clip,
                (tiku_rect_t){ x, r.y, r.x + r.w - x - badge_w - 4, r.h });
            tiku_rect_t row_saved = s->clip;

            tiku_clip_set(s, tclip);
            tiku_text(s, f, x, r.y + (r.h - f->height) / 2 + f->ascent,
                      label, ink);
            tiku_clip_set(s, row_saved);
        }
        if (badge != NULL) {
            tiku_rgb_t pbg, pfg;
            int px = r.x + r.w - badge_w - 2;
            int py = r.y + (r.h - (sf->height + 4)) / 2;

            if (sel) {
                pbg = mix_rgb(TIKU_C_SELECT, TIKU_C_DOC, 60);
                pfg = TIKU_C_SELTEXT;
            } else if (node->perm & VFS_PERM_W) {
                pbg = mix_rgb(TIKU_C_DOC, TIKU_C_TAB, 120);
                pfg = TIKU_C_TEXT;
            } else {
                pbg = mix_rgb(TIKU_C_DOC, TIKU_C_PANEL, 140);
                pfg = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
            }
            (void)draw_pill(s, sf, px, py, badge, pbg, pfg);
        }
    }
    tiku_clip_set(s, saved);

    if (L->tree_has_sb) {
        int max = tiku_scroll_max(&st->tree_scroll);
        float pos = max > 0 ? (float)st->tree_scroll.value / (float)max : 0.0f;
        float frac = total_h > 0 ? (float)L->tree_inner.h / (float)total_h : 1.0f;

        tiku_ui_scrollbar(s, L->tree_sb, pos, frac, 0);
    }
}

/** @brief Paint a BeOS-style draggable splitter track with centered grip dots. */
static void paint_splitter(tiku_surface_t *s, tiku_rect_t r,
                           int vertical, int active)
{
    tiku_rgb_t bg = active ? mix_rgb(TIKU_C_PANEL, TIKU_C_SELECT, 70)
                           : TIKU_C_PANEL;
    tiku_rgb_t dark = active ? TIKU_C_SELECT : tiku_tint(TIKU_C_PANEL, 1.45f);
    tiku_rgb_t light = tiku_tint(TIKU_C_PANEL, 0.85f);

    if (r.w <= 0 || r.h <= 0) return;
    tiku_fill(s, r, bg);
    if (vertical) {
        int cx = r.x + r.w / 2;
        int cy = r.y + r.h / 2;

        tiku_vline(s, cx - 2, r.y + 4, r.h - 8, light);
        tiku_vline(s, cx + 2, r.y + 4, r.h - 8, dark);
        for (int i = -2; i <= 2; i++) {
            int dy = cy + i * 6;
            tiku_fill(s, (tiku_rect_t){ cx - 1, dy - 1, 2, 2 }, dark);
            tiku_fill(s, (tiku_rect_t){ cx, dy, 1, 1 }, light);
        }
    } else {
        int cx = r.x + r.w / 2;
        int cy = r.y + r.h / 2;

        tiku_hline(s, r.x + 4, cy - 2, r.w - 8, light);
        tiku_hline(s, r.x + 4, cy + 2, r.w - 8, dark);
        for (int i = -2; i <= 2; i++) {
            int dx = cx + i * 6;
            tiku_fill(s, (tiku_rect_t){ dx - 1, cy - 1, 2, 2 }, dark);
            tiku_fill(s, (tiku_rect_t){ dx, cy, 1, 1 }, light);
        }
    }
}

/** @brief Paint a key/value pair inside @p max_w with muted key and dark value. */
static void draw_kv_pair(tiku_surface_t *s, const tiku_font_t *f,
                         int x, int y, int max_w,
                         const char *key, const char *val,
                         tiku_rgb_t key_ink, tiku_rgb_t val_ink)
{
    tiku_rect_t saved = s->clip;
    int kw;

    if (max_w <= 4) return;
    tiku_clip_set(s, clip_intersect(saved, (tiku_rect_t){ x, y, max_w, f->height + 2 }));
    kw = tiku_text_width(f, key);
    tiku_text(s, f, x, y + f->ascent, key, key_ink);
    tiku_text(s, f, x + kw, y + f->ascent, val, val_ink);
    tiku_clip_set(s, saved);
}

/** @brief Measure (when @p paint is 0) or paint the Descriptor card contents. */
static int render_meta_content(const vfs_explorer_t *st, tiku_surface_t *s,
                               tiku_rect_t inner, int scroll_y,
                               const vfs_node_t *node, int paint)
{
    const tiku_font_t *f = tiku_font_plain();
    const tiku_font_t *sf = small_font();
    tiku_rgb_t key_ink = tiku_dim(TIKU_C_TEXT, TIKU_C_DOC);
    tiku_rgb_t val_ink = TIKU_C_TEXT;
    int row_h = f->height + 5;
    int pill_h = sf->height + 4;
    int two_col = (inner.w >= 250);
    int col1_w = two_col ? (inner.w / 2 - 4) : inner.w;
    int col2_x = inner.x + inner.w / 2 + 4;
    int col2_w = inner.x + inner.w - col2_x;
    int y = inner.y - scroll_y;
    int start_y = y;
    char buf[64];

    if (node->is_dir) {
        int kids = 0, subdirs = 0, wkids = 0;

        for (int i = 0; i < st->node_count; i++) {
            if (st->nodes[i].parent == st->selected) {
                kids++;
                if (st->nodes[i].is_dir) subdirs++;
                if (!st->nodes[i].is_dir && (st->nodes[i].perm & VFS_PERM_W)) {
                    wkids++;
                }
            }
        }
        if (paint) {
            (void)draw_pill(s, sf, inner.x, y,
                            strcmp(node->path, "/data") == 0
                                ? "Store Directory" : "Directory",
                            mix_rgb(TIKU_C_DOC, TIKU_C_SELECT, 50), TIKU_C_TEXT);
        }
        y += pill_h + 7;

        snprintf(buf, sizeof buf, "%d (%d dirs, %d files)",
                 kids, subdirs, kids - subdirs);
        if (paint) {
            draw_kv_pair(s, f, inner.x, y, inner.w,
                         "Entries: ", buf, key_ink, val_ink);
        }
        y += row_h;

        snprintf(buf, sizeof buf, "%d nodes", wkids);
        if (paint) {
            draw_kv_pair(s, f, inner.x, y, inner.w,
                         "Writable: ", buf, key_ink, val_ink);
        }
        y += row_h;

        if (node->node_id != 0u) {
            snprintf(buf, sizeof buf, "0x%08lx", (unsigned long)node->node_id);
            if (paint) {
                draw_kv_pair(s, f, inner.x, y, inner.w,
                             "Node ID: ", buf, key_ink, val_ink);
            }
            y += row_h;
        }
        return (y - start_y) + 2;
    }

    /* Auto-wrapping status badges row. */
    {
        int px = inner.x;
        int py = y;
        const char *perm_lbl =
            (node->perm == (VFS_PERM_R | VFS_PERM_W)) ? "Read/Write"
            : (node->perm & VFS_PERM_W) ? "Write-only" : "Read-only";
        tiku_rgb_t perm_bg = (node->perm & VFS_PERM_W)
                                 ? mix_rgb(TIKU_C_DOC, TIKU_C_TAB, 120)
                                 : mix_rgb(TIKU_C_DOC, TIKU_C_PANEL, 160);
        int pw;

        pw = tiku_text_width(sf, perm_lbl) + 10;
        if (paint) (void)draw_pill(s, sf, px, py, perm_lbl, perm_bg, TIKU_C_TEXT);
        px += pw + 6;

        snprintf(buf, sizeof buf, "cap: %s", node->cap[0] ? node->cap : "-");
        pw = tiku_text_width(sf, buf) + 10;
        if (px > inner.x && px + pw > inner.x + inner.w) {
            px = inner.x;
            py += pill_h + 4;
        }
        if (paint) {
            (void)draw_pill(s, sf, px, py, buf,
                            mix_rgb(TIKU_C_DOC, TIKU_C_PANEL, 160), TIKU_C_TEXT);
        }
        px += pw + 6;

        if (node->is_secret || node->read_effect || node->read_consumes) {
            const char *tag = node->is_secret ? "secret"
                            : node->read_consumes ? "consumes" : "effect";
            tiku_rgb_t tbg = node->is_secret ? 0xf4c8c0 : 0xfae0b4;
            tiku_rgb_t tfg = node->is_secret ? 0x7c1d12 : 0x6e4200;

            pw = tiku_text_width(sf, tag) + 10;
            if (px > inner.x && px + pw > inner.x + inner.w) {
                px = inner.x;
                py += pill_h + 4;
            }
            if (paint) (void)draw_pill(s, sf, px, py, tag, tbg, tfg);
        }
        y = py + pill_h + 7;
    }

    /* Type / Unit / Range */
    if (node->vtype[0] != '\0') {
        const char *unit = node->unit[0] ? node->unit : "-";

        if (paint) {
            draw_kv_pair(s, f, inner.x, y, col1_w,
                         "Type: ", node->vtype, key_ink, val_ink);
        }
        if (two_col) {
            if (paint) {
                draw_kv_pair(s, f, col2_x, y, col2_w,
                             "Unit: ", unit, key_ink, val_ink);
            }
            y += row_h;
        } else {
            y += row_h;
            if (paint) {
                draw_kv_pair(s, f, inner.x, y, inner.w,
                             "Unit: ", unit, key_ink, val_ink);
            }
            y += row_h;
        }
        if (node->has_range) {
            snprintf(buf, sizeof buf, "%ld .. %ld",
                     (long)node->vmin, (long)node->vmax);
            if (paint) {
                draw_kv_pair(s, f, inner.x, y, inner.w,
                             "Range: ", buf, key_ink, val_ink);
            }
            y += row_h;
        }
    } else {
        if (paint) {
            draw_kv_pair(s, f, inner.x, y, inner.w,
                         "Descriptor: ", "untyped text", key_ink, val_ink);
        }
        y += row_h;
    }

    /* Read / Fresh / Cost / Node ID */
    {
        const char *rpol = node->read_pol[0] ? node->read_pol : "safe";
        const char *fresh = node->fresh[0] ? node->fresh : "-";
        const char *cost = node->cost[0] ? node->cost : "-";

        if (paint) {
            draw_kv_pair(s, f, inner.x, y, col1_w,
                         "Read: ", rpol, key_ink, val_ink);
        }
        if (two_col) {
            if (paint) {
                draw_kv_pair(s, f, col2_x, y, col2_w,
                             "Fresh: ", fresh, key_ink, val_ink);
            }
            y += row_h;
        } else {
            y += row_h;
            if (paint) {
                draw_kv_pair(s, f, inner.x, y, inner.w,
                             "Fresh: ", fresh, key_ink, val_ink);
            }
            y += row_h;
        }

        if (paint) {
            draw_kv_pair(s, f, inner.x, y,
                         (two_col && node->node_id != 0u) ? col1_w : inner.w,
                         "Cost: ", cost, key_ink, val_ink);
        }
        if (node->node_id != 0u) {
            snprintf(buf, sizeof buf, "0x%08lx", (unsigned long)node->node_id);
            if (two_col) {
                if (paint) {
                    draw_kv_pair(s, f, col2_x, y, col2_w,
                                 "ID: ", buf, key_ink, val_ink);
                }
                y += row_h;
            } else {
                y += row_h;
                if (paint) {
                    draw_kv_pair(s, f, inner.x, y, inner.w,
                                 "ID: ", buf, key_ink, val_ink);
                }
                y += row_h;
            }
        } else {
            y += row_h;
        }
    }

    return (y - start_y) + 2;
}

/** @brief Paint the scrollable Descriptor / Metadata card. */
static void paint_meta_card(vfs_explorer_t *st, tiku_surface_t *s,
                            tiku_rect_t card, const vfs_node_t *node)
{
    tiku_rect_t saved = s->clip;
    tiku_rect_t inner = tiku_inset(card, 6);
    int content_h;

    tiku_ui_sunken(s, card, TIKU_C_DOC);
    if (inner.w <= 4 || inner.h <= 4) return;

    content_h = render_meta_content(st, s, inner, 0, node, 0);
    if (content_h > inner.h && inner.w > 12) {
        inner.w -= 7;
        content_h = render_meta_content(st, s, inner, 0, node, 0);
    }
    tiku_scroll_set_range(&st->meta_scroll, content_h, inner.h);

    tiku_clip_set(s, clip_intersect(saved, inner));
    (void)render_meta_content(st, s, inner, st->meta_scroll.value, node, 1);
    tiku_clip_set(s, saved);

    /* Slim scroll thumb along right edge when metadata overflows the box. */
    if (content_h > inner.h) {
        int max = tiku_scroll_max(&st->meta_scroll);
        int track_h = card.h - 8;
        int thumb_h = track_h * inner.h / content_h;
        int thumb_y;

        if (thumb_h < 14) thumb_h = 14;
        if (thumb_h > track_h) thumb_h = track_h;
        thumb_y = card.y + 4 + (max > 0
                                    ? (track_h - thumb_h) * st->meta_scroll.value / max
                                    : 0);
        tiku_fill_round(s, (tiku_rect_t){ card.x + card.w - 6, thumb_y, 4, thumb_h },
                        2, TIKU_CORNER_ALL, tiku_tint(TIKU_C_PANEL, 1.4f));
    }
}

/** @brief Paint wrapped, scrollable monospace text inside the value box. */
static void paint_value_box(vfs_explorer_t *st, tiku_surface_t *s,
                            const explorer_layout_t *L)
{
    const tiku_font_t *mf = tiku_font_mono(0);
    const tiku_font_t *sf = small_font();
    tiku_rect_t saved = s->clip;
    tiku_rect_t inner = L->val_inner;
    int cw = tiku_text_width(mf, "M");
    int lh = mf->height + 3;
    int max_chars;
    int total_h;
    int y;
    const char *p = st->val_text;
    tiku_rgb_t ink = st->val_error ? 0x9a2618
                   : st->val_guarded ? tiku_dim(TIKU_C_TEXT, TIKU_C_DOC)
                   : TIKU_C_TEXT;

    tiku_ui_sunken(s, L->val_box, TIKU_C_DOC);
    if (inner.w <= 4 || inner.h <= 4) return;
    if (cw < 4) cw = 7;
    max_chars = inner.w / cw;
    if (max_chars < 8) max_chars = 8;
    if (max_chars > 120) max_chars = 120;

    total_h = count_wrapped_lines(st->val_text, max_chars, st->val_truncated) * lh;
    tiku_scroll_set_range(&st->val_scroll, total_h, inner.h);

    tiku_clip_set(s, clip_intersect(saved, inner));
    y = inner.y - st->val_scroll.value;

    if (*p == '\0') {
        tiku_text(s, sf, inner.x, inner.y + sf->ascent, "(empty)",
                  tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
    } else {
        while (*p != '\0' && y < inner.y + inner.h) {
            char line[128];
            int n = 0;

            while (*p != '\0' && *p != '\n' && n < max_chars &&
                   n + 1 < (int)sizeof line) {
                line[n++] = *p++;
            }
            line[n] = '\0';
            if (*p == '\n') p++;
            if (y + lh >= inner.y) {
                tiku_text(s, mf, inner.x, y + mf->ascent, line, ink);
            }
            y += lh;
        }
        if (st->val_truncated && y + lh >= inner.y && y < inner.y + inner.h) {
            tiku_text(s, sf, inner.x, y + sf->ascent, "... [truncated]",
                      tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
        }
    }
    tiku_clip_set(s, saved);

    if (L->val_has_sb) {
        int max = tiku_scroll_max(&st->val_scroll);
        float pos = max > 0 ? (float)st->val_scroll.value / (float)max : 0.0f;
        float frac = total_h > 0 ? (float)inner.h / (float)total_h : 1.0f;

        tiku_ui_scrollbar(s, L->val_sb, pos, frac, 0);
    }
}

/** @brief Paint the right-side node inspector or directory summary pane. */
static void paint_detail(vfs_explorer_t *st, tiku_surface_t *s,
                         const explorer_layout_t *L)
{
    const tiku_font_t *bf = tiku_font_bold();
    const tiku_font_t *f = tiku_font_plain();
    const tiku_font_t *sf = small_font();
    const vfs_node_t *node;
    tiku_rect_t saved = s->clip;

    if (st->selected < 0 || st->selected >= st->node_count) {
        tiku_text(s, f, L->detail.x + 8, L->detail.y + 20,
                  "Select a VFS node to inspect.", TIKU_C_TEXT);
        return;
    }
    node = &st->nodes[st->selected];

    /* Header: icon + full path */
    {
        int hx = L->header.x;
        tiku_clip_set(s, clip_intersect(saved, L->header));
        if (tiku_icon_paint(s, icon_for_node(node), hx,
                            L->header.y + (L->header.h - 20) / 2, 20)) {
            hx += 26;
        }
        tiku_text(s, bf, hx,
                  L->header.y + (L->header.h - bf->height) / 2 + bf->ascent,
                  node->path, TIKU_C_TEXT);
        tiku_clip_set(s, saved);
    }

    /* Scrollable Descriptor card + draggable horizontal splitter */
    paint_meta_card(st, s, L->meta_card, node);
    paint_splitter(s, L->hsplit, 0, st->hsplit_drag);

    if (node->is_dir) {
        tiku_ui_button(s, L->dir_toggle_btn,
                       node->expanded ? "Collapse Folder" : "Expand Folder", 0);
        if (L->dir_list.h >= 24) {
            int total_h = st->dir_kid_count * ROW_H;
            int first, last;

            tiku_ui_sunken(s, L->dir_list, TIKU_C_DOC);
            tiku_scroll_set_range(&st->val_scroll, total_h, L->dir_inner.h);
            tiku_clip_set(s, clip_intersect(saved, L->dir_inner));

            first = st->val_scroll.value / ROW_H;
            last = (st->val_scroll.value + L->dir_inner.h) / ROW_H + 1;
            if (first < 0) first = 0;
            if (last > st->dir_kid_count) last = st->dir_kid_count;

            for (int i = first; i < last; i++) {
                const vfs_node_t *kid = &st->nodes[st->dir_kids[i]];
                int row_y = L->dir_inner.y + i * ROW_H - st->val_scroll.value;
                tiku_rect_t rr = { L->dir_inner.x, row_y,
                                   L->dir_inner.w, ROW_H };
                int rx = rr.x + 6;

                if (i & 1) {
                    tiku_fill(s, rr, mix_rgb(TIKU_C_DOC, TIKU_C_PANEL, 48));
                }
                if (tiku_icon_paint(s, icon_for_node(kid), rx,
                                    rr.y + (rr.h - 16) / 2, 16)) {
                    rx += 20;
                }
                tiku_text(s, f, rx,
                          rr.y + (rr.h - f->height) / 2 + f->ascent,
                          kid->name, TIKU_C_TEXT);
                if (!kid->is_dir && (kid->perm & VFS_PERM_W)) {
                    (void)draw_pill(s, sf, rr.x + rr.w - 30,
                                    rr.y + (rr.h - (sf->height + 4)) / 2,
                                    "rw", mix_rgb(TIKU_C_DOC, TIKU_C_TAB, 120),
                                    TIKU_C_TEXT);
                }
            }
            if (st->dir_kid_count == 0) {
                tiku_text(s, sf, L->dir_inner.x + 6,
                          L->dir_inner.y + 6 + sf->ascent,
                          "(empty directory)", tiku_dim(TIKU_C_TEXT, TIKU_C_DOC));
            }
            tiku_clip_set(s, saved);

            if (L->dir_has_sb) {
                int max = tiku_scroll_max(&st->val_scroll);
                float pos = max > 0 ? (float)st->val_scroll.value / (float)max : 0.0f;
                float frac = total_h > 0 ? (float)L->dir_inner.h / (float)total_h : 1.0f;

                tiku_ui_scrollbar(s, L->dir_sb, pos, frac, 0);
            }
        }
        return;
    }

    /* Value header + explicit Read Now button */
    tiku_text(s, bf, L->detail.x,
              L->read_btn.y + (L->read_btn.h - bf->height) / 2 + bf->ascent,
              "Value", TIKU_C_TEXT);
    if ((node->perm & VFS_PERM_R) && !node->is_secret) {
        tiku_ui_button(s, L->read_btn, "Read Now",
                       st->val_guarded ? TIKU_S_DEFAULT : 0);
    }

    paint_value_box(st, s, L);

    /* Write controls */
    if (node->perm & VFS_PERM_W) {
        if (L->has_quick && is_bool_node(node)) {
            long cur = -1;
            int has_cur = parse_int_value(st->val_text, &cur);

            tiku_ui_button(s, L->quick_left, "0 (Off)",
                           (has_cur && cur == 0) ? TIKU_S_PRESSED : 0);
            tiku_ui_button(s, L->quick_right, "1 (On)",
                           (has_cur && cur != 0) ? TIKU_S_PRESSED : 0);
        } else if (L->has_quick && is_int_node(node)) {
            tiku_ui_button(s, L->quick_left, "- 1", 0);
            tiku_ui_button(s, L->quick_right, "+ 1", 0);
        }
        tiku_ui_textfield_scroll(s, L->edit_field, st->field.text,
                                 st->editing ? st->field.caret : -1,
                                 st->editing ? st->field.sel_a : 0,
                                 st->editing ? st->field.sel_b : 0,
                                 st->editing ? TIKU_S_FOCUS : 0,
                                 st->field_input.scroll);
        tiku_ui_button(s, L->write_btn, "Write", TIKU_S_DEFAULT);
    }
}

/** @brief Paint the complete VFS Explorer window. */
static void explorer_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    vfs_explorer_t *st = app;
    explorer_layout_t L;
    const tiku_font_t *sf = small_font();
    const vfs_node_t *node;
    int can_up;

    (void)id;
    st->w = s->w;
    st->h = s->h;
    compute_layout(st, &L);

    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    node = (st->selected >= 0 && st->selected < st->node_count)
               ? &st->nodes[st->selected] : NULL;
    can_up = (node != NULL && node->parent >= 0);

    tiku_ui_button(s, L.up_btn, "Up", can_up ? 0 : TIKU_S_DISABLED);
    paint_breadcrumbs(st, s, L.crumbs_box);
    tiku_ui_button(s, L.filter_btn, st->writable_only ? "Writable" : "All",
                   st->writable_only ? TIKU_S_PRESSED : 0);
    tiku_ui_button(s, L.live_btn, "Live",
                   st->live_mode ? TIKU_S_PRESSED : 0);
    tiku_ui_button(s, L.refresh_btn, "Refresh", 0);

    paint_tree(st, s, &L);
    paint_splitter(s, L.vsplit, 1, st->vsplit_drag);
    paint_detail(st, s, &L);

    /* Status strip */
    tiku_fill(s, L.status, tiku_tint(TIKU_C_PANEL, 1.06f));
    tiku_hline(s, 0, L.status.y, s->w, tiku_tint(TIKU_C_PANEL, 1.35f));
    {
        tiku_rgb_t sink = st->status_kind > 0 ? 0x166a2e
                        : st->status_kind < 0 ? 0x9a2618
                        : tiku_dim(TIKU_C_TEXT, TIKU_C_PANEL);
        int sy = L.status.y + (L.status.h - sf->height) / 2 + sf->ascent;

        tiku_text(s, sf, PAD, sy, st->status_msg, sink);
        if (st->live_mode) {
            const char *tag = "Live 1s";
            int tw = tiku_text_width(sf, tag);
            tiku_text(s, sf, s->w - PAD - tw, sy, tag, 0x166a2e);
        }
    }
}

/*---------------------------------------------------------------------------*/
/* EVENTS AND LIFECYCLE                                                      */
/*---------------------------------------------------------------------------*/

/** @brief Publish VFS Explorer's window menu bar. */
static void publish_menus(vfs_explorer_t *st)
{
    tiku_menuset_t *set;

    if (!st->services || !st->services->menus || !st->id) return;
    set = calloc(1, sizeof *set);
    if (set == NULL) return;
    set->nmenu = 1;
    snprintf(set->menu[0].title, sizeof set->menu[0].title, "VFS Explorer");
    set->menu[0].nitem = 7;

    snprintf(set->menu[0].item[0].label, sizeof set->menu[0].item[0].label,
             "Refresh");
    set->menu[0].item[0].command = CMD_REFRESH;
    set->menu[0].item[0].enabled = 1;

    snprintf(set->menu[0].item[1].label, sizeof set->menu[0].item[1].label,
             "%s", st->live_mode ? "Stop Live Refresh" : "Live Refresh (1s)");
    set->menu[0].item[1].command = CMD_LIVE;
    set->menu[0].item[1].enabled = 1;

    snprintf(set->menu[0].item[2].label, sizeof set->menu[0].item[2].label,
             "%s", st->writable_only ? "Show All Nodes" : "Writable Nodes Only");
    set->menu[0].item[2].command = CMD_WRITABLE;
    set->menu[0].item[2].enabled = 1;

    snprintf(set->menu[0].item[3].label, sizeof set->menu[0].item[3].label,
             "Expand All");
    set->menu[0].item[3].command = CMD_EXPAND_ALL;
    set->menu[0].item[3].enabled = 1;

    snprintf(set->menu[0].item[4].label, sizeof set->menu[0].item[4].label,
             "Collapse All");
    set->menu[0].item[4].command = CMD_COLLAPSE_ALL;
    set->menu[0].item[4].enabled = 1;

    snprintf(set->menu[0].item[5].label, sizeof set->menu[0].item[5].label,
             "Reset Layout");
    set->menu[0].item[5].command = CMD_RESET_LAYOUT;
    set->menu[0].item[5].enabled = 1;

    snprintf(set->menu[0].item[6].label, sizeof set->menu[0].item[6].label,
             "Close");
    set->menu[0].item[6].command = CMD_QUIT;
    set->menu[0].item[6].enabled = 1;

    (void)st->services->menus(st->services->ctx, st->id, set);
    free(set);
}

/** @brief Handle a pointer press on a vertical scrollbar. */
static int handle_sb_down(tiku_scroll_t *sc, tiku_rect_t sb, int has_sb,
                          int view_h, int step, int x, int y,
                          int *dragging, int *drag_off)
{
    int max = tiku_scroll_max(sc);
    int total_h = sc->total > 0 ? sc->total : view_h;
    float pos = max > 0 ? (float)sc->value / (float)max : 0.0f;
    float frac = total_h > 0 ? (float)view_h / (float)total_h : 1.0f;
    tiku_rect_t thumb = tiku_ui_scrollbar_thumb(sb, pos, frac, 0);
    int arrow = sb.w;

    if (!has_sb || !pt_in(sb, x, y)) return 0;
    if (y < sb.y + arrow) {
        tiku_scroll_to(sc, sc->value - step);
    } else if (y >= sb.y + sb.h - arrow) {
        tiku_scroll_to(sc, sc->value + step);
    } else if (y >= thumb.y && y < thumb.y + thumb.h) {
        *dragging = 1;
        *drag_off = y - thumb.y;
    } else if (y < thumb.y) {
        tiku_scroll_to(sc, sc->value - tiku_scroll_page(sc));
    } else {
        tiku_scroll_to(sc, sc->value + tiku_scroll_page(sc));
    }
    return 1;
}

/** @brief Update a vertical scrollbar position while dragging its thumb. */
static void handle_sb_move(tiku_scroll_t *sc, tiku_rect_t sb, int view_h,
                           int drag_off, int y)
{
    int max = tiku_scroll_max(sc);
    int total_h = sc->total > 0 ? sc->total : view_h;
    int arrow = sb.w;
    float frac = total_h > 0 ? (float)view_h / (float)total_h : 1.0f;
    tiku_rect_t thumb = tiku_ui_scrollbar_thumb(sb, 0.0f, frac, 0);
    int track = sb.h - 2 * arrow - thumb.h;

    if (track > 0 && max > 0) {
        int rel = y - (sb.y + arrow) - drag_off;
        if (rel < 0) rel = 0;
        if (rel > track) rel = track;
        tiku_scroll_to(sc, rel * max / track);
    }
}

/** @brief Step an integer node's value by @p delta and write immediately. */
static void step_int_node(vfs_explorer_t *st, long delta)
{
    const vfs_node_t *node;
    long cur = 0, next;
    char buf[32];

    if (st->selected < 0 || st->selected >= st->node_count) return;
    node = &st->nodes[st->selected];
    if (!parse_int_value(st->field.text, &cur) &&
        !parse_int_value(st->val_text, &cur)) {
        cur = node->has_range ? node->vmin : 0;
    }
    next = cur + delta;
    if (node->has_range) {
        if (next < node->vmin) next = node->vmin;
        if (next > node->vmax) next = node->vmax;
    } else if (strcmp(node->vtype, "u32") == 0 && next < 0) {
        next = 0;
    }
    snprintf(buf, sizeof buf, "%ld", next);
    write_selected(st, buf);
}

/** @brief Handle pointer, keyboard, text and resize events. */
static int explorer_event(void *state, const tiku_event_t *ev)
{
    vfs_explorer_t *st = state;
    explorer_layout_t L;
    const vfs_node_t *node;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) return 1;
    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        int had_split = st->vsplit_drag || st->hsplit_drag;

        st->vsplit_drag = 0;
        st->hsplit_drag = 0;
        st->sb_dragging = 0;
        st->list_dragging = 0;
        st->meta_dragging = 0;
        st->val_dragging = 0;
        st->val_sb_dragging = 0;
        st->dir_press_row = -1;
        if (st->editing) {
            set_text_focus(st, 0);
            request_redraw(st);
        } else if (had_split) {
            request_redraw(st);
        }
        return 0;
    }

    compute_layout(st, &L);
    node = (st->selected >= 0 && st->selected < st->node_count)
               ? &st->nodes[st->selected] : NULL;

    /* Route text field input while editing (or during pointer selection drag). */
    if (node != NULL && !node->is_dir && (node->perm & VFS_PERM_W)) {
        int in_field = (ev->type == TIKU_EVENT_POINTER_DOWN) &&
                       pt_in(L.edit_field, ev->x, ev->y);

        if (in_field && !st->editing) {
            set_text_focus(st, 1);
        }
        if (st->editing && (ev->type == TIKU_EVENT_KEY_DOWN ||
                            ev->type == TIKU_EVENT_TEXT_INPUT ||
                            in_field || st->field_input.dragging)) {
            tiku_field_result_t r = tiku_field_event(&st->field,
                                                     &st->field_input, ev,
                                                     L.edit_field, 1);
            if (r == TIKU_FIELD_COMMITTED) {
                write_selected(st, st->field.text);
                request_redraw(st);
                return 0;
            }
            if (r == TIKU_FIELD_CANCELLED) {
                set_text_focus(st, 0);
                read_selected(st, 0, 0);
                request_redraw(st);
                return 0;
            }
            if (r != TIKU_FIELD_IGNORED || in_field) {
                request_redraw(st);
                return 0;
            }
        }
    }

    if (ev->type == TIKU_EVENT_POINTER_MOVE) {
        if (st->vsplit_drag) {
            int avail_w = st->w - 2 * PAD - SPLIT_THICK;
            if (avail_w > 0) {
                int desired = ev->x - PAD - SPLIT_THICK / 2;
                int ratio = desired * 1000 / avail_w;
                if (ratio < 180) ratio = 180;
                if (ratio > 780) ratio = 780;
                st->tree_ratio = ratio;
                request_redraw(st);
            }
            return 0;
        }
        if (st->hsplit_drag) {
            int fixed_below = (node != NULL && node->is_dir) ? 30 : 26;
            int both_h = L.detail_split_h - SPLIT_THICK - fixed_below;
            if (both_h > 0) {
                int desired = ev->y - L.detail_split_y0 - SPLIT_THICK / 2;
                int ratio = desired * 1000 / both_h;
                if (ratio < 150) ratio = 150;
                if (ratio > 850) ratio = 850;
                st->meta_ratio = ratio;
                request_redraw(st);
            }
            return 0;
        }
        if (st->sb_dragging && L.tree_has_sb) {
            handle_sb_move(&st->tree_scroll, L.tree_sb, L.tree_inner.h,
                           st->sb_drag_off, ev->y);
            request_redraw(st);
            return 0;
        }
        if (st->val_sb_dragging && node != NULL) {
            if (node->is_dir && L.dir_has_sb) {
                handle_sb_move(&st->val_scroll, L.dir_sb, L.dir_inner.h,
                               st->val_sb_drag_off, ev->y);
                request_redraw(st);
            } else if (!node->is_dir && L.val_has_sb) {
                handle_sb_move(&st->val_scroll, L.val_sb, L.val_inner.h,
                               st->val_sb_drag_off, ev->y);
                request_redraw(st);
            }
            return 0;
        }
        if (st->list_dragging) {
            int dy = st->list_drag_y - ev->y;
            if (dy > 5 || dy < -5) st->list_drag_moved = 1;
            if (st->list_drag_moved) {
                tiku_scroll_to(&st->tree_scroll, st->list_drag_start + dy);
                request_redraw(st);
            }
            return 0;
        }
        if (st->meta_dragging) {
            int dy = st->meta_drag_y - ev->y;
            if (dy > 3 || dy < -3) {
                tiku_scroll_to(&st->meta_scroll, st->meta_drag_start + dy);
                request_redraw(st);
            }
            return 0;
        }
        if (st->val_dragging) {
            int dy = st->val_drag_y - ev->y;
            if (dy > 5 || dy < -5) st->val_drag_moved = 1;
            if (st->val_drag_moved) {
                tiku_scroll_to(&st->val_scroll, st->val_drag_start + dy);
                request_redraw(st);
            }
            return 0;
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_UP) {
        int had_split = st->vsplit_drag || st->hsplit_drag;
        int tap_dir_row = (!st->val_drag_moved && st->dir_press_row >= 0)
                              ? st->dir_press_row : -1;

        st->vsplit_drag = 0;
        st->hsplit_drag = 0;
        st->sb_dragging = 0;
        st->list_dragging = 0;
        st->meta_dragging = 0;
        st->val_dragging = 0;
        st->val_sb_dragging = 0;
        st->dir_press_row = -1;

        if (tap_dir_row >= 0 && tap_dir_row < st->dir_kid_count &&
            node != NULL && node->is_dir) {
            int kid = st->dir_kids[tap_dir_row];
            st->writable_only = 0;
            if (!st->nodes[st->selected].expanded) {
                toggle_expand(st, st->selected);
            }
            select_node(st, kid, L.tree_inner.h);
            request_redraw(st);
            return 0;
        }
        if (had_split) request_redraw(st);
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_DOWN) {
        /* Any tap outside the edit field leaves edit mode cleanly. */
        if (st->editing && !pt_in(L.edit_field, ev->x, ev->y) &&
            !pt_in(L.write_btn, ev->x, ev->y)) {
            set_text_focus(st, 0);
        }

        if (pt_in(L.up_btn, ev->x, ev->y) && node != NULL && node->parent >= 0) {
            select_node(st, node->parent, L.tree_inner.h);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.filter_btn, ev->x, ev->y)) {
            st->writable_only = !st->writable_only;
            rebuild_visible(st);
            if (st->visible_count > 0 &&
                visible_row_of(st, st->selected) < 0) {
                select_node(st, st->visible[0], L.tree_inner.h);
            }
            publish_menus(st);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.live_btn, ev->x, ev->y)) {
            st->live_mode = !st->live_mode;
            st->last_live_us = 0;
            publish_menus(st);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.refresh_btn, ev->x, ev->y)) {
            load_tree(st);
            read_selected(st, 0, 0);
            set_default_status(st);
            request_redraw(st);
            return 0;
        }
        if (pt_in(L.crumbs_box, ev->x, ev->y)) {
            for (int i = 0; i < st->crumb_count; i++) {
                if (!pt_in(st->crumb_rects[i], ev->x, ev->y)) continue;
                if (strcmp(st->crumb_paths[i], "/") == 0) {
                    st->writable_only = 0;
                    set_all_expanded(st, 0);
                    if (st->visible_count > 0) {
                        select_node(st, st->visible[0], L.tree_inner.h);
                    }
                } else {
                    int idx = find_node(st, st->crumb_paths[i]);
                    if (idx >= 0) {
                        st->writable_only = 0;
                        reveal_node(st, idx);
                        if (st->nodes[idx].is_dir && !st->nodes[idx].expanded) {
                            toggle_expand(st, idx);
                        }
                        select_node(st, idx, L.tree_inner.h);
                    }
                }
                publish_menus(st);
                request_redraw(st);
                return 0;
            }
            return 0;
        }

        if (handle_sb_down(&st->tree_scroll, L.tree_sb, L.tree_has_sb,
                           L.tree_inner.h, ROW_H, ev->x, ev->y,
                           &st->sb_dragging, &st->sb_drag_off)) {
            request_redraw(st);
            return 0;
        }

        if (pt_in(L.vsplit_hit, ev->x, ev->y)) {
            st->vsplit_drag = 1;
            request_redraw(st);
            return 0;
        }

        if (pt_in(L.tree_inner, ev->x, ev->y)) {
            int row = (ev->y - L.tree_inner.y + st->tree_scroll.value) / ROW_H;

            st->list_dragging = 1;
            st->list_drag_y = ev->y;
            st->list_drag_start = st->tree_scroll.value;
            st->list_drag_moved = 0;

            if (row >= 0 && row < st->visible_count) {
                int idx = st->visible[row];
                vfs_node_t *hit = &st->nodes[idx];
                int indent = st->writable_only ? 4 : 4 + (int)hit->depth * 14;
                int chev_end = L.tree_inner.x + indent + 20;
                int is_dbl = (idx == st->last_click_node && ev->time_us > 0 &&
                              ev->time_us - st->last_click_us <= DOUBLE_CLICK_US);

                st->last_click_node = idx;
                st->last_click_us = ev->time_us;

                if (hit->is_dir && !st->writable_only &&
                    (ev->x < chev_end || is_dbl || idx == st->selected)) {
                    toggle_expand(st, idx);
                }
                select_node(st, idx, L.tree_inner.h);
                request_redraw(st);
            }
            return 0;
        }

        /* Inspector actions (buttons first so splitter padding never steals clicks). */
        if (node != NULL && node->is_dir) {
            if (pt_in(L.dir_toggle_btn, ev->x, ev->y)) {
                toggle_expand(st, st->selected);
                request_redraw(st);
                return 0;
            }
            if (pt_in(L.hsplit_hit, ev->x, ev->y)) {
                st->hsplit_drag = 1;
                request_redraw(st);
                return 0;
            }
            if (pt_in(L.meta_card, ev->x, ev->y)) {
                st->meta_dragging = 1;
                st->meta_drag_y = ev->y;
                st->meta_drag_start = st->meta_scroll.value;
                return 0;
            }
            if (handle_sb_down(&st->val_scroll, L.dir_sb, L.dir_has_sb,
                               L.dir_inner.h, ROW_H, ev->x, ev->y,
                               &st->val_sb_dragging, &st->val_sb_drag_off)) {
                request_redraw(st);
                return 0;
            }
            if (pt_in(L.dir_inner, ev->x, ev->y)) {
                int row = (ev->y - L.dir_inner.y + st->val_scroll.value) / ROW_H;
                st->val_dragging = 1;
                st->val_drag_y = ev->y;
                st->val_drag_start = st->val_scroll.value;
                st->val_drag_moved = 0;
                st->dir_press_row = (row >= 0 && row < st->dir_kid_count) ? row : -1;
                return 0;
            }
        } else if (node != NULL) {
            if ((node->perm & VFS_PERM_R) && !node->is_secret &&
                pt_in(L.read_btn, ev->x, ev->y)) {
                read_selected(st, 1, 0);
                set_status(st, 0, "Sampled node value.");
                request_redraw(st);
                return 0;
            }
            if (node->perm & VFS_PERM_W) {
                if (L.has_quick && is_bool_node(node)) {
                    if (pt_in(L.quick_left, ev->x, ev->y)) {
                        write_selected(st, "0");
                        request_redraw(st);
                        return 0;
                    }
                    if (pt_in(L.quick_right, ev->x, ev->y)) {
                        write_selected(st, "1");
                        request_redraw(st);
                        return 0;
                    }
                } else if (L.has_quick && is_int_node(node)) {
                    if (pt_in(L.quick_left, ev->x, ev->y)) {
                        step_int_node(st, -1);
                        request_redraw(st);
                        return 0;
                    }
                    if (pt_in(L.quick_right, ev->x, ev->y)) {
                        step_int_node(st, 1);
                        request_redraw(st);
                        return 0;
                    }
                }
                if (pt_in(L.write_btn, ev->x, ev->y)) {
                    write_selected(st, st->field.text);
                    request_redraw(st);
                    return 0;
                }
            }
            if (pt_in(L.hsplit_hit, ev->x, ev->y)) {
                st->hsplit_drag = 1;
                request_redraw(st);
                return 0;
            }
            if (pt_in(L.meta_card, ev->x, ev->y)) {
                st->meta_dragging = 1;
                st->meta_drag_y = ev->y;
                st->meta_drag_start = st->meta_scroll.value;
                return 0;
            }
            if (handle_sb_down(&st->val_scroll, L.val_sb, L.val_has_sb,
                               L.val_inner.h, 20, ev->x, ev->y,
                               &st->val_sb_dragging, &st->val_sb_drag_off)) {
                request_redraw(st);
                return 0;
            }
            if (pt_in(L.val_box, ev->x, ev->y)) {
                st->val_dragging = 1;
                st->val_drag_y = ev->y;
                st->val_drag_start = st->val_scroll.value;
                st->val_drag_moved = 0;
                return 0;
            }
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        int cur_row = visible_row_of(st, st->selected);

        switch (ev->key) {
        case TIKU_KEY_UP:
            if (cur_row > 0) {
                select_node(st, st->visible[cur_row - 1], L.tree_inner.h);
                request_redraw(st);
            }
            return 0;
        case TIKU_KEY_DOWN:
            if (cur_row >= 0 && cur_row + 1 < st->visible_count) {
                select_node(st, st->visible[cur_row + 1], L.tree_inner.h);
                request_redraw(st);
            }
            return 0;
        case TIKU_KEY_RIGHT:
            if (node != NULL && node->is_dir && !st->writable_only) {
                if (!node->expanded) {
                    toggle_expand(st, st->selected);
                } else if (cur_row + 1 < st->visible_count &&
                           st->nodes[st->visible[cur_row + 1]].parent ==
                               st->selected) {
                    select_node(st, st->visible[cur_row + 1], L.tree_inner.h);
                }
                request_redraw(st);
            }
            return 0;
        case TIKU_KEY_LEFT:
            if (node != NULL && !st->writable_only) {
                if (node->is_dir && node->expanded) {
                    toggle_expand(st, st->selected);
                } else if (node->parent >= 0) {
                    select_node(st, node->parent, L.tree_inner.h);
                }
                request_redraw(st);
            }
            return 0;
        case TIKU_KEY_RETURN:
        case ' ':
            if (node != NULL && node->is_dir && !st->writable_only) {
                toggle_expand(st, st->selected);
                request_redraw(st);
            } else if (node != NULL && !node->is_dir &&
                       (node->perm & VFS_PERM_W)) {
                set_text_focus(st, 1);
                request_redraw(st);
            }
            return 0;
        case TIKU_KEY_F5:
        case 'r':
            load_tree(st);
            read_selected(st, 0, 0);
            set_default_status(st);
            request_redraw(st);
            return 0;
        default:
            break;
        }
    }
    return 0;
}

/** @brief Handle menu bar selections. */
static int explorer_pick(void *state, uint32_t window, int command)
{
    vfs_explorer_t *st = state;

    (void)window;
    switch (command) {
    case CMD_REFRESH:
        load_tree(st);
        read_selected(st, 0, 0);
        set_default_status(st);
        request_redraw(st);
        break;
    case CMD_LIVE:
        st->live_mode = !st->live_mode;
        st->last_live_us = 0;
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_WRITABLE:
        st->writable_only = !st->writable_only;
        rebuild_visible(st);
        if (st->visible_count > 0 && visible_row_of(st, st->selected) < 0) {
            select_node(st, st->visible[0], 0);
        }
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_EXPAND_ALL:
        st->writable_only = 0;
        set_all_expanded(st, 1);
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_COLLAPSE_ALL:
        st->writable_only = 0;
        set_all_expanded(st, 0);
        if (st->visible_count > 0) select_node(st, st->visible[0], 0);
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_RESET_LAYOUT:
        st->tree_ratio = TREE_RATIO_DEF;
        st->meta_ratio = META_RATIO_DEF;
        tiku_scroll_to(&st->meta_scroll, 0);
        tiku_scroll_to(&st->val_scroll, 0);
        request_redraw(st);
        break;
    case CMD_QUIT:
        return 1;
    default:
        break;
    }
    return 0;
}

/** @brief Periodic tick: refresh live node value every second when Live is on. */
static void explorer_tick(void *state, int64_t now_us)
{
    vfs_explorer_t *st = state;

    if (!st->live_mode || now_us <= 0) return;
    if (st->last_live_us == 0 || now_us - st->last_live_us >= LIVE_PERIOD_US) {
        st->last_live_us = now_us;
        if (st->selected >= 0 && st->selected < st->node_count &&
            !st->nodes[st->selected].is_dir) {
            read_selected(st, 0, st->editing);
            request_redraw(st);
        }
    }
}

/** @brief Open the VFS Explorer window and load the kernel VFS tree. */
static int explorer_start(void **state, const tiku_app_services_t *services)
{
    vfs_explorer_t *st;

    if (!services) return -1;
    if (!(services->open_drawn && services->redraw) &&
        !(services->open && services->frame)) {
        return -1;
    }
    st = calloc(1, sizeof *st);
    if (st == NULL) return -1;

    st->services = services;
    st->w = EXPLORER_W;
    st->h = EXPLORER_H;
    st->tree_ratio = TREE_RATIO_DEF;
    st->meta_ratio = META_RATIO_DEF;
    st->selected = -1;
    st->last_click_node = -1;
    st->dir_press_row = -1;
    tiku_scroll_init(&st->tree_scroll, ROW_H);
    tiku_scroll_init(&st->meta_scroll, 20);
    tiku_scroll_init(&st->val_scroll, 20);
    tiku_field_start(&st->field, "");
    tiku_field_input_init(&st->field_input);

    load_tree(st);
    read_selected(st, 0, 0);
    set_default_status(st);

    if (services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "VFS Explorer",
                                      st->w, st->h, explorer_paint, st);
    } else {
        st->id = services->open(services->ctx, "VFS Explorer", st->w, st->h);
    }
    if (!st->id) {
        free(st);
        return -1;
    }
    if (services->sizeable) services->sizeable(services->ctx, st->id);
    publish_menus(st);
    request_redraw(st);
    *state = st;
    return 0;
}

/** @brief Release VFS Explorer state on window close. */
static void explorer_stop(void *state)
{
    vfs_explorer_t *st = state;

    if (st == NULL) return;
    tiku_surface_free(st->frame);
    free(st);
}

const tiku_app_descriptor_t surface_vfs_explorer_app = {
    .id = "org.tikuos.vfs-explorer",
    .name = "VFS Explorer",
    .start = explorer_start,
    .stop = explorer_stop,
    .event = explorer_event,
    .tick = explorer_tick,
    .pick = explorer_pick
};

#ifdef SURFACE_APP_MODULE
const tiku_app_export_t tiku_app_v1 = {
    TIKU_APP_ABI, sizeof surface_vfs_explorer_app, &surface_vfs_explorer_app
};
#endif
