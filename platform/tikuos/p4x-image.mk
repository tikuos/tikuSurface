#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# p4x-image.mk - P4X image build
#
# Builds the desktop image or a RAM image for qualification on the ESP32-P4X.
#
# SPDX-License-Identifier: Apache-2.0

# Build the P4X desktop or its RAM qualification image from a TikuOS checkout.
MCU := esp32p4
BOARD := esp32_p4x_function_ev_board
ifdef P4X_FLASH_BOOT
P4_PROFILE := p4x-psram
P4_PSRAM_APPLICATION_HEADER := tikuSurface/platform/tikuos/boot.h
TIKU_CPU_CORES ?= 2
ifeq ($(TIKU_CPU_CORES),2)
TIKU_THREADS_MAX ?= 16
SURFACE_WORK_WORKERS ?= 4
endif
else
MINIMAL := 1
endif
SURFACE_WORK_WORKERS ?= 1
SURFACE_POSIX_THREADS ?= $(SURFACE_WORK_WORKERS)
P4X_CPU_MHZ ?= 400
P4X_MIC := 1
P4X_SPEAKER := 1
SURFACE_PPA ?= 1
SURFACE_P4X_NET ?= $(if $(P4X_FLASH_BOOT),1,0)
BUILD_DIR := build/esp32p4/p4x/surface-ram
ifdef P4X_FLASH_BOOT
BUILD_DIR := build/esp32p4/p4x/surface-flash
endif
surface := tikuSurface
fixture := $(surface)/tests/p4x
DESKTOP_FOUNDATION ?= $(abspath $(surface)/foundation)
desktop_build := $(abspath $(BUILD_DIR)/desktop)
desktop_archive := $(desktop_build)/libsurface_desktop.a
ifeq ($(SURFACE_APP_PROCESSES),1)
override SURFACE_PACKAGES := 1
override TIKU_THREAD_RECLAIM_ON_EXIT := 1
export SURFACE_APP_PROCESSES
endif
ifeq ($(SURFACE_EXTERNAL_TERMINAL),1)
override SURFACE_PACKAGES := 1
endif
ifeq ($(SURFACE_PACKAGES),1)
override SURFACE_EXTERNAL_EDITOR := 1
override SURFACE_EXTERNAL_WIDGETS := 1
endif
ifeq ($(SURFACE_EXTERNAL_EDITOR),1)
override SURFACE_APP_EXPORTS := 1
endif
ifeq ($(SURFACE_APP_EXPORTS),1)
ifeq ($(P4X_FLASH_BOOT),)
$(error SURFACE_APP_EXPORTS requires the P4X production desktop)
endif
override SURFACE_APP_JOBS := 1
export SURFACE_APP_JOBS
endif
include Makefile

# The ring of the speaker: SURFACE_SPEAKER_RING of desktop/speaker.h.
P4_FLAGS += -DTIKU_SPEAKER_RING_SAMPLES=262144u
P4_FLAGS += -DTIKU_BT_CONN_MAX=2 -DTIKU_P4X_DURABLE=1 -DTIKU_BT_SW_CRYPTO=1 -DSURFACE_PPA=$(SURFACE_PPA) -D_DEFAULT_SOURCE -DTIKU_MEM_NVM_ENABLE=0 -DTIKU_POSIX_THREADS=$(SURFACE_POSIX_THREADS) \
    -DTIKU_POSIX_MUTEXES=32 -DTIKU_POSIX_CONDS=16 -DTIKU_POSIX_STORE=1 \
    -DTIKU_TFS_MIN_SLOTS=16 -DTIKU_TFS_NAME_MAX=64 -DTIKU_POSIX_STAGE_MAX=16384u -DTIKU_TFS_ASYNC_ENABLE=1 \
    -DTIKU_PROCESS_OBSERVERS_ENABLE=1 -DTIKU_BASIC_JOB_OWNER_ENABLE=1 \
    -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_LCD_ENABLE=1 -Wno-unused-parameter \
    -DTIKU_VFS_TRNG_HEADER='"arch/esp32p4/tiku_trng_arch.h"' \
    -Icompat/posix -I$(surface)/platform/tikuos -I$(surface)/desktop \
    -I$(surface)/product/include -I$(surface)/system/product -I$(surface)/shell \
    $(addprefix -I,$(wildcard $(DESKTOP_FOUNDATION)/kits/*/portable)) \
    $(addprefix -I,$(wildcard $(DESKTOP_FOUNDATION)/kits/*/)) \
    -I$(DESKTOP_FOUNDATION)/packages/shell/system/shared/shell -Iapplications/board/gui

