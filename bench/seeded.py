#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# seeded.py - Board checks on an image built with a defect
#
# Orders the steps of tikusurface-seeded: the image built with a defect is
# installed, its categories run, and the recovery image put back and checked.
#
# SPDX-License-Identifier: Apache-2.0

"""The steps of ``tikubench run tikusurface-seeded --expect-fail <id>``.

TikuBench copies the tree, makes the defect's edit in the copy and runs the
suite there.  The suite builds the P4X image from the copy, installs it, runs
the categories the defect names from the board suites, and installs the
recovery image again.  This module holds the order of those steps and what
each failure is reported as; the suite supplies the steps that build, install
and open the board.
"""
import hashlib
import os

SUITE = 'tikusurface-seeded'
# The suites whose categories a seeded run takes, in the order it runs them.
ORIGINS = ('tikusurface-run', 'tikusurface-bench', 'tikusurface-screens')
# Where the image with the defect is built, under the copied TikuOS tree.
BUILD = 'build/esp32p4/p4x/seeded'
TARGETS = ('surface-p4x-candidate', 'surface-p4x-fixtures')
# The files written to a board, by board, each named with its digest in a
# manifest; IMAGE is the P4X's, which its installer writes.
IMAGES = {'p4x_function_ev': ('worker.bin', 'assets.bin'), 'ra8p1': ('native.elf',),
          'esp32s31_korvo1': ('main.bin', 'partition-table.bin')}
IMAGE = IMAGES['p4x_function_ev']
# What a failure without a named check is reported as: samples over a limit,
# and a screen that differs from its reference.
LIMIT = 'a sample within its limit'
REFERENCE = 'the screen equals its reference'
# TikuBench reads a failure whose text starts with this as a build that failed.
BUILD_FAILED = 'build/flash failed'
RESTORE = 'restore'


class SeededError(Exception):
    """A step of the seeded run did not finish; the text says why."""


def split(selected):
    """Return ``selected``, names of the form ``<suite>/<category>``, as a
    list of ``(suite, categories)`` in ORIGINS order.  Raises SeededError for
    an empty selection or a name of another form."""
    found = {}
    for name in selected or ():
        origin, _slash, category = name.partition('/')
        if origin not in ORIGINS or not category:
            raise SeededError(f'{name}: not <suite>/<category> with one of {", ".join(ORIGINS)}')
        if category not in found.setdefault(origin, []):
            found[origin].append(category)
    if not found:
        raise SeededError('no category: --only names each as <suite>/<category>')
    return [(origin, found[origin]) for origin in ORIGINS if origin in found]


def image(directory, candidate):
    """Check that each file of the board's entry in IMAGES in ``directory`` is
    the one the manifest ``candidate`` names; a manifest without a board is
    the P4X's.  Raises SeededError for a board without an entry and for a
    file that is absent, cannot be read or has another digest."""
    board = candidate.get('board', 'p4x_function_ev')
    if board not in IMAGES:
        raise SeededError(f'no image files are named for board {board}')
    for name in IMAGES[board]:
        path = os.path.join(directory, name)
        try:
            with open(path, 'rb') as fh:
                digest = hashlib.sha256(fh.read()).hexdigest()
        except OSError as e:
            raise SeededError(f'{path}: {e}') from e
        if digest != candidate['files'].get(name):
            raise SeededError(f'{path} is not the {name} its manifest names')


def fits(built, recovery):
    """Return why the image of manifest ``built`` cannot run with the packages
    installed for ``recovery``, or None: its board, profile, SDK fingerprint
    and package digests are the recovery image's."""
    for key in ('board', 'profile', 'sdk_abi'):
        if built.get(key) != recovery.get(key):
            return f'{key} is {built.get(key)}, and the recovery image has {recovery.get(key)}'
    mine, theirs = ({name: entry['sha256'] for name, entry in manifest['packages'].items()}
                    for manifest in (built, recovery))
    differ = sorted(name for name in set(mine) | set(theirs) if mine.get(name) != theirs.get(name))
    if differ:
        return 'its packages differ from the recovery image\'s: ' + ', '.join(differ)
    return None


