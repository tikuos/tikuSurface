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
import os
import re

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
# The J-Link device name of the EK-RA8P1's processor, and the SEGGER tool.
RA8P1_DEVICE = 'R7KA8P1KF'
JLINK = 'JLinkExe'
# What the tool's log holds after a write that failed, and after bytes were
# written; the tool exits 0 in both cases.  TikuOS's Makefile reads the log
# of its flash target for the same words.
_JLINK_FAILED = re.compile(r'Verification failed|Failed to prepare|Could not connect|'
                           r'Cannot connect|Failed to halt|Error while programming', re.I)
_JLINK_WROTE = re.compile(r'Flash download: (?:Total|Program)|O\.K\.|Download.*complete', re.I)
# The boards TikuOS's S31 installer writes, the installer in the TikuOS
# tree, the project name desktop/firmware.mk gives the image, which the
# installer requires of it, and the make variable that names the backup.
S31_BOARDS = ('esp32s31_korvo1',)
S31_INSTALLER = 'tools/esp32s31_install.py'
S31_PROJECT = 'tikusurface_s31_lcd'
S31_BACKUP = 'S31_BACKUP'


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


def jlink_script(elf):
    """Return the J-Link commands that write the EK-RA8P1 image ``elf``: the
    processor is reset and halted, the ELF is loaded into code MRAM and
    external NOR, and the processor is reset and started."""
    return (f'device {RA8P1_DEVICE}\nif SWD\nspeed 4000\nconnect\nr\nh\n'
            f'loadfile {elf}\nr\ngo\nqc\n')


def jlink_command(serial, script):
    """Return the command that runs the commands in the file ``script`` on
    the J-Link with serial ``serial``, without a dialog."""
    return [JLINK, '-nogui', '1', '-SelectEmuBySN', serial, '-CommanderScript', script]


def jlink_refusal(log):
    """Return why the J-Link log text ``log`` does not show the image
    written, or None: a line that names a failure, or no line of a
    download."""
    failed = _JLINK_FAILED.search(log)
    if failed:
        return f'the J-Link log reads "{failed.group(0)}"'
    if not _JLINK_WROTE.search(log):
        return 'the J-Link log shows no download'
    return None


def s31_backup(make_vars):
    """Return the backup of the board's flash that ``make_vars``, the run's
    ``NAME=value`` settings, name as S31_BACKUP.  Raises seeded.SeededError
    when none is named: the installer writes no board without one."""
    for var in make_vars:
        name, _sep, value = var.partition('=')
        if name == S31_BACKUP and value:
            return value
    raise seeded.SeededError(f'the S31 installer needs a 16 MiB backup of the board\'s flash: '
                             f'name it with --make-var {S31_BACKUP}=<file>')


def s31_command(python, directory, port, backup, log):
    """Return the command, run from the TikuOS tree, that installs the S31
    image in ``directory`` with its partition table through the console port
    ``port`` and waits for the shell prompt.  ``backup`` is the backup of
    this board's flash the installer checks the board against, and ``log``
    the file for the console output after the reset."""
    return [python, S31_INSTALLER, '--image', os.path.join(directory, 'main.bin'),
            '--partition-table', os.path.join(directory, 'partition-table.bin'),
            '--project', S31_PROJECT, '--backup', backup, '--port', port, '--log', log]


def masked(text, serial):
    """Return ``text`` with the probe serial ``serial`` replaced by
    ``<serial>``, as given and without its leading zeros."""
    for form in sorted({serial, serial.lstrip('0')} - {''}, key=len, reverse=True):
        text = text.replace(form, '<serial>')
    return text


def run(candidate, directory, steps, finished=None):
    """Install the image of manifest ``candidate``, whose files are in
    ``directory``, and return ``(results, clean)``.

    ``steps`` supplies ``packages()``, the board's package list;
    ``install(directory, candidate)``, which writes the image; and
    ``holds(candidate)``, which reads the board against the manifest.  Each
    raises seeded.SeededError.  The first step that fails is reported as
    failed and the ones after it as blocked.  Nothing is written when a file
    is not the manifest's, when the package list cannot be read or when it
    names a package built for another SDK.  A candidate whose ``sdk_abi`` is
    None is of an image without a package SDK: the board's package list,
    which that image lacks, is not read.  ``clean`` is False when the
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
        done(key, 'passed', ' and '.join(seeded.IMAGES[candidate['board']]))
        key = 'packages'
        if candidate['sdk_abi'] is None:
            done(key, 'passed', 'none: the candidate has no package SDK')
        else:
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