ifeq ($(SURFACE_APP_JOBS),1)
P4_FLAGS += -DSURFACE_APP_JOBS=1
endif
ifeq ($(SURFACE_EXTERNAL_WIDGETS),1)
P4_FLAGS += -DSURFACE_EXTERNAL_WIDGETS=1
endif

shell_commands := ps timer queue echo calc clear ls cd read write tree
ifeq ($(SURFACE_P4X_NET),1)
shell_commands += wifi ping ip dns ntp
# A server sends at most TCP_RX_BUF_SIZE bytes per round trip, and a station
# of 320 kbit/s needs 40,000 bytes a second.  The queue of the Wi-Fi driver
# has room for that many bytes in full segments.
P4_FLAGS += -DTIKU_NET_MGR_ENABLE=1 -DTIKU_NET_SLIP_DISABLE=1 \
    -DTIKU_DRV_WIFI_HOSTED_ENABLE=1 -DTIKU_P4X_WIFI_VAULT_ENABLE=1 \
    -DTIKU_P4X_RTC_ENABLE=1 -DTIKU_KIT_NET_ENABLE=1 \
    -DTIKU_KITS_NET_WIFI_ENABLE=1 -DTIKU_KITS_NET_DHCP_ENABLE=1 \
    -DTIKU_KITS_NET_DNS_ENABLE=1 -DTIKU_KITS_NET_TCP_ENABLE=1 \
    -DTIKU_KITS_NET_MTU=1500 -DTIKU_KITS_NET_TCP_MAX_CONNS=4 \
    -DTIKU_KITS_NET_TCP_RX_BUF_SIZE=32768 -DTIKU_P4_HOSTED_STA_QUEUE=24u \
    -DTIKU_KITS_NET_TCP_TX_POOL_COUNT=24 \
    -DTIKU_KITS_NET_TCP_BUF_PERSIST=0 -DTIKU_KIT_TIME_ENABLE=1 \
    -DTIKU_KITS_NET_HTTP_ENABLE=1 -DTIKU_KITS_NET_HTTP_CERT_ENABLE=1 \
    -DTIKU_KIT_CRYPTO_ENABLE=1 -DSURFACE_NET_PREFS=1
endif
# SURFACE_P4X_MCP=1 adds the board's MCP server on the console line
# (services/tinymcp, from the checkout TINYMCP) and the shell commands an
# agent and a person at the console share: jobs, rules, reboot and BASIC.
# TCP and HTTPS listeners are left out: the server answers on the cable only.
SURFACE_P4X_MCP ?= 0
TINYMCP ?= tinymcp
TINYMCP_API_BOUND ?= 4
ifeq ($(filter $(SURFACE_P4X_MCP),0 1),)
$(error SURFACE_P4X_MCP must be 0 or 1)
endif
ifeq ($(SURFACE_P4X_MCP),1)
ifneq ($(P4X_FLASH_BOOT)$(SURFACE_P4X_NET),11)
$(error SURFACE_P4X_MCP requires the P4X production desktop with its network services)
endif
ifeq ($(wildcard $(TINYMCP)/tinymcp.h),)
$(error SURFACE_P4X_MCP=1 needs the tinymcp library at $(TINYMCP)/)
endif
ifneq ($(shell awk '$$2 == "TINYMCP_API" && $$1 ~ /define/ { print $$3 }' $(TINYMCP)/tinymcp.h),$(TINYMCP_API_BOUND))
$(error services/tinymcp binds tinymcp API $(TINYMCP_API_BOUND): update the checkout at $(TINYMCP) or the binding)
endif
shell_commands += console mcp ask reboot toggle info basic every once jobs on rules
P4_FLAGS += -DTIKU_MCP_ENABLE=1 -I$(TINYMCP) \
    -DTIKU_MCP_IN_CAP=2048u -DTIKU_MCP_OUT_CAP=8192u -DTIKU_MCP_SCRATCH=4098u
