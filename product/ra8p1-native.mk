# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
.DEFAULT_GOAL := all
ifneq ($(TIKU_PLATFORM)/$(BOARD),ra8p1/ek_ra8p1)
$(error This TikuSurface product requires MCU=ra8p1 BOARD=ek_ra8p1)
endif

SURFACE_ROOT := $(patsubst %/product/,%,$(dir $(lastword $(MAKEFILE_LIST))))
BUILD_DIR ?= build/$(MCU)
RA8P1_DESKTOP_DIR := $(BUILD_DIR)/desktop
RA8P1_DESKTOP_LIB := $(RA8P1_DESKTOP_DIR)/libsurface_desktop.a
RA8P1_LINKER := $(BUILD_DIR)/native-desktop.ld
RA8P1_LIBC_SPECS :=
TOOLCHAIN_PREFIX ?= arm-none-eabi-

TIKU_RA8P1_NOR_DATA ?= 1
TIKU_DRV_GLCDC_ENABLE := 1
TIKU_DRV_DRW_ENABLE ?= 1
TIKU_SHELL_ENABLE := 1
TIKU_THREADS_ENABLE := 1
TIKU_POSIX_FILE_HOOKS := 0
TIKU_POSIX_HEAP := 1
TIKU_POSIX_STORE := 1
include compat/posix/posix.mk

APPL_SRCS += $(filter-out compat/posix/tiku_posix_lock.c,$(POSIX_SRCS)) compat/posix/tiku_posix_media.c
APPL_SRCS += $(addprefix $(SURFACE_ROOT)/platform/tikuos/,bindings.c diagnostics.c \
    desktop_bindings.c desktop_hash.c basic_loader.c console_io.c terminal_io.c input.c \
    p4x_unavailable.c ra8p1_boot.c ra8p1_display.c ra8p1_settings.c)
APPL_SRCS += arch/ra8p1/tiku_touch_ready_arch.c interfaces/input/tiku_touch_ft5316.c
APPL_SRCS += tikukits/crypto/sha256/tiku_kits_crypto_sha256.c
APPL_CFLAGS += $(POSIX_FLAGS) -D_POSIX_MONOTONIC_CLOCK=200809L -D_DEFAULT_SOURCE \
    -DTIKU_VFS_TRNG_HEADER='"arch/ra8p1/tiku_trng_arch.h"' \
    -D_POSIX_THREADS=200809L -D_UNIX98_THREAD_MUTEX_ATTRIBUTES=1 \
    -DTIKU_POSIX_THREADS=1 -DTIKU_POSIX_MUTEXES=32 -DTIKU_POSIX_CONDS=16 \
    -DTIKU_POSIX_STAGE_MAX=16384u -DTIKU_PROCESS_OBSERVERS_ENABLE=1 \
    -DMAIN_CPU_FREQ=1000 -DTIKU_RA8P1_FPU_ENABLE=1 -DTIKU_SHELL_CMD_PANEL=0 \
    -DTIKU_RA8P1_SYSTICK_REFCLK=1 -DTIKU_RA8P1_PANEL_MAX_PIXEL_HZ=35000000UL \
    -DTIKU_RA8P1_I2C_COMBINED_GPIO=1 \
    -DSURFACE_LCD_ENABLE=1 -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_DESKTOP=1 \
    -DTIKU_APPLICATION_HEADER='"$(SURFACE_ROOT)/platform/tikuos/boot.h"' \
    -Icompat/posix -I$(SURFACE_ROOT)/desktop -I$(SURFACE_ROOT)/desktop/compat/arm \
    $(addprefix -I,$(wildcard $(SURFACE_ROOT)/foundation/kits/*/portable)) \
    $(addprefix -I,$(wildcard $(SURFACE_ROOT)/foundation/kits/*/))
APPL_LIBS += -Wl,-u,tiku_trk_builtins,-u,_open $(RA8P1_DESKTOP_LIB)
APPL_LINK_DEPS += $(RA8P1_DESKTOP_LIB)

.PHONY: ra8p1-desktop-archive
ra8p1-desktop-archive:
	$(MAKE) -f $(SURFACE_ROOT)/desktop/desktop.mk DESKTOP_BOARD=ek_ra8p1 \
	    DESKTOP_BUILD=$(RA8P1_DESKTOP_DIR) DESKTOP_CC=$(CC) \
	    DESKTOP_AR=$(patsubst %gcc,%ar,$(CC)) \
	    DESKTOP_ARCH='-mcpu=cortex-m85 -mthumb -mfloat-abi=hard' \
	    SURFACE_PPA_PAINT=$(TIKU_DRV_DRW_ENABLE) desktop-archive

$(RA8P1_DESKTOP_LIB): ra8p1-desktop-archive
	@test -s $@

$(RA8P1_LINKER): arch/ra8p1/devices/r7ka8p1kf.ld $(SURFACE_ROOT)/tools/ra8p1_linker.py
	python3 $(SURFACE_ROOT)/tools/ra8p1_linker.py $< $@