def build_command(surface, make_vars):
    """Return the command that builds the image and the fixture package in
    BUILD, run from the TikuOS tree that holds the checkout ``surface``;
    ``make_vars`` are the ``NAME=value`` settings of the build's profile."""
    return ['make', '-f', os.path.join(surface, 'desktop/p4x-flash.mk'), *make_vars,
            'BUILD_DIR=' + BUILD, *TARGETS]


def install_command(python, surface, directory, port, serial):
    """Return the command that writes the image in ``directory`` to the board
    with USB serial ``serial`` on ``port`` and waits for its desktop."""
    return [python, os.path.join(surface, 'tools/install_p4x.py'), '--build', directory,
            '--port', port, '--serial', serial]


def name(result):
    """Return what a failed result is reported as, or None when nothing names
    it: its ``check``, LIMIT for samples that break a limit, REFERENCE for a
    screen that differs from its reference."""
    if result.get('check'):
        return result['check']
    detail = result.get('detail')
    if isinstance(detail, dict) and detail.get('breaches'):
        return LIMIT
    if isinstance(detail, dict) and detail.get('match') is False:
        return REFERENCE
    return None


def run(selected, recovery, directory, steps, finished=None):
    """Run the categories of ``selected``, from split(), on an image built
    with a defect, and leave the recovery image of manifest ``recovery`` in
    ``directory`` on the board.

    ``steps`` supplies ``holds(candidate)``, which raises SeededError unless
    the board is that candidate with its packages; ``build()``, which returns
    the built manifest, its fixture package and its directory;
    ``install(directory, candidate)``; and ``checks(origin, categories,
    candidate, bundle, finished)``, which runs one suite's categories and
    returns whether the desktop is as it was.  Nothing is written to a board
    that does not hold the recovery image, or when the build fails or does
    not fit.  After the first write the recovery image is installed and
    checked whatever happened, and reported as RESTORE.

    Returns ``(results, cleanup_ok)``: a dict per category with ``key``
    (``<suite>/<category>``), ``status``, ``detail`` and ``check``, the name
    of the failure or None; and whether the board holds the recovery image
    with the desktop as it was.  ``finished`` receives each dict once decided.
    """
    results = []
    keys = [f'{origin}/{category}' for origin, categories in selected for category in categories]

    def done(key, status, detail, check=None):
        results.append({'key': key, 'status': status, 'detail': detail, 'check': check})
        if finished:
            finished(results[-1])

    def undecided():
        decided = {result['key'] for result in results}
        return [key for key in keys if key not in decided]
    try:
        steps.holds(recovery)
    except SeededError as e:
        for key in keys:
            done(key, 'blocked', f'the board does not hold the recovery image: {e}')
        return results, True
    try:
        built, bundle, built_in = steps.build()
        reason = fits(built, recovery)
        if reason:
            raise SeededError(f'the image with the defect was not installed: {reason}')
    except SeededError as e:
        for key in keys:
            done(key, 'failed', f'{BUILD_FAILED}: {e}')
        return results, True
    cleanup = True
    try:
        try:
            steps.install(built_in, built)
        except SeededError as e:
            raise SeededError(f'{BUILD_FAILED}: {e}') from e
        for origin, categories in selected:
            def one(result, origin=origin):
                done(f'{origin}/{result["key"]}', result['status'], result['detail'],
                     name(result) if result['status'] == 'failed' else None)
            cleanup = steps.checks(origin, categories, built, bundle, one) and cleanup
    except SeededError as e:
        for key in undecided():
            done(key, 'failed', str(e))
    finally:
        try:
            steps.install(directory, recovery)
            steps.holds(recovery)
        except SeededError as e:
            done(RESTORE, 'failed', f'the recovery image is not on the board: {e}')
            cleanup = False
        else:
            done(RESTORE, 'passed', 'the recovery image and its packages')
    for key in undecided():
        done(key, 'blocked', 'the suite gave no result for it')
    return results, cleanup
