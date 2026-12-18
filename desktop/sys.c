/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * sys.c - System information
 *
 * Answers desktop support kit queries with system information supplied by
 * TikuOS.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_sys.h"
#include "bridge.h"
#include "bridge_os.h"
#include "tiku_posix.h"
#if defined(TIKU_BOARD_EK_RA8P1)
#include <arch/ra8p1/tiku_xflash_arch.h>
#endif
#include <fcntl.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* FUNCTIONS                                                                 */
/*---------------------------------------------------------------------------*/

/** @brief The first line of kernel node @p path, without its newline, in
 *  @p out.  @return its length, or -1 */
static int node_line(const char *path, char *out, size_t max)
{
    int fd = tiku_posix_open(path, O_RDONLY);
    ssize_t n;

    if (fd < 0) return -1;
    n = tiku_posix_read(fd, out, max - 1u);
    (void)tiku_posix_close(fd);
    if (n <= 0) return -1;
    out[n] = '\0';
    out[strcspn(out, "\r\n")] = '\0';
    return (int)strlen(out);
}

/** @brief The running kernel release shown in the desktop About window. */
void surface_about_system_release(char *out, size_t size)
{
    char version[48], text[16];
    unsigned long cores = 1, online = 1;

    if (!out || !size) return;
    out[0] = '\0';
    if (node_line("/sys/version", version, sizeof version) <= 0) return;
    if (node_line("/sys/cpu/cores", text, sizeof text) > 0) cores = strtoul(text, NULL, 10);
    if (cores > 1UL) {
        if (node_line("/sys/cpu/online", text, sizeof text) > 0) {
            online = strtoul(text, NULL, 10);
        }
        if (online < 1UL) online = 1UL;
        if (online > cores) online = cores;
        snprintf(out, size, "TikuOS %s (%lu/%lu cores active)", version, online, cores);
    } else {
        snprintf(out, size, "TikuOS %s", version);
    }
}

/* The kernel's part name and its CPU rate in force, which `freq` changes
 * while the desktop runs. */
int tiku_sys_processor(char *name, size_t max, unsigned long *hz)
{
    char rate[24];

    *hz = node_line("/sys/cpu/freq", rate, sizeof rate) > 0 ? strtoul(rate, NULL, 10) : 0UL;
    if (max == 0u || node_line("/sys/device/mcu", name, max) <= 0) {
        if (max != 0u) name[0] = '\0';
        return -1;
    }
    return 0;
}

void tiku_sys_frame_name(const char *raw, char *out, size_t max)
{
    if (out == NULL || max == 0u) return;
    snprintf(out, max, "%s", raw != NULL ? raw : "");
}

/* The detected PSRAM and the bytes available in its kernel tier and desktop
 * heap. A runtime without a PSRAM extent reports its allocator's limits. */
void tiku_sys_memory(long *total_kb, long *avail_kb)
{
    surface_desktop_memory_t memory;
    size_t total = 0, live = surface_os_desktop_heap_live();

    surface_os_desktop_heap_use(NULL, &total, NULL, NULL);
    size_t available = total > live ? total - live : 0u;
    surface_desktop_memory(&memory);
    if (memory.psram) {
        total = memory.psram;
        available += memory.spare;
    }
    if (total_kb != NULL) *total_kb = (long)(total / 1024u);
    if (avail_kb != NULL) *avail_kb = (long)(available / 1024u);
}

/** @brief Kernel node @p path whole in @p out.  @return its length, or 0 */
static size_t node_text(const char *path, char *out, size_t max)
{
    int fd = tiku_posix_open(path, O_RDONLY);
    size_t at = 0;
    ssize_t n;

    if (fd < 0) return 0;
    while (at + 1u < max && (n = tiku_posix_read(fd, out + at, max - 1u - at)) > 0) at += (size_t)n;
    (void)tiku_posix_close(fd);
    out[at] = '\0';
    return at;
}

/** @brief Append one complete tagged line when it fits. */
static void tagged_line(char *out, size_t max, size_t *at, const char *tag,
                        const char *text, size_t len)
{
    if (len == 0u) return;
    int n = snprintf(out + *at, max - *at, "%s\t%.*s\n", tag, (int)len, text);

    if (n > 0 && (size_t)n < max - *at) *at += (size_t)n;
    else out[*at] = '\0';
}

/** @brief Append each line of @p text after @p tag and a tab. */
static void tagged(char *out, size_t max, size_t *at, const char *tag, const char *text)
{
    while (*text != '\0') {
        size_t len = strcspn(text, "\n");

        tagged_line(out, max, at, tag, text, len);
        text += len + (text[len] == '\n');
    }
}

