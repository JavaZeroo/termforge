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
                hosted.Foreground.input_language(None)
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                hosted.pinyin_find_menu(None, None, None, None, None, None)
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                hosted.Foreground.switch_pinyin(None, None, enable=True)
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                hosted.Foreground.click_find(None, None)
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

    def test_menu_find_waits_for_each_grid_and_stays_in_chinese(self):
        display, native = Mock(), Mock()

        def once(read, why):
            result = read()
            if not result:
                raise RuntimeError(why)
            return result

        display.until.side_effect = once
        native.input_language.return_value = 0x804
        native.click_find.return_value = (172, 132)
        before, after = (80, 24), (80, 22)
        grid = Mock(side_effect=[after, before, after, before])
        native.popup_menu.side_effect = [None, 9, None, None, None, 11, None, None]

        def exercise():
            return hosted.pinyin_find_menu(display, native, (34, 90), grid, before, after)

        with patch.object(hosted, "require_hosted"):
            readings = exercise()
            self.assertEqual([r["entry"] for r in readings], ["right-click", "Shift+F10"])
            self.assertEqual([r["grids"] for r in readings], [[after, before]] * 2)
            self.assertEqual(grid.call_count, 4)
            self.assertEqual([x.args for x in native.chord.call_args_list], [(27,), (16, 121), (27,)])
            self.assertEqual([x.args for x in native.click_find.call_args_list], [(9,), (11,)])
            self.assertEqual([x.kwargs for x in native.switch_pinyin.call_args_list],
                             [{"enable": True}, {"enable": False}])
            native.right_click.assert_called_once_with((34, 90))
            for readings in ([before], [after, after]):
                grid.side_effect = readings
                native.popup_menu.side_effect = [None, 9, None, None]
                with self.assertRaisesRegex(RuntimeError, "Find"):
                    exercise()
            native.popup_menu.side_effect = [None, 9, None]
            grid.side_effect = [after]
            native.input_language.side_effect = [0x804, 0x409]
            native.chord.reset_mock()
            with self.assertRaisesRegex(RuntimeError, "language"):
                exercise()
            native.chord.assert_not_called()

    def test_popup_is_a_unique_visible_menu_on_the_target_thread(self):
        native = hosted.Foreground.__new__(hosted.Foreground)
        native.user, native.window, native.pid = Mock(), 2, 7
        native.check_owner = Mock(return_value=90)
        native._pointer = Mock()
        menus = {3: (7, 90), 4: (6, 90), 5: (7, 88), 6: (7, 90), 7: (7, 90)}

        def enumerate_windows(thread, visit, data):
            self.assertEqual(thread, 90)
            for window in menus:
                visit(window, data)
            return True

        def owner(window, result):
            pid, thread = menus[window]
            hosted.c.cast(result, hosted.c.POINTER(hosted.w.DWORD)).contents.value = pid
            return thread

        def read_name(window, buffer, length):
            buffer.value = "OtherWindow" if window == 6 else "Qt6103QWindowPopupSaveBits"
            return len(buffer.value)

        native.owner = owner
        api = {"GetClassNameW": read_name, "IsWindowVisible": lambda w: w != 7,
               "EnumThreadWindows": enumerate_windows}
        with patch.object(hosted, "require_hosted"), patch.object(hosted, "_rect", return_value=(258, 198)), \
                patch.object(hosted.c, "WINFUNCTYPE", create=True, return_value=lambda f: f), \
                patch.object(hosted, "_win32", side_effect=lambda lib, name, *args: api[name]):
            self.assertEqual(native.popup_menu(), 3)
            self.assertEqual(native.click_find(3), (258, 198))
            native._pointer.assert_called_once_with(3, (129, 99), (129, 99), False)
            native._pointer.reset_mock()
            menus[8] = (7, 90)
            with self.assertRaisesRegex(RuntimeError, "ambiguous"):
                native.click_find(3)
            del menus[3]
            with self.assertRaisesRegex(RuntimeError, "changed"):
                native.click_find(3)
            del menus[8]
            self.assertIsNone(native.popup_menu())
            native._pointer.assert_not_called()

    def test_partial_right_click_releases_only_the_submitted_button(self):
        native = hosted.Foreground.__new__(hosted.Foreground)
        native.user, native.window = Mock(), 2
        native.foreground, native.check_owner = Mock(return_value=2), Mock()
        calls = []

        def send(count, values, size):
            entries = hosted.c.cast(values, hosted.c.POINTER(hosted._Input))
            calls.append([entries[i].data.mouse.flags for i in range(count)])
            return min(count, 2)

        native.send = send
        api = {"ClientToScreen": lambda *args: 1, "WindowFromPhysicalPoint": lambda point: 7,
               "GetAncestor": lambda hit, kind: 2, "GetSystemMetrics": lambda n: 0 if n < 78 else 800}
        with patch.object(hosted, "require_hosted"), patch.object(hosted, "_focus", return_value={"focus": True}), \
                patch.object(hosted, "_win32", side_effect=lambda lib, name, *args: api[name]):
            with self.assertRaisesRegex(RuntimeError, "partial"):
                native.right_click((4, 5))
            self.assertEqual(calls, [[0xE001, 8, 16], [16]])
            api["GetAncestor"] = lambda hit, kind: 3
            with self.assertRaisesRegex(RuntimeError, "covered"):
                native.right_click((4, 5))
            self.assertEqual(len(calls), 2)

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
