#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_bench_news.py - Tests for the News workload
#
# Runs news_reading() of bench/run.py against the scripted desktop of
# test_bench_run.py with a News reader: its window, its reading record, an
# article that scrolls with a drag and a photo the fixture holds.
#
# SPDX-License-Identifier: Apache-2.0

"""Tests of news_reading() in bench/run.py against a scripted desktop."""
import importlib.util
from pathlib import Path
import re
import struct
import unittest
from unittest import mock
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('surface_bench_run_tests_news_base',
                                              ROOT / 'tests/test_bench_run.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
run, driver = base.run, base.driver

READER = (97, 29, 830, 511)
POINT = (READER[0] + READER[2] - 150, READER[1] + READER[3] - 110)
LINE = 22
# The rows of the article above its photo, and the rows the photo's place
# takes while the photo loads and once it is there.
HEAD, LOADING, PHOTO = 65, 148, 245
VIEW = 440
STATUS = '20 stories · 15:55'


class NewsDesk(base.Desktop):
    """The scripted desktop with a News reader.

    A launch of ``news`` opens the reader's window, focused and above the
    others.  ``parse_reads`` reads of the reading record later the first
    article is shown at ``scroll_y`` 0 and the feed and the photo have been
    asked of the armed fixture; the photo loads until its tag is released
    and is ready ``photo_reads`` reads after that, and the article is laid
    out with it ``layout_reads`` reads later.  The article is a headline,
    the photo's place and ``lines`` lines of LINE rows.  A photo that
    arrives with its place above the view moves ``scroll_y`` by the rows the
    place grows.  A press in the article and a move of more than 6 rows
    scroll it by the pointer's travel, between 0 and the end; with ``lag``
    the record shows the ``scroll_y`` of before a move for that many reads.  The reader holds 300000 bytes while open.  The News
    widget's status reads STATUS; with ``shared`` the reader's feed
    replaces the widget's, and a write to the reload node changes the
    status.  The attributes named after a fault switch one behaviour to a
    faulty one.
    """

    def __init__(self):
        super().__init__()
        self.reader = None
        self.next_id = 20
        self.launches = 0
        self.place = READER
        self.article = -1
        self.scroll = 0
        self.photo = 'idle'
        self.photo_h = 0
        self.slot = LOADING
        self.lines = 60
        self.parse_reads = 2
        self.photo_reads = 2
        self.layout_reads = 2
        self.countdown_news = self.countdown_photo = self.countdown_layout = 0
        self.grab = None
        self.dragged = False
        self.show = []
        self.status = STATUS
        self.reloads = []
        self.closing = None
        for name in ('no_anchor', 'no_photo', 'photo_error', 'early_photo', 'short_first',
                     'slip', 'no_scroll', 'flat', 'uncounted', 'cached', 'leak', 'wrong_title',
                     'late_article', 'creep', 'second_frame', 'second_photo', 'fade_at',
                     'shared', 'deaf_widget', 'lag', 'open_scrolled', 'slow_close',
                     'lost_release', 'no_window', 'other_article', 'photo_at_open',
                     'second_error', 'ghost', 'nudge', 'leap'):
            setattr(self, name, None)
        self.slipped = self.crept = self.leapt = self.dying = False
        nodes = self.board.nodes
        nodes[run.NEWS_STATE] = self.news_state
        nodes[run.NEWS_STATUS] = lambda: self.status + '\n'
        self.board.on_write[run.NEWS_RELOAD] = self.on_reload
        for wid in range(20, 26):
            self.board.on_write[f'/surface/windows/{wid}/close'] = (
                lambda value, wid=str(wid): self.close(wid))

    # The article
    def body(self):
        return HEAD + self.slot

    def limit(self):
        end = self.body() + self.lines * LINE + 36 - VIEW
        if self.short_first and self.launches == 1:
            end -= self.short_first
        return max(end + (30 if self.crept else 0), 0)

    def anchor(self, scroll):
        tops = [33] + [self.body() + n * LINE for n in range(self.lines)]
        return next((n, 18 + top - scroll) for n, top in enumerate(tops)
                    if 18 + top - scroll + LINE > 0)

    def arrive(self):
        """The photo is decoded."""
        if self.photo_error or (self.second_error and self.launches == 2):
            self.photo = 'error'
            return
        self.photo = 'ready'
        self.countdown_layout = self.layout_reads

    def lay_out(self):
        """The article takes the photo into its layout."""
        self.photo_h = 200 if self.second_photo and self.launches == 2 else 225
        if self.flat and self.launches == 1:
            return
        grown = PHOTO - self.slot
        self.slot = PHOTO
        if self.scroll >= 18 + HEAD + 132 and not self.no_anchor:
            if self.launches == 1:
                grown += self.nudge or 0
            self.scroll += grown
            if self.grab:
                self.grab = (self.grab[0], self.grab[1] + grown)

    def tick(self):
        """One read of the reading record further."""
        if self.closing is not None and self.clock() >= self.closing:
            self.closing = None
            self.shut()
        if self.reader is None or self.dying:
            return
        if self.article < 0:
            self.countdown_news -= 1
            if self.countdown_news > 0:
                return
            self.article = 1 if self.other_article else 0
            self.scroll = 40 if self.open_scrolled else 0
            self.photo, self.photo_h, self.slot = 'loading', 0, LOADING
            self.countdown_photo = self.photo_reads
            if not (self.cached and self.launches == 2):
                self.served += 2
            if self.shared:
                self.status = '3 stories · 16:02'
            if self.photo_at_open:
                self.photo, self.photo_h, self.slot = 'ready', 225, PHOTO
            return
        if self.countdown_layout:
            self.countdown_layout -= 1
            if not self.countdown_layout:
                self.lay_out()
        held = run.PHOTO_TAG not in self.released or (self.lost_release and self.launches == 2)
        if self.photo == 'loading' and not self.no_photo and (self.early_photo or not held):
            self.countdown_photo -= 1
            if self.countdown_photo <= 0:
                self.arrive()
        if self.fade_at is not None and self.scroll >= self.fade_at and self.photo == 'ready':
            self.photo_h = 0

    def news_state(self):
        self.tick()
        if self.reader is None and not self.late_article or self.article < 0:
            return ('schema=1 article=-1 scroll_y=0 anchor_line=-1 anchor_y=0 photo_state=idle '
                    'photo_h=0\n')
        scroll = self.show.pop(0) if self.show else self.scroll
        line, top = self.anchor(scroll)
        return (f'schema=1 article={self.article} scroll_y={scroll} anchor_line={line} '
                f'anchor_y={top} photo_state={self.photo} photo_h={self.photo_h}\n')

    def scroll_to(self, value):
        if self.no_scroll:
            return
        before = self.scroll
        self.scroll = max(0, min(value, self.limit()))
        if self.lag:
            self.show = [before] * self.lag

    # The window
    def memory(self):
        text = super().memory()
        if self.reader is None:
            return text
        head, _, live = text.rpartition('heap_live=')
        number, _, tail = live.partition(' ')
        return f'{head}heap_live={int(number) + 300000} {tail}'

    def on_launch(self, value):
        if value != 'news':
            return super().on_launch(value)
        if self.no_window:
            return None
        if self.reader is None:
            self.reader, self.next_id = str(self.next_id), self.next_id + 1
            self.launches += 1
            self.frames[self.reader] = (self.second_frame if self.second_frame
                                        and self.launches == 2 else self.place)
            self.titles[self.reader] = 'Reader' if self.wrong_title else run.NEWS_TITLE
            self.order.append(self.reader)
            self.article, self.countdown_news = -1, self.parse_reads
            self.show, self.grab, self.dying = [], None, False
        self.focus = self.reader
        return None

    def shut(self):
        wid, self.reader = self.reader, None
        self.frames.pop(wid, None)
        self.order.remove(wid)
        self.focus = '7' if '7' in self.frames else None
        self.heap += self.leak or 0
        if not self.late_article:
            self.article = -1

    def close(self, wid):
        if wid != self.reader:
            return super().close(wid)
        if self.ghost:
            # The article is gone and the window stays listed for a while.
            if not self.dying:
                self.closing = self.clock() + self.ghost
            self.article, self.dying = -1, True
        elif self.slow_close:
            self.closing = self.clock() + self.slow_close
        else:
            self.shut()
        return None

    def windows(self):
        self.tick_close()
        return super().windows()

    def tick_close(self):
        if self.closing is not None and self.clock() >= self.closing:
            self.closing = None
            self.shut()

    def in_article(self, px, py):
        if self.reader is None:
            return False
        x, y, w, h = self.frames[self.reader]
        return (x + 335 <= px < x + w - 24 and y + 45 <= py < y + h - 24
                and not self.covered(self.reader, px, py))

    def on_control(self, value):
        verb, _, rest = value.partition('=')
        if verb in ('down', 'move', 'up'):
            px, py = (int(v) for v in rest.split(','))
            if verb == 'down' and self.in_article(px, py):
                self.control.append(value)
                self.grab, self.dragged = (py, self.scroll), False
                if self.slip and self.scroll >= self.slip and not self.slipped:
                    self.grab, self.slipped = (py, self.scroll - 10), True
                if self.leap and self.scroll >= self.leap and not self.leapt:
                    self.grab, self.leapt = (py, self.scroll + 30), True
                return None
            if verb == 'move' and self.grab:
                self.control.append(value)
                travel = self.grab[0] - py
                self.dragged = self.dragged or abs(travel) > 6
                if self.dragged:
                    self.scroll_to(self.grab[1] + travel)
                return None
            if verb == 'up' and self.grab:
                self.control.append(value)
                self.grab = None
                if self.creep and self.scroll == self.limit():
                    self.crept = True
                return None
        return super().on_control(value)

    def fixture(self):
        text = super().fixture()
        return text.rpartition('released=')[0] + 'released=0\n' if self.uncounted else text

    def on_reload(self, value):
        self.reloads.append((value, self.armed))
        if not self.deaf_widget:
            self.status = 'Loading Top Stories...'
        return None


class NewsTests(unittest.TestCase):
    def setUp(self):
        self.d = NewsDesk()

    def go(self):
        with self.d.guard(()) as guard:
            return run.news_reading(self.d.drv, guard, base.BUNDLE)

    def restored(self):
        d = self.d
        self.assertIsNone(d.reader)
        self.assertIsNone(d.armed)
        self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)
        self.assertEqual(['4', '7'], d.stack())
        self.assertIsNone(d.grab)

    def fails(self, text, kind=run.CheckFailed):
        with self.assertRaisesRegex(kind, text) as raised:
            self.go()
        self.assertEqual([], getattr(raised.exception, '__notes__', []))
        self.restored()
        return str(raised.exception)

    def moves(self):
        return sum(value.startswith('down=') for value in self.d.control)

    def test_photo_that_arrives_on_the_way_leaves_the_reading_position(self):
        detail = self.go()
        end = HEAD + PHOTO + 60 * LINE + 36 - VIEW
        self.assertEqual({'frame': READER, 'released_at': 360, 'shift': PHOTO - LOADING,
                          'photo_h': 225, 'anchor': self.d.anchor(360 + PHOTO - LOADING),
                          'end': end}, {key: detail[key] for key in (
                              'frame', 'released_at', 'shift', 'photo_h', 'anchor', 'end')})
        self.assertEqual(detail['heap_before'], detail['heap_after'])
        # 457 to the end at 1226: six whole moves, a part of one and one that scrolls nothing.
        self.assertEqual(3 + 8, detail['moves'])
        self.assertEqual(2, self.d.launches)
        # The second reader makes the first one's moves and one more of the shift.
        self.assertEqual(2 * detail['moves'] + 1, self.moves())
        self.assertEqual(4, self.d.served)
        self.assertEqual([], self.d.reloads)
        self.restored()

    def test_moves_are_drags_from_one_point_of_the_article(self):
        self.go()
        x, y = POINT
        first = self.d.control[self.d.control.index(f'down={x},{y}'):][:3]
        self.assertEqual([f'down={x},{y}', f'move={x},{y - 120}', f'up={x},{y - 120}'], first)
        self.assertEqual(1, self.d.control.count(f'move={x},{y - 97}'))
        self.assertEqual(1, self.d.control.count(f'up={x},{y - 97}'))
        self.assertEqual(1, self.d.control.count('fixture=release:photo'))
        downs = [value for value in self.d.control if value.startswith('down=')]
        self.assertEqual({f'down={x},{y}'}, set(downs))
        release = self.d.control.index('fixture=release:photo')
        self.assertEqual(3, sum(v.startswith('down=') for v in self.d.control[:release]))

    def test_reading_position_that_moves_with_the_photo_fails(self):
        self.d.no_anchor = True
        text = self.fails('the reading position moved when the photo arrived')
        self.assertIn('line 6 at y -19 before, line 2 at y -10 after', text)

    def test_line_that_holds_at_another_y_fails(self):
        self.d.nudge = -3
        text = self.fails('the reading position moved when the photo arrived')
        self.assertIn('line 6 at y -19 before, line 6 at y -16 after', text)

    def test_y_that_holds_under_another_line_fails(self):
        self.d.nudge = LINE
        text = self.fails('the reading position moved when the photo arrived')
        self.assertIn('line 6 at y -19 before, line 7 at y -19 after', text)

    def test_photo_that_never_arrives_fails_at_the_deadline(self):
        self.d.no_photo = True
        self.fails('the photo in the article after photo was released: not seen in 15 s')

    def test_photo_that_fails_to_load_is_named(self):
        self.d.photo_error = True
        self.fails('after photo was released: the photo was not loaded')

    def test_photo_the_second_reader_fails_to_load_is_named_at_once(self):
        self.d.second_error = True
        self.fails('the first article with its photo ready: the photo was not loaded')
        self.assertLess(self.d.clock(), 15)

    def test_photo_that_arrives_unreleased_on_the_way_fails_at_that_move(self):
        self.d.early_photo = True
        self.fails("move 1 of 120 px with the photo held: .*'photo_state': 'ready'.*"
                   'the photo loading expected')

    def test_photo_there_when_the_first_reader_opens_names_the_package(self):
        self.d.photo_at_open = True
        self.fails('the photo arrived with photo not released')
        self.assertEqual(0, self.moves())

    def test_layout_that_shows_the_photo_late_is_waited_for(self):
        self.d.layout_reads = 5
        self.assertEqual(PHOTO - LOADING, self.go()['shift'])

    def test_article_that_does_not_scroll_fails_at_the_first_move(self):
        self.d.no_scroll = True
        self.fails('move 1 of 120 px with the photo held: .*scroll_y 120 and the photo loading')
        self.assertEqual(1, self.moves())

    def test_move_that_scrolls_fewer_pixels_before_the_end_fails(self):
        self.d.slip = 600
        self.fails('move 7 scrolled 120 px from 807 after one that scrolled fewer than 120')

    def test_move_that_scrolls_fewer_pixels_before_the_release_fails(self):
        self.d.slip = 200
        self.fails("move 3 of 120 px with the photo held: .*'scroll_y': 350")

    def test_move_that_scrolls_more_than_the_pointer_travelled_fails(self):
        self.d.leap = 600
        self.fails('move 6 scrolled 150 px from 697; 120 expected, or fewer at the end')

    def test_scroll_that_goes_on_after_the_end_fails(self):
        self.d.creep = True
        self.fails('move 11 scrolled 30 px from 1226 after one that scrolled fewer than 120')

    def test_article_with_no_end_in_the_moves_allowed_fails(self):
        self.d.lines = 4000
        with mock.patch.object(run, 'SCROLL_MOVES_MAX', 5):
            self.fails('the article has not ended 5 moves after the photo arrived')
        self.assertEqual(3 + 5, self.moves())

    def test_end_the_arriving_photo_cuts_short_fails_against_the_second_reader(self):
        self.d.short_first = 97
        self.fails("move 9 with the photo there from the start reads .*'scroll_y': 1177.*"
                   "'scroll_y': 1129.* where the photo arrived on the way")

    def test_photo_that_is_not_laid_out_fails_against_the_second_reader(self):
        self.d.flat = True
        text = self.fails('3 moves and 0 px with the photo there from the start read')
        self.assertIn("'anchor_line': 2, 'anchor_y': -10", text)
        self.assertIn("'anchor_line': 6, 'anchor_y': -19", text)

    def test_photo_that_leaves_the_record_on_the_way_fails(self):
        self.d.fade_at = 700
        self.fails("move 6 after the photo arrived: the reader reads .*'photo_h': 0")

    def test_second_reader_with_another_photo_height_or_frame_fails(self):
        self.d.second_photo = True
        self.fails('the second reader opened at .* with a photo 200 px high')
        self.d = NewsDesk()
        self.d.second_frame = (97, 40, 830, 511)
        self.fails(r'the second reader opened at \(97, 40, 830, 511\)')

    def test_release_the_second_reader_does_not_get_fails(self):
        self.d.lost_release = True
        self.fails('the first article with its photo ready: not seen in 15 s')

    def test_release_the_fixture_does_not_count_fails(self):
        self.d.uncounted = True
        self.fails('the fixture counts 0 releases after the one of photo')

    def test_reader_that_asks_the_fixture_for_nothing_fails(self):
        self.d.cached = True
        self.fails('the fixture answered 2 requests; each reader asks for the feed and the photo')

    def test_bytes_kept_after_the_readers_close_fail(self):
        self.d.leak = 40000
        self.fails('heap_live 400000 before and 480000 after two readers')

    def test_reader_that_is_open_is_left_as_it_is(self):
        d = self.d
        d.on_launch('news')
        with self.assertRaisesRegex(run.CheckFailed, 'TikuNews is open: the check opens'):
            self.go()
        self.assertEqual([], d.control)
        self.assertEqual('20', d.reader)
        self.assertNotIn(run.FIXTURE_PACKAGE, d.installed)

    def test_launch_that_opens_no_window_or_another_title_fails(self):
        self.d.no_window = True
        self.fails('one new window titled TikuNews: not seen in 15 s')
        self.d = NewsDesk()
        self.d.wrong_title = True
        self.fails('one new window titled TikuNews: not seen in 15 s')

    def test_article_other_than_the_first_or_scrolled_at_the_opening_fails(self):
        self.d.other_article = True
        self.fails('the first article with its photo loading: not seen in 15 s')
        self.d = NewsDesk()
        self.d.open_scrolled = True
        self.fails('the first article opened with its photo loading reads .*scroll_y 0')
        self.assertEqual(0, self.moves())

    def test_reader_too_small_for_a_move_is_refused_before_a_press(self):
        self.d.place = (97, 29, 830, 220)
        self.fails(r'TikuNews at \(97, 29, 830, 220\) is too small for a move of 120 px')
        self.assertEqual(0, self.moves())
        self.d = NewsDesk()
        self.d.place = (97, 29, 830, 289)
        self.fails(r'TikuNews at \(97, 29, 830, 289\) is too small for a move of 120 px')

    def test_reader_just_high_enough_is_scrolled(self):
        self.d.place = (97, 29, 830, 290)
        self.d.lines = 80
        self.assertEqual((97, 29, 830, 290), self.go()['frame'])

    def test_press_point_under_the_deskbar_is_refused(self):
        self.d.board.nodes[run.programs.DESKBAR_FRAME] = '700,400,324,200\n'
        self.fails(f'the point {POINT[0]},{POINT[1]} of the article in TikuNews at .* is under '
                   'the Deskbar')
        self.assertEqual(0, self.moves())

    def test_reader_that_closes_late_is_waited_for(self):
        self.d.slow_close = 1.5
        self.go()
        self.restored()

    def test_window_left_in_the_list_after_the_close_fails(self):
        self.d.ghost = 4.0
        self.fails('TikuNews closed and no article in the reading record: not seen in 3 s')

    def test_article_left_in_the_record_after_the_close_fails(self):
        self.d.late_article = True
        self.fails('TikuNews closed and no article in the reading record: not seen in 3 s')

    def test_move_that_shows_late_is_waited_for(self):
        self.d.lag = 4
        self.assertEqual(11, self.go()['moves'])

    def test_move_that_does_not_show_in_the_deadline_fails(self):
        self.d.lag = 30
        self.fails('move 1 of 120 px with the photo held')


