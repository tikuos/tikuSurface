/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_posix_layer.c - Desktop file tests
 *
 * Places tests/posix_host ahead of system headers and includes rename.h to
 * direct file calls to the in-memory tree in desktop/posix.c.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"
#include "tiku_posix.h"

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

int _open(const char *path, int flags, int mode);
int _close(int fd);
int _unlink(const char *path);
int _rename(const char *old, const char *new);
ssize_t _read(int fd, void *buf, size_t n);
ssize_t _write(int fd, const void *buf, size_t n);
int tiku_posix_mutations(uint64_t *count);
int tiku_posix_changes(uint64_t *next, uint64_t *dirs, int max, int *complete);
int tiku_posix_path_of(uint64_t ino, char *out, size_t max);
off_t _lseek(int fd, off_t offset, int whence);
int _fstat(int fd, struct stat *st);
int _stat(const char *path, struct stat *st);
int surface_desktop_files(void);
void surface_desktop_write_stats(uint32_t *console, uint32_t *files, uint32_t *calls,
                                 const char **last);
int surface_desktop_views_load(void);
int surface_desktop_views_save(void);
int _fcntl(int fd, int cmd, int arg);
int mkstemp(char *tmpl);
char *realpath(const char *path, char *resolved);

/* The desktop side the layer calls: no card, no log, a clock the test sets. */
surface_desktop_bridge_t surface_desktop_bridge;
char **environ;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

void surface_desktop_card(surface_media_io_t *io) { io->result = SURFACE_MEDIA_UNAVAILABLE; }
unsigned surface_desktop_card_foreign(void) { return 0; }
void surface_desktop_log(const void *bytes, size_t length) { (void)bytes; (void)length; }
static uint64_t test_now_us = 1000000u;
uint64_t surface_desktop_now_us(void) { return test_now_us; }
void surface_os_desktop_exit(void) {}
void surface_os_desktop_kick(void) {}
void surface_os_desktop_lock(void) {}
void surface_os_desktop_heap_use(size_t *used, size_t *total, uint32_t *refused, size_t *largest)
{
    if (used != NULL) *used = 1u << 20;
    if (total != NULL) *total = 4u << 20;
    if (refused != NULL) *refused = 0;
    if (largest != NULL) *largest = 0;
}
void surface_os_desktop_unlock(void) {}
void surface_os_desktop_wait(int (*ready)(void *), void *context, uint64_t timeout_us)
{ (void)ready; (void)context; (void)timeout_us; }
static int clock_state = SURFACE_CLOCK_SET;

#include "fake_store.h"

/* TikuOS's compat/posix: the store's files in fake_store.h; any other path
 * is not the library's.  Each call is counted. */
