/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * posix.c - Desktop POSIX services
 *
 * Adapts the file, directory and C library operations required by the desktop
 * to TikuOS.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "bridge.h"
#include "documents.h"
#if SURFACE_APP_PROCESSES
#include "app_files.h"
#include "../platform/tikuos/app_worker.h"
#endif
#include "tiku_posix.h"
#include "tiku_posix_media.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <reent.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

/*---------------------------------------------------------------------------*/
/* CONSTANTS                                                                 */
/*---------------------------------------------------------------------------*/

/*
 * The desktop and its job worker share the in-memory file tree under a lock.
 * The tree and the C library heap occupy the runtime's PSRAM arena.
 * The system calls here take precedence over the libnosys stubs.
 */

#define NAME_MAX_BYTES 128
/* Without a home on a card, Desktop and Documents take nothing new and hold
 * one of these files. */
#define SURFACE_HOME_NOTE "No SD card - nothing is saved here.txt"
#define SURFACE_HOME_NOTE_TEXT "The home is on the SD card, and no card was in the board\n" \
    "when it started. Insert a card and restart the board to save files.\n"
#define SURFACE_READONLY_NOTE "Nothing is saved here.txt"
#define SURFACE_READONLY_NOTE_TEXT "This folder takes no files. The files of the SD card are in /Card,\n" \
    "which is read-only.\n"
#define SURFACE_HOME_CARD "home"        /* the home's folder on the card */
#define FDS 48
#define FIRST_FD 3

/*---------------------------------------------------------------------------*/
/* THE TREE                                                                  */
/*---------------------------------------------------------------------------*/

typedef struct rnode {
    char name[NAME_MAX_BYTES];
    struct rnode *parent, *child, *next;
    unsigned char *data;
    size_t size, cap;
    mode_t mode;
    ino_t ino;
    time_t mtime;
    int opened, unlinked;
    int frozen;   /**< a folder that takes no changes: a home folder without a card's home,
                       * a read-only card's */
    struct card_node *card;   /**< set for nodes on the card: /Card and the home */
    struct xattr *attrs;      /**< its extended attributes */
    uint32_t born, counted;   /**< observation window it was created in, and */
    uint32_t changes;         /**< its changes counted in window `counted` */
} rnode_t;

static rnode_t *root;
/* Every change made to the tree counts here: creation, removal, renaming,
 * writing, truncation, and modes and times that change.  A call that
 * changes nothing does not count, and a descriptor's writes count at its
 * first write and at its close, so a file being copied in does not make
 * every view re-list at each write.  tiku_posix_mutations() hands the count
 * to the posix backend, which reports a quiet tree to the views; each call
 * starts a new observation window.  A file created and removed within one
 * window is no change: its counts are taken back. */
static uint64_t mutations;
static uint32_t window = 1;

int tiku_posix_mutations(uint64_t *count)
{
    *count = mutations;
    window++;
    return 0;
}

/* Each change also records the directory whose listing it changes: the
 * changed node's parent, or the root for the root.  A reader keeps its own
 * place in this ring (tiku_posix_changes()), so a view re-lists only when
 * its own folder, or one above it, changed. */
static tiku_posix_media_changes_t change_log;

static void change_in(const rnode_t *n)
{
    const rnode_t *dir = n->parent != NULL ? n->parent : n;

    tiku_posix_media_changed(&change_log, dir->ino);
}

static void enter(void);
static void leave(void);
static unsigned card_observe(void);

int tiku_posix_changes(uint64_t *next, uint64_t *dirs, int max, int *complete)
{
    enter();
    (void)card_observe();
    int n = tiku_posix_media_changes(&change_log, next, dirs, max, complete);
    leave();
    return n;
}

/** @brief Write into @p out the path of @p n below @p at, whose path is
 *  @p out's first @p len bytes.  @return 0 when found below @p at */
static int path_below(const rnode_t *at, uint64_t ino, char *out, size_t max, size_t len)
{
    for (const rnode_t *c = at->child; c != NULL; c = c->next) {
        size_t k = strlen(c->name);

        if (len + 1u + k >= max) continue;
        out[len] = '/';
        memcpy(out + len + 1u, c->name, k + 1u);
        if (c->ino == ino || (S_ISDIR(c->mode) && path_below(c, ino, out, max, len + 1u + k) == 0)) {
            return 0;
        }
    }
    out[len] = '\0';
    return -1;
}

int tiku_posix_path_of(uint64_t ino, char *out, size_t max)
{
    int r = -1;

    if (out == NULL || max < 2u) return -1;
    enter();
    if (root != NULL && root->ino == ino) {
        snprintf(out, max, "/");
        r = 0;
    } else if (root != NULL) {
        out[0] = '\0';
        r = path_below(root, ino, out, max, 0u);
    }
    leave();
    return r;
}

/** @brief Count one change to @p n. */
static void changed(rnode_t *n)
{
    change_in(n);
    mutations++;
    if (n->counted != window) {
        n->counted = window;
        n->changes = 0;
    }
    n->changes++;
}

/** @brief Count the removal of @p n, or take back its changes when it was
 *  created in this window. */
static void removed(rnode_t *n)
{
    change_in(n);
    if (n->born == window && n->counted == window) mutations -= n->changes;
    else mutations++;
}
static ino_t next_ino = 2;
static char cwd[PATH_MAX] = "/";

typedef struct {
    rnode_t *node;
    off_t pos;
    int flags;
    uint64_t reader;   /**< a card file's open reader, or 0 */
    unsigned gen;      /**< opens of this number so far */
    int busy;          /**< a card request on it is outstanding */
    int wrote;   /**< 0 unwritten, 1 its first write counted, 2 written since */
    int stored;   /**< a settings file's index + 1 when on the store, else 0 */
    int stored_main;   /**< the settings file itself, opened to write */
    int lock;          /**< LOCK_SH or LOCK_EX while it holds its file's, or 0 */
#if SURFACE_APP_PROCESSES
    unsigned owner;
#endif
} fd_t;
static fd_t fds[FDS];

/*---------------------------------------------------------------------------*/
/* THE LAYER'S LOCK                                                          */
/*---------------------------------------------------------------------------*/
/* One lock over the tree, the descriptors, the directory streams and the
 * card's listing state.  Each system call below holds it from entry to
 * return, and a call made inside another holds it again.  A card request
 * gives back every hold while the owner runs it and takes them again after,
 * so other threads use the layer meanwhile; what a call keeps across that
 * wait is a card node, which is freed only after the last such wait ends,
 * or a descriptor it marked busy.  The kernel thread enters the layer only
 * before the desktop thread starts, when no other thread holds it, and runs
 * its card requests itself. */
static pthread_mutex_t layer = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t layer_moved = PTHREAD_COND_INITIALIZER;
static pthread_t layer_owner;   /* the holder, 0 when free; read by any thread */
static unsigned layer_depth;    /* the holder's holds */

static void enter(void)
{
    pthread_t self = pthread_self();

    if (__atomic_load_n(&layer_owner, __ATOMIC_RELAXED) == self) {
        layer_depth++;
        return;
    }
    (void)pthread_mutex_lock(&layer);
    __atomic_store_n(&layer_owner, self, __ATOMIC_RELAXED);
    layer_depth = 1u;
}

static void leave(void)
{
    if (--layer_depth == 0u) {
        __atomic_store_n(&layer_owner, (pthread_t)0, __ATOMIC_RELAXED);
        (void)pthread_mutex_unlock(&layer);
    }
}

/** @brief Give back every hold; the number of them, for enter_again(). */
static unsigned leave_all(void)
{
    unsigned held = layer_depth;

    if (held != 0u) {
        layer_depth = 1u;
        leave();
    }
    return held;
}

static void enter_again(unsigned held)
{
    if (held != 0u) {
        enter();
        layer_depth = held;
    }
}

/** @brief Wait, without the lock, until another thread announces a change;
 *  the caller holds the lock as before on return. */
static void await_change(void)
{
    unsigned held = layer_depth;

    __atomic_store_n(&layer_owner, (pthread_t)0, __ATOMIC_RELAXED);
    layer_depth = 0u;
    (void)pthread_cond_wait(&layer_moved, &layer);
    __atomic_store_n(&layer_owner, pthread_self(), __ATOMIC_RELAXED);
    layer_depth = held;
}

static void announce_change(void) { (void)pthread_cond_broadcast(&layer_moved); }

/** @brief Seconds of wall time for a file's times, from the kernel's clock
 *  through compat/posix; 0, which Tracker shows as no date, while the clock
 *  has never been set. */
static time_t wall(void)
{
    struct timespec now;

    if (surface_os_clock_state() == SURFACE_CLOCK_UNSET ||
        clock_gettime(CLOCK_REALTIME, &now) != 0) return 0;
    return now.tv_sec;
}

static rnode_t *node_alloc(const char *name, mode_t mode)
{
    rnode_t *n = calloc(1, sizeof *n);

    if (n == NULL) return NULL;
    n->born = window;
    snprintf(n->name, sizeof n->name, "%s", name);
    n->mode = mode;
    return n;
}

static void node_publish(rnode_t *parent, rnode_t *n)
{
    n->ino = next_ino++;
    n->mtime = wall();
    n->parent = parent;
    changed(n);
    if (parent != NULL) {
        n->next = parent->child;
        parent->child = n;
        parent->mtime = n->mtime;
    }
}

static rnode_t *node_new(rnode_t *parent, const char *name, mode_t mode)
{
    rnode_t *n = node_alloc(name, mode);

    if (n != NULL) node_publish(parent, n);
    return n;
}

static void streams_pass(const rnode_t *n);

/** @brief Take @p n out of its directory; an open directory stream about to
 *  return @p n goes on to the entry after it. */
static void node_detach(rnode_t *n)
{
    rnode_t **p;

    if (n->parent == NULL) return;
    streams_pass(n);
    for (p = &n->parent->child; *p != NULL; p = &(*p)->next) {
        if (*p == n) {
            *p = n->next;
            break;
        }
    }
    n->parent->mtime = wall();
    n->parent = NULL;
    n->next = NULL;
}

static void card_forget(rnode_t *n);

static void attrs_free(rnode_t *n);

/* The node of the file written last, which surface_desktop_write_stats()
 * names: NULL before a write and after that node is freed. */
static const rnode_t *last_written;

static void node_free(rnode_t *n)
{
    if (last_written == n) last_written = NULL;
    attrs_free(n);
    free(n->data);
    card_forget(n);
    free(n);
}

static rnode_t *child_named(rnode_t *dir, const char *name, size_t len)
{
    rnode_t *c;

    for (c = dir->child; c != NULL; c = c->next) {
        if (strlen(c->name) == len && memcmp(c->name, name, len) == 0) return c;
    }
    return NULL;
}

/*---------------------------------------------------------------------------*/
/* SD CARD FILES                                                             */
/*---------------------------------------------------------------------------*/
/* The card's native media volume names its objects with '/' inside the
 * name.  /Card shows each prefix as a directory, listed when a
 * path walks into it after a change by another client, and each object
 * as a file whose bytes come through the
 * kernel's media bridge; the prefix "home" is /home, not shown in /Card.
 * A FAT32 card is read-only: its folders are frozen, and /home stays in the
 * tree.  A file opened to write holds its bytes in its node and publishes them whole
 * at fsync() or close(), one atomic replacement of at most CARD_WRITE_MAX
 * bytes; a larger one streams (LARGE FILES below).  A folder made here keeps
 * a hidden empty object, CARD_FOLDER, so it is still there after a restart. */
#define CARD_NAME TIKU_POSIX_MEDIA_NAME
#define CARD_HEAD 1024u               /* first bytes a file keeps once read */
#define CARD_ENTRIES 4096u            /* enumeration steps one listing takes */
#define CARD_UNLISTED 0               /* a directory's entries are not read */
#define CARD_LISTING 1                /* a thread is reading them */
#define CARD_LISTED 2                 /* they are in the tree */
#define CARD_WRITE_MAX TIKU_POSIX_MEDIA_CHUNK
#define CARD_FOLDER TIKU_POSIX_MEDIA_FOLDER
#define CARD_FOLDER_LEN (sizeof CARD_FOLDER - 1u)
#define CARD_TRASH ".Trash"           /* a Trash folder, as Stomme names it */
#define CARD_ORIGINS ".origins"       /* a card Trash's record of where its items came from */
#define CARD_ORIGINS_LEN 8u
#define ORIGIN_ATTR "user._trk/original_path"   /* Stomme's attribute for that */
#define CARD_STREAM ".~"              /* a large write's hidden object, at the card's root */
#define CARD_STREAM_LEN 2u

typedef struct card_node {
    char name[CARD_NAME];   /**< a file's full name; a directory's prefix */
    uint64_t epoch, rank;   /**< where the enumeration found a file */
    uint64_t id;            /**< a file's object, 0 until it is on the card */
    uint64_t folder;        /**< a directory's placeholder object, or 0 */
    uint64_t origins;       /**< a Trash's CARD_ORIGINS object, or 0 */
    int loaded;             /**< a directory's CARD_* listing state */
    unsigned char *head;    /**< a file's first bytes, once read, or NULL */
    size_t head_len;       /**< bytes in head */
    size_t stored;         /**< a file's bytes on the card */
    int staged;            /**< the node's data holds the file, for a writer */
    int dirty;             /**< and differs from the card's version */
    unsigned writers;      /**< descriptors open on it to write */
    unsigned version;   /**< counts the writes into the staged bytes */
    unsigned checked;   /**< card_generation when last found on the card */
    unsigned listed;    /**< generation of the last complete directory scan */
    int present;        /**< found while merging a directory scan */
    int streaming;   /**< written past CARD_WRITE_MAX: data holds the bytes from streamed */
    int broken;   /**< a piece of the stream failed: writes refused until the last close */
    int flushing;   /**< a piece is on its way to the card: other writers wait */
    size_t streamed;   /**< bytes of the file appended to its hidden object */
    uint64_t stream;        /**< that object, 0 until its first piece */
    char stream_name[16];   /**< its name */
} card_node_t;

/* Changes made to the card by another client, as the bridge counts them:
 * each new count starts a generation, and a file is found on the card again
 * by name before its first use in a new generation. */
static unsigned card_foreign_seen, card_generation, card_local_generation;
/* The card's space as last asked: Tracker asks for every volume's space each
 * time it looks at the volumes, and each answer is a card request.  It is
 * asked again after a change to the card, or after CARD_SPACE_US. */
#define CARD_SPACE_US 10000000u
static uint64_t card_space_bytes, card_space_free, card_space_at;
static int card_space_known;
#if TIKU_SHELL_PACKAGE_HOST
static unsigned package_publications;

void surface_desktop_card_published(void)
{
    __atomic_add_fetch(&package_publications, 1u, __ATOMIC_RELEASE);
}
#endif

/** @brief Count a media change from another client and notify both mount views. */
static unsigned card_observe(void)
{
    if (root != NULL && surface_desktop_bridge.card_mounted) {
        unsigned foreign = surface_desktop_card_foreign();
#if TIKU_SHELL_PACKAGE_HOST
        foreign += __atomic_load_n(&package_publications, __ATOMIC_ACQUIRE);
#endif

        if (foreign != card_foreign_seen) {
            card_foreign_seen = foreign;
            card_space_known = 0;
            card_generation++;
            change_in(root);
            mutations++;
        }
    }
    return card_generation;
}

/** @brief Release @p n's card information and the bytes it keeps. */
static void card_forget(rnode_t *n)
{
    if (n->card != NULL) free(n->card->head);
    free(n->card);
    n->card = NULL;
}

/** @brief Forget the first bytes kept of card file @p n. */
static void card_head_drop(rnode_t *n)
{
    free(n->card->head);
    n->card->head = NULL;
    n->card->head_len = 0;
}

/** @brief Give @p n card information named @p name; zero, or -1. */
static int card_mark(rnode_t *n, const char *name, size_t len)
{
    n->card = calloc(1, sizeof *n->card);
    if (n->card == NULL || len >= CARD_NAME) return -1;
    memcpy(n->card->name, name, len);
    n->card->name[len] = '\0';
    n->card->checked = card_generation;
    return 0;
}

/* Card nodes removed while a thread waits on a card request, which may keep
 * a pointer to one across the wait; freed after the last wait ends. */
static rnode_t *card_parked;
static unsigned card_waiting;

/** @brief Free @p n now, or after the card requests outstanding end. */
static void card_drop(rnode_t *n)
{
    if (card_waiting == 0u) {
        node_free(n);
        return;
    }
    n->next = card_parked;
    card_parked = n;
}

/** @brief End one wait counted in card_waiting; the last frees the nodes
 *  removed meanwhile. */
static void card_wait_end(void)
{
    if (--card_waiting == 0u) {
        while (card_parked != NULL) {
            rnode_t *n = card_parked;

            card_parked = n->next;
            node_free(n);
        }
    }
}

/** @brief Run one card request, with the layer's holds given back while the
 *  owner runs it. */
static void card_request(void *context, tiku_posix_media_io_t *io)
{
    (void)context;
    unsigned held;

    card_waiting++;
    held = leave_all();
    surface_desktop_card(io);
    enter_again(held);
    card_wait_end();
}

static const tiku_posix_media_t volume = {card_request, NULL};

static int card_is_trash(const rnode_t *dir);
static void card_origins_load(rnode_t *dir);
static void card_origins_save(rnode_t *dir);
static void card_remove_node(rnode_t *n);

typedef struct card_entry {
    struct card_entry *next;
    rnode_t *previous, *addition;
    char path[CARD_NAME];
    mode_t mode;
    uint64_t id, rank, epoch, size;
} card_entry_t;

