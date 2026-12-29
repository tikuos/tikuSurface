#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# size.py - Candidate region sizes
#
# Measures the regions of a P4X candidate from its deployable files, boot ELF,
# link map and the board's flash layout, those of an EK-RA8P1 candidate
# from its ELF and link map, and those of an S31 candidate from its image,
# partition table, ELF and link map, and judges each region against the
# committed limits.
#
# SPDX-License-Identifier: Apache-2.0

"""Measure a candidate's flash, external memory and SRAM regions and judge them against limits."""
import hashlib
import json
import os
import re
import struct

LIMITS_SCHEMA = 1
P4X_FILES = ('worker.bin', 'assets.bin', 'worker.elf', 'native.map')
P4X_REGIONS = ('worker.bin', 'assets.bin', '.surface_zero', 'HP SRAM tier')
TIER_SYMBOLS = ('__tier_sram_start', '__tier_sram_end')
RA8P1_FILES = ('native.elf', 'main.map')
RA8P1_REGIONS = ('MRAM code', '.persistent', '.surface_image', 'SDRAM', 'SRAM tier')
# The symbols an EK-RA8P1 link places by what it holds: native.elf and
# main.map must agree on each.
RA8P1_LINKED = ('__data_end', '__persistent_end', '__surface_image_end',
                '__surface_psram_bss_end') + TIER_SYMBOLS
# The symbols of the board's layout that measure_ra8p1() reads from the map.
RA8P1_LAYOUT = ('__flash_start', '__tiku_code_limit', '__data_load', '__data_start',
                '__persistent_start', '__tiku_nvm_mram_end', '__surface_image_start',
                '__surface_nor_start')
S31_FILES = ('main.bin', 'partition-table.bin', 'main.elf', 'main.map')
S31_REGIONS = ('main.bin', 'flash constants', 'flash code', 'PSRAM statics', 'SRAM tier')
# The symbols an S31 link places by what it holds: main.elf and main.map
# must agree on each.
S31_LINKED = ('__tiku_s31_irom_start', '__tiku_s31_irom_end',
              '__surface_psram_bss_end') + TIER_SYMBOLS
FILES = {'p4x_function_ev': P4X_FILES, 'ra8p1': RA8P1_FILES, 'esp32s31_korvo1': S31_FILES}
REGIONS = {'p4x_function_ev': P4X_REGIONS, 'ra8p1': RA8P1_REGIONS,
           'esp32s31_korvo1': S31_REGIONS}

_HEX = r'0x[0-9a-fA-F]+'
_SECTION = re.compile(rf'^(\.[\w.$]+)(?:\s+({_HEX})\s+({_HEX}))?\s*$')
_PLACEMENT = re.compile(rf'^\s+({_HEX})\s+({_HEX})\s*$')
_ASSIGNMENT = re.compile(rf'^\s+({_HEX})\s+([A-Za-z_$][\w.$]*)\s+=\s')
_SIZEOF_LIMIT = re.compile(rf'ASSERT \(\(SIZEOF \((\.[\w.$]+)\) <= ({_HEX}|\d+|[A-Za-z_$][\w.$]*)\)')


class SizeError(ValueError):
    """The inputs cannot be measured, or they do not come from one link."""


