#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# tikuos-test.mk - Firmware adapter tests
#
# Builds the TikuOS adapter tests and their host substitutes for board
# services.
#
# SPDX-License-Identifier: Apache-2.0

BUILD ?= build/tikuos-test
include mk/host.mk
.DEFAULT_GOAL := diagnostics-test
BENCH := $(TIKUOS_ROOT)/TikuBench/tests/host/kernel
KERNEL_FLAGS := -std=c11 -Wall -Wextra -Werror -I$(BENCH)/include -I$(TIKUOS_ROOT) $(CFLAGS)
$(BUILD)/vfs.o: $(TIKUOS_ROOT)/kernel/vfs/tiku_vfs.c mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -c $< -o $@
$(BUILD)/vfs-hooks.o: $(BENCH)/vfs_host_hooks.c mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -c $< -o $@
# The record a build of the P4X image writes for /surface/build, with an SDK
# table and an assets digest.
BUILD_RECORD_FLAGS := '-DSURFACE_BUILD_RECORD="schema=1 board=host profile=test input_id=0123456789abcdef foundation=0123456789ab"' \
    -DSURFACE_BUILD_SDK=1 -DSURFACE_BUILD_ASSETS=1 -Iproduct/sdk
# The fixture source, as a P4X image with packages and the network links it.
FIXTURE_FLAGS := -DSURFACE_FIXTURE_SOURCE=1 -Iproduct/include
$(BUILD)/test-diagnostics: tests/test_diagnostics.c tests/heap_trap.c platform/tikuos/diagnostics.c platform/tikuos/fixture_source.c platform/tikuos/fixture_source.h platform/tikuos/runtime.c platform/tikuos/runtime.h platform/tikuos/boot.h $(PRODUCT) $(HEADERS) $(LIBS) $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk
	$(CC) $(FLAGS) $(BUILD_RECORD_FLAGS) $(FIXTURE_FLAGS) -Iplatform/tikuos -I$(TIKUOS_ROOT) tests/test_diagnostics.c tests/heap_trap.c platform/tikuos/diagnostics.c platform/tikuos/fixture_source.c platform/tikuos/runtime.c $(PRODUCT) $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: diagnostics-test
diagnostics-test: $(BUILD)/test-diagnostics
	$(BUILD)/test-diagnostics
-include $(BUILD)/vfs.d $(BUILD)/vfs-hooks.d

# The native desktop's /surface tree (desktop/ui_vfs.c and the diagnostics
# nodes) over the kernel VFS, built with ASan and UBSan.  The host tiku.h
# comes first so that the kernel's own process header is used.
UI_VFS_SRC := tests/test_ui_vfs.c desktop/ui_vfs.c platform/tikuos/diagnostics.c desktop/timezone.c \
    desktop/host.c packages/widgets/dengue/dengue_sg.c