endif
# SURFACE_P4X_CARD=1 reads the SD card in the P4X's slot: the first FAT32
# volume, read-only, as /Card. A path on it takes up to 191 bytes.
SURFACE_P4X_CARD ?= $(if $(P4X_FLASH_BOOT),1,0)
ifeq ($(filter $(SURFACE_P4X_CARD),0 1),)
$(error SURFACE_P4X_CARD must be 0 or 1)
endif
ifeq ($(SURFACE_P4X_CARD),1)
P4_FLAGS += -DSURFACE_CARD_FAT=1 -DTIKU_POSIX_MEDIA_NAME=192u
endif
# SURFACE_PDF=0 leaves TikuPDF out.
SURFACE_PDF ?= 1
# SURFACE_MUSIC=0 leaves Music and Radio out.
SURFACE_MUSIC ?= $(if $(P4X_FLASH_BOOT),1,0)
ifeq ($(SURFACE_MUSIC)$(SURFACE_P4X_NET),11)
P4_FLAGS += -DSURFACE_RADIO=1
endif
# SURFACE_VIDEO=1 adds Video with the JPEG codec and Espressif's H.264
# decoder library, which h264/fetch.sh fetches. The library uses the core's
# hardware loops.
SURFACE_VIDEO ?= 0
ifeq ($(SURFACE_VIDEO),1)
p4x_h264 := $(surface)/platform/tikuos/h264/vendor/libtinyh264.a
ifeq ($(wildcard $(p4x_h264)),)
$(error SURFACE_VIDEO=1 needs the H.264 library: sh $(surface)/platform/tikuos/h264/fetch.sh)
endif
P4_FLAGS += -DTIKU_P4_HWLOOP_ENABLE=1 -DSURFACE_VIDEO=1
$(BUILD_DIR)/$(surface)/platform/tikuos/video_p4x.o: private P4_FLAGS += -I$(dir $(p4x_h264))
endif
shell_flags := $(shell awk '$$1 == sprintf("%cifndef",35) && $$2 ~ /^TIKU_SHELL_CMD_/ {print $$2}' shell/tiku_shell_config.h)
shell_enabled := HELP $(shell echo $(shell_commands) | tr a-z A-Z)
P4_FLAGS += -DTIKU_SHELL_ENABLE=1 -DTIKU_SHELL_ALIASES_ENABLE=0 -DTIKU_CONSOLE_JTAG=1 \
    -DSURFACE_TERMINAL_PRIVATE_SHELL=$(if $(P4X_FLASH_BOOT),0,1) \
    $(foreach v,$(sort $(shell_flags)),-D$(v)=$(if $(filter $(patsubst TIKU_SHELL_CMD_%,%,$(v)),$(shell_enabled)),1,0))

ifdef P4X_FLASH_BOOT
P4_FLAGS += -DTIKU_P4X_BLUETOOTH_HID=1 -DTIKU_PROCESS_IMAGE_ENABLE=1
session_sources := $(surface)/platform/tikuos/process_io.c $(surface)/platform/tikuos/p4x_services.c kernel/memory/tiku_nvm_sync.c
else
session_sources := $(fixture)/ram_session.c $(fixture)/recorder_check.c
session_wrap := -Wl,--wrap=tiku_p4x_panel_pattern,--wrap=tiku_trk_splash_done \
        -Wl,--wrap=surface_recorder_tick,--wrap=tiku_trk_deskbar_draw,--wrap=surface_os_desktop_print,--wrap=surface_desktop_main
endif

$(BUILD_DIR)/basic/tiku_basic.o: P4_FLAGS += \
    -DTIKU_BASIC_GPIO_ENABLE=0 -DTIKU_BASIC_ADC_ENABLE=0 -DTIKU_BASIC_I2C_ENABLE=0 \
    -DTIKU_BASIC_VFS_ENABLE=1 -DTIKU_BASIC_REBOOT_ENABLE=0 \
    -DTIKU_BASIC_PEEK_POKE_ENABLE=0 -DTIKU_BASIC_PERSIST_RUN_ENABLE=0
surface_src := $(surface)/platform/tikuos/p4x_store.c $(surface)/platform/tikuos/editor_basic.c interfaces/led/tiku_led.c basic/tiku_basic.c $(session_sources) $(surface)/platform/tikuos/p4x_unavailable.c \
    shell/tiku_shell.c shell/tiku_shell_parser.c shell/tiku_shell_io.c shell/tiku_shell_cwd.c \
    $(addprefix shell/commands/tiku_shell_cmd_,$(addsuffix .c,$(shell_commands))) \
    services/console/tiku_console.c services/console/tiku_serial_jtag_io.c \
    kernel/cpu/tiku_hang.c kernel/cpu/tiku_common.c kernel/cpu/tiku_watchdog.c arch/esp32p4/tiku_nvm_arch.c \
    arch/esp32p4/tiku_hosted_sdio_arch.c arch/esp32p4/tiku_hosted_ble_arch.c arch/esp32p4/tiku_sdmmc_arch.c \
    interfaces/bluetooth/tiku_hog.c interfaces/bluetooth/tiku_hog_names.c interfaces/input/tiku_hid_report.c tikukits/net/bluetooth/tiku_bt.c tikukits/crypto/aes128/tiku_kits_crypto_aes128.c \
    tikukits/crypto/p256/tiku_kits_crypto_p256.c kernel/memory/tiku_mpu.c arch/esp32p4/tiku_mpu_arch.c \
    kernel/memory/tiku_tier.c kernel/memory/tiku_region.c kernel/memory/tiku_mem.c kernel/memory/tiku_pool.c \
    kernel/vfs/tree/tiku_vfs_tree_watch.c kernel/vfs/tree/tiku_vfs_tree_random.c \
    kernel/vfs/tiku_vfs_cache.c kernel/fs/tiku_tfs.c \
    arch/esp32p4/tiku_mem_arch.c arch/esp32p4/tiku_trng_arch.c \
    arch/esp32p4/tiku_ppa_arch.c arch/esp32p4/tiku_dma2d_arch.c \
    services/link/tiku_link_local.c tikukits/crypto/sha256/tiku_kits_crypto_sha256.c \
    $(addprefix $(surface)/platform/tikuos/,bindings.c diagnostics.c desktop_bindings.c desktop_hash.c basic_loader.c input.c display.c terminal_io.c console_io.c) \
    $(addprefix compat/posix/tiku_posix_,thread.c pthread.c lock.c store.c media.c heap.c sbrk.c time.c)
