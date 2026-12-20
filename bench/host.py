#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# host.py - Host check categories
#
# Runs the product's host make targets as ordered categories, writes one log
# per category and marks a category blocked when a category it needs did not
# pass.
#
# SPDX-License-Identifier: Apache-2.0

"""Run the TikuSurface host make targets as ordered categories, one log each."""
import hashlib
import json
import os
import re
import signal
import subprocess
import time

# Increment when a category's targets or prerequisites change.
CONTRACT_VERSION = 1

# Key, label and the categories it needs, in run order.  test-display reads
# the sdk.mk that sdk-host writes and has no rule that builds it.
CATEGORIES = (
    ('check', 'Style, foundation pin and tool tests', ()),
    ('sdk', 'Host SDK from the pinned foundation', ()),
    ('host', 'Host product tests', ('sdk',)),
    ('tikuos', 'TikuOS adapter, display, input and settings tests', ('sdk',)),
    ('asan', 'Host product tests under ASan and UBSan', ('sdk',)),
)

_TARGETS = {
    'check': ('check',),
    'sdk': ('sdk-host',),
    'host': ('test-host',),
    'tikuos': ('test-tikuos', 'test-display', 'test-input', 'test-settings'),
    'asan': ('test-asan',),
}


def command(key, surface, os_root):
    """Return the make command of category ``key`` for the checkout ``surface``."""
    argv = ['make', '-C', surface, *_TARGETS[key]]
    if key == 'tikuos':
        argv.append('TIKUOS_ROOT=' + os_root)
    return argv


_PYTHON = re.compile(r'^(?:FAIL|ERROR): \S+ \(([\w.]+)\)', re.M)
_ASSERT = re.compile(r"^[^\n]*?: ([^\s:]+):\d+: (\w+): Assertion `(.*)' failed\.$", re.M)
_SANITIZER = re.compile(r'^SUMMARY: (\w+Sanitizer): (\S+)(?: \S+ in (\S+))?', re.M)


def failures(text):
    """Return the failed tests the log ``text`` names, each once, in order
    of kind: a Python test by its dotted name, a C assertion as
    ``file: function: expression`` and a sanitizer report as ``sanitizer:
    error in function``.  A name holds no line number, so it stays the same
    when lines above the test change."""
    names = [found.group(1) for found in _PYTHON.finditer(text)]
    names += [f'{found.group(1)}: {found.group(2)}: {found.group(3)}'
              for found in _ASSERT.finditer(text)]
    names += [f'{found.group(1)}: {found.group(2)}'
              + (f' in {found.group(3)}' if found.group(3) else '')
              for found in _SANITIZER.finditer(text)]
    return list(dict.fromkeys(names))


# The most failed tests one category reports by name.
FAILURES_REPORTED = 50


def reports(result):
    """Return what a failed category's ``result`` reports, as (text, kind):
    each failed test its log names, at most FAILURES_REPORTED, as
    ``behavior``, then the reason with the log's path as ``harness``."""
    rows = [(name, 'behavior') for name in result['failures'][:FAILURES_REPORTED]]
    return rows + [(f"{result['reason']}; log {result['log']}", 'harness')]


def manifest_hash():
    """Return the SHA-256 of the contract version, the categories and their targets."""
    text = json.dumps([CONTRACT_VERSION, CATEGORIES, _TARGETS], sort_keys=True)
    return hashlib.sha256(text.encode()).hexdigest()


def execute(argv, log, timeout):
    """Run ``argv`` with its output in the file ``log`` and return its exit code.

    The command runs in its own process group.  When ``timeout`` seconds pass,
    or the caller is interrupted, the group is killed and the exception is
    raised: subprocess.TimeoutExpired for the timeout.
    """
    with open(log, 'wb') as out:
        proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=out,
                                stderr=subprocess.STDOUT, start_new_session=True)
        try:
            return proc.wait(timeout=timeout)
        except BaseException:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait()
            raise


def run(surface, os_root, log_dir, selected=None, execute=execute, started=None,
        finished=None, timeout=3600):
    """Run the selected categories, all when ``selected`` is None, in CATEGORIES order.

    A category that needs one that failed or was blocked does not run and is
    ``blocked``.  A prerequisite that was not selected blocks nothing.  Returns
    one dict per selected category with ``key``, ``label``, ``status``
    (``passed``, ``failed`` or ``blocked``), ``rc`` (None when the command did
    not run, did not start or timed out), ``log`` (None when blocked),
    ``seconds``, ``reason`` and ``failures``, what failures() reads in the
    log of a category whose command started and failed or timed out.
    ``started`` receives each key before its
    command runs and ``finished`` each dict once decided.  Raises ValueError,
    before any command runs, for a name that is not a category.
    """
    keys = [key for key, _label, _needs in CATEGORIES]
    chosen = set(keys if selected is None else selected)
    unknown = sorted(chosen - set(keys))
    if unknown:
        raise ValueError('unknown category: ' + ', '.join(unknown))
    os.makedirs(log_dir, exist_ok=True)
    status = {}
    results = []
    for key, label, needs in CATEGORIES:
        if key not in chosen:
            continue
        result = {'key': key, 'label': label, 'rc': None, 'log': None, 'seconds': 0.0,
                  'reason': '', 'failures': []}
        stopped = [need for need in needs if status.get(need) in ('failed', 'blocked')]
        if stopped:
            result.update(status='blocked',
                          reason='needs ' + ', '.join(stopped) + ', which did not pass')
        else:
            if started:
                started(key)
            log = os.path.join(log_dir, key + '.log')
            begun = time.monotonic()
            log_written = log
            try:
                rc = execute(command(key, surface, os_root), log, timeout)
            except subprocess.TimeoutExpired:
                rc = None
                result['reason'] = f'timed out after {timeout} s'
            except OSError as e:
                rc = log_written = None
                result['reason'] = f'{type(e).__name__}: {e}'
            if rc:
                result['reason'] = f'exit {rc}'
            result.update(status='passed' if rc == 0 else 'failed', rc=rc, log=log,
                          seconds=round(time.monotonic() - begun, 1))
            if rc != 0 and log_written and os.path.isfile(log):
                with open(log, encoding='utf-8', errors='replace') as text:
                    result['failures'] = failures(text.read())
        status[key] = result['status']
        results.append(result)
        if finished:
            finished(result)
    return results