#if defined(TIKU_BOARD_EK_RA8P1)
/** @brief Split the kernel's combined MRAM and NOR map by backing memory. */
static void tagged_ra8p1_nor(char *out, size_t max, size_t *at, const char *text)
{
    unsigned long freeb = 0, unmounted = 0;
    unsigned long mram_total = 0, mram_assigned = 0;
    char nor[80], mram_free[40];

    tagged(out, max, at, "nvm", "kind\tMRAM\n");
    while (*text != '\0') {
        size_t len = strcspn(text, "\n");
        int data = strncmp(text, "tier\t", 5) == 0 ||
                   strncmp(text, "store\t", 6) == 0;

        if (data) {
            char *end;
            unsigned long size = strtoul(strchr(text, '\t') + 1, &end, 10);

            if (*end == '\t') {
                unsigned long used = strtoul(end + 1, &end, 10);
                unsigned long available = size > used ? size - used : 0UL;

                if (end == text + len && available <= TIKU_RA8P1_XFLASH_BYTES - freeb)
                    freeb += available;
            } else if (strncmp(text, "store\t", 6) == 0 && end == text + len &&
                       size <= TIKU_RA8P1_XFLASH_BYTES - unmounted) {
                unmounted += size;
            }
        } else if (strncmp(text, "kind\t", 5) != 0) {
            const char *tab = strchr(text, '\t');

            if (tab != NULL && (size_t)(tab - text) < len) {
                unsigned long val = strtoul(tab + 1, NULL, 10);

                if (strncmp(text, "total\t", 6) == 0) {
                    mram_total = val;
                } else if (val <= mram_total - mram_assigned) {
                    mram_assigned += val;
                }
            }
            tagged_line(out, max, at, "nvm", text, len);
        }
        text += len + (text[len] == '\n');
    }
    if (mram_total > mram_assigned) {
        snprintf(mram_free, sizeof mram_free, "free\t%lu\n",
                 mram_total - mram_assigned);
        tagged(out, max, at, "nvm", mram_free);
    }
    if (unmounted > 0UL) {
        snprintf(nor, sizeof nor, "NOR\t%lu\t%lu\t%lu",
                 freeb, TIKU_RA8P1_XFLASH_BYTES, unmounted);
    } else {
        snprintf(nor, sizeof nor, "NOR\t%lu\t%lu",
                 freeb, TIKU_RA8P1_XFLASH_BYTES);
    }
    tagged(out, max, at, "mem", nor);
}
#endif

/* The kernel SRAM and flash maps, with the PSRAM reservations in address order. */
int tiku_sys_memory_map(char *out, size_t max)
{
    char text[768];
    size_t at = 0;
    surface_desktop_memory_t m;

    if (max == 0u) return 0;
    out[0] = '\0';
    if (node_text("/sys/mem/sram_map", text, sizeof text) > 0) tagged(out, max, &at, "sram", text);
    surface_desktop_memory(&m);
    if (m.psram > 0u) {
        size_t live = surface_os_desktop_heap_live(), spare = m.spare;
        size_t above = m.below <= m.psram && m.tier <= m.psram - m.below
            ? m.psram - m.below - m.tier : 0;
        size_t store = m.top_store <= above ? m.top_store : 0;
        char psram[512];

        snprintf(psram, sizeof psram,
                 "total\t%lu\n%s\t%lu\nfree\t%lu\ndrivers\t%lu\n"
                 "stack\t%lu\t%lu\njobs\t%lu\t%lu\nsettings\t%lu\nheap\t%lu\t%lu\n"
                 "frames\t%lu\n%s\t%lu\n",
                 (unsigned long)m.psram, store ? "unassigned" : "shadow", (unsigned long)m.below, (unsigned long)spare,
                 (unsigned long)(m.tier > spare + m.span ? m.tier - spare - m.span : 0u),
                 (unsigned long)m.stack, (unsigned long)(m.stack - m.stack_used),
                 (unsigned long)m.jobs, (unsigned long)(m.jobs - m.jobs_used),
                 (unsigned long)m.stages, (unsigned long)m.heap, (unsigned long)live,
                 (unsigned long)m.frames,
                 store ? "Image space" : "static", (unsigned long)(above - store));
#if defined(TIKU_BOARD_EK_RA8P1)
        tagged(out, max, &at, "psram", "kind\tSDRAM\n");
#endif
        tagged(out, max, &at, "psram", psram);
        if (store) {
            snprintf(psram, sizeof psram, "store\t%lu\n", (unsigned long)store);
            tagged(out, max, &at, "psram", psram);
        }
    }
    if (node_text("/sys/mem/nvm_map", text, sizeof text) > 0) {
#if defined(TIKU_BOARD_EK_RA8P1)
        if (strncmp(text, "kind\tNOR\n", 9) == 0) {
            tagged_ra8p1_nor(out, max, &at, text);
            return (int)at;
        }
#endif
        tagged(out, max, &at, "nvm", text);
    }
    return (int)at;
}

void *tiku_sys_locale_utf8(void)
{
    return newlocale(LC_CTYPE_MASK | LC_COLLATE_MASK, "C.UTF-8", (locale_t)0);
}

void *tiku_sys_locale_use(void *locale)
{
    return uselocale((locale_t)locale);
}

void tiku_sys_locale_free(void *locale)
{
    if (locale) freelocale((locale_t)locale);
}
