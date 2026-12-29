/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_posix_card_fat.c - Read-only card tests of the desktop's file layer
 *
 * Lists and reads a FAT32 card at /Card, tries every change on it, and
 * takes it out and puts another in while files are open.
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "bridge.h"
#include "tiku_posix.h"
#include "tikuos/card_fat_fixture.h"

/*---------------------------------------------------------------------------*/
/* EXTERNAL DECLARATIONS                                                     */
/*---------------------------------------------------------------------------*/

int _open(const char *path, int flags, int mode);
int _close(int fd);
int _unlink(const char *path);
int _rename(const char *old, const char *new);
ssize_t _read(int fd, void *buf, size_t n);
ssize_t _write(int fd, const void *buf, size_t n);
off_t _lseek(int fd, off_t offset, int whence);
int _stat(const char *path, struct stat *st);
int surface_desktop_files(void);

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

surface_desktop_bridge_t surface_desktop_bridge;
char **environ;
static uint64_t now = 1000000u;

void surface_desktop_card(surface_media_io_t *io) { card_fat_request(io); }
unsigned surface_desktop_card_foreign(void) { return card_fat_changes(); }
void surface_desktop_log(const void *bytes, size_t length) { (void)bytes; (void)length; }
uint64_t surface_desktop_now_us(void) { return now; }
void surface_os_desktop_exit(void) {}
void surface_os_desktop_kick(void) {}
void surface_os_desktop_lock(void) {}
void surface_os_desktop_unlock(void) {}
void surface_os_desktop_heap_use(size_t *used, size_t *total, uint32_t *refused, size_t *largest)
{
    if (used != NULL) *used = 1u << 20;
    if (total != NULL) *total = 4u << 20;
    if (refused != NULL) *refused = 0;
    if (largest != NULL) *largest = 0;
}
void surface_os_desktop_wait(int (*ready)(void *), void *context, uint64_t timeout_us)
{ (void)ready; (void)context; (void)timeout_us; }
int surface_os_clock_state(void) { return SURFACE_CLOCK_UNSET; }

#include "fake_store.h"
int tiku_posix_open(const char *path, int flags)
{ if (fake_path(path)) return fake_open(path, flags); errno = ENOENT; return -1; }
ssize_t tiku_posix_read(int fd, void *buf, size_t n)
{ if (fake_fd(fd)) return fake_read(fd, buf, n); errno = EBADF; return -1; }
off_t tiku_posix_lseek(int fd, off_t offset, int whence)
{ if (fake_fd(fd)) return fake_lseek(fd, offset, whence); errno = EBADF; return -1; }
int tiku_posix_close(int fd) { if (fake_fd(fd)) return fake_close(fd); errno = EBADF; return -1; }
int tiku_posix_fcntl(int fd, int cmd) { (void)fd; (void)cmd; return O_RDONLY; }
int tiku_posix_fstat(int fd, struct stat *st)
{ if (fake_fd(fd)) return fake_fstat(fd, st); errno = EBADF; return -1; }
int tiku_posix_stat(const char *path, struct stat *st)
{ if (fake_path(path)) return fake_stat(path, st); errno = ENOENT; return -1; }
int tiku_posix_is_open(int fd) { return fake_slot(fd) != NULL; }
ssize_t tiku_posix_write(int fd, const void *buf, size_t n) { return fake_write(fd, buf, n); }
int tiku_posix_fsync(int fd) { return fake_fsync(fd); }
int tiku_posix_rename(const char *from, const char *to)
{ if (!fake_path(from) || !fake_path(to)) { errno = EXDEV; return -1; } return fake_rename(from, to); }
int tiku_posix_unlink(const char *path) { return fake_path(path) ? fake_unlink(path) : (errno = EROFS, -1); }
DIR *tiku_posix_opendir(const char *path) { (void)path; errno = ENOENT; return NULL; }
struct dirent *tiku_posix_readdir(DIR *dir) { (void)dir; return NULL; }
void tiku_posix_rewinddir(DIR *dir) { (void)dir; }
int tiku_posix_closedir(DIR *dir) { (void)dir; errno = EBADF; return -1; }
int tiku_posix_is_dir_stream(const DIR *dir) { (void)dir; return 0; }
uint8_t tiku_posix_authority_set(uint8_t cap) { (void)cap; return 0; }

