#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_desktop_build.py - Desktop build tests
#
# Checks the font data copied into the product when the desktop is built, the
# glyphs' coverage after it is overlapped, and the objects SURFACE_MUSIC adds.
#
# SPDX-License-Identifier: Apache-2.0

"""The desktop build copies the font's sources again when any of them changes
(tikuSurface#11), and stores each glyph's coverage without its repeats."""
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import desktop_fonts  # noqa: E402

SOURCES = ('tiku_font.c', 'tiku_font_utf8.inl', 'tiku_font_blend.inl')


def plan(changed):
    """What a make dry run does for the copied font when only @p changed, if
    any, is newer than the copy: the foundation's files, then the generated
    font data, then the copies, then the changed file."""
    base = (ROOT / 'tools/desktop_fonts.py').stat().st_mtime + 100
    with tempfile.TemporaryDirectory(prefix='surface-font-') as tmp:
        tmp = Path(tmp)
        interface = tmp / 'foundation/kits/interface'
        fonts = tmp / 'build/generated/fonts'
        interface.mkdir(parents=True)
        fonts.mkdir(parents=True)
        (tmp / 'assets').mkdir()
        for name in SOURCES + ('tiku_font_data.h',):
            (interface / name).write_text('/* ' + name + ' */\n')
            os.utime(interface / name, (base, base))
            (fonts / name).write_text('/* copy */\n')
            os.utime(fonts / name, (base + 20, base + 20))
        os.utime(fonts / 'tiku_font_data.h', (base + 10, base + 10))
        if changed:
            os.utime(interface / changed, (base + 30, base + 30))
        return subprocess.run(
            ['make', '-n', '-f', str(ROOT / 'desktop/desktop.mk'),
             'DESKTOP_FOUNDATION=' + str(tmp / 'foundation'),
             'DESKTOP_ASSETS=' + str(tmp / 'assets'),
             'DESKTOP_BUILD=' + str(tmp / 'build'), str(fonts / 'tiku_font.c')],
            capture_output=True, text=True, cwd=tmp).stdout


class FontCopy(unittest.TestCase):
    """The copy follows every file it copies, and only them."""

    def test_unchanged_copy_stays(self):
        self.assertNotIn('cp ', plan(None))

    def test_each_copied_source_is_followed(self):
        for name in SOURCES:
            with self.subTest(changed=name):
                self.assertIn('cp ', plan(name))


def music_objects(**options):
    """The names of the objects of Music, Radio and their decoders."""
    with tempfile.TemporaryDirectory(prefix='surface-music-') as tmp:
        opus = Path(tmp) / 'third_party/opus'
        opus.mkdir(parents=True)
        (opus / 'sources.mk').write_text('OPUS_PORT_SOURCES = third_party/opus/src/opus.c\n')
        listed = subprocess.run(
            ['make', '-s', '-f', str(ROOT / 'desktop/desktop.mk'),
             '--eval=show-objects: ; @echo $(DESKTOP_OBJS)',
             'DESKTOP_ASSETS=' + tmp, 'DESKTOP_BUILD=' + tmp + '/build', 'show-objects',
             *(name + '=' + str(value) for name, value in options.items())],
            capture_output=True, text=True, cwd=tmp, check=True).stdout.split()
    names = {Path(name).relative_to(tmp + '/build').as_posix() for name in listed
             if name.startswith(tmp)}
    return {name for name in names if name.startswith(
        ('opus/', 'platform/audio_', 'platform/music', 'platform/radio', 'platform/volume'))}


class MusicSelection(unittest.TestCase):
    """SURFACE_MUSIC adds the players and the volume; the radio needs the
    network as well."""

    SHARED = {'platform/audio_%s.o' % name for name in (
        'controls', 'decoder', 'flac', 'mp3', 'ogg', 'player', 'wav')} | {'platform/volume.o'}
    RADIO = {'platform/radio%s.o' % part for part in ('', '_stream', '_tuner', '_widget')}

    def test_left_out_by_default(self):
        self.assertEqual(music_objects(SURFACE_NET_PREFS=1), set())

    def test_without_a_network_there_is_no_radio(self):
        self.assertEqual(music_objects(SURFACE_MUSIC=1),
                         self.SHARED | {'platform/music.o', 'opus/src/opus.o'})

    def test_with_a_network(self):
        self.assertEqual(music_objects(SURFACE_MUSIC=1, SURFACE_NET_PREFS=1),
                         self.SHARED | self.RADIO | {'platform/music.o', 'opus/src/opus.o'})


def face(pictures):
    """Glyph rows and a coverage blob for (width, height, bytes) pictures."""
    rows, blob = [], b''
    for code, (w, h, bits) in enumerate(pictures):
        rows.append((32 + code, w + 1, w, h, -1, -h, len(blob)))
        blob += bytes(bits)
    return rows, blob


class FontOverlap(unittest.TestCase):
    """Overlapped coverage is shorter and gives each glyph the same bytes."""

    def check(self, rows, blob):
        moved, out = desktop_fonts.overlap(rows, blob)
        self.assertEqual([r[:6] for r in moved], [r[:6] for r in rows])
        for old, new in zip(rows, moved):
            size = old[2] * old[3]
            self.assertEqual(out[new[6]:new[6] + size], blob[old[6]:old[6] + size])
            self.assertLessEqual(new[6] + size, len(out))
        return out

    def test_repeats_and_shared_ends_are_stored_once(self):
        same = (2, 2, (0, 7, 7, 0))
        self.assertEqual(self.check(*face([same, same])), bytes((0, 7, 7, 0)))
        inside = (2, 1, (7, 7))
        self.assertEqual(self.check(*face([same, inside])), bytes((0, 7, 7, 0)))
        after = (3, 1, (7, 0, 9))
        self.assertEqual(self.check(*face([same, after])), bytes((0, 7, 7, 0, 9)))
        self.assertEqual(self.check(*face([same, (0, 0, ()), (1, 1, (5,))])),
                         bytes((0, 7, 7, 0, 5)))

    def test_glyphs_with_blank_edges(self):
        draw = random.Random(1)
        pictures = []
        for _ in range(200):
            w, h = draw.randint(1, 9), draw.randint(1, 12)
            pictures.append((w, h, [0] * w * (h > 1) + [
                draw.choice((0, 255, draw.randrange(256)))
                for _ in range(w * (h - (h > 1)))]))
        rows, blob = face(pictures)
        self.assertLess(len(self.check(rows, blob)), len(blob))

    def test_text_is_rewritten(self):
        rows, blob = face([(2, 2, (0, 7, 7, 0)), (3, 1, (7, 0, 9))])
        text = ('static const tiku_glyph_t plain_glyphs[] = {\n    {32,3,2,2,-1,-2,0},\n};\n'
                'static const unsigned char plain_bits[] = {\n    1,\n};\nend\n')
        text = desktop_fonts.store(text, 'plain', *desktop_fonts.overlap(rows, blob))
        self.assertEqual(desktop_fonts.glyph_table(text, 'plain')[1],
                         [rows[0], rows[1][:6] + (2,)])
        self.assertEqual(desktop_fonts.coverage(text, 'plain')[1], bytes((0, 7, 7, 0, 9)))
        self.assertTrue(text.endswith('};\nend\n'))


if __name__ == '__main__':
    unittest.main()
