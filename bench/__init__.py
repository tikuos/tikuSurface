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
from datetime import datetime, timezone
import os
from pathlib import Path
import subprocess
import sys

from tikubench.core import board, ledger, markers, seen
from tikubench.core.defects import Defect
from tikubench.core.registry import suite

from . import driver, gate, host, install, look, proofs, run, seeded, size, states, timing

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


# TikuBench reads these two names from a suite directory.  An edit is made
# in a copy of the TikuOS tree, so a checkout outside that tree exports none.
_HERE = os.path.relpath(SURFACE, board.PROJ_DIR)
DEFECTS = CATEGORIES = ()
if _HERE != os.pardir and not _HERE.startswith(os.pardir + os.sep):
    DEFECTS = tuple(Defect(*fields) for fields in proofs.defects(_HERE))
    CATEGORIES = proofs.categories(_HERE, str(SURFACE))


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
            for text, kind in host.reports(result):
                ctx.report.fail(key, text, kind=kind)

    host.run(str(SURFACE), board.PROJ_DIR, log_dir, selected, started=started,
             finished=finished)
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


@suite('tikusurface-size', 'TikuSurface image regions', GROUP, boards=('any',), firmware='host',
       host_only=True, explicit_only=True, repos=_repos(),
       description='Use, limit and remaining bytes of each region of a built candidate, read '
                   'from its deployable files, ELF and link map. Needs --target-manifest. '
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
        digests = size.file_digests(candidate['directory'], size.files(candidate['board']))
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


def _driver(ctx, session):
    """Return a driver on ``session`` for the board of ``ctx``, with the
    desktop's status line taken out of a console that carries it."""
    link = driver.SessionLink(session)
    if ctx.board.key in run.STATUS_CONSOLES:
        link = driver.QuietLink(link)
    return driver.Driver(link)


def _settle(ctx, drv):
    """Resync ``drv`` on a console that carries the status line: a port
    opened while a line is sent holds its end, which is not a reply."""
    if ctx.board.key in run.STATUS_CONSOLES:
        drv.resync()


def _probe(ctx):
    """Return why the port of ``ctx`` is not the console of the J-Link
    TIKUBENCH_JLINK_SN names, for a board whose console is its probe's; None
    for another board."""
    if ctx.board.key not in run.PROBE_CONSOLES:
        return None
    from serial.tools import list_ports
    ports = [(port.device, port.vid, port.serial_number or '') for port in list_ports.comports()]
    return run.probe_refusal(os.path.realpath(ctx.port or ''),
                             os.environ.get('TIKUBENCH_JLINK_SN'), ports)


def _restored(ctx, mark):
    """Return whether the board holds the image a seeded run was to put back,
    and what was found: the board is read against the manifest the mark
    names, as ``inventory`` reads it against a candidate."""
    named = mark.get('cleared_by')
    path = named.get('recovery_manifest') if isinstance(named, dict) else None
    if not path:
        return False, 'the mark names no recovery manifest'
    try:
        candidate, _bundle, _provenance = run.load(path)
    except run.CheckFailed as e:
        return False, str(e)
    refused = _probe(ctx)
    if refused:
        return False, refused
    wire, session = ctx.open_text(reconnect=False, expect_shell=False)
    try:
        drv = _driver(ctx, session)
        _settle(ctx, drv)
        run.inventory(drv, candidate)
    except driver.DriverError as e:
        return False, str(e)
    finally:
        wire.close()
    return True, f'the board holds the image of {path}'


@suite('tikusurface-run', 'TikuSurface desktop checks', GROUP,
       boards=('p4x_function_ev', 'ra8p1', 'esp32s31_korvo1'),
       firmware='none', explicit_only=True, allows_flash=False, explicit_port=True,
       journaled=True, repos=_repos(), clears_mark=_restored,
       description='Checks of the image installed on a board, through its shell: identity '
                   'against --target-manifest, the Weather Radar round trip on a fixture '
                   'tile, a held drag and a forced failure with the desktop restored. '
                   'Needs --port and --serial; inventory alone runs without a manifest. '
                   'A board other than the P4X has the checks BOARD_CHECKS of bench/run.py '
                   'names for it.')
def run_board(ctx):
    keys = run.checks(ctx.board.key)
    labels = dict(run.CATEGORIES)
    selected = list(ctx.select) if ctx.select else keys
    candidate = bundle = None
    meta = ctx.run_metadata
    # The journal entry of this attempt stays unless the desktop is known to
    # be as it was: until the port opens nothing has been sent to the board.
    meta['cleanup_ok'] = True
    try:
        if ctx.target_manifest:
            candidate, bundle, meta['provenance'] = run.load(ctx.target_manifest)
    except run.CheckFailed as e:
        ctx.report.fail('inputs', str(e))
        return 1
    refused = run.refusal(selected, candidate, bundle, ctx.board.key) or _probe(ctx)
    if refused:
        ctx.report.fail('inputs', refused)
        return 1
    meta.update(scheduled_categories=[key for key in keys if key in selected or key == 'inventory'],
                completed_categories=[], failed_categories=[], blocked_categories=[],
                category_results=[])

    def finished(result):
        key = result['key']
        meta['category_results'].append(result)
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, labels[key])
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + result['detail'])
        else:
            meta['failed_categories'].append(key)
            ctx.report.fail(key, result['detail'])

    # The port this call opens is the one the package channel uses to the
    # end: the session does not reopen it after a reset.
    wire, session = ctx.open_text(reconnect=False, expect_shell=False)
    meta['cleanup_ok'] = False
    try:
        _results, meta['cleanup_ok'] = run.run(
            _driver(ctx, session), run.PackageChannel(wire), selected, candidate, bundle,
            finished=finished, board=ctx.board.key)
    finally:
        wire.close()
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


