#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# screens.py - Panel captures and their comparison
#
# Reads the panel's front buffer through /surface/capture, hashes the pixels
# a reference names and reports where a capture differs from its reference.
#
# SPDX-License-Identifier: Apache-2.0

"""Capture the panel of a running TikuSurface desktop and compare it.

A capture is held on the board, read in pages of run-length rows and
released.  A reference names a size, the rectangles to leave out and the
SHA-256 of the other pixels, each as two bytes of RGB565 with the high byte
first, in row order.
"""
import hashlib
import json
import re
import struct
import zlib

from . import driver
from .programs import CONTROL, CheckFailed

CAPTURE = '/surface/capture'
# Seconds to wait for a hold while a frame is in flight, and reads of one page
# before the capture fails.
HOLD_DEADLINE = 2.0
PAGE_TRIES = 3
# The board releases a hold this long after its last page read.
HOLD_SECONDS = 5.0
REFERENCE_VERSION = 1

_HEAD = re.compile(r'schema=1 held=([01]) width=(\d+) height=(\d+) front=([0-2]) row=(\d+)')
_ROW = re.compile(r'F(\d{3}) ((?:[0-9a-f]{6})+)')
_SHA = re.compile(r'[0-9a-f]{64}')


class CaptureError(driver.DriverError):
    """A page of /surface/capture is not what the board writes.  ``check``
    names the check when a seen-failing proof depends on it."""

    def __init__(self, message, check=None):
        super().__init__(message)
        self.check = check


# The check a seen-failing proof names: bench/proofs.py holds the same text.
WHOLE_ROWS = 'each page of a capture is whole rows'


class Frame:
    """The pixels of a panel: ``pixels`` holds two bytes of RGB565 a pixel,
    high byte first, in row order."""

    def __init__(self, width, height, pixels):
        if width < 1 or height < 1 or len(pixels) != 2 * width * height:
            raise ValueError(f'{len(pixels)} bytes are not {width} x {height} pixels of RGB565')
        self.width, self.height, self.pixels = width, height, bytes(pixels)

    def row(self, y):
        """The bytes of row ``y``."""
        return self.pixels[2 * y * self.width:2 * (y + 1) * self.width]

    def rgb(self):
        """The pixels as three bytes each, with the high bits of a channel
        repeated in its low bits."""
        pairs = [self.pixels[at:at + 2] for at in range(0, len(self.pixels), 2)]
        table = {}
        for pair in set(pairs):
            value = pair[0] << 8 | pair[1]
            red, green, blue = value >> 11, value >> 5 & 63, value & 31
            table[pair] = bytes((red << 3 | red >> 2, green << 2 | green >> 4,
                                 blue << 3 | blue >> 2))
        return b''.join([table[pair] for pair in pairs])


def parse_page(text):
    """Return the first line of a capture page as a dict and its rows as
    ``(row, bytes)`` pairs.

    Raises CaptureError for a first line that is not the schema's, a line
    that is not a row, a run of no pixels, a row whose runs do not add up to
    the width, a row that does not follow the one before it from ``row``,
    and a row at or past the height.
    """
    if not text.endswith('\n'):
        raise CaptureError(f'{CAPTURE}: the page does not end with a line end')
    lines = text[:-1].split('\n')
    found = _HEAD.fullmatch(lines[0])
    if not found:
        raise CaptureError(f'{CAPTURE}: first line {lines[0][:80]!r} is not the schema\'s')
    held, width, height, front, first = (int(value) for value in found.groups())
    head = {'held': held, 'width': width, 'height': height, 'front': front, 'row': first}
    if width < 1 or height < 1 or first > height:
        raise CaptureError(f'{CAPTURE}: {lines[0]!r} names no row of a panel')
    rows = []
    for line in lines[1:]:
        found = _ROW.fullmatch(line)
        if not found:
            raise CaptureError(f'{CAPTURE}: {line[:40]!r} is not a row of runs')
        number, runs = int(found.group(1)), bytes.fromhex(found.group(2))
        if number != first + len(rows):
            raise CaptureError(f'{CAPTURE}: row {number} where row {first + len(rows)} follows')
        if number >= height:
            raise CaptureError(f'{CAPTURE}: row {number} of a panel {height} high')
        pixels = bytearray()
        for at in range(0, len(runs), 3):
            if not runs[at]:
                raise CaptureError(f'{CAPTURE}: row {number} has a run of no pixels')
            pixels += runs[at + 1:at + 3] * runs[at]
        if len(pixels) != 2 * width:
            raise CaptureError(f'{CAPTURE}: row {number} has {len(pixels) // 2} pixels '
                               f'of {width}')
        rows.append((number, bytes(pixels)))
    return head, rows


