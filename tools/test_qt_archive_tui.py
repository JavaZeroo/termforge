"""Cross-check the packaged application controls without touching a desktop."""
from pathlib import Path
import re
import unittest
from unittest.mock import Mock, patch

from tools import qt_archive_tui as tui


class ApplicationChecks(unittest.TestCase):
    def test_identity_matches_the_independent_application_tests(self):
        root = Path(__file__).resolve().parents[1]
        vim = (root / "src/qt/vim_test.cpp").read_text("utf-8")
        pins = re.findall(r'\{"(usr/[^"]+)", "([0-9a-f]{64})"\}', vim)
        self.assertEqual(len(pins), 6)
        self.assertEqual(dict(pins), tui.VIM)
        more = (root / "src/qt/more_test.cpp").read_text("utf-8")
        self.assertIn(f'digest == "{tui.MORE}"', more)
        observer = (root / "tools/qt_archive_grid.cpp").read_text("utf-8")
        self.assertIn(r'\x1b[10;1H' + tui.REFERENCE + '"', observer)
        self.assertIn(r'\x1b[11;2H' + tui.REFERENCE + '"', observer)

    def setUp(self):
        self.width, self.height = 80 * 9 + 12, 24 * 22 + 16
        self.pixels = bytearray(self.width * self.height * 4)
        self.frame = self.width, self.height, self.pixels
        self.sample = {"marker_px": [6 + 5 * 9, 8 + 3 * 22], "cell_px": [9, 22]}
        self.write(9, tui.REFERENCE)

    def write(self, row, text):
        for column, char in enumerate(text):
            offset = (self.width * (8 + row * 22) + 6 + 9 * column) * 4
            for bit in range(8):
                self.pixels[offset + bit * 4 + 1] = 150 if ord(char) & (1 << bit) else 5

    def test_client_cells_not_just_lines_or_checkpoint_files(self):
        reader = tui.CellReader(self.frame, self.sample)
        rows = tui.page(25, 46)
        self.assertEqual(rows[0], (0, "TF_PAGE_25"))
        self.assertEqual(rows[-2:], [(22, "TF_PAGE_47"), (23, "-- More (46%) --")])
        for row, text in rows:
            self.write(row, text)
            self.assertEqual(reader.line(self.frame, row, len(text)), text)
        self.write(0, "TF_PAGE_28")
        self.assertNotEqual(reader.line(self.frame, 0, len(rows[0][1])), rows[0][1])
        self.write(0, "@")
        self.assertEqual(reader.line(self.frame, 0, 1), "?")
        self.assertEqual(reader.line(self.frame, 24, 1), "?")

    def test_fractional_columns_need_independent_calibration(self):
        width, height = 1113, 906
        pixels = bytearray(width * height * 4)
        frame = width, height, pixels
        sample = {"marker_px": (83, 149), "cell_px": (13.5, 33)}

        def write(row, offset, text):
            for col, char in enumerate(text, offset):
                # Independent integer boundaries for the alternating 14/13 columns.
                left = 15 + 27 * (col // 2) + 14 * (col % 2)
                top = 50 + row * 33
                for bit in range(8):
                    i = ((top + col % 2) * width + left + bit) * 4 + 1
                    pixels[i] = 200 if ord(char) & (1 << bit) else 0

        write(9, 0, tui.REFERENCE)
        with self.assertRaisesRegex(RuntimeError, "ambiguous|incomplete"):
            tui.CellReader(frame, sample, dpi=144)
        write(10, 1, tui.REFERENCE)
        reader = tui.CellReader(frame, sample, dpi=144)
        for row, text in tui.page(25, 46):
            write(row, 0, text)
            self.assertEqual(reader.line(frame, row, len(text)), text)
        write(0, 0, "TF_PAGE_26")
        self.assertNotEqual(reader.line(frame, 0, 10), "TF_PAGE_25")

    def test_ambiguous_glyph_and_cropped_calibration_fail_closed(self):
        with self.assertRaisesRegex(RuntimeError, "ambiguous"):
            tui.CellReader((self.width, 110, self.pixels), self.sample)
        self.write(9, "FF")
        with self.assertRaisesRegex(RuntimeError, "ambiguous|incomplete"):
            tui.CellReader(self.frame, self.sample)

    def test_native_uses_unmodified_escape_and_enter(self):
        app = tui.Applications.__new__(tui.Applications)
        app.native, app.user, app.window = Mock(), Mock(), 5
        with patch.object(tui, "_focus", return_value={"active": True}), patch.object(tui, "_win32") as api:
            api.return_value.side_effect = [0x1ba, -1]
            app.type("\x1b:\r")
            self.assertEqual([c.args for c in app.native.chord.call_args_list], [(27,), (16, 0xba), (13,)])
            with self.assertRaisesRegex(RuntimeError, "layout"):
                app.type("!")
        self.assertEqual(app.native.chord.call_count, 3)


if __name__ == "__main__":
    unittest.main()
