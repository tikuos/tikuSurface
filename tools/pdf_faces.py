#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# pdf_faces.py - Outline faces for PDFs that embed no fonts
#
# Cuts the Liberation fonts down to the characters TikuPDF stands in for.
#
# SPDX-License-Identifier: Apache-2.0

"""Make assets/fonts/ from the Liberation TrueType files.

Each face keeps the glyphs of CHARACTERS and what those are composed of,
without hinting, kerning or glyph names, under a name of its own: the
fonts' license reserves theirs for unchanged copies.  provenance.json
records the hash of each input and output; --check compares the checked-in
faces with it and, when the inputs are there, with faces made again.
--header writes them as the C tables the desktop links.
"""
import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'assets/fonts'
SOURCE = Path('/usr/share/fonts/truetype/liberation')
FACES = {
    'sans': ('LiberationSans-Regular', 'Surface Sans', 'Regular'),
    'sans-bold': ('LiberationSans-Bold', 'Surface Sans', 'Bold'),
    'serif': ('LiberationSerif-Regular', 'Surface Serif', 'Regular'),
    'serif-bold': ('LiberationSerif-Bold', 'Surface Serif', 'Bold'),
    'fixed': ('LiberationMono-Regular', 'Surface Fixed', 'Regular'),
    'fixed-bold': ('LiberationMono-Bold', 'Surface Fixed', 'Bold'),
}
# Latin, Greek and Cyrillic letters, and the signs of the PDF encodings and
# of the Symbol font.
CHARACTERS = ((0x20, 0x7e), (0xa0, 0x17f), (0x192, 0x192), (0x218, 0x21b),
              (0x2c6, 0x2dd), (0x391, 0x3ce), (0x401, 0x45f),
              (0x2010, 0x2044), (0x20ac, 0x20ac), (0x2116, 0x2126),
              (0x2190, 0x2195), (0x2202, 0x2265), (0x25a0, 0x25cf),
              (0xfb01, 0xfb02))
INSTRUCTIONS, MORE = 0x100, 0x20


def u16(data, at):
    return struct.unpack_from('>H', data, at)[0]


def u32(data, at):
    return struct.unpack_from('>I', data, at)[0]


def tables(font):
    """A font's tables by tag."""
    return {font[at:at + 4].decode(): font[u32(font, at + 8):u32(font, at + 8) + u32(font, at + 12)]
            for at in range(12, 12 + 16 * u16(font, 4), 16)}


def characters(cmap):
    """Glyph by code point, from the format 4 subtable for Windows."""
    at = next(u32(cmap, r + 4) for r in range(4, 4 + 8 * u16(cmap, 2), 8)
              if (u16(cmap, r), u16(cmap, r + 2)) == (3, 1))
    count = u16(cmap, at + 6)
    ends, starts = at + 14, at + 16 + count
    deltas, offsets = starts + count, starts + 2 * count
    found = {}
    for segment in range(0, count, 2):
        delta, offset = u16(cmap, deltas + segment), u16(cmap, offsets + segment)
        for code in range(u16(cmap, starts + segment), u16(cmap, ends + segment) + 1):
            glyph = code
            if offset:
                glyph = u16(cmap, offsets + segment + offset + 2 * (code - u16(cmap, starts + segment)))
            if code != 0xffff and glyph:
                found[code] = (glyph + delta) & 0xffff
    return found


def components(glyph):
    """Offset and flags of each component of a composite glyph."""
    if len(glyph) < 10 or struct.unpack_from('>h', glyph)[0] >= 0:
        return
    at, flags = 10, MORE
    while flags & MORE:
        flags = u16(glyph, at)
        yield at, flags
        scale = 8 if flags & 0x80 else 4 if flags & 0x40 else 2 if flags & 8 else 0
        at += 4 + (4 if flags & 1 else 2) + scale


