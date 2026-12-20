#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# Makefile - TikuSurface build and checks
#
# Builds the host preview and board targets against the pinned Stomme SDK.
# Runs the product and dependency checks.
#
# SPDX-License-Identifier: Apache-2.0

PYTHON ?= python3
CROSS_COMPILE ?= riscv32-esp-elf-
# Keep product command-line variables out of foundation refusal-test inputs.
FOUNDATION_MAKE = env -u MAKEFLAGS -u MFLAGS -u MAKEOVERRIDES -u CROSS_COMPILE -u FOUNDATION_TARGET $(MAKE) -C foundation
.DEFAULT_GOAL := check
.PHONY: check check-foundation lint test test-tools test-foundation sdk-host sdk-s31 sdk-s31-lto host test-host test-asan preview capture

check-foundation:
	$(PYTHON) tools/check_foundation.py

lint: check-foundation
	$(PYTHON) tools/check_style.py

test-tools: check-foundation
	$(PYTHON) -m unittest discover -s tests -p 'test_*.py'

check: lint test-tools

test: check test-host

test-foundation: check
	$(FOUNDATION_MAKE) FOUNDATION_PROFILE=portable-ui BUILD=build/surface-host test test-tools check-sdk

.PHONY: sdk-basic-job
sdk-basic-job:
	@test -n "$(SDK_INCLUDE)" || { echo "Set SDK_INCLUDE to the application SDK include directory"; exit 1; }
	install -d "$(SDK_INCLUDE)"
	install -m 644 product/include/tiku_app_basic.h "$(SDK_INCLUDE)/tiku_app_basic.h"

sdk-host: check-foundation
	$(FOUNDATION_MAKE) FOUNDATION_PROFILE=portable-ui BUILD=build/surface-host check-sdk

sdk-s31: check-foundation
	$(FOUNDATION_MAKE) FOUNDATION_PROFILE=portable-ui FOUNDATION_TARGET=s31 BUILD=build/surface-s31 CROSS_COMPILE="$(CROSS_COMPILE)" check-sdk

sdk-s31-lto: check-foundation
	$(FOUNDATION_MAKE) FOUNDATION_PROFILE=portable-ui FOUNDATION_TARGET=s31 BUILD=build/surface-s31-lto CFLAGS='-Os -g -flto' CROSS_COMPILE="$(CROSS_COMPILE)" check-sdk

host: sdk-host
	$(MAKE) -f mk/host.mk build/host/surface-preview

test-host: sdk-host
	$(MAKE) -f mk/host.mk test

test-asan: sdk-host
	$(MAKE) -f mk/host.mk BUILD=build/asan CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie' test

preview: host
	build/host/surface-preview

capture: host
	build/host/surface-preview --capture build/host

.PHONY: test-tikuos
test-tikuos: sdk-host
	$(MAKE) -f mk/tikuos-test.mk diagnostics-test ui-vfs-test console-capture-test net-write-binding-test desktop-requests-test p4x-store-test basic-jobs-test module-lifetime-test module-file-test module-package-test module-catalog-test fixture-source-test module-media-test

.PHONY: test-display
test-display:
	@test -n "$(TIKUOS_ROOT)" || (echo "Set TIKUOS_ROOT to the matching firmware checkout"; exit 1)
	$(MAKE) -f mk/tikuos-test.mk display-test

.PHONY: test-flash
test-flash:
	@test -n "$(TIKUOS_ROOT)" || (echo "Set TIKUOS_ROOT to the matching firmware checkout"; exit 1)
	TIKUOS_ROOT="$(TIKUOS_ROOT)" $(PYTHON) -m unittest discover -s tests/tikuos -p 'test_flash.py'

.PHONY: test-input
test-input: sdk-host
	$(MAKE) -f mk/tikuos-test.mk input-test

