#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# gate.py - Release verdict from recorded attempts
#
# Judges the latest recorded attempt of each row a policy requires for one
# candidate and gives a verdict per row, per board and for the candidate.
#
# SPDX-License-Identifier: Apache-2.0

"""The release gate: a policy's rows judged against the run ledger.

A policy names rows of board, profile, suite and scope.  For each row the gate
takes the latest attempt recorded for the candidate and judges it.  A row is
``pass``, ``fail`` or ``not run``; ``fail`` outranks ``not run`` and both
outrank ``pass``, in a row, on a board and for the candidate.
"""
from datetime import datetime, timezone
import hashlib
import json
import os

SUITE = 'tikusurface-gate'
PASS, FAIL, NOT_RUN = 'pass', 'fail', 'not run'
_RANK = {PASS: 0, NOT_RUN: 1, FAIL: 2}

# How a row finds the attempts made for a candidate: by the digest of its
# manifest, by the digests of its files, by the revisions it was built at,
# or by its board, for a suite that judges what the board's checkout holds.
MATCHES = ('candidate', 'files', 'revisions', 'board')
# What judges a row beyond the checks every row gets.
KINDS = ('categories', 'budgets', 'references', 'pictures')
# The name a suite's record gives a checkout and the manifest's name for it.
REPOSITORIES = {'tikusurface': 'tikusurface', 'stomme': 'foundation',
                'tikusurface_apps': 'apps', 'tikusurface_widgets': 'widgets',
                'tikukits': 'tikukits'}
# The run kinds a row may be judged by: a run of selected categories and an
# expect-fail run are not evidence for a release.
RUN_KINDS = ('full', 'benchmark')


class GateError(Exception):
    """The policy, the manifest or a ledger cannot be read."""


def _json(path, what):
    try:
        with open(path, 'rb') as file:
            raw = file.read()
        return raw, json.loads(raw)
    except (OSError, ValueError) as e:
        raise GateError(f'{what} {path}: {e}') from e


def load_policy(path):
    """Read the policy at ``path`` and return it.

    Raises GateError for a file that cannot be read, a name that is not the
    file's, a period that is not a positive number of hours, no row, a row
    with a field of another form, or two rows for one board, profile, suite
    and scope.
    """
    _raw, policy = _json(path, 'policy')
    stem = os.path.splitext(os.path.basename(path))[0]
    if not isinstance(policy, dict) or policy.get('schema') != 1 or policy.get('name') != stem:
        raise GateError(f'policy {path}: not schema 1 with the name {stem}')
    hours = policy.get('max_age_hours')
    if isinstance(hours, bool) or not isinstance(hours, (int, float)) or hours <= 0:
        raise GateError(f'policy {path}: max_age_hours is not a positive number')
    rows = policy.get('rows')
    if not isinstance(rows, list) or not rows:
        raise GateError(f'policy {path}: no rows')
    seen = set()
    for row in rows:
        problem = _row_problem(row)
        if problem:
            raise GateError(f'policy {path}: {problem}')
        key = row_key(row)
        if key in seen:
            raise GateError(f'policy {path}: two rows for {key}')
        seen.add(key)
    return policy


def _strings(value, empty=False):
    return (isinstance(value, list) and (empty or bool(value))
            and all(isinstance(item, str) and item for item in value))


def _row_problem(row):
    if not isinstance(row, dict):
        return f'a row is {row!r}'
    for name in ('board', 'suite', 'scope'):
        if not isinstance(row.get(name), str) or not row[name]:
            return f'a row has no {name}'
    if row.get('profile') is not None and not isinstance(row['profile'], str):
        return f'a row of {row["suite"]} has a profile that is not a name'
    where = row_key(row)
    if row['scope'] != 'full':
        return f'{where}: scope {row["scope"]} is not full'
    if row.get('match') not in MATCHES:
        return f'{where}: match is not one of {", ".join(MATCHES)}'
    if row.get('judge', 'categories') not in KINDS:
        return f'{where}: judge is not one of {", ".join(KINDS)}'
    if not _strings(row.get('categories')):
        return f'{where}: names no category'
    if not _strings(row.get('proofs', []), empty=True):
        return f'{where}: proofs is not a list of categories'
    runs = row.get('consecutive', 1)
    if isinstance(runs, bool) or not isinstance(runs, int) or runs < 1:
        return f'{where}: consecutive is not a count of attempts'
    return None


def row_key(row):
    """Return ``board/profile/suite/scope`` of ``row``, ``-`` for no profile."""
    return '/'.join((row['board'], row.get('profile') or '-', row['suite'], row['scope']))


