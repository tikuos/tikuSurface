/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_diagnostics.c - Diagnostic command tests
 *
 * Sends control requests through the product diagnostics interface and checks
 * the responses.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "runtime.h"
#include "boot.h"
#include "app_exports.h"
#include "fixture_source.h"
#include <kernel/vfs/tiku_vfs.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static _Alignas(64) unsigned char region[SURFACE_RUNTIME_BYTES];

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static int reserved, owner = 1, available = 1;
static uint64_t now;
int surface_host_allocating;

/* The image's SDK fingerprint and the SHA-256 of its assets, as the build
 * would leave them. */
const surface_app_exports_t tiku_surface_app_exports = {.fingerprint = {
    0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe,
    0x0f, 0x1e, 0x2d, 0x3c, 0x4b, 0x5a, 0x69, 0x78, 0x87, 0x96, 0xa5, 0xb4, 0xc3, 0xd2, 0xe1, 0xf0}};
const uint8_t __payload_digest[32] = {
    0xf0, 0xe1, 0xd2, 0xc3, 0xb4, 0xa5, 0x96, 0x87, 0x78, 0x69, 0x5a, 0x4b, 0x3c, 0x2d, 0x1e, 0x0f,
    0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01};

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

void *surface_os_reserve(size_t bytes)
{ assert(!reserved && bytes == sizeof region); reserved = 1; return region; }
int surface_os_release(void *base)
{ assert(reserved && base == region); reserved = 0; return 1; }
uint64_t surface_os_time(void)
{ now += 100; return now; }
int surface_os_in_owner(void)
{ return owner; }
int surface_os_free_bytes(uint32_t *bytes)
{ *bytes = 16000000u - (reserved ? sizeof region : 0); return available; }
int tiku_application_start(void)
{ return surface_runtime_start(); }
void tiku_application_stop(void)
{ surface_runtime_stop(); }

/* The fixture package: tsb-fixtures, with a map that names one URL. */
static int fixture_held;

void surface_app_http_drop(void) {}

int surface_package_hold(const char *id)
{
    if (!id) {
        fixture_held = 0;
        return 0;
    }
    if (fixture_held || strcmp(id, "tsb-fixtures")) return -6;
    fixture_held = 1;
    return 0;
}

int surface_package_range(const char *name, size_t offset, void *out, size_t capacity,
                          size_t *copied, size_t *total)
{
    static const char map[] = "https://api.example/index.json\tindex.json\tapplication/json\n";

    if (!fixture_held || strcmp(name, SURFACE_FIXTURE_MAP)) return -6;
    *total = sizeof map - 1u;
    *copied = offset < *total ? *total - offset : 0u;
    if (*copied > capacity) *copied = capacity;
    if (*copied) memcpy(out, map + offset, *copied);
    return 0;
}

/** @brief Submit a bounded text command through capability enforcement and dispatch. */
static int command(const char *text)
{ return tiku_vfs_write("/surface/control", text, strlen(text)); }
/** @brief Read status without modifying runtime progress. */
static void snapshot(char *text, size_t capacity)
{ assert(tiku_vfs_read("/surface/status", text, capacity) > 0); }
/** @brief /surface/build reads without a capability: the record the build
 *         made, then the fingerprint and the digest in hex. */
static void build_record(void)
{
    char text[256], want[256];
    int at = snprintf(want, sizeof want, "%s sdk_abi=", SURFACE_BUILD_RECORD);

    for (unsigned i = 0; i < 32u; ++i)
        at += snprintf(want + at, sizeof want - (size_t)at, "%02x", tiku_surface_app_exports.fingerprint[i]);
    at += snprintf(want + at, sizeof want - (size_t)at, " assets=");
    for (unsigned i = 0; i < 32u; ++i)
        at += snprintf(want + at, sizeof want - (size_t)at, "%02x", __payload_digest[i]);
    snprintf(want + at, sizeof want - (size_t)at, "\n");
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
    assert(tiku_vfs_read("/surface/build", text, sizeof text) == (int)strlen(want));
    assert(!strcmp(text, want));
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_SYS);
}

/** @brief fixture= reaches the fixture source under the control's checks, with
 *         a package ID of 63 bytes, and /surface/fixture reads its record
 *         without a capability. */
static void fixture_control(void)
{
    static const char off[] = "schema=1 state=off package=none served=0 refused=0 released=0\n";
    char text[160];

    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
    assert(command("fixture=arm:tsb-fixtures") == TIKU_VFS_EPERM && !fixture_held);
    assert(tiku_vfs_read("/surface/fixture", text, sizeof text) == (int)strlen(off) && !strcmp(text, off));
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_SYS);
    owner = 0;
    assert(command("fixture=arm:tsb-fixtures") == TIKU_VFS_EACCES && !fixture_held);
    owner = 1;
    assert(command("fixture=") == TIKU_VFS_EINVAL && command("fixture=arm:") == TIKU_VFS_EINVAL);
    assert(command("fixture=arm:absent") == TIKU_VFS_EIO && !fixture_held);
    snprintf(text, sizeof text, "fixture=arm:%063d", 0);
    assert(command(text) == TIKU_VFS_EIO && !fixture_held);
    snprintf(text, sizeof text, "fixture=arm:%064d", 0);
    assert(command(text) == TIKU_VFS_EINVAL && !fixture_held);
    assert(command("fixture=arm:tsb-fixtures") == TIKU_VFS_OK && fixture_held);
    assert(command("fixture=release:radar") == TIKU_VFS_OK);
    assert(tiku_vfs_read("/surface/fixture", text, sizeof text) > 0);
    assert(!strcmp(text, "schema=1 state=armed package=tsb-fixtures served=0 refused=0 released=1\n"));
    assert(command("fixture=off") == TIKU_VFS_OK && !fixture_held);
    assert(tiku_vfs_read("/surface/fixture", text, sizeof text) > 0 && !strcmp(text, off));
}