def _checked(record):
    """Return a record of timing.metric() as TikuBench's marker parser
    returns it, which refuses aggregates that disagree with the samples,
    with its warm-up samples beside them."""
    payload = ' '.join(
        f'{key}={",".join(str(v) for v in value) if key == "samples" else value}'
        for key, value in record.items() if key != 'warmup_samples')
    metric = markers.parse_benchmark_marker(payload)
    if 'warmup_samples' in record:
        metric['warmup_samples'] = list(record['warmup_samples'])
    return metric


@suite(timing.SUITE, 'TikuSurface timed measurements', GROUP,
       boards=('p4x_function_ev', 'ra8p1', 'esp32s31_korvo1'),
       firmware='none', explicit_only=True, allows_flash=False, explicit_port=True,
       journaled=True, repos=_repos(), clears_mark=_restored,
       description='Timing of the image installed on a board, through its shell: a press by '
                   'stage, the Radar and launch transitions, a replayed drag with its trace, '
                   'the memory Radar round trips keep, 300 presses under the pause ceiling and '
                   'the stacks\' headroom, against bench/baselines/surface_benchmarks.json. '
                   'Needs --target-manifest, --port and --serial; an EK-RA8P1 and an S31 '
                   'Korvo-1 take no --serial and have the measurements that arm no fixture.')
