"""Cross-check interpretation of synthetic receiver and GUI-thread snapshots."""
from copy import deepcopy
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

from tools import qt_archive_pinyin as packaged
from tools import qt_hosted_pinyin as ime


class PinyinChecks(unittest.TestCase):
    def setUp(self):
        self.rows = []
        for i, (data, code) in enumerate(zip(
                ["6e692768616f03", "f09f9982e4bda0e5a5bd"] + [""] * 6, [0, 0, 91, 23, 0, 0, 0, 0], strict=True)):
            self.rows.append({"target": i, "received_hex": data, "completion": {
                "natural": i != 2, "code": code, "job_verified": True, "eof": True, "remaining": 0, "error": ""}})
        self.events = [{"kind": "ime", "target": i, "preedit": "", "commit": v}
                       for i, v in enumerate([ime.LATIN, ime.COMMIT, ime.LATIN, ime.LATIN])]
        self.state = {"targets": self.rows, "events": self.events}

    def test_matches_reviewed_independent_files_and_codes(self):
        result = ime.verify_targets(self.state)
        path = Path(__file__).parents[1] / "docs/research/data/r155-native-eight-tab-workflow.json"
        children = json.loads(path.read_bytes())["children"]
        self.assertEqual(result["exit_codes"], [c["code"] for c in children])
        self.assertEqual(result["received_hex"], [c["utf8"] for c in children])

    def test_extra_commit_or_late_data_to_closed_session_fails(self):
        for index in range(8):
            bad = deepcopy(self.state)
            bad["targets"][index]["received_hex"] += "01"
            with self.assertRaisesRegex(RuntimeError, "bytes"):
                ime.verify_targets(bad)
        self.events.append(self.events[1])
        with self.assertRaisesRegex(RuntimeError, "misdirected"):
            ime.verify_targets(self.state)

    def test_wrong_target_or_unverified_recovery_fails(self):
        self.events[1]["target"] = 0
        with self.assertRaises(RuntimeError):
            ime.verify_targets(self.state)
        self.events[1]["target"] = 1
        for key, bad in [("natural", True), ("remaining", 1), ("eof", False),
                         ("error", "test"), ("job_verified", False), ("code", 0)]:
            state = deepcopy(self.state)
            state["targets"][2]["completion"][key] = bad
            with self.assertRaisesRegex(RuntimeError, "exit"):
                ime.verify_targets(state)

    def test_registered_language_is_insufficient(self):
        observer = {"provider_activation_attempts": 0, "input_context_mutations": 0,
                    "thread_hkl": "08040804", "get_active_profile_hresult": 0,
                    "profile": {"type": 1, "language_id": 2052, "clsid": ime.PROVIDER, "guid": ime.PROFILE}}
        self.assertTrue(ime.pinyin({"profile": observer}))
        for key, bad in [("thread_hkl", "04090409"), ("get_active_profile_hresult", 1),
                         ("provider_activation_attempts", 1), ("input_context_mutations", 1), ("profile", None)]:
            self.assertFalse(ime.pinyin({"profile": {**observer, key: bad}}))
        observer["profile"]["guid"] = ""
        self.assertFalse(ime.pinyin({"profile": observer}))

    def test_resized_grid_must_include_scrollbar_and_settle(self):
        row = {"viewport": [814, 508], "cell": [9, 22], "scrollbar": 0,
               "grid": [88, 21], "resize_pending": False}
        self.assertEqual(ime.check_grid(row), [88, 21])
        with self.assertRaisesRegex(RuntimeError, "geometry"):
            ime.check_grid({**row, "scrollbar": 14})
        row.update(scrollbar=14, grid=[87, 21])
        self.assertEqual(ime.check_grid(row), [87, 21])
        row.update(viewport=[913, 552], grid=[98, 23])
        self.assertEqual(ime.check_grid(row), [98, 23])
        with self.assertRaisesRegex(RuntimeError, "geometry"):
            ime.check_grid({**row, "resize_pending": True})
        with self.assertRaisesRegex(RuntimeError, "dimensions"):
            ime.check_grid({**row, "cell": [10, 21]})

    def test_zoom_during_preedit_requires_unchanged_anchor_grid_text_and_receiver(self):
        before = dict(viewport=[808, 508], cell=[9, 22], scrollbar=0, grid=[88, 21], resize_pending=False,
                      received_hex=ime.EMOJI, ime_anchor=[112, 188])
        state = {"targets": [{}, before.copy()], "events": [
            {"kind": "ime", "target": 1, "preedit": ime.LATIN, "commit": ""}]}
        ime.check_composing_zoom(state, before)
        for field, value in (("ime_anchor", [112, 189]), ("received_hex", ime.EMOJI + "2d"),
                             ("resize_pending", True), ("cell", [8, 20]), ("grid", [90, 24])):
            bad = deepcopy(state)
            bad["targets"][1][field] = value
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                ime.check_composing_zoom(bad, before)
        for field, value in (("preedit", ""), ("commit", ime.COMMIT)):
            bad = deepcopy(state)
            bad["events"][0][field] = value
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                ime.check_composing_zoom(bad, before)

    def test_candidate_probe_is_unavailable_on_local_desktops(self):
        with patch.dict(ime.os.environ, {}, clear=True):
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                ime.candidate_rectangles(None, target_pid=1)
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                packaged.exercise(None, None)
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                ime.prepared_profile(None)

    def test_external_input_providers_require_windows_paths(self):
        root = Path("Windows")
        host = root / "SystemApps/Example/TextInputHost.exe"
        self.assertEqual(ime._input_provider(host, root), "TextInputHost.exe")
        self.assertEqual(ime._input_provider(root / "System32/InputMethod/CHS/ChsIME.exe", root), "ChsIME.exe")
        self.assertEqual(ime._input_provider(root / "System32/ctfmon.exe", root), "ctfmon.exe")
        for other in ["Windows/Temp/TextInputHost.exe", "Windows/SystemAppsOther/TextInputHost.exe",
                      "Windows/System32/ChsIME.exe", "Test/ctfmon.exe", "Windows/SystemApps/Test.exe"]:
            self.assertIsNone(ime._input_provider(Path(other), root))

    def test_unhit_surfaces_and_other_hosts_never_establish_a_candidate_rectangle(self):
        screen = (-100, -50, 924, 718)
        host, kind, bounds = "TextInputHost.exe", "Windows.UI.Core.CoreWindow", [-40, -20, 405, 70]
        visible_hit = dict(root_hit=True, visible=True, cloaked=False)
        for owner, cls in [(host, kind), ("target", "Microsoft.IME.UIManager.CandidateWindow.Host")]:
            self.assertTrue(ime._physical_candidate(owner, cls, bounds, screen, **visible_hit))
            for change in [dict(root_hit=False), dict(visible=False), dict(cloaked=True), dict(cloaked=None)]:
                self.assertFalse(ime._physical_candidate(owner, cls, bounds, screen, **(visible_hit | change)))
        for candidate in [("ctfmon.exe", kind, bounds), ("ChsIME.exe", kind, bounds),
                          ("target", kind, bounds), ("target", "Qt6103QWindowIcon", bounds),
                          ("target", ime.WIN32_PINYIN + ".child", bounds), (host, ime.WIN32_PINYIN, bounds),
                          ("other", ime.WIN32_PINYIN, bounds),
                          (host, "InputSite", bounds), (host, kind, screen), (host, kind, [1, 1, 1, 1]),
                          (host, kind, [0, 0, 925, 20]), (host, kind, [0, 0, 400, 384])]:
            self.assertFalse(ime._physical_candidate(*candidate, screen, **visible_hit))

    def test_candidate_position_is_independent_of_preedit_and_follows_fresh_compositions(self):
        events = []
        for phase, shown in [("initial", 0), ("composing", 1), ("moved", 1), ("resized", 1),
                             ("committed", 0), ("before-cancel", 1), ("cancelled", 0), ("before-switch", 1)]:
            start = len(events) <= 1
            rect = [238, 314, 863, 385] if len(events) < 4 else [310, 402, 974, 446]
            events.append(dict(phase=phase, anchor_px=[241, 311] if start else [313, 399],
                               text_input_rects=[rect] if shown else []))
        packaged.check_candidate_sequence(events)
        for i in range(len(events)):
            bad = deepcopy(events)
            bad[i]["text_input_rects"] = [[0, 0, 100, 50]] if not bad[i]["text_input_rects"] else []
            with self.assertRaisesRegex(RuntimeError, "visibility"):
                packaged.check_candidate_sequence(bad)
        with self.assertRaisesRegex(RuntimeError, "incomplete"):
            packaged.check_candidate_sequence(events[:-1])
        for i in [5, 7]:
            bad = deepcopy(events)
            bad[i]["text_input_rects"] = events[1]["text_input_rects"]
            with self.assertRaisesRegex(RuntimeError, "measured grid"):
                packaged.check_candidate_sequence(bad)

    def test_preedit_hit_counts_use_the_two_verified_roots_and_reject_unrelated_windows(self):
        native = Mock(window=35)
        native.foreground.return_value = 35
        points = [(21, 22), (71, 80), (121, 136)]
        api = {name: Mock() for name in ("ClientToScreen", "WindowFromPhysicalPoint", "GetAncestor")}
        api["ClientToScreen"].return_value = True
        hit, root = api["WindowFromPhysicalPoint"], api["GetAncestor"]
        with patch.object(packaged, "require_hosted", side_effect=RuntimeError("disposable")), \
                patch.object(packaged, "_win32") as bind:
            with self.assertRaisesRegex(RuntimeError, "disposable"):
                packaged.preview_hits(native, points, 37)
            bind.assert_not_called()
        with patch.object(packaged, "require_hosted"), \
                patch.object(packaged, "_win32", side_effect=lambda lib, name, *args: api[name]):
            hit.return_value = 42
            root.side_effect = [35, 37, 35]
            self.assertEqual(packaged.preview_hits(native, points, 37), {"terminal": 2, "candidate": 1})
            self.assertEqual([(p.x, p.y) for (p,), _ in hit.call_args_list], points)
            root.assert_called_with(42, 2)
            for popup in (0, 35):
                with self.assertRaisesRegex(RuntimeError, "popup"):
                    packaged.preview_hits(native, points, popup)
            root.side_effect = [49]
            with self.assertRaisesRegex(RuntimeError, "unexpected window"):
                packaged.preview_hits(native, points, 37)
            hit.return_value = 0
            with self.assertRaisesRegex(RuntimeError, "unexpected window"):
                packaged.preview_hits(native, points, 37)
            hit.return_value, root.side_effect = 42, [35] * len(points)
            native.foreground.side_effect = [35, 59]
            with self.assertRaisesRegex(RuntimeError, "focus changed"):
                packaged.preview_hits(native, points, 37)

    def test_packaged_preedit_uses_the_measured_grid_and_excludes_the_caret(self):
        sample = {"marker_px": [51, 74], "cell_px": [9, 22]}
        frame = 200, 300, bytearray(200 * 300 * 4)
        for x in range(96, 105):
            frame[2][(226 * 200 + x) * 4 + 1] = 250
        self.assertEqual(packaged.preview_ink(frame, sample, (10, 9)), 0)
        frame[2][(216 * 200 + 114) * 4 + 1] = 200
        self.assertEqual(packaged.preview_points(frame, sample, (10, 9)), [(114, 216)])
        self.assertEqual(packaged.preview_ink(frame, sample, (10, 9)), 1)
        self.assertEqual(packaged.preview_ink(frame, sample, (10, 10)), 0)
        with self.assertRaisesRegex(RuntimeError, "preedit grid"):
            packaged.preview_ink(frame, sample, (20, 9))

    def test_actual_144_dpi_uses_six_cells_and_excludes_the_caret(self):
        width, height = 450, 600
        pixels = bytearray(width * height * 4)
        frame = width, height, pixels
        sample = {"marker_px": [83, 149], "cell_px": [13.5, 33]}
        # Six cells from (10, 9) span [150, 231) at this scale.
        for x, y in ((149, 347), (231, 350), (160, 377), (150, 346)):
            pixels[(y * width + x) * 4 + 1] = 255
        self.assertEqual(packaged.preview_ink(frame, sample, (10, 9), dpi=144), 0)
        for x, y in ((150, 347), (230, 376)):
            pixels[(y * width + x) * 4 + 1] = 255
        self.assertEqual(packaged.preview_ink(frame, sample, (10, 9), dpi=144), 2)
        with self.assertRaisesRegex(RuntimeError, "preedit grid"):
            packaged.preview_ink(frame, sample, (10, 9), dpi=96)

    def test_physical_resize_preserves_the_requested_ten_columns_two_rows(self):
        self.assertEqual(ime.resize_delta([88, 21], [87, 21], 96), (99, 44))
        self.assertEqual(ime.resize_delta([88, 21], [87, 21], 144), (148, 66))
        self.assertEqual(ime.resize_delta([88, 21], [86, 21], 144), (162, 66))

    def test_qt_global_points_on_the_single_hosted_display(self):
        self.assertEqual(ime.physical_point([100, 82], 96), (100, 82))
        self.assertEqual(ime.physical_point([100, 82], 144), (150, 123))
        with self.assertRaises(ValueError):
            ime.physical_point([100, 82], 192)

    def test_packaged_profile_requires_exact_events_and_receiver(self):
        event = dict(kind="preedit", utf8=ime.LATIN, caret_w=9, caret_h=22, row=9, column=10)
        packaged.trace_state([event], [], True, (10, 9))
        committed = dict(event, kind="commit", utf8=ime.COMMIT)
        cancelled = dict(event, kind="cancel", utf8="")
        events = [event, committed, event, cancelled]
        packaged.trace_state(events, [ime.COMMIT], False, (10, 9))
        with self.assertRaisesRegex(RuntimeError, "caret"):
            packaged.trace_state([event], [], True, (10, 8))
        with self.assertRaisesRegex(RuntimeError, "commit"):
            packaged.trace_state(events + [committed], [ime.COMMIT])
        with self.assertRaisesRegex(RuntimeError, "composition"):
            packaged.trace_state(events[:-1], [ime.COMMIT], False)
        display = Mock(steps={2: 7})
        display.request.return_value = "7 ime 78 24 10 9"
        self.assertEqual(packaged.console(display, "p", (10, 9)), (78, 24))
        display.request.assert_called_once_with(2, "p")
        for line in ("8 ime 78 24 10 9", "7 ime 78 24 10 10", "7 grid 78 24 10 9"):
            display.request.return_value = line
            with self.assertRaisesRegex(RuntimeError, "receiver"):
                packaged.console(display, "p", (10, 9))

    def test_stops_before_opening_a_process_on_a_personal_desktop(self):
        with patch.object(ime.os, "environ", {}), patch.object(ime.subprocess, "Popen") as launch:
            with self.assertRaises(RuntimeError):
                ime.run(None, None)
        launch.assert_not_called()
        with patch.object(ime.os, "environ", {}), self.assertRaisesRegex(RuntimeError, "disposable"):
            packaged.run(None, None, None, None, None)

    def test_changed_zip_or_grid_is_rejected_before_using_the_ime_or_unpacking(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(packaged, "require_hosted"), \
                patch.object(packaged, "prepared_profile") as profile, \
                patch.object(packaged.shutil, "unpack_archive") as unpack:
            archive, grid = Path(tmp) / "verified.zip", Path(tmp) / "grid.exe"
            archive.write_bytes(b"packaged")
            grid.write_bytes(b"grid")
            digest, observer = packaged.sha256_path(archive), packaged.sha256_path(grid)
            with self.assertRaisesRegex(RuntimeError, "ZIP"):
                packaged.run(archive, grid, None, observer, observer)
            with self.assertRaisesRegex(RuntimeError, "observer"):
                packaged.run(archive, grid, None, digest, digest)
            profile.assert_not_called()
            unpack.assert_not_called()


if __name__ == "__main__":
    unittest.main()
