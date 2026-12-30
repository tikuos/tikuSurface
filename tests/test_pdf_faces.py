#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# test_pdf_faces.py - Stand-in face tests
#
# The faces TikuPDF links are the ones their record names, and hold the
# characters a document's text needs.
#
# SPDX-License-Identifier: Apache-2.0

"""The checked-in faces match their provenance and map their characters."""
import contextlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location('surface_pdf_faces',
        Path(__file__).resolve().parents[1] / 'tools/pdf_faces.py')
faces = importlib.util.module_from_spec(spec)
spec.loader.exec_module(faces)


class FacesTest(unittest.TestCase):
    def check(self, folder):
        with mock.patch.object(faces, 'OUT', folder), \
                mock.patch('sys.argv', ['pdf_faces.py', '--check']), \
                contextlib.redirect_stdout(io.StringIO()):
            faces.main()

    def test_faces_match_their_record(self):
        self.check(faces.OUT)

    def test_a_changed_face_is_refused(self):
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            for file in faces.OUT.iterdir():
                (folder / file.name).write_bytes(file.read_bytes())
            self.check(folder)
            changed = bytearray((folder / 'serif.ttf').read_bytes())
            changed[-1] ^= 1
            (folder / 'serif.ttf').write_bytes(changed)
            with self.assertRaisesRegex(SystemExit, 'serif'):
                self.check(folder)

    def test_every_face_maps_the_letters_and_signs(self):
        for name in faces.FACES:
            tables = faces.tables((faces.OUT / f'{name}.ttf').read_bytes())
            glyph_of = faces.characters(tables['cmap'])
            missing = [c for c in 'AZaz09~éřΩЯ€•ﬁ' if ord(c) not in glyph_of]
            self.assertEqual(missing, [], name)
            self.assertLess(max(glyph_of.values()), faces.u16(tables['maxp'], 4), name)

    def test_the_fixed_faces_have_one_width(self):
        for name in ('fixed', 'fixed-bold'):
            tables = faces.tables((faces.OUT / f'{name}.ttf').read_bytes())
            glyph_of = faces.characters(tables['cmap'])
            self.assertEqual(len({faces.u16(tables['hmtx'], 4 * glyph_of[ord(c)]) for c in 'iMW.0'}), 1)


if __name__ == '__main__':
    unittest.main()