def run_timed(ctx):
    keys = timing.checks(ctx.board.key)
    labels = dict(timing.CATEGORIES)
    selected = list(ctx.select) if ctx.select else keys
    candidate = bundle = None
    meta = ctx.run_metadata
    # As in run_board(): until the port opens nothing has been sent.
    meta['cleanup_ok'] = True
    try:
        budgets = timing.load_policy()
        if ctx.target_manifest:
            candidate, bundle, meta['provenance'] = run.load(ctx.target_manifest)
    except run.CheckFailed as e:
        ctx.report.fail('inputs', str(e))
        return 1
    refused = timing.refusal(selected, candidate, bundle, ctx.board.key) or _probe(ctx)
    if refused:
        ctx.report.fail('inputs', refused)
        return 1
    meta.update(bench_profile=candidate['board'], required_categories=keys,
                scheduled_categories=[key for key in keys if key in selected or key == 'inventory'],
                completed_categories=[], failed_categories=[], blocked_categories=[],
                category_results=[])

    def finished(result):
        key, detail = result['key'], result['detail']
        meta['category_results'].append(result)
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, labels[key])
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + detail)
        else:
            meta['failed_categories'].append(key)
            ctx.report.fail(key, '; '.join(detail['breaches']) if isinstance(detail, dict)
                            else detail)

    wire, session = ctx.open_text(reconnect=False, expect_shell=False)
    meta['cleanup_ok'] = False
    try:
        drv = _driver(ctx, session)
        _results, meta['cleanup_ok'], metrics = timing.run_timed(
            drv, run.PackageChannel(wire), selected, candidate, bundle, budgets,
            finished=finished)
    finally:
        wire.close()
    try:
        for record in metrics:
            ctx.report.add_bench_metric(_checked(record))
    except ValueError as e:
        ctx.report.fail('metrics', str(e))
        return 1
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


@suite(states.SUITE, 'TikuSurface screen comparisons', GROUP,
       boards=('p4x_function_ev', 'ra8p1'),
       firmware='none', explicit_only=True, allows_flash=False, explicit_port=True,
       journaled=True, repos=_repos(), clears_mark=_restored,
       description='Captures of the panel of the image installed on a board, each against its '
                   'reference in bench/references: the desktop at rest, Forecast, Radar, a '
                   'program over Weather, a held drag, the Deskbar menu, the touch keyboard '
                   'and News with its photo. Needs --target-manifest, --port and --serial.')
def run_screens(ctx):
    keys = states.checks(ctx.board.key)
    labels = dict(states.CATEGORIES)
    selected = list(ctx.select) if ctx.select else keys
    candidate = bundle = None
    meta = ctx.run_metadata
    # As in run_board(): until the port opens nothing has been sent.
    meta['cleanup_ok'] = True
    try:
        if ctx.target_manifest:
            candidate, bundle, meta['provenance'] = run.load(ctx.target_manifest)
    except run.CheckFailed as e:
        ctx.report.fail('inputs', str(e))
        return 1
    refused = states.refusal(selected, candidate, bundle, ctx.board.key) or _probe(ctx)
    if refused:
        ctx.report.fail('inputs', refused)
        return 1
    out = os.path.join(os.path.dirname(ledger.ledger_path()), 'screens',
                       meta.get('attempt_id') or ledger.new_attempt_id())
    meta.update(bench_profile=candidate['board'], required_categories=keys, screens=out,
                scheduled_categories=[key for key in keys if key in selected or key == 'inventory'],
                completed_categories=[], failed_categories=[], blocked_categories=[],
                category_results=[])

    def finished(result):
        key, detail = result['key'], result['detail']
        meta['category_results'].append(result)
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, labels[key])
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + detail)
        else:
            meta['failed_categories'].append(key)
            ctx.report.fail(key, states.sentence(detail) if isinstance(detail, dict)
                            else detail)

    wire, session = ctx.open_text(reconnect=False, expect_shell=False)
    meta['cleanup_ok'] = False
    try:
        drv = _driver(ctx, session)
        _results, meta['cleanup_ok'] = states.run_screens(
            drv, run.PackageChannel(wire), selected, candidate, bundle, out, finished=finished)
    finally:
        wire.close()
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


@suite(look.SUITE, 'TikuSurface look of the reference pictures', GROUP, boards=('any',),
       firmware='host', host_only=True, explicit_only=True, repos=_repos(),
       description='Rules of spacing, alignment, clearance, contrast and text size, measured '
                   'in the reference pictures of tikusurface-screens for the board of '
                   '--target-manifest: the keys of the Calculator and of the touch keyboard, '
                   'the rows of the Deskbar menu, the cards and the text of Weather, News and '
                   'the editor. No device needed.')
