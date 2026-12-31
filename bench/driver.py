#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# driver.py - Board shell driver
#
# Drives a TikuSurface board through the TikuOS shell's read and write
# commands over a byte link: records and lists checked against schemas,
# writes followed by polls, framed streams, reset detection, the fixture
# package and a guard that restores the desktop on every exit.
#
# SPDX-License-Identifier: Apache-2.0

"""Read, write and stream through the TikuOS shell, and restore the desktop afterwards.

The link is any object with ``write(data)`` and ``read(timeout)``; ``read``
returns the bytes that arrived within ``timeout`` seconds, or ``b''``.
"""
import hashlib
import re
import time

# The shell keeps 255 bytes of a line and drops the rest (TIKU_SHELL_LINE_SIZE).
LINE_MAX = 255
# A read prints at most this many bytes of a node and cuts a longer one
# (TIKU_SHELL_READ_MAX less the VFS's terminator).  `read <path> <line>` pages
# within the same bytes, so the rest of a cut node is out of reach.
READ_MAX = 8191
# /sys/uptime value below which a reset cannot be told from elapsed time.
UPTIME_FLOOR = 3

_CSI = re.compile(r'\x1b\[[0-9;?]*[@-~]')
_OPEN_ESCAPE = re.compile(r'\x1b(?:\[[0-9;?]*)?$')
_PROMPT = re.compile(r'tikuOS(?::[^>\n]*)?> ')
_TOKEN = re.compile(r"^[!#-&(-~]+$")
# What the shell prints for a Ctrl-C before its prompt.  The driver never sends
# one; a Terminal that closes injects one into the shell's input line.
INTERRUPTED = '^C\n'
_SHELL_ERRORS = (
    re.compile(r"^(?:read|write): cannot (?:read|write) '[^']*' \(([^)]*)\)$"),
    re.compile(r'^(Unknown command): '),
    re.compile(r'^(Usage): '),
    re.compile(r'^shell: (.*)$'),
)


class DriverError(RuntimeError):
    """A command could not be sent, or its reply is not what the shell prints."""


class LinkLost(DriverError):
    """The link failed, or no prompt arrived before the deadline."""


class ShellError(DriverError):
    """The shell refused the command; ``status`` names the reason it printed."""

    def __init__(self, message, status):
        super().__init__(message)
        self.status = status


class RecordError(DriverError):
    """A reply does not match the schema or the list layout it was read against."""


class StreamError(DriverError):
    """A framed stream ended early, carried a bad row or exceeded its bound."""


class WaitError(DriverError):
    """A condition did not hold by its deadline; ``last`` is the last value observed."""

    def __init__(self, message, last):
        super().__init__(message)
        self.last = last


class FixtureError(DriverError):
    """The fixture package was not installed, or the inventory disagrees with it."""


class CleanupError(DriverError):
    """The desktop guard could not restore what it saved."""


class PackageStatus(RuntimeError):
    """A package channel request returned a nonzero status."""

    def __init__(self, op, status):
        super().__init__(f'package command {op} returned {status}')
        self.status = status


class Field:
    """One field of a record.

    ``kind`` is ``uint``, ``int``, ``enum`` (one of ``choices``), ``hex``
    (lower-case digits, ``length`` of them when given) or ``text``.  A field
    with a ``unit`` is printed as ``<name>_<unit>``.  ``lo`` and ``hi`` bound
    numbers.
    """

    def __init__(self, name, kind='uint', unit=None, lo=None, hi=None, choices=None,
                 length=None):
        self.name, self.kind, self.unit = name, kind, unit
        self.lo, self.hi, self.choices, self.length = lo, hi, choices, length
        self.key = name if unit is None else f'{name}_{unit}'

    def parse(self, value, where):
        if self.kind in ('uint', 'int'):
            if not re.fullmatch(r'\d+' if self.kind == 'uint' else r'-?\d+', value):
                raise RecordError(f'{where}: {self.key}={value!r} is not a{"n unsigned" if self.kind == "uint" else "n"} integer')
            number = int(value)
            if (self.lo is not None and number < self.lo) or (self.hi is not None and number > self.hi):
                raise RecordError(f'{where}: {self.key}={number} is out of range '
                                  f'{self.lo if self.lo is not None else ""}..{self.hi if self.hi is not None else ""}')
            return number
        if self.kind == 'enum':
            if value not in self.choices:
                raise RecordError(f'{where}: {self.key}={value!r} is not one of {", ".join(self.choices)}')
            return value
        if self.kind == 'hex':
            if not re.fullmatch(r'[0-9a-f]+', value) or (self.length and len(value) != self.length):
                raise RecordError(f'{where}: {self.key}={value!r} is not {self.length or "some"} hex digits')
            return value
        if not value:
            raise RecordError(f'{where}: {self.key} is empty')
        return value