class WidgetTests(unittest.TestCase):
    def go(self, d):
        with d.guard(()) as guard:
            return run.news_reading(d.drv, guard, base.BUNDLE)

    def test_widget_given_the_readers_feed_is_asked_for_its_own_after_the_fixture(self):
        d = NewsDesk()
        d.shared = True
        self.go(d)
        self.assertEqual([('1', None)], d.reloads)
        self.assertEqual('Loading Top Stories...', d.status)

    def test_widget_whose_status_holds_gets_no_reload(self):
        d = NewsDesk()
        self.go(d)
        self.assertEqual([], d.reloads)
        self.assertEqual(STATUS, d.status)

    def test_widget_that_does_not_answer_the_reload_is_a_cleanup_problem(self):
        d = NewsDesk()
        d.shared = d.deaf_widget = True
        with self.assertRaisesRegex(driver.CleanupError,
                                    'the status of the News widget did not change 30 s'):
            self.go(d)
        self.assertEqual([('1', None)], d.reloads)

    def test_widget_is_asked_after_a_failed_check_too(self):
        d = NewsDesk()
        d.shared = d.no_anchor = True
        with self.assertRaisesRegex(run.CheckFailed, 'the reading position moved') as moved:
            self.go(d)
        self.assertEqual(run.NEWS_PLACE, moved.exception.check)
        self.assertEqual([('1', None)], d.reloads)

    def test_status_text_stays_out_of_a_failure(self):
        d = NewsDesk()
        d.shared = d.deaf_widget = True
        with self.assertRaises(driver.CleanupError) as raised:
            self.go(d)
        self.assertNotIn('stories', str(raised.exception))