#define FILM "/Card/Videos/A film in pieces.mp4"
#define FILM_BYTES (100u * 1024u)
static unsigned char bytes[FILM_BYTES + 1u];

/** @brief The bytes @p path reads back through the layer, or -1. */
static ssize_t slurp(const char *path)
{
    int fd = _open(path, O_RDONLY, 0);
    ssize_t n, got = 0;

    if (fd < 0) return -1;
    while ((size_t)got < sizeof bytes && (n = _read(fd, bytes + got, sizeof bytes - (size_t)got)) > 0) got += n;
    assert(_close(fd) == 0);
    return got;
}

static int film_is(int which)
{
    if (slurp(FILM) != (ssize_t)FILM_BYTES) return 0;
    for (size_t i = 0; i < FILM_BYTES; i++)
        if (bytes[i] != (unsigned char)(i * 7u + (unsigned)which)) return 0;
    return 1;
}

static int by_text(const void *a, const void *b) { return strcmp(a, b); }

/** @brief The names in directory @p path, sorted, as one string. */
static const char *names(const char *path)
{
    static char name[8][64], out[512];
    DIR *d = opendir(path);
    struct dirent *e;
    size_t count = 0;

    out[0] = '\0';
    assert(d != NULL);
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        assert(count < 8u);
        snprintf(name[count++], sizeof name[0], "%s", e->d_name);
    }
    assert(closedir(d) == 0);
    qsort(name, count, sizeof name[0], by_text);
    for (size_t i = 0; i < count; i++) strcat(strcat(out, name[i]), "|");
    return out;
}

/** @brief Whether a call that returned @p result was refused as read-only. */
static int refused(int result)
{
    int why = errno;

    errno = 0;
    return result == -1 && why == EROFS;
}

/*---------------------------------------------------------------------------*/
/* THE TESTS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief The slot without a card: /Card is there, empty and read-only, and
 *  the home is the tree's own. */
static void test_empty(void)
{
    struct statvfs sv;
    struct stat st;
    int fd;

    assert(!strcmp(names("/Card"), ""));
    assert(statvfs("/Card", &sv) == 0 && sv.f_blocks == 0 && sv.f_bavail == 0 && (sv.f_flag & ST_RDONLY));
    assert(slurp("/proc/self/mounts") > 0 && strstr((char *)bytes, "card /Card vfat ro 0 0\n"));
    assert(refused(_open("/Card/new", O_WRONLY | O_CREAT, 0644)) && refused(mkdir("/Card/new", 0755)));
    assert(_stat("/home/Desktop/Nothing is saved here.txt", &st) == 0);
    assert(_stat("/home/Documents/Nothing is saved here.txt", &st) == 0);
    assert(_stat("/home/Desktop/No SD card - nothing is saved here.txt", &st) == -1);
    assert(mkdir("/home/Videos", 0755) == 0);
    assert((fd = _open("/home/Videos/.places", O_WRONLY | O_CREAT, 0644)) >= 0);
    assert(_write(fd, "1 x\n", 4) == 4 && _close(fd) == 0 && slurp("/home/Videos/.places") == 4);
}