.PHONY: test-ra8p1-input
test-ra8p1-input:
	@mkdir -p build/ra8p1-test
	$(CC) -std=c11 -Wall -Wextra -Werror -DTIKU_BOARD_EK_RA8P1=1 \
	    -I"$(TIKUOS_ROOT)" tests/tikuos/test_ra8p1_input.c platform/tikuos/input.c \
	    "$(TIKUOS_ROOT)/interfaces/input/tiku_touch_ft5316.c" -o build/ra8p1-test/input
	build/ra8p1-test/input

.PHONY: test-media
test-media: sdk-host
	$(MAKE) -f mk/tikuos-test.mk media-test

.PHONY: test-transport
test-transport:
	$(MAKE) -f mk/tikuos-test.mk transport-test

.PHONY: test-settings
test-settings: sdk-host
	$(MAKE) -f mk/tikuos-test.mk settings-test

.PHONY: test-storage-write
test-storage-write:
	$(MAKE) -f mk/tikuos-test.mk storage-write-test

.PHONY: test-nvm-backend
test-nvm-backend:
	$(MAKE) -f mk/tikuos-test.mk nvm-backend-test settings-nvm-test
	TIKUOS_ROOT="$(TIKUOS_ROOT)" $(PYTHON) tests/tikuos/test_flash_ownership.py


.PHONY: test-services
test-services: sdk-host
	$(MAKE) -f mk/tikuos-test.mk services-test
	TIKUOS_ROOT="$(TIKUOS_ROOT)" $(PYTHON) tests/tikuos/test_radio_image.py

.PHONY: test-cpu-clock
test-cpu-clock:
	TIKUOS_ROOT="$(TIKUOS_ROOT)" $(PYTHON) tests/tikuos/test_cpu_clock.py

