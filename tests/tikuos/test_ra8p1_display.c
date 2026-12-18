/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_ra8p1_display.c - RA8P1 display tests
 *
 * Models the drawing registers and checks buffer ownership during handoff to
 * the GLCDC.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arch/ra8p1/tiku_ra8p1_regs.h>
#include "../../platform/tikuos/display.h"

static _Alignas(64) uint8_t ram[8u * 1024u * 1024u];

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static uint32_t drw_regs[128], icu, iser, icer, icpr, mstp;
static uint16_t prcr;
static uint8_t power_control;
static int automatic = 1;
static int bad_copy;
static unsigned cpu_invalidates, wakes, panel_pending;
static const void *last_clean;
static size_t last_clean_bytes;
static uint16_t *panel;
static uint64_t clock_us;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

static volatile uint32_t *reg32(uintptr_t address)
{
    if (address >= RA8P1_DRW_BASE && address < RA8P1_DRW_BASE + sizeof drw_regs) {
        if (address == RA8P1_DRW_DLISTSTART) drw_regs[0] = RA8P1_DRW_ST_DLISTACTIVE;
        return &drw_regs[(address - RA8P1_DRW_BASE) / 4u];
    }
    switch (address) {
    case RA8P1_ICU_IELSR(RA8P1_ICU_SLOT_DRW): return &icu;
    case RA8P1_NVIC_ISER(0): return &iser;
    case RA8P1_NVIC_ICER(0): return &icer;
    case RA8P1_NVIC_ICPR(0): return &icpr;
    case RA8P1_MSTPCRC: return &mstp;
    default: abort();
    }
}

#undef TIKU_REG32
#undef TIKU_REG16
#undef TIKU_REG8
#define TIKU_REG32(a) (*reg32(a))
#define TIKU_REG16(a) (*(assert((a) == RA8P1_PRCR_S), &prcr))
#define TIKU_REG8(a) (*(assert((a) == RA8P1_PDCTRGD), &power_control))
#define TIKU_RA8P1_SDRAM_ADDR ((uintptr_t)ram)
#define __asm__
#define volatile(...) ((void)0)
#include <arch/ra8p1/tiku_drw_arch.c>
#undef __asm__
#undef volatile

static void *pointer(uint32_t addr)
{
    uint32_t offset = addr - (uint32_t)(uintptr_t)ram;
    assert(offset < sizeof ram);
    return ram + offset;
}