def _read_text(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError as e:
        raise SizeError(f'{path}: {e.strerror or e}') from e


def flash_slots(path):
    """Return the (start, end) of BOOT and DESKTOP in the flash layout at ``path``,
    TikuOS's arch/esp32p4/flash_layout_p4x.def."""
    text = _read_text(path)
    slots = {}
    for name in ('BOOT', 'DESKTOP'):
        found = re.findall(rf'^TIKU_P4_FLASH_RANGE\({name}, ({_HEX}), ({_HEX})\)\s*$', text, re.M)
        if len(found) != 1:
            raise SizeError(f'{path}: expected one range {name}, found {len(found)}')
        slots[name] = tuple(int(end, 0) for end in found[0])
    return slots


def read_map(path):
    """Read a GNU ld map file.

    Returns ``memory`` (region name to origin and length), ``sections`` (output
    section name to address and size), ``symbols`` (symbol assignment name to
    value; a later assignment replaces an earlier one) and ``sizeof_limits``
    (section name to the bound of an ``ASSERT (SIZEOF (...) <= n)``, where n is a
    number or a symbol of the map).
    """
    lines = _read_text(path).splitlines()
    memory, sections, symbols, sizeof_limits = {}, {}, {}, {}
    try:
        start = lines.index('Memory Configuration')
        script = lines.index('Linker script and memory map')
    except ValueError as e:
        raise SizeError(f'{path}: not a GNU ld map file') from e
    for line in lines[start + 1:script]:
        fields = line.split()
        if len(fields) >= 3 and fields[0] not in ('Name', '*default*'):
            try:
                memory[fields[0]] = (int(fields[1], 16), int(fields[2], 16))
            except ValueError:
                continue
    for index in range(script + 1, len(lines)):
        line = lines[index]
        found = _SECTION.match(line)
        if found:
            if found.group(2):
                sections[found.group(1)] = (int(found.group(2), 16), int(found.group(3), 16))
            elif index + 1 < len(lines):
                placed = _PLACEMENT.match(lines[index + 1])
                if placed:
                    sections[found.group(1)] = (int(placed.group(1), 16), int(placed.group(2), 16))
            continue
        found = _ASSIGNMENT.match(line)
        if found:
            symbols[found.group(2)] = int(found.group(1), 16)
        found = _SIZEOF_LIMIT.search(line)
        if found:
            sizeof_limits[found.group(1)] = found.group(2)
    for section, bound in sizeof_limits.items():
        if bound[0].isdigit():
            sizeof_limits[section] = int(bound, 0)
        elif bound in symbols:
            sizeof_limits[section] = symbols[bound]
        else:
            raise SizeError(f'{path}: {section} is bounded by {bound}, which the map does not define')
    return {'memory': memory, 'sections': sections, 'symbols': symbols,
            'sizeof_limits': sizeof_limits}


def read_elf_symbols(path):
    """Return the named symbols of a little-endian ELF32 file as a name-to-value dict."""
    try:
        with open(path, 'rb') as f:
            data = f.read()
    except OSError as e:
        raise SizeError(f'{path}: {e.strerror or e}') from e
    if len(data) < 52 or data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
        raise SizeError(f'{path}: not a little-endian ELF32 file')
    shoff, = struct.unpack_from('<I', data, 32)
    shentsize, shnum = struct.unpack_from('<HH', data, 46)
    if shentsize != 40 or shoff + shnum * 40 > len(data):
        raise SizeError(f'{path}: ELF section headers lie outside the file')
    headers = [struct.unpack_from('<10I', data, shoff + i * 40) for i in range(shnum)]
    symbols = {}
    for header in headers:
        if header[1] != 2:      # SHT_SYMTAB
            continue
        offset, length, link = header[4], header[5], header[6]
        if link >= shnum or offset + length > len(data):
            raise SizeError(f'{path}: ELF symbol table lies outside the file')
        names_at, names_len = headers[link][4], headers[link][5]
        names = data[names_at:names_at + names_len]
        for at in range(offset, offset + length - 15, 16):
            name_off, value = struct.unpack_from('<II', data, at)
            if name_off:
                end = names.find(b'\0', name_off)
                symbols[names[name_off:end if end >= 0 else None].decode('utf-8', 'replace')] = value
    return symbols


def measure_p4x(directory, layout):
    """Measure the P4X candidate in ``directory`` against the flash ranges of ``layout``.

    Returns one dict per name in P4X_REGIONS with ``name``, ``span``, ``used``,
    ``limit`` and ``remaining``; the SRAM tier has no used or limit figure, and
    its remaining bytes are its size.  Raises SizeError when a file is missing
    or unreadable, or when the files, the map and the layout disagree.
    """
    paths = {name: os.path.join(directory, name) for name in P4X_FILES}
    for name, path in paths.items():
        if not os.path.isfile(path):
            raise SizeError(f'{path}: missing; a P4X candidate needs {", ".join(P4X_FILES)}')
    slots = flash_slots(layout)
    link = read_map(paths['native.map'])
    elf = read_elf_symbols(paths['worker.elf'])
    worker = os.path.getsize(paths['worker.bin'])
    assets = os.path.getsize(paths['assets.bin'])

    for name in ('.surface_assets', '.surface_zero'):
        if name not in link['sections']:
            raise SizeError(f'{paths["native.map"]}: no {name} output section')
    if link['sections']['.surface_assets'][1] != assets:
        raise SizeError(f'assets.bin holds {assets} bytes but the map places '
                        f'{link["sections"][".surface_assets"][1]} in .surface_assets: '
                        'the files come from different links')
    assets_limit = link['sizeof_limits'].get('.surface_assets')
    if assets_limit is None:
        raise SizeError(f'{paths["native.map"]}: no SIZEOF (.surface_assets) assertion')
    boot, desktop = slots['BOOT'], slots['DESKTOP']
    if assets_limit != desktop[1] - desktop[0]:
        raise SizeError(f'the link allows {assets_limit} bytes for .surface_assets but its '
                        f'flash range holds {desktop[1] - desktop[0]}')
    if 'ZEROS' not in link['memory']:
        raise SizeError(f'{paths["native.map"]}: no ZEROS memory region')
    zeros_origin, zeros_length = link['memory']['ZEROS']
    zero_address, zero_used = link['sections']['.surface_zero']
    tier = []
    for name in TIER_SYMBOLS:
        if name not in link['symbols'] or name not in elf:
            raise SizeError(f'{name} is not in both worker.elf and native.map')
        if link['symbols'][name] != elf[name]:
            raise SizeError(f'{name} is {elf[name]:#x} in worker.elf and '
                            f'{link["symbols"][name]:#x} in native.map')
        tier.append(elf[name])

    rows = [
        {'name': 'worker.bin', 'span': f'{boot[0]:#x} to {boot[1]:#x}',
         'used': worker, 'limit': boot[1] - boot[0]},
        {'name': 'assets.bin', 'span': f'{desktop[0]:#x} to {desktop[1]:#x}',
         'used': assets, 'limit': assets_limit},
        {'name': '.surface_zero', 'span': f'ZEROS {zeros_origin:#x} + {zeros_length:#x}',
         'used': zero_used, 'limit': zeros_origin + zeros_length - zero_address},
    ]
    for row in rows:
        row['remaining'] = row['limit'] - row['used']
    rows.append({'name': 'HP SRAM tier', 'span': f'{tier[1]:#x} - {tier[0]:#x}',
                 'used': None, 'limit': None, 'remaining': tier[1] - tier[0]})
    return rows


def measure_ra8p1(directory):
    """Measure the EK-RA8P1 candidate in ``directory``.

    Returns one dict per name in RA8P1_REGIONS, shaped as measure_p4x()'s:
    the code and initialised data in code MRAM up to ``__tiku_code_limit``;
    ``.persistent`` in the persist partition; ``.surface_image`` in the
    SURFACE_NOR region from its load address; the bytes of SURFACE_RAM the
    link places, where the remaining bytes are those the image attaches at
    boot; and the SRAM tier, which has no used or limit figure.  Raises
    SizeError when a file is missing or unreadable, or when native.elf and
    main.map disagree on a symbol of RA8P1_LINKED.
    """
    paths = {name: os.path.join(directory, name) for name in RA8P1_FILES}
    for name, path in paths.items():
        if not os.path.isfile(path):
            raise SizeError(f'{path}: missing; an EK-RA8P1 candidate needs '
                            f'{", ".join(RA8P1_FILES)}')
    link = read_map(paths['main.map'])
    elf = read_elf_symbols(paths['native.elf'])
    at = {}
    for name in RA8P1_LINKED:
        if name not in link['symbols'] or name not in elf:
            raise SizeError(f'{name} is not in both native.elf and main.map')
        if link['symbols'][name] != elf[name]:
            raise SizeError(f'{name} is {elf[name]:#x} in native.elf and '
                            f'{link["symbols"][name]:#x} in main.map: '
                            'the files come from different links')
        at[name] = elf[name]
    for name in RA8P1_LAYOUT:
        if name not in link['symbols']:
            raise SizeError(f'{paths["main.map"]}: no assignment of {name}')
        at[name] = link['symbols'][name]
    for name in ('SURFACE_NOR', 'SURFACE_RAM'):
        if name not in link['memory']:
            raise SizeError(f'{paths["main.map"]}: no {name} memory region')
    nor_origin, nor_length = link['memory']['SURFACE_NOR']
    ram_origin, ram_length = link['memory']['SURFACE_RAM']

    rows = [
        {'name': 'MRAM code',
         'span': f'{at["__flash_start"]:#x} to {at["__tiku_code_limit"]:#x}',
         'used': at['__data_load'] + at['__data_end'] - at['__data_start'] - at['__flash_start'],
         'limit': at['__tiku_code_limit'] - at['__flash_start']},
        {'name': '.persistent',
         'span': f'{at["__persistent_start"]:#x} to {at["__tiku_nvm_mram_end"]:#x}',
         'used': at['__persistent_end'] - at['__persistent_start'],
         'limit': at['__tiku_nvm_mram_end'] - at['__persistent_start']},
        {'name': '.surface_image', 'span': f'SURFACE_NOR {nor_origin:#x} + {nor_length:#x}',
         'used': at['__surface_image_end'] - at['__surface_image_start'],
         'limit': nor_origin + nor_length - at['__surface_nor_start']},
        {'name': 'SDRAM', 'span': f'SURFACE_RAM {ram_origin:#x} + {ram_length:#x}',
         'used': at['__surface_psram_bss_end'] - ram_origin, 'limit': ram_length},
    ]
    for row in rows:
        row['remaining'] = row['limit'] - row['used']
    rows.append({'name': 'SRAM tier',
                 'span': f'{at["__tier_sram_end"]:#x} - {at["__tier_sram_start"]:#x}',
                 'used': None, 'limit': None,
                 'remaining': at['__tier_sram_end'] - at['__tier_sram_start']})
    return rows


def _read_bytes(path):
    try:
        with open(path, 'rb') as f:
            return f.read()
    except OSError as e:
        raise SizeError(f'{path}: {e.strerror or e}') from e


def application_partition(path):
    """Return the offset and size of the one application partition in the
    ESP partition table at ``path``.  Raises SizeError for a file with no
    table entry or with another count of application partitions."""
    data = _read_bytes(path)
    entries = []
    for at in range(0, len(data) - 31, 32):
        magic, kind, _subtype, offset, length = struct.unpack_from('<HBBII', data, at)
        if magic != 0x50AA:
            break
        entries.append((kind, offset, length))
    if not entries:
        raise SizeError(f'{path}: no partition table')
    apps = [(offset, length) for kind, offset, length in entries if kind == 0]
    if len(apps) != 1:
        raise SizeError(f'{path}: holds {len(apps)} application partitions, not one')
    return apps[0]


def image_segments(path):
    """Return the load address and length of each segment the ESP application
    image at ``path`` lists, as a dict.  Raises SizeError for a file that does
    not begin as an application image or whose segments run past its end."""
    data = _read_bytes(path)
    if len(data) < 24 or data[0] != 0xE9:
        raise SizeError(f'{path}: not an application image')
    segments, at = {}, 24
    for index in range(data[1]):
        if at + 8 > len(data):
            raise SizeError(f'{path}: segment {index} lies outside the file')
        address, length = struct.unpack_from('<II', data, at)
        at += 8 + length
        if at > len(data):
            raise SizeError(f'{path}: segment {index} lies outside the file')
        segments[address] = length
    return segments


def measure_s31(directory):
    """Measure the S31 candidate in ``directory``.

    Returns one dict per name in S31_REGIONS, shaped as measure_p4x()'s:
    main.bin in the application partition of partition-table.bin; the
    constants in DROM; the code in IROM from ``__tiku_s31_irom_start``; the
    desktop's statics in PSRAMSTATIC; and the SRAM tier, which has no used or
    limit figure.  Raises SizeError when a file is missing or unreadable, when
    main.elf and main.map disagree on a symbol of S31_LINKED, or when
    main.bin has no segment at the constants or at the code as long as the
    map's, to a multiple of 4.
    """
    paths = {name: os.path.join(directory, name) for name in S31_FILES}
    for name, path in paths.items():
        if not os.path.isfile(path):
            raise SizeError(f'{path}: missing; an S31 candidate needs {", ".join(S31_FILES)}')
    link = read_map(paths['main.map'])
    elf = read_elf_symbols(paths['main.elf'])
    at = {}
    for name in S31_LINKED:
        if name not in link['symbols'] or name not in elf:
            raise SizeError(f'{name} is not in both main.elf and main.map')
        if link['symbols'][name] != elf[name]:
            raise SizeError(f'{name} is {elf[name]:#x} in main.elf and '
                            f'{link["symbols"][name]:#x} in main.map: '
                            'the files come from different links')
        at[name] = elf[name]
    for name in ('DROM', 'IROM', 'PSRAMSTATIC'):
        if name not in link['memory']:
            raise SizeError(f'{paths["main.map"]}: no {name} memory region')
    if '.flash.rodata' not in link['sections']:
        raise SizeError(f'{paths["main.map"]}: no .flash.rodata output section')
    drom, irom, static = (link['memory'][name] for name in ('DROM', 'IROM', 'PSRAMSTATIC'))
    constants = link['sections']['.flash.rodata'][1]
    code = at['__tiku_s31_irom_end'] - at['__tiku_s31_irom_start']
    segments = image_segments(paths['main.bin'])
    for what, address, length in (('constants', drom[0], constants),
                                  ('code', at['__tiku_s31_irom_start'], code)):
        if segments.get(address) != (length + 3) // 4 * 4:
            raise SizeError(f'main.bin has no segment of {length} bytes of {what} at '
                            f'{address:#x}: the files come from different links')
    offset, partition = application_partition(paths['partition-table.bin'])

    rows = [
        {'name': 'main.bin', 'span': f'{offset:#x} to {offset + partition:#x}',
         'used': os.path.getsize(paths['main.bin']), 'limit': partition},
        {'name': 'flash constants', 'span': f'DROM {drom[0]:#x} + {drom[1]:#x}',
         'used': constants, 'limit': drom[1]},
        {'name': 'flash code', 'span': f'IROM {irom[0]:#x} + {irom[1]:#x}',
         'used': code, 'limit': irom[0] + irom[1] - at['__tiku_s31_irom_start']},
        {'name': 'PSRAM statics', 'span': f'PSRAMSTATIC {static[0]:#x} + {static[1]:#x}',
         'used': at['__surface_psram_bss_end'] - static[0], 'limit': static[1]},
    ]
    for row in rows:
        row['remaining'] = row['limit'] - row['used']
    rows.append({'name': 'SRAM tier',
                 'span': f'{at["__tier_sram_end"]:#x} - {at["__tier_sram_start"]:#x}',
                 'used': None, 'limit': None,
                 'remaining': at['__tier_sram_end'] - at['__tier_sram_start']})
    return rows


def files(board):
    """Return the names of the files a candidate for ``board`` holds beside
    its manifest.  Raises SizeError for a board without a size profile."""
    if board not in FILES:
        raise SizeError(f'no size profile for board {board!r}')
    return FILES[board]


def measure(board, directory, layout):
    """Measure the candidate for ``board`` in ``directory``; see measure_p4x(),
    measure_ra8p1() and measure_s31().  ``layout`` is read for the P4X
    alone.

    Raises SizeError for a board without a size profile.
    """
    files(board)
    if board == 'ra8p1':
        return measure_ra8p1(directory)
    if board == 'esp32s31_korvo1':
        return measure_s31(directory)
    return measure_p4x(directory, layout)


def read_candidate(path):
    """Read the candidate manifest at ``path``.

    Returns its ``board``, the ``directory`` that holds the manifest and the
    candidate's files, and ``parent``: the manifest's ``parent_regions``, a
    dict of region name to a dict with the parent's integer ``remaining``, or
    None.  Raises SizeError for any other shape.
    """
    try:
        data = json.loads(_read_text(path))
    except json.JSONDecodeError as e:
        raise SizeError(f'{path}: {e}') from e
    if not isinstance(data, dict) or not isinstance(data.get('board'), str):
        raise SizeError(f'{path}: the manifest names no board')
    parent = data.get('parent_regions')
    if parent is not None and (not isinstance(parent, dict) or any(
            not isinstance(entry, dict) or type(entry.get('remaining')) is not int
            for entry in parent.values())):
        raise SizeError(f'{path}: parent_regions must map each region to an integer remaining')
    return {'board': data['board'], 'directory': os.path.dirname(os.path.abspath(path)),
            'parent': parent}


def file_digests(directory, names):
    """Return the SHA-256 of each named file in ``directory``."""
    digests = {}
    for name in names:
        sha = hashlib.sha256()
        try:
            with open(os.path.join(directory, name), 'rb') as f:
                for block in iter(lambda: f.read(1 << 20), b''):
                    sha.update(block)
        except OSError as e:
            raise SizeError(f'{os.path.join(directory, name)}: {e.strerror or e}') from e
        digests[name] = sha.hexdigest()
    return digests


def load_limits(path, board):
    """Read the committed limits at ``path`` for ``board``.

    Each region the board's profile measures needs an entry with a
    non-negative integer ``min_remaining`` and a ``reason``.  Raises SizeError
    otherwise, and for a board without a size profile.
    """
    try:
        data = json.loads(_read_text(path))
    except json.JSONDecodeError as e:
        raise SizeError(f'{path}: {e}') from e
    if not isinstance(data, dict) or data.get('schema') != LIMITS_SCHEMA:
        raise SizeError(f'{path}: schema must be {LIMITS_SCHEMA}')
    if data.get('board') != board:
        raise SizeError(f'{path}: limits are for board {data.get("board")!r}, not {board!r}')
    regions = data.get('regions')
    if not isinstance(regions, dict):
        raise SizeError(f'{path}: no regions')
    files(board)
    for name in sorted(set(REGIONS[board]) ^ set(regions)):
        raise SizeError(f'{path}: region {name!r} is ' +
                        ('missing' if name in REGIONS[board] else 'not measured'))
    for name, entry in regions.items():
        need = entry.get('min_remaining') if isinstance(entry, dict) else None
        if type(need) is not int or need < 0 or not entry.get('reason'):
            raise SizeError(f'{path}: {name}: needs a non-negative integer min_remaining '
                            'and a reason')
    return data


def judge(rows, limits, parent=None):
    """Mark each row ``passed`` or ``failed`` against ``limits`` and return the rows.

    A row fails when it uses more than its limit or keeps fewer remaining bytes
    than its ``min_remaining``.  With ``parent``, a dict of region name to a
    dict holding the parent's ``remaining``, each row gains ``difference``, the
    change in remaining bytes; it is None for a region the parent lacks.
    """
    for row in rows:
        need = limits['regions'][row['name']]['min_remaining']
        row['min_remaining'] = need
        reasons = []
        if row['limit'] is not None and row['used'] > row['limit']:
            reasons.append(f'{row["used"] - row["limit"]:,} bytes over its limit')
        if row['remaining'] < need:
            reasons.append(f'{row["remaining"]:,} bytes remaining, {need:,} required')
        row['status'] = 'failed' if reasons else 'passed'
        row['reason'] = '; '.join(reasons)
        before = (parent or {}).get(row['name'])
        row['difference'] = None if before is None else row['remaining'] - before['remaining']
    return rows


def render(rows):
    """Return the rows as a Markdown table of used, limit and remaining bytes."""
    def number(value):
        return '' if value is None else f'{value:,}'
    lines = ['| Region | Used bytes | Limit | Remaining bytes |', '|---|---:|---:|---:|']
    for row in rows:
        lines.append(f'| {row["name"]}, {row["span"]} | {number(row["used"])} | '
                     f'{number(row["limit"])} | {number(row["remaining"])} |')
    return '\n'.join(lines)