$(BUILD)/test-ui-vfs: $(UI_VFS_SRC) $(wildcard desktop/*.h platform/tikuos/*.h) packages/widgets/dengue/dengue_sg.h \
        $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -fno-omit-frame-pointer -ffunction-sections -fdata-sections -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_LCD_ENABLE=1 \
	    -DSURFACE_PACKAGES=1 -DSURFACE_RADIO=1 -include $(BENCH)/include/tiku.h -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,support interface device storage application) -Idesktop -Iplatform/tikuos \
	    -I$(TIKUOS_ROOT) $(UI_VFS_SRC) $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -Wl,--gc-sections -o $@
.PHONY: ui-vfs-test
ui-vfs-test: $(BUILD)/test-ui-vfs
	$<

$(BUILD)/test-net-write-binding: tests/tikuos/test_net_write_binding.c platform/tikuos/desktop_bindings.c desktop/bridge_os.h mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=gnu11 -Wall -Wextra -Werror -Wno-deprecated-declarations -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -DTIKU_S31_WIFI_ENABLE=1 -DTIKU_CLOCK_ARCH_SECOND=128 -DTIKU_CLOCK_CONF_TIME_T=uint32_t \
	    -include $(BENCH)/include/tiku.h -Idesktop -I$(TIKUOS_ROOT) -I$(BENCH)/include \
	    $(filter %.c,$^) -o $@
.PHONY: net-write-binding-test
net-write-binding-test: $(BUILD)/test-net-write-binding
	$(BUILD)/test-net-write-binding

$(BUILD)/test-display-async: tests/tikuos/test_display_async.c $(TIKUOS_ROOT)/interfaces/display/tiku_display.c $(TIKUOS_ROOT)/interfaces/display/tiku_display_async.c $(TIKUOS_ROOT)/interfaces/display/tiku_display.h $(TIKUOS_ROOT)/interfaces/display/tiku_display_async.h | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -I$(TIKUOS_ROOT) $(filter %.c,$^) -o $@
.PHONY: display-test
display-test: $(BUILD)/test-display-async $(BUILD)/test-display-s31 $(BUILD)/test-display-binding $(BUILD)/test-owner-schedule $(BUILD)/test-owner-schedule-threads $(BUILD)/test-display-ra8p1
	$(BUILD)/test-display-async
	$(BUILD)/test-display-s31
	$(BUILD)/test-display-binding
	$(BUILD)/test-owner-schedule
	$(BUILD)/test-owner-schedule-threads
	$(BUILD)/test-display-ra8p1

$(BUILD)/test-display-ra8p1: tests/tikuos/test_ra8p1_display.c platform/tikuos/ra8p1_display.c $(TIKUOS_ROOT)/arch/ra8p1/tiku_drw_arch.c $(TIKUOS_ROOT)/arch/ra8p1/tiku_drw_arch.h $(TIKUOS_ROOT)/arch/ra8p1/tiku_ra8p1_regs.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DPLATFORM_RA8P1=1 -DTIKU_BOARD_EK_RA8P1=1 -DTIKU_HAS_DRW=1 -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_LCD_ENABLE=1 tests/tikuos/test_ra8p1_display.c platform/tikuos/ra8p1_display.c -o $@

$(BUILD)/test-owner-schedule $(BUILD)/test-owner-schedule-threads: tests/tikuos/test_owner_schedule.c platform/tikuos/bindings.c platform/tikuos/runtime.h platform/tikuos/boot.h $(TIKUOS_ROOT)/kernel/process/tiku_process.c $(TIKUOS_ROOT)/kernel/timers/tiku_timer.c mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -DSURFACE_LCD_ENABLE=1 -DTIKU_CLOCK_ARCH_SECOND=128 -DTIKU_THREADS_ENABLE=$(if $(filter %-threads,$@),1,0) -include $(BENCH)/include/tiku.h -Iplatform/tikuos -I$(TIKUOS_ROOT) -ffunction-sections -fdata-sections $(filter %.c,$^) -Wl,--gc-sections -o $@

$(BUILD)/test-display-binding: tests/tikuos/test_display_binding.c platform/tikuos/display.c platform/tikuos/display.h platform/tikuos/runtime.h $(TIKUOS_ROOT)/interfaces/display/tiku_display.h mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -Iplatform/tikuos -I$(TIKUOS_ROOT) tests/tikuos/test_display_binding.c platform/tikuos/display.c -o $@

$(BUILD)/test-display-s31: tests/tikuos/test_display_s31.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_display_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_display_arch.h $(TIKUOS_ROOT)/arch/esp32s31/tiku_lcdcam_arch.c $(TIKUOS_ROOT)/interfaces/display/tiku_display.c $(TIKUOS_ROOT)/interfaces/display/tiku_display_async.c $(TIKUOS_ROOT)/interfaces/display/tiku_display.h $(TIKUOS_ROOT)/interfaces/display/tiku_display_async.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -ffunction-sections -fdata-sections tests/tikuos/test_display_s31.c $(TIKUOS_ROOT)/interfaces/display/tiku_display.c $(TIKUOS_ROOT)/interfaces/display/tiku_display_async.c -Wl,--gc-sections -o $@

$(BUILD)/test-input-binding: tests/tikuos/test_input_binding.c platform/tikuos/input.c $(TIKUOS_ROOT)/interfaces/input/tiku_touch_gt1151.c $(TIKUOS_ROOT)/drivers/input/gt1151/tiku_drv_input_gt1151.c $(HEADERS) $(TIKUOS_ROOT)/interfaces/input/tiku_touch.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -Iplatform/tikuos $(filter %.c,$^) -o $@
.PHONY: input-test
input-test: $(BUILD)/test-i2c-budget $(BUILD)/test-input-binding
	$(BUILD)/test-input-binding
	$(BUILD)/test-i2c-budget

MEDIA_CORE := $(TIKUOS_ROOT)/compat/posix/tiku_posix_media_io.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_copy.c $(TIKUOS_ROOT)/services/storage/tiku_media_store.c $(TIKUOS_ROOT)/services/storage/tiku_media_async.c $(TIKUOS_ROOT)/services/storage/tiku_media_mutation.c
$(BUILD)/test-media: tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.h $(TIKUOS_ROOT)/services/storage/tiku_media_store.h $(TIKUOS_ROOT)/services/storage/tiku_media_async.h $(TIKUOS_ROOT)/services/storage/tiku_media_card.h $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_query.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter %.c,$^) $(SDK_LIBRARIES) -o $@
.PHONY: media-test
media-test: $(BUILD)/test-media $(BUILD)/test-media-transfer-browser $(BUILD)/test-posix-card $(BUILD)/test-posix-card-fat
	$(BUILD)/test-media
	$(BUILD)/test-media-transfer-browser
	$(BUILD)/test-posix-card
	$(BUILD)/test-posix-card-fat

# The desktop's file layer writing to the card: desktop/posix.c built as for
# test-posix-layer, over the real bridge, media service and MFS on a RAM disk
# (tests/tikuos/card_fixture.c), both under the address sanitizer.
CARD_FIXTURE_FLAGS := -std=gnu11 -Wall -Wextra -Werror -O1 -g -fno-omit-frame-pointer \
    -fsanitize=address,undefined -DTIKU_MEDIA_DIRECTORIES_ENABLE=0 -DTIKU_MEDIA_NAMES_ENABLE=1 \
    -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT)
$(BUILD)/test-posix-card: tests/test_posix_card.c desktop/posix.c $(MEDIA_CLIENT) $(MEDIA_HEADERS) desktop/bridge.h desktop/bridge_os.h \
    tests/tikuos/card_fixture.c tests/tikuos/card_fixture.h platform/tikuos/media_io.c platform/tikuos/media_io.h \
    $(MEDIA_CORE) $(wildcard tests/posix_host/*.h) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(CARD_FIXTURE_FLAGS) -c tests/tikuos/card_fixture.c -o $(BUILD)/card-fixture.o
	$(CC) $(CARD_FIXTURE_FLAGS) -c platform/tikuos/media_io.c -o $(BUILD)/card-media-io.o
	$(foreach f,$(MEDIA_CORE),$(CC) $(CARD_FIXTURE_FLAGS) -c $(f) -o $(BUILD)/card-$(notdir $(f:.c=.o)) &&) true
	$(CC) $(POSIX_LAYER_FLAGS) -DSURFACE_APP_PROCESSES=1 -DTIKU_SHELL_PACKAGE_HOST=1 -Wl,--wrap=calloc -Itests tests/test_posix_card.c desktop/posix.c $(MEDIA_CLIENT) $(BUILD)/card-fixture.o \
	    $(BUILD)/card-media-io.o $(foreach f,$(MEDIA_CORE),$(BUILD)/card-$(notdir $(f:.c=.o))) -o $@

# The same layer over a FAT32 card: the P4X's bridge and TikuOS's FAT32
# client, over a volume in memory (tests/tikuos/card_fat_fixture.c).
CARD_FAT_CORE := $(TIKUOS_ROOT)/compat/posix/tiku_posix_fat.c $(TIKUOS_ROOT)/kernel/fs/tiku_fat.c
CARD_FAT_FLAGS := -std=gnu11 -Wall -Wextra -Werror -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
    -DSURFACE_CARD_FAT=1 -DTIKU_POSIX_MEDIA_NAME=192u -Iplatform/tikuos -Idesktop -I$(TIKUOS_ROOT)
$(BUILD)/test-posix-card-fat: tests/test_posix_card_fat.c desktop/posix.c $(MEDIA_CLIENT) $(MEDIA_HEADERS) desktop/bridge.h \
    tests/tikuos/card_fat_fixture.c tests/tikuos/card_fat_fixture.h tests/tikuos/fat_image.h platform/tikuos/p4x_card.c \
    platform/tikuos/media_io.h $(CARD_FAT_CORE) $(CARD_FAT_CORE:.c=.h) $(TIKUOS_ROOT)/services/storage/tiku_sd_volume.h \
    $(wildcard tests/posix_host/*.h) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(CARD_FAT_FLAGS) -c tests/tikuos/card_fat_fixture.c -o $(BUILD)/card-fat-fixture.o
	$(foreach f,$(CARD_FAT_CORE),$(CC) $(CARD_FAT_FLAGS) -c $(f) -o $(BUILD)/card-fat-$(notdir $(f:.c=.o)) &&) true
	$(CC) $(POSIX_LAYER_FLAGS) -DTIKU_POSIX_MEDIA_NAME=192u -Itests tests/test_posix_card_fat.c desktop/posix.c $(MEDIA_CLIENT) \
	    $(BUILD)/card-fat-fixture.o $(foreach f,$(CARD_FAT_CORE),$(BUILD)/card-fat-$(notdir $(f:.c=.o))) -o $@

$(BUILD)/test-media-transfer-browser: tests/tikuos/test_media_transfer_browser.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(TIKUOS_ROOT)/services/storage/tiku_media_transfer.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer.h $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@

$(BUILD)/test-i2c-budget: tests/tikuos/test_i2c_budget.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_i2c_arch.c | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -ffunction-sections -fdata-sections $< -Wl,--gc-sections -o $@

$(BUILD)/test-spi-async: tests/tikuos/test_spi_async.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_spi_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_spi_arch.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -ffunction-sections -fdata-sections $< -Wl,--gc-sections -o $@
$(BUILD)/test-sd-async: tests/tikuos/test_sd_async.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_sdcard_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_sdcard_arch.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -ffunction-sections -fdata-sections $< -Wl,--gc-sections -o $@
.PHONY: transport-test
transport-test: $(BUILD)/test-spi-async $(BUILD)/test-sd-async $(BUILD)/test-media-transport
	$(BUILD)/test-spi-async
	$(BUILD)/test-sd-async
	$(BUILD)/test-media-transport

$(BUILD)/test-media-transport: tests/tikuos/test_media_transport.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_mfs_block_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_mfs_block_arch.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -ffunction-sections -fdata-sections $< -Wl,--gc-sections -o $@

SETTINGS_CORE := platform/tikuos/runtime.c platform/tikuos/presentation.c platform/tikuos/media.c platform/tikuos/settings_io.c $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.c
SETTINGS_FLAGS := -DTIKU_TFS_ASYNC_ENABLE=1 -DTIKU_S31_STORAGE_ASYNC_ENABLE=1 -DTIKU_TFS_MAX_SLOTS=512 -DTIKU_TFS_MIN_SLOTS=256 -DTIKU_TFS_SLOT_DATA=4092 -DTIKU_TFS_SECT=4096
$(BUILD)/test-settings-store: tests/test_runtime_lcd.c tests/tikuos/test_settings_store.c tests/heap_trap.c $(SETTINGS_CORE) $(PRODUCT) $(HEADERS) $(LIBS) $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.h $(TIKUOS_ROOT)/kernel/fs/tiku_nvm_backend.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) $(SETTINGS_FLAGS) -DSURFACE_LCD_ENABLE=1 -DSURFACE_SETTINGS_REAL_TFS=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: settings-test
settings-test: $(BUILD)/test-settings-store
	$(BUILD)/test-settings-store

TFS_ASYNC_CORE := $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.c
TFS_ASYNC_HEADERS := $(TIKUOS_ROOT)/kernel/fs/tiku_tfs_async.h $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.h $(TIKUOS_ROOT)/kernel/fs/tiku_nvm_backend.h
$(BUILD)/test-tfs-async $(BUILD)/test-tfs-async-rotate: tests/tikuos/test_tfs_async.c $(TFS_ASYNC_CORE) $(TFS_ASYNC_HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) $(SETTINGS_FLAGS) -DTIKU_TFS_ASYNC_ENABLE=1 -DTIKU_TFS_HOLD_ENABLE=1 -DTIKU_TFS_ROTATE=$(if $(filter %-rotate,$@),1,0) -I$(TIKUOS_ROOT) $(filter %.c,$^) -o $@
.PHONY: storage-write-test
storage-write-test: $(BUILD)/test-tfs-async $(BUILD)/test-tfs-async-rotate
	$(BUILD)/test-tfs-async
	$(BUILD)/test-tfs-async-rotate

$(BUILD)/test-flash-slice: tests/tikuos/test_flash_slice.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_async_io.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_async.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) $< -o $@
.PHONY: nvm-backend-test
nvm-backend-test: $(BUILD)/test-flash-slice $(BUILD)/test-nvm-backend
	$(BUILD)/test-flash-slice
	$(BUILD)/test-nvm-backend

$(BUILD)/test-nvm-backend: tests/tikuos/test_nvm_backend.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_async.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) $< -o $@

$(BUILD)/test-settings-nvm: tests/tikuos/test_settings_nvm.c tests/tikuos/test_nvm_backend.c platform/tikuos/settings_io.c $(TFS_ASYNC_CORE) $(TFS_ASYNC_HEADERS) $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_async.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) $(SETTINGS_FLAGS) -Iplatform/tikuos tests/tikuos/test_settings_nvm.c platform/tikuos/settings_io.c $(TFS_ASYNC_CORE) -o $@
.PHONY: settings-nvm-test
settings-nvm-test: $(BUILD)/test-settings-nvm
	$(BUILD)/test-settings-nvm

TRANSFER_STATUS_CORE := $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_copy.c $(TIKUOS_ROOT)/services/storage/tiku_media_store.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer.c
$(BUILD)/test-transfer-status: tests/tikuos/test_transfer_status.c $(TRANSFER_STATUS_CORE) $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_server.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_server.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -include $(BENCH)/include/tiku.h -DTIKU_KITS_NET_TCP_ENABLE=1 -DTIKU_MEDIA_TRANSFER_STATUS_ENABLE=1 $< $(TRANSFER_STATUS_CORE) -o $@
$(BUILD)/test-services-binding: tests/tikuos/test_services_binding.c platform/tikuos/services.c platform/tikuos/services.h platform/tikuos/runtime.h $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_server.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DTIKU_WIRELESS_OBSERVE_ENABLE=1 -Iplatform/tikuos $(filter %.c,$^) -o $@
.PHONY: services-test
services-test: $(BUILD)/test-transfer-status $(BUILD)/test-services-binding
	$(BUILD)/test-transfer-status
	$(BUILD)/test-services-binding
	$(BUILD)/test-radio-observation

$(BUILD)/test-radio-observation: tests/tikuos/test_radio_observation.c platform/tikuos/services.c $(TIKUOS_ROOT)/drivers/wifi/esp/tiku_drv_wifi_esp.c $(TIKUOS_ROOT)/interfaces/wireless/tiku_wireless.h mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter $(CFLAGS) -include $(BENCH)/include/tiku.h -I$(TIKUOS_ROOT) -I$(BENCH)/include -DTIKU_WIRELESS_OBSERVE_ENABLE=1 -Iplatform/tikuos -ffunction-sections -fdata-sections $< platform/tikuos/services.c -Wl,--gc-sections -o $@
services-test: $(BUILD)/test-radio-observation

# The radio's process and its stream with the kernel's resolver, over a
# made-up UDP and TCP. The stream's statics are in a section of their own,
# which the test clears as the desktop's first start does.
RADIO_LINK_SOURCES := tests/tikuos/test_radio_link.c platform/tikuos/lookup.c \
    desktop/browser_http.c desktop/browser_filter.c $(TIKUOS_ROOT)/tikukits/net/ipv4/tiku_kits_net_dns.c
RADIO_LINK_FLAGS := -std=gnu11 -Wall -Wextra -Werror $(CFLAGS) -fsanitize=address,undefined \
    -include $(BENCH)/include/tiku.h -DTIKU_TEST_HOST=1 -DTIKU_CLOCK_ARCH_SECOND=128u -I$(TIKUOS_ROOT) \
    -I$(BENCH)/include -Idesktop \
    -Iplatform/tikuos -Iproduct/include $(addprefix -Ifoundation/kits/,support application)
$(BUILD)/radio-stream-cleared.o: desktop/radio_stream.c desktop/radio_stream.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(RADIO_LINK_FLAGS) -c $< -o $@
	objcopy --rename-section .bss=desktop_statics $@
$(BUILD)/test-radio-link: $(RADIO_LINK_SOURCES) $(BUILD)/radio-stream-cleared.o platform/tikuos/radio_link.c \
    platform/tikuos/lookup.h desktop/radio_stream.h platform/tikuos/sync_service.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(RADIO_LINK_FLAGS) $(RADIO_LINK_SOURCES) $(BUILD)/radio-stream-cleared.o -o $@
.PHONY: radio-link-test
radio-link-test: $(BUILD)/test-radio-link
	$(BUILD)/test-radio-link
services-test: radio-link-test

$(BUILD)/test-transfer-control: tests/tikuos/test_transfer_control.c $(TRANSFER_STATUS_CORE) $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_control.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_control.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -include $(BENCH)/include/tiku.h $< $(TRANSFER_STATUS_CORE) -o $@
$(BUILD)/test-transfer-control-names: tests/tikuos/test_transfer_control.c $(TRANSFER_STATUS_CORE) $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_control.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_control.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -include $(BENCH)/include/tiku.h -DTIKU_MEDIA_NAMES_ENABLE=1 $< $(TRANSFER_STATUS_CORE) -o $@
.PHONY: transfer-control-test
transfer-control-test: $(BUILD)/test-transfer-control $(BUILD)/test-transfer-control-names
	$(BUILD)/test-transfer-control
	$(BUILD)/test-transfer-control-names
services-test: transfer-control-test

$(BUILD)/test-media-rename $(BUILD)/test-media-rename-names: tests/tikuos/test_media_rename.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.h $(TIKUOS_ROOT)/services/storage/tiku_media_store.c $(TIKUOS_ROOT)/services/storage/tiku_media_store.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -DTIKU_MEDIA_NAMES_ENABLE=$(if $(filter %-names,$@),1,0) $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-rename-test
media-rename-test: $(BUILD)/test-media-rename $(BUILD)/test-media-rename-names
	$(BUILD)/test-media-rename
	$(BUILD)/test-media-rename-names
media-test: media-rename-test

-include $(BUILD)/test-media-rename.d $(BUILD)/test-media-rename-names.d

$(BUILD)/test-media-checkpoint: tests/tikuos/test_media_checkpoint.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_checkpoint.h $(TIKUOS_ROOT)/services/storage/tiku_media_checkpoint.c $(TIKUOS_ROOT)/services/storage/tiku_media_checkpoint.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-checkpoint-test
media-checkpoint-test: $(BUILD)/test-media-checkpoint
	$(BUILD)/test-media-checkpoint
media-test: media-checkpoint-test
-include $(BUILD)/test-media-checkpoint.d

$(BUILD)/test-media-mutation: tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-mutation-test
media-mutation-test: $(BUILD)/test-media-mutation
	$(BUILD)/test-media-mutation
	$(BUILD)/test-media-mutation-queue
media-test: media-mutation-test
-include $(BUILD)/test-media-mutation.d

$(BUILD)/test-media-mutation-queue: tests/tikuos/test_media_mutation_queue.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/services/storage/tiku_media_mutation.c $(TIKUOS_ROOT)/services/storage/tiku_media_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
media-mutation-test: $(BUILD)/test-media-mutation-queue
-include $(BUILD)/test-media-mutation-queue.d

$(BUILD)/test-media-card-mutation: tests/tikuos/test_media_card_mutation.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/services/storage/tiku_media_card.c $(TIKUOS_ROOT)/services/storage/tiku_media_mutation.c $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -ffunction-sections -fdata-sections $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -Wl,--gc-sections -o $@
.PHONY: media-card-mutation-test
media-card-mutation-test: $(BUILD)/test-media-card-mutation
	$(BUILD)/test-media-card-mutation
media-test: media-card-mutation-test
-include $(BUILD)/test-media-card-mutation.d

$(BUILD)/test-media-replace: tests/tikuos/test_media_replace.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-replace-test
media-replace-test: $(BUILD)/test-media-replace
	$(BUILD)/test-media-replace
media-test: media-replace-test
-include $(BUILD)/test-media-replace.d

$(BUILD)/test-media-discard: tests/tikuos/test_media_discard.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-discard-test
media-discard-test: $(BUILD)/test-media-discard
	$(BUILD)/test-media-discard
media-test: media-discard-test
-include $(BUILD)/test-media-discard.d

$(BUILD)/test-media-discard-directories: tests/tikuos/test_media_discard.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-discard-directories-test
media-discard-directories-test: $(BUILD)/test-media-discard-directories
	$(BUILD)/test-media-discard-directories
media-test: media-discard-directories-test
-include $(BUILD)/test-media-discard-directories.d

ifeq ($(SURFACE_EDITOR),1)
$(BUILD)/test-editor: tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: editor-test
editor-test: $(BUILD)/test-editor
	$(BUILD)/test-editor
endif

$(BUILD)/test-console: tests/tikuos/test_console.c platform/tikuos/console_io.c platform/tikuos/console_io.h | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter %.c,$^) -o $@
.PHONY: console-test
console-test: $(BUILD)/test-console

$(BUILD)/test-console-shell: tests/tikuos/test_console_shell.c tests/tikuos/console_uart_fixture.h platform/tikuos/console_io.c $(TIKUOS_ROOT)/shell/tiku_shell_parser.c $(TIKUOS_ROOT)/shell/tiku_shell_io.c $(TIKUOS_ROOT)/shell/commands/tiku_shell_cmd_echo.c | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DTIKU_SHELL_ALIASES_ENABLE=0 -include tests/tikuos/console_uart_fixture.h -Iplatform/tikuos $(filter %.c,$^) -o $@
$(BUILD)/test-terminal-io: tests/tikuos/test_terminal_io.c platform/tikuos/terminal_io.c platform/tikuos/console_io.h desktop/terminal.h | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -DTIKU_SHELL_ENABLE=1 -include $(BENCH)/include/tiku.h -Idesktop -Iplatform/tikuos -I$(TIKUOS_ROOT) tests/tikuos/test_terminal_io.c platform/tikuos/terminal_io.c -o $@
console-test: $(BUILD)/test-console-shell $(BUILD)/test-terminal-io
	$(BUILD)/test-console
	$(BUILD)/test-console-shell
	$(BUILD)/test-terminal-io

# The kernel shell's line editor and read and write commands, the console
# service and the kernel scheduler and VFS, under the Terminal's console
# capture, built with ASan and UBSan.  The VFS is built from source here
# because the host hooks object brings its own process posts.
CAPTURE_SRC := tests/tikuos/test_console_capture.c platform/tikuos/console_io.c platform/tikuos/terminal_io.c \
    $(addprefix $(TIKUOS_ROOT)/,shell/tiku_shell.c shell/tiku_shell_parser.c shell/tiku_shell_io.c \
    shell/tiku_shell_cwd.c shell/commands/tiku_shell_cmd_read.c shell/commands/tiku_shell_cmd_write.c \
    services/console/tiku_console.c kernel/process/tiku_process.c kernel/timers/tiku_timer.c kernel/vfs/tiku_vfs.c)
$(BUILD)/test-console-capture: $(CAPTURE_SRC) tests/tikuos/shell_host_config.h tests/tikuos/console_uart_fixture.h \
        platform/tikuos/console_io.h desktop/terminal.h mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -fno-omit-frame-pointer -DTIKU_SHELL_ENABLE=1 -DTIKU_PROCESS_OBSERVERS_ENABLE=1 -DTIKU_CLOCK_ARCH_SECOND=128 \
	    -Dtiku_wdt_mode_t=int -Dtiku_wdt_clk_t=int -Dtiku_wdt_interval_t=int -include $(BENCH)/include/tiku.h \
	    -include tests/tikuos/shell_host_config.h -Idesktop -Iplatform/tikuos -I$(TIKUOS_ROOT) \
	    -ffunction-sections -fdata-sections $(CAPTURE_SRC) -Wl,--gc-sections -o $@
.PHONY: console-capture-test
console-capture-test: $(BUILD)/test-console-capture
	$<

ifeq ($(SURFACE_FILE_INFO),1)
$(BUILD)/test-file-information: tests/tikuos/test_file_information.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: file-information-test
file-information-test: $(BUILD)/test-file-information
	$(BUILD)/test-file-information
endif

$(BUILD)/test-basic-owned: tests/tikuos/test_basic_owned.c $(wildcard $(TIKUOS_ROOT)/basic/*.inl $(TIKUOS_ROOT)/basic/*.h) $(TIKUOS_ROOT)/basic/tiku_basic.c | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Wno-unused-function $(CFLAGS) -DTIKU_TEST_HOST=1 -DTIKU_BASIC_JOB_OWNER_ENABLE=1 -I$(TIKUOS_ROOT)/TikuBench/tests/host -I$(TIKUOS_ROOT) $< -o $@
.PHONY: basic-owned-test
basic-owned-test: $(BUILD)/test-basic-owned
	$(BUILD)/test-basic-owned

$(BUILD)/test-console-basic: tests/tikuos/test_console_basic.c tests/tikuos/test_console.c platform/tikuos/console_io.c platform/tikuos/console_io.h $(wildcard $(TIKUOS_ROOT)/basic/*.inl $(TIKUOS_ROOT)/basic/*.h) | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Wno-unused-function $(CFLAGS) -DSURFACE_BASIC=1 -DTIKU_SHELL_ENABLE=1 -DTIKU_BASIC_JOB_OWNER_ENABLE=1 -DTIKU_TEST_HOST=1 -Iplatform/tikuos -I$(TIKUOS_ROOT)/TikuBench/tests/host -I$(TIKUOS_ROOT) tests/tikuos/test_console_basic.c platform/tikuos/console_io.c -o $@
.PHONY: console-basic-test
console-basic-test: $(BUILD)/test-console-basic
	$(BUILD)/test-console-basic

$(BUILD)/test-device-io: tests/tikuos/test_device_io.c platform/tikuos/device_io.c platform/tikuos/device_io.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -Ishell -Iplatform/tikuos $(filter %.c %.o,$^) -o $@
.PHONY: device-io-test
device-io-test: $(BUILD)/test-device-io
	$(BUILD)/test-device-io

$(BUILD)/test-vfs-io: tests/tikuos/test_vfs_io.c platform/tikuos/vfs_io.c platform/tikuos/vfs_io.h shell/vfs_contract.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -Ishell -Iplatform/tikuos $(filter %.c %.o,$^) -o $@
.PHONY: vfs-io-test
vfs-io-test: $(BUILD)/test-vfs-io
	$(BUILD)/test-vfs-io

$(BUILD)/test-process-io: tests/tikuos/test_process_io.c platform/tikuos/process_io.c platform/tikuos/device_io.h shell/process_contract.h $(TIKUOS_ROOT)/kernel/process/tiku_process.c $(TIKUOS_ROOT)/kernel/timers/tiku_timer.c mk/tikuos-test.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -I$(TIKUOS_ROOT) -DTIKU_CLOCK_ARCH_SECOND=128 -include $(BENCH)/include/tiku.h -Ishell -Iplatform/tikuos -ffunction-sections -fdata-sections $(filter %.c,$^) -Wl,--gc-sections -o $@
.PHONY: process-io-test
process-io-test: $(BUILD)/test-process-io
	$(BUILD)/test-process-io

ifeq ($(SURFACE_READER),1)
$(BUILD)/test-reader-media: tests/tikuos/test_reader_media.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_editor.c tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: reader-media-test
reader-media-test: $(BUILD)/test-reader-media
	$(BUILD)/test-reader-media
endif

$(BUILD)/test-media-directories: tests/tikuos/test_media_directories.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-directories-test
media-directories-test: $(BUILD)/test-media-directories
	$(BUILD)/test-media-directories
-include $(BUILD)/test-media-directories.d

ifeq ($(SURFACE_DIRECTORIES),1)
$(BUILD)/test-tracker-directories: tests/tikuos/test_tracker_directories.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: tracker-directories-test
tracker-directories-test: $(BUILD)/test-tracker-directories
	$(BUILD)/test-tracker-directories
$(BUILD)/test-tracker-tree-copy: tests/tikuos/test_tracker_tree_copy.c tests/tikuos/test_tracker_directories.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_tracker_directories.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: tracker-tree-copy-test
tracker-tree-copy-test: $(BUILD)/test-tracker-tree-copy
	$(BUILD)/test-tracker-tree-copy
endif

$(BUILD)/test-media-subtrees: tests/tikuos/test_media_subtrees.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-subtrees-test
media-subtrees-test: $(BUILD)/test-media-subtrees
	$(BUILD)/test-media-subtrees
-include $(BUILD)/test-media-subtrees.d

$(BUILD)/test-media-tree-copy: tests/tikuos/test_media_tree_copy.c tests/tikuos/test_media_subtrees.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-tree-copy-test
media-tree-copy-test: $(BUILD)/test-media-tree-copy
	$(BUILD)/test-media-tree-copy
-include $(BUILD)/test-media-tree-copy.d

$(BUILD)/test-media-directory-upgrade: tests/tikuos/test_media_directory_upgrade.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-directory-upgrade-test
media-directory-upgrade-test: $(BUILD)/test-media-directory-upgrade
	$(BUILD)/test-media-directory-upgrade
-include $(BUILD)/test-media-directory-upgrade.d

ifeq ($(SURFACE_DIRECTORIES),1)
$(BUILD)/test-tracker-directory-upgrade: tests/tikuos/test_tracker_directory_upgrade.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: tracker-directory-upgrade-test
tracker-directory-upgrade-test: $(BUILD)/test-tracker-directory-upgrade
	$(BUILD)/test-tracker-directory-upgrade
endif

$(BUILD)/test-media-card-capacity: tests/tikuos/test_media_card_mutation.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(TIKUOS_ROOT)/services/storage/tiku_media_card.c platform/tikuos/media_io.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -MMD -MP -ffunction-sections -fdata-sections $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -Wl,--gc-sections -o $@
.PHONY: media-card-capacity-test
media-card-capacity-test: $(BUILD)/test-media-card-capacity
	$(BUILD)/test-media-card-capacity
-include $(BUILD)/test-media-card-capacity.d

ifeq ($(SURFACE_HEX),1)
$(BUILD)/test-hex-media: tests/tikuos/test_hex.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: hex-media-test
hex-media-test: $(BUILD)/test-hex-media
	$(BUILD)/test-hex-media
endif

ifeq ($(SURFACE_DOCUMENTS),1)
$(BUILD)/test-documents: tests/tikuos/test_documents.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: documents-test
documents-test: $(BUILD)/test-documents
	$(BUILD)/test-documents
endif

ifeq ($(SURFACE_EDITOR)$(SURFACE_BASIC),11)
$(BUILD)/test-editor-search: tests/tikuos/test_editor_search.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -Wl,--wrap=tiku_pool_allocator -o $@
.PHONY: editor-search-test
editor-search-test: $(BUILD)/test-editor-search
	$(BUILD)/test-editor-search
endif

ifeq ($(SURFACE_PREFERENCES),1)
$(BUILD)/test-preferences: tests/tikuos/test_preferences.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: preferences-test
preferences-test: $(BUILD)/test-preferences
	$(BUILD)/test-preferences
endif

$(BUILD)/test-preferences-nvm: tests/tikuos/test_settings_nvm.c tests/tikuos/test_nvm_backend.c platform/tikuos/settings_io.c $(TFS_ASYNC_CORE) $(TFS_ASYNC_HEADERS) $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_arch.c $(TIKUOS_ROOT)/arch/esp32s31/tiku_storage_async.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) $(SETTINGS_FLAGS) -DSURFACE_PREFERENCES_NVM=1 -Iplatform/tikuos tests/tikuos/test_settings_nvm.c platform/tikuos/settings_io.c $(TFS_ASYNC_CORE) -o $@
.PHONY: preferences-nvm-test
preferences-nvm-test: $(BUILD)/test-preferences-nvm
	$(BUILD)/test-preferences-nvm

ifeq ($(SURFACE_HEX),1)
$(BUILD)/test-hex-keyboard: tests/tikuos/test_hex_keyboard.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: hex-keyboard-test
hex-keyboard-test: $(BUILD)/test-hex-keyboard
	$(BUILD)/test-hex-keyboard
endif

ifeq ($(SURFACE_DIFF),1)
$(BUILD)/test-diff: tests/tikuos/test_diff.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: diff-test
diff-test: $(BUILD)/test-diff
	$(BUILD)/test-diff
endif

$(BUILD)/test-media-stream: tests/tikuos/test_media_stream.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs_mutation.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-stream-test
media-stream-test: $(BUILD)/test-media-stream $(BUILD)/test-media-stream-queue
	$(BUILD)/test-media-stream
	$(BUILD)/test-media-stream-queue
media-test: media-stream-test
-include $(BUILD)/test-media-stream.d

$(BUILD)/test-media-stream-queue: tests/tikuos/test_media_stream_queue.c tests/tikuos/test_media_mutation_queue.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/services/storage/tiku_media_mutation.c $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
-include $(BUILD)/test-media-stream-queue.d

$(BUILD)/test-media-transfer-async: tests/tikuos/test_media_transfer_async.c tests/tikuos/test_media_mutation_queue.c tests/tikuos/test_media_mutation.c $(BENCH)/test_mfs.c $(TIKUOS_ROOT)/kernel/fs/tiku_mfs.c $(TIKUOS_ROOT)/services/storage/tiku_media_mutation.c $(TIKUOS_ROOT)/services/storage/tiku_media_store.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_async.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_async.h $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: media-transfer-async-test
media-transfer-async-test: $(BUILD)/test-media-transfer-async
	$(BUILD)/test-media-transfer-async
media-test: media-transfer-async-test
-include $(BUILD)/test-media-transfer-async.d

$(BUILD)/test-transfer-control-async: tests/tikuos/test_transfer_control.c $(TRANSFER_STATUS_CORE) $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_control.c $(TIKUOS_ROOT)/services/storage/tiku_media_transfer_control.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -include $(BENCH)/include/tiku.h -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 $< $(TRANSFER_STATUS_CORE) -o $@
.PHONY: transfer-control-async-test
transfer-control-async-test: $(BUILD)/test-transfer-control-async
	$(BUILD)/test-transfer-control-async
services-test: transfer-control-async-test

$(BUILD)/test-tcp-deferred: tests/tikuos/test_tcp_deferred.c $(TIKUOS_ROOT)/tikukits/net/ipv4/tiku_kits_net_tcp.c $(TIKUOS_ROOT)/tikukits/net/ipv4/tiku_kits_net_tcp.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -ffunction-sections -fdata-sections $< -Wl,--gc-sections -o $@
.PHONY: tcp-deferred-test
tcp-deferred-test: $(BUILD)/test-tcp-deferred
	$(BUILD)/test-tcp-deferred
-include $(BUILD)/test-tcp-deferred.d

$(BUILD)/test-transfer-listener: tests/tikuos/test_transfer_listener.c tests/tikuos/test_media_transfer_async.c $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP $< $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -o $@
.PHONY: transfer-listener-test
transfer-listener-test: $(BUILD)/test-transfer-listener
	$(BUILD)/test-transfer-listener
media-test: transfer-listener-test
-include $(BUILD)/test-transfer-listener.d

$(BUILD)/transfer-tcp-fixture.o: tests/tikuos/transfer_tcp_fixture.c tests/tikuos/transfer_tcp_fixture.h tests/tikuos/test_tcp_deferred.c mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -ffunction-sections -fdata-sections -c $< -o $@
$(BUILD)/test-transfer-tcp: tests/tikuos/test_transfer_tcp.c tests/tikuos/transfer_tcp_fixture.h $(BUILD)/transfer-tcp-fixture.o $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -ffunction-sections -fdata-sections $< $(BUILD)/transfer-tcp-fixture.o $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -Wl,--gc-sections -o $@
.PHONY: transfer-tcp-test
transfer-tcp-test: $(BUILD)/test-transfer-tcp
	$(BUILD)/test-transfer-tcp
media-test: transfer-tcp-test
-include $(BUILD)/test-transfer-tcp.d $(BUILD)/transfer-tcp-fixture.d

$(BUILD)/test-transfer-service: tests/tikuos/test_transfer_service.c tests/tikuos/transfer_tcp_fixture.h $(BUILD)/transfer-tcp-fixture.o $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -MMD -MP -ffunction-sections -fdata-sections $< $(BUILD)/transfer-tcp-fixture.o $(BUILD)/vfs.o $(BUILD)/vfs-hooks.o -Wl,--gc-sections -o $@
.PHONY: transfer-service-test
transfer-service-test: $(BUILD)/test-transfer-service
	$(BUILD)/test-transfer-service
media-test: transfer-service-test
-include $(BUILD)/test-transfer-service.d

$(BUILD)/test-transfer-binding: tests/tikuos/test_transfer_binding.c platform/tikuos/services.c platform/tikuos/services.h mk/tikuos-test.mk | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DSURFACE_TRANSFERS=1 -DTIKU_WIRELESS_OBSERVE_ENABLE=1 -Iplatform/tikuos tests/tikuos/test_transfer_binding.c platform/tikuos/services.c -o $@
.PHONY: transfer-binding-test
transfer-binding-test: $(BUILD)/test-transfer-binding
	$(BUILD)/test-transfer-binding
services-test: transfer-binding-test

ifeq ($(SURFACE_DIFF)$(SURFACE_DOCUMENTS),11)
$(BUILD)/test-tracker-diff: tests/tikuos/test_tracker_diff.c tests/tikuos/test_documents.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_documents.c tests/tikuos/test_media.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: tracker-diff-test
tracker-diff-test: $(BUILD)/test-tracker-diff
	$(BUILD)/test-tracker-diff
media-test: tracker-diff-test
endif

ifeq ($(SURFACE_NOTES),1)
$(BUILD)/test-note-io: tests/tikuos/test_note_io.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: note-io-test
note-io-test: $(BUILD)/test-note-io
	$(BUILD)/test-note-io
endif

ifeq ($(SURFACE_NOTES),1)
$(BUILD)/test-notes: tests/tikuos/test_notes.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: notes-test
notes-test: $(BUILD)/test-notes
	$(BUILD)/test-notes
endif

.PHONY: runtime-lcd-test
runtime-lcd-test: $(BUILD)/test-runtime-lcd
	$(BUILD)/test-runtime-lcd

ifeq ($(SURFACE_DIFF),1)
$(BUILD)/test-patch: tests/tikuos/test_patch.c tests/tikuos/test_diff.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_diff.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: patch-test
patch-test: $(BUILD)/test-patch
	$(BUILD)/test-patch
endif

ifeq ($(SURFACE_EDITOR_DOCUMENTS),1)
$(BUILD)/test-editor-documents: tests/tikuos/test_editor_documents.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: editor-documents-test
editor-documents-test: $(BUILD)/test-editor-documents
	$(BUILD)/test-editor-documents
endif

ifeq ($(SURFACE_EDITOR_LINES),1)
$(BUILD)/test-editor-lines: tests/tikuos/test_editor_lines.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: editor-lines-test
editor-lines-test: $(BUILD)/test-editor-lines
	$(BUILD)/test-editor-lines
endif

ifeq ($(SURFACE_EDITOR_LINES),1)
$(BUILD)/test-editor-indent: tests/tikuos/test_editor_indent.c tests/tikuos/test_editor_lines.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_editor_lines.c tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: editor-indent-test
editor-indent-test: $(BUILD)/test-editor-indent
	$(BUILD)/test-editor-indent
endif

ifeq ($(SURFACE_IMAGE),1)
$(BUILD)/test-image: tests/tikuos/test_image.c tests/tikuos/test_editor.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=$(SURFACE_DIRECTORIES) -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_editor.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -Wl,--wrap=tiku_picture -o $@
.PHONY: image-test
image-test: $(BUILD)/test-image
	$(BUILD)/test-image
endif

ifeq ($(SURFACE_DESKTOP),1)
$(BUILD)/test-desktop-media: tests/tikuos/test_desktop_media.c tests/tikuos/test_tracker_directories.c tests/tikuos/test_media.c platform/tikuos/media.c platform/tikuos/media_io.c $(MEDIA_CORE) $(HOST) $(PRODUCT) $(HEADERS) $(LIBS) mk/tikuos-test.mk | $(BUILD)
	$(CC) $(FLAGS) -DTIKU_MEDIA_DIRECTORIES_ENABLE=1 -DTIKU_MEDIA_NAMES_ENABLE=1 -DTIKU_MEDIA_ASYNC_ENABLE=1 -Iplatform/tikuos -I$(TIKUOS_ROOT) $(filter-out tests/tikuos/test_media.c tests/tikuos/test_tracker_directories.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -o $@
.PHONY: desktop-media-test
desktop-media-test: $(BUILD)/test-desktop-media
	$(BUILD)/test-desktop-media
endif

.PHONY: local-programs-test
local-programs-test: $(BUILD)/test-local-programs
	$(BUILD)/test-local-programs

$(BUILD)/test-local-programs: tests/tikuos/test_local_programs.c platform/tikuos/local_programs.c $(TIKUOS_ROOT)/services/link/tiku_link_local.c $(TIKUOS_ROOT)/services/link/tiku_link.c desktop/local_programs.h | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -include $(BENCH)/include/tiku.h -I$(TIKUOS_ROOT)/applications/board/gui -I$(TIKUOS_ROOT) $(filter %.c,$^) -o $@

.PHONY: desktop-requests-test
desktop-requests-test: $(BUILD)/test-desktop-requests $(BUILD)/test-desktop-requests-fat $(BUILD)/test-desktop-requests-plane
	$<
	$(BUILD)/test-desktop-requests-fat
	$(BUILD)/test-desktop-requests-plane
	python3 tests/tikuos/test_desktop_hash.py "$(TIKUOS_ROOT)"

DESKTOP_REQUESTS := tests/tikuos/test_desktop_requests.c desktop/host.c desktop/gesture.c desktop/mouse_motion.c shell/settings.c
DESKTOP_REQUESTS_BUILD = $(CC) $(MEDIA_INCLUDES) -std=gnu11 -Wall -Wextra -Werror $(CFLAGS) -ffunction-sections -fdata-sections \
    -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_DESKTOP=1 -DSURFACE_LCD_ENABLE=1 -DTIKU_WORK_WORKERS=4 \
    -I$(SDK_ROOT)/include -Ifoundation/packages/shell/system/deskbar -Ifoundation/packages/shell/system/shared/ui \
    $(addprefix -Ifoundation/kits/,storage support interface device) $(DESKTOP_REQUESTS) -Wl,--gc-sections -pthread -o $@
$(BUILD)/test-desktop-requests: $(DESKTOP_REQUESTS) desktop/runtime.c desktop/mouse.h desktop/bridge.h desktop/bridge_os.h | $(BUILD)
	$(DESKTOP_REQUESTS_BUILD)
# The same requests with a FAT32 card, whose files TikuOS's client reads.
$(BUILD)/test-desktop-requests-fat: $(DESKTOP_REQUESTS) desktop/runtime.c desktop/mouse.h desktop/bridge.h desktop/bridge_os.h \
    tests/tikuos/fat_image.h $(CARD_FAT_CORE) $(CARD_FAT_CORE:.c=.h) | $(BUILD)
	$(DESKTOP_REQUESTS_BUILD) -DSURFACE_CARD_FAT=1 -DTIKU_POSIX_MEDIA_NAME=192u $(CARD_FAT_CORE)
# And with three scanout buffers and the picture plane a video window asks for.
$(BUILD)/test-desktop-requests-plane: $(DESKTOP_REQUESTS) desktop/runtime.c desktop/mouse.h desktop/bridge.h desktop/bridge_os.h \
    platform/tikuos/presentation.h platform/tikuos/runtime.h tests/tikuos/fat_image.h $(CARD_FAT_CORE) $(CARD_FAT_CORE:.c=.h) | $(BUILD)
	$(DESKTOP_REQUESTS_BUILD) -DSURFACE_CARD_FAT=1 -DTIKU_POSIX_MEDIA_NAME=192u -DSURFACE_SCANOUT_BUFFERS=3u \
	    -DSURFACE_VIDEO=1 -DSURFACE_PLANE=1 $(CARD_FAT_CORE)

P4X_STORE_SRC := platform/tikuos/p4x_store.c $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.c
P4X_STORE_FLAGS := $(KERNEL_FLAGS) -DTIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD=1 -DTIKU_TFS_NAME_MAX=64 \
    -DTIKU_TFS_MIN_SLOTS=16 -DTIKU_TFS_MAX_SLOTS=4096 -DTIKU_TFS_SLOT_DATA=4092 -DTIKU_TFS_SECT=4096 \
    -Iplatform/tikuos -Idesktop -ffunction-sections -fdata-sections
$(BUILD)/p4x_packages.o: platform/tikuos/p4x_store.c platform/tikuos/p4x_store.h desktop/documents.h | $(BUILD)
	$(CC) $(P4X_STORE_FLAGS) -DSURFACE_P4X_PACKAGE_STORE=1 -c $< -o $@
$(BUILD)/test-p4x-store: tests/test_p4x_store.c $(P4X_STORE_SRC) $(BUILD)/p4x_packages.o platform/tikuos/p4x_store.h desktop/documents.h | $(BUILD)
	$(CC) $(P4X_STORE_FLAGS) $< $(P4X_STORE_SRC) $(BUILD)/p4x_packages.o -Wl,--gc-sections -o $@
.PHONY: p4x-store-test
p4x-store-test: $(BUILD)/test-p4x-store
	$<

$(BUILD)/test-basic-jobs $(BUILD)/test-basic-worker-jobs: tests/tikuos/test_basic_jobs.c tests/p4x/basic_job_consumer.c platform/tikuos/editor_basic.c desktop/editor_basic.h product/include/tiku_app_basic.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -D_DEFAULT_SOURCE -DTIKU_THREADS_ENABLE=1 -DTIKU_BASIC_JOB_OWNER_ENABLE=1 -DSURFACE_APP_JOBS=1 $(if $(filter %-worker-jobs,$@),-DSURFACE_APP_PROCESSES=1) -Idesktop -Iproduct/include $(filter %.c,$^) -o $@

.PHONY: basic-jobs-test
basic-jobs-test: $(BUILD)/test-basic-jobs $(BUILD)/test-basic-worker-jobs
	$(BUILD)/test-basic-jobs
	$(BUILD)/test-basic-worker-jobs

module_includes := -Iplatform/tikuos -Iproduct/sdk $(addprefix -Ifoundation/kits/,application interface support)
module_sources := tests/p4x/test_module_lifetime.c platform/tikuos/app_module.c
$(BUILD)/test-module-lifetime: $(module_sources) platform/tikuos/app_module.h platform/tikuos/app_descriptor.h product/sdk/app_exports.h | $(BUILD)
	$(CC) -I$(TIKUOS_ROOT) -include $(BENCH)/include/tiku.h $(KERNEL_FLAGS) $(module_includes) $(module_sources) -o $@

.PHONY: module-lifetime-test
module-lifetime-test: $(BUILD)/test-module-lifetime
	$<

# The crypto kit's hashes, MACs and ciphers are names for kernel/crypto; the
# random generator and the keys made with it need an entropy source.
catalog_sources := $(filter-out %_random.c %_keys.c,$(wildcard $(TIKUOS_ROOT)/kernel/crypto/*.c $(TIKUOS_ROOT)/kernel/crypto/sw/*.c)) \
    tests/p4x/test_app_catalog.c platform/tikuos/app_catalog.c platform/tikuos/app_package.c \
    platform/tikuos/app_module.c foundation/kits/support/tiku_manifest.c $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.c \
    $(TIKUOS_ROOT)/tikukits/crypto/sha256/tiku_kits_crypto_sha256.c
$(BUILD)/test-app-catalog: $(catalog_sources) platform/tikuos/app_catalog.h platform/tikuos/app_package.h \
        platform/tikuos/app_module.h foundation/kits/support/tiku_manifest_parse.inl | $(BUILD)
	$(CC) -I$(TIKUOS_ROOT) -include $(BENCH)/include/tiku.h $(KERNEL_FLAGS) $(module_includes) \
	    -DTIKU_TFS_NAME_MAX=64 -DTIKU_TFS_MIN_SLOTS=16 -DTIKU_TFS_MAX_SLOTS=4096 -DTIKU_TFS_SLOT_DATA=4092 \
	    -DTIKU_TFS_SECT=4096 $(catalog_sources) -o $@

.PHONY: module-catalog-test
module-catalog-test: $(BUILD)/test-app-catalog
	$<

fixture_sources := tests/p4x/test_fixture_source.c platform/tikuos/fixture_source.c
$(BUILD)/test-fixture-source: $(fixture_sources) platform/tikuos/fixture_source.h product/include/tiku_app_http.h | $(BUILD)
	$(CC) -I$(TIKUOS_ROOT) -include $(BENCH)/include/tiku.h $(KERNEL_FLAGS) -Iplatform/tikuos -Iproduct/include \
	    $(fixture_sources) -o $@

.PHONY: fixture-source-test
fixture-source-test: $(BUILD)/test-fixture-source
	$<

module_file_sources := tests/p4x/test_app_file.c platform/tikuos/app_file.c $(TIKUOS_ROOT)/kernel/fs/tiku_tfs.c
$(BUILD)/test-app-file: $(module_file_sources) platform/tikuos/app_module.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -DTIKU_TFS_HOLD_ENABLE=1 -Iplatform/tikuos $(module_file_sources) -o $@

.PHONY: module-file-test
module-file-test: $(BUILD)/test-app-file
	$<

.PHONY: module-package-test
module-package-test: $(BUILD)/test-app-package
	$<
$(BUILD)/test-app-package: tests/p4x/test_app_package.c platform/tikuos/app_package.c \
        foundation/kits/support/tiku_manifest.c foundation/kits/support/tiku_manifest_parse.inl platform/tikuos/app_package.h foundation/kits/support/tiku_manifest.h | $(BUILD)
	$(CC) $(KERNEL_FLAGS) -Iplatform/tikuos -Ifoundation/kits/support $(filter %.c,$^) -o $@

.PHONY: module-media-test
module-media-test: $(BUILD)/test-app-media
	$<
$(BUILD)/test-app-media: tests/tikuos/test_app_media.c tests/tikuos/card_fixture.c platform/tikuos/media_io.c \
        platform/tikuos/app_media.c platform/tikuos/app_package.c foundation/kits/support/tiku_manifest.c \
        $(TIKUOS_ROOT)/compat/posix/tiku_posix_media.c $(MEDIA_CORE) tests/tikuos/card_fixture.h \
        platform/tikuos/app_media.h platform/tikuos/app_package.h foundation/kits/support/tiku_manifest_parse.inl | $(BUILD)
	$(CC) $(CARD_FIXTURE_FLAGS) -D_DEFAULT_SOURCE -Ifoundation/kits/support -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) -Wl,--gc-sections -o $@
