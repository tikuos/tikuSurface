# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
.DEFAULT_GOAL := all
ifneq ($(TIKU_PLATFORM)/$(BOARD),ra8p1/ek_ra8p1)
$(error This TikuSurface product requires MCU=ra8p1 BOARD=ek_ra8p1)
endif

SURFACE_ROOT := $(patsubst %/product/,%,$(dir $(lastword $(MAKEFILE_LIST))))
DESKTOP_FOUNDATION ?= $(SURFACE_ROOT)/foundation
BUILD_DIR ?= build/$(MCU)
RA8P1_DESKTOP_DIR := $(BUILD_DIR)/desktop
RA8P1_DESKTOP_LIB := $(RA8P1_DESKTOP_DIR)/libsurface_desktop.a
RA8P1_LINKER := $(BUILD_DIR)/native-desktop.ld
RA8P1_LIBC_SPECS :=
TOOLCHAIN_PREFIX ?= arm-none-eabi-

SURFACE_PACKAGES ?= 1
SURFACE_APP_PROCESSES ?= $(SURFACE_PACKAGES)
SURFACE_EXTERNAL_APPS ?= $(SURFACE_PACKAGES)
SURFACE_EXTERNAL_CALCULATOR ?= $(SURFACE_EXTERNAL_APPS)
SURFACE_EXTERNAL_MAGNIFY ?= $(SURFACE_EXTERNAL_APPS)
SURFACE_EXTERNAL_VFS_EXPLORER ?= $(SURFACE_EXTERNAL_APPS)
SURFACE_TASK_MANAGER ?= 1
TIKU_KIT_NET_ENABLE ?= 1
TIKU_NET_MGR_ENABLE ?= $(TIKU_KIT_NET_ENABLE)
TIKU_UART_TX_QUEUE_ENABLE ?= $(TIKU_NET_MGR_ENABLE)
TIKU_KITS_NET_DNS_ENABLE ?= $(TIKU_KIT_NET_ENABLE)
TIKU_KITS_NET_TCP_ENABLE ?= $(TIKU_KIT_NET_ENABLE)
TIKU_KIT_TIME_ENABLE ?= $(TIKU_KIT_NET_ENABLE)
SURFACE_NET_PREFS ?= $(TIKU_NET_MGR_ENABLE)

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
APPL_SRCS += kernel/process/tiku_process_resources.c
ifeq ($(SURFACE_NET_PREFS),1)
APPL_SRCS += $(SURFACE_ROOT)/platform/tikuos/wifi_store.c
endif
APPL_SRCS += $(addprefix $(SURFACE_ROOT)/platform/tikuos/,bindings.c diagnostics.c \
    desktop_bindings.c desktop_hash.c basic_loader.c console_io.c terminal_io.c input.c \
    process_io.c p4x_unavailable.c ra8p1_boot.c ra8p1_display.c ra8p1_settings.c)
