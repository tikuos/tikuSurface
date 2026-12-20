#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_offline.py - Tests for the offline claim of a fixture check
#
# Runs the guard's readings at the arming and before the disarming, offline()
# of bench/run.py and the claim run() attaches to a check's record, against
# the scripted desktop of test_bench_news.py.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of the offline claim in bench/run.py and bench/driver.py."""
import importlib.util
from pathlib import Path
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_run_tests_offline_base',
                                              ROOT / 'tests/test_bench_news.py')
news = importlib.util.module_from_spec(spec)
spec.loader.exec_module(news)
base, run, driver = news.base, news.run, news.driver

COUNTER = '/sys/net/wifi/tx_frames'
WATCH = (run.NET_STATE, run.NET_GENERATION)
NO_COUNTER = ('the image has no sent-frame counter and the network read ready when the fixture '
              'was armed and ready before it was disarmed')


def reading(state='offline', link='8', **counters):
    return {run.NET_STATE: state, run.NET_GENERATION: link, **counters}


def armed(before, after, refused=0):
    return types.SimpleNamespace(armed_reading=before, disarmed_reading=after, refused=refused)


class ClaimTests(unittest.TestCase):
    def test_network_offline_at_both_readings_with_nothing_refused_is_proven(self):
        self.assertEqual({'proven': True, 'refused': 0, 'network': 'offline', 'reasons': []},
                         run.offline([armed(reading(), reading())], ()))

    def test_network_that_is_ready_is_not_proven_without_a_counter(self):
        claim = run.offline([armed(reading('ready'), reading('ready'))], ())
        self.assertEqual({'proven': False, 'refused': 0, 'network': 'ready',
                          'reasons': [NO_COUNTER]}, claim)

    def test_network_that_came_up_or_went_down_meanwhile_is_not_proven(self):
        for before, after in (('offline', 'ready'), ('ready', 'offline'), ('idle', 'idle')):
            claim = run.offline([armed(reading(before), reading(after))], ())
            self.assertFalse(claim['proven'])
            self.assertEqual([f'the image has no sent-frame counter and the network read {before} '
                              f'when the fixture was armed and {after} before it was disarmed'],
                             claim['reasons'])
            self.assertEqual(after, claim['network'])

    def test_link_generation_that_changed_while_offline_is_not_proven(self):
        claim = run.offline([armed(reading(link='8'), reading(link='9'))], ())
        self.assertEqual(['the image has no sent-frame counter and the link generation went from '
                          '8 to 9 with the fixture armed'], claim['reasons'])

    def test_refused_requests_are_counted_over_the_guards_and_unprove_the_claim(self):
        claim = run.offline([armed(reading(), reading(), 2), armed(reading(), reading(), 1)], ())
        self.assertEqual({'proven': False, 'refused': 3, 'network': 'offline',
                          'reasons': ['the fixture refused 3 requests for URLs its map lacks']},
                         claim)

    def test_equal_counters_prove_the_claim_with_the_network_ready(self):
        same = reading('ready', **{COUNTER: '41'})
        self.assertEqual({'proven': True, 'refused': 0, 'network': 'ready', 'reasons': []},
                         run.offline([armed(same, dict(same))], (COUNTER,)))

    def test_counter_that_moved_under_one_guard_is_named(self):
        still = armed(reading(**{COUNTER: '41'}), reading(**{COUNTER: '41'}))
        moved = armed(reading(**{COUNTER: '41'}), reading(**{COUNTER: '44'}))
        claim = run.offline([still, moved], (COUNTER,))
        self.assertEqual({'proven': False, 'refused': 0, 'network': 'offline',
                          'reasons': [f'frames were sent: {COUNTER} went from 41 to 44']}, claim)

    def test_p4x_has_no_counter_and_the_claim_reads_the_network_managers_nodes(self):
        self.assertEqual((), run.SENT_FRAMES['p4x_function_ev'])
        # The network manager's state, which reads offline with every transport
        # stopped, and the count of its links.
        self.assertEqual(('/sys/net/state', '/sys/net/generation'),
                         (run.NET_STATE, run.NET_GENERATION))


