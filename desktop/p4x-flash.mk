#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# p4x-flash.mk - Standalone ESP32-P4X desktop
#
# Builds the board image from the TikuOS checkout and supplies targets for
# writing it to flash.
#
# SPDX-License-Identifier: Apache-2.0

P4X_FLASH_BOOT := 1
include tikuSurface/platform/tikuos/p4x-image.mk

.PHONY: install-p4x-desktop
install-p4x-desktop: surface-p4x-ram
	$(PYTHON) tikuSurface/tools/install_p4x.py --build "$(BUILD_DIR)" --port "$(PORT)" --serial "$(SERIAL)"