def run_look(ctx):
    labels = dict(look.CATEGORIES)
    if not ctx.target_manifest:
        ctx.report.fail('inputs', f'{look.SUITE} needs --target-manifest')
        return 1
    try:
        name = size.read_candidate(ctx.target_manifest)['board']
    except size.SizeError as e:
        ctx.report.fail('inputs', str(e))
        return 1
    keys = look.checks(name)
    selected = list(ctx.select) if ctx.select else keys
    refused = look.refusal(selected, name)
    if refused:
        ctx.report.fail('inputs', refused)
        return 1
    meta = ctx.run_metadata
    meta.update(scheduled_categories=[key for key in keys
                                      if key in selected or key == 'references'],
                completed_categories=[], failed_categories=[], blocked_categories=[],
                category_results=[],
                provenance={'target_manifest': ctx.target_manifest, 'board': name,
                            'references': os.path.relpath(states.REFERENCES / name, SURFACE)})

    def finished(result):
        key, detail = result['key'], result['detail']
        meta['category_results'].append(result)
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, labels[key])
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + detail)
        else:
            meta['failed_categories'].append(key)
            for text in look.sentences(detail) if isinstance(detail, list) else [detail]:
                ctx.report.fail(key, text, kind='behavior')

    print(look.render(look.run(name, selected, finished=finished)), flush=True)
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


