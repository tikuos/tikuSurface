#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_gate.py - Release gate tests
#
# Checks which recorded attempt the gate selects for each row of a policy,
# and the verdict it gives for passing, failing, missing and stale evidence.
#
# SPDX-License-Identifier: Apache-2.0

"""The release gate judges the latest attempt of each required row for one candidate."""
import copy
from datetime import datetime, timedelta, timezone
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_gate', ROOT / 'bench/gate.py')
gate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate)

POLICY = ROOT / 'bench/policy/p4x_qualification.json'
NOW = datetime(2026, 12, 21, 12, 0, tzinfo=timezone.utc)
BOARD, PROFILE = 'p4x_function_ev', 'desktop-net-packages'
CANDIDATE = {
    'board': BOARD, 'profile': PROFILE, 'files': {'worker.bin': 'aa', 'assets.bin': 'bb'},
    'packages': {'org.tikuos.edit': {'file': 'editor.tsp', 'sha256': 'e1'}},
    'repositories': {'tikusurface': {'revision': 's1'}, 'foundation': {'revision': 'f1'},
                     'apps': {'revision': 'a1'}, 'widgets': {'revision': 'w1'},
                     'tikukits': {'revision': 'k1'}, 'tikuos': {'revision': 'o1'}},
}
ID = 'c' * 64
REPOS = (('tikusurface', 's1'), ('stomme', 'f1'), ('tikusurface_apps', 'a1'),
         ('tikusurface_widgets', 'w1'), ('tikukits', 'k1'))
STATES = ('rest', 'forecast', 'radar', 'window', 'drag', 'menu', 'keyboard', 'news')
REFERENCES = {state: f'{state}-digest' for state in STATES}
BUDGETS = {'press.view_button.input_us': {'ceiling': 100000}}
HOST, SIZE, RUN, BENCH, SCREENS = ('tikusurface-host', 'tikusurface-size', 'tikusurface-run',
                                   'tikusurface-bench', 'tikusurface-screens')
LOOK = 'tikusurface-look'


def breaches(metric, budgets):
    """Stand in for timing.breaches(): one sentence per sample over the ceiling."""
    ceiling = budgets.get(metric['name'], {}).get('ceiling')
    over = [] if ceiling is None else [v for v in metric['samples'] if v > ceiling]
    return [f'{metric["name"]}: max={max(over)} us, ceiling: {ceiling}'] if over else []


def policy():
    return gate.load_policy(str(POLICY))


def row_of(suite):
    return next(row for row in policy()['rows'] if row['suite'] == suite)


def record(suite, hours=1.0, /, **changed):
    """A passing attempt of ``suite`` for CANDIDATE that began ``hours`` before NOW."""
    row = row_of(suite)
    at = NOW - timedelta(hours=hours)
    made = {
        'suite': suite, 'board': row['board'], 'ts': at.isoformat(timespec='seconds'),
        'run_kind': 'benchmark' if suite == BENCH else 'full', 'select': None, 'rc': 0,
        'config': {'hermetic': True},
        'repos': [{'name': name, 'revision': revision, 'dirty': False}
                  for name, revision in REPOS],
        'scheduled_categories': list(row['categories']),
        'completed_categories': list(row['categories']), 'failed_categories': [],
        'blocked_categories': [], 'results': [],
        'summary': {'pass': len(row['categories']), 'fail': 0, 'skip': 0, 'fixture': 0},
        'attempt_id': f'{suite}-{hours}',
    }
    if row['match'] == 'candidate':
        made.update(provenance={'candidate_id': ID}, cleanup_ok=True)
    elif row['match'] == 'files':
        made['provenance'] = {'files': dict(CANDIDATE['files'])}
    elif row['match'] == 'board':
        made['provenance'] = {'board': BOARD}
    if suite == BENCH:
        made['bench'] = {'press.view_button.input_us': {'samples': [5000, 6000], 'unit': 'us'}}
    if suite == SCREENS:
        made['category_results'] = [{'key': 'inventory', 'status': 'passed', 'detail': {}}] + [
            {'key': state, 'status': 'passed',
             'detail': {'state': state, 'match': True, 'sha256': REFERENCES[state]}}
            for state in STATES]
    if suite == LOOK:
        # A state of REFERENCES was judged in its picture; the others have
        # no reference here and no digest.
        made['category_results'] = [{'key': 'references', 'status': 'passed', 'detail': ''}] + [
            dict({'key': state, 'status': 'passed', 'detail': []},
                 **({'sha256': REFERENCES[state]} if state in REFERENCES else {}))
            for state in row['categories'][1:]]
    made.update(changed)
    return made


def failed(suite, key, hours=1.0, /, **changed):
    row = row_of(suite)
    fields = dict(rc=1, failed_categories=[key],
                  completed_categories=[k for k in row['categories'] if k != key],
                  results=[{'status': 'FAIL', 'group': key, 'desc': f'{key} went wrong'}],
                  summary={'pass': len(row['categories']) - 1, 'fail': 1, 'skip': 0,
                           'fixture': 0})
    fields.update(changed)
    return record(suite, hours, **fields)


