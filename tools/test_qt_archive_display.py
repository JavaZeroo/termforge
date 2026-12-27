"""Negative controls for pixel and child observations, independent of a display."""
import unittest
from unittest.mock import Mock

from tools.qt_archive_display import ArchiveDisplay, marker, painted_cells


class ArchiveDisplayTests(unittest.TestCase):
    def setUp(self):
        self.width, self.height = 130, 150
        self.data = bytearray(b"\x1c\x1c\x1c\xff" * (self.width * self.height))

    def draw(self, x, y, w, h, color):
        for row in range(y, y + h):
            offset = 4 * (row * self.width + x)
            self.data[offset:offset + w * 4] = (color + b"\xff") * w

    def test_marker_matches_the_selected_tab_and_four_cell_span(self):
        for width in (36, 54):
            self.draw(8, 20, width, 22, b"\x4a\x49\xcd")
            self.assertEqual(marker(self.width, self.height, self.data, 1), (8, 20, width / 4, 22))
            self.assertIsNone(marker(self.width, self.height, self.data, 2))
        self.draw(8, 20, 1, 1, b"\x1c\x1c\x1c")
        self.assertIsNone(marker(self.width, self.height, self.data, 1))

    def test_caret_grid_and_ink_have_independent_checks(self):
        ink = b"\xf2\xf8\xf8"
        origin = (30, 20, 5, 10)

        def observe():
            return painted_cells(self.width, self.height, self.data, origin, (20, 12), 96)

        for i in range(6):
            self.draw(30 + 5 * i, 44, 1, 1, ink)
        self.assertIsNone(observe())
        self.draw(100, 108, 5, 2, ink)
        self.assertEqual(observe(), {"ink_px": [0, 1, 1, 1, 1, 1, 1, 0], "last_row_caret_width_px": 5})
        self.draw(105, 108, 1, 2, ink)
        self.assertIsNone(observe())
        self.draw(105, 108, 1, 2, b"\x1c\x1c\x1c")
        self.draw(60, 44, 1, 1, ink)
        self.assertIsNone(observe())

    def test_real_child_grid_must_agree_with_window_and_cursor_response(self):
        display = object.__new__(ArchiveDisplay)
        display.steps = {1: 3}
        correct = "3 grid 80 24 0 0 79 23 1b5b32343b383052"
        display.request = Mock(return_value=correct)
        self.assertEqual(display.grid(1), (80, 24))
        for wrong in (correct.replace("79", "78"), correct.replace("3830", "3831"),
                      correct.replace("3 grid", "2 grid"), correct.replace("24 0 0", "24 0 1")):
            display.request.return_value = wrong
            with self.assertRaises(RuntimeError):
                display.grid(1)


if __name__ == "__main__":
    unittest.main()