class Schema:
    """A versioned record layout: required ``fields`` in any order and ``optional`` ones.

    A ``stamped`` record begins with ``schema=<version>``.
    """

    def __init__(self, name, version, fields, optional=(), stamped=False):
        self.name, self.version = name, version
        self.fields, self.optional, self.stamped = tuple(fields), tuple(optional), stamped


def parse_record(line, schema):
    """Parse one ``key=value`` line against ``schema`` and return values by field name."""
    where = f'{schema.name} v{schema.version}'
    seen = {}
    order = []
    for token in line.split():
        key, equals, value = token.partition('=')
        if not equals:
            raise RecordError(f'{where}: {token!r} has no value; the line may be truncated')
        if key in seen:
            raise RecordError(f'{where}: duplicate field {key}')
        seen[key] = value
        order.append(key)
    if schema.stamped:
        if not order or order[0] != 'schema' or seen['schema'] != str(schema.version):
            raise RecordError(f'{where}: the record does not begin with schema={schema.version}')
        del seen['schema']
    known = {field.key: field for field in schema.fields + schema.optional}
    for key in seen:
        if key in known:
            continue
        for field in schema.fields + schema.optional:
            if field.unit and key.startswith(field.name + '_') and key[len(field.name) + 1:].isalpha():
                raise RecordError(f'{where}: {key} has unit {key[len(field.name) + 1:]}, '
                                  f'the schema has {field.unit}')
        raise RecordError(f'{where}: unknown field {key}')
    values = {}
    for field in schema.fields:
        if field.key not in seen:
            raise RecordError(f'{where}: missing field {field.key}')
        values[field.name] = field.parse(seen[field.key], where)
    for field in schema.optional:
        if field.key in seen:
            values[field.name] = field.parse(seen[field.key], where)
    return values


def parse_rows(text, columns, key, where):
    """Split a list node's text into rows of ``columns`` tab-separated cells.

    The last cell keeps any further tabs.  ``key`` is the column that must be
    unique.  A value of one line end is an empty list.
    """
    if text == '':
        raise RecordError(f'{where}: empty reply')
    if text == '\n':
        return []
    if not text.endswith('\n'):
        raise RecordError(f'{where}: the reply does not end with a line end')
    rows, ids = [], set()
    for line in text[:-1].split('\n'):
        cells = line.split('\t', columns - 1)
        if len(cells) != columns or not all(cells):
            raise RecordError(f'{where}: truncated row {line!r}')
        if cells[key] in ids:
            raise RecordError(f'{where}: duplicate ID {cells[key]}')
        ids.add(cells[key])
        rows.append(cells)
    return rows


def reset_seen(prev, now, host_elapsed, prev_count=None, now_count=None):
    """Return True when the board reset between two reads of /sys/uptime.

    ``prev`` and ``now`` are whole seconds since boot and ``host_elapsed`` the
    host's seconds between the reads.  A reset is seen when ``now`` is below
    ``prev + host_elapsed - 2``, or when a counter read beside them went
    backwards.  Raises ValueError for ``prev`` below UPTIME_FLOOR, where a
    reset straight after the first read cannot be told apart.
    """
    if prev < UPTIME_FLOOR:
        raise ValueError(f'uptime {prev} s is below {UPTIME_FLOOR} s: a reset would not be seen')
    if now < prev + host_elapsed - 2:
        return True
    return prev_count is not None and now_count is not None and now_count < prev_count


def _shell_error(reply, what):
    """Raise ShellError when the first line of ``reply`` is one the shell prints on refusal."""
    first = reply.split('\n', 1)[0]
    for pattern in _SHELL_ERRORS:
        found = pattern.match(first)
        if found:
            raise ShellError(f'{what}: {first}', found.group(1))