/** @brief Reject malformed, restricted and wrong-owner operations without side effects. */
static void refusals(void)
{
    char before[512], after[512];
    snapshot(before, sizeof before);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
    assert(command("start") == TIKU_VFS_EPERM);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_SYS);
    owner = 0;
    assert(command("start") == TIKU_VFS_EACCES);
    assert(tiku_vfs_read("/surface/status", after, sizeof after) == TIKU_VFS_EACCES);
    owner = 1;
    const char *invalid[] = {"", "start ", "stop\n", "launch=", "launch=4", "launch=-1",
        "launch=0x1", "launch=4294967296", "fail=33", "fail=+1", "fail=1x",
        "fail=999999999999999999999", "unknown"};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i)
        assert(command(invalid[i]) == TIKU_VFS_EINVAL);
    const char embedded[] = {'s','t','a','r','t',0,'x'};
    assert(tiku_vfs_write("/surface/control", embedded, sizeof embedded) == TIKU_VFS_EINVAL);
    snapshot(after, sizeof after);
    assert(!strcmp(before, after) && !reserved);
    const char *calibration_bad[] = {"", "0,0,0,479,0,0,0", "0,799,480,479,0,0,0", "0,799,0,479,2,0,0",
        "0,65536,0,479,0,0,0", "0,799,0,479,0,0", "0,799,0,479,0,0,0,", "-1,799,0,479,0,0,0"};
    for (unsigned i = 0; i < sizeof calibration_bad / sizeof calibration_bad[0]; ++i)
        assert(tiku_vfs_write("/surface/calibration", calibration_bad[i], strlen(calibration_bad[i])) == TIKU_VFS_EINVAL);
    const char *valid = "0,799,0,479,0,0,0";
    assert(tiku_vfs_write("/surface/calibration", valid, strlen(valid)) == TIKU_VFS_EIO);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_NONE);
    assert(tiku_vfs_write("/surface/calibration", valid, strlen(valid)) == TIKU_VFS_EPERM);
    tiku_vfs_caller_cap_set(TIKU_VFS_CAP_SYS);
    available = 0;
    assert(tiku_vfs_read("/surface/psram_free", after, sizeof after) == TIKU_VFS_EIO);
    available = 1;
}
/** @brief Observe deferred stop, failure injection and restored PSRAM through actual paths. */
static void lifecycle(void)
{
    char text[512], tiny[4];
    for (unsigned i = 1; i <= 5; ++i) {
        char failure[] = "fail=0";
        failure[5] = (char)('0' + i);
        assert(!command(failure));
        assert(command("start") == TIKU_VFS_EIO);
        assert(!reserved);
    }
    assert(!command("fail=0"));
    const char start[] = {'s','t','a','r','t'};
    assert(!tiku_vfs_write("/surface/control", start, sizeof start));
    assert(reserved && surface_runtime_poll());
    snapshot(text, sizeof text);
    assert(strstr(text, "frames=0"));
    for (unsigned turn = 1; turn < 480 && !strstr(text, "frames=1"); ++turn) {
        assert(surface_runtime_poll());
        snapshot(text, sizeof text);
    }
    assert(strstr(text, "running=1 stopping=0") && strstr(text, "frames=1"));
    unsigned long total;
    assert(tiku_vfs_read_total("/surface/status", tiny, sizeof tiny, &total) == 3);
    assert(total == strlen(text) && !memcmp(tiny, "run", 4));
    assert(command("start") == TIKU_VFS_EIO);
    assert(!command("launch=1"));
    assert(surface_runtime_poll());
    assert(!command("launch=2"));
    assert(surface_runtime_poll());
    assert(surface_runtime_poll());
    snapshot(text, sizeof text);
    assert(strstr(text, "app=2 media_unavailable=1"));
    assert(!command("stop") && reserved);
    snapshot(text, sizeof text);
    assert(strstr(text, "running=1 stopping=1"));
    assert(command("launch=2") == TIKU_VFS_EIO);
    assert(!surface_runtime_poll() && !reserved);
    assert(!command("stop"));
    snapshot(text, sizeof text);
    assert(strstr(text, "running=0 stopping=0") && strstr(text, "live_bytes=0"));
    assert(tiku_vfs_read("/surface/psram_free", text, sizeof text) > 0);
    assert(!strcmp(text, "16000000\n"));
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

/** @brief Mount and remount the static subtree through the production resolver. */
int main(void)
{
    static const tiku_vfs_node_t root = {.name = "", .type = TIKU_VFS_DIR};
    for (unsigned i = 0; i < 2; ++i) {
        tiku_vfs_init(&root);
        assert(!tiku_vfs_mount("/", tiku_application_vfs_get()));
        build_record();
        fixture_control();
        refusals();
        lifecycle();
    }
    puts("Product VFS: capabilities, context, exact commands, failure and deferred stop passed");
    return 0;
}
