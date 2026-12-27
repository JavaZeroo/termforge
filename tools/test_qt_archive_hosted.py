"""Synthetic controls only. Tests never call the host input or clipboard APIs."""
import os
import unittest
from unittest.mock import Mock, patch

from tools import qt_archive_hosted as hosted


class HostedInteractionTest(unittest.TestCase):
    def test_local_and_self_hosted_desktops_are_rejected(self):
        with patch.object(os, "environ", {}):
            with self.assertRaises(RuntimeError):
                hosted.HostedDesktop(None, None)
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                hosted.Foreground.verify_visible(None, None, "blocked", [])
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                hosted.Foreground.require_us_english(None)
            os.environ.update(GITHUB_ACTIONS="true", GITHUB_REPOSITORY="JavaZeroo/termforge",
                              RUNNER_ENVIRONMENT="self-hosted")
            with self.assertRaises(RuntimeError):
                hosted.require_hosted()
            os.environ.update(GITHUB_REPOSITORY="other/termforge", RUNNER_ENVIRONMENT="github-hosted")
            with self.assertRaises(RuntimeError):
                hosted.require_hosted()

    def test_shortcuts_check_the_input_language_on_the_product_thread(self):
        native = hosted.Foreground.__new__(hosted.Foreground)
        native.user, native.window, native.pid = Mock(), 3, 39

        def owner(window, output):
            self.assertEqual(window, native.window)
            hosted.c.cast(output, hosted.c.POINTER(hosted.w.DWORD)).contents.value = 39
            return 917

        native.owner = owner
        with patch.object(hosted, "require_hosted"), patch.object(hosted, "_win32") as bind:
            layout = bind.return_value
            layout.return_value = 0x04090409
            native.require_us_english()
            bind.assert_called_once_with(native.user, "GetKeyboardLayout", hosted.w.HANDLE, hosted.w.DWORD)
            layout.assert_called_once_with(917)
            for value in (0xE0070804, 0x04090804, None):
                layout.return_value = value
                with self.assertRaisesRegex(RuntimeError, "en-US"):
                    native.require_us_english()
            native.pid = 40
            layout.reset_mock()
            with self.assertRaisesRegex(RuntimeError, "owner"):
                native.require_us_english()
            layout.assert_not_called()

    def test_find_rejects_an_input_language_change_before_sending_keys(self):
        display, native = Mock(dpi=96), Mock()
        native.require_us_english.side_effect = RuntimeError("expected en-US")
        sample = {"marker_px": (55, 99), "cell_px": (9, 22), "child_grid_and_cpr": (80, 24)}
        with self.assertRaisesRegex(RuntimeError, "en-US"):
            hosted.exercise_find(display, native, sample)
        native.chord.assert_not_called()
        display.request.assert_not_called()

    def test_only_distinct_points_in_the_owned_client_can_be_compared(self):
        frame = 4, 2, (b"\x59\xb9\x91\xff" + b"\x1c\x1c\x1c\xff") * 4
        region = (0, 0, 4, 2)
        expected = [(0, 0, 0x59B991), (0, 1, 0x59B991), (2, 1, 0x59B991)]
        for color in (None, b"\x59\xb9\x91"):
            self.assertEqual(hosted.visible_points(frame, [(region, color)]), expected)
        for box, color in [(region, b"abc"), ((0, 0, 2, 2), None)]:
            self.assertIsNone(hosted.visible_points(frame, [(box, color)]))
        for box in [(-1, 0, 2, 2), (0, 0, 5, 2), (0, 1, 4, 2), (0, 0, 0, 2)]:
            with self.assertRaises(ValueError):
                hosted.visible_points(frame, [(box, None)])
        for cases in [[], [(region, None)] * 9]:
            with self.assertRaises(ValueError):
                hosted.visible_points(frame, cases)

    def test_visible_points_reject_a_covering_window_or_different_color(self):
        native = hosted.Foreground.__new__(hosted.Foreground)
        native.pid, native.window, native.user = 39, 3, Mock()
        native.check_owner, native.foreground = Mock(), Mock(return_value=3)
        display = Mock(result={})
        def once(read, why):
            if not (result := read()):
                raise RuntimeError(why)
            return result

        display.until.side_effect = once
        functions = {name: Mock(return_value=1) for name in
                     ("ClientToScreen", "WindowFromPhysicalPoint", "GetAncestor", "GetDC", "ReleaseDC", "GetPixel")}
        functions["GetPixel"].return_value = 0x59B991
        with patch.object(hosted, "require_hosted"), patch.object(hosted.c, "WinDLL", create=True), \
                patch.object(hosted, "_win32", side_effect=lambda lib, name, *args: functions[name]), \
                patch.object(hosted, "_focus", return_value={"a": True, "b": True}), \
                patch.object(hosted, "_client", return_value=(3, 1, b"\x59\xb9\x91\xff" * 3)):
            def test_sample():
                native.verify_visible(display, "range", [((0, 0, 3, 1), None)])
            with self.assertRaisesRegex(RuntimeError, "visible pixels"):
                test_sample()
            functions["GetPixel"].assert_not_called()
            functions["GetAncestor"].return_value = 3
            test_sample()
            functions["GetPixel"].return_value = 0x91B959
            with self.assertRaisesRegex(RuntimeError, "visible pixels"):
                test_sample()
            self.assertEqual(display.result["visible_samples"], [{"phase": "range", "matched": 3}])
            self.assertEqual(functions["ReleaseDC"].call_count, 3)

    def test_foreground_must_still_belong_to_the_expected_process(self):
        native = hosted.Foreground.__new__(hosted.Foreground)
        native.pid, native.window = 39, 3
        native.send = Mock()
        native.owner = Mock(return_value=41)
        with patch.object(hosted, "require_hosted"):
            with self.assertRaisesRegex(RuntimeError, "owner"):
                native.chord(0x11, 0x4C)
            native.check_owner = Mock()
            native.foreground = Mock(return_value=4)
            with self.assertRaisesRegex(RuntimeError, "outside"):
                native.chord(0x11, 0x4C)
        native.send.assert_not_called()

    def test_paste_requires_stable_product_ownership(self):
        native = hosted.Foreground.__new__(hosted.Foreground)
        native.pid, native.user = 42, Mock()

        def owned(window, pid):
            pid._obj.value = 42 if window == 3 else 25
            return 1

        native.owner = owned
        with patch.object(hosted, "_win32") as api:
            for sequence, owner in [((0,), 3), ((18,), 3), ((17,), 0), ((17,), 2), ((17, 18), 3)]:
                api.return_value.return_value = owner
                native.sequence = Mock(side_effect=sequence)
                with self.assertRaisesRegex(RuntimeError, "clipboard"):
                    native.owned_clipboard(17)
            native.sequence = Mock(side_effect=(17, 17))
            self.assertEqual(native.owned_clipboard(17), 17)

    def test_extended_home_and_end_release_flags(self):
        for vk in (0x23, 0x24):
            self.assertEqual(hosted.keyboard(vk).data.key.flags, 1)
            self.assertEqual(hosted.keyboard(vk, True).data.key.flags, 3)
        self.assertEqual(hosted.keyboard(0x11, True).data.key.flags, 2)

    def test_virtual_desktop_coordinates(self):
        for width in (1024, 1920, 2560):
            for i in (0, 1, 17, width // 2, width - 1):
                self.assertEqual(hosted.normalized(i - 200, -200, width) * width // 65536, i)
        for pixel in (-1, 100):
            with self.assertRaises(ValueError):
                hosted.normalized(pixel, 0, 100)

    def test_cpr_without_matching_native_coordinates_is_not_success(self):
        reply = "1b5b373b313252"
        self.assertEqual(hosted.check_cursor(f"4 cursor 11 6 {reply}", 4, 12, 7)["native_xy"], [11, 6])
        for bad in ("4 cursor 12 6 " + reply, "3 cursor 11 6 " + reply, "4 cursor 11 6 1b5b313b3152"):
            with self.assertRaises(RuntimeError):
                hosted.check_cursor(bad, 4, 12, 7)

    def test_find_highlight_is_confined_to_the_expected_cell(self):
        frame = bytearray(12 * 4 * 4)
        yellow = bytes((90, 190, 221))
        frame[16:19] = yellow
        cell = (4, 0, 4, 4)
        self.assertTrue(hosted.find_highlight((12, 4, frame), cell, yellow))
        self.assertFalse(hosted.find_highlight((12, 4, frame), cell, bytes((218, 155, 89))))
        self.assertFalse(hosted.find_highlight((12, 4, frame[:-4]), cell, yellow))
        self.assertFalse(hosted.find_highlight((12, 4, frame), (4, -1, 4, 4), yellow))
        for index in (12, 32):
            changed = bytearray(frame)
            changed[index:index + 3] = yellow
            self.assertFalse(hosted.find_highlight((12, 4, changed), cell, yellow))

    def test_find_receiver_checks_both_dimensions_focus_and_selection(self):
        sample = {"marker_px": (55, 99), "cell_px": (9, 22), "child_grid_and_cpr": (80, 24)}
        display = Mock(steps={2: 8}, dpi=96)
        def until(predicate, message):
            if not (value := predicate()):
                raise RuntimeError(message)
            return value

        display.until.side_effect = until
        native = Mock()
        native.sequence.side_effect = [17, 18]
        display.request.side_effect = ["8 find 80 22 11 6", "8 find 80 24 11 6", "8 find 80 24 11 6"]
        with patch.object(hosted, "_client", return_value=(1, 1, b"")), \
                patch.object(hosted, "marker", return_value=(55, 121, 9, 22)) as marker, \
                patch.object(hosted, "find_highlight", return_value=True):
            result = hosted.exercise_find(display, native, sample)
            self.assertEqual(marker.call_count, 2)
        self.assertEqual(result["grids"], [(80, 22), (80, 24)])
        self.assertEqual(result["cell_px"], (82, 165, 9, 22))
        native.owned_clipboard.assert_called_once_with(18)
        display.request.assert_called_with(2, "f")
        native.chord.assert_called_with(0x11, 0x10, ord("V"))
        display.request.side_effect = ["8 find 80 22 11 6"]
        with patch.object(hosted, "_client", return_value=(1, 1, b"")), \
                patch.object(hosted, "marker", return_value=None), \
                patch.object(hosted, "find_highlight", return_value=True), \
                self.assertRaisesRegex(RuntimeError, "lost the marker"):
            hosted.exercise_find(display, native, sample)
        for bad in ("8 find 78 22 11 6", "8 find 80 21 11 6"):
            display.request.side_effect = [bad]
            with self.assertRaisesRegex(RuntimeError, "unexpected Find grid"):
                hosted.exercise_find(display, native, sample)
        for bad in ("8 find 80 22 12 6", "9 find 80 22 11 6", "8 grid 80 22 11 6"):
            display.request.side_effect = [bad]
            with self.assertRaisesRegex(RuntimeError, "Find changed"):
                hosted.exercise_find(display, native, sample)

    def test_zoom_observes_the_active_and_hidden_grid_and_restores_the_cell(self):
        base = {"child_grid_and_cpr": (80, 24), "cell_px": [9, 22],
                "marker_px": [55, 99], "client_px": (740, 602)}
        cases = {"out": ((90, 26), (8, 20)), "in": ((72, 23), (10, 23))}

        def run(bad=""):
            display, native = Mock(), Mock()
            display.grid.return_value = (90, 26) if bad == "hidden" else (80, 24)

            def sample(tab, phase, *, samples, grid_ready):
                self.assertEqual(tab, 2)
                size, cell = cases.get(phase, ((80, 24), (9, 22)))
                self.assertTrue(grid_ready(size))
                self.assertFalse(grid_ready((size[0], 24 if phase in cases else 25)))
                samples.append(dict(base, phase=phase))
                if phase == "restore-out":
                    if bad == "grid":
                        size = (80, 23)
                    if bad == "pitch":
                        cell = (9, 20)
                    if bad == "origin":
                        samples[-1]["marker_px"] = [53, 99]
                    if bad == "client":
                        samples[-1]["client_px"] = (760, 602)
                return size, cell

            display.sample.side_effect = sample
            display.until.side_effect = lambda ready, msg: self.assertTrue(ready(), msg)
            markers = [(50, 93, 8, 20), (55, 99, 9, 22), (60, 102, 10, 23), (55, 99, 9, 22)]
            with patch.object(hosted, "_client", return_value=(1, 1, b"")), \
                    patch.object(hosted, "marker", side_effect=markers):
                result = hosted.exercise_zoom(display, native, base)
            self.assertEqual([call.args for call in native.chord.call_args_list],
                             [(0x11, vk) for vk in (0xBD, 0xBB, 0xBB, 0xBD)])
            self.assertEqual(result["hidden"], [(80, 24)] * 4)
            self.assertEqual(len(result["active"]), 4)

        run()
        for problem in ("hidden", "grid", "pitch", "origin", "client"):
            with self.subTest(problem=problem), self.assertRaisesRegex(RuntimeError, "zoom"):
                run(problem)

    @patch.object(hosted, "exercise_zoom", return_value={})
    @patch.object(hosted, "exercise_find", return_value={})
    def test_paste_failure_prevents_followup_keys_and_success(self, _find, _zoom):
        display = Mock(dpi=96)
        display.result = {"client_samples": [{"tab": 2, "marker_px": [45, 88], "cell_px": [9, 22]}]}
        display.steps = {1: 4, 2: 7}
        display.request.side_effect = ["7 cursor 11 6 1b5b373b313252", "7 cursor 0 0 1b5b313b3152",
                                       "4 bracketed", "4 incorrect"]
        display.until.side_effect = [True, True, (45, 110, 9, 22), True, True, True]
        with patch.object(hosted, "Foreground") as factory:
            with self.assertRaisesRegex(RuntimeError, "pasted"):
                hosted.exercise_hosted(display, 1)
        factory.return_value.chord.assert_called_with(0x11, 0x10, ord("V"))


if __name__ == "__main__":
    unittest.main()