/** @brief Decode one packed DRW list and perform its pixel stores. */
static void draw(uint32_t status)
{
    uint32_t regs[128] = {0};
    unsigned i = 0;
    assert(drw_regs[DRW_INDEX(RA8P1_DRW_DLISTSTART)] == (uint32_t)(uintptr_t)display_list);
    for (;;) {
        assert(i < sizeof display_list / sizeof display_list[0]);
        uint32_t command = display_list[i++];
        if ((command & 0xffu) == 0xffu) {
            assert(command == 0x000002ffu && display_list[i] == 0x000001ffu);
            break;
        }
        for (unsigned n = 0; n < 4; n++, command >>= 8) {
            unsigned index = command & 255u;
            if (index == 0x80u) continue;
            assert(index < 128 && i < sizeof display_list / sizeof display_list[0]);
            regs[index] = display_list[i++];
        }
    }

    uint32_t mode = regs[DRW_INDEX(RA8P1_DRW_CONTROL2)];
    uint32_t size = regs[DRW_INDEX(RA8P1_DRW_SIZE)];
    unsigned w = size & 0xffffu, h = size >> 16;
    unsigned pitch = regs[DRW_INDEX(RA8P1_DRW_PITCH)];
    unsigned src_pitch = regs[DRW_INDEX(RA8P1_DRW_TEXPITCH)];
    int rgb565 = (mode & (3u << 20)) == (1u << 20);
    void *dst = pointer(regs[DRW_INDEX(RA8P1_DRW_ORIGIN)]);
    const uint32_t *src = NULL;
    assert(w <= pitch && (mode & (1u << 12)));
    assert(regs[DRW_INDEX(RA8P1_DRW_CONTROL)] == 15u);
    if (mode & (1u << 1)) {
        assert(w <= src_pitch && (mode & (2u << 18)));
        assert(regs[DRW_INDEX(RA8P1_DRW_LUXADD)] == 65536);
        assert(regs[DRW_INDEX(RA8P1_DRW_LVYADDI)] == src_pitch);
        assert(regs[DRW_INDEX(RA8P1_DRW_TEXMASK)] == ((h - 1u) * src_pitch << 11) + w - 1u);
        assert(regs[DRW_INDEX(RA8P1_DRW_COLOR1)] == 0);
        assert(regs[DRW_INDEX(RA8P1_DRW_COLOR2)] == UINT32_MAX);
        src = pointer(regs[DRW_INDEX(RA8P1_DRW_TEXORIGIN)]);
    }
    for (unsigned y = 0; y < h; y++) {
        for (unsigned x = 0; x < w; x++) {
            uint32_t pixel = src ? src[y * src_pitch + x] : regs[DRW_INDEX(RA8P1_DRW_COLOR1)];
            if (rgb565) {
                ((uint16_t *)dst)[y * pitch + x] = (uint16_t)(((pixel >> 8) & 0xf800u) |
                    ((pixel >> 5) & 0x07e0u) | ((pixel >> 3) & 0x001fu));
            } else {
                assert(!src || ((mode & (1u << 3)) && (mode & (1u << 29))));
                ((uint32_t *)dst)[y * pitch + x] = pixel ^ (src && bad_copy ? 1u : 0u);
            }
        }
    }
    drw_regs[DRW_INDEX(RA8P1_DRW_DLISTSTART)] = 0;
    TIKU_REG32(RA8P1_DRW_STATUS) = status | RA8P1_DRW_ST_DLISTIRQ;
    tiku_ra8p1_drw_handler();
}

uint64_t tiku_clock_usec(void)
{
    if (automatic && drw_regs[DRW_INDEX(RA8P1_DRW_DLISTSTART)]) draw(0);
    return ++clock_us;
}
void tiku_cpu_ra8p1_delay_us(unsigned int us) { clock_us += us; }
void tiku_ra8p1_dcache_clean(const void *p, size_t n)
{
    assert(p && n);
    last_clean = p;
    last_clean_bytes = n;
}
void tiku_ra8p1_dcache_clean_invalidate(const void *p, size_t n) { assert(p && n); }
void tiku_ra8p1_dcache_invalidate(const void *p, size_t n) { assert(p && n); ++cpu_invalidates; }
void tiku_ra8p1_fault_body(const uint32_t *frame, uint32_t kind, uint32_t exc)
{ (void)frame; (void)kind; (void)exc; abort(); }

int surface_os_in_owner(void) { return 1; }
uint64_t surface_os_time(void) { return tiku_clock_usec(); }
void surface_os_poll_isr(void) { ++wakes; }
int tiku_glcdc_arch_running(void) { return panel != NULL; }
int tiku_glcdc_arch_panel_start(const void *fb) { panel = (uint16_t *)fb; return 0; }
int tiku_glcdc_arch_rebind(const void *fb) { panel = (uint16_t *)fb; panel_pending = 1; return 0; }
int tiku_glcdc_arch_rebind_pending(void) { return panel_pending; }
void tiku_glcdc_arch_panel_stop(void) { panel = NULL; }