def passing():
    return [record(HOST), record(SIZE), record(RUN),
            record(BENCH, 3), record(BENCH, 2), record(BENCH, 1), record(SCREENS),
            record(LOOK)]


def evidence(records=None, **changed):
    held = {'records': passing() if records is None else records, 'journal': [], 'marks': {},
            'unproven': set(), 'budgets': BUDGETS, 'breaches': breaches,
            'references': dict(REFERENCES)}
    held.update(changed)
    return held


def judged(records=None, candidate=CANDIDATE, candidate_id=ID, now=NOW, **changed):
    return gate.judge(policy(), candidate, candidate_id, evidence(records, **changed), now)


def row(rows, suite):
    return next(found for found in rows if found['suite'] == suite)


def without(suite, *more):
    """The passing records without those of ``suite``, then ``more``."""
    return [r for r in passing() if r['suite'] != suite] + list(more)


class PolicyTests(unittest.TestCase):
    def test_policy_file_names_six_rows(self):
        held = policy()
        self.assertEqual(['host/-/tikusurface-host/full',
                          f'host/{PROFILE}/tikusurface-size/full',
                          f'{BOARD}/{PROFILE}/tikusurface-run/full',
                          f'{BOARD}/{PROFILE}/tikusurface-bench/full',
                          f'{BOARD}/{PROFILE}/tikusurface-screens/full',
                          'host/-/tikusurface-look/full'],
                         [gate.row_key(found) for found in held['rows']])
        self.assertEqual(('p4x_qualification', 168), (held['name'], held['max_age_hours']))
        self.assertEqual((3, 'budgets'), (row_of(BENCH)['consecutive'], row_of(BENCH)['judge']))
        self.assertEqual(('references', 'pictures'),
                         (row_of(SCREENS)['judge'], row_of(LOOK)['judge']))
        self.assertEqual(['revisions', 'files', 'candidate', 'candidate', 'candidate', 'board'],
                         [found['match'] for found in held['rows']])
        for found in held['rows']:
            # A host category is proved by its own suite, a board category
            # by tikusurface-seeded, which names it <suite>/<category>.
            prefix = (found['suite'] + ':' if found['board'] == 'host'
                      else f'tikusurface-seeded:{found["suite"]}/')
            for key in found.get('proofs', ()):
                self.assertTrue(key.startswith(prefix), key)
                self.assertIn(key[len(prefix):], found['categories'])

    def test_policy_of_another_form_is_refused(self):
        good = json.loads(POLICY.read_text())

        def refused(change, said, name='p4x_qualification.json'):
            made = copy.deepcopy(good)
            change(made)
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / name
                path.write_text(made if isinstance(made, str) else json.dumps(made))
                with self.assertRaises(gate.GateError) as caught:
                    gate.load_policy(str(path))
                self.assertIn(said, str(caught.exception))

        def at(index, name, value):
            def change(made):
                made['rows'][index][name] = value
            return change

        def drop(index, name):
            def change(made):
                del made['rows'][index][name]
            return change
        refused(lambda made: made.update(schema=2), 'not schema 1 with the name p4x_qualification')
        refused(lambda made: None, 'not schema 1 with the name other', name='other.json')
        for hours in (0, -1, '168', True, None):
            refused(lambda made, hours=hours: made.update(max_age_hours=hours),
                    'max_age_hours is not a positive number')
        refused(lambda made: made.update(rows=[]), 'no rows')
        refused(lambda made: made.update(rows={}), 'no rows')
        refused(lambda made: made['rows'].append('row'), "a row is 'row'")
        refused(lambda made: made['rows'].append(dict(made['rows'][2])),
                f'two rows for {BOARD}/{PROFILE}/tikusurface-run/full')
        for name in ('board', 'suite', 'scope'):
            refused(drop(0, name), f'a row has no {name}')
            refused(at(0, name, ''), f'a row has no {name}')
        refused(at(1, 'profile', 7), 'a row of tikusurface-size has a profile that is not a name')
        refused(at(0, 'scope', 'smoke'), 'host/-/tikusurface-host/smoke: scope smoke is not full')
        refused(drop(0, 'match'), 'match is not one of candidate, files, revisions, board')
        refused(at(0, 'match', 'name'), 'match is not one of candidate, files, revisions, board')
        refused(at(0, 'judge', 'eyes'),
                'judge is not one of categories, budgets, references, pictures')
        for value in ([], 'check', ['check', ''], ['check', 3]):
            refused(at(0, 'categories', value), 'names no category')
        refused(drop(0, 'categories'), 'names no category')
        for value in ('check', [3], ['']):
            refused(at(0, 'proofs', value), 'proofs is not a list of categories')
        for value in (0, '3', True, 1.5):
            refused(at(3, 'consecutive', value), 'consecutive is not a count of attempts')
        with self.assertRaises(gate.GateError) as caught:
            gate.load_policy('/nonexistent/p4x_qualification.json')
        self.assertIn('policy /nonexistent/p4x_qualification.json', str(caught.exception))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'p4x_qualification.json'
            path.write_text('{')
            with self.assertRaises(gate.GateError):
                gate.load_policy(str(path))
            path.write_text('[]')
            with self.assertRaises(gate.GateError):
                gate.load_policy(str(path))
            made = copy.deepcopy(good)
            made['max_age_hours'] = 0.5
            path.write_text(json.dumps(made))
            self.assertEqual(0.5, gate.load_policy(str(path))['max_age_hours'])
            # A row may leave out its proofs, its judge and its count.
            made = copy.deepcopy(good)
            made['rows'] = [{'board': 'host', 'suite': HOST, 'scope': 'full', 'match': 'files',
                             'categories': ['check'], 'proofs': []}]
            path.write_text(json.dumps(made))
            self.assertEqual(1, len(gate.load_policy(str(path))['rows']))


