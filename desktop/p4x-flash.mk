# ESP32-P4X standalone desktop, built from the TikuOS checkout.
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# SPDX-License-Identifier: Apache-2.0
P4X_FLASH_BOOT := 1
include tikuSurface/platform/tikuos/p4x-image.mk

.PHONY: install-p4x-desktop
install-p4x-desktop: surface-p4x-ram
	$(PYTHON) tikuSurface/tools/install_p4x.py --build "$(BUILD_DIR)" --port "$(PORT)" --serial "$(SERIAL)"