/** @brief Read one names epoch under prefix into a private list. */
static int card_entries(const char *prefix, int trash, card_entry_t **entries,
                        uint64_t *folder, uint64_t *origins)
{
    tiku_posix_media_dir_t dir;
    size_t n = strlen(prefix);
    if (tiku_posix_media_opendir(&dir, prefix) < 0) return errno;
    for (unsigned step = 0; step < CARD_ENTRIES; step++) {
        tiku_posix_media_entry_t item;
        int result = tiku_posix_media_readdir(&volume, &dir, &item);
        if (result < 0) return errno;
        if (!result) {
            *folder = dir.marker;
            return 0;
        }
        const char *leaf = item.name + n;
        if (!n && item.directory && !strcmp(leaf, SURFACE_HOME_CARD) &&
            !surface_desktop_bridge.card_readonly) continue;
        if (!n && !item.directory && !strncmp(leaf, CARD_STREAM, CARD_STREAM_LEN) &&
            leaf[CARD_STREAM_LEN]) continue;
        if (trash && !item.directory && !strcmp(leaf, CARD_ORIGINS)) {
            *origins = item.id;
            continue;
        }
        card_entry_t *e = calloc(1, sizeof *e);
        if (!e) return ENOMEM;
        memcpy(e->path, item.name, sizeof e->path);
        e->mode = item.directory ? S_IFDIR | 0755 : S_IFREG | 0644;
        e->id = item.id;
        e->rank = item.rank;
        e->epoch = item.epoch;
        e->size = item.size;
        e->next = *entries;
        *entries = e;
    }
    return EOVERFLOW;
}

/** @brief Keep an unpublished writer and the folders through which it is open. */
static int card_has_writer(const rnode_t *n)
{
    if (n->card == NULL || n->card->writers != 0) return 1;
    for (rnode_t *c = n->child; c != NULL; c = c->next)
        if (card_has_writer(c)) return 1;
    return 0;
}

static void card_remove_branch(rnode_t *n)
{
    while (n->child != NULL) card_remove_branch(n->child);
    card_remove_node(n);
}

/** @brief Merge a complete snapshot; retain live descriptors and file identity checks. */
static int card_merge(rnode_t *dir, size_t prefix, card_entry_t *entries)
{
    for (card_entry_t *e = entries; e != NULL; e = e->next) {
        const char *leaf = e->path + prefix;
        rnode_t *c = child_named(dir, leaf, strlen(leaf));

        e->previous = c;
        if (c != NULL && (c->card == NULL || S_ISDIR(c->mode) == S_ISDIR(e->mode)))
            continue;
        if (c != NULL && card_has_writer(c)) return EBUSY;
        c = e->addition = node_alloc(leaf, e->mode);
        if (c == NULL || card_mark(c, e->path, strlen(e->path)) != 0) return ENOMEM;
        c->card->id = e->id;
        c->card->epoch = e->epoch;
        c->card->rank = e->rank;
        c->size = c->card->stored = (size_t)e->size;
        c->frozen = surface_desktop_bridge.card_readonly && S_ISDIR(e->mode);
    }
    for (rnode_t *c = dir->child; c != NULL; c = c->next)
        if (c->card != NULL) c->card->present = 0;
    for (card_entry_t *e = entries; e != NULL; e = e->next) {
        rnode_t *c = e->previous;

        if (e->addition != NULL) {
            if (c != NULL) card_remove_branch(c);
            c = e->addition;
            node_publish(dir, c);
            e->addition = NULL;
        }
        if (c->card != NULL) c->card->present = 1;
    }
    for (rnode_t *c = dir->child, *next; c != NULL; c = next) {
        next = c->next;
        if (c->card != NULL && !c->card->present && !card_has_writer(c))
            card_remove_branch(c);
    }
    return 0;
}

/** @brief Return 0 for a complete directory listing, or -1 with errno set. */
static int card_ready(rnode_t *dir)
{
    card_entry_t *entries = NULL;
    uint64_t folder = 0, origins = 0;
    char prefix[CARD_NAME];
    unsigned generation, local;
    int error, previous;
    size_t len;

    card_waiting++;
    while (dir->card->loaded == CARD_LISTING) await_change();
    if (dir->parent == NULL) {
        card_wait_end();
        errno = ENOENT;
        return -1;
    }
    local = card_local_generation;
    generation = card_observe();
    previous = dir->card->loaded;
    if (previous == CARD_LISTED && dir->card->listed == generation) {
        card_wait_end();
        return 0;
    }
    len = strlen(dir->card->name);
    if (len != 0 && len + 2u > sizeof prefix) {
        card_wait_end();
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(prefix, dir->card->name, len);
    if (len != 0) prefix[len++] = '/';
    prefix[len] = '\0';
    dir->card->loaded = CARD_LISTING;
    error = card_entries(prefix, card_is_trash(dir), &entries, &folder, &origins);
    if (error == 0 && (generation != card_observe() || local != card_local_generation))
        error = ESTALE;
    if (error == 0 && dir->parent == NULL) error = ENOENT;
    if (error == 0) error = card_merge(dir, len, entries);
    while (entries != NULL) {
        card_entry_t *next = entries->next;
        if (entries->addition != NULL) node_free(entries->addition);
        free(entries);
        entries = next;
    }
    if (error == 0) {
        dir->card->folder = folder;
        dir->card->origins = origins;
        if (origins != 0 && card_is_trash(dir)) card_origins_load(dir);
        dir->card->listed = generation;
    }
    dir->card->loaded = error ? previous : CARD_LISTED;
    announce_change();
    card_wait_end();
    if (error == 0) return 0;
    errno = error;
    return -1;
}

/** @brief Find a child after listing its mounted directory. */
static rnode_t *child_in(rnode_t *dir, const char *name, size_t len)
{
    if (dir->card != NULL && S_ISDIR(dir->mode) && card_ready(dir) != 0) return NULL;
    rnode_t *c = child_named(dir, name, len);
    if (c == NULL) errno = ENOENT;
    return c;
}

/** @brief Whether @p path is @p mount or under it, as an absolute path in
 *  @p full: relative to the working directory, without leading doubled
 *  slashes. */
static const char *under(const char *path, const char *mount, char full[PATH_MAX])
{
    size_t len = strlen(mount);

    if (path == NULL) return NULL;
    if (path[0] != '/') {
        snprintf(full, PATH_MAX, "%s/%s", cwd, path);
        path = full;
    }
    while (path[0] == '/' && path[1] == '/') path++;
    if (strncmp(path, mount, len) != 0 || (path[len] != '\0' && path[len] != '/')) return NULL;
    return path;
}

/** @brief Find file @p n on the card again by its name, after a change made
 *  its place in the listing stale.  0, or -1 with ENOENT or the request's
 *  errno. */
static int card_locate(rnode_t *n)
{
    tiku_posix_media_entry_t entry;
    if (tiku_posix_media_stat(&volume, n->card->name, &entry) < 0) return -1;
    n->card->epoch = entry.epoch;
    n->card->rank = entry.rank;
    n->card->id = entry.id;
    n->card->stored = (size_t)entry.size;
    if (!n->card->staged) n->size = (size_t)entry.size;
    return 0;
}

/** @brief Open @p n's object for reading, found again by name when a change
 *  to the card has moved it; the reader id, or 0. */
static uint64_t card_open(rnode_t *n)
{
    tiku_posix_media_entry_t entry = {.epoch = n->card->epoch, .rank = n->card->rank,
                                      .id = n->card->id, .size = n->card->stored};
    memcpy(entry.name, n->card->name, sizeof entry.name);
    uint64_t reader = tiku_posix_media_open(&volume, &entry);
    if (reader && entry.epoch != n->card->epoch) {
        n->card->epoch = entry.epoch;
        n->card->rank = entry.rank;
        n->card->id = entry.id;
        n->card->stored = (size_t)entry.size;
        if (!n->card->staged) n->size = (size_t)entry.size;
    }
    return reader;
}

/*---------------------------------------------------------------------------*/
/* CHANGES TO THE CARD                                                       */
/*---------------------------------------------------------------------------*/
/* One thread changes the card's objects at a time; the others wait here.
 * A node removed while a change waits or runs is freed after it ends, so a
 * caller keeps the nodes it found before the wait; one removed meanwhile has
 * no parent. */
static int card_changing;
static int reserve(rnode_t *n, size_t need);

static void card_change_begin(void)
{
    card_waiting++;
    while (card_changing) await_change();
    card_changing = 1;
}

static void card_change_end(void)
{
    card_changing = 0;
    card_local_generation++;
    card_wait_end();
    announce_change();
}

/** @brief The card name of the @p len bytes of @p leaf in card directory
 *  @p dir into @p out, with @p room bytes left over for a longer name made
 *  under it.  0, or -1 with ENAMETOOLONG or EINVAL for a name the card does
 *  not take. */
static int card_child_name(const rnode_t *dir, const char *leaf, size_t len, size_t room,
                           char out[CARD_NAME])
{
    size_t n = strlen(dir->card->name), sep = n ? 1u : 0u;

    if (len == 0 || (len == 1 && leaf[0] == '.') || (len == 2 && leaf[0] == '.' && leaf[1] == '.') ||
        (len == CARD_FOLDER_LEN && memcmp(leaf, CARD_FOLDER, len) == 0)) {
        errno = EINVAL;
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)leaf[i];

        if (c < ' ' || c == 127u || c == '\\' || c == '/') {
            errno = EINVAL;
            return -1;
        }
    }
    if (card_is_trash(dir) && len == CARD_ORIGINS_LEN && memcmp(leaf, CARD_ORIGINS, len) == 0) {
        errno = EINVAL;             /* the Trash's own record */
        return -1;
    }
    if (n == 0 && len == sizeof SURFACE_HOME_CARD - 1u && memcmp(leaf, SURFACE_HOME_CARD, len) == 0) {
        errno = EEXIST;             /* the home's folder, shown as /home */
        return -1;
    }
    if (n == 0 && len > CARD_STREAM_LEN && memcmp(leaf, CARD_STREAM, CARD_STREAM_LEN) == 0) {
        errno = EINVAL;             /* the names of large writes' hidden objects */
        return -1;
    }
    if (n + sep + len + room >= CARD_NAME) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(out, dir->card->name, n);
    if (sep) out[n] = '/';
    memcpy(out + n + sep, leaf, len);
    out[n + sep + len] = '\0';
    return 0;
}

/** @brief The name of directory @p dir's placeholder object, into @p out. */
static void card_folder_name(const rnode_t *dir, char out[CARD_NAME])
{
    snprintf(out, CARD_NAME, "%s/%s", dir->card->name, CARD_FOLDER);
}

/** @brief Publish @p len bytes at @p bytes as card object @p name, replacing
 *  object @p id, or as a new object when @p id is 0; the object's id, or 0
 *  with errno set.  The bytes are copied first: the node they come from may
 *  change while the owner writes them. */
static uint64_t card_replace(const char *name, uint64_t id, const unsigned char *bytes, size_t len)
{
    unsigned char *copy = NULL;

    if (len > CARD_WRITE_MAX) {
        errno = EFBIG;
        return 0;
    }
    if (len != 0u) {
        copy = malloc(len);
        if (copy == NULL) {
            errno = ENOMEM;
            return 0;
        }
        memcpy(copy, bytes, len);
    }
    uint64_t published = tiku_posix_media_replace(&volume, name, id, copy, len);
    free(copy);
    card_space_known = 0;
    return published;
}

/** @brief Remove card object @p id named @p name, or rename it to @p to.
 *  0, or -1 with errno set. */
static int card_move(uint64_t id, const char *name, const char *to)
{
    int result = to ? tiku_posix_media_rename(&volume, name, id, to, NULL) :
                      tiku_posix_media_unlink(&volume, name, id);
    card_space_known = 0;
    return result;
}

/*---------------------------------------------------------------------------*/
/* LARGE FILES                                                               */
/*---------------------------------------------------------------------------*/
/* A file written past CARD_WRITE_MAX streams into a hidden object at the
 * card's root, CARD_STREAM and a number, in pieces of CARD_WRITE_MAX bytes.
 * Each piece takes the card's writer, appends, commits and gives the writer
 * back, so other changes run between pieces.  At the close the object is
 * completed and renamed over the file in one transaction, and the old
 * version is whole until then.  Hidden objects an earlier start left are
 * removed before the first large write. */
static unsigned card_streams;     /* hidden objects named since the start */
static int card_swept;            /* an earlier start's hidden objects are gone */

/** @brief Remove the hidden objects an earlier start left on the card. */
static void card_stream_sweep(void)
{
    char from[CARD_NAME] = CARD_STREAM;
    int exclusive = 0;
    tiku_posix_media_entry_t entry;

    while (tiku_posix_media_seek(&volume, from, exclusive, &entry) == 0 &&
           strncmp(entry.name, CARD_STREAM, CARD_STREAM_LEN) == 0) {
        const char *suffix = entry.name + CARD_STREAM_LEN;
        if (*suffix && strspn(suffix, "0123456789") == strlen(suffix))
            (void)tiku_posix_media_discard(&volume, entry.name, entry.id);
        memcpy(from, entry.name, sizeof from);
        exclusive = 1;
    }
}

/** @brief Append the bytes file @p n holds past those its hidden object has
 *  and commit them, or complete the object when @p final; the card's writer
 *  is held for this alone.  0, or -1 with errno set. */
static int card_stream_flush(rnode_t *n, int final)
{
    card_node_t *c = n->card;
    size_t len = n->size - c->streamed;
    unsigned char *copy = NULL;
    int r;

    if (len != 0u) {
        copy = malloc(len);
        if (copy == NULL) {
            errno = ENOMEM;
            return -1;
        }
        memcpy(copy, n->data, len);
    }
    if (c->stream == 0) {
        if (!card_swept) {
            card_stream_sweep();
            card_swept = 1;
        }
        snprintf(c->stream_name, sizeof c->stream_name, CARD_STREAM "%u", ++card_streams);
    }
    c->flushing = 1;
    r = tiku_posix_media_flush(&volume, c->stream_name, &c->stream, copy, len, final);
    card_space_known = 0;
    free(copy);
    c->flushing = 0;
    if (r == 0) c->streamed += len;
    return r;
}

/** @brief End file @p n's stream: its hidden object goes, and the file
 *  reads the card's version again. */
static void card_stream_drop(rnode_t *n)
{
    card_node_t *c = n->card;
    int e = errno;

    if (c->stream != 0) (void)tiku_posix_media_discard(&volume, c->stream_name, c->stream);
    c->stream = 0;
    c->streaming = 0;
    c->streamed = 0;
    c->dirty = 0;
    errno = e;
}

/** @brief Complete file @p n's hidden object and rename it over the file in
 *  one transaction.  0, or -1 with errno set and the card's version kept. */
static int card_stream_publish(rnode_t *n)
{
    card_node_t *c = n->card;

    if (card_stream_flush(n, 1) != 0) return -1;
    int result = tiku_posix_media_rename(&volume, c->stream_name, c->stream, c->name, &c->id);
    card_space_known = 0;
    if (result < 0) return -1;
    c->id = c->stream;
    c->stream = 0;
    c->streaming = 0;
    c->streamed = 0;
    c->stored = n->size;
    c->epoch = 0;                   /* found again by name at the next open */
    c->dirty = 0;
    free(c->head);
    c->head = NULL;
    c->head_len = 0;
    return 0;
}

/** @brief Bring file @p n's bytes into its node for a writer.  0, or -1 with
 *  EFBIG for a file above CARD_WRITE_MAX or the request's errno. */
static int card_stage(rnode_t *n)
{
    uint64_t reader;
    size_t size;
    _ssize_t got;

    if (n->card->staged) return 0;
    if (n->card->id != 0 && card_locate(n) != 0) return -1;
    size = n->size;
    if (size > CARD_WRITE_MAX) {
        errno = EFBIG;
        return -1;
    }
    if (reserve(n, size) != 0) return -1;
    if (size != 0u) {
        reader = card_open(n);
        if (reader == 0) {
            errno = EIO;
            return -1;
        }
        got = tiku_posix_media_pread(&volume, reader, n->data, size, 0);
        tiku_posix_media_close(&volume, reader);
        if (got != (_ssize_t)size) {
            errno = EIO;
            return -1;
        }
    }
    n->size = size;
    n->card->stored = size;
    n->card->staged = 1;
    return 0;
}

/** @brief Publish the staged bytes of file @p n when they changed.  0, or -1
 *  with errno set and the card's version left as it was. */
static int card_publish(rnode_t *n)
{
    unsigned version = n->card->version;
    uint64_t id;

    if (!n->card->dirty) return 0;
    id = card_replace(n->card->name, n->card->id, n->data, n->size);
    if (id == 0) return -1;
    n->card->id = id;
    n->card->stored = n->size;
    n->card->epoch = 0;              /* found again by name at the next open */
    card_head_drop(n);
    if (n->card->version == version) n->card->dirty = 0;
    return 0;
}

/** @brief Let file @p n's staged bytes go once its last writer closed it and
 *  they are on the card: its reads come from the card again. */
static void card_unstage(rnode_t *n)
{
    if (n->card->writers != 0u || n->card->dirty || !n->card->staged) return;
    free(n->data);
    n->data = NULL;
    n->cap = 0;
    n->card->staged = 0;
}

/** @brief Give card directory @p dir its placeholder when it has no
 *  children and none, so it is still there after a restart.  0, or -1. */
static int card_keep_folder(rnode_t *dir)
{
    char name[CARD_NAME];
    uint64_t id;

    if (dir == NULL || dir->card == NULL || dir->card->name[0] == '\0' || dir->card->folder != 0 ||
        dir->child != NULL)
        return 0;
    card_folder_name(dir, name);
    id = card_replace(name, 0, NULL, 0);
    if (id == 0) return -1;
    dir->card->folder = id;
    return 0;
}