class _Steps:
    """The steps seeded.run() takes on the board of one run: each command's
    output goes to a file in ``logs``, and the port is open only inside a
    step."""

    def __init__(self, ctx, logs, out):
        self.ctx, self.logs, self.out, self.installs = ctx, logs, out, 0

    def _open(self):
        try:
            wire, session = self.ctx.open_text(reconnect=False, expect_shell=False)
        except (OSError, RuntimeError, ValueError) as e:
            raise seeded.SeededError(f'{self.ctx.port}: {e}') from e
        return wire, _driver(self.ctx, session)

    def _command(self, name, command, timeout):
        log = os.path.join(self.logs, name + '.log')
        os.makedirs(self.logs, exist_ok=True)
        try:
            with open(log, 'w', encoding='utf-8') as out:
                status = subprocess.run(command, cwd=board.PROJ_DIR, stdout=out,
                                        stderr=subprocess.STDOUT, timeout=timeout).returncode
        except (OSError, subprocess.TimeoutExpired) as e:
            raise seeded.SeededError(f'{command[0]}: {e}; log {log}') from e
        if status:
            _print_tail(log)
            raise seeded.SeededError(f'{command[0]} exit {status}; log {log}')

    def holds(self, candidate):
        wire, drv = self._open()
        try:
            _settle(self.ctx, drv)
            run.inventory(drv, candidate)
        except driver.DriverError as e:
            raise seeded.SeededError(str(e)) from e
        finally:
            wire.close()

    def packages(self):
        wire, drv = self._open()
        try:
            _settle(self.ctx, drv)
            return drv.read_list('/surface/packages', 4)
        except driver.DriverError as e:
            raise seeded.SeededError(f'the board\'s package list could not be read: {e}') from e
        finally:
            wire.close()

    def build(self):
        self._command('build', seeded.build_command(_HERE, self.ctx.make_vars), 1800)
        directory = os.path.join(board.PROJ_DIR, seeded.BUILD)
        try:
            candidate, bundle, _provenance = run.load(os.path.join(directory, 'candidate.json'))
        except run.CheckFailed as e:
            raise seeded.SeededError(str(e)) from e
        return candidate, bundle, directory

    def _jlink(self, name, elf):
        """Write ``elf`` through the J-Link TIKUBENCH_JLINK_SN names; the
        log file holds the tool's output without the probe's serial."""
        serial = os.environ.get('TIKUBENCH_JLINK_SN', '')
        os.makedirs(self.logs, exist_ok=True)
        script, log = (os.path.join(self.logs, name + kind) for kind in ('.jlink', '.log'))
        with open(script, 'w', encoding='utf-8') as out:
            out.write(install.jlink_script(elf))
        try:
            output = subprocess.run(
                install.jlink_command(serial, script), cwd=board.PROJ_DIR, text=True,
                errors='replace', stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                timeout=600).stdout
        except (OSError, subprocess.TimeoutExpired) as e:
            raise seeded.SeededError(f'{install.JLINK}: {install.masked(str(e), serial)}') from e
        with open(log, 'w', encoding='utf-8') as out:
            out.write(install.masked(output, serial))
        reason = install.jlink_refusal(output)
        if reason:
            _print_tail(log)
            raise seeded.SeededError(f'{reason}; log {log}')

    def _booted(self, candidate):
        """Wait for the desktop of the image just written."""
        wire, drv = self._open()
        try:
            run.booted(drv, candidate['board'])
        except driver.DriverError as e:
            raise seeded.SeededError(f'the image was written and its desktop did not '
                                     f'come up: {e}') from e
        finally:
            wire.close()

    def install(self, directory, candidate):
        seeded.image(directory, candidate)
        self.installs += 1
        if candidate['board'] in run.PROBE_CONSOLES:
            self._jlink(f'install-{self.installs}',
                        os.path.join(os.path.abspath(directory), 'native.elf'))
            self._booted(candidate)
            return
        python = next((var.partition('=')[2] for var in self.ctx.make_vars
                       if var.startswith('PYTHON=')), sys.executable)
        if candidate['board'] in install.S31_BOARDS:
            name = f'install-{self.installs}'
            self._command(name, install.s31_command(
                python, os.path.abspath(directory), self.ctx.port,
                install.s31_backup(self.ctx.make_vars),
                os.path.join(self.logs, name + '-console.log')), 900)
            self._booted(candidate)
            return
        self._command(f'install-{self.installs}', seeded.install_command(
            python, _HERE, directory, self.ctx.port, self.ctx.serial), 600)

    def checks(self, origin, categories, candidate, bundle, finished):
        try:
            budgets = timing.load_policy() if origin == timing.SUITE else None
        except run.CheckFailed as e:
            raise seeded.SeededError(str(e)) from e
        refusal = {timing.SUITE: timing.refusal, states.SUITE: states.refusal}.get(
            origin, run.refusal)
        refused = refusal(categories, candidate, bundle)
        if refused:
            raise seeded.SeededError(refused)
        wire, drv = self._open()
        try:
            channel = run.PackageChannel(wire)
            if origin == timing.SUITE:
                return timing.run_timed(drv, channel, categories, candidate, bundle, budgets,
                                        finished=finished)[1]
            if origin == states.SUITE:
                return states.run_screens(drv, channel, categories, candidate, bundle,
                                          self.out, finished=finished)[1]
            return run.run(drv, channel, categories, candidate, bundle, finished=finished)[1]
        finally:
            wire.close()


def _said(detail):
    """Return a result's detail as one line."""
    if isinstance(detail, dict) and detail.get('breaches'):
        return '; '.join(detail['breaches'])
    if isinstance(detail, dict) and 'match' in detail:
        return states.sentence(detail)
    return str(detail)


@suite(seeded.SUITE, 'TikuSurface checks on an image built with a defect', GROUP,
       boards=('p4x_function_ev',), firmware='none', explicit_only=True, allows_flash=True,
       explicit_port=True, journaled=True, repos=_repos(),
       description='Under --expect-fail: builds the P4X image from the copy that holds the '
                   'defect, installs it, runs the categories --only names as '
                   '<suite>/<category>, and installs the image of --recovery-manifest again. '
                   'Needs --flash, --port, --serial and the build\'s settings as --make-var.')
