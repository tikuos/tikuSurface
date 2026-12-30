#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# pdf.mk - What TikuPDF may hold in memory
#
# Limits for Stomme's PDF reader on a board, for the desktop's build and
# its host test.
#
# SPDX-License-Identifier: Apache-2.0

# A document's pages are drawn a band of 128 Ki pixels at a time, a quarter of
# the panel, and the bands kept take at most 2.5 MiB, which holds a panel
# full of photograph.
PDF_VIEW_LIMITS := -DPV_BYTES=2621440 -DPV_BAND_PIXELS=131072 -DPV_TILES=24 -DPV_AHEAD=2 \
    -DPV_TEXT_KEEP=6 -DPV_THUMB_KEEP=8 -DPV_RECENT_KEEP=16 -DPV_STRIP=16
# Its glyphs, drawn, take at most 53 KiB of slots and 160 KiB of coverage.
PDF_DRAW_LIMITS := -DPDF_GLYPHS_KEPT=1024 -DPDF_GLYPH_BYTES=163840
