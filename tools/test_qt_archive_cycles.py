"""Failure controls for the archived product's repeated tab workflow."""
import unittest
from unittest.mock import Mock

from tools.qt_archive_cycles import hidden_grid, settled


def probe(*grids):
    display = Mock()
    display.grid.side_effect = grids

    def bounded_poll(read, message):
        for _ in range(2):
            if read():
                return True
        raise RuntimeError(message)

    display.until.side_effect = bounded_poll
    return display


class CycleTests(unittest.TestCase):
    def test_same_three_processes_after_each_round(self):
        for number, total in ((1, 7), (2, 11), (12, 51)):
            state = {"active": 3, "total": total, "terminated": 0}
            self.assertTrue(settled(state, number))
            for key, value in (("active", 4), ("active", 2), ("total", total + 1),
                               ("total", total - 1), ("terminated", 1)):
                self.assertFalse(settled({**state, key: value}, number))

    def test_hidden_tab_must_reach_alternate_grid_while_still_hidden(self):
        for initial in ((78, 24), (80, 24)):
            display = probe(initial, initial, (80, 24))
            self.assertEqual(hidden_grid(display, 3), (initial, (80, 24)))
            display.sample.assert_called_once_with(2, "secondary-3", (80, 24))
            display.click.assert_not_called()

    def test_first_reading_does_not_waive_the_later_check(self):
        for initial in ((78, 24), (80, 24)):
            with self.assertRaisesRegex(RuntimeError, "hidden tab"):
                hidden_grid(probe(initial, (78, 24), (78, 24)), 1)

    def test_unrelated_size_is_not_a_scrollbar_transition(self):
        for size in ((80, 23), (60, 12), (77, 24)):
            with self.assertRaisesRegex(RuntimeError, "unexpected grid"):
                hidden_grid(probe(size, (80, 24)), 1)


if __name__ == "__main__":
    unittest.main()