class VerdictTests(unittest.TestCase):
    def test_every_row_passing_gives_pass(self):
        verdict, boards, rows = judged()
        self.assertEqual('pass', verdict)
        self.assertEqual(0, gate.exit_status(verdict))
        self.assertEqual(['pass'] * 6, [found['verdict'] for found in rows])
        self.assertEqual([('host', HOST), (BOARD, RUN)],
                         [(found['board'], found['suite']) for found in boards])
        self.assertEqual(f'pass: host/-/{HOST}/full: every required check passed '
                         f'[attempt {HOST}-1.0]', gate.line(rows[0]))
        self.assertEqual(f'pass: every required check passed [attempt {HOST}-1.0]',
                         gate.line(rows[0], key=False))
        self.assertEqual([f'{HOST}-1.0', f'{SIZE}-1.0', f'{RUN}-1.0', f'{BENCH}-1',
                          f'{SCREENS}-1.0', f'{LOOK}-1.0'],
                         [found['attempt_id'] for found in rows])

    def test_pass_then_failure_then_selected_pass_gives_fail(self):
        selected = record(RUN, 0.5, run_kind='selected', select=['drag'])
        verdict, boards, rows = judged(without(RUN, record(RUN, 3), failed(RUN, 'drag', 2),
                                               selected))
        self.assertEqual(('fail', 1), (verdict, gate.exit_status(verdict)))
        found = row(rows, RUN)
        self.assertEqual(('fail', 'drag failed: drag went wrong', 'drag failed',
                          'no failed category', f'{RUN}-2'),
                         (found['verdict'], found['reason'], found['observed'],
                          found['allowed'], found['attempt_id']))
        self.assertEqual((BOARD, RUN, 'fail'),
                         (boards[1]['board'], boards[1]['suite'], boards[1]['verdict']))
        self.assertEqual('pass', boards[0]['verdict'])
        self.assertEqual(f'fail: {BOARD}/{PROFILE}/{RUN}/full: drag failed: drag went wrong '
                         f'(observed drag failed, allowed no failed category) '
                         f'[attempt {RUN}-2]', gate.line(found))
        # The same three in the order pass, selected pass, failure: the
        # failure is still the latest attempt of every category.
        again = judged(without(RUN, failed(RUN, 'drag', 2), record(RUN, 3), selected))
        self.assertEqual('fail', row(again[2], RUN)['verdict'])
        # A pass after the failure decides.
        self.assertEqual('pass', judged(without(RUN, failed(RUN, 'drag', 2),
                                                record(RUN, 1)))[0])

    def test_pass_then_a_journal_entry_gives_not_run(self):
        journal = [{'attempt_id': 'a-9', 'suite': RUN, 'board': BOARD}]
        verdict, boards, rows = judged(journal=journal)
        self.assertEqual(('not run', 1), (verdict, gate.exit_status(verdict)))
        self.assertEqual(['pass', 'pass', 'not run', 'not run', 'not run', 'pass'],
                         [found['verdict'] for found in rows])
        self.assertEqual((f'an attempt of {RUN} on {BOARD} is in flight or was interrupted',
                          '1 journal entries', 'none', 'a-9'),
                         tuple(rows[2][name] for name in ('reason', 'observed', 'allowed',
                                                          'attempt_id')))
        self.assertEqual(['pass', 'not run'], [found['verdict'] for found in boards])
        # An entry on another board holds no row of this policy.
        self.assertEqual('pass', judged(journal=[{'attempt_id': 'b', 'suite': RUN,
                                                  'board': 'ra8p1'}])[0])

    def test_changed_package_digest_gives_not_run(self):
        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp) / 'a.json', Path(tmp) / 'b.json'
            first.write_text(json.dumps(CANDIDATE))
            changed = copy.deepcopy(CANDIDATE)
            changed['packages']['org.tikuos.edit']['sha256'] = 'e2'
            second.write_text(json.dumps(changed))
            candidate, ident = gate.load_candidate(str(first))
            self.assertEqual((CANDIDATE, hashlib.sha256(first.read_bytes()).hexdigest()),
                             (candidate, ident))
            records = passing()
            for made in records:
                if 'candidate_id' in made.get('provenance', {}):
                    made['provenance']['candidate_id'] = ident
            self.assertEqual('pass', judged(records, candidate, ident)[0])
            other, other_id = gate.load_candidate(str(second))
            self.assertNotEqual(ident, other_id)
            verdict, _boards, rows = judged(records, other, other_id)
            self.assertEqual('not run', verdict)
            self.assertEqual(['pass', 'pass', 'not run', 'not run', 'not run', 'pass'],
                             [found['verdict'] for found in rows])
            self.assertEqual(('no attempt recorded for this candidate', None),
                             (rows[2]['reason'], rows[2]['attempt_id']))
            self.assertEqual(f'not run: {BOARD}/{PROFILE}/{RUN}/full: no attempt recorded for '
                             f'this candidate (observed no attempt, allowed one attempt)',
                             gate.line(rows[2]))

    def test_new_screen_reference_without_a_run_gives_not_run(self):
        references = dict(REFERENCES, radar='a-new-reference-digest')
        verdict, _boards, rows = judged(references=references)
        self.assertEqual('not run', verdict)
        found = row(rows, SCREENS)
        self.assertEqual(('not run', 'radar was compared with a reference that is not the '
                          'current one', 'radar-digest', 'a-new-refere'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))
        gone = dict(REFERENCES)
        del gone['menu']
        found = row(judged(references=gone)[2], SCREENS)
        self.assertEqual(('not run', 'menu has no reference', 'no reference',
                          'a reviewed reference'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))

    def test_modified_checkout_gives_fail(self):
        for name in ('tikusurface', 'tikusurface_widgets'):
            for suite in (HOST, RUN):
                made = record(suite)
                next(entry for entry in made['repos'] if entry['name'] == name)['dirty'] = True
                verdict, _boards, rows = judged(without(suite, made))
                found = row(rows, suite)
                self.assertEqual(('fail', 'fail', f'the {name} checkout was modified', 'modified',
                                  'unmodified'),
                                 (verdict, found['verdict'], found['reason'], found['observed'],
                                  found['allowed']))
                self.assertEqual(1, gate.exit_status(verdict))
        made = record(RUN)
        made['repos'][1]['dirty'] = None
        found = row(judged(without(RUN, made))[2], RUN)
        self.assertEqual(('not run', 'the state of the stomme checkout is not recorded'),
                         (found['verdict'], found['reason']))