class _Again(Exception):
    """A page that is to be read again from its first row."""


def _page(drv, at, seek):
    """Read the page that starts at row ``at``, after choosing that row when
    ``seek``, and return its first line and rows.

    A page is whole rows, so its length is not a sign of a cut node and
    read_text()'s bound does not apply.  Raises _Again for a page that
    cannot be read or parsed or that starts at another row, and CaptureError
    when the board holds no capture.
    """
    ended = (f'{CAPTURE}: the hold ended before row {at}; the board releases one '
             f'{HOLD_SECONDS:g} s after its last page')
    if seek:
        try:
            drv.write(CONTROL, f'capture=row:{at}')
        except driver.ShellError as error:
            if error.status != 'EINVAL':
                raise
            raise CaptureError(ended) from error
    try:
        reply = drv.command(f'read {CAPTURE}')
    except driver.LinkLost as error:
        drv.resync()
        raise _Again(str(error)) from error
    driver._shell_error(reply, f'read {CAPTURE}')
    try:
        head, rows = parse_page(reply)
    except CaptureError as error:
        raise _Again(str(error)) from error
    if not head['held']:
        raise CaptureError(ended)
    if head['row'] != at:
        raise _Again(f'{CAPTURE}: the page starts at row {head["row"]}, row {at} expected')
    return head, rows


def capture(drv, guard):
    """Hold the panel's front buffer, read it and release it; return a Frame.

    ``guard`` defers the release for a failure.  The hold is asked for until
    the board grants it, for up to HOLD_DEADLINE.  A page that cannot be read
    or parsed, or that starts at another row than the next one, is asked for
    again from that row, up to PAGE_TRIES reads of one page.  Raises
    CaptureError when a page keeps failing, when a page before the last row
    has no rows, when the size or the buffer changes between pages, and when
    the hold ended before the last row.
    """
    end = drv.clock() + HOLD_DEADLINE
    guard.defer('release the capture', lambda: _release(drv))
    while True:
        try:
            drv.write(CONTROL, 'capture=hold')
            break
        except driver.ShellError as error:
            if error.status != 'EBUSY' or drv.clock() >= end:
                raise
            drv.sleep(0.05)
    shape, rows, tries = None, [], 0
    while shape is None or len(rows) < shape[1]:
        try:
            head, page = _page(drv, len(rows), tries > 0)
        except _Again as error:
            tries += 1
            if tries >= PAGE_TRIES:
                raise CaptureError(f'{CAPTURE}: row {len(rows)} could not be read in '
                                   f'{PAGE_TRIES} pages: {error}', WHOLE_ROWS) from error
            continue
        now = (head['width'], head['height'], head['front'])
        if shape is not None and now != shape:
            raise CaptureError(f'{CAPTURE}: width, height and front read {now} after {shape}')
        if not page:
            raise CaptureError(f'{CAPTURE}: no row fits a page at row {len(rows)}')
        shape, tries = now, 0
        rows += [pixels for _number, pixels in page]
    drv.write(CONTROL, 'capture=off')
    return Frame(shape[0], shape[1], b''.join(rows))


def _release(drv):
    """Release a capture still held; one that ended is not an error."""
    try:
        drv.write(CONTROL, 'capture=off')
    except driver.ShellError as error:
        if error.status != 'EIO':
            raise


def _masks(masks, width, height):
    """Check ``masks`` as rectangles ``[x, y, w, h]`` inside the panel and
    return them as tuples."""
    out = []
    for mask in masks:
        if (not isinstance(mask, (list, tuple)) or len(mask) != 4
                or any(type(value) is not int for value in mask)):
            raise ValueError(f'mask {mask!r} is not [x, y, w, h]')
        x, y, w, h = mask
        if x < 0 or y < 0 or w < 1 or h < 1 or x + w > width or y + h > height:
            raise ValueError(f'mask {mask!r} is not inside {width} x {height}')
        out.append((x, y, w, h))
    return out


