#!/bin/sh
# TikuSurface
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
# fetch.sh - fetch Espressif's H.264 decoder library (esp_h264 1.5.2,
# Apache-2.0) for SURFACE_VIDEO=1 and verify its SHA-256 hashes.
# SPDX-License-Identifier: Apache-2.0
set -eu
cd "$(dirname "$0")"
FROM=https://raw.githubusercontent.com/espressif/esp-h264-component/b4f229b5330a40bcdd150b421ecf91a71b359efb/esp_h264
mkdir -p vendor
get() { curl --fail --location --max-time 60 -o "vendor/$2" "$FROM/$1"; }
get LICENSE LICENSE
get sw/libs/esp32p4/libtinyh264.a libtinyh264.a
get sw/libs/tinyh264_inc/h264bsd_decoder.h h264bsd_decoder.h
get sw/libs/tinyh264_inc/basetype.h basetype.h
if command -v sha256sum > /dev/null; then
    sha256sum -c SHA256SUMS
else
    shasum -a 256 -c SHA256SUMS
fi