static void test_desktop(void)
{
    uint16_t *front = (uint16_t *)(void *)ram;
    uint16_t *back = front + SURFACE_SCANOUT_BYTES / 2u;
    uint32_t *pixels = (uint32_t *)(void *)(back + SURFACE_SCANOUT_BYTES / 2u);
    uint32_t *copy = pixels + SURFACE_DESKTOP_W * SURFACE_DESKTOP_H;
    TIKU_REG32(RA8P1_DRW_HWREVISION) = (1u << 17) | (1u << 18) |
        (1u << 19) | (1u << 27) | 1u;
    assert(surface_os_display_open(front, back));
    automatic = 0;
    assert(!surface_os_display_paint(pixels + 1, 40u, NULL, 0, 32, 24, 0));
    assert(surface_os_display_paint(pixels, 40u, NULL, 0, 32, 24, 0xfe19374fu));
    assert(icu == 0x385u && iser == (1u << 8));
    unsigned invalidates = cpu_invalidates;
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_BUSY);
    draw(RA8P1_DRW_ST_BUSYWRITE);
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_BUSY);
    assert(cpu_invalidates == invalidates);
    TIKU_REG32(RA8P1_DRW_STATUS) = 0;
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_OK);
    assert(cpu_invalidates > invalidates && wakes == 1);
    assert(pixels[23u * 40u + 31] == 0xfe19374fu && pixels[32] == 0);
    assert(surface_os_display_paint(copy, 48u, pixels, 40u, 32, 24, 0));
    draw(0);
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_OK);
    assert(copy[23u * 48u + 31] == 0xfe19374fu && copy[32] == 0);
    assert(!surface_os_display_paint(copy, 48u, copy + 1u, 48u, 32, 24, 0));

    pixels[SURFACE_DESKTOP_W * 3u + 5] = 0xfff80107u;
    assert(surface_os_display_convert(0, pixels, SURFACE_DESKTOP_W * 4u, 5, 3, 33, 32)
           == SURFACE_SCANOUT_REFUSED);
    assert(surface_os_display_convert(1, pixels, SURFACE_DESKTOP_W * 4u, 5, 3, 33, 32)
           == SURFACE_SCANOUT_OK);
    assert(surface_os_display_submit(1, 5, 3, 33, 32, 1) == SURFACE_SCANOUT_BUSY);
    assert(panel == front);
    draw(0);
    assert(surface_os_display_convert_poll() == SURFACE_SCANOUT_OK);
    assert(back[SURFACE_DESKTOP_W * 3u + 5] == 0xf800u);
    assert(surface_os_display_submit(1, 5, 3, 33, 32, 1) == SURFACE_SCANOUT_OK);
    assert(last_clean == back + 34u * SURFACE_DESKTOP_W + 5u && last_clean_bytes == 66u);
    assert(surface_os_display_poll(1) == SURFACE_SCANOUT_BUSY);
    panel_pending = 0;
    assert(surface_os_display_poll(1) == SURFACE_SCANOUT_OK && panel == back);
    uint32_t jobs, errors, interrupts, us;
    surface_os_display_convert_stats(&jobs, &errors, &interrupts, &us);
    assert(jobs == 1 && !errors && interrupts == 1 && us);
    assert(surface_os_display_close());

    bad_copy = 1;
    automatic = 1;
    assert(surface_os_display_open(front, back));
    assert(!surface_os_display_paint(copy, 48u, pixels, 40u, 32, 24, 0));
    assert(surface_os_display_paint(copy, 48u, NULL, 0, 32, 24, 0xfe19374fu));
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_BUSY);
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_OK);

    automatic = 0;
    assert(surface_os_display_paint(copy, 48u, NULL, 0, 32, 24, 0xfe19374fu));
    TIKU_REG32(RA8P1_DRW_STATUS) = 0;
    clock_us += DRW_TIMEOUT_US;
    assert(surface_os_display_paint_poll() == SURFACE_SCANOUT_ERROR);
    assert(!surface_os_display_paint(copy, 48u, NULL, 0, 32, 24, 0xfe19374fu));
    assert(surface_os_display_close());
}

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    test_desktop();
    puts("RA8P1 DRW display lists, writeback ownership, conversion and CPU fallback pass");
    return 0;
}