class Driver:
    """Send shell commands over ``link`` and parse their replies.

    ``clock`` and ``sleep`` measure and pass time; ``timeout`` is the default
    number of seconds a command waits for its prompt.  ``save`` is the
    seconds the board's store may take to save one setting.
    """

    def __init__(self, link, clock=time.monotonic, sleep=time.sleep, timeout=2.0, save=0.0):
        self.link, self.clock, self.sleep, self.timeout = link, clock, sleep, timeout
        self.save = save
        self._saved_by = 0.0
        self._raw = ''
        self._text = ''

    def saving(self):
        """Count one more setting written and return the seconds its save
        may still take: the store saves one after the other, ``save``
        seconds each."""
        now = self.clock()
        self._saved_by = max(self._saved_by, now) + self.save
        return self._saved_by - now

    # Bytes

    def _send(self, data):
        try:
            self.link.write(data)
        except OSError as e:
            raise LinkLost(f'link failed: {e}') from e

    def _fill(self, deadline):
        """Move arrived bytes into the text buffer; return False once ``deadline`` has passed."""
        remaining = deadline - self.clock()
        if remaining <= 0:
            return False
        try:
            data = self.link.read(min(remaining, 0.05))
        except OSError as e:
            raise LinkLost(f'link failed: {e}') from e
        if data:
            self._raw += data.decode('latin-1')
            cut = _OPEN_ESCAPE.search(self._raw)
            done = self._raw[:cut.start()] if cut else self._raw
            self._raw = self._raw[len(done):]
            self._text += _CSI.sub('', done).replace('\r', '')
        return True

    def _until_prompt(self, deadline, what):
        while True:
            found = _PROMPT.search(self._text)
            if found:
                before = self._text[:found.start()]
                self._text = self._text[found.end():]
                return before
            if not self._fill(deadline):
                raise LinkLost(f'{what}: no prompt within the deadline')

    @staticmethod
    def _check_line(line):
        if any(ord(c) < 0x20 or ord(c) == 0x7f for c in line):
            raise DriverError(f'{line!r}: a control byte in a command line acts on the shell\'s line editor')
        if len(line.encode()) > LINE_MAX:
            raise DriverError(f'{line[:40]!r}...: {len(line.encode())} bytes; the shell keeps {LINE_MAX}')

    @staticmethod
    def _check_token(text, what):
        if not _TOKEN.match(text or ''):
            raise DriverError(f'{what} {text!r} is not one shell token')

    @staticmethod
    def _argument(value):
        """Return ``value`` as one shell argument: bare when it is one token,
        else inside the quote character it does not contain.

        The shell ends a quoted span at the next quote of the same kind and
        has no escape, so a value with both kinds cannot be sent.
        """
        if _TOKEN.match(value):
            return value
        for quote in '"\'':
            if quote not in value:
                return quote + value + quote
        raise DriverError('a value with both quote characters is not one shell argument')

    # Commands

    def command(self, line, timeout=None):
        """Send ``line`` and return what the shell printed before its next prompt.

        The echo, or the line end printed in its place, is removed; a reply
        that begins with neither raises DriverError.  The shell's answer to a
        Ctrl-C it took before the line's first byte is skipped.
        """
        self._check_line(line)
        self._send(line.encode() + b'\n')
        deadline = self.clock() + (timeout or self.timeout)
        reply = self._until_prompt(deadline, line)
        while reply == INTERRUPTED:
            reply = self._until_prompt(deadline, line)
        reply = reply.replace('\b \b', '')
        if reply.startswith(line + '\n'):
            reply = reply[len(line) + 1:]
        elif reply.startswith('\n'):
            reply = reply[1:]
        else:
            raise DriverError(f'{line}: the reply does not begin with the echo: {reply[:60]!r}')
        return reply.encode('latin-1').decode('utf-8', 'replace')

    def resync(self, timeout=None):
        """Erase the shell's input line, send an empty line and wait for its prompt.

        Backspaces erase the line: one for each byte it can hold and two for an
        arrow-key sequence left open, whose decoder takes the two bytes after
        ESC.  Ctrl-C is not used because it also deletes the shell's scheduled
        jobs and rules.  Bytes after the prompt are dropped.
        """
        self._send(b'\x7f' * (LINE_MAX + 2) + b'\n')
        self._until_prompt(self.clock() + (timeout or self.timeout), 'resync')
        quiet = self.clock() + 0.2
        while self._fill(quiet):
            pass
        self._raw = self._text = ''

    def read_text(self, path, timeout=None):
        """Return the value ``read`` prints for ``path``, ending with a line end.

        A reply of READ_MAX bytes or more may be a cut node and raises
        RecordError.
        """
        self._check_token(path, 'path')
        reply = self.command(f'read {path}', timeout)
        if reply == '':
            raise RecordError(f'read {path}: empty reply')
        _shell_error(reply, f'read {path}')
        if len(reply.encode()) >= READ_MAX:
            raise RecordError(f'read {path}: the reply fills the shell\'s {READ_MAX}-byte read, '
                              f'so the node may be cut')
        return reply

    def read_record(self, path, schema, timeout=None):
        """Read the one-line record at ``path`` and parse it with parse_record()."""
        text = self.read_text(path, timeout)
        if text.count('\n') != 1 or not text.endswith('\n'):
            raise RecordError(f'{path}: expected one line, read {text.count(chr(10))}')
        return parse_record(text[:-1], schema)

    def read_list(self, path, columns, key=0, timeout=None):
        """Read the list at ``path`` in one read as rows of ``columns`` cells; see parse_rows()."""
        return parse_rows(self.read_text(path, timeout), columns, key, path)

    def write(self, path, value, timeout=None):
        """Write ``value`` to ``path``, quoted when it is not one shell token;
        raise ShellError if refused."""
        self._check_token(path, 'path')
        reply = self.command(f'write {path} {self._argument(value)}', timeout)
        if reply.strip():
            _shell_error(reply, f'write {path}')
            raise ShellError(f'write {path}: {reply.strip()}', reply.strip())

    def write_and_wait(self, path, value, predicate, deadline, observe=None, interval=0.1):
        """Write ``value`` to ``path`` and poll until ``predicate(observed)`` holds.

        ``observe`` returns the observed value; by default it reads ``path``.
        Returns the value that satisfied the predicate.  Raises WaitError
        after ``deadline`` seconds, naming whether the value changed at all.
        """
        observe = observe or (lambda: self.read_text(path))
        before = observe()
        self.write(path, value)
        end = self.clock() + deadline
        last, changed = before, False
        while True:
            last = observe()
            changed = changed or last != before
            if predicate(last):
                return last
            if self.clock() >= end:
                break
            self.sleep(interval)
        reason = 'deadline passed' if changed else 'write accepted and nothing changed'
        raise WaitError(f'write {path} {value}: {reason} after {deadline:g} s; last {last!r}', last)

    def read_stream(self, command, begin, end, max_bytes, row=None, timeout=None):
        """Send ``command`` and return the line starting with ``begin`` and the rows up to ``end``.

        ``row(line, index)`` may raise ValueError to reject a row.  A prompt
        before the end line, more than ``max_bytes`` of rows or no end line
        within the timeout raises StreamError; the shell's answer to a Ctrl-C
        it took before the command is skipped.  The prompt after the end line
        is consumed.
        """
        self._check_line(command)
        self._send(command.encode() + b'\n')
        deadline = self.clock() + (timeout or self.timeout)
        head, rows, size, line = None, [], 0, None
        while True:
            newline = self._text.find('\n')
            prompt = _PROMPT.search(self._text)
            if prompt and (newline < 0 or prompt.start() < newline):
                if head is None and prompt.start() == 0 and line == INTERRUPTED[:-1]:
                    self._text = self._text[prompt.end():]
                    line = None
                    continue
                if head is None:
                    raise StreamError(f'{command}: prompt before the line {begin!r}')
                raise StreamError(f'{command}: prompt inside the stream after {len(rows)} rows')
            if newline < 0:
                if not self._fill(deadline):
                    raise StreamError(f'{command}: no end line {end!r} within the deadline, '
                                      f'{len(rows)} rows read')
                continue
            line = self._text[:newline]
            self._text = self._text[newline + 1:]
            if head is None:
                if line.startswith(begin):
                    head = line
                continue
            if line.startswith(end):
                break
            size += len(line) + 1
            if size > max_bytes:
                raise StreamError(f'{command}: more than {max_bytes} bytes of rows')
            if row:
                try:
                    row(line, len(rows))
                except ValueError as e:
                    raise StreamError(f'{command}: {e}') from e
            rows.append(line)
        self._until_prompt(deadline, command)
        return head, rows

    def wait_uptime(self, minimum=UPTIME_FLOOR, deadline=10.0, interval=0.5):
        """Poll /sys/uptime until it reads at least ``minimum`` seconds and return it."""
        end = self.clock() + deadline
        while True:
            text = self.read_text('/sys/uptime').strip()
            if not text.isdigit():
                raise RecordError(f'/sys/uptime: {text!r} is not whole seconds')
            if int(text) >= minimum:
                return int(text)
            if self.clock() >= end:
                raise WaitError(f'/sys/uptime stayed below {minimum} s for {deadline:g} s', int(text))
            self.sleep(interval)