/** @brief List card directory @p dir and every directory under it. */
static int card_ready_all(rnode_t *dir)
{
    if (card_ready(dir) != 0) return -1;
    for (rnode_t *c = dir->child; c != NULL; c = c->next) {
        if (S_ISDIR(c->mode) && c->card != NULL && card_ready_all(c) != 0) return -1;
    }
    return 0;
}

/** @brief Take card node @p n out of the tree for good: freed now, at the
 *  last close of a descriptor on it, or after the card requests waiting. */
static void card_remove_node(rnode_t *n)
{
    removed(n);
    node_detach(n);
    if (n->opened) n->unlinked = 1;
    else card_drop(n);
}

/** @brief Whether card file @p n, published and not open to write, was
 *  last found on the card before another client's latest change to it. */
static int card_unchecked(const rnode_t *n)
{
    return n->card->checked != card_observe() && n->card->id != 0 && n->card->writers == 0;
}

/** @brief Find card file @p n again by name when card_unchecked(), dropping
 *  its kept first bytes; the caller holds the change.  0, or -1: ENOENT takes
 *  a gone file out of the tree; with @p strict, ESTALE refuses a replaced one. */
static int card_fresh(rnode_t *n, int strict)
{
    uint64_t id = n->card->id;

    if (!card_unchecked(n)) return 0;
    card_head_drop(n);
    if (card_locate(n) != 0) {
        if (errno == ENOENT) card_remove_node(n);
        return -1;
    }
    n->card->checked = card_generation;
    if (n->card->id == id) return 0;
    changed(n);
    if (!strict) return 0;
    errno = ESTALE;
    return -1;
}

/** @brief Resolve @p path; with @p parent, stop at the last component and
 *         hand back its name.  NULL with errno set when a component is
 *         missing or not a directory. */
static rnode_t *resolve(const char *path, rnode_t **parent, const char **leaf, size_t *leaf_len)
{
    rnode_t *n;
    const char *p, *end;

    if (path == NULL || *path == '\0') {
        errno = ENOENT;
        return NULL;
    }
    if (root == NULL) {
        errno = ENOENT;
        return NULL;
    }
    n = root;
    if (path[0] != '/') {
        rnode_t *base = resolve(cwd, NULL, NULL, NULL);

        n = (base != NULL) ? base : root;
    }
    p = path;
    for (;;) {
        while (*p == '/') p++;
        if (*p == '\0') {
            if (parent != NULL) {
                *parent = n->parent ? n->parent : n;
                *leaf = n->name;
                *leaf_len = strlen(n->name);
            }
            return n;
        }
        end = p;
        while (*end != '\0' && *end != '/') end++;
        {
            size_t len = (size_t)(end - p);
            const char *after = end;

            while (*after == '/') after++;
            if (!S_ISDIR(n->mode)) {
                errno = ENOTDIR;
                return NULL;
            }
            if (parent != NULL && *after == '\0') {
                if (len == 1 && p[0] == '.') {
                    *parent = n->parent ? n->parent : n;
                    *leaf = n->name;
                    *leaf_len = strlen(n->name);
                    return n;
                }
                *parent = n;
                *leaf = p;
                *leaf_len = len;
                if (len == 2 && p[0] == '.' && p[1] == '.') {
                    rnode_t *up = n->parent ? n->parent : n;

                    *parent = up->parent ? up->parent : up;
                    *leaf = up->name;
                    *leaf_len = strlen(up->name);
                    return up;
                }
                return child_in(n, p, len);
            }
            if (len == 1 && p[0] == '.') {
                /* stays */
            } else if (len == 2 && p[0] == '.' && p[1] == '.') {
                if (n->parent != NULL) n = n->parent;
            } else {
                rnode_t *c = child_in(n, p, len);

                if (c == NULL) return NULL;
                n = c;
            }
            p = end;
        }
    }
}

static rnode_t *lookup(const char *path)
{
    return resolve(path, NULL, NULL, NULL);
}

static void fill_stat(const rnode_t *n, struct stat *st)
{
    memset(st, 0, sizeof *st);
    st->st_dev = n->card != NULL ? 2 : 1;     /* /Card is its own device */
    st->st_ino = n->ino;
    st->st_mode = n->mode;
    st->st_nlink = S_ISDIR(n->mode) ? 2 : 1;
    st->st_size = (off_t)n->size;
    /* newlib sizes a stream's buffer by it: one card read request apiece. */
    st->st_blksize = n->card != NULL && S_ISREG(n->mode) ? TIKU_POSIX_MEDIA_CHUNK : 512;
    st->st_blocks = (blkcnt_t)((n->size + 511u) / 512u);
    st->st_mtim.tv_sec = n->mtime;
    st->st_atim.tv_sec = n->mtime;
    st->st_ctim.tv_sec = n->mtime;
}

static int reserve(rnode_t *n, size_t need)
{
    unsigned char *grown;
    size_t cap;

    if (need <= n->cap) return 0;
    cap = n->cap ? n->cap : 256u;
    while (cap < need) {
        if (cap > SIZE_MAX / 2u) {
            errno = EFBIG;
            return -1;
        }
        cap *= 2u;
    }
    grown = realloc(n->data, cap);
    if (grown == NULL) {
        errno = ENOSPC;
        return -1;
    }
    memset(grown + n->cap, 0, cap - n->cap);
    n->data = grown;
    n->cap = cap;
    return 0;
}

/** @brief Make every missing directory of @p path; 0, or -1. */
static int make_dirs(const char *path)
{
    char buf[PATH_MAX];
    char *p;

    snprintf(buf, sizeof buf, "%s", path);
    for (p = buf + 1; ; p++) {
        if (*p == '/' || *p == '\0') {
            char saved = *p;

            *p = '\0';
            if (lookup(buf) == NULL && mkdir(buf, 0755) != 0) return -1;
            *p = saved;
            if (saved == '\0') break;
        }
    }
    return 0;
}

/** @brief Create @p path with @p text, making its directories. */
int _open(const char *path, int flags, int mode);
_ssize_t _write(int fd, const void *buf, size_t n);
int _close(int fd);
int _stat(const char *path, struct stat *st);

#ifdef SURFACE_NATIVE_DESKTOP
#include "surface_wallpapers.h"
#endif

/** @brief Create a desktop file and its parent directories. */
static void seed_bytes(const char *path, const void *data, size_t size, mode_t mode)
{
    char dir[PATH_MAX];
    char *slash;
    int fd;

    snprintf(dir, sizeof dir, "%s", path);
    slash = strrchr(dir, '/');
    if (slash != NULL && slash != dir) {
        *slash = '\0';
        (void)make_dirs(dir);
    }
    /* The layer's own calls: the C library's open() reaches them too. */
    fd = _open(path, O_WRONLY | O_CREAT | O_TRUNC, (int)mode);
    if (fd >= 0) {
        (void)_write(fd, data, size);
        (void)_close(fd);
    }
}

/** @brief Seed a text file with the bytes preceding its terminating NUL. */
static void seed(const char *path, const char *text, mode_t mode)
{
    seed_bytes(path, text, strlen(text), mode);
}

/*---------------------------------------------------------------------------*/
/* THE ENVIRONMENT                                                           */
/*---------------------------------------------------------------------------*/
/* The heap these files live in is TikuOS's compat/posix heap group over the
 * runtime's arena (surface_os_desktop_heap_memory()); this file defines no
 * heap hook and no allocator lock. */

extern char **environ;
static char tz_env_slot[48] = "TZ=UTC0";
static char *desktop_environment[] = { "HOME=/home", "XDG_DOCUMENTS_DIR=/home/Documents", "USER=tiku", "LANG=en_US.UTF-8", tz_env_slot, NULL };

void surface_desktop_set_tz_env(const char *posix_tz)
{
    if (posix_tz == NULL || posix_tz[0] == '\0') posix_tz = "UTC0";
    snprintf(tz_env_slot, sizeof tz_env_slot, "TZ=%s", posix_tz);
}
static const char tracker_settings_path[] = "/home/.config/TrackerSettings";
static const char touch_keyboard_path[] = "/home/.config/TouchKeyboard";
static const char tracker_settings_defaults[] = "GenerateImageThumbnails off\n";
static int tracker_settings_in_ram;

/** @brief Build the file tree and the environment the desktop starts in. */
static int mkdir_locked(const char *path, mode_t mode);

static rnode_t *document_dir;

/** Translate a regular file directly beneath the onboard Documents directory. */
static int document_key(const char *path, char key[PATH_MAX])
{
    if (!document_dir || !path || !*path) return 0;
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    size_t len = slash ? (size_t)(slash - path) : 0;
    if (len >= PATH_MAX) return 0;
    char parent[PATH_MAX];
    if (slash) {
        memcpy(parent, path, len);
        parent[len] = 0;
    }
    if (lookup(slash ? (len ? parent : "/") : cwd) != document_dir) return 0;
    snprintf(key, PATH_MAX, "/data/doc/%s", name);
    return 1;
}

/** Pass /data/ts/<leaf> directly through to the kernel TFS settings store. */
static int widget_store_key(const char *path, char key[PATH_MAX])
{
    if (!path || strncmp(path, "/data/ts/", 9u) != 0) return 0;
    const char *name = path + 9;
    if (!*name || *name == '.' || strchr(name, '/') != NULL) return 0;
    if (strlen(path) >= PATH_MAX) return 0;
    snprintf(key, PATH_MAX, "%s", path);
    return 1;
}