static void test_reading(void)
{
    struct statvfs sv;
    struct stat st;
    int fd;

    card_fat_insert(0);
    assert(!strcmp(names("/Card"), "Read me first.txt|Videos|home|"));
    assert(!strcmp(names("/Card/Videos"), "A film in pieces.mp4|empty.avi|"));
    assert(!strcmp(names("/Card/home"), "note.txt|") && slurp("/Card/home/note.txt") == 12);
    assert(_stat("/home/note.txt", &st) == -1);
    assert(slurp("/Card/Read me first.txt") == 6 && !memcmp(bytes, "a card", 6));
    assert(slurp("/Card/Videos/empty.avi") == 0 && film_is(0));
    card_fat_busy(2);           /* the radio has the controller every other time */
    assert(film_is(0));
    card_fat_busy(0);
    assert(_stat(FILM, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == FILM_BYTES);
    assert(_stat("/Card/Videos/missing", &st) == -1 && errno == ENOENT);
    fd = _open(FILM, O_RDONLY, 0);
    assert(fd >= 0 && _lseek(fd, 70001, SEEK_SET) == 70001 && _read(fd, bytes, 1) == 1);
    assert(bytes[0] == (unsigned char)(70001u * 7u));
    assert(_lseek(fd, 3, SEEK_SET) == 3 && _read(fd, bytes, 1) == 1 && bytes[0] == 21);
    assert(_close(fd) == 0);
    assert(statvfs("/Card/Videos", &sv) == 0 && sv.f_blocks == 66000u / 8u && sv.f_bavail < sv.f_blocks);
}

static void test_refusals(void)
{
    struct stat st;

    assert(refused(_open("/Card/new", O_WRONLY | O_CREAT, 0644)));
    assert(refused(_open("/Card/Videos/new", O_WRONLY | O_CREAT, 0644)));
    assert(refused(_open(FILM, O_WRONLY, 0)) && refused(_open(FILM, O_RDWR, 0)));
    assert(refused(_open(FILM, O_WRONLY | O_TRUNC, 0)));
    assert(refused(mkdir("/Card/Videos/new", 0755)) && refused(rmdir("/Card/Videos")));
    assert(refused(_unlink(FILM)) && refused(_unlink("/Card/Read me first.txt")));
    assert(refused(_rename(FILM, "/Card/Videos/b.mp4")) && refused(_rename(FILM, "/home/b.mp4")));
    assert(refused(_rename("/home/Videos/.places", "/Card/Videos/places")));
    assert(refused(_rename("/Card/Videos", "/Card/Films")) && refused(_rename("/Card/Videos", "/home/Films")));
    assert(_stat("/Card/new", &st) == -1 && _stat("/Card/Videos/new", &st) == -1);
    assert(slurp("/home/Videos/.places") == 4 && film_is(0));
}

/** @brief The card taken out while a file is open, and another put in. */
static void test_swap(void)
{
    struct statvfs sv;
    struct stat st;
    int fd = _open(FILM, O_RDONLY, 0);

    assert(fd >= 0 && _read(fd, bytes, 100) == 100);
    assert(statvfs("/Card", &sv) == 0 && sv.f_blocks != 0);
    card_fat_remove();
    assert(statvfs("/Card", &sv) == 0 && sv.f_blocks == 0);
    assert(!strcmp(names("/Card"), "") && _stat(FILM, &st) == -1);
    assert(_lseek(fd, 60000, SEEK_SET) == 60000 && _read(fd, bytes, 100) == -1);
    card_fat_insert(1);
    assert(!strcmp(names("/Card"), "Other.txt|Videos|"));
    assert(film_is(1) && _stat("/Card/Read me first.txt", &st) == -1);
    /* An open file is found again by its name, on the card that is in now. */
    assert(_lseek(fd, 0, SEEK_SET) == 0 && _read(fd, bytes, 100) == 100 && bytes[1] == 8);
    assert(_close(fd) == 0);
    assert(refused(_open("/Card/Videos/new", O_WRONLY | O_CREAT, 0644)));
    card_fat_remove();
    card_fat_insert(0);
    assert(!strcmp(names("/Card"), "Read me first.txt|Videos|home|") && film_is(0));
}

int main(void)
{
    fake_reset();
    assert(!fake_holds("/data/ts/settings", ""));
    surface_desktop_bridge.card_mounted = surface_desktop_bridge.card_readonly = 1;
    card_fat_start();
    assert(surface_desktop_files() == 0);
    test_empty();
    test_reading();
    test_refusals();
    test_swap();
    card_fat_bridge_test();
    puts("test_posix_card_fat: a read-only card listed, read, refused and swapped");
    return 0;
}