class SessionLink:
    """A link over a TikuBench ShellSession: writes go through ``send_raw()``,
    reads come from the port the session holds at the time.

    Hand the session over drained, with no reply pending.
    """

    def __init__(self, session, clock=time.monotonic, sleep=time.sleep, poll=0.005):
        self.session, self.clock, self.sleep, self.poll = session, clock, sleep, poll

    def write(self, data):
        self.session.send_raw(bytes(data))

    def read(self, timeout):
        end = self.clock() + timeout
        while True:
            port = self.session.ser
            waiting = port.in_waiting
            if waiting:
                return port.read(waiting)
            left = end - self.clock()
            if left <= 0:
                return b''
            self.sleep(min(self.poll, left))


# The line a desktop on a UART console prints there every two seconds, in one
# console write (STATUS_US in desktop/runtime.c).  It runs from its first
# field to its last, camera=; its writes= field holds bytes of a file name,
# which the pattern lets be any byte.
_STATUS_HEAD = b'desktop: turns='
# The desktop's status line holds at most this many bytes.
STATUS_MAX = 560
_STATUS_LINE = re.compile(re.escape(_STATUS_HEAD) + rb'.{0,%d}? camera=\d+/\d+/\d+\r?\n' % STATUS_MAX,
                          re.S)
# How long the first bytes of a status line are kept back for its end, in
# seconds: STATUS_MAX bytes take 0.6 s at 9600 baud.
STATUS_HOLD = 1.0