class SelectionTests(unittest.TestCase):
    def test_runs_that_are_not_evidence_are_not_selected(self):
        for changed in ({'run_kind': 'expect-fail'}, {'run_kind': 'selected'},
                        {'select': ['drag']}, {'config': {'hermetic': False}},
                        {'board': 'ra8p1'}, {'suite': BENCH}, {'ts': 'yesterday'}, {'ts': None},
                        {'provenance': {'candidate_id': 'd' * 64}}, {'provenance': None}):
            with self.subTest(changed=changed):
                found = row(judged(without(RUN, record(RUN, 3),
                                           failed(RUN, 'drag', 1, **changed)))[2], RUN)
                self.assertEqual(('pass', f'{RUN}-3'), (found['verdict'], found['attempt_id']))
        for changed in ({'run_kind': 'full'}, {'run_kind': 'benchmark'}, {'select': []},
                        {'config': {}}, {'config': None}):
            with self.subTest(changed=changed):
                found = row(judged(without(RUN, record(RUN, 3),
                                           failed(RUN, 'drag', 1, **changed)))[2], RUN)
                self.assertEqual('fail', found['verdict'])

    def test_latest_attempt_is_by_start_time(self):
        late = failed(RUN, 'radar', 1, ts='2026-12-21T12:30:00+01:00')
        early = record(RUN, 2, ts='2026-12-21T11:00:00+00:00')
        for order in ((late, early), (early, late)):
            found = row(judged(without(RUN, *order))[2], RUN)
            self.assertEqual(('fail', 'radar failed: radar went wrong'),
                             (found['verdict'], found['reason']))
        # A start without an offset is UTC; of two equal starts the later line.
        bare = failed(RUN, 'apps', ts='2026-12-21T11:45:00', attempt_id='bare')
        found = row(judged(without(RUN, early, bare))[2], RUN)
        self.assertEqual(('fail', 'bare'), (found['verdict'], found['attempt_id']))
        first, second = record(RUN, 1, attempt_id='first'), failed(RUN, 'apps', 1)
        self.assertEqual('fail', row(judged(without(RUN, first, second))[2], RUN)['verdict'])
        self.assertEqual('first', row(judged(without(RUN, second, first))[2],
                                      RUN)['attempt_id'])
        # Without an attempt id the start time names the attempt.
        plain = record(RUN, 1)
        del plain['attempt_id']
        self.assertEqual(plain['ts'], row(judged(without(RUN, plain))[2], RUN)['attempt_id'])

    def test_size_matches_by_files_and_host_by_revisions(self):
        other = record(SIZE, provenance={'files': {'worker.bin': 'aa', 'assets.bin': 'zz'}})
        found = row(judged(without(SIZE, other))[2], SIZE)
        self.assertEqual(('not run', 'no attempt recorded for this candidate'),
                         (found['verdict'], found['reason']))
        for name in ('tikusurface', 'stomme', 'tikusurface_apps', 'tikusurface_widgets',
                     'tikukits'):
            made = record(HOST)
            next(entry for entry in made['repos'] if entry['name'] == name)['revision'] = 'x9'
            self.assertEqual('not run', row(judged(without(HOST, made))[2], HOST)['verdict'],
                             name)
            made = record(HOST, repos=[entry for entry in record(HOST)['repos']
                                       if entry['name'] != name])
            self.assertEqual('not run', row(judged(without(HOST, made))[2], HOST)['verdict'],
                             name)
        candidate = copy.deepcopy(CANDIDATE)
        del candidate['repositories']['widgets']
        self.assertEqual('not run', row(judged(candidate=candidate)[2], HOST)['verdict'])
        # A board row takes a bench checkout at any revision.
        moved = record(RUN)
        moved['repos'][0]['revision'] = 'later'
        self.assertEqual('pass', row(judged(without(RUN, moved))[2], RUN)['verdict'])

    def test_candidate_of_another_profile_is_not_run(self):
        candidate = dict(CANDIDATE, profile='desktop')
        verdict, _boards, rows = judged(candidate=candidate)
        self.assertEqual(['pass', 'not run', 'not run', 'not run', 'not run', 'pass'],
                         [found['verdict'] for found in rows])
        self.assertEqual(('the candidate is of profile desktop', 'desktop', PROFILE),
                         (rows[1]['reason'], rows[1]['observed'], rows[1]['allowed']))
        self.assertEqual('not run', verdict)