static int library_calls, entropy_open, store_held;
static const char *sys_cpu_online_text, *sys_cpu_cores_text;
static int cpu_online_open, cpu_cores_open;
#define ENTROPY_FD 110
#define CPU_ONLINE_FD 111
#define CPU_CORES_FD 112
static int entropy_name(const char *path)
{
    return strcmp(path, "/dev/random") == 0 || strcmp(path, "/dev/urandom") == 0;
}
int tiku_posix_open(const char *path, int flags)
{
    library_calls++;
    if (entropy_name(path)) {
        if ((flags & O_ACCMODE) != O_RDONLY) { errno = EACCES; return -1; }
        assert(!entropy_open);
        entropy_open = 1;
        return ENTROPY_FD;
    }
    if (sys_cpu_online_text && strcmp(path, "/sys/cpu/online") == 0) {
        assert(!cpu_online_open);
        cpu_online_open = 1;
        return CPU_ONLINE_FD;
    }
    if (sys_cpu_cores_text && strcmp(path, "/sys/cpu/cores") == 0) {
        assert(!cpu_cores_open);
        cpu_cores_open = 1;
        return CPU_CORES_FD;
    }
    if (!store_held && fake_path(path)) return fake_open(path, flags);
    errno = ENOENT;
    return -1;
}
ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{
    library_calls++;
    if (entropy_open && fd == ENTROPY_FD) {
        if (n) memset(buf, 0xa5, n);
        return (ssize_t)n;
    }
    if (cpu_online_open && fd == CPU_ONLINE_FD) {
        size_t len = strlen(sys_cpu_online_text);
        if (len > n) len = n;
        memcpy(buf, sys_cpu_online_text, len);
        return (ssize_t)len;
    }
    if (cpu_cores_open && fd == CPU_CORES_FD) {
        size_t len = strlen(sys_cpu_cores_text);
        if (len > n) len = n;
        memcpy(buf, sys_cpu_cores_text, len);
        return (ssize_t)len;
    }
    if (fake_fd(fd)) return fake_read(fd, buf, n);
    errno = EBADF;
    return -1;
}
off_t tiku_posix_lseek(int fd, off_t offset, int whence)
{
    library_calls++;
    if (entropy_open && fd == ENTROPY_FD) { errno = ESPIPE; return -1; }
    if (fake_fd(fd)) return fake_lseek(fd, offset, whence);
    errno = EBADF;
    return -1;
}
int tiku_posix_close(int fd)
{
    library_calls++;
    if (entropy_open && fd == ENTROPY_FD) { entropy_open = 0; return 0; }
    if (cpu_online_open && fd == CPU_ONLINE_FD) { cpu_online_open = 0; return 0; }
    if (cpu_cores_open && fd == CPU_CORES_FD) { cpu_cores_open = 0; return 0; }
    if (fake_fd(fd)) return fake_close(fd);
    errno = EBADF;
    return -1;
}
int tiku_posix_fcntl(int fd, int cmd) { (void)fd; (void)cmd; return O_RDONLY; }
int tiku_posix_fstat(int fd, struct stat *st)
{
    library_calls++;
    if (entropy_open && fd == ENTROPY_FD) return tiku_posix_stat("/dev/random", st);
    if (fake_fd(fd)) return fake_fstat(fd, st);
    errno = EBADF;
    return -1;
}
int tiku_posix_stat(const char *path, struct stat *st)
{
    library_calls++;
    if (entropy_name(path)) { memset(st, 0, sizeof *st); st->st_mode = S_IFCHR | 0444; return 0; }
    if (!store_held && fake_path(path)) return fake_stat(path, st);
    errno = ENOENT;
    return -1;
}
int tiku_posix_is_open(int fd) { return fake_slot(fd) != NULL; }
ssize_t tiku_posix_write(int fd, const void *buf, size_t n) { return fake_write(fd, buf, n); }
int tiku_posix_fsync(int fd) { return fake_fsync(fd); }
int tiku_posix_rename(const char *from, const char *to)
{
    if (!fake_path(from) || !fake_path(to)) { errno = EXDEV; return -1; }
    return fake_rename(from, to);
}
int tiku_posix_unlink(const char *path) { return fake_path(path) ? fake_unlink(path) : (errno = EROFS, -1); }
DIR *tiku_posix_opendir(const char *path)
{
    library_calls++;
    (void)path;
    errno = ENOENT;
    return NULL;
}
struct dirent *tiku_posix_readdir(DIR *dir) { (void)dir; return NULL; }
void tiku_posix_rewinddir(DIR *dir) { (void)dir; }
int tiku_posix_closedir(DIR *dir) { (void)dir; errno = EBADF; return -1; }
int tiku_posix_is_dir_stream(const DIR *dir) { (void)dir; return 0; }
uint8_t tiku_posix_authority_set(uint8_t cap) { (void)cap; return 0; }
int surface_os_clock_state(void) { return clock_state; }

/** @brief Create an empty file at @p path. */
static void touch(const char *path)
{
    int fd = _open(path, O_WRONLY | O_CREAT, 0644);

    assert(fd >= 0 && _close(fd) == 0);
}

/** @brief The next entry's name, or "" at the end. */
static const char *next(DIR *d)
{
    struct dirent *e = readdir(d);

    return e != NULL ? e->d_name : "";
}

/** @brief The bytes @p path reads back through the layer, in @p out. */
static ssize_t slurp(const char *path, char *out, size_t max)
{
    int fd = _open(path, O_RDONLY, 0);
    ssize_t n, got = 0;

    if (fd < 0) return -1;
    while ((size_t)got < max && (n = _read(fd, out + got, max - (size_t)got)) > 0) got += n;
    assert(_close(fd) == 0);
    return got;
}

/** @brief Save @p text over @p path as Stomme's guarded save does: a
 *  temporary beside it, fchmod to the target's mode, fsync, close, rename,
 *  then the directory's fsync.  @return 0, or -1 at the first failure */
static int guarded_save(const char *path, const char *dir, const char *text)
{
    char tmp[PATH_MAX];
    struct stat st;
    int fd, d, ok;

    snprintf(tmp, sizeof tmp, "%s.tmp-XXXXXX", path);
    if (lstat(path, &st) != 0 || (fd = mkstemp(tmp)) < 0) return -1;
    ok = _fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 &&
         _write(fd, text, strlen(text)) == (ssize_t)strlen(text) &&
         fchmod(fd, st.st_mode & 0777) == 0 && fsync(fd) == 0;
    ok = _close(fd) == 0 && ok;
    ok = ok && _rename(tmp, path) == 0;
    if (!ok) (void)_unlink(tmp);
    d = _open(dir, O_RDONLY | O_DIRECTORY, 0);
    ok = ok && d >= 0 && fsync(d) == 0;
    if (d >= 0) (void)_close(d);
    return ok ? 0 : -1;
}