class QuietLink:
    """A link that takes the desktop's status line out of what ``link`` reads.

    A status line is removed wherever it lies: between two replies, inside
    an echo or inside a reply's line.  Bytes that may begin one are kept back
    until its end arrives; they are passed on once STATUS_HOLD seconds have
    gone by or STATUS_MAX bytes have come without one.  ``dropped`` counts
    the lines removed.  The end of a line whose start was sent before the
    port opened is not removed: resync() the driver before its first command.
    """

    def __init__(self, link, clock=time.monotonic):
        self.link, self.clock = link, clock
        self.dropped = 0
        self._held = b''
        self._since = 0.0

    def write(self, data):
        self.link.write(data)

    def _open(self, data):
        """Return where an unfinished status line begins in ``data``, or its length."""
        at = data.find(_STATUS_HEAD)
        if at >= 0:
            return at
        for length in range(min(len(_STATUS_HEAD) - 1, len(data)), 0, -1):
            if data.endswith(_STATUS_HEAD[:length]):
                return len(data) - length
        return len(data)

    def read(self, timeout):
        data, count = _STATUS_LINE.subn(b'', self._held + self.link.read(timeout))
        self.dropped += count
        cut = self._open(data)
        now = self.clock()
        # The bytes kept back are other bytes than those of the last read.
        if not self._held or cut or count:
            self._since = now
        if len(data) - cut > STATUS_MAX or now - self._since >= STATUS_HOLD:
            cut = len(data)
        self._held = data[cut:]
        return data[:cut]


def _package_reason(status):
    if status in (-2, -3):
        return 'store full'
    if status == -8:
        return 'digest mismatch at commit'
    if status == -9:
        return 'store busy'
    return 'package refused'


