"""Negative controls for pixel and child observations, independent of a display."""
import unittest
from unittest.mock import MagicMock, Mock

from tools.qt_archive_display import ArchiveDisplay, GridChange, grid_response, cell_box, marker, painted_cells, require_monitor, tab_point


class ArchiveDisplayTests(unittest.TestCase):
    def test_exhausted_request_limit_fails_before_touching_the_mailbox(self):
        display = ArchiveDisplay.__new__(ArchiveDisplay)
        display.steps = {1: 16, 2: 48}
        with self.assertRaisesRegex(RuntimeError, "48-command observer limit"):
            display.request(2, "q")
        self.assertEqual(display.steps, {1: 16, 2: 48})

    def test_published_request_error_is_distinct_from_a_console_reply_timeout(self):
        display = ArchiveDisplay.__new__(ArchiveDisplay)
        display.home = MagicMock()
        display.steps = {1: 13}
        display.until = Mock(return_value="14 request-error request-open-32")
        with self.assertRaisesRegex(RuntimeError, "tab 1: 14 request-error request-open-32"):
            display.request(1, "k")
        display.until.assert_called_once()
        self.assertEqual(display.steps, {1: 14})

    def setUp(self):
        self.width, self.height = 130, 150
        self.data = bytearray(b"\x1c\x1c\x1c\xff" * (self.width * self.height))

    def draw(self, x, y, w, h, color):
        for row in range(y, y + h):
            offset = 4 * (row * self.width + x)
            self.data[offset:offset + w * 4] = (color + b"\xff") * w

    def test_fractional_edges_are_adjacent_and_do_not_accumulate_rounding(self):
        sample = {"marker_px": (83, 149), "cell_px": (13.5, 33)}
        cells = [cell_box(sample, i, 6, dpi=144) for i in range(80)]
        self.assertEqual(cells[8], (123, 248, 14, 33))
        self.assertEqual(cells[9], (137, 248, 13, 33))
        self.assertEqual(cell_box(sample, 5, 3, span=4, dpi=144), (83, 149, 54, 33))
        self.assertEqual(cell_box(sample, 10, 9, span=6, dpi=144), (150, 347, 81, 33))
        self.assertEqual(sum(v[2] for v in cells), 1080)
        self.assertTrue(all(a[0] + a[2] == b[0] for a, b in zip(cells, cells[1:])))
        self.assertEqual(tab_point(144, 2), (147, 18))
        self.assertEqual(tab_point(96, 2), (98, 12))
        with self.assertRaises(ValueError):
            cell_box(sample, 0, 0, dpi=120)

    def test_single_screen_mismatch_is_rejected_before_any_secondary_check(self):
        screen = [[0, 0, 1920, 1080]]
        for dpi, monitors in ((96, screen), (144, []), (144, screen * 2)):
            with self.assertRaisesRegex(RuntimeError, "single-monitor"):
                require_monitor(None, None, dpi, monitors, 144)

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

    def test_a_torn_observation_never_counts_as_a_stable_grid(self):
        prefix = "3 grid-change 78 24 0 0 77 23 80 24 0 0 79 23 "
        for end, column in [("77 23 1b5b32343b373852", 78), ("79 23 1b5b32343b383052", 80)]:
            with self.assertRaises(GridChange) as caught:
                grid_response(prefix + end, 3, 1)
            error = caught.exception
            self.assertEqual((error.before, error.after, error.corner), ((78, 24), (80, 24), (column, 24)))
        line = prefix + "79 23 1b5b32343b383052"
        for bad in (line.replace("79 23 1b", "77 23 1b"), line.replace("3830", "3738"),
                    line.replace("77 23 80", "76 23 80"), line.replace("79 23 79", "78 23 79"),
                    line.replace("3 grid", "2 grid"), line.replace("80 24 0 0 79", "78 24 0 0 77"),
                    line.replace("79 23 1b", "78 23 1b").replace("3830", "3739"), line[:-2], "3 grid-change"):
            with self.assertRaisesRegex(RuntimeError, "viewport"):
                grid_response(bad, 3, 1)

    def test_resize_waits_for_the_requested_native_grid_then_requires_a_matching_cpr(self):
        display = object.__new__(ArchiveDisplay)
        display.steps, display.result = {1: 4}, {}
        initial, smaller = (80, 24), (72, 21)
        display.request = Mock(return_value="4 pending 80 24 0 0 79 23")
        self.assertIsNone(display.resize_grid(1, "first-reactivated", initial, smaller))
        display.request.assert_called_once_with(1, "G 72 21")
        self.assertEqual(display.result["pending_native_grids"], [
            {"tab": 1, "step": 4, "phase": "first-reactivated", "previous": initial, "expected": smaller}])
        display.steps[1] += 1
        good = "5 grid 72 21 0 0 71 20 1b5b32313b373252"
        display.request.return_value = good
        self.assertEqual(display.resize_grid(1, "first-reactivated", initial, smaller), smaller)
        for bad in ("4 pending 80 24 0 0 79 23", "5 pending 78 24 0 0 77 23",
                    "5 pending 80 24 0 0 77 23", "5 pending 72 21 0 0 71 20",
                    "5 grid 80 24 0 0 79 23 1b5b32343b383052", good.replace("373252", "383052"),
                    "5 grid-change 80 24 0 0 79 23 72 21 0 0 71 20 71 20 1b5b32343b383052",
                    "5 grid-change 80 24 0 0 79 23 72 21 0 0 71 20 71 20 1b5b32313b373252"):
            display.request.return_value = bad
            with self.assertRaises(RuntimeError):
                display.resize_grid(1, "first-reactivated", initial, smaller)
        self.assertEqual(len(display.result["pending_native_grids"]), 1)
        display.request.return_value = "5 pending 72 21 0 0 71 20"
        self.assertIsNone(display.resize_grid(1, "restored", smaller, initial))
        display.request.return_value = "5 grid 80 24 0 0 79 23 1b5b32343b383052"
        self.assertEqual(display.resize_grid(1, "restored", smaller, initial), initial)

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