/** @brief The settings files in the store: seeded once confirmed missing,
 *  read from a copy, saved through a temporary and a rename. */
static void test_settings_store(void)
{
    const char *path = "/home/.config/TrackerSettings";
    char buf[256], real[PATH_MAX];
    struct stat st;
    int fd, rd;
    unsigned before;

    fake_reset();
    assert(slurp(path, buf, sizeof buf) == 28 && !memcmp(buf, "GenerateImageThumbnails off\n", 28));
    assert(fake_holds("ts/settings", "GenerateImageThumbnails off\n") && fake_publishes == 1);
    assert(_stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 28 && st.st_dev == 4);
    assert(realpath(path, real) != NULL && !strcmp(real, path));
    assert(access(path, R_OK | W_OK) == 0);
    before = fake_publishes;
    assert(slurp(path, buf, sizeof buf) == 28 && fake_publishes == before);

    /* A save through the temporary replaces the record; a reader opened
     * before it keeps the old copy, and the next read sees the new. */
    rd = _open(path, O_RDONLY, 0);
    assert(rd >= 0);
    assert(guarded_save(path, "/home/.config", "DarkMode 1\nGenerateImageThumbnails off\n") == 0);
    assert(fake_holds("ts/settings", "DarkMode 1\nGenerateImageThumbnails off\n"));
    assert(fake_renames == 1 && fake_dir_syncs == 1);
    for (int i = 0; i < FAKE_FILES; i++) assert(!fake_files[i].used || !strstr(fake_files[i].name, ".tmp-"));
    assert(_read(rd, buf, sizeof buf) == 28 && _close(rd) == 0);
    assert(slurp(path, buf, sizeof buf) == 39 && !memcmp(buf, "DarkMode 1\n", 11));

    /* The temporary's name fits the store: the key replaces the path. */
    fd = mkstemp(strcpy(real, "/home/.config/TrackerSettings.tmp-XXXXXX"));
    assert(fd >= 0 && _close(fd) == 0);
    {
        char key[64];
        snprintf(key, sizeof key, "ts/settings%s", strstr(real, ".tmp-"));
        assert(strlen(key) == 22 && fake_find(key) != NULL && _unlink(real) == 0 && fake_find(key) == NULL);
    }

    /* The store file keeps mode 0644; a rename out of the store is EXDEV;
     * a failed publication is reported and leaves the record. */
    fd = _open("/home/.config/TrackerSettings.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    errno = 0;
    assert(fd >= 0 && fchmod(fd, 0600) == -1 && errno == EPERM && fchmod(fd, 0644) == 0);
    assert(_close(fd) == 0);
    errno = 0;
    assert(_rename("/home/.config/TrackerSettings.new", "/tmp/x") == -1 && errno == EXDEV);
    assert(_unlink("/home/.config/TrackerSettings.new") == 0);
    fake_fail = 1;
    assert(guarded_save(path, "/home/.config", "DarkMode 2\n") == -1);
    fd = _open("/home/.config/TrackerSettings.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0 && _write(fd, "x", 1) == 1);
    errno = 0;
    assert(fsync(fd) == -1 && errno == EIO);
    errno = 0;
    assert(_close(fd) == -1 && errno == EIO && !fake_find("ts/settings.new"));
    fake_fail = 0;
    assert(fake_holds("ts/settings", "DarkMode 1\nGenerateImageThumbnails off\n"));
    assert(slurp(path, buf, sizeof buf) == 39);

    /* The session state saves to its own key; a file the store does not
     * have and has no default is missing. */
    errno = 0;
    assert(_open("/home/.local/share/tracker/devices/local.state", O_RDONLY, 0) == -1 &&
           errno == ENOENT);
    fd = _open("/home/.local/share/tracker/devices/local.state.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0 && _write(fd, "state", 5) == 5 && _close(fd) == 0);
    assert(_rename("/home/.local/share/tracker/devices/local.state.new",
                   "/home/.local/share/tracker/devices/local.state") == 0);
    assert(fake_holds("ts/session", "state") && slurp("/home/.local/share/tracker/devices/local.state", buf, sizeof buf) == 5);
}

/** @brief TikuPDF's reading places and bookmarks are records of the store,
 *  saved through the temporary its viewer makes. */
static void test_pdf_records(void)
{
    static const char *const file[2][2] = {
        { "/home/.config/TikuPDFRecent", "ts/pdf-recent" },
        { "/home/.config/TikuPDFBookmarks", "ts/pdf-marks" } };
    char temp[PATH_MAX], buf[16];

    for (int i = 0; i < 2; i++) {
        int fd;

        errno = 0;
        assert(_open(file[i][0], O_RDONLY, 0) == -1 && errno == ENOENT);
        snprintf(temp, sizeof temp, "%s.tmp-XXXXXX", file[i][0]);
        fd = mkstemp(temp);
        assert(fd >= 0 && _write(fd, "page 7", 6) == 6 && fsync(fd) == 0 && _close(fd) == 0);
        assert(_rename(temp, file[i][0]) == 0 && fake_holds(file[i][1], "page 7"));
        assert(slurp(file[i][0], buf, sizeof buf) == 6);
    }
}

/** @brief Music's and TikuRadio's files are records of the store, written
 *         beside the old one; a song next to them is not. */
static void test_music_records(void)
{
    static const char *const file[3][2] = {
        { "/home/Music/.player", "ts/music" }, { "/home/Music/.radio", "ts/radio" },
        { "/home/Music/Stations.txt", "ts/stations" } };
    static const char *const text[2] = { "60 a\n", "72 b\n" };
    char temp[PATH_MAX], buf[16];
    unsigned was;
    int fd;

    (void)mkdir("/home/Music", 0755);
    for (int i = 0; i < 3; i++) {
        errno = 0;
        assert(_open(file[i][0], O_RDONLY, 0) == -1 && errno == ENOENT);
        snprintf(temp, sizeof temp, "%s.new", file[i][0]);
        for (int k = 0; k < 2; k++) {
            fd = _open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            assert(fd >= 0 && _write(fd, text[k], 5) == 5 && _close(fd) == 0);
            assert(_rename(temp, file[i][0]) == 0 && fake_holds(file[i][1], text[k]));
            assert(slurp(file[i][0], buf, sizeof buf) == 5 && !memcmp(buf, text[k], 5));
        }
    }
    was = fake_publishes;
    fd = _open("/home/Music/song.ogg", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0 && _write(fd, "la", 2) == 2 && _close(fd) == 0 && fake_publishes == was);
}

static int locker_fd, locker_done;

/** @brief A thread that waits for the lock on locker_fd. */
static void *locker(void *arg)
{
    (void)arg;
    assert(flock(locker_fd, LOCK_EX) == 0);
    __atomic_store_n(&locker_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/** @brief A file's locks: shared ones together, an exclusive one alone, each
 *  given back by its descriptor's close. */
static void test_flock(void)
{
    const char *path = "/tmp/lock-me";
    int a = _open(path, O_CREAT | O_RDWR, 0600), b = _open(path, O_RDWR, 0);
    int other = _open("/tmp/lock-other", O_CREAT | O_RDWR, 0600);
    pthread_t thread;

    assert(a >= 0 && b >= 0 && other >= 0);
    assert(flock(a, LOCK_SH) == 0 && flock(b, LOCK_SH | LOCK_NB) == 0);
    errno = 0;
    assert(flock(b, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK);
    assert(flock(a, LOCK_UN) == 0 && flock(b, LOCK_EX | LOCK_NB) == 0);
    errno = 0;
    assert(flock(a, LOCK_SH | LOCK_NB) == -1 && errno == EWOULDBLOCK);
    assert(flock(other, LOCK_EX | LOCK_NB) == 0);

    locker_fd = a;
    assert(pthread_create(&thread, NULL, locker, NULL) == 0);
    usleep(20000);
    assert(!__atomic_load_n(&locker_done, __ATOMIC_ACQUIRE));
    assert(_close(b) == 0 && pthread_join(thread, NULL) == 0 && locker_done);

    errno = 0;
    assert(flock(b, LOCK_SH) == -1 && errno == EBADF);
    errno = 0;
    assert(flock(a, 0) == -1 && errno == EINVAL);
    b = _open(path, O_RDWR, 0);
    assert(b >= 0 && flock(b, LOCK_SH | LOCK_NB) == -1 && _close(a) == 0 &&
           flock(b, LOCK_SH | LOCK_NB) == 0);
    assert(_close(b) == 0 && _close(other) == 0 && _unlink(path) == 0 && _unlink("/tmp/lock-other") == 0);
}

/** @brief Whether the store's record @p name holds the bytes of @p text. */
static int fake_has(const char *name, const char *text)
{
    fake_file_t *f = fake_find(name);
    size_t k = strlen(text);

    for (size_t i = 0; f != NULL && i + k <= f->len; i++) {
        if (memcmp(f->data + i, text, k) == 0) return 1;
    }
    return 0;
}

/** @brief The paths of the directories recorded since @p next, joined by
 *  spaces into @p out; the records' count. */
static int changes_since(uint64_t *next, char *out, size_t max, int *complete)
{
    uint64_t dirs[8];
    char path[PATH_MAX];
    int n = tiku_posix_changes(next, dirs, 8, complete);

    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        if (tiku_posix_path_of(dirs[i], path, sizeof path) != 0) snprintf(path, sizeof path, "?");
        snprintf(out + strlen(out), max - strlen(out), "%s%s", i ? " " : "", path);
    }
    return n;
}

/** @brief Each change records the directory whose listing it changes, read
 *  from a place of the reader's own; a lost record makes the answer
 *  partial, and an id gives its directory's path. */
/* The statistics name the file written last while it exists: once it is
 * removed, or another file is renamed over it, they name none. */
static void test_write_stats(void)
{
    uint32_t console, files, calls, before;
    const char *last;
    int fd;

    surface_desktop_write_stats(&console, &files, &before, &last);
    fd = _open("/tmp/stat-a", O_CREAT | O_WRONLY, 0600);
    assert(fd >= 0 && _write(fd, "12", 2) == 2 && _close(fd) == 0);
    surface_desktop_write_stats(&console, &files, &calls, &last);
    assert(calls == before + 1 && !strcmp(last, "stat-a"));
    assert(_unlink("/tmp/stat-a") == 0);
    surface_desktop_write_stats(&console, &files, &calls, &last);
    assert(calls == before + 1 && !strcmp(last, ""));

    fd = _open("/tmp/stat-b", O_CREAT | O_WRONLY, 0600);
    assert(fd >= 0 && _write(fd, "3", 1) == 1 && _close(fd) == 0);
    touch("/tmp/stat-c");
    surface_desktop_write_stats(&console, &files, &calls, &last);
    assert(!strcmp(last, "stat-b"));
    assert(_rename("/tmp/stat-c", "/tmp/stat-b") == 0);
    surface_desktop_write_stats(&console, &files, &calls, &last);
    assert(!strcmp(last, ""));
    assert(_unlink("/tmp/stat-b") == 0);
}

static void test_changes(void)
{
    uint64_t next = UINT64_MAX, other;
    struct stat st;
    char text[256], path[PATH_MAX];
    int complete, fd;

    assert(tiku_posix_changes(&next, NULL, 0, &complete) == 0 && complete && next != UINT64_MAX);
    other = next;
    touch("/tmp/chg-a");
    assert(changes_since(&next, text, sizeof text, &complete) >= 1 && complete &&
           strstr(text, "/tmp") == text && strstr(text, "?") == NULL);
    assert(changes_since(&next, text, sizeof text, &complete) == 0 && complete);
    fd = _open("/tmp/chg-a", O_WRONLY | O_TRUNC, 0);
    assert(fd >= 0 && _write(fd, "1", 1) == 1 && _write(fd, "2", 1) == 1 && _close(fd) == 0);
    assert(changes_since(&next, text, sizeof text, &complete) == 2 && !strcmp(text, "/tmp /tmp"));
    assert(mkdir("/tmp/chg-d", 0755) == 0);
    touch("/tmp/chg-d/f");
    assert(changes_since(&next, text, sizeof text, &complete) == 2 &&
           !strcmp(text, "/tmp /tmp/chg-d"));
    assert(_rename("/tmp/chg-d/f", "/tmp/chg-g") == 0);
    assert(changes_since(&next, text, sizeof text, &complete) == 2 &&
           !strcmp(text, "/tmp/chg-d /tmp"));
    assert(_unlink("/tmp/chg-g") == 0 && chmod("/tmp/chg-d", 0700) == 0 && rmdir("/tmp/chg-d") == 0);
    assert(changes_since(&next, text, sizeof text, &complete) == 3 && !strcmp(text, "/tmp /tmp /tmp"));
    /* A second reader has its own place: everything since it began. */
    assert(changes_since(&other, text, sizeof text, &complete) == 8 && complete);
    /* The root's records name it; an id no node carries has no path. */
    assert(tiku_posix_path_of(1u << 30, path, sizeof path) == -1);
    assert(_stat("/", &st) == 0 && tiku_posix_path_of((uint64_t)st.st_ino, path, sizeof path) == 0 &&
           !strcmp(path, "/"));
    /* A reader more than the ring behind is told its answer is partial. */
    for (int i = 0; i < 70; i++) {
        assert(chmod("/tmp/chg-a", (i & 1) ? 0600 : 0644) == 0);
    }
    assert(tiku_posix_changes(&next, (uint64_t[8]){0}, 8, &complete) == 8 && !complete);
    assert(tiku_posix_changes(&next, (uint64_t[64]){0}, 64, &complete) == 56 && complete);
    assert(_unlink("/tmp/chg-a") == 0);
}

/** @brief Remove every attribute of @p path, as a new tree starts without. */
static void forget_attributes(const char *path)
{
    char names[256];
    ssize_t n = listxattr(path, names, sizeof names);

    assert(n >= 0);
    for (ssize_t at = 0; at < n; at += (ssize_t)strlen(names + at) + 1) {
        assert(removexattr(path, names + at) == 0);
    }
}

/** @brief The start-up folders' attributes dropped and loaded again from the
 *  store, as at the next start. */
static void restart_attributes(void)
{
    forget_attributes("/home");
    forget_attributes("/home/.config/tracker/Desktop");
    assert(surface_desktop_views_load() == 0);
}

/** @brief Extended attributes: kept on any node and moved with it; those of
 *  the folders made at start are the store's views record, written an hour
 *  after the last write and at quit, and loaded into a new tree. */
static void test_attributes(void)
{
    char buf[64], list[64];
    unsigned before;
    int fd;

    fake_reset();
    test_now_us = 1000000u;
    assert(surface_desktop_views_load() == 0);
    fd = _open("/tmp/attr-a", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0 && fsetxattr(fd, "user._trk/pinfo", "p1", 2, 0) == 0 && _close(fd) == 0);
    assert(_rename("/tmp/attr-a", "/tmp/attr-b") == 0);
    assert(getxattr("/tmp/attr-b", "user._trk/pinfo", buf, sizeof buf) == 2 && !memcmp(buf, "p1", 2));
    assert(getxattr("/tmp/attr-b", "user._trk/pinfo", NULL, 0) == 2);
    errno = 0;
    assert(getxattr("/tmp/attr-b", "user._trk/pinfo", buf, 1) == -1 && errno == ERANGE);
    errno = 0;
    assert(getxattr("/tmp/attr-b", "user.none", buf, sizeof buf) == -1 && errno == ENODATA);
    errno = 0;
    assert(setxattr("/tmp/attr-b", "user._trk/pinfo", "p2", 2, XATTR_CREATE) == -1 && errno == EEXIST);
    errno = 0;
    assert(setxattr("/tmp/attr-b", "user.y", "p2", 2, XATTR_REPLACE) == -1 && errno == ENODATA);
    assert(setxattr("/tmp/attr-b", "user.y", "", 0, 0) == 0 && listxattr("/tmp/attr-b", NULL, 0) == 23);
    assert(listxattr("/tmp/attr-b", list, sizeof list) == 23 && !memcmp(list, "user.y\0user._trk/pinfo", 23));
    assert(removexattr("/tmp/attr-b", "user.y") == 0);
    errno = 0;
    assert(removexattr("/tmp/attr-b", "user.y") == -1 && errno == ENODATA);
    errno = 0;
    assert(getxattr("/home/.config/TrackerSettings", "user.x", buf, sizeof buf) == -1 &&
           errno == ENOTSUP);
    errno = 0;
    assert(getxattr("/tmp/none", "user.x", buf, sizeof buf) == -1 && errno == ENOENT);
    assert(fake_find("ts/views") == NULL);

    /* A start-up folder's change is written an hour after the last write;
     * the next waits again, and quitting writes it. */
    assert(setxattr("/home", "user._trk/columns", "c1", 2, 0) == 0 && fake_find("ts/views") == NULL);
    test_now_us += 3600u * 1000000u;
    assert(setxattr("/home/.config/tracker/Desktop", "user._trk/desk_columns", "d1", 2, 0) == 0);
    assert(fake_has("ts/views", "c1") && fake_has("ts/views", "d1"));
    assert(setxattr("/home", "user._trk/columns", "c2", 2, 0) == 0 && !fake_has("ts/views", "c2"));
    assert(surface_desktop_views_save() == 0 && fake_has("ts/views", "c2"));
    before = fake_publishes;
    assert(surface_desktop_views_save() == 0 && fake_publishes == before);

    /* At the next start the start-up folders' attributes load; other
     * files' attributes are not in the record. */
    assert(!fake_has("ts/views", "pinfo"));
    restart_attributes();
    assert(getxattr("/home", "user._trk/columns", buf, sizeof buf) == 2 && !memcmp(buf, "c2", 2));
    assert(getxattr("/home/.config/tracker/Desktop", "user._trk/desk_columns", buf, sizeof buf) == 2);
    assert(removexattr("/home", "user._trk/columns") == 0 && surface_desktop_views_save() == 0);
    assert(!fake_has("ts/views", "c2") && fake_has("ts/views", "d1"));

    /* A record cut short loads its whole entries; another file loads none. */
    {
        fake_file_t *f = fake_find("ts/views");

        assert(f != NULL && f->len > 6);
        f->len -= 1;
        restart_attributes();
        errno = 0;
        assert(getxattr("/home/.config/tracker/Desktop", "user._trk/desk_columns", buf,
                        sizeof buf) == -1 && errno == ENODATA);
        f->len += 1;
        restart_attributes();
        assert(getxattr("/home/.config/tracker/Desktop", "user._trk/desk_columns", buf,
                        sizeof buf) == 2);
        memcpy(f->data, "TSV0", 4);
        restart_attributes();
        assert(listxattr("/home/.config/tracker/Desktop", NULL, 0) == 0);
    }
}

static void test_session_settings(void)
{
    const char *path = "/home/.config/TrackerSettings";
    const char *dir = "/home/.config";
    char buf[64];

    assert(guarded_save(path, dir, "DarkMode 1\n") == 0);
    assert(slurp(path, buf, sizeof buf) == 11 && !memcmp(buf, "DarkMode 1\n", 11));
    assert(guarded_save(path, dir, "DarkMode 0\n") == 0);
    assert(slurp(path, buf, sizeof buf) == 11 && !memcmp(buf, "DarkMode 0\n", 11));
    assert(fake_publishes == 0 && fake_renames == 0 && fake_dir_syncs == 0);
    puts("posix layer: appearance changes use the session when the board store is held");
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(int argc, char **argv)
{
    DIR *d;

    store_held = argc == 2 && strcmp(argv[1], "--store-held") == 0;
    assert(surface_desktop_files() == 0);
    if (store_held) {
        test_session_settings();
        return 0;
    }
    {
        const char *paths[] = { "/dev/random", "/dev/urandom" };
        struct stat st;
        unsigned char byte;

        for (size_t i = 0; i < 2; i++) {
            assert(_stat(paths[i], &st) == 0 && S_ISCHR(st.st_mode));
            int fd = _open(paths[i], O_RDONLY, 0);
            assert(fd >= 0 && entropy_open);
            assert(_fstat(fd, &st) == 0 && S_ISCHR(st.st_mode));
            assert(_read(fd, &byte, 1) == 1 && byte == 0xa5);
            assert(_lseek(fd, 0, SEEK_SET) == -1 && errno == ESPIPE);
            assert(_close(fd) == 0 && !entropy_open);
            assert(_open(paths[i], O_WRONLY, 0) == -1 && errno == EACCES);
        }
    }

    /* Without a card, Desktop and Documents say so and take nothing new:
     * no file, folder or rename, and their files take no writer. */
    {
        struct stat st;

        assert(_stat("/home/Desktop/No SD card - nothing is saved here.txt", &st) == 0);
        assert(S_ISREG(st.st_mode) && (st.st_mode & 0222) == 0 && st.st_size > 0);
        assert(_stat("/home/Documents/No SD card - nothing is saved here.txt", &st) == 0);
        assert((st.st_mode & 0222) == 0);
        assert(_open("/home/Documents/new.txt", O_WRONLY | O_CREAT, 0644) == -1 && errno == EROFS);
        assert(_stat("/home/Documents/new.txt", &st) == -1 && errno == ENOENT);
        assert(_open("/home/Documents/Welcome.txt", O_WRONLY, 0) == -1 && errno == EROFS);
        assert(mkdir("/home/Desktop/folder", 0755) == -1 && errno == EROFS);
        assert(_unlink("/home/Documents/Welcome.txt") == -1 && errno == EROFS);
        assert(_rename("/home/Documents/Welcome.txt", "/tmp/Welcome.txt") == -1 && errno == EROFS);
        touch("/tmp/moved-in");
        assert(_rename("/tmp/moved-in", "/home/Desktop/moved-in") == -1 && errno == EROFS);
        assert(rmdir("/home/Desktop") == -1 && errno == EROFS);
        assert(_unlink("/tmp/moved-in") == 0);
    }

    /* A descriptor's writes count as a change at its first write and at
     * its close, not at each write. */
    {
        uint64_t before, after;
        int fd = _open("/tmp/counted", O_WRONLY | O_CREAT, 0644);

        assert(fd >= 0 && tiku_posix_mutations(&before) == 0);
        assert(_write(fd, "a", 1) == 1 && tiku_posix_mutations(&after) == 0);
        assert(after == before + 1u);
        assert(_write(fd, "b", 1) == 1 && _write(fd, "c", 1) == 1);
        assert(tiku_posix_mutations(&before) == 0 && before == after);
        assert(_close(fd) == 0 && tiku_posix_mutations(&after) == 0);
        assert(after == before + 1u);
        fd = _open("/tmp/counted", O_RDONLY, 0);
        assert(fd >= 0 && _close(fd) == 0 && tiku_posix_mutations(&before) == 0);
        assert(before == after);
    }

    /* A directory removed while a stream holds it: the stream gives the
     * dots and its end, and the last close frees it (#7). */
    assert(mkdir("/tmp/d", 0755) == 0);
    d = opendir("/tmp/d");
    assert(d != NULL && rmdir("/tmp/d") == 0 && opendir("/tmp/d") == NULL);
    assert(!strcmp(next(d), ".") && !strcmp(next(d), "..") && !strcmp(next(d), ""));
    rewinddir(d);
    assert(!strcmp(next(d), ".") && !strcmp(next(d), "..") && !strcmp(next(d), ""));
    assert(closedir(d) == 0);

    /* The same for an empty directory a rename replaces: without the free
     * on the last close the sanitizer reports a leak at exit. */
    assert(mkdir("/tmp/a", 0755) == 0 && mkdir("/tmp/b", 0755) == 0);
    d = opendir("/tmp/b");
    assert(d != NULL && _rename("/tmp/a", "/tmp/b") == 0);
    assert(!strcmp(next(d), ".") && !strcmp(next(d), "..") && !strcmp(next(d), ""));
    assert(closedir(d) == 0);

    /* Entries removed after the stream reached them are skipped, not
     * read (#8).  Newer entries come first: y, then x. */
    assert(mkdir("/tmp/e", 0755) == 0);
    touch("/tmp/e/x");
    touch("/tmp/e/y");
    d = opendir("/tmp/e");
    assert(!strcmp(next(d), ".") && !strcmp(next(d), ".."));
    assert(_unlink("/tmp/e/y") == 0);
    assert(!strcmp(next(d), "x") && !strcmp(next(d), ""));
    rewinddir(d);
    assert(!strcmp(next(d), ".") && !strcmp(next(d), ".."));
    assert(_unlink("/tmp/e/x") == 0 && !strcmp(next(d), ""));
    assert(closedir(d) == 0);

    /* An entry moved out to another directory, and one replaced by a
     * rename, leave the stream on the entry after them. */
    assert(mkdir("/tmp/f", 0755) == 0);
    touch("/tmp/f/p");
    touch("/tmp/f/q");
    touch("/tmp/f/r");
    d = opendir("/tmp/f");
    assert(!strcmp(next(d), ".") && !strcmp(next(d), ".."));
    assert(_rename("/tmp/f/r", "/tmp/r") == 0);
    assert(!strcmp(next(d), "q"));
    assert(_rename("/tmp/r", "/tmp/f/p") == 0);
    assert(!strcmp(next(d), ""));
    assert(closedir(d) == 0);

    /* A file's times: none while the clock was never set, the clock's time
     * once it is, carried over a restart or not. */
    {
        struct stat st;
        time_t now = time(NULL);

        clock_state = SURFACE_CLOCK_UNSET;
        touch("/tmp/undated");
        assert(_stat("/tmp/undated", &st) == 0 && st.st_mtime == 0);
        clock_state = SURFACE_CLOCK_RESUMED;
        touch("/tmp/resumed");
        assert(_stat("/tmp/resumed", &st) == 0 && st.st_mtime >= now && st.st_mtime <= now + 5);
        clock_state = SURFACE_CLOCK_SET;
        touch("/tmp/dated");
        assert(_stat("/tmp/dated", &st) == 0 && st.st_mtime >= now && st.st_mtime <= now + 5);
    }

    /* The kernel's namespace is Tracker's device (desktop/board.c), not a
     * folder of this tree: /Board is not here and reaches no library call. */
    {
        struct stat st;
        DIR *bd;
        struct dirent *be;
        int calls = library_calls, listed = 0;

        errno = 0;
        assert(_open("/Board/sys/uptime", O_RDONLY, 0) == -1 && errno == ENOENT);
        errno = 0;
        assert(_stat("/Board", &st) == -1 && errno == ENOENT);
        assert(opendir("/Board") == NULL);
        bd = opendir("/");
        while (bd != NULL && (be = readdir(bd)) != NULL) {
            if (strcmp(be->d_name, "Board") == 0) listed = 1;
        }
        assert(bd != NULL && closedir(bd) == 0 && !listed && library_calls == calls);
    }

    /* sysconf() reports online and configured cores from /sys/cpu/ nodes. */
    sys_cpu_online_text = NULL;
    sys_cpu_cores_text = NULL;
    assert(sysconf(_SC_NPROCESSORS_ONLN) == 1);
    assert(sysconf(_SC_NPROCESSORS_CONF) == 1);
    sys_cpu_cores_text = "2\n";
    sys_cpu_online_text = "2\n";
    assert(sysconf(_SC_NPROCESSORS_CONF) == 2 && !cpu_cores_open);
    assert(sysconf(_SC_NPROCESSORS_ONLN) == 2 && !cpu_online_open);
    sys_cpu_online_text = "1\n";
    assert(sysconf(_SC_NPROCESSORS_ONLN) == 1 && !cpu_online_open);
    sys_cpu_online_text = "0\n";
    assert(sysconf(_SC_NPROCESSORS_ONLN) == 1 && !cpu_online_open);
    sys_cpu_online_text = NULL;
    sys_cpu_cores_text = NULL;

    test_settings_store();
    test_pdf_records();
    test_music_records();
    test_flock();
    test_attributes();
    test_write_stats();
    test_changes();
    puts("posix layer: without a card the home's folders say so and take nothing new; directory streams outlive the "
         "entries they reach; files have no date while the clock is unset; "
         "the kernel's namespace is not in the tree; the settings files are the store's; "
         "the start-up folders' attributes are kept in the store; changes name their "
         "directories");
    return 0;
}