def plain(glyph, number):
    """A glyph without its instructions, its components renumbered."""
    if not glyph:
        return b''
    contours = struct.unpack_from('>h', glyph)[0]
    if contours >= 0:
        end = 10 + 2 * contours
        out = glyph[:end] + b'\0\0' + glyph[end + 2 + u16(glyph, end):]
    else:
        out, end = bytearray(glyph), 0
        for at, flags in components(glyph):
            struct.pack_into('>HH', out, at, flags & ~INSTRUCTIONS, number[u16(glyph, at + 2)])
            scale = 8 if flags & 0x80 else 4 if flags & 0x40 else 2 if flags & 8 else 0
            end = at + 4 + (4 if flags & 1 else 2) + scale
        out = bytes(out[:end])
    return out + b'\0' * (-len(out) % 4)


def character_map(glyph_of):
    """A cmap of one format 4 subtable."""
    runs = []
    for code in sorted(glyph_of):
        if runs and code == runs[-1][1] + 1 and glyph_of[code] - code == runs[-1][2]:
            runs[-1][1] = code
        else:
            runs.append([code, code, glyph_of[code] - code])
    runs.append([0xffff, 0xffff, 1])
    n = len(runs)
    power = 1 << (n.bit_length() - 1)
    body = struct.pack('>HHHH', 2 * n, 2 * power, power.bit_length() - 1, 2 * (n - power))
    body += b''.join(struct.pack('>H', r[1]) for r in runs) + b'\0\0'
    body += b''.join(struct.pack('>H', r[0]) for r in runs)
    body += b''.join(struct.pack('>H', r[2] & 0xffff) for r in runs) + bytes(2 * n)
    return struct.pack('>HHHHI', 0, 1, 3, 1, 12) + struct.pack('>HHH', 4, 6 + len(body), 0) + body


def names(name, family, style):
    """The name table: the source's copyright and license, and a new name."""
    kept = {}
    base = u16(name, 4)
    for at in range(6, 6 + 12 * u16(name, 2), 12):
        platform, _, language, which, length, offset = struct.unpack_from('>6H', name, at)
        if platform == 3 and language == 0x409 and which in (0, 13, 14):
            kept[which] = name[base + offset:base + offset + length]
    full = family if style == 'Regular' else f'{family} {style}'
    for which, text in ((1, family), (2, style), (3, full), (4, full),
                        (6, family.replace(' ', '') + '-' + style)):
        kept[which] = text.encode('utf-16-be')
    records, text = b'', b''
    for which in sorted(kept):
        records += struct.pack('>6H', 3, 1, 0x409, which, len(kept[which]), len(text))
        text += kept[which]
    return struct.pack('>HHH', 0, len(kept), 6 + len(records)) + records + text


def assemble(parts):
    """A font file of the tables in @p parts, its checksums right."""
    n = len(parts)
    power = 1 << (n.bit_length() - 1)
    head = struct.pack('>IHHHH', 0x00010000, n, 16 * power, power.bit_length() - 1, 16 * (n - power))
    body, at = b'', 12 + 16 * n

    def total(data):
        data += b'\0' * (-len(data) % 4)
        return sum(struct.unpack(f'>{len(data) // 4}I', data)) & 0xffffffff

    for tag in sorted(parts):
        data = parts[tag]
        head += tag.encode() + struct.pack('>III', total(data), at + len(body), len(data))
        body += data + b'\0' * (-len(data) % 4)
    font = bytearray(head + body)
    where = next(u32(font, r + 8) for r in range(12, at, 16) if font[r:r + 4] == b'head')
    struct.pack_into('>I', font, where + 8, (0xb1b0afba - total(bytes(font))) & 0xffffffff)
    return bytes(font)