APPL_SRCS += arch/ra8p1/tiku_touch_ready_arch.c interfaces/input/tiku_touch_ft5316.c
APPL_SRCS += tikukits/crypto/sha256/tiku_kits_crypto_sha256.c
APPL_CFLAGS += $(POSIX_FLAGS) -D_POSIX_MONOTONIC_CLOCK=200809L -D_DEFAULT_SOURCE \
    -DTIKU_VFS_TRNG_HEADER='"arch/ra8p1/tiku_trng_arch.h"' \
    -D_POSIX_THREADS=200809L -D_UNIX98_THREAD_MUTEX_ATTRIBUTES=1 \
    -DTIKU_POSIX_THREADS=1 -DTIKU_POSIX_MUTEXES=32 -DTIKU_POSIX_CONDS=16 \
    -DTIKU_POSIX_STAGE_MAX=16384u -DTIKU_PROCESS_OBSERVERS_ENABLE=1 \
    -DTIKU_PROCESS_RESOURCES_ENABLE=1 -DSURFACE_TASK_MANAGER=$(SURFACE_TASK_MANAGER) \
    -DSURFACE_NET_PREFS=$(SURFACE_NET_PREFS) \
    -DMAIN_CPU_FREQ=1000 -DTIKU_RA8P1_FPU_ENABLE=1 -DTIKU_SHELL_CMD_PANEL=0 \
    -DTIKU_RA8P1_SYSTICK_REFCLK=1 -DTIKU_RA8P1_PANEL_MAX_PIXEL_HZ=35000000UL \
    -DTIKU_RA8P1_I2C_COMBINED_GPIO=1 \
    -DSURFACE_LCD_ENABLE=1 -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_DESKTOP=1 \
    -DTIKU_APPLICATION_HEADER='"$(SURFACE_ROOT)/platform/tikuos/boot.h"' \
    -Icompat/posix -I$(SURFACE_ROOT)/desktop -I$(SURFACE_ROOT)/desktop/compat/arm \
    -I$(SURFACE_ROOT)/shell \
    $(addprefix -I,$(wildcard $(DESKTOP_FOUNDATION)/kits/*/portable)) \
    $(addprefix -I,$(wildcard $(DESKTOP_FOUNDATION)/kits/*/))
ifeq ($(TIKU_KIT_NET_ENABLE),1)
APPL_CFLAGS += -DTIKU_KITS_NET_MTU=576 -DTIKU_KITS_NET_TCP_MAX_CONNS=2 \
    -DTIKU_KITS_NET_TCP_RX_BUF_SIZE=2048 -DTIKU_KITS_NET_TCP_BUF_PERSIST=0
endif
APPL_LIBS += -Wl,-u,tiku_trk_builtins,-u,_open $(RA8P1_DESKTOP_LIB)
APPL_LINK_DEPS += $(RA8P1_DESKTOP_LIB)

ifeq ($(SURFACE_PACKAGES),1)
RA8P1_APP_SDK := $(BUILD_DIR)/ra8p1-app-sdk.zip
RA8P1_APP_TABLE := $(BUILD_DIR)/surface_app_exports.o
RA8P1_SDK_INPUTS := $(shell sed -e 's|^surface/foundation/|$(DESKTOP_FOUNDATION)/|' \
    -e 's|^surface/|$(SURFACE_ROOT)/|' -e 's|^desktop/|$(DESKTOP_ASSETS)/|' \
    $(SURFACE_ROOT)/product/sdk/p4x-headers.txt)
APPL_SRCS += kernel/module/tiku_elf32.c \
    $(addprefix $(SURFACE_ROOT)/platform/tikuos/,app_module.c app_descriptor.c \
    app_file.c app_package.c app_catalog.c p4x_packages.c ra8p1_packages_store.c)
APPL_CFLAGS += -DSURFACE_PACKAGES=1 -DTIKU_TFS_HOLD_ENABLE=1 \
    -I$(SURFACE_ROOT)/product/sdk -I$(SURFACE_ROOT)/product/include \
    -I$(DESKTOP_FOUNDATION)/packages/shell/system/desktop
APPL_EXTRA_OBJS += $(RA8P1_APP_TABLE)
APPL_LIBS += -Wl,-u,surface_app_module_load,-u,surface_app_module_unload \
    -Wl,-u,surface_app_module_acquire,-u,surface_app_module_release,-u,surface_app_module_load_file
ifeq ($(SURFACE_APP_PROCESSES),1)
APPL_SRCS += compat/posix/tiku_posix_app_heap.c services/link/tiku_link.c \
    services/link/tiku_link_local.c $(SURFACE_ROOT)/platform/tikuos/app_worker.c
APPL_CFLAGS += -DSURFACE_APP_PROCESSES=1 -DTIKU_THREAD_RECLAIM_ON_EXIT=1 \
    -DTIKU_PROCESS_MODULE_STATS=1