def load_candidate(path):
    """Return the candidate manifest at ``path`` and the SHA-256 of its bytes.

    Raises GateError for a file that cannot be read or lacks ``board``,
    ``profile``, ``files`` or ``repositories``.
    """
    raw, candidate = _json(path, 'candidate manifest')
    if not isinstance(candidate, dict) or not all(
            isinstance(candidate.get(name), kind)
            for name, kind in (('board', str), ('profile', str), ('files', dict),
                               ('repositories', dict))):
        raise GateError(f'candidate manifest {path}: no board, profile, files or repositories')
    return candidate, hashlib.sha256(raw).hexdigest()


def load_records(path):
    """Return the records of the run ledger at ``path``, oldest first, none
    for a file that does not exist.  Raises GateError for a line that is not
    a JSON object."""
    try:
        with open(path, encoding='utf-8') as file:
            lines = file.read().splitlines()
    except FileNotFoundError:
        return []
    except OSError as e:
        raise GateError(f'ledger {path}: {e}') from e
    records = []
    for number, line in enumerate(lines, 1):
        if not line.strip():
            continue
        try:
            record = json.loads(line)
        except ValueError as e:
            raise GateError(f'ledger {path}: line {number}: {e}') from e
        if not isinstance(record, dict):
            raise GateError(f'ledger {path}: line {number} is not a record')
        records.append(record)
    return records


def load_journal(directory):
    """Return the attempt journal entries under ``directory``, by name: one
    per attempt that started and has not finished.  A directory that does
    not exist holds none.  Raises GateError for an entry that cannot be read."""
    try:
        names = sorted(name for name in os.listdir(directory) if name.endswith('.json'))
    except FileNotFoundError:
        return []
    except OSError as e:
        raise GateError(f'attempt journal {directory}: {e}') from e
    entries = []
    for name in names:
        _raw, entry = _json(os.path.join(directory, name), 'attempt journal')
        if not isinstance(entry, dict):
            raise GateError(f'attempt journal {os.path.join(directory, name)}: not an entry')
        entries.append(entry)
    return entries


def load_marks(path):
    """Return the board marks at ``path`` by board key: the boards that hold
    firmware built with a defect.  A file that does not exist holds none."""
    try:
        _raw, marks = _json(path, 'board marks')
    except GateError as e:
        if isinstance(e.__cause__, FileNotFoundError):
            return {}
        raise
    if not isinstance(marks, dict):
        raise GateError(f'board marks {path}: not a table of boards')
    return marks


def load_references(directory):
    """Return the digest of each reference under ``directory`` by state:
    the ``sha256`` of ``<state>.json``.  A directory that does not exist
    holds none.  Raises GateError for a file without one."""
    try:
        names = sorted(name for name in os.listdir(directory) if name.endswith('.json'))
    except FileNotFoundError:
        return {}
    except OSError as e:
        raise GateError(f'references {directory}: {e}') from e
    found = {}
    for name in names:
        path = os.path.join(directory, name)
        _raw, reference = _json(path, 'reference')
        if not isinstance(reference, dict) or not isinstance(reference.get('sha256'), str):
            raise GateError(f'reference {path}: no sha256')
        found[name[:-len('.json')]] = reference['sha256']
    return found


def _started(record):
    """The start of ``record`` as an aware datetime, None when it has none."""
    try:
        at = datetime.fromisoformat(record.get('ts'))
    except (TypeError, ValueError):
        return None
    return at if at.tzinfo else at.replace(tzinfo=timezone.utc)


def _for_candidate(record, row, candidate, candidate_id):
    provenance = record.get('provenance') or {}
    if row['match'] == 'candidate':
        return provenance.get('candidate_id') == candidate_id
    if row['match'] == 'files':
        return provenance.get('files') == candidate['files']
    if row['match'] == 'board':
        return provenance.get('board') == candidate['board']
    found = {entry.get('name'): entry.get('revision') for entry in record.get('repos') or ()
             if isinstance(entry, dict)}
    wanted = {name: (candidate['repositories'].get(theirs) or {}).get('revision')
              for name, theirs in REPOSITORIES.items()}
    return all(found.get(name) is not None and found.get(name) == wanted[name]
               for name in REPOSITORIES)


def attempts(records, row, candidate, candidate_id):
    """Return the attempts a row may be judged by, latest start first: the
    records of its suite and board made for the candidate, of every
    category, without the live network.  An attempt that failed is one of
    them.  A record without a start time is not."""
    chosen = [record for record in records
              if record.get('suite') == row['suite'] and record.get('board') == row['board']
              and record.get('run_kind') in RUN_KINDS and not record.get('select')
              and (record.get('config') or {}).get('hermetic') is not False
              and _started(record) is not None
              and _for_candidate(record, row, candidate, candidate_id)]
    # A stable sort keeps the later line first among equal start times.
    return sorted(reversed(chosen), key=_started, reverse=True)