def cut(font, family, style):
    """@p font with the glyphs of CHARACTERS alone."""
    have = tables(font)
    wide = u16(have['head'], 50)
    count = u16(have['maxp'], 4)
    loca = struct.unpack(f'>{count + 1}{"I" if wide else "H"}', have['loca'][:(count + 1) * (4 if wide else 2)])
    outline = [have['glyf'][a * (1 if wide else 2):b * (1 if wide else 2)] for a, b in zip(loca, loca[1:])]
    glyph_of = {c: g for c, g in characters(have['cmap']).items()
                if any(a <= c <= b for a, b in CHARACTERS)}
    kept = {0} | set(glyph_of.values())
    waiting = list(kept)
    while waiting:
        glyph = outline[waiting.pop()]
        for at, _ in components(glyph):
            part = u16(glyph, at + 2)
            if part not in kept:
                kept.add(part)
                waiting.append(part)
    order = sorted(kept)
    number = {glyph: i for i, glyph in enumerate(order)}
    metrics = u16(have['hhea'], 34)
    glyf, places, hmtx = b'', [0], b''
    for glyph in order:
        glyf += plain(outline[glyph], number)
        places.append(len(glyf))
        last = min(glyph, metrics - 1)
        side = 4 * glyph + 2 if glyph < metrics else 4 * metrics + 2 * (glyph - metrics)
        hmtx += have['hmtx'][4 * last:4 * last + 2] + have['hmtx'][side:side + 2]
    head, hhea, maxp = bytearray(have['head']), bytearray(have['hhea']), bytearray(have['maxp'])
    struct.pack_into('>I', head, 8, 0)
    struct.pack_into('>H', head, 50, 1)
    struct.pack_into('>H', hhea, 34, len(order))
    struct.pack_into('>H', maxp, 4, len(order))
    struct.pack_into('>7H', maxp, 14, 1, 0, 0, 0, 0, 0, 0)
    post = struct.pack('>I', 0x00030000) + have['post'][4:32]
    return assemble({
        'OS/2': have['OS/2'], 'cmap': character_map({c: number[g] for c, g in glyph_of.items()}),
        'glyf': glyf, 'head': bytes(head), 'hhea': bytes(hhea), 'hmtx': hmtx,
        'loca': struct.pack(f'>{len(places)}I', *places), 'maxp': bytes(maxp),
        'name': names(have['name'], family, style), 'post': post})


def digest(data):
    return hashlib.sha256(data).hexdigest()


def header():
    """The checked-in faces in the order tiku_pdf_faces() takes them."""
    text = '/* Made by tools/pdf_faces.py from assets/fonts/. */\n#include "tiku_pdf.h"\n'
    for i, name in enumerate(FACES):
        data = (OUT / f'{name}.ttf').read_bytes()
        rows = (', '.join(map(str, data[at:at + 24])) for at in range(0, len(data), 24))
        text += f'static const unsigned char pdf_face_{i}[] = {{\n' + ',\n'.join(rows) + '\n};\n'
    return text + 'static const tiku_pdf_face_t surface_pdf_faces[] = {\n' + ''.join(
        f'    {{pdf_face_{i}, sizeof pdf_face_{i}}},\n' for i in range(len(FACES))) + '};\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--source', type=Path, default=SOURCE, help='the folder of Liberation TrueType files')
    parser.add_argument('--check', action='store_true', help='compare with the checked-in faces')
    parser.add_argument('--header', type=Path, help='write the checked-in faces as a C header')
    args = parser.parse_args()
    if args.header:
        args.header.write_text(header())
        return
    record = OUT / 'provenance.json'
    if args.check:
        faces = json.loads(record.read_text())
        wrong = [n for n in FACES if digest((OUT / f'{n}.ttf').read_bytes()) != faces[n]['sha256']]
        for name, (source, family, style) in FACES.items():
            path = args.source / f'{source}.ttf'
            if path.is_file() and digest(path.read_bytes()) == faces[name]['source_sha256'] and \
                    digest(cut(path.read_bytes(), family, style)) != faces[name]['sha256']:
                wrong.append(name)
        if wrong:
            sys.exit('assets/fonts differs from what tools/pdf_faces.py makes: ' + ', '.join(sorted(set(wrong))))
        return
    faces = {}
    OUT.mkdir(parents=True, exist_ok=True)
    for name, (source, family, style) in FACES.items():
        font = (args.source / f'{source}.ttf').read_bytes()
        made = cut(font, family, style)
        (OUT / f'{name}.ttf').write_bytes(made)
        faces[name] = {'source': f'{source}.ttf', 'source_sha256': digest(font), 'sha256': digest(made)}
        print(f'{name}.ttf: {len(made)} bytes, {u16(tables(made)["maxp"], 4)} glyphs')
    record.write_text(json.dumps(faces, indent=2) + '\n')


if __name__ == '__main__':
    main()