# Cross-check local sessions against the Unix decoder and Terminal's PTY.
DESKTOP_FOUNDATION ?= $(CURDIR)/foundation
SESSION_HOST_BUILD ?= $(CURDIR)/build/native-session
.PHONY: test-native-session
test-native-session:
	test -n "$(DESKTOP_ASSETS)"
	$(MAKE) -C "$(DESKTOP_ASSETS)" BUILD="$(SESSION_HOST_BUILD)" \
	    FOUNDATION_ROOT="$(DESKTOP_FOUNDATION)" "$(SESSION_HOST_BUILD)/tests/test_terminal" \
	    "$(SESSION_HOST_BUILD)/tests/test_remote_close"
	"$(SESSION_HOST_BUILD)/tests/test_terminal"
	"$(SESSION_HOST_BUILD)/tests/test_remote_close"
	$(CC) -std=gnu11 -D_DEFAULT_SOURCE -g -fsanitize=address,undefined \
	    $(addprefix -I$(DESKTOP_FOUNDATION)/kits/,support device storage interface translation application media) \
	    -DTIKU_APP_EMBED=1 -DTIKU_TERM_EXTERNAL_STREAM=1 -DTIKU_REMOTE_PACKET_ONLY=1 -Idesktop -Ipackages/apps/terminal -iquote shell \
	    -I"$(DESKTOP_FOUNDATION)/packages/apps/apps/terminal" \
	    -I"$(DESKTOP_ASSETS)/apps/shared" -I"$(DESKTOP_ASSETS)/kits/translation" tests/test_native_terminal.c \
	    desktop/terminal.c desktop/touch_keyboard.c desktop/local_session.c "$(DESKTOP_FOUNDATION)/kits/application/tiku_remote.c" \
	    "$(DESKTOP_FOUNDATION)/packages/apps/apps/terminal/tiku_term.c" \
	    -Wl,--start-group "$(SESSION_HOST_BUILD)"/lib/*.a -Wl,--end-group -lm -pthread \
	    -Wl,--wrap=tiku_remote_frame_copy -o "$(SESSION_HOST_BUILD)/tests/test_native_terminal"
	"$(SESSION_HOST_BUILD)/tests/test_native_terminal"
	$(CC) -std=gnu11 -g -fsanitize=address,undefined \
	    $(addprefix -I$(DESKTOP_FOUNDATION)/kits/,support storage interface application) -Idesktop \
	    '-DSURFACE_KEYBOARD_PREFERENCE="hidden"' '-DSURFACE_KEYBOARD_BOND="paired"' \
	    tests/test_touch_keyboard.c desktop/touch_keyboard.c \
	    -Wl,--start-group "$(SESSION_HOST_BUILD)"/lib/*.a -Wl,--end-group -lm -pthread \
	    -o "$(SESSION_HOST_BUILD)/tests/test_touch_keyboard"
	"$(SESSION_HOST_BUILD)/tests/test_touch_keyboard"
	$(CC) -std=gnu11 -g -fsanitize=address,undefined -DSURFACE_EXTERNAL_TERMINAL=1 \
	    -Idesktop -I"$(DESKTOP_FOUNDATION)/packages/apps/apps/terminal" \
	    tests/test_terminal_stream.c desktop/terminal.c -o "$(SESSION_HOST_BUILD)/tests/test_terminal_stream"
	"$(SESSION_HOST_BUILD)/tests/test_terminal_stream"
	$(CC) -std=gnu11 -g -fsanitize=address,undefined -DSURFACE_EXTERNAL_TERMINAL=1 -DSURFACE_APP_PROCESSES=1 \
	    -Idesktop -I"$(DESKTOP_FOUNDATION)/packages/apps/apps/terminal" \
	    tests/test_terminal_stream.c desktop/terminal.c -o "$(SESSION_HOST_BUILD)/tests/test_terminal_worker_stream"
	"$(SESSION_HOST_BUILD)/tests/test_terminal_worker_stream"
	$(CC) -std=gnu11 -D_DEFAULT_SOURCE -g -fsanitize=address,undefined \
	    $(addprefix -I$(DESKTOP_FOUNDATION)/kits/,support device storage interface translation application media) \
	    "$(DESKTOP_FOUNDATION)/tests/kits/test_remote_packets.c" \
	    -Wl,--start-group "$(SESSION_HOST_BUILD)"/lib/*.a -Wl,--end-group -lm -pthread \
	    -o "$(SESSION_HOST_BUILD)/tests/test_remote_packets"
	"$(SESSION_HOST_BUILD)/tests/test_remote_packets"

APP_SDK_ARCHIVE ?= build/sdk/p4x-app-sdk.zip
.PHONY: sdk-p4x-app
sdk-p4x-app:
	$(PYTHON) tools/build_app_sdk.py $(if $(DESKTOP_FOUNDATION),--foundation "$(DESKTOP_FOUNDATION)") --desktop "$(DESKTOP_ASSETS)" --cross "$(CROSS_COMPILE)" \
	    --archive "$(APP_SDK_ARCHIVE)"

.PHONY: test-p4x-app-sdk
test-p4x-app-sdk: sdk-p4x-app
	$(PYTHON) tests/p4x/check_app_sdk.py "$(APP_SDK_ARCHIVE)" --cross "$(CROSS_COMPILE)"

RA8P1_APP_SDK_ARCHIVE ?= build/sdk/ra8p1-app-sdk.zip
RA8P1_CROSS_COMPILE ?= arm-none-eabi-
.PHONY: sdk-ra8p1-app
sdk-ra8p1-app:
	$(PYTHON) tools/build_app_sdk.py --target ek-ra8p1 --packages $(if $(DESKTOP_FOUNDATION),--foundation "$(DESKTOP_FOUNDATION)") --desktop "$(DESKTOP_ASSETS)" --cross "$(RA8P1_CROSS_COMPILE)" \
	    --archive "$(RA8P1_APP_SDK_ARCHIVE)"

.PHONY: test-ra8p1-app-sdk
test-ra8p1-app-sdk: sdk-ra8p1-app
	$(PYTHON) tests/p4x/check_app_sdk.py "$(RA8P1_APP_SDK_ARCHIVE)" --cross "$(RA8P1_CROSS_COMPILE)"
	$(MAKE) -f packages/apps/ra8p1.mk TSP_SDK="$(RA8P1_APP_SDK_ARCHIVE)" \
	    TSP_CROSS="$(RA8P1_CROSS_COMPILE)" TSP_PYTHON="$(PYTHON)" ra8p1-packages
