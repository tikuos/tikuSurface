/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * ra8p1_boot.c - RA8P1 desktop startup
 *
 * Copies the native desktop image from NOR flash into SDRAM for execution.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <arch/ra8p1/tiku_cache_arch.h>
#include <arch/ra8p1/tiku_sdram_arch.h>
#include <arch/ra8p1/tiku_xflash_arch.h>
#include <stdint.h>
#include <string.h>

extern const uint32_t __surface_nor_start[];
extern char __surface_image_start[];
extern char __surface_image_end[];
extern char __surface_psram_bss_end[];

int surface_ra8p1_desktop_memory(void)
{
    static unsigned ready;
    if (ready) return 1;
    size_t bytes = (uintptr_t)__surface_image_end - (uintptr_t)__surface_image_start;
    if (tiku_ra8p1_xflash_mmap_enable() != TIKU_RA8P1_XFLASH_OK ||
        __surface_nor_start[0] != 0x54535552U || __surface_nor_start[1] != bytes ||
        tiku_ra8p1_sdram_attach_above((uintptr_t)__surface_psram_bss_end) != TIKU_RA8P1_SDRAM_OK) {
        return 0;
    }
    memcpy(__surface_image_start, __surface_nor_start, bytes);
    tiku_ra8p1_dcache_clean(__surface_image_start, bytes);
    tiku_ra8p1_icache_invalidate();
    ready = 1;
    return 1;
}