class JudgingTests(unittest.TestCase):
    def one(self, suite, made, **changed):
        return row(judged(without(suite, *made), **changed)[2], suite)

    def test_what_fails_an_attempt(self):
        for changed, reason, observed in (
                ({'rc': 1}, 'the attempt ended with exit status 1 and 0 failed assertions',
                 'exit 1'),
                ({'rc': None}, 'the attempt ended with exit status None and 0 failed assertions',
                 'exit None'),
                ({'summary': {'fail': 2}},
                 'the attempt ended with exit status 0 and 2 failed assertions', 'exit 0'),
                ({'blocked_categories': ['apps', 'radar']}, 'apps, radar blocked',
                 'apps, radar blocked'),
                ({'cleanup_ok': False}, 'the board was not left as the attempt found it',
                 'cleanup_ok false')):
            with self.subTest(changed=changed):
                found = self.one(RUN, [record(RUN, **changed)])
                self.assertEqual(('fail', reason, observed),
                                 (found['verdict'], found['reason'], found['observed']))
        bare = self.one(RUN, [record(RUN, rc=1, summary={})])
        self.assertEqual('the attempt ended with exit status 1 and 0 failed assertions',
                         bare['reason'])
        self.assertEqual('pass', self.one(RUN, [record(RUN, summary={})])['verdict'])
        self.assertEqual('pass', self.one(RUN, [record(RUN, summary=None)])['verdict'])
        both = failed(RUN, 'drag', failed_categories=['drag', 'radar'], results=[])
        found = self.one(RUN, [both])
        self.assertEqual(('drag failed', 'drag, radar failed'),
                         (found['reason'], found['observed']))
        said = failed(RUN, 'drag', results=[
            {'status': 'PASS', 'group': 'drag', 'desc': 'a pass'},
            {'status': 'FAIL', 'group': 'radar', 'desc': 'another group'},
            {'status': 'FAIL', 'group': 'drag', 'desc': 'the first'},
            {'status': 'FAIL', 'group': 'drag', 'desc': 'the second'}])
        self.assertEqual('drag failed: the first', self.one(RUN, [said])['reason'])
        # A record of a host suite has no cleanup_ok and loses nothing by it.
        self.assertNotIn('cleanup_ok', record(HOST))

    def test_what_leaves_an_attempt_not_run(self):
        for changed, reason, observed, allowed in (
                ({'summary': {'fail': 0, 'skip': 2, 'fixture': 1}}, '3 checks were skipped',
                 '3 skipped', 'no skip'),
                ({'summary': {'fixture': 1}}, '1 checks were skipped', '1 skipped', 'no skip'),
                ({'completed_categories': ['inventory', 'input', 'apps', 'radar', 'drag',
                                           'workload-drag', 'workload-modes', 'restore']},
                 'workload-weather, workload-news did not run', '2 categories absent',
                 'every required category'),
                ({'completed_categories': None}, None, '10 categories absent',
                 'every required category')):
            with self.subTest(changed=changed):
                found = self.one(RUN, [record(RUN, **changed)])
                self.assertEqual(('not run', observed, allowed),
                                 (found['verdict'], found['observed'], found['allowed']))
                if reason:
                    self.assertEqual(reason, found['reason'])
        old = self.one(RUN, [record(RUN, 168.6)])
        self.assertEqual(('not run', 'the attempt is 169 hours old', '169 h', '168 h'),
                         (old['verdict'], old['reason'], old['observed'], old['allowed']))
        self.assertEqual('pass', self.one(RUN, [record(RUN, 168)])['verdict'])
        self.assertEqual('not run', self.one(RUN, [record(RUN, 168.03)])['verdict'])
        self.assertEqual('pass', self.one(RUN, [record(RUN, 200)],
                                          now=NOW - timedelta(hours=40))['verdict'])
        # A failure outranks what leaves the attempt not run, whatever their order.
        both = failed(RUN, 'drag', 300, summary={'fail': 1, 'skip': 4})
        self.assertEqual(('fail', 'drag failed: drag went wrong'),
                         tuple(self.one(RUN, [both])[name] for name in ('verdict', 'reason')))
        late = record(RUN, 300, cleanup_ok=False)
        self.assertEqual('fail', self.one(RUN, [late])['verdict'])

    def test_timed_row_needs_attempts_in_a_row_inside_the_budgets(self):
        slow = {'press.view_button.input_us': {'samples': [5000, 182369], 'unit': 'us'},
                'press.unlisted.input_us': {'samples': [900000], 'unit': 'us'}}
        found = self.one(BENCH, [record(BENCH, 3), record(BENCH, 2), record(BENCH, 1, bench=slow)])
        self.assertEqual(('fail', 'press.view_button.input_us: max=182369 us, ceiling: 100000',
                          'max=182369 us, ceiling: 100000', 'inside its budget'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))
        # Of two metrics over, the first by name is the reason.
        two = {'press.b.input_us': {'samples': [9], 'unit': 'us'},
               'press.a.input_us': {'samples': [8], 'unit': 'us'}}
        limits = {'press.a.input_us': {'ceiling': 1}, 'press.b.input_us': {'ceiling': 1}}
        found = row(judged(without(BENCH, record(BENCH, bench=two)), budgets=limits)[2], BENCH)
        self.assertEqual('press.a.input_us: max=8 us, ceiling: 1', found['reason'])
        # The budgets in force now judge the samples an attempt recorded.
        tight = {'press.view_button.input_us': {'ceiling': 5500}}
        self.assertEqual('fail', row(judged(budgets=tight)[2], BENCH)['verdict'])
        for made, clean in (([record(BENCH, 1)], 1), ([record(BENCH, 2), record(BENCH, 1)], 2),
                            ([record(BENCH, 4), record(BENCH, 3, bench=slow), record(BENCH, 2),
                              record(BENCH, 1)], 2),
                            ([record(BENCH, 4), failed(BENCH, 'keys', 3), record(BENCH, 2),
                              record(BENCH, 1)], 2),
                            ([record(BENCH, 3), record(BENCH, 2, rc=1), record(BENCH, 1)], 1)):
            found = self.one(BENCH, made)
            self.assertEqual(('not run', f'{clean} of 3 consecutive attempts without a breach',
                              f'{clean} attempts', '3 attempts', f'{BENCH}-1'),
                             (found['verdict'], found['reason'], found['observed'],
                              found['allowed'], found['attempt_id']))
        four = [record(BENCH, 4, bench=slow), record(BENCH, 3), record(BENCH, 2), record(BENCH, 1)]
        self.assertEqual('pass', self.one(BENCH, four)['verdict'])
        # Attempts made for another candidate do not count.
        other = record(BENCH, 2, provenance={'candidate_id': 'd' * 64})
        self.assertEqual('2 of 3 consecutive attempts without a breach',
                         self.one(BENCH, [record(BENCH, 3), other, record(BENCH, 1)])['reason'])
        # A timed row that names no count needs the selected attempt alone.
        held = policy()
        del held['rows'][3]['consecutive']
        alone = gate.judge(held, CANDIDATE, ID, evidence(without(BENCH, record(BENCH))), NOW)
        self.assertEqual('pass', row(alone[2], BENCH)['verdict'])
        none = gate.judge(held, CANDIDATE, ID,
                          evidence(without(BENCH, record(BENCH, bench=slow))), NOW)
        self.assertEqual('fail', row(none[2], BENCH)['verdict'])

    def test_screens_row_compares_each_state_with_the_current_reference(self):
        made = record(SCREENS)
        made['category_results'][3]['detail'] = {'state': 'radar', 'match': False,
                                                 'sha256': 'what-the-panel-showed'}
        found = self.one(SCREENS, [made])
        self.assertEqual(('fail', 'radar differs from its reference', 'what-the-pan',
                          'radar-digest'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))
        made = record(SCREENS)
        made['category_results'][1]['detail'] = {}
        found = self.one(SCREENS, [made])
        self.assertEqual(('fail', 'rest differs from its reference', 'None'),
                         (found['verdict'], found['reason'], found['observed']))
        made = record(SCREENS, category_results=None)
        self.assertEqual('fail', self.one(SCREENS, [made])['verdict'])
        # The inventory has no reference and no digest and is not compared.
        self.assertEqual('pass', self.one(SCREENS, [record(SCREENS)])['verdict'])
        # A references row is the only one that reads them.
        self.assertEqual('pass', self.one(RUN, [record(RUN)], references={})['verdict'])

    def test_look_row_takes_each_state_judged_in_the_current_reference(self):
        self.assertEqual('pass', self.one(LOOK, [record(LOOK)])['verdict'])
        made = record(LOOK)
        made['category_results'][2]['sha256'] = 'an-older-picture'
        found = self.one(LOOK, [made])
        self.assertEqual(('not run', 'radar was judged in a picture that is not the current '
                          'reference', 'an-older-pic', 'radar-digest'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))
        made = record(LOOK)
        del made['category_results'][1]['sha256']
        found = self.one(LOOK, [made])
        self.assertEqual(('not run', 'forecast was judged in a picture that is not the current '
                          'reference', 'None', 'forecast-dig'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))
        self.assertEqual('not run',
                         self.one(LOOK, [record(LOOK, category_results=None)])['verdict'])
        # A state judged in a picture whose reference is no longer held.
        fewer = {state: digest for state, digest in REFERENCES.items() if state != 'menu'}
        found = self.one(LOOK, [record(LOOK)], references=fewer)
        self.assertEqual(('not run', 'menu has no reference', 'no reference',
                          'a reviewed reference'),
                         (found['verdict'], found['reason'], found['observed'], found['allowed']))
        # A broken rule fails the row, in the current picture too.
        found = self.one(LOOK, [failed(LOOK, 'news')])
        self.assertEqual(('fail', 'news failed: news went wrong'),
                         (found['verdict'], found['reason']))
        # The row of the screens is not judged by these digests.
        made = record(SCREENS)
        for result in made['category_results']:
            result['sha256'] = 'an-older-picture'
        self.assertEqual('pass', self.one(SCREENS, [made])['verdict'])

    def test_look_matches_by_the_board_of_its_pictures(self):
        for provenance in ({'board': 'ek_ra8p1'}, {}, None):
            found = self.one(LOOK, [record(LOOK, provenance=provenance)])
            self.assertEqual(('not run', 'no attempt recorded for this candidate'),
                             (found['verdict'], found['reason']), provenance)
        # The revisions of the bench that judged the pictures are not the
        # candidate's to match.
        made = record(LOOK)
        made['repos'][0]['revision'] = 'x9'
        self.assertEqual('pass', self.one(LOOK, [made])['verdict'])

    def test_recovery_pending_fails_its_board_before_anything_else(self):
        marks = {BOARD: {'defect': 'surface-drag-jump', 'ts': 'x'}}
        verdict, boards, rows = judged(marks=marks, journal=[{'attempt_id': 'a', 'suite': RUN,
                                                              'board': BOARD}])
        self.assertEqual('fail', verdict)
        self.assertEqual(['pass', 'pass', 'fail', 'fail', 'fail', 'pass'],
                         [found['verdict'] for found in rows])
        self.assertEqual((f'recovery pending: {BOARD} holds firmware built with '
                          'surface-drag-jump', 'marked', 'no mark', None),
                         tuple(rows[2][name] for name in ('reason', 'observed', 'allowed',
                                                          'attempt_id')))
        self.assertEqual((BOARD, RUN), (boards[1]['board'], boards[1]['suite']))
        self.assertEqual('pass', judged(marks={'ra8p1': {'defect': 'd'}})[0])
        self.assertEqual('fail', judged([], marks=marks)[0])

    def test_category_without_a_current_proof_is_unproven(self):
        unproven = {'tikusurface-host:tikuos', 'tikusurface-host:check',
                    'tikusurface-seeded:tikusurface-run/drag', 'tikusurface-size:assets.bin'}
        verdict, _boards, rows = judged(unproven=unproven)
        self.assertEqual('not run', verdict)
        self.assertEqual(['not run', 'pass', 'not run', 'pass', 'pass', 'pass'],
                         [found['verdict'] for found in rows])
        self.assertEqual(('unproven: no current seen-failing proof of tikusurface-host:check, '
                          'tikusurface-host:tikuos', '2 unproven', 'a proof of each'),
                         (rows[0]['reason'], rows[0]['observed'], rows[0]['allowed']))
        made = failed(RUN, 'drag')
        self.assertEqual('fail', row(judged(without(RUN, made), unproven=unproven)[2],
                                     RUN)['verdict'])
        held = policy()
        held['rows'][0]['proofs'].reverse()
        named = gate.judge(held, CANDIDATE, ID, evidence(unproven=unproven), NOW)[2][0]
        self.assertEqual('unproven: no current seen-failing proof of tikusurface-host:check, '
                         'tikusurface-host:tikuos', named['reason'])

    def test_fail_outranks_not_run_and_the_first_such_row_decides_a_board(self):
        records = without(RUN, failed(RUN, 'apps'))
        records = [made for made in records if made['suite'] != SIZE]
        made = record(SCREENS)
        made['repos'][0]['dirty'] = True
        records = [r for r in records if r['suite'] != SCREENS] + [made]
        verdict, boards, rows = judged(records, unproven={'tikusurface-seeded:tikusurface-bench/press'})
        self.assertEqual(['pass', 'not run', 'fail', 'not run', 'fail', 'pass'],
                         [found['verdict'] for found in rows])
        self.assertEqual('fail', verdict)
        self.assertEqual([('host', SIZE, 'not run'), (BOARD, RUN, 'fail')],
                         [(found['board'], found['suite'], found['verdict']) for found in boards])
        self.assertEqual((0, 1, 1), tuple(gate.exit_status(v) for v in
                                          ('pass', 'fail', 'not run')))
        self.assertEqual('not run', judged([])[0])
        self.assertEqual(['no attempt recorded for this candidate'] * 6,
                         [found['reason'] for found in judged([])[2]])


class FileTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def refused(self, call, *said):
        with self.assertRaises(gate.GateError) as caught:
            call()
        for part in said:
            self.assertIn(part, str(caught.exception))

    def test_candidate_manifest_is_read_with_the_digest_of_its_bytes(self):
        path = self.dir / 'candidate.json'
        path.write_text(json.dumps(CANDIDATE, indent=1) + '\n')
        candidate, ident = gate.load_candidate(str(path))
        self.assertEqual((CANDIDATE, hashlib.sha256(path.read_bytes()).hexdigest()),
                         (candidate, ident))
        for name in ('board', 'profile', 'files', 'repositories'):
            made = dict(CANDIDATE)
            del made[name]
            path.write_text(json.dumps(made))
            self.refused(lambda: gate.load_candidate(str(path)), 'candidate manifest',
                         'no board, profile, files or repositories')
            path.write_text(json.dumps(dict(CANDIDATE, **{name: 7})))
            self.refused(lambda: gate.load_candidate(str(path)), 'no board, profile')
        path.write_text('[1]')
        self.refused(lambda: gate.load_candidate(str(path)), 'no board, profile')
        self.refused(lambda: gate.load_candidate(str(self.dir / 'none.json')),
                     'candidate manifest', 'none.json')

    def test_ledger_is_read_line_by_line(self):
        path = self.dir / 'runs.jsonl'
        self.assertEqual([], gate.load_records(str(path)))
        path.write_text('{"suite": "a"}\n\n  \n{"suite": "b"}\n')
        self.assertEqual([{'suite': 'a'}, {'suite': 'b'}], gate.load_records(str(path)))
        path.write_text('{"suite": "a"}\n{"suite"\n')
        self.refused(lambda: gate.load_records(str(path)), 'ledger', 'line 2')
        path.write_text('{"suite": "a"}\n\n[]\n')
        self.refused(lambda: gate.load_records(str(path)), 'line 3 is not a record')
        self.refused(lambda: gate.load_records(str(self.dir)), 'ledger')

    def test_journal_holds_the_entries_of_unfinished_attempts(self):
        directory = self.dir / 'attempts'
        self.assertEqual([], gate.load_journal(str(directory)))
        directory.mkdir()
        self.assertEqual([], gate.load_journal(str(directory)))
        (directory / 'b.json').write_text('{"attempt_id": "b"}')
        (directory / 'a.json').write_text('{"attempt_id": "a"}')
        (directory / 'c.json.tmp').write_text('{')
        self.assertEqual([{'attempt_id': 'a'}, {'attempt_id': 'b'}],
                         gate.load_journal(str(directory)))
        with mock.patch.object(gate.os, 'listdir', return_value=['b.json', 'x.txt', 'a.json']):
            self.assertEqual([{'attempt_id': 'a'}, {'attempt_id': 'b'}],
                             gate.load_journal(str(directory)))
        (directory / 'd.json').write_text('[]')
        self.refused(lambda: gate.load_journal(str(directory)), 'attempt journal', 'd.json',
                     'not an entry')
        (directory / 'd.json').write_text('{')
        self.refused(lambda: gate.load_journal(str(directory)), 'attempt journal', 'd.json')
        self.refused(lambda: gate.load_journal(str(directory / 'a.json')), 'attempt journal')

    def test_marks_and_references_are_read_by_name(self):
        path = self.dir / 'board_state.json'
        self.assertEqual({}, gate.load_marks(str(path)))
        path.write_text(json.dumps({BOARD: {'defect': 'd'}}))
        self.assertEqual({BOARD: {'defect': 'd'}}, gate.load_marks(str(path)))
        path.write_text('[]')
        self.refused(lambda: gate.load_marks(str(path)), 'not a table of boards')
        path.write_text('{')
        self.refused(lambda: gate.load_marks(str(path)), 'board marks')
        references = self.dir / 'references'
        self.assertEqual({}, gate.load_references(str(references)))
        references.mkdir()
        (references / 'rest.json').write_text('{"sha256": "aa", "masks": []}')
        (references / 'menu.json').write_text('{"sha256": "bb"}')
        (references / 'rest.png').write_bytes(b'png')
        self.assertEqual({'menu': 'bb', 'rest': 'aa'}, gate.load_references(str(references)))
        for text in ('{"sha256": 5}', '{}', '[]'):
            (references / 'news.json').write_text(text)
            self.refused(lambda: gate.load_references(str(references)), 'news.json',
                         'no sha256')
        self.refused(lambda: gate.load_references(str(references / 'rest.png')), 'references')
        shipped = gate.load_references(str(ROOT / 'bench/references' / BOARD))
        # The screens row asks for the inventory and then for each state
        # that has a reference.
        asked = row(policy()['rows'], SCREENS)['categories']
        self.assertEqual('inventory', asked[0])
        self.assertEqual(sorted(asked[1:]), sorted(shipped))
        self.assertEqual(48, len(shipped))
        self.assertLessEqual(set(STATES), set(shipped))
        self.assertTrue(all(len(digest) == 64 for digest in shipped.values()))


if __name__ == '__main__':
    unittest.main()