class DesktopGuard:
    """Save what a test may change and restore it on every exit.

    On entry it reads each path in ``settings``, the window list and, when
    ``packages`` names a node, the package list.  On exit, by any path, it
    releases a held pointer, lifts a placed finger, runs the deferred
    actions, last first, disarms fixtures, removes the fixture package,
    closes windows that were not open on entry and waits up to
    ``close_deadline`` seconds for them to leave the list, restores
    settings, frames, the order of the windows and the focus, reads each
    back, waiting up to ``settle`` seconds in all for them to read as
    saved, and runs the actions deferred until then.  The wait covers a
    write the desktop has queued and a focus it drops by itself: a widget
    keeps a focus for 3 s.  It is longer by the driver's ``saving()`` for
    each setting written back.

    The tree has no write that leaves no window focused.  When none was
    focused on entry and a program is on exit, the guard focuses the top
    widget, whose focus the desktop then drops.  With no widget shown the
    focus stays, ``notes`` says so and it is not a problem.  A window still
    listed ``close_deadline`` seconds after its close request is closed by
    a tap on its close box, with the touch lens off for the tap, and
    ``notes`` names it.

    ``cleanup_ok`` is False when any step failed or read back differently,
    and ``problems`` says which.  An exception from the test carries the
    problems as a note; when the test passed, they raise CleanupError.
    ``installer`` has ``install(data)``, returning the package ID, and
    ``remove(package)``.  The value of a path in ``private`` appears in no
    problem text.  ``watch`` names nodes read when a fixture package is
    armed and again before it is disarmed: ``armed_reading`` and
    ``disarmed_reading`` map each to its text, and ``refused`` is the
    fixture's count of refused requests at the second reading.
    ``under`` holds (path, value) pairs for the test to run under: each is
    written on entry, in order and before anything else is read, and written
    back in the reverse order after all the rest, when the frames are read
    once more.
    """

    WINDOWS = '/surface/windows/list'
    FIXTURE = '/surface/fixture'
    WINDOW_COLUMNS = 7  # ID, focused, minimized, frame, hidden, widget, title
    CONTROL = '/surface/control'
    LENS = '/surface/touch_magnifier'
    # A point inside the close box of a window tab, from the frame's corner.
    CLOSE_BOX = (10, 12)

    def __init__(self, driver, settings=(), installer=None, packages='/surface/packages',
                 close_deadline=2.0, private=(), settle=5.0, watch=(), under=()):
        self.driver, self.settings, self.installer, self.packages = (
            driver, tuple(settings), installer, packages)
        self.private = frozenset(private)
        self.close_deadline = close_deadline
        self.settle = settle
        self.cleanup_ok = None
        self.problems = []
        self.notes = []
        self._held = None
        self._finger = False
        self._armed = False
        self.watch = tuple(watch)
        self.armed_reading = self.disarmed_reading = self.refused = None
        self._installed = None
        self._deferred = []
        self._restored = []
        self.under = tuple(under)
        self._over = []

    def defer(self, what, action, restored=False):
        """Run ``action`` on exit; ``what`` names it in a problem.  It runs
        after a held pointer is released and before fixtures are disarmed, or
        with ``restored`` after the settings, frames and focus are restored
        and read back."""
        (self._restored if restored else self._deferred).append((what, action))

    def _rows(self):
        return self.driver.read_list(self.WINDOWS, self.WINDOW_COLUMNS)

    def _windows(self, rows=None):
        """The frames by window ID, in the list's order, and the focused ID."""
        rows = self._rows() if rows is None else rows
        frames = {row[0]: row[3] for row in rows}
        focus = next((row[0] for row in rows if row[1] == '1'), None)
        return frames, focus

    def _package_ids(self):
        return [row[0] for row in self.driver.read_list(self.packages, 4)]

    def _hold(self, path, value):
        """Write ``value`` to ``path`` and return once it reads so."""
        drv = self.driver
        drv.write(path, value)
        end = drv.clock() + self.settle + drv.saving()
        while drv.read_text(path).rstrip('\n') != value:
            if drv.clock() >= end:
                raise CleanupError(f'{path} does not read the value written')
            drv.sleep(0.1)

    def _let_go(self):
        """Write back what ``under`` replaced, the last first."""
        while self._over:
            path, value = self._over.pop()
            self._step(f'write {path} back', lambda: self._hold(path, value))

    def __enter__(self):
        try:
            for path, value in self.under:
                found = self.driver.read_text(path).rstrip('\n')
                if found != value:
                    self._over.append((path, found))
                    self._hold(path, value)
            return self._read()
        except BaseException as error:
            self._let_go()
            if self.problems:
                error.add_note('cleanup: ' + '; '.join(self.problems))
            raise

    def _read(self):
        """Read what the exit restores."""
        self.saved = {path: self.driver.read_text(path).rstrip('\n') for path in self.settings}
        rows = self._rows()
        self.frames, self.focus = self._windows(rows)
        self.widgets = frozenset(row[0] for row in rows if row[5] == '1')
        self.package_ids = self._package_ids() if self.packages else None
        return self

    def pointer(self, kind, x, y):
        """Post a ``down``, ``move``, ``up`` or ``tap`` at ``x``, ``y`` and track a held pointer."""
        self.driver.write(self.CONTROL, f'{kind}={x},{y}')
        if kind in ('down', 'move'):
            self._held = (x, y)
        elif kind in ('up', 'tap'):
            self._held = None

    def finger(self, x, y):
        """Place a finger at ``x``, ``y`` through the touch path, or move the
        one placed; it stays until ``lift()`` or the guard's exit."""
        self._finger = True
        self.driver.write(self.CONTROL, f'finger={x},{y}')

    def lift(self):
        """Lift the finger placed by ``finger()``."""
        self.driver.write(self.CONTROL, 'lift')
        self._finger = False

    def arm(self, package):
        """Serve fixture URLs from ``package`` until the guard exits."""
        self.armed_reading = self._watched()
        self.driver.write(self.CONTROL, f'fixture=arm:{package}')
        self._armed = True

    def _watched(self):
        return {path: self.driver.read_text(path).strip() for path in self.watch}

    def _count(self):
        """Read the watched nodes and the fixture's refused count."""
        self.disarmed_reading = self._watched()
        text = self.driver.read_text(self.FIXTURE).strip()
        count = re.search(r'(?:^| )refused=(\d+)(?: |$)', text)
        if not count:
            raise CleanupError(f'{self.FIXTURE} reads {text!r}, without a refused count')
        self.refused = int(count.group(1))

    def release(self, tag):
        """Let the armed package answer the requests its map tags ``tag``:
        the one it holds and those made later."""
        self.driver.write(self.CONTROL, f'fixture=release:{tag}')

    def fixtures(self, bundle):
        """Install the fixture package ``bundle`` and confirm its digest in the package list.

        Its removal is registered before the digest is checked.  Raises
        FixtureError when the channel refuses it or the list disagrees.
        """
        if not self.installer or not self.packages:
            raise FixtureError('fixtures need a package channel and a package list')
        try:
            package = self.installer.install(bundle)
        except Exception as e:  # noqa: BLE001 - a channel status names the reason
            status = getattr(e, 'status', None)
            if isinstance(status, int):
                raise FixtureError(f'fixture package not installed: {_package_reason(status)} '
                                   f'(status {status})') from e
            raise
        self._installed = package
        digest = hashlib.sha256(bundle).hexdigest()[:16]
        rows = {row[0]: row for row in self.driver.read_list(self.packages, 4)}
        if package not in rows:
            raise FixtureError(f'{package} is not in {self.packages} after its install')
        if rows[package][2] != digest:
            raise FixtureError(f'{package}: digest {rows[package][2]} in {self.packages}, '
                               f'{digest} sent')
        return package

    def _step(self, what, action, private=False):
        try:
            action()
        except Exception as e:  # noqa: BLE001 - every step runs and is reported
            self.problems.append(f'{what}: {type(e).__name__}' + ('' if private else f': {e}'))

    def _gone(self, wanted):
        """Read the window list until none of ``wanted`` is in it or
        ``close_deadline`` passes; return the frames and focus last read."""
        drv = self.driver
        end = drv.clock() + self.close_deadline
        while True:
            frames, focus = self._windows()
            if not any(wid in frames for wid in wanted) or drv.clock() >= end:
                return frames, focus
            drv.sleep(0.1)

    def _close_boxes(self, wanted):
        """Raise each window of ``wanted`` and tap its close box.  The touch
        lens takes a press beside a tab box when it is on, so it is off for
        the taps and set back after them."""
        drv = self.driver
        lens = drv.read_text(self.LENS).rstrip('\n')
        if lens != '0':
            drv.write(self.LENS, '0')
            end = drv.clock() + self.close_deadline
            while drv.read_text(self.LENS).rstrip('\n') != '0' and drv.clock() < end:
                drv.sleep(0.1)
        try:
            for wid in wanted:
                drv.write(f'/surface/windows/{wid}/focused', '1')
                end = drv.clock() + self.close_deadline
                while True:
                    frames, focus = self._windows()
                    if wid not in frames or focus == wid or drv.clock() >= end:
                        break
                    drv.sleep(0.1)
                if wid in frames:
                    x, y = (int(part) for part in frames[wid].split(',')[:2])
                    self.pointer('tap', x + self.CLOSE_BOX[0], y + self.CLOSE_BOX[1])
                    self._gone([wid])
        finally:
            if lens != '0':
                drv.write(self.LENS, lens)

    @staticmethod
    def _to_raise(now, saved):
        """The windows of ``saved`` to focus, in that order, for windows
        listed as ``now`` to read as ``saved``: a focus write puts a window
        above the others of its kind."""
        keep = len(saved)
        while [wid for wid in now if wid in saved[:keep]] != saved[:keep]:
            keep -= 1
        return saved[keep:]

    def _reorder(self, frames, focus):
        """Put the windows saved on entry back in their order and focus.

        ``frames`` and ``focus`` are the list as last read, with the windows
        the test opened gone from it.  The desktop
        stacks widgets below programs and each kind in the order of its
        focus writes, so the windows out of place are focused in the saved
        order, the kind of the window focused on entry last.  With none
        focused on entry the widgets come last, and a program left focused
        gives way to a focus write on the top widget: the desktop drops a
        widget's focus by itself."""
        drv = self.driver
        saved = [wid for wid in self.frames if wid in frames]
        now = list(frames)
        programs, widgets = (
            self._to_raise([wid for wid in now if (wid in self.widgets) == kind],
                           [wid for wid in saved if (wid in self.widgets) == kind])
            for kind in (False, True))
        if self.focus and self.focus not in self.widgets:
            raised = widgets + programs
        else:
            raised = programs + widgets
        for wid in raised:
            drv.write(f'/surface/windows/{wid}/focused', '1')
        holder = raised[-1] if raised else focus
        if self.focus:
            if holder != self.focus:
                drv.write(f'/surface/windows/{self.focus}/focused', '1')
        elif holder and holder not in self.widgets:
            shown = [wid for wid in saved if wid in self.widgets]
            if shown:
                drv.write(f'/surface/windows/{shown[-1]}/focused', '1')

    def _restore(self):
        drv = self.driver
        if self._held:
            x, y = self._held
            self._step('release the pointer', lambda: self.pointer('up', x, y))
        if self._finger:
            self._step('lift the finger', self.lift)
        for what, action in reversed(self._deferred):
            self._step(what, action)
        if self._armed:
            self._step('read the fixture counts', self._count)
            self._step('disarm fixtures', lambda: drv.write(self.CONTROL, 'fixture=off'))
        if self._installed:
            self._step(f'remove {self._installed}', lambda: self.installer.remove(self._installed))

        def windows():
            frames, focus = self._windows()
            opened = [wid for wid in frames if wid not in self.frames]
            for wid in opened:
                drv.write(f'/surface/windows/{wid}/close', '1')
            if opened:
                frames, focus = self._gone(opened)
                left = [wid for wid in opened if wid in frames]
                if left:
                    self._close_boxes(left)
                    frames, focus = self._gone(left)
                    still = [wid for wid in left if wid in frames]
                    if still:
                        raise CleanupError(f'windows {", ".join(still)} still open after a close '
                                           'request and a tap on the close box')
                    self.notes.append(f'windows {", ".join(left)} stayed open '
                                      f'{self.close_deadline:g} s after the close request and '
                                      'were closed by the close box')
            for wid, frame in self.frames.items():
                if wid in frames and frames[wid] != frame:
                    drv.write(f'/surface/windows/{wid}/frame', frame)
            self._reorder(frames, focus)
        self._step('restore windows', windows)
        saves = []
        for path, value in self.saved.items():
            def setting(path=path, value=value):
                if drv.read_text(path).rstrip('\n') != value:
                    drv.write(path, value)
                    saves.append(drv.saving())
            self._step(f'restore {path}', setting, path in self.private)

        def read_back():
            end = drv.clock() + self.settle + max(saves, default=0.0)
            for path, value in self.saved.items():
                # A queued write shows in a read once the desktop has taken it.
                while True:
                    now = drv.read_text(path).rstrip('\n')
                    if now == value or drv.clock() >= end:
                        break
                    drv.sleep(0.25)
                if now != value and path in self.private:
                    self.problems.append(f'{path} differs from the value saved on entry')
                elif now != value:
                    self.problems.append(f'{path} reads {now!r} after restoring {value!r}')
            while True:
                frames, focus = self._windows()
                if ((frames, focus) == (self.frames, self.focus)
                        and list(frames) == list(self.frames)) or drv.clock() >= end:
                    break
                drv.sleep(0.25)
            if frames == self.frames and self.focus is None:
                if focus is not None:
                    self.notes.append(f'no window was focused on entry and window {focus} is '
                                      'now; no write clears the focus')
            elif frames != self.frames or focus != self.focus:
                self.problems.append(f'windows read {frames} focus {focus} after restoring '
                                     f'{self.frames} focus {self.focus}')
            if frames == self.frames and list(frames) != list(self.frames):
                self.problems.append(f'windows listed in the order {", ".join(frames)} after '
                                     f'restoring the order {", ".join(self.frames)}')
            if self.packages and self._package_ids() != self.package_ids:
                self.problems.append(f'{self.packages} differs from the list saved on entry')
        self._step('read back', read_back)
        for what, action in self._restored:
            self._step(what, action)

        def in_place(paths):
            end = drv.clock() + self.settle
            while (frames := self._windows()[0]) != self.frames:
                if drv.clock() >= end:
                    raise CleanupError(f'they read {frames} with {paths} written back, '
                                       f'{self.frames} before')
                drv.sleep(0.25)
        if self._over:
            paths = ' and '.join(path for path, _value in self._over)
            self._let_go()
            self._step('read the windows again', lambda: in_place(paths))

    def __exit__(self, kind, error, trace):
        self._restore()
        self.cleanup_ok = not self.problems
        if self.problems:
            text = 'cleanup: ' + '; '.join(self.problems)
            if error is not None:
                error.add_note(text)
                return False
            raise CleanupError(text)
        return False