ifeq ($(SURFACE_P4X_NET),1)
surface_src += arch/esp32p4/tiku_hosted_wifi_arch.c arch/esp32p4/tiku_hosted_wifi_vault.c \
    kernel/cpu/tiku_rtc.c kernel/memory/tiku_persist.c \
    kernel/vfs/tree/tiku_vfs_tree_net.c kernel/vfs/tree/tiku_vfs_tree_wifi.c \
    services/net/tiku_net_mgr.c services/net/tiku_net_ntp.c \
    services/net/tiku_net_vfs.c services/net/tiku_net_wifi.c \
    shell/tiku_shell_pump.c \
    tikukits/net/ipv4/tiku_kits_net_ipv4.c tikukits/net/ipv4/tiku_kits_net_icmp.c \
    tikukits/net/ipv4/tiku_kits_net_udp.c tikukits/net/ipv4/tiku_kits_net_dhcp.c \
    tikukits/net/ipv4/tiku_kits_net_dns.c tikukits/net/ipv4/tiku_kits_net_tcp.c \
    tikukits/net/http/tiku_kits_net_http.c tikukits/net/http/tiku_kits_net_http_coop.c \
    tikukits/net/tls/tls13/tiku_kits_crypto_tls13.c \
    tikukits/net/tls/tls12/tiku_kits_crypto_tls12.c \
    tikukits/net/tls/x509/tiku_kits_crypto_x509.c \
    tikukits/net/tls/x509/tiku_kits_crypto_x509_chain.c \
    tikukits/net/wifi/tiku_kits_net_wifi.c tikukits/time/tiku_kits_time.c \
    tikukits/time/ntp/tiku_kits_time_ntp.c \
    tikukits/crypto/gcm/tiku_kits_crypto_gcm.c tikukits/crypto/hmac/tiku_kits_crypto_hmac.c \
    tikukits/crypto/hkdf/tiku_kits_crypto_hkdf.c tikukits/crypto/x25519/tiku_kits_crypto_x25519.c \
    tikukits/crypto/rsa/tiku_kits_crypto_rsa.c tikukits/crypto/p384/tiku_kits_crypto_p384.c \
    tikukits/crypto/sha384/tiku_kits_crypto_sha384.c \
    tikukits/crypto/pbkdf2/tiku_kits_crypto_pbkdf2_sha256.c \
    $(surface)/platform/tikuos/sync_service.c $(surface)/platform/tikuos/lookup.c \
    $(surface)/platform/tikuos/wifi_store.c
endif
# The crypto kit's hashes, MACs and ciphers are names for kernel/crypto.
include kernel/crypto/crypto.mk
surface_src += $(KCRYPTO_SRCS)
ifeq ($(SURFACE_P4X_CARD),1)
surface_src += $(surface)/platform/tikuos/p4x_card.c services/storage/tiku_sd_volume.c \
    arch/esp32p4/tiku_sdcard_arch.c kernel/fs/tiku_media_probe.c kernel/fs/tiku_fat.c \
    compat/posix/tiku_posix_fat.c
endif
ifeq ($(SURFACE_MUSIC)$(SURFACE_P4X_NET),11)
surface_src += $(surface)/platform/tikuos/radio_link.c
endif
ifeq ($(SURFACE_VIDEO),1)
surface_src += $(surface)/platform/tikuos/video_p4x.c $(surface)/platform/tikuos/video_yuv_p4x.S \
    arch/esp32p4/tiku_jpeg_arch.c
endif
ifeq ($(SURFACE_P4X_MCP),1)
surface_src += $(addprefix $(TINYMCP)/,tinymcp.c tinymcp_json.c tinymcp_http.c) \
    $(addprefix services/tinymcp/tiku_mcp,.c _console.c _vfs.c _ask.c _consent.c _job.c _tcp.c) \
    $(if $(filter 1,$(SURFACE_APP_PROCESSES)),,services/link/tiku_link.c) services/link/tiku_link_console.c \
    shell/tiku_shell_vfs.c shell/tiku_shell_jobs.c shell/tiku_shell_rules.c