def _unmasked(frame, masks):
    """Yield, for each row, the spans ``(x0, x1)`` no mask covers."""
    masks = _masks(masks, frame.width, frame.height)
    for y in range(frame.height):
        cuts = sorted((x, x + w) for x, top, w, h in masks if top <= y < top + h)
        spans, at = [], 0
        for start, stop in cuts:
            if start > at:
                spans.append((at, start))
            at = max(at, stop)
        if at < frame.width:
            spans.append((at, frame.width))
        yield y, spans


def digest(frame, masks=()):
    """The SHA-256 of the pixels of ``frame`` outside ``masks``, in row
    order, two bytes a pixel with the high byte first."""
    sha = hashlib.sha256()
    for y, spans in _unmasked(frame, masks):
        row = frame.row(y)
        for start, stop in spans:
            sha.update(row[2 * start:2 * stop])
    return sha.hexdigest()


def difference(frame, reference, masks=()):
    """Compare two frames of one size outside ``masks``.

    Returns the count of pixels that differ, their bounding box as
    ``[x, y, w, h]`` or None, and a Frame that shows the reference's pixel
    where the two agree or a mask covers, and 0xf800 where they differ.
    """
    if (frame.width, frame.height) != (reference.width, reference.height):
        raise ValueError(f'a capture of {frame.width} x {frame.height} against a reference of '
                         f'{reference.width} x {reference.height}')
    shown = bytearray(reference.pixels)
    count, left, top, right, bottom = 0, frame.width, frame.height, -1, -1
    for y, spans in _unmasked(frame, masks):
        mine, theirs = frame.row(y), reference.row(y)
        for start, stop in spans:
            if mine[2 * start:2 * stop] == theirs[2 * start:2 * stop]:
                continue
            for x in range(start, stop):
                if mine[2 * x:2 * x + 2] != theirs[2 * x:2 * x + 2]:
                    count += 1
                    left, right = min(left, x), max(right, x)
                    top, bottom = min(top, y), max(bottom, y)
                    at = 2 * (y * frame.width + x)
                    shown[at:at + 2] = b'\xf8\x00'
    box = [left, top, right - left + 1, bottom - top + 1] if count else None
    return count, box, Frame(frame.width, frame.height, shown)


def _chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))


def png(frame):
    """The frame as the bytes of an 8-bit RGB PNG."""
    rgb, stride = frame.rgb(), 3 * frame.width
    raw = b''.join(b'\0' + rgb[y * stride:(y + 1) * stride] for y in range(frame.height))
    head = struct.pack('>IIBBBBB', frame.width, frame.height, 8, 2, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + _chunk(b'IHDR', head) + _chunk(b'IDAT', zlib.compress(raw, 6))
            + _chunk(b'IEND', b''))


def unpng(data):
    """Return the Frame a PNG written by png() holds.

    Raises ValueError for another kind of PNG, a chunk whose check does not
    match, or a pixel whose low bits are not those png() writes.
    """
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG')
    at, head, body = 8, None, b''
    while at < len(data):
        if at + 12 > len(data):
            raise ValueError('a PNG chunk is cut')
        size, kind = struct.unpack('>I4s', data[at:at + 8])
        payload = data[at + 8:at + 8 + size]
        if len(payload) != size or data[at + 8 + size:at + 12 + size] != struct.pack(
                '>I', zlib.crc32(kind + payload)):
            raise ValueError(f'the PNG chunk {kind!r} fails its check')
        if kind == b'IHDR':
            head = struct.unpack('>IIBBBBB', payload)
        elif kind == b'IDAT':
            body += payload
        at += 12 + size
    if head is None or head[2:] != (8, 2, 0, 0, 0):
        raise ValueError('not an 8-bit RGB PNG without interlace')
    width, height = head[:2]
    raw, stride = zlib.decompress(body), 3 * width + 1
    if len(raw) != height * stride or any(raw[y * stride] for y in range(height)):
        raise ValueError('the PNG rows are not unfiltered rows of the size named')
    body = b''.join(raw[y * stride + 1:(y + 1) * stride] for y in range(height))
    triples = [body[at:at + 3] for at in range(0, len(body), 3)]
    table = {}
    for triple in set(triples):
        red, green, blue = triple
        value = (red >> 3) << 11 | (green >> 2) << 5 | blue >> 3
        table[triple] = value.to_bytes(2, 'big')
    frame = Frame(width, height, b''.join([table[triple] for triple in triples]))
    if frame.rgb() != body:
        raise ValueError('the PNG holds colours RGB565 does not')
    return frame