def run_seeded(ctx):
    meta = ctx.run_metadata
    # As in run_board(): until the port opens nothing has been sent.
    meta['cleanup_ok'] = True
    recovery_manifest = getattr(ctx, 'recovery_manifest', None)
    try:
        if not os.environ.get(seen.ENV_DEFECT):
            raise seeded.SeededError(f'{seeded.SUITE} runs under --expect-fail <defect>')
        if not ctx.do_flash or not recovery_manifest:
            raise seeded.SeededError(f'{seeded.SUITE} needs --flash and --recovery-manifest')
        selected = seeded.split(ctx.select)
        recovery, _bundle, meta['provenance'] = run.load(recovery_manifest)
        directory = os.path.dirname(recovery_manifest)
        seeded.image(directory, recovery)
    except (seeded.SeededError, run.CheckFailed) as e:
        ctx.report.fail('inputs', str(e))
        return 1
    results = os.path.dirname(ledger.ledger_path())
    attempt = meta.get('attempt_id') or ledger.new_attempt_id()
    meta.update(scheduled_categories=[*(f'{origin}/{category}' for origin, categories in selected
                                        for category in categories), seeded.RESTORE],
                completed_categories=[], failed_categories=[], blocked_categories=[],
                category_results=[])

    def finished(result):
        key, said = result['key'], _said(result['detail'])
        meta['category_results'].append(result)
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, said if key == seeded.RESTORE else 'passed with the defect')
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + said)
        else:
            meta['failed_categories'].append(key)
            if result['check']:
                ctx.report.fail(key, result['check'], kind='behavior')
            ctx.report.fail(key, said)

    meta['cleanup_ok'] = False
    steps = _Steps(ctx, os.path.join(results, seeded.SUITE, attempt),
                   os.path.join(results, 'screens', attempt))
    _results, meta['cleanup_ok'] = seeded.run(selected, recovery, directory, steps,
                                              finished=finished)
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


@suite(install.SUITE, 'TikuSurface image installation', GROUP,
       boards=('p4x_function_ev', 'ra8p1', *install.S31_BOARDS),
       firmware='none', explicit_only=True, allows_flash=True, explicit_port=True,
       journaled=True, repos=_repos(),
       description='Writes the image of --target-manifest to a board that answers its '
                   'shell: the files are checked against the manifest and the board\'s '
                   'packages against the candidate\'s SDK before the write, and the booted '
                   'image is read against the manifest after it. Needs --flash, --port and '
                   '--serial; PYTHON as --make-var names the installer\'s interpreter. The '
                   'EK-RA8P1 is written through the J-Link TIKUBENCH_JLINK_SN names, and '
                   'the S31 through TikuOS tools/esp32s31_install.py with the backup of '
                   'the board\'s flash that S31_BACKUP as --make-var names.')