static int surface_desktop_files_locked(void)
{
    const int card_home = surface_desktop_bridge.card_mounted && !surface_desktop_bridge.card_readonly;
    const char *mounts = "tikufs / ramfs rw 0 0\n";
    rnode_t *home;

    environ = desktop_environment;
    root = node_new(NULL, "", S_IFDIR | 0755);
    if (root == NULL) return -1;
    home = node_new(root, "home", S_IFDIR | 0755);
    if (home == NULL) return -1;
    if (surface_desktop_bridge.card_mounted) {
        rnode_t *card = node_new(root, "Card", S_IFDIR | 0755);

        if (card == NULL || card_mark(card, "", 0) != 0) return -1;
        card->frozen = surface_desktop_bridge.card_readonly;
        mounts = card->frozen ? "tikufs / ramfs rw 0 0\ncard /Card vfat ro 0 0\n" :
                                "tikufs / ramfs rw 0 0\ncard /Card mfs rw 0 0\n";
    }
    /* The home is the card's home folder; the desktop's own state
     * folders in it stay in this tree, its settings in the store. */
    if (card_home && (card_mark(home, SURFACE_HOME_CARD, sizeof SURFACE_HOME_CARD - 1u) != 0 ||
                      node_new(home, ".config", S_IFDIR | 0755) == NULL ||
                      node_new(home, ".local", S_IFDIR | 0755) == NULL))
        return -1;
    seed("/proc/self/mounts", mounts, 0644);
    (void)make_dirs("/home/.config/tracker/Desktop");
    (void)make_dirs("/system/deskbar");
#ifdef SURFACE_NATIVE_DESKTOP
    for (size_t i = 0; i < sizeof wallpapers / sizeof wallpapers[0]; i++)
        seed_bytes(wallpapers[i].path, wallpapers[i].data, wallpapers[i].size, 0444);
#endif
    (void)make_dirs("/system/apps");
    (void)make_dirs("/tmp");
    seed("/proc/partitions", "major minor  #blocks  name\n", 0644);
#if defined(TIKU_BOARD_EK_RA8P1)
    struct stat store;

    tracker_settings_in_ram = tiku_posix_stat("/data", &store) < 0 && errno == ENOENT;
    if (tracker_settings_in_ram) {
        seed(tracker_settings_path, tracker_settings_defaults, 0644);
    }
#endif
    if (card_home) {
        /* Desktop and Documents are made on the card the first time. */
        if (card_ready(home) == 0) {
            if (child_named(home, "Documents", 9u) == NULL && mkdir_locked("/home/Documents", 0755) == 0)
                seed("/home/Documents/Welcome.txt", "TikuSurface runs TikuDesktop's shell on TikuOS.\n", 0644);
            if (child_named(home, "Desktop", 7u) == NULL) (void)mkdir_locked("/home/Desktop", 0755);
        }
    } else {
        /* No home on a card: Desktop and Documents say so and take nothing new. */
        const int slot = surface_desktop_bridge.card_mounted;
        const char *text = slot ? SURFACE_READONLY_NOTE_TEXT : SURFACE_HOME_NOTE_TEXT;
        rnode_t *n;

        if (surface_os_documents_ready()) {
            if (make_dirs("/home/Documents") != 0) return -1;
            document_dir = lookup("/home/Documents");
        }
        else seed("/home/Documents/Welcome.txt", "TikuSurface runs TikuDesktop's shell on TikuOS.\n", 0644);
        seed(slot ? "/home/Desktop/" SURFACE_READONLY_NOTE : "/home/Desktop/" SURFACE_HOME_NOTE, text, 0444);
        if (!document_dir)
            seed(slot ? "/home/Documents/" SURFACE_READONLY_NOTE : "/home/Documents/" SURFACE_HOME_NOTE, text, 0444);
        if ((n = lookup("/home/Desktop")) != NULL) n->frozen = 1;
        if ((n = lookup("/home/Documents")) != NULL) n->frozen = 1;
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* SYSTEM CALLS                                                              */
/*---------------------------------------------------------------------------*/

static fd_t *fd_of(int fd)
{
    if (fd < FIRST_FD || fd >= FDS || fds[fd].node == NULL) {
        errno = EBADF;
        return NULL;
    }
#if SURFACE_APP_PROCESSES
    if (fds[fd].owner != surface_app_worker_id()) {
        errno = EBADF;
        return NULL;
    }
#endif
    return &fds[fd];
}

/** @brief Give descriptor @p fd to @p n, its last open's number moved on. */
static void fd_fill(int fd, rnode_t *n, int flags, uint64_t reader)
{
    unsigned gen = fds[fd].gen + 1u;

#if SURFACE_APP_PROCESSES
    fds[fd] = (fd_t){ .node = n, .flags = flags, .reader = reader, .gen = gen,
                      .owner = surface_app_worker_id() };
#else
    fds[fd] = (fd_t){ n, 0, flags, reader, gen, 0, 0, 0, 0, 0 };
#endif
}

/** @brief Wait until no card request is outstanding on @p f, which @p gen
 *  opened; 0, or -1 with EBADF when it was closed meanwhile. */
static int fd_idle(fd_t *f, unsigned gen)
{
    while (f->node != NULL && f->gen == gen && f->busy) await_change();
    if (f->node == NULL || f->gen != gen) {
        errno = EBADF;
        return -1;
    }
    return 0;
}

/*---------------------------------------------------------------------------*/
/* THE SETTINGS IN THE STORE                                                 */
/*---------------------------------------------------------------------------*/
/* The desktop's settings files are files of TikuOS's file store, through
 * compat/posix's store group: each path below, and the path with ".new" or
 * ".tmp-" and six letters after it, names the store file its key gives with
 * the same ending.  A descriptor on one holds kernel_file and keeps the
 * library's descriptor in its reader field; the library's calls that publish
 * wait, so the layer's lock is given back meanwhile.  Reads of a settings
 * file itself come from a copy of its published content, loaded at its first
 * read and again after the desktop publishes to it; a record the store is
 * confirmed not to have is seeded with its default first. */
typedef struct {
    const char *path, *key, *seed;
    rnode_t *copy;   /**< the published content; NULL until loaded */
} stored_t;
static stored_t stored[] = {
    { tracker_settings_path, "/data/ts/settings", tracker_settings_defaults, NULL },
    { "/home/.config/tracker/types", "/data/ts/types", NULL, NULL },
    { "/home/.local/share/tracker/devices/local.state", "/data/ts/session", NULL, NULL },
    { touch_keyboard_path, "/data/ts/touch-keys", NULL, NULL },
    { "/home/Music/.player", "/data/ts/music", NULL, NULL },
    { "/home/Music/.radio", "/data/ts/radio", NULL, NULL },
    { "/home/Music/Stations.txt", "/data/ts/stations", NULL, NULL },
#if SURFACE_PDF
    { "/home/.config/TikuPDFRecent", "/data/ts/pdf-recent", NULL, NULL },
    { "/home/.config/TikuPDFBookmarks", "/data/ts/pdf-marks", NULL, NULL },
#endif
};
#define STORED (sizeof stored / sizeof stored[0])
static rnode_t kernel_file;  /* descriptor marker; TikuOS supplies its stat */

/** @brief Whether stored entry @p i, a file directly in ~/.config, falls back
 *  to the RAM tree for this session. */
static int stored_in_ram(unsigned i)
{
    static const char config[] = "/home/.config/";

    return tracker_settings_in_ram && strncmp(stored[i].path, config, sizeof config - 1u) == 0 &&
           strchr(stored[i].path + sizeof config - 1u, '/') == NULL;
}

/** @brief Whether the @p n bytes at @p s are lowercase letters and digits,
 *  as fill_template() writes them. */
static int template_letters(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9'))) return 0;
    }
    return 1;
}

/** @brief For a settings file's path, or one with a store ending, its store
 *  path in @p key, and in @p main whether it is the file itself.
 *  @return the file's index, or -1 for any other path */
static int stored_path(const char *path, char *key, size_t max, int *main)
{
    char full[PATH_MAX];
    const char *p = under(path, "/home", full);

    if (p == NULL) return -1;
    for (unsigned i = 0; i < STORED; i++) {
        if (stored_in_ram(i)) continue;
        size_t n = strlen(stored[i].path);
        const char *end = p + n;

        if (strncmp(p, stored[i].path, n) != 0) continue;
        if (*end == '\0' || strcmp(end, ".new") == 0 ||
            (strncmp(end, ".tmp-", 5) == 0 && strlen(end) == 11 && template_letters(end + 5, 6))) {
            snprintf(key, max, "%s%s", stored[i].key, end);
            if (main != NULL) *main = *end == '\0';
            return (int)i;
        }
    }
    return -1;
}

/** @brief Forget settings file @p i's copy; the next read loads it again.
 *  A descriptor still reading the old copy keeps it until it closes. */
static void stored_changed(unsigned i)
{
    rnode_t *copy = stored[i].copy;

    stored[i].copy = NULL;
    if (copy == NULL) return;
    if (copy->opened) copy->unlinked = 1;
    else node_free(copy);
}

/** @brief @p n when it is a settings file's copy, else NULL. */
static rnode_t *stored_owner(const rnode_t *n)
{
    for (unsigned i = 0; i < STORED; i++) {
        if (n != NULL && stored[i].copy == n) return stored[i].copy;
    }
    return NULL;
}

/** @brief Give back the layer's lock while the library's call waits; the
 *  call's result, with its errno. */
#define WITHOUT_LAYER(result, call) \
    do { \
        unsigned held_ = leave_all(); \
        int errno_; \
        (result) = (call); \
        errno_ = errno; \
        enter_again(held_); \
        errno = errno_; \
    } while (0)

/** @brief Seed settings file @p i in the store with its default.
 *  @return 0, or -1 with errno */
static int stored_seed(unsigned i)
{
    int fd = tiku_posix_open(stored[i].key, O_CREAT | O_EXCL | O_WRONLY), r;
    size_t n = strlen(stored[i].seed);

    if (fd < 0) return errno == EEXIST ? 0 : -1;
    if (tiku_posix_write(fd, stored[i].seed, n) != (ssize_t)n) {
        int e = errno;
        WITHOUT_LAYER(r, tiku_posix_close(fd));
        errno = e;
        return -1;
    }
    WITHOUT_LAYER(r, tiku_posix_close(fd));
    return r;
}

/**
 * @brief Settings file @p i's published content, loaded from the store into
 *        a node outside the tree when it is not loaded; a missing record
 *        with a default is seeded first.
 * @return the copy, or NULL with errno: ENOENT for a record the store does
 *         not have
 */
static rnode_t *stored_copy(unsigned i)
{
    struct stat st;
    rnode_t *n;
    int fd, seeded = 0;
    size_t got = 0;

    if (stored[i].copy != NULL) return stored[i].copy;
    for (;;) {
        fd = tiku_posix_open(stored[i].key, O_RDONLY);
        if (fd >= 0 || errno != ENOENT || stored[i].seed == NULL || seeded) break;
        if (stored_seed(i) != 0) return NULL;
        seeded = 1;
    }
    if (fd < 0) return NULL;
    n = calloc(1, sizeof *n);
    if (n == NULL || tiku_posix_fstat(fd, &st) != 0 || reserve(n, (size_t)st.st_size + 1u) != 0) {
        int e = n == NULL ? ENOMEM : errno;
        if (n != NULL) node_free(n);
        (void)tiku_posix_close(fd);
        errno = e;
        return NULL;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = tiku_posix_read(fd, n->data + got, (size_t)st.st_size - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    (void)tiku_posix_close(fd);
    if (got != (size_t)st.st_size) {
        node_free(n);
        errno = EIO;
        return NULL;
    }
    snprintf(n->name, sizeof n->name, "%s", strrchr(stored[i].path, '/') + 1);
    n->size = got;
    n->mode = S_IFREG | 0644;
    n->ino = next_ino++;
    n->mtime = wall();
    stored[i].copy = n;
    return n;
}

/** @brief A store file's stat, on a device of its own (the tree's is 1,
 *  /Card's 2).  @return @p result */
static int stored_stat(int result, struct stat *st)
{
    if (result == 0) st->st_dev = 4;
    return result;
}

/** @brief Whether directory @p dir holds a settings file. */
static int stored_parent(const rnode_t *dir)
{
    char parent[PATH_MAX];

    for (unsigned i = 0; i < STORED; i++) {
        if (stored_in_ram(i)) continue;
        size_t n = (size_t)(strrchr(stored[i].path, '/') - stored[i].path);
        memcpy(parent, stored[i].path, n);
        parent[n] = '\0';
        if (lookup(parent) == dir) return 1;
    }
    return 0;
}

static int free_descriptor(void)
{
    for (int fd = FIRST_FD; fd < FDS; fd++) {
        if (fds[fd].node == NULL) return fd;
    }
    errno = EMFILE;
    return -1;
}

static int open_kernel_file(int fd, const char *path, int flags)
{
    int kernel_fd;

    if (fd < 0) return -1;
    kernel_fd = tiku_posix_open(path, flags);
    if (kernel_fd < 0) return -1;
    fd_fill(fd, &kernel_file, flags, (uint64_t)kernel_fd);
    return fd;
}

static int entropy_path(const char *path)
{
    return path != NULL && (strcmp(path, "/dev/random") == 0 ||
                            strcmp(path, "/dev/urandom") == 0);
}

/** @brief Open a settings file or its temporary: a reader of the file
 *  itself gets its copy; any other open, the library's descriptor.
 *  @return the descriptor, or -1 with errno */
static int stored_open(unsigned i, const char *key, int main, int flags)
{
    int write = (flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND)) != 0;
    int fd = free_descriptor();
    rnode_t *copy;

    if (fd < 0) return -1;
    if (main && !write) {
        copy = stored_copy(i);
        if (copy == NULL) return -1;
        fd_fill(fd, copy, flags, 0);
        copy->opened++;
        return fd;
    }
    if (open_kernel_file(fd, key, flags) < 0) return -1;
    fds[fd].stored = (int)i + 1;
    fds[fd].stored_main = main && write;
    return fd;
}

/** @brief Run the library's publishing call @p call on store descriptor
 *  @p f, busy and without the layer's lock; a write to the file itself
 *  forgets its copy.  @return the call's result, with its errno */
#define STORED_WAIT(f, result, call) \
    do { \
        (f)->busy = 1; \
        WITHOUT_LAYER(result, call); \
        (f)->busy = 0; \
        announce_change(); \
        if ((f)->stored_main) stored_changed((unsigned)(f)->stored - 1u); \
    } while (0)

/*---------------------------------------------------------------------------*/
/* EXTENDED ATTRIBUTES                                                       */
/*---------------------------------------------------------------------------*/
/* A node's extended attributes are a list on the node, so a file's go with
 * it.  The directories in `kept` exist at every start: their attributes are
 * also the store's /data/ts/views record, by path, loaded at start, written
 * when the desktop quits and, after a change, once VIEWS_PACE_US has passed
 * since the last write. */
#define XATTR_NAME 64u
#define XATTR_VALUE 4096u
#define VIEWS_KEY "/data/ts/views"
#define VIEWS_MAGIC "TSV1"
#define VIEWS_PACE_US (3600ull * 1000000ull)
typedef struct xattr {
    struct xattr *next;
    char name[XATTR_NAME];
    size_t len;
    unsigned char value[];
} xattr_t;
static const char *const kept[] = {
    "/home", "/home/Desktop", "/home/Documents", "/home/.config/tracker/Desktop",
};
#define KEPT (sizeof kept / sizeof kept[0])
static int views_dirty;
static uint64_t views_saved_us;

static void attrs_free(rnode_t *n)
{
    while (n->attrs != NULL) {
        xattr_t *a = n->attrs;
        n->attrs = a->next;
        free(a);
    }
}

/** @brief Whether @p n is a directory in `kept`. */
static int node_kept(const rnode_t *n)
{
    for (unsigned i = 0; i < KEPT; i++) {
        if (lookup(kept[i]) == n) return 1;
    }
    return 0;
}

static xattr_t *attr_find(rnode_t *n, const char *name)
{
    for (xattr_t *a = n->attrs; a != NULL; a = a->next) {
        if (strcmp(a->name, name) == 0) return a;
    }
    return NULL;
}

/** @brief Set or, with @p value NULL, remove @p name on @p n.
 *  @return 0, or -1 with errno */
static int attr_put(rnode_t *n, const char *name, const void *value, size_t len, int flags)
{
    xattr_t *old = attr_find(n, name), *a, **p;

    if (strlen(name) >= XATTR_NAME) {
        errno = ERANGE;
        return -1;
    }
    if ((flags & XATTR_CREATE) && old != NULL) {
        errno = EEXIST;
        return -1;
    }
    if (((flags & XATTR_REPLACE) || value == NULL) && old == NULL) {
        errno = ENODATA;
        return -1;
    }
    if (value != NULL && len > XATTR_VALUE) {
        errno = E2BIG;
        return -1;
    }
    a = NULL;
    if (value != NULL) {
        a = malloc(sizeof *a + len);
        if (a == NULL) {
            errno = ENOSPC;
            return -1;
        }
        snprintf(a->name, sizeof a->name, "%s", name);
        a->len = len;
        memcpy(a->value, value, len);
    }
    for (p = &n->attrs; *p != NULL; p = &(*p)->next) {
        if (*p == old) {
            *p = old->next;
            free(old);
            break;
        }
    }
    if (a != NULL) {
        a->next = n->attrs;
        n->attrs = a;
    }
    return 0;
}

static ssize_t attr_get(rnode_t *n, const char *name, void *value, size_t size)
{
    xattr_t *a = attr_find(n, name);

    if (a == NULL) {
        errno = ENODATA;
        return -1;
    }
    if (size == 0u) return (ssize_t)a->len;
    if (size < a->len) {
        errno = ERANGE;
        return -1;
    }
    memcpy(value, a->value, a->len);
    return (ssize_t)a->len;
}

static ssize_t attr_list(rnode_t *n, char *list, size_t size)
{
    size_t need = 0u, at = 0u;

    for (xattr_t *a = n->attrs; a != NULL; a = a->next) need += strlen(a->name) + 1u;
    if (size == 0u) return (ssize_t)need;
    if (size < need) {
        errno = ERANGE;
        return -1;
    }
    for (xattr_t *a = n->attrs; a != NULL; a = a->next) {
        size_t k = strlen(a->name) + 1u;
        memcpy(list + at, a->name, k);
        at += k;
    }
    return (ssize_t)need;
}

/** @brief The node whose attributes @p path names; NULL with ENOTSUP for a
 *  card or store path, whose files have none here. */
static rnode_t *attr_node(const char *path)
{
    char full[PATH_MAX], key[PATH_MAX];
    int main_file;

    if (under(path, "/Card", full) != NULL ||
        stored_path(path, key, sizeof key, &main_file) >= 0) {
        errno = ENOTSUP;
        return NULL;
    }
    return lookup(path);
}

/** @brief The node of descriptor @p fd's file; NULL with errno. */
static rnode_t *attr_fd_node(int fd)
{
    fd_t *f = fd_of(fd);

    if (f == NULL) return NULL;
    if (f->node == &kernel_file || f->node->card != NULL) {
        errno = ENOTSUP;
        return NULL;
    }
    return f->node;
}

/** @brief Write the kept directories' attributes to the store.
 *  @return 0, or -1 with errno; the record stays as it was on failure */
static int views_save(void)
{
    unsigned char *buf = NULL;
    size_t len = 4u, cap = 256u;
    int fd, r;

    buf = malloc(cap);
    if (buf == NULL) return -1;
    memcpy(buf, VIEWS_MAGIC, 4u);
    for (unsigned i = 0; i < KEPT; i++) {
        rnode_t *n = lookup(kept[i]);
        for (xattr_t *a = n != NULL ? n->attrs : NULL; a != NULL; a = a->next) {
            size_t pl = strlen(kept[i]) + 1u, nl = strlen(a->name) + 1u;
            size_t need = len + pl + nl + 4u + a->len;
            uint32_t vl = (uint32_t)a->len;
            if (need > cap) {
                unsigned char *grown;
                while (cap < need) cap *= 2u;
                grown = realloc(buf, cap);
                if (grown == NULL) {
                    free(buf);
                    errno = ENOMEM;
                    return -1;
                }
                buf = grown;
            }
            memcpy(buf + len, kept[i], pl);
            len += pl;
            memcpy(buf + len, a->name, nl);
            len += nl;
            memcpy(buf + len, &vl, 4u);
            len += 4u;
            memcpy(buf + len, a->value, a->len);
            len += a->len;
        }
    }
    fd = tiku_posix_open(VIEWS_KEY, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0 || tiku_posix_write(fd, buf, len) != (ssize_t)len) {
        int e = errno;
        free(buf);
        if (fd >= 0) WITHOUT_LAYER(r, tiku_posix_close(fd));
        errno = e;
        return -1;
    }
    free(buf);
    WITHOUT_LAYER(r, tiku_posix_close(fd));
    if (r == 0) {
        views_dirty = 0;
        views_saved_us = surface_desktop_now_us();
    }
    return r;
}

/** @brief After a change to a kept directory's attributes: write the record
 *  once VIEWS_PACE_US has passed since the last write. */
static void views_changed(void)
{
    views_dirty = 1;
    if (surface_desktop_now_us() - views_saved_us >= VIEWS_PACE_US) (void)views_save();
}

int surface_desktop_views_save(void)
{
    int r = 0;

    enter();
    if (views_dirty) r = views_save();
    leave();
    return r;
}

int surface_desktop_views_load(void)
{
    unsigned char *buf;
    struct stat st;
    size_t got = 0u, at = 4u;
    int fd;

    fd = tiku_posix_open(VIEWS_KEY, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    if (tiku_posix_fstat(fd, &st) != 0 || (buf = malloc((size_t)st.st_size + 1u)) == NULL) {
        (void)tiku_posix_close(fd);
        return -1;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = tiku_posix_read(fd, buf + got, (size_t)st.st_size - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    (void)tiku_posix_close(fd);
    enter();
    if (got >= 4u && memcmp(buf, VIEWS_MAGIC, 4u) == 0) {
        while (at < got) {
            const char *path = (const char *)buf + at, *name;
            size_t pl = strnlen(path, got - at), nl;
            uint32_t vl;
            rnode_t *n;
            if (pl == got - at) break;
            at += pl + 1u;
            name = (const char *)buf + at;
            nl = strnlen(name, got - at);
            if (nl == got - at || got - at - nl - 1u < 4u) break;
            at += nl + 1u;
            memcpy(&vl, buf + at, 4u);
            at += 4u;
            if (vl > got - at) break;
            n = lookup(path);
            if (n != NULL && node_kept(n)) (void)attr_put(n, name, buf + at, vl, 0);
            at += vl;
        }
    }
    leave();
    free(buf);
    views_saved_us = surface_desktop_now_us();
    return 0;
}

static int _open_locked(const char *path, int flags, int mode)
{
    rnode_t *parent = NULL, *n;
    const char *leaf;
    size_t len;
    int fd, retried = 0;

    char document[PATH_MAX];
    if (document_key(path, document) || widget_store_key(path, document)) {
        fd = open_kernel_file(free_descriptor(), document, flags);
        if (fd >= 0) fds[fd].stored = -1;
        return fd;
    }
    if (entropy_path(path) || (path && !strcmp(path, "/sys/keyboard-paired")))
        return open_kernel_file(free_descriptor(), path, flags);
    {
        char key[PATH_MAX];
        int main = 0, i = stored_path(path, key, sizeof key, &main);

        if (i >= 0) return stored_open((unsigned)i, key, main, flags);
    }
again:
    n = resolve(path, &parent, &leaf, &len);
    if (n == NULL) {
        if (errno != ENOENT || parent == NULL || !(flags & O_CREAT)) return -1;
        if (parent->frozen) {
            errno = EROFS;
            return -1;
        }
        if (len == 0 || len >= NAME_MAX_BYTES) {
            errno = ENAMETOOLONG;
            return -1;
        }
        {
            char name[NAME_MAX_BYTES], card_name[CARD_NAME];

            if (parent->card != NULL && card_child_name(parent, leaf, len, 0, card_name) != 0) return -1;
            memcpy(name, leaf, len);
            name[len] = '\0';
            n = node_new(parent, name, S_IFREG | (mode_t)(mode & 0777));
            if (n != NULL && parent->card != NULL) {
                /* A new card file is published at its close, empty or not. */
                if (card_mark(n, card_name, strlen(card_name)) != 0) {
                    removed(n);
                    node_detach(n);
                    node_free(n);
                    errno = ENOMEM;
                    return -1;
                }
                n->card->staged = 1;
                n->card->dirty = 1;
            }
        }
        if (n == NULL) {
            errno = ENOSPC;
            return -1;
        }
    } else if ((flags & O_CREAT) && (flags & O_EXCL)) {
        errno = EEXIST;
        return -1;
    } else if (n->card != NULL && S_ISREG(n->mode) && card_unchecked(n)) {
        int r;

        card_change_begin();
        r = n->parent == NULL ? (errno = ENOENT, -1) : card_fresh(n, 0);
        card_change_end();
        /* Created again when another client removed it. */
        if (r != 0 && errno == ENOENT && (flags & O_CREAT) && !retried++) goto again;
        if (r != 0) return -1;
    }
    if (S_ISDIR(n->mode) && (flags & O_ACCMODE) != O_RDONLY) {
        errno = EISDIR;
        return -1;
    }
    if (n->parent != NULL && n->parent->frozen && (flags & O_ACCMODE) != O_RDONLY) {
        errno = EROFS;
        return -1;
    }
    if (n->card != NULL && S_ISREG(n->mode) && (flags & O_ACCMODE) != O_RDONLY) {
        int r = 0;

        /* A writer works on the file's bytes in its node; a truncating one
         * needs none of the card's. */
        card_change_begin();
        if (n->parent == NULL) {
            errno = ENOENT;         /* another thread removed it meanwhile */
            r = -1;
        } else if (flags & O_TRUNC) {
            n->card->staged = 1;
        } else {
            r = card_stage(n);
        }
        if (r == 0) n->card->writers++;
        card_change_end();
        if (r != 0) return -1;
        if (flags & O_TRUNC) {
            n->card->dirty = 1;
            n->card->version++;
        }
    }
    for (fd = FIRST_FD; fd < FDS && fds[fd].node != NULL; fd++) {
    }
    if (fd == FDS) {
        if (n->card != NULL && S_ISREG(n->mode) && (flags & O_ACCMODE) != O_RDONLY) {
            n->card->writers--;
            card_unstage(n);
        }
        errno = EMFILE;
        return -1;
    }
    if ((flags & O_TRUNC) && S_ISREG(n->mode) && (flags & O_ACCMODE) != O_RDONLY) {
        if (n->size != 0) changed(n);
        n->size = 0;
        n->mtime = wall();
    }
    /* A card file's reader is opened by its first read past the bytes the
     * node keeps, so an open that only checks the file costs no card
     * request. */
    fd_fill(fd, n, flags, 0);
    n->opened++;
    return fd;
}

static int _close_locked(int fd)
{
    fd_t *f = fd_of(fd);

    if (fd >= 0 && fd < FIRST_FD) return 0;
    if (f == NULL || fd_idle(f, f->gen) != 0) return -1;
    if (f->lock) {
        f->lock = 0;
        announce_change();
    }
    if (f->node == &kernel_file) {
        int r;

        STORED_WAIT(f, r, tiku_posix_close((int)f->reader));
        if (r != 0 && errno == EAGAIN) return -1;      /* still open: nothing published */
        f->node = NULL;
        return r;
    }
    if (f->reader != 0) {
        uint64_t reader = f->reader;

        /* Busy while the owner closes the reader: another call on this
         * descriptor waits, then finds it closed. */
        f->reader = 0;
        f->busy = 1;
        tiku_posix_media_close(&volume, reader);
        f->busy = 0;
        announce_change();
    }
    /* The writes after the first are counted once, here. */
    if (f->wrote == 2) changed(f->node);
    if (f->node->card != NULL && S_ISREG(f->node->mode) && (f->flags & O_ACCMODE) != O_RDONLY) {
        rnode_t *n = f->node;
        int e = 0;

        /* The descriptor is busy while its bytes are published. */
        f->busy = 1;
        card_change_begin();
        if (n->card->broken) {
            e = EIO;                /* a piece of its stream failed */
        } else if (n->card->streaming) {
            if (!n->unlinked && card_stream_publish(n) != 0) e = errno;
            if (n->card->streaming) card_stream_drop(n);
        } else if (!n->unlinked && card_publish(n) != 0) {
            e = errno;
        }
        if (e != 0 && !n->unlinked) {
            /* What was written is not on the card: a file never published
             * goes, and one that was reads the card's version again. */
            n->card->dirty = 0;
            if (n->card->id == 0) {
                rnode_t *dir = n->parent;

                card_remove_node(n);
                (void)card_keep_folder(dir);
            }
        }
        if (n->card->writers == 1u) n->card->broken = 0;
        n->card->writers--;
        card_unstage(n);
        if (e != 0 && !n->unlinked && !n->card->staged) n->size = n->card->stored;
        card_change_end();
        f->busy = 0;
        if (--n->opened == 0 && n->unlinked) card_drop(n);
        f->node = NULL;
        if (e != 0) {
            errno = e;
            return -1;
        }
        return 0;
    }
    if (--f->node->opened == 0 && f->node->unlinked) node_free(f->node);
    f->node = NULL;
    return 0;
}

/** @brief Read up to @p n bytes of card file @p f, which @p gen opened, at
 *  @p pos, and move its offset past them when @p move.  The descriptor is
 *  busy until the bytes are in @p buf. */
static _ssize_t card_file_read(fd_t *f, unsigned gen, unsigned char *buf, size_t n, off_t pos,
                               int move)
{
    rnode_t *node = f->node;
    card_node_t *c = node->card;
    _ssize_t got = -1;

    if (fd_idle(f, gen) != 0) return -1;
    f->busy = 1;
    if ((size_t)pos >= node->size) {
        got = 0;
        goto done;
    }
    if (n > node->size - (size_t)pos) n = node->size - (size_t)pos;
    /* Without a reader the file is found by its name below: after a change to
     * the card, the bytes kept may be another file's. */
    if (f->reader == 0 && card_unchecked(node)) card_head_drop(node);
    if (c->head == NULL && pos == 0) {
        /* The first bytes are kept: type checks and value columns read
         * them again and again, and each card request is slow. */
        size_t want = node->size < CARD_HEAD ? node->size : CARD_HEAD;
        unsigned char *head;

        if (f->reader == 0 && (f->reader = card_open(node)) == 0) {
            errno = EIO;
            goto done;
        }
        head = malloc(want ? want : 1u);
        if (head != NULL) {
            _ssize_t k = tiku_posix_media_pread(&volume, f->reader, head, want, 0);

            if (k < 0) {
                free(head);
                goto done;
            }
            /* Another thread may have kept them while this one read. */
            if (c->head == NULL) {
                c->head = head;
                c->head_len = (size_t)k;
            } else {
                free(head);
            }
        }
    }
    if (c->head != NULL && (size_t)pos < c->head_len) {
        size_t k = c->head_len - (size_t)pos;

        if (k > n) k = n;
        memcpy(buf, c->head + pos, k);
        got = (_ssize_t)k;
        goto done;
    }
    if (f->reader == 0 && (f->reader = card_open(node)) == 0) {
        errno = EIO;
        goto done;
    }
    got = tiku_posix_media_pread(&volume, f->reader, buf, n, pos);
done:
    if (got > 0 && move) f->pos = pos + got;
    f->busy = 0;
    announce_change();
    return got;
}

/** @brief Read up to @p n bytes of @p fd at @p at, or at its offset, which
 *  then moves past them, when @p at is NULL. */
static _ssize_t read_at(int fd, void *buf, size_t n, const off_t *at)
{
    fd_t *f;
    off_t pos;

    if (fd >= 0 && fd < FIRST_FD) return 0;
    f = fd_of(fd);
    if (f == NULL) return -1;
    if ((f->flags & O_ACCMODE) == O_WRONLY) {
        errno = EBADF;
        return -1;
    }
    if (f->node == &kernel_file) {
        off_t keep;
        _ssize_t got;

        if (at == NULL) return tiku_posix_read((int)f->reader, buf, n);
        keep = tiku_posix_lseek((int)f->reader, 0, SEEK_CUR);
        if (keep < 0 || tiku_posix_lseek((int)f->reader, *at, SEEK_SET) < 0) return -1;
        got = tiku_posix_read((int)f->reader, buf, n);
        (void)tiku_posix_lseek((int)f->reader, keep, SEEK_SET);
        return got;
    }
    if (S_ISDIR(f->node->mode)) {
        errno = EISDIR;
        return -1;
    }
    pos = at != NULL ? *at : f->pos;
    if (f->node->card != NULL && f->node->card->streaming) {
        errno = EBUSY;              /* its node holds only the bytes not yet streamed */
        return -1;
    }
    if (f->node->card != NULL && S_ISREG(f->node->mode) && !f->node->card->staged)
        return card_file_read(f, f->gen, buf, n, pos, at == NULL);
    if ((size_t)pos >= f->node->size) return 0;
    if (n > f->node->size - (size_t)pos) n = f->node->size - (size_t)pos;
    memcpy(buf, f->node->data + pos, n);
    if (at == NULL) f->pos = pos + (off_t)n;
    return (_ssize_t)n;
}

static _ssize_t _read_locked(int fd, void *buf, size_t n) { return read_at(fd, buf, n, NULL); }

/* Bytes written to the console and to files, and the write calls on files. */
static uint32_t console_bytes, file_bytes, file_writes;

/** @brief Console and file bytes written, file write calls, and the name of
 *  the file written last (empty before a write and once its node is freed). */
void surface_desktop_write_stats(uint32_t *console, uint32_t *files, uint32_t *calls,
                                 const char **last)
{
    *console = console_bytes;
    *files = file_bytes;
    *calls = file_writes;
    *last = last_written != NULL ? last_written->name : "";
}

/** @brief Write @p n bytes at @p buf to the end, @p at, of streaming card
 *  file @p f->node, each full piece appended to its hidden object.  The
 *  bytes written, or -1 with errno set; a failed piece ends the stream. */
static _ssize_t card_stream_write(fd_t *f, size_t at, const unsigned char *buf, size_t n)
{
    rnode_t *node = f->node;
    card_node_t *c = node->card;
    size_t done = 0;
    int r = 0;

    while (c->flushing) await_change();
    if (at != node->size) {
        errno = ESPIPE;
        return -1;
    }
    /* The descriptor is busy while a piece is appended. */
    f->busy = 1;
    while (done < n && r == 0) {
        size_t held = node->size - c->streamed, k = n - done;

        if (held == CARD_WRITE_MAX) {
            /* A full piece goes to the card; a removed file's is dropped. */
            if (node->unlinked) {
                c->streamed = node->size;
                continue;
            }
            card_change_begin();
            r = card_stream_flush(node, 0);
            if (r != 0) {
                card_stream_drop(node);
                c->broken = 1;
                node->size = c->stored;
            }
            card_change_end();
            continue;
        }
        if (k > CARD_WRITE_MAX - held) k = CARD_WRITE_MAX - held;
        if (reserve(node, held + k) != 0) {
            r = -1;
            break;
        }
        memcpy(node->data + held, buf + done, k);
        node->size += k;
        done += k;
    }
    f->busy = 0;
    announce_change();
    if (r != 0) return -1;
    if (!f->wrote) {
        changed(node);
        f->wrote = 1;
    } else {
        f->wrote = 2;
    }
    file_bytes += (uint32_t)n;
    file_writes++;
    last_written = node;
    f->pos = (off_t)node->size;
    node->mtime = wall();
    return (_ssize_t)n;
}

static _ssize_t _write_locked(int fd, const void *buf, size_t n)
{
    fd_t *f;
    size_t at;

    if (fd == 1 || fd == 2) {
        console_bytes += (uint32_t)n;
        surface_desktop_log(buf, n);
        return (_ssize_t)n;
    }
    f = fd_of(fd);
    if (f == NULL) return -1;
    if ((f->flags & O_ACCMODE) == O_RDONLY) {
        errno = EBADF;
        return -1;
    }
    if (f->node == &kernel_file) return tiku_posix_write((int)f->reader, buf, n);
    at = (f->flags & O_APPEND) ? f->node->size : (size_t)f->pos;
    if (at > SIZE_MAX - n) {
        errno = EFBIG;
        return -1;
    }
    if (f->node->card != NULL) {
        card_node_t *c = f->node->card;

        if (c->broken) {
            errno = EIO;
            return -1;
        }
        /* A file grows past what one replacement publishes only at its end,
         * and from then on is written front to back. */
        if (!c->streaming && at + n > CARD_WRITE_MAX) {
            if (at != f->node->size) {
                errno = EFBIG;
                return -1;
            }
            c->streaming = 1;
        }
        if (c->streaming) return card_stream_write(f, at, buf, n);
        c->dirty = 1;
        c->version++;
    }
    if (reserve(f->node, at + n) != 0) return -1;
    memcpy(f->node->data + at, buf, n);
    if (!f->wrote) {
        changed(f->node);
        f->wrote = 1;
    } else {
        f->wrote = 2;
    }
    file_bytes += (uint32_t)n;
    file_writes++;
    last_written = f->node;
    if (at + n > f->node->size) f->node->size = at + n;
    f->pos = (off_t)(at + n);
    f->node->mtime = wall();
    return (_ssize_t)n;
}

static off_t _lseek_locked(int fd, off_t offset, int whence)
{
    fd_t *f = fd_of(fd);
    off_t base;

    if (f == NULL) return -1;
    if (f->node == &kernel_file) return tiku_posix_lseek((int)f->reader, offset, whence);
    base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f->pos :
           whence == SEEK_END ? (off_t)f->node->size : -1;
    if (base < 0 || base + offset < 0) {
        errno = EINVAL;
        return -1;
    }
    f->pos = base + offset;
    return f->pos;
}

static int _fstat_locked(int fd, struct stat *st)
{
    fd_t *f;

    if (fd >= 0 && fd < FIRST_FD) {
        memset(st, 0, sizeof *st);
        st->st_mode = S_IFCHR | 0620;
        return 0;
    }
    f = fd_of(fd);
    if (f == NULL) return -1;
    if (f->node == &kernel_file) {
        int r = tiku_posix_fstat((int)f->reader, st);
        return f->stored ? stored_stat(r, st) : r;
    }
    fill_stat(f->node, st);
    return 0;
}

static int _stat_locked(const char *path, struct stat *st)
{
    char kernel[PATH_MAX];
    rnode_t *n;

    if (document_key(path, kernel) || widget_store_key(path, kernel))
        return stored_stat(tiku_posix_stat(kernel, st), st);
    if (entropy_path(path)) return tiku_posix_stat(path, st);
    {
        int main = 0, i = stored_path(path, kernel, sizeof kernel, &main);

        if (i >= 0 && !main) return stored_stat(tiku_posix_stat(kernel, st), st);
        if (i >= 0) {
            n = stored_copy((unsigned)i);
            if (n == NULL) return -1;
            fill_stat(n, st);
            return stored_stat(0, st);
        }
    }
    n = lookup(path);
    if (n == NULL) return -1;
    fill_stat(n, st);
    return 0;
}

int lstat(const char *path, struct stat *st) { return _stat(path, st); }
int _isatty(int fd) { return fd >= 0 && fd < FIRST_FD; }

/**
 * @brief The descriptor's flags, for newlib's fdopen(), which refuses a
 *        descriptor whose access mode it cannot read, and for callers that
 *        set close-on-exec.
 * @return F_GETFL: the access mode the descriptor was opened with, with its
 *         O_APPEND and O_NONBLOCK; read and write for the three standard
 *         streams.  F_SETFL: 0, with O_APPEND and O_NONBLOCK taken from the
 *         argument.  F_GETFD and F_SETFD: 0; there is no exec to close a
 *         descriptor on.  Any other command: -1 with EINVAL.
 */
static int _fcntl_locked(int fd, int cmd, int arg)
{
    fd_t *f = fd_of(fd);

    if (f == NULL && !(fd >= 0 && fd < FIRST_FD)) {
        errno = EBADF;
        return -1;
    }
    switch (cmd) {
    case F_GETFL:
        return (f != NULL) ? f->flags & (O_ACCMODE | O_APPEND | O_NONBLOCK) : O_RDWR;
    case F_SETFL:
        if (f != NULL) {
            f->flags = (f->flags & ~(O_APPEND | O_NONBLOCK)) | (arg & (O_APPEND | O_NONBLOCK));
        }
        return 0;
    case F_GETFD:
    case F_SETFD:
        return 0;
    default:
        errno = EINVAL;
        return -1;
    }
}

/** @brief The one process there is; newlib's tmpnam() puts it in a name. */
int _getpid(void) { return 1; }

static ssize_t pread_locked(int fd, void *buf, size_t n, off_t offset) { return read_at(fd, buf, n, &offset); }

static ssize_t pwrite_locked(int fd, const void *buf, size_t n, off_t offset)
{
    fd_t *f = fd_of(fd);
    off_t saved;
    ssize_t put;

    if (f == NULL) return -1;
    if (f->node == &kernel_file && !(f->flags & O_APPEND)) {
        off_t keep = tiku_posix_lseek((int)f->reader, 0, SEEK_CUR);

        if (keep < 0 || tiku_posix_lseek((int)f->reader, offset, SEEK_SET) < 0) return -1;
        put = tiku_posix_write((int)f->reader, buf, n);
        (void)tiku_posix_lseek((int)f->reader, keep, SEEK_SET);
        return put;
    }
    if (f->flags & O_APPEND) return _write(fd, buf, n);
    saved = f->pos;
    f->pos = offset;
    put = _write(fd, buf, n);
    f->pos = saved;
    return put;
}

/*---------------------------------------------------------------------------*/
/* THE CARD'S NAMES                                                          */
/*---------------------------------------------------------------------------*/

/** @brief Move @p from into @p parent under the @p len bytes of @p leaf. */
static void node_move(rnode_t *from, rnode_t *parent, const char *leaf, size_t len)
{
    change_in(from);              /* the directory it leaves */
    node_detach(from);
    memcpy(from->name, leaf, len);
    from->name[len] = '\0';
    from->parent = parent;
    from->next = parent->child;
    parent->child = from;
    parent->mtime = wall();
    change_in(from);              /* and the one it enters */
    mutations++;
}

/** @brief Remove card file @p n: its object, then its node.  Its folder
 *  keeps a placeholder when it is left empty.  0, or -1 with errno set. */
static int card_unlink(rnode_t *n)
{
    rnode_t *dir;
    int r = -1;

    card_change_begin();
    if (n->parent == NULL) {
        errno = ENOENT;             /* another thread removed it meanwhile */
        goto out;
    }
    if (card_fresh(n, 1) != 0) goto out;
    if (n->card->id != 0 && card_move(n->card->id, n->card->name, NULL) != 0 &&
        (errno != ESTALE || card_locate(n) != 0 || card_move(n->card->id, n->card->name, NULL) != 0))
        goto out;
    dir = n->parent;
    card_remove_node(n);
    (void)card_keep_folder(dir);
    if (card_is_trash(dir) && dir->card->origins != 0) card_origins_save(dir);
    r = 0;
out:
    card_change_end();
    return r;
}

/** @brief Make folder @p leaf (@p len bytes) in card directory @p parent,
 *  with its placeholder.  0, or -1 with errno set. */
static int card_mkdir(rnode_t *parent, const char *leaf, size_t len)
{
    char card_name[CARD_NAME], name[NAME_MAX_BYTES], folder[CARD_NAME];
    rnode_t *n;
    uint64_t id;
    int r = -1;

    if (card_child_name(parent, leaf, len, 1u + CARD_FOLDER_LEN, card_name) != 0) return -1;
    card_change_begin();
    if (child_named(parent, leaf, len) != NULL) {
        errno = EEXIST;
        goto out;
    }
    memcpy(name, leaf, len);
    name[len] = '\0';
    n = node_new(parent, name, S_IFDIR | 0755);
    if (n == NULL || card_mark(n, card_name, strlen(card_name)) != 0) {
        if (n != NULL) card_remove_node(n);
        errno = ENOSPC;
        goto out;
    }
    n->card->loaded = CARD_LISTED;   /* new: nothing on the card under it */
    card_folder_name(n, folder);
    id = card_replace(folder, 0, NULL, 0);
    if (id == 0) {
        card_remove_node(n);
        goto out;
    }
    n->card->folder = id;
    r = 0;
out:
    card_change_end();
    return r;
}

/** @brief Remove empty card folder @p n and its placeholder.  0, or -1. */
static int card_rmdir(rnode_t *n)
{
    char folder[CARD_NAME];
    rnode_t *dir;
    int r = -1;

    if (n->card->name[0] == '\0') {
        errno = EBUSY;              /* /Card itself */
        return -1;
    }
    card_change_begin();
    if (card_ready(n) != 0) {
        card_change_end();
        return -1;
    }
    if (n->parent == NULL) {
        errno = ENOENT;
        goto out;
    }
    if (n->child != NULL) {
        errno = ENOTEMPTY;
        goto out;
    }
    card_folder_name(n, folder);
    if (n->card->folder != 0 && card_move(n->card->folder, folder, NULL) != 0) goto out;
    dir = n->parent;
    card_remove_node(n);
    (void)card_keep_folder(dir);
    r = 0;
out:
    card_change_end();
    return r;
}

/** @brief Rename card file @p from to @p name, the @p len bytes of @p leaf
 *  in @p parent; an existing file @p to is replaced by @p from's bytes in
 *  one atomic step, then @p from's object removed.  0, or -1. */
static int card_rename_file(rnode_t *from, rnode_t *to, rnode_t *parent, const char *leaf,
                            size_t len, const char *name)
{
    rnode_t *old_dir = from->parent;
    int moved = 0;

    if (to != NULL) {
        uint64_t id;

        if (S_ISDIR(to->mode)) {
            errno = EISDIR;
            return -1;
        }
        if (to->card->writers != 0u) {
            errno = EBUSY;
            return -1;
        }
        if (from->size > CARD_WRITE_MAX && from->card->id != 0) {
            /* Too large to publish whole: the file takes the target's name in
             * one transaction that also removes the target's version. */
            int result = tiku_posix_media_rename(&volume, from->card->name, from->card->id,
                                                name, &to->card->id);
            card_space_known = 0;
            if (result < 0) return -1;
            card_remove_node(to);
            to = NULL;
            moved = 1;
        } else if (from->size > CARD_WRITE_MAX) {
            /* A large file not yet on the card takes the name at its close. */
            if (to->card->id != 0 && card_move(to->card->id, to->card->name, NULL) != 0) return -1;
            card_remove_node(to);
            to = NULL;
        } else {
            if (card_stage(from) != 0) return -1;
            id = card_replace(to->card->name, to->card->id, from->data, from->size);
            if (id == 0) return -1;
            to->card->id = id;
            to->card->epoch = 0;
            to->size = from->size;
            card_head_drop(to);
            to->mtime = from->mtime;
            changed(to);
            if (from->card->id != 0 && card_move(from->card->id, from->card->name, NULL) != 0) {
                card_unstage(from);
                return -1;
            }
            card_remove_node(from);
            (void)card_keep_folder(old_dir);
            if (card_is_trash(old_dir) && old_dir->card->origins != 0) card_origins_save(old_dir);
            return 0;
        }
    }
    if (!moved && from->card->id != 0 && card_move(from->card->id, from->card->name, name) != 0 &&
        (errno != ESTALE || card_locate(from) != 0 ||
         card_move(from->card->id, from->card->name, name) != 0))
        return -1;
    snprintf(from->card->name, CARD_NAME, "%s", name);
    from->card->epoch = 0;
    node_move(from, parent, leaf, len);
    if (old_dir != parent) {
        (void)card_keep_folder(old_dir);
        if (card_is_trash(old_dir) && old_dir->card->origins != 0) card_origins_save(old_dir);
    }
    return 0;
}

/** @brief Rename the objects under card folder @p dir whose names start
 *  with its old name (@p old_len bytes) to start with @p prefix instead, or
 *  back when @p back; at most @p limit objects, in a fixed order, counted in
 *  @p done.  0, or -1 with errno set at the first failure. */
static int card_subtree_rename(const rnode_t *dir, size_t old_len, const char *prefix, int back,
                               unsigned limit, unsigned *done)
{
    char folder[CARD_NAME];

    if (dir->card->folder != 0) {
        char moved[CARD_NAME];

        if (*done >= limit) return 0;
        card_folder_name(dir, folder);
        snprintf(moved, sizeof moved, "%s%s", prefix, folder + old_len);
        if (card_move(dir->card->folder, back ? moved : folder, back ? folder : moved) != 0) return -1;
        (*done)++;
    }
    for (const rnode_t *c = dir->child; c != NULL; c = c->next) {
        if (S_ISDIR(c->mode)) {
            if (card_subtree_rename(c, old_len, prefix, back, limit, done) != 0) return -1;
        } else if (c->card->id != 0) {
            char moved[CARD_NAME];

            if (*done >= limit) return 0;
            snprintf(moved, sizeof moved, "%s%s", prefix, c->card->name + old_len);
            if (card_move(c->card->id, back ? moved : c->card->name, back ? c->card->name : moved) != 0)
                return -1;
            (*done)++;
        }
    }
    return 0;
}

/** @brief Whether every name under card folder @p dir still fits the card
 *  with its first @p old_len bytes replaced by @p new_len bytes. */
static int card_subtree_fits(const rnode_t *dir, size_t old_len, size_t new_len)
{
    size_t own = strlen(dir->card->name) + 1u + CARD_FOLDER_LEN;

    if (own - old_len + new_len >= CARD_NAME) return 0;
    for (const rnode_t *c = dir->child; c != NULL; c = c->next) {
        if (S_ISDIR(c->mode)) {
            if (!card_subtree_fits(c, old_len, new_len)) return 0;
        } else if (strlen(c->card->name) - old_len + new_len >= CARD_NAME) {
            return 0;
        }
    }
    return 1;
}

/** @brief Give every node under card folder @p dir its new card name. */
static void card_subtree_rename_nodes(rnode_t *dir, size_t old_len, const char *prefix)
{
    char moved[CARD_NAME];

    for (rnode_t *c = dir->child; c != NULL; c = c->next) {
        snprintf(moved, sizeof moved, "%s%s", prefix, c->card->name + old_len);
        snprintf(c->card->name, CARD_NAME, "%s", moved);
        c->card->epoch = 0;
        if (S_ISDIR(c->mode)) card_subtree_rename_nodes(c, old_len, prefix);
    }
}

/** @brief Rename card folder @p from to @p name: each object under it in
 *  turn, put back in reverse order when one fails.  An empty folder @p to
 *  is replaced.  0, or -1 with errno set. */
static int card_rename_dir(rnode_t *from, rnode_t *to, rnode_t *parent, const char *leaf,
                           size_t len, const char *name)
{
    rnode_t *old_dir = from->parent;
    size_t old_len = strlen(from->card->name), new_len = strlen(name);
    unsigned done = 0, undone = 0;

    if (card_ready_all(from) != 0) return -1;
    if (from->parent == NULL) {
        errno = ENOENT;
        return -1;
    }
    if (!card_subtree_fits(from, old_len, new_len)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (to != NULL) {
        char folder[CARD_NAME];

        if (!S_ISDIR(to->mode)) {
            errno = ENOTDIR;
            return -1;
        }
        if (card_ready(to) != 0) return -1;
        if (to->child != NULL) {
            errno = ENOTEMPTY;
            return -1;
        }
        card_folder_name(to, folder);
        if (to->card->folder != 0 && card_move(to->card->folder, folder, NULL) != 0) return -1;
        card_remove_node(to);
    }
    if (card_subtree_rename(from, old_len, name, 0, UINT_MAX, &done) != 0) {
        int e = errno;

        (void)card_subtree_rename(from, old_len, name, 1, done, &undone);
        errno = e;
        return -1;
    }
    card_subtree_rename_nodes(from, old_len, name);
    snprintf(from->card->name, CARD_NAME, "%s", name);
    node_move(from, parent, leaf, len);
    if (old_dir != parent) {
        (void)card_keep_folder(old_dir);
        if (card_is_trash(old_dir) && old_dir->card->origins != 0) card_origins_save(old_dir);
    }
    return 0;
}

/** @brief Rename card node @p from to the @p len bytes of @p leaf in card
 *  directory @p parent, over @p to when it exists.  0, or -1. */
static int card_rename(rnode_t *from, rnode_t *to, rnode_t *parent, const char *leaf, size_t len)
{
    char name[CARD_NAME];
    int r = -1;

    if (from->card->name[0] == '\0') {
        errno = EBUSY;              /* /Card itself */
        return -1;
    }
    if (card_child_name(parent, leaf, len, S_ISDIR(from->mode) ? 1u + CARD_FOLDER_LEN : 0u, name) != 0)
        return -1;
    card_change_begin();
    if (from->parent == NULL || (to != NULL && to->parent == NULL)) {
        errno = ENOENT;             /* another thread removed one meanwhile */
        goto out;
    }
    if (S_ISREG(from->mode) && card_fresh(from, 1) != 0) goto out;
    /* A target another client removed is no target. */
    if (to != NULL && S_ISREG(to->mode) && card_fresh(to, 0) != 0) {
        if (errno != ENOENT) goto out;
        to = NULL;
    }
    r = S_ISDIR(from->mode) ? card_rename_dir(from, to, parent, leaf, len, name) :
                              card_rename_file(from, to, parent, leaf, len, name);
out:
    card_change_end();
    return r;
}

/*---------------------------------------------------------------------------*/
/* WHERE A CARD TRASH'S ITEMS CAME FROM                                      */
/*---------------------------------------------------------------------------*/
/* Stomme records a trashed item's original path as ORIGIN_ATTR, an
 * attribute this layer keeps in memory.  A Trash on the card also keeps
 * them in its hidden CARD_ORIGINS object, one "name<TAB>path" line an item,
 * replaced whole when one changes and read when the Trash is listed, so an
 * item can be put back after a restart. */

static int card_is_trash(const rnode_t *dir)
{
    return dir != NULL && dir->card != NULL && S_ISDIR(dir->mode) && strcmp(dir->name, CARD_TRASH) == 0;
}

/** @brief The name of Trash @p dir's origins object, into @p out; 0, or -1
 *  when it does not fit the card. */
static int card_origins_name(const rnode_t *dir, char out[CARD_NAME])
{
    int n = snprintf(out, CARD_NAME, "%s/%s", dir->card->name, CARD_ORIGINS);

    return n > 0 && n < (int)CARD_NAME ? 0 : -1;
}

/** @brief Read card object @p name whole into a new buffer @p out of
 *  @p len bytes; 0, or -1 when it is not there or above CARD_WRITE_MAX. */
static int card_get_object(const char *name, unsigned char **out, size_t *len)
{
    tiku_posix_media_entry_t entry;
    if (tiku_posix_media_stat(&volume, name, &entry) < 0 || entry.size > CARD_WRITE_MAX) return -1;
    uint64_t reader = tiku_posix_media_open(&volume, &entry);
    if (!reader) return -1;
    uint64_t size = entry.size;
    if (size > CARD_WRITE_MAX) { (void)tiku_posix_media_close(&volume, reader); return -1; }
    unsigned char *buf;
    _ssize_t got;
    buf = malloc((size_t)size + 1u);
    got = buf != NULL ? tiku_posix_media_pread(&volume, reader, buf, (size_t)size, 0) : -1;
    tiku_posix_media_close(&volume, reader);
    if (got != (_ssize_t)size) {
        free(buf);
        return -1;
    }
    *out = buf;
    *len = (size_t)size;
    return 0;
}

/** @brief Give the items of card Trash @p dir the origins its record holds. */
static void card_origins_load(rnode_t *dir)
{
    char name[CARD_NAME];
    unsigned char *buf;
    size_t len, at = 0;

    if (card_origins_name(dir, name) != 0 || card_get_object(name, &buf, &len) != 0) return;
    while (at < len) {
        const char *line = (const char *)buf + at, *tab, *end;
        size_t rest = len - at;

        end = memchr(line, '\n', rest);
        if (end == NULL) break;
        tab = memchr(line, '\t', (size_t)(end - line));
        at += (size_t)(end - line) + 1u;
        if (tab != NULL && tab > line && end > tab + 1) {
            rnode_t *c = child_named(dir, line, (size_t)(tab - line));

            if (c != NULL) (void)attr_put(c, ORIGIN_ATTR, tab + 1, (size_t)(end - tab - 1), 0);
        }
    }
    free(buf);
}

/** @brief Write card Trash @p dir's record from its items' origins, or
 *  remove it when none has one.  A record that cannot be written leaves
 *  the items' origins in memory only. */
static void card_origins_save(rnode_t *dir)
{
    char name[CARD_NAME];
    unsigned char *buf;
    size_t len = 0, cap = 0;
    uint64_t id;

    if (card_origins_name(dir, name) != 0) return;
    for (rnode_t *c = dir->child; c != NULL; c = c->next) {
        xattr_t *a = attr_find(c, ORIGIN_ATTR);

        if (a != NULL) cap += strlen(c->name) + a->len + 2u;
    }
    if (cap == 0u) {
        if (dir->card->origins != 0 && card_move(dir->card->origins, name, NULL) == 0) dir->card->origins = 0;
        return;
    }
    if (cap > CARD_WRITE_MAX || (buf = malloc(cap)) == NULL) return;
    for (rnode_t *c = dir->child; c != NULL; c = c->next) {
        xattr_t *a = attr_find(c, ORIGIN_ATTR);

        if (a == NULL || memchr(a->value, '\n', a->len) != NULL || strchr(c->name, '\t') != NULL ||
            strchr(c->name, '\n') != NULL)
            continue;
        len += (size_t)snprintf((char *)buf + len, cap - len, "%s\t", c->name);
        memcpy(buf + len, a->value, a->len);
        len += a->len;
        buf[len++] = '\n';
    }
    id = card_replace(name, dir->card->origins, buf, len);
    free(buf);
    if (id != 0) dir->card->origins = id;
}

static int _unlink_locked(const char *path)
{
    char key[PATH_MAX];
    int main = 0, i = stored_path(path, key, sizeof key, &main), r;

    if (document_key(path, key) || widget_store_key(path, key)) {
        WITHOUT_LAYER(r, tiku_posix_unlink(key));
        return r;
    }
    if (i >= 0) {
        WITHOUT_LAYER(r, tiku_posix_unlink(key));
        if (main) stored_changed((unsigned)i);
        return r;
    }
    rnode_t *n = lookup(path);

    if (n == NULL) return -1;
    if (S_ISDIR(n->mode)) {
        errno = EISDIR;
        return -1;
    }
    if (n->parent != NULL && n->parent->frozen) {
        errno = EROFS;
        return -1;
    }
    if (n->card != NULL) return card_unlink(n);
    removed(n);
    node_detach(n);
    if (n->opened) n->unlinked = 1;
    else node_free(n);
    return 0;
}

static int _link_locked(const char *old, const char *new)
{
    (void)old; (void)new;
    errno = EPERM;
    return -1;
}

static int is_ancestor(const rnode_t *a, const rnode_t *n)
{
    for (; n != NULL; n = n->parent) {
        if (n == a) return 1;
    }
    return 0;
}

static int _rename_locked(const char *old, const char *new)
{
    char ka[PATH_MAX], kb[PATH_MAX];
    int ma = 0, mb = 0, r;
    int ia = stored_path(old, ka, sizeof ka, &ma), ib = stored_path(new, kb, sizeof kb, &mb);

    int da = document_key(old, ka) || widget_store_key(old, ka);
    int db = document_key(new, kb) || widget_store_key(new, kb);
    if (da || db) {
        if (!da || !db) { errno = EXDEV; return -1; }
        WITHOUT_LAYER(r, tiku_posix_rename(ka, kb));
        return r;
    }
    if (ia >= 0 || ib >= 0) {
        if (ia < 0 || ib < 0) {
            errno = EXDEV;          /* the store and the tree are two file systems */
            return -1;
        }
        WITHOUT_LAYER(r, tiku_posix_rename(ka, kb));
        if (ma) stored_changed((unsigned)ia);
        if (mb) stored_changed((unsigned)ib);
        return r;
    }
    rnode_t *from = lookup(old), *parent = NULL, *to;
    const char *leaf;
    size_t len;

    if (from == NULL) return -1;
    if (from == root) {
        errno = EBUSY;
        return -1;
    }
    to = resolve(new, &parent, &leaf, &len);
    if (to == NULL && errno != ENOENT) return -1;
    if (parent == NULL || len == 0 || len >= NAME_MAX_BYTES) {
        errno = ENOENT;
        return -1;
    }
    if (S_ISDIR(from->mode) && is_ancestor(from, parent)) {
        errno = EINVAL;
        return -1;
    }
    if (to == from) return 0;
    if (from->frozen || parent->frozen || (from->parent != NULL && from->parent->frozen)) {
        errno = EROFS;
        return -1;
    }
    if (from->card != NULL || parent->card != NULL) {
        if (from->card == NULL || parent->card == NULL) {
            errno = EXDEV;          /* the card and the tree are two file systems */
            return -1;
        }
        return card_rename(from, to, parent, leaf, len);
    }
    if (to != NULL) {
        if (S_ISDIR(to->mode)) {
            if (!S_ISDIR(from->mode)) {
                errno = EISDIR;
                return -1;
            }
            if (to->child != NULL) {
                errno = ENOTEMPTY;
                return -1;
            }
        } else if (S_ISDIR(from->mode)) {
            errno = ENOTDIR;
            return -1;
        }
        node_detach(to);
        if (to->opened) to->unlinked = 1;
        else node_free(to);
    }
    node_move(from, parent, leaf, len);
    return 0;
}

static int mkdir_locked(const char *path, mode_t mode)
{
    rnode_t *parent = NULL, *n;
    const char *leaf;
    size_t len;

    n = resolve(path, &parent, &leaf, &len);
    if (n != NULL) {
        errno = EEXIST;
        return -1;
    }
    if (errno != ENOENT || parent == NULL) return -1;
    if (len == 0 || len >= NAME_MAX_BYTES) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (parent->frozen) {
        errno = EROFS;
        return -1;
    }
    if (parent->card != NULL) return card_mkdir(parent, leaf, len);
    {
        char name[NAME_MAX_BYTES];

        memcpy(name, leaf, len);
        name[len] = '\0';
        if (node_new(parent, name, S_IFDIR | (mode & 0777)) == NULL) {
            errno = ENOSPC;
            return -1;
        }
    }
    return 0;
}

int _mkdir(const char *path, mode_t mode) { return mkdir(path, mode); }

static int rmdir_locked(const char *path)
{
    rnode_t *n = lookup(path);

    if (n == NULL) return -1;
    if (!S_ISDIR(n->mode)) {
        errno = ENOTDIR;
        return -1;
    }
    if (n == root) {
        errno = EBUSY;
        return -1;
    }
    if (n->frozen) {
        errno = EROFS;
        return -1;
    }
    if (n->card != NULL) return card_rmdir(n);
    if (n->child != NULL) {
        errno = ENOTEMPTY;
        return -1;
    }
    removed(n);
    node_detach(n);
    /* A stream still open on it keeps it until the last closedir(). */
    if (n->opened) n->unlinked = 1;
    else node_free(n);
    return 0;
}

/* The desktop owns every node, so the owner's bits answer. */
static int access_locked(const char *path, int mode)
{
    char kernel[PATH_MAX];
    struct stat st;
    rnode_t *n;

    if (document_key(path, kernel) || stored_path(path, kernel, sizeof kernel, NULL) >= 0) {
        if (_stat_locked(path, &st) != 0) return -1;
        if (mode & X_OK) {
            errno = EACCES;
            return -1;
        }
        return 0;
    }
    n = lookup(path);
    if (n == NULL) return -1;
    if (((mode & R_OK) && !(n->mode & S_IRUSR)) || ((mode & W_OK) && !(n->mode & S_IWUSR)) ||
        ((mode & X_OK) && !(n->mode & S_IXUSR))) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

static int chdir_locked(const char *path)
{
    rnode_t *n = lookup(path);
    char resolved[PATH_MAX];

    if (n == NULL) return -1;
    if (!S_ISDIR(n->mode)) {
        errno = ENOTDIR;
        return -1;
    }
    if (realpath(path, resolved) == NULL) return -1;
    snprintf(cwd, sizeof cwd, "%s", resolved);
    return 0;
}

static char *getcwd_locked(char *buf, size_t size)
{
    if (buf == NULL || size <= strlen(cwd)) {
        errno = ERANGE;
        return NULL;
    }
    strcpy(buf, cwd);
    return buf;
}

static char *realpath_locked(const char *path, char *resolved)
{
    char key[PATH_MAX], full[PATH_MAX];
    struct stat st;

    int document = document_key(path, key);
    if (document || stored_path(path, key, sizeof key, NULL) >= 0) {
        const char *at = document ? key + sizeof "/data/doc/" - 1u : under(path, "/home", full);
        char *out = resolved;

        if (_stat_locked(path, &st) != 0) return NULL;
        if (out == NULL && (out = malloc(PATH_MAX)) == NULL) {
            errno = ENOMEM;
            return NULL;
        }
        snprintf(out, PATH_MAX, "%s%s", document ? "/home/Documents/" : "", at);
        return out;
    }
    rnode_t *n = lookup(path), *chain[64];
    int depth = 0;
    char *out = resolved;
    size_t at = 0;

    if (n == NULL) return NULL;
    if (out == NULL && (out = malloc(PATH_MAX)) == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    for (; n != NULL && n != root && depth < 64; n = n->parent) chain[depth++] = n;
    out[0] = '/';
    out[1] = '\0';
    at = 0;
    while (depth-- > 0) {
        int w = snprintf(out + at, PATH_MAX - at, "/%s", chain[depth]->name);

        if (w < 0 || (size_t)w >= PATH_MAX - at) {
            errno = ENAMETOOLONG;
            if (resolved == NULL) free(out);
            return NULL;
        }
        at += (size_t)w;
    }
    return out;
}

static ssize_t readlink_locked(const char *path, char *buf, size_t size)
{
    (void)buf; (void)size;
    if (lookup(path) != NULL) errno = EINVAL;
    return -1;
}

int symlink(const char *target, const char *path)
{
    (void)target; (void)path;
    errno = EPERM;
    return -1;
}

/** @brief A store file keeps mode 0644: that mode is accepted, another
 *  refused with EPERM. */
static int stored_mode(mode_t mode)
{
    if ((mode & 07777) == 0644) return 0;
    errno = EPERM;
    return -1;
}

static int chmod_locked(const char *path, mode_t mode)
{
    char key[PATH_MAX];
    struct stat st;

    if (document_key(path, key) || stored_path(path, key, sizeof key, NULL) >= 0)
        return _stat_locked(path, &st) != 0 ? -1 : stored_mode(mode);
    rnode_t *n = lookup(path);

    if (n == NULL) return -1;
    if ((n->mode & 07777) != (mode & 07777)) changed(n);
    n->mode = (n->mode & ~(mode_t)07777) | (mode & 07777);
    return 0;
}

static int fchmod_locked(int fd, mode_t mode)
{
    fd_t *f = fd_of(fd);

    if (f != NULL && f->node == &kernel_file && !f->stored) { errno = EROFS; return -1; }
    if (f != NULL && (f->node == &kernel_file || f->node == stored_owner(f->node)))
        return stored_mode(mode);
    if (f == NULL) return -1;
    if ((f->node->mode & 07777) != (mode & 07777)) changed(f->node);
    f->node->mode = (f->node->mode & ~(mode_t)07777) | (mode & 07777);
    return 0;
}

/** @brief Whether another descriptor's lock on @p f's file refuses @p want. */
static int lock_refused(const fd_t *f, int want)
{
    for (int i = 0; i < FDS; i++) {
        if (&fds[i] != f && fds[i].node == f->node && fds[i].lock &&
            (want == LOCK_EX || fds[i].lock == LOCK_EX)) return 1;
    }
    return 0;
}

/** @brief A lock belongs to the descriptor it was taken on, whose close gives
 *  it back; a duplicate has none.  The files of TikuOS's store take none. */
static int flock_locked(int fd, int operation)
{
    fd_t *f = fd_of(fd);
    int want = operation & ~LOCK_NB;
    unsigned gen;

    if (f == NULL) return -1;
    if (want != LOCK_SH && want != LOCK_EX && want != LOCK_UN) { errno = EINVAL; return -1; }
    if (f->node == &kernel_file) { errno = EOPNOTSUPP; return -1; }
    gen = f->gen;
    while (want != LOCK_UN && lock_refused(f, want)) {
        if (operation & LOCK_NB) { errno = EWOULDBLOCK; return -1; }
        await_change();
        if (f->node == NULL || f->gen != gen) { errno = EBADF; return -1; }
    }
    f->lock = want == LOCK_UN ? 0 : want;
    announce_change();
    return 0;
}

static int chown_locked(const char *path, uid_t uid, gid_t gid) { (void)uid; (void)gid; return lookup(path) ? 0 : -1; }
int lchown(const char *path, uid_t uid, gid_t gid) { return chown(path, uid, gid); }
mode_t umask(mode_t mask) { (void)mask; return 022; }
/**
 * @brief A store descriptor publishes its writes; a directory holding a
 *        settings file is synced as the store's directory, 0 while the store
 *        is mounted, since a rename returns once it is durable.
 */
static int fsync_locked(int fd)
{
    fd_t *f;
    int r = 0, d;

    if (fd >= 0 && fd < FIRST_FD) return 0;
    f = fd_of(fd);
    if (f == NULL) return -1;
    if (f->node == &kernel_file) {
        if (fd_idle(f, f->gen) != 0) return -1;
        STORED_WAIT(f, r, tiku_posix_fsync((int)f->reader));
        return r;
    }
    if (f->node->card != NULL && S_ISREG(f->node->mode) && (f->flags & O_ACCMODE) != O_RDONLY) {
        if (fd_idle(f, f->gen) != 0) return -1;
        f->busy = 1;
        card_change_begin();
        if (f->node->card->broken) {
            errno = EIO;
            r = -1;
        } else if (f->node->unlinked) {
            r = 0;
        } else if (f->node->card->streaming) {
            /* A streaming file's bytes are committed to its hidden object;
             * the file takes them at its close. */
            r = card_stream_flush(f->node, 0);
            if (r != 0) {
                card_stream_drop(f->node);
                f->node->card->broken = 1;
                f->node->size = f->node->card->stored;
            }
        } else {
            r = card_publish(f->node);
        }
        card_change_end();
        f->busy = 0;
        return r;
    }
    if (S_ISDIR(f->node->mode) && stored_parent(f->node)) {
        d = tiku_posix_open("/data", O_RDONLY);
        if (d < 0) return -1;
        r = tiku_posix_fsync(d);
        (void)tiku_posix_close(d);
    }
    return r;
}

static int ftruncate_locked(int fd, off_t length)
{
    fd_t *f = fd_of(fd);

    if (f != NULL && (f->node == &kernel_file || f->node == stored_owner(f->node))) {
        errno = EINVAL;             /* a store file is truncated by O_TRUNC */
        return -1;
    }
    if (f == NULL) return -1;
    if (length < 0) {
        errno = EINVAL;
        return -1;
    }
    if (f->node->card != NULL) {
        if ((f->flags & O_ACCMODE) == O_RDONLY || !f->node->card->staged) {
            errno = EBADF;
            return -1;
        }
        if ((size_t)length > CARD_WRITE_MAX || f->node->card->streaming) {
            errno = EFBIG;
            return -1;
        }
        f->node->card->dirty = 1;
        f->node->card->version++;
    }
    if (reserve(f->node, (size_t)length) != 0) return -1;
    if ((size_t)length > f->node->size) memset(f->node->data + f->node->size, 0, (size_t)length - f->node->size);
    if (f->node->size != (size_t)length) changed(f->node);
    f->node->size = (size_t)length;
    return 0;
}

static int utimensat_locked(int dirfd, const char *path, const struct timespec times[2], int flags)
{
    rnode_t *n = lookup(path);

    (void)dirfd; (void)flags;
    if (n == NULL) return -1;
    {
        time_t t = times != NULL ? times[1].tv_sec : wall();

        if (n->mtime != t) changed(n);
        n->mtime = t;
    }
    return 0;
}

/** @brief Return backing volume capacity, or ENOTSUP for a synthetic node. */
static int statvfs_node(const rnode_t *n, struct statvfs *sv)
{
    if (n->card != NULL) {
        /* The card's own space: its volume, and what its writers may use. */
        uint64_t now = surface_desktop_now_us();

        (void)card_observe();
        if (!card_space_known || now - card_space_at > CARD_SPACE_US) {
            if (tiku_posix_media_space(&volume, &card_space_bytes, &card_space_free) < 0) return -1;
            card_space_at = now;
            card_space_known = 1;
        }
        memset(sv, 0, sizeof *sv);
        sv->f_bsize = sv->f_frsize = 4096;
        sv->f_blocks = card_space_bytes / 4096u;
        sv->f_bfree = sv->f_bavail = card_space_free / 4096u;
        sv->f_namemax = CARD_NAME - 1u;
        if (surface_desktop_bridge.card_readonly) sv->f_flag = ST_RDONLY;
        return 0;
    }
    errno = ENOTSUP;
    return -1;
}

static int statvfs_locked(const char *path, struct statvfs *sv)
{
    rnode_t *n = lookup(path);

    return n == NULL ? -1 : statvfs_node(n, sv);
}

int fstatvfs(int fd, struct statvfs *sv)
{
    fd_t *f;
    int r = -1;

    enter();
    if (fd >= 0 && fd < FIRST_FD) {
        errno = ENOTSUP;
    } else if ((f = fd_of(fd)) != NULL) {
        r = statvfs_node(f->node, sv);
    }
    leave();
    return r;
}

int mount(const char *source, const char *target, const char *type,
          unsigned long flags, const void *data)
{
    (void)source; (void)target; (void)type; (void)flags; (void)data;
    errno = EPERM;
    return -1;
}

int umount(const char *target) { (void)target; errno = EPERM; return -1; }

/** @brief Fill the trailing X characters of @p tmpl with a fresh name. */
static int fill_template(char *tmpl, size_t suffix)
{
    static uint32_t counter;
    size_t len = tmpl != NULL ? strlen(tmpl) : 0u, xs = 0;
    uint32_t v;
    static const char digits[] = "abcdefghijklmnopqrstuvwxyz0123456789";

    while (xs < len - suffix && tmpl[len - suffix - 1u - xs] == 'X') xs++;
    if (tmpl == NULL || xs < 6u) {
        errno = EINVAL;
        return -1;
    }
    v = (uint32_t)surface_desktop_now_us() ^ (++counter * 2654435761u);
    for (size_t i = 0; i < xs; i++) {
        tmpl[len - suffix - 1u - i] = digits[v % 36u];
        v = v / 36u + counter * 7919u;
    }
    return 0;
}

static char *mkdtemp_locked(char *tmpl)
{
    char saved[PATH_MAX];
    int tries;

    if (tmpl == NULL || strlen(tmpl) >= sizeof saved) {
        errno = EINVAL;
        return NULL;
    }
    strcpy(saved, tmpl);
    for (tries = 0; tries < 100; tries++) {
        strcpy(tmpl, saved);
        if (fill_template(tmpl, 0) != 0) return NULL;
        if (mkdir(tmpl, 0700) == 0) return tmpl;
        if (errno != EEXIST) return NULL;
    }
    errno = EEXIST;
    return NULL;
}

static int mkstemps_locked(char *tmpl, int suffix)
{
    char saved[PATH_MAX];
    int tries, fd;

    if (tmpl == NULL || suffix < 0 || strlen(tmpl) >= sizeof saved) {
        errno = EINVAL;
        return -1;
    }
    strcpy(saved, tmpl);
    for (tries = 0; tries < 100; tries++) {
        strcpy(tmpl, saved);
        if (fill_template(tmpl, (size_t)suffix) != 0) return -1;
        fd = _open(tmpl, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    errno = EEXIST;
    return -1;
}

int mkstemp(char *tmpl) { return mkstemps(tmpl, 0); }

/*---------------------------------------------------------------------------*/
/* DIRECTORIES                                                               */
/*---------------------------------------------------------------------------*/

typedef struct rdir {
    DIR base;
#if SURFACE_APP_PROCESSES
    unsigned owner;
#endif
    rnode_t *dir, *at;
    int dots;
    surface_document_name_t *documents;
    size_t count, index;
    struct dirent entry;
    struct rdir *next;   /**< the next open stream */
} rdir_t;

/* Every open directory stream, so that removing an entry can move a stream
 * that is about to return it. */
static rdir_t *streams;

static void streams_pass(const rnode_t *n)
{
    rdir_t *d;

    for (d = streams; d != NULL; d = d->next) {
        if (d->at == n) d->at = n->next;
    }
}

static DIR *opendir_locked(const char *path)
{
    rnode_t *n;
    rdir_t *d;

    n = lookup(path);
    if (n == NULL) return NULL;
    if (!S_ISDIR(n->mode)) {
        errno = ENOTDIR;
        return NULL;
    }
    if (n->card != NULL && card_ready(n) != 0) return NULL;
    d = calloc(1, sizeof *d);
    if (d == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    if (n == document_dir) {
        size_t cap = 0;
        for (;;) {
            int count = surface_os_documents_list(d->documents, cap);
            if (count < 0) { free(d->documents); free(d); errno = EIO; return NULL; }
            if ((size_t)count <= cap) { d->count = (size_t)count; break; }
            cap = (size_t)count;
            void *names = realloc(d->documents, cap * sizeof *d->documents);
            if (!names) { free(d->documents); free(d); errno = ENOMEM; return NULL; }
            d->documents = names;
        }
    }
#if SURFACE_APP_PROCESSES
    d->owner = surface_app_worker_id();
#endif
    d->dir = n;
    d->at = n->child;
    d->next = streams;
    streams = d;
    n->opened++;
    return &d->base;
}

static rdir_t *dir_of(DIR *dp)
{
#if SURFACE_APP_PROCESSES
    for (rdir_t *d = streams; d; d = d->next) {
        if (&d->base == dp && d->owner == surface_app_worker_id()) return d;
    }
    errno = EBADF;
    return NULL;
#else
    return (rdir_t *)dp;
#endif
}

static struct dirent *readdir_locked(DIR *dp)
{
    rdir_t *d = dir_of(dp);

    if (d == NULL) {
        errno = EBADF;
        return NULL;
    }
    if (d->dots < 2) {
        d->entry.d_ino = d->dir->ino;
        d->entry.d_type = DT_DIR;
        snprintf(d->entry.d_name, sizeof d->entry.d_name, "%s", d->dots ? ".." : ".");
        d->dots++;
        return &d->entry;
    }
    if (d->dir == document_dir) {
        if (d->index == d->count) return NULL;
        const char *name = d->documents[d->index++];
        char key[sizeof *d->documents + 10];
        snprintf(key, sizeof key, "/data/doc/%s", name);
        struct stat st;
        d->entry.d_ino = tiku_posix_stat(key, &st) == 0 ? st.st_ino : 0;
        d->entry.d_type = DT_REG;
        snprintf(d->entry.d_name, sizeof d->entry.d_name, "%s", name);
        return &d->entry;
    }
    if (d->at == NULL) return NULL;
    d->entry.d_ino = d->at->ino;
    d->entry.d_type = S_ISDIR(d->at->mode) ? DT_DIR : DT_REG;
    snprintf(d->entry.d_name, sizeof d->entry.d_name, "%s", d->at->name);
    d->at = d->at->next;
    return &d->entry;
}

static void rewinddir_locked(DIR *dp)
{
    rdir_t *d = dir_of(dp);

    if (d == NULL) return;
    d->at = d->dir->child;
    d->dots = 0;
    d->index = 0;
}

static int closedir_locked(DIR *dp)
{
    rdir_t *d = dir_of(dp), **p;

    if (d == NULL) {
        errno = EBADF;
        return -1;
    }
    for (p = &streams; *p != NULL; p = &(*p)->next) {
        if (*p == d) {
            *p = d->next;
            break;
        }
    }
    /* A directory removed while this stream held it is freed with the last
     * stream. */
    if (--d->dir->opened == 0 && d->dir->unlinked) node_free(d->dir);
    free(d->documents);
    free(d);
    return 0;
}

/*---------------------------------------------------------------------------*/
/* TIME, PROCESSES AND THREADS                                               */
/*---------------------------------------------------------------------------*/

#if SURFACE_APP_PROCESSES
int surface_desktop_owns_fd(int fd)
{
    if (fd >= 0 && fd < FIRST_FD) return 1;
    enter();
    int valid = fd_of(fd) != NULL;
    leave();
    return valid;
}

void surface_desktop_retire_handles(void)
{
    unsigned id = surface_app_worker_id();
    if (!id) return;
    enter();
    for (int fd = FIRST_FD; fd < FDS; ++fd) {
        while (fds[fd].node && fds[fd].owner == id) {
            if (_close_locked(fd) == 0 || errno != EAGAIN) break;
            leave();
            (void)nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
            enter();
        }
    }
    rdir_t *next;
    for (rdir_t *dir = streams; dir; dir = next) {
        next = dir->next;
        if (dir->owner == id) (void)closedir_locked(&dir->base);
    }
    leave();
}
#endif

static int never(void *context) { (void)context; return 0; }

int nanosleep(const struct timespec *request, struct timespec *remain)
{
    uint64_t us;

    if (request == NULL || request->tv_sec < 0 || request->tv_nsec < 0) {
        errno = EINVAL;
        return -1;
    }
    us = (uint64_t)request->tv_sec * 1000000u + (uint64_t)request->tv_nsec / 1000u;
    if (us == 0) us = 1;
    surface_os_desktop_wait(never, NULL, us);
    if (remain != NULL) remain->tv_sec = remain->tv_nsec = 0;
    return 0;
}

/** @brief Positive decimal integer from kernel node @p path, or 1 on absence. */
static long read_sys_count(const char *path)
{
    char buf[16];
    int fd = tiku_posix_open(path, O_RDONLY);
    ssize_t n;
    char *end;
    long val;

    if (fd < 0) return 1;
    n = tiku_posix_read(fd, buf, sizeof buf - 1u);
    (void)tiku_posix_close(fd);
    if (n <= 0) return 1;
    buf[n] = '\0';
    val = strtol(buf, &end, 10);
    return (end != buf && val > 0) ? val : 1;
}

long sysconf(int name)
{
    switch (name) {
    case _SC_PAGESIZE: return 4096;
    case _SC_NPROCESSORS_ONLN: return read_sys_count("/sys/cpu/online");
    case _SC_NPROCESSORS_CONF: return read_sys_count("/sys/cpu/cores");
    case _SC_CLK_TCK: return 128;
    default: errno = EINVAL; return -1;
    }
}

uid_t geteuid(void) { return 0; }
int getloadavg(double loadavg[], int count) { (void)loadavg; (void)count; return -1; }

int execlp(const char *file, const char *arg, ...) { (void)file; (void)arg; errno = ENOSYS; return -1; }
int execvp(const char *file, char *const argv[]) { (void)file; (void)argv; errno = ENOSYS; return -1; }
pid_t waitpid(pid_t pid, int *status, int options) { (void)pid; (void)status; (void)options; errno = ECHILD; return -1; }

void _exit(int code)
{
    (void)surface_desktop_views_save();
    surface_desktop_bridge.exit_code = code;
    surface_desktop_bridge.exited = 1;
    surface_os_desktop_kick();
    surface_os_desktop_exit();
    for (;;) {
    }
}

/*---------------------------------------------------------------------------*/
/* SYSTEM CALLS UNDER THE LAYER'S LOCK                                       */
/*---------------------------------------------------------------------------*/

int _open(const char *path, int flags, int mode)
{
    int r;

    enter();
    r = _open_locked(path, flags, mode);
    leave();
    return r;
}

int _close(int fd)
{
    int r;

    enter();
    r = _close_locked(fd);
    leave();
    return r;
}

_ssize_t _read(int fd, void *buf, size_t n)
{
    _ssize_t r;

    enter();
    r = _read_locked(fd, buf, n);
    leave();
    return r;
}

_ssize_t _write(int fd, const void *buf, size_t n)
{
    _ssize_t r;

    enter();
    r = _write_locked(fd, buf, n);
    leave();
    return r;
}

off_t _lseek(int fd, off_t offset, int whence)
{
    off_t r;

    enter();
    r = _lseek_locked(fd, offset, whence);
    leave();
    return r;
}

int _fstat(int fd, struct stat *st)
{
    int r;

    enter();
    r = _fstat_locked(fd, st);
    leave();
    return r;
}

int _stat(const char *path, struct stat *st)
{
    int r;

    enter();
    r = _stat_locked(path, st);
    leave();
    return r;
}

ssize_t pread(int fd, void *buf, size_t n, off_t offset)
{
    ssize_t r;

    enter();
    r = pread_locked(fd, buf, n, offset);
    leave();
    return r;
}

ssize_t pwrite(int fd, const void *buf, size_t n, off_t offset)
{
    ssize_t r;

    enter();
    r = pwrite_locked(fd, buf, n, offset);
    leave();
    return r;
}

int _unlink(const char *path)
{
    int r;

    enter();
    r = _unlink_locked(path);
    leave();
    return r;
}

int _link(const char *old, const char *new)
{
    int r;

    enter();
    r = _link_locked(old, new);
    leave();
    return r;
}

int _rename(const char *old, const char *new)
{
    int r;

    enter();
    r = _rename_locked(old, new);
    leave();
    return r;
}

int mkdir(const char *path, mode_t mode)
{
    int r;

    enter();
    r = mkdir_locked(path, mode);
    leave();
    return r;
}

int rmdir(const char *path)
{
    int r;

    enter();
    r = rmdir_locked(path);
    leave();
    return r;
}

int access(const char *path, int mode)
{
    int r;

    enter();
    r = access_locked(path, mode);
    leave();
    return r;
}

int chdir(const char *path)
{
    int r;

    enter();
    r = chdir_locked(path);
    leave();
    return r;
}

char *getcwd(char *buf, size_t size)
{
    char *r;

    enter();
    r = getcwd_locked(buf, size);
    leave();
    return r;
}

char *realpath(const char *path, char *resolved)
{
    char *r;

    enter();
    r = realpath_locked(path, resolved);
    leave();
    return r;
}

ssize_t readlink(const char *path, char *buf, size_t size)
{
    ssize_t r;

    enter();
    r = readlink_locked(path, buf, size);
    leave();
    return r;
}

int chmod(const char *path, mode_t mode)
{
    int r;

    enter();
    r = chmod_locked(path, mode);
    leave();
    return r;
}

int fchmod(int fd, mode_t mode)
{
    int r;

    enter();
    r = fchmod_locked(fd, mode);
    leave();
    return r;
}

int flock(int fd, int operation)
{
    int r;

    enter();
    r = flock_locked(fd, operation);
    leave();
    return r;
}

int chown(const char *path, uid_t uid, gid_t gid)
{
    int r;

    enter();
    r = chown_locked(path, uid, gid);
    leave();
    return r;
}

int fsync(int fd)
{
    int r;

    enter();
    r = fsync_locked(fd);
    leave();
    return r;
}

int ftruncate(int fd, off_t length)
{
    int r;

    enter();
    r = ftruncate_locked(fd, length);
    leave();
    return r;
}

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags)
{
    int r;

    enter();
    r = utimensat_locked(dirfd, path, times, flags);
    leave();
    return r;
}

int statvfs(const char *path, struct statvfs *sv)
{
    int r;

    enter();
    r = statvfs_locked(path, sv);
    leave();
    return r;
}

char *mkdtemp(char *tmpl)
{
    char *r;

    enter();
    r = mkdtemp_locked(tmpl);
    leave();
    return r;
}

int mkstemps(char *tmpl, int suffix)
{
    int r;

    enter();
    r = mkstemps_locked(tmpl, suffix);
    leave();
    return r;
}

DIR *opendir(const char *path)
{
    DIR *r;

    enter();
    r = opendir_locked(path);
    leave();
    return r;
}

struct dirent *readdir(DIR *dp)
{
    struct dirent *r;

    enter();
    r = readdir_locked(dp);
    leave();
    return r;
}

int closedir(DIR *dp)
{
    int r;

    enter();
    r = closedir_locked(dp);
    leave();
    return r;
}

/** @brief Set (@p value non-NULL) or remove attribute @p name of node @p n,
 *  under the layer's lock; a kept directory's change reaches the store. */
static int attr_change(rnode_t *n, const char *name, const void *value, size_t size, int flags)
{
    if (n == NULL) return -1;
    if (attr_put(n, name, value, size, flags) != 0) return -1;
    if (node_kept(n)) views_changed();
    if (n->card != NULL && card_is_trash(n->parent) && strcmp(name, ORIGIN_ATTR) == 0) {
        card_change_begin();
        if (n->parent != NULL) card_origins_save(n->parent);
        card_change_end();
    }
    return 0;
}

ssize_t getxattr(const char *path, const char *name, void *value, size_t size)
{
    rnode_t *n;
    ssize_t r = -1;

    enter();
    n = attr_node(path);
    if (n != NULL) r = attr_get(n, name, value, size);
    leave();
    return r;
}

ssize_t fgetxattr(int fd, const char *name, void *value, size_t size)
{
    rnode_t *n;
    ssize_t r = -1;

    enter();
    n = attr_fd_node(fd);
    if (n != NULL) r = attr_get(n, name, value, size);
    leave();
    return r;
}

ssize_t listxattr(const char *path, char *list, size_t size)
{
    rnode_t *n;
    ssize_t r = -1;

    enter();
    n = attr_node(path);
    if (n != NULL) r = attr_list(n, list, size);
    leave();
    return r;
}

int setxattr(const char *path, const char *name, const void *value, size_t size, int flags)
{
    int r;

    enter();
    r = attr_change(attr_node(path), name, value != NULL ? value : "", size, flags);
    leave();
    return r;
}

int fsetxattr(int fd, const char *name, const void *value, size_t size, int flags)
{
    int r;

    enter();
    r = attr_change(attr_fd_node(fd), name, value != NULL ? value : "", size, flags);
    leave();
    return r;
}

int removexattr(const char *path, const char *name)
{
    int r;

    enter();
    r = attr_change(attr_node(path), name, NULL, 0u, 0);
    leave();
    return r;
}

int fremovexattr(int fd, const char *name)
{
    int r;

    enter();
    r = attr_change(attr_fd_node(fd), name, NULL, 0u, 0);
    leave();
    return r;
}

int surface_desktop_files(void)
{
    int r;

    enter();
    r = surface_desktop_files_locked();
    leave();
    return r;
}

int _fcntl(int fd, int cmd, ...)
{
    va_list ap;
    int arg, r;

    va_start(ap, cmd);
    arg = va_arg(ap, int);
    va_end(ap);
    enter();
    r = _fcntl_locked(fd, cmd, arg);
    leave();
    return r;
}

void rewinddir(DIR *dp)
{
    enter();
    rewinddir_locked(dp);
    leave();
}

/*---------------------------------------------------------------------------*/
/* SELF-TEST                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief Exercise newlib's file, directory and environment calls through
 *         this layer and report each result on standard error. */
void surface_desktop_selftest(void)
{
    char dir[] = "/tmp/selftest-XXXXXX";
    char path[96], back[32];
    const char *home = getenv("HOME");
    FILE *f;
    DIR *d;
    struct dirent *e;
    struct stat st;
    int seen = 0, ok;
    char *made = mkdtemp(dir);

    fprintf(stderr, "posix: home=%s mkdtemp=%s errno=%d\n", home ? home : "(none)",
            made ? made : "(null)", made ? 0 : errno);
    ok = setenv("SURFACE_SELFTEST", "1", 1) == 0 && getenv("SURFACE_SELFTEST") != NULL;
    fprintf(stderr, "posix: setenv=%d errno=%d\n", ok, ok ? 0 : errno);
    snprintf(path, sizeof path, "%s/file.txt", made ? made : "/tmp");
    f = fopen(path, "w");
    ok = f != NULL && fprintf(f, "hello %d", 42) > 0 && fclose(f) == 0;
    fprintf(stderr, "posix: fopen-write=%d errno=%d\n", ok, ok ? 0 : errno);
    f = fopen(path, "r");
    memset(back, 0, sizeof back);
    ok = f != NULL && fread(back, 1, sizeof back - 1u, f) == 8u && strcmp(back, "hello 42") == 0;
    if (f != NULL) fclose(f);
    fprintf(stderr, "posix: fopen-read=%d text=%s\n", ok, back);
    d = opendir(made ? made : "/tmp");
    while (d != NULL && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, "file.txt") == 0) seen = 1;
    }
    if (d != NULL) closedir(d);
    fprintf(stderr, "posix: readdir=%d\n", seen);
    snprintf(back, sizeof back, "%s", "/tmp/renamed.txt");
    ok = rename(path, back) == 0 && stat(back, &st) == 0 && st.st_size == 8 && unlink(back) == 0;
    fprintf(stderr, "posix: rename-stat-unlink=%d errno=%d\n", ok, ok ? 0 : errno);
    {
        char tmpl[] = "/tmp/atomic-XXXXXX";
        int fd = mkstemp(tmpl);

        ok = fd >= 0 && write(fd, "x", 1) == 1 && close(fd) == 0 && unlink(tmpl) == 0;
        fprintf(stderr, "posix: mkstemp=%d errno=%d\n", ok, ok ? 0 : errno);
    }
    {
        /* A stream on a descriptor, as an atomic file replacement writes. */
        char tmpl[] = "/tmp/stream-XXXXXX";
        int fd = mkstemp(tmpl), failed;
        FILE *s = (fd >= 0) ? fdopen(fd, "wb") : NULL;

        ok = s != NULL && fputs("y", s) >= 0 && fclose(s) == 0 && stat(tmpl, &st) == 0 &&
             st.st_size == 1;
        failed = errno;
        if (s == NULL && fd >= 0) close(fd);
        unlink(tmpl);
        fprintf(stderr, "posix: fdopen=%d errno=%d\n", ok, ok ? 0 : failed);
    }
    {
        /* A nameless file, as the settings reader and writer use. */
        FILE *t = tmpfile();
        char got[4] = "";
        int failed;

        ok = t != NULL && fputs("tmp", t) >= 0 && fseek(t, 0, SEEK_SET) == 0 &&
             fread(got, 1, 3u, t) == 3u && memcmp(got, "tmp", 3u) == 0;
        failed = errno;
        if (t != NULL) fclose(t);
        fprintf(stderr, "posix: tmpfile=%d errno=%d\n", ok, ok ? 0 : failed);
    }
    ok = access("/home/Documents/Welcome.txt", R_OK | W_OK) == 0 &&
         access("/home/Documents/Welcome.txt", X_OK) != 0 && errno == EACCES &&
         access("/home/Documents", X_OK) == 0;
    fprintf(stderr, "posix: access=%d\n", ok);
    {
        unsigned char a[16], b[16];
        int fd = open("/dev/urandom", O_RDONLY);

        ok = fd >= 0 && read(fd, a, sizeof a) == (ssize_t)sizeof a &&
             read(fd, b, sizeof b) == (ssize_t)sizeof b && memcmp(a, b, sizeof a) != 0 &&
             close(fd) == 0;
        fprintf(stderr, "posix: urandom=%d errno=%d\n", ok, ok ? 0 : errno);
    }
}