class GuardTests(unittest.TestCase):
    def setUp(self):
        self.d = d = news.NewsDesk()
        d.installed[run.FIXTURE_PACKAGE] = '00' * 8
        self.guard = driver.DesktopGuard(d.drv, installer=d, private=run.PRIVATE, watch=WATCH)

    def test_watched_nodes_are_read_at_the_arming_and_before_the_disarming(self):
        d = self.d
        with self.guard as guard:
            self.assertIsNone(guard.armed_reading)
            d.link = 7
            guard.arm(run.FIXTURE_PACKAGE)
            self.assertEqual(reading('ready', '7'), guard.armed_reading)
            self.assertIsNone(guard.refused)
            d.net, d.link, d.stray = 'offline', 9, 2
        self.assertEqual(reading('offline', '9'), guard.disarmed_reading)
        self.assertEqual(2, guard.refused)
        lines = d.board.executed
        arming = next(n for n, line in enumerate(lines) if 'fixture=arm:' in line)
        disarming = next(n for n, line in enumerate(lines) if 'fixture=off' in line)
        reads = [n for n, line in enumerate(lines) if line == f'read {run.NET_STATE}']
        self.assertEqual(2, len(reads))
        self.assertLess(reads[0], arming)
        self.assertLess(arming, reads[1])
        self.assertLess(reads[1], disarming)
        self.assertLess(lines.index(f'read {run.FIXTURE}'), disarming)
        self.assertIsNone(d.armed)

    def test_guard_that_arms_nothing_reads_nothing(self):
        with self.guard as guard:
            pass
        self.assertEqual((None, None, None),
                         (guard.armed_reading, guard.disarmed_reading, guard.refused))
        self.assertNotIn(f'read {run.NET_STATE}', self.d.board.executed)
        self.assertNotIn(f'read {run.FIXTURE}', self.d.board.executed)

    def test_guard_without_watched_nodes_still_counts_the_refused(self):
        d = self.d
        with d.guard(()) as guard:
            guard.arm(run.FIXTURE_PACKAGE)
            d.stray = 4
        self.assertEqual(({}, {}, 4),
                         (guard.armed_reading, guard.disarmed_reading, guard.refused))

    def test_fixture_record_without_the_count_is_a_cleanup_problem_and_is_still_disarmed(self):
        d = self.d
        d.board.nodes[run.FIXTURE] = 'schema=1 state=armed package=tsb-fixtures served=0\n'
        with self.assertRaisesRegex(driver.CleanupError,
                                    'read the fixture counts: .*without a refused count'):
            with self.guard as guard:
                guard.arm(run.FIXTURE_PACKAGE)
        self.assertIsNone(d.armed)
        self.assertIsNone(guard.refused)


class SuiteTests(unittest.TestCase):
    def claim(self, d, key='workload-news'):
        results, clean = run.run(d.drv, d, [key], base.CANDIDATE, base.BUNDLE)
        self.assertEqual((key, 'passed', True), (results[1]['key'], results[1]['status'], clean))
        return results[1]['detail']

    def test_passed_fixture_check_carries_the_claim_of_this_board(self):
        detail = self.claim(news.NewsDesk())
        self.assertEqual({'proven': False, 'refused': 0, 'network': 'ready',
                          'reasons': [NO_COUNTER]}, detail['offline'])
        self.assertEqual(97, detail['shift'])

    def test_board_with_its_network_offline_proves_the_claim(self):
        d = news.NewsDesk()
        d.net = 'offline'
        self.assertEqual({'proven': True, 'refused': 0, 'network': 'offline', 'reasons': []},
                         self.claim(d)['offline'])

    def test_request_another_widget_had_refused_unproves_it(self):
        d = news.NewsDesk()
        d.net, d.stray = 'offline', 1
        self.assertEqual(['the fixture refused 1 requests for URLs its map lacks'],
                         self.claim(d)['offline']['reasons'])

    def test_counter_of_the_board_is_read_and_decides(self):
        d = news.NewsDesk()
        d.board.nodes[COUNTER] = '500\n'
        with mock.patch.dict(run.SENT_FRAMES, {'p4x_function_ev': (COUNTER,)}):
            self.assertEqual({'proven': True, 'refused': 0, 'network': 'ready', 'reasons': []},
                             self.claim(d)['offline'])
            d = news.NewsDesk()
            sent = iter(range(500, 600))
            d.board.nodes[COUNTER] = lambda: f'{next(sent)}\n'
            self.assertEqual([f'frames were sent: {COUNTER} went from 500 to 501'],
                             self.claim(d)['offline']['reasons'])

    def test_radar_carries_the_claim_and_restore_and_drag_do_not(self):
        self.assertIn('offline', self.claim(news.NewsDesk(), 'radar'))
        self.assertEqual(['fixture', 'packages', 'radar', 'settings', 'windows'],
                         self.claim(news.NewsDesk(), 'restore'))
        self.assertNotIn('offline', self.claim(news.NewsDesk(), 'drag'))

    def test_failed_check_carries_no_claim(self):
        d = news.NewsDesk()
        d.no_anchor = True
        results, clean = run.run(d.drv, d, ['workload-news'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual('failed', results[1]['status'])
        self.assertIsInstance(results[1]['detail'], str)
        self.assertTrue(clean)


if __name__ == '__main__':
    unittest.main()