def blank(frame, masks, colour):
    """Return ``frame`` with the pixels of ``masks`` in ``colour``, an
    RGB565 value: a picture that shows nothing of what a reference leaves
    out."""
    pixels = bytearray(frame.pixels)
    for x, y, w, h in _masks(masks, frame.width, frame.height):
        for row in range(y, y + h):
            at = 2 * (row * frame.width + x)
            pixels[at:at + 2 * w] = colour.to_bytes(2, 'big') * w
    return Frame(frame.width, frame.height, pixels)


def reference(frame, masks, identity):
    """The reference record of ``frame`` outside ``masks``.

    ``identity`` gives what the pixels depend on beside the image's code:
    the ``foundation`` and ``assets`` revisions and the ``fixture`` ID.
    """
    for name in ('foundation', 'assets', 'fixture'):
        if not isinstance(identity.get(name), str) or not identity[name]:
            raise ValueError(f'a reference names its {name}')
    return {'version': REFERENCE_VERSION, 'width': frame.width, 'height': frame.height,
            'masks': [list(mask) for mask in _masks(masks, frame.width, frame.height)],
            'sha256': digest(frame, masks),
            **{name: identity[name] for name in ('foundation', 'assets', 'fixture')}}


def load_reference(path):
    """Read and check the reference record at ``path``."""
    record = json.loads(path.read_text())
    keys = {'version', 'width', 'height', 'masks', 'sha256', 'foundation', 'assets', 'fixture'}
    if not isinstance(record, dict) or set(record) != keys:
        raise ValueError(f'{path}: the fields are not those of a reference')
    if record['version'] != REFERENCE_VERSION:
        raise ValueError(f'{path}: version {record["version"]!r}')
    if any(type(record[name]) is not int or record[name] < 1 for name in ('width', 'height')):
        raise ValueError(f'{path}: width and height are not sizes')
    if not isinstance(record['sha256'], str) or not _SHA.fullmatch(record['sha256']):
        raise ValueError(f'{path}: sha256 is not 64 hexadecimal digits')
    if not isinstance(record['masks'], list):
        raise ValueError(f'{path}: masks is not a list')
    try:
        _masks(record['masks'], record['width'], record['height'])
    except ValueError as error:
        raise ValueError(f'{path}: {error}') from error
    for name in ('foundation', 'assets', 'fixture'):
        if not isinstance(record[name], str) or not record[name]:
            raise ValueError(f'{path}: {name} is not named')
    return record


def judge(state, frame, record, pixels=None, out=None):
    """Compare a capture of ``state`` with its reference record.

    Returns a dict with ``match``.  On a mismatch it carries the capture's
    hash and the reference's and, when ``out`` is a directory, the path of
    the capture written there as ``<state>.png``.  With ``pixels``, the
    reference's Frame, whose hash must be the record's, it also carries the
    count of changed pixels and their box and writes ``<state>-diff.png``.
    Raises CheckFailed when the capture is not of the reference's size.
    """
    if (frame.width, frame.height) != (record['width'], record['height']):
        raise CheckFailed(f'{state}: a capture of {frame.width} x {frame.height} against a '
                          f'reference of {record["width"]} x {record["height"]}')
    seen = digest(frame, record['masks'])
    if seen == record['sha256']:
        return {'state': state, 'match': True, 'sha256': seen}
    result = {'state': state, 'match': False, 'sha256': seen, 'reference': record['sha256']}
    if out is not None:
        out.mkdir(parents=True, exist_ok=True)
        (out / f'{state}.png').write_bytes(png(frame))
        result['capture'] = str(out / f'{state}.png')
    if pixels is not None:
        if (pixels.width, pixels.height) != (frame.width, frame.height) or digest(
                pixels, record['masks']) != record['sha256']:
            raise CheckFailed(f'{state}: the reference pixels are not those the reference hashes')
        count, box, shown = difference(frame, pixels, record['masks'])
        result.update(changed=count, box=box)
        if out is not None:
            (out / f'{state}-diff.png').write_bytes(png(shown))
            result['difference'] = str(out / f'{state}-diff.png')
    return result
