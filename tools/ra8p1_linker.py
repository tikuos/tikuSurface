#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# ra8p1_linker.py - RA8P1 linker layout
#
# Assigns the native desktop image its execution address in SDRAM and load
# address in NOR flash.
#
# SPDX-License-Identifier: Apache-2.0

"""Lay out the native desktop's SDRAM image and its NOR load address."""
from pathlib import Path
import sys


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'Unexpected RA8P1 linker layout at {old!r}')
    return text.replace(old, new)


def main():
    source, output = map(Path, sys.argv[1:])
    text = replace_once(source.read_text(), '\n}\n\n/* Memory extents:',
                        '\n    SURFACE_NOR (rx) : ORIGIN = 0x93C00000, LENGTH = 4M\n'
                        '    SURFACE_RAM (rw) : ORIGIN = 0x68000000, LENGTH = 64M\n'
                        '}\n\n/* Memory extents:')
    text = replace_once(text, '    .text : ALIGN(32)', '''    .surface_image ORIGIN(SURFACE_RAM) :
    {
        __surface_image_start = .;
        LONG(0x54535552)
        LONG(SIZEOF(.surface_image))
        *libsurface_desktop.a:*(.text* .rodata* .gnu.linkonce.r.*)
        *surface_app_exports.o(.rodata* .gnu.linkonce.r.*)
        . = ALIGN(32);
        __surface_image_end = .;
    } > SURFACE_RAM AT > SURFACE_NOR
    __surface_nor_start = LOADADDR(.surface_image);

    .text : ALIGN(32)''')
    text = replace_once(text, '    .bss (NOLOAD) : ALIGN(32)', '''    .surface_zero (NOLOAD) : ALIGN(64)
    {
        *data_sources.o(.bss* COMMON)
        *timezone.o(.bss* COMMON)
        __surface_psram_bss_start = .;
        *libsurface_desktop.a:*(.bss* COMMON)
        . = ALIGN(64);
        __surface_psram_bss_end = .;
    } > SURFACE_RAM

    .bss (NOLOAD) : ALIGN(32)''')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(text)


if __name__ == '__main__':
    main()