def _finding(verdict, reason, observed=None, allowed=None):
    return {'verdict': verdict, 'reason': reason, 'observed': observed, 'allowed': allowed}


def _common(row, record, policy, now):
    """What every row checks in its selected attempt, as findings."""
    found = []
    for entry in record.get('repos') or ():
        if entry.get('dirty'):
            found.append(_finding(FAIL, f'the {entry.get("name")} checkout was modified',
                                  'modified', 'unmodified'))
        elif entry.get('dirty') is None:
            found.append(_finding(NOT_RUN, f'the state of the {entry.get("name")} checkout '
                                  'is not recorded', 'unknown', 'unmodified'))
    failed = list(record.get('failed_categories') or ())
    summary = record.get('summary') or {}
    if failed:
        said = next((result.get('desc') for result in record.get('results') or ()
                     if result.get('status') == 'FAIL' and result.get('group') == failed[0]), None)
        found.append(_finding(FAIL, f'{failed[0]} failed' + (f': {said}' if said else ''),
                              ', '.join(failed) + ' failed', 'no failed category'))
    if record.get('rc') != 0 or summary.get('fail'):
        found.append(_finding(FAIL, f'the attempt ended with exit status {record.get("rc")} and '
                              f'{summary.get("fail", 0)} failed assertions',
                              f'exit {record.get("rc")}', 'exit 0'))
    if record.get('blocked_categories'):
        blocked = ', '.join(record['blocked_categories'])
        found.append(_finding(FAIL, f'{blocked} blocked', blocked + ' blocked', 'nothing blocked'))
    if record.get('cleanup_ok') is False:
        found.append(_finding(FAIL, 'the board was not left as the attempt found it',
                              'cleanup_ok false', 'cleanup_ok true'))
    skipped = summary.get('skip', 0) + summary.get('fixture', 0)
    if skipped:
        found.append(_finding(NOT_RUN, f'{skipped} checks were skipped', f'{skipped} skipped',
                              'no skip'))
    done = set(record.get('completed_categories') or ())
    absent = [key for key in row['categories'] if key not in done and key not in failed]
    if absent:
        found.append(_finding(NOT_RUN, f'{", ".join(absent)} did not run',
                              f'{len(absent)} categories absent', 'every required category'))
    hours = (now - _started(record)).total_seconds() / 3600
    if hours > policy['max_age_hours']:
        found.append(_finding(NOT_RUN, f'the attempt is {hours:.0f} hours old',
                              f'{hours:.0f} h', f'{policy["max_age_hours"]} h'))
    return found


def _over(record, evidence):
    """The sentences ``evidence['breaches']`` gives for the metrics of a
    timed attempt against the budgets in force now."""
    said = []
    for name, metric in sorted((record.get('bench') or {}).items()):
        said += evidence['breaches'](dict(metric, name=name), evidence['budgets'])
    return said


def _budgets(row, chosen, evidence):
    """Findings of a timed row: a sample or a percentile the budgets refuse
    in the selected attempt, and the count of attempts in a row, the
    selected one first, that hold none and failed nothing."""
    found = [_finding(FAIL, sentence, sentence.split(': ', 1)[-1], 'inside its budget')
             for sentence in _over(chosen[0], evidence)]
    clean = 0
    for record in chosen:
        if record.get('rc') != 0 or record.get('failed_categories') or _over(record, evidence):
            break
        clean += 1
    needed = row.get('consecutive', 1)
    if clean < needed:
        found.append(_finding(NOT_RUN, f'{clean} of {needed} consecutive attempts without a '
                              'breach', f'{clean} attempts', f'{needed} attempts'))
    return found


def _references(row, record, evidence):
    """Findings of a screens row: a state whose recorded digest is not the
    digest of the reference in force now."""
    found = []
    recorded = {result.get('key'): result.get('detail') or {}
                for result in record.get('category_results') or ()}
    for key in row['categories']:
        detail = recorded.get(key, {})
        if 'sha256' not in detail and key not in evidence['references']:
            continue
        current = evidence['references'].get(key)
        if current is None:
            found.append(_finding(NOT_RUN, f'{key} has no reference', 'no reference',
                                  'a reviewed reference'))
        elif detail.get('sha256') != current:
            found.append(_finding(
                NOT_RUN if detail.get('match') else FAIL,
                f'{key} was compared with a reference that is not the current one'
                if detail.get('match') else f'{key} differs from its reference',
                str(detail.get('sha256'))[:12], current[:12]))
    return found


