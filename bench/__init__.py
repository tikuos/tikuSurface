#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# __init__.py - TikuSurface suites for TikuBench
#
# Registers the TikuSurface suites when TikuBench loads this directory through
# TIKUBENCH_SUITES.
#
# SPDX-License-Identifier: Apache-2.0

"""TikuSurface suites for TikuBench, loaded through TIKUBENCH_SUITES.

This is the only module in bench/ that imports TikuBench.  The others import
nothing from it, and TikuSurface's tests load them by path.
"""
import os
from pathlib import Path

from tikubench.core import board, ledger
from tikubench.core.registry import suite

from . import host, size

SURFACE = Path(__file__).resolve().parents[1]
GROUP = 'TikuSurface'


def _repos():
    """Name each repository the suites run code from, relative to the TikuOS root."""
    def rel(path):
        return os.path.relpath(path, board.PROJ_DIR)
    return (('tikusurface', rel(SURFACE)),
            ('stomme', rel(SURFACE / 'foundation')),
            ('tikusurface_apps', rel(SURFACE / 'packages/apps')),
            ('tikusurface_widgets', rel(SURFACE / 'packages/widgets')),
            ('tikukits', 'tikukits'))


def _print_tail(path, lines=40):
    """Print the last ``lines`` lines of the log at ``path``, if it can be read."""
    try:
        with open(path, encoding='utf-8', errors='replace') as log:
            tail = log.readlines()[-lines:]
    except OSError:
        return
    print(''.join(tail), end='', flush=True)


@suite('tikusurface-host', 'TikuSurface host checks', GROUP, boards=('any',), firmware='host',
       host_only=True, explicit_only=True, repos=_repos(),
       description='Style and tool tests, the host SDK, the host and TikuOS adapter tests and '
                   'the sanitizer build of TikuSurface, in that order. No device needed.')
def run_host(ctx):
    keys = [key for key, _label, _needs in host.CATEGORIES]
    selected = list(ctx.select) if ctx.select else keys
    unknown = sorted(set(selected) - set(keys))
    if unknown:
        ctx.report.fail('selection', 'Unknown TikuSurface host category: ' + ', '.join(unknown))
        return 1
    meta = ctx.run_metadata
    meta.update(category_manifest_hash=host.manifest_hash(),
                scheduled_categories=[key for key in keys if key in selected],
                completed_categories=[], failed_categories=[], blocked_categories=[],
                category_results=[])
    log_dir = os.path.join(os.path.dirname(ledger.ledger_path()), 'tikusurface-host',
                           ledger.new_attempt_id())

    def started(key):
        print(f'[TC:RUN] {key}', flush=True)

    def finished(result):
        key = result['key']
        meta['category_results'].append(
            {name: result[name] for name in ('key', 'status', 'rc', 'log', 'seconds')})
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, result['label'])
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + result['reason'])
        else:
            meta['failed_categories'].append(key)
            if result['log']:
                _print_tail(result['log'])
            ctx.report.fail(key, f"{result['reason']}; log {result['log']}")

    host.run(str(SURFACE), board.PROJ_DIR, log_dir, selected, started=started,
             finished=finished)
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


@suite('tikusurface-size', 'TikuSurface image regions', GROUP, boards=('any',), firmware='host',
       host_only=True, explicit_only=True, repos=_repos(),
       description='Use, limit and remaining bytes of each region of a built candidate, read '
                   'from its deployable files, boot ELF and link map. Needs --target-manifest. '
                   'No device needed.')
def run_size(ctx):
    if not ctx.target_manifest:
        ctx.report.fail('inputs', 'tikusurface-size needs --target-manifest')
        return 1
    installer = str(SURFACE / 'tools/install_p4x.py')
    try:
        candidate = size.read_candidate(ctx.target_manifest)
        limits_path = str(SURFACE / 'bench/limits' / (candidate['board'] + '.json'))
        rows = size.measure(candidate['board'], candidate['directory'], installer)
        limits = size.load_limits(limits_path, candidate['board'])
        digests = size.file_digests(candidate['directory'], size.P4X_FILES)
    except size.SizeError as e:
        ctx.report.fail('inputs', str(e))
        return 1
    size.judge(rows, limits, candidate['parent'])
    print(size.render(rows), flush=True)
    meta = ctx.run_metadata
    meta.update(
        scheduled_categories=[row['name'] for row in rows],
        completed_categories=[row['name'] for row in rows if row['status'] == 'passed'],
        failed_categories=[row['name'] for row in rows if row['status'] == 'failed'],
        category_results=[{'key': row['name'], **{name: row[name] for name in (
            'status', 'span', 'used', 'limit', 'remaining', 'min_remaining', 'difference')}}
            for row in rows],
        provenance={'target_manifest': ctx.target_manifest, 'board': candidate['board'],
                    'files': digests, 'installer': installer, 'limits': limits_path})
    for row in rows:
        text = (f'{row["remaining"]:,} bytes remaining of {row["span"]}, '
                f'{row["min_remaining"]:,} required')
        if row['status'] == 'passed':
            ctx.report.ok(row['name'], text)
        else:
            ctx.report.fail(row['name'], f'{text}: {row["reason"]}')
    return int(bool(meta['failed_categories']))
