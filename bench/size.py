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
# link map and the installer's flash slots, and judges each region against
# the committed limits.
#
# SPDX-License-Identifier: Apache-2.0

"""Measure a P4X candidate's flash, PSRAM and SRAM regions and judge them against limits."""
import hashlib
import json
import os
import re
import struct

LIMITS_SCHEMA = 1
P4X_FILES = ('worker.bin', 'assets.bin', 'worker.elf', 'native.map')
P4X_REGIONS = ('worker.bin', 'assets.bin', '.surface_zero', 'HP SRAM tier')
TIER_SYMBOLS = ('__tier_sram_start', '__tier_sram_end')

_HEX = r'0x[0-9a-fA-F]+'
_SECTION = re.compile(rf'^(\.[\w.$]+)(?:\s+({_HEX})\s+({_HEX}))?\s*$')
_PLACEMENT = re.compile(rf'^\s+({_HEX})\s+({_HEX})\s*$')
_ASSIGNMENT = re.compile(rf'^\s+({_HEX})\s+([A-Za-z_$][\w.$]*)\s+=\s')
_SIZEOF_LIMIT = re.compile(rf'ASSERT \(\(SIZEOF \((\.[\w.$]+)\) <= ({_HEX}|\d+)\)')


class SizeError(ValueError):
    """The inputs cannot be measured, or they do not come from one link."""


def _read_text(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError as e:
        raise SizeError(f'{path}: {e.strerror or e}') from e


def installer_slots(path):
    """Return the BOOT, ASSETS and PACKAGES flash offsets the installer at ``path`` assigns."""
    text = _read_text(path)
    slots = {}
    for name in ('BOOT', 'ASSETS', 'PACKAGES'):
        found = re.findall(rf'^{name} = ({_HEX}|\d+)\s*$', text, re.M)
        if len(found) != 1:
            raise SizeError(f'{path}: expected one assignment of {name}, found {len(found)}')
        slots[name] = int(found[0], 0)
    return slots


def read_map(path):
    """Read a GNU ld map file.

    Returns ``memory`` (region name to origin and length), ``sections`` (output
    section name to address and size), ``symbols`` (symbol assignment name to
    value; a later assignment replaces an earlier one) and ``sizeof_limits``
    (section name to the bound of an ``ASSERT (SIZEOF (...) <= n)``).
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
            sizeof_limits[found.group(1)] = int(found.group(2), 0)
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


def measure_p4x(directory, installer):
    """Measure the P4X candidate in ``directory`` against the slots of ``installer``.

    Returns one dict per name in P4X_REGIONS with ``name``, ``span``, ``used``,
    ``limit`` and ``remaining``; the SRAM tier has no used or limit figure, and
    its remaining bytes are its size.  Raises SizeError when a file is missing
    or unreadable, or when the files, the map and the installer disagree.
    """
    paths = {name: os.path.join(directory, name) for name in P4X_FILES}
    for name, path in paths.items():
        if not os.path.isfile(path):
            raise SizeError(f'{path}: missing; a P4X candidate needs {", ".join(P4X_FILES)}')
    slots = installer_slots(installer)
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
    if assets_limit != slots['PACKAGES'] - slots['ASSETS']:
        raise SizeError(f'the link allows {assets_limit} bytes for .surface_assets but the '
                        f'installer slot holds {slots["PACKAGES"] - slots["ASSETS"]}')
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
        {'name': 'worker.bin', 'span': f'{slots["BOOT"]:#x} to {slots["ASSETS"]:#x}',
         'used': worker, 'limit': slots['ASSETS'] - slots['BOOT']},
        {'name': 'assets.bin', 'span': f'{slots["ASSETS"]:#x} to {slots["PACKAGES"]:#x}',
         'used': assets, 'limit': assets_limit},
        {'name': '.surface_zero', 'span': f'ZEROS {zeros_origin:#x} + {zeros_length:#x}',
         'used': zero_used, 'limit': zeros_origin + zeros_length - zero_address},
    ]
    for row in rows:
        row['remaining'] = row['limit'] - row['used']
    rows.append({'name': 'HP SRAM tier', 'span': f'{tier[1]:#x} - {tier[0]:#x}',
                 'used': None, 'limit': None, 'remaining': tier[1] - tier[0]})
    return rows


def measure(board, directory, installer):
    """Measure the candidate for ``board`` in ``directory``; see measure_p4x().

    Raises SizeError for a board without a size profile.
    """
    if board != 'p4x_function_ev':
        raise SizeError(f'no size profile for board {board!r}')
    return measure_p4x(directory, installer)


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

    Each region in P4X_REGIONS needs an entry with a non-negative integer
    ``min_remaining`` and a ``reason``.  Raises SizeError otherwise.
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
    for name in sorted(set(P4X_REGIONS) ^ set(regions)):
        raise SizeError(f'{path}: region {name!r} is ' +
                        ('missing' if name in P4X_REGIONS else 'not measured'))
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
