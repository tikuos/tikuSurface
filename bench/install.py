#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# install.py - Installation of a candidate image
#
# Orders the steps of tikusurface-install: the files and the board's packages
# are checked before the write, and the booted image after it.
#
# SPDX-License-Identifier: Apache-2.0

"""The steps of ``tikubench run tikusurface-install --flash``.

The suite writes the image of a candidate manifest to a board that answers
its shell.  This module holds the order of the steps and what each failure
is reported as; the suite supplies the steps that read and write the board.
"""
from . import seeded

SUITE = 'tikusurface-install'
CATEGORIES = (
    ('files', 'The image files are the ones the manifest names'),
    ('packages', 'The packages on the board are built for the candidate\'s SDK'),
    ('write', 'The image is written and its desktop answers'),
    ('inventory', 'Identity, records and packages of the booted image'),
)
# The package list a board prints: name, version, digest, SDK.
SDK_DIGITS = 16


def refusal(rows, candidate):
    """Return why the image of ``candidate`` would refuse a package among
    ``rows``, the board's package list, or None.  A package is built for one
    SDK, which the list names by the first SDK_DIGITS digits of its
    fingerprint."""
    wanted = candidate['sdk_abi'][:SDK_DIGITS]
    for row in rows:
        if row[3] != wanted:
            return (f'package {row[0]} on the board is built for SDK {row[3]}, and the '
                    f'candidate has {wanted}')
    return None


def run(candidate, directory, steps, finished=None):
    """Install the image of manifest ``candidate``, whose files are in
    ``directory``, and return ``(results, clean)``.

    ``steps`` supplies ``packages()``, the board's package list;
    ``install(directory, candidate)``, which writes the image; and
    ``holds(candidate)``, which reads the board against the manifest.  Each
    raises seeded.SeededError.  The first step that fails is reported as
    failed and the ones after it as blocked.  Nothing is written when a file
    is not the manifest's, when the package list cannot be read or when it
    names a package built for another SDK.  ``clean`` is False when the
    write was asked for and the board was not then read as the candidate.
    ``finished`` is called with each result.
    """
    results = []

    def done(key, status, detail):
        results.append({'key': key, 'status': status, 'detail': detail})
        if finished:
            finished(results[-1])
    clean = True
    try:
        key = 'files'
        seeded.image(directory, candidate)
        done(key, 'passed', ' and '.join(seeded.IMAGE))
        key = 'packages'
        rows = steps.packages()
        reason = refusal(rows, candidate)
        if reason:
            raise seeded.SeededError(reason)
        done(key, 'passed', f'{len(rows)} built for SDK {candidate["sdk_abi"][:SDK_DIGITS]}')
        key = 'write'
        clean = False
        steps.install(directory, candidate)
        done(key, 'passed', 'written and booted')
        key = 'inventory'
        steps.holds(candidate)
        done(key, 'passed', 'the board holds the candidate and its packages')
        clean = True
    except seeded.SeededError as e:
        done(key, 'failed', f'{e}; nothing was written' if clean else str(e))
        decided = {result['key'] for result in results}
        for name, _label in CATEGORIES:
            if name not in decided:
                done(name, 'blocked', f'{key} failed')
    return results, clean