APPL_LIBS += -Wl,--wrap=_free_r,--wrap=_realloc_r,--wrap=_malloc_usable_size_r
endif
APPL_CHECK_ELF := python3 $(SURFACE_ROOT)/tools/check_app_exports.py $(TARGET) $(RA8P1_APP_SDK)

$(RA8P1_APP_TABLE) $(RA8P1_APP_SDK) &: $(RA8P1_SDK_INPUTS) \
        $(SURFACE_ROOT)/product/include/tiku_app_asset.h \
        $(SURFACE_ROOT)/product/include/tiku_app_screen.h \
        $(SURFACE_ROOT)/product/include/tiku_app_vfs.h \
        $(SURFACE_ROOT)/desktop/compat/arm/dirent.h \
        $(wildcard $(SURFACE_ROOT)/product/sdk/*.*) \
        $(wildcard $(SURFACE_ROOT)/product/sdk/examples/swatches/*) \
        $(SURFACE_ROOT)/tools/build_app_sdk.py $(SURFACE_ROOT)/tools/surface_packages.py \
        | $(RA8P1_DESKTOP_LIB)
	python3 $(SURFACE_ROOT)/tools/build_app_sdk.py --target ek-ra8p1 --packages \
	    --desktop "$(DESKTOP_ASSETS)" --foundation "$(DESKTOP_FOUNDATION)" \
	    --cross "$(TOOLCHAIN_PREFIX)" --archive "$(RA8P1_APP_SDK)" --table "$(RA8P1_APP_TABLE)"

.PHONY: ra8p1-swatches-package ra8p1-packages
ra8p1-swatches-package: $(BUILD_DIR)/packages/swatches.tsp
ra8p1-packages: $(BUILD_DIR)/packages/swatches.tsp \
    $(BUILD_DIR)/packages/calculator.tsp \
    $(BUILD_DIR)/packages/magnify.tsp \
    $(BUILD_DIR)/packages/vfs_explorer.tsp

$(BUILD_DIR)/packages/sdk/.unpacked: $(RA8P1_APP_SDK)
	@mkdir -p $(BUILD_DIR)/packages $(BUILD_DIR)/packages/sdk
	unzip -q -o "$(RA8P1_APP_SDK)" -d "$(BUILD_DIR)/packages/sdk"
	@touch "$@"

$(BUILD_DIR)/packages/swatches.tsp: $(BUILD_DIR)/packages/sdk/.unpacked $(TARGET)
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" build --cross "$(TOOLCHAIN_PREFIX)" \
	    -o "$(BUILD_DIR)/packages/swatches.so" \
	    "$(BUILD_DIR)/packages/sdk/examples/swatches/swatches.c"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" check --firmware "$(TARGET)" \
	    "$(BUILD_DIR)/packages/swatches.so"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" package \
	    "$(BUILD_DIR)/packages/swatches.so" \
	    "$(BUILD_DIR)/packages/sdk/examples/swatches/app.manifest" \
	    --resource "$(BUILD_DIR)/packages/sdk/examples/swatches/palette.rgb" \
	    -o "$@"

$(BUILD_DIR)/packages/calculator.tsp: $(BUILD_DIR)/packages/sdk/.unpacked $(TARGET) \
        $(SURFACE_ROOT)/desktop/calculator.c $(SURFACE_ROOT)/desktop/calculator.h \
        $(SURFACE_ROOT)/product/sdk/manifests/calculator.manifest
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" build --cross "$(TOOLCHAIN_PREFIX)" \
	    -D SURFACE_APP_MODULE=1 -I "$(SURFACE_ROOT)/desktop" \
	    -o "$(BUILD_DIR)/packages/calculator.so" "$(SURFACE_ROOT)/desktop/calculator.c"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" check --firmware "$(TARGET)" \
	    "$(BUILD_DIR)/packages/calculator.so"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" package \
	    "$(BUILD_DIR)/packages/calculator.so" \
	    "$(SURFACE_ROOT)/product/sdk/manifests/calculator.manifest" -o "$@"

$(BUILD_DIR)/packages/magnify.tsp: $(BUILD_DIR)/packages/sdk/.unpacked $(TARGET) \
        $(SURFACE_ROOT)/desktop/magnify.c $(SURFACE_ROOT)/desktop/magnify.h \
        $(SURFACE_ROOT)/product/sdk/manifests/magnify.manifest
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" build --cross "$(TOOLCHAIN_PREFIX)" \
	    -D SURFACE_APP_MODULE=1 -I "$(SURFACE_ROOT)/desktop" \
	    -o "$(BUILD_DIR)/packages/magnify.so" "$(SURFACE_ROOT)/desktop/magnify.c"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" check --firmware "$(TARGET)" \
	    "$(BUILD_DIR)/packages/magnify.so"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" package \
	    "$(BUILD_DIR)/packages/magnify.so" \
	    "$(SURFACE_ROOT)/product/sdk/manifests/magnify.manifest" -o "$@"

$(BUILD_DIR)/packages/vfs_explorer.tsp: $(BUILD_DIR)/packages/sdk/.unpacked $(TARGET) \
        $(SURFACE_ROOT)/desktop/vfs_explorer.c $(SURFACE_ROOT)/desktop/vfs_explorer.h \
        $(SURFACE_ROOT)/product/sdk/manifests/vfs_explorer.manifest
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" build --cross "$(TOOLCHAIN_PREFIX)" \
	    -D SURFACE_APP_MODULE=1 -I "$(SURFACE_ROOT)/desktop" \
	    -o "$(BUILD_DIR)/packages/vfs_explorer.so" "$(SURFACE_ROOT)/desktop/vfs_explorer.c"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" check --firmware "$(TARGET)" \
	    "$(BUILD_DIR)/packages/vfs_explorer.so"
	python3 "$(BUILD_DIR)/packages/sdk/app_sdk.py" package \
	    "$(BUILD_DIR)/packages/vfs_explorer.so" \
	    "$(SURFACE_ROOT)/product/sdk/manifests/vfs_explorer.manifest" -o "$@"
endif

.PHONY: ra8p1-desktop-archive
ra8p1-desktop-archive:
	$(MAKE) -f $(SURFACE_ROOT)/desktop/desktop.mk DESKTOP_BOARD=ek_ra8p1 \
	    DESKTOP_FOUNDATION=$(DESKTOP_FOUNDATION) \
	    DESKTOP_BUILD=$(RA8P1_DESKTOP_DIR) DESKTOP_CC=$(CC) \
	    DESKTOP_AR=$(patsubst %gcc,%ar,$(CC)) \
	    DESKTOP_ARCH='-mcpu=cortex-m85 -mthumb -mfloat-abi=hard' \
	    SURFACE_PACKAGES=$(SURFACE_PACKAGES) \
	    SURFACE_APP_PROCESSES=$(SURFACE_APP_PROCESSES) \
	    SURFACE_EXTERNAL_CALCULATOR=$(SURFACE_EXTERNAL_CALCULATOR) \
	    SURFACE_EXTERNAL_MAGNIFY=$(SURFACE_EXTERNAL_MAGNIFY) \
	    SURFACE_EXTERNAL_VFS_EXPLORER=$(SURFACE_EXTERNAL_VFS_EXPLORER) \
	    SURFACE_TASK_MANAGER=$(SURFACE_TASK_MANAGER) \
	    SURFACE_NET_PREFS=$(SURFACE_NET_PREFS) \
	    SURFACE_PPA_PAINT=$(TIKU_DRV_DRW_ENABLE) desktop-archive

$(RA8P1_DESKTOP_LIB): ra8p1-desktop-archive
	@test -s $@

$(RA8P1_LINKER): arch/ra8p1/devices/r7ka8p1kf.ld $(SURFACE_ROOT)/tools/ra8p1_linker.py
	python3 $(SURFACE_ROOT)/tools/ra8p1_linker.py $< $@
