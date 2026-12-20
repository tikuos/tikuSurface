#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# package.py - Bench fixture package builder
#
# Builds tsb-fixtures.tsp for a board SDK: the module, fixture-map.tsv as the
# package's fixture.map, the forecast, the radar index and a radar tile drawn
# here.  The map tags the tile: the fixture source holds it until the tag is
# released.
#
# SPDX-License-Identifier: Apache-2.0

"""Build the tsb-fixtures package against a board SDK."""
import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib
from zipfile import ZipFile

FIXTURES = Path(__file__).resolve().parent
# The Weather location the map's forecast and tile URLs are written for.
LOCATION = 'Bench,0.5,0.5'
# The side of a radar tile in pixels.
TILE = 256


def radar_tile():
    """Return a 256 x 256 RGBA PNG: transparent, with one opaque 32 x 32 block
    of echo at its centre."""
    rows = bytearray()
    for y in range(TILE):
        rows.append(0)
        for x in range(TILE):
            inside = 112 <= x < 144 and 112 <= y < 144
            rows += bytes((0x30, 0xc0, 0x40, 0xff)) if inside else bytes(4)

    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data
                + struct.pack('>I', zlib.crc32(kind + data)))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', TILE, TILE, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(bytes(rows), 9)) + chunk(b'IEND', b''))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--cross', default='riscv32-esp-elf-')
    parser.add_argument('--firmware', type=Path,
                        help='firmware ELF the module is checked against')
    parser.add_argument('-o', '--output', type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        sdk = work / 'sdk'
        with ZipFile(args.sdk) as archive:
            archive.extractall(sdk)
        cli = [sys.executable, sdk / 'app_sdk.py']
        module = work / 'tsb_fixtures.so'
        subprocess.run([*cli, 'build', '--cross', args.cross, '-o', module,
                        FIXTURES / 'tsb_fixtures.c'], check=True)
        if args.firmware is not None:
            subprocess.run([*cli, 'check', module, '--firmware', args.firmware], check=True)
        tile = work / 'radar-tile.png'
        tile.write_bytes(radar_tile())
        # The fixture source reads the map under the name fixture.map.
        mapping = work / 'fixture.map'
        mapping.write_bytes((FIXTURES / 'fixture-map.tsv').read_bytes())
        subprocess.run([*cli, 'package', module, FIXTURES / 'tsb-fixtures.manifest',
                        '-o', args.output.resolve(), '--resource', tile, '--resource', mapping,
                        '--resource', FIXTURES / 'radar-index.json',
                        '--resource', FIXTURES / 'forecast.json'], check=True)
    print(f'{args.output}: {args.output.stat().st_size} bytes')


if __name__ == '__main__':
    main()
