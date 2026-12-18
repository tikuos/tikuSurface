/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_app_package.c - Package layout tests
 *
 * Checks manifest lengths and bounds on resource data in installable
 * application packages.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "app_package.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/*---------------------------------------------------------------------------*/
/* STATIC DATA                                                               */
/*---------------------------------------------------------------------------*/

static const char manifest[] =
    "version=1\nid=sample\nname=Sample\nmodule=sample.so\ncategory=demos\n";
static uint8_t data[512];

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static size_t resource(size_t pos, const char *name, char value)
{
    size_t n = strlen(name);
    data[pos] = n;
    data[pos+1] = 1;
    memcpy(data+pos+5, name, n+1);
    data[pos+6+n] = value;
    return pos+7+n;
}

static void heap_reservation(const char *field, int valid, uint32_t expected)
{
    char bytes[256];
    int length = snprintf(bytes, sizeof bytes, "%s%s", manifest, field);
    assert(length >= 0 && (size_t)length < sizeof bytes);
    tiku_manifest_t result = {.id = "untouched"};
    uint32_t capacity = 17;
    int status = tiku_manifest_parse_package(bytes, (size_t)length, &result, &capacity);
    if (valid) {
        assert(status == 0 && capacity == expected && !strcmp(result.id, "sample"));
    } else {
        assert(status != 0 && capacity == 17 && !strcmp(result.id, "untouched"));
    }
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    heap_reservation("", 1, 0);
    heap_reservation("heap_bytes=4096\n", 1, 4096);
    heap_reservation("heap_bytes=4294967295", 1, UINT32_MAX);
    heap_reservation("heap_bytes=4294967296", 0, 0);
    heap_reservation("heap_bytes=4095", 0, 0);
    heap_reservation("heap_bytes=0", 0, 0);
    heap_reservation("heap_bytes=+4096", 0, 0);
    heap_reservation("heap_bytes=-4096", 0, 0);
    heap_reservation("heap_bytes=4096B", 0, 0);
    heap_reservation("heap_bytes=4096\nheap_bytes=8192", 0, 0);
    {
        static const char widget_manifest[] =
            "version=1\nid=org.tikuos.widget.dengue\nname=Dengue (Singapore)\n"
            "module=dengue.so\nheap_bytes=262144\ncategory=widgets\nicon=app_sensors\n";
        tiku_manifest_t wm = {0};
        uint32_t wheap = 0;
        assert(tiku_manifest_parse_package(widget_manifest,
                                           sizeof widget_manifest - 1, &wm,
                                           &wheap) == 0);
        assert(!strcmp(wm.category, "widgets") && wheap == 262144u);
    }
    memcpy(data, "TSAPP001", 8);
    data[8] = sizeof manifest - 1;
    data[12] = 4;
    memcpy(data+16, manifest, sizeof manifest-1);
    memcpy(data+15+sizeof manifest, "\177ELF", 4);
    size_t base = 19+sizeof manifest;
    size_t one = resource(base, "first", 'a');
    size_t end = resource(one, "second", 'b');
    surface_app_package_t package;
    assert(!surface_app_package_read(data,end,&package));
    assert(package.heap_bytes == 0);
    assert(!strcmp(package.manifest.name,"Sample") && !strcmp(package.manifest.icon,"application"));
    const void *ptr;
    size_t size;
    assert(!surface_app_package_resource(&package,"second",&ptr,&size));
    assert(size == 1 && *(const char *)ptr == 'b');
    assert(surface_app_package_resource(&package,"missing",&ptr,&size));
    for (size_t n = 0; n < end; ++n) {
        int rc = surface_app_package_read(data,n,&package);
        assert((rc == 0) == (n == base || n == one));
    }
    assert(surface_app_package_read(data,resource(one,"first",'b'),&package));
    assert(surface_app_package_read(data,resource(one,"../bad",'x'),&package));
    data[12] = 0xff;
    assert(surface_app_package_read(data,one,&package));
    data[12] = 4;
    data[17] = 0;
    assert(surface_app_package_read(data,one,&package));
    puts("PASS bounded manifests, truncated and duplicate resources, invalid paths and ELF extents");
    return 0;
}