def run_install(ctx):
    meta = ctx.run_metadata
    # As in run_board(): until the port opens nothing has been sent.
    meta['cleanup_ok'] = True
    try:
        if not ctx.do_flash or not ctx.target_manifest:
            raise seeded.SeededError(f'{install.SUITE} needs --flash and --target-manifest')
        if ctx.select:
            raise seeded.SeededError(f'{install.SUITE} takes no --only: its steps run in order')
        candidate, _bundle, meta['provenance'] = run.load(ctx.target_manifest)
        if candidate['board'] != ctx.board.key:
            raise seeded.SeededError(f'the manifest is for {candidate["board"]}, and --board '
                                     f'names {ctx.board.key}')
        refused = _probe(ctx)
        if refused:
            raise seeded.SeededError(refused)
        if candidate['board'] in install.S31_BOARDS:
            install.s31_backup(ctx.make_vars)
    except (seeded.SeededError, run.CheckFailed) as e:
        ctx.report.fail('inputs', str(e))
        return 1
    labels = dict(install.CATEGORIES)
    results = os.path.dirname(ledger.ledger_path())
    attempt = meta.get('attempt_id') or ledger.new_attempt_id()
    meta.update(scheduled_categories=list(labels), completed_categories=[],
                failed_categories=[], blocked_categories=[], category_results=[])

    def finished(result):
        key = result['key']
        meta['category_results'].append(result)
        if result['status'] == 'passed':
            meta['completed_categories'].append(key)
            ctx.report.ok(key, f'{labels[key]}: {result["detail"]}')
        elif result['status'] == 'blocked':
            meta['blocked_categories'].append(key)
            ctx.report.skip(key, 'Blocked: ' + result['detail'])
        else:
            meta['failed_categories'].append(key)
            ctx.report.fail(key, result['detail'])

    steps = _Steps(ctx, os.path.join(results, install.SUITE, attempt), None)
    _results, meta['cleanup_ok'] = install.run(
        candidate, os.path.dirname(os.path.abspath(ctx.target_manifest)), steps,
        finished=finished)
    return int(bool(meta['failed_categories'] or meta['blocked_categories']))


def _unproven(policy):
    """Return the categories the policy wants proved that have no seen-failing
    record standing for the tree as it is: a host suite's under ``host``,
    another's under its row's board."""
    entries = seen.load()
    missing = set()
    for row in policy['rows']:
        found = seen.latest(entries, row['board'])
        for key in row.get('proofs', ()):
            entry = (found.get(key) or {}).get('seen')
            if entry is None or seen.staleness(entry):
                missing.add(key)
    return missing


@suite(gate.SUITE, 'TikuSurface release verdict', GROUP, boards=('any',), firmware='host',
       host_only=True, explicit_only=True, repos=_repos(),
       description='The verdict of a policy in bench/policy for one candidate, from the '
                   'attempts in results/runs.jsonl: pass, fail or not run for each required '
                   'board. Needs --target-manifest; --target-profile names the policy, '
                   'p4x_qualification when absent. Exit 2 when the policy, the manifest or a '
                   'ledger cannot be read. No device needed.')
def run_gate(ctx):
    if not ctx.target_manifest:
        ctx.report.fail('inputs', f'{gate.SUITE} needs --target-manifest')
        return 2
    name = ctx.target_profile or 'p4x_qualification'
    results = os.path.dirname(ledger.ledger_path())
    try:
        policy = gate.load_policy(str(SURFACE / 'bench/policy' / (name + '.json')))
        candidate, candidate_id = gate.load_candidate(ctx.target_manifest)
        evidence = {
            'records': gate.load_records(ledger.ledger_path()),
            'journal': gate.load_journal(ledger.attempts_dir()),
            'marks': gate.load_marks(seen.state_path()),
            'unproven': _unproven(policy),
            'budgets': timing.load_policy(),
            'breaches': timing.breaches,
            'references': gate.load_references(
                str(SURFACE / 'bench/references' / candidate['board'])),
        }
    except (gate.GateError, run.CheckFailed, ValueError) as e:
        ctx.report.fail('inputs', str(e))
        return 2
    ctx.run_metadata.update(policy=name, results=results,
                            provenance={'target_manifest': str(ctx.target_manifest),
                                        'candidate_id': candidate_id})
    verdict, boards, rows = gate.judge(policy, candidate, candidate_id, evidence,
                                       datetime.now(timezone.utc))
    for row in rows:
        report = ctx.report.ok if row['verdict'] == gate.PASS else ctx.report.fail
        report(gate.row_key(row), gate.line(row, key=False), kind='behavior')
    for row in boards:
        print(f'{row["board"]}: {gate.line(row)}', flush=True)
    print(f'{name}: {verdict}', flush=True)
    ctx.run_metadata['verdict'] = verdict
    return gate.exit_status(verdict)