endif
surface_objs := $(patsubst %.S,$(BUILD_DIR)/%.o,$(patsubst %.c,$(BUILD_DIR)/%.o,$(surface_src)))
P4_OBJS := $(filter-out $(surface_objs),$(P4_OBJS))
ifeq ($(SURFACE_APP_EXPORTS),1)
# The loadable profile enables TFS read leases and places file operations in PSRAM.
ifeq ($(SURFACE_PACKAGES),1)
P4_FLAGS += -DSURFACE_PACKAGES=1 -I$(DESKTOP_FOUNDATION)/packages/shell/system/desktop
endif
app_store_obj := $(BUILD_DIR)/$(if $(filter 1,$(SURFACE_PACKAGES)),package-store,app-store)/kernel/fs/tiku_tfs.o
surface_objs := $(patsubst $(BUILD_DIR)/kernel/fs/tiku_tfs.o,$(app_store_obj),$(surface_objs))
$(app_store_obj): kernel/fs/tiku_tfs.c $(BUILD_DIR)/.flags
	@mkdir -p $(@D)
	$(P4_CC) $(P4_FLAGS) -DTIKU_TFS_HOLD_ENABLE=1 -MMD -MP -c $< -o $@
endif
-include $(surface_objs:.o=.d)

image_stamp := $(BUILD_DIR)/.surface-$(P4_PROFILE)-$(P4X_CPU_MHZ)-$(SURFACE_PPA)-c$(TIKU_CPU_CORES)-t$(TIKU_THREADS_MAX)-w$(SURFACE_WORK_WORKERS)$(if $(filter 1,$(SURFACE_P4X_NET)),-net)$(if $(filter 1,$(SURFACE_APP_JOBS)),-app-jobs)$(if $(filter 1,$(SURFACE_APP_EXPORTS)),-app-exports)$(if $(filter 1,$(SURFACE_EXTERNAL_EDITOR)),-external-editor)$(if $(filter 1,$(SURFACE_EXTERNAL_TERMINAL)),-external-terminal)$(if $(filter 1,$(SURFACE_EXTERNAL_WIDGETS)),-external-widgets)$(if $(filter 1,$(SURFACE_PACKAGES)),-packages)$(if $(filter 1,$(SURFACE_APP_PROCESSES)),-processes)
$(image_stamp):
	@mkdir -p $(BUILD_DIR)
	@rm -f $(BUILD_DIR)/.surface-*
	@touch $@
$(P4_OBJS) $(surface_objs): $(image_stamp) $(surface)/platform/tikuos/p4x-image.mk arch/esp32p4/port.mk

.PHONY: surface-p4x-ram desktop-ram-archive
desktop-ram-archive:
	$(MAKE) -f $(surface)/desktop/desktop.mk DESKTOP_BOARD=$(BOARD) SURFACE_TASK_MANAGER=$(if $(P4X_FLASH_BOOT),1,0) \
	    SURFACE_WORK_WORKERS=$(SURFACE_WORK_WORKERS) SURFACE_NET_PREFS=$(SURFACE_P4X_NET) SURFACE_VIDEO=$(SURFACE_VIDEO) SURFACE_PDF=$(SURFACE_PDF) SURFACE_MUSIC=$(SURFACE_MUSIC) SURFACE_CARD_FAT=$(SURFACE_P4X_CARD) \
	    $(if $(filter 1,$(SURFACE_APP_EXPORTS)),SURFACE_APP_JOBS=1) $(if $(filter 1,$(SURFACE_EXTERNAL_EDITOR)),SURFACE_EXTERNAL_EDITOR=1) $(if $(filter 1,$(SURFACE_EXTERNAL_WIDGETS)),SURFACE_EXTERNAL_WIDGETS=1) SURFACE_PACKAGES=$(SURFACE_PACKAGES) SURFACE_EXTERNAL_TERMINAL=$(SURFACE_EXTERNAL_TERMINAL) DESKTOP_BUILD=$(desktop_build) CROSS_COMPILE=$(P4_TOOL) desktop-archive
$(desktop_archive): desktop-ram-archive
	@test -s "$@"

ifdef P4X_FLASH_BOOT
p4x_linked := $(BUILD_DIR)/native-linked.elf
$(BUILD_DIR)/native.elf: $(p4x_linked) $(surface)/tools/p4x_process_image.py $(surface)/tools/check_placement.py
	$(PYTHON) $(surface)/tools/p4x_process_image.py $(P4_TOOL) $< $(BUILD_DIR)/native.map $(BUILD_DIR)/process-image.bin
	$(P4_OBJCOPY) --update-section .process_image=$(BUILD_DIR)/process-image.bin $< $@