def _pictures(row, record, evidence):
    """Findings of a look row: a state that was not judged in the picture
    of the reference in force now."""
    found = []
    recorded = {result.get('key'): result.get('sha256')
                for result in record.get('category_results') or ()}
    for key in row['categories']:
        current = evidence['references'].get(key)
        if recorded.get(key) is None and current is None:
            continue
        if current is None:
            found.append(_finding(NOT_RUN, f'{key} has no reference', 'no reference',
                                  'a reviewed reference'))
        elif recorded.get(key) != current:
            found.append(_finding(NOT_RUN, f'{key} was judged in a picture that is not the '
                                  'current reference', str(recorded.get(key))[:12],
                                  current[:12]))
    return found


def judge_row(row, policy, candidate, candidate_id, evidence, now):
    """Judge one row and return its verdict with ``reason``, ``observed``,
    ``allowed`` and ``attempt_id``.

    ``evidence`` holds ``records``, ``journal``, ``marks``, ``unproven`` (the
    categories without a current seen-failing proof), and for the rows that
    use them ``budgets`` with ``breaches`` and ``references`` (state to
    digest).  ``now`` is an aware datetime.
    """
    out = dict(board=row['board'], profile=row.get('profile'), suite=row['suite'],
               scope=row['scope'], attempt_id=None)
    mark = evidence['marks'].get(row['board'])
    if mark:
        return dict(out, **_finding(FAIL, f'recovery pending: {row["board"]} holds firmware '
                                    f'built with {mark.get("defect")}', 'marked', 'no mark'))
    flying = [entry for entry in evidence['journal'] if entry.get('board') == row['board']]
    if flying:
        return dict(out, attempt_id=flying[0].get('attempt_id'),
                    **_finding(NOT_RUN, f'an attempt of {flying[0].get("suite")} on '
                               f'{row["board"]} is in flight or was interrupted',
                               f'{len(flying)} journal entries', 'none'))
    if row.get('profile') is not None and row['profile'] != candidate['profile']:
        return dict(out, **_finding(NOT_RUN, f'the candidate is of profile '
                                    f'{candidate["profile"]}', candidate['profile'],
                                    row['profile']))
    chosen = attempts(evidence['records'], row, candidate, candidate_id)
    if not chosen:
        return dict(out, **_finding(NOT_RUN, 'no attempt recorded for this candidate',
                                    'no attempt', 'one attempt'))
    record = chosen[0]
    out['attempt_id'] = record.get('attempt_id') or record.get('ts')
    found = _common(row, record, policy, now)
    kind = row.get('judge', 'categories')
    if kind == 'budgets':
        found += _budgets(row, chosen, evidence)
    elif kind == 'references':
        found += _references(row, record, evidence)
    elif kind == 'pictures':
        found += _pictures(row, record, evidence)
    unproven = sorted(key for key in row.get('proofs', ()) if key in evidence['unproven'])
    if unproven:
        found.append(_finding(NOT_RUN, 'unproven: no current seen-failing proof of '
                              + ', '.join(unproven), f'{len(unproven)} unproven',
                              'a proof of each'))
    if not found:
        return dict(out, **_finding(PASS, 'every required check passed'))
    return dict(out, **max(found, key=lambda finding: _RANK[finding['verdict']]))


def judge(policy, candidate, candidate_id, evidence, now):
    """Judge every row of ``policy`` and return ``(verdict, boards, rows)``.

    ``rows`` holds judge_row() of each row in the policy's order, and
    ``boards`` one of them per board in the order boards first appear: the
    first row with the board's verdict.
    """
    rows = [judge_row(row, policy, candidate, candidate_id, evidence, now)
            for row in policy['rows']]
    boards = {}
    for row in rows:
        held = boards.get(row['board'])
        if held is None or _RANK[row['verdict']] > _RANK[held['verdict']]:
            boards[row['board']] = row
    verdict = max((row['verdict'] for row in rows), key=_RANK.get)
    return verdict, list(boards.values()), rows


def exit_status(verdict):
    """Return the exit status of ``verdict``: 0 for ``pass``, 1 otherwise."""
    return 0 if verdict == PASS else 1


def line(row, key=True):
    """Return ``row`` as one line: its verdict, its key when ``key`` is set,
    its reason, observed and allowed values and attempt."""
    text = f'{row["verdict"]}: ' + (f'{row_key(row)}: ' if key else '') + row['reason']
    if row['observed'] is not None:
        text += f' (observed {row["observed"]}, allowed {row["allowed"]})'
    return text + (f' [attempt {row["attempt_id"]}]' if row['attempt_id'] else '')
