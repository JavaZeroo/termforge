"""Failure controls for the eight-tab archive workflow and its measured client cells."""
import unittest
from unittest.mock import Mock, call

from tools.qt_archive_display import cell_box, grid_response
from tools.qt_archive_glyphs import SPANS, fingerprint, tile
from tools.qt_archive_peers import added, probe_idle


class PeerTests(unittest.TestCase):
    def test_opening_adds_one_identity_and_keeps_every_existing_identity(self):
        self.assertEqual(added({12, 15}, {12, 15, 18}, "cmd"), 18)
        for group in ({12, 15}, {12, 17, 18}, {12, 15, 18, 19}, {15}):
            with self.subTest(group=group), self.assertRaises(RuntimeError):
                added({12, 15}, group, "cmd")

    def test_all_six_distinct_idle_receivers_reply(self):
        display = Mock()
        display.grid.return_value = (80, 24)
        self.assertEqual(probe_idle(display, "before"), [(80, 24)] * 6)
        self.assertEqual(display.grid.call_args_list, [call(tab) for tab in range(3, 9)])

    def test_even_one_unexpected_key_on_an_idle_tab_must_fail_the_reply(self):
        for receiver in range(3, 9):
            for prefix in ("37", "1b5b3230307e", "6e692768616f"):
                def read(tab):
                    extra = prefix if tab == receiver else ""
                    return grid_response(f"2 grid 80 24 0 0 79 23 {extra}1b5b32343b383052", 2, tab)

                display = Mock()
                display.grid.side_effect = read
                with self.subTest(receiver=receiver, prefix=prefix), self.assertRaisesRegex(
                        RuntimeError, f"tab {receiver}:"):
                    probe_idle(display, "after")

    def test_idle_tab_still_has_the_fixed_alternate_grid(self):
        for size in ((78, 24), (72, 21), (80, 23)):
            display = Mock()
            display.grid.side_effect = [(80, 24)] * 5 + [size]
            with self.subTest(size=size), self.assertRaisesRegex(RuntimeError, "idle grids"):
                probe_idle(display, "after")


class ArchiveGlyphTests(unittest.TestCase):
    def test_bgra_is_read_as_unpadded_rgb_inside_the_actual_tile(self):
        frame = (3, 2, bytes(range(24)))
        self.assertEqual(tile(frame, (1, 0, 2, 2)), bytes((6, 5, 4, 10, 9, 8, 18, 17, 16, 22, 21, 20)))
        for area in ((-1, 0, 2, 1), (1, 0, 3, 1), (0, 0, 1, 3), (0, 2, 1, 1), (0, 1, 0, 1)):
            with self.subTest(area=area), self.assertRaises(ValueError):
                tile(frame, area)
        with self.assertRaises(ValueError):
            tile((3, 2, bytes(23)), (0, 0, 1, 1))

    @staticmethod
    def raster(dpi, fault=None):
        sample = {"marker_px": (55, 99) if dpi == 96 else (83, 149), "cell_px": (9, 22) if dpi == 96 else (13.5, 33)}
        w, h = (660, 430) if dpi == 96 else (990, 650)
        pixels = bytearray(b"\x1c\x1c\x1c\x00" * (w * h))

        def spot(column, row, color, *, edge=False):
            x, y, cw, ch = cell_box(sample, column, row, dpi=dpi)
            a, b = (0, 2) if edge else (cw // 2, ch // 2)
            pixels[4 * (w * (y + b) + x + a)] = color

        for index, span in enumerate(SPANS):
            row = index + 5
            for group in range(5):
                x = 5 + 14 * group
                after = x + (1 if group else span)
                for boundary in (x - 1, after, after + 1):
                    spot(boundary, row, 128)
                if group or index not in (1, 10):
                    spot(x, row, 90 + index)
                if group >= 3:
                    spot(x, row, 218, edge=True)
        if fault:
            fault(spot)
        return fingerprint((w, h, pixels), sample, dpi, bytes.fromhex("1c1c1c"))

    def test_both_actual_scales_compare_centers_enclosures_and_adjacent_cells(self):
        for dpi in (96, 144):
            with self.subTest(dpi=dpi):
                frames = self.raster(dpi)
                self.assertNotEqual(frames["tiles"][1], frames["tiles"][4])
                self.assertEqual(frames["interior"][1], frames["interior"][4])
                self.assertEqual(len(frames["words"]), 12)
                self.assertEqual(len(set(frames["neighbors"][1:])), 1)

    def test_one_bad_cell_rejects_the_entire_frame(self):
        for fault in (lambda spot: spot(5, 6, 122),        # space
                      lambda spot: spot(5, 15, 122),       # ZWJ
                      lambda spot: spot(5, 5, 28),         # missing A
                      lambda spot: spot(61, 5, 154),       # changed central stroke
                      lambda spot: spot(33, 11, 165, edge=True),
                      lambda spot: spot(62, 5, 28)):       # lost delimiter
            with self.assertRaises(RuntimeError):
                self.raster(144, fault)


if __name__ == "__main__":
    unittest.main()