class FixtureFileTests(unittest.TestCase):
    """The committed feed and the drawn photo against what the reader
    parses and lays out."""

    FIXTURES = ROOT / 'bench/fixtures'

    def packager(self):
        spec = importlib.util.spec_from_file_location('surface_fixture_package_news',
                                                      self.FIXTURES / 'package.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

    def limit(self, name):
        header = (ROOT / 'desktop/rss_feed.h').read_text()
        return int(re.search(rf'#define {name}\s+(\d+)', header).group(1))

    def test_feed_has_three_articles_and_the_first_names_the_mapped_photo(self):
        feed = ElementTree.parse(self.FIXTURES / 'news-feed.xml').getroot()
        items = feed.findall('./channel/item')
        self.assertEqual(3, len(items))
        media = '{http://search.yahoo.com/mrss/}content'
        photos = [[node.get('url') for node in item.findall(media)] for item in items]
        rows = [line.split('\t') for line in
                (self.FIXTURES / 'fixture-map.tsv').read_text().splitlines()]
        mapped = [row[0] for row in rows if row[-1] == run.PHOTO_TAG]
        self.assertEqual([mapped, [], []], photos)
        self.assertEqual(1, len(mapped))
        for item in items:
            self.assertLess(len(item.findtext('title')), self.limit('SURFACE_RSS_TITLE_MAX'))
            self.assertLess(len(item.findtext('description').encode()),
                            self.limit('SURFACE_RSS_BODY_MAX'))
        # Twelve paragraphs: the article is longer than the reader's window at each text size.
        self.assertEqual(12, items[0].findtext('description').count('<p>'))

    def test_packager_names_each_resource_of_the_map(self):
        source = (self.FIXTURES / 'package.py').read_text()
        rows = [line.split('\t') for line in
                (self.FIXTURES / 'fixture-map.tsv').read_text().splitlines()]
        self.assertEqual(5, len(rows))
        for row in rows:
            self.assertIn(f"'{row[1]}'", source)

    def test_photo_is_a_png_wider_than_the_reader_fits_and_small_in_the_package(self):
        packager = self.packager()
        photo = packager.news_photo()
        self.assertEqual((480, 270), packager.PHOTO)
        self.assertEqual(bytes([137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13]) + b'IHDR'
                         + struct.pack('>II', 480, 270) + bytes([8, 6, 0, 0, 0]), photo[:29])
        self.assertLess(len(photo), 4096)
        source = (ROOT / 'desktop/news.c').read_text()
        fit = [int(re.search(rf'#define {name}\s+(\d+)', source).group(1))
               for name in ('NEWS_IMG_FIT_W', 'NEWS_IMG_FIT_H')]
        # Scaled to the reader's limits the photo is 400 x 225, not the 132 rows of its place.
        self.assertEqual([440, 225], fit)
        self.assertGreater(480 * fit[1] // 270, 0)
        self.assertNotEqual(132, min(270, fit[1]))


class SuiteTests(unittest.TestCase):
    def test_workload_news_runs_before_restore_on_the_fixture(self):
        d = NewsDesk()
        keys = [key for key, _label in run.CATEGORIES]
        self.assertEqual(['workload-weather', 'workload-news', 'restore'], keys[-3:])
        self.assertIn('workload-news', run.FIXTURE_CHECKS)
        results, clean = run.run(d.drv, d, ['workload-news'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual([('inventory', 'passed'), ('workload-news', 'passed')],
                         [(r['key'], r['status']) for r in results])
        self.assertTrue(clean)
        self.assertEqual(97, results[1]['detail']['shift'])
        self.assertIsNone(d.reader)
        self.assertEqual(['4', '7'], d.stack())

    def test_workload_news_without_the_package_is_refused(self):
        self.assertEqual('workload-news: a check on the fixture needs its package beside the '
                         'candidate', run.refusal(['workload-news'], base.CANDIDATE, None))

    def test_failure_is_reported_with_the_desktop_restored(self):
        d = NewsDesk()
        d.no_anchor = True
        results, clean = run.run(d.drv, d, ['workload-news'], base.CANDIDATE, base.BUNDLE)
        self.assertEqual('failed', results[1]['status'])
        self.assertIn('the reading position moved', results[1]['detail'])
        self.assertEqual('News keeps the reading place when the photo arrives', run.NEWS_PLACE)
        self.assertEqual(run.NEWS_PLACE, results[1]['check'])
        self.assertTrue(clean)
        self.assertIsNone(d.reader)


if __name__ == '__main__':
    unittest.main()