else
p4x_linked := $(BUILD_DIR)/native.elf
endif

ifeq ($(SURFACE_APP_EXPORTS),1)
APP_SDK_PYTHON ?= python3
app_sdk_archive := $(BUILD_DIR)/p4x-app-sdk.zip
app_table := $(BUILD_DIR)/surface_app_exports.o
app_sdk_inputs := $(shell sed -e 's|^surface/foundation/|$(DESKTOP_FOUNDATION)/|' -e 's|^surface/|$(surface)/|' -e 's|^desktop/|$(DESKTOP_ASSETS)/|' $(surface)/product/sdk/p4x-headers.txt)
ifeq ($(SURFACE_EXTERNAL_TERMINAL),1)
P4_FLAGS += -DSURFACE_EXTERNAL_TERMINAL=1
app_sdk_inputs += $(DESKTOP_FOUNDATION)/kits/application/tiku_remote.h $(DESKTOP_FOUNDATION)/packages/apps/apps/terminal/tiku_term_stream.h
endif
$(app_table) $(app_sdk_archive) &: $(image_stamp) $(surface)/product/include/tiku_app_asset.h $(app_sdk_inputs) $(wildcard $(surface)/product/sdk/*.*) $(surface)/tools/build_app_sdk.py $(if $(filter 1,$(SURFACE_PACKAGES)),$(wildcard $(surface)/packages/apps/swatches/*) $(surface)/tools/surface_packages.py) | $(desktop_archive)
	$(PYTHON) $(surface)/tools/build_app_sdk.py --desktop "$(DESKTOP_ASSETS)" --foundation "$(DESKTOP_FOUNDATION)" --cross "$(P4_TOOL)" \
	    $(if $(filter 1,$(SURFACE_PACKAGES)),--packages) $(if $(filter 1,$(SURFACE_EXTERNAL_TERMINAL)),--terminal) --archive "$(app_sdk_archive)" --table "$(app_table)"
app_loader := $(BUILD_DIR)/kernel/module/tiku_elf32.o
app_adapter := $(addprefix $(BUILD_DIR)/$(surface)/platform/tikuos/,app_module.o app_descriptor.o app_file.o)
$(app_adapter): P4_FLAGS += -I$(surface)/product/sdk
package_volume := $(BUILD_DIR)/p4x_package_volume.o
$(package_volume): $(surface)/platform/tikuos/p4x_store.c $(surface)/platform/tikuos/p4x_store.h $(BUILD_DIR)/.flags
	@mkdir -p $(@D)
	$(P4_CC) $(P4_FLAGS) -DSURFACE_P4X_PACKAGE_STORE=1 -MMD -MP -c $< -o $@
-include $(package_volume:.o=.d)
ifeq ($(SURFACE_PACKAGES),1)
app_adapter += $(addprefix $(BUILD_DIR)/$(surface)/platform/tikuos/,app_package.o app_catalog.o p4x_packages.o)
ifeq ($(SURFACE_P4X_NET),1)
# An armed fixture package answers app HTTP requests (/surface/control fixture=).
P4_FLAGS += -DSURFACE_FIXTURE_SOURCE=1
app_adapter += $(BUILD_DIR)/$(surface)/platform/tikuos/fixture_source.o
endif
ifeq ($(SURFACE_APP_PROCESSES),1)
TIKU_APP_TLSF_DIR ?= $(IDF_PATH)/components/heap/tlsf
app_tlsf := $(BUILD_DIR)/app_tlsf.o
app_heap := $(BUILD_DIR)/compat/posix/tiku_posix_app_heap.o
$(app_tlsf): $(TIKU_APP_TLSF_DIR)/tlsf.c $(wildcard $(TIKU_APP_TLSF_DIR)/include/*.h)
	@mkdir -p $(@D)
	$(P4_CC) $(P4_FLAGS) -DNDEBUG -I$(TIKU_APP_TLSF_DIR)/include -c $< -o $@
$(app_heap): private P4_FLAGS += -I$(TIKU_APP_TLSF_DIR)/include
app_adapter += $(app_heap) $(app_tlsf)
$(p4x_linked): private P4_ARCH += -Wl,--wrap=_free_r,--wrap=_realloc_r,--wrap=_malloc_usable_size_r
P4_FLAGS += -DSURFACE_APP_PROCESSES=1 -DTIKU_PROCESS_MODULE_STATS=1
app_adapter += $(BUILD_DIR)/$(surface)/platform/tikuos/app_worker.o $(BUILD_DIR)/services/link/tiku_link.o
endif
P4_OBJS += $(package_volume)
app_sources := $(surface)/packages/apps
editor_package_inputs := $(wildcard $(app_sources)/editor/*.[ch] $(DESKTOP_FOUNDATION)/packages/apps/apps/editor/*.[ch])
.PHONY: surface-p4x-editor-package
surface-p4x-editor-package: $(BUILD_DIR)/packages/editor.tsp
$(BUILD_DIR)/packages/editor.tsp: $(app_sdk_archive) $(app_sources)/editor/package.py \
        $(app_sources)/editor/editor.manifest $(editor_package_inputs)
	$(APP_SDK_PYTHON) $(app_sources)/editor/package.py --sdk "$<" \
	    --foundation "$(DESKTOP_FOUNDATION)" --cross "$(P4_TOOL)" --output "$@"

.PHONY: surface-p4x-widget-packages
surface-p4x-widget-packages: $(app_sdk_archive) $(BUILD_DIR)/native.elf $(surface)/packages/widgets/package_widgets.py
	$(APP_SDK_PYTHON) $(surface)/packages/widgets/package_widgets.py --sdk "$(app_sdk_archive)" \
	    --firmware "$(BUILD_DIR)/native.elf" --cross "$(P4_TOOL)" --output-dir "$(BUILD_DIR)/packages"

# The bench's fixture package.  It is built outside packages/, whose files a
# candidate lists as the packages its profile installs.
.PHONY: surface-p4x-fixtures
surface-p4x-fixtures: $(BUILD_DIR)/bench/tsb-fixtures.tsp
$(BUILD_DIR)/bench/tsb-fixtures.tsp: $(app_sdk_archive) $(BUILD_DIR)/native.elf $(wildcard $(surface)/bench/fixtures/*)
	$(APP_SDK_PYTHON) $(surface)/bench/fixtures/package.py --sdk "$(app_sdk_archive)" \
	    --firmware "$(BUILD_DIR)/native.elf" --cross "$(P4_TOOL)" -o $@
ifeq ($(SURFACE_EXTERNAL_TERMINAL),1)
.PHONY: surface-p4x-terminal-package
surface-p4x-terminal-package: $(BUILD_DIR)/packages/terminal.tsp
$(BUILD_DIR)/packages/terminal.tsp: $(app_sdk_archive) $(app_sources)/terminal/package.py \
        $(DESKTOP_FOUNDATION)/packages/apps/apps/terminal/tiku_term.c $(app_sources)/terminal/tiku_term_touch.h \
        $(surface)/shell/touch_key.h $(app_sources)/terminal/terminal.manifest
	$(APP_SDK_PYTHON) $(app_sources)/terminal/package.py --sdk "$<" \
	    --foundation "$(DESKTOP_FOUNDATION)" --cross "$(P4_TOOL)" --output "$@"
endif

endif
P4_OBJS += $(app_table) $(app_loader) $(app_adapter)
-include $(app_loader:.o=.d) $(app_adapter:.o=.d)
$(app_adapter) $(app_loader): $(image_stamp) $(surface)/platform/tikuos/p4x-image.mk
$(p4x_linked): private P4_ARCH += -Wl,-u,surface_app_module_load,-u,surface_app_module_unload \
    -Wl,-u,surface_app_module_acquire,-u,surface_app_module_release,-u,surface_app_module_load_file
endif

# /surface/build starts with the record tools/build_identity.py makes from the
# build's inputs before diagnostics.o compiles, and ends with the SDK
# fingerprint and the assets digest the image holds.  SURFACE_PROFILE names
# what the image offers: its kind and the switches that change its programs.
SURFACE_BENCH_BOARD := p4x_function_ev
SURFACE_PROFILE ?= $(if $(P4X_FLASH_BOOT),desktop,ram)$(if $(filter 1,$(SURFACE_P4X_NET)),-net)$(if $(filter 1,$(SURFACE_PACKAGES)),-packages)$(if $(filter 1,$(SURFACE_EXTERNAL_TERMINAL)),-terminal)$(if $(filter 1,$(SURFACE_APP_PROCESSES)),-processes)
build_record := $(BUILD_DIR)/surface_build.h
build_inputs := $(BUILD_DIR)/build-inputs.json
build_record_obj := $(BUILD_DIR)/$(surface)/platform/tikuos/diagnostics.o
$(build_record_obj): private P4_FLAGS += -include $(build_record) -DSURFACE_BUILD_ASSETS=1 \
    $(if $(filter 1,$(SURFACE_APP_EXPORTS)),-DSURFACE_BUILD_SDK=1 -I$(surface)/product/sdk)
$(build_record_obj): $(build_record)
$(build_record): FORCE $(BUILD_DIR)/.flags $(desktop_archive) $(surface)/tools/build_identity.py \
        $(if $(filter 1,$(SURFACE_APP_EXPORTS)),$(app_sdk_archive))
	$(PYTHON) $(surface)/tools/build_identity.py record --board $(SURFACE_BENCH_BOARD) --profile $(SURFACE_PROFILE) \
	    $(addprefix --repository ,tikuos=. tikukits=tikukits drivers=drivers applications=applications \
	    tikusurface=$(surface) foundation=$(DESKTOP_FOUNDATION) widgets=$(surface)/packages/widgets \
	    apps=$(surface)/packages/apps assets=$(DESKTOP_ASSETS) $(if $(app_tlsf),tlsf=$(TIKU_APP_TLSF_DIR))) --compiler "$(P4_CC)" \
	    --flags $(BUILD_DIR)/.flags --named '$(desktop_build)/flags-*' --feature $(notdir $(image_stamp)) \
	    $(if $(filter 1,$(SURFACE_APP_EXPORTS)),--sdk $(app_sdk_archive)) --output $@ --inputs $(build_inputs)

p4x_layout := arch/esp32p4/flash_layout_p4x.def
$(p4x_linked): $(P4_OBJS) $(surface_objs) $(desktop_archive) $(surface)/platform/tikuos/p4x.ld $(surface)/platform/tikuos/p4x-image.mk \
        $(p4x_layout) tools/esp32p4_layout.py $(p4x_h264)
	$(P4_CC) $(P4_ARCH) -nostdlib -Wl,--gc-sections,-Map=$(BUILD_DIR)/native.map \
	    -Wl,--defsym=__p4x_desktop_slot=$$($(PYTHON) tools/esp32p4_layout.py DESKTOP) \
	    -T$(surface)/platform/tikuos/p4x.ld -Wl,-u,tiku_trk_builtins,-u,_open $(session_wrap) \
	    $(P4_OBJS) $(surface_objs) $(p4x_h264) -Wl,--start-group $(desktop_archive) -lc -lm -lnosys -lgcc -Wl,--end-group -o $@
	$(P4_SIZE) $@

surface-p4x-ram: $(BUILD_DIR)/native.elf
ifdef P4X_FLASH_BOOT
	$(PYTHON) $(surface)/tools/check_p4x_desktop.py $(P4_TOOL)nm $< $(if $(filter 1,$(SURFACE_APP_JOBS)),--app-jobs) $(if $(filter 1,$(SURFACE_EXTERNAL_EDITOR)),--external-editor) $(if $(filter 1,$(SURFACE_EXTERNAL_TERMINAL)),--external-terminal)
ifeq ($(SURFACE_APP_EXPORTS),1)
	$(APP_SDK_PYTHON) $(surface)/tools/check_app_exports.py "$<" "$(app_sdk_archive)"
endif
endif
	$(P4_OBJCOPY) --dump-section .surface_assets=$(BUILD_DIR)/assets.bin \
	    --remove-section=.surface_assets --remove-section=.surface_zero $< $(BUILD_DIR)/sram.elf
	$(PYTHON) -c 'import sys,pathlib,hashlib; p=pathlib.Path(sys.argv[1]); (p/"digest.bin").write_bytes(hashlib.sha256((p/"assets.bin").read_bytes()).digest())' $(BUILD_DIR)
	$(P4_OBJCOPY) --update-section .p4x_hash=$(BUILD_DIR)/digest.bin $(BUILD_DIR)/sram.elf $(BUILD_DIR)/worker.elf
	$(PYTHON) -m esptool --chip esp32p4 elf2image --flash-mode dio --flash-freq 40m --flash-size 16MB \
	    --min-rev-full 302 --max-rev-full 302 -o $(BUILD_DIR)/worker.bin $(BUILD_DIR)/worker.elf

# A candidate: the image, the packages its profile installs and
# candidate.json.  CANDIDATE_PARENT names the parent candidate's manifest.
candidate_packages := $(if $(filter 1,$(SURFACE_PACKAGES)),surface-p4x-editor-package surface-p4x-widget-packages \
    $(if $(filter 1,$(SURFACE_EXTERNAL_TERMINAL)),surface-p4x-terminal-package))
.PHONY: surface-p4x-candidate
surface-p4x-candidate: surface-p4x-ram $(candidate_packages)
	$(PYTHON) $(surface)/tools/build_identity.py candidate --build $(BUILD_DIR) --inputs $(build_inputs) \
	    --flash-layout $(p4x_layout) \
	    $(if $(CANDIDATE_PARENT),--parent "$(CANDIDATE_PARENT)") --output $(BUILD_DIR)/candidate.json
.DEFAULT_GOAL := surface-p4x-ram

$(BUILD_DIR)/tikukits/net/bluetooth/tiku_bt.o: P4_FLAGS += -include $(surface)/platform/tikuos/p4x_bt_log.h
